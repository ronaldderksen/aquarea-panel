#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include "lvgl.h"
#include "panel_gui.h"
#include "panel_heishamon.h"
#include "panel_time.h"
#include "panel_settings.h"

static lv_obj_t *find_text(lv_obj_t *root, const char *text)
{
    if(lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), text)) return root;
    for(uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = find_text(lv_obj_get_child(root, i), text);
        if(found) return found;
    }
    return NULL;
}
static void receive(const char *topic, const char *value)
{
    char full[160];
    snprintf(full, sizeof(full), "panasonic_heat_pump/%s", topic);
    assert(panel_heishamon_receive(full, value, strlen(value), panel_now_ms()));
}
static void refresh(void)
{
    SDL_Delay(1050);
    lv_timer_handler();
}
static void screenshot(lv_display_t *display, const char *path)
{
    int size = lv_display_get_horizontal_resolution(display);
    lv_refr_now(display);
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ARGB8888);
    assert(surface);
    assert(SDL_RenderReadPixels(lv_sdl_window_get_renderer(display), NULL, SDL_PIXELFORMAT_ARGB8888,
                                surface->pixels, surface->pitch) == 0);
    assert(SDL_SaveBMP(surface, path) == 0);
    SDL_FreeSurface(surface);
}
int main(int argc, char **argv)
{
    assert(argc == 2 || argc == 3);
    int size = atoi(argv[1]);
    assert(SDL_Init(SDL_INIT_VIDEO) == 0);
    lv_init();
    lv_display_t *display = lv_sdl_window_create(size, size);
    assert(panel_heishamon_configure("panasonic_heat_pump", 360000));
    panel_settings_init();
    panel_gui_start();
    lv_obj_t *screen = lv_screen_active();
    assert(find_text(screen, "Waiting for HeishaMon"));
    receive("LWT", "Online");
    receive("main/Main_Outlet_Temp", "32.25");
    receive("main/Main_Target_Temp", "32");
    receive("main/DHW_Temp", "46");
    receive("main/DHW_Target_Temp", "48");
    receive("main/Outside_Temp", "7");
    receive("main/Pump_Flow", "17.2");
    receive("main/Heatpump_State", "1");
    receive("main/Compressor_Freq", "38");
    receive("main/Defrosting_State", "0");
    receive("main/Operating_Mode_State", "4");
    receive("main/ThreeWay_Valve_State", "0");
    receive("main/Heat_Power_Consumption", "1200");
    receive("main/Heat_Power_Production", "4800");
    refresh();
    assert(find_text(screen, "32.25") && find_text(screen, "46.0"));
    assert(find_text(screen, "32.0 °C") && find_text(screen, "48.0 °C"));
    assert(find_text(screen, "7.0 °C") && find_text(screen, "17.2 l/min"));
    assert(find_text(screen, "4.0") && find_text(screen, "Heating"));
    assert(find_text(screen, "Compressor 38 Hz"));
    assert(find_text(screen, "In 1200 W / Out 4800 W"));
    assert(find_text(screen, "MQTT connected"));
    assert(find_text(screen, "Waiting for HeishaMon"));
    receive("main/Operations_Hours", "622");
    receive("main/Operations_Counter", "445");
    receive("main/Room_Heater_Operations_Hours", "0");
    receive("main/DHW_Heater_Operations_Hours", "0");
    receive("main/Water_Pressure", "1.66");
    receive("main/Main_Inlet_Temp", "28.5");
    receive("main/Room_Thermostat_Temp", "20");
    receive("main/Heating_Mode", "0");
    receive("main/Z1_Heat_Request_Temp", "-5");
    lv_obj_t *details = lv_obj_get_parent(find_text(screen, LV_SYMBOL_LIST));
    lv_obj_send_event(details, LV_EVENT_CLICKED, NULL);
    assert(find_text(screen, "Heat pump details"));
    assert(find_text(screen, "622 h") && find_text(screen, "445"));
    assert(find_text(screen, "0 h") && find_text(screen, "1.66 bar"));
    assert(find_text(screen, "3.75 °C") && find_text(screen, "20.0 °C"));
    assert(find_text(screen, "-5 K") && find_text(screen, "Weather curve"));
    assert(find_text(screen, "Legacy data"));
    assert(find_text(screen, "Installation settings"));
    assert(find_text(screen, "Zone 1 sensor"));
    const char *installer_host = getenv("AQUAREA_TEST_HEISHAMON_HOST");
    if (installer_host) {
        assert(panel_settings_save_host(installer_host));
        assert(panel_settings_start());
        panel_hm_snapshot_t settings;
        for (int attempt = 0; attempt < 100; ++attempt) {
            panel_heishamon_snapshot(panel_now_ms(), &settings);
            if (settings.fields[PANEL_HM_ZONE_SENSOR].known) break;
            SDL_Delay(20);
        }
        assert(settings.fields[PANEL_HM_ZONE_SENSOR].known && settings.fields[PANEL_HM_ZONE_SENSOR].value == 0);
        panel_settings_stop();
        refresh();
        assert(find_text(screen, "Water temperature"));
        assert(find_text(screen, "MQTT connected") && find_text(screen, "HeishaMon connected"));
        assert(find_text(screen, "CURVE OFFSET") && find_text(screen, "-5"));
        assert(find_text(screen, "Flow 32.25 °C"));
        receive("main/Z1_Heat_Request_Temp", "-4");
        refresh();
        assert(find_text(screen, "-4") && find_text(screen, "-4 K"));
        receive("main/Heating_Mode", "1");
        receive("main/Z1_Heat_Request_Temp", "35");
        refresh();
        assert(!find_text(screen, "CURVE OFFSET") && find_text(screen, "32.25"));
        receive("main/Heating_Mode", "0");
        receive("main/Z1_Heat_Request_Temp", "-5");
    }
    receive("main/Operations_Counter", "446");
    receive("extra/Heat_Power_Consumption_Extra", "1256");
    receive("extra/Heat_Power_Production_Extra", "2556");
    receive("main/Heat_Power_Consumption", "-200");
    receive("main/Room_Thermostat_Temp", "127");
    refresh();
    assert(find_text(screen, "446") && !find_text(screen, "445"));
    assert(find_text(screen, "Extra data") && find_text(screen, "1256 W"));
    assert(find_text(screen, "2556 W") && !find_text(screen, "127.0 °C"));
    if (argc == 3) {
        screenshot(display, argv[2]);
        lv_obj_scroll_to_view(find_text(screen, "Curve correction"), LV_ANIM_OFF);
        char path[512];
        snprintf(path, sizeof(path), "%s.installation.bmp", argv[2]);
        screenshot(display, path);
    }
    lv_obj_send_event(lv_obj_get_parent(find_text(screen, "Back")), LV_EVENT_CLICKED, NULL);
    assert(!find_text(screen, "Heat pump details"));
    if (argc == 3) {
        char path[512];
        snprintf(path, sizeof(path), "%s.home.bmp", argv[2]);
        screenshot(display, path);
    }
    // Settings must remain usable while background labels update.
    lv_obj_t *gear = lv_obj_get_parent(find_text(screen, LV_SYMBOL_SETTINGS));
    lv_obj_send_event(gear, LV_EVENT_CLICKED, NULL);
    lv_obj_t *input = NULL;
    lv_obj_t *overlay = lv_obj_get_parent(find_text(screen, "HeishaMon IP / hostname"));
    for (uint32_t i = 0; i < lv_obj_get_child_count(overlay); ++i) {
        lv_obj_t *child = lv_obj_get_child(overlay, i);
        if (lv_obj_check_type(child, &lv_textarea_class)) input = child;
    }
    assert(input && !strcmp(lv_textarea_get_text(input), installer_host ? installer_host : ""));
    lv_textarea_set_text(input, "http://heishamon.local/");
    lv_obj_send_event(input, LV_EVENT_FOCUSED, NULL);
    lv_obj_send_event(lv_obj_get_parent(find_text(screen, "Save")), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(lv_textarea_get_text(input), "heishamon.local"));
    panel_settings_snapshot_t settings;
    panel_settings_snapshot(&settings);
    assert(!strcmp(settings.host, "heishamon.local"));
    const char *settings_screenshot = getenv("AQUAREA_SETTINGS_SCREENSHOT");
    if (settings_screenshot && *settings_screenshot) {
        screenshot(display, settings_screenshot);
    }
    panel_settings_init(); // Simulate reading the persisted address at startup.
    panel_settings_snapshot(&settings);
    assert(!strcmp(settings.host, "heishamon.local"));
    lv_textarea_set_text(input, "https://bad.example");
    lv_obj_send_event(lv_obj_get_parent(find_text(screen, "Save")), LV_EVENT_CLICKED, NULL);
    assert(find_text(screen, "Enter an IP address or hostname, optionally with :port"));
    lv_textarea_set_text(input, "");
    lv_obj_send_event(lv_obj_get_parent(find_text(screen, "Save")), LV_EVENT_CLICKED, NULL);
    panel_settings_snapshot(&settings);
    assert(!*settings.host);
    receive("main/Error", "H72");
    receive("main/Main_Outlet_Temp", "35.5");
    refresh();
    assert(find_text(screen, "Settings") && find_text(screen, "35.5"));
    assert(find_text(screen, "Heat pump fault: H72"));
    lv_obj_t *back = lv_obj_get_parent(find_text(screen, "Back to home"));
    lv_obj_send_event(back, LV_EVENT_CLICKED, NULL);
    receive("LWT", "Offline");
    refresh();
    assert(find_text(screen, "MQTT offline"));
    assert(!find_text(screen, "35.5") && !find_text(screen, "46.0"));
    assert(!find_text(screen, "4.0"));
    lv_obj_send_event(details, LV_EVENT_CLICKED, NULL);
    assert(!find_text(screen, "Water temperature"));
    assert(!find_text(screen, "622 h") && !find_text(screen, "446"));
    assert(find_text(screen, "-- h"));
    lv_obj_send_event(lv_obj_get_parent(find_text(screen, "Back")), LV_EVENT_CLICKED, NULL);
    // Reinitializing the GUI must not leave a timer referencing deleted objects.
    panel_gui_start();
    refresh();
    assert(find_text(screen, "MQTT offline"));
    lv_deinit();
    SDL_Quit();
    puts("Live GUI readings, settings, fault, and offline updates passed.");
    return 0;
}
