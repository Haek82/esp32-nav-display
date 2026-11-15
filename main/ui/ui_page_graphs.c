/**
 * @file ui_page_graphs.c
 * @brief Graphs page (T36, SPEC 10.1 / 10.3): history of up to two logged channels.
 *
 * Left: channel chips (220 px column, two chips per row, scrolls vertically).
 * Right: span buttons 10m..7d, cursor readout, one lv_chart with the first channel on the
 *        left axis (accent) and the second on the right axis (warn), min/max band as two
 *        faint lines around the avg line, grid, axis labels, time labels.
 *
 * Data: log_query() on the PSRAM rings, only when the channel or span changes, and otherwise
 * every 10 s while the page is visible. The rings lock is only try-locked (retry in 1 s).
 * Both channels share one time grid (spacing = the coarser query spacing), so the chart has
 * one point per bucket and the lines are unbroken. Values are converted to display units
 * (speed, depth, temperature, distance) before they are scaled to int32 for the chart.
 *
 * Touch and hold on the chart shows a cursor line and the readout for that point.
 * Pinch zoom is not implemented (optional in the task).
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

#define GN              240          /* max points per series */
#define GR_UPD_MS       10000u
#define NSPAN           5
#define NSEL            2
#define YSCALE          1000.0       /* chart int = display value * YSCALE */
#define NTICK           5            /* 4 intervals */

#define MAIN_W          768
#define CH_X            58
#define CH_Y            76
#define CH_W            652
#define CH_H            338

enum { ST_OK = 0, ST_EMPTY, ST_NORINGS, ST_NONE };

static const char *const SPAN_TXT[NSPAN] = { "10m", "1h", "6h", "24h", "7d" };
static const int64_t SPAN_MS[NSPAN] = { 600000, 3600000, 21600000, 86400000, 604800000 };
#define SPAN_DEFAULT 1

/* Readable names in chip order. Channels not in the logger table are skipped; channels not
 * listed here (state/enum channels) get no chip. */
typedef struct { const char *key; const char *name; } cname_t;
static const cname_t CNAMES[] = {
    { "tws", "TWS" }, { "twd", "TWD" }, { "awa", "AWA" }, { "best_sog", "SOG" },
    { "stw", "STW" }, { "depth_keel", "Depth" }, { "roll", "Heel" }, { "house_v", "Batt V" },
    { "house_i", "Batt A" }, { "soc", "SOC" }, { "orion_out_i", "Orion A" }, { "water_temp", "Water temp" },
    { "aws", "AWS" }, { "twa", "TWA" }, { "gws", "Ground TWS" }, { "gwd", "Ground TWD" },
    { "vmg", "VMG" }, { "tws_ext", "Orca TWS" }, { "twd_ext", "Orca TWD" },
    { "best_cog", "COG" }, { "hdg_true", "Heading" }, { "gnss_sog", "GNSS SOG" }, { "gnss_cog", "GNSS COG" },
    { "hdg_mag", "Mag hdg" }, { "pitch", "Pitch" }, { "rot", "Rate of turn" },
    { "air_temp", "Air temp" }, { "pressure", "Pressure" }, { "cur_set", "Current set" },
    { "cur_drift", "Current" }, { "gnss_hdop", "HDOP" }, { "gnss_sats", "Satellites" },
    { "ep_radius", "EP radius" }, { "gnss_ep_dist", "GNSS-EP dist" }, { "variation", "Variation" },
    { "consumed", "Consumed Ah" }, { "ttg", "Time to go" }, { "starter_v", "Starter V" },
    { "orion_in_i", "Orion in A" }, { "orion_out_v", "Orion V" },
    { "chg_v", "Charger V" }, { "chg_i", "Charger A" }, { "chg_temp", "Charger temp" },
};
#define NNAMES ((int)(sizeof CNAMES / sizeof CNAMES[0]))

typedef struct {
    bool created;

    /* widgets */
    lv_obj_t *chip[NNAMES];
    int       chip_ch[NNAMES];
    const char *chip_name[NNAMES];
    int       nchips;
    lv_obj_t *btn[NSPAN];
    lv_obj_t *chart, *msg, *cursor, *caption, *ttl_l, *ttl_r;
    lv_obj_t *ro_t, *ro_a, *ro_b;
    lv_obj_t *axl[NTICK], *axr[NTICK], *tl[NTICK];
    lv_chart_series_t *smax[NSEL], *smin[NSEL], *savg[NSEL];

    /* state */
    int sel[NSEL];                 /**< channel numbers, oldest first, -1 = none */
    int span;
    bool dirty;
    nd_time_ms_t next;
    bool cur_active;
    int  cur_idx;

    /* data */
    int      status;
    int      npts;
    int64_t  t_from, t_to, spacing, offset;
    double   ylo[NSEL], yhi[NSEL];
    int      ydec[NSEL];
    int      nq[NSEL];
    float    av[NSEL][GN], mn[NSEL][GN], mx[NSEL][GN];
    log_point_t q[NSEL][GN];
} gr_t;

static EXT_RAM_BSS_ATTR gr_t s_g;     /* ~21 KB, PSRAM */

/* ---- Helpers ------------------------------------------------------------------------- */

static void set_txt(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static void set_hidden(lv_obj_t *o, bool hide)
{
    if (hide) {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

static const char *chan_name(int ch)
{
    for (int i = 0; i < s_g.nchips; i++) {
        if (s_g.chip_ch[i] == ch) {
            return s_g.chip_name[i];
        }
    }
    const log_channel_t *c = log_channel(ch);
    return c ? c->key : "?";
}

static bool chan_circ(int ch)
{
    const log_channel_t *c = log_channel(ch);
    return c && c->circ_period != 0;
}

/** Logged unit -> display unit. Circular channels are degrees and unchanged. */
static double conv(int ch, double v)
{
    const log_channel_t *c = log_channel(ch);
    if (!c || isnan(v) || c->circ_period != 0) {
        return v;
    }
    if (!strcmp(c->unit, "kn")) {   /* wind channels follow the separate wind unit */
        return ui_field_is_wind(c->field) ? ui_wind_disp(nm_kn_to_ms(v)) : ui_speed_disp(nm_kn_to_ms(v));
    }
    if (!strcmp(c->unit, "m")) {
        return ui_units()->depth == SET_DEPTH_FT ? v / 0.3048 : v;
    }
    if (!strcmp(c->unit, "degC")) {
        return ui_units()->temp == SET_TEMP_F ? v * 1.8 + 32.0 : v;
    }
    if (!strcmp(c->unit, "NM")) {
        return ui_units()->dist == SET_DIST_KM ? v * 1.852 : v;
    }
    return v;
}

/** Display unit text (UTF-8). "" for unitless channels. */
static const char *unit_txt(int ch, char *buf, size_t n)
{
    const log_channel_t *c = log_channel(ch);
    buf[0] = 0;
    if (!c) {
        return buf;
    }
    if (c->circ_period != 0 || !strcmp(c->unit, "deg")) {
        snprintf(buf, n, "\xC2\xB0");
    } else if (!strcmp(c->unit, "kn")) {
        snprintf(buf, n, "%s", ui_field_is_wind(c->field) ? ui_unit_wind() : ui_unit_speed());
    } else if (!strcmp(c->unit, "m")) {
        snprintf(buf, n, "%s", ui_unit_depth());
    } else if (!strcmp(c->unit, "degC")) {
        snprintf(buf, n, "\xC2\xB0%s", ui_unit_temp());
    } else if (!strcmp(c->unit, "NM")) {
        snprintf(buf, n, "%s", ui_unit_dist());
    } else if (!strcmp(c->unit, "pct")) {
        snprintf(buf, n, "%%");
    } else {
        snprintf(buf, n, "%s", c->unit);
    }
    return buf;
}

/** Decimals for readouts. */
static int val_dec(int ch)
{
    const log_channel_t *c = log_channel(ch);
    if (!c) return 1;
    if (c->circ_period != 0 || !strcmp(c->unit, "deg")) return 0;
    if (!strcmp(c->unit, "V") || !strcmp(c->unit, "NM")) return 2;
    if (c->unit[0] == 0 || !strcmp(c->unit, "min")) return c->decimals;
    return 1;
}

static void fmt_val(char *b, size_t n, int ch, double v)
{
    if (isnan(v)) {
        snprintf(b, n, "%s", UI_NODATA);
    } else {
        snprintf(b, n, "%.*f", val_dec(ch), v);
    }
}

static double nice_step(double t)
{
    if (t <= 0.0) {
        return 1.0;
    }
    double e = pow(10.0, floor(log10(t)));
    double m = t / e;
    double n = m <= 1.0 ? 1.0 : m <= 2.0 ? 2.0 : m <= 2.5 ? 2.5 : m <= 5.0 ? 5.0 : 10.0;
    return n * e;
}

static int step_dec(double step)
{
    for (int d = 0; d < 4; d++) {
        double s = step * pow(10.0, d);
        if (fabs(s - round(s)) < 1e-6) {
            return d;
        }
    }
    return 3;
}

static void fmt_time(char *b, size_t n, int64_t t_ms)
{
    if (s_g.offset == 0) {   /* ring time is not UTC yet: show age */
        int64_t age = (s_g.t_to - t_ms) / 1000;
        if (age < 0) age = 0;
        if (age >= 3600) {
            snprintf(b, n, "-%dh%02d", (int)(age / 3600), (int)(age % 3600 / 60));
        } else {
            snprintf(b, n, "-%dm", (int)(age / 60));
        }
        return;
    }
    time_t t = (time_t)(t_ms / 1000);
    struct tm g;
    gmtime_r(&t, &g);
    if (SPAN_MS[s_g.span] > 86400000) {
        snprintf(b, n, "%02d.%02d %02dh", g.tm_mday, g.tm_mon + 1, g.tm_hour);
    } else {
        snprintf(b, n, "%02d:%02d", g.tm_hour, g.tm_min);
    }
}

static lv_color_t chan_colour(int k)
{
    return k == 0 ? ui_theme()->acc : ui_theme()->warn;
}

/* ---- Colours / chips ------------------------------------------------------------------- */

static int sel_slot(int ch)
{
    for (int k = 0; k < NSEL; k++) {
        if (s_g.sel[k] == ch) return k;
    }
    return -1;
}

static void style_chips(void)
{
    const ui_theme_t *t = ui_theme();
    for (int i = 0; i < s_g.nchips; i++) {
        int k = sel_slot(s_g.chip_ch[i]);
        lv_obj_t *c = s_g.chip[i];
        lv_obj_t *l = lv_obj_get_child(c, 0);
        if (k >= 0) {
            lv_obj_set_style_border_width(c, 2, 0);
            lv_obj_set_style_border_color(c, chan_colour(k), 0);
            lv_obj_set_style_text_color(l, chan_colour(k), 0);
        } else {
            lv_obj_set_style_border_width(c, 1, 0);
            lv_obj_set_style_border_color(c, t->line, 0);
            lv_obj_set_style_text_color(l, t->tx, 0);
        }
    }
}

static void style_chart(void)
{
    const ui_theme_t *t = ui_theme();
    lv_obj_set_style_line_color(s_g.chart, t->grid, LV_PART_MAIN);
    for (int k = 0; k < NSEL; k++) {
        lv_color_t c = chan_colour(k);
        lv_color_t band = lv_color_mix(c, t->panel, 110);
        lv_chart_set_series_color(s_g.chart, s_g.smax[k], band);
        lv_chart_set_series_color(s_g.chart, s_g.smin[k], band);
        lv_chart_set_series_color(s_g.chart, s_g.savg[k], c);
    }
    for (int i = 0; i < NSPAN; i++) {
        lv_obj_set_style_border_color(s_g.btn[i], t->acc, LV_STATE_CHECKED);
        lv_obj_set_style_text_color(s_g.btn[i], t->acc, LV_STATE_CHECKED);
        lv_obj_set_style_text_color(s_g.btn[i], t->dim, 0);
    }
    lv_obj_set_style_bg_color(s_g.cursor, t->tx, 0);
    style_chips();
}

/* ---- Data -> chart ------------------------------------------------------------------------ */

static void compute_range(int k)
{
    int ch = s_g.sel[k];
    if (ch < 0) {
        return;
    }
    if (chan_circ(ch)) {
        const log_channel_t *c = log_channel(ch);
        s_g.ylo[k] = c->circ_signed ? -180.0 : 0.0;
        s_g.yhi[k] = s_g.ylo[k] + 360.0;
        s_g.ydec[k] = 0;
        return;
    }
    double lo = INFINITY, hi = -INFINITY;
    for (int i = 0; i < s_g.npts; i++) {
        const float v[3] = { s_g.av[k][i], s_g.mn[k][i], s_g.mx[k][i] };
        for (int j = 0; j < 3; j++) {
            if (isfinite(v[j])) {
                if (v[j] < lo) lo = v[j];
                if (v[j] > hi) hi = v[j];
            }
        }
    }
    if (!isfinite(lo)) {
        lo = 0.0;
        hi = 1.0;
    }
    if (hi - lo < 1e-6) {
        double pad = fmax(fabs(hi) * 0.05, 0.5);
        lo -= pad;
        hi += pad;
    }
    if (lo >= 0.0 && lo <= 0.4 * hi) {
        lo = 0.0;
    }
    double step = nice_step((hi - lo) / 4.0);
    double base = floor(lo / step + 1e-9) * step;
    for (int g = 0; g < 6 && base + 4.0 * step < hi - 1e-9; g++) {
        step = nice_step(step * 1.01);
        base = floor(lo / step + 1e-9) * step;
    }
    s_g.ylo[k] = base;
    s_g.yhi[k] = base + 4.0 * step;
    s_g.ydec[k] = step_dec(step);
}

static int32_t to_chart(int k, double v)
{
    if (!isfinite(v)) {
        return LV_CHART_POINT_NONE;
    }
    if (v < s_g.ylo[k]) v = s_g.ylo[k];
    if (v > s_g.yhi[k]) v = s_g.yhi[k];
    return (int32_t)lround(v * YSCALE);
}

static void caption_set(void)
{
    char b[160], res[24];
    int64_t sp = s_g.spacing / 1000;
    if (sp < 60) {
        snprintf(res, sizeof res, "%d s", (int)sp);
    } else if (sp < 3600) {
        snprintf(res, sizeof res, "%d min", (int)((sp + 30) / 60));
    } else {
        snprintf(res, sizeof res, "%.1f h", (double)sp / 3600.0);
    }
    snprintf(b, sizeof b, "shaded band = min/max per %s \xC2\xB7 touch and hold for the cursor", res);
    set_txt(s_g.caption, b);
}

static void readout_update(void)
{
    char b[96], v[24], u[16], m[24];
    if (s_g.status != ST_OK || s_g.npts < 2) {
        set_txt(s_g.ro_t, "");
        set_txt(s_g.ro_a, "");
        set_txt(s_g.ro_b, "");
        return;
    }
    int idx = s_g.cur_idx;
    if (!s_g.cur_active) {   /* live: newest point that has data */
        idx = -1;
        for (int i = s_g.npts - 1; i >= 0 && idx < 0; i--) {
            for (int k = 0; k < NSEL; k++) {
                if (s_g.sel[k] >= 0 && isfinite(s_g.av[k][i])) {
                    idx = i;
                    break;
                }
            }
        }
        if (idx < 0) idx = s_g.npts - 1;
    }
    if (idx >= s_g.npts) idx = s_g.npts - 1;
    char tb[24];
    fmt_time(tb, sizeof tb, s_g.t_from + (int64_t)idx * s_g.spacing);
    snprintf(b, sizeof b, "%s%s", tb, s_g.offset != 0 ? " UTC" : "");
    set_txt(s_g.ro_t, b);

    lv_obj_t *lab[NSEL] = { s_g.ro_a, s_g.ro_b };
    for (int k = 0; k < NSEL; k++) {
        int ch = s_g.sel[k];
        if (ch < 0) {
            set_txt(lab[k], "");
            continue;
        }
        fmt_val(v, sizeof v, ch, s_g.av[k][idx]);
        unit_txt(ch, u, sizeof u);
        const bool tight = (u[0] == '\xC2' && u[1] == '\xB0' && u[2] == 0) || u[0] == '%';
        const bool nodata = isnan(s_g.av[k][idx]);
        if (!chan_circ(ch) && !nodata && isfinite(s_g.mx[k][idx])) {
            fmt_val(m, sizeof m, ch, s_g.mx[k][idx]);
            snprintf(b, sizeof b, " \xC2\xB7 %s %s%s%s (max %s)", chan_name(ch), v, tight ? "" : " ", u, m);
        } else {
            snprintf(b, sizeof b, " \xC2\xB7 %s %s%s%s", chan_name(ch), v, (tight || nodata) ? "" : " ", nodata ? "" : u);
        }
        set_txt(lab[k], b);
    }
}

static void render(void)
{
    const bool ok = s_g.status == ST_OK;
    lv_chart_set_point_count(s_g.chart, ok ? (uint32_t)s_g.npts : 2);

    for (int k = 0; k < NSEL; k++) {
        int32_t *ymax = lv_chart_get_series_y_array(s_g.chart, s_g.smax[k]);
        int32_t *ymin = lv_chart_get_series_y_array(s_g.chart, s_g.smin[k]);
        int32_t *yavg = lv_chart_get_series_y_array(s_g.chart, s_g.savg[k]);
        const int n = ok ? s_g.npts : 2;
        const bool act = ok && s_g.sel[k] >= 0;
        if (act) {
            compute_range(k);
        }
        if (ymax && ymin && yavg) {
            for (int i = 0; i < n; i++) {
                if (act) {
                    ymax[i] = to_chart(k, s_g.mx[k][i]);
                    ymin[i] = to_chart(k, s_g.mn[k][i]);
                    yavg[i] = to_chart(k, s_g.av[k][i]);
                } else {
                    ymax[i] = ymin[i] = yavg[i] = LV_CHART_POINT_NONE;
                }
            }
        }
        lv_chart_axis_t ax = k == 0 ? LV_CHART_AXIS_PRIMARY_Y : LV_CHART_AXIS_SECONDARY_Y;
        if (act) {
            lv_chart_set_axis_range(s_g.chart, ax, (int32_t)lround(s_g.ylo[k] * YSCALE), (int32_t)lround(s_g.yhi[k] * YSCALE));
        }
    }
    lv_chart_refresh(s_g.chart);

    /* Axis labels and titles */
    char b[40], u[16], t[64];
    for (int k = 0; k < NSEL; k++) {
        lv_obj_t **ax = k == 0 ? s_g.axl : s_g.axr;
        const bool act = ok && s_g.sel[k] >= 0;
        for (int i = 0; i < NTICK; i++) {
            if (act) {
                double v = s_g.ylo[k] + (s_g.yhi[k] - s_g.ylo[k]) * i / (NTICK - 1);
                snprintf(b, sizeof b, "%.*f", s_g.ydec[k], v);
                set_txt(ax[i], b);
            }
            set_hidden(ax[i], !act);
        }
        lv_obj_t *ttl = k == 0 ? s_g.ttl_l : s_g.ttl_r;
        if (act) {
            unit_txt(s_g.sel[k], u, sizeof u);
            snprintf(t, sizeof t, "%s%s%s", chan_name(s_g.sel[k]), u[0] ? " " : "", u);
            set_txt(ttl, t);
        } else {
            set_txt(ttl, "");
        }
    }
    for (int i = 0; i < NTICK; i++) {
        if (ok) {
            fmt_time(b, sizeof b, s_g.t_from + (s_g.t_to - s_g.t_from) * i / (NTICK - 1));
            set_txt(s_g.tl[i], b);
        }
        set_hidden(s_g.tl[i], !ok);
    }

    /* Message */
    if (ok) {
        set_hidden(s_g.msg, true);
        caption_set();
    } else {
        set_txt(s_g.msg, s_g.status == ST_NORINGS ? "History not available"
                         : s_g.status == ST_NONE  ? "Select a channel"
                                                  : "No history yet");
        set_hidden(s_g.msg, false);
        set_txt(s_g.caption, "shaded band = min/max \xC2\xB7 touch and hold for the cursor");
    }
    if (!ok || !s_g.cur_active) {
        set_hidden(s_g.cursor, true);
        s_g.cur_active = false;
    }
    readout_update();
}

static void refresh(nd_time_ms_t now)
{
    s_g.dirty = false;
    s_g.next = now + GR_UPD_MS;

    if (s_g.sel[0] < 0 && s_g.sel[1] < 0) {
        s_g.status = ST_NONE;
        render();
        return;
    }
    log_rings_t *r = g_app.rings;
    if (!r) {
        s_g.status = ST_NORINGS;
        render();
        return;
    }
    if (!app_rings_trylock()) {      /* boot refill holds it: retry in 1 s */
        s_g.dirty = true;
        s_g.next = now + 1000;
        return;
    }
    const int64_t span = SPAN_MS[s_g.span];
    s_g.offset = r->time_offset_ms;
    s_g.t_to = (int64_t)now + s_g.offset;
    s_g.t_from = s_g.t_to - span;
    for (int k = 0; k < NSEL; k++) {
        size_t n = 0;
        log_tier_t tier = LOG_TIER_1;
        s_g.nq[k] = 0;
        if (s_g.sel[k] >= 0 &&
            log_query(r, s_g.sel[k], s_g.t_from, s_g.t_to, GN, s_g.q[k], &n, &tier) == ND_OK) {
            s_g.nq[k] = (int)(n > GN ? GN : n);
        }
    }
    app_rings_unlock();

    /* Common grid: coarser of the two query spacings. */
    int64_t sp = 0;
    int total = 0;
    for (int k = 0; k < NSEL; k++) {
        total += s_g.nq[k];
        if (s_g.nq[k] >= 2) {
            int64_t d = s_g.q[k][1].t_ms - s_g.q[k][0].t_ms;
            if (d > sp) sp = d;
        }
    }
    if (total == 0) {
        s_g.status = ST_EMPTY;
        s_g.npts = 2;
        render();
        return;
    }
    if (sp <= 0) {
        sp = span / (GN - 1);
    }
    int64_t np = span / sp + 1;
    if (np < 2) np = 2;
    if (np > GN) np = GN;
    s_g.npts = (int)np;
    s_g.spacing = sp;
    s_g.status = ST_OK;

    for (int k = 0; k < NSEL; k++) {
        for (int i = 0; i < s_g.npts; i++) {
            s_g.av[k][i] = s_g.mn[k][i] = s_g.mx[k][i] = NAN;
        }
        const int ch = s_g.sel[k];
        const bool circ = ch >= 0 && chan_circ(ch);
        for (int j = 0; j < s_g.nq[k]; j++) {
            const log_point_t *p = &s_g.q[k][j];
            long idx = lround((double)(p->t_ms - s_g.t_from) / (double)sp);
            if (idx < 0 || idx >= s_g.npts) {
                if (idx >= s_g.npts && idx < s_g.npts + 2) idx = s_g.npts - 1;
                else continue;
            }
            double a = conv(ch, p->avg), lo = conv(ch, p->min), hi = conv(ch, p->max);
            if (!isfinite(a)) {
                continue;
            }
            if (circ && lo > hi) {   /* band straddles the wrap: no band for this point */
                lo = hi = NAN;
            }
            s_g.av[k][idx] = (float)a;
            s_g.mn[k][idx] = (float)lo;
            s_g.mx[k][idx] = (float)hi;
        }
        if (circ) {   /* break the avg line at the wrap instead of drawing a vertical stroke */
            float prev = NAN;
            for (int i = 0; i < s_g.npts; i++) {
                float cur = s_g.av[k][i];
                if (isfinite(cur) && isfinite(prev) && fabsf(cur - prev) > 180.0f) {
                    s_g.av[k][i] = NAN;
                    s_g.mn[k][i] = s_g.mx[k][i] = NAN;
                }
                if (isfinite(cur)) prev = cur;
            }
        }
    }
    if (s_g.cur_idx >= s_g.npts) {
        s_g.cur_idx = s_g.npts - 1;
    }
    render();
}

/* ---- Events --------------------------------------------------------------------------------- */

static void chip_cb(lv_event_t *e)
{
    int ch = (int)(intptr_t)lv_event_get_user_data(e);
    int k = sel_slot(ch);
    if (k >= 0) {                       /* deselect */
        if (k == 0) {
            s_g.sel[0] = s_g.sel[1];
        }
        s_g.sel[1] = -1;
    } else if (s_g.sel[0] < 0) {
        s_g.sel[0] = ch;
    } else if (s_g.sel[1] < 0) {
        s_g.sel[1] = ch;
    } else {                            /* a third replaces the oldest */
        s_g.sel[0] = s_g.sel[1];
        s_g.sel[1] = ch;
    }
    style_chips();
    s_g.cur_active = false;
    s_g.dirty = true;
    s_g.next = 0;
}

static void span_select(int i)
{
    s_g.span = i;
    for (int k = 0; k < NSPAN; k++) {
        if (k == i) {
            lv_obj_add_state(s_g.btn[k], LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(s_g.btn[k], LV_STATE_CHECKED);
        }
    }
    s_g.cur_active = false;
    s_g.dirty = true;
    s_g.next = 0;
}

static void span_cb(lv_event_t *e)
{
    span_select((int)(intptr_t)lv_event_get_user_data(e));
}

static void cursor_place(void)
{
    lv_indev_t *in = lv_indev_active();
    if (!in || s_g.status != ST_OK || s_g.npts < 2) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(in, &p);
    lv_area_t a;
    lv_obj_get_coords(s_g.chart, &a);
    int32_t w = lv_area_get_width(&a);
    int32_t x = p.x - a.x1;
    if (x < 0) x = 0;
    if (x > w - 1) x = w - 1;
    int idx = (int)lround((double)x * (s_g.npts - 1) / (double)(w - 1));
    s_g.cur_idx = idx;
    lv_obj_set_x(s_g.cursor, CH_X + (int32_t)lround((double)idx * (w - 1) / (s_g.npts - 1)));
    set_hidden(s_g.cursor, false);
    readout_update();
}

static void chart_cb(lv_event_t *e)
{
    switch (lv_event_get_code(e)) {
    case LV_EVENT_LONG_PRESSED:
        s_g.cur_active = true;
        cursor_place();
        break;
    case LV_EVENT_PRESSING:
        if (s_g.cur_active) {
            cursor_place();
        }
        break;
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
        if (s_g.cur_active) {
            s_g.cur_active = false;
            set_hidden(s_g.cursor, true);
            readout_update();
        }
        break;
    default:
        break;
    }
}

/* ---- Build ------------------------------------------------------------------------------------- */

static lv_obj_t *plain_label(lv_obj_t *parent, const lv_font_t *f, ui_tone_t tone, int x, int y, int w, lv_text_align_t al)
{
    lv_obj_t *l = ui_label(parent, f, tone, "");
    lv_obj_set_pos(l, x, y);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_align(l, al, 0);
    return l;
}

static void graphs_create(lv_obj_t *parent)
{
    memset(&s_g, 0, sizeof s_g);
    s_g.sel[0] = log_channel_find("tws");
    s_g.sel[1] = log_channel_find("twd");
    s_g.span = SPAN_DEFAULT;
    s_g.status = ST_EMPTY;
    s_g.npts = 2;
    s_g.spacing = 1000;

    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(parent, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(parent, 12, 0);

    /* Left: channel chips */
    lv_obj_t *left = ui_obj(parent);
    lv_obj_set_size(left, 220, LV_PCT(100));
    lv_obj_add_style(left, ui_st()->panel, 0);
    lv_obj_t *cap = lv_label_create(left);
    lv_obj_add_style(cap, ui_st()->lbl, 0);
    lv_label_set_text(cap, "Channels (max 2)");
    lv_obj_set_pos(cap, 8, 8);

    lv_obj_t *box = ui_obj(left);
    lv_obj_set_size(box, 204, 464 - 8 - 26 - 8);
    lv_obj_set_pos(box, 8, 30);
    lv_obj_add_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(box, 6, 0);
    lv_obj_set_style_pad_column(box, 6, 0);
    for (int i = 0; i < NNAMES; i++) {
        int ch = log_channel_find(CNAMES[i].key);
        if (ch < 0) {
            continue;
        }
        lv_obj_t *c = ui_obj(box);
        lv_obj_set_size(c, 99, 46);
        lv_obj_add_style(c, ui_st()->panel2, 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_text_font(c, &nd_ui_14, 0);
        lv_obj_t *l = lv_label_create(c);
        lv_label_set_text(l, CNAMES[i].name);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(l, 91);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(l);
        lv_obj_add_event_cb(c, chip_cb, LV_EVENT_CLICKED, (void *)(intptr_t)ch);
        s_g.chip[s_g.nchips] = c;
        s_g.chip_ch[s_g.nchips] = ch;
        s_g.chip_name[s_g.nchips] = CNAMES[i].name;
        s_g.nchips++;
    }

    /* Right: main panel */
    lv_obj_t *mp = ui_obj(parent);
    lv_obj_set_size(mp, MAIN_W, LV_PCT(100));
    lv_obj_add_style(mp, ui_st()->panel, 0);

    for (int i = 0; i < NSPAN; i++) {
        lv_obj_t *b = ui_obj(mp);
        lv_obj_set_size(b, 60, 44);
        lv_obj_set_pos(b, 10 + i * 66, 8);
        lv_obj_add_style(b, ui_st()->panel2, 0);
        lv_obj_set_style_text_font(b, &nd_ui_15, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, SPAN_TXT[i]);
        lv_obj_center(l);
        lv_obj_set_style_border_width(b, 2, LV_STATE_CHECKED);
        lv_obj_add_event_cb(b, span_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_g.btn[i] = b;
    }

    /* Readout: "hh:mm UTC · TWS 16.1 kn (max 19.4) · TWD 214°" in three labels (colour per channel) */
    lv_obj_t *ro = ui_obj(mp);
    lv_obj_set_size(ro, MAIN_W - 350 - 8, 44);
    lv_obj_set_pos(ro, 350, 8);
    lv_obj_set_flex_flow(ro, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ro, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_g.ro_t = ui_label(ro, &nd_ui_15, UI_TONE_TX, "");
    s_g.ro_a = ui_label(ro, &nd_ui_15, UI_TONE_ACC, "");
    s_g.ro_b = ui_label(ro, &nd_ui_15, UI_TONE_WARN, "");

    s_g.ttl_l = plain_label(mp, &nd_ui_14, UI_TONE_ACC, 10, 56, 300, LV_TEXT_ALIGN_LEFT);
    s_g.ttl_r = plain_label(mp, &nd_ui_14, UI_TONE_WARN, MAIN_W - 10 - 300, 56, 300, LV_TEXT_ALIGN_RIGHT);

    /* Chart */
    lv_obj_t *c = lv_chart_create(mp);
    lv_obj_remove_style_all(c);
    lv_obj_add_style(c, ui_st()->base, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(c, CH_W, CH_H);
    lv_obj_set_pos(c, CH_X, CH_Y);
    lv_chart_set_type(c, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(c, 2);
    lv_chart_set_div_line_count(c, NTICK, NTICK);
    lv_obj_set_style_line_width(c, 1, LV_PART_MAIN);
    lv_obj_set_style_line_width(c, 2, LV_PART_ITEMS);
    lv_obj_set_style_width(c, 0, LV_PART_INDICATOR);
    lv_obj_set_style_height(c, 0, LV_PART_INDICATOR);
    lv_chart_set_axis_range(c, LV_CHART_AXIS_PRIMARY_Y, 0, 1000);
    lv_chart_set_axis_range(c, LV_CHART_AXIS_SECONDARY_Y, 0, 1000);
    /* Draw order: bands first, avg lines on top. */
    for (int k = 0; k < NSEL; k++) {
        lv_chart_axis_t ax = k == 0 ? LV_CHART_AXIS_PRIMARY_Y : LV_CHART_AXIS_SECONDARY_Y;
        s_g.smax[k] = lv_chart_add_series(c, lv_color_black(), ax);
        s_g.smin[k] = lv_chart_add_series(c, lv_color_black(), ax);
    }
    for (int k = 0; k < NSEL; k++) {
        lv_chart_axis_t ax = k == 0 ? LV_CHART_AXIS_PRIMARY_Y : LV_CHART_AXIS_SECONDARY_Y;
        s_g.savg[k] = lv_chart_add_series(c, lv_color_black(), ax);
    }
    lv_obj_add_event_cb(c, chart_cb, LV_EVENT_ALL, NULL);
    s_g.chart = c;

    /* Axis and time labels */
    for (int i = 0; i < NTICK; i++) {
        int y = CH_Y + CH_H - (int)((int64_t)CH_H * i / (NTICK - 1)) - 9;
        s_g.axl[i] = plain_label(mp, &nd_ui_14, UI_TONE_ACC, 2, y, CH_X - 8, LV_TEXT_ALIGN_RIGHT);
        s_g.axr[i] = plain_label(mp, &nd_ui_14, UI_TONE_WARN, CH_X + CH_W + 6, y, MAIN_W - CH_X - CH_W - 8, LV_TEXT_ALIGN_LEFT);
        int x = CH_X + (int)((int64_t)CH_W * i / (NTICK - 1));
        s_g.tl[i] = plain_label(mp, &nd_ui_12, UI_TONE_DIM, x - 40, CH_Y + CH_H + 5, 80, LV_TEXT_ALIGN_CENTER);
    }

    s_g.msg = plain_label(mp, &nd_ui_18, UI_TONE_DIM, CH_X, CH_Y + CH_H / 2 - 12, CH_W, LV_TEXT_ALIGN_CENTER);

    s_g.cursor = ui_obj(mp);
    lv_obj_set_size(s_g.cursor, 2, CH_H);
    lv_obj_set_pos(s_g.cursor, CH_X, CH_Y);
    lv_obj_remove_flag(s_g.cursor, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(s_g.cursor, LV_OPA_COVER, 0);
    set_hidden(s_g.cursor, true);

    s_g.caption = ui_label(mp, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_align(s_g.caption, LV_ALIGN_BOTTOM_LEFT, 10, -6);

    span_select(s_g.span);
    style_chart();
    s_g.created = true;
}

static void graphs_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    (void)snap;
    if (!s_g.created) {
        return;
    }
    if (s_g.dirty || now >= s_g.next) {
        refresh(now);
    }
}

static void graphs_on_show(void)
{
    s_g.dirty = true;
    s_g.next = 0;
    s_g.cur_active = false;
}

static void graphs_on_theme(void)
{
    if (s_g.created) {
        style_chart();
    }
}

const ui_page_t ui_page_graphs = {
    .name = "Graphs",
    .create = graphs_create,
    .update = graphs_update,
    .on_show = graphs_on_show,
    .on_theme = graphs_on_theme,
    .update_ms = 1000,
};
