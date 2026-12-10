#ifndef ESP_PLATFORM
#define _POSIX_C_SOURCE 200809L
#endif
#include "panel_gui.h"
#include "lvgl.h"
#include "panel_heishamon.h"
#include "panel_time.h"
#include <stdio.h>
#include <inttypes.h>
#include <string.h>

/* All dimensions use a 720 px design grid; the S3 scales it to 480 px. */
static int32_t screen_size;
static bool compact;
static lv_obj_t *settings_overlay, *details_overlay, *details_status;
static lv_obj_t *detail_values[13];
static void refresh(lv_timer_t *timer);
static lv_timer_t *refresh_timer;
static struct {
    lv_obj_t *current, *target, *status, *arc;
} thermostats[2];
static lv_obj_t *metric_values[3], *connection_label, *connection_dot;
static lv_obj_t *compressor_label, *power_label;

#define BG       0x0C161C
#define CARD     0x15242D
#define BORDER   0x263943
#define TEXT     0xF0F5F5
#define MUTED    0x91A7B2
#define HEAT     0xF3AF73
#define WATER    0x7BCEDB

static int32_t px(int32_t value)
{
    return value * screen_size / 720;
}

static const lv_font_t *small_font(void)
{
    return compact ? &lv_font_montserrat_12 : &lv_font_montserrat_16;
}

static const lv_font_t *body_font(void)
{
    return compact ? &lv_font_montserrat_14 : &lv_font_montserrat_20;
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h,
                     uint32_t color, int radius)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, px(x), px(y));
    lv_obj_set_size(obj, px(w), px(h));
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, px(radius), 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, int x, int y,
                       const lv_font_t *font, uint32_t color)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_label_set_text(obj, text);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_obj_set_pos(obj, px(x), px(y));
    return obj;
}

static lv_obj_t *centered(lv_obj_t *parent, const char *text, int y,
                     const lv_font_t *font, uint32_t color)
{
    lv_obj_t *obj = label(parent, text, 0, y, font, color);
    lv_obj_set_width(obj, lv_pct(100));
    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
    return obj;
}

static void close_settings(lv_event_t *event)
{
    (void)event;
    if(settings_overlay != NULL) {
        lv_obj_delete(settings_overlay);
        settings_overlay = NULL;
    }
}

static void open_settings(lv_event_t *event)
{
    (void)event;
    if(settings_overlay != NULL || details_overlay != NULL) return;
    settings_overlay = box(lv_screen_active(), 0, 0, 720, 720, BG, 0);
    lv_obj_set_style_bg_opa(settings_overlay, LV_OPA_80, 0);
    lv_obj_add_flag(settings_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *panel = box(settings_overlay, 44, 142, 632, 436, CARD, 26);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(BORDER), 0);
    label(panel, "Settings", 30, 30,
          compact ? &lv_font_montserrat_24 : &lv_font_montserrat_32, TEXT);
    lv_obj_t *description = label(panel,
        "Your panel, your preferences.\nConfiguration will be available here.",
        30, 92, body_font(), MUTED);
    lv_obj_set_width(description, px(570));
    label(panel, "Network & HeishaMon", 30, 182, body_font(), TEXT);
    label(panel, "Display & brightness", 30, 228, body_font(), TEXT);
    label(panel, "System information", 30, 274, body_font(), TEXT);
    lv_obj_t *button = box(panel, 30, 346, 572, 58, BORDER, 14);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x35505D), LV_STATE_PRESSED);
    lv_obj_add_event_cb(button, close_settings, LV_EVENT_CLICKED, NULL);
    lv_obj_t *text = label(button, "Back to home", 0, 0, body_font(), TEXT);
    lv_obj_center(text);
}

static void close_details(lv_event_t *event)
{
    (void)event;
    if (details_overlay) {
        lv_obj_delete(details_overlay);
        details_overlay = NULL;
        details_status = NULL;
        memset(detail_values, 0, sizeof(detail_values));
    }
}

static void open_details(lv_event_t *event)
{
    (void)event;
    if (details_overlay || settings_overlay) return;
    details_overlay = box(lv_screen_active(), 0, 0, 720, 720, BG, 0);
    lv_obj_add_flag(details_overlay, LV_OBJ_FLAG_CLICKABLE);
    label(details_overlay, "Heat pump details", 32, 38,
          compact ? &lv_font_montserrat_24 : &lv_font_montserrat_32, TEXT);
    details_status = label(details_overlay, "", 32, 88, small_font(), MUTED);
    lv_obj_t *back = box(details_overlay, 568, 30, 120, 52, CARD, 14);
    lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(back, close_details, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_text = label(back, "Back", 0, 0, body_font(), TEXT);
    lv_obj_center(back_text);
    lv_obj_t *content = box(details_overlay, 32, 130, 656, 552, CARD, 20);
    lv_obj_add_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(content, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_ACTIVE);
    const char *names[] = {
        "Operating hours", "Heat pump starts", "CV backup heater", "Tank backup heater",
        "Return temperature", "Delta T (flow - return)", "Water pressure", "Controller sensor",
        "Heating control", "Curve correction", "Power source", "Electrical power", "Thermal power",
    };
    label(content, "Counters", 22, 18, body_font(), WATER);
    for (int i = 0; i < 13; ++i) {
        int y = i < 4 ? 56 + i * 52 : 314 + (i - 4) * 52;
        if (i == 4) label(content, "Readings", 22, 274, body_font(), WATER);
        lv_obj_t *name = label(content, names[i], 22, y, body_font(), MUTED);
        lv_obj_set_width(name, px(330));
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        detail_values[i] = label(content, "--", 360, y, body_font(), TEXT);
        lv_obj_set_width(detail_values[i], px(270));
        lv_obj_set_style_text_align(detail_values[i], LV_TEXT_ALIGN_RIGHT, 0);
        box(content, 22, y + 40, 610, 1, BORDER, 0);
    }
    refresh(NULL);
}

static void equipment_icon(lv_obj_t *parent, bool tank, uint32_t accent)
{
    lv_obj_t *badge = box(parent, 22, 22, 46, 46, tank ? 0x203D47 : 0x3C332E, 14);
    if(tank) {
        lv_obj_t *outline = box(badge, 13, 8, 20, 30, 0x203D47, 7);
        lv_obj_set_style_border_width(outline, px(2), 0);
        lv_obj_set_style_border_color(outline, lv_color_hex(accent), 0);
        box(badge, 18, 19, 10, 2, accent, 1);
        box(badge, 18, 25, 10, 2, accent, 1);
    }
    else {
        for(int i = 0; i < 4; ++i) box(badge, 10 + i * 7, 12, 4, 23, accent, 2);
        box(badge, 10, 17, 25, 2, accent, 1);
        box(badge, 10, 28, 25, 2, accent, 1);
    }
}

static void thermostat(lv_obj_t *parent, int x, bool tank)
{
    uint32_t accent = tank ? WATER : HEAT;
    lv_obj_t *card = box(parent, x, 178, 318, 376, CARD, 26);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(BORDER), 0);
    equipment_icon(card, tank, accent);
    label(card, tank ? "TANK" : "CV", 82, 22,
          compact ? &lv_font_montserrat_20 : &lv_font_montserrat_26, TEXT);
    label(card, tank ? "Hot water" : "Space heating", 82, 55, small_font(), MUTED);

    /* Read-only temperature indication; this arc never sends a setpoint. */
    lv_obj_t *arc = lv_arc_create(card);
    lv_obj_remove_style_all(arc);
    lv_obj_set_pos(arc, px(42), px(94));
    lv_obj_set_size(arc, px(234), px(234));
    lv_arc_set_rotation(arc, 135);
    lv_arc_set_bg_angles(arc, 0, 270);
    lv_arc_set_range(arc, 0, 1000);
    lv_arc_set_value(arc, 0);
    lv_obj_set_style_arc_color(arc, lv_color_hex(accent), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, px(10), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    thermostats[tank].arc = arc;
    lv_obj_set_style_arc_color(arc, lv_color_hex(tank ? 0x2C4954 : 0x4A3F37), LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, px(10), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_SCROLLABLE);
    centered(card, tank ? "WATER" : "FLOW", 140, small_font(), accent);
    thermostats[tank].current = centered(card, "--", 164,
             compact ? &lv_font_montserrat_32 : &lv_font_montserrat_48, TEXT);
    centered(card, "°C", 224, body_font(), MUTED);
    thermostats[tank].status = centered(card, "Awaiting data", 272, small_font(), MUTED);

    box(card, 22, 324, 274, 1, BORDER, 0);
    label(card, "Target", 24, 342, small_font(), MUTED);
    lv_obj_t *target = label(card, "-- °C", 0, 342, body_font(), TEXT);
    lv_obj_align(target, LV_ALIGN_TOP_RIGHT, -px(24), px(338));
    thermostats[tank].target = target;
}

static void set_text(lv_obj_t *object, const char *text)
{
    if (strcmp(lv_label_get_text(object), text)) lv_label_set_text(object, text);
}

static void format_reading(char *text, size_t size, panel_hm_reading_t reading,
                           const char *unit, unsigned decimals)
{
    if (!reading.known) snprintf(text, size, "--%s", unit);
    else snprintf(text, size, "%.*f%s", (int)decimals, (double)reading.value, unit);
}

static void refresh_details(const panel_hm_snapshot_t *state)
{
    if (!details_overlay) return;
    char text[64];
    for (int i = 0; i < PANEL_HM_COUNTER_COUNT; ++i) {
        const panel_hm_counter_reading_t *counter = &state->counters[i];
        const char *unit = i == PANEL_HM_STARTS ? "" : " h";
        if (counter->known) snprintf(text, sizeof(text), "%" PRIu32 "%s", counter->value, unit);
        else snprintf(text, sizeof(text), "--%s", unit);
        set_text(detail_values[i], text);
    }
    format_reading(text, sizeof(text), state->fields[PANEL_HM_RETURN_TEMP], " °C", 2);
    set_text(detail_values[4], text);
    format_reading(text, sizeof(text), state->delta_t, " °C", 2);
    set_text(detail_values[5], text);
    format_reading(text, sizeof(text), state->fields[PANEL_HM_WATER_PRESSURE], " bar", 2);
    set_text(detail_values[6], text);
    format_reading(text, sizeof(text), state->fields[PANEL_HM_CONTROLLER_TEMP], " °C", 1);
    set_text(detail_values[7], text);
    panel_hm_reading_t heating = state->fields[PANEL_HM_HEATING_MODE];
    set_text(detail_values[8], !heating.known ? "--" : heating.value == 0 ? "Weather curve" : "Direct water");
    format_reading(text, sizeof(text), state->curve_correction, " K", 0);
    set_text(detail_values[9], text);
    set_text(detail_values[10], state->power_source == PANEL_HM_POWER_EXTRA ? "Extra data" :
        state->power_source == PANEL_HM_POWER_LEGACY ? "Legacy data" : "--");
    format_reading(text, sizeof(text), state->electrical_power, " W", 0);
    set_text(detail_values[11], text);
    format_reading(text, sizeof(text), state->thermal_power, " W", 0);
    set_text(detail_values[12], text);
}

static const char *operating_status(const panel_hm_snapshot_t *state, bool tank, bool known)
{
    if (state->status == PANEL_HM_UNAVAILABLE) return "MQTT unavailable";
    if (state->status == PANEL_HM_OFFLINE) return "Offline";
    if (state->status == PANEL_HM_STALE) return "Stale data";
    if (!known) return "Awaiting data";
    if (state->error_known && strcmp(state->error, "No error")) return "Heat pump fault";
    const panel_hm_reading_t *field = state->fields;
    if (field[PANEL_HM_DEFROST].known && field[PANEL_HM_DEFROST].value == 1) return tank ? "Paused" : "Defrosting";
    if (field[PANEL_HM_POWER_STATE].known && field[PANEL_HM_POWER_STATE].value == 0) return "Standby";
    if (!field[PANEL_HM_COMPRESSOR].known || !field[PANEL_HM_VALVE].known ||
        !field[PANEL_HM_POWER_STATE].known || !field[PANEL_HM_MODE].known) return "Status unknown";
    if (field[PANEL_HM_COMPRESSOR].value == 0) return "Idle";
    if (tank) return field[PANEL_HM_VALVE].value == 1 ? "Heating water" : "Ready";
    if (field[PANEL_HM_VALVE].value == 1) return "Paused";
    int mode = (int)field[PANEL_HM_MODE].value;
    if (mode == 3) return "DHW only";
    return mode == 1 || mode == 5 || mode == 7 || mode == 8 ? "Cooling" : "Heating";
}

static void refresh(lv_timer_t *timer)
{
    (void)timer;
    panel_hm_snapshot_t state;
    panel_heishamon_snapshot(panel_now_ms(), &state);
    const panel_hm_reading_t *field = state.fields;
    char text[80];
    panel_hm_reading_t cv_target = field[PANEL_HM_ZONE_TARGET];
    if (!cv_target.known && field[PANEL_HM_VALVE].known && field[PANEL_HM_VALVE].value == 0)
        cv_target = field[PANEL_HM_FLOW_TARGET];
    for (int tank = 0; tank < 2; ++tank) {
        panel_hm_reading_t current = field[tank ? PANEL_HM_TANK_TEMP : PANEL_HM_FLOW_TEMP];
        format_reading(text, sizeof(text), current, "", 2);
        if (current.known) {
            size_t length = strlen(text);
            while (length > 2 && text[length - 1] == '0' && text[length - 2] != '.') text[--length] = '\0';
        }
        set_text(thermostats[tank].current, text);
        format_reading(text, sizeof(text), tank ? field[PANEL_HM_TANK_TARGET] : cv_target, " °C", 1);
        set_text(thermostats[tank].target, text);
        set_text(thermostats[tank].status, operating_status(&state, tank, current.known));
        lv_obj_set_style_arc_opa(thermostats[tank].arc, current.known ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_INDICATOR);
        int value = current.known ? (int)(current.value * 10) : 0;
        lv_arc_set_value(thermostats[tank].arc, value < 0 ? 0 : value > 1000 ? 1000 : value);
    }
    format_reading(text, sizeof(text), field[PANEL_HM_OUTDOOR_TEMP], " °C", 1);
    set_text(metric_values[0], text);
    format_reading(text, sizeof(text), field[PANEL_HM_FLOW_RATE], " l/min", 1);
    set_text(metric_values[1], text);
    if (state.cop_known) snprintf(text, sizeof(text), "%.1f", (double)state.cop);
    else snprintf(text, sizeof(text), "--");
    set_text(metric_values[2], text);
    char frequency[24], input[24], output[24];
    format_reading(frequency, sizeof(frequency), field[PANEL_HM_COMPRESSOR], " Hz", 0);
    snprintf(text, sizeof(text), "Compressor %s", frequency);
    set_text(compressor_label, text);
    format_reading(input, sizeof(input), state.electrical_power, " W", 0);
    format_reading(output, sizeof(output), state.thermal_power, " W", 0);
    snprintf(text, sizeof(text), "In %s / Out %s", input, output);
    set_text(power_label, text);
    uint32_t color = MUTED;
    if (state.status == PANEL_HM_LIVE) {
        if (state.error_known && strcmp(state.error, "No error")) {
            snprintf(text, sizeof(text), "Heat pump fault: %s", state.error);
            color = 0xF18B86;
        } else {
            snprintf(text, sizeof(text), "HeishaMon connected");
            color = 0x9DDFBC;
        }
    } else if (state.status == PANEL_HM_OFFLINE) snprintf(text, sizeof(text), "HeishaMon offline");
    else if (state.status == PANEL_HM_STALE) { snprintf(text, sizeof(text), "HeishaMon data is stale"); color = HEAT; }
    else if (state.status == PANEL_HM_UNAVAILABLE) snprintf(text, sizeof(text), "MQTT broker unavailable");
    else snprintf(text, sizeof(text), "Waiting for HeishaMon");
    set_text(connection_label, text);
    lv_obj_set_style_bg_color(connection_dot, lv_color_hex(color), 0);
    lv_obj_set_style_text_color(connection_label, lv_color_hex(color), 0);
    if (details_status) {
        set_text(details_status, text);
        lv_obj_set_style_text_color(details_status, lv_color_hex(color), 0);
    }
    refresh_details(&state);
}

static void screen_deleted(lv_event_t *event)
{
    (void)event;
    if (refresh_timer) { lv_timer_delete(refresh_timer); refresh_timer = NULL; }
    settings_overlay = NULL;
    details_overlay = NULL;
    details_status = NULL;
}

void panel_gui_start(void)
{
    if (refresh_timer) { lv_timer_delete(refresh_timer); refresh_timer = NULL; }
    screen_size = lv_display_get_horizontal_resolution(lv_display_get_default());
    compact = screen_size < 600;
    settings_overlay = NULL;
    details_overlay = NULL;
    details_status = NULL;
    lv_obj_t *screen = lv_screen_active();
    lv_obj_clean(screen);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(screen, lv_color_hex(BG), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(screen, body_font(), 0);

    label(screen, "A Q U A R E A", 32, 62,
          compact ? &lv_font_montserrat_20 : &lv_font_montserrat_26, WATER);
    lv_obj_t *details = box(screen, 540, 52, 68, 60, CARD, 18);
    lv_obj_add_flag(details, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(details, lv_color_hex(BORDER), LV_STATE_PRESSED);
    lv_obj_add_event_cb(details, open_details, LV_EVENT_CLICKED, NULL);
    lv_obj_t *list = label(details, LV_SYMBOL_LIST, 0, 0,
                          compact ? &lv_font_montserrat_20 : &lv_font_montserrat_26, TEXT);
    lv_obj_center(list);
    lv_obj_t *settings = box(screen, 620, 52, 68, 60, CARD, 18);
    lv_obj_add_flag(settings, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(settings, lv_color_hex(BORDER), LV_STATE_PRESSED);
    lv_obj_add_event_cb(settings, open_settings, LV_EVENT_CLICKED, NULL);
    lv_obj_t *gear = label(settings, LV_SYMBOL_SETTINGS, 0, 0,
                          compact ? &lv_font_montserrat_20 : &lv_font_montserrat_26, TEXT);
    lv_obj_center(gear);

    compressor_label = label(screen, "Compressor -- Hz", 32, 130, small_font(), MUTED);
    power_label = label(screen, "In -- W / Out -- W", 370, 130, small_font(), MUTED);
    thermostat(screen, 32, false);
    thermostat(screen, 370, true);

    lv_obj_t *readings = box(screen, 32, 574, 656, 82, CARD, 20);
    const char *names[] = {"OUTDOOR", "WATER FLOW", "COP"};
    const char *values[] = {"-- °C", "-- l/min", "--"};
    for(int i = 0; i < 3; ++i) {
        int x = 22 + i * 219;
        label(readings, names[i], x, 14, small_font(), MUTED);
        metric_values[i] = label(readings, values[i], x, 40, body_font(), TEXT);
        if(i > 0) box(readings, i * 219, 18, 1, 46, BORDER, 0);
    }
    connection_dot = box(screen, 34, 684, 8, 8, MUTED, 4);
    connection_label = label(screen, "Waiting for HeishaMon", 54, 676, small_font(), MUTED);
    refresh(NULL);
    refresh_timer = lv_timer_create(refresh, 1000, NULL);
    lv_obj_add_event_cb(screen, screen_deleted, LV_EVENT_DELETE, NULL);
}
