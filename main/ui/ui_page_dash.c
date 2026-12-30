/* Dash page (T31, SPEC 11.2 item 1, mockup pDash()/tile()): 3x3 tiles, each showing one
 * quantity picked from the table below. Long-press (>= 600 ms) a tile to choose another
 * quantity; the choice is stored in SET_DASH_0..8 (flushed by the nav loop).
 *
 * Per tile RAM: one 60-entry ring (1 sample per second = 60 s window), owned here and
 * handed to the lv_chart as its external y-array, so the chart draws the ring directly.
 * Wave 7: pressure, outside and cabin temperature that come from a RuuviTag show the tag's last
 * 24 h in the same ring instead (they change too slowly for a 60 s window), read again every 5 min. */
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "nd_fields.h"
#include "nm_units.h"
#include "ui_ruuvi.h"

#define DASH_TILES      9
#define RING_N          60            /* samples */
#define SAMPLE_MS       1000          /* one sample per second -> 60 s window */
#define LONG_PRESS_MS   600
#define RANGE_MIN_SPAN  10            /* ring units (value x 10): at least 1.0 span */
#define DEG             "\xC2\xB0"    /* degree sign; keep split from following letters */

typedef enum { K_SPEED, K_DEPTH, K_TEMP, K_BEARING, K_SIGNED, K_SIDE, K_PCT, K_VOLT, K_HMS, K_PRESS } kind_t;
typedef enum { X_NONE, X_TRUE_HDG, X_BEAUFORT, X_SIDE, X_BATT_V, X_RH, X_TREND } extra_t;

typedef struct {
    const char *name;     /**< tile label and picker button, upper case */
    const char *src;      /**< source text (EP overrides SOG/COG) */
    nd_field_t  field;
    kind_t      kind;
    const char *unit;     /**< NULL = from settings (speed, depth, temp) */
    extra_t     extra;
} quantity_t;

/* Entries 0..8 are the defaults, in tile order (SET_DASH_n defaults in set.h). */
static const quantity_t QTY[] = {
    { "SOG",         "Orca",   ND_F_BEST_SOG,     K_SPEED,   NULL,         X_NONE },
    { "STW",         "GST 43", ND_F_STW,          K_SPEED,   NULL,         X_NONE },
    { "HEADING",     "Orca",   ND_F_HDG_MAG,      K_BEARING, DEG "M",      X_TRUE_HDG },
    { "COG",         "Orca",   ND_F_BEST_COG,     K_BEARING, DEG "T",      X_NONE },
    { "TWS",         "Calc",   ND_F_TWS,          K_SPEED,   NULL,         X_BEAUFORT },
    { "AWA",         "GND 10", ND_F_AWA,          K_SIDE,    DEG,          X_SIDE },
    { "DEPTH",       "GDT 43", ND_F_DEPTH_KEEL,   K_DEPTH,   NULL,         X_NONE },
    { "HEEL",        "Orca",   ND_F_ROLL,         K_SIDE,    DEG,          X_SIDE },
    { "BATTERY",     "BMV-712",ND_F_HOUSE_SOC,    K_PCT,     "%",          X_BATT_V },
    /* selectable extras */
    { "WATER TEMP",  "GDT 43", ND_F_WATER_TEMP,   K_TEMP,    NULL,         X_NONE },
    { "VMG",         "Calc",   ND_F_VMG,          K_SPEED,   NULL,         X_NONE },
    { "TWD",         "Calc",   ND_F_TWD,          K_BEARING, DEG "T",      X_NONE },
    { "TWA",         "Calc",   ND_F_TWA,          K_SIDE,    DEG,          X_SIDE },
    { "AWS",         "GND 10", ND_F_AWS,          K_SPEED,   NULL,         X_NONE },
    { "PITCH",       "Orca",   ND_F_PITCH,        K_SIGNED,  DEG,          X_NONE },
    { "STARTER V",   "BMV-712",ND_F_STARTER_V,    K_VOLT,    "V",          X_NONE },
    { "ENGINE RUN",  "Calc",   ND_F_ENGINE_RUN_S, K_HMS,     "",           X_NONE },
    /* wave 7: RuuviTags (or NMEA 2000) */
    { "PRESSURE",    "",       ND_F_PRESSURE,     K_PRESS,   "hPa",        X_TREND },
    { "OUTSIDE TEMP","",       ND_F_AIR_TEMP,     K_TEMP,    NULL,         X_RH },
    { "CABIN TEMP",  "",       ND_F_CABIN_TEMP,   K_TEMP,    NULL,         X_RH },
};
#define QTY_N ((int)(sizeof QTY / sizeof QTY[0]))

typedef struct {
    lv_obj_t *tile, *lbl, *src, *val, *unit, *extra, *chart;
    lv_chart_series_t *ser;
    int32_t    ring[RING_N];          /**< value x 10, LV_CHART_POINT_NONE = gap */
    int        q;                     /**< index into QTY, -1 = not yet shown */
    bool       sample_due;
    nd_time_ms_t last_sample;
    int32_t    rmin, rmax;            /**< chart axis range currently set */
    lv_color_t extra_col;
    bool       extra_col_set;
    uint32_t   press_t0;
    bool       long_fired;
    bool       depth_surface;          /**< DEPTH tile currently shows depth below surface */
    char       unit_buf[8];
    /* RuuviTag quantities */
    lv_obj_t  *trend, *tri, *trend_l;
    int        hist_slot;              /**< tag whose 24 h the ring holds, -1 = the 60 s window */
    uint32_t   hist_bucket;
} tile_t;

static EXT_RAM_BSS_ATTR struct {
    tile_t     tile[DASH_TILES];
    lv_obj_t  *picker;
    lv_obj_t  *pick_title;
    lv_obj_t  *pick_lbl[QTY_N];
    int        pick_tile;            /**< -1 = picker closed */
} s;

static EXT_RAM_BSS_ATTR ruu_hist_point_t s_hist[RING_N];   /* work buffer, PSRAM */

/* ---- Small helpers ------------------------------------------------------------ */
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

static int qty_find(int32_t field)
{
    for (int i = 0; i < QTY_N; i++) {
        if ((int32_t)QTY[i].field == field) {
            return i;
        }
    }
    return -1;
}

static int beaufort(double ms)
{
    static const double lim[12] = { 0.3, 1.6, 3.4, 5.5, 8.0, 10.8, 13.9, 17.2, 20.8, 24.5, 28.5, 32.7 };
    for (int i = 0; i < 12; i++) {
        if (ms < lim[i]) {
            return i;
        }
    }
    return 12;
}

/* Scale the chart axis to the ring contents (lv_chart has no auto-range). */
static void tile_range(tile_t *t)
{
    int32_t mn = INT32_MAX, mx = INT32_MIN;
    for (int i = 0; i < RING_N; i++) {
        int32_t v = t->ring[i];
        if (v == LV_CHART_POINT_NONE) {
            continue;
        }
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (mn > mx) {
        return;   /* no data in the window: keep the previous range */
    }
    if (mx - mn < RANGE_MIN_SPAN) {
        int32_t c = mn + (mx - mn) / 2;
        mn = c - RANGE_MIN_SPAN / 2;
        mx = mn + RANGE_MIN_SPAN;
    }
    if (mn != t->rmin || mx != t->rmax) {
        lv_chart_set_axis_range(t->chart, LV_CHART_AXIS_PRIMARY_Y, mn, mx);
        t->rmin = mn;
        t->rmax = mx;
    }
}

/* ---- Picker --------------------------------------------------------------------- */
static void picker_close(void)
{
    if (s.picker) {
        lv_obj_add_flag(s.picker, LV_OBJ_FLAG_HIDDEN);
    }
    s.pick_tile = -1;
}

static void picker_open(int idx)
{
    const tile_t *t = &s.tile[idx];
    char title[40];
    snprintf(title, sizeof title, "Dash tile %d: choose quantity", idx + 1);
    set_text(s.pick_title, title);
    for (int i = 0; i < QTY_N; i++) {
        ui_set_tone(s.pick_lbl[i], i == t->q ? UI_TONE_ACC : UI_TONE_TX);
    }
    s.pick_tile = idx;
    lv_obj_remove_flag(s.picker, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s.picker);
}

static void pick_item_cb(lv_event_t *e)
{
    int qi = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    if (s.pick_tile >= 0 && qi >= 0 && qi < QTY_N) {
        set_put_i((set_id_t)(SET_DASH_0 + s.pick_tile), (int32_t)QTY[qi].field);
    }
    picker_close();
}

static void pick_cancel_cb(lv_event_t *e)
{
    (void)e;
    picker_close();
}

static void picker_create(lv_obj_t *parent)
{
    /* Full-page overlay. It must be CLICKABLE so presses on it never reach the tiles below. */
    lv_obj_t *p = ui_obj(parent);
    lv_obj_set_size(p, LV_PCT(100), LV_PCT(100));
    lv_obj_add_style(p, ui_st()->panel, 0);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
    s.picker = p;

    s.pick_title = ui_label(p, &nd_ui_18, UI_TONE_TX, "");
    lv_obj_align(s.pick_title, LV_ALIGN_TOP_LEFT, 14, 14);

    lv_obj_t *cancel = ui_obj(p);
    lv_obj_set_size(cancel, 150, 56);
    lv_obj_align(cancel, LV_ALIGN_TOP_RIGHT, -10, 8);
    lv_obj_add_style(cancel, ui_st()->panel2, 0);
    lv_obj_add_flag(cancel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cancel, pick_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = ui_label(cancel, &nd_ui_18, UI_TONE_TX, "Cancel");
    lv_obj_center(cl);

    /* 4 x 5 cells, each about 242 x 70 px (touch target >= 64 px). */
    lv_obj_t *grid = ui_obj(p);
    lv_obj_set_size(grid, LV_PCT(100), LV_PCT(100));
    /* The grid covers the whole overlay and lies above the Cancel button: it must not take presses itself
     * (ui_obj keeps LVGL's default CLICKABLE), or a tap on Cancel lands on the grid and nothing happens. */
    lv_obj_remove_flag(grid, LV_OBJ_FLAG_CLICKABLE);
    static const int32_t col[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    static const int32_t row[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    lv_obj_set_layout(grid, LV_LAYOUT_GRID);
    lv_obj_set_grid_dsc_array(grid, col, row);
    lv_obj_set_style_pad_top(grid, 72, 0);
    lv_obj_set_style_pad_row(grid, 10, 0);
    lv_obj_set_style_pad_column(grid, 10, 0);

    for (int i = 0; i < QTY_N; i++) {
        lv_obj_t *b = ui_obj(grid);
        lv_obj_set_grid_cell(b, LV_GRID_ALIGN_STRETCH, i % 4, 1, LV_GRID_ALIGN_STRETCH, i / 4, 1);
        lv_obj_add_style(b, ui_st()->panel2, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, pick_item_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = ui_label(b, &nd_ui_18, UI_TONE_TX, QTY[i].name);
        lv_obj_center(l);
        s.pick_lbl[i] = l;
    }
}

/* ---- Tiles ---------------------------------------------------------------------- */
static void tile_event_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    int idx = (int)(intptr_t)lv_obj_get_user_data(obj);
    tile_t *t = &s.tile[idx];
    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
        t->press_t0 = lv_tick_get();
        t->long_fired = false;
        break;
    case LV_EVENT_PRESSING:
        if (!t->long_fired && lv_tick_get() - t->press_t0 >= LONG_PRESS_MS) {
            t->long_fired = true;
            picker_open(idx);
        }
        break;
    default:
        break;
    }
}

static void tile_create(tile_t *t, lv_obj_t *grid, int idx)
{
    const ui_theme_t *k = ui_theme();

    t->tile = ui_obj(grid);
    lv_obj_set_grid_cell(t->tile, LV_GRID_ALIGN_STRETCH, idx % 3, 1, LV_GRID_ALIGN_STRETCH, idx / 3, 1);
    lv_obj_add_style(t->tile, ui_st()->panel, 0);
    lv_obj_add_flag(t->tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(t->tile, (void *)(intptr_t)idx);
    lv_obj_add_event_cb(t->tile, tile_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(t->tile, tile_event_cb, LV_EVENT_PRESSING, NULL);

    t->lbl = ui_label(t->tile, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_add_style(t->lbl, ui_st()->lbl, 0);
    lv_obj_align(t->lbl, LV_ALIGN_TOP_LEFT, 14, 8);

    t->src = ui_label(t->tile, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_align(t->src, LV_ALIGN_TOP_RIGHT, -14, 8);

    lv_obj_t *row = ui_obj(t->tile);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);   /* a long press on the number must reach the tile */
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_align(row, LV_ALIGN_LEFT_MID, 14, -2);
    t->val   = ui_label(row, &nd_num_76, UI_TONE_TX, "---");
    t->unit  = ui_label(row, &nd_num_24, UI_TONE_DIM, "");
    t->extra = ui_label(row, &nd_num_24, UI_TONE_DIM, "");

    /* Sparkline: lv_chart over our ring (one point per SAMPLE_MS). */
    for (int i = 0; i < RING_N; i++) {
        t->ring[i] = LV_CHART_POINT_NONE;
    }
    t->chart = lv_chart_create(t->tile);
    lv_obj_set_size(t->chart, 120, 34);
    lv_obj_align(t->chart, LV_ALIGN_BOTTOM_RIGHT, -10, -8);
    lv_obj_remove_flag(t->chart, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(t->chart, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(t->chart, 0, 0);
    lv_obj_set_style_pad_all(t->chart, 0, 0);
    lv_obj_set_style_size(t->chart, 0, 0, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(t->chart, 2, LV_PART_ITEMS);
    lv_chart_set_type(t->chart, LV_CHART_TYPE_LINE);
    lv_chart_set_div_line_count(t->chart, 0, 0);
    lv_chart_set_point_count(t->chart, RING_N);
    lv_chart_set_update_mode(t->chart, LV_CHART_UPDATE_MODE_CIRCULAR);
    t->ser = lv_chart_add_series(t->chart, k->acc, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_series_ext_y_array(t->chart, t->ser, t->ring);
    t->rmin = 0;
    t->rmax = 0;
    lv_chart_set_axis_range(t->chart, LV_CHART_AXIS_PRIMARY_Y, 0, RANGE_MIN_SPAN);

    /* 3-h pressure change, top right under the source (mockup); hidden on other quantities */
    t->trend = ui_obj(t->tile);
    lv_obj_set_size(t->trend, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_remove_flag(t->trend, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(t->trend, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(t->trend, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(t->trend, 8, 0);
    lv_obj_align(t->trend, LV_ALIGN_TOP_RIGHT, -14, 26);
    t->tri = ui_ruu_triangle(t->trend);
    t->trend_l = ui_label(t->trend, &nd_num_24, UI_TONE_DIM, "");
    set_hidden(t->trend, true);
    t->hist_slot = -1;

    t->q = -1;
    t->sample_due = true;
    t->last_sample = 0;
    t->extra_col_set = false;
}

/* Switch the tile to another quantity: reset the static parts and the window. */
static void tile_select(tile_t *t, int q)
{
    t->q = q;
    set_text(t->lbl, QTY[q].name);
    lv_chart_set_all_values(t->chart, t->ser, LV_CHART_POINT_NONE);
    t->sample_due = true;
    t->hist_slot = -1;
    /* the pressure tile has a narrower graph: it must not run into "hPa" */
    lv_obj_set_size(t->chart, QTY[q].kind == K_PRESS ? 84 : 120, QTY[q].kind == K_PRESS ? 26 : 34);
    set_hidden(t->trend, true);
}

/* The tag that stands behind a quantity: the one whose value is shown, or (no fresh value) the one with that
 * use. *n2k = the shown value is not from a tag. */
static int tag_for(nd_field_t f, const bd_snapshot_t *snap, nd_time_ms_t now, bool *n2k)
{
    *n2k = false;
    if (ui_get(snap, f, now, NULL)) {
        const nd_src_t src = snap->f[f].src;
        if (src >= RUU_SRC(0) && src < RUU_SRC(RUU_SLOTS)) {
            return (int)(src - RUU_SRC(0));
        }
        *n2k = true;
        return -1;
    }
    ruu_info_t in;
    for (int i = 0; i < RUU_SLOTS; i++) {
        if (app_ruuvi_get(i, &in) && in.cfg.used &&
            (f == ND_F_PRESSURE ? in.cfg.baro
                                : in.cfg.use == (f == ND_F_AIR_TEMP ? SET_RUUVI_USE_OUTSIDE : SET_RUUVI_USE_CABIN))) {
            return i;
        }
    }
    return -1;
}

/* Fill the ring with the tag's last 24 h (display units x 10), newest at the right. */
static void tile_history(tile_t *t, int slot, bool press)
{
    const int n = (int)app_ruuvi_series(slot, press ? RUU_Q_PRESSURE : RUU_Q_TEMP, RUU_SPAN_24H_MS, s_hist, RING_N);
    for (int i = 0; i < RING_N; i++) {
        t->ring[i] = LV_CHART_POINT_NONE;
    }
    lv_chart_set_all_values(t->chart, t->ser, LV_CHART_POINT_NONE);   /* also: draw from index 0 */
    for (int i = 0; i < n; i++) {
        const double v = press ? s_hist[i].v / 100.0 : ui_ruu_temp(s_hist[i].v);
        t->ring[RING_N - n + i] = isnan(v) ? LV_CHART_POINT_NONE : (int32_t)lround(v * 10.0);
    }
    tile_range(t);
    lv_chart_refresh(t->chart);
}

static void tile_update(tile_t *t, int idx, const bd_snapshot_t *snap, nd_time_ms_t now)
{
    const ui_theme_t *k = ui_theme();

    int q = qty_find(set_get_i((set_id_t)(SET_DASH_0 + idx)));
    if (q < 0) {
        q = idx;   /* unknown stored id: show the tile default, leave the setting alone */
    }
    if (q != t->q) {
        tile_select(t, q);
    }
    const quantity_t *Q = &QTY[q];

    /* Depth: below keel or below surface per Settings > Boat > "Depth shown" (mockup v0.9). The shallow alarm
     * always uses depth below keel (monitor), whatever is shown here. */
    nd_field_t depth_f = ND_F_DEPTH_KEEL;
    bool depth_surface = false;
    if (Q->field == ND_F_DEPTH_KEEL && set_get_i(SET_DEPTH_REF) == SET_DEPTH_SURFACE) {
        depth_f = ND_F_DEPTH_SURFACE;
        depth_surface = true;
    }
    if (depth_surface != t->depth_surface) {       /* other quantity: restart the sparkline window */
        t->depth_surface = depth_surface;
        lv_chart_set_all_values(t->chart, t->ser, LV_CHART_POINT_NONE);
        t->sample_due = true;
    }

    /* Main value, through the ui_fmt helpers (stale -> "---", units from settings). */
    char buf[24];
    bool fresh;
    switch (Q->kind) {
    case K_SPEED:   fresh = ui_fmt_speed(buf, sizeof buf, snap, Q->field, now); break;
    case K_DEPTH:   fresh = ui_fmt_depth(buf, sizeof buf, snap, Q->field == ND_F_DEPTH_KEEL ? depth_f : Q->field, now); break;
    case K_TEMP:    fresh = ui_fmt_temp(buf, sizeof buf, snap, Q->field, now); break;
    case K_BEARING: fresh = ui_fmt_angle(buf, sizeof buf, snap, Q->field, now); break;
    case K_SIGNED:  fresh = ui_fmt_rel_angle(buf, sizeof buf, snap, Q->field, now); break;
    case K_SIDE:
        fresh = ui_fmt_rel_angle(buf, sizeof buf, snap, Q->field, now);
        if (buf[0] == '+' || buf[0] == '-') {
            memmove(buf, buf + 1, strlen(buf));   /* side is in the extra text */
        }
        break;
    case K_PCT:     fresh = ui_fmt_pct(buf, sizeof buf, snap, Q->field, now); break;
    case K_VOLT:    fresh = ui_fmt_num(buf, sizeof buf, snap, Q->field, now, 1.0, 2); break;
    case K_PRESS:   fresh = ui_fmt_num(buf, sizeof buf, snap, Q->field, now, 0.01, 1); break;
    case K_HMS: {
        double sec = 0.0;
        fresh = ui_get(snap, Q->field, now, &sec);
        if (fresh) {
            ui_fmt_hms(buf, sizeof buf, sec);
        } else {
            snprintf(buf, sizeof buf, UI_NODATA);
        }
        break;
    }
    default:        fresh = false; snprintf(buf, sizeof buf, UI_NODATA); break;
    }
    set_text(t->val, buf);
    ui_set_tone(t->val, fresh ? UI_TONE_TX : UI_TONE_DIM);   /* grey = stale */

    /* Unit. */
    const char *unit = Q->unit;
    if (!unit) {
        switch (Q->kind) {
        case K_SPEED: unit = ui_field_is_wind(Q->field) ? ui_unit_wind() : ui_unit_speed(); break;
        case K_DEPTH: unit = ui_unit_depth(); break;
        case K_TEMP:
            snprintf(t->unit_buf, sizeof t->unit_buf, DEG "%s", ui_unit_temp());
            unit = t->unit_buf;
            break;
        default:      unit = ""; break;
        }
    }
    set_text(t->unit, unit);
    set_hidden(t->unit, unit[0] == '\0');

    /* Extra text (dim, or STBD/PORT in the theme's colours). */
    char eb[24] = "";
    bool show = false;
    lv_color_t col = k->dim;
    switch (Q->extra) {
    case X_TRUE_HDG: {
        char a[12];
        ui_fmt_angle(a, sizeof a, snap, ND_F_HDG_TRUE, now);
        snprintf(eb, sizeof eb, "%s" DEG "T", a);
        show = true;
        break;
    }
    case X_BEAUFORT: {
        double ms;
        if (ui_get(snap, ND_F_TWS, now, &ms)) {
            snprintf(eb, sizeof eb, "Bf %d", beaufort(ms));
            show = true;
        }
        break;
    }
    case X_BATT_V: {
        char v[12];
        ui_fmt_num(v, sizeof v, snap, ND_F_HOUSE_V, now, 1.0, 2);
        snprintf(eb, sizeof eb, "%s V", v);
        show = true;
        break;
    }
    case X_SIDE: {
        double r;
        if (ui_get(snap, Q->field, now, &r)) {
            double d = nm_rad_to_deg(r);
            if (d > 0.5) {
                strcpy(eb, "STBD");
                col = k->stbd;
                show = true;
            } else if (d < -0.5) {
                strcpy(eb, "PORT");
                col = k->port;
                show = true;
            }
        }
        break;
    }
    case X_RH: {
        char v[8];
        const nd_field_t rh = Q->field == ND_F_AIR_TEMP ? ND_F_AIR_RH : ND_F_CABIN_RH;
        if (ui_get(snap, rh, now, NULL)) {
            ui_fmt_pct(v, sizeof v, snap, rh, now);
            snprintf(eb, sizeof eb, "%s %%", v);
            show = true;
        }
        break;
    }
    case X_TREND: {
        double pa;
        const bool have = fresh && ui_get(snap, ND_F_PRESSURE_3H, now, &pa) &&
                          snap->f[ND_F_PRESSURE].src >= RUU_SRC(0) && snap->f[ND_F_PRESSURE].src < RUU_SRC(RUU_SLOTS);
        set_hidden(t->trend, !have);
        if (have) {
            const double d = pa / 100.0;
            const bool warn = ui_ruu_trend_warn(d);
            char v[24];
            snprintf(v, sizeof v, "%.1f / 3 h", fabs(d));
            set_text(t->trend_l, v);
            ui_set_tone(t->trend_l, warn ? UI_TONE_WARN : UI_TONE_DIM);
            set_hidden(t->tri, fabs(d) < 0.5);
            ui_ruu_triangle_set(t->tri, d < 0, warn);
        }
        break;
    }
    default:
        break;
    }
    set_text(t->extra, eb);
    set_hidden(t->extra, !show);
    if (!t->extra_col_set || !lv_color_eq(t->extra_col, col)) {
        lv_obj_set_style_text_color(t->extra, col, 0);
        t->extra_col = col;
        t->extra_col_set = true;
    }

    /* Source: EP while GNSS is rejected or lost, for SOG/COG. */
    const char *src = Q->src;
    if (Q->field == ND_F_DEPTH_KEEL) {
        src = depth_surface ? "GDT 43 \xC2\xB7 surface" : "GDT 43 \xC2\xB7 keel";
    }
    if (Q->field == ND_F_BEST_SOG || Q->field == ND_F_BEST_COG) {
        double iv;
        if (ui_get(snap, ND_F_INTEGRITY_STATE, now, &iv)) {
            int st = (int)iv;
            if (st == ND_INTEGRITY_REJECTED || st == ND_INTEGRITY_LOST) {
                src = "EP";
            }
        }
    }
    int slot = -1;
    if (Q->kind == K_PRESS || Q->extra == X_RH) {
        bool n2k;
        slot = tag_for(Q->field, snap, now, &n2k);
        src = slot >= 0 ? "Ruuvi " RUU_MIDDOT " 24 h" : n2k ? "N2K" : "";
    }
    set_text(t->src, src);

    if (slot >= 0) {                        /* slow values: 24 h from the tag's history */
        const uint32_t bucket = (uint32_t)(now / 300000);
        if (t->sample_due || slot != t->hist_slot || bucket != t->hist_bucket ||
            (now - t->last_sample) >= 60000) {
            t->sample_due = false;
            t->last_sample = now;
            t->hist_slot = slot;
            t->hist_bucket = bucket;
            tile_history(t, slot, Q->kind == K_PRESS);
        }
        return;
    }
    if (t->hist_slot >= 0) {                /* the tag is no longer the source: back to the 60 s window */
        t->hist_slot = -1;
        lv_chart_set_all_values(t->chart, t->ser, LV_CHART_POINT_NONE);
        t->sample_due = true;
    }

    /* Sparkline: one sample per second, value x 10; gap when stale. */
    if (t->sample_due || (now - t->last_sample) >= SAMPLE_MS) {
        t->sample_due = false;
        t->last_sample = now;
        int32_t sv = LV_CHART_POINT_NONE;
        double v;
        if (Q->kind == K_HMS) {
            if (ui_get(snap, Q->field, now, &v)) {
                sv = (int32_t)lround(v / 60.0 * 10.0);   /* minutes */
            }
        } else if (Q->kind == K_SIDE) {
            if (ui_get(snap, Q->field, now, &v)) {
                sv = (int32_t)lround(nm_rad_to_deg(v) * 10.0);
            }
        } else if (fresh) {
            sv = (int32_t)lround(strtod(buf, NULL) * 10.0);
        }
        lv_chart_set_next_value(t->chart, t->ser, sv);
        tile_range(t);
    }
}

/* ---- Page callbacks ------------------------------------------------------------- */
static void dash_create(lv_obj_t *parent)
{
    lv_obj_t *grid = ui_obj(parent);
    lv_obj_set_size(grid, LV_PCT(100), LV_PCT(100));
    static const int32_t col[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    static const int32_t row[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    lv_obj_set_layout(grid, LV_LAYOUT_GRID);
    lv_obj_set_grid_dsc_array(grid, col, row);
    lv_obj_set_style_pad_row(grid, 10, 0);
    lv_obj_set_style_pad_column(grid, 10, 0);

    s.pick_tile = -1;
    for (int i = 0; i < DASH_TILES; i++) {
        tile_create(&s.tile[i], grid, i);
    }
    picker_create(parent);   /* last child: drawn on top of the tiles */
}

static void dash_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    for (int i = 0; i < DASH_TILES; i++) {
        tile_update(&s.tile[i], i, snap, now);
    }
}

static void dash_on_hide(void)
{
    picker_close();
}

static void dash_on_theme(void)
{
    const ui_theme_t *k = ui_theme();
    for (int i = 0; i < DASH_TILES; i++) {
        tile_t *t = &s.tile[i];
        lv_chart_set_series_color(t->chart, t->ser, k->acc);
        t->extra_col_set = false;   /* re-applied on the next update */
    }
}

const ui_page_t ui_page_dash = {
    .name      = "Dash",
    .create    = dash_create,
    .update    = dash_update,
    .on_hide   = dash_on_hide,
    .on_theme  = dash_on_theme,
    .update_ms = 500,
};
