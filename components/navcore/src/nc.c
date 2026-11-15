/**
 * @file nc.c
 * @brief navcore implementation (SPEC §6). See nc.h and README.md.
 */
#include "nc.h"
#include "nm_geo.h"
#include "nm_angle.h"
#include "nm_wind.h"
#include "nm_wmm.h"

#include <math.h>
#include <string.h>

#define KN  ND_KN_TO_MS
#define NMI ND_NM_TO_M
#define DEG (ND_PI / 180.0)

/** 2025-01-01T00:00:00Z: GNSS UTC before this is implausible (G7). */
#define UTC_MIN_MS ((int64_t)1735689600000LL)

/* ------------------------------------------------------------------------ */
/* Config                                                                    */
/* ------------------------------------------------------------------------ */

void nc_config_defaults(nc_config_t *c)
{
    if (!c) return;
    memset(c, 0, sizeof(*c));
    c->g1_susp_s = 3.0;        c->g1_rej_s = 10.0;
    c->g2_sats_susp = 5;       c->g2_sats_rej = 4;      c->g2_hdop_susp = 4.0;
    c->g3_susp_m = 50.0;       c->g3_susp_k = 3.0;
    c->g3_rej_m = 0.3 * NMI;   c->g3_rej_k = 5.0;       c->g3_rej_s = 15.0;
    c->g3_window_s = 900.0;    c->g3_anchor_s = 30.0;
    c->g4_susp_ms = 20.0 * KN; c->g4_rej_ms = 40.0 * KN; c->g4_noise_m = 10.0;
    c->g5_susp_ms = 2.0 * KN;  c->g5_rej_ms = 5.0 * KN; c->g5_time_s = 30.0;
    c->g6_susp_rad = 30.0 * DEG; c->g6_time_s = 60.0;   c->g6_stw_min = 2.0 * KN;
    c->g7_susp_s = 2.0;        c->g7_rej_s = 60.0;
    c->g8_susp_m = 100.0;      c->g8_rej_m = 500.0;
    c->has_second_gnss = false;
    c->g9_susp_m = 100.0;      c->g9_rej_m = 0.3 * NMI;
    c->g10_span_db = 2.0;      c->g10_snr_min = 45.0;   c->g10_min_sats = 4;
    c->g11_susp_s = 30.0;      c->g11_rej_s = 60.0;     c->g11_stw_min = 1.0 * KN;

    c->startup_s = 60.0;       c->clear_s = 10.0;       c->rec_s = 60.0;  c->rec_hdop = 2.0;

    c->r_fix_m = 10.0;         c->r_fix_manual_m = 0.1 * NMI;
    c->ep_a = 0.04;            c->ep_b_ms = 0.25 * KN;   /* SPEC 6.5 v0.4: interim, tighten after sea trial */
    c->leeway_k = 0.0;         c->leeway_max_rad = 15.0 * DEG;
    c->use_current = true;

    c->cur_tau_s = 600.0;      c->cur_stw_min = 1.0 * KN;
    c->cur_rot_max = 10.0 * DEG / 60.0;                 c->cur_warm_s = 600.0;

    c->logf_stw = 0.3 * KN;    c->logf_sog = 2.0 * KN;  c->logf_time_s = 60.0;

    c->hdg_stale_s = 5.0;      c->hdg_hold_s = 120.0;   c->hdg_lost_k = 3.0;
    c->heading_is_gnss_based = false;
    c->dev_enable = false;
    c->wmm_fallback_year = 2027.0;

    c->drleg_s = 3600.0;
    c->true_wind_source = NC_TW_OWN;
    c->wind_heel_correct = false;
    c->draft_m = 0.0;          c->xdcr_depth_m = 0.0;   c->keel_offset_m = 0.0;
}

/* ------------------------------------------------------------------------ */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------ */

/** Values derived from one snapshot, shared by the step stages. */
typedef struct {
    const bd_snapshot_t *s;
    nd_time_ms_t now;
    double dt;            /**< s since the previous step (0 on the first) */
    double fix_age;       /**< s, INFINITY without a fix */
    bool   fix_fresh;     /**< age <= g1_susp_s */
    bool   stw_f;         /**< STW fresh */
    double stw;
    bool   stw_susp;      /**< STW < logf_stw while SOG > logf_sog */
    bool   use_est;       /**< EP speed from STW_est */
    bool   hold;          /**< heading lost, still within hdg_hold_s */
    bool   dr_possible;   /**< heading available or held */
    double hdg_dr;        /**< heading used for DR (NAN if none) */
    bool   utc_new, utc_plausible;
    double utc_v;
    nd_time_ms_t utc_t;
    bool   entered_trusted;
    bool   var_cand_ok, sens_cand_ok;  /**< TRUSTED variation, committed only if still TRUSTED */
    double var_cand, sens_cand;
} ctx_t;

static bool is_fresh(const ctx_t *x, nd_field_t f)
{
    const nd_value_t *v = &x->s->f[f];
    return bd_is_fresh(v, f, x->now) && isfinite(v->v);
}

static double val(const ctx_t *x, nd_field_t f) { return x->s->f[f].v; }

static bool fresh_within(const nd_value_t *v, nd_time_ms_t now, double max_s)
{
    if (v->t == 0 || !isfinite(v->v)) return false;
    if (v->t >= now) return true;
    return (double)(now - v->t) <= max_s * 1000.0;
}

static double age_s(nd_time_ms_t t, nd_time_ms_t now)
{
    return now > t ? (double)(now - t) / 1000.0 : 0.0;
}

/** Runs a continuous-condition timer. Returns seconds the condition has held (0 if false). */
static double timer_run(nc_timer_t *tm, bool cond, nd_time_ms_t now)
{
    if (!cond) { tm->on = false; return 0.0; }
    if (!tm->on) { tm->on = true; tm->t = now; }
    return age_s(tm->t, now);
}

static nd_vec2_t vadd(nd_vec2_t a, nd_vec2_t b) { nd_vec2_t r = {a.e + b.e, a.n + b.n}; return r; }
static nd_vec2_t vsub(nd_vec2_t a, nd_vec2_t b) { nd_vec2_t r = {a.e - b.e, a.n - b.n}; return r; }
static nd_vec2_t vscale(nd_vec2_t a, double k) { nd_vec2_t r = {a.e * k, a.n * k}; return r; }
static double    vlen(nd_vec2_t a) { return hypot(a.e, a.n); }
static const nd_vec2_t VZERO = {0.0, 0.0};

static nd_vec2_t ema_val(const nc_ema_t *e)
{
    if (e->norm <= 0.0) return VZERO;
    return vscale(e->m, 1.0 / e->norm);
}

static bool ep_mode(nd_integrity_t s)
{
    return s == ND_INTEGRITY_REJECTED || s == ND_INTEGRITY_LOST || s == ND_INTEGRITY_EP_INVALID;
}

static void emit(nc_t *nc, nd_event_type_t type, nd_time_ms_t now,
                 int32_t a, int32_t b, int32_t c, double f, double g, nd_pos_t pos)
{
    if (!nc->sink) return;
    nd_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type; ev.time = now; ev.a = a; ev.b = b; ev.c = c;
    ev.f = f; ev.g = g; ev.pos = pos;
    nc->sink(&ev, nc->sink_ctx);
}

static const nd_pos_t NOPOS = {0.0, 0.0};

static void set_state(nc_t *nc, nd_integrity_t s, nd_time_ms_t now)
{
    if (s == nc->state) return;
    nd_integrity_t old = nc->state;
    if (ep_mode(s) && !ep_mode(old)) nc->ep_mode_since = now;
    nc->state = s;
    nc->state_since = now;
    nc->clean_t.on = false;
    nc->rec_t.on = false;
    emit(nc, ND_EV_INTEGRITY_CHANGED, now, (int32_t)old, (int32_t)s, (int32_t)nc->bits, 0.0, 0.0, NOPOS);
}

static void clear_anchors(nc_t *nc)
{
    for (int i = 0; i < NC_ANCHOR_MAX; i++) nc->anc[i].used = false;
    nc->g3b_idx = -1;
}

static void reset_g3(nc_t *nc)
{
    nc->g3_s = nc->g3_r = nc->g3_eval = nc->inside_r = false;
    nc->g3_t.on = false;
    nc->g3b_idx = -1;
}

/** Trusted fix = the current GNSS fix; EP/DR advanced from the fix time to now. */
static void anchor_at_fix(nc_t *nc, nd_time_ms_t now)
{
    double back = age_s(nc->fix_t, now);
    nc->ep = nm_dead_reckon(nc->fix, nc->v_ep, back);
    nc->dr = nm_dead_reckon(nc->fix, nc->v_water, back);
    nc->anchor = nc->fix;
    nc->anchor_t = nc->fix_t;
    nc->r = nc->cfg.r_fix_m;
    nc->drun = 0.0;
    nc->ep_valid = true;
    nc->ep_t = now;
}

static double clk_at(const nc_t *nc, nd_time_ms_t t)
{
    return (double)nc->clk_utc + ((double)(int64_t)t - (double)(int64_t)nc->clk_mono);
}

static void clk_set(nc_t *nc, double utc, nd_time_ms_t t, nc_clock_src_t src)
{
    nc->clk_utc = (nd_utc_ms_t)llround(utc);
    nc->clk_mono = t;
    nc->clk_src = src;
}

static double wmm_var(const nc_t *nc, nd_pos_t p, nd_time_ms_t now, bool *ok)
{
    double year = nc->cfg.wmm_fallback_year;
    if (nc->clk_src != NC_CLK_NONE) {
        double y = nm_wmm_decimal_year((nd_utc_ms_t)llround(clk_at(nc, now)));
        if (isfinite(y)) year = y;
    }
    if (year < NM_WMM_EPOCH) year = NM_WMM_EPOCH;
    if (year > NM_WMM_VALID_UNTIL - 0.001) year = NM_WMM_VALID_UNTIL - 0.001;
    double d = NAN;
    *ok = nm_wmm_declination(p.lat_deg, p.lon_deg, 0.0, year, &d) == ND_OK && isfinite(d);
    return d;
}

static double dev_table(const nc_config_t *c, double mag)
{
    double x = nm_wrap_2pi(mag) / (ND_PI / 4.0);
    int i = (int)floor(x);
    double f = x - (double)i;
    i = ((i % 8) + 8) % 8;
    int j = (i + 1) % 8;
    return c->dev_rad[i] * (1.0 - f) + c->dev_rad[j] * f;
}

/* ------------------------------------------------------------------------ */
/* Init / config                                                             */
/* ------------------------------------------------------------------------ */

nd_err_t nc_init(nc_t *nc, const nc_config_t *cfg, nd_event_sink_fn sink, void *ctx)
{
    if (!nc) return ND_ERR_ARG;
    memset(nc, 0, sizeof(*nc));
    if (cfg) nc->cfg = *cfg; else nc_config_defaults(&nc->cfg);
    nc->sink = sink;
    nc->sink_ctx = ctx;
    nc->state = ND_INTEGRITY_UNKNOWN;
    nc->sog = nc->cog = NAN;
    nc->speed = NAN;
    nc->var = NAN;
    nc->hdg_true = nc->hdg_last = NAN;
    nc->innov_m = NAN;
    nc->g3b_idx = -1;
    nc->gnss_ep_dist = nc->gnss_ep_brg = NAN;
    nc->clk_src = NC_CLK_NONE;
    return ND_OK;
}

nd_err_t nc_set_config(nc_t *nc, const nc_config_t *cfg)
{
    if (!nc || !cfg) return ND_ERR_ARG;
    nc->cfg = *cfg;
    return ND_OK;
}

/* ------------------------------------------------------------------------ */
/* Step stages                                                               */
/* ------------------------------------------------------------------------ */

static void read_gnss(nc_t *nc, ctx_t *x)
{
    const nd_value_t *lat = &x->s->f[ND_F_GNSS_LAT];
    const nd_value_t *lon = &x->s->f[ND_F_GNSS_LON];
    nc->fix_new = false;
    if (lat->t != 0 && lon->t != 0 && isfinite(lat->v) && isfinite(lon->v) &&
        fabs(lat->v) <= 90.0 && fabs(lon->v) <= 180.0 &&
        (!nc->have_fix || lat->t != nc->fix_t)) {
        nc->prev = nc->fix;
        nc->prev_t = nc->fix_t;
        nc->have_prev = nc->have_fix;
        nc->fix.lat_deg = lat->v;
        nc->fix.lon_deg = lon->v;
        nc->fix_t = lat->t;
        nc->have_fix = true;
        nc->fix_new = true;
    }
    x->fix_age = nc->have_fix ? age_s(nc->fix_t, x->now) : INFINITY;
    x->fix_fresh = x->fix_age <= nc->cfg.g1_susp_s;
    nc->sog = is_fresh(x, ND_F_GNSS_SOG) ? val(x, ND_F_GNSS_SOG) : NAN;
    nc->cog = is_fresh(x, ND_F_GNSS_COG) ? val(x, ND_F_GNSS_COG) : NAN;
    nc->sog_t = x->s->f[ND_F_GNSS_SOG].t;
    nc->cog_t = x->s->f[ND_F_GNSS_COG].t;
}

/** F-HDG-2 / F-HDG-5: which variation to use. */
static void update_variation(nc_t *nc, ctx_t *x)
{
    bool sens = is_fresh(x, ND_F_VARIATION_SENSOR);
    bool ok = false;
    double v = NAN;
    nc->flags &= ~(NC_FL_VAR_FROZEN | NC_FL_VAR_PROVISIONAL);

    if (nc->state == ND_INTEGRITY_TRUSTED) {
        if (sens) {
            v = val(x, ND_F_VARIATION_SENSOR); ok = true;
            x->sens_cand = v; x->sens_cand_ok = true;
        } else if (x->fix_fresh) {
            v = wmm_var(nc, nc->fix, x->now, &ok);
        } else if (nc->ep_valid) {
            v = wmm_var(nc, nc->ep, x->now, &ok);
        }
        if (!ok && nc->var_good_ok) { v = nc->var_good; ok = true; }
        if (ok) { x->var_cand = v; x->var_cand_ok = true; }
    } else if (nc->var_good_ok) {
        /* GNSS not trusted: freeze the last good value (a spoofed position
         * must not change the heading used for DR). */
        v = nc->var_good; ok = true;
        nc->flags |= NC_FL_VAR_FROZEN;
    } else {
        /* Never trusted yet (boot): best available, flagged provisional. */
        if (nc->ep_valid) v = wmm_var(nc, nc->ep, x->now, &ok);
        if (!ok && x->fix_fresh) v = wmm_var(nc, nc->fix, x->now, &ok);
        if (!ok && sens) { v = val(x, ND_F_VARIATION_SENSOR); ok = true; }
        if (ok) nc->flags |= NC_FL_VAR_PROVISIONAL;
    }
    nc->var_ok = ok;
    nc->var = ok ? v : NAN;
}

/** F-HDG-1/5 and §6.9 heading loss. */
static void update_heading(nc_t *nc, ctx_t *x)
{
    const nc_config_t *c = &nc->cfg;
    bool mag_f  = fresh_within(&x->s->f[ND_F_HDG_MAG], x->now, c->hdg_stale_s);
    bool true_f = fresh_within(&x->s->f[ND_F_HDG_TRUE_SENSOR], x->now, c->hdg_stale_s);
    nc->hdg_ok = false;
    nc->flags &= ~NC_FL_HDG_BACKCOMP;

    if (mag_f && nc->var_ok) {
        double mag = val(x, ND_F_HDG_MAG);
        double dev = 0.0;
        if (c->dev_enable) dev = dev_table(c, mag);
        else if (is_fresh(x, ND_F_DEVIATION_SENSOR)) dev = val(x, ND_F_DEVIATION_SENSOR);
        nc->hdg_true = nm_wrap_2pi(mag + dev + nc->var);
        nc->hdg_ok = true;
    } else if (true_f) {
        double t = val(x, ND_F_HDG_TRUE_SENSOR);
        if (nc->var_ok) {
            /* Back-compute magnetic with the source's variation while trusted,
             * else with the last good one (F-HDG-5); then apply ours. */
            double back;
            if (nc->state == ND_INTEGRITY_TRUSTED && is_fresh(x, ND_F_VARIATION_SENSOR))
                back = val(x, ND_F_VARIATION_SENSOR);
            else if (nc->var_sens_good_ok)
                back = nc->var_sens_good;
            else
                back = nc->var;
            nc->hdg_true = nm_wrap_2pi(t - back + nc->var);
            nc->flags |= NC_FL_HDG_BACKCOMP;
        } else {
            nc->hdg_true = nm_wrap_2pi(t);
        }
        nc->hdg_ok = true;
    }

    if (nc->hdg_ok) {
        if (nc->hdg_lost) {
            nc->hdg_lost = false;
            emit(nc, ND_EV_HEADING_RESTORED, x->now, (int32_t)nc->state, 0, 0, 0.0, 0.0, NOPOS);
        }
        nc->hdg_seen = true;
        nc->hdg_last = nc->hdg_true;
    } else {
        nc->hdg_true = NAN;
        if (nc->hdg_seen && !nc->hdg_lost) {
            nc->hdg_lost = true;
            nc->hdg_lost_t = x->now;
            emit(nc, ND_EV_HEADING_LOST, x->now, (int32_t)nc->state, 0, 0, 0.0, 0.0, NOPOS);
        }
    }
    x->hold = nc->hdg_lost && age_s(nc->hdg_lost_t, x->now) <= c->hdg_hold_s;
    x->dr_possible = nc->hdg_ok || x->hold;
    x->hdg_dr = nc->hdg_ok ? nc->hdg_true : (x->hold ? nc->hdg_last : NAN);
}

/** §6.2 speed source and velocities. */
static void update_speed(nc_t *nc, ctx_t *x)
{
    const nc_config_t *c = &nc->cfg;
    x->stw_f = is_fresh(x, ND_F_STW);
    x->stw = x->stw_f ? val(x, ND_F_STW) : NAN;
    bool sog_ok = isfinite(nc->sog);
    x->stw_susp = x->stw_f && x->stw < c->logf_stw && sog_ok && nc->sog > c->logf_sog;
    x->use_est = !x->stw_f || nc->log_failed || x->stw_susp;

    double speed = x->use_est ? (nc->stw_est_ok ? nc->stw_est : NAN) : x->stw;
    nc->flags &= ~(NC_FL_SPEED_EST | NC_FL_NO_SPEED);
    if (x->use_est && nc->stw_est_ok) nc->flags |= NC_FL_SPEED_EST;
    if (!isfinite(speed)) nc->flags |= NC_FL_NO_SPEED;
    nc->speed = speed;

    nc->v_water = VZERO;
    if (isfinite(speed) && x->dr_possible) {
        double lw = 0.0;
        if (c->leeway_k > 0.0 && speed > 1.0 * KN && is_fresh(x, ND_F_ROLL)) {
            double skn = speed * ND_MS_TO_KN;
            lw = c->leeway_k * val(x, ND_F_ROLL) / (skn * skn);
            if (lw > c->leeway_max_rad) lw = c->leeway_max_rad;
            if (lw < -c->leeway_max_rad) lw = -c->leeway_max_rad;
        }
        nc->v_water = nm_vec_from_polar(speed, x->hdg_dr + lw);
    }
    nd_vec2_t cur = ema_val(&nc->cur);
    nc->v_pred = vadd(nc->v_water, cur);
    nc->v_ep = c->use_current ? nc->v_pred : nc->v_water;
}

/** §6.2/§6.5 integration of EP, DR, anchors and the DR leg over dt. */
static void integrate(nc_t *nc, ctx_t *x)
{
    const nc_config_t *c = &nc->cfg;
    double dt = x->dt;
    if (dt <= 0.0) return;
    double sp = vlen(nc->v_water);

    if (nc->ep_valid) {
        if (x->dr_possible) {
            nc->ep = nm_dead_reckon(nc->ep, nc->v_ep, dt);
            nc->dr = nm_dead_reckon(nc->dr, nc->v_water, dt);
            double dd = sp * dt;
            double k = (nc->hdg_lost && x->hold) ? c->hdg_lost_k : 1.0;
            nc->r += k * (c->ep_a * dd + c->ep_b_ms * dt);
            nc->drun += dd;
            nc->ep_t = x->now;
        } else {
            /* No heading: the EP cannot move, but the boat can go anywhere. */
            double s = isfinite(nc->speed) ? nc->speed : (nc->stw_est_ok ? nc->stw_est : 0.0);
            nc->r += s * dt + c->ep_b_ms * dt;
        }
    }

    if (nc->hdg_ok && !x->use_est) {
        for (int i = 0; i < NC_ANCHOR_MAX; i++) {
            nc_anchor_t *a = &nc->anc[i];
            if (!a->used) continue;
            a->dr = nm_dead_reckon(a->dr, nc->v_water, dt);
            a->r += c->ep_a * sp * dt + c->ep_b_ms * dt;
            a->drun += sp * dt;
        }
    } else {
        clear_anchors(nc);
    }

    if (nc->leg.active) {
        if (nc->hdg_ok && !x->use_est) {
            nc->leg.dr = nm_dead_reckon(nc->leg.dr, nc->v_water, dt);
            nc->leg.ep = nm_dead_reckon(nc->leg.ep, vadd(nc->v_water, nc->leg.cur), dt);
            nc->leg.drun += sp * dt;
        } else {
            nc->leg.active = false;   /* aborted: no ground truth for the DR */
        }
    }
}

/** G1–G11. Sets nc->bits. */
static void run_checks(nc_t *nc, ctx_t *x)
{
    const nc_config_t *c = &nc->cfg;
    nc_check_bits_t b = 0;
    nd_time_ms_t now = x->now;

    /* G1 data present */
    bool g1r = x->fix_age > c->g1_rej_s;
    if (g1r) b |= NC_CHK(1) | NC_CHK_REJ(1);
    else if (x->fix_age > c->g1_susp_s) b |= NC_CHK(1);
    if (g1r) {
        reset_g3(nc);
        nc->g4_s = nc->g4_r = false;
        nc->frozen_s = 0.0;
    }

    /* G2 fix quality */
    if (is_fresh(x, ND_F_GNSS_FIX_TYPE)) {
        int ft = (int)val(x, ND_F_GNSS_FIX_TYPE);
        if (ft == ND_FIX_NONE || ft >= ND_FIX_ESTIMATED || ft < 0) b |= NC_CHK(2) | NC_CHK_REJ(2);
    }
    if (is_fresh(x, ND_F_GNSS_SATS)) {
        double s = val(x, ND_F_GNSS_SATS);
        if (s < c->g2_sats_rej) b |= NC_CHK(2) | NC_CHK_REJ(2);
        else if (s < c->g2_sats_susp) b |= NC_CHK(2);
    }
    if (is_fresh(x, ND_F_GNSS_HDOP) && val(x, ND_F_GNSS_HDOP) > c->g2_hdop_susp) b |= NC_CHK(2);

    /* G3, G4, G11: evaluated on each new fix and held until the next one */
    if (nc->fix_new) {
        double back = age_s(nc->fix_t, now);

        nc->g4_s = nc->g4_r = false;
        if (nc->have_prev && nc->fix_t > nc->prev_t) {
            double dtf = (double)(nc->fix_t - nc->prev_t) / 1000.0;
            double d = nm_distance_m(nc->prev, nc->fix) - c->g4_noise_m;
            double v = (d > 0.0 ? d : 0.0) / dtf;
            nc->g4_s = v > c->g4_susp_ms;
            nc->g4_r = v > c->g4_rej_ms;
        }

        nc->g3_s = nc->g3_r = nc->g3_eval = false;
        nc->g3b_idx = -1;
        if (nc->ep_valid) {
            nd_pos_t pred = nm_dead_reckon(nc->ep, x->dr_possible ? nc->v_ep : VZERO, -back);
            double innov = nm_distance_m(pred, nc->fix);
            double sig = nc->r;
            nc->innov_m = innov;
            nc->g3_s = innov > fmax(c->g3_susp_m, c->g3_susp_k * sig);
            nc->g3_r = innov > fmax(c->g3_rej_m, c->g3_rej_k * sig);
            nc->inside_r = innov <= nc->r;
            nc->g3_eval = true;
            nc->gnss_ep_dist = nm_distance_m(nc->ep, nc->fix);
            nc->gnss_ep_brg = nm_bearing_rad(nc->ep, nc->fix);
            nc->gnss_ep_ok = true;

            /* Long baseline: predictions from the trusted fixes of the last
             * g3_window_s with the current frozen at each of them. A 1-s
             * baseline cannot see a slow drag (§13.2 c). */
            if (nc->state == ND_INTEGRITY_TRUSTED && c->g3_window_s > 0.0) {
                for (int i = 0; i < NC_ANCHOR_MAX; i++) {
                    nc_anchor_t *a = &nc->anc[i];
                    if (!a->used || nc->fix_t <= a->t0) continue;
                    double age = (double)(nc->fix_t - a->t0) / 1000.0;
                    if (age < c->g3_anchor_s) continue;
                    nd_pos_t p = nm_dead_reckon(a->dr, nc->v_water, -back);
                    p = nm_dead_reckon(p, ema_val(&a->cur), age);
                    double in = nm_distance_m(p, nc->fix);
                    if (in > fmax(c->g3_susp_m, c->g3_susp_k * a->r)) {
                        nc->g3_s = true;
                        if (nc->g3b_idx < 0 || a->t0 < nc->anc[nc->g3b_idx].t0) nc->g3b_idx = i;
                    }
                    if (in > fmax(c->g3_rej_m, c->g3_rej_k * a->r)) nc->g3_r = true;
                }
            }
        }

        if (nc->have_prev && nc->fix.lat_deg == nc->prev.lat_deg &&
            nc->fix.lon_deg == nc->prev.lon_deg && nc->fix_t > nc->prev_t) {
            if (x->stw_f && x->stw > c->g11_stw_min)
                nc->frozen_s += (double)(nc->fix_t - nc->prev_t) / 1000.0;
            else
                nc->frozen_s = 0.0;
        } else {
            nc->frozen_s = 0.0;
        }
    }
    if (nc->g3_s) b |= NC_CHK(3);
    if (nc->g3_r || timer_run(&nc->g3_t, nc->g3_s, now) >= c->g3_rej_s) b |= NC_CHK(3) | NC_CHK_REJ(3);
    if (nc->g4_r) b |= NC_CHK(4) | NC_CHK_REJ(4);
    else if (nc->g4_s) b |= NC_CHK(4);

    /* G5 SOG vs EP speed, G6 COG vs CTW + current: need an independent EP velocity */
    bool vel_ok = nc->hdg_ok && !x->use_est && !x->stw_susp && isfinite(nc->sog);
    double d5 = vel_ok ? fabs(nc->sog - vlen(nc->v_pred)) : 0.0;
    if (timer_run(&nc->g5r_t, vel_ok && d5 > c->g5_rej_ms, now) >= c->g5_time_s) b |= NC_CHK(5) | NC_CHK_REJ(5);
    if (timer_run(&nc->g5s_t, vel_ok && d5 > c->g5_susp_ms, now) >= c->g5_time_s) b |= NC_CHK(5);

    bool g6_ok = nc->hdg_ok && !x->use_est && x->stw_f && x->stw > c->g6_stw_min && isfinite(nc->cog);
    bool g6c = false;
    if (g6_ok) {
        double crs;
        nm_vec_to_polar(nc->v_pred, NULL, &crs);
        g6c = fabs(nm_angle_diff(nc->cog, crs)) > c->g6_susp_rad;
    }
    if (timer_run(&nc->g6_t, g6c, now) >= c->g6_time_s) b |= NC_CHK(6);

    /* G7 time */
    const nd_value_t *u = &x->s->f[ND_F_GNSS_UTC];
    x->utc_new = false;
    if (is_fresh(x, ND_F_GNSS_UTC)) {
        if (u->t != nc->utc_t) {
            nc->utc_t = u->t;
            x->utc_new = true;
            x->utc_v = u->v;
            x->utc_t = u->t;
            x->utc_plausible = u->v >= (double)UTC_MIN_MS;
            double m = 0.0;
            if (nc->clk_src != NC_CLK_NONE) m = fmax(m, fabs(u->v - clk_at(nc, u->t)));
            if (is_fresh(x, ND_F_AIS_BASE_UTC)) {
                const nd_value_t *a = &x->s->f[ND_F_AIS_BASE_UTC];
                double ais_at = a->v + ((double)(int64_t)u->t - (double)(int64_t)a->t);
                m = fmax(m, fabs(u->v - ais_at));
            }
            nc->g7_s = !x->utc_plausible || m > c->g7_susp_s * 1000.0;
            nc->g7_r = !x->utc_plausible || m > c->g7_rej_s * 1000.0;
        }
    } else {
        nc->g7_s = nc->g7_r = false;
    }
    if (nc->g7_r) b |= NC_CHK(7) | NC_CHK_REJ(7);
    else if (nc->g7_s) b |= NC_CHK(7);

    /* G8 altitude */
    if (is_fresh(x, ND_F_GNSS_ALT)) {
        double alt = fabs(val(x, ND_F_GNSS_ALT));
        if (alt > c->g8_rej_m) b |= NC_CHK(8) | NC_CHK_REJ(8);
        else if (alt > c->g8_susp_m) b |= NC_CHK(8);
    }

    /* G9 second GNSS (inactive unless configured) */
    nc->g9_s = nc->g9_r = false;
    if (c->has_second_gnss && nc->g2nd_ok && x->fix_fresh &&
        age_s(nc->g2nd_t, now) <= c->g1_susp_s) {
        double d = nm_distance_m(nc->fix, nc->g2nd);
        nc->g9_s = d > c->g9_susp_m;
        /* Reject ours only if the other source is the one consistent with EP. */
        if (d > c->g9_rej_m && nc->ep_valid &&
            nm_distance_m(nc->fix, nc->ep) > nm_distance_m(nc->g2nd, nc->ep))
            nc->g9_r = true;
    }
    if (nc->g9_r) b |= NC_CHK(9) | NC_CHK_REJ(9);
    else if (nc->g9_s) b |= NC_CHK(9);

    /* G10 SNR pattern (suspect only) */
    if (is_fresh(x, ND_F_GNSS_SNR_MIN) && is_fresh(x, ND_F_GNSS_SNR_MAX) &&
        is_fresh(x, ND_F_GNSS_SATS_VIEW) && val(x, ND_F_GNSS_SATS_VIEW) >= c->g10_min_sats) {
        double lo = val(x, ND_F_GNSS_SNR_MIN), hi = val(x, ND_F_GNSS_SNR_MAX);
        if (hi - lo <= 2.0 * c->g10_span_db && lo > c->g10_snr_min) b |= NC_CHK(10);
    }

    /* G11 frozen */
    if (nc->frozen_s >= c->g11_rej_s) b |= NC_CHK(11) | NC_CHK_REJ(11);
    else if (nc->frozen_s >= c->g11_susp_s) b |= NC_CHK(11);

    nc->bits = b;
}

/** Roll the EP back to the long-baseline anchor that tripped G3. */
static void rollback_to_anchor(nc_t *nc, int idx, nd_time_ms_t now)
{
    nc_anchor_t *a = &nc->anc[idx];
    double age = age_s(a->t0, now);
    nd_vec2_t cur = ema_val(&a->cur);
    nc->dr = a->dr;
    nc->ep = nm_dead_reckon(a->dr, nc->cfg.use_current ? cur : VZERO, age);
    nc->r = a->r;
    nc->drun = a->drun;
    nc->anchor = a->start;
    nc->anchor_t = a->t0;
    nc->cur = a->cur;
    nc->ep_t = now;
}

static nd_integrity_t ep_state(const nc_t *nc, const ctx_t *x)
{
    if (!x->dr_possible) return ND_INTEGRITY_EP_INVALID;
    return (nc->bits & NC_CHK_REJ(1)) ? ND_INTEGRITY_LOST : ND_INTEGRITY_REJECTED;
}

/** §6.6 state machine. */
static void state_machine(nc_t *nc, ctx_t *x)
{
    const nc_config_t *c = &nc->cfg;
    nd_time_ms_t now = x->now;
    nc_check_bits_t R = nc->bits & NC_CHK_REJ_MASK;
    nc_check_bits_t S = nc->bits & NC_CHK_SUSP_MASK;
    x->entered_trusted = false;
    nc->flags &= ~NC_FL_GNSS_OUTSIDE_R;

    switch (nc->state) {
    case ND_INTEGRITY_UNKNOWN:
        if (timer_run(&nc->clean_t, x->fix_fresh && !R && !S, now) >= c->startup_s) {
            set_state(nc, ND_INTEGRITY_TRUSTED, now);
            x->entered_trusted = true;
        }
        break;

    case ND_INTEGRITY_TRUSTED:
        if (R) {
            set_state(nc, ep_state(nc, x), now);
        } else if (S) {
            if ((S & NC_CHK(3)) && nc->g3b_idx >= 0) rollback_to_anchor(nc, nc->g3b_idx, now);
            set_state(nc, ND_INTEGRITY_SUSPECT, now);
        }
        break;

    case ND_INTEGRITY_SUSPECT: {
        /* Hysteresis on G3: the trusted fix was frozen, so returning to
         * TRUSTED (which re-anchors on GNSS) needs GNSS back within
         * max(g3_susp_m, r(t)) of the EP, not just below 3 sigma.
         * Otherwise a drag sitting just under 3 sigma would be accepted. */
        bool consistent = !nc->g3_eval || nc->innov_m <= fmax(c->g3_susp_m, nc->r);
        if (R) {
            set_state(nc, ep_state(nc, x), now);
        } else if (timer_run(&nc->clean_t, x->fix_fresh && !S && consistent, now) >= c->clear_s) {
            set_state(nc, ND_INTEGRITY_TRUSTED, now);
            x->entered_trusted = true;
        }
        break;
    }

    case ND_INTEGRITY_REJECTED:
    case ND_INTEGRITY_LOST:
    case ND_INTEGRITY_EP_INVALID: {
        const nc_check_bits_t block = NC_CHK(7) | NC_CHK(8) | NC_CHK(9) | NC_CHK(10);
        bool hdop_ok = is_fresh(x, ND_F_GNSS_HDOP) && val(x, ND_F_GNSS_HDOP) <= c->rec_hdop;
        bool rec = nc->ep_valid && x->fix_fresh && nc->g3_eval && nc->inside_r &&
                   hdop_ok && !R && !(S & block);
        if (x->fix_fresh && nc->g3_eval && !nc->inside_r) nc->flags |= NC_FL_GNSS_OUTSIDE_R;
        if (timer_run(&nc->rec_t, rec, now) >= c->rec_s) {
            set_state(nc, ND_INTEGRITY_TRUSTED, now);
            x->entered_trusted = true;
        } else {
            nd_integrity_t s = ep_state(nc, x);
            if (s != nc->state) {
                /* keep the running recovery timer across LOST <-> REJECTED <-> EP_INVALID */
                nc_timer_t keep = nc->rec_t;
                set_state(nc, s, now);
                nc->rec_t = keep;
            }
        }
        break;
    }
    default:
        set_state(nc, ND_INTEGRITY_UNKNOWN, now);
        break;
    }

    if (nc->state != ND_INTEGRITY_TRUSTED) clear_anchors(nc);
    if (x->entered_trusted) {
        reset_g3(nc);
        clear_anchors(nc);
        nc->g5s_t.on = nc->g5r_t.on = nc->g6_t.on = false;
    }
}

static void leg_start(nc_t *nc, nd_time_ms_t now, bool manual)
{
    double back = age_s(nc->fix_t, now);
    nc_leg_t *l = &nc->leg;
    l->active = true;
    l->manual = manual;
    l->t0 = nc->fix_t;
    l->start = nc->fix;
    l->cur = ema_val(&nc->cur);
    l->dr = nm_dead_reckon(nc->fix, nc->v_water, back);
    l->ep = nm_dead_reckon(nc->fix, vadd(nc->v_water, l->cur), back);
    l->drun = 0.0;
}

static void leg_errors(const nc_t *nc, nd_time_ms_t now, double *ep_err, double *ep_brg, double *dr_err)
{
    const nc_leg_t *l = &nc->leg;
    double back = age_s(nc->fix_t, now);
    nd_pos_t ep = nm_dead_reckon(l->ep, vadd(nc->v_water, l->cur), -back);
    nd_pos_t dr = nm_dead_reckon(l->dr, nc->v_water, -back);
    *ep_err = nm_distance_m(nc->fix, ep);
    *ep_brg = nm_bearing_rad(nc->fix, ep);
    *dr_err = nm_distance_m(nc->fix, dr);
}

static void leg_finish(nc_t *nc, nd_time_ms_t now)
{
    nc_leg_result_t r;
    memset(&r, 0, sizeof(r));
    leg_errors(nc, now, &r.ep_err_m, &r.ep_err_brg, &r.dr_err_m);
    r.t_end = now;
    r.dur_s = age_s(nc->leg.t0, now);
    r.drun_m = nc->leg.drun;
    r.ep_err_pct = r.drun_m > 1.0 ? 100.0 * r.ep_err_m / r.drun_m : NAN;
    nc->hist[nc->hist_head] = r;
    nc->hist_head = (nc->hist_head + 1) % NC_LEG_HIST;
    if (nc->hist_n < NC_LEG_HIST) nc->hist_n++;
    nc->leg.active = false;
    emit(nc, ND_EV_DR_LEG_DONE, now, 0, 0, 0, r.ep_err_m, r.drun_m, nc->fix);
}

/** Everything that follows the state decision. */
static void post_state(nc_t *nc, ctx_t *x)
{
    const nc_config_t *c = &nc->cfg;
    nd_time_ms_t now = x->now;
    bool trusted = nc->state == ND_INTEGRITY_TRUSTED;
    bool sog_ok = isfinite(nc->sog), cog_ok = isfinite(nc->cog);

    /* Variation chosen while TRUSTED becomes "last good" only if the step
     * ended TRUSTED (a spoofed 127258 arriving with the jump is not kept). */
    if (trusted) {
        if (x->var_cand_ok) { nc->var_good = x->var_cand; nc->var_good_ok = true; }
        if (x->sens_cand_ok) { nc->var_sens_good = x->sens_cand; nc->var_sens_good_ok = true; }
    }

    /* Trusted fix updated each fix while TRUSTED (never in SUSPECT). */
    if (trusted && x->fix_fresh && (nc->fix_new || x->entered_trusted)) anchor_at_fix(nc, now);

    /* §6.3 current */
    bool cur_upd = false;
    if (trusted && nc->hdg_ok && x->stw_f && !nc->log_failed && !x->stw_susp &&
        x->stw > c->cur_stw_min && sog_ok && cog_ok && x->fix_fresh && nc->fix_new && x->dt > 0.0) {
        /* one sample per new GNSS fix, weighted by the fix interval */
        double dtf = (nc->have_prev && nc->fix_t > nc->prev_t)
                   ? (double)(nc->fix_t - nc->prev_t) / 1000.0 : x->dt;
        if (dtf > 10.0) dtf = 10.0;
        nd_vec2_t raw = vsub(nm_vec_from_polar(nc->sog, nc->cog), nc->v_water);
        double al = 1.0 - exp(-dtf / c->cur_tau_s);
        nc->cur.m = vadd(vscale(nc->cur.m, 1.0 - al), vscale(raw, al));
        nc->cur.norm = nc->cur.norm * (1.0 - al) + al;
        nc->cur.time_s += dtf;
        cur_upd = true;
    }
    nc->rot = is_fresh(x, ND_F_ROT) ? val(x, ND_F_ROT) : NAN;
    nc->flags &= ~(NC_FL_CUR_LOW_CONF | NC_FL_CUR_FROZEN);
    if (!cur_upd) nc->flags |= NC_FL_CUR_FROZEN;
    if (nc->cur.time_s < c->cur_warm_s || (isfinite(nc->rot) && fabs(nc->rot) > c->cur_rot_max))
        nc->flags |= NC_FL_CUR_LOW_CONF;

    /* STW_est = |v_GPS - v_current| (§6.2), learnt while GNSS is trusted. */
    if (trusted && sog_ok && cog_ok && x->fix_fresh) {
        nc->stw_est = vlen(vsub(nm_vec_from_polar(nc->sog, nc->cog), ema_val(&nc->cur)));
        nc->stw_est_ok = true;
    }

    /* Log failed: STW < 0.3 kn (or missing) while SOG > 2 kn for 60 s, trusted GNSS. */
    bool lf = trusted && sog_ok && nc->sog > c->logf_sog && (!x->stw_f || x->stw < c->logf_stw);
    if (timer_run(&nc->logf_t, lf, now) >= c->logf_time_s && !nc->log_failed) {
        nc->log_failed = true;
        nc->logf_clear_t.on = false;
        emit(nc, ND_EV_LOG_FAILED, now, 0, 0, 0, x->stw_f ? x->stw : NAN, nc->sog, NOPOS);
    }
    if (nc->log_failed &&
        timer_run(&nc->logf_clear_t, x->stw_f && x->stw >= c->logf_stw, now) >= c->logf_time_s)
        nc->log_failed = false;
    if (nc->log_failed) nc->flags |= NC_FL_LOG_FAILED; else nc->flags &= ~NC_FL_LOG_FAILED;

    /* Long-baseline anchors (G3) */
    if (trusted && nc->hdg_ok && !x->use_est && c->g3_window_s > 0.0 && nc->fix_new &&
        x->fix_fresh && (nc->cur.time_s >= c->g3_anchor_s || !c->use_current)) {
        int slot = -1;
        bool any = false;
        for (int i = 0; i < NC_ANCHOR_MAX; i++) {
            nc_anchor_t *a = &nc->anc[i];
            if (a->used && age_s(a->t0, now) > c->g3_window_s + c->g3_anchor_s) a->used = false;
            if (a->used) any = true;
        }
        if (!any || age_s(nc->anc_last, now) >= c->g3_anchor_s) {
            for (int i = 0; i < NC_ANCHOR_MAX; i++) {
                if (!nc->anc[i].used) { slot = i; break; }
                if (slot < 0 || nc->anc[i].t0 < nc->anc[slot].t0) slot = i;
            }
            nc_anchor_t *a = &nc->anc[slot];
            a->used = true;
            a->t0 = nc->fix_t;
            a->start = nc->fix;
            a->dr = nm_dead_reckon(nc->fix, nc->v_water, age_s(nc->fix_t, now));
            a->r = c->r_fix_m;
            a->drun = 0.0;
            a->cur = nc->cur;
            nc->anc_last = now;
        }
    }

    /* §6.7 DR legs */
    if (nc->leg.active && !trusted) nc->leg.active = false;
    if (trusted && x->fix_fresh && nc->hdg_ok && !x->use_est) {
        if (!nc->leg.active) leg_start(nc, now, false);
        else if (age_s(nc->leg.t0, now) >= c->drleg_s) { leg_finish(nc, now); leg_start(nc, now, false); }
    }

    /* §6.8 clock: AIS base-station UTC first, GNSS only while trusted and G7 clean */
    const nd_value_t *a = &x->s->f[ND_F_AIS_BASE_UTC];
    if (is_fresh(x, ND_F_AIS_BASE_UTC) && a->t != nc->ais_t) {
        nc->ais_t = a->t;
        if (nc->clk_src == NC_CLK_NONE) {
            clk_set(nc, a->v, a->t, NC_CLK_AIS);
        } else if (nc->clk_src == NC_CLK_AIS) {
            if (fabs(clk_at(nc, a->t) - a->v) > 1000.0) clk_set(nc, a->v, a->t, NC_CLK_AIS);
        } else if (nc->g7_s || nc->g7_r || ep_mode(nc->state)) {
            clk_set(nc, a->v, a->t, NC_CLK_AIS);
        }
    }
    if (x->utc_new && x->utc_plausible && !nc->g7_s && !nc->g7_r &&
        (trusted || nc->clk_src == NC_CLK_NONE))
        clk_set(nc, x->utc_v, x->utc_t, NC_CLK_GNSS);

    if (c->heading_is_gnss_based) nc->flags |= NC_FL_HDG_GNSS_BASED;
    else nc->flags &= ~NC_FL_HDG_GNSS_BASED;
    if (nc->hdg_lost) nc->flags |= NC_FL_HDG_LOST; else nc->flags &= ~NC_FL_HDG_LOST;
    if (nc->hdg_lost && x->hold) nc->flags |= NC_FL_HDG_HOLD; else nc->flags &= ~NC_FL_HDG_HOLD;
}

static void put(nd_field_t f, double v, nd_time_ms_t t)
{
    if (isfinite(v)) bd_set(f, v, ND_SRC_COMPUTED, t);
    else bd_invalidate(f);
}

static void write_wind(nc_t *nc, ctx_t *x)
{
    const nc_config_t *c = &nc->cfg;
    nd_time_ms_t now = x->now;
    bool stw_ok = x->stw_f && !nc->log_failed;
    bool own_ok = is_fresh(x, ND_F_AWA) && is_fresh(x, ND_F_AWS) && stw_ok;
    bool ext_ok = is_fresh(x, ND_F_TWS_EXT) && is_fresh(x, ND_F_TWA_EXT);
    double tws = NAN, twa = NAN, twd = NAN, vmg = NAN;

    nc_wind_src_t src = NC_WIND_NONE;
    if (c->true_wind_source == NC_TW_EXT) src = ext_ok ? NC_WIND_EXT : (own_ok ? NC_WIND_OWN : NC_WIND_NONE);
    else src = own_ok ? NC_WIND_OWN : (ext_ok ? NC_WIND_EXT : NC_WIND_NONE);

    if (src == NC_WIND_OWN) {
        double heel = is_fresh(x, ND_F_ROLL) ? val(x, ND_F_ROLL) : NAN;
        if (nm_true_wind(val(x, ND_F_AWS), val(x, ND_F_AWA), x->stw, heel,
                         c->wind_heel_correct, &tws, &twa) != ND_OK) {
            tws = twa = NAN;
        }
    } else if (src == NC_WIND_EXT) {
        tws = val(x, ND_F_TWS_EXT);
        twa = nm_wrap_pi(val(x, ND_F_TWA_EXT));
    }
    if (src != NC_WIND_NONE) {
        if (nc->hdg_ok && isfinite(twa)) twd = nm_wind_direction(twa, nc->hdg_true);
        else if (src == NC_WIND_EXT && nc->state == ND_INTEGRITY_TRUSTED && is_fresh(x, ND_F_TWD_EXT))
            twd = nm_wrap_2pi(val(x, ND_F_TWD_EXT));
        if (stw_ok && isfinite(twa)) vmg = nm_vmg(x->stw, twa);
    }
    nc->wind_src = src;
    if (src == NC_WIND_EXT) nc->flags |= NC_FL_WIND_EXT; else nc->flags &= ~NC_FL_WIND_EXT;
    put(ND_F_TWS, tws, now);
    put(ND_F_TWA, twa, now);
    put(ND_F_TWD, twd, now);
    put(ND_F_VMG, vmg, now);

    /* Ground wind only from trusted SOG/COG (F-WIND-2a). */
    double gws = NAN, gwd = NAN;
    if (nc->state == ND_INTEGRITY_TRUSTED) {
        if (is_fresh(x, ND_F_AWA) && is_fresh(x, ND_F_AWS) && nc->hdg_ok &&
            isfinite(nc->sog) && isfinite(nc->cog)) {
            if (nm_ground_wind(val(x, ND_F_AWS), val(x, ND_F_AWA), nc->hdg_true,
                               nc->sog, nc->cog, &gws, &gwd) != ND_OK) gws = gwd = NAN;
        } else if (is_fresh(x, ND_F_GWS_EXT) && is_fresh(x, ND_F_GWD_EXT)) {
            gws = val(x, ND_F_GWS_EXT);
            gwd = nm_wrap_2pi(val(x, ND_F_GWD_EXT));
        }
    }
    put(ND_F_GWS, gws, now);
    put(ND_F_GWD, gwd, now);
}

static void write_depth(nc_t *nc, ctx_t *x)
{
    const nc_config_t *c = &nc->cfg;
    nc->flags &= ~NC_FL_DEPTH_NO_KEEL;
    if (!is_fresh(x, ND_F_DEPTH_TRANSDUCER)) {
        bd_invalidate(ND_F_DEPTH_KEEL);
        bd_invalidate(ND_F_DEPTH_SURFACE);
        return;
    }
    double d = val(x, ND_F_DEPTH_TRANSDUCER);
    nd_time_ms_t t = x->s->f[ND_F_DEPTH_TRANSDUCER].t;
    bool off_ok = is_fresh(x, ND_F_DEPTH_OFFSET_SENSOR);
    double off = off_ok ? val(x, ND_F_DEPTH_OFFSET_SENSOR) : 0.0;
    /* transducer depth below the waterline: config, else 128267 offset if positive */
    double xd = c->xdcr_depth_m > 0.0 ? c->xdcr_depth_m : (off_ok && off > 0.0 ? off : 0.0);
    put(ND_F_DEPTH_SURFACE, d + xd, t);
    if (c->draft_m > 0.0) {
        put(ND_F_DEPTH_KEEL, d - (c->draft_m - xd) + c->keel_offset_m, t);
    } else if (off_ok && off < 0.0) {
        put(ND_F_DEPTH_KEEL, d + off + c->keel_offset_m, t);
    } else {
        bd_invalidate(ND_F_DEPTH_KEEL);
        nc->flags |= NC_FL_DEPTH_NO_KEEL;
    }
}

static void write_outputs(nc_t *nc, ctx_t *x)
{
    nd_time_ms_t now = x->now;
    bd_set(ND_F_INTEGRITY_STATE, (double)nc->state, ND_SRC_COMPUTED, now);
    put(ND_F_VARIATION, nc->var_ok ? nc->var : NAN, now);
    put(ND_F_HDG_TRUE, nc->hdg_ok ? nc->hdg_true : NAN, now);

    bool gnss_best = (nc->state == ND_INTEGRITY_TRUSTED || nc->state == ND_INTEGRITY_SUSPECT) && x->fix_fresh;
    /* Boot (UNKNOWN): publish the unverified GNSS as best position if it passes
     * the checks that need no history, so AIS CPA works from boot. The
     * INTEGRITY_STATE field stays UNKNOWN for the UI to mark it unverified. */
    const nc_check_bits_t per_fix = NC_CHK(1) | NC_CHK(2) | NC_CHK(4) | NC_CHK(8) | NC_CHK(11);
    if (nc->state == ND_INTEGRITY_UNKNOWN && x->fix_fresh && !(nc->bits & per_fix)) gnss_best = true;
    bool ep_ok = nc->ep_valid && nc->state != ND_INTEGRITY_EP_INVALID;
    if (gnss_best) {
        bd_set(ND_F_BEST_LAT, nc->fix.lat_deg, ND_SRC_COMPUTED, nc->fix_t);
        bd_set(ND_F_BEST_LON, nc->fix.lon_deg, ND_SRC_COMPUTED, nc->fix_t);
        if (isfinite(nc->sog)) bd_set(ND_F_BEST_SOG, nc->sog, ND_SRC_COMPUTED, nc->sog_t);
        else bd_invalidate(ND_F_BEST_SOG);
        if (isfinite(nc->cog)) bd_set(ND_F_BEST_COG, nc->cog, ND_SRC_COMPUTED, nc->cog_t);
        else bd_invalidate(ND_F_BEST_COG);
    } else if (ep_ok && nc->state != ND_INTEGRITY_UNKNOWN) {
        double sp, crs;
        nm_vec_to_polar(nc->v_ep, &sp, &crs);
        bd_set(ND_F_BEST_LAT, nc->ep.lat_deg, ND_SRC_COMPUTED, now);
        bd_set(ND_F_BEST_LON, nc->ep.lon_deg, ND_SRC_COMPUTED, now);
        bd_set(ND_F_BEST_SOG, sp, ND_SRC_COMPUTED, now);
        bd_set(ND_F_BEST_COG, crs, ND_SRC_COMPUTED, now);
    } else {
        bd_invalidate(ND_F_BEST_LAT);
        bd_invalidate(ND_F_BEST_LON);
        bd_invalidate(ND_F_BEST_SOG);
        bd_invalidate(ND_F_BEST_COG);
    }

    if (ep_ok) {
        bd_set(ND_F_EP_LAT, nc->ep.lat_deg, ND_SRC_COMPUTED, now);
        bd_set(ND_F_EP_LON, nc->ep.lon_deg, ND_SRC_COMPUTED, now);
        bd_set(ND_F_EP_RADIUS, nc->r, ND_SRC_COMPUTED, now);
    } else {
        bd_invalidate(ND_F_EP_LAT);
        bd_invalidate(ND_F_EP_LON);
        bd_invalidate(ND_F_EP_RADIUS);
    }
    if (nc->gnss_ep_ok && x->fix_fresh && nc->ep_valid) {
        nc->gnss_ep_dist = nm_distance_m(nc->ep, nc->fix);
        nc->gnss_ep_brg = nm_bearing_rad(nc->ep, nc->fix);
        bd_set(ND_F_GNSS_EP_DIST, nc->gnss_ep_dist, ND_SRC_COMPUTED, now);
    } else {
        bd_invalidate(ND_F_GNSS_EP_DIST);
    }

    if (nc->cur.norm > 0.0) {
        double drift, set;
        nm_vec_to_polar(ema_val(&nc->cur), &drift, &set);
        bd_set(ND_F_CURRENT_SET, set, ND_SRC_COMPUTED, now);
        bd_set(ND_F_CURRENT_DRIFT, drift, ND_SRC_COMPUTED, now);
    }

    write_wind(nc, x);
    write_depth(nc, x);
}

nd_err_t nc_step(nc_t *nc, const bd_snapshot_t *snap, nd_time_ms_t now)
{
    if (!nc || !snap) return ND_ERR_ARG;
    ctx_t x;
    memset(&x, 0, sizeof(x));
    x.s = snap;
    x.now = now;
    if (nc->started && now > nc->last_step) x.dt = (double)(now - nc->last_step) / 1000.0;
    if (!nc->started || now > nc->last_step) nc->last_step = now;
    nc->started = true;

    read_gnss(nc, &x);
    update_variation(nc, &x);
    update_heading(nc, &x);
    update_speed(nc, &x);
    integrate(nc, &x);
    run_checks(nc, &x);
    nd_integrity_t before = nc->state;
    state_machine(nc, &x);
    if (before == ND_INTEGRITY_TRUSTED && nc->state != ND_INTEGRITY_TRUSTED) {
        /* Left TRUSTED in this step: redo variation/heading with the frozen value. */
        x.var_cand_ok = x.sens_cand_ok = false;
        update_variation(nc, &x);
        update_heading(nc, &x);
    }
    post_state(nc, &x);
    write_outputs(nc, &x);
    return ND_OK;
}

/* ------------------------------------------------------------------------ */
/* User actions                                                              */
/* ------------------------------------------------------------------------ */

nd_err_t nc_manual_fix(nc_t *nc, nd_pos_t pos, double accuracy_m, nd_time_ms_t now)
{
    if (!nc || !isfinite(pos.lat_deg) || !isfinite(pos.lon_deg) ||
        fabs(pos.lat_deg) > 90.0 || fabs(pos.lon_deg) > 180.0) return ND_ERR_ARG;
    const nc_config_t *c = &nc->cfg;
    double acc = (isfinite(accuracy_m) && accuracy_m > 0.0) ? accuracy_m : c->r_fix_manual_m;

    nc->ep = nc->dr = nc->anchor = pos;
    nc->anchor_t = nc->ep_t = now;
    nc->r = acc;
    nc->drun = 0.0;
    nc->ep_valid = true;
    clear_anchors(nc);
    reset_g3(nc);
    nc->leg.active = false;
    nc->rec_t.on = false;

    double age = nc->have_fix ? age_s(nc->fix_t, now) : INFINITY;
    bool fresh = age <= c->g1_susp_s;
    bool present = age <= c->g1_rej_s;
    bool dr_possible = nc->hdg_ok || (nc->hdg_lost && age_s(nc->hdg_lost_t, now) <= c->hdg_hold_s);
    nd_integrity_t eps = !dr_possible ? ND_INTEGRITY_EP_INVALID
                       : (present ? ND_INTEGRITY_REJECTED : ND_INTEGRITY_LOST);

    emit(nc, ND_EV_MANUAL_FIX, now, 0, 0, 0, acc, 0.0, pos);
    switch (nc->state) {
    case ND_INTEGRITY_TRUSTED:
    case ND_INTEGRITY_SUSPECT:
        if (!(fresh && nm_distance_m(nc->fix, pos) <= acc)) set_state(nc, eps, now);
        break;
    default:
        set_state(nc, eps, now);
        break;
    }
    return ND_OK;
}

nd_err_t nc_accept_gnss(nc_t *nc, nd_time_ms_t now)
{
    if (!nc) return ND_ERR_ARG;
    if (nc->state == ND_INTEGRITY_UNKNOWN) return ND_ERR_STATE;
    if (!nc->have_fix || age_s(nc->fix_t, now) > nc->cfg.g1_susp_s) return ND_ERR_STATE;
    if (nc->state == ND_INTEGRITY_TRUSTED) return ND_OK;
    anchor_at_fix(nc, now);
    reset_g3(nc);
    clear_anchors(nc);
    nc->g5s_t.on = nc->g5r_t.on = nc->g6_t.on = false;
    nc->frozen_s = 0.0;
    nc->bits &= ~(NC_CHK(3) | NC_CHK_REJ(3));
    set_state(nc, ND_INTEGRITY_TRUSTED, now);
    return ND_OK;
}

nd_err_t nc_start_dr_leg(nc_t *nc, nd_time_ms_t now)
{
    if (!nc) return ND_ERR_ARG;
    if (nc->state != ND_INTEGRITY_TRUSTED || !nc->hdg_ok || !nc->have_fix ||
        age_s(nc->fix_t, now) > nc->cfg.g1_susp_s) return ND_ERR_STATE;
    if (nc->leg.active && age_s(nc->leg.t0, now) >= 60.0) leg_finish(nc, now);
    leg_start(nc, now, true);
    return ND_OK;
}

void nc_second_gnss(nc_t *nc, nd_pos_t pos, nd_time_ms_t t)
{
    if (!nc || !isfinite(pos.lat_deg) || !isfinite(pos.lon_deg)) return;
    nc->g2nd = pos;
    nc->g2nd_t = t;
    nc->g2nd_ok = true;
}

/* ------------------------------------------------------------------------ */
/* Getters                                                                   */
/* ------------------------------------------------------------------------ */

nd_integrity_t  nc_state(const nc_t *nc)      { return nc ? nc->state : ND_INTEGRITY_UNKNOWN; }
nc_check_bits_t nc_check_bits(const nc_t *nc) { return nc ? nc->bits : 0; }
uint32_t        nc_flags(const nc_t *nc)      { return nc ? nc->flags : 0; }
nc_wind_src_t   nc_wind_source(const nc_t *nc){ return nc ? nc->wind_src : NC_WIND_NONE; }

bool nc_get_ep(const nc_t *nc, nd_pos_t *pos, double *r_m)
{
    if (!nc || !nc->ep_valid) return false;
    if (pos) *pos = nc->ep;
    if (r_m) *r_m = nc->r;
    return true;
}

bool nc_get_current(const nc_t *nc, double *set, double *drift, bool *low_conf)
{
    if (!nc || nc->cur.norm <= 0.0) return false;
    double d, s;
    nm_vec_to_polar(ema_val(&nc->cur), &d, &s);
    if (set) *set = s;
    if (drift) *drift = d;
    if (low_conf) *low_conf = (nc->flags & NC_FL_CUR_LOW_CONF) != 0;
    return true;
}

bool nc_get_gnss_ep_offset(const nc_t *nc, double *dist_m, double *brg)
{
    if (!nc || !nc->gnss_ep_ok || !nc->ep_valid) return false;
    if (dist_m) *dist_m = nc->gnss_ep_dist;
    if (brg) *brg = nc->gnss_ep_brg;
    return true;
}

void nc_get_status(const nc_t *nc, nc_status_t *o)
{
    if (!nc || !o) return;
    memset(o, 0, sizeof(*o));
    o->state = nc->state;
    o->state_since = nc->state_since;
    o->ep_mode_since = nc->ep_mode_since;
    o->bits = nc->bits;
    o->flags = nc->flags;
    o->ep_valid = nc->ep_valid;
    o->ep = nc->ep;
    o->dr = nc->dr;
    o->ep_t = nc->ep_t;
    o->r_m = nc->r;
    o->anchor = nc->anchor;
    o->anchor_t = nc->anchor_t;
    o->gnss_ep_ok = nc_get_gnss_ep_offset(nc, &o->gnss_ep_dist_m, &o->gnss_ep_brg);
    o->cur_valid = nc_get_current(nc, &o->cur_set, &o->cur_drift, NULL);
    o->variation = nc->var_ok ? nc->var : NAN;
    o->speed_used = nc->speed;
    o->wind_src = nc->wind_src;
}

void nc_get_dr_leg(const nc_t *nc, nc_leg_info_t *o)
{
    if (!nc || !o) return;
    memset(o, 0, sizeof(*o));
    o->ep_err_m = o->ep_err_brg = o->ep_err_pct = o->dr_err_m = NAN;
    if (!nc->leg.active) return;
    o->active = true;
    o->manual = nc->leg.manual;
    o->t0 = nc->leg.t0;
    o->dur_s = age_s(nc->leg.t0, nc->last_step);
    o->drun_m = nc->leg.drun;
    if (nc->have_fix) {
        leg_errors(nc, nc->last_step, &o->ep_err_m, &o->ep_err_brg, &o->dr_err_m);
        o->ep_err_pct = o->drun_m > 1.0 ? 100.0 * o->ep_err_m / o->drun_m : NAN;
    }
}

int nc_get_leg_history(const nc_t *nc, nc_leg_result_t *out, int max)
{
    if (!nc || !out || max <= 0) return 0;
    int n = nc->hist_n < max ? nc->hist_n : max;
    for (int i = 0; i < n; i++) {
        int idx = ((nc->hist_head - 1 - i) % NC_LEG_HIST + NC_LEG_HIST) % NC_LEG_HIST;
        out[i] = nc->hist[idx];
    }
    return n;
}

double nc_leg_median_pct(const nc_t *nc)
{
    if (!nc) return NAN;
    double v[NC_LEG_HIST];
    int n = 0;
    for (int i = 0; i < nc->hist_n; i++)
        if (isfinite(nc->hist[i].ep_err_pct)) v[n++] = nc->hist[i].ep_err_pct;
    if (n == 0) return NAN;
    for (int i = 1; i < n; i++) {          /* insertion sort, n <= 16 */
        double k = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > k) { v[j + 1] = v[j]; j--; }
        v[j + 1] = k;
    }
    return (n % 2) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

nd_utc_ms_t nc_utc_now(const nc_t *nc, nd_time_ms_t now, nc_clock_src_t *src)
{
    if (src) *src = nc ? nc->clk_src : NC_CLK_NONE;
    if (!nc || nc->clk_src == NC_CLK_NONE) return 0;
    return (nd_utc_ms_t)llround(clk_at(nc, now));
}

const char *nc_state_name(nd_integrity_t s)
{
    switch (s) {
    case ND_INTEGRITY_UNKNOWN:    return "UNKNOWN";
    case ND_INTEGRITY_TRUSTED:    return "TRUSTED";
    case ND_INTEGRITY_SUSPECT:    return "SUSPECT";
    case ND_INTEGRITY_REJECTED:   return "REJECTED";
    case ND_INTEGRITY_LOST:       return "LOST";
    case ND_INTEGRITY_EP_INVALID: return "EP_INVALID";
    default:                      return "?";
    }
}
