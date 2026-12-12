// Shared thermostat interface, MQTT and OTA on both firmware profiles.
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_err.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "panel_gui.h"
#include "panel_heishamon.h"
#include "panel_wifi.h"
#include "panel_mqtt.h"
#include "panel_settings.h"
#if CONFIG_AQUAREA_OTA_ENABLED
#include "panel_ota.h"

static void gui_heartbeat(lv_timer_t *timer)
{
    (void)timer;
    panel_ota_gui_heartbeat();
}
#endif

void app_main(void)
{
    if (!panel_heishamon_configure(CONFIG_AQUAREA_HEISHAMON_PREFIX,
                                   (uint64_t)CONFIG_AQUAREA_HEISHAMON_STALE_SECONDS * 1000)) {
        ESP_LOGE("main", "Invalid HeishaMon settings; using default prefix and expiry");
    }
    panel_settings_init();
    ESP_ERROR_CHECK(bsp_display_start() != NULL ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(bsp_display_backlight_on());
    ESP_ERROR_CHECK(bsp_display_brightness_set(50));

    ESP_ERROR_CHECK(bsp_display_lock(0) ? ESP_OK : ESP_ERR_TIMEOUT);

    panel_gui_start();

#if CONFIG_AQUAREA_OTA_ENABLED
    ESP_ERROR_CHECK(lv_timer_create(gui_heartbeat, 1000, NULL) != NULL ? ESP_OK : ESP_ERR_NO_MEM);
#endif
    bsp_display_unlock();

    ESP_ERROR_CHECK(panel_wifi_start());
    if (!panel_settings_start()) ESP_LOGE("main", "HeishaMon settings worker could not start");
    esp_err_t mqtt_result = panel_mqtt_start();
    if (mqtt_result != ESP_OK) {
        ESP_LOGE("main", "MQTT broker task could not start: %s", esp_err_to_name(mqtt_result));
    }
#if CONFIG_AQUAREA_OTA_ENABLED
    ESP_ERROR_CHECK(panel_ota_start());
#endif
}
