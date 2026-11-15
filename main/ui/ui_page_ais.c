/**
 * @file ui_page_ais.c
 * @brief AIS page (T34): target list sorted by risk (8 rows, scrollable), radar plot
 *        (north-up / heading-up, 0.5..12 NM), harbour mode toggle, target detail card.
 *
 * Locking
 *   - page callbacks and LVGL event callbacks run with ui_lock held (not taken here).
 *   - AIS is only touched inside one short app_lock() section per update: the counts
 *     and up to AIS_MAX_TARGETS targets are copied into page-owned PSRAM storage, then
 *     the lock is released before any LVGL call. The harbour toggle takes app_lock()
 *     for two calls only. Order: ui_lock -> app_lock (allowed). n2k_bus_lock() never.
 *   - Own ship (heading, SOG, COG) comes from the bd snapshot passed to update().
 *
 * Memory: target copy 300 x ais_target_t and the sort index (600 B) in PSRAM. No canvas.
 * The radar is one plain object with a LV_EVENT_DRAW_MAIN custom draw. The list is 8 fixed
 * rows (labels), scrolled by Up/Down buttons and swipes, not one widget per target.
 */
#include "esp_attr.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "nd_port.h"
#include "ui.h"
#include "src/misc/lv_area_private.h"

/* ---- Geometry (page inner area is 1000 x 464) ------------------------------------- */
#define PAGE_W        1000
#define BTN_H         44
#define STAT_Y        52
#define PANEL_Y       84
#define PANEL_H       380
#define HDR_H         24
#define ROW_H         44
#define LIST_N        8
#define TBL_W         936
#define SCR_X         940
#define SCR_W         56
#define RAD_PX        165          /* outer ring radius on the plot */
#define RAD_CX        (PAGE_W / 2)
#define RAD_CY        (PANEL_H / 2)
#define NAME_PLOT_CH  12
#define VEC_S         360.0        /* 6 min COG vectors */
#define HIT_PX        22.0

#define EMDASH        "\xE2\x80\x94"
#define MIDDOT        "\xC2\xB7"
#define DEGSIGN       "\xC2\xB0"

/* ---- Targets: page-owned copy, PSRAM ------------------------------------------------ */
static EXT_RAM_BSS_ATTR ais_target_t s_tg[AIS_MAX_TARGETS];
static EXT_RAM_BSS_ATTR uint16_t    s_slot[AIS_MAX_TARGETS];

/* ---- State cached by update() for paint, the draw callback and the dialog -------- */
static struct {
    bool   hdg_ok, vel_ok;
    double hdg, sog, cog;          /* rad, m/s, rad (own ship, from the snapshot) */
} s_own;

static struct {
    uint32_t    total, within8, harb_min, n;
    bool        ep, own_ok, harbour;
    nd_time_ms_t now;
} s_st;

enum { VIEW_LIST = 0, VIEW_PLOT = 1 };
static const double k_rng_nm[6] = { 0.5, 1.0, 2.0, 4.0, 8.0, 12.0 };
static const char *const k_rng_txt[6] = { "0.5", "1", "2", "4", "8", "12" };
#define RNG_DEFAULT 4                       /* 8 NM */

static struct {
    int  view;
    int  rng;
    bool hup;
    uint32_t scroll;                        /* first list row shown */
} s_ui;

/* Pill / colour kinds. */
typedef enum { PL_NONE = 0, PL_DANGER, PL_WARN, PL_POS, PL_SART, PL_PROX } pill_t;
typedef enum { KC_NONE = 0, KC_WARN, KC_AL, KC_DIM } kc_t;

/* ---- Widgets ---------------------------------------------------------------------- */
typedef struct {
    lv_obj_t *row, *stripe, *name, *info, *pill, *pill_lbl, *val[6];
    uint32_t  sig;
} row_t;

static lv_obj_t *s_btn_list, *s_btn_plot, *s_lbl_list, *s_lbl_plot;
static lv_obj_t *s_btn_rng[6], *s_lbl_rng[6];
static lv_obj_t *s_btn_nup, *s_lbl_nup, *s_btn_hup, *s_lbl_hup;
static lv_obj_t *s_btn_harb, *s_lbl_harb;
static lv_obj_t *s_status, *s_ep_note;
static lv_obj_t *s_panel, *s_list, *s_plot, *s_empty, *s_lbl_page;
static lv_obj_t *s_hdr[7];
static row_t     s_row[LIST_N];
static lv_style_t s_st_prs;
static bool       s_st_init;

/* detail card (modal on lv_layer_top) */
static struct {
    bool       open;
    uint32_t   mmsi;
    lv_obj_t  *scrim, *title, *left, *right;
} s_det;
static EXT_RAM_BSS_ATTR char s_det_l[512], s_det_r[800];   /* PSRAM, internal RAM is scarce */

/* ---- Small helpers ---------------------------------------------------------------- */
static void set_txt(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static void cat(char *b, size_t n, const char *s)
{
    size_t l = strlen(b);
    if (l + 1 < n) {
        snprintf(b + l, n - l, "%s", s);
    }
}

static int deg360(double rad)
{
    int d = (int)lround(ND_RAD2DEG(rad)) % 360;
    return d < 0 ? d + 360 : d;
}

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

static void sel_style(lv_obj_t *b, lv_obj_t *l, bool sel)
{
    const ui_theme_t *k = ui_theme();
    lv_obj_set_style_bg_color(b, sel ? k->acc : k->panel2, 0);
    lv_obj_set_style_text_color(l, sel ? k->bg : k->tx, 0);
}

/** Selected states of the segmented and range/orientation buttons, and their visibility. */
static void ctrl_refresh(void)
{
    const bool plot = s_ui.view == VIEW_PLOT;
    sel_style(s_btn_list, s_lbl_list, !plot);
    sel_style(s_btn_plot, s_lbl_plot, plot);
    for (int i = 0; i < 6; i++) {
        sel_style(s_btn_rng[i], s_lbl_rng[i], s_ui.rng == i);
        if (plot) {
            lv_obj_remove_flag(s_btn_rng[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_btn_rng[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    sel_style(s_btn_nup, s_lbl_nup, !s_ui.hup);
    sel_style(s_btn_hup, s_lbl_hup, s_ui.hup);
    if (plot) {
        lv_obj_remove_flag(s_btn_nup, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_btn_hup, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_plot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_btn_nup, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_btn_hup, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_plot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    }
}

/** Heading-up only when the heading is known; otherwise north-up. */
static bool hup_eff(void)
{
    return s_ui.hup && s_own.hdg_ok;
}

/** Unit vector (or any east/north vector, metres) -> screen offset in px-units, y down. */
static void to_scr(double e, double n, double *dx, double *dy)
{
    double h = hup_eff() ? s_own.hdg : 0.0;
    double sh = sin(h), ch = cos(h);
    *dx = e * ch - n * sh;
    *dy = -(e * sh + n * ch);
}

/* ---- Target text --------------------------------------------------------------------- */
static void fill_name(const ais_target_t *t, char *b, size_t n)
{
    if (t->name[0]) {
        snprintf(b, n, "%s", t->name);
    } else {
        snprintf(b, n, "%lu", (unsigned long)t->mmsi);
    }
}

static const char *ship_type_name(unsigned c)
{
    if (c == 30) return "Fishing";
    if (c == 31 || c == 32 || c == 52) return "Tug";
    if (c == 36) return "Sailing";
    if (c == 37) return "Pleasure";
    if (c == 50) return "Pilot";
    if (c == 51) return "SAR";
    if (c == 55) return "Police";
    if (c >= 60 && c <= 69) return "Passenger";
    if (c >= 70 && c <= 79) return "Cargo";
    if (c >= 80 && c <= 89) return "Tanker";
    return "Other";
}

static const char *class_name(const ais_target_t *t)
{
    switch (t->cls) {
    case N2K_AIS_CLASS_A:    return "A";
    case N2K_AIS_CLASS_B:    return "B";
    case N2K_AIS_CLASS_ATON: return "AtoN";
    case N2K_AIS_CLASS_BASE: return "Base";
    default:                 return "?";
    }
}

static const char *nav_name(unsigned s)
{
    static const char *const k[] = {
        "under way (engine)", "at anchor", "not under command", "restricted manoeuvr.",
        "constrained by draught", "moored", "aground", "fishing", "under way (sail)",
    };
    if (s < sizeof k / sizeof k[0]) return k[s];
    return s == 14 ? "AIS-SART" : "other";
}

static void info_text(const ais_target_t *t, char *b, size_t n)
{
    snprintf(b, n, "%lu " MIDDOT " %s", (unsigned long)t->mmsi, class_name(t));
    if (t->cls != N2K_AIS_CLASS_ATON && t->ship_type_valid) {
        cat(b, n, " " MIDDOT " ");
        cat(b, n, ship_type_name(t->ship_type));
    }
    if (isfinite(t->length_m)) {
        char l[24];
        snprintf(l, sizeof l, " " MIDDOT " %.0f m", (double)t->length_m);
        cat(b, n, l);
    }
}

static void f_range(const ais_target_t *t, char *b, size_t n)
{
    if (isfinite(t->range_m)) {
        ui_fmt_dist_m(b, n, (double)t->range_m);
    } else {
        snprintf(b, n, "%s", UI_NODATA);
    }
}

static void f_brg(const ais_target_t *t, char *b, size_t n)
{
    if (isfinite(t->bearing_rad)) {
        snprintf(b, n, "%03d", deg360((double)t->bearing_rad));
    } else {
        snprintf(b, n, "%s", UI_NODATA);
    }
}

static void f_cpa(const ais_target_t *t, char *b, size_t n)
{
    if (!t->cpa_valid) {
        snprintf(b, n, "%s", EMDASH);           /* diverging / parallel (F-AIS-4) */
    } else if (isfinite(t->cpa_m)) {
        ui_fmt_dist_m(b, n, (double)t->cpa_m);
    } else {
        snprintf(b, n, "%s", UI_NODATA);
    }
}

static void f_tcpa(const ais_target_t *t, char *b, size_t n)
{
    if (t->cpa_valid && isfinite(t->tcpa_s)) {
        snprintf(b, n, "%.1f", (double)t->tcpa_s / 60.0);
    } else {
        snprintf(b, n, "%s", EMDASH);
    }
}

static void f_cog(const ais_target_t *t, char *b, size_t n)
{
    if (isfinite(t->cog_rad)) {
        snprintf(b, n, "%03d", deg360((double)t->cog_rad));
    } else {
        snprintf(b, n, "%s", UI_NODATA);
    }
}

/** Pill for the risk level. POS? (6.8) replaces the risk: such targets have no risk level. */
static pill_t pill_of(const ais_target_t *t)
{
    if (t->pos_suspect) {
        return PL_POS;
    }
    switch (t->risk) {
    case AIS_RISK_SART:      return PL_SART;
    case AIS_RISK_DANGER:    return PL_DANGER;
    case AIS_RISK_PROXIMITY: return PL_PROX;
    case AIS_RISK_WARNING:   return PL_WARN;
    default:                 return PL_NONE;
    }
}

static const char *pill_text(pill_t p)
{
    switch (p) {
    case PL_DANGER: return "DANGER";
    case PL_WARN:   return "WARN";
    case PL_POS:    return "POS?";
    case PL_SART:   return "SART";
    case PL_PROX:   return "PROX";
    default:        return "";
    }
}

static kc_t kc_of(pill_t p)
{
    switch (p) {
    case PL_DANGER: case PL_SART: case PL_PROX: return KC_AL;
    case PL_WARN:   return KC_WARN;
    case PL_POS:    return KC_DIM;
    default:        return KC_NONE;
    }
}

static lv_color_t kc_color(kc_t kc, const ui_theme_t *th)
{
    switch (kc) {
    case KC_AL:   return th->al;
    case KC_WARN: return th->warn;
    default:      return th->dim;
    }
}

/* ---- List ----------------------------------------------------------------------------- */
static void row_fill(row_t *r, const ais_target_t *t, const ui_theme_t *th)
{
    char b[72];
    const pill_t p = pill_of(t);
    const kc_t kc = kc_of(p);
    const bool dim = t->lost || t->pos_suspect;
    const bool alarm = kc == KC_AL;
    const bool warn = kc == KC_WARN;

    fill_name(t, b, sizeof b);
    set_txt(r->name, b);
    ui_set_tone(r->name, dim ? UI_TONE_DIM : UI_TONE_TX);
    info_text(t, b, sizeof b);
    set_txt(r->info, b);
    ui_set_tone(r->info, UI_TONE_DIM);

    f_range(t, b, sizeof b);     set_txt(r->val[0], b);
    f_brg(t, b, sizeof b);       set_txt(r->val[1], b);
    f_cpa(t, b, sizeof b);       set_txt(r->val[2], b);
    f_tcpa(t, b, sizeof b);      set_txt(r->val[3], b);
    ui_fmt_speed_ms(b, sizeof b, isfinite(t->sog_mps) ? (double)t->sog_mps : NAN);
    set_txt(r->val[4], b);
    f_cog(t, b, sizeof b);       set_txt(r->val[5], b);

    const ui_tone_t vt = dim ? UI_TONE_DIM : UI_TONE_TX;
    for (int i = 0; i < 6; i++) {
        ui_set_tone(r->val[i], i == 2 ? (dim ? UI_TONE_DIM : alarm ? UI_TONE_AL : warn ? UI_TONE_WARN : UI_TONE_TX) : vt);
    }

    /* pill: text is set every time, colours only when the signature changes */
    const char *ptxt = pill_text(p);
    if (p == PL_NONE) {
        lv_obj_add_flag(r->pill, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(r->pill, LV_OBJ_FLAG_HIDDEN);
        set_txt(r->pill_lbl, ptxt);
    }

    /* stripe shows the level; lost targets without a level get a dim stripe */
    if (kc == KC_NONE && !t->lost) {
        lv_obj_add_flag(r->stripe, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(r->stripe, LV_OBJ_FLAG_HIDDEN);
    }

    const uint32_t sig = (uint32_t)p | ((uint32_t)kc << 4) | (dim ? 1u << 8 : 0u) |
                         ((uint32_t)ui_theme_id() << 9);
    if (sig == r->sig) {
        return;
    }
    r->sig = sig;

    lv_color_t c = kc_color(kc, th);
    if (kc == KC_NONE) {
        c = th->dim;
    }
    lv_obj_set_style_bg_color(r->stripe, c, 0);

    if (kc == KC_AL) {
        lv_obj_set_style_bg_color(r->pill, th->al, 0);
        lv_obj_set_style_border_color(r->pill, th->al, 0);
        lv_obj_set_style_text_color(r->pill_lbl, lv_color_black(), 0);
    } else if (kc == KC_WARN) {
        lv_obj_set_style_bg_color(r->pill, th->warn_bg, 0);
        lv_obj_set_style_border_color(r->pill, th->warn, 0);
        lv_obj_set_style_text_color(r->pill_lbl, th->warn, 0);
    } else {
        lv_obj_set_style_bg_color(r->pill, th->panel2, 0);
        lv_obj_set_style_border_color(r->pill, th->line, 0);
        lv_obj_set_style_text_color(r->pill_lbl, th->dim, 0);
    }
}

static void list_refresh(void)
{
    const ui_theme_t *th = ui_theme();
    char hb[32];
    set_txt(s_hdr[0], "TARGET");
    snprintf(hb, sizeof hb, "RANGE %s", ui_unit_dist());
    set_txt(s_hdr[1], hb);
    set_txt(s_hdr[2], "BRG " DEGSIGN "T");
    snprintf(hb, sizeof hb, "CPA %s", ui_unit_dist());
    set_txt(s_hdr[3], hb);
    set_txt(s_hdr[4], "TCPA min");
    snprintf(hb, sizeof hb, "SOG %s", ui_unit_speed());
    set_txt(s_hdr[5], hb);
    set_txt(s_hdr[6], "COG " DEGSIGN "T");

    const uint32_t n = s_st.n;
    const uint32_t max_scroll = n > LIST_N ? n - LIST_N : 0;
    if (s_ui.scroll > max_scroll) {
        s_ui.scroll = max_scroll;
    }
    for (int i = 0; i < LIST_N; i++) {
        const uint32_t idx = s_ui.scroll + (uint32_t)i;
        if (idx < n) {
            lv_obj_remove_flag(s_row[i].row, LV_OBJ_FLAG_HIDDEN);
            row_fill(&s_row[i], &s_tg[idx], th);
        } else {
            lv_obj_add_flag(s_row[i].row, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (n == 0) {
        lv_obj_remove_flag(s_empty, LV_OBJ_FLAG_HIDDEN);
        set_txt(s_lbl_page, "0");
    } else {
        lv_obj_add_flag(s_empty, LV_OBJ_FLAG_HIDDEN);
        char pb[32];
        uint32_t first = s_ui.scroll + 1;
        uint32_t last = s_ui.scroll + LIST_N < n ? s_ui.scroll + LIST_N : n;
        snprintf(pb, sizeof pb, "%lu-%lu\nof %lu", (unsigned long)first, (unsigned long)last,
                 (unsigned long)n);
        set_txt(s_lbl_page, pb);
    }
}

static void scroll_by(int delta)
{
    const uint32_t n = s_st.n;
    const uint32_t max_scroll = n > LIST_N ? n - LIST_N : 0;
    if (delta < 0) {
        uint32_t d = (uint32_t)(-delta);
        s_ui.scroll = s_ui.scroll > d ? s_ui.scroll - d : 0;
    } else {
        s_ui.scroll += (uint32_t)delta;
        if (s_ui.scroll > max_scroll) {
            s_ui.scroll = max_scroll;
        }
    }
    list_refresh();
}

/* ---- Radar drawing --------------------------------------------------------------------- */
typedef struct {
    double cx, cy, k, rng_m;       /* centre (screen px), px per metre, range in metres */
} geo_t;

static void geo_make(geo_t *g, int ox, int oy)
{
    g->cx = ox + RAD_CX;
    g->cy = oy + RAD_CY;
    g->rng_m = k_rng_nm[s_ui.rng] * ND_NM_TO_M;
    g->k = RAD_PX / g->rng_m;
}

/** Screen position of a target (relative to own ship). false if not drawable. */
static bool tgt_xy(const geo_t *g, const ais_target_t *t, double *x, double *y)
{
    if (!isfinite(t->range_m) || !isfinite(t->bearing_rad) || t->range_m > g->rng_m) {
        return false;
    }
    double e = (double)t->range_m * sin((double)t->bearing_rad);
    double n = (double)t->range_m * cos((double)t->bearing_rad);
    double dx, dy;
    to_scr(e, n, &dx, &dy);
    *x = g->cx + dx * g->k;
    *y = g->cy + dy * g->k;
    return true;
}

static bool target_moving(const ais_target_t *t)
{
    if (!isfinite(t->sog_mps) || !isfinite(t->cog_rad) || t->sog_mps < ND_KN_TO_MS * 0.5f) {
        return false;
    }
    if (t->cls == N2K_AIS_CLASS_ATON) {
        return false;
    }
    if (t->nav_status_valid && (t->nav_status == 1 || t->nav_status == 5)) {   /* anchor, moored */
        return false;
    }
    return true;
}

static void seg(lv_layer_t *l, lv_color_t c, int w, double x1, double y1, double x2, double y2)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = c;
    d.width = w;
    d.p1.x = (float)x1;
    d.p1.y = (float)y1;
    d.p2.x = (float)x2;
    d.p2.y = (float)y2;
    lv_draw_line(l, &d);
}

static void dashed(lv_layer_t *l, lv_color_t c, double x1, double y1, double x2, double y2)
{
    double dx = x2 - x1, dy = y2 - y1;
    double len = sqrt(dx * dx + dy * dy);
    if (len < 1.0) {
        return;
    }
    double ux = dx / len, uy = dy / len;
    for (double t = 0.0; t < len; t += 12.0) {
        double t2 = fmin(t + 7.0, len);
        seg(l, c, 2, x1 + ux * t, y1 + uy * t, x1 + ux * t2, y1 + uy * t2);
    }
}

/** Circle (outline or filled) centred on (x,y). */
static void circle(lv_layer_t *l, lv_color_t c, bool fill, int bw, double x, double y, double r)
{
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.radius = LV_RADIUS_CIRCLE;
    if (fill) {
        rd.bg_color = c;
        rd.bg_opa = LV_OPA_COVER;
    } else {
        rd.bg_opa = LV_OPA_TRANSP;
    }
    rd.border_color = c;
    rd.border_width = bw;
    rd.border_opa = LV_OPA_COVER;
    lv_area_t a = { (int32_t)lround(x - r), (int32_t)lround(y - r),
                    (int32_t)lround(x + r), (int32_t)lround(y + r) };
    lv_draw_rect(l, &rd, &a);
}

static void tri_fill(lv_layer_t *l, lv_color_t c, double p0x, double p0y, double p1x, double p1y,
                     double p2x, double p2y)
{
    lv_draw_triangle_dsc_t td;
    lv_draw_triangle_dsc_init(&td);
    td.color = c;
    td.opa = LV_OPA_COVER;
    td.p[0].x = (float)p0x; td.p[0].y = (float)p0y;
    td.p[1].x = (float)p1x; td.p[1].y = (float)p1y;
    td.p[2].x = (float)p2x; td.p[2].y = (float)p2y;
    lv_draw_triangle(l, &td);
}

/** Triangle pointing along the unit screen direction (dx,dy). */
static void arrow(lv_layer_t *l, lv_color_t c, bool fill, double x, double y, double dx, double dy,
                  double tip, double back, double half)
{
    double px = -dy, py = dx;
    double t0x = x + dx * tip, t0y = y + dy * tip;
    double b1x = x - dx * back + px * half, b1y = y - dy * back + py * half;
    double b2x = x - dx * back - px * half, b2y = y - dy * back - py * half;
    if (fill) {
        tri_fill(l, c, t0x, t0y, b1x, b1y, b2x, b2y);
    } else {
        seg(l, c, 2, t0x, t0y, b1x, b1y);
        seg(l, c, 2, b1x, b1y, b2x, b2y);
        seg(l, c, 2, b2x, b2y, t0x, t0y);
    }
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

/** Target name for the plot: at most 12 characters, 11 + ellipsis when longer. */
static void plot_name(const ais_target_t *t, char *b, size_t n)
{
    char full[AIS_NAME_MAX + 12];
    fill_name(t, full, sizeof full);
    if (strlen(full) > NAME_PLOT_CH) {
        snprintf(b, n, "%.11s\xE2\x80\xA6", full);
    } else {
        snprintf(b, n, "%s", full);
    }
}

static void plot_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);

    lv_area_t clip_old = layer->_clip_area;
    if (!lv_area_intersect(&layer->_clip_area, &clip_old, &a)) {
        layer->_clip_area = clip_old;
        return;
    }

    const ui_theme_t *th = ui_theme();
    geo_t g;
    geo_make(&g, a.x1, a.y1);

    /* range rings, unlabelled (owner: the per-ring labels were cluttered).
     * The selected range button gives the scale: outer ring = selected range. */
    for (int i = 1; i <= 4; i++) {
        double r = RAD_PX * i / 4.0;
        circle(layer, th->grid, false, 1, g.cx, g.cy, r);
    }

    /* own heading line */
    double hx = 0.0, hy = 0.0;
    if (s_own.hdg_ok) {
        to_scr(sin(s_own.hdg), cos(s_own.hdg), &hx, &hy);
        dashed(layer, th->acc, g.cx, g.cy, g.cx + hx * RAD_PX, g.cy + hy * RAD_PX);
    }

    /* N marker on the outer ring */
    {
        double nx, ny;
        to_scr(0.0, 1.0, &nx, &ny);
        text_at(layer, &nd_ui_14, th->tx, LV_TEXT_ALIGN_CENTER,
                (int)(g.cx + nx * (RAD_PX + 14)) - 10, (int)(g.cy + ny * (RAD_PX + 14)) - 9, 20, "N");
    }

    /* targets: 6 min vectors first, then symbols, then names */
    for (uint32_t i = 0; i < s_st.n; i++) {
        const ais_target_t *t = &s_tg[i];
        double x, y;
        if (!tgt_xy(&g, t, &x, &y)) {
            continue;
        }
        const pill_t p = pill_of(t);
        const kc_t kc = kc_of(p);
        const bool dim = t->lost || t->pos_suspect;
        const bool alarm = kc == KC_AL;
        const lv_color_t col = dim ? th->dim : kc == KC_AL ? th->al : kc == KC_WARN ? th->warn : th->tx;
        const bool moving = target_moving(t);

        if (moving && !t->lost) {
            double ve = (double)t->sog_mps * sin((double)t->cog_rad) * VEC_S;
            double vn = (double)t->sog_mps * cos((double)t->cog_rad) * VEC_S;
            double vx, vy;
            to_scr(ve, vn, &vx, &vy);
            seg(layer, col, 2, x, y, x + vx * g.k, y + vy * g.k);
        }

        if (moving) {
            double dx, dy;
            to_scr(sin((double)t->cog_rad), cos((double)t->cog_rad), &dx, &dy);
            arrow(layer, col, alarm, x, y, dx, dy, 11.0, 5.0, 7.0);
        } else {
            circle(layer, col, alarm, 2, x, y, 6.0);
        }

        char nm[24];
        plot_name(t, nm, sizeof nm);
        text_at(layer, &nd_ui_14, col, LV_TEXT_ALIGN_LEFT, (int)lround(x) + 11, (int)lround(y) - 9, 150, nm);

        /* CPA point for DANGER: target position at TCPA, relative to own ship */
        if (p == PL_DANGER && t->cpa_valid && isfinite(t->tcpa_s) && s_own.vel_ok &&
            isfinite(t->sog_mps) && isfinite(t->cog_rad)) {
            double e0 = (double)t->range_m * sin((double)t->bearing_rad);
            double n0 = (double)t->range_m * cos((double)t->bearing_rad);
            double vte = (double)t->sog_mps * sin((double)t->cog_rad);
            double vtn = (double)t->sog_mps * cos((double)t->cog_rad);
            double voe = s_own.sog * sin(s_own.cog);
            double von = s_own.sog * cos(s_own.cog);
            double tc = (double)t->tcpa_s;
            double cdx, cdy;
            to_scr(e0 + (vte - voe) * tc, n0 + (vtn - von) * tc, &cdx, &cdy);
            double cxp = g.cx + cdx * g.k, cyp = g.cy + cdy * g.k;
            circle(layer, th->al, false, 2, cxp, cyp, 7.0);
            char cl[32];
            char num[16];
            ui_fmt_dist_m(num, sizeof num, (double)t->cpa_m);
            snprintf(cl, sizeof cl, "CPA %s", num);
            text_at(layer, &nd_ui_12, th->al, LV_TEXT_ALIGN_LEFT, (int)lround(cxp) + 9, (int)lround(cyp) + 4, 120, cl);
        }
    }

    /* own ship */
    if (s_own.hdg_ok) {
        double sx = 0.0, sy = 0.0;
        to_scr(sin(s_own.hdg), cos(s_own.hdg), &sx, &sy);
        arrow(layer, th->acc, true, g.cx, g.cy, sx, sy, 12.0, 6.0, 7.0);
    } else {
        circle(layer, th->acc, true, 2, g.cx, g.cy, 5.0);
    }

    /* legend and state */
    char lg[120], num[16];
    ui_fmt_dist_m(num, sizeof num, g.rng_m);
    snprintf(lg, sizeof lg, "Range %s %s " MIDDOT " %s " MIDDOT " 6 min vectors " MIDDOT " triangle = moving, circle = still",
             num, ui_unit_dist(), hup_eff() ? "H-up" : "N-up");
    text_at(layer, &nd_ui_12, th->dim, LV_TEXT_ALIGN_LEFT, (int)a.x1 + 12, (int)a.y1 + PANEL_H - 24, PAGE_W - 24, lg);
    if (!s_st.own_ok) {
        text_at(layer, &nd_ui_15, th->warn, LV_TEXT_ALIGN_LEFT, (int)a.x1 + 12, (int)a.y1 + 10, 600,
                "Own position invalid: ranges and CPA are not updated");
    }
    if (s_st.n == 0) {
        text_at(layer, &nd_ui_18, th->dim, LV_TEXT_ALIGN_CENTER, (int)a.x1, (int)(g.cy - 11), PAGE_W, "No AIS targets");
    }

    layer->_clip_area = clip_old;
}

static void det_open(uint32_t mmsi);

static void plot_click_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_indev_t *ind = lv_indev_active();
    if (!ind) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(ind, &p);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    geo_t g;
    geo_make(&g, a.x1, a.y1);

    int best = -1;
    double best_d2 = HIT_PX * HIT_PX;
    for (uint32_t i = 0; i < s_st.n; i++) {
        double x, y;
        if (!tgt_xy(&g, &s_tg[i], &x, &y)) {
            continue;
        }
        double dx = p.x - x, dy = p.y - y;
        double d2 = dx * dx + dy * dy;
        if (d2 <= best_d2) {
            best_d2 = d2;
            best = (int)i;
        }
    }
    if (best >= 0) {
        det_open(s_tg[best].mmsi);
    }
}

/* ---- Detail card (modal, layer_top) ------------------------------------------------------ */
static void det_close(void)
{
    if (s_det.scrim) {
        lv_obj_delete_async(s_det.scrim);
    }
    s_det.scrim = NULL;
    s_det.title = NULL;
    s_det.left = NULL;
    s_det.right = NULL;
    s_det.open = false;
}

static void det_close_cb(lv_event_t *e)
{
    (void)e;
    det_close();
}

static const ais_target_t *det_find(void)
{
    for (uint32_t i = 0; i < s_st.n; i++) {
        if (s_tg[i].mmsi == s_det.mmsi) {
            return &s_tg[i];
        }
    }
    return NULL;
}

static void det_fill(const ais_target_t *t)
{
    char v[96], nm[AIS_NAME_MAX + 4];
    char num[24];
    const char *unit_d = ui_unit_dist();
    const char *unit_s = ui_unit_speed();

    /* left column: identity and static data */
    s_det_l[0] = '\0';
    snprintf(v, sizeof v, "MMSI  %lu\n", (unsigned long)t->mmsi);
    cat(s_det_l, sizeof s_det_l, v);
    snprintf(v, sizeof v, "Call sign  %s\n", t->call_sign[0] ? t->call_sign : UI_NODATA);
    cat(s_det_l, sizeof s_det_l, v);
    snprintf(v, sizeof v, "Class  %s\n", class_name(t));
    cat(s_det_l, sizeof s_det_l, v);
    snprintf(v, sizeof v, "Ship type  %s\n",
             t->ship_type_valid ? ship_type_name(t->ship_type) : UI_NODATA);
    cat(s_det_l, sizeof s_det_l, v);
    if (isfinite(t->length_m) && isfinite(t->beam_m)) {
        snprintf(v, sizeof v, "Length x beam  %.0f x %.0f m\n", (double)t->length_m, (double)t->beam_m);
    } else if (isfinite(t->length_m)) {
        snprintf(v, sizeof v, "Length  %.0f m\n", (double)t->length_m);
    } else {
        snprintf(v, sizeof v, "Length x beam  %s\n", UI_NODATA);
    }
    cat(s_det_l, sizeof s_det_l, v);
    snprintf(v, sizeof v, "Nav status  %s\n",
             t->nav_status_valid ? nav_name(t->nav_status) : UI_NODATA);
    cat(s_det_l, sizeof s_det_l, v);
    if (t->has_pos) {
        snprintf(v, sizeof v, "Position  %.5f, %.5f\n", t->lat_deg, t->lon_deg);
    } else {
        snprintf(v, sizeof v, "Position  %s\n", UI_NODATA);
    }
    cat(s_det_l, sizeof s_det_l, v);
    if (isfinite(t->heading_rad)) {
        snprintf(v, sizeof v, "Heading  %03d" DEGSIGN "T\n", deg360((double)t->heading_rad));
    } else {
        snprintf(v, sizeof v, "Heading  %s\n", UI_NODATA);
    }
    cat(s_det_l, sizeof s_det_l, v);

    /* right column: relative motion, status and report ages */
    s_det_r[0] = '\0';
    f_range(t, num, sizeof num);
    snprintf(v, sizeof v, "Range  %s %s\n", num, unit_d);
    cat(s_det_r, sizeof s_det_r, v);
    f_brg(t, num, sizeof num);
    snprintf(v, sizeof v, "Bearing  %s" DEGSIGN "T\n", num);
    cat(s_det_r, sizeof s_det_r, v);
    f_cpa(t, num, sizeof num);
    if (t->cpa_valid) {
        snprintf(v, sizeof v, "CPA  %s %s\n", num, unit_d);
    } else {
        snprintf(v, sizeof v, "CPA  %s\n", num);
    }
    cat(s_det_r, sizeof s_det_r, v);
    f_tcpa(t, num, sizeof num);
    snprintf(v, sizeof v, "TCPA  %s%s\n", num, t->cpa_valid ? " min" : "");
    cat(s_det_r, sizeof s_det_r, v);
    ui_fmt_speed_ms(num, sizeof num, isfinite(t->sog_mps) ? (double)t->sog_mps : NAN);
    snprintf(v, sizeof v, "SOG  %s %s\n", num, unit_s);
    cat(s_det_r, sizeof s_det_r, v);
    f_cog(t, num, sizeof num);
    snprintf(v, sizeof v, "COG  %s" DEGSIGN "T\n", num);
    cat(s_det_r, sizeof s_det_r, v);

    const nd_time_ms_t now = s_st.now;
    char age[16];
    ui_fmt_hms(age, sizeof age, (double)ais_age_ms(t, now) / 1000.0);
    snprintf(v, sizeof v, "Last position report  %s ago\n", age);
    cat(s_det_r, sizeof s_det_r, v);
    ui_fmt_hms(age, sizeof age, (double)(now > t->t_seen ? now - t->t_seen : 0) / 1000.0);
    snprintf(v, sizeof v, "Last message  %s ago\n", age);
    cat(s_det_r, sizeof s_det_r, v);

    const pill_t p = pill_of(t);
    snprintf(v, sizeof v, "Risk  %s\n", p == PL_NONE ? "none" : pill_text(p));
    cat(s_det_r, sizeof s_det_r, v);
    snprintf(v, sizeof v, "Silenced (ACK)  %s\n", t->silenced ? "yes" : "no");
    cat(s_det_r, sizeof s_det_r, v);
    snprintf(v, sizeof v, "Lost  %s\n", t->lost ? "yes" : "no");
    cat(s_det_r, sizeof s_det_r, v);
    snprintf(v, sizeof v, "Position suspect (pos?)  %s\n", t->pos_suspect ? "yes" : "no");
    cat(s_det_r, sizeof s_det_r, v);
    const char *sp = "none";
    if (t->special == AIS_SPECIAL_SART) sp = "SART";
    else if (t->special == AIS_SPECIAL_MOB) sp = "MOB";
    else if (t->special == AIS_SPECIAL_EPIRB) sp = "EPIRB";
    snprintf(v, sizeof v, "Special  %s\n", sp);
    cat(s_det_r, sizeof s_det_r, v);
    snprintf(v, sizeof v, "Consistent reports  %u\n", (unsigned)t->pos_ok_cnt);
    cat(s_det_r, sizeof s_det_r, v);

    fill_name(t, nm, sizeof nm);
    set_txt(s_det.title, nm);
    set_txt(s_det.left, s_det_l);
    set_txt(s_det.right, s_det_r);
}

static void det_refresh(void)
{
    if (!s_det.open) {
        return;
    }
    const ais_target_t *t = det_find();
    if (t) {
        det_fill(t);
    } else {
        set_txt(s_det.title, "Target no longer in the table");
        set_txt(s_det.left, "");
        set_txt(s_det.right, "");
    }
}

static void det_open(uint32_t mmsi)
{
    det_close();
    const ui_theme_t *th = ui_theme();
    s_det.mmsi = mmsi;
    s_det.open = true;

    s_det.scrim = ui_obj(lv_layer_top());
    lv_obj_set_size(s_det.scrim, UI_W, UI_H);
    lv_obj_add_flag(s_det.scrim, LV_OBJ_FLAG_CLICKABLE);      /* blocks touches below */
    lv_obj_set_style_bg_color(s_det.scrim, th->bg, 0);
    lv_obj_set_style_bg_opa(s_det.scrim, LV_OPA_80, 0);

    const int cw = 860, ch = 440;
    lv_obj_t *card = ui_obj(s_det.scrim);
    lv_obj_set_size(card, cw, ch);
    lv_obj_center(card);
    lv_obj_add_style(card, ui_st()->panel, 0);

    s_det.title = ui_label(card, &nd_ui_18, UI_TONE_TX, "");
    lv_obj_set_pos(s_det.title, 20, 14);
    lv_obj_set_width(s_det.title, cw - 40);

    s_det.left = ui_label(card, &nd_ui_15, UI_TONE_TX, "");
    lv_obj_set_pos(s_det.left, 20, 56);
    lv_obj_set_width(s_det.left, 400);

    s_det.right = ui_label(card, &nd_ui_15, UI_TONE_TX, "");
    lv_obj_set_pos(s_det.right, 440, 56);
    lv_obj_set_width(s_det.right, 400);

    mk_btn(card, cw - 20 - 220, ch - 20 - BTN_H, 220, BTN_H, "Close", det_close_cb, 0, NULL);
    det_refresh();
}

/* ---- Top row and status line --------------------------------------------------------- */
static void top_refresh(void)
{
    const ui_theme_t *th = ui_theme();
    char b[40];
    if (s_st.harbour) {
        if (s_st.harb_min == 0) {   /* AIS_HARBOUR_NO_TIMER, see harb_minutes() */
            snprintf(b, sizeof b, "Harbour " MIDDOT " ON");
        } else {
            snprintf(b, sizeof b, "Harbour " MIDDOT " %lu min", (unsigned long)s_st.harb_min);
        }
        set_txt(s_lbl_harb, b);
        ui_set_tone(s_lbl_harb, UI_TONE_WARN);
        lv_obj_set_style_border_color(s_btn_harb, th->warn, 0);
    } else {
        set_txt(s_lbl_harb, "Harbour mode");
        ui_set_tone(s_lbl_harb, UI_TONE_TX);
        lv_obj_set_style_border_color(s_btn_harb, th->line, 0);
    }
}

static void status_refresh(void)
{
    char b[120];
    snprintf(b, sizeof b, "%lu targets " MIDDOT " %lu within 8 NM " MIDDOT " sorted by risk, then range",
             (unsigned long)s_st.total, (unsigned long)s_st.within8);
    set_txt(s_status, b);
    if (s_st.ep) {
        lv_obj_remove_flag(s_ep_note, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ep_note, LV_OBJ_FLAG_HIDDEN);
    }
}

static void paint(void)
{
    ctrl_refresh();
    top_refresh();
    status_refresh();
    if (s_ui.view == VIEW_LIST) {
        list_refresh();
    } else if (s_plot) {
        lv_obj_invalidate(s_plot);
    }
    det_refresh();
}

/* ---- Callbacks ------------------------------------------------------------------------ */
static void view_cb(lv_event_t *e)
{
    s_ui.view = (int)(intptr_t)lv_event_get_user_data(e);
    paint();
}

static void rng_cb(lv_event_t *e)
{
    s_ui.rng = (int)(intptr_t)lv_event_get_user_data(e);
    paint();
}

static void orient_cb(lv_event_t *e)
{
    s_ui.hup = (intptr_t)lv_event_get_user_data(e) != 0;
    paint();
}

static void scroll_cb(lv_event_t *e)
{
    scroll_by((int)(intptr_t)lv_event_get_user_data(e) * LIST_N);
}

static void list_gesture_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *ind = lv_indev_active();
    if (!ind) {
        return;
    }
    lv_dir_t d = lv_indev_get_gesture_dir(ind);
    if (d == LV_DIR_TOP) {
        scroll_by(LIST_N);
    } else if (d == LV_DIR_BOTTOM) {
        scroll_by(-LIST_N);
    }
}

static void row_cb(lv_event_t *e)
{
    uint32_t i = (uint32_t)(intptr_t)lv_event_get_user_data(e);
    uint32_t idx = s_ui.scroll + i;
    if (idx < s_st.n) {
        det_open(s_tg[idx].mmsi);
    }
}

/* Remaining minutes for the button text; 0 = on without a timer. */
static uint32_t harb_minutes(uint32_t rem_ms)
{
    if (rem_ms == AIS_HARBOUR_NO_TIMER) return 0;
    uint32_t m = (rem_ms + 59999u) / 60000u;
    return m ? m : 1u;
}

static void harbour_cb(lv_event_t *e)
{
    (void)e;
    const nd_time_ms_t now = nd_now_ms();
    app_lock();
    bool on = ais_harbour_mode(&g_app.ais, now);
    ais_set_harbour_mode(&g_app.ais, !on, now);
    uint32_t rem = ais_harbour_remaining_ms(&g_app.ais, now);
    app_unlock();
    s_st.harbour = !on;
    s_st.harb_min = harb_minutes(rem);
    top_refresh();
}

/* ---- Create / update ------------------------------------------------------------------ */
static void ais_create(lv_obj_t *parent)
{
    if (!s_st_init) {
        lv_style_init(&s_st_prs);
        s_st_init = true;
    }
    style_prs_refresh();

    /* top row, y 0..44 */
    s_btn_list = mk_btn(parent, 0, 0, 96, BTN_H, "List", view_cb, VIEW_LIST, &s_lbl_list);
    s_btn_plot = mk_btn(parent, 100, 0, 96, BTN_H, "Plot", view_cb, VIEW_PLOT, &s_lbl_plot);
    for (int i = 0; i < 6; i++) {
        s_btn_rng[i] = mk_btn(parent, 210 + i * 60, 0, 56, BTN_H, k_rng_txt[i], rng_cb, i, &s_lbl_rng[i]);
    }
    s_btn_nup = mk_btn(parent, 576, 0, 80, BTN_H, "N-up", orient_cb, 0, &s_lbl_nup);
    s_btn_hup = mk_btn(parent, 664, 0, 80, BTN_H, "H-up", orient_cb, 1, &s_lbl_hup);
    s_btn_harb = mk_btn(parent, PAGE_W - 236, 0, 236, BTN_H, "Harbour mode", harbour_cb, 0, &s_lbl_harb);
    s_ui.rng = RNG_DEFAULT;

    /* status line, y 52 */
    lv_obj_t *st = ui_obj(parent);
    lv_obj_set_pos(st, 0, STAT_Y);
    lv_obj_set_size(st, PAGE_W, 26);
    lv_obj_set_flex_flow(st, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(st, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(st, 18, 0);
    s_status = ui_label(st, &nd_ui_15, UI_TONE_DIM, "");
    s_ep_note = ui_label(st, &nd_ui_15, UI_TONE_AL, "CPA based on EP");
    lv_obj_add_flag(s_ep_note, LV_OBJ_FLAG_HIDDEN);

    /* content panel, y 84..464 */
    s_panel = ui_obj(parent);
    lv_obj_set_pos(s_panel, 0, PANEL_Y);
    lv_obj_set_size(s_panel, PAGE_W, PANEL_H);
    lv_obj_add_style(s_panel, ui_st()->panel, 0);

    /* list view */
    s_list = ui_obj(s_panel);
    lv_obj_set_pos(s_list, 0, 0);
    lv_obj_set_size(s_list, PAGE_W, PANEL_H);
    lv_obj_add_event_cb(s_list, list_gesture_cb, LV_EVENT_GESTURE, NULL);

    static const int k_col_x[7] = { 14, 372, 470, 556, 654, 752, 838 };
    static const int k_col_w[7] = { 250, 96, 84, 96, 96, 84, 92 };
    for (int c = 0; c < 7; c++) {
        lv_obj_t *h = ui_label(s_list, &nd_ui_12, UI_TONE_DIM, "");
        lv_obj_add_style(h, ui_st()->lbl, 0);
        lv_obj_set_pos(h, k_col_x[c], 4);
        lv_obj_set_width(h, k_col_w[c]);
        lv_obj_set_style_text_align(h, c == 0 ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
        s_hdr[c] = h;
    }

    for (int i = 0; i < LIST_N; i++) {
        row_t *r = &s_row[i];
        const int y = HDR_H + i * ROW_H;
        r->row = ui_obj(s_list);
        lv_obj_set_pos(r->row, 0, y);
        lv_obj_set_size(r->row, TBL_W, ROW_H);
        lv_obj_add_style(r->row, &s_st_prs, LV_STATE_PRESSED);
        lv_obj_add_flag(r->row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(r->row, LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_set_style_border_width(r->row, 1, 0);
        lv_obj_set_style_border_side(r->row, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(r->row, ui_theme()->line, 0);
        lv_obj_add_event_cb(r->row, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        r->stripe = ui_obj(r->row);
        lv_obj_set_pos(r->stripe, 0, 0);
        lv_obj_set_size(r->stripe, 6, ROW_H);
        lv_obj_set_style_bg_opa(r->stripe, LV_OPA_COVER, 0);
        lv_obj_add_flag(r->stripe, LV_OBJ_FLAG_HIDDEN);

        r->name = ui_label(r->row, &nd_ui_15, UI_TONE_TX, "");
        lv_obj_set_pos(r->name, 14, 3);
        lv_obj_set_width(r->name, k_col_w[0]);
        lv_label_set_long_mode(r->name, LV_LABEL_LONG_DOT);

        r->info = ui_label(r->row, &nd_ui_12, UI_TONE_DIM, "");
        lv_obj_set_pos(r->info, 14, 22);
        lv_obj_set_width(r->info, k_col_w[0]);
        lv_label_set_long_mode(r->info, LV_LABEL_LONG_DOT);

        r->pill = ui_obj(r->row);
        lv_obj_set_size(r->pill, LV_SIZE_CONTENT, 22);
        lv_obj_set_pos(r->pill, 270, 11);
        lv_obj_set_style_bg_opa(r->pill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(r->pill, 1, 0);
        lv_obj_set_style_radius(r->pill, 5, 0);
        lv_obj_set_style_pad_hor(r->pill, 6, 0);
        lv_obj_set_style_pad_ver(r->pill, 0, 0);
        r->pill_lbl = lv_label_create(r->pill);
        lv_obj_set_style_text_font(r->pill_lbl, &nd_ui_12, 0);
        lv_obj_set_style_text_letter_space(r->pill_lbl, 1, 0);
        lv_obj_center(r->pill_lbl);
        lv_obj_add_flag(r->pill, LV_OBJ_FLAG_HIDDEN);

        for (int c = 1; c < 7; c++) {
            lv_obj_t *v = ui_label(r->row, &nd_ui_18, UI_TONE_TX, "");
            lv_obj_set_pos(v, k_col_x[c], 11);
            lv_obj_set_width(v, k_col_w[c]);
            lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
            r->val[c - 1] = v;
        }
        r->sig = 0xFFFFFFFFu;
    }

    s_empty = ui_label(s_list, &nd_ui_18, UI_TONE_DIM, "No AIS targets");
    lv_obj_set_pos(s_empty, 14, HDR_H + 12);
    lv_obj_add_flag(s_empty, LV_OBJ_FLAG_HIDDEN);

    mk_btn(s_list, SCR_X, 0, SCR_W, 184, "Up", scroll_cb, -1, NULL);
    s_lbl_page = ui_label(s_list, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_set_pos(s_lbl_page, SCR_X - 4, 188);
    lv_obj_set_width(s_lbl_page, SCR_W + 8);
    lv_obj_set_style_text_align(s_lbl_page, LV_TEXT_ALIGN_CENTER, 0);
    mk_btn(s_list, SCR_X, 228, SCR_W, 152, "Down", scroll_cb, 1, NULL);

    /* plot view: one plain object, drawn in one DRAW_MAIN callback */
    s_plot = ui_obj(s_panel);
    lv_obj_set_pos(s_plot, 0, 0);
    lv_obj_set_size(s_plot, PAGE_W, PANEL_H);
    lv_obj_add_flag(s_plot, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_plot, plot_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_plot, plot_click_cb, LV_EVENT_CLICKED, NULL);

    s_ui.view = VIEW_LIST;
    s_ui.hup = false;
    s_ui.scroll = 0;
    paint();
}

static void ais_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    double v = 0.0;
    s_own.hdg_ok = ui_get(snap, ND_F_HDG_TRUE, now, &v);
    s_own.hdg = s_own.hdg_ok ? v : 0.0;
    const bool sog_ok = ui_get(snap, ND_F_BEST_SOG, now, &v);
    s_own.sog = sog_ok ? v : 0.0;
    const bool cog_ok = ui_get(snap, ND_F_BEST_COG, now, &v);
    s_own.cog = cog_ok ? v : 0.0;
    s_own.vel_ok = sog_ok && cog_ok;

    /* short app_lock section: no LVGL calls inside */
    app_lock();
    s_st.total = (uint32_t)ais_count(&g_app.ais);
    s_st.within8 = (uint32_t)ais_count_within_nm(&g_app.ais, 8.0);
    s_st.ep = ais_cpa_based_on_ep(&g_app.ais);
    s_st.own_ok = ais_own_valid(&g_app.ais);
    s_st.harbour = ais_harbour_mode(&g_app.ais, now);
    s_st.harb_min = harb_minutes(ais_harbour_remaining_ms(&g_app.ais, now));
    size_t ns = ais_sorted(&g_app.ais, AIS_SORT_RISK, s_slot, AIS_MAX_TARGETS);
    uint32_t n = 0;
    for (size_t i = 0; i < ns; i++) {
        const ais_target_t *t = ais_target_at(&g_app.ais, s_slot[i]);
        if (t) {
            s_tg[n++] = *t;
        }
    }
    app_unlock();

    s_st.n = n;
    s_st.now = now;
    paint();
}

static void ais_on_hide(void)
{
    if (s_det.open) {
        det_close();
    }
}

static void ais_on_theme(void)
{
    style_prs_refresh();
    if (s_det.scrim) {
        lv_obj_set_style_bg_color(s_det.scrim, ui_theme()->bg, 0);
    }
    for (int i = 0; i < LIST_N; i++) {
        s_row[i].sig = 0xFFFFFFFFu;   /* force the colour pass */
    }
    paint();
}

const ui_page_t ui_page_ais = {
    .name = "AIS",
    .create = ais_create,
    .update = ais_update,
    .on_hide = ais_on_hide,
    .on_theme = ais_on_theme,
    .update_ms = 1000,
};
