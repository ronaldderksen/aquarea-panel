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
int main(int argc, char **argv)
{
    assert(argc == 2 || argc == 3);
    int size = atoi(argv[1]);
    assert(SDL_Init(SDL_INIT_VIDEO) == 0);
    lv_init();
    lv_display_t *display = lv_sdl_window_create(size, size);
    assert(panel_heishamon_configure("panasonic_heat_pump", 360000));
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
    assert(find_text(screen, "HeishaMon connected"));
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
        lv_refr_now(display);
        SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ARGB8888);
        assert(surface);
        assert(SDL_RenderReadPixels(lv_sdl_window_get_renderer(display), NULL, SDL_PIXELFORMAT_ARGB8888,
                                    surface->pixels, surface->pitch) == 0);
        assert(SDL_SaveBMP(surface, argv[2]) == 0);
        SDL_FreeSurface(surface);
    }
    lv_obj_send_event(lv_obj_get_parent(find_text(screen, "Back")), LV_EVENT_CLICKED, NULL);
    assert(!find_text(screen, "Heat pump details"));
    // Settings must remain usable while background labels update.
    lv_obj_t *gear = lv_obj_get_parent(find_text(screen, LV_SYMBOL_SETTINGS));
    lv_obj_send_event(gear, LV_EVENT_CLICKED, NULL);
    receive("main/Error", "H72");
    receive("main/Main_Outlet_Temp", "35.5");
    refresh();
    assert(find_text(screen, "Settings") && find_text(screen, "35.5"));
    assert(find_text(screen, "Heat pump fault: H72"));
    lv_obj_t *back = lv_obj_get_parent(find_text(screen, "Back to home"));
    lv_obj_send_event(back, LV_EVENT_CLICKED, NULL);
    receive("LWT", "Offline");
    refresh();
    assert(find_text(screen, "HeishaMon offline"));
    assert(!find_text(screen, "35.5") && !find_text(screen, "46.0"));
    assert(!find_text(screen, "4.0"));
    lv_obj_send_event(details, LV_EVENT_CLICKED, NULL);
    assert(!find_text(screen, "622 h") && !find_text(screen, "446"));
    assert(find_text(screen, "-- h"));
    lv_obj_send_event(lv_obj_get_parent(find_text(screen, "Back")), LV_EVENT_CLICKED, NULL);
    // Reinitializing the GUI must not leave a timer referencing deleted objects.
    panel_gui_start();
    refresh();
    assert(find_text(screen, "HeishaMon offline"));
    lv_deinit();
    SDL_Quit();
    puts("Live GUI readings, settings, fault, and offline updates passed.");
    return 0;
}
