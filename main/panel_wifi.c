#include "panel_wifi.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "panel_wifi";
static const EventBits_t RECONNECT = BIT0;
static EventGroupHandle_t events;
static atomic_int state = PANEL_WIFI_DISABLED;
static atomic_bool started;

panel_wifi_state_t panel_wifi_state(void)
{
    return atomic_load(&state);
}

static uint64_t now_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(events, RECONNECT);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        atomic_store(&state, PANEL_WIFI_CONNECTING);
        xEventGroupSetBits(events, RECONNECT);
        ESP_LOGW(TAG, "Wi-Fi disconnected; reconnecting with bounded backoff");
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = data;
        atomic_store(&state, PANEL_WIFI_CONNECTED);
        ESP_LOGI(TAG, "IP address: " IPSTR, IP2STR(&event->ip_info.ip));
#if CONFIG_AQUAREA_OTA_ENABLED
        ESP_LOGI(TAG, "Update page: http://" IPSTR "/", IP2STR(&event->ip_info.ip));
#endif
    }
}

static void wifi_task(void *argument)
{
    (void)argument;
    esp_netif_t *netif = NULL;
    esp_event_handler_instance_t wifi_handler = NULL, ip_handler = NULL;
    bool wifi_initialized = false, event_loop_created = false;
    esp_err_t result = ESP_ERR_INVALID_ARG;
    const size_t ssid_length = strlen(CONFIG_AQUAREA_WIFI_SSID);
    const size_t password_length = strlen(CONFIG_AQUAREA_WIFI_PASSWORD);
    if (ssid_length > 32 || password_length < 8 || password_length > 64) {
        ESP_LOGE(TAG, "Invalid Wi-Fi settings; use WPA2/WPA3");
        goto failed;
    }
    // Keep existing settings: initialization errors must not trigger NVS erasure.
    result = nvs_flash_init();
    if (result != ESP_OK) goto failed;
    result = esp_netif_init();
    if (result != ESP_OK) goto failed;
    result = esp_event_loop_create_default();
    if (result == ESP_OK) event_loop_created = true;
    else if (result != ESP_ERR_INVALID_STATE) goto failed;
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
    // All network primitives exist before the optional HTTP server can start.
    atomic_store(&state, PANEL_WIFI_CONNECTING);
    result = esp_wifi_start();
    if (result != ESP_OK) goto failed;

    uint64_t next_connect = now_ms();
    unsigned backoff_seconds = 5;
    for (;;) {
        const uint64_t now = now_ms();
        if (panel_wifi_state() == PANEL_WIFI_CONNECTED) {
            backoff_seconds = 5;
            next_connect = now;
        } else if ((xEventGroupGetBits(events) & RECONNECT) && now >= next_connect) {
            xEventGroupClearBits(events, RECONNECT);
            result = esp_wifi_connect();
            if (result != ESP_OK) {
                ESP_LOGW(TAG, "Wi-Fi connection: %s", esp_err_to_name(result));
                xEventGroupSetBits(events, RECONNECT);
            }
            next_connect = now + backoff_seconds * 1000;
            if (backoff_seconds < 60) backoff_seconds = backoff_seconds * 2 > 60 ? 60 : backoff_seconds * 2;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }

failed:
    // Publish failure only after network cleanup, so an OTA rollback cannot race it.
    if (wifi_handler) esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_handler);
    if (ip_handler) esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_handler);
    if (wifi_initialized) {esp_wifi_stop(); esp_wifi_deinit();}
    if (netif) esp_netif_destroy_default_wifi(netif);
    if (events) {vEventGroupDelete(events); events = NULL;}
    if (event_loop_created) esp_event_loop_delete_default();
    ESP_LOGE(TAG, "Wi-Fi initialization failed: %s", esp_err_to_name(result));
    atomic_store(&state, PANEL_WIFI_FAILED);
    atomic_store(&started, false);
    vTaskDelete(NULL);
}

esp_err_t panel_wifi_start(void)
{
    if (atomic_exchange(&started, true)) return ESP_ERR_INVALID_STATE;
    if (!CONFIG_AQUAREA_WIFI_SSID[0]) {
        ESP_LOGW(TAG, "Wi-Fi disabled; configure Wi-Fi in menuconfig > Aquarea Panel.");
        return ESP_OK;
    }
    atomic_store(&state, PANEL_WIFI_STARTING);
    if (xTaskCreate(wifi_task, "panel_wifi", 6144, NULL, 4, NULL) != pdPASS) {
        atomic_store(&state, PANEL_WIFI_FAILED);
        atomic_store(&started, false);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
