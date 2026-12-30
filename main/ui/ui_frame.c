/* Screen frame (SPEC 11.1): status bar 44, content 488, tab bar 68, alarm banner overlay.
 * Layout, colours and sizes follow docs/mockup/ui-mockup.html (.sb, .tabs, .banner). */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app_ruuvi.h"
#include "ui_priv.h"

/* ---- Strings (centralised for later translation, SPEC 11.3) ----------------- */
static const char *const TAB_NAMES[UI_PAGE_COUNT] = { "Dash", "Nav", "Wind", "AIS", "Energy", "Graphs", "Weather", "Settings" };

static const char *alarm_title(nd_alarm_id_t id)
{
    switch (id) {
    case ND_ALARM_AIS_DANGER:         return "AIS DANGER";
    case ND_ALARM_AIS_PROXIMITY:      return "AIS PROXIMITY";
    case ND_ALARM_AIS_SART:           return "AIS SART / MOB";
    case ND_ALARM_GNSS_REJECTED:      return "GNSS REJECTED";
    case ND_ALARM_GNSS_LOST:          return "GNSS LOST";
    case ND_ALARM_GNSS_SUSPECT:       return "GNSS SUSPECT";
    case ND_ALARM_SHALLOW_WATER:      return "SHALLOW WATER";
    case ND_ALARM_DEEP_WATER:         return "DEEP WATER";
    case ND_ALARM_BATT_SOC_LOW:       return "BATTERY SOC LOW";
    case ND_ALARM_BATT_VOLT_LOW:      return "BATTERY VOLTAGE LOW";
    case ND_ALARM_BATT_VOLT_HIGH:     return "BATTERY VOLTAGE HIGH";
    case ND_ALARM_STARTER_BATT_LOW:   return "STARTER BATTERY LOW";
    case ND_ALARM_VICTRON_ERROR:      return "VICTRON ERROR";
    case ND_ALARM_SERVICE_DUE:        return "SERVICE DUE";
    case ND_ALARM_N2K_BUS_SILENT:     return "N2K BUS SILENT";
    case ND_ALARM_N2K_DEVICE_MISSING: return "N2K DEVICE MISSING";
    case ND_ALARM_DATA_MISSING:       return "DATA MISSING";
    case ND_ALARM_HEADING_LOST:       return "HEADING LOST";
    case ND_ALARM_DR_NOT_POSSIBLE:    return "DR NOT POSSIBLE";
    default:                          return "ALARM";
    }
}

/* ---- Widgets ----------------------------------------------------------------- */
typedef enum { BV_OK = 0, BV_WARN, BV_AL, BV_NONE, BV_COUNT } badge_var_t;

static lv_obj_t *s_sb, *s_content, *s_tabbar;
static lv_obj_t *s_utc, *s_local;
static lv_obj_t *s_pos_badge, *s_pos_detail;
static lv_obj_t *s_alm_badge, *s_alm_none;
static lv_obj_t *s_eng_badge, *s_mute_badge;
static badge_var_t s_mute_var = BV_COUNT;
static lv_obj_t *s_led[3], *s_led_lbl[3];
static lv_obj_t *s_theme_btn, *s_theme_lbl;
static lv_obj_t *s_tab[UI_PAGE_COUNT], *s_tab_dot[UI_PAGE_COUNT];
static lv_obj_t *s_banner, *s_b_type, *s_b_msg, *s_b_ack, *s_b_ack_lbl;

static lv_style_t s_st_screen, s_st_sb, s_st_tabbar, s_st_tab, s_st_tab_chk, s_st_tab_prs;
static lv_style_t s_st_badge[BV_COUNT], s_st_badge_base;
static lv_style_t s_st_btn, s_st_btn_prs;
static lv_style_t s_st_led_on, s_st_led_off, s_st_led_bad, s_st_led_base;
static lv_style_t s_st_dot;

static badge_var_t s_pos_var = BV_COUNT, s_alm_var = BV_COUNT, s_eng_var = BV_COUNT;
static int s_led_state[3] = { -1, -1, -1 };

enum { LED_ON = 0, LED_OFF, LED_BAD };

/* ---- Small helpers -------------------------------------------------------------- */
static void set_text(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static void set_hidden(lv_obj_t *o, bool hidden)
{
    if (hidden != lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        if (hidden) {
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void set_badge(lv_obj_t *b, badge_var_t *cur, badge_var_t v, const char *text)
{
    set_text(b, text);
    if (*cur != v) {
        for (int i = 0; i < BV_COUNT; i++) {
            if (i != (int)v) {
                lv_obj_remove_style(b, &s_st_badge[i], 0);
            }
        }
        lv_obj_add_style(b, &s_st_badge[v], 0);
        *cur = v;
    }
}

static void set_led(int i, int state)
{
    if (s_led_state[i] == state) {
        return;
    }
    lv_obj_remove_style(s_led[i], &s_st_led_on, 0);
    lv_obj_remove_style(s_led[i], &s_st_led_off, 0);
    lv_obj_remove_style(s_led[i], &s_st_led_bad, 0);
    lv_obj_add_style(s_led[i], state == LED_ON ? &s_st_led_on : state == LED_BAD ? &s_st_led_bad : &s_st_led_off, 0);
    s_led_state[i] = state;
}

/* ---- Styles that depend on the theme -------------------------------------------- */
static void frame_styles_set(void)
{
    const ui_theme_t *k = ui_theme();

    lv_style_set_bg_color(&s_st_screen, k->bg);
    lv_style_set_text_color(&s_st_screen, k->tx);

    lv_style_set_bg_color(&s_st_sb, k->panel);
    lv_style_set_border_color(&s_st_sb, k->line);
    lv_style_set_bg_color(&s_st_tabbar, k->panel);
    lv_style_set_border_color(&s_st_tabbar, k->line);

    lv_style_set_text_color(&s_st_tab, k->dim);
    lv_style_set_text_color(&s_st_tab_chk, k->acc);
    lv_style_set_border_color(&s_st_tab_chk, k->acc);
    lv_style_set_bg_color(&s_st_tab_chk, k->panel2);
    lv_style_set_bg_color(&s_st_tab_prs, k->panel2);

    lv_style_set_bg_color(&s_st_badge[BV_OK], k->ok_bg);
    lv_style_set_border_color(&s_st_badge[BV_OK], k->ok);
    lv_style_set_text_color(&s_st_badge[BV_OK], k->ok);
    lv_style_set_bg_color(&s_st_badge[BV_WARN], k->warn_bg);
    lv_style_set_border_color(&s_st_badge[BV_WARN], k->warn);
    lv_style_set_text_color(&s_st_badge[BV_WARN], k->warn);
    lv_style_set_bg_color(&s_st_badge[BV_AL], k->al);
    lv_style_set_border_color(&s_st_badge[BV_AL], k->al);
    lv_style_set_text_color(&s_st_badge[BV_AL], lv_color_black());
    lv_style_set_bg_color(&s_st_badge[BV_NONE], k->panel2);
    lv_style_set_border_color(&s_st_badge[BV_NONE], k->line);
    lv_style_set_text_color(&s_st_badge[BV_NONE], k->dim);

    lv_style_set_bg_color(&s_st_btn, k->panel2);
    lv_style_set_border_color(&s_st_btn, k->line);
    lv_style_set_text_color(&s_st_btn, k->tx);
    lv_style_set_bg_color(&s_st_btn_prs, k->line);

    lv_style_set_bg_color(&s_st_led_on, k->ok);
    lv_style_set_border_color(&s_st_led_off, k->dim);
    lv_style_set_border_color(&s_st_led_bad, k->al);

    lv_style_set_bg_color(&s_st_dot, k->al);
}

static void frame_styles_init(void)
{
    lv_style_init(&s_st_screen);
    lv_style_set_bg_opa(&s_st_screen, LV_OPA_COVER);

    lv_style_init(&s_st_sb);
    lv_style_set_bg_opa(&s_st_sb, LV_OPA_COVER);
    lv_style_set_border_width(&s_st_sb, 1);
    lv_style_set_border_side(&s_st_sb, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_pad_hor(&s_st_sb, 14);
    lv_style_set_pad_column(&s_st_sb, 18);

    lv_style_init(&s_st_tabbar);
    lv_style_set_bg_opa(&s_st_tabbar, LV_OPA_COVER);
    lv_style_set_border_width(&s_st_tabbar, 1);
    lv_style_set_border_side(&s_st_tabbar, LV_BORDER_SIDE_TOP);

    lv_style_init(&s_st_tab);
    lv_style_set_bg_opa(&s_st_tab, LV_OPA_TRANSP);
    lv_style_set_border_width(&s_st_tab, 3);
    lv_style_set_border_side(&s_st_tab, LV_BORDER_SIDE_TOP);
    lv_style_set_border_opa(&s_st_tab, LV_OPA_TRANSP);
    lv_style_set_pad_row(&s_st_tab, 4);

    lv_style_init(&s_st_tab_chk);
    lv_style_set_bg_opa(&s_st_tab_chk, LV_OPA_COVER);
    lv_style_set_border_opa(&s_st_tab_chk, LV_OPA_COVER);

    lv_style_init(&s_st_tab_prs);
    lv_style_set_bg_opa(&s_st_tab_prs, LV_OPA_COVER);

    lv_style_init(&s_st_badge_base);
    lv_style_set_text_font(&s_st_badge_base, &nd_ui_14);
    lv_style_set_text_letter_space(&s_st_badge_base, 1);
    lv_style_set_bg_opa(&s_st_badge_base, LV_OPA_COVER);
    lv_style_set_border_width(&s_st_badge_base, 1);
    lv_style_set_radius(&s_st_badge_base, 5);
    lv_style_set_pad_hor(&s_st_badge_base, 10);
    lv_style_set_pad_ver(&s_st_badge_base, 4);
    for (int i = 0; i < BV_COUNT; i++) {
        lv_style_init(&s_st_badge[i]);
    }

    lv_style_init(&s_st_btn);
    lv_style_set_bg_opa(&s_st_btn, LV_OPA_COVER);
    lv_style_set_border_width(&s_st_btn, 1);
    lv_style_set_radius(&s_st_btn, 6);
    lv_style_init(&s_st_btn_prs);
    lv_style_set_bg_opa(&s_st_btn_prs, LV_OPA_COVER);

    lv_style_init(&s_st_led_base);
    lv_style_set_radius(&s_st_led_base, LV_RADIUS_CIRCLE);
    lv_style_init(&s_st_led_on);
    lv_style_set_bg_opa(&s_st_led_on, LV_OPA_COVER);
    lv_style_init(&s_st_led_off);
    lv_style_set_bg_opa(&s_st_led_off, LV_OPA_TRANSP);
    lv_style_set_border_width(&s_st_led_off, 2);
    lv_style_init(&s_st_led_bad);
    lv_style_set_bg_opa(&s_st_led_bad, LV_OPA_TRANSP);
    lv_style_set_border_width(&s_st_led_bad, 2);

    lv_style_init(&s_st_dot);
    lv_style_set_bg_opa(&s_st_dot, LV_OPA_COVER);
    lv_style_set_radius(&s_st_dot, LV_RADIUS_CIRCLE);

    frame_styles_set();
}

/* ---- Tab icons: the mockup's 24x24 SVG paths (stroke 1.8), drawn at 22x22 ----------- */
#define ICON 22

typedef struct {
    lv_layer_t *layer;
    int ox, oy;
    lv_color_t c;
} icon_ctx_t;

static int ix(const icon_ctx_t *c, float v) { return c->ox + (int)lroundf(v * ICON / 24.0f); }
static int iy(const icon_ctx_t *c, float v) { return c->oy + (int)lroundf(v * ICON / 24.0f); }

static void ic_line(const icon_ctx_t *c, float x1, float y1, float x2, float y2)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = c->c;
    d.width = 2;
    d.round_start = 1;
    d.round_end = 1;
    d.p1.x = ix(c, x1); d.p1.y = iy(c, y1);
    d.p2.x = ix(c, x2); d.p2.y = iy(c, y2);
    lv_draw_line(c->layer, &d);
}

static void ic_arc(const icon_ctx_t *c, float cx, float cy, float r, int a0, int a1)
{
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.color = c->c;
    d.width = 2;
    d.center.x = ix(c, cx);
    d.center.y = iy(c, cy);
    d.radius = (uint16_t)lroundf(r * ICON / 24.0f + 1.0f);   /* outer radius: stroke is centred on the SVG radius */
    d.start_angle = a0;
    d.end_angle = a1;
    lv_draw_arc(c->layer, &d);
}

static void ic_rect(const icon_ctx_t *c, float x, float y, float w, float h, int radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = c->c;
    d.border_width = 2;
    d.border_opa = LV_OPA_COVER;
    d.radius = radius;
    lv_area_t a = { ix(c, x), iy(c, y), ix(c, x + w) - 1, iy(c, y + h) - 1 };
    lv_draw_rect(c->layer, &d, &a);
}

static void draw_icon(icon_ctx_t *c, int page)
{
    switch (page) {
    case UI_PAGE_DASH:
        ic_rect(c, 3, 3, 7, 7, 0); ic_rect(c, 14, 3, 7, 7, 0);
        ic_rect(c, 3, 14, 7, 7, 0); ic_rect(c, 14, 14, 7, 7, 0);
        break;
    case UI_PAGE_NAV:   /* circle + arrow head: M12 5 l3 9 -3 -2 -3 2 z */
        ic_arc(c, 12, 12, 9, 0, 360);
        ic_line(c, 12, 5, 15, 14); ic_line(c, 15, 14, 12, 12);
        ic_line(c, 12, 12, 9, 14); ic_line(c, 9, 14, 12, 5);
        break;
    case UI_PAGE_WIND:  /* M3 8h11a3 3 0 1 0-3-3 M3 12h16a3 3 0 1 1-3 3 M3 16h8 */
        ic_line(c, 3, 8, 14, 8);   ic_arc(c, 14, 5, 3, 180, 90);
        ic_line(c, 3, 12, 19, 12); ic_arc(c, 19, 15, 3, 270, 180);
        ic_line(c, 3, 16, 11, 16);
        break;
    case UI_PAGE_AIS:   /* two circles + sweep */
        ic_arc(c, 12, 12, 9, 0, 360); ic_arc(c, 12, 12, 4.5f, 0, 360);
        ic_line(c, 12, 12, 18, 6);
        break;
    case UI_PAGE_ENERGY: /* battery */
        ic_rect(c, 3, 7, 16, 10, 2);
        ic_line(c, 21, 10, 21, 14); ic_line(c, 8, 12, 14, 12); ic_line(c, 11, 9, 11, 15);
        break;
    case UI_PAGE_GRAPHS:
        ic_line(c, 3, 20, 21, 20);
        ic_line(c, 5, 16, 9, 11); ic_line(c, 9, 11, 13, 14); ic_line(c, 13, 14, 19, 6);
        break;
    case UI_PAGE_WEATHER: /* cloud: M7 17a4 4 0 1 1 1.2-7.8A5 5 0 0 1 18 10a3.5 3.5 0 0 1 0 7z, three rain strokes */
        ic_line(c, 7, 17, 18, 17);
        ic_arc(c, 7, 13, 4, 100, 290);
        ic_arc(c, 12.5f, 10.5f, 5, 215, 355);
        ic_arc(c, 18, 13.5f, 3.5f, 270, 90);
        ic_line(c, 9, 20, 8, 22); ic_line(c, 13, 20, 12, 22); ic_line(c, 17, 20, 16, 22);
        break;
    default:            /* settings: sun-like cog */
        ic_arc(c, 12, 12, 3, 0, 360);
        ic_line(c, 12, 2, 12, 5); ic_line(c, 12, 19, 12, 22);
        ic_line(c, 2, 12, 5, 12); ic_line(c, 19, 12, 22, 12);
        ic_line(c, 5, 5, 7, 7);   ic_line(c, 17, 17, 19, 19);
        ic_line(c, 5, 19, 7, 17); ic_line(c, 17, 7, 19, 5);
        break;
    }
}

static void icon_draw_cb(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    icon_ctx_t c = {
        .layer = lv_event_get_layer(e),
        .ox = a.x1, .oy = a.y1,
        .c = lv_obj_get_style_text_color(o, LV_PART_MAIN),
    };
    draw_icon(&c, (int)(intptr_t)lv_event_get_user_data(e));
}

/* ---- Events ---------------------------------------------------------------------- */
static void tab_click_cb(lv_event_t *e)
{
    const int idx = (int)(intptr_t)lv_event_get_user_data(e);
    /* The Weather tab's alarm dot means a RuuviTag or pressure alarm: show what it is about. Those alarms
     * are not High priority, so this tap (not a page jump) is how the user gets there. */
    if (idx == UI_PAGE_WEATHER && !lv_obj_has_flag(s_tab_dot[idx], LV_OBJ_FLAG_HIDDEN)) {
        ui_weather_show_onboard();
    }
    ui_page_select(idx, true);
}
static void theme_click_cb(lv_event_t *e) { (void)e; ui_core_req_theme_next(); }
static void ack_click_cb(lv_event_t *e)   { (void)e; ui_core_req_ack(); }

/* ---- Creation ------------------------------------------------------------------- */
static lv_obj_t *make_badge(lv_obj_t *parent, badge_var_t v, badge_var_t *cur, const char *text)
{
    lv_obj_t *b = lv_label_create(parent);
    lv_obj_add_style(b, &s_st_badge_base, 0);
    *cur = BV_COUNT;
    set_badge(b, cur, v, text);
    return b;
}

static void create_status_bar(lv_obj_t *scr)
{
    s_sb = ui_obj(scr);
    lv_obj_set_pos(s_sb, 0, 0);
    lv_obj_set_size(s_sb, UI_W, UI_SB_H);
    lv_obj_add_style(s_sb, &s_st_sb, 0);
    lv_obj_set_flex_flow(s_sb, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_sb, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* time: "12:47 UTC" large, "14:47 EET" small dim */
    lv_obj_t *tm = ui_obj(s_sb);
    lv_obj_set_size(tm, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(tm, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tm, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(tm, 8, 0);
    s_utc = ui_label(tm, &nd_num_24, UI_TONE_TX, "--:-- UTC");
    s_local = ui_label(tm, &nd_ui_14, UI_TONE_DIM, "");

    s_pos_badge = make_badge(s_sb, BV_NONE, &s_pos_var, "---");
    s_pos_detail = ui_label(s_sb, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_set_style_text_letter_space(s_pos_detail, 1, 0);

    lv_obj_t *grow = ui_obj(s_sb);
    lv_obj_set_size(grow, 1, 1);
    lv_obj_set_flex_grow(grow, 1);

    s_alm_badge = make_badge(s_sb, BV_AL, &s_alm_var, "1 ALARM");
    lv_obj_add_flag(s_alm_badge, LV_OBJ_FLAG_HIDDEN);
    s_alm_none = ui_label(s_sb, &nd_ui_12, UI_TONE_DIM, "NO ALARMS");
    lv_obj_set_style_text_letter_space(s_alm_none, 1, 0);

    /* AIS MUTED: harbour mode on, visible on every page (mockup v0.4) */
    s_mute_badge = make_badge(s_sb, BV_WARN, &s_mute_var, "AIS MUTED");
    lv_obj_add_flag(s_mute_badge, LV_OBJ_FLAG_HIDDEN);

    s_eng_badge = make_badge(s_sb, BV_WARN, &s_eng_var, "ENGINE 0:00");
    lv_obj_add_flag(s_eng_badge, LV_OBJ_FLAG_HIDDEN);

    static const char *const led_txt[3] = { "N2K", "BLE", "SD" };
    lv_obj_t *leds = ui_obj(s_sb);
    lv_obj_set_size(leds, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(leds, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(leds, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(leds, 14, 0);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *item = ui_obj(leds);
        lv_obj_set_size(item, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(item, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(item, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(item, 5, 0);
        s_led[i] = ui_obj(item);
        lv_obj_set_size(s_led[i], 10, 10);
        lv_obj_add_style(s_led[i], &s_st_led_base, 0);
        set_led(i, LED_OFF);
        s_led_lbl[i] = ui_label(item, &nd_ui_12, UI_TONE_DIM, led_txt[i]);
    }

    /* theme button 80x32 (mockup 32 high); the click area is grown to 92x44 */
    s_theme_btn = ui_obj(s_sb);
    lv_obj_set_size(s_theme_btn, 80, 32);
    lv_obj_add_style(s_theme_btn, &s_st_btn, 0);
    lv_obj_add_style(s_theme_btn, &s_st_btn_prs, LV_STATE_PRESSED);
    lv_obj_add_flag(s_theme_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_theme_btn, 6);
    lv_obj_add_event_cb(s_theme_btn, theme_click_cb, LV_EVENT_CLICKED, NULL);
    s_theme_lbl = lv_label_create(s_theme_btn);
    lv_obj_set_style_text_font(s_theme_lbl, &nd_ui_12, 0);
    lv_obj_set_style_text_letter_space(s_theme_lbl, 1, 0);
    lv_label_set_text(s_theme_lbl, ui_theme_name(ui_theme_id()));
    lv_obj_center(s_theme_lbl);
}

static void create_tab_bar(lv_obj_t *scr)
{
    s_tabbar = ui_obj(scr);
    lv_obj_set_pos(s_tabbar, 0, UI_H - UI_TAB_H);
    lv_obj_set_size(s_tabbar, UI_W, UI_TAB_H);
    lv_obj_add_style(s_tabbar, &s_st_tabbar, 0);

    for (int i = 0; i < UI_PAGE_COUNT; i++) {
        int x0 = i * UI_W / UI_PAGE_COUNT;
        int x1 = (i + 1) * UI_W / UI_PAGE_COUNT;
        lv_obj_t *t = ui_obj(s_tabbar);
        s_tab[i] = t;
        lv_obj_set_pos(t, x0, 1);                       /* below the 1 px top border */
        lv_obj_set_size(t, x1 - x0, UI_TAB_H - 1);
        lv_obj_add_style(t, &s_st_tab, 0);
        lv_obj_add_style(t, &s_st_tab_prs, LV_STATE_PRESSED);
        lv_obj_add_style(t, &s_st_tab_chk, LV_STATE_CHECKED);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(t, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_add_event_cb(t, tab_click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *ic = ui_obj(t);
        lv_obj_set_size(ic, ICON, ICON);
        lv_obj_add_event_cb(ic, icon_draw_cb, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)i);

        lv_obj_t *l = lv_label_create(t);
        lv_obj_set_style_text_font(l, &nd_ui_15, 0);
        lv_label_set_text(l, TAB_NAMES[i]);

        /* alarm dot on the icon's top right (floating: outside the flex flow) */
        lv_obj_t *dot = ui_obj(t);
        s_tab_dot[i] = dot;
        lv_obj_add_flag(dot, LV_OBJ_FLAG_FLOATING | LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(dot, 10, 10);
        lv_obj_add_style(dot, &s_st_dot, 0);
        lv_obj_align_to(dot, ic, LV_ALIGN_OUT_TOP_RIGHT, 6, 6);
    }
}

/* ---- Alarm banner ----------------------------------------------------------------- */
static bool s_flash_phase;      /* true = bright phase */
static bool s_b_flashing;
static alm_prio_t s_b_prio;
static bool s_b_acked;

static void banner_colors(void)
{
    if (!s_banner) {
        return;
    }
    const ui_theme_t *k = ui_theme();
    lv_color_t base = s_b_prio == ALM_PRIO_HIGH ? k->al : k->warn;
    /* Three looks, all legible: solid (black text on the alarm colour), outlined (dark panel,
     * coloured outline and text: the "off" phase of the flash and the acknowledged state). */
    bool solid = !s_b_acked && !(s_b_flashing && !s_flash_phase);
    lv_color_t text = solid ? lv_color_black() : (s_b_acked ? k->tx : base);
    lv_obj_set_style_bg_color(s_banner, solid ? base : k->panel2, 0);
    lv_obj_set_style_border_color(s_banner, base, 0);
    lv_obj_set_style_border_width(s_banner, solid ? 0 : 3, 0);
    lv_obj_set_style_text_color(s_banner, text, 0);
    lv_obj_set_style_border_color(s_b_ack, s_b_acked ? k->dim : text, 0);
    lv_obj_set_style_text_color(s_b_ack_lbl, s_b_acked ? k->dim : text, 0);
}

static void flash_timer_cb(lv_timer_t *t)
{
    (void)t;
    s_flash_phase = !s_flash_phase;
    if (s_b_flashing && s_banner && !lv_obj_has_flag(s_banner, LV_OBJ_FLAG_HIDDEN)) {
        banner_colors();
    }
}

static void create_banner(lv_obj_t *scr)
{
    s_banner = ui_obj(scr);
    lv_obj_set_pos(s_banner, 12, UI_SB_H + 8);
    lv_obj_set_size(s_banner, UI_W - 24, 72);
    lv_obj_set_style_bg_opa(s_banner, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_banner, 8, 0);
    lv_obj_add_flag(s_banner, LV_OBJ_FLAG_HIDDEN);

    s_b_type = lv_label_create(s_banner);
    lv_obj_set_style_text_font(s_b_type, &nd_ui_12, 0);
    lv_obj_set_style_text_letter_space(s_b_type, 2, 0);
    lv_label_set_text(s_b_type, "");
    lv_obj_set_pos(s_b_type, 16, 12);

    s_b_msg = lv_label_create(s_banner);
    lv_obj_set_style_text_font(s_b_msg, &nd_ui_18, 0);
    lv_label_set_long_mode(s_b_msg, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(s_b_msg, UI_W - 24 - 16 - 150 - 16);
    lv_label_set_text(s_b_msg, "");
    lv_obj_set_pos(s_b_msg, 16, 34);

    /* ACK: 56 px high (touch target), 130 wide, black outline like the mockup */
    s_b_ack = ui_obj(s_banner);
    lv_obj_set_size(s_b_ack, 130, 56);
    lv_obj_align(s_b_ack, LV_ALIGN_RIGHT_MID, -8, 0);
    lv_obj_set_style_border_width(s_b_ack, 2, 0);
    lv_obj_set_style_radius(s_b_ack, 6, 0);
    lv_obj_set_style_bg_opa(s_b_ack, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(s_b_ack, lv_color_black(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(s_b_ack, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_add_flag(s_b_ack, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_b_ack, 4);
    lv_obj_add_event_cb(s_b_ack, ack_click_cb, LV_EVENT_CLICKED, NULL);
    s_b_ack_lbl = lv_label_create(s_b_ack);
    lv_obj_set_style_text_font(s_b_ack_lbl, &nd_ui_18, 0);
    lv_obj_set_style_text_letter_space(s_b_ack_lbl, 1, 0);
    lv_label_set_text(s_b_ack_lbl, "ACK");
    lv_obj_center(s_b_ack_lbl);

    lv_timer_create(flash_timer_cb, 500, NULL);   /* 1 Hz flash: 500 ms bright, 500 ms dim */
}

void ui_frame_create(void)
{
    frame_styles_init();

    lv_obj_t *scr = lv_screen_active();
    lv_obj_remove_style_all(scr);
    lv_obj_add_style(scr, &s_st_screen, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    create_status_bar(scr);

    s_content = ui_obj(scr);
    lv_obj_set_pos(s_content, 0, UI_SB_H);
    lv_obj_set_size(s_content, UI_W, UI_CONTENT_H);
    lv_obj_remove_flag(s_content, LV_OBJ_FLAG_CLICKABLE);

    create_tab_bar(scr);
    create_banner(scr);   /* last = topmost; never overlaps the tab bar */
}

lv_obj_t *ui_frame_content(void) { return s_content; }

void ui_frame_set_tab(int idx)
{
    for (int i = 0; i < UI_PAGE_COUNT; i++) {
        if (i == idx) {
            lv_obj_add_state(s_tab[i], LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(s_tab[i], LV_STATE_CHECKED);
        }
    }
}

void ui_frame_theme_changed(void)
{
    frame_styles_set();
    banner_colors();
    lv_label_set_text(s_theme_lbl, ui_theme_name(ui_theme_id()));
    lv_obj_report_style_change(NULL);
    lv_obj_invalidate(lv_screen_active());
}

/* ---- Per-tick update --------------------------------------------------------------- */
static void update_time(const ui_tick_t *t)
{
    char a[24], b[24] = "";
    if (t->utc > 0) {
        time_t s = (time_t)(t->utc / 1000);
        struct tm g, l;
        gmtime_r(&s, &g);
        localtime_r(&s, &l);
        snprintf(a, sizeof a, "%02d:%02d UTC", g.tm_hour, g.tm_min);
        strftime(b, sizeof b, "%H:%M %Z", &l);
    } else {
        snprintf(a, sizeof a, "--:-- UTC");
    }
    set_text(s_utc, a);
    set_text(s_local, b);
}

static void update_position(const ui_tick_t *t)
{
    char txt[40], det[56] = "";
    ui_tone_t det_tone = UI_TONE_DIM;
    badge_var_t v = BV_NONE;
    double st = 0.0;

    if (!ui_get(t->snap, ND_F_INTEGRITY_STATE, t->now, &st)) {
        snprintf(txt, sizeof txt, "---");
        snprintf(det, sizeof det, "NO POSITION DATA");
    } else {
        double sats, hdop, r;
        char ep[24];
        switch ((nd_integrity_t)(int)st) {
        case ND_INTEGRITY_TRUSTED:
        case ND_INTEGRITY_UNKNOWN:
            v = st == ND_INTEGRITY_TRUSTED ? BV_OK : BV_WARN;
            snprintf(txt, sizeof txt, st == ND_INTEGRITY_TRUSTED ? "GPS" : "GPS?");
            if (ui_get(t->snap, ND_F_GNSS_SATS, t->now, &sats) && ui_get(t->snap, ND_F_GNSS_HDOP, t->now, &hdop)) {
                snprintf(det, sizeof det, "%.0f SATS \xC2\xB7 HDOP %.1f", sats, hdop);
            } else if (st != ND_INTEGRITY_TRUSTED) {
                snprintf(det, sizeof det, "CHECKING GNSS");
            }
            break;
        case ND_INTEGRITY_SUSPECT:
            v = BV_WARN;
            snprintf(txt, sizeof txt, "GPS?");
            snprintf(det, sizeof det, "GNSS SUSPECT");
            det_tone = UI_TONE_WARN;
            break;
        case ND_INTEGRITY_REJECTED:
        case ND_INTEGRITY_LOST:
            v = BV_AL;
            if (ui_get(t->snap, ND_F_EP_RADIUS, t->now, &r)) {
                ui_fmt_dist_m(ep, sizeof ep, r);
                snprintf(txt, sizeof txt, "EP \xC2\xB1%s %s", ep, ui_unit_dist());
            } else {
                snprintf(txt, sizeof txt, "EP");
            }
            snprintf(det, sizeof det, st == ND_INTEGRITY_REJECTED ? "GNSS REJECTED" : "GNSS LOST");
            det_tone = UI_TONE_AL;
            break;
        default:   /* EP_INVALID */
            v = BV_AL;
            snprintf(txt, sizeof txt, "---");
            snprintf(det, sizeof det, "POSITION UNKNOWN");
            det_tone = UI_TONE_AL;
            break;
        }
    }
    set_badge(s_pos_badge, &s_pos_var, v, txt);
    set_text(s_pos_detail, det);
    ui_set_tone(s_pos_detail, det_tone);
}

static void update_alarms(const ui_tick_t *t)
{
    const alm_counts_t *c = &t->counts;
    char txt[24];
    if (c->total == 0) {
        set_hidden(s_alm_badge, true);
        set_hidden(s_alm_none, false);
        set_text(s_alm_none, "NO ALARMS");
    } else if (c->unacked == 0) {
        set_hidden(s_alm_badge, true);
        set_hidden(s_alm_none, false);
        snprintf(txt, sizeof txt, "%u ACKED", (unsigned)c->total);
        set_text(s_alm_none, txt);
    } else {
        badge_var_t v = c->high_unacked ? BV_AL : c->medium_unacked ? BV_WARN : BV_NONE;
        if (v == BV_NONE) {
            snprintf(txt, sizeof txt, "%u NOTICE%s", (unsigned)c->unacked, c->unacked == 1 ? "" : "S");
        } else {
            snprintf(txt, sizeof txt, "%u ALARM%s", (unsigned)c->unacked, c->unacked == 1 ? "" : "S");
        }
        set_hidden(s_alm_badge, false);
        set_hidden(s_alm_none, true);
        set_badge(s_alm_badge, &s_alm_var, v, txt);
    }
}

static void update_engine(const ui_tick_t *t)
{
    double st, run = 0.0;
    if (ui_get(t->snap, ND_F_ENGINE_STATE, t->now, &st) && (int)st == ND_ENGINE_ON) {
        ui_get(t->snap, ND_F_ENGINE_RUN_S, t->now, &run);
        unsigned s = run > 0 ? (unsigned)run : 0u;
        char txt[24];
        snprintf(txt, sizeof txt, "ENGINE %u:%02u", s / 3600u, (s / 60u) % 60u);
        set_hidden(s_eng_badge, false);
        set_badge(s_eng_badge, &s_eng_var, BV_WARN, txt);
    } else {
        set_hidden(s_eng_badge, true);
    }
}

static void update_leds(const ui_tick_t *t)
{
    bool n2k_alive = false;
    unsigned ble_mask = 0;
    for (int f = 0; f < ND_F_COUNT; f++) {
        const nd_value_t *v = &t->snap->f[f];
        if (v->t == 0 || !bd_is_fresh(v, (nd_field_t)f, t->now)) {
            continue;
        }
        if (ND_SRC_IS_N2K(v->src)) {
            n2k_alive = true;
        } else if (ND_SRC_IS_BLE(v->src) && ND_SRC_INDEX(v->src) < 8) {
            ble_mask |= 1u << ND_SRC_INDEX(v->src);
        }
    }
    int ble_n = 0;
    for (unsigned m = ble_mask; m; m &= m - 1) {
        ble_n++;
    }
    /* BLE n/m: Victron devices plus added RuuviTags, n = heard recently. */
    int tags_heard = 0, tags_added = 0;
    app_ruuvi_count(t->now, &tags_heard, &tags_added);
    ble_n += tags_heard;
    set_led(0, !t->n2k_ok ? LED_BAD : n2k_alive ? LED_ON : LED_OFF);
    set_led(1, !t->ble_ok ? LED_BAD : ble_n > 0 ? LED_ON : LED_OFF);
    set_led(2, t->sd_ok ? LED_ON : LED_OFF);
    char b[32];
    snprintf(b, sizeof b, "BLE %d/%d", ble_n, SET_VIC_SLOTS + tags_added);
    set_text(s_led_lbl[1], b);
}

static void update_banner(const ui_tick_t *t)
{
    const alm_banner_t *b = &t->banner;
    /* Low: status bar only (SPEC 8). Acknowledged: status bar only too (owner
     * decision 2026-11-15: an acked banner is in the way). alm_get_banner()
     * prefers unacked alarms, so an acked banner means all alarms are acked.
     * A returning or escalating alarm is un-acked by the alarm manager and the
     * banner comes back. */
    bool show = b->valid && b->prio >= ALM_PRIO_MEDIUM && !b->acked;
    if (!show) {
        set_hidden(s_banner, true);
        s_b_flashing = false;
        return;
    }
    s_b_prio = b->prio;
    s_b_acked = b->acked;
    s_b_flashing = (b->prio == ALM_PRIO_HIGH) && !b->acked;

    char type[96];
    int n = snprintf(type, sizeof type, "%s \xC2\xB7 %s%s", b->prio == ALM_PRIO_HIGH ? "ALARM" : "WARNING",
                     alarm_title(b->id), b->active ? "" : " (CLEARED)");
    if (b->more && n > 0 && (size_t)n < sizeof type) {
        snprintf(type + n, sizeof type - (size_t)n, "  +%u MORE", (unsigned)b->more);
    }
    set_text(s_b_type, type);
    set_text(s_b_msg, b->text);
    set_text(s_b_ack_lbl, b->acked ? "ACKED" : "ACK");
    if (b->acked) {
        lv_obj_remove_flag(s_b_ack, LV_OBJ_FLAG_CLICKABLE);
    } else {
        lv_obj_add_flag(s_b_ack, LV_OBJ_FLAG_CLICKABLE);
    }
    banner_colors();
    set_hidden(s_banner, false);
}

void ui_frame_update(const ui_tick_t *t)
{
    update_time(t);
    update_position(t);
    update_alarms(t);
    update_engine(t);
    set_hidden(s_mute_badge, !t->ais_muted);
    update_leds(t);
    update_banner(t);
    for (int i = 0; i < UI_PAGE_COUNT; i++) {
        set_hidden(s_tab_dot[i], !t->tab_alarm[i]);
    }
}

/* Redraw benchmark: change a status-bar label so a real, small region is invalidated. */
void ui_frame_bench_poke(int i)
{
    char b[24];
    snprintf(b, sizeof b, "%02d:%02d UTC", (i / 60) % 24, i % 60);
    lv_label_set_text(s_utc, b);
}
