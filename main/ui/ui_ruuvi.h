/**
 * @file ui_ruuvi.h
 * @brief RuuviTag screens (wave 7, R6; SPEC 18, mockup v0.12): shared helpers and the calls between
 *        the Weather page, the On board view (ui_page_onboard.c) and Settings > RuuviTags.
 *        All functions: UI task, ui_lock held.
 */
#pragma once

#include "app_ruuvi.h"
#include "app_weather.h"
#include "ui_priv.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- On board view (inside the Weather page) ------------------------------------------------ */
void ui_onboard_create(lv_obj_t *page);          /**< hidden container, 1000 x 464 */
void ui_onboard_set_visible(bool visible);       /**< showing it reads the history again */
/** aw may be NULL (no weather snapshot yet); now_s = UTC seconds, 0 = unknown. */
void ui_onboard_update(const bd_snapshot_t *snap, nd_time_ms_t now, const aw_snapshot_t *aw, uint32_t now_s);
void ui_onboard_theme(void);
void ui_onboard_show_list(void);                 /**< close an open tag graph */
void ui_onboard_show_tag(int slot);              /**< open the graph of a slot */
void ui_onboard_set_span(bool week);

/* ---- Settings > RuuviTags -------------------------------------------------------------------- */
typedef enum { UI_RUU_LIST = 0, UI_RUU_ADD, UI_RUU_EDIT } ui_ruu_view_t;
/** Go to Settings > RuuviTags: the list, or the edit page of a slot. */
void ui_settings_open_ruuvi(int slot);
/** Choose what the section shows the next time it is built (ADD: the first nearby tag). */
void ui_set_ruuvi_want(ui_ruu_view_t view, int slot);
#if CONFIG_ND_PERF
/** Test aid: build the given view now if the section is open. */
void ui_set_ruuvi_perf(ui_ruu_view_t view, int slot);
#endif

/* ---- Shared helpers (ui_ruuvi.c) ------------------------------------------------------------- */
#define RUU_MIDDOT "\xC2\xB7"
#define RUU_DEG    "\xC2\xB0"

double ui_ruu_temp(double kelvin);               /**< display unit (NAN stays NAN) */
double ui_ruu_temp_c(double celsius);
/** "19.4" or "---". */
void ui_ruu_num(char *b, size_t n, double v, int decimals);
/** "barometer", "Outside air", "Cabin · barometer" ... without repeating the tag's name; "" if no use. */
void ui_ruu_use_text(char *b, size_t n, const set_ruuvi_tag_t *c);
/** "3 s", "5 min", "2 h", "3 d" */
void ui_ruu_age(char *b, size_t n, uint32_t seconds);
bool ui_ruu_batt_low(const ruu_info_t *i);       /**< the alarm's limits (mon.h), without the delay */
/** Words for a 3-hour pressure change in hPa. */
const char *ui_ruu_trend_word(double d_hpa);
/** true from "falling" on: shown in amber. */
bool ui_ruu_trend_warn(double d_hpa);

void ui_ruu_set_text(lv_obj_t *l, const char *t);
void ui_ruu_set_hidden(lv_obj_t *o, bool hidden);
/** Button (panel2 style) with a centred label; cb gets user data `ud`. */
lv_obj_t *ui_ruu_btn(lv_obj_t *parent, int x, int y, int w, int h, const lv_font_t *f, const char *txt,
                     lv_event_cb_t cb, intptr_t ud, lv_obj_t **lbl);
/** Coloured pill: tone OK or WARN, filled = 20 % background without border. */
void ui_ruu_pill(lv_obj_t *label, ui_tone_t tone, bool border);

/* Joined segmented control (mockup .seg). */
#define UI_SEG_MAX 3
typedef struct {
    lv_obj_t *box, *btn[UI_SEG_MAX], *lbl[UI_SEG_MAX];
    int       n, sel;
    unsigned  off;                                /**< bit i: greyed out */
} ui_seg_t;
/** Each segment is widths[i] px; height h (>= 44). cb gets user data = segment index. */
void ui_seg_create(ui_seg_t *s, lv_obj_t *parent, int x, int y, const int *widths, int h,
                   const char *const *names, int n, lv_event_cb_t cb);
void ui_seg_set(ui_seg_t *s, int sel, unsigned off);
void ui_seg_apply(ui_seg_t *s);                   /**< after a theme change */

/* Drawing into a layer (DRAW_MAIN callbacks). */
void ui_dr_line(lv_layer_t *l, lv_color_t c, int w, float x1, float y1, float x2, float y2, int dash, int gap);
void ui_dr_text(lv_layer_t *l, const lv_font_t *f, lv_color_t c, lv_text_align_t al, int x, int y, int w,
                const char *s);
void ui_dr_dot(lv_layer_t *l, lv_color_t c, float cx, float cy, int r);
/** Small filled triangle, apex up or down, in a 14 x 12 object. */
lv_obj_t *ui_ruu_triangle(lv_obj_t *parent);
void ui_ruu_triangle_set(lv_obj_t *tri, bool down, bool warn);

/** Dashed line at any angle (LVGL dashes only level and upright lines). *phase carries the pattern over to
 *  the next segment of a polyline; start with 0. */
void ui_dr_dashed(lv_layer_t *l, lv_color_t c, int w, float x1, float y1, float x2, float y2, float dash,
                  float gap, float *phase);
/** Upper case for the small caps labels: ASCII and å ä ö. */
void ui_ruu_upper(char *s);
/** Time-axis labels for a window [from_s, to_s] relative to now (seconds; from negative). */
typedef void (*ui_tick_fn)(void *ctx, double rel_s, const char *text, bool midnight);
/** utc_now 0: ages ("-12 h"); otherwise local clock hours every 4 h, or weekdays for spans over two days.
 *  "now" at the right end when end_now. */
void ui_ruu_time_ticks(uint32_t utc_now, double from_s, double to_s, bool end_now, ui_tick_fn fn, void *ctx);

#ifdef __cplusplus
}
#endif
