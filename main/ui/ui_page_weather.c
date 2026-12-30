/**
 * @file ui_page_weather.c
 * @brief Weather page (wave 6, task W6b; SPEC 17 F-WX-1/1a/5/8; mockup v0.7 pWeather()).
 *
 * Left column: source line + 24 h / 48 h switch, FMI warning line, wind chart (forecast, gust band, measured TWS
 * from the history rings, "now", direction arrows every 3 h, "beyond forecast" area), tiles Now / +3 / +6 / +12 h.
 * Right column: pressure + rain mini chart with the 3 h trend, waves line, station list (tap = full list), source
 * line, "Update now".
 *
 * Data: app_weather_get() copies about 7.5 KB under a leaf lock. It is called at most every 3 s (and right after a
 * button press), into a static PSRAM buffer; nothing is held while drawing. Both charts are plain objects with one
 * DRAW_MAIN callback each (no lv_chart, no canvas, no buffers): they are invalidated only when new data arrives, the
 * 24 / 48 h view or the theme changes, or the "now" marker has moved (every 2.5 min). Everything else is a fixed set
 * of labels that only change text when the text changes.
 *
 * Forecast | On board (wave 7, SPEC 18): the switch at the top left swaps this page's content for the RuuviTag
 * view (ui_page_onboard.c); the choice is kept until the display restarts.
 *
 * Times on the page are local time (the time-zone setting, like the status bar), except "MEPS run 06 UTC".
 * The page needs UTC (GNSS) to place "now"; without it, or without a forecast, a state panel is shown instead.
 */
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "app_weather.h"
#include "log_channels.h"
#include "log_rings.h"
#include "nm_units.h"
#include "ui_ruuvi.h"

static const char *TAG = "ui_weather";

#define MID_DOT "\xC2\xB7"
#define DEG     "\xC2\xB0"
#define ELLIPS  "\xE2\x80\xA6"

/* ---- Geometry (px, inside the 1000 x 464 page area) ------------------------------------------ */
#define LEFT_W      672
#define RIGHT_X     684
#define RIGHT_W     316
#define CH_Y        104          /* wind chart panel */
#define CH_H        252
#define PLOT_W      652          /* wind chart draw object */
#define PLOT_H      210
#define PL          40           /* plot margins inside the draw object */
#define PR          10
#define PT          6
#define PB          22
#define PRS_W       300          /* pressure chart draw object */
#define PRS_H       92
#define PHIST_H     8            /* hours of measured history left of "now" */
#define MEAS_N      49
#define GET_MS      3000
#define FB_MS       3500

typedef enum { VIEW_MAIN = 0, VIEW_EMPTY } view_t;

typedef struct {
    uint8_t  state;
    uint8_t  n_warn, n_obs;
    uint32_t fc, wv, ob, wn, attempt, fetches, fails;
} wxkey_t;

typedef struct {
    /* widgets */
    lv_obj_t *page;
    lv_obj_t *main, *empty;
    lv_obj_t *src, *seg[2], *seg_l[2];
    lv_obj_t *p_leg, *p_leg_sw;
    lv_obj_t *wpanel, *wbadge, *whead, *wnear;
    lv_obj_t *cpanel, *c_ttl, *c_sw[4], *c_leg[3], *c_diff, *plot;
    lv_obj_t *tile[4], *t_val[4], *t_unit[4], *t_gust[4], *t_l2[4], *t_lbl[4];
    float    t_dir[4];            /* wind direction of each tile, NAN = none */
    uint32_t min_key;             /* UTC minute of the last tile-label refresh */
    lv_obj_t *ppanel, *prs, *p_trend;
    lv_obj_t *vpanel, *v_val, *v_unit, *v_max;
    lv_obj_t *spanel, *s_hdr, *s_hdr_r, *s_more, *s_none;
    lv_obj_t *s_name[4], *s_dist[4], *s_arrow[4], *s_ws[4], *s_wg[4];
    lv_obj_t *attr, *btn, *btn_l;
    lv_obj_t *e_title, *e_detail, *e_status, *e_btn, *e_btn_l;
    lv_obj_t *ov;                 /* full station list, NULL when closed */

    /* state */
    view_t   view;
    int      span_h;              /* 24 or 48 */
    bool     warn_active;
    bool     have_snap, ep;
    nd_time_ms_t next_get, fb_until, meas_next;
    const char *fb_text;
    wxkey_t  key;
    nd_time_ms_t now_ms;
    uint32_t now_s, t0;           /* UTC seconds now; chart origin */
    uint32_t draw_bucket;
    bool     dirty;               /* recompute + redraw charts */
    bool     meas_dirty;

    /* derived for drawing */
    float    ymax, ystep;         /* wind chart, display units */
    uint32_t fc_last_t;           /* last hour with a forecast wind, 0 = none */
    float    pmin, pmax, rain_max;
    int      nmeas;
    int      nstn_shown;
} wx_ui_t;

static wx_ui_t s_w;
static bool s_onboard;                /* Forecast | On board; kept while the display is on */
static ui_seg_t s_view;
static EXT_RAM_BSS_ATTR ruu_hist_point_t s_baro_hist[288];        /* 4.6 KB, PSRAM: barometer, last 24 h */
static int s_nbaro;
static EXT_RAM_BSS_ATTR aw_snapshot_t s_aw;               /* 7.5 KB, PSRAM */
static EXT_RAM_BSS_ATTR log_point_t   s_meas[MEAS_N];     /* 1.5 KB, PSRAM */
static lv_style_t s_prs_style;
static bool s_prs_style_init;

/* ---- Small helpers ------------------------------------------------------------------------- */
static void set_txt(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static void set_hidden(lv_obj_t *o, bool hide)
{
    if (!o || hide == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    if (hide) {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

static lv_obj_t *mk_lbl(lv_obj_t *p, const lv_font_t *f, ui_tone_t tone, int x, int y, int w)
{
    lv_obj_t *l = ui_label(p, f, tone, "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(l, w, f->line_height);
    lv_obj_set_pos(l, x, y);
    return l;
}

static lv_obj_t *mk_panel(lv_obj_t *p, int x, int y, int w, int h)
{
    lv_obj_t *o = ui_obj(p);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_add_style(o, ui_st()->panel, 0);
    return o;
}

static lv_obj_t *mk_btn(lv_obj_t *p, int x, int y, int w, int h, const lv_font_t *f, const char *txt,
                        lv_event_cb_t cb, intptr_t id, lv_obj_t **lbl)
{
    lv_obj_t *b = ui_obj(p);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_add_style(b, ui_st()->panel2, 0);
    lv_obj_add_style(b, &s_prs_style, LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = ui_label(b, f, UI_TONE_TX, txt);
    lv_obj_center(l);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)id);
    }
    if (lbl) {
        *lbl = l;
    }
    return b;
}

static void age_text(char *b, size_t n, uint32_t age_s)
{
    if (age_s < 90) {
        snprintf(b, n, "just now");
    } else if (age_s < 5400) {
        snprintf(b, n, "%u min ago", (unsigned)((age_s + 30) / 60));
    } else if (age_s < 172800) {
        snprintf(b, n, "%u h ago", (unsigned)((age_s + 1800) / 3600));
    } else {
        snprintf(b, n, "%u d ago", (unsigned)(age_s / 86400));
    }
}

static void hm_text(char *b, size_t n, uint32_t utc_s)
{
    time_t t = (time_t)utc_s;
    struct tm l;
    localtime_r(&t, &l);
    snprintf(b, n, "%02d:%02d", l.tm_hour, l.tm_min);
}

static int local_hour(uint32_t utc_s)
{
    time_t t = (time_t)utc_s;
    struct tm l;
    localtime_r(&t, &l);
    return l.tm_hour;
}

/* ---- Series access ------------------------------------------------------------------------- */
/** Value of column `col` at the exact hour t (UTC s), NAN when the series has no such row / value. */
static float ser_at(const wx_series_t *s, unsigned col, uint32_t t)
{
    if (s->n == 0 || t < s->rows[0].t) {
        return NAN;
    }
    unsigned i = (t - s->rows[0].t) / 3600u;
    if (i < s->n && s->rows[i].t == t) {
        return wx_series_value(s, i, col);
    }
    for (i = 0; i < s->n; i++) {
        if (s->rows[i].t == t) {
            return wx_series_value(s, i, col);
        }
    }
    return NAN;
}

/** Linear interpolation between the two hourly rows around t. */
static float ser_interp(const wx_series_t *s, unsigned col, uint32_t t)
{
    uint32_t h0 = t - t % 3600u;
    float a = ser_at(s, col, h0);
    if (h0 == t) {
        return a;
    }
    float b = ser_at(s, col, h0 + 3600u);
    if (isnan(a) || isnan(b)) {
        return NAN;
    }
    return a + (b - a) * (float)(t - h0) / 3600.0f;
}

static float fc(unsigned col, uint32_t t) { return s_aw.have_forecast ? ser_at(&s_aw.forecast, col, t) : NAN; }
static float wv(unsigned col, uint32_t t) { return s_aw.have_waves ? ser_at(&s_aw.waves, col, t) : NAN; }

static float wind_disp(float ms) { return isnan(ms) ? NAN : (float)ui_wind_disp((double)ms); }

/** Wind chart top (mockup v0.8): the highest value in view rounded up to the next 5, at least 10;
 *  grid every 5 up to 20, every 10 above. */
static float wind_top(float vmax, float *step)
{
    float top = ceilf(vmax / 5.0f) * 5.0f;
    if (top < 10.0f) top = 10.0f;
    *step = top <= 20.0f ? 5.0f : 10.0f;
    return top;
}

static void d_line(lv_layer_t *l, lv_color_t c, int w, float x1, float y1, float x2, float y2, int dash, int gap)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = c;
    d.width = w;
    d.p1.x = x1;
    d.p1.y = y1;
    d.p2.x = x2;
    d.p2.y = y2;
    d.round_start = w > 2;
    d.round_end = w > 2;
    d.dash_width = dash;
    d.dash_gap = gap;
    lv_draw_line(l, &d);
}

static void d_tri(lv_layer_t *l, lv_color_t c, lv_opa_t opa, float x0, float y0, float x1, float y1, float x2, float y2)
{
    lv_draw_triangle_dsc_t td;
    lv_draw_triangle_dsc_init(&td);
    td.color = c;
    td.opa = opa;
    td.p[0].x = x0; td.p[0].y = y0;
    td.p[1].x = x1; td.p[1].y = y1;
    td.p[2].x = x2; td.p[2].y = y2;
    lv_draw_triangle(l, &td);
}

static void d_rect(lv_layer_t *l, lv_color_t c, lv_opa_t opa, int x1, int y1, int x2, int y2)
{
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_color = c;
    rd.bg_opa = opa;
    rd.border_width = 0;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(l, &rd, &a);
}

static void d_text(lv_layer_t *l, const lv_font_t *f, lv_color_t c, lv_text_align_t al, int x, int y, int w, const char *s)
{
    lv_draw_label_dsc_t ld;
    lv_draw_label_dsc_init(&ld);
    ld.font = f;
    ld.color = c;
    ld.align = al;
    ld.text = s;
    ld.text_local = 1;
    lv_area_t a = { x, y, x + w - 1, y + f->line_height };
    lv_draw_label(l, &ld, &a);
}

/** Arrow showing where the wind blows to (dir = direction it comes FROM, degrees). */
static void d_wind_arrow(lv_layer_t *l, lv_color_t c, float cx, float cy, float dir, float tip, float back, float half)
{
    float a = (dir + 180.0f) * (float)M_PI / 180.0f;
    float dx = sinf(a), dy = -cosf(a);
    float px = -dy, py = dx;
    d_tri(l, c, LV_OPA_COVER, cx + dx * tip, cy + dy * tip,
          cx - dx * back + px * half, cy - dy * back + py * half,
          cx - dx * back - px * half, cy - dy * back - py * half);
}

/* ---- Wind chart ------------------------------------------------------------------------------ */
static float plot_x(uint32_t t)
{
    float iw = (float)(PLOT_W - PL - PR);
    return (float)PL + ((float)t - (float)s_w.t0) / ((float)s_w.span_h * 3600.0f) * iw;
}

static float plot_y(float v)
{
    float ih = (float)(PLOT_H - PT - PB);
    float f = v / s_w.ymax;
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    return (float)PT + ih - f * ih;
}

static void plot_draw(lv_event_t *e)
{
    if (!s_w.have_snap || s_w.t0 == 0) {
        return;
    }
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const ui_theme_t *th = ui_theme();
    const int ox = a.x1, oy = a.y1;
    const int iw = PLOT_W - PL - PR, ih = PLOT_H - PT - PB;
    const uint32_t t_end = s_w.t0 + (uint32_t)s_w.span_h * 3600u;
    char b[24];

    /* beyond the forecast horizon: shaded area, then grid on top */
    uint32_t fe = s_w.fc_last_t;
    if (fe < t_end) {
        float xs = fe > s_w.t0 ? plot_x(fe) : (float)PL;
        if (xs < (float)(PL + iw) - 1.0f) {
            d_rect(layer, th->panel2, LV_OPA_COVER, ox + (int)xs, oy + PT, ox + PL + iw, oy + PT + ih);
            if ((float)(PL + iw) - xs > 110.0f) {
                d_text(layer, &nd_ui_12, th->dim, LV_TEXT_ALIGN_CENTER, ox + (int)xs, oy + PT + 4,
                       PL + iw - (int)xs, "beyond forecast");
            }
        }
    }
    for (float v = 0.0f; v <= s_w.ymax + 0.01f; v += s_w.ystep) {
        float y = plot_y(v);
        d_line(layer, th->grid, 1, (float)(ox + PL), (float)oy + y, (float)(ox + PL + iw), (float)oy + y, 0, 0);
        snprintf(b, sizeof b, "%.0f", (double)v);
        d_text(layer, &nd_ui_12, th->dim, LV_TEXT_ALIGN_RIGHT, ox, (int)(oy + y) - 8, PL - 6, b);
    }
    /* time axis (mockup v0.8): whole local clock hours every 2 h (24 h view) / 4 h (48 h view), a faint grid line at
     * each; local midnight shows the weekday in the normal text colour. */
    static const char *const WDAY[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    const int xstep = s_w.span_h <= 24 ? 2 : 4;
    for (uint32_t t = (s_w.t0 + 3599u) / 3600u * 3600u; t <= t_end; t += 3600u) {
        time_t tt = (time_t)t;
        struct tm l;
        localtime_r(&tt, &l);
        if (l.tm_min != 0 || l.tm_hour % xstep != 0) {
            continue;
        }
        const bool mid = l.tm_hour == 0;
        float x = plot_x(t);
        if (x < (float)(PL + 8)) {
            continue;                           /* would sit on the y-axis labels */
        }
        d_line(layer, mid ? lv_color_mix(th->dim, th->grid, 110) : th->grid, 1, (float)ox + x, (float)(oy + PT), (float)ox + x, (float)(oy + PT + ih), 0, 0);
        if (mid) {
            snprintf(b, sizeof b, "%s", WDAY[l.tm_wday % 7]);
        } else {
            snprintf(b, sizeof b, "%02d", l.tm_hour);
        }
        int bx = (int)x - 17;
        if (bx > PLOT_W - 34) bx = PLOT_W - 34;   /* keep inside the draw object at the right edge */
        d_text(layer, &nd_ui_12, mid ? th->tx : th->dim, LV_TEXT_ALIGN_CENTER, ox + bx, oy + PLOT_H - 17, 34, b);
    }

    /* gust band, gust line (dashed), forecast line */
    float px = NAN, py_f = NAN, py_g = NAN;
    for (uint32_t t = s_w.t0; t <= t_end; t += 3600u) {
        float f = wind_disp(fc(WX_FC_WIND, t));
        float g = wind_disp(fc(WX_FC_GUST, t));
        float x = plot_x(t);
        if (isnan(f)) {
            px = NAN;
            continue;
        }
        float yf = plot_y(f);
        float yg = isnan(g) ? yf : plot_y(g < f ? f : g);
        if (!isnan(px)) {
            d_tri(layer, th->warn, LV_OPA_20, ox + px, oy + py_f, ox + px, oy + py_g, ox + x, oy + yg);
            d_tri(layer, th->warn, LV_OPA_20, ox + px, oy + py_f, ox + x, oy + yg, ox + x, oy + yf);
            d_line(layer, th->warn, 2, ox + px, oy + py_g, ox + x, oy + yg, 5, 4);
            d_line(layer, th->acc, 3, ox + px, oy + py_f, ox + x, oy + yf, 0, 0);
        }
        px = x;
        py_f = yf;
        py_g = yg;
    }

    /* measured TWS (the past, from the history rings) */
    px = NAN;
    float pyy = NAN;
    for (int i = 0; i < s_w.nmeas; i++) {
        float v = isnan(s_meas[i].avg) ? NAN : (float)ui_wind_disp(nm_kn_to_ms(s_meas[i].avg));
        uint32_t t = (uint32_t)(s_meas[i].t_ms / 1000);
        if (isnan(v) || t < s_w.t0) {
            px = NAN;
            continue;
        }
        float x = plot_x(t), y = plot_y(v);
        if (!isnan(px)) {
            d_line(layer, th->tx, 3, ox + px, oy + pyy, ox + x, oy + y, 0, 0);
        }
        px = x;
        pyy = y;
    }

    /* "now" */
    float xn = plot_x(s_w.now_s);
    if (xn >= (float)PL && xn <= (float)(PL + iw)) {
        d_line(layer, th->tx, 1, ox + xn, (float)(oy + PT), ox + xn, (float)(oy + PT + ih), 3, 3);
        d_text(layer, &nd_ui_12, th->tx, LV_TEXT_ALIGN_LEFT, ox + (int)xn + 5, oy + PT + 1, 40, "now");
    }

    /* direction arrows every 3 h */
    for (uint32_t t = s_w.t0 + 3600u; t < t_end; t += 3u * 3600u) {
        float d = fc(WX_FC_WDIR, t);
        if (!isnan(d)) {
            d_wind_arrow(layer, th->dim, (float)ox + plot_x(t), (float)(oy + PT + ih - 13), d, 8.0f, 6.0f, 5.0f);
        }
    }
}

/* ---- Pressure + rain chart ----------------------------------------------------------------------- */
static void prs_draw(lv_event_t *e)
{
    if (!s_w.have_snap || s_w.t0 == 0 || !s_aw.have_forecast) {
        return;
    }
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const ui_theme_t *th = ui_theme();
    const int L = 40, R = 8, T = 8, B = 20;
    const int iw = PRS_W - L - R, ih = PRS_H - T - B;
    const uint32_t t_end = s_w.t0 + (uint32_t)s_w.span_h * 3600u;
    const float span = (float)s_w.span_h * 3600.0f;
    char b[16];
    float range = s_w.pmax - s_w.pmin;

    for (int i = 0; i < 3; i++) {
        float v = s_w.pmin + range * (float)i / 2.0f;
        float y = (float)(a.y1 + T + ih) - (float)ih * (float)i / 2.0f;
        d_line(layer, th->grid, 1, (float)(a.x1 + L), y, (float)(a.x1 + L + iw), y, 0, 0);
        snprintf(b, sizeof b, "%.0f", (double)v);
        d_text(layer, &nd_ui_12, th->dim, LV_TEXT_ALIGN_RIGHT, a.x1, (int)y - 8, L - 5, b);
    }
    for (uint32_t t = s_w.t0; t < t_end; t += 6u * 3600u) {
        if ((t - s_w.t0) % (12u * 3600u) == 0 || s_w.span_h <= 24) {
            snprintf(b, sizeof b, "%02d", local_hour(t));
            d_text(layer, &nd_ui_12, th->dim, LV_TEXT_ALIGN_CENTER,
                   a.x1 + L + (int)((float)(t - s_w.t0) / span * (float)iw) - 16, a.y1 + PRS_H - 16, 32, b);
        }
    }
    /* rain bars, then the pressure line */
    for (uint32_t t = s_w.t0; t <= t_end; t += 3600u) {
        float r = fc(WX_FC_RAIN, t);
        if (!isnan(r) && r > 0.05f) {
            float h = r / s_w.rain_max * (float)ih;
            int x = a.x1 + L + (int)((float)(t - s_w.t0) / span * (float)iw);
            d_rect(layer, th->acc, LV_OPA_50, x - 2, a.y1 + T + ih - (int)h, x + 1, a.y1 + T + ih);
        }
    }
    float px = NAN, py = NAN;
    for (uint32_t t = s_w.t0; t <= t_end; t += 3600u) {
        float p = fc(WX_FC_PRES, t);
        if (isnan(p)) {
            px = NAN;
            continue;
        }
        float x = (float)(a.x1 + L) + (float)(t - s_w.t0) / span * (float)iw;
        float f = (p - s_w.pmin) / range;
        f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
        float y = (float)(a.y1 + T + ih) - f * (float)ih;
        if (!isnan(px)) {
            d_line(layer, th->acc, 2, px, py, x, y, 0, 0);
        }
        px = x;
        py = y;
    }
    /* measured by the barometer tag, placed by age (also right with a provisional history clock) */
    px = NAN;
    const int64_t hend = s_nbaro ? s_baro_hist[s_nbaro - 1].t_ms : 0;
    for (int i = 0; i < s_nbaro; i++) {
        const double t = (double)s_w.now_s - (double)(hend - s_baro_hist[i].t_ms) / 1000.0;
        if (isnan(s_baro_hist[i].v) || t < (double)s_w.t0) {
            px = NAN;
            continue;
        }
        float x = (float)(a.x1 + L) + (float)(t - (double)s_w.t0) / span * (float)iw;
        float f = ((float)(s_baro_hist[i].v / 100.0) - s_w.pmin) / range;
        f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
        float y = (float)(a.y1 + T + ih) - f * (float)ih;
        if (!isnan(px)) {
            d_line(layer, th->tx, 3, px, py, x, y, 0, 0);
        }
        px = x;
        py = y;
    }
    float xn = (float)(a.x1 + L) + ((float)s_w.now_s - (float)s_w.t0) / span * (float)iw;
    if (xn >= (float)(a.x1 + L) && xn <= (float)(a.x1 + L + iw)) {
        d_line(layer, th->dim, 1, xn, (float)(a.y1 + T), xn, (float)(a.y1 + T + ih), 3, 3);
    }
}

/* ---- Station arrow (small plain object, direction in user data: deg + 1, 0 = none) -------------- */
static void arrow_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    intptr_t d = (intptr_t)lv_obj_get_user_data(o);
    if (d <= 0) {
        return;
    }
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    d_wind_arrow(lv_event_get_layer(e), ui_theme()->tx, (float)(a.x1 + a.x2) / 2.0f, (float)(a.y1 + a.y2) / 2.0f,
                 (float)(d - 1), 7.0f, 5.0f, 4.5f);
}

/* ---- Derived values ------------------------------------------------------------------------------ */
static void prepare(void)
{
    const uint32_t t_end = s_w.t0 + (uint32_t)s_w.span_h * 3600u;
    float vmax = 0.0f;
    s_w.fc_last_t = 0;
    float pl = INFINITY, ph = -INFINITY, rmax = 3.0f;
    for (uint32_t t = s_w.t0; t <= t_end; t += 3600u) {
        float f = wind_disp(fc(WX_FC_WIND, t));
        float g = wind_disp(fc(WX_FC_GUST, t));
        if (!isnan(f)) {
            s_w.fc_last_t = t;
            if (isnan(g) && f > vmax) vmax = f;     /* no gust value: the mean wind sets the scale */
        }
        if (!isnan(g) && g > vmax) vmax = g;
        float p = fc(WX_FC_PRES, t);
        if (!isnan(p)) {
            if (p < pl) pl = p;
            if (p > ph) ph = p;
        }
        float r = fc(WX_FC_RAIN, t);
        if (!isnan(r) && r > rmax) rmax = r;
    }
    const int64_t hend = s_nbaro ? s_baro_hist[s_nbaro - 1].t_ms : 0;
    for (int i = 0; i < s_nbaro; i++) {          /* the pressure scale holds the measured line too */
        if (!isnan(s_baro_hist[i].v) &&
            (double)s_w.now_s - (double)(hend - s_baro_hist[i].t_ms) / 1000.0 >= (double)s_w.t0) {
            const float p = (float)(s_baro_hist[i].v / 100.0);
            if (p < pl) pl = p;
            if (p > ph) ph = p;
        }
    }
    for (int i = 0; i < s_w.nmeas; i++) {
        if (!isnan(s_meas[i].avg) && (uint32_t)(s_meas[i].t_ms / 1000) >= s_w.t0) {
            float v = (float)ui_wind_disp(nm_kn_to_ms(s_meas[i].avg));
            if (v > vmax) vmax = v;
        }
    }
    s_w.ymax = wind_top(vmax, &s_w.ystep);
    s_w.rain_max = rmax;
    if (!isfinite(pl)) {
        pl = 1010.0f;
        ph = 1020.0f;
    }
    float lo = floorf(pl / 4.0f) * 4.0f, hi = ceilf(ph / 4.0f) * 4.0f;
    if (hi - lo < 8.0f) {
        hi = lo + 8.0f;
    } else if (fmodf(hi - lo, 8.0f) != 0.0f) {
        hi += 4.0f;
    }
    s_w.pmin = lo;
    s_w.pmax = hi;
}

/* The barometer tag's last 24 h (read with the measured wind: every 5 min and when the view opens). */
static void baro_refresh(void)
{
    s_nbaro = 0;
    ruu_info_t in;
    for (int i = 0; i < RUU_SLOTS; i++) {
        if (app_ruuvi_get(i, &in) && in.cfg.used && in.cfg.baro) {
            s_nbaro = (int)app_ruuvi_series(i, RUU_Q_PRESSURE, RUU_SPAN_24H_MS, s_baro_hist, 288);
            break;
        }
    }
    set_hidden(s_w.p_leg, s_nbaro == 0);
    set_hidden(s_w.p_leg_sw, s_nbaro == 0);
}

static void meas_refresh(nd_time_ms_t now)
{
    baro_refresh();
    s_w.meas_dirty = false;
    s_w.meas_next = now + 300000;
    s_w.nmeas = 0;
    log_rings_t *r = g_app.rings;
    int ch = log_channel_find("tws");
    if (!r || ch < 0) {
        return;
    }
    if (!app_rings_trylock()) {            /* boot refill holds it: retry soon */
        s_w.meas_dirty = true;
        s_w.meas_next = now + 2000;
        return;
    }
    int64_t off = r->time_offset_ms;
    if (off != 0) {
        size_t n = 0;
        log_tier_t tier = LOG_TIER_1;
        int64_t to = (int64_t)now + off;
        if (log_query(r, ch, to - (int64_t)PHIST_H * 3600000, to, MEAS_N, s_meas, &n, &tier) == ND_OK) {
            s_w.nmeas = (int)(n > MEAS_N ? MEAS_N : n);
        }
    }
    app_rings_unlock();
}

/* ---- Text ---------------------------------------------------------------------------------------------- */
static void src_line(char *b, size_t n)
{
    char a[32] = "", f[16], age[24];
    if (s_aw.forecast.analysis_utc) {
        time_t t = (time_t)s_aw.forecast.analysis_utc;
        struct tm g;
        gmtime_r(&t, &g);
        snprintf(a, sizeof a, "MEPS %02d UTC " MID_DOT " ", g.tm_hour);
    }
    uint32_t fu = s_aw.forecast_fetch_utc;
    hm_text(f, sizeof f, fu);
    age_text(age, sizeof age, s_w.now_s > fu ? s_w.now_s - fu : 0);
    snprintf(b, n, "%sfetched %s (%s)%s", a, f, age, s_w.ep ? " " MID_DOT " EP" : "");
}

static const char *state_title(const aw_snapshot_t *s)
{
    switch (s->state) {
    case AW_OFF:      return "Weather is off";
    case AW_NO_WIFI:  return "No router network set";
    case AW_NO_SD:    return "SD card needed";
    case AW_WAIT_TIME: return "Waiting for GNSS time";
    case AW_WAIT_POS: return "Waiting for position";
    case AW_IDLE:     return "Waiting for the first fetch";
    case AW_FETCHING: return "Fetching weather" ELLIPS;
    case AW_FAILED:   return "Fetch failed";
    case AW_LOW_RAM:  return "Not enough free memory";
    default:          return s->have_forecast ? "Waiting for GNSS time" : "No forecast yet";
    }
}

static const char *state_detail(const aw_snapshot_t *s, char *b, size_t n)
{
    switch (s->state) {
    case AW_OFF:
        return "Turn on \"Weather from FMI\" in Settings " MID_DOT " Wi-Fi & weather.";
    case AW_NO_WIFI:
        return "Enter the boat's router network name and password in Settings " MID_DOT " Wi-Fi & weather.";
    case AW_NO_SD:
        return "Every download is saved to the SD card and read from there. Insert a card to use the Weather tab.";
    case AW_WAIT_TIME:
        return "The clock comes from GNSS (no internet time). The first fetch starts about 30 s after time and "
               "position are valid.";
    case AW_WAIT_POS:
        return "The forecast is for the boat's position. The first fetch starts as soon as it is known.";
    case AW_IDLE:
        return "The first fetch starts about 30 s after start-up, or press Update now.";
    case AW_FETCHING:
        return "Joining the router and downloading. This takes about 10 seconds.";
    case AW_FAILED:
        snprintf(b, n, "%s. It tries again automatically; Update now tries at once.",
                 s->last_error[0] ? s->last_error : "Unknown error");
        return b;
    case AW_LOW_RAM:
        return "The fetch was skipped to keep the display's memory free for navigation. It tries again later.";
    default:
        return s->note[0] ? s->note : "FMI returned no forecast for this position.";
    }
}

static bool can_update(const aw_snapshot_t *s)
{
    return s->state == AW_IDLE || s->state == AW_OK || s->state == AW_FAILED || s->state == AW_LOW_RAM;
}

static void btn_text(nd_time_ms_t now, char *b, size_t n)
{
    if (s_w.fb_text && now < s_w.fb_until) {
        snprintf(b, n, "%s", s_w.fb_text);
    } else if (s_aw.state == AW_FETCHING) {
        snprintf(b, n, "Fetching" ELLIPS);
    } else {
        snprintf(b, n, "Update now");
    }
}

/* ---- Styling that follows the theme ------------------------------------------------------------------- */
static void seg_apply(void)
{
    const ui_theme_t *th = ui_theme();
    for (int i = 0; i < 2; i++) {
        bool on = (i == 0) == (s_w.span_h == 24);
        lv_obj_set_style_border_color(s_w.seg[i], on ? th->acc : th->line, 0);
        lv_obj_set_style_border_width(s_w.seg[i], on ? 2 : 1, 0);
        ui_set_tone(s_w.seg_l[i], on ? UI_TONE_ACC : UI_TONE_DIM);
    }
}

static void legend_apply(void)
{
    const ui_theme_t *th = ui_theme();
    lv_obj_set_style_bg_color(s_w.c_sw[0], th->acc, 0);
    lv_obj_set_style_bg_color(s_w.c_sw[1], th->warn, 0);
    lv_obj_set_style_bg_color(s_w.c_sw[2], th->warn, 0);
    lv_obj_set_style_bg_color(s_w.c_sw[3], th->tx, 0);
    lv_obj_set_style_bg_color(s_w.p_leg_sw, th->tx, 0);
    lv_obj_set_style_bg_color(s_w.wbadge, th->warn_bg, 0);
    lv_obj_set_style_text_color(s_w.wbadge, th->warn, 0);
    lv_obj_set_style_border_color(s_w.wpanel, s_w.warn_active ? th->warn : th->line, 0);
    lv_style_set_bg_color(&s_prs_style, th->line);
    lv_obj_invalidate(s_w.plot);
    lv_obj_invalidate(s_w.prs);
}

/* ---- Content update ------------------------------------------------------------------------------------ */
static void update_tile_labels(void)
{
    static const int OFF_H[4] = { 0, 3, 6, 12 };
    uint32_t base = (s_w.now_s + 1800u) / 3600u * 3600u;
    for (int i = 0; i < 4; i++) {
        char hm[8], b[24];
        hm_text(hm, sizeof hm, i == 0 ? s_w.now_s : base + (uint32_t)OFF_H[i] * 3600u);
        if (i == 0) {
            snprintf(b, sizeof b, "Now %s", hm);
        } else {
            snprintf(b, sizeof b, "%s", hm);
        }
        set_txt(s_w.t_lbl[i], b);
    }
}

static void update_tiles(void)
{
    update_tile_labels();
    static const int OFF_H[4] = { 0, 3, 6, 12 };
    const bool metric = ui_units()->depth == SET_DEPTH_M;
    uint32_t base = (s_w.now_s + 1800u) / 3600u * 3600u;
    for (int i = 0; i < 4; i++) {
        uint32_t t = base + (uint32_t)OFF_H[i] * 3600u;
        float ws = wind_disp(fc(WX_FC_WIND, t)), g = wind_disp(fc(WX_FC_GUST, t));
        float d = fc(WX_FC_WDIR, t), h = wv(WX_WV_HEIGHT, t);
        char b[40];
        s_w.t_dir[i] = d;
        lv_obj_invalidate(s_w.tile[i]);
        if (isnan(ws)) {
            set_txt(s_w.t_val[i], UI_NODATA);
            set_txt(s_w.t_unit[i], "");
            set_txt(s_w.t_gust[i], "");
        } else {
            snprintf(b, sizeof b, "%.0f", (double)ws);
            set_txt(s_w.t_val[i], b);
            set_txt(s_w.t_unit[i], ui_unit_wind());
            if (isnan(g)) {
                set_txt(s_w.t_gust[i], "");
            } else {
                snprintf(b, sizeof b, "G%.0f", (double)g);
                set_txt(s_w.t_gust[i], b);
            }
        }
        char dd[12], hh[16];
        if (isnan(d)) {
            snprintf(dd, sizeof dd, "---");
        } else {
            snprintf(dd, sizeof dd, "%03d" DEG, (int)lroundf(d) % 360);
        }
        if (isnan(h)) {
            snprintf(hh, sizeof hh, UI_NODATA);
        } else {
            snprintf(hh, sizeof hh, "%.1f %s", (double)(metric ? h : h / 0.3048f), metric ? "m" : "ft");
        }
        snprintf(b, sizeof b, "%s " MID_DOT " %s", dd, hh);
        set_txt(s_w.t_l2[i], b);
    }
}

static void update_measured(void)
{
    /* mean of the last hour of measured TWS against the forecast at the same times */
    double sum = 0.0;
    int cnt = 0;
    for (int i = 0; i < s_w.nmeas; i++) {
        uint32_t t = (uint32_t)(s_meas[i].t_ms / 1000);
        if (isnan(s_meas[i].avg) || t + 3600u < s_w.now_s || t > s_w.now_s + 60u) {
            continue;
        }
        float f = ser_interp(&s_aw.forecast, WX_FC_WIND, t);
        if (isnan(f)) {
            continue;
        }
        sum += ui_wind_disp(nm_kn_to_ms(s_meas[i].avg)) - ui_wind_disp((double)f);
        cnt++;
    }
    char b[64];
    ui_tone_t tone = UI_TONE_DIM;
    if (cnt == 0) {
        b[0] = '\0';
    } else {
        double d = sum / cnt;
        double thr = ui_wind_disp(0.257);   /* 0.5 kn */
        if (fabs(d) < thr) {
            snprintf(b, sizeof b, "Measured in line with forecast");
        } else {
            snprintf(b, sizeof b, "Measured %.1f %s %s forecast", fabs(d), ui_unit_wind(), d > 0 ? "above" : "below");
            tone = UI_TONE_WARN;
        }
    }
    set_txt(s_w.c_diff, b);
    ui_set_tone(s_w.c_diff, tone);
}

static void update_pressure(void)
{
    uint32_t base = (s_w.now_s + 1800u) / 3600u * 3600u;
    const uint32_t t_end = s_w.t0 + (uint32_t)s_w.span_h * 3600u;
    float best = 0.0f;
    uint32_t best_t = 0;
    for (uint32_t t = base; t + 3u * 3600u <= t_end; t += 3600u) {
        float p0 = fc(WX_FC_PRES, t), p1 = fc(WX_FC_PRES, t + 3u * 3600u);
        if (!isnan(p0) && !isnan(p1) && fabsf(p1 - p0) > fabsf(best)) {
            best = p1 - p0;
            best_t = t;
        }
    }
    char b[64], hm[12];
    ui_tone_t tone = UI_TONE_DIM;
    if (best_t == 0) {
        b[0] = '\0';
    } else if (fabsf(best) < 1.0f) {
        snprintf(b, sizeof b, "Steady (under 1 hPa / 3 h)");
    } else {
        hm_text(hm, sizeof hm, best_t);
        snprintf(b, sizeof b, "%s %.1f hPa / 3 h from %s", best < 0 ? "Falling" : "Rising", (double)fabsf(best), hm);
        tone = (best <= -3.0f) ? UI_TONE_WARN : UI_TONE_TX;
    }
    set_txt(s_w.p_trend, b);
    ui_set_tone(s_w.p_trend, tone);
}

static void update_waves(void)
{
    uint32_t base = (s_w.now_s + 1800u) / 3600u * 3600u;
    const uint32_t t_end = s_w.t0 + (uint32_t)s_w.span_h * 3600u;
    const bool metric = ui_units()->depth == SET_DEPTH_M;
    const float k = metric ? 1.0f : 1.0f / 0.3048f;
    const char *u = metric ? "m" : "ft";
    float h = wv(WX_WV_HEIGHT, base), per = wv(WX_WV_PERIOD, base), d = wv(WX_WV_DIR, base);
    char b[48], c[48];
    if (isnan(h)) {
        set_txt(s_w.v_val, UI_NODATA);
        set_txt(s_w.v_unit, s_aw.have_waves ? "" : "no wave data here");
        set_txt(s_w.v_max, "");
        return;
    }
    snprintf(b, sizeof b, "%.1f", (double)(h * k));
    set_txt(s_w.v_val, b);
    c[0] = '\0';
    size_t o = (size_t)snprintf(c, sizeof c, " %s", u);
    if (!isnan(per)) {
        o += (size_t)snprintf(c + o, sizeof c - o, " " MID_DOT " %.0f s", (double)per);
    }
    if (!isnan(d)) {
        snprintf(c + o, sizeof c - o, " " MID_DOT " %03d" DEG, (int)lroundf(d) % 360);
    }
    set_txt(s_w.v_unit, c);
    float mx = -1.0f;
    uint32_t mt = 0;
    for (uint32_t t = base; t <= t_end; t += 3600u) {
        float v = wv(WX_WV_HEIGHT, t);
        if (!isnan(v) && v > mx) {
            mx = v;
            mt = t;
        }
    }
    if (mt) {
        char hm[12];
        hm_text(hm, sizeof hm, mt);
        snprintf(b, sizeof b, "max %.1f %s %s", (double)(mx * k), u, hm);
        set_txt(s_w.v_max, b);
    } else {
        set_txt(s_w.v_max, "");
    }
}

static void update_warning(void)
{
    char b[160];
    if (s_aw.n_warn > 0) {
        const wx_cap_t *w = &s_aw.warn[0];
        s_w.warn_active = true;
        set_hidden(s_w.wbadge, false);
        snprintf(b, sizeof b, "%s", w->headline[0] ? w->headline : "Sea warning");
        set_txt(s_w.whead, b);
        lv_obj_set_x(s_w.whead, 128);
        lv_obj_set_width(s_w.whead, w->nearest ? 372 : 530);
        ui_set_tone(s_w.whead, UI_TONE_TX);
        if (w->nearest) {
            char hm[12] = "";
            if (w->onset_utc) {
                hm_text(hm, sizeof hm, w->onset_utc);
            }
            snprintf(b, sizeof b, "nearest area%s%s", hm[0] ? " " MID_DOT " " : "", hm);
            set_txt(s_w.wnear, b);
        } else {
            set_txt(s_w.wnear, "");
        }
    } else {
        s_w.warn_active = false;
        set_hidden(s_w.wbadge, true);
        lv_obj_set_x(s_w.whead, 12);
        lv_obj_set_width(s_w.whead, 640);
        set_txt(s_w.whead, s_aw.warn_known ? "No FMI sea warning for this position" : "FMI warnings not fetched yet");
        ui_set_tone(s_w.whead, UI_TONE_DIM);
        set_txt(s_w.wnear, "");
    }
    lv_obj_set_style_border_color(s_w.wpanel, s_w.warn_active ? ui_theme()->warn : ui_theme()->line, 0);
}

static void update_stations(void)
{
    char b[64], hm[12], age[24];
    const bool km = ui_units()->dist == SET_DIST_KM;
    const wx_obs_t *o = &s_aw.obs;
    int n = s_aw.have_obs ? o->n : 0;
    snprintf(b, sizeof b, "Stations within %.0f %s", (double)(o->radius_nm > 0 ? o->radius_nm : (float)set_get_i(SET_WX_RADIUS_NM)) *
             (km ? 1.852 : 1.0), km ? "km" : "NM");
    set_txt(s_w.s_hdr, b);
    if (n > 0 && o->obs_utc) {
        hm_text(hm, sizeof hm, o->obs_utc);
        age_text(age, sizeof age, s_w.now_s > o->obs_utc ? s_w.now_s - o->obs_utc : 0);
        snprintf(b, sizeof b, "%s " MID_DOT " %s", hm, age);
        set_txt(s_w.s_hdr_r, b);
    } else {
        set_txt(s_w.s_hdr_r, "");
    }
    set_hidden(s_w.s_none, n > 0);
    set_txt(s_w.s_none, s_aw.have_obs ? "No stations in range" : "No observations yet");
    for (int i = 0; i < 4; i++) {
        bool on = i < n;
        set_hidden(s_w.s_name[i], !on);
        set_hidden(s_w.s_dist[i], !on);
        set_hidden(s_w.s_arrow[i], !on);
        set_hidden(s_w.s_ws[i], !on);
        set_hidden(s_w.s_wg[i], !on);
        if (!on) {
            continue;
        }
        const wx_obs_station_t *st = &o->st[i];
        set_txt(s_w.s_name[i], st->name);
        snprintf(b, sizeof b, "%.0f %s %03u" DEG, (double)st->dist_nm * (km ? 1.852 : 1.0), km ? "km" : "NM",
                 (unsigned)st->bearing);
        set_txt(s_w.s_dist[i], b);
        float ws = wx_obs_value(st, WX_OB_WS), wg = wx_obs_value(st, WX_OB_WG), wd = wx_obs_value(st, WX_OB_WD);
        intptr_t dv = isnan(wd) ? 0 : (intptr_t)lroundf(wd) % 360 + 1;
        if (lv_obj_get_user_data(s_w.s_arrow[i]) != (void *)dv) {
            lv_obj_set_user_data(s_w.s_arrow[i], (void *)dv);
            lv_obj_invalidate(s_w.s_arrow[i]);
        }
        if (isnan(ws)) {
            snprintf(b, sizeof b, "--");
        } else {
            snprintf(b, sizeof b, "%.0f", (double)wind_disp(ws));
        }
        set_txt(s_w.s_ws[i], b);
        if (isnan(wg)) {
            b[0] = '\0';
        } else {
            snprintf(b, sizeof b, "G%.0f", (double)wind_disp(wg));
        }
        set_txt(s_w.s_wg[i], b);
    }
    int total = s_aw.have_obs ? (o->n_total > o->n ? o->n_total : o->n) : 0;
    if (total > 4) {
        snprintf(b, sizeof b, "+%d more " MID_DOT " tap for all " MID_DOT " %s", total - 4, ui_unit_wind());
    } else if (n > 0) {
        snprintf(b, sizeof b, "tap for details " MID_DOT " %s", ui_unit_wind());
    } else {
        b[0] = '\0';
    }
    set_txt(s_w.s_more, b);
}

static void update_status_line(void)
{
    char b[200], l[180];
    bool offline = false;
    switch (s_aw.state) {
    case AW_OK:
    case AW_FETCHING:
    case AW_IDLE:           /* restored data, waiting for the next fetch: not a failure (W7: showed OFFLINE after a restart) */
        break;
    default:
        offline = true;
        break;
    }
    src_line(l, sizeof l);
    if (offline) {                         /* two lines, amber: what is wrong, then how old the data is */
        const char *why = s_aw.state == AW_FAILED && s_aw.last_error[0] ? s_aw.last_error : state_title(&s_aw);
        const char *age = strstr(l, "fetched");
        snprintf(b, sizeof b, "OFFLINE " MID_DOT " %.70s\n%.100s", why, age ? age : l);
    } else {
        snprintf(b, sizeof b, "%s%s", l, s_aw.state == AW_FETCHING ? " " MID_DOT " updating" ELLIPS : "");
    }
    set_txt(s_w.src, b);
    ui_set_tone(s_w.src, offline ? UI_TONE_WARN : UI_TONE_DIM);
    lv_obj_set_y(s_w.src, offline ? 5 : 13);
}

static void update_buttons(nd_time_ms_t now)
{
    char b[32];
    btn_text(now, b, sizeof b);
    set_txt(s_w.btn_l, b);
    set_txt(s_w.e_btn_l, b);
    bool ok = can_update(&s_aw);
    ui_set_tone(s_w.btn_l, ok ? UI_TONE_TX : UI_TONE_DIM);
    ui_set_tone(s_w.e_btn_l, ok ? UI_TONE_TX : UI_TONE_DIM);
}

static void update_empty(void)
{
    char d[96 + 64], st[128];
    set_txt(s_w.e_title, state_title(&s_aw));
    set_txt(s_w.e_detail, state_detail(&s_aw, d, sizeof d));
    if (s_aw.last_ok_utc && s_w.now_s) {
        char hm[12], age[24];
        hm_text(hm, sizeof hm, s_aw.last_ok_utc);
        age_text(age, sizeof age, s_w.now_s > s_aw.last_ok_utc ? s_w.now_s - s_aw.last_ok_utc : 0);
        snprintf(st, sizeof st, "Last good fetch %s (%s)", hm, age);
    } else if (s_aw.next_fetch_utc && s_w.now_s && s_aw.state != AW_FETCHING) {
        char hm[12];
        hm_text(hm, sizeof hm, s_aw.next_fetch_utc);
        snprintf(st, sizeof st, "Next fetch about %s", hm);
    } else {
        st[0] = '\0';
    }
    set_txt(s_w.e_status, st);
    set_hidden(s_w.e_btn, !(s_aw.state == AW_IDLE || s_aw.state == AW_FAILED || s_aw.state == AW_LOW_RAM ||
                            s_aw.state == AW_OK || s_aw.state == AW_FETCHING));
}

/* ---- Overlay: all stations -------------------------------------------------------------------------------- */
static void ov_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    const ui_theme_t *th = ui_theme();
    const bool km = ui_units()->dist == SET_DIST_KM, tf = ui_units()->temp == SET_TEMP_F;
    const wx_obs_t *ob = &s_aw.obs;
    const int x0 = a.x1 + 16;
    char b[112], hm[12], age[24];

    snprintf(b, sizeof b, "Stations within %.0f %s", (double)ob->radius_nm * (km ? 1.852 : 1.0), km ? "km" : "NM");
    d_text(layer, &nd_ui_18, th->tx, LV_TEXT_ALIGN_LEFT, x0, a.y1 + 12, 400, b);
    if (ob->n && ob->obs_utc) {
        hm_text(hm, sizeof hm, ob->obs_utc);
        age_text(age, sizeof age, s_w.now_s > ob->obs_utc ? s_w.now_s - ob->obs_utc : 0);
        snprintf(b, sizeof b, "observed %s " MID_DOT " %s " MID_DOT " nearest first", hm, age);
        d_text(layer, &nd_ui_14, th->dim, LV_TEXT_ALIGN_LEFT, x0 + 420, a.y1 + 15, 500, b);
    }
    static const int CX[6] = { 0, 300, 450, 520, 700, 840 };
    snprintf(b, sizeof b, "Wind / gust %s", ui_unit_wind());
    const char *hdr[6] = { "Station", "Distance", "From", b, "Temp", "Pressure" };
    char tu[8], pu[8];
    snprintf(tu, sizeof tu, DEG "%s", ui_unit_temp());
    snprintf(pu, sizeof pu, "hPa");
    const int hy = a.y1 + 50;
    for (int c = 0; c < 6; c++) {
        d_text(layer, &nd_ui_12, th->dim, LV_TEXT_ALIGN_LEFT, x0 + CX[c], hy, 240, hdr[c]);
    }
    d_line(layer, th->line, 1, (float)x0, (float)(hy + 18), (float)(a.x2 - 16), (float)(hy + 18), 0, 0);
    for (int i = 0; i < ob->n && i < WX_OBS_MAX; i++) {
        const wx_obs_station_t *st = &ob->st[i];
        int y = hy + 24 + i * 30;
        float ws = wx_obs_value(st, WX_OB_WS), wg = wx_obs_value(st, WX_OB_WG), wd = wx_obs_value(st, WX_OB_WD);
        float t = wx_obs_value(st, WX_OB_TEMP), p = wx_obs_value(st, WX_OB_PRES);
        d_text(layer, &nd_ui_18, th->tx, LV_TEXT_ALIGN_LEFT, x0 + CX[0], y, 290, st->name);
        snprintf(b, sizeof b, "%.1f %s " MID_DOT " %03u" DEG, (double)st->dist_nm * (km ? 1.852 : 1.0), km ? "km" : "NM",
                 (unsigned)st->bearing);
        d_text(layer, &nd_ui_15, th->dim, LV_TEXT_ALIGN_LEFT, x0 + CX[1], y + 2, 150, b);
        if (!isnan(wd)) {
            d_wind_arrow(layer, th->tx, (float)(x0 + CX[2] + 9), (float)(y + 10), wd, 7.0f, 5.0f, 4.5f);
            snprintf(b, sizeof b, "%03d" DEG, (int)lroundf(wd) % 360);
            d_text(layer, &nd_ui_15, th->dim, LV_TEXT_ALIGN_LEFT, x0 + CX[2] + 22, y + 2, 60, b);
        }
        if (isnan(ws)) {
            snprintf(b, sizeof b, "--");
        } else {
            snprintf(b, sizeof b, "%.0f", (double)wind_disp(ws));
        }
        d_text(layer, &nd_ui_18, th->tx, LV_TEXT_ALIGN_LEFT, x0 + CX[3], y, 60, b);
        if (!isnan(wg)) {
            snprintf(b, sizeof b, "G%.0f", (double)wind_disp(wg));
            d_text(layer, &nd_ui_15, th->warn, LV_TEXT_ALIGN_LEFT, x0 + CX[3] + 52, y + 2, 80, b);
        }
        if (isnan(t)) {
            snprintf(b, sizeof b, UI_NODATA);
        } else {
            snprintf(b, sizeof b, "%.1f %s", (double)(tf ? t * 1.8f + 32.0f : t), tu);
        }
        d_text(layer, &nd_ui_15, th->tx, LV_TEXT_ALIGN_LEFT, x0 + CX[4], y + 2, 130, b);
        if (isnan(p)) {
            snprintf(b, sizeof b, UI_NODATA);
        } else {
            snprintf(b, sizeof b, "%.1f %s", (double)p, pu);
        }
        d_text(layer, &nd_ui_15, th->tx, LV_TEXT_ALIGN_LEFT, x0 + CX[5], y + 2, 130, b);
    }
}

static void ov_close(void)
{
    if (s_w.ov) {
        lv_obj_delete(s_w.ov);
        s_w.ov = NULL;
    }
}

static void ov_close_cb(lv_event_t *e)
{
    (void)e;
    if (s_w.ov) {
        lv_obj_delete_async(s_w.ov);
        s_w.ov = NULL;
    }
}

static void ov_open(void)
{
    if (s_w.ov || !s_w.page) {
        return;
    }
    s_w.ov = mk_panel(s_w.page, 0, 0, 1000, 464);
    lv_obj_add_flag(s_w.ov, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_w.ov, ov_draw, LV_EVENT_DRAW_MAIN, NULL);
    mk_btn(s_w.ov, 1000 - 16 - 140, 464 - 16 - 48, 140, 48, &nd_ui_18, "Close", ov_close_cb, 0, NULL);
    lv_obj_add_event_cb(s_w.ov, ov_close_cb, LV_EVENT_CLICKED, NULL);   /* tap anywhere closes */
}

/* ---- Events ----------------------------------------------------------------------------------------------- */
static void refresh_content(void);

static void span_cb(lv_event_t *e)
{
    int h = (int)(intptr_t)lv_event_get_user_data(e);
    if (h != s_w.span_h) {
        s_w.span_h = h;
        seg_apply();
        s_w.dirty = true;
        if (s_w.have_snap && s_w.view == VIEW_MAIN && s_w.t0) {
            refresh_content();
        }
    }
}

static void upd_cb(lv_event_t *e)
{
    (void)e;
    nd_time_ms_t now = s_w.now_ms;
    if (!can_update(&s_aw)) {
        s_w.fb_text = s_aw.state == AW_FETCHING ? "Fetching" ELLIPS : "Not possible now";
    } else if (app_weather_update_now()) {
        s_w.fb_text = "Update requested";
    } else {
        s_w.fb_text = "Not possible now";
    }
    s_w.fb_until = now + FB_MS;
    s_w.next_get = 0;
    update_buttons(now);
}

static void view_apply(void)
{
    ui_seg_set(&s_view, s_onboard, 0);
    ui_onboard_set_visible(s_onboard);
    if (s_onboard) {
        set_hidden(s_w.main, true);
        set_hidden(s_w.empty, true);
        ov_close();
    } else {
        set_hidden(s_w.main, s_w.view != VIEW_MAIN);
        set_hidden(s_w.empty, s_w.view == VIEW_MAIN);
        s_w.dirty = true;
        s_w.meas_dirty = true;
        s_w.meas_next = 0;
    }
    s_w.next_get = 0;
}

static void weather_update(const bd_snapshot_t *snap, nd_time_ms_t now);
static const bd_snapshot_t *s_last_snap;

static void view_cb(lv_event_t *e)
{
    const bool on = (int)(intptr_t)lv_event_get_user_data(e) == 1;
    if (on != s_onboard) {
        s_onboard = on;
        view_apply();
        if (s_last_snap) {
            weather_update(s_last_snap, s_w.now_ms);
        }
    }
}

void ui_weather_show_onboard(void)
{
    s_onboard = true;
    if (s_w.main) {
        ui_onboard_show_list();
        view_apply();
    }
}

void ui_weather_show_forecast(void)
{
    s_onboard = false;
    if (s_w.main) {
        view_apply();
    }
}

static void stn_cb(lv_event_t *e)
{
    (void)e;
    if (s_aw.have_obs && s_aw.obs.n > 0) {
        ov_open();
    }
}

/* ---- Page ----------------------------------------------------------------------------------------------------- */
/** Wind-direction arrow in a small ring at the top right of a forecast tile (points where the wind blows to). */
static void tile_arrow_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    for (int i = 0; i < 4; i++) {
        if (o != s_w.tile[i] || isnan(s_w.t_dir[i])) {
            continue;
        }
        lv_layer_t *layer = lv_event_get_layer(e);
        const ui_theme_t *th = ui_theme();
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        const int cx = a.x2 - 24, cy = a.y1 + 24;
        lv_draw_rect_dsc_t rd;
        lv_draw_rect_dsc_init(&rd);
        rd.bg_opa = LV_OPA_TRANSP;
        rd.border_color = th->line;
        rd.border_width = 2;
        rd.border_opa = LV_OPA_COVER;
        rd.radius = LV_RADIUS_CIRCLE;
        lv_area_t ra = { cx - 18, cy - 18, cx + 17, cy + 17 };
        lv_draw_rect(layer, &rd, &ra);
        d_wind_arrow(layer, th->acc, (float)cx, (float)cy, s_w.t_dir[i], 12.0f, 9.0f, 7.0f);
    }
}

static void create_left(lv_obj_t *m)
{
    /* source line (right of the Forecast | On board switch) + 24/48 h */
    s_w.src = ui_label(m, &nd_ui_14, UI_TONE_DIM, "");
    lv_label_set_long_mode(s_w.src, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(s_w.src, 200, 13);
    lv_obj_set_width(s_w.src, LEFT_W - 200 - 132);
    for (int i = 0; i < 2; i++) {
        s_w.seg[i] = mk_btn(m, LEFT_W - 124 + i * 64, 0, 60, 44, &nd_ui_15, i ? "48 h" : "24 h", span_cb, i ? 48 : 24,
                            &s_w.seg_l[i]);
    }

    /* warning line */
    s_w.wpanel = mk_panel(m, 0, 54, LEFT_W, 40);
    s_w.wbadge = ui_label(s_w.wpanel, &nd_ui_12, UI_TONE_WARN, "FMI WARNING");
    lv_obj_set_style_bg_opa(s_w.wbadge, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_w.wbadge, 6, 0);
    lv_obj_set_style_pad_hor(s_w.wbadge, 8, 0);
    lv_obj_set_style_pad_ver(s_w.wbadge, 4, 0);
    lv_obj_set_pos(s_w.wbadge, 10, 8);
    s_w.whead = mk_lbl(s_w.wpanel, &nd_ui_15, UI_TONE_TX, 128, 10, 372);
    s_w.wnear = mk_lbl(s_w.wpanel, &nd_ui_12, UI_TONE_DIM, LEFT_W - 12 - 160, 13, 160);
    lv_obj_set_style_text_align(s_w.wnear, LV_TEXT_ALIGN_RIGHT, 0);

    /* wind chart */
    s_w.cpanel = mk_panel(m, 0, CH_Y, LEFT_W, CH_H);
    s_w.c_ttl = ui_label(s_w.cpanel, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_add_style(s_w.c_ttl, ui_st()->lbl, 0);
    lv_obj_set_pos(s_w.c_ttl, 14, 10);
    static const char *const LEG[3] = { "forecast", "gusts", "measured TWS" };
    static const int LX[3] = { 96, 190, 262 };
    for (int i = 0; i < 4; i++) {
        s_w.c_sw[i] = ui_obj(s_w.cpanel);
        lv_obj_set_size(s_w.c_sw[i], i == 1 || i == 2 ? 7 : 18, 3);
        lv_obj_set_style_bg_opa(s_w.c_sw[i], LV_OPA_COVER, 0);
    }
    lv_obj_set_pos(s_w.c_sw[0], LX[0], 16);
    lv_obj_set_pos(s_w.c_sw[1], LX[1], 16);
    lv_obj_set_pos(s_w.c_sw[2], LX[1] + 11, 16);
    lv_obj_set_pos(s_w.c_sw[3], LX[2], 16);
    static const ui_tone_t LT[3] = { UI_TONE_ACC, UI_TONE_WARN, UI_TONE_TX };
    static const int LTX[3] = { 118, 210, 284 };
    for (int i = 0; i < 3; i++) {
        s_w.c_leg[i] = ui_label(s_w.cpanel, &nd_ui_14, LT[i], LEG[i]);
        lv_obj_set_pos(s_w.c_leg[i], LTX[i], 8);
    }
    s_w.c_diff = mk_lbl(s_w.cpanel, &nd_ui_14, UI_TONE_DIM, 390, 8, LEFT_W - 390 - 12);
    lv_obj_set_style_text_align(s_w.c_diff, LV_TEXT_ALIGN_RIGHT, 0);
    s_w.plot = ui_obj(s_w.cpanel);
    lv_obj_set_pos(s_w.plot, 10, 36);
    lv_obj_set_size(s_w.plot, PLOT_W, PLOT_H);
    lv_obj_add_event_cb(s_w.plot, plot_draw, LV_EVENT_DRAW_MAIN, NULL);

    /* tiles */
    for (int i = 0; i < 4; i++) {
        s_w.tile[i] = mk_panel(m, i * 171, 366, 160, 92);
        s_w.t_dir[i] = NAN;
        lv_obj_add_event_cb(s_w.tile[i], tile_arrow_draw, LV_EVENT_DRAW_POST, NULL);
        lv_obj_t *t = ui_label(s_w.tile[i], &nd_ui_12, UI_TONE_DIM, "");
        s_w.t_lbl[i] = t;
        lv_obj_add_style(t, ui_st()->lbl, 0);
        lv_obj_set_pos(t, 12, 8);
        lv_obj_t *row = ui_obj(s_w.tile[i]);
        lv_obj_set_pos(row, 12, 24);
        lv_obj_set_size(row, 136, 38);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
        lv_obj_set_style_pad_column(row, 4, 0);
        s_w.t_val[i] = ui_label(row, &nd_num_34, UI_TONE_TX, "");
        s_w.t_unit[i] = ui_label(row, &nd_ui_14, UI_TONE_DIM, "");
        s_w.t_gust[i] = ui_label(row, &nd_num_24, UI_TONE_WARN, "");
        s_w.t_l2[i] = mk_lbl(s_w.tile[i], &nd_ui_15, UI_TONE_DIM, 12, 66, 136);
    }
}

static void create_right(lv_obj_t *m)
{
    /* pressure + rain */
    s_w.ppanel = mk_panel(m, RIGHT_X, 0, RIGHT_W, 146);
    lv_obj_t *t = ui_label(s_w.ppanel, &nd_ui_12, UI_TONE_DIM, "PRESSURE hPa " MID_DOT " RAIN");
    lv_obj_add_style(t, ui_st()->lbl, 0);
    lv_obj_set_pos(t, 12, 8);
    s_w.p_leg_sw = ui_obj(s_w.ppanel);
    lv_obj_set_pos(s_w.p_leg_sw, RIGHT_W - 90, 15);
    lv_obj_set_size(s_w.p_leg_sw, 14, 2);
    lv_obj_set_style_bg_opa(s_w.p_leg_sw, LV_OPA_COVER, 0);
    s_w.p_leg = ui_label(s_w.ppanel, &nd_ui_12, UI_TONE_TX, "measured");
    lv_obj_set_pos(s_w.p_leg, RIGHT_W - 72, 8);
    set_hidden(s_w.p_leg_sw, true);
    set_hidden(s_w.p_leg, true);
    s_w.prs = ui_obj(s_w.ppanel);
    lv_obj_set_pos(s_w.prs, 8, 26);
    lv_obj_set_size(s_w.prs, PRS_W, PRS_H);
    lv_obj_add_event_cb(s_w.prs, prs_draw, LV_EVENT_DRAW_MAIN, NULL);
    s_w.p_trend = mk_lbl(s_w.ppanel, &nd_ui_14, UI_TONE_DIM, 12, 122, RIGHT_W - 24);

    /* waves */
    s_w.vpanel = mk_panel(m, RIGHT_X, 156, RIGHT_W, 46);
    lv_obj_t *wl = ui_label(s_w.vpanel, &nd_ui_12, UI_TONE_DIM, "WAVES");
    lv_obj_add_style(wl, ui_st()->lbl, 0);
    lv_obj_set_pos(wl, 12, 17);
    s_w.v_val = ui_label(s_w.vpanel, &nd_num_24, UI_TONE_TX, "");
    lv_obj_set_pos(s_w.v_val, 66, 7);
    s_w.v_unit = mk_lbl(s_w.vpanel, &nd_ui_12, UI_TONE_DIM, 98, 17, 104);
    s_w.v_max = mk_lbl(s_w.vpanel, &nd_ui_12, UI_TONE_DIM, 200, 17, RIGHT_W - 200 - 10);
    lv_obj_set_style_text_align(s_w.v_max, LV_TEXT_ALIGN_RIGHT, 0);

    /* stations */
    s_w.spanel = mk_panel(m, RIGHT_X, 212, RIGHT_W, 164);
    lv_obj_add_flag(s_w.spanel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_w.spanel, stn_cb, LV_EVENT_CLICKED, NULL);
    s_w.s_hdr = mk_lbl(s_w.spanel, &nd_ui_12, UI_TONE_DIM, 12, 8, 150);
    s_w.s_hdr_r = mk_lbl(s_w.spanel, &nd_ui_12, UI_TONE_DIM, 150, 8, RIGHT_W - 150 - 12);
    lv_obj_set_style_text_align(s_w.s_hdr_r, LV_TEXT_ALIGN_RIGHT, 0);
    s_w.s_none = mk_lbl(s_w.spanel, &nd_ui_14, UI_TONE_DIM, 12, 40, RIGHT_W - 24);
    for (int i = 0; i < 4; i++) {
        int y = 30 + i * 26;
        s_w.s_name[i] = mk_lbl(s_w.spanel, &nd_ui_14, UI_TONE_TX, 12, y + 3, 96);
        s_w.s_dist[i] = mk_lbl(s_w.spanel, &nd_ui_12, UI_TONE_DIM, 112, y + 5, 82);
        s_w.s_arrow[i] = ui_obj(s_w.spanel);
        lv_obj_set_pos(s_w.s_arrow[i], 196, y + 4);
        lv_obj_set_size(s_w.s_arrow[i], 18, 18);
        lv_obj_add_event_cb(s_w.s_arrow[i], arrow_draw, LV_EVENT_DRAW_MAIN, NULL);
        s_w.s_ws[i] = mk_lbl(s_w.spanel, &nd_ui_15, UI_TONE_TX, 216, y + 3, 34);
        lv_obj_set_style_text_align(s_w.s_ws[i], LV_TEXT_ALIGN_RIGHT, 0);
        s_w.s_wg[i] = mk_lbl(s_w.spanel, &nd_ui_14, UI_TONE_WARN, 254, y + 4, 50);
    }
    s_w.s_more = mk_lbl(s_w.spanel, &nd_ui_12, UI_TONE_DIM, 12, 138, RIGHT_W - 24);

    /* attribution + button */
    s_w.attr = ui_label(m, &nd_ui_12, UI_TONE_DIM, "Source: FMI open data, CC BY 4.0 " MID_DOT " guidance only");
    lv_obj_set_pos(s_w.attr, RIGHT_X, 386);
    lv_obj_set_width(s_w.attr, RIGHT_W);
    lv_label_set_long_mode(s_w.attr, LV_LABEL_LONG_MODE_WRAP);
    s_w.btn = mk_btn(m, RIGHT_X, 416, RIGHT_W, 48, &nd_ui_18, "Update now", upd_cb, 0, &s_w.btn_l);
}

static void weather_create(lv_obj_t *parent)
{
    if (!s_prs_style_init) {
        lv_style_init(&s_prs_style);
        s_prs_style_init = true;
    }
    memset(&s_w, 0, sizeof s_w);
    s_w.span_h = 48;
    s_w.page = parent;
    lv_obj_update_layout(parent);

    s_w.main = ui_obj(parent);
    lv_obj_set_size(s_w.main, LV_PCT(100), LV_PCT(100));
    create_left(s_w.main);
    create_right(s_w.main);

    s_w.empty = mk_panel(parent, 0, 54, 1000, 410);
    s_w.e_title = ui_label(s_w.empty, &nd_num_34, UI_TONE_TX, "");
    lv_obj_set_pos(s_w.e_title, 40, 56);
    s_w.e_detail = ui_label(s_w.empty, &nd_ui_18, UI_TONE_DIM, "");
    lv_obj_set_pos(s_w.e_detail, 40, 114);
    lv_obj_set_width(s_w.e_detail, 800);
    lv_label_set_long_mode(s_w.e_detail, LV_LABEL_LONG_MODE_WRAP);
    s_w.e_status = mk_lbl(s_w.empty, &nd_ui_15, UI_TONE_DIM, 40, 216, 800);
    s_w.e_btn = mk_btn(s_w.empty, 40, 256, 260, 56, &nd_ui_18, "Update now", upd_cb, 0, &s_w.e_btn_l);
    lv_obj_t *fn = ui_label(s_w.empty, &nd_ui_12, UI_TONE_DIM, "Source: FMI open data, CC BY 4.0 " MID_DOT " guidance only");
    lv_obj_set_pos(fn, 40, 370);
    set_hidden(s_w.empty, true);

    /* the switch is shared by both views; the On board view lies above it and leaves it free */
    static const char *const VIEW[2] = { "Forecast", "On board" };
    static const int VW[2] = { 92, 95 };
    ui_seg_create(&s_view, parent, 0, 0, VW, 44, VIEW, 2, view_cb);
    ui_onboard_create(parent);

    s_w.view = VIEW_MAIN;
    seg_apply();
    legend_apply();
    view_apply();
    s_w.dirty = true;
    ESP_LOGI(TAG, "page created, PSRAM free %u KB, internal free %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
}

static void refresh_content(void);

static void weather_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    if (!s_w.main) {
        return;
    }
    s_w.now_ms = now;
    s_last_snap = snap;
    /* position source: EP while GNSS is rejected / lost */
    double st = 0.0;
    s_w.ep = ui_get(snap, ND_F_INTEGRITY_STATE, now, &st) &&
             ((int)st == ND_INTEGRITY_REJECTED || (int)st == ND_INTEGRITY_LOST);

    /* snapshot at most every GET_MS, or right after a button press */
    if (!s_w.have_snap || now >= s_w.next_get) {
        s_w.next_get = now + GET_MS;
        if (app_weather_get(&s_aw)) {
            s_w.have_snap = true;
        }
    }
    if (!s_w.have_snap && !s_onboard) {
        return;
    }
    s_w.now_s = (uint32_t)(ui_utc() / 1000);
#if CONFIG_ND_PERF   /* UI test aid: without GNSS time the synthetic demo snapshot supplies the clock */
    if (s_w.now_s == 0 && s_aw.forecast_fetch_utc) {
        s_w.now_s = s_aw.forecast_fetch_utc + 900u;
    }
#endif
    if (s_onboard) {
        ui_onboard_update(snap, now, s_w.have_snap ? &s_aw : NULL, s_w.now_s);
        return;
    }
    wxkey_t k = { .state = (uint8_t)s_aw.state, .n_warn = s_aw.n_warn, .n_obs = s_aw.obs.n,
                .fc = s_aw.forecast_fetch_utc, .wv = s_aw.waves_fetch_utc, .ob = s_aw.obs_fetch_utc,
                .wn = s_aw.warn_fetch_utc, .attempt = s_aw.last_attempt_utc, .fetches = s_aw.fetches,
                .fails = s_aw.consecutive_fail };
    if (memcmp(&k, &s_w.key, sizeof k) != 0) {
        s_w.key = k;
        s_w.dirty = true;
        s_w.meas_dirty = true;
        s_w.meas_next = 0;
    }

    bool main_view = s_aw.have_forecast && s_w.now_s != 0 && s_aw.state != AW_OFF && s_aw.state != AW_NO_WIFI &&
                     s_aw.state != AW_NO_SD;
    if (main_view != (s_w.view == VIEW_MAIN)) {
        s_w.view = main_view ? VIEW_MAIN : VIEW_EMPTY;
        set_hidden(s_w.main, !main_view);
        set_hidden(s_w.empty, main_view);
        if (!main_view) {
            ov_close();
        }
        s_w.dirty = true;
    }
    update_buttons(now);
    if (!main_view) {
        update_empty();
        return;
    }

    /* chart origin: the hour PHIST_H before now; measured history refreshed every 5 min */
    uint32_t t0 = s_w.now_s / 3600u * 3600u - (uint32_t)PHIST_H * 3600u;
    uint32_t bucket = s_w.now_s / 150u;
    if (t0 != s_w.t0) {
        s_w.t0 = t0;
        s_w.dirty = true;
    }
    if (s_w.meas_dirty || now >= s_w.meas_next) {
        meas_refresh(now);
        s_w.dirty = true;
    }
    if (bucket != s_w.draw_bucket) {
        s_w.draw_bucket = bucket;
        s_w.dirty = true;
    }
    if (s_w.now_s / 60u != s_w.min_key) {
        s_w.min_key = s_w.now_s / 60u;
        update_tile_labels();
    }
    update_status_line();
    if (s_w.dirty) {
        refresh_content();
    } else {
        /* ages move on without new data */
        update_stations();
    }
}

/** Recompute and redraw everything that depends on data, range and clock. */
static void refresh_content(void)
{
    {
        s_w.dirty = false;
        prepare();
        char ttl[32];
        snprintf(ttl, sizeof ttl, "WIND (%s)", ui_unit_wind());
        set_txt(s_w.c_ttl, ttl);
        update_warning();
        update_tiles();
        update_measured();
        update_pressure();
        update_waves();
        update_stations();
        lv_obj_invalidate(s_w.plot);
        lv_obj_invalidate(s_w.prs);
        if (s_w.ov) {
            lv_obj_invalidate(s_w.ov);
        }
    }
}

static void weather_on_show(void)
{
    ui_onboard_set_visible(false);                 /* hidden and shown again: history is read afresh */
    ui_onboard_set_visible(s_onboard);
    s_w.next_get = 0;
    s_w.dirty = true;
    s_w.meas_dirty = true;
    s_w.meas_next = 0;
    s_w.have_snap = false;
}

static void weather_on_hide(void)
{
    ov_close();
}

static void weather_on_theme(void)
{
    if (!s_w.main) {
        return;
    }
    seg_apply();
    legend_apply();
    ui_seg_apply(&s_view);
    ui_onboard_theme();
    if (s_w.ov) {
        lv_obj_invalidate(s_w.ov);
    }
    s_w.dirty = true;
}

#if CONFIG_ND_PERF
/* Replay build test aid ("PERF WXVIEW <24|48> [OV]"): set the range, optionally open the station list. */
void ui_weather_perf_view(int span_h, bool overlay)
{
    ui_lock();
    if (s_w.main) {
        s_w.span_h = span_h == 24 ? 24 : 48;
        seg_apply();
        s_w.dirty = true;
        if (s_w.have_snap && s_w.view == VIEW_MAIN && s_w.t0) {
            refresh_content();
        }
        if (overlay) {
            ov_open();
        }
    }
    ui_unlock();
}
#endif

const ui_page_t ui_page_weather = {
    .name      = "Weather",
    .create    = weather_create,
    .update    = weather_update,
    .on_show   = weather_on_show,
    .on_hide   = weather_on_hide,
    .on_theme  = weather_on_theme,
    .update_ms = 1000,
};
