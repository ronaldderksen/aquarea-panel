#include "panel_ota.h"
#include "ota_upload.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "panel_ota";
static const EventBits_t CONNECTED = BIT0;
static const EventBits_t RECONNECT = BIT1;
static const EventBits_t REBOOT = BIT2;
static EventGroupHandle_t events;
static atomic_uint gui_ticks;
static atomic_bool upload_ready;
static atomic_bool reboot_pending;
static atomic_bool supervisor_started;
extern const char ota_page[] asm("_binary_ota_html_start");

typedef struct {
    httpd_req_t *request;
    const esp_partition_t *target;
    esp_ota_handle_t handle;
} upload_context_t;

void panel_ota_gui_heartbeat(void)
{
    atomic_fetch_add(&gui_ticks, 1);
}

static bool pending_verification(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    return running && esp_ota_get_state_partition(running, &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

static void startup_failed(esp_err_t error)
{
    ESP_LOGE(TAG, "Opstartcontrole mislukt: %s", esp_err_to_name(error));
    if (pending_verification()) {
        // On an OTA boot this reboots into the previous working slot, if available.
        esp_err_t rollback = esp_ota_mark_app_invalid_rollback_and_reboot();
        ESP_LOGE(TAG, "Terugval niet beschikbaar: %s; USB-herstel nodig", esp_err_to_name(rollback));
    }
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(events, RECONNECT);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(events, CONNECTED);
        xEventGroupSetBits(events, RECONNECT);
        ESP_LOGW(TAG, "Wifi verbroken; opnieuw verbinden met begrensde backoff");
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = data;
        xEventGroupSetBits(events, CONNECTED);
        ESP_LOGI(TAG, "IP-adres: " IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "Updatepagina: http://" IPSTR "/", IP2STR(&event->ip_info.ip));
    }
}

static esp_err_t reply(httpd_req_t *request, const char *status, const char *message)
{
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "Connection", "close");
    httpd_resp_sendstr(request, message);
    // Close the socket, including any unread upload body on an error path.
    return ESP_FAIL;
}

static esp_err_t page_get(httpd_req_t *request)
{
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(request, "Content-Security-Policy",
                       "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                       "connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
    return httpd_resp_sendstr(request, ota_page);
}

static esp_err_t status_get(httpd_req_t *request)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    // Keep compile-time version strings safe in the small JSON status response.
    char version[33] = {0};
    const char *original = esp_app_get_description()->version;
    for (size_t i = 0; i < sizeof(version) - 1 && original[i]; ++i) {
        const unsigned char value = original[i];
        version[i] = value >= 32 && value < 127 && value != '"' && value != '\\' ? value : '_';
    }
    char response[192];
    snprintf(response, sizeof(response),
             "{\"version\":\"%s\",\"slot\":\"%s\",\"capacity\":%lu,\"ready\":%s}",
             version, running ? running->label : "unknown",
             (unsigned long)(next ? next->size : 0),
             atomic_load(&upload_ready) && !atomic_load(&reboot_pending) ? "true" : "false");
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, response);
}

static uint64_t now_ms(void *context)
{
    (void)context;
    return (uint64_t)esp_timer_get_time() / 1000;
}

static int receive_chunk(void *context, void *buffer, size_t size)
{
    return httpd_req_recv(((upload_context_t *)context)->request, buffer, size);
}

static bool validate_header(void *context, const void *buffer)
{
    (void)context;
    esp_image_header_t header;
    esp_app_desc_t description;
    memcpy(&header, buffer, sizeof(header));
    memcpy(&description, (const uint8_t *)buffer + sizeof(header) + sizeof(esp_image_segment_header_t),
           sizeof(description));
    if (header.magic != ESP_IMAGE_HEADER_MAGIC || header.chip_id != ESP_CHIP_ID_ESP32P4 ||
        header.hash_appended != 1 || description.magic_word != ESP_APP_DESC_MAGIC_WORD ||
        strncmp(description.project_name, esp_app_get_description()->project_name,
                sizeof(description.project_name)) != 0) {
        return false;
    }
    ESP_LOGI(TAG, "Ontvangen Aquarea Panel versie: %.32s", description.version);
    return true;
}

static bool begin_image(void *context, size_t size)
{
    upload_context_t *upload = context;
    const esp_err_t result = esp_ota_begin(upload->target, size, &upload->handle);
    if (result != ESP_OK) ESP_LOGE(TAG, "OTA begin: %s", esp_err_to_name(result));
    return result == ESP_OK;
}

static bool write_image(void *context, const void *buffer, size_t size)
{
    upload_context_t *upload = context;
    return esp_ota_write(upload->handle, buffer, size) == ESP_OK;
}

static bool finish_image(void *context)
{
    upload_context_t *upload = context;
    const esp_err_t result = esp_ota_end(upload->handle);
    if (result != ESP_OK) ESP_LOGE(TAG, "OTA verificatie: %s", esp_err_to_name(result));
    return result == ESP_OK;
}

static void abort_image(void *context)
{
    upload_context_t *upload = context;
    esp_ota_abort(upload->handle);
}

static bool select_image(void *context)
{
    upload_context_t *upload = context;
    return esp_ota_set_boot_partition(upload->target) == ESP_OK;
}

static esp_err_t update_post(httpd_req_t *request)
{
    if (!atomic_load(&upload_ready) || atomic_load(&reboot_pending) || pending_verification()) {
        return reply(request, "409 Conflict", "Opstartcontrole of herstart loopt nog. Probeer het later opnieuw.");
    }
    char content_type[40];
    if (httpd_req_get_hdr_value_str(request, "Content-Type", content_type, sizeof(content_type)) != ESP_OK ||
        strcmp(content_type, "application/octet-stream") != 0) {
        return reply(request, "415 Unsupported Media Type", "Upload alleen het ruwe aquarea_panel.bin-bestand.");
    }
    upload_context_t upload = {
        .request = request,
        .target = esp_ota_get_next_update_partition(NULL),
    };
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!upload.target || !running || upload.target->address == running->address) {
        return reply(request, "503 Service Unavailable", "Geen vrij OTA-firmwareslot beschikbaar.");
    }
    const ota_upload_io_t io = {
        .context = &upload,
        .header_size = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t),
        .deadline_ms = now_ms(NULL) + 120000,
        .now_ms = now_ms, .receive = receive_chunk, .validate = validate_header,
        .begin = begin_image, .write = write_image, .finish = finish_image,
        .abort = abort_image, .select_boot = select_image,
    };
    const ota_upload_result_t result = ota_upload_run(request->content_len, upload.target->size, &io);
    switch (result) {
    case OTA_UPLOAD_OK:
        atomic_store(&reboot_pending, true);
        atomic_store(&upload_ready, false);
        xEventGroupSetBits(events, REBOOT);
        httpd_resp_set_status(request, "202 Accepted");
        httpd_resp_set_type(request, "text/plain; charset=utf-8");
        httpd_resp_set_hdr(request, "Cache-Control", "no-store");
        return httpd_resp_sendstr(request, "Firmware gecontroleerd en opgeslagen. Het paneel start opnieuw.");
    case OTA_UPLOAD_SIZE:
        return reply(request, "413 Content Too Large", "Ongeldige bestandsgrootte; maximaal 8 MiB.");
    case OTA_UPLOAD_HEADER:
        return reply(request, "400 Bad Request", "Dit is geen ESP32-P4 aquarea_panel-applicatie met SHA-256.");
    case OTA_UPLOAD_RECEIVE:
    case OTA_UPLOAD_EXPIRED:
        return reply(request, "408 Request Timeout", "Upload onderbroken of te langzaam. De actieve firmware is behouden.");
    case OTA_UPLOAD_VERIFY:
        return reply(request, "400 Bad Request", "Firmwarecontrole mislukt. De actieve firmware is behouden.");
    default:
        return reply(request, "500 Internal Server Error", "Opslaan of selecteren mislukt. Herstart het paneel en controleer de logs.");
    }
}

static esp_err_t start_server(httpd_handle_t *server)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 12288;
    config.max_req_hdr_len = 2048;
    config.max_open_sockets = 3;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 15;
    config.send_wait_timeout = 10;
    esp_err_t result = httpd_start(server, &config);
    if (result != ESP_OK) return result;
    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = page_get},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_get},
        {.uri = "/api/update", .method = HTTP_POST, .handler = update_post},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
        result = httpd_register_uri_handler(*server, &routes[i]);
        if (result != ESP_OK) {
            httpd_stop(*server);
            *server = NULL;
            return result;
        }
    }
    return ESP_OK;
}

static void supervisor(void *argument)
{
    (void)argument;
    httpd_handle_t server = NULL;
    esp_netif_t *netif = NULL;
    esp_event_handler_instance_t wifi_handler = NULL, ip_handler = NULL;
    bool wifi_initialized = false;
    bool event_loop_created = false;
    const bool network_configured = CONFIG_AQUAREA_WIFI_SSID[0] != '\0';
    esp_err_t result = ESP_OK;

    if (network_configured) {
        const size_t ssid_length = strlen(CONFIG_AQUAREA_WIFI_SSID);
        const size_t password_length = strlen(CONFIG_AQUAREA_WIFI_PASSWORD);
        if (ssid_length > 32 || password_length < 8 || password_length > 64) {
            ESP_LOGE(TAG, "Ongeldige wifi-instellingen; gebruik WPA2/WPA3");
            result = ESP_ERR_INVALID_ARG;
            goto failed;
        }
        // Do not erase existing NVS if initialization fails.
        result = nvs_flash_init();
        if (result != ESP_OK) goto failed;
        result = esp_netif_init();
        if (result != ESP_OK) goto failed;
        result = esp_event_loop_create_default();
        if (result != ESP_OK) goto failed;
        event_loop_created = true;
        netif = esp_netif_create_default_wifi_sta();
        if (!netif) {result = ESP_ERR_NO_MEM; goto failed;}
        events = xEventGroupCreate();
        if (!events) {result = ESP_ERR_NO_MEM; goto failed;}
        wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
        result = esp_wifi_init(&init_config);
        if (result != ESP_OK) goto failed;
        wifi_initialized = true;
        result = esp_wifi_set_storage(WIFI_STORAGE_RAM);
        if (result != ESP_OK) goto failed;
        result = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL, &wifi_handler);
        if (result != ESP_OK) goto failed;
        result = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL, &ip_handler);
        if (result != ESP_OK) goto failed;
        wifi_config_t wifi_config = {0};
        memcpy(wifi_config.sta.ssid, CONFIG_AQUAREA_WIFI_SSID, ssid_length);
        memcpy(wifi_config.sta.password, CONFIG_AQUAREA_WIFI_PASSWORD, password_length);
        wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        wifi_config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
        result = esp_wifi_set_mode(WIFI_MODE_STA);
        if (result != ESP_OK) goto failed;
        result = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
        if (result != ESP_OK) goto failed;
        result = start_server(&server);
        if (result != ESP_OK) goto failed;
        result = esp_wifi_start();
        if (result != ESP_OK) goto failed;
    } else {
        ESP_LOGW(TAG, "Wifi/OTA niet actief. Stel wifi in via menuconfig > Aquarea Panel.");
    }

    const uint64_t started = now_ms(NULL);
    uint64_t last_gui = started, next_connect = started, next_notice = started + 60000;
    unsigned previous_ticks = atomic_load(&gui_ticks);
    unsigned backoff_seconds = 5;
    bool boot_confirmed = false;
    for (;;) {
        const uint64_t now = now_ms(NULL);
        const EventBits_t bits = events ? xEventGroupGetBits(events) : 0;
        if (bits & REBOOT) {
            vTaskDelay(pdMS_TO_TICKS(1500));
            esp_restart();
        }
        const unsigned current_ticks = atomic_load(&gui_ticks);
        if (current_ticks != previous_ticks) {
            last_gui = now;
            previous_ticks = current_ticks;
        }
        if (bits & CONNECTED) {
            backoff_seconds = 5;
            next_connect = now;
        } else if ((bits & RECONNECT) && now >= next_connect) {
            xEventGroupClearBits(events, RECONNECT);
            result = esp_wifi_connect();
            if (result != ESP_OK) {
                ESP_LOGW(TAG, "Wifi verbinden: %s", esp_err_to_name(result));
                xEventGroupSetBits(events, RECONNECT);
            }
            next_connect = now + backoff_seconds * 1000;
            if (backoff_seconds < 60) backoff_seconds = backoff_seconds * 2 > 60 ? 60 : backoff_seconds * 2;
        }
        if (!boot_confirmed && now - started >= 30000 && current_ticks > 0 && now - last_gui < 5000 &&
            (!network_configured || (bits & CONNECTED))) {
            if (pending_verification()) {
                result = esp_ota_mark_app_valid_cancel_rollback();
                if (result != ESP_OK) goto failed;
            }
            boot_confirmed = true;
            atomic_store(&upload_ready, server != NULL);
            ESP_LOGI(TAG, "Opstartcontrole geslaagd; firmware bevestigd");
        }
        if (!boot_confirmed && now - started >= 60000 && (current_ticks == 0 || now - last_gui > 15000)) {
            result = ESP_ERR_TIMEOUT;
            ESP_LOGE(TAG, "Geen recente GUI-heartbeat");
            goto failed;
        }
        if (!boot_confirmed && now >= next_notice) {
            ESP_LOGW(TAG, "Firmware nog niet bevestigd; wacht op GUI/wifi. Een reset laat pending OTA terugvallen.");
            next_notice = now + 60000;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }

failed:
    atomic_store(&upload_ready, false);
    if (server) httpd_stop(server);
    if (wifi_handler) esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_handler);
    if (ip_handler) esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_handler);
    if (wifi_initialized) {esp_wifi_stop(); esp_wifi_deinit();}
    if (netif) esp_netif_destroy_default_wifi(netif);
    if (events) {vEventGroupDelete(events); events = NULL;}
    if (event_loop_created) esp_event_loop_delete_default();
    startup_failed(result);
    atomic_store(&supervisor_started, false);
    vTaskDelete(NULL);
}

esp_err_t panel_ota_start(void)
{
    if (atomic_exchange(&supervisor_started, true)) return ESP_ERR_INVALID_STATE;
    if (xTaskCreate(supervisor, "panel_ota", 8192, NULL, 4, NULL) != pdPASS) {
        atomic_store(&supervisor_started, false);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
