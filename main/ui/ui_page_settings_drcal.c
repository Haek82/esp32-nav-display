/**
 * @file ui_page_settings_drcal.c
 * @brief Settings section "DR calibration" (T37b, SPEC 6.7).
 *
 * The DR leg that is running now (duration, distance run, EP error and %, DR error), the median
 * error % of the finished legs, a table of the newest legs, "Start DR leg" and a hint when the
 * median says the log or the compass needs calibration.
 *
 * Locking: update() and the button take app_lock() briefly around the nc_* calls, copy the
 * results into page statics, release, then touch widgets. No bus lock is taken here.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "ui_settings.h"

#define PW        s_pw
#define ROW_MAX   8
#define ROW_N     s_rn
#define ROW_H     30
#define TBL_Y     226
#define PAGER_W   64
#define TBL_W     (PW - PAGER_W - 6)
#define HINT_PCT  5.0

static lv_style_t s_prs;
static lv_obj_t *s_root;
static lv_obj_t *s_state, *s_val[5];
static lv_obj_t *s_med, *s_med_n, *s_hint, *s_msg, *s_btn_start;
static lv_obj_t *s_range, *s_btn_up, *s_btn_dn, *s_lbl_up, *s_lbl_dn;
static lv_obj_t *s_cell[ROW_MAX][6];
static int s_pw = 716, s_ph = 436, s_rn = 6;

static nc_leg_info_t   s_leg;
static nc_leg_result_t s_hist[NC_LEG_HIST];
static int    s_nhist;
static double s_median;
static int    s_off;
static nd_time_ms_t s_msg_until;
static char   s_msg_txt[96];

static void set_txt(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static lv_obj_t *mk_btn(lv_obj_t *parent, int x, int y, int w, int h, const char *txt,
                        lv_event_cb_t cb, intptr_t id, lv_obj_t **lbl_out)
{
    lv_obj_t *b = ui_obj(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_add_style(b, ui_st()->panel2, 0);
    lv_obj_add_style(b, &s_prs, LV_STATE_PRESSED);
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

static void btn_enable(lv_obj_t *b, lv_obj_t *lbl, bool en)
{
    if (en) {
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    } else {
        lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
    }
    ui_set_tone(lbl, en ? UI_TONE_TX : UI_TONE_DIM);
}

static lv_obj_t *mk_lbl(lv_obj_t *p, const lv_font_t *f, ui_tone_t tone, int x, int y, int w)
{
    lv_obj_t *l = ui_label(p, f, tone, "");
    lv_obj_set_pos(l, x, y);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(l, w);
    return l;
}

/* ---- Formatting ------------------------------------------------------------------------------- */
static void fmt_dist(char *b, size_t n, double m)
{
    if (!isfinite(m)) {
        snprintf(b, n, UI_NODATA);
    } else if (m < 1000.0) {
        snprintf(b, n, "%.0f m", m);
    } else {
        char d[16];
        ui_fmt_dist_m(d, sizeof d, m);
        snprintf(b, n, "%s %s", d, ui_unit_dist());
    }
}

static void fmt_pct(char *b, size_t n, double p)
{
    if (!isfinite(p)) {
        snprintf(b, n, UI_NODATA);
    } else {
        snprintf(b, n, "%.1f %%", p);
    }
}

static void fmt_dur(char *b, size_t n, double s)
{
    if (!isfinite(s) || s < 0.0) {
        snprintf(b, n, UI_NODATA);
    } else {
        unsigned t = (unsigned)s;
        snprintf(b, n, "%u:%02u:%02u", t / 3600u, (t / 60u) % 60u, t % 60u);
    }
}

static void fmt_ago(char *b, size_t n, nd_time_ms_t now, nd_time_ms_t t)
{
    unsigned s = now > t ? (unsigned)((now - t) / 1000u) : 0u;
    if (s < 3600u) {
        snprintf(b, n, "%u min ago", s / 60u);
    } else if (s < 86400u) {
        snprintf(b, n, "%u h %02u min ago", s / 3600u, (s / 60u) % 60u);
    } else {
        snprintf(b, n, "%u d ago", s / 86400u);
    }
}

static void set_msg(const char *m, nd_time_ms_t now)
{
    snprintf(s_msg_txt, sizeof s_msg_txt, "%s", m);
    s_msg_until = now + 8000;
}

/* ---- Callbacks ------------------------------------------------------------------------------------ */
static void start_cb(lv_event_t *e)
{
    (void)e;
    nd_time_ms_t now = nd_now_ms();
    app_lock();
    nd_err_t r = nc_start_dr_leg(&g_app.nc, now);
    app_unlock();
    set_msg(r == ND_OK ? "DR leg started from the current fix."
                       : "Cannot start: needs a TRUSTED position, a fresh GNSS fix and a heading.",
            now);
}

static void page_cb(lv_event_t *e)
{
    s_off += (int)(intptr_t)lv_event_get_user_data(e) * ROW_N;
}

/* ---- Section ---------------------------------------------------------------------------------------- */
static void dr_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    (void)snap;
    if (!s_root) {
        return;
    }
    lv_style_set_bg_color(&s_prs, ui_theme()->line);

    app_lock();
    nc_get_dr_leg(&g_app.nc, &s_leg);
    s_nhist = nc_get_leg_history(&g_app.nc, s_hist, NC_LEG_HIST);
    s_median = nc_leg_median_pct(&g_app.nc);
    app_unlock();

    char b[64];
    if (s_leg.active) {
        set_txt(s_state, s_leg.manual ? "RUNNING (started manually)" : "RUNNING (automatic, restarts every 60 min)");
        ui_set_tone(s_state, UI_TONE_OK);
        fmt_dur(b, sizeof b, s_leg.dur_s);
        set_txt(s_val[0], b);
        fmt_dist(b, sizeof b, s_leg.drun_m);
        set_txt(s_val[1], b);
        fmt_dist(b, sizeof b, s_leg.ep_err_m);
        set_txt(s_val[2], b);
        fmt_pct(b, sizeof b, s_leg.ep_err_pct);
        set_txt(s_val[3], b);
        fmt_dist(b, sizeof b, s_leg.dr_err_m);
        set_txt(s_val[4], b);
    } else {
        set_txt(s_state, "NO LEG RUNNING");
        ui_set_tone(s_state, UI_TONE_DIM);
        for (int i = 0; i < 5; i++) {
            set_txt(s_val[i], UI_NODATA);
        }
    }

    if (s_nhist > 0 && isfinite(s_median)) {
        snprintf(b, sizeof b, "%.1f %%", s_median);
    } else {
        snprintf(b, sizeof b, UI_NODATA);
    }
    set_txt(s_med, b);
    ui_set_tone(s_med, (s_nhist > 0 && isfinite(s_median) && s_median > HINT_PCT) ? UI_TONE_WARN : UI_TONE_TX);
    snprintf(b, sizeof b, "of distance run, %d finished leg%s", s_nhist, s_nhist == 1 ? "" : "s");
    set_txt(s_med_n, b);

    if (s_msg_until > now) {
        set_txt(s_hint, s_msg_txt);
        ui_set_tone(s_hint, UI_TONE_TX);
    } else if (s_nhist > 0 && isfinite(s_median) && s_median > HINT_PCT) {
        set_txt(s_hint, "Median above 5 %: check log calibration / compass deviation.");
        ui_set_tone(s_hint, UI_TONE_WARN);
    } else if (s_nhist == 0) {
        set_txt(s_hint, "No finished legs yet. A leg ends after at least 60 s when a new one starts.");
        ui_set_tone(s_hint, UI_TONE_DIM);
    } else {
        set_txt(s_hint, "Median error is within 5 % of distance run.");
        ui_set_tone(s_hint, UI_TONE_DIM);
    }

    /* Table */
    int maxoff = s_nhist > ROW_N ? s_nhist - ROW_N : 0;
    if (s_off > maxoff) {
        s_off = maxoff;
    }
    if (s_off < 0) {
        s_off = 0;
    }
    for (int i = 0; i < ROW_N; i++) {
        int idx = s_off + i;
        for (int c = 0; c < 6; c++) {
            if (idx >= s_nhist) {
                set_txt(s_cell[i][c], "");
                continue;
            }
            const nc_leg_result_t *l = &s_hist[idx];
            char t[40];
            switch (c) {
            case 0: fmt_ago(t, sizeof t, now, l->t_end); break;
            case 1: fmt_dur(t, sizeof t, l->dur_s); break;
            case 2: fmt_dist(t, sizeof t, l->drun_m); break;
            case 3: fmt_dist(t, sizeof t, l->ep_err_m); break;
            case 4: fmt_pct(t, sizeof t, l->ep_err_pct); break;
            default: fmt_dist(t, sizeof t, l->dr_err_m); break;
            }
            set_txt(s_cell[i][c], t);
        }
    }
    if (s_nhist == 0) {
        snprintf(b, sizeof b, "no legs");
    } else {
        int last = s_off + ROW_N < s_nhist ? s_off + ROW_N : s_nhist;
        snprintf(b, sizeof b, "%d-%d\nof %d", s_off + 1, last, s_nhist);
    }
    set_txt(s_range, b);
    btn_enable(s_btn_up, s_lbl_up, s_off > 0);
    btn_enable(s_btn_dn, s_lbl_dn, s_off < maxoff);
}

static void dr_create(lv_obj_t *parent)
{
    static bool s_prs_init;
    if (!s_prs_init) {
        lv_style_init(&s_prs);       /* once: the style outlives the widgets of earlier shows */
        s_prs_init = true;
    }
    lv_style_set_bg_color(&s_prs, ui_theme()->line);
    s_off = 0;
    s_msg_until = 0;
    s_root = ui_obj(parent);
    lv_obj_update_layout(parent);
    s_pw = lv_obj_get_content_width(parent);
    s_ph = lv_obj_get_content_height(parent);
    if (s_pw < 600) {
        s_pw = 600;
    }
    if (s_ph < 300) {
        s_ph = 300;
    }
    s_rn = (s_ph - (TBL_Y - 24) - 30) / ROW_H;
    s_rn = s_rn < 1 ? 1 : (s_rn > ROW_MAX ? ROW_MAX : s_rn);
    lv_obj_set_size(s_root, s_pw, s_ph);

    /* Current leg */
    lv_obj_t *cur = ui_obj(s_root);
    lv_obj_set_pos(cur, 0, 0);
    lv_obj_set_size(cur, PW, 94);
    lv_obj_add_style(cur, ui_st()->panel, 0);
    lv_obj_t *t = ui_label(cur, &nd_ui_12, UI_TONE_DIM, "CURRENT DR LEG");
    lv_obj_set_pos(t, 14, 8);
    s_state = mk_lbl(cur, &nd_ui_14, UI_TONE_DIM, 150, 6, 580);
    static const char *const cap[5] = { "DURATION", "DISTANCE RUN", "EP ERROR", "EP ERROR %", "DR ERROR" };
    for (int i = 0; i < 5; i++) {
        lv_obj_t *c = ui_label(cur, &nd_ui_12, UI_TONE_DIM, cap[i]);
        lv_obj_set_pos(c, 14 + i * ((PW - 28) / 5), 32);
        s_val[i] = mk_lbl(cur, &nd_num_34, UI_TONE_TX, 14 + i * ((PW - 28) / 5), 48, (PW - 28) / 5 - 6);
    }

    /* Median + start */
    lv_obj_t *med = ui_obj(s_root);
    lv_obj_set_pos(med, 0, 100);
    lv_obj_set_size(med, PW, 72);
    lv_obj_add_style(med, ui_st()->panel, 0);
    lv_obj_t *mc = ui_label(med, &nd_ui_12, UI_TONE_DIM, "MEDIAN ERROR OF PAST LEGS");
    lv_obj_set_pos(mc, 14, 8);
    s_med = mk_lbl(med, &nd_num_42, UI_TONE_TX, 14, 20, 160);
    s_med_n = mk_lbl(med, &nd_ui_14, UI_TONE_DIM, 180, 38, 300);
    s_btn_start = mk_btn(med, PW - 234, 4, 220, 64, "Start DR leg", start_cb, 0, NULL);
    lv_obj_set_style_border_color(s_btn_start, ui_theme()->acc, 0);

    s_hint = mk_lbl(s_root, &nd_ui_15, UI_TONE_DIM, 6, 178, PW - 12);

    /* Table of finished legs */
    lv_obj_t *tb = ui_obj(s_root);
    lv_obj_set_pos(tb, 0, TBL_Y - 24);
    lv_obj_set_size(tb, TBL_W, 24 + ROW_N * ROW_H + 6);
    lv_obj_add_style(tb, ui_st()->panel, 0);
    static const char *const hd[6] = { "ENDED", "DURATION", "DISTANCE RUN", "EP ERROR", "EP ERROR %", "DR ERROR" };
    static const int cx[6] = { 10, 130, 220, 330, 430, 520 };
    static const int cw[6] = { 116, 80, 104, 96, 84, 100 };
    for (int c = 0; c < 6; c++) {
        lv_obj_t *h = ui_label(tb, &nd_ui_12, UI_TONE_DIM, hd[c]);
        lv_obj_set_pos(h, cx[c], 6);
        for (int r = 0; r < ROW_N; r++) {
            s_cell[r][c] = mk_lbl(tb, &nd_ui_15, UI_TONE_TX, cx[c], 26 + r * ROW_H + 4, cw[c]);
        }
    }
    s_btn_up = mk_btn(s_root, PW - PAGER_W, TBL_Y - 24, PAGER_W, 64, "Up", page_cb, -1, &s_lbl_up);
    s_btn_dn = mk_btn(s_root, PW - PAGER_W, TBL_Y + 46, PAGER_W, 64, "Down", page_cb, 1, &s_lbl_dn);
    s_range = ui_label(s_root, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_set_pos(s_range, PW - PAGER_W + 4, TBL_Y + 118);
    lv_obj_set_width(s_range, PAGER_W - 4);
    (void)s_msg;
}

static void dr_hide(void)
{
    /* The page deletes the container right after this returns. */
    s_root = NULL;
    s_state = s_med = s_med_n = s_hint = s_msg = s_btn_start = NULL;
    s_range = s_btn_up = s_btn_dn = s_lbl_up = s_lbl_dn = NULL;
    memset(s_val, 0, sizeof s_val);
    memset(s_cell, 0, sizeof s_cell);
}

const ui_set_section_t ui_set_sec_drcal = {
    .name = "DR calibration",
    .create = dr_create,
    .update = dr_update,
    .on_hide = dr_hide,
};
