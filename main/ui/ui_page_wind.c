/**
 * @file ui_page_wind.c
 * @brief Wind page (T33, SPEC F-WIND-1..7, F-WIND-2a).
 *
 * Left: boat-relative wind dial (0 deg = bow, 10 deg ticks, 30 deg labels 0..180 each side),
 *       close-hauled and downwind sectors, boat outline, AWA needle, TWA marker, AWS.
 * Right top: TWS (Beaufort, Orca TWS when present), TWD (10-min mean), gust (10-min max of 3 s avg).
 * Right middle: shift (LIFT / HEADER from the tack), VMG, ground wind.
 * Right bottom: TWS with gust band from the log rings (1 h default; 10 m / 6 h / 24 h buttons).
 *
 * Objects: the dial uses lv_scale (ticks and labels), lv_arc (sectors) and small lv_line objects
 * whose points are rewritten for the needle and the TWA marker. No canvas.
 * 1 Hz work (text, 10-min ring) runs inside update(); the needle runs at the 200 ms update rate.
 * The 10-min statistics are built from this page's own 1 Hz samples, so they only accumulate
 * while the page is visible (update() is not called for hidden pages).
 */
#include "esp_attr.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "log_channels.h"
#include "log_rings.h"
#include "nm_units.h"
#include "ui.h"

#define DIAL_BOX        400      /* dial container, px */
#define DIAL_C          200      /* centre inside the dial container */
#define DIAL_R          176      /* sector ring radius (mockup) */
#define HULL_N          12
#define RING_N          600      /* 10 min of 1 Hz samples */
#define CHART_N         180      /* points per chart series */
#define CHART_UPD_MS    10000u   /* log rings are read at most this often */
#define SPAN_BTNS       4

static const uint32_t SPAN_MS[SPAN_BTNS]       = { 600000u, 3600000u, 21600000u, 86400000u };
static const char *const SPAN_BTN_TXT[SPAN_BTNS] = { "10m", "1h", "6h", "24h" };
static const char *const SPAN_T0[SPAN_BTNS]      = { "-10m", "-60m", "-6h", "-24h" };
static const char *const SPAN_T1[SPAN_BTNS]      = { "-5m", "-30m", "-3h", "-12h" };
#define SPAN_DEFAULT    1        /* 1 h */

/* Boat-relative bearings (deg, 0 = bow, clockwise). Starboard positive. */
typedef struct { int b0, b1; bool port; bool downwind; } sector_t;
static const sector_t SECTORS[4] = {
    { 20, 60, false, false },    /* close-hauled starboard */
    { 300, 340, true, false },   /* close-hauled port */
    { 120, 160, false, true },   /* downwind starboard */
    { 200, 240, true, true },    /* downwind port */
};

/* 0 Hz/1 Hz helpers */
static const char *SCALE_TXT[] = {
    "0", "30", "60", "90", "120", "150", "180", "150", "120", "90", "60", "30", "", NULL
};

typedef struct {
    float tws;      /**< m/s, NAN = no data */
    float sn, cs;   /**< sin / cos of TWD (NAN = no data) */
    float g3;       /**< 3-sample mean of TWS ending here (NAN = not available) */
    uint32_t utc_s; /**< UTC seconds, 0 = unknown */
} samp_t;

typedef struct {
    lv_obj_t *panel, *title, *row, *value, *unit, *sub, *extra;
} panel_t;

typedef struct {
    bool created;

    /* dial */
    lv_obj_t *dial, *arc[4], *scale, *hull, *tri, *needle, *aws_title, *aws_val, *legend;
    lv_point_precise_t hull_pts[HULL_N], hull_st[HULL_N];
    lv_point_precise_t tri_pts[4], tri_st[4];
    lv_point_precise_t nd_pts[2], nd_st[2];

    /* right column */
    panel_t tws, twd, gust, shift, vmg, ground;

    /* graph */
    lv_obj_t *g_title, *btn[SPAN_BTNS], *chart, *t_left, *t_mid, *t_right;
    lv_chart_series_t *ser_max, *ser_min, *ser_avg;
    int      tws_ch;         /**< log channel of "tws", -1 if unknown */
    int      span;           /**< index into SPAN_MS */
    int32_t  axis_top;       /**< chart Y maximum in tenths of the display unit */
    nd_time_ms_t chart_next;

    /* 1 Hz sampling and 10-min ring */
    bool     have_1hz;
    nd_time_ms_t last_1hz;
    samp_t   ring[RING_N];
    uint16_t head, count;
    float    p1, p2;         /**< previous two valid TWS values (3-sample mean) */
} wind_t;

static EXT_RAM_BSS_ATTR wind_t s_w;              /* ~13 KB: PSRAM, internal RAM is scarce */
static EXT_RAM_BSS_ATTR log_point_t s_qpts[CHART_N];

/* ---- Small helpers ------------------------------------------------------------ */

static void make_plain(lv_obj_t *o)
{
    lv_obj_remove_style_all(o);
    lv_obj_add_style(o, ui_st()->base, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
}

static void set_hidden(lv_obj_t *o, bool hide)
{
    if (hide) {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

static void set_txt(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static double deg360(double d)
{
    d = fmod(d, 360.0);
    return d < 0 ? d + 360.0 : d;
}

static double wrap180(double d)
{
    d = fmod(d + 180.0, 360.0);
    if (d < 0) {
        d += 360.0;
    }
    return d - 180.0;
}

/** Speed in the display unit (SET_SPEED_KN / MS / KMH) from m/s. */
static double spd_disp(double ms)
{
    switch (ui_units()->speed) {
    case SET_SPEED_MS:  return ms;
    case SET_SPEED_KMH: return ms * 3.6;
    default:            return nm_ms_to_kn(ms);
    }
}

static void fmt_spd(char *b, size_t n, double ms)
{
    snprintf(b, n, "%.1f", spd_disp(ms));
}

/** Point at radius r from the dial centre, bearing b (deg, 0 = up, clockwise). */
static lv_point_precise_t polar(double r, double bdeg)
{
    double a = bdeg * (ND_PI / 180.0);
    lv_point_precise_t p = {
        (lv_value_precise_t)lround(DIAL_C + r * sin(a)),
        (lv_value_precise_t)lround(DIAL_C - r * cos(a)),
    };
    return p;
}

/**
 * Set a line's points given in dial coordinates. The line object is moved to the bounding
 * box of the points and the points are stored relative to it, so an update only invalidates
 * the small box. st must stay valid while the line exists.
 */
static void line_set(lv_obj_t *ln, const lv_point_precise_t *p, uint32_t n, lv_point_precise_t *st)
{
    lv_value_precise_t x0 = p[0].x, y0 = p[0].y;
    for (uint32_t i = 1; i < n; i++) {
        if (p[i].x < x0) x0 = p[i].x;
        if (p[i].y < y0) y0 = p[i].y;
    }
    for (uint32_t i = 0; i < n; i++) {
        st[i].x = p[i].x - x0;
        st[i].y = p[i].y - y0;
    }
    lv_obj_set_pos(ln, x0, y0);
    lv_line_set_points(ln, st, n);
}

/* ---- 10-min ring ------------------------------------------------------------------- */

static void ring_push(float tws, float sn, float cs, float g3, uint32_t utc_s)
{
    samp_t *e = &s_w.ring[s_w.head];
    e->tws = tws;
    e->sn = sn;
    e->cs = cs;
    e->g3 = g3;
    e->utc_s = utc_s;
    s_w.head = (uint16_t)((s_w.head + 1) % RING_N);
    if (s_w.count < RING_N) {
        s_w.count++;
    }
}

static void ring_gap(void)
{
    s_w.p1 = NAN;
    s_w.p2 = NAN;
    ring_push(NAN, NAN, NAN, NAN, 0);
}

static void ring_real(double tws_ms, double twd_rad, uint32_t utc_s)
{
    float v = isfinite(tws_ms) ? (float)tws_ms : NAN;
    float g3 = NAN;
    if (isfinite(v) && isfinite(s_w.p1) && isfinite(s_w.p2)) {
        g3 = (v + s_w.p1 + s_w.p2) / 3.0f;
    }
    s_w.p2 = s_w.p1;
    s_w.p1 = v;
    float sn = NAN, cs = NAN;
    if (isfinite(twd_rad)) {
        sn = (float)sin(twd_rad);
        cs = (float)cos(twd_rad);
    }
    ring_push(v, sn, cs, g3, utc_s);
}

typedef struct {
    bool     mean_ok;      /**< at least 10 TWD samples in the window */
    double   mean_deg;     /**< circular mean TWD, 0..360 */
    bool     gust_ok;
    float    gust_ms;      /**< max 3-sample mean in the window */
    uint32_t gust_utc_s;
} stats_t;

static void calc_stats(stats_t *st)
{
    double sx = 0.0, sy = 0.0;
    int n = 0;
    st->gust_ok = false;
    st->gust_ms = 0.0f;
    st->gust_utc_s = 0;
    for (uint16_t i = 0; i < s_w.count; i++) {
        const samp_t *e = &s_w.ring[(s_w.head + RING_N - s_w.count + i) % RING_N];
        if (isfinite(e->sn) && isfinite(e->cs)) {
            sx += e->sn;
            sy += e->cs;
            n++;
        }
        if (isfinite(e->g3) && (!st->gust_ok || e->g3 > st->gust_ms)) {
            st->gust_ok = true;
            st->gust_ms = e->g3;
            st->gust_utc_s = e->utc_s;
        }
    }
    st->mean_ok = n >= 10;
    st->mean_deg = deg360(atan2(sx, sy) * 180.0 / ND_PI);
}

/* ---- Panels --------------------------------------------------------------------------- */

static panel_t make_panel(lv_obj_t *parent, const char *title, const lv_font_t *big, bool with_sub)
{
    panel_t p = { 0 };
    p.panel = ui_obj(parent);
    lv_obj_set_height(p.panel, LV_PCT(100));
    lv_obj_set_flex_grow(p.panel, 1);
    lv_obj_add_style(p.panel, ui_st()->panel, 0);
    lv_obj_set_flex_flow(p.panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(p.panel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(p.panel, 10, 0);
    lv_obj_set_style_pad_row(p.panel, 2, 0);

    p.title = lv_label_create(p.panel);
    lv_obj_add_style(p.title, ui_st()->lbl, 0);
    lv_label_set_text(p.title, title);

    p.row = ui_obj(p.panel);
    lv_obj_set_size(p.row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(p.row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(p.row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(p.row, 6, 0);
    p.value = ui_label(p.row, big, UI_TONE_TX, UI_NODATA);
    p.unit = ui_label(p.row, &nd_ui_18, UI_TONE_DIM, "");

    if (with_sub) {
        p.sub = ui_label(p.panel, &nd_ui_14, UI_TONE_DIM, "");
    }
    return p;
}

/* ---- Dial ----------------------------------------------------------------------------- */

static void hull_build(void)
{
    const double c = DIAL_C;
    const double P[8][2] = {
        { c, c - 70 }, { c + 26, c - 40 }, { c + 26, c + 30 }, { c + 18, c + 68 },
        { c - 18, c + 68 }, { c - 26, c + 30 }, { c - 26, c - 40 }, { c, c - 70 },
    };
    int k = 0;
    for (int seg = 0; seg < 2; seg++) {
        const double *q0 = P[seg * 4], *q1 = P[seg * 4 + 1], *q2 = P[seg * 4 + 2], *q3 = P[seg * 4 + 3];
        for (int i = 0; i < 6; i++) {
            double t = i / 5.0, u = 1.0 - t;
            double x = u * u * u * q0[0] + 3 * u * u * t * q1[0] + 3 * u * t * t * q2[0] + t * t * t * q3[0];
            double y = u * u * u * q0[1] + 3 * u * u * t * q1[1] + 3 * u * t * t * q2[1] + t * t * t * q3[1];
            s_w.hull_pts[k].x = (lv_value_precise_t)lround(x);
            s_w.hull_pts[k].y = (lv_value_precise_t)lround(y);
            k++;
        }
    }
}

static void build_dial(lv_obj_t *left)
{
    s_w.dial = ui_obj(left);
    lv_obj_set_size(s_w.dial, DIAL_BOX, DIAL_BOX);
    lv_obj_set_pos(s_w.dial, 15, 10);

    lv_obj_t *disk = ui_obj(s_w.dial);
    lv_obj_set_size(disk, 380, 380);
    lv_obj_set_pos(disk, 10, 10);
    lv_obj_add_style(disk, ui_st()->panel2, 0);
    lv_obj_set_style_radius(disk, LV_RADIUS_CIRCLE, 0);

    for (int i = 0; i < 4; i++) {
        lv_obj_t *a = lv_arc_create(s_w.dial);
        make_plain(a);
        lv_obj_set_size(a, 366, 366);            /* outer radius 183, 14 px stroke inside it */
        lv_obj_set_pos(a, 17, 17);
        lv_arc_set_bg_angles(a, (SECTORS[i].b0 - 90 + 360) % 360, (SECTORS[i].b1 - 90 + 360) % 360);
        lv_obj_set_style_arc_width(a, 14, LV_PART_MAIN);
        lv_obj_set_style_arc_rounded(a, false, LV_PART_MAIN);
        lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_INDICATOR);
        lv_obj_set_style_opa(a, LV_OPA_TRANSP, LV_PART_KNOB);
        s_w.arc[i] = a;
    }

    /* Ticks and labels: lv_scale, 37 ticks = 10 deg steps, every third one is a 30 deg label. */
    lv_obj_t *sc = lv_scale_create(s_w.dial);
    make_plain(sc);
    lv_obj_set_size(sc, 332, 332);           /* outer tick radius 166 = R-10 */
    lv_obj_set_pos(sc, 34, 34);
    lv_scale_set_mode(sc, LV_SCALE_MODE_ROUND_INNER);
    lv_scale_set_range(sc, 0, 360);
    lv_scale_set_angle_range(sc, 360);
    lv_scale_set_rotation(sc, 270);          /* 0 deg at the top, increasing clockwise */
    lv_scale_set_total_tick_count(sc, 37);
    lv_scale_set_major_tick_every(sc, 3);
    lv_scale_set_label_show(sc, true);
    lv_scale_set_text_src(sc, SCALE_TXT);
    lv_obj_set_style_line_width(sc, 0, LV_PART_MAIN);
    lv_obj_set_style_length(sc, 10, LV_PART_ITEMS);
    lv_obj_set_style_line_width(sc, 1, LV_PART_ITEMS);
    lv_obj_set_style_length(sc, 18, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(sc, 2, LV_PART_INDICATOR);
    lv_obj_set_style_text_font(sc, &nd_ui_18, LV_PART_INDICATOR);
    s_w.scale = sc;

    hull_build();
    s_w.hull = lv_line_create(s_w.dial);
    make_plain(s_w.hull);
    lv_obj_set_style_line_width(s_w.hull, 2, 0);
    line_set(s_w.hull, s_w.hull_pts, HULL_N, s_w.hull_st);

    s_w.tri = lv_line_create(s_w.dial);
    make_plain(s_w.tri);
    lv_obj_set_style_line_width(s_w.tri, 3, 0);
    lv_obj_set_style_line_rounded(s_w.tri, true, 0);
    set_hidden(s_w.tri, true);

    s_w.needle = lv_line_create(s_w.dial);
    make_plain(s_w.needle);
    lv_obj_set_style_line_width(s_w.needle, 7, 0);
    lv_obj_set_style_line_rounded(s_w.needle, true, 0);
    set_hidden(s_w.needle, true);

    s_w.aws_title = ui_label(s_w.dial, &nd_ui_14, UI_TONE_DIM, "AWS");
    lv_obj_align(s_w.aws_title, LV_ALIGN_CENTER, 0, -20);
    s_w.aws_val = ui_label(s_w.dial, &nd_num_42, UI_TONE_TX, UI_NODATA);
    lv_obj_align(s_w.aws_val, LV_ALIGN_CENTER, 0, 10);
}

/* ---- Right column ---------------------------------------------------------------------- */

static void build_graph(lv_obj_t *graph)
{
    s_w.g_title = lv_label_create(graph);
    lv_obj_add_style(s_w.g_title, ui_st()->lbl, 0);
    lv_obj_set_pos(s_w.g_title, 14, 23);
    lv_label_set_text(s_w.g_title, "TWS, gust band");

    for (int i = 0; i < SPAN_BTNS; i++) {
        lv_obj_t *b = ui_obj(graph);
        lv_obj_set_size(b, 60, 44);
        lv_obj_set_pos(b, 286 + i * 66, 8);
        lv_obj_add_style(b, ui_st()->panel2, 0);
        lv_obj_set_style_text_font(b, &nd_ui_15, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, SPAN_BTN_TXT[i]);
        lv_obj_center(l);
        lv_obj_set_style_border_width(b, 2, LV_STATE_CHECKED);
        s_w.btn[i] = b;
    }

    s_w.chart = lv_chart_create(graph);
    make_plain(s_w.chart);
    lv_obj_set_size(s_w.chart, 530, 130);
    lv_obj_set_pos(s_w.chart, 14, 60);
    lv_chart_set_type(s_w.chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_w.chart, CHART_N);
    lv_chart_set_div_line_count(s_w.chart, 4, 0);
    lv_obj_set_style_line_width(s_w.chart, 1, LV_PART_MAIN);
    lv_obj_set_style_line_width(s_w.chart, 2, LV_PART_ITEMS);
    lv_obj_set_style_width(s_w.chart, 0, LV_PART_INDICATOR);  /* no point markers */
    lv_obj_set_style_height(s_w.chart, 0, LV_PART_INDICATOR);
    s_w.axis_top = 100;
    lv_chart_set_axis_range(s_w.chart, LV_CHART_AXIS_PRIMARY_Y, 0, s_w.axis_top);
    s_w.ser_max = lv_chart_add_series(s_w.chart, lv_color_black(), LV_CHART_AXIS_PRIMARY_Y);
    s_w.ser_min = lv_chart_add_series(s_w.chart, lv_color_black(), LV_CHART_AXIS_PRIMARY_Y);
    s_w.ser_avg = lv_chart_add_series(s_w.chart, lv_color_black(), LV_CHART_AXIS_PRIMARY_Y);

    s_w.t_left = ui_label(graph, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_align(s_w.t_left, LV_ALIGN_TOP_LEFT, 14, 196);
    s_w.t_mid = ui_label(graph, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_align(s_w.t_mid, LV_ALIGN_TOP_MID, 0, 196);
    s_w.t_right = ui_label(graph, &nd_ui_12, UI_TONE_DIM, "now");
    lv_obj_align(s_w.t_right, LV_ALIGN_TOP_RIGHT, -14, 196);
}

static void apply_colours(void)
{
    const ui_theme_t *k = ui_theme();

    for (int i = 0; i < 4; i++) {
        lv_color_t c = SECTORS[i].port ? k->port : k->stbd;
        if (SECTORS[i].downwind) {
            c = lv_color_mix(c, k->panel2, 128);   /* fainter: 50 % over the dial disc */
        }
        lv_obj_set_style_arc_color(s_w.arc[i], c, LV_PART_MAIN);
    }

    lv_obj_set_style_line_color(s_w.scale, k->dim, LV_PART_ITEMS);
    lv_obj_set_style_line_color(s_w.scale, k->dim, LV_PART_INDICATOR);
    lv_obj_set_style_text_color(s_w.scale, k->dim, LV_PART_INDICATOR);

    lv_obj_set_style_line_color(s_w.hull, k->dim, 0);
    lv_obj_set_style_line_color(s_w.tri, k->warn, 0);
    lv_obj_set_style_line_color(s_w.needle, k->acc, 0);

    lv_obj_set_style_line_color(s_w.chart, k->grid, LV_PART_MAIN);
    lv_chart_set_series_color(s_w.chart, s_w.ser_max, k->dim);
    lv_chart_set_series_color(s_w.chart, s_w.ser_min, k->dim);
    lv_chart_set_series_color(s_w.chart, s_w.ser_avg, k->acc);

    for (int i = 0; i < SPAN_BTNS; i++) {
        lv_obj_set_style_border_color(s_w.btn[i], k->acc, LV_STATE_CHECKED);
        lv_obj_set_style_text_color(s_w.btn[i], k->acc, LV_STATE_CHECKED);
        lv_obj_set_style_text_color(s_w.btn[i], k->dim, 0);
    }
}

static void span_select(int i)
{
    s_w.span = i;
    for (int k = 0; k < SPAN_BTNS; k++) {
        if (k == i) {
            lv_obj_add_state(s_w.btn[k], LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(s_w.btn[k], LV_STATE_CHECKED);
        }
    }
    set_txt(s_w.t_left, SPAN_T0[i]);
    set_txt(s_w.t_mid, SPAN_T1[i]);
    s_w.chart_next = 0;   /* refresh now, not after the 10 s throttle */
}

static void span_cb(lv_event_t *e)
{
    span_select((int)(intptr_t)lv_event_get_user_data(e));
}

/* ---- Chart ------------------------------------------------------------------------------ */

/** Display value (x10, integer) of a logged TWS in kn. */
static int32_t tenths(double kn)
{
    return (int32_t)lround(spd_disp(nm_kn_to_ms(kn)) * 10.0);
}

static void chart_refresh(nd_time_ms_t now)
{
    s_w.chart_next = now + CHART_UPD_MS;

    log_rings_t *r = g_app.rings;   /* NULL if the PSRAM allocation failed */
    if (!r || s_w.tws_ch < 0) {
        return;
    }
    if (!app_rings_trylock()) {     /* boot refill holds it: try again in 1 s, never block the UI */
        s_w.chart_next = now + 1000;
        return;
    }
    const int64_t span = (int64_t)SPAN_MS[s_w.span];
    const int64_t t_to = (int64_t)now + r->time_offset_ms;
    const int64_t t_from = t_to - span;
    size_t n = 0;
    log_tier_t tier = LOG_TIER_1;
    log_query(r, s_w.tws_ch, t_from, t_to, CHART_N, s_qpts, &n, &tier);
    app_rings_unlock();

    int32_t *y_max = lv_chart_get_series_y_array(s_w.chart, s_w.ser_max);
    int32_t *y_min = lv_chart_get_series_y_array(s_w.chart, s_w.ser_min);
    int32_t *y_avg = lv_chart_get_series_y_array(s_w.chart, s_w.ser_avg);
    if (!y_max || !y_min || !y_avg) {
        return;
    }
    for (int i = 0; i < CHART_N; i++) {
        y_max[i] = y_min[i] = y_avg[i] = LV_CHART_POINT_NONE;
    }
    double peak = 0.0;
    for (size_t k = 0; k < n && k < CHART_N; k++) {
        const log_point_t *p = &s_qpts[k];
        double fi = (double)(p->t_ms - t_from) * (CHART_N - 1) / (double)span;
        long idx = lround(fi);
        if (idx < 0) idx = 0;
        if (idx > CHART_N - 1) idx = CHART_N - 1;
        if (isfinite(p->min)) y_min[idx] = tenths(p->min);
        if (isfinite(p->max)) {
            y_max[idx] = tenths(p->max);
            if (p->max > peak) peak = p->max;
        }
        if (isfinite(p->avg)) y_avg[idx] = tenths(p->avg);
    }

    /* Y range: 0 .. peak rounded up, at least 10 display units. */
    int32_t top = (int32_t)lround(ceil(tenths(peak) / 10.0 + 1.0)) * 10;
    if (top < 100) {
        top = 100;
    }
    if (top != s_w.axis_top) {
        s_w.axis_top = top;
        lv_chart_set_axis_range(s_w.chart, LV_CHART_AXIS_PRIMARY_Y, 0, top);
    }
    lv_chart_refresh(s_w.chart);
}

/* ---- Per-tick updates -------------------------------------------------------------------- */

static void needle_update(const bd_snapshot_t *s, nd_time_ms_t now)
{
    double v = 0.0;
    if (ui_get(s, ND_F_AWA, now, &v)) {
        double b = deg360(ND_RAD2DEG(v));
        s_w.nd_pts[0] = polar(40.0, b);              /* starts clear of the centre text */
        s_w.nd_pts[1] = polar(DIAL_R - 12.0, b);
        line_set(s_w.needle, s_w.nd_pts, 2, s_w.nd_st);
        set_hidden(s_w.needle, false);
    } else {
        set_hidden(s_w.needle, true);
    }

    if (ui_get(s, ND_F_TWA, now, &v)) {
        double b = deg360(ND_RAD2DEG(v));
        double a = b * (ND_PI / 180.0);
        double tx = cos(a) * 8.0, ty = sin(a) * 8.0;   /* half base width, along the rim */
        lv_point_precise_t apex = polar(184.0, b);
        lv_point_precise_t base = polar(198.0, b);
        s_w.tri_pts[0] = apex;
        s_w.tri_pts[1].x = (lv_value_precise_t)lround(base.x - tx);
        s_w.tri_pts[1].y = (lv_value_precise_t)lround(base.y - ty);
        s_w.tri_pts[2].x = (lv_value_precise_t)lround(base.x + tx);
        s_w.tri_pts[2].y = (lv_value_precise_t)lround(base.y + ty);
        s_w.tri_pts[3] = apex;
        line_set(s_w.tri, s_w.tri_pts, 4, s_w.tri_st);
        set_hidden(s_w.tri, false);
    } else {
        set_hidden(s_w.tri, true);
    }
}

static void update_1hz(const bd_snapshot_t *s, nd_time_ms_t now)
{
    double tws = 0.0, twd = 0.0, awa = 0.0, twa = 0.0, aws = 0.0, vmg = 0.0, gws = 0.0, gwd = 0.0, tws_x = 0.0;
    const bool tws_ok = ui_get(s, ND_F_TWS, now, &tws);
    const bool twd_ok = ui_get(s, ND_F_TWD, now, &twd);
    const bool awa_ok = ui_get(s, ND_F_AWA, now, &awa);
    const bool twa_ok = ui_get(s, ND_F_TWA, now, &twa);
    const bool aws_ok = ui_get(s, ND_F_AWS, now, &aws);
    const bool vmg_ok = ui_get(s, ND_F_VMG, now, &vmg);
    const bool gws_ok = ui_get(s, ND_F_GWS, now, &gws);
    const bool gwd_ok = ui_get(s, ND_F_GWD, now, &gwd);
    const bool x_ok = ui_get(s, ND_F_TWS_EXT, now, &tws_x);

    /* 1 Hz sample. After a hidden period the missing seconds go in as gaps. */
    uint64_t steps = 1;
    if (s_w.have_1hz && now > s_w.last_1hz) {
        steps = (now - s_w.last_1hz) / 1000u;
        if (steps == 0) {
            steps = 1;
        }
    }
    s_w.last_1hz = s_w.have_1hz ? s_w.last_1hz + steps * 1000u : now;
    s_w.have_1hz = true;
    for (uint64_t k = 1; k < steps && k <= RING_N; k++) {
        ring_gap();
    }
    ring_real(tws_ok ? tws : NAN, twd_ok ? twd : NAN, (uint32_t)(ui_utc() / 1000));

    stats_t st;
    calc_stats(&st);

    const char *unit_spd = ui_unit_speed();
    char b[48], c[48];

    /* TWS, Beaufort, Orca TWS */
    set_txt(s_w.tws.unit, unit_spd);
    if (tws_ok) {
        fmt_spd(b, sizeof b, tws);
        snprintf(c, sizeof c, "Bf %d", nm_beaufort(tws));
    } else {
        snprintf(b, sizeof b, "%s", UI_NODATA);
        snprintf(c, sizeof c, "Bf %s", UI_NODATA);
    }
    set_txt(s_w.tws.value, b);
    set_txt(s_w.tws.sub, c);
    if (x_ok) {
        char v[16];
        fmt_spd(v, sizeof v, tws_x);
        snprintf(c, sizeof c, "Orca TWS %s", v);
        set_txt(s_w.tws.extra, c);
        set_hidden(s_w.tws.extra, false);
    } else {
        set_hidden(s_w.tws.extra, true);
    }

    /* TWD and its 10-min mean */
    double twd_deg = twd_ok ? deg360(ND_RAD2DEG(twd)) : 0.0;
    snprintf(b, sizeof b, twd_ok ? "%03d" : UI_NODATA, (int)lround(twd_deg) % 360);
    set_txt(s_w.twd.value, b);
    if (st.mean_ok) {
        snprintf(c, sizeof c, "10-min mean %03d\xC2\xB0", (int)lround(st.mean_deg) % 360);
    } else {
        snprintf(c, sizeof c, "10-min mean %s", UI_NODATA);
    }
    set_txt(s_w.twd.sub, c);

    /* Gust: max of the 3 s average over the window, with its UTC time */
    if (st.gust_ok) {
        fmt_spd(b, sizeof b, (double)st.gust_ms);
        if (st.gust_utc_s != 0) {
            time_t t = (time_t)st.gust_utc_s;
            struct tm g;
            gmtime_r(&t, &g);
            snprintf(c, sizeof c, "at %02d:%02d UTC", g.tm_hour, g.tm_min);
        } else {
            snprintf(c, sizeof c, "at --:-- UTC");
        }
    } else {
        snprintf(b, sizeof b, "%s", UI_NODATA);
        snprintf(c, sizeof c, "no 3 s average yet");
    }
    set_txt(s_w.gust.value, b);
    set_txt(s_w.gust.unit, unit_spd);
    set_txt(s_w.gust.sub, c);

    /* Shift: TWD now against the 10-min mean; the tack (sign of AWA) decides lift or header. */
    if (twd_ok && st.mean_ok) {
        double shift = wrap180(twd_deg - st.mean_deg);
        snprintf(b, sizeof b, "%+.0f\xC2\xB0", shift);
        set_txt(s_w.shift.value, b);
        if (!awa_ok) {
            set_txt(s_w.shift.unit, "");
            ui_set_tone(s_w.shift.unit, UI_TONE_DIM);
        } else if (fabs(shift) < 0.5) {
            set_txt(s_w.shift.unit, "STEADY");
            ui_set_tone(s_w.shift.unit, UI_TONE_DIM);
        } else {
            bool stbd = awa >= 0.0;
            /* Starboard tack (wind on stbd, AWA > 0): a veer (TWD increases) lets
             * the boat point closer to the wind = LIFT; a back = HEADER.
             * Port tack is the mirror. E.g. stbd tack, TWD 000 -> 010: heading
             * 315 -> 325, closer to the windward mark. (Orchestrator review fix.) */
            bool header = stbd ? (shift < 0.0) : (shift > 0.0);
            set_txt(s_w.shift.unit, header ? "HEADER" : "LIFT");
            ui_set_tone(s_w.shift.unit, header ? UI_TONE_WARN : UI_TONE_OK);
        }
        snprintf(c, sizeof c, "TWD %03d vs mean %03d", (int)lround(twd_deg) % 360, (int)lround(st.mean_deg) % 360);
        set_txt(s_w.shift.sub, c);
    } else {
        set_txt(s_w.shift.value, UI_NODATA);
        set_txt(s_w.shift.unit, "");
        set_txt(s_w.shift.sub, st.mean_ok ? "" : "10-min mean needs 10 s");
    }

    /* VMG */
    set_txt(s_w.vmg.unit, unit_spd);
    if (vmg_ok) {
        fmt_spd(b, sizeof b, vmg);
    } else {
        snprintf(b, sizeof b, "%s", UI_NODATA);
    }
    set_txt(s_w.vmg.value, b);

    /* Ground wind (from SOG/COG): --- when not valid */
    set_txt(s_w.ground.unit, unit_spd);
    if (gws_ok) {
        fmt_spd(b, sizeof b, gws);
    } else {
        snprintf(b, sizeof b, "%s", UI_NODATA);
    }
    set_txt(s_w.ground.value, b);
    if (gwd_ok) {
        snprintf(c, sizeof c, "%03d\xC2\xB0T", (int)lround(deg360(ND_RAD2DEG(gwd))) % 360);
    } else {
        snprintf(c, sizeof c, "%s", UI_NODATA);
    }
    set_txt(s_w.ground.sub, c);

    /* AWS in the dial centre */
    snprintf(c, sizeof c, "AWS %s", unit_spd);
    set_txt(s_w.aws_title, c);
    if (aws_ok) {
        fmt_spd(b, sizeof b, aws);
    } else {
        snprintf(b, sizeof b, "%s", UI_NODATA);
    }
    set_txt(s_w.aws_val, b);

    /* Legend under the dial */
    char la[16], lt[16];
    if (awa_ok) {
        double d = ND_RAD2DEG(awa);
        snprintf(la, sizeof la, "%d\xC2\xB0 %c", (int)lround(fabs(d)), d >= 0.0 ? 'S' : 'P');
    } else {
        snprintf(la, sizeof la, "%s", UI_NODATA);
    }
    if (twa_ok) {
        double d = ND_RAD2DEG(twa);
        snprintf(lt, sizeof lt, "%d\xC2\xB0 %c", (int)lround(fabs(d)), d >= 0.0 ? 'S' : 'P');
    } else {
        snprintf(lt, sizeof lt, "%s", UI_NODATA);
    }
    snprintf(b, sizeof b, "AWA %s \xC2\xB7 TWA %s", la, lt);
    set_txt(s_w.legend, b);

    /* Graph header follows the speed unit */
    snprintf(b, sizeof b, "TWS, gust band (%s)", unit_spd);
    set_txt(s_w.g_title, b);
}

static void wind_create(lv_obj_t *parent)
{
    memset(&s_w, 0, sizeof s_w);
    s_w.p1 = NAN;
    s_w.p2 = NAN;
    s_w.tws_ch = log_channel_find("tws");
    s_w.span = SPAN_DEFAULT;

    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(parent, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(parent, 12, 0);

    /* Left: dial */
    lv_obj_t *left = ui_obj(parent);
    lv_obj_set_size(left, 430, LV_PCT(100));
    lv_obj_add_style(left, ui_st()->panel, 0);
    build_dial(left);
    s_w.legend = ui_label(left, &nd_ui_18, UI_TONE_TX, "");
    lv_obj_align(s_w.legend, LV_ALIGN_BOTTOM_MID, 0, -8);

    /* Right: column of three rows */
    lv_obj_t *right = ui_obj(parent);
    lv_obj_set_size(right, 558, LV_PCT(100));
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(right, 10, 0);

    lv_obj_t *top = ui_obj(right);
    lv_obj_set_size(top, 558, 130);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(top, 10, 0);
    s_w.tws = make_panel(top, "TWS", &nd_num_52, true);
    s_w.tws.extra = ui_label(s_w.tws.row, &nd_ui_14, UI_TONE_DIM, "");
    set_hidden(s_w.tws.extra, true);
    s_w.twd = make_panel(top, "TWD", &nd_num_52, true);
    s_w.gust = make_panel(top, "Gust (10 min)", &nd_num_52, true);

    lv_obj_t *mid = ui_obj(right);
    lv_obj_set_size(mid, 558, 96);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(mid, 10, 0);
    s_w.shift = make_panel(mid, "Shift", &nd_num_34, true);
    s_w.vmg = make_panel(mid, "VMG", &nd_num_34, true);
    s_w.ground = make_panel(mid, "Ground wind", &nd_num_34, true);

    lv_obj_t *graph = ui_obj(right);
    lv_obj_set_size(graph, 558, 218);
    lv_obj_add_style(graph, ui_st()->panel, 0);
    build_graph(graph);

    for (int i = 0; i < SPAN_BTNS; i++) {
        lv_obj_add_event_cb(s_w.btn[i], span_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    span_select(s_w.span);
    apply_colours();
    s_w.created = true;
}

static void wind_update(const bd_snapshot_t *s, nd_time_ms_t now)
{
    if (!s_w.created) {
        return;
    }
    needle_update(s, now);
    if (!s_w.have_1hz || now - s_w.last_1hz >= 1000u) {
        update_1hz(s, now);
    }
    if (now >= s_w.chart_next) {
        chart_refresh(now);
    }
}

static void wind_on_show(void)
{
    s_w.chart_next = 0;            /* refresh the graph at once after showing the page */
}

static void wind_on_theme(void)
{
    if (s_w.created) {
        apply_colours();
    }
}

const ui_page_t ui_page_wind = {
    .name = "Wind",
    .create = wind_create,
    .update = wind_update,
    .on_show = wind_on_show,
    .on_theme = wind_on_theme,
    .update_ms = 200,
    .eager = true,       /* 10-min gust/shift statistics from power-on */
    .bg_update = true,
};
