#include "panel_mqtt.h"

#include <stdatomic.h>
#include <stdbool.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "panel_wifi.h"

static const char *TAG = "panel_mqtt";
static atomic_bool started;

static void broker_task(void *argument)
{
    (void)argument;
    for (;;) {
        panel_wifi_state_t state = panel_wifi_state();
        if (state == PANEL_WIFI_CONNECTED) break;
        if (state == PANEL_WIFI_DISABLED || state == PANEL_WIFI_FAILED) {
            ESP_LOGW(TAG, "MQTT broker unavailable: Wi-Fi is not enabled or failed to start");
            vTaskDelete(NULL);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }

    ESP_LOGI(TAG, "Starting MQTT broker on TCP port %d; authentication disabled", PANEL_MQTT_PORT);
    // Mosquitto owns this task until it exits. Keep the listener across Wi-Fi
    // reconnects; starting a second instance would corrupt its global state.
    int result = panel_mqtt_broker_run();
    ESP_LOGE(TAG, "MQTT broker stopped (result %d); restart the panel to retry", result);
    // Some upstream initialization errors return without full cleanup. Do not
    // automatically retry and accumulate allocations after an unsuccessful start.
    vTaskDelete(NULL);
}

esp_err_t panel_mqtt_start(void)
{
    if (atomic_exchange(&started, true)) return ESP_ERR_INVALID_STATE;
    if (panel_wifi_state() == PANEL_WIFI_DISABLED) {
        ESP_LOGI(TAG, "MQTT broker disabled: configure Wi-Fi first");
        return ESP_OK;
    }
    if (xTaskCreate(broker_task, "panel_mqtt", 8192, NULL, 3, NULL) != pdPASS) {
        atomic_store(&started, false);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
