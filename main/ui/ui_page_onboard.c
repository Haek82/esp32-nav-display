/**
 * @file ui_page_onboard.c
 * @brief Weather > On board (wave 7, R6; SPEC 18 F-RUU-4, mockup v0.12 pOnboard() / pTag()): barometer
 *        panel, one card per RuuviTag, and the graph of one tag. Part of the Weather page, not a tab.
 *
 * History (app_ruuvi_series / app_ruuvi_range) is read into static PSRAM buffers only when the view or a
 * graph opens, the span changes, the set of tags or of heard tags changes, or a new 5-minute bucket starts.
 * Charts are plain objects with one DRAW_MAIN callback over those buffers; no lock is held while drawing.
 * Cards are rebuilt only when the set of tags, their names or uses change.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "nm_units.h"
#include "ui_ruuvi.h"

#define SPARK_N       144
#define BARO_N        336
#define DET_N         288
#define BARO_PLOT_W   750
#define DET_PLOT_W    718
#define DET_PLOT_H    372
#define OBS_MAX_AGE_S (6u * 3600u)

typedef struct {
    lv_obj_t *card, *name, *use, *pill, *t_val, *t_unit, *h_val, *h_unit, *spark, *foot;
    int       slot;
    bool      warn;
    int       n;                        /* sparkline points */
    double    lo, hi;                   /* K, NAN = no history */
} card_t;

static EXT_RAM_BSS_ATTR struct {          /* widget pointers: PSRAM, not internal RAM */
    lv_obj_t *root, *hdr, *add;
    ui_seg_t  span;
    bool      week, visible;
    /* barometer */
    lv_obj_t *bpanel, *b_lbl, *b_row, *b_val, *b_unit, *b_tri, *b_trend, *b_fmi, *b_sw, *b_lm, *b_lf, *b_dash[3], *b_plot;
    lv_obj_t *b_none;
    int       baro_slot, baro_n;
    /* cards */
    lv_obj_t *grid;
    card_t    c[RUU_SLOTS];
    int       ncards;
    uint32_t  layout_key, data_key;
    /* tag graph */
    lv_obj_t *det, *d_back, *d_name, *d_use, *d_set, *d_leg[2], *d_sw[2], *d_plot, *d_left, *d_right;
    lv_obj_t *d_now_t, *d_now_tu, *d_now_h, *d_now_hu, *d_kv[6], *d_foot;
    ui_seg_t  d_span;
    int       det_slot;                 /* -1 = list */
    int       det_n;
    set_ruuvi_tag_t det_cfg;
    uint32_t  det_key;
    /* drawing inputs */
    const aw_snapshot_t *aw;
    uint32_t  now_s, utc;               /* weather clock / history clock (0 = history has no UTC) */
    uint32_t  fc_key;
    nd_time_ms_t now;
} s;

static EXT_RAM_BSS_ATTR ruu_hist_point_t s_spark[RUU_SLOTS][SPARK_N];   /* 18 KB, PSRAM */
static EXT_RAM_BSS_ATTR ruu_hist_point_t s_baro[BARO_N];                /* 5 KB */
static EXT_RAM_BSS_ATTR ruu_hist_point_t s_det_t[DET_N], s_det_h[DET_N];/* 9 KB */

static int64_t span_ms(void) { return s.week ? RUU_SPAN_7D_MS : RUU_SPAN_24H_MS; }
static double  span_s(void) { return (double)span_ms() / 1000.0; }
static const char *span_name(void) { return s.week ? "7 d" : "24 h"; }

static lv_obj_t *mk_obj(lv_obj_t *p, int x, int y, int w, int h)
{
    lv_obj_t *o = ui_obj(p);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *mk_panel(lv_obj_t *p, int x, int y, int w, int h)
{
    lv_obj_t *o = mk_obj(p, x, y, w, h);
    lv_obj_add_style(o, ui_st()->panel, 0);
    return o;
}

static lv_obj_t *mk_lbl(lv_obj_t *p, const lv_font_t *f, ui_tone_t tone, int x, int y, int w)
{
    lv_obj_t *l = ui_label(p, f, tone, "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(l, w, f->line_height);
    lv_obj_set_pos(l, x, y);
    return l;
}

static lv_obj_t *mk_row(lv_obj_t *p, int x, int y, int w, int h)
{
    lv_obj_t *r = mk_obj(p, x, y, w, h);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(r, 4, 0);
    return r;
}

/* A unit label next to a big number: lift it to the number's baseline. */
static lv_obj_t *mk_unit(lv_obj_t *row, const lv_font_t *f, const lv_font_t *num)
{
    lv_obj_t *l = ui_label(row, f, UI_TONE_DIM, "");
    lv_obj_set_style_translate_y(l, -(num->base_line - f->base_line), 0);
    return l;
}

static lv_obj_t *mk_swatch(lv_obj_t *p, int x, int y, int w)
{
    lv_obj_t *o = mk_obj(p, x, y, w, 2);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

/* ---- History --------------------------------------------------------------------------------- */
static void load_cards(void)
{
    for (int i = 0; i < s.ncards; i++) {
        card_t *c = &s.c[i];
        c->n = (int)app_ruuvi_series(c->slot, RUU_Q_TEMP, span_ms(), s_spark[i], SPARK_N);
        if (!app_ruuvi_range(c->slot, RUU_Q_TEMP, span_ms(), &c->lo, &c->hi)) {
            c->lo = c->hi = NAN;
        }
        lv_obj_invalidate(c->spark);
    }
    s.baro_n = s.baro_slot >= 0
                   ? (int)app_ruuvi_series(s.baro_slot, RUU_Q_PRESSURE, span_ms(), s_baro, BARO_N) : 0;
    lv_obj_invalidate(s.b_plot);
}

static void load_detail(void)
{
    s.det_n = (int)app_ruuvi_series(s.det_slot, RUU_Q_TEMP, span_ms(), s_det_t, DET_N);
    const int nh = (int)app_ruuvi_series(s.det_slot, RUU_Q_RH, span_ms(), s_det_h, DET_N);
    if (nh < s.det_n) {
        s.det_n = nh;
    }
    lv_obj_invalidate(s.d_plot);
}

/* ---- Sparkline of a card ---------------------------------------------------------------------- */
static void spark_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    const int idx = (int)(intptr_t)lv_event_get_user_data(e);
    const card_t *c = &s.c[idx];
    if (c->n < 2 || isnan(c->lo)) {
        return;
    }
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    const float w = (float)lv_area_get_width(&a), h = (float)lv_area_get_height(&a);
    double lo = INFINITY, hi = -INFINITY;
    for (int i = 0; i < c->n; i++) {
        const double v = s_spark[idx][i].v;
        if (!isnan(v)) {
            lo = fmin(lo, v);
            hi = fmax(hi, v);
        }
    }
    if (!isfinite(lo)) {
        return;
    }
    if (hi - lo < 0.5) {                      /* a flat line stays flat, not magnified noise */
        const double m = (hi + lo) / 2.0;
        lo = m - 0.25;
        hi = m + 0.25;
    }
    const lv_color_t col = c->warn ? ui_theme()->warn : ui_theme()->acc;
    const int64_t end = s_spark[idx][c->n - 1].t_ms;
    float px = NAN, py = NAN;
    for (int i = 0; i < c->n; i++) {
        const double v = s_spark[idx][i].v;
        if (isnan(v)) {
            px = NAN;
            continue;
        }
        const float x = (float)a.x1 + w - 2.0f - (float)((double)(end - s_spark[idx][i].t_ms) / (double)span_ms()) * (w - 3.0f);
        const float y = (float)a.y1 + h - 4.0f - (float)((v - lo) / (hi - lo)) * (h - 8.0f);
        if (!isnan(px)) {
            ui_dr_line(layer, col, 2, px, py, x, y, 0, 0);
        } else if (i + 1 >= c->n || isnan(s_spark[idx][i + 1].v)) {
            ui_dr_dot(layer, col, x, y, 1);
        }
        px = x;
        py = y;
    }
}

/* ---- Barometer chart -------------------------------------------------------------------------- */
typedef struct {
    lv_layer_t *l;
    int   x0, y0, iw, ih, h, right;
    double from, to;
    bool   hours_only;
} axis_t;

static float ax_x(const axis_t *a, double rel)
{
    return (float)a->x0 + (float)((rel - a->from) / (a->to - a->from)) * (float)a->iw;
}

static void ax_tick(void *ctx, double rel, const char *text, bool midnight)
{
    const axis_t *a = ctx;
    const ui_theme_t *th = ui_theme();
    const float x = ax_x(a, rel);
    const bool is_now = strcmp(text, "now") == 0;
    if (x < (float)a->x0 + 12 || (!is_now && x > (float)(a->x0 + a->iw) - 34 && a->to == 0.0)) {
        return;                              /* would collide with the axis labels or with "now" */
    }
    if (!is_now) {
        ui_dr_line(a->l, th->grid, 1, x, (float)a->y0, x, (float)(a->y0 + a->ih), 0, 0);
    }
    int bx = (int)x - 24;
    if (bx > a->right - 48) {
        bx = a->right - 48;
    }
    char hh[8];
    if (a->hours_only && strlen(text) == 5 && text[2] == ':') {
        snprintf(hh, sizeof hh, "%.2s", text);      /* the barometer axis has two days: hours only */
        text = hh;
    }
    ui_dr_text(a->l, &nd_ui_12, midnight ? th->tx : th->dim, LV_TEXT_ALIGN_CENTER, bx, a->y0 + a->ih + 4, 48, text);
}

static bool fc_in_view(void)
{
    return !s.week && s.utc && s.aw && s.aw->have_forecast && s.now_s;
}

static void baro_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t ar;
    lv_obj_get_coords(o, &ar);
    const ui_theme_t *th = ui_theme();
    const int L = 46, R = 10, T = 8, B = 20;
    const bool fcv = fc_in_view();
    axis_t a = { .l = layer, .x0 = ar.x1 + L, .y0 = ar.y1 + T, .iw = lv_area_get_width(&ar) - L - R,
                 .ih = lv_area_get_height(&ar) - T - B, .right = ar.x2, .from = -span_s(), .to = fcv ? 86400.0 : 0.0, .hours_only = fcv };
    const int64_t end = s.baro_n ? s_baro[s.baro_n - 1].t_ms : 0;
    const wx_series_t *f = fcv ? &s.aw->forecast : NULL;

    double lo = INFINITY, hi = -INFINITY;
    for (int i = 0; i < s.baro_n; i++) {
        if (!isnan(s_baro[i].v)) {
            lo = fmin(lo, s_baro[i].v / 100.0);
            hi = fmax(hi, s_baro[i].v / 100.0);
        }
    }
    for (int i = 0; f && i < f->n; i++) {
        const double rel = (double)f->rows[i].t - (double)s.now_s;
        const float v = wx_series_value(f, (unsigned)i, WX_FC_PRES);
        if (!isnan(v) && rel >= -6 * 3600.0 && rel <= a.to) {
            lo = fmin(lo, (double)v);
            hi = fmax(hi, (double)v);
        }
    }
    if (!isfinite(lo)) {
        lo = 1008.0;
        hi = 1016.0;
    }
    lo = floor((lo - 1.0) / 4.0) * 4.0;
    hi = ceil((hi + 1.0) / 4.0) * 4.0;
    const double range = hi - lo;
    const double step = range <= 12 ? 4 : range <= 32 ? 8 : 16;
    char b[16];
    for (double v = lo; v <= hi + 0.1; v += step) {
        const float y = (float)(a.y0 + a.ih) - (float)((v - lo) / range) * (float)a.ih;
        ui_dr_line(layer, th->grid, 1, (float)a.x0, y, (float)(a.x0 + a.iw), y, 0, 0);
        snprintf(b, sizeof b, "%.0f", v);
        ui_dr_text(layer, &nd_ui_12, th->dim, LV_TEXT_ALIGN_RIGHT, ar.x1, (int)y - 8, L - 7, b);
    }
    ui_ruu_time_ticks(s.utc, a.from, a.to, !fcv, ax_tick, &a);

#define PY(v) ((float)(a.y0 + a.ih) - (float)(((v) - lo) / range) * (float)a.ih)
    float px = NAN, py = NAN, phase = 0.0f;
    for (int i = 0; f && i < f->n; i++) {
        const double rel = (double)f->rows[i].t - (double)s.now_s;
        const float v = wx_series_value(f, (unsigned)i, WX_FC_PRES);
        if (isnan(v) || rel < -6 * 3600.0 || rel > a.to) {
            px = NAN;
            continue;
        }
        const float x = ax_x(&a, rel), y = PY((double)v);
        if (!isnan(px)) {
            ui_dr_dashed(layer, th->acc, 2, px, py, x, y, 6.0f, 4.0f, &phase);
        }
        px = x;
        py = y;
    }
    px = NAN;
    for (int i = 0; i < s.baro_n; i++) {
        if (isnan(s_baro[i].v)) {
            px = NAN;
            continue;
        }
        const float x = ax_x(&a, -(double)(end - s_baro[i].t_ms) / 1000.0), y = PY(s_baro[i].v / 100.0);
        if (!isnan(px)) {
            ui_dr_line(layer, th->tx, 3, px, py, x, y, 0, 0);
        } else if (i + 1 >= s.baro_n || isnan(s_baro[i + 1].v)) {
            ui_dr_dot(layer, th->tx, x, y, 2);
        }
        px = x;
        py = y;
    }
#undef PY
    if (fcv) {
        const float x = ax_x(&a, 0.0);
        ui_dr_line(layer, th->dim, 1, x, (float)ar.y1, x, (float)(a.y0 + a.ih), 3, 3);
        ui_dr_text(layer, &nd_ui_12, th->tx, LV_TEXT_ALIGN_LEFT, (int)x + 5, ar.y1, 40, "now");
    }
}

/* ---- Tag graph --------------------------------------------------------------------------------- */
static void detail_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t ar;
    lv_obj_get_coords(o, &ar);
    const ui_theme_t *th = ui_theme();
    const int L = 44, R = 44, T = 10, B = 26;
    axis_t a = { .l = layer, .x0 = ar.x1 + L, .y0 = ar.y1 + T, .iw = DET_PLOT_W - L - R, .ih = DET_PLOT_H - T - B,
                 .right = ar.x2, .from = -span_s(), .to = 0.0 };
    const set_ruuvi_tag_t *cfg = &s.det_cfg;

    double lo = INFINITY, hi = -INFINITY, hmin = 100.0;
    for (int i = 0; i < s.det_n; i++) {
        const double v = ui_ruu_temp(s_det_t[i].v);
        if (!isnan(v)) {
            lo = fmin(lo, v);
            hi = fmax(hi, v);
        }
        if (!isnan(s_det_h[i].v)) {
            hmin = fmin(hmin, s_det_h[i].v * 100.0);
        }
    }
    if (cfg->lo_en) {
        lo = fmin(lo, ui_ruu_temp_c(cfg->lo_c));
        hi = fmax(hi, ui_ruu_temp_c(cfg->lo_c));
    }
    if (cfg->hi_en) {
        lo = fmin(lo, ui_ruu_temp_c(cfg->hi_c));
        hi = fmax(hi, ui_ruu_temp_c(cfg->hi_c));
    }
    if (!isfinite(lo)) {
        lo = 10.0;
        hi = 20.0;
    }
    const double sp = fmax(4.0, hi - lo);
    const double st = sp > 70 ? 40 : sp > 30 ? 20 : sp > 12 ? 10 : sp > 6 ? 4 : 2;
    lo = floor((lo - 0.5) / st) * st;
    hi = ceil((hi + 0.5) / st) * st;
    const double hl = hmin < 20.0 ? 0.0 : 20.0;
#define PY(v) ((float)(a.y0 + a.ih) - (float)(((v) - lo) / (hi - lo)) * (float)a.ih)
#define HY(h) ((float)(a.y0 + a.ih) - (float)(((h) - hl) / (100.0 - hl)) * (float)a.ih)
    char b[32];
    for (double v = lo; v <= hi + 0.1; v += st) {
        const float y = PY(v);
        ui_dr_line(layer, th->grid, 1, (float)a.x0, y, (float)(a.x0 + a.iw), y, 0, 0);
        snprintf(b, sizeof b, "%.0f", v);
        ui_dr_text(layer, &nd_ui_14, th->dim, LV_TEXT_ALIGN_RIGHT, ar.x1, (int)y - 8, L - 8, b);
    }
    for (double h = hl > 0 ? 20.0 : 0.0; h <= 100.1; h += 20.0) {
        snprintf(b, sizeof b, "%.0f", h);
        ui_dr_text(layer, &nd_ui_14, th->warn, LV_TEXT_ALIGN_LEFT, a.x0 + a.iw + 6, (int)HY(h) - 8, R - 6, b);
    }
    ui_ruu_time_ticks(s.utc, a.from, a.to, true, ax_tick, &a);

    const int64_t end = s.det_n ? s_det_t[s.det_n - 1].t_ms : 0;
    for (int q = 0; q < 2; q++) {                         /* humidity below, temperature on top */
        const ruu_hist_point_t *p = q ? s_det_t : s_det_h;
        const lv_color_t col = q ? th->acc : th->warn;
        float px = NAN, py = NAN, lx = NAN, ly = NAN;
        for (int i = 0; i < s.det_n; i++) {
            const double v = q ? ui_ruu_temp(p[i].v) : p[i].v * 100.0;
            if (isnan(v)) {
                px = NAN;
                continue;
            }
            const float x = ax_x(&a, -(double)(end - p[i].t_ms) / 1000.0), y = q ? PY(v) : HY(v);
            if (!isnan(px)) {
                ui_dr_line(layer, col, q ? 3 : 2, px, py, x, y, 0, 0);
            } else if (i + 1 >= s.det_n || isnan(p[i + 1].v)) {
                ui_dr_dot(layer, col, x, y, 2);
            }
            px = lx = x;
            py = ly = y;
        }
        if (!isnan(lx) && !isnan(px)) {
            ui_dr_dot(layer, col, lx, ly, 4);
        }
    }
    /* alarm limits that are switched on */
    const struct { bool en; float y; double val; const char *fmt; bool right; } lim[3] = {
        { cfg->lo_en, PY(ui_ruu_temp_c(cfg->lo_c)), ui_ruu_temp_c(cfg->lo_c), "alarm %.1f " RUU_DEG "%s", false },
        { cfg->hi_en, PY(ui_ruu_temp_c(cfg->hi_c)), ui_ruu_temp_c(cfg->hi_c), "alarm %.1f " RUU_DEG "%s", false },
        { cfg->rh_en && cfg->rh_pct >= hl, HY(cfg->rh_pct), cfg->rh_pct, "humidity alarm %.0f %%", true },
    };
    for (int i = 0; i < 3; i++) {
        if (!lim[i].en) {
            continue;
        }
        ui_dr_line(layer, th->al, 1, (float)a.x0, lim[i].y, (float)(a.x0 + a.iw), lim[i].y, 8, 5);
        snprintf(b, sizeof b, lim[i].fmt, lim[i].val, ui_unit_temp());
        ui_dr_text(layer, &nd_ui_12, th->al, lim[i].right ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT,
                   lim[i].right ? a.x0 + a.iw - 186 : a.x0 + 6, (int)lim[i].y - 17, 180, b);
    }
#undef PY
#undef HY
}

/* ---- Events ------------------------------------------------------------------------------------- */
static void refresh_now(void);

static void card_cb(lv_event_t *e)
{
    ui_onboard_show_tag((int)(intptr_t)lv_event_get_user_data(e));
}

static void span_cb(lv_event_t *e)
{
    ui_onboard_set_span((int)(intptr_t)lv_event_get_user_data(e) == 1);
}

static void add_cb(lv_event_t *e)
{
    (void)e;
    ui_settings_open_ruuvi(-1);
}

static void back_cb(lv_event_t *e)
{
    (void)e;
    ui_onboard_show_list();
    refresh_now();
}

static void set_cb(lv_event_t *e)
{
    (void)e;
    if (s.det_slot >= 0) {
        ui_settings_open_ruuvi(s.det_slot);
    }
}

/* ---- Cards ---------------------------------------------------------------------------------------- */
static void card_build(int i, int slot, bool big, int x, int y, int w, int h)
{
    card_t *c = &s.c[i];
    memset(c, 0, sizeof *c);
    c->slot = slot;
    c->lo = c->hi = NAN;
    c->card = mk_panel(s.grid, x, y, w, h);
    lv_obj_add_flag(c->card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c->card, card_cb, LV_EVENT_CLICKED, (void *)(intptr_t)slot);
    const int iw = w - 2;
    c->name = mk_lbl(c->card, big ? &nd_ui_18 : &nd_ui_15, UI_TONE_TX, 12, big ? 7 : 5, 180);
    c->use = mk_lbl(c->card, &nd_ui_12, UI_TONE_DIM, iw - 12 - 120, big ? 10 : 7, 120);
    lv_obj_set_style_text_align(c->use, LV_TEXT_ALIGN_RIGHT, 0);
    c->pill = ui_label(c->card, &nd_ui_12, UI_TONE_WARN, "");
    lv_obj_align(c->pill, LV_ALIGN_TOP_RIGHT, -12, 5);
    if (big) {
        const int dy = (h - 190) / 2;
        lv_obj_t *r = mk_row(c->card, 12, 28, iw - 24, 58);
        c->t_val = ui_label(r, &nd_num_62, UI_TONE_TX, "");
        c->t_unit = mk_unit(r, &nd_ui_18, &nd_num_62);
        lv_obj_t *gap = mk_obj(r, 0, 0, 0, 1);
        lv_obj_set_flex_grow(gap, 1);
        c->h_val = ui_label(r, &nd_num_34, UI_TONE_TX, "");
        c->h_unit = mk_unit(r, &nd_ui_18, &nd_num_34);
        lv_obj_set_style_translate_y(c->h_val, -(nd_num_62.base_line - nd_num_34.base_line) - 1, 0);
        lv_obj_set_style_translate_y(c->h_unit, -(nd_num_62.base_line - nd_ui_18.base_line) - 1, 0);
        c->spark = mk_obj(c->card, 12, 92 + dy, 300, 54);
        c->foot = mk_lbl(c->card, &nd_ui_14, UI_TONE_DIM, 12, h - 29, iw - 20);
    } else {
        lv_obj_t *r = mk_row(c->card, 12, 27 + (h - 109) / 2, 196, 48);
        c->t_val = ui_label(r, &nd_num_42, UI_TONE_TX, "");
        c->t_unit = mk_unit(r, &nd_ui_15, &nd_num_42);
        lv_obj_t *gap = mk_obj(r, 0, 0, 6, 1);
        (void)gap;
        c->h_val = ui_label(r, &nd_num_24, UI_TONE_TX, "");
        c->h_unit = mk_unit(r, &nd_ui_14, &nd_num_24);
        lv_obj_set_style_translate_y(c->h_val, -(nd_num_42.base_line - nd_num_24.base_line), 0);
        lv_obj_set_style_translate_y(c->h_unit, -(nd_num_42.base_line - nd_ui_14.base_line), 0);
        c->spark = mk_obj(c->card, iw - 12 - 96, 36 + (h - 109) / 2, 96, 34);
        c->foot = mk_lbl(c->card, &nd_ui_14, UI_TONE_DIM, 12, h - 24, iw - 20);
    }
    lv_obj_add_event_cb(c->spark, spark_draw, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)i);
}

static void layout_build(const int *slots, int n, int baro_slot)
{
    lv_obj_clean(s.grid);
    s.ncards = n;
    s.baro_slot = baro_slot;
    const bool baro = baro_slot >= 0;
    const bool big = n <= 3;
    const int bh = !baro ? 48 : big ? 208 : 170;

    lv_obj_set_height(s.bpanel, bh);
    ui_ruu_set_hidden(s.b_none, baro);
    lv_obj_t *const parts[] = { s.b_lbl, s.b_row, s.b_tri, s.b_trend, s.b_fmi, s.b_plot, s.b_sw, s.b_lm,
                                s.b_lf, s.b_dash[0], s.b_dash[1], s.b_dash[2] };
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        ui_ruu_set_hidden(parts[i], !baro);
    }
    if (!baro) {
        ui_ruu_set_text(s.b_none, n ? "No barometer. Choose a tag for it in Settings " RUU_MIDDOT " RuuviTags "
                                      RUU_MIDDOT " Edit."
                                    : "No tags yet. Switch a RuuviTag on near the display and tap \"+ Add tag\".");
    } else {
        lv_obj_set_y(s.b_row, big ? 52 : 34);
        lv_obj_set_y(s.b_fmi, bh - 2 - 8 - 16);
        lv_obj_set_height(s.b_plot, bh - 2 - 26 - 4);
    }

    const int gy = 54 + bh + 10, gh = 464 - gy;
    lv_obj_set_pos(s.grid, 0, gy);
    lv_obj_set_size(s.grid, 1000, gh);
    const int rows = big ? 1 : 2;
    const int ch = (gh - (rows - 1) * 10) / rows;
    if (n > 6) {
        lv_obj_add_flag(s.grid, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(s.grid, LV_OBJ_FLAG_CLICKABLE);
    } else {
        lv_obj_scroll_to_y(s.grid, 0, LV_ANIM_OFF);
        lv_obj_remove_flag(s.grid, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(s.grid, LV_OBJ_FLAG_CLICKABLE);
    }
    for (int i = 0; i < n; i++) {
        card_build(i, slots[i], big, (i % 3) * 337, (i / 3) * (ch + 10), 326, ch);
    }
}

static void card_update(card_t *c, const ruu_info_t *in)
{
    char b[96], v[16], w[16];
    ui_ruu_set_text(c->name, in->cfg.name);
    const bool fresh_t = !isnan(in->temp_k), fresh_h = !isnan(in->rh);
    const bool high = in->cfg.hi_en && fresh_t && nm_k_to_c(in->temp_k) > in->cfg.hi_c;
    const bool low = in->cfg.lo_en && fresh_t && nm_k_to_c(in->temp_k) < in->cfg.lo_c;
    const bool humid = in->cfg.rh_en && fresh_h && in->rh * 100.0 > in->cfg.rh_pct;

    char pill[48] = "";
    if (!in->heard) {
        snprintf(pill, sizeof pill, "NO SIGNAL");
    } else {
        const char *a = high ? "HIGH" : low ? "LOW" : "";
        const char *hu = humid ? "HUMID" : "";
        const char *ba = ui_ruu_batt_low(in) ? "BATTERY" : "";
        snprintf(pill, sizeof pill, "%s%s%s%s%s", a, a[0] && hu[0] ? " " RUU_MIDDOT " " : "", hu,
                 (a[0] || hu[0]) && ba[0] ? " " RUU_MIDDOT " " : "", ba);
    }
    ui_ruu_set_text(c->pill, pill);
    ui_ruu_set_hidden(c->pill, !pill[0]);
    ui_ruu_pill(c->pill, UI_TONE_WARN, true);
    ui_ruu_use_text(b, sizeof b, &in->cfg);
    ui_ruu_set_text(c->use, b);
    ui_ruu_set_hidden(c->use, pill[0] != '\0');

    const bool warn = high || low || humid;
    lv_obj_set_style_border_color(c->card, warn ? ui_theme()->warn : ui_theme()->line, 0);
    if (warn != c->warn) {
        c->warn = warn;
        lv_obj_invalidate(c->spark);
    }

    ui_ruu_num(v, sizeof v, ui_ruu_temp(in->temp_k), 1);
    ui_ruu_set_text(c->t_val, v);
    ui_set_tone(c->t_val, warn && (high || low) ? UI_TONE_WARN : fresh_t ? UI_TONE_TX : UI_TONE_DIM);
    snprintf(b, sizeof b, RUU_DEG "%s", ui_unit_temp());
    ui_ruu_set_text(c->t_unit, b);
    ui_ruu_num(v, sizeof v, fresh_h ? in->rh * 100.0 : NAN, 0);
    ui_ruu_set_text(c->h_val, v);
    ui_set_tone(c->h_val, fresh_h ? UI_TONE_TX : UI_TONE_DIM);
    ui_ruu_set_text(c->h_unit, "%");

    char range[48] = "";
    if (!isnan(c->lo)) {
        ui_ruu_num(v, sizeof v, ui_ruu_temp(c->lo), 1);
        ui_ruu_num(w, sizeof w, ui_ruu_temp(c->hi), 1);
        snprintf(range, sizeof range, "%s: %s \xE2\x80\xA6 %s", span_name(), v, w);
    } else {
        snprintf(range, sizeof range, "%s: no data", span_name());
    }
    if (!in->heard) {
        if (in->live.seen) {
            ui_ruu_age(v, sizeof v, (uint32_t)((s.now - in->live.last_seen) / 1000));
            snprintf(b, sizeof b, "last heard %s ago " RUU_MIDDOT " %s", v, range);
        } else {
            snprintf(b, sizeof b, "not heard since start " RUU_MIDDOT " %s", range);
        }
    } else {
        char dew[16];
        ui_ruu_num(dew, sizeof dew, ui_ruu_temp(in->dew_k), 1);
        snprintf(b, sizeof b, "%s " RUU_MIDDOT " dew point %s", range, dew);
    }
    ui_ruu_set_text(c->foot, b);
}

/* ---- Barometer text ------------------------------------------------------------------------------ */
static void baro_update(const bd_snapshot_t *snap, nd_time_ms_t now, const ruu_info_t *in)
{
    char b[96], v[16];
    snprintf(b, sizeof b, "Barometer " RUU_MIDDOT " %s", in->cfg.name);
    ui_ruu_upper(b);
    ui_ruu_set_text(s.b_lbl, b);
    ui_ruu_num(v, sizeof v, in->pressure_pa / 100.0, 1);
    ui_ruu_set_text(s.b_val, v);
    ui_set_tone(s.b_val, isnan(in->pressure_pa) ? UI_TONE_DIM : UI_TONE_TX);

    double pa;
    const bool have = !isnan(in->pressure_pa) && ui_get(snap, ND_F_PRESSURE_3H, now, &pa);
    bool arrow = false;
    ui_tone_t tone = UI_TONE_DIM;
    if (have) {
        const double d = pa / 100.0;
        const char *word = ui_ruu_trend_word(d);
        arrow = fabs(d) >= 0.5;
        tone = ui_ruu_trend_warn(d) ? UI_TONE_WARN : UI_TONE_TX;
        /* the long words do not fit on one line of the 206 px column */
        snprintf(b, sizeof b, "%.1f hPa / 3 h%s%s", fabs(d), strchr(word, ' ') ? "\n" : " " RUU_MIDDOT " ", word);
        ui_ruu_triangle_set(s.b_tri, d < 0, ui_ruu_trend_warn(d));
    } else if (isnan(in->pressure_pa)) {
        if (in->live.seen) {
            ui_ruu_age(v, sizeof v, (uint32_t)((now - in->live.last_seen) / 1000));
            snprintf(b, sizeof b, "last heard %s ago", v);
        } else {
            snprintf(b, sizeof b, "not heard since start");
        }
    } else {
        snprintf(b, sizeof b, "3-h change: needs 3 h\nof history");
    }
    ui_ruu_set_hidden(s.b_tri, !arrow);
    lv_obj_set_pos(s.b_trend, arrow ? 30 : 12, s.ncards <= 3 ? 128 : 96);
    lv_obj_set_pos(s.b_tri, 12, (s.ncards <= 3 ? 128 : 96) + 4);
    ui_ruu_set_text(s.b_trend, b);
    ui_set_tone(s.b_trend, tone);

    /* nearest FMI station that has a pressure */
    b[0] = '\0';
    const aw_snapshot_t *aw = s.aw;
    if (aw && aw->have_obs && aw->obs.obs_utc && (!s.now_s || s.now_s < aw->obs.obs_utc + OBS_MAX_AGE_S)) {
        for (int i = 0; i < aw->obs.n && i < WX_OBS_MAX; i++) {
            const float p = wx_obs_value(&aw->obs.st[i], WX_OB_PRES);
            if (isnan(p)) {
                continue;
            }
            const time_t tt = (time_t)aw->obs.obs_utc;
            struct tm l;
            localtime_r(&tt, &l);
            snprintf(b, sizeof b, "FMI %s %.1f at %02d:%02d", aw->obs.st[i].name, (double)p, l.tm_hour, l.tm_min);
            break;
        }
    }
    ui_ruu_set_text(s.b_fmi, b);

    const bool fcv = fc_in_view();
    ui_ruu_set_hidden(s.b_lf, !fcv);
    for (int i = 0; i < 3; i++) {
        ui_ruu_set_hidden(s.b_dash[i], !fcv);
    }
}

/* ---- Tag graph text ------------------------------------------------------------------------------- */
static void detail_update(const ruu_info_t *in)
{
    char b[64], v[16], w[16];
    s.det_cfg = in->cfg;
    ui_ruu_set_text(s.d_name, in->cfg.name);
    ui_ruu_use_text(b, sizeof b, &in->cfg);
    ui_ruu_set_text(s.d_use, b);
    lv_obj_update_layout(s.d_name);
    lv_obj_set_x(s.d_use, 122 + lv_obj_get_width(s.d_name) + 12);
    snprintf(b, sizeof b, "temperature " RUU_DEG "%s", ui_unit_temp());
    ui_ruu_set_text(s.d_leg[0], b);

    const bool ft = !isnan(in->temp_k), fh = !isnan(in->rh);
    const bool warn = (in->cfg.hi_en && ft && nm_k_to_c(in->temp_k) > in->cfg.hi_c) ||
                      (in->cfg.lo_en && ft && nm_k_to_c(in->temp_k) < in->cfg.lo_c);
    ui_ruu_num(v, sizeof v, ui_ruu_temp(in->temp_k), 1);
    ui_ruu_set_text(s.d_now_t, v);
    ui_set_tone(s.d_now_t, warn ? UI_TONE_WARN : ft ? UI_TONE_TX : UI_TONE_DIM);
    snprintf(b, sizeof b, RUU_DEG "%s", ui_unit_temp());
    ui_ruu_set_text(s.d_now_tu, b);
    ui_ruu_num(v, sizeof v, fh ? in->rh * 100.0 : NAN, 0);
    ui_ruu_set_text(s.d_now_h, v);
    ui_set_tone(s.d_now_h, fh ? UI_TONE_TX : UI_TONE_DIM);
    ui_ruu_set_text(s.d_now_hu, "% RH");

    const char *u = ui_unit_temp();
    double lo, hi;
    const bool range = app_ruuvi_range(s.det_slot, RUU_Q_TEMP, span_ms(), &lo, &hi);
    const double kv[3] = { ui_ruu_temp(in->dew_k),
                           range ? ui_ruu_temp(lo) : NAN, range ? ui_ruu_temp(hi) : NAN };
    for (int i = 0; i < 3; i++) {
        ui_ruu_num(v, sizeof v, kv[i], 1);
        snprintf(b, sizeof b, isnan(kv[i]) ? "%s" : "%s " RUU_DEG "%s", v, u);
        ui_ruu_set_text(s.d_kv[i], b);
    }
    ui_ruu_num(v, sizeof v, in->pressure_pa / 100.0, 1);
    ui_ruu_set_text(s.d_kv[3], v);
    const set_ruuvi_tag_t *c = &in->cfg;
    if (c->lo_en && c->hi_en) {
        snprintf(b, sizeof b, "%.0f to %.0f " RUU_DEG "%s", ui_ruu_temp_c(c->lo_c), ui_ruu_temp_c(c->hi_c), u);
    } else if (c->hi_en) {
        snprintf(b, sizeof b, "over %.0f " RUU_DEG "%s", ui_ruu_temp_c(c->hi_c), u);
    } else if (c->lo_en) {
        snprintf(b, sizeof b, "under %.0f " RUU_DEG "%s", ui_ruu_temp_c(c->lo_c), u);
    } else if (c->rh_en) {
        snprintf(b, sizeof b, "RH over %.0f %%", c->rh_pct);
    } else {
        snprintf(b, sizeof b, "off");
    }
    ui_ruu_set_text(s.d_kv[4], b);
    const bool batt = !isnan(in->live.batt_v) && in->live.seen;
    ui_ruu_num(v, sizeof v, batt ? in->live.batt_v : NAN, 2);
    snprintf(b, sizeof b, batt ? "%s V" : "%s", v);
    ui_ruu_set_text(s.d_kv[5], b);
    ui_set_tone(s.d_kv[5], ui_ruu_batt_low(in) ? UI_TONE_WARN : UI_TONE_TX);

    if (in->live.seen) {
        ui_ruu_age(w, sizeof w, (uint32_t)((s.now - in->live.last_seen) / 1000));
        snprintf(b, sizeof b, "seen %s ago " RUU_MIDDOT " %d dBm", w, (int)in->live.rssi);
    } else {
        snprintf(b, sizeof b, "not heard since start");
    }
    ui_ruu_set_text(s.d_foot, b);
}

/* ---- Update --------------------------------------------------------------------------------------- */
static uint32_t mix(uint32_t h, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n--) {
        h = (h ^ *b++) * 16777619u;
    }
    return h;
}

static bool s_have_snap;
static bd_snapshot_t const *s_snap;

void ui_onboard_update(const bd_snapshot_t *snap, nd_time_ms_t now, const aw_snapshot_t *aw, uint32_t now_s)
{
    if (!s.root || !s.visible) {
        return;
    }
    s_snap = snap;
    s_have_snap = true;
    s.now = now;
    s.aw = aw;
    s.now_s = now_s;
    s.utc = app_ruuvi_time_is_utc() ? (uint32_t)(ui_utc() / 1000) : 0;

    /* the tags: what needs new widgets, and what needs new history */
    int slots[RUU_SLOTS], n = 0, baro = -1, heard = 0;
    uint32_t lay = 2166136261u, dat = 2166136261u, max_age = 0;
    ruu_info_t in;
    for (int i = 0; i < RUU_SLOTS; i++) {
        if (!app_ruuvi_get(i, &in) || !in.cfg.used) {
            continue;
        }
        slots[n++] = i;
        lay = mix(lay, &i, sizeof i);
        lay = mix(lay, in.cfg.mac, 6);
        dat = mix(dat, in.cfg.mac, 6);
        dat = mix(dat, &in.heard, sizeof in.heard);
        if (in.cfg.baro) {
            baro = i;
            dat = mix(dat, &in.cfg.corr_hpa, sizeof in.cfg.corr_hpa);
        }
        if (in.heard) {
            heard++;
            const uint32_t age = (uint32_t)((now - in.live.last_seen) / 1000);
            if (age > max_age) max_age = age;
        }
    }
    lay = mix(lay, &n, sizeof n);
    lay = mix(lay, &baro, sizeof baro);
    const uint32_t bucket = s.utc ? s.utc / 300u : (uint32_t)(now / 300000);
    dat = mix(mix(mix(dat, &bucket, sizeof bucket), &s.week, sizeof s.week), &baro, sizeof baro);
    dat = mix(mix(dat, &lay, sizeof lay), &(bool){ s.utc != 0 }, sizeof(bool));

    if (s.det_slot >= 0) {
        if (!app_ruuvi_get(s.det_slot, &in) || !in.cfg.used) {
            ui_onboard_show_list();               /* the tag was removed */
        } else {
            const uint32_t k = mix(mix(dat, &s.det_slot, sizeof s.det_slot), in.cfg.name, strlen(in.cfg.name));
            if (memcmp(&s.det_cfg, &in.cfg, sizeof s.det_cfg) != 0) {
                lv_obj_invalidate(s.d_plot);
            }
            detail_update(&in);
            if (k != s.det_key) {
                s.det_key = k;
                load_detail();
            }
            return;
        }
    }

    char b[96], a[16];
    if (n == 0) {
        snprintf(b, sizeof b, "No RuuviTags added");
    } else if (heard == n) {
        if (max_age < 10) {
            snprintf(a, sizeof a, "10 s");
        } else {
            ui_ruu_age(a, sizeof a, max_age);
        }
        snprintf(b, sizeof b, "%d RuuviTag%s " RUU_MIDDOT " %sheard in the last %s", n, n > 1 ? "s" : "",
                 n > 1 ? "all " : "", a);
    } else {
        snprintf(b, sizeof b, "%d RuuviTag%s " RUU_MIDDOT " %d heard in the last 3 min", n, n > 1 ? "s" : "", heard);
    }
    ui_ruu_set_text(s.hdr, b);

    if (lay != s.layout_key) {
        s.layout_key = lay;
        layout_build(slots, n, baro);
        s.data_key = ~dat;
    }
    if (dat != s.data_key) {
        s.data_key = dat;
        load_cards();
    }
    for (int i = 0; i < s.ncards; i++) {
        if (app_ruuvi_get(s.c[i].slot, &in)) {
            card_update(&s.c[i], &in);
        }
    }
    if (baro >= 0 && app_ruuvi_get(baro, &in)) {
        baro_update(snap, now, &in);
        const uint32_t fk = aw && aw->have_forecast ? aw->forecast_fetch_utc ^ (now_s / 300u) : 0;
        if (fk != s.fc_key) {
            s.fc_key = fk;
            lv_obj_invalidate(s.b_plot);
        }
    }
}

static void refresh_now(void)
{
    if (s_have_snap) {
        ui_onboard_update(s_snap, s.now, s.aw, s.now_s);
    }
}

/* ---- Create / control ----------------------------------------------------------------------------- */
static void create_list(void)
{
    static const char *const SPAN[2] = { "24 h", "7 d" };
    static const int SW[2] = { 57, 57 };
    s.hdr = mk_lbl(s.root, &nd_ui_12, UI_TONE_DIM, 204, 14, 550);
    s.add = ui_ruu_btn(s.root, 770, 0, 101, 44, &nd_ui_15, "+ Add tag", add_cb, 0, NULL);
    ui_seg_create(&s.span, s.root, 883, 0, SW, 44, SPAN, 2, span_cb);

    s.bpanel = mk_panel(s.root, 0, 54, 1000, 208);
    s.b_lbl = mk_lbl(s.bpanel, &nd_ui_12, UI_TONE_DIM, 12, 8, 206);
    lv_obj_add_style(s.b_lbl, ui_st()->lbl, 0);
    s.b_row = mk_row(s.bpanel, 12, 52, 206, 50);
    s.b_val = ui_label(s.b_row, &nd_num_52, UI_TONE_TX, "");
    s.b_unit = mk_unit(s.b_row, &nd_ui_18, &nd_num_52);
    lv_label_set_text(s.b_unit, "hPa");
    s.b_tri = ui_ruu_triangle(s.bpanel);
    s.b_trend = ui_label(s.bpanel, &nd_ui_15, UI_TONE_TX, "");
    s.b_fmi = mk_lbl(s.bpanel, &nd_ui_12, UI_TONE_DIM, 12, 182, 212);
    s.b_sw = mk_swatch(s.bpanel, 228, 15, 14);
    s.b_lm = ui_label(s.bpanel, &nd_ui_14, UI_TONE_TX, "measured");
    lv_obj_set_pos(s.b_lm, 247, 6);
    for (int i = 0; i < 3; i++) {
        s.b_dash[i] = mk_swatch(s.bpanel, 324 + i * 6, 15, 4);
    }
    s.b_lf = ui_label(s.bpanel, &nd_ui_14, UI_TONE_ACC, "FMI forecast");
    lv_obj_set_pos(s.b_lf, 346, 6);
    s.b_plot = mk_obj(s.bpanel, 228, 26, BARO_PLOT_W, 176);
    lv_obj_add_event_cb(s.b_plot, baro_draw, LV_EVENT_DRAW_MAIN, NULL);
    s.b_none = mk_lbl(s.bpanel, &nd_ui_15, UI_TONE_DIM, 14, 14, 970);

    s.grid = mk_obj(s.root, 0, 272, 1000, 192);
    lv_obj_set_scroll_dir(s.grid, LV_DIR_VER);
}

static void create_detail(void)
{
    static const char *const SPAN[2] = { "24 h", "7 d" };
    static const int SW[2] = { 57, 57 };
    s.det = mk_obj(s.root, 0, 0, 1000, 464);
    lv_obj_add_flag(s.det, LV_OBJ_FLAG_CLICKABLE);      /* covers the Forecast / On board switch */
    lv_obj_set_style_bg_opa(s.det, LV_OPA_COVER, 0);
    s.d_back = ui_ruu_btn(s.det, 0, 0, 110, 44, &nd_ui_15, "< All tags", back_cb, 0, NULL);
    s.d_name = ui_label(s.det, &nd_ui_18, UI_TONE_TX, "");
    lv_obj_set_pos(s.d_name, 122, 11);
    s.d_use = ui_label(s.det, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_set_pos(s.d_use, 250, 14);
    ui_seg_create(&s.d_span, s.det, 761, 0, SW, 44, SPAN, 2, span_cb);
    s.d_set = ui_ruu_btn(s.det, 890, 0, 110, 44, &nd_ui_15, "Settings\xE2\x80\xA6", set_cb, 0, NULL);

    s.d_left = mk_panel(s.det, 0, 54, 740, 410);
    s.d_sw[0] = mk_swatch(s.d_left, 10, 15, 14);
    s.d_leg[0] = ui_label(s.d_left, &nd_ui_14, UI_TONE_ACC, "");
    lv_obj_set_pos(s.d_leg[0], 29, 6);
    s.d_sw[1] = mk_swatch(s.d_left, 170, 15, 14);
    s.d_leg[1] = ui_label(s.d_left, &nd_ui_14, UI_TONE_WARN, "humidity % (right axis)");
    lv_obj_set_pos(s.d_leg[1], 189, 6);
    s.d_plot = mk_obj(s.d_left, 10, 30, DET_PLOT_W, DET_PLOT_H);
    lv_obj_add_event_cb(s.d_plot, detail_draw, LV_EVENT_DRAW_MAIN, NULL);

    s.d_right = mk_panel(s.det, 752, 54, 248, 410);
    lv_obj_t *now = ui_label(s.d_right, &nd_ui_12, UI_TONE_DIM, "NOW");
    lv_obj_add_style(now, ui_st()->lbl, 0);
    lv_obj_set_pos(now, 14, 10);
    lv_obj_t *r = mk_row(s.d_right, 14, 28, 220, 48);
    s.d_now_t = ui_label(r, &nd_num_52, UI_TONE_TX, "");
    s.d_now_tu = mk_unit(r, &nd_ui_18, &nd_num_52);
    r = mk_row(s.d_right, 14, 80, 220, 38);
    s.d_now_h = ui_label(r, &nd_num_34, UI_TONE_TX, "");
    s.d_now_hu = mk_unit(r, &nd_ui_18, &nd_num_34);
    static const char *const KEY[6] = { "Dew point", "Lowest", "Highest", "Pressure", "Alarm", "Battery" };
    for (int i = 0; i < 6; i++) {
        lv_obj_t *k = ui_label(s.d_right, &nd_ui_14, UI_TONE_DIM, KEY[i]);
        lv_obj_set_pos(k, 14, 139 + i * 35);
        s.d_kv[i] = mk_lbl(s.d_right, &nd_num_24, UI_TONE_TX, 92, 134 + i * 35, 140);
        lv_obj_set_style_text_align(s.d_kv[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    s.d_foot = mk_lbl(s.d_right, &nd_ui_12, UI_TONE_DIM, 14, 382, 220);
    ui_ruu_set_hidden(s.det, true);
}

void ui_onboard_theme(void)
{
    if (!s.root) {
        return;
    }
    const ui_theme_t *th = ui_theme();
    ui_seg_apply(&s.span);
    ui_seg_apply(&s.d_span);
    lv_obj_set_style_bg_color(s.det, th->bg, 0);
    lv_obj_set_style_bg_color(s.b_sw, th->tx, 0);
    for (int i = 0; i < 3; i++) {
        lv_obj_set_style_bg_color(s.b_dash[i], th->acc, 0);
    }
    lv_obj_set_style_bg_color(s.d_sw[0], th->acc, 0);
    lv_obj_set_style_bg_color(s.d_sw[1], th->warn, 0);
    lv_obj_invalidate(s.root);
    refresh_now();
}

void ui_onboard_create(lv_obj_t *page)
{
    memset(&s, 0, sizeof s);
    s_have_snap = false;
    s.det_slot = -1;
    s.baro_slot = -1;
    s.root = mk_obj(page, 0, 0, 1000, 464);
    create_list();
    create_detail();
    ui_ruu_set_hidden(s.root, true);
    ui_onboard_theme();
}

void ui_onboard_show_list(void)
{
    if (!s.root) {
        return;
    }
    s.det_slot = -1;
    ui_ruu_set_hidden(s.det, true);
    s.data_key = ~s.data_key;                     /* read the card history again */
}

void ui_onboard_show_tag(int slot)
{
    ruu_info_t in;
    if (!s.root || !app_ruuvi_get(slot, &in) || !in.cfg.used) {
        return;
    }
    s.det_slot = slot;
    s.det_cfg = in.cfg;
    s.det_key = 0;
    s.det_n = 0;
    ui_ruu_set_hidden(s.det, false);
    refresh_now();
}

void ui_onboard_set_span(bool week)
{
    if (!s.root || week == s.week) {
        return;
    }
    s.week = week;
    ui_seg_set(&s.span, week, 0);
    ui_seg_set(&s.d_span, week, 0);
    refresh_now();
}

void ui_onboard_set_visible(bool visible)
{
    if (!s.root) {
        return;
    }
    if (visible && !s.visible) {
        s.data_key = ~s.data_key;
        s.det_key = 0;
    }
    s.visible = visible;
    ui_ruu_set_hidden(s.root, !visible);
}
