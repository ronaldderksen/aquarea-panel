#include "panel_mqtt.h"
#include "panel_mqtt_service.h"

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

    panel_mqtt_service_run();
    ESP_LOGE(TAG, "MQTT service stopped");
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
