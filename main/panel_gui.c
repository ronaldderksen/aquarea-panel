#include "panel_gui.h"
#include "lvgl.h"

/* All dimensions use a 720 px design grid; the S3 scales it to 480 px. */
static int32_t screen_size;
static bool compact;
static lv_obj_t *settings_overlay;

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

static void centered(lv_obj_t *parent, const char *text, int y,
                     const lv_font_t *font, uint32_t color)
{
    lv_obj_t *obj = label(parent, text, 0, y, font, color);
    lv_obj_set_width(obj, lv_pct(100));
    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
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
    if(settings_overlay != NULL) return;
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

    /* An unfilled dial deliberately represents unknown data, not a setpoint. */
    lv_obj_t *arc = lv_arc_create(card);
    lv_obj_remove_style_all(arc);
    lv_obj_set_pos(arc, px(42), px(94));
    lv_obj_set_size(arc, px(234), px(234));
    lv_arc_set_rotation(arc, 135);
    lv_arc_set_bg_angles(arc, 0, 270);
    lv_obj_set_style_arc_color(arc, lv_color_hex(tank ? 0x2C4954 : 0x4A3F37), LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, px(10), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_SCROLLABLE);
    centered(card, tank ? "WATER" : "FLOW", 140, small_font(), accent);
    centered(card, "--", 164,
             compact ? &lv_font_montserrat_32 : &lv_font_montserrat_48, TEXT);
    centered(card, "°C", 224, body_font(), MUTED);
    centered(card, "Awaiting data", 272, small_font(), MUTED);

    box(card, 22, 324, 274, 1, BORDER, 0);
    label(card, "Target", 24, 342, small_font(), MUTED);
    lv_obj_t *target = label(card, "-- °C", 0, 342, body_font(), TEXT);
    lv_obj_align(target, LV_ALIGN_TOP_RIGHT, -px(24), px(338));
}

void panel_gui_start(void)
{
    screen_size = lv_display_get_horizontal_resolution(lv_display_get_default());
    compact = screen_size < 600;
    settings_overlay = NULL;
    lv_obj_t *screen = lv_screen_active();
    lv_obj_clean(screen);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(screen, lv_color_hex(BG), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(screen, body_font(), 0);

    label(screen, "A Q U A R E A", 32, 62,
          compact ? &lv_font_montserrat_20 : &lv_font_montserrat_26, WATER);
    lv_obj_t *settings = box(screen, 620, 52, 68, 60, CARD, 18);
    lv_obj_add_flag(settings, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(settings, lv_color_hex(BORDER), LV_STATE_PRESSED);
    lv_obj_add_event_cb(settings, open_settings, LV_EVENT_CLICKED, NULL);
    lv_obj_t *gear = label(settings, LV_SYMBOL_SETTINGS, 0, 0,
                          compact ? &lv_font_montserrat_20 : &lv_font_montserrat_26, TEXT);
    lv_obj_center(gear);

    thermostat(screen, 32, false);
    thermostat(screen, 370, true);

    lv_obj_t *readings = box(screen, 32, 574, 656, 82, CARD, 20);
    const char *names[] = {"OUTDOOR", "WATER FLOW", "COP"};
    const char *values[] = {"-- °C", "-- l/min", "--"};
    for(int i = 0; i < 3; ++i) {
        int x = 22 + i * 219;
        label(readings, names[i], x, 14, small_font(), MUTED);
        label(readings, values[i], x, 40, body_font(), TEXT);
        if(i > 0) box(readings, i * 219, 18, 1, 46, BORDER, 0);
    }
    box(screen, 34, 684, 8, 8, MUTED, 4);
    label(screen, "Waiting for HeishaMon", 54, 676, small_font(), MUTED);
}
