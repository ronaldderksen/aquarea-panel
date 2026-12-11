#ifndef ESP_PLATFORM
#define _POSIX_C_SOURCE 200809L
#endif
#include "panel_gui.h"
#include "lvgl.h"
#include "panel_heishamon.h"
#include "panel_time.h"
#include "panel_settings.h"
#include <stdio.h>
#include <inttypes.h>
#include <math.h>
#include <string.h>

/* All dimensions use a 720 px design grid; the S3 scales it to 480 px. */
static int32_t screen_size;
static bool compact;
static lv_obj_t *settings_overlay, *details_overlay, *details_status;
static lv_obj_t *detail_values[16];
static void refresh(lv_timer_t *timer);
static const char *zone_sensor_name(const panel_hm_snapshot_t *state);
static lv_timer_t *refresh_timer;
static struct {
    lv_obj_t *current, *target, *status, *arc, *subtitle, *reading, *unit;
    lv_obj_t *target_caption;
} thermostats[2];
static lv_obj_t *metric_values[3], *connection_label[2], *connection_dot[2], *fault_label;
static lv_obj_t *compressor_label, *power_label;
static lv_obj_t *settings_host, *settings_message, *settings_keyboard, *settings_sensor, *settings_target;
static lv_obj_t *settings_confirm;
static lv_obj_t *cv_overlay, *cv_current, *cv_reading, *cv_unit, *cv_arc;
static lv_obj_t *cv_target_label, *cv_message, *cv_confirm;
static int cv_draft, cv_initial;
static char sensor_options[PANEL_ROOM_SENSOR_MAX + 2][PANEL_ROOM_TOPIC_MAX + 1];
static size_t sensor_option_count;
static char target_options[PANEL_ROOM_SENSOR_MAX + 2][PANEL_ROOM_TOPIC_MAX + 1];
static size_t target_option_count;
/* GUI-thread scratch buffers keep discovery off the firmware task stack. */
static panel_room_snapshot_t room_view, target_view;

static void refresh_topic_options(lv_obj_t *dropdown, const panel_room_snapshot_t *view,
                                  char entries[][PANEL_ROOM_TOPIC_MAX + 1], size_t *count)
{
    if (!dropdown || lv_dropdown_is_open(dropdown)) return;
    char pending[PANEL_ROOM_TOPIC_MAX + 1] = "";
    if ((*count)) {
        unsigned selected = lv_dropdown_get_selected(dropdown);
        if (selected < (*count)) strcpy(pending, entries[selected]);
    } else strcpy(pending, view->selected);
    static char options[(PANEL_ROOM_SENSOR_MAX + 2) * (PANEL_ROOM_TOPIC_MAX + 2)];
    strcpy(options, "None");
    (*count) = 1;
    entries[0][0] = 0;
    for (size_t i = 0; i < view->count; ++i) {
        strcpy(entries[(*count)++], view->sensors[i].topic);
        strcat(options, "\n"); strcat(options, view->sensors[i].topic);
    }
    unsigned selected = 0;
    for (size_t i = 1; i < (*count); ++i)
        if (!strcmp(pending, entries[i])) selected = (unsigned)i;
    if (*pending && !selected) {
        selected = (unsigned)(*count);
        strcpy(entries[(*count)++], pending);
        strcat(options, "\n"); strcat(options, pending);
    }
    if (strcmp(lv_dropdown_get_options(dropdown), options)) lv_dropdown_set_options(dropdown, options);
    lv_dropdown_set_selected(dropdown, selected);
}

static void refresh_sensor_options(void)
{
    panel_room_snapshot(panel_now_ms(), &room_view);
    panel_target_snapshot(&target_view);
    refresh_topic_options(settings_sensor, &room_view, sensor_options, &sensor_option_count);
    refresh_topic_options(settings_target, &target_view, target_options, &target_option_count);
}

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

static bool save_cv_target(void)
{
    if (!panel_settings_save_room_target(cv_draft)) {
        lv_label_set_text(cv_message, "Cannot save room target; try again");
        return false;
    }
    cv_initial = cv_draft;
    lv_label_set_text(cv_message, "Saved on this panel");
    return true;
}

static void cv_close(lv_event_t *event)
{
    (void)event;
    if (cv_overlay) lv_obj_delete(cv_overlay);
    cv_overlay = cv_current = cv_reading = cv_unit = cv_arc = NULL;
    cv_target_label = cv_message = cv_confirm = NULL;
}

static void cv_save(lv_event_t *event)
{
    if (save_cv_target()) cv_close(event);
}

static void cv_keep_editing(lv_event_t *event)
{
    (void)event;
    if (cv_confirm) lv_obj_delete(cv_confirm);
    cv_confirm = NULL;
}

static void cv_save_leave(lv_event_t *event)
{
    cv_keep_editing(event);
    if (save_cv_target()) cv_close(NULL);
}

static void cv_back(lv_event_t *event)
{
    (void)event;
    if (cv_confirm) return;
    if (cv_draft == cv_initial) { cv_close(NULL); return; }
    cv_confirm = box(cv_overlay, 0, 0, 720, 720, BG, 0);
    lv_obj_add_flag(cv_confirm, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *dialog = box(cv_confirm, 48, 172, 624, 386, CARD, 20);
    label(dialog, "Unsaved changes", 24, 24, body_font(), TEXT);
    label(dialog, "Save your room target before leaving?", 24, 66, small_font(), MUTED);
    const char *names[] = {"Save and leave", "Discard changes", "Keep editing"};
    lv_event_cb_t callbacks[] = {cv_save_leave, cv_close, cv_keep_editing};
    for (int i = 0; i < 3; ++i) {
        lv_obj_t *button = box(dialog, 24, 118 + i * 82, 576, 64, BORDER, 14);
        lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(button, callbacks[i], LV_EVENT_CLICKED, NULL);
        lv_obj_center(label(button, names[i], 0, 0, body_font(), TEXT));
    }
}

static void cv_adjust(lv_event_t *event)
{
    int step = (int)(intptr_t)lv_event_get_user_data(event);
    int next = cv_draft + step;
    if (next < PANEL_ROOM_TARGET_MIN || next > PANEL_ROOM_TARGET_MAX) return;
    cv_draft = next;
    char text[32];
    snprintf(text, sizeof(text), "%.1f °C", cv_draft / 10.0);
    lv_label_set_text(cv_target_label, text);
    lv_label_set_text(cv_message, cv_draft == cv_initial ? "" : "Unsaved changes");
}

static void open_cv(lv_event_t *event)
{
    (void)event;
    if (cv_overlay || settings_overlay || details_overlay) return;
    panel_settings_snapshot_t settings;
    panel_settings_snapshot(&settings);
    panel_target_snapshot(&target_view);
    bool known = *target_view.selected ? target_view.temperature.known : settings.room_target_set;
    int effective = *target_view.selected ? (int)lroundf(target_view.temperature.value * 10) : settings.room_target_tenths;
    cv_initial = cv_draft = known ? effective : 200;
    cv_overlay = box(lv_screen_active(), 0, 0, 720, 720, BG, 0);
    lv_obj_add_flag(cv_overlay, LV_OBJ_FLAG_CLICKABLE);
    label(cv_overlay, "CV", 32, 38, compact ? &lv_font_montserrat_24 : &lv_font_montserrat_32, HEAT);
    lv_obj_t *back = box(cv_overlay, 568, 30, 120, 58, CARD, 14);
    lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(back, cv_back, LV_EVENT_CLICKED, NULL);
    lv_obj_center(label(back, "Back", 0, 0, body_font(), TEXT));
    lv_obj_t *card = box(cv_overlay, 32, 130, 656, 472, CARD, 26);
    cv_arc = lv_arc_create(card);
    lv_obj_set_pos(cv_arc, px(20), px(70));
    lv_obj_set_size(cv_arc, px(320), px(320));
    lv_arc_set_rotation(cv_arc, 135);
    lv_arc_set_bg_angles(cv_arc, 0, 270);
    lv_obj_set_style_bg_opa(cv_arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_arc_color(cv_arc, lv_color_hex(HEAT), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(cv_arc, lv_color_hex(0x4A3F37), LV_PART_MAIN);
    lv_obj_remove_flag(cv_arc, LV_OBJ_FLAG_CLICKABLE);
    cv_reading = label(card, "", 108, 146, small_font(), HEAT);
    cv_current = label(card, "", 90, 184, compact ? &lv_font_montserrat_32 : &lv_font_montserrat_48, TEXT);
    cv_unit = label(card, "", 160, 250, body_font(), MUTED);
    lv_obj_t *readouts[] = {cv_reading, cv_current, cv_unit};
    for (unsigned i = 0; i < sizeof(readouts) / sizeof(readouts[0]); ++i) {
        lv_obj_set_x(readouts[i], px(20));
        lv_obj_set_width(readouts[i], px(320));
        lv_obj_set_style_text_align(readouts[i], LV_TEXT_ALIGN_CENTER, 0);
    }
    label(card, "Room target", 366, 110, body_font(), WATER);
    cv_target_label = label(card, "", 366, 164, compact ? &lv_font_montserrat_24 : &lv_font_montserrat_32, TEXT);
    char text[32];
    snprintf(text, sizeof(text), "%.1f °C", cv_draft / 10.0);
    lv_label_set_text(cv_target_label, text);
    const char *names[] = {"-", "+", "Save"};
    for (int i = 0; i < 3; ++i) {
        lv_obj_t *button = box(card, 366 + (i == 1 ? 128 : 0), i == 2 ? 334 : 242,
                               i == 2 ? 244 : 116, 68, BORDER, 14);
        lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(button, i == 2 ? cv_save : cv_adjust, LV_EVENT_CLICKED,
                           (void *)(intptr_t)(i == 0 ? -PANEL_ROOM_TARGET_STEP : PANEL_ROOM_TARGET_STEP));
        lv_obj_center(label(button, names[i], 0, 0, body_font(), TEXT));
        if (lv_group_get_default()) lv_group_add_obj(lv_group_get_default(), button);
    }
    cv_message = label(cv_overlay, known ? (*target_view.selected ? "Listening for room target changes" : "Saved on this panel") : "Choose and save a room target", 32, 626, small_font(), MUTED);
    refresh(NULL);
}

static void close_settings(lv_event_t *event)
{
    (void)event;
    if(settings_overlay != NULL) {
        lv_obj_delete(settings_overlay);
        settings_overlay = NULL;
        settings_confirm = NULL;
        settings_host = settings_message = settings_keyboard = settings_sensor = settings_target = NULL;
    }
}

static void hide_keyboard(lv_event_t *event)
{
    (void)event;
    if (settings_keyboard) lv_obj_add_flag(settings_keyboard, LV_OBJ_FLAG_HIDDEN);
}

static void edit_host(lv_event_t *event)
{
    (void)event;
    if (settings_keyboard) {
        lv_keyboard_set_textarea(settings_keyboard, settings_host);
        lv_obj_remove_flag(settings_keyboard, LV_OBJ_FLAG_HIDDEN);
    }
}

static void host_changed(lv_event_t *event)
{
    (void)event;
    if (settings_message) lv_obj_add_flag(settings_message, LV_OBJ_FLAG_HIDDEN);
}

static void show_settings_error(const char *text)
{
    lv_label_set_text(settings_message, text);
    lv_obj_remove_flag(settings_message, LV_OBJ_FLAG_HIDDEN);
}

static bool store_settings(void)
{
    char normalized[PANEL_SETTINGS_HOST_MAX + 1];
    if (!panel_settings_normalize_host(lv_textarea_get_text(settings_host), normalized, sizeof(normalized))) {
        show_settings_error("Enter an IP address or hostname, optionally with :port");
        return false;
    }
    if (!panel_settings_save_host(normalized)) {
        show_settings_error("Cannot save settings; check storage and try again");
        return false;
    }
    unsigned selected = lv_dropdown_get_selected(settings_sensor);
    if (selected >= sensor_option_count || !panel_settings_save_room_sensor(sensor_options[selected])) {
        show_settings_error("Cannot save room sensor; check storage and try again");
        return false;
    }
    unsigned target = lv_dropdown_get_selected(settings_target);
    if (target >= target_option_count || !panel_settings_save_target_topic(target_options[target])) {
        show_settings_error("Cannot save listen topic; check storage and try again");
        return false;
    }
    lv_textarea_set_text(settings_host, normalized);
    host_changed(NULL);
    hide_keyboard(NULL);
    return true;
}

static void save_settings(lv_event_t *event)
{
    (void)event;
    store_settings();
}

static bool settings_changed(void)
{
    panel_settings_snapshot_t saved;
    panel_settings_snapshot(&saved);
    panel_room_snapshot(panel_now_ms(), &room_view);
    panel_target_snapshot(&target_view);
    unsigned selected = lv_dropdown_get_selected(settings_sensor);
    return strcmp(lv_textarea_get_text(settings_host), saved.host) ||
        selected >= sensor_option_count || strcmp(sensor_options[selected], room_view.selected) ||
        lv_dropdown_get_selected(settings_target) >= target_option_count ||
        strcmp(target_options[lv_dropdown_get_selected(settings_target)], target_view.selected);
}

static void keep_editing(lv_event_t *event)
{
    (void)event;
    if (settings_confirm) lv_obj_delete(settings_confirm);
    settings_confirm = NULL;
}

static void save_and_leave(lv_event_t *event)
{
    keep_editing(event);
    if (store_settings()) close_settings(NULL);
}

static void leave_settings(lv_event_t *event)
{
    (void)event;
    if (settings_confirm) return;
    if (!settings_changed()) { close_settings(NULL); return; }
    hide_keyboard(NULL);
    lv_dropdown_close(settings_sensor);
    lv_dropdown_close(settings_target);
    settings_confirm = box(settings_overlay, 0, 0, 720, 720, BG, 0);
    lv_obj_add_flag(settings_confirm, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *dialog = box(settings_confirm, 48, 172, 624, 386, CARD, 20);
    label(dialog, "Unsaved changes", 24, 24, body_font(), TEXT);
    label(dialog, "Save your changes before leaving?", 24, 66, small_font(), MUTED);
    const char *names[] = {"Save and leave", "Discard changes", "Keep editing"};
    lv_event_cb_t callbacks[] = {save_and_leave, close_settings, keep_editing};
    for (int i = 0; i < 3; ++i) {
        lv_obj_t *button = box(dialog, 24, 118 + i * 82, 576, 64, BORDER, 14);
        lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(button, callbacks[i], LV_EVENT_CLICKED, NULL);
        lv_obj_t *text = label(button, names[i], 0, 0, body_font(), TEXT);
        lv_obj_center(text);
        if (lv_group_get_default()) lv_group_add_obj(lv_group_get_default(), button);
    }
}

static void reload_settings(lv_event_t *event)
{
    (void)event;
    panel_settings_reload();
    host_changed(NULL);
    hide_keyboard(NULL);
}

static void open_settings(lv_event_t *event)
{
    (void)event;
    if(settings_overlay != NULL || details_overlay != NULL) return;
    settings_overlay = box(lv_screen_active(), 0, 0, 720, 720, BG, 0);
    lv_obj_add_flag(settings_overlay, LV_OBJ_FLAG_CLICKABLE);
    label(settings_overlay, "Settings", 32, 38,
          compact ? &lv_font_montserrat_24 : &lv_font_montserrat_32, TEXT);
    label(settings_overlay, "HeishaMon IP / hostname", 32, 112, body_font(), WATER);
    settings_host = lv_textarea_create(settings_overlay);
    lv_obj_set_pos(settings_host, px(32), px(154));
    lv_obj_set_size(settings_host, px(656), px(64));
    lv_textarea_set_one_line(settings_host, true);
    lv_textarea_set_max_length(settings_host, PANEL_SETTINGS_HOST_MAX);
    lv_textarea_set_placeholder_text(settings_host, "e.g. heishamon.local");
    lv_obj_set_style_text_font(settings_host, body_font(), 0);
    lv_obj_set_style_text_color(settings_host, lv_color_hex(TEXT), 0);
    lv_obj_set_style_bg_color(settings_host, lv_color_hex(CARD), 0);
    lv_obj_set_style_border_color(settings_host, lv_color_hex(BORDER), 0);
    lv_obj_set_style_text_color(settings_host, lv_color_hex(TEXT), LV_PART_CURSOR);
    if (lv_group_get_default()) lv_group_add_obj(lv_group_get_default(), settings_host);
    panel_settings_snapshot_t settings_view;
    panel_settings_snapshot(&settings_view);
    lv_textarea_set_text(settings_host, settings_view.host);
    lv_obj_add_event_cb(settings_host, edit_host, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(settings_host, edit_host, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(settings_host, host_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t *reload = box(settings_overlay, 32, 238, 208, 58, BORDER, 14);
    lv_obj_add_flag(reload, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(reload, reload_settings, LV_EVENT_CLICKED, NULL);
    lv_obj_t *reload_text = label(reload, "Reload readings", 0, 0, body_font(), TEXT);
    lv_obj_center(reload_text);
    box(settings_overlay, 32, 310, 656, 1, BORDER, 0);
    box(settings_overlay, 32, 602, 656, 1, BORDER, 0);
    const char *names[] = {"Save", "Back to home"};
    lv_event_cb_t callbacks[] = {save_settings, leave_settings};
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *button = box(settings_overlay, 32 + 338 * i, 630, 318, 58, BORDER, 14);
        lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(button, callbacks[i], LV_EVENT_CLICKED, NULL);
        lv_obj_t *text = label(button, names[i], 0, 0, body_font(), TEXT);
        lv_obj_center(text);
        if (lv_group_get_default()) lv_group_add_obj(lv_group_get_default(), button);
    }
    label(settings_overlay, "Room temperature sensor", 32, 326, body_font(), WATER);
    settings_sensor = lv_dropdown_create(settings_overlay);
    lv_obj_set_pos(settings_sensor, px(32), px(368));
    lv_obj_set_size(settings_sensor, px(656), px(64));
    lv_obj_set_style_text_font(settings_sensor, small_font(), 0);
    lv_obj_set_style_text_color(settings_sensor, lv_color_hex(TEXT), 0);
    lv_obj_set_style_bg_color(settings_sensor, lv_color_hex(CARD), 0);
    lv_obj_set_style_border_color(settings_sensor, lv_color_hex(BORDER), 0);
    lv_obj_t *list = lv_dropdown_get_list(settings_sensor);
    lv_obj_set_style_text_font(list, small_font(), 0);
    lv_obj_set_style_text_color(list, lv_color_hex(TEXT), 0);
    lv_obj_set_style_bg_color(list, lv_color_hex(CARD), 0);
    lv_obj_set_style_max_height(list, px(210), 0);
    if (lv_group_get_default()) lv_group_add_obj(lv_group_get_default(), settings_sensor);
    lv_obj_add_event_cb(settings_sensor, hide_keyboard, LV_EVENT_CLICKED, NULL);
    sensor_option_count = 0;
    refresh_sensor_options();
    label(settings_overlay, "Room target listen topic", 32, 456, body_font(), WATER);
    settings_target = lv_dropdown_create(settings_overlay);
    lv_obj_set_pos(settings_target, px(32), px(498));
    lv_obj_set_size(settings_target, px(656), px(64));
    lv_obj_set_style_text_font(settings_target, small_font(), 0);
    lv_obj_set_style_text_color(settings_target, lv_color_hex(TEXT), 0);
    lv_obj_set_style_bg_color(settings_target, lv_color_hex(CARD), 0);
    lv_obj_set_style_border_color(settings_target, lv_color_hex(BORDER), 0);
    list = lv_dropdown_get_list(settings_target);
    lv_obj_set_style_text_font(list, small_font(), 0);
    lv_obj_set_style_text_color(list, lv_color_hex(TEXT), 0);
    lv_obj_set_style_bg_color(list, lv_color_hex(CARD), 0);
    lv_obj_set_style_max_height(list, px(210), 0);
    if (lv_group_get_default()) lv_group_add_obj(lv_group_get_default(), settings_target);
    lv_obj_add_event_cb(settings_target, hide_keyboard, LV_EVENT_CLICKED, NULL);
    target_option_count = 0;
    refresh_sensor_options();
    settings_message = label(settings_overlay, "", 32, 574, small_font(), MUTED);
    lv_obj_set_width(settings_message, px(656));
    lv_obj_add_flag(settings_message, LV_OBJ_FLAG_HIDDEN);
    settings_keyboard = lv_keyboard_create(settings_overlay);
    lv_obj_set_size(settings_keyboard, px(720), px(310));
    lv_obj_align(settings_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(settings_keyboard, settings_host);
    lv_obj_set_style_text_font(settings_keyboard, small_font(), 0);
    lv_obj_add_flag(settings_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(settings_keyboard, hide_keyboard, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(settings_keyboard, hide_keyboard, LV_EVENT_CANCEL, NULL);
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
        "Zone 1 sensor", "Flow temperature", "Water target",
    };
    label(content, "Counters", 22, 18, body_font(), WATER);
    label(content, "Installation settings", 22, 704, body_font(), WATER);
    label(content, "Water temperatures", 22, 902, body_font(), WATER);
    for (int i = 0; i < 16; ++i) {
        int y;
        if (i >= 14) y = 944 + (i - 14) * 52;
        else if (i < 4) y = 56 + i * 52;
        else if (i == 13) y = 746;
        else if (i == 8 || i == 9) y = 798 + (i - 8) * 52;
        else y = 314 + (i - 4 - (i >= 10 ? 2 : 0)) * 52;
        if (i == 4) label(content, "Readings", 22, 274, body_font(), WATER);
        lv_obj_t *name = label(content, names[i], 22, y, body_font(), MUTED);
        lv_obj_set_size(name, px(i == 13 ? 250 : 330), px(32));
        lv_label_set_long_mode(name, LV_LABEL_LONG_CLIP);
        detail_values[i] = label(content, "--", i == 13 ? 290 : 360, y, body_font(), TEXT);
        lv_obj_set_width(detail_values[i], px(i == 13 ? 340 : 270));
        lv_obj_set_style_text_align(detail_values[i], LV_TEXT_ALIGN_RIGHT, 0);
        box(content, 22, y + 40, 610, 1, BORDER, 0);
    }
    refresh(NULL);
}

static const char *zone_sensor_name(const panel_hm_snapshot_t *state)
{
    if (!state->fields[PANEL_HM_ZONE_SENSOR].known) return "--";
    int value = (int)state->fields[PANEL_HM_ZONE_SENSOR].value;
    if (value == 0) return "Water temperature";
    if (value == 1) return "External thermostat";
    if (value == 2) return "Internal thermostat";
    if (value == 3) return "Room thermistor";
    return "--";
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
    if (!tank) {
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(card, open_cv, LV_EVENT_CLICKED, NULL);
    }
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(BORDER), 0);
    equipment_icon(card, tank, accent);
    label(card, tank ? "TANK" : "CV", 82, 22,
          compact ? &lv_font_montserrat_20 : &lv_font_montserrat_26, TEXT);
    thermostats[tank].subtitle = label(card, tank ? "Hot water" : "Space heating", 82, 55, small_font(), MUTED);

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
    thermostats[tank].reading = centered(card, tank ? "WATER" : "ROOM", 140, small_font(), accent);
    thermostats[tank].current = centered(card, "--", 164,
             compact ? &lv_font_montserrat_32 : &lv_font_montserrat_48, TEXT);
    thermostats[tank].unit = centered(card, "°C", 224, body_font(), MUTED);
    thermostats[tank].status = centered(card, "Awaiting data", 272, small_font(), MUTED);

    box(card, 22, 324, 274, 1, BORDER, 0);
    thermostats[tank].target_caption = label(card, "Target", 24, 342, small_font(), MUTED);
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
    set_text(detail_values[13], zone_sensor_name(state));
    format_reading(text, sizeof(text), state->fields[PANEL_HM_FLOW_TEMP], " °C", 2);
    set_text(detail_values[14], text);
    panel_hm_reading_t water_target = state->fields[PANEL_HM_ZONE_TARGET];
    if (!water_target.known && state->fields[PANEL_HM_VALVE].known && state->fields[PANEL_HM_VALVE].value == 0)
        water_target = state->fields[PANEL_HM_FLOW_TARGET];
    format_reading(text, sizeof(text), water_target, " °C", 1);
    set_text(detail_values[15], text);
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
    char text[128];
    panel_room_snapshot(panel_now_ms(), &room_view);
    refresh_sensor_options();
    panel_settings_snapshot_t settings;
    panel_settings_snapshot(&settings);
    panel_hm_reading_t room_target = *target_view.selected ? target_view.temperature :
        (panel_hm_reading_t){.known = settings.room_target_set, .value = settings.room_target_tenths / 10.0f};
    for (int tank = 0; tank < 2; ++tank) {
        panel_hm_reading_t current = tank ? field[PANEL_HM_TANK_TEMP] : room_view.temperature;
        format_reading(text, sizeof(text), current, "", tank ? 2 : 1);
        if (current.known && tank) {
            size_t length = strlen(text);
            while (length > 2 && text[length - 1] == '0' && text[length - 2] != '.') text[--length] = '\0';
        }
        set_text(thermostats[tank].current, text);
        set_text(thermostats[tank].reading, tank ? "WATER" : "ROOM");
        set_text(thermostats[tank].unit, "°C");
        if (!tank) {
            set_text(thermostats[tank].subtitle, "Room temperature");
            set_text(thermostats[tank].target_caption, "Room target");
        }
        panel_hm_reading_t target = tank ? field[PANEL_HM_TANK_TARGET] : room_target;
        format_reading(text, sizeof(text), target, " °C", 1);
        set_text(thermostats[tank].target, text);
        set_text(thermostats[tank].status, operating_status(&state, tank, tank ? current.known : field[PANEL_HM_POWER_STATE].known));
        lv_obj_set_style_arc_opa(thermostats[tank].arc,
            current.known ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_INDICATOR);
        lv_arc_set_range(thermostats[tank].arc, 0, tank ? 1000 : 400);
        lv_arc_set_value(thermostats[tank].arc, current.known ? (int)(current.value * 10) : 0);
    }
    if (cv_overlay) {
        if (cv_draft == cv_initial) {
            if (room_target.known) cv_initial = cv_draft = (int)lroundf(room_target.value * 10);
            format_reading(text, sizeof(text), room_target, " °C", 1);
            set_text(cv_target_label, text);
        } else if (*target_view.selected && room_target.known &&
                   (int)lroundf(room_target.value * 10) != cv_initial) {
            set_text(cv_message, "Target changed on MQTT; your edit is unsaved");
        }
        set_text(cv_current, lv_label_get_text(thermostats[0].current));
        set_text(cv_reading, lv_label_get_text(thermostats[0].reading));
        set_text(cv_unit, lv_label_get_text(thermostats[0].unit));
        lv_arc_set_range(cv_arc, lv_arc_get_min_value(thermostats[0].arc), lv_arc_get_max_value(thermostats[0].arc));
        lv_arc_set_value(cv_arc, lv_arc_get_value(thermostats[0].arc));
        lv_obj_set_style_arc_opa(cv_arc, lv_obj_get_style_arc_opa(thermostats[0].arc, LV_PART_INDICATOR), LV_PART_INDICATOR);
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
    char connections[2][40];
    uint32_t colors[2];
    for (int source = 0; source < 2; ++source) {
        panel_hm_status_t status = source ? state.http_status : state.mqtt_status;
        const char *name = source ? "HeishaMon" : "MQTT";
        colors[source] = status == PANEL_HM_LIVE ? 0x9DDFBC : status == PANEL_HM_STALE ? HEAT : MUTED;
        if (status == PANEL_HM_WAITING)
            snprintf(connections[source], sizeof(connections[source]), "Waiting for %s", name);
        else
            snprintf(connections[source], sizeof(connections[source]), "%s %s", name,
                status == PANEL_HM_LIVE ? "connected" : status == PANEL_HM_STALE ? "data is stale" :
                status == PANEL_HM_UNAVAILABLE && !source ? "broker unavailable" : "offline");
        set_text(connection_label[source], connections[source]);
        lv_obj_set_style_bg_color(connection_dot[source], lv_color_hex(colors[source]), 0);
        lv_obj_set_style_text_color(connection_label[source], lv_color_hex(colors[source]), 0);
    }
    bool fault = state.error_known && strcmp(state.error, "No error");
    snprintf(text, sizeof(text), fault ? "Heat pump fault: %s" : "%s", fault ? state.error : "");
    set_text(fault_label, text);
    if (details_status) {
        if (!fault) snprintf(text, sizeof(text), "%s | %s", connections[0], connections[1]);
        set_text(details_status, text);
        lv_obj_set_style_text_color(details_status, lv_color_hex(fault ? 0xF18B86 : MUTED), 0);
    }
    refresh_details(&state);
}

static void screen_deleted(lv_event_t *event)
{
    (void)event;
    if (refresh_timer) { lv_timer_delete(refresh_timer); refresh_timer = NULL; }
    cv_overlay = cv_current = cv_reading = cv_unit = cv_arc = NULL;
    cv_target_label = cv_message = cv_confirm = NULL;
    settings_overlay = NULL;
    settings_confirm = NULL;
    settings_host = settings_message = settings_keyboard = settings_sensor = settings_target = NULL;
    details_overlay = NULL;
    details_status = NULL;
}

void panel_gui_start(void)
{
    if (refresh_timer) { lv_timer_delete(refresh_timer); refresh_timer = NULL; }
    screen_size = lv_display_get_horizontal_resolution(lv_display_get_default());
    compact = screen_size < 600;
    cv_overlay = cv_current = cv_reading = cv_unit = cv_arc = NULL;
    cv_target_label = cv_message = cv_confirm = NULL;
    settings_overlay = NULL;
    settings_confirm = NULL;
    settings_host = settings_message = settings_keyboard = settings_sensor = settings_target = NULL;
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

    fault_label = label(screen, "", 32, 104, small_font(), 0xF18B86);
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
    for (int source = 0; source < 2; ++source) {
        connection_dot[source] = box(screen, 34 + source * 338, 684, 8, 8, MUTED, 4);
        connection_label[source] = label(screen, "", 54 + source * 338, 676, small_font(), MUTED);
    }
    refresh(NULL);
    refresh_timer = lv_timer_create(refresh, 1000, NULL);
    lv_obj_remove_event_cb(screen, screen_deleted);
    lv_obj_add_event_cb(screen, screen_deleted, LV_EVENT_DELETE, NULL);
}
