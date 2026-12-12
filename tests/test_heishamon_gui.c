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
#include "panel_control.h"
extern bool panel_master_test_allowed;

/* GUI tests do not run a broker or send pump commands. */
bool panel_mqtt_broker_publish_command(const char *topic, const char *payload,
                                       uint64_t deadline_ms, uint64_t mqtt_generation)
{
    (void)topic; (void)payload; (void)deadline_ms; (void)mqtt_generation;
    assert(!"GUI test must not publish pump commands");
    return false;
}

bool panel_mqtt_broker_publish_target(const char *topic, int tenths)
{
    (void)topic; (void)tenths;
    return true; /* Isolated GUI probe: no actual MQTT connection. */
}

static lv_obj_t *find_text(lv_obj_t *root, const char *text)
{
    if(lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), text)) return root;
    for(uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = find_text(lv_obj_get_child(root, i), text);
        if(found) return found;
    }
    return NULL;
}
static lv_obj_t *find_type(lv_obj_t *root, const lv_obj_class_t *type)
{
    if (lv_obj_check_type(root, type)) return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        lv_obj_t *found = find_type(lv_obj_get_child(root, i), type);
        if (found) return found;
    }
    return NULL;
}
static void assert_visible_controls(lv_obj_t *root, const lv_area_t *screen)
{
    if (lv_obj_get_child_count(root))
        assert(!lv_obj_has_flag(root, LV_OBJ_FLAG_SCROLLABLE));
    if (lv_obj_has_flag(root, LV_OBJ_FLAG_CLICKABLE)) {
        lv_area_t bounds;
        lv_obj_get_coords(root, &bounds);
        assert(bounds.x1 >= screen->x1 && bounds.y1 >= screen->y1);
        assert(bounds.x2 <= screen->x2 && bounds.y2 <= screen->y2);
        lv_obj_t *parent = lv_obj_get_parent(root);
        if (parent) {
            lv_area_t container;
            lv_obj_get_coords(parent, &container);
            assert(bounds.x1 >= container.x1 && bounds.y1 >= container.y1);
            assert(bounds.x2 <= container.x2 && bounds.y2 <= container.y2);
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i)
        assert_visible_controls(lv_obj_get_child(root, i), screen);
}

static void click_text(lv_obj_t *screen, const char *text)
{
    lv_obj_t *found = find_text(screen, text);
    assert(found);
    lv_obj_send_event(lv_obj_get_parent(found), LV_EVENT_CLICKED, NULL);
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
    assert(!find_text(screen, "32.25") && find_text(screen, "ROOM") && find_text(screen, "46.0"));
    assert(!find_text(screen, "32.0 °C") && find_text(screen, "48.0 °C"));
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
            if (settings.fields[PANEL_HM_ZONE_SENSOR].known && settings.http_status == PANEL_HM_LIVE) break;
            SDL_Delay(20);
        }
        assert(settings.fields[PANEL_HM_ZONE_SENSOR].known && settings.fields[PANEL_HM_ZONE_SENSOR].value == 0);
        panel_settings_stop();
        refresh();
        assert(find_text(screen, "Water temperature"));
        assert(find_text(screen, "MQTT connected") && find_text(screen, "HeishaMon connected"));
        assert(!find_text(screen, "CURVE OFFSET") && !find_text(screen, "-5"));
        assert(find_text(screen, "Flow temperature") && find_text(screen, "32.25 °C"));
        receive("main/Z1_Heat_Request_Temp", "-4");
        refresh();
        assert(!find_text(screen, "-4") && find_text(screen, "-4 K"));
        receive("main/Heating_Mode", "1");
        receive("main/Z1_Heat_Request_Temp", "35");
        refresh();
        assert(!find_text(screen, "CURVE OFFSET") && !find_text(screen, "32.25"));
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
    assert(panel_heishamon_receive("sensors/living_room/temperature", "19.6", 4, panel_now_ms()));
    // Settings must remain usable while background labels update.
    lv_obj_t *gear = lv_obj_get_parent(find_text(screen, LV_SYMBOL_SETTINGS));
    lv_obj_send_event(gear, LV_EVENT_CLICKED, NULL);
    lv_obj_t *input = NULL;
    lv_obj_t *overlay = lv_obj_get_parent(find_text(screen, "HeishaMon IP / hostname"));
    for (uint32_t i = 0; i < lv_obj_get_child_count(overlay); ++i) {
        lv_obj_t *child = lv_obj_get_child(overlay, i);
        if (lv_obj_check_type(child, &lv_textarea_class)) input = child;
    }
    lv_obj_t *dropdown = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_count(overlay); ++i) {
        lv_obj_t *child = lv_obj_get_child(overlay, i);
        if (!dropdown && lv_obj_check_type(child, &lv_dropdown_class)) dropdown = child;
    }
    assert(dropdown && strstr(lv_dropdown_get_options(dropdown), "sensors/living_room/temperature"));
    lv_dropdown_set_selected(dropdown, 1);
    assert(panel_heishamon_receive("sensors/bedroom/temperature", "18", 2, panel_now_ms()));
    refresh();
    assert(strstr(lv_dropdown_get_options(dropdown), "sensors/bedroom/temperature"));
    assert(lv_dropdown_get_selected(dropdown) == 1);
    assert(input && !strcmp(lv_textarea_get_text(input), installer_host ? installer_host : ""));
    lv_textarea_set_text(input, "http://heishamon.local/");
    lv_obj_send_event(input, LV_EVENT_FOCUSED, NULL);
    lv_obj_send_event(lv_obj_get_parent(find_text(screen, "Save")), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(lv_textarea_get_text(input), "heishamon.local"));
    panel_settings_snapshot_t settings;
    panel_settings_snapshot(&settings);
    assert(!strcmp(settings.host, "heishamon.local"));
    panel_room_snapshot_t room;
    panel_room_snapshot(panel_now_ms(), &room);
    assert(!strcmp(room.selected, "sensors/living_room/temperature") && room.temperature.known);
    const char *settings_screenshot = getenv("AQUAREA_SETTINGS_SCREENSHOT");
    if (settings_screenshot && *settings_screenshot) {
        screenshot(display, settings_screenshot);
        lv_dropdown_open(dropdown);
        char list_path[512];
        snprintf(list_path, sizeof(list_path), "%s.list.bmp", settings_screenshot);
        screenshot(display, list_path);
        lv_dropdown_close(dropdown);
    }
    panel_settings_init(); // Simulate reading the persisted address at startup.
    panel_settings_snapshot(&settings);
    assert(!strcmp(settings.host, "heishamon.local"));
    panel_room_snapshot(panel_now_ms(), &room);
    assert(!strcmp(room.selected, "sensors/living_room/temperature"));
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
    assert(find_text(screen, "Settings") && !find_text(screen, "Flow 35.50 °C"));
    assert(find_text(screen, "19.6") && find_text(screen, "ROOM"));
    assert(find_text(screen, "Room target") && !find_text(screen, "Water target"));
    assert(find_text(screen, "Heat pump fault: H72"));
    lv_obj_t *back = lv_obj_get_parent(find_text(screen, "Back to home"));
    lv_obj_send_event(back, LV_EVENT_CLICKED, NULL);
    assert(!find_text(screen, "Settings")); // Saved settings leave without a question.
    click_text(screen, "+");
    panel_settings_snapshot(&settings);
    assert(settings.room_target_set && settings.room_target_tenths == 205);
    assert(find_text(screen, "20.5 °C") && !find_text(screen, "Back"));
    click_text(screen, "-");
    assert(find_text(screen, "20.0 °C") && !find_text(screen, "Back"));
    click_text(screen, "CV");
    lv_obj_t *expanded = lv_obj_get_child(screen, lv_obj_get_child_count(screen) - 1);
    assert(find_text(expanded, "Room target") && find_text(expanded, "19.6"));
    assert(!find_text(expanded, "TANK"));
    assert(find_text(expanded, "Room temperature"));
    lv_obj_t *small_cv = lv_obj_get_parent(find_text(screen, "CV"));
    lv_obj_t *small_arc = find_type(small_cv, &lv_arc_class);
    lv_obj_t *large_arc = find_type(expanded, &lv_arc_class);
    assert(small_arc && large_arc);
    assert(find_text(expanded, "Comfort") && find_text(expanded, "Efficiency"));
    assert(find_text(expanded, "Powerful") && find_text(expanded, "Quiet"));
    assert(find_text(expanded, "Curve shift") && find_text(expanded, "Space heating"));
    lv_obj_update_layout(expanded);
    lv_area_t expanded_bounds;
    lv_obj_get_coords(expanded, &expanded_bounds);
    assert_visible_controls(expanded, &expanded_bounds);
    lv_obj_t *adjust = lv_obj_get_parent(find_text(expanded, "+"));
    assert(lv_obj_get_parent(adjust) == lv_obj_get_parent(large_arc));
    lv_area_t arc_bounds, adjust_bounds;
    lv_obj_get_coords(large_arc, &arc_bounds);
    lv_obj_get_coords(adjust, &adjust_bounds);
    assert(adjust_bounds.y1 > arc_bounds.y1 + lv_obj_get_height(large_arc) * 85 / 100);

    assert(lv_obj_has_state(lv_obj_get_parent(find_text(expanded, "Comfort")), LV_STATE_DISABLED));
    assert(lv_arc_get_value(small_arc) == lv_arc_get_value(large_arc));
    assert(lv_arc_get_min_value(small_arc) == lv_arc_get_min_value(large_arc));
    assert(lv_arc_get_max_value(small_arc) == lv_arc_get_max_value(large_arc));
    assert(!find_text(expanded, "Water target") && !find_text(expanded, "35.5"));
    click_text(expanded, "+");
    assert(find_text(expanded, "20.5 °C"));
    assert(!find_text(expanded, "Save") && !find_text(expanded, "Unsaved changes"));
    panel_settings_snapshot(&settings);
    assert(settings.room_target_set && settings.room_target_tenths == 205);
    click_text(expanded, "Back");
    assert(!find_text(screen, "Back") && !find_text(screen, "Unsaved changes"));
    assert(find_text(screen, "20.5 °C"));
    assert(!find_text(screen, "Save"));
    click_text(screen, "CV");
    expanded = lv_obj_get_child(screen, lv_obj_get_child_count(screen) - 1);
    assert(find_text(expanded, "20.5 °C"));
    if (settings_screenshot && *settings_screenshot) {
        char expanded_path[512];
        snprintf(expanded_path, sizeof(expanded_path), "%s.expanded.bmp", settings_screenshot);
        screenshot(display, expanded_path);
    }
    click_text(expanded, "+");
    click_text(expanded, "Back");
    click_text(screen, "CV");
    expanded = lv_obj_get_child(screen, lv_obj_get_child_count(screen) - 1);
    assert(find_text(expanded, "21.0 °C"));
    click_text(expanded, "-");
    click_text(expanded, "Back");
    panel_settings_init();
    panel_settings_snapshot(&settings);
    assert(settings.room_target_set && settings.room_target_tenths == 205);

    if (settings_screenshot && *settings_screenshot) {
        char home_path[512];
        snprintf(home_path, sizeof(home_path), "%s.room.bmp", settings_screenshot);
        screenshot(display, home_path);
    }
    assert(panel_heishamon_receive("sensors/living_room/temperature", "bad", 3, panel_now_ms()));
    refresh();
    assert(find_text(screen, "ROOM") && !find_text(screen, "19.6"));
    assert(!find_text(screen, "Flow 35.50 °C") && !find_text(screen, "35.5")); // No fallback to water temperature.
    assert(panel_heishamon_receive("sensors/living_room/temperature", "19.6", 4, panel_now_ms()));
    lv_obj_send_event(gear, LV_EVENT_CLICKED, NULL);
    overlay = lv_obj_get_parent(find_text(screen, "HeishaMon IP / hostname"));
    input = find_type(overlay, &lv_textarea_class);
    dropdown = find_type(overlay, &lv_dropdown_class);
    assert(input && dropdown);
    lv_textarea_set_text(input, "invalid/host");
    click_text(screen, "Back to home");
    assert(find_text(screen, "Unsaved changes"));
    if (settings_screenshot && *settings_screenshot) {
        char prompt_path[512];
        snprintf(prompt_path, sizeof(prompt_path), "%s.prompt.bmp", settings_screenshot);
        screenshot(display, prompt_path);
    }
    click_text(screen, "Keep editing");
    assert(!find_text(screen, "Unsaved changes"));
    assert(!strcmp(lv_textarea_get_text(input), "invalid/host"));
    click_text(screen, "Back to home");
    click_text(screen, "Save and leave");
    assert(find_text(screen, "Settings") && !find_text(screen, "Unsaved changes"));
    assert(find_text(screen, "Enter an IP address or hostname, optionally with :port"));
    click_text(screen, "Back to home");
    click_text(screen, "Discard changes");
    assert(!find_text(screen, "Settings"));
    panel_settings_snapshot(&settings);
    assert(!*settings.host);
    lv_obj_send_event(gear, LV_EVENT_CLICKED, NULL);
    overlay = lv_obj_get_parent(find_text(screen, "HeishaMon IP / hostname"));
    input = find_type(overlay, &lv_textarea_class);
    dropdown = find_type(overlay, &lv_dropdown_class);
    assert(!*lv_textarea_get_text(input));
    // Reverting an edit is clean; a sensor-only change also needs confirmation.
    lv_textarea_set_text(input, "changed.local");
    lv_textarea_set_text(input, "");
    click_text(screen, "Back to home");
    assert(!find_text(screen, "Settings"));
    lv_obj_send_event(gear, LV_EVENT_CLICKED, NULL);
    overlay = lv_obj_get_parent(find_text(screen, "HeishaMon IP / hostname"));
    dropdown = find_type(overlay, &lv_dropdown_class);
    lv_dropdown_set_selected(dropdown, 0);
    click_text(screen, "Back to home");
    assert(find_text(screen, "Unsaved changes"));
    click_text(screen, "Discard changes");
    panel_room_snapshot(panel_now_ms(), &room);
    assert(!strcmp(room.selected, "sensors/living_room/temperature"));
    lv_obj_send_event(gear, LV_EVENT_CLICKED, NULL);
    overlay = lv_obj_get_parent(find_text(screen, "HeishaMon IP / hostname"));
    input = find_type(overlay, &lv_textarea_class);
    dropdown = find_type(overlay, &lv_dropdown_class);
    lv_textarea_set_text(input, "saved.local");
    lv_dropdown_set_selected(dropdown, 0);
    click_text(screen, "Back to home");
    click_text(screen, "Save and leave");
    assert(!find_text(screen, "Settings"));
    panel_settings_snapshot(&settings);
    panel_room_snapshot(panel_now_ms(), &room);
    assert(!strcmp(settings.host, "saved.local") && !*room.selected);
    lv_obj_send_event(gear, LV_EVENT_CLICKED, NULL);
    click_text(screen, "Back to home");
    assert(!find_text(screen, "Settings"));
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
    // Discover, select and follow an external thermostat target.
    const char *listen = "thermostat/living_room/target_temperature";
    assert(panel_heishamon_receive(listen, "21.6", 4, panel_now_ms()));
    assert(panel_heishamon_receive("thermostat/bedroom/target_temperature", "18", 2, panel_now_ms()));
    gear = lv_obj_get_parent(find_text(screen, LV_SYMBOL_SETTINGS));
    lv_obj_send_event(gear, LV_EVENT_CLICKED, NULL);
    overlay = lv_obj_get_parent(find_text(screen, "Room target topic"));
    lv_obj_t *listen_dropdown = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_count(overlay); ++i) {
        lv_obj_t *child = lv_obj_get_child(overlay, i);
        if (lv_obj_check_type(child, &lv_dropdown_class) &&
            strstr(lv_dropdown_get_options(child), listen)) listen_dropdown = child;
    }
    assert(listen_dropdown);
    lv_dropdown_set_selected(listen_dropdown, 1);
    click_text(screen, "Back to home");
    assert(find_text(screen, "Unsaved changes"));
    click_text(screen, "Keep editing");
    click_text(screen, "Save");
    panel_target_snapshot(&room);
    assert(!strcmp(room.selected, listen));
    if (settings_screenshot && *settings_screenshot) screenshot(display, settings_screenshot);
    click_text(screen, "Back to home");
    refresh();
    assert(find_text(screen, "21.6 °C"));
    click_text(screen, "CV");
    expanded = lv_obj_get_child(screen, lv_obj_get_child_count(screen) - 1);
    assert(find_text(expanded, "21.6 °C"));
    assert(panel_heishamon_receive(listen, "22.5", 4, panel_now_ms()));
    refresh();
    assert(find_text(expanded, "22.5 °C"));
    click_text(expanded, "+");
    assert(panel_heishamon_receive(listen, "23.5", 4, panel_now_ms()));
    refresh();
    assert(find_text(expanded, "23.5 °C"));
    assert(!find_text(expanded, "Unsaved changes"));
    click_text(expanded, "Back");
    assert(panel_heishamon_receive(listen, "24", 2, panel_now_ms()));
    refresh();
    assert(find_text(screen, "24.0 °C"));
    assert(panel_heishamon_receive(listen, "bad", 3, panel_now_ms()));
    refresh();
    assert(!find_text(screen, "24.0 °C"));
    panel_settings_init();
    panel_target_snapshot(&room);
    assert(!strcmp(room.selected, listen));
    assert(panel_settings_save_target_topic(""));
    assert(panel_heishamon_receive(listen, "25", 2, panel_now_ms()));
    refresh();
    assert(find_text(screen, "23.0 °C") && !find_text(screen, "25.0 °C"));
    // A valid automatic setup is visible; manual CV switches cannot fight it.
    receive("LWT", "Online");
    receive("main/Operating_Mode_State", "4");
    receive("main/Heatpump_State", "1");
    receive("main/Defrosting_State", "0");
    receive("main/Error", "No error");
    assert(panel_room_select("sensors/automatic/temperature"));
    assert(panel_heishamon_receive("sensors/automatic/temperature", "19", 2, panel_now_ms()));
    assert(panel_settings_save_room_target(190));
    panel_control_broker_tick(); // Equality: the publish stub must never be reached.
    refresh();
    assert(find_text(screen, "Room target / Auto"));
    click_text(screen, "CV");
    expanded = lv_obj_get_child(screen, lv_obj_get_child_count(screen) - 1);
    assert(find_text(expanded, "Space heating / Auto"));
    lv_obj_t *heating_card = lv_obj_get_parent(find_text(expanded, "Space heating / Auto"));
    unsigned heating_buttons = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(heating_card); ++i) {
        lv_obj_t *child = lv_obj_get_child(heating_card, i);
        if (lv_obj_check_type(child, &lv_obj_class) && (find_text(child, "On") || find_text(child, "Off"))) {
            assert(lv_obj_has_state(child, LV_STATE_DISABLED));
            ++heating_buttons;
        }
    }
    assert(heating_buttons == 2);
    assert(!lv_obj_has_state(lv_obj_get_parent(find_text(expanded, "+")), LV_STATE_DISABLED));
    if (settings_screenshot && *settings_screenshot) {
        char automatic_path[512];
        snprintf(automatic_path, sizeof(automatic_path), "%s.auto.bmp", settings_screenshot);
        screenshot(display, automatic_path);
    }
    receive("main/Z1_Sensor_Settings", "0");
    receive("main/Heating_Mode", "0");
    receive("main/Z1_Heat_Request_Temp", "-4");
    refresh();
    click_text(expanded, "+1 K");
    assert(!lv_obj_has_state(lv_obj_get_parent(find_text(expanded, "+1 K")), LV_STATE_DISABLED));
    assert(!lv_obj_has_state(lv_obj_get_parent(find_text(expanded, "-1 K")), LV_STATE_DISABLED));
    click_text(expanded, "+1 K");
    assert(find_text(expanded, "-4 K / set -2 K"));
    for (int i = 0; i < 7; ++i) click_text(expanded, "+1 K");
    assert(find_text(expanded, "-4 K / set +5 K"));
    assert(lv_obj_has_state(lv_obj_get_parent(find_text(expanded, "+1 K")), LV_STATE_DISABLED));
    assert(!lv_obj_has_state(lv_obj_get_parent(find_text(expanded, "-1 K")), LV_STATE_DISABLED));
    panel_control_broker_stopped();
    lv_obj_t *settings_symbol = find_text(screen, LV_SYMBOL_SETTINGS);
    assert(lv_color_eq(lv_obj_get_style_text_color(settings_symbol, 0), lv_color_hex(0xF3AF73)));
    panel_master_test_allowed = false;
    panel_control_broker_tick();
    refresh();
    assert(lv_color_eq(lv_obj_get_style_text_color(settings_symbol, 0), lv_color_hex(0xF0F5F5)));
    assert(find_text(expanded, "CV follower"));
    for (uint32_t i = 0; i < lv_obj_get_child_count(heating_card); ++i) {
        lv_obj_t *child = lv_obj_get_child(heating_card, i);
        if (lv_obj_check_type(child, &lv_obj_class) && (find_text(child, "On") || find_text(child, "Off")))
            assert(lv_obj_has_state(child, LV_STATE_DISABLED));
    }
    assert(!lv_obj_has_state(lv_obj_get_parent(find_text(expanded, "+1 K")), LV_STATE_DISABLED));
    click_text(expanded, "Back");
    click_text(screen, LV_SYMBOL_SETTINGS);
    click_text(screen, "MQTT");
    lv_obj_t *mqtt_page = lv_obj_get_parent(find_text(screen, "MQTT settings"));
    lv_obj_t *mqtt_dropdown = find_type(mqtt_page, &lv_dropdown_class);
    lv_obj_t *mqtt_input = find_type(mqtt_page, &lv_textarea_class);
    assert(mqtt_dropdown && mqtt_input && lv_obj_has_flag(mqtt_input, LV_OBJ_FLAG_HIDDEN));
    lv_dropdown_set_selected(mqtt_dropdown, 1);
    lv_obj_send_event(mqtt_dropdown, LV_EVENT_VALUE_CHANGED, NULL);
    assert(!lv_obj_has_flag(mqtt_input, LV_OBJ_FLAG_HIDDEN));
    click_text(mqtt_page, "Save");
    assert(find_text(mqtt_page, "Enter a broker IP address or hostname, optionally with :port"));
    panel_settings_snapshot(&settings);
    assert(!settings.mqtt_external);
    lv_textarea_set_text(mqtt_input, "localhost:41383");
    click_text(mqtt_page, "Save");
    panel_settings_snapshot(&settings);
    assert(settings.mqtt_external && !strcmp(settings.mqtt_address, "localhost:41383"));
    if (settings_screenshot && *settings_screenshot) {
        char mqtt_path[512];
        snprintf(mqtt_path, sizeof(mqtt_path), "%s.mqtt.bmp", settings_screenshot);
        screenshot(display, mqtt_path);
    }
    lv_dropdown_set_selected(mqtt_dropdown, 0);
    lv_obj_send_event(mqtt_dropdown, LV_EVENT_VALUE_CHANGED, NULL);
    click_text(mqtt_page, "Back to settings");
    assert(find_text(mqtt_page, "Unsaved changes"));
    click_text(mqtt_page, "Discard changes");
    assert(!find_text(screen, "MQTT settings"));
    click_text(screen, "MQTT");
    mqtt_page = lv_obj_get_parent(find_text(screen, "MQTT settings"));
    mqtt_dropdown = find_type(mqtt_page, &lv_dropdown_class);
    assert(lv_dropdown_get_selected(mqtt_dropdown) == 1);
    mqtt_input = find_type(mqtt_page, &lv_textarea_class);
    lv_textarea_set_text(mqtt_input, "invalid/path");
    lv_dropdown_set_selected(mqtt_dropdown, 0);
    lv_obj_send_event(mqtt_dropdown, LV_EVENT_VALUE_CHANGED, NULL);
    click_text(mqtt_page, "Save");
    panel_settings_snapshot(&settings);
    assert(!settings.mqtt_external);
    click_text(mqtt_page, "Back to settings");
    assert(!find_text(screen, "MQTT settings"));
    lv_deinit();
    SDL_Quit();
    puts("Live GUI readings, settings, fault, and offline updates passed.");
    return 0;
}
