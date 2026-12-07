// Shared Waveshare LVGL demo: native/hosted Wi-Fi, with OTA on the P4 profile.
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_memory_utils.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "lv_demos.h"
#include "panel_wifi.h"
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
    ESP_ERROR_CHECK(bsp_display_start() != NULL ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(bsp_display_backlight_on());
    ESP_ERROR_CHECK(bsp_display_brightness_set(50));

    ESP_ERROR_CHECK(bsp_display_lock(0) ? ESP_OK : ESP_ERR_TIMEOUT);

    // lv_demo_music();
    lv_demo_benchmark();
    // lv_demo_widgets();

#if CONFIG_AQUAREA_OTA_ENABLED
    ESP_ERROR_CHECK(lv_timer_create(gui_heartbeat, 1000, NULL) != NULL ? ESP_OK : ESP_ERR_NO_MEM);
#endif
    bsp_display_unlock();

    ESP_ERROR_CHECK(panel_wifi_start());
#if CONFIG_AQUAREA_OTA_ENABLED
    ESP_ERROR_CHECK(panel_ota_start());
#endif
}
