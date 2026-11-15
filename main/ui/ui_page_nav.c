/**
 * @file ui_page_nav.c
 * @brief Nav page (T32): GNSS position vs dead-reckoning EP, integrity, DR leg,
 *        Manual fix / Accept GNSS dialogs and a 30 min track plot.
 *
 * Locking
 *   - page callbacks and LVGL event callbacks run with ui_lock held (not taken here).
 *   - navcore is only touched inside short app_lock() sections that contain no LVGL
 *     calls and never call n2k_bus_lock(). Order used: ui_lock -> app_lock (allowed).
 *   - The plot samples are taken by an lv_timer (UI task, ui_lock held) so the 30 min
 *     history also builds while another page is shown.
 *
 * Memory: two 180-point rings of nd_pos_t (5.8 KB static), no canvas; the plot is a
 * custom draw event on one plain object. All widgets are created once.
 */
#include "esp_attr.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "nc.h"
#include "nd_port.h"
#include "nm_units.h"
#include "ui.h"
#include "src/misc/lv_area_private.h"

/* ---- Geometry --------------------------------------------------------------------- */
#define COL_W      494
#define COL_GAP    12
#define PLOT_W     470
#define PLOT_H     440
#define PAGE_H     (UI_CONTENT_H - 2 * UI_PAGE_PAD)   /* 464 */

#define POS_H      190
#define INT_Y      198
#define INT_H      172
#define MSG_Y      378
#define BTN_Y      408
#define BTN_H      56

/* ---- Track rings ------------------------------------------------------------------ */
#define TRK_N      180
#define TRK_DT_MS  10000

typedef struct {
    double lat, lon;   /* NAN = no sample in this slot */
} trk_pt_t;

static EXT_RAM_BSS_ATTR trk_pt_t s_gps[TRK_N], s_ep[TRK_N];   /* PSRAM, internal RAM is scarce */
static int s_trk_head;    /* next slot to write */
static int s_trk_cnt;

/* ---- State cached by update() for the draw callback and the dialogs ---------------- */
static struct {
    nc_status_t st;
    bool        hdg_ok;
    double      hdg;
    bool        gnss_ok;           /* fresh raw GNSS fix */
    double      glat, glon;
    bool        pos_ok;            /* displayed position valid (manual-fix prefill) */
    double      plat, plon;
    bool        ep_mode;           /* REJECTED or LOST */
    char        jump1[96];
    char        jump2[80];         /* "rejected (G3 jump, ...)" */
    char        reason[72];        /* "G3 jump, G4 speed" */
} s_nav;

/* ---- Widgets ---------------------------------------------------------------------- */
static lv_obj_t *s_lbl_pos_title, *s_badge, *s_badge_lbl, *s_pos_txt, *s_detail;
static lv_obj_t *s_v_state, *s_v_dist, *s_v_unc, *s_v_set, *s_v_drift, *s_v_leg, *s_k_set, *s_k_leg;
static lv_obj_t *s_msg;
static lv_obj_t *s_btn_leg, *s_btn_man, *s_btn_acc, *s_btn_acc_lbl, *s_btn_leg_lbl;
static lv_obj_t *s_plot;
static lv_style_t s_st_prs;
static bool s_st_init;
static int s_badge_var = -1;

typedef enum { BV_OK = 0, BV_WARN, BV_AL, BV_NONE } bvar_t;

/* user message (action feedback) */
static char s_msg_txt[96];
static ui_tone_t s_msg_tone;
static nd_time_ms_t s_msg_until;

/* ---- Small helpers ---------------------------------------------------------------- */
static void set_txt(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static void set_msg(ui_tone_t tone, const char *t)
{
    snprintf(s_msg_txt, sizeof s_msg_txt, "%s", t);
    s_msg_tone = tone;
    s_msg_until = nd_now_ms() + 8000;
}

static void strip_marks(char *s)
{
    char *w = s;
    for (; *s; s++) {
        if (*s != '\'' && *s != '"') {
            *w++ = *s;
        }
    }
    *w = '\0';
}

static const char *const k_chk[11] = {
    "G1 data", "G2 quality", "G3 jump", "G4 speed", "G5 SOG", "G6 COG",
    "G7 time", "G8 altitude", "G9 2nd GNSS", "G10 SNR", "G11 frozen",
};

/** Names of the failing checks: reject bits first, else suspect bits. */
static void reasons(nc_check_bits_t bits, char *buf, size_t n)
{
    nc_check_bits_t m = (bits & NC_CHK_REJ_MASK) ? (bits >> 16) : (bits & NC_CHK_SUSP_MASK);
    buf[0] = '\0';
    int cnt = 0;
    size_t len = 0;
    for (int i = 0; i < 11; i++) {
        if (!(m & (1u << i))) {
            continue;
        }
        if (cnt == 4) {
            snprintf(buf + len, n - len, ", ...");
            return;
        }
        int w = snprintf(buf + len, n - len, "%s%s", cnt ? ", " : "", k_chk[i]);
        if (w < 0 || (size_t)w >= n - len) {
            return;
        }
        len += (size_t)w;
        cnt++;
    }
}

static ui_tone_t state_tone(nd_integrity_t s)
{
    switch (s) {
    case ND_INTEGRITY_TRUSTED:  return UI_TONE_OK;
    case ND_INTEGRITY_SUSPECT:  return UI_TONE_WARN;
    case ND_INTEGRITY_REJECTED:
    case ND_INTEGRITY_LOST:
    case ND_INTEGRITY_EP_INVALID: return UI_TONE_AL;
    default: return UI_TONE_DIM;
    }
}

static bool is_ep_mode(nd_integrity_t s) { return s == ND_INTEGRITY_REJECTED || s == ND_INTEGRITY_LOST; }

static const char *fix_name(int t)
{
    switch (t) {
    case ND_FIX_NONE:      return "no fix";
    case ND_FIX_GNSS:      return "GNSS fix";
    case ND_FIX_DGNSS:     return "DGNSS fix";
    case ND_FIX_PRECISE:   return "precise fix";
    case ND_FIX_RTK_INT:   return "RTK fix";
    case ND_FIX_RTK_FLOAT: return "RTK float";
    case ND_FIX_ESTIMATED: return "estimated";
    case ND_FIX_MANUAL:    return "manual";
    case ND_FIX_SIMULATED: return "simulated";
    default:               return "fix ?";
    }
}

static void src_name(nd_src_t s, char *b, size_t n)
{
    if (ND_SRC_IS_N2K(s)) {
        snprintf(b, n, "N2K #%u", (unsigned)(s - ND_SRC_N2K_BASE));
    } else if (s == ND_SRC_MANUAL) {
        snprintf(b, n, "manual");
    } else if (s == ND_SRC_COMPUTED) {
        snprintf(b, n, "computed");
    } else {
        snprintf(b, n, "src %u", (unsigned)s);
    }
}

/* ---- Track sampling (lv_timer, UI task) ------------------------------------------- */
static void sample_tracks(lv_timer_t *t)
{
    (void)t;
    nd_time_ms_t now = nd_now_ms();
    nc_status_t st;
    app_lock();
    nc_get_status(&g_app.nc, &st);
    app_unlock();

    trk_pt_t g = { NAN, NAN }, e = { NAN, NAN };
    nd_value_t la, lo;
    if ((st.state == ND_INTEGRITY_TRUSTED || st.state == ND_INTEGRITY_SUSPECT) &&
        bd_get(ND_F_GNSS_LAT, &la) && bd_is_fresh(&la, ND_F_GNSS_LAT, now) &&
        bd_get(ND_F_GNSS_LON, &lo) && bd_is_fresh(&lo, ND_F_GNSS_LON, now)) {
        g.lat = la.v;
        g.lon = lo.v;
    }
    if (st.ep_valid && st.state != ND_INTEGRITY_EP_INVALID) {
        e.lat = st.ep.lat_deg;
        e.lon = st.ep.lon_deg;
    }
    s_gps[s_trk_head] = g;
    s_ep[s_trk_head] = e;
    s_trk_head = (s_trk_head + 1) % TRK_N;
    if (s_trk_cnt < TRK_N) {
        s_trk_cnt++;
    }
    if (s_plot) {
        lv_obj_invalidate(s_plot);
    }
}

static inline const trk_pt_t *trk_at(const trk_pt_t *ring, int i)   /* i = 0 oldest */
{
    return &ring[(s_trk_head - s_trk_cnt + i + 2 * TRK_N) % TRK_N];
}

/* ---- Plot drawing ----------------------------------------------------------------- */
static inline lv_point_precise_t PT(double x, double y)
{
    lv_point_precise_t p;
    p.x = (lv_value_precise_t)x;
    p.y = (lv_value_precise_t)y;
    return p;
}

typedef struct {
    lv_layer_t *layer;
    lv_draw_line_dsc_t d;
    double rem;
    bool on;
} dash_t;

static void line_solid(lv_layer_t *l, lv_color_t c, int w, double x1, double y1, double x2, double y2)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = c;
    d.width = w;
    d.p1 = PT(x1, y1);
    d.p2 = PT(x2, y2);
    lv_draw_line(l, &d);
}

static void dash_seg(dash_t *ds, double x1, double y1, double x2, double y2)
{
    const double DASH = 7.0, GAP = 5.0;
    double dx = x2 - x1, dy = y2 - y1;
    double len = sqrt(dx * dx + dy * dy);
    if (len < 0.01) {
        return;
    }
    double ux = dx / len, uy = dy / len, t = 0.0;
    while (t < len) {
        double step = fmin(ds->rem, len - t);
        if (ds->on) {
            ds->d.p1 = PT(x1 + ux * t, y1 + uy * t);
            ds->d.p2 = PT(x1 + ux * (t + step), y1 + uy * (t + step));
            lv_draw_line(ds->layer, &ds->d);
        }
        t += step;
        ds->rem -= step;
        if (ds->rem <= 1e-6) {
            ds->on = !ds->on;
            ds->rem = ds->on ? DASH : GAP;
        }
    }
}

static void dot(lv_layer_t *l, lv_color_t c, double x, double y, int r)
{
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_color = c;
    rd.bg_opa = LV_OPA_COVER;
    rd.radius = LV_RADIUS_CIRCLE;
    lv_area_t a = { (int32_t)lroundf((float)x) - r, (int32_t)lroundf((float)y) - r,
                    (int32_t)lroundf((float)x) + r, (int32_t)lroundf((float)y) + r };
    lv_draw_rect(l, &rd, &a);
}

static void text_at(lv_layer_t *l, const lv_font_t *f, lv_color_t c, lv_text_align_t al,
                    int x, int y, int w, const char *s)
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

static double nice_scale_down(double v)   /* largest 1/1.5/2/3/5/7.5 x 10^k <= v */
{
    static const double m[6] = { 1.0, 1.5, 2.0, 3.0, 5.0, 7.5 };
    if (v < 0.01) {
        v = 0.01;
    }
    double p = pow(10.0, floor(log10(v)));
    double r = v / p, best = 1.0;
    for (int i = 0; i < 6; i++) {
        if (m[i] <= r + 1e-9) {
            best = m[i];
        }
    }
    return best * p;
}

static void plot_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_obj_t *obj = lv_event_get_target_obj(e);
    const ui_theme_t *th = ui_theme();
    lv_area_t a;
    lv_obj_get_coords(obj, &a);

    lv_area_t clip_old = layer->_clip_area;
    if (!lv_area_intersect(&layer->_clip_area, &clip_old, &a)) {
        layer->_clip_area = clip_old;
        return;
    }

    const double hw = PLOT_W / 2.0, hh = PLOT_H / 2.0;
    const double cxp = a.x1 + hw, cyp = a.y1 + hh;
    const double ux = hw - 30.0, uy = hh - 30.0;

    /* centre: newest EP, else newest GNSS point, else current GNSS */
    bool have_c = false;
    double clat = 0, clon = 0;
    if (s_nav.st.ep_valid) {
        clat = s_nav.st.ep.lat_deg; clon = s_nav.st.ep.lon_deg; have_c = true;
    } else {
        for (int i = s_trk_cnt - 1; i >= 0 && !have_c; i--) {
            const trk_pt_t *p = trk_at(s_gps, i);
            if (!isnan(p->lat)) { clat = p->lat; clon = p->lon; have_c = true; }
        }
        if (!have_c && s_nav.gnss_ok) {
            clat = s_nav.glat; clon = s_nav.glon; have_c = true;
        }
    }
    if (!have_c) {
        text_at(layer, &nd_ui_18, th->dim, LV_TEXT_ALIGN_CENTER, (int)a.x1, (int)(cyp - 11), PLOT_W, "No position data");
        layer->_clip_area = clip_old;
        return;
    }
    const double kx = 60.0 * cos(clat * ND_PI / 180.0);   /* NM per degree lon */
    const double ky = 60.0;

    /* extents (NM) over both tracks + uncertainty circle */
    double ex = 0.05, ey = 0.05;
    double r_nm = s_nav.st.ep_valid ? s_nav.st.r_m * ND_M_TO_NM : 0.0;
    for (int k = 0; k < 2; k++) {
        const trk_pt_t *ring = k ? s_ep : s_gps;
        for (int i = 0; i < s_trk_cnt; i++) {
            const trk_pt_t *p = trk_at(ring, i);
            if (isnan(p->lat)) continue;
            ex = fmax(ex, fabs((p->lon - clon) * kx));
            ey = fmax(ey, fabs((p->lat - clat) * ky));
        }
    }
    if (s_nav.gnss_ok && !s_nav.ep_mode) {
        ex = fmax(ex, fabs((s_nav.glon - clon) * kx));
        ey = fmax(ey, fabs((s_nav.glat - clat) * ky));
    }
    ex += r_nm;
    ey += r_nm;
    double sc = nice_scale_down(fmin(ux / ex, uy / ey));   /* px per NM */
    if (sc > 4000.0) sc = 4000.0;

    /* grid */
    static const double steps[] = { 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000 };
    double gs = steps[(sizeof steps / sizeof steps[0]) - 1];
    for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        if (steps[i] * sc >= 48.0) { gs = steps[i]; break; }
    }
    for (int k = -(int)(hw / (gs * sc)) - 1; k <= (int)(hw / (gs * sc)) + 1; k++) {
        double x = cxp + k * gs * sc;
        line_solid(layer, th->grid, 1, x, a.y1, x, a.y2);
    }
    for (int k = -(int)(hh / (gs * sc)) - 1; k <= (int)(hh / (gs * sc)) + 1; k++) {
        double y = cyp + k * gs * sc;
        line_solid(layer, th->grid, 1, a.x1, y, a.x2, y);
    }
    char gl[64];
    snprintf(gl, sizeof gl, "grid %g NM \xC2\xB7 north up \xC2\xB7 last 30 min", gs);
    text_at(layer, &nd_ui_14, th->dim, LV_TEXT_ALIGN_LEFT, (int)a.x1 + 8, (int)a.y2 - 24, 300, gl);

#define SX(lon) (cxp + ((lon) - clon) * kx * sc)
#define SY(lat) (cyp - ((lat) - clat) * ky * sc)

    /* uncertainty circle (under the tracks) */
    if (s_nav.st.ep_valid) {
        double rp = fmax(r_nm * sc, 4.0);
        if (rp > 1500.0) rp = 1500.0;
        lv_draw_rect_dsc_t rd;
        lv_draw_rect_dsc_init(&rd);
        rd.bg_color = th->acc;
        rd.bg_opa = LV_OPA_20;
        rd.border_color = th->acc;
        rd.border_width = 2;
        rd.border_opa = LV_OPA_COVER;
        rd.radius = LV_RADIUS_CIRCLE;
        lv_area_t ca = { (int32_t)(cxp - rp), (int32_t)(cyp - rp), (int32_t)(cxp + rp), (int32_t)(cyp + rp) };
        lv_draw_rect(layer, &rd, &ca);
    }

    /* GNSS track (solid) */
    {
        bool prev = false;
        double px = 0, py = 0;
        for (int i = 0; i < s_trk_cnt; i++) {
            const trk_pt_t *p = trk_at(s_gps, i);
            if (isnan(p->lat)) { prev = false; continue; }
            double x = SX(p->lon), y = SY(p->lat);
            if (prev) line_solid(layer, th->ok, 3, px, py, x, y);
            px = x; py = y; prev = true;
        }
    }
    /* EP track (dashed) */
    {
        dash_t ds;
        ds.layer = layer;
        lv_draw_line_dsc_init(&ds.d);
        ds.d.color = th->acc;
        ds.d.width = 2;
        ds.rem = 7.0;
        ds.on = true;
        bool prev = false;
        double px = 0, py = 0;
        for (int i = 0; i < s_trk_cnt; i++) {
            const trk_pt_t *p = trk_at(s_ep, i);
            if (isnan(p->lat)) { prev = false; continue; }
            double x = SX(p->lon), y = SY(p->lat);
            if (prev) dash_seg(&ds, px, py, x, y);
            px = x; py = y; prev = true;
        }
        if (prev) dash_seg(&ds, px, py, cxp, cyp);   /* last sample to the live EP */
    }

    /* current GNSS marker while GNSS is accepted */
    if (s_nav.gnss_ok && !s_nav.ep_mode &&
        (s_nav.st.state == ND_INTEGRITY_TRUSTED || s_nav.st.state == ND_INTEGRITY_SUSPECT)) {
        dot(layer, th->ok, SX(s_nav.glon), SY(s_nav.glat), 6);
    }

    /* own ship on heading */
    if (s_nav.hdg_ok && s_nav.st.ep_valid) {
        double s = sin(s_nav.hdg), c = cos(s_nav.hdg);
        static const double v[4][2] = { { 0, -14 }, { 8, 6 }, { 0, 1 }, { -8, 6 } };
        double q[4][2];
        for (int i = 0; i < 4; i++) {
            q[i][0] = cxp + v[i][0] * c - v[i][1] * s;
            q[i][1] = cyp + v[i][0] * s + v[i][1] * c;
        }
        lv_draw_triangle_dsc_t td;
        lv_draw_triangle_dsc_init(&td);
        td.color = th->acc;
        td.opa = LV_OPA_COVER;
        td.p[0] = PT(q[0][0], q[0][1]); td.p[1] = PT(q[1][0], q[1][1]); td.p[2] = PT(q[2][0], q[2][1]);
        lv_draw_triangle(layer, &td);
        td.p[0] = PT(q[0][0], q[0][1]); td.p[1] = PT(q[2][0], q[2][1]); td.p[2] = PT(q[3][0], q[3][1]);
        lv_draw_triangle(layer, &td);
    } else if (s_nav.st.ep_valid) {
        dot(layer, th->acc, cxp, cyp, 5);
    }

    /* EP mode: where the rejected GNSS fix is */
    bool jump_up = true, jump_right = true;
    bool jump = s_nav.ep_mode && s_nav.st.gnss_ep_ok && s_nav.st.ep_valid;
    if (jump) {
        double d_nm = s_nav.st.gnss_ep_dist_m * ND_M_TO_NM;
        double dx = sin(s_nav.st.gnss_ep_brg), dy = -cos(s_nav.st.gnss_ep_brg);   /* screen dir */
        jump_up = dy <= 0;
        jump_right = dx >= 0;
        double lim = fmin(hw, hh) - 20.0;
        double ex_px = cxp, ey_px = cyp;
        bool inside = d_nm * sc <= lim;
        if (inside) {
            ex_px = cxp + dx * d_nm * sc;
            ey_px = cyp + dy * d_nm * sc;
            line_solid(layer, th->al, 2, cxp, cyp, ex_px, ey_px);
            dot(layer, th->al, ex_px, ey_px, 6);
        } else {
            double tx = fabs(dx) > 1e-6 ? (hw - 16.0) / fabs(dx) : 1e9;
            double ty = fabs(dy) > 1e-6 ? (hh - 16.0) / fabs(dy) : 1e9;
            double tt = fmin(tx, ty);
            ex_px = cxp + dx * tt;
            ey_px = cyp + dy * tt;
            dash_t ds;
            ds.layer = layer;
            lv_draw_line_dsc_init(&ds.d);
            ds.d.color = th->al;
            ds.d.width = 3;
            ds.rem = 4.0;
            ds.on = true;
            dash_seg(&ds, cxp + dx * 20.0, cyp + dy * 20.0, ex_px, ey_px);
            double nx = -dy, ny = dx;   /* arrow head */
            lv_draw_triangle_dsc_t td;
            lv_draw_triangle_dsc_init(&td);
            td.color = th->al;
            td.opa = LV_OPA_COVER;
            td.p[0] = PT(ex_px + dx * 6, ey_px + dy * 6);
            td.p[1] = PT(ex_px - dx * 14 + nx * 8, ey_px - dy * 14 + ny * 8);
            td.p[2] = PT(ex_px - dx * 14 - nx * 8, ey_px - dy * 14 - ny * 8);
            lv_draw_triangle(layer, &td);
        }
        /* text box on the opposite side of the arrow */
        const int bw = 290, bh = 48;
        int bx = jump_right ? (int)a.x1 + 8 : (int)a.x2 - 8 - bw;
        int by = jump_up ? (int)a.y2 - 30 - bh - 64 : (int)a.y1 + 8;
        if (!jump_up) by = (int)a.y1 + 8;
        lv_draw_rect_dsc_t rd;
        lv_draw_rect_dsc_init(&rd);
        rd.bg_color = th->panel2;
        rd.bg_opa = LV_OPA_COVER;
        rd.border_color = th->al;
        rd.border_width = 1;
        rd.border_opa = LV_OPA_COVER;
        rd.radius = 5;
        lv_area_t ba = { bx, by, bx + bw - 1, by + bh - 1 };
        lv_draw_rect(layer, &rd, &ba);
        text_at(layer, &nd_ui_15, th->al, LV_TEXT_ALIGN_LEFT, bx + 8, by + 5, bw - 16, s_nav.jump1);
        text_at(layer, &nd_ui_14, th->al, LV_TEXT_ALIGN_LEFT, bx + 8, by + 25, bw - 16, s_nav.jump2);
    }

    /* legend */
    {
        lv_draw_rect_dsc_t rd;
        lv_draw_rect_dsc_init(&rd);
        rd.bg_color = th->panel2;
        rd.bg_opa = LV_OPA_COVER;
        rd.border_color = th->line;
        rd.border_width = 1;
        rd.border_opa = LV_OPA_COVER;
        rd.radius = 6;
        int lx = (int)a.x2 - 160, ly = (int)a.y2 - 62;
        lv_area_t la = { lx, ly, lx + 149, ly + 51 };
        lv_draw_rect(layer, &rd, &la);
        line_solid(layer, th->ok, 3, lx + 12, ly + 18, lx + 42, ly + 18);
        text_at(layer, &nd_ui_15, th->tx, LV_TEXT_ALIGN_LEFT, lx + 50, ly + 9, 96, "GNSS track");
        dash_t ds;
        ds.layer = layer;
        lv_draw_line_dsc_init(&ds.d);
        ds.d.color = th->acc;
        ds.d.width = 2;
        ds.rem = 7.0;
        ds.on = true;
        dash_seg(&ds, lx + 12, ly + 38, lx + 42, ly + 38);
        text_at(layer, &nd_ui_15, th->tx, LV_TEXT_ALIGN_LEFT, lx + 50, ly + 29, 96, "EP track");
    }
#undef SX
#undef SY
    layer->_clip_area = clip_old;
}

/* ---- Widget builders -------------------------------------------------------------- */
static void style_prs_refresh(void)
{
    lv_style_set_bg_color(&s_st_prs, ui_theme()->line);
}

static lv_obj_t *mk_btn(lv_obj_t *parent, int x, int y, int w, int h, const char *txt,
                        lv_event_cb_t cb, intptr_t id, lv_obj_t **lbl_out)
{
    lv_obj_t *b = ui_obj(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_add_style(b, ui_st()->panel2, 0);
    lv_obj_add_style(b, &s_st_prs, LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = ui_label(b, &nd_ui_18, UI_TONE_TX, txt);
    lv_obj_center(l);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)id);
    }
    if (lbl_out) {
        *lbl_out = l;
    }
    return b;
}

static void btn_enable(lv_obj_t *b, lv_obj_t *lbl, bool en, bool danger)
{
    if (en) {
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    } else {
        lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
    }
    ui_set_tone(lbl, !en ? UI_TONE_DIM : danger ? UI_TONE_AL : UI_TONE_TX);
    lv_obj_set_style_border_color(b, (en && danger) ? ui_theme()->al : ui_theme()->line, 0);
}

static void set_badge(bvar_t v, const char *text)
{
    const ui_theme_t *k = ui_theme();
    if ((int)v != s_badge_var) {
        s_badge_var = (int)v;
        lv_color_t bg, bd, tx;
        switch (v) {
        case BV_OK:   bg = k->ok_bg;   bd = k->ok;   tx = k->ok; break;
        case BV_WARN: bg = k->warn_bg; bd = k->warn; tx = k->warn; break;
        case BV_AL:   bg = k->al;      bd = k->al;   tx = lv_color_black(); break;
        default:      bg = k->panel2;  bd = k->line; tx = k->dim; break;
        }
        lv_obj_set_style_bg_color(s_badge, bg, 0);
        lv_obj_set_style_border_color(s_badge, bd, 0);
        lv_obj_set_style_text_color(s_badge_lbl, tx, 0);
    }
    set_txt(s_badge_lbl, text);
}

/* ---- Dialogs ---------------------------------------------------------------------- */
static lv_obj_t *s_scrim;          /* common modal scrim (layer_top) */
enum { DLG_NONE = 0, DLG_MAN, DLG_ACC } s_dlg = DLG_NONE;

static lv_obj_t *modal_open(int w, int h)
{
    s_scrim = ui_obj(lv_layer_top());
    lv_obj_set_size(s_scrim, UI_W, UI_H);
    lv_obj_add_flag(s_scrim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s_scrim, ui_theme()->bg, 0);
    lv_obj_set_style_bg_opa(s_scrim, LV_OPA_80, 0);
    lv_obj_t *d = ui_obj(s_scrim);
    lv_obj_set_size(d, w, h);
    lv_obj_center(d);
    lv_obj_add_style(d, ui_st()->panel, 0);
    return d;
}

/* --- Manual fix --- */
static const double k_acc_nm[4] = { 0.05, 0.1, 0.25, 0.5 };
static const char *const k_acc_txt[4] = { "0.05", "0.1", "0.25", "0.5" };
static const int k_need[2] = { 7, 8 };

static struct {
    char dig[2][9];
    int  len[2];
    bool neg[2];        /* S, W */
    int  focus;
    bool fresh;         /* focused field holds a prefill: first digit replaces it */
    int  acc;
    lv_obj_t *fld[2], *fld_lbl[2], *hemi[2][2], *hemi_lbl[2][2], *acc_b[4], *acc_l[4], *err;
} s_man;

static void man_text(int f, char *out, size_t n)
{
    char p[9];
    for (int i = 0; i < k_need[f]; i++) {
        p[i] = i < s_man.len[f] ? s_man.dig[f][i] : '_';
    }
    p[k_need[f]] = '\0';
    if (f == 0) {
        snprintf(out, n, "%.2s\xC2\xB0 %.2s.%.3s", p, p + 2, p + 4);
    } else {
        snprintf(out, n, "%.3s\xC2\xB0 %.2s.%.3s", p, p + 3, p + 5);
    }
}

static void sel_style(lv_obj_t *b, lv_obj_t *l, bool sel)
{
    const ui_theme_t *k = ui_theme();
    lv_obj_set_style_bg_color(b, sel ? k->acc : k->panel2, 0);
    lv_obj_set_style_text_color(l, sel ? k->bg : k->tx, 0);
}

static void man_refresh(void)
{
    if (s_dlg != DLG_MAN) {
        return;
    }
    const ui_theme_t *k = ui_theme();
    for (int f = 0; f < 2; f++) {
        char b[24];
        man_text(f, b, sizeof b);
        set_txt(s_man.fld_lbl[f], b);
        lv_obj_set_style_border_color(s_man.fld[f], s_man.focus == f ? k->acc : k->line, 0);
        lv_obj_set_style_border_width(s_man.fld[f], s_man.focus == f ? 3 : 1, 0);
        sel_style(s_man.hemi[f][0], s_man.hemi_lbl[f][0], !s_man.neg[f]);
        sel_style(s_man.hemi[f][1], s_man.hemi_lbl[f][1], s_man.neg[f]);
    }
    for (int i = 0; i < 4; i++) {
        sel_style(s_man.acc_b[i], s_man.acc_l[i], s_man.acc == i);
    }
}

static void man_focus(int f)
{
    s_man.focus = f;
    s_man.fresh = s_man.len[f] == k_need[f];
}

static void close_dialog(void)
{
    if (s_scrim) {
        lv_obj_delete_async(s_scrim);
    }
    s_scrim = NULL;
    s_dlg = DLG_NONE;
}

static void man_key_cb(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    int f = s_man.focus;
    if (id <= 9) {
        if (s_man.fresh) {
            s_man.len[f] = 0;
            s_man.fresh = false;
        }
        if (s_man.len[f] < k_need[f]) {
            s_man.dig[f][s_man.len[f]++] = (char)('0' + id);
            if (s_man.len[f] == k_need[f] && f == 0) {
                man_focus(1);
                s_man.fresh = false;
                if (s_man.len[1] == k_need[1]) {
                    s_man.len[1] = 0;
                }
            }
        }
    } else if (id == 10) {   /* Clr */
        s_man.len[f] = 0;
        s_man.fresh = false;
    } else {                  /* Del */
        if (s_man.fresh) {
            s_man.len[f] = 0;
            s_man.fresh = false;
        } else if (s_man.len[f] > 0) {
            s_man.len[f]--;
        }
    }
    if (s_man.err) {
        set_txt(s_man.err, "");
    }
    man_refresh();
}

static void man_field_cb(lv_event_t *e)
{
    man_focus((int)(intptr_t)lv_event_get_user_data(e));
    man_refresh();
}

static void man_hemi_cb(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);   /* f*2 + neg */
    s_man.neg[id >> 1] = (id & 1) != 0;
    man_refresh();
}

static void man_acc_cb(lv_event_t *e)
{
    s_man.acc = (int)(intptr_t)lv_event_get_user_data(e);
    man_refresh();
}

static void cancel_cb(lv_event_t *e)
{
    (void)e;
    close_dialog();
}

static void man_ok_cb(lv_event_t *e)
{
    (void)e;
    if (s_man.len[0] != k_need[0] || s_man.len[1] != k_need[1]) {
        set_txt(s_man.err, "Enter all digits: lat DD MM.mmm, lon DDD MM.mmm");
        return;
    }
    int latd = (s_man.dig[0][0] - '0') * 10 + (s_man.dig[0][1] - '0');
    int latm = atoi((char[]){ s_man.dig[0][2], s_man.dig[0][3], s_man.dig[0][4], s_man.dig[0][5], s_man.dig[0][6], 0 });
    int lond = (s_man.dig[1][0] - '0') * 100 + (s_man.dig[1][1] - '0') * 10 + (s_man.dig[1][2] - '0');
    int lonm = atoi((char[]){ s_man.dig[1][3], s_man.dig[1][4], s_man.dig[1][5], s_man.dig[1][6], s_man.dig[1][7], 0 });
    if (latd > 90 || (latd == 90 && latm != 0) || latm >= 60000) {
        set_txt(s_man.err, "Latitude out of range (max 90\xC2\xB0, minutes < 60)");
        return;
    }
    if (lond > 180 || (lond == 180 && lonm != 0) || lonm >= 60000) {
        set_txt(s_man.err, "Longitude out of range (max 180\xC2\xB0, minutes < 60)");
        return;
    }
    nd_pos_t p;
    p.lat_deg = (latd + latm / 60000.0) * (s_man.neg[0] ? -1.0 : 1.0);
    p.lon_deg = (lond + lonm / 60000.0) * (s_man.neg[1] ? -1.0 : 1.0);
    double acc_m = k_acc_nm[s_man.acc] * ND_NM_TO_M;

    app_lock();
    nd_err_t r = nc_manual_fix(&g_app.nc, p, acc_m, nd_now_ms());
    app_unlock();

    if (r != ND_OK) {
        set_txt(s_man.err, "Manual fix refused (invalid position)");
        return;
    }
    char la[NM_LL_BUF], lo[NM_LL_BUF], m[96];
    nm_format_lat(la, sizeof la, p.lat_deg, NM_LL_DDM);
    nm_format_lon(lo, sizeof lo, p.lon_deg, NM_LL_DDM);
    strip_marks(la);
    strip_marks(lo);
    snprintf(m, sizeof m, "Manual fix set: %s %s, accuracy %s NM", la, lo, k_acc_txt[s_man.acc]);
    set_msg(UI_TONE_OK, m);
    close_dialog();
}

static void man_prefill(int f, double deg, int deg_digits)
{
    long long t = llround(fabs(deg) * 60000.0);
    long long d = t / 60000, rem = t % 60000;
    char b[32];
    snprintf(b, sizeof b, "%0*lld%05lld", deg_digits, d, rem);
    memcpy(s_man.dig[f], b, (size_t)k_need[f]);
    s_man.dig[f][k_need[f]] = '\0';
    s_man.len[f] = k_need[f];
    s_man.neg[f] = deg < 0;
}

static void man_open(lv_event_t *e)
{
    (void)e;
    if (s_dlg != DLG_NONE) {
        return;
    }
    memset(&s_man, 0, sizeof s_man);
    s_man.acc = 1;
    if (s_nav.pos_ok) {
        man_prefill(0, s_nav.plat, 2);
        man_prefill(1, s_nav.plon, 3);
    }
    lv_obj_t *d = modal_open(720, 472);
    s_dlg = DLG_MAN;
    lv_obj_t *tt = ui_label(d, &nd_ui_18, UI_TONE_TX, "Manual fix");
    lv_obj_set_pos(tt, 20, 14);
    lv_obj_t *h = ui_label(d, &nd_ui_14, UI_TONE_DIM, "Enter the known position. The EP restarts from it with the chosen accuracy.");
    lv_obj_set_pos(h, 20, 42);

    static const char *const cap[2] = { "LATITUDE  DD MM.mmm", "LONGITUDE  DDD MM.mmm" };
    static const char *const hl[2][2] = { { "N", "S" }, { "E", "W" } };
    for (int f = 0; f < 2; f++) {
        int y = 74 + f * 94;
        lv_obj_t *c = ui_label(d, &nd_ui_12, UI_TONE_DIM, cap[f]);
        lv_obj_set_pos(c, 20, y);
        s_man.fld[f] = ui_obj(d);
        lv_obj_set_pos(s_man.fld[f], 20, y + 18);
        lv_obj_set_size(s_man.fld[f], 232, 64);
        lv_obj_add_style(s_man.fld[f], ui_st()->panel2, 0);
        lv_obj_add_flag(s_man.fld[f], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_man.fld[f], man_field_cb, LV_EVENT_CLICKED, (void *)(intptr_t)f);
        s_man.fld_lbl[f] = ui_label(s_man.fld[f], &nd_num_34, UI_TONE_TX, "");
        lv_obj_center(s_man.fld_lbl[f]);
        for (int n = 0; n < 2; n++) {
            s_man.hemi[f][n] = mk_btn(d, 260 + n * 70, y + 18, 64, 64, hl[f][n], man_hemi_cb,
                                      f * 2 + n, &s_man.hemi_lbl[f][n]);
        }
    }
    lv_obj_t *ac = ui_label(d, &nd_ui_12, UI_TONE_DIM, "ACCURACY (NM)");
    lv_obj_set_pos(ac, 20, 262);
    for (int i = 0; i < 4; i++) {
        s_man.acc_b[i] = mk_btn(d, 20 + i * 96, 280, 88, 64, k_acc_txt[i], man_acc_cb, i, &s_man.acc_l[i]);
    }
    s_man.err = ui_label(d, &nd_ui_14, UI_TONE_AL, "");
    lv_obj_set_pos(s_man.err, 20, 352);
    lv_obj_set_width(s_man.err, 396);

    static const char *const keys[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "Clr", "0", "Del" };
    static const int kid[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0, 11 };
    for (int i = 0; i < 12; i++) {
        mk_btn(d, 430 + (i % 3) * 92, 92 + (i / 3) * 72, 84, 64, keys[i], man_key_cb, kid[i], NULL);
    }
    mk_btn(d, 20, 392, 200, 64, "Cancel", cancel_cb, 0, NULL);
    lv_obj_t *ok_l;
    lv_obj_t *ok = mk_btn(d, 500, 392, 200, 64, "Confirm fix", man_ok_cb, 0, &ok_l);
    lv_obj_set_style_border_color(ok, ui_theme()->acc, 0);
    ui_set_tone(ok_l, UI_TONE_ACC);
    man_focus(0);
    man_refresh();
}

/* --- Accept GNSS --- */
static lv_obj_t *s_acc_big, *s_acc_sub, *s_acc_why, *s_acc_err;

static void acc_text_refresh(void)
{
    if (s_dlg != DLG_ACC) {
        return;
    }
    char b[96], d[16];
    if (s_nav.st.gnss_ep_ok) {
        ui_fmt_dist_m(d, sizeof d, s_nav.st.gnss_ep_dist_m);
        snprintf(b, sizeof b, "GNSS is %s %s from EP", d, ui_unit_dist());
        set_txt(s_acc_big, b);
        int brg = (((int)lroundf((float)(s_nav.st.gnss_ep_brg * 180.0 / ND_PI)) % 360) + 360) % 360;
        char u[16];
        ui_fmt_dist_m(u, sizeof u, s_nav.st.r_m);
        snprintf(b, sizeof b, "Bearing %03d\xC2\xB0 from EP  \xC2\xB7  EP uncertainty \xC2\xB1%s %s", brg, u, ui_unit_dist());
        set_txt(s_acc_sub, b);
    } else {
        set_txt(s_acc_big, "GNSS distance unknown");
        set_txt(s_acc_sub, "");
    }
    snprintf(b, sizeof b, "Rejected by: %s", s_nav.reason[0] ? s_nav.reason : "(none)");
    set_txt(s_acc_why, b);
}

static void acc_ok_cb(lv_event_t *e)
{
    (void)e;
    app_lock();
    nd_err_t r = nc_accept_gnss(&g_app.nc, nd_now_ms());
    app_unlock();
    if (r != ND_OK) {
        set_txt(s_acc_err, r == ND_ERR_STATE ? "Cannot accept: no fresh GNSS fix or start-up not finished"
                                             : "Accept refused");
        return;
    }
    set_msg(UI_TONE_WARN, "GNSS accepted: EP re-anchored on the GNSS position");
    close_dialog();
}

static void acc_open(lv_event_t *e)
{
    (void)e;
    if (s_dlg != DLG_NONE || !is_ep_mode(s_nav.st.state)) {
        return;
    }
    lv_obj_t *d = modal_open(560, 336);
    s_dlg = DLG_ACC;
    lv_obj_t *t = ui_label(d, &nd_ui_18, UI_TONE_TX, "Accept GNSS position?");
    lv_obj_set_pos(t, 20, 14);
    s_acc_big = ui_label(d, &nd_num_34, UI_TONE_AL, "");
    lv_obj_set_pos(s_acc_big, 20, 46);
    s_acc_sub = ui_label(d, &nd_ui_15, UI_TONE_TX, "");
    lv_obj_set_pos(s_acc_sub, 20, 90);
    s_acc_why = ui_label(d, &nd_ui_15, UI_TONE_DIM, "");
    lv_obj_set_pos(s_acc_why, 20, 114);
    lv_obj_set_width(s_acc_why, 520);
    lv_obj_t *w = ui_label(d, &nd_ui_15, UI_TONE_WARN,
                           "Accepting trusts this GNSS fix and re-anchors the EP on it. If GNSS is being "
                           "jammed or spoofed your position will be wrong. If you know where you are, "
                           "use Manual fix instead.");
    lv_obj_set_pos(w, 20, 148);
    lv_obj_set_width(w, 520);
    lv_label_set_long_mode(w, LV_LABEL_LONG_WRAP);
    s_acc_err = ui_label(d, &nd_ui_14, UI_TONE_AL, "");
    lv_obj_set_pos(s_acc_err, 20, 216);
    lv_obj_set_width(s_acc_err, 520);
    mk_btn(d, 20, 252, 240, 64, "Cancel", cancel_cb, 0, NULL);
    lv_obj_t *ok_l;
    lv_obj_t *ok = mk_btn(d, 300, 252, 240, 64, "Accept GNSS", acc_ok_cb, 0, &ok_l);
    lv_obj_set_style_border_color(ok, ui_theme()->al, 0);
    ui_set_tone(ok_l, UI_TONE_AL);
    acc_text_refresh();
}

static void leg_cb(lv_event_t *e)
{
    (void)e;
    app_lock();
    nd_err_t r = nc_start_dr_leg(&g_app.nc, nd_now_ms());
    app_unlock();
    if (r == ND_OK) {
        set_msg(UI_TONE_OK, "DR leg started from the current GNSS fix");
    } else {
        set_msg(UI_TONE_WARN, "DR leg not started: needs TRUSTED GNSS and a valid heading");
    }
}

/* ---- Page ------------------------------------------------------------------------- */
static lv_obj_t *kv(lv_obj_t *panel, int col, int row, const char *key, lv_obj_t **key_out)
{
    const int cw = (COL_W - 28 - 24) / 2;
    int x = 14 + col * (cw + 24), y = 8 + row * 54;
    lv_obj_t *k = ui_label(panel, &nd_ui_12, UI_TONE_DIM, key);
    lv_obj_add_style(k, ui_st()->lbl, 0);
    lv_obj_set_pos(k, x, y);
    lv_obj_t *v = ui_label(panel, &nd_num_34, UI_TONE_TX, UI_NODATA);
    lv_obj_set_pos(v, x, y + 16);
    lv_obj_set_width(v, cw);
    if (key_out) {
        *key_out = k;
    }
    return v;
}

static void nav_create(lv_obj_t *parent)
{
    if (!s_st_init) {
        lv_style_init(&s_st_prs);
        s_st_init = true;
    }
    style_prs_refresh();

    /* position panel */
    lv_obj_t *pp = ui_obj(parent);
    lv_obj_set_pos(pp, 0, 0);
    lv_obj_set_size(pp, COL_W, POS_H);
    lv_obj_add_style(pp, ui_st()->panel, 0);
    s_lbl_pos_title = ui_label(pp, &nd_ui_12, UI_TONE_DIM, "POSITION");
    lv_obj_add_style(s_lbl_pos_title, ui_st()->lbl, 0);
    lv_obj_set_pos(s_lbl_pos_title, 14, 12);

    s_badge = ui_obj(pp);
    lv_obj_set_size(s_badge, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(s_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_badge, 1, 0);
    lv_obj_set_style_radius(s_badge, 5, 0);
    lv_obj_set_style_pad_hor(s_badge, 10, 0);
    lv_obj_set_style_pad_ver(s_badge, 4, 0);
    lv_obj_align(s_badge, LV_ALIGN_TOP_RIGHT, -10, 6);
    s_badge_lbl = lv_label_create(s_badge);
    lv_obj_set_style_text_font(s_badge_lbl, &nd_ui_14, 0);
    lv_obj_set_style_text_letter_space(s_badge_lbl, 1, 0);
    lv_label_set_text(s_badge_lbl, UI_NODATA);
    set_badge(BV_NONE, UI_NODATA);

    s_pos_txt = ui_label(pp, &nd_num_52, UI_TONE_TX, UI_NODATA "\n" UI_NODATA);
    lv_obj_set_pos(s_pos_txt, 14, 32);
    s_detail = ui_label(pp, &nd_ui_14, UI_TONE_DIM, "");
    lv_obj_set_pos(s_detail, 14, 132);
    lv_obj_set_width(s_detail, COL_W - 28);
    lv_label_set_long_mode(s_detail, LV_LABEL_LONG_WRAP);

    /* integrity panel */
    lv_obj_t *ip = ui_obj(parent);
    lv_obj_set_pos(ip, 0, INT_Y);
    lv_obj_set_size(ip, COL_W, INT_H);
    lv_obj_add_style(ip, ui_st()->panel, 0);
    s_v_state = kv(ip, 0, 0, "INTEGRITY", NULL);
    s_v_dist  = kv(ip, 0, 1, "GNSS - EP", NULL);
    s_v_unc   = kv(ip, 0, 2, "EP UNCERTAINTY \xC2\xB1", NULL);
    s_v_set   = kv(ip, 1, 0, "CURRENT SET", &s_k_set);
    s_v_drift = kv(ip, 1, 1, "DRIFT", NULL);
    s_v_leg   = kv(ip, 1, 2, "DR LEG ERROR", &s_k_leg);

    s_msg = ui_label(parent, &nd_ui_15, UI_TONE_DIM, "");
    lv_obj_set_pos(s_msg, 4, MSG_Y);
    lv_obj_set_width(s_msg, COL_W - 8);
    lv_label_set_long_mode(s_msg, LV_LABEL_LONG_WRAP);

    const int bw = (COL_W - 20) / 3;
    s_btn_leg = mk_btn(parent, 0, BTN_Y, bw, BTN_H, "Start DR leg", leg_cb, 0, &s_btn_leg_lbl);
    s_btn_man = mk_btn(parent, bw + 10, BTN_Y, bw, BTN_H, "Manual fix\xE2\x80\xA6", man_open, 0, NULL);
    s_btn_acc = mk_btn(parent, 2 * (bw + 10), BTN_Y, bw, BTN_H, "Accept GNSS\xE2\x80\xA6", acc_open, 0, &s_btn_acc_lbl);
    btn_enable(s_btn_leg, s_btn_leg_lbl, false, false);
    btn_enable(s_btn_acc, s_btn_acc_lbl, false, true);

    /* plot */
    lv_obj_t *pl = ui_obj(parent);
    lv_obj_set_pos(pl, COL_W + COL_GAP, 0);
    lv_obj_set_size(pl, COL_W, PAGE_H);
    lv_obj_add_style(pl, ui_st()->panel, 0);
    s_plot = ui_obj(pl);
    lv_obj_set_pos(s_plot, (COL_W - PLOT_W) / 2, (PAGE_H - PLOT_H) / 2);
    lv_obj_set_size(s_plot, PLOT_W, PLOT_H);
    lv_obj_add_event_cb(s_plot, plot_draw, LV_EVENT_DRAW_MAIN, NULL);

    lv_timer_create(sample_tracks, TRK_DT_MS, NULL);
    sample_tracks(NULL);
}

static void nav_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    nc_status_t st;
    nc_leg_info_t leg;
    double med;
    app_lock();
    nc_get_status(&g_app.nc, &st);
    nc_get_dr_leg(&g_app.nc, &leg);
    med = nc_leg_median_pct(&g_app.nc);
    app_unlock();

    s_nav.st = st;
    s_nav.ep_mode = is_ep_mode(st.state);
    double v, la, lo;
    s_nav.hdg_ok = ui_get(snap, ND_F_HDG_TRUE, now, &v);
    s_nav.hdg = v;
    s_nav.gnss_ok = ui_get(snap, ND_F_GNSS_LAT, now, &la) && ui_get(snap, ND_F_GNSS_LON, now, &lo);
    if (s_nav.gnss_ok) {
        s_nav.glat = la;
        s_nav.glon = lo;
    }

    char b[200], a1[40], a2[40], nb[96];
    const ui_units_t *u = ui_units();
    reasons(st.bits, s_nav.reason, sizeof s_nav.reason);

    /* ---- position + badge ---- */
    bool dim_pos = false;
    const char *title = "POSITION";
    double plat = NAN, plon = NAN;
    switch (st.state) {
    case ND_INTEGRITY_TRUSTED:
    case ND_INTEGRITY_SUSPECT:
    case ND_INTEGRITY_UNKNOWN:
        if (!ui_get(snap, ND_F_BEST_LAT, now, &plat) || !ui_get(snap, ND_F_BEST_LON, now, &plon)) {
            if (s_nav.gnss_ok) { plat = s_nav.glat; plon = s_nav.glon; } else { plat = plon = NAN; }
        }
        break;
    default:   /* EP mode / EP invalid */
        title = "ESTIMATED POSITION (EP)";
        if (st.ep_valid) { plat = st.ep.lat_deg; plon = st.ep.lon_deg; }
        dim_pos = st.state == ND_INTEGRITY_EP_INVALID;
        break;
    }
    s_nav.pos_ok = !isnan(plat);
    s_nav.plat = plat;
    s_nav.plon = plon;
    set_txt(s_lbl_pos_title, title);
    if (s_nav.pos_ok) {
        nm_format_lat(a1, sizeof a1, plat, (nm_ll_fmt_t)u->coord);
        nm_format_lon(a2, sizeof a2, plon, (nm_ll_fmt_t)u->coord);
        strip_marks(a1);
        strip_marks(a2);
        snprintf(nb, sizeof nb, "%s\n%s", a1, a2);
    } else {
        snprintf(nb, sizeof nb, UI_NODATA "\n" UI_NODATA);
    }
    set_txt(s_pos_txt, nb);
    ui_set_tone(s_pos_txt, (dim_pos || !s_nav.pos_ok) ? UI_TONE_DIM : UI_TONE_TX);

    switch (st.state) {
    case ND_INTEGRITY_TRUSTED: set_badge(BV_OK, "GPS \xC2\xB7 trusted"); break;
    case ND_INTEGRITY_SUSPECT: set_badge(BV_WARN, "GPS?"); break;
    case ND_INTEGRITY_REJECTED:
    case ND_INTEGRITY_LOST: {
        nd_utc_ms_t utc = ui_utc();
        if (utc > 0 && st.ep_mode_since != 0 && now >= st.ep_mode_since) {
            long long t = (long long)(utc / 1000) - (long long)((now - st.ep_mode_since) / 1000);
            long long sod = ((t % 86400) + 86400) % 86400;
            snprintf(b, sizeof b, "EP \xC2\xB7 since %02d:%02d UTC", (int)(sod / 3600), (int)(sod % 3600 / 60));
        } else if (st.ep_mode_since != 0 && now >= st.ep_mode_since) {
            char h[16];
            ui_fmt_hms(h, sizeof h, (double)(now - st.ep_mode_since) / 1000.0);
            snprintf(b, sizeof b, "EP \xC2\xB7 %s ago", h);
        } else {
            snprintf(b, sizeof b, "EP");
        }
        set_badge(BV_AL, b);
        break;
    }
    case ND_INTEGRITY_EP_INVALID: set_badge(BV_AL, "EP INVALID"); break;
    default: set_badge(BV_NONE, UI_NODATA); break;
    }

    /* ---- detail line ---- */
    {
        double sats = 0, hdop = 0, fix = 0;
        bool h_ok = ui_get(snap, ND_F_GNSS_HDOP, now, &hdop);
        bool s_ok = ui_get(snap, ND_F_GNSS_SATS, now, &sats);
        bool f_ok = ui_get(snap, ND_F_GNSS_FIX_TYPE, now, &fix);
        char fx[24] = "", sa[16] = "", hd[20] = "", age[24] = "", src[24] = "", hs[56] = "";
        if (f_ok) snprintf(fx, sizeof fx, "%s", fix_name((int)fix));
        if (s_ok) snprintf(sa, sizeof sa, "%d sats", (int)sats);
        if (h_ok) snprintf(hd, sizeof hd, "HDOP %.1f", hdop);
        const nd_value_t *gv = &snap->f[ND_F_GNSS_LAT];
        if (gv->t != 0 && now >= gv->t) {
            snprintf(age, sizeof age, "fix age %.1f s", (double)(now - gv->t) / 1000.0);
            src_name(gv->src, src, sizeof src);
        }
        if (st.flags & NC_FL_HDG_LOST) {
            snprintf(hs, sizeof hs, "heading LOST");
        } else {
            const nd_value_t *hv = ui_get(snap, ND_F_HDG_MAG, now, NULL) ? &snap->f[ND_F_HDG_MAG]
                                 : ui_get(snap, ND_F_HDG_TRUE_SENSOR, now, NULL) ? &snap->f[ND_F_HDG_TRUE_SENSOR] : NULL;
            if (hv) {
                char sn[20];
                src_name(hv->src, sn, sizeof sn);
                snprintf(hs, sizeof hs, "heading %s (%s)%s", sn, hv == &snap->f[ND_F_HDG_MAG] ? "magnetic" : "true",
                         (st.flags & NC_FL_HDG_HOLD) ? " HOLD" : "");
            } else {
                snprintf(hs, sizeof hs, "heading ---");
            }
        }
        size_t n = 0;
        b[0] = '\0';
#define ADD(...) do { if (n < sizeof b) { int w_ = snprintf(b + n, sizeof b - n, __VA_ARGS__); if (w_ > 0) n += (size_t)w_; } } while (0)
        if (s_nav.ep_mode) {
            if (s_nav.gnss_ok) {
                char l1[NM_LL_BUF], l2[NM_LL_BUF];
                nm_format_lat(l1, sizeof l1, s_nav.glat, (nm_ll_fmt_t)u->coord);
                nm_format_lon(l2, sizeof l2, s_nav.glon, (nm_ll_fmt_t)u->coord);
                ADD("GNSS (rejected) %s %s", l1, l2);
                if (fx[0]) ADD(" \xC2\xB7 %s", fx);
                if (sa[0]) ADD(" \xC2\xB7 %s", sa);
                ADD("\nReason: %s", s_nav.reason[0] ? s_nav.reason : "no data");
                if (st.flags & NC_FL_GNSS_OUTSIDE_R) ADD(" (GNSS back, outside EP radius)");
            } else {
                ADD("GNSS: no data \xC2\xB7 EP running on log and heading");
            }
            ADD(" \xC2\xB7 %s", hs);
        } else if (s_nav.gnss_ok || fx[0]) {
            const char *sep = "";
            if (fx[0]) { ADD("%s%s", sep, fx); sep = " \xC2\xB7 "; }
            if (sa[0]) { ADD("%s%s", sep, sa); sep = " \xC2\xB7 "; }
            if (hd[0]) { ADD("%s%s", sep, hd); sep = " \xC2\xB7 "; }
            if (age[0]) { ADD("%s%s", sep, age); sep = " \xC2\xB7 "; }
            if (src[0]) { ADD("%ssource %s", sep, src); sep = " \xC2\xB7 "; }
            ADD("%s%s", sep, hs);
            if (st.state == ND_INTEGRITY_SUSPECT && s_nav.reason[0]) ADD("\nSuspect: %s", s_nav.reason);
        } else {
            ADD("GNSS: no data \xC2\xB7 %s", hs);
        }
#undef ADD
        set_txt(s_detail, b);
        ui_set_tone(s_detail, s_nav.ep_mode ? UI_TONE_AL : UI_TONE_DIM);
    }

    /* ---- integrity panel ---- */
    set_txt(s_v_state, nc_state_name(st.state));
    ui_set_tone(s_v_state, state_tone(st.state));
    if (st.gnss_ep_ok) {
        ui_fmt_dist_m(a1, sizeof a1, st.gnss_ep_dist_m);
        snprintf(b, sizeof b, "%s %s", a1, ui_unit_dist());
    } else {
        snprintf(b, sizeof b, UI_NODATA);
    }
    set_txt(s_v_dist, b);
    ui_set_tone(s_v_dist, st.state == ND_INTEGRITY_SUSPECT ? UI_TONE_WARN :
                s_nav.ep_mode ? UI_TONE_AL : UI_TONE_TX);
    if (st.ep_valid && st.state != ND_INTEGRITY_EP_INVALID) {
        ui_fmt_dist_m(a1, sizeof a1, st.r_m);
        snprintf(b, sizeof b, "%s %s", a1, ui_unit_dist());
    } else {
        snprintf(b, sizeof b, UI_NODATA);
    }
    set_txt(s_v_unc, b);

    if (ui_fmt_angle(a1, sizeof a1, snap, ND_F_CURRENT_SET, now)) {
        snprintf(b, sizeof b, "%s\xC2\xB0T", a1);
    } else {
        snprintf(b, sizeof b, UI_NODATA);
    }
    set_txt(s_v_set, b);
    set_txt(s_k_set, (st.flags & NC_FL_CUR_LOW_CONF) ? "CURRENT SET (LOW CONFIDENCE)" : "CURRENT SET");
    if (ui_fmt_speed(a1, sizeof a1, snap, ND_F_CURRENT_DRIFT, now)) {
        snprintf(b, sizeof b, "%s %s", a1, ui_unit_speed());
    } else {
        snprintf(b, sizeof b, UI_NODATA);
    }
    set_txt(s_v_drift, b);

    if (leg.active && isfinite(leg.ep_err_pct)) {
        snprintf(b, sizeof b, "%.1f %%", leg.ep_err_pct);
        set_txt(s_k_leg, "DR LEG ERROR");
    } else if (isfinite(med)) {
        snprintf(b, sizeof b, "%.1f %%", med);
        set_txt(s_k_leg, "DR LEG ERROR (MEDIAN)");
    } else {
        snprintf(b, sizeof b, UI_NODATA);
        set_txt(s_k_leg, "DR LEG ERROR");
    }
    set_txt(s_v_leg, b);

    /* ---- jump text for the plot and the dialog ---- */
    if (s_nav.ep_mode && st.gnss_ep_ok) {
        ui_fmt_dist_m(a1, sizeof a1, st.gnss_ep_dist_m);
        int brg = (int)lroundf((float)(st.gnss_ep_brg * 180.0 / ND_PI));
        brg = ((brg % 360) + 360) % 360;
        snprintf(s_nav.jump1, sizeof s_nav.jump1, "GNSS jumped %s %s, bearing %03d\xC2\xB0", a1, ui_unit_dist(), brg);
        snprintf(s_nav.jump2, sizeof s_nav.jump2, "rejected (%s)", s_nav.reason[0] ? s_nav.reason : "?");
    } else {
        s_nav.jump1[0] = '\0';
        s_nav.jump2[0] = '\0';
    }

    /* ---- message / leg line ---- */
    if (now < s_msg_until) {
        set_txt(s_msg, s_msg_txt);
        ui_set_tone(s_msg, s_msg_tone);
    } else if (leg.active) {
        char h[16], d[16];
        ui_fmt_hms(h, sizeof h, leg.dur_s);
        ui_fmt_dist_m(d, sizeof d, leg.drun_m);
        snprintf(b, sizeof b, "DR leg running %s h%s \xC2\xB7 run %s %s", h, leg.manual ? " (from manual fix)" : "", d, ui_unit_dist());
        set_txt(s_msg, b);
        ui_set_tone(s_msg, UI_TONE_DIM);
    } else {
        set_txt(s_msg, s_nav.ep_mode ? "EP mode: position is dead reckoning. Accept GNSS only if you trust it."
                                     : "No DR leg running");
        ui_set_tone(s_msg, s_nav.ep_mode ? UI_TONE_AL : UI_TONE_DIM);
    }

    /* ---- buttons ---- */
    btn_enable(s_btn_leg, s_btn_leg_lbl, st.state == ND_INTEGRITY_TRUSTED, false);
    btn_enable(s_btn_acc, s_btn_acc_lbl, s_nav.ep_mode, true);

    /* dialog upkeep */
    if (s_dlg == DLG_ACC) {
        if (!s_nav.ep_mode) {
            close_dialog();
            set_msg(UI_TONE_OK, "GNSS recovered: no need to accept");
        } else {
            acc_text_refresh();
        }
    }

    if (s_plot) {
        lv_obj_invalidate(s_plot);
    }
}

static void nav_on_hide(void)
{
    if (s_dlg != DLG_NONE) {
        close_dialog();
    }
}

static void nav_on_theme(void)
{
    style_prs_refresh();
    s_badge_var = -1;
    if (s_plot) {
        lv_obj_invalidate(s_plot);
    }
    if (s_scrim) {
        lv_obj_set_style_bg_color(s_scrim, ui_theme()->bg, 0);
    }
    man_refresh();
}

const ui_page_t ui_page_nav = {
    .name = "Nav",
    .create = nav_create,
    .update = nav_update,
    .on_hide = nav_on_hide,
    .on_theme = nav_on_theme,
    .update_ms = 1000,
    .eager = true,       /* the 10 s track timer must run from power-on: the plot is most
                            needed right after a jamming event, maybe before anyone opened Nav */
};
