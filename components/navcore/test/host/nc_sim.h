/**
 * @file nc_sim.h
 * @brief Tiny boat + sensor simulator for the navcore host tests.
 *
 * Moves a boat with a known heading, STW, leeway and current, writes the raw
 * fields an Orca Core 2 / GST 43 / AIS 350 would send into boatdata, takes a
 * snapshot and runs nc_step(). GNSS faults: off, noise, offset (jump), drag,
 * frozen, time error. Header-only (static inline), one copy per test exe.
 */
#pragma once

#include "unity.h"
#include "nc.h"
#include "bd.h"
#include "nm_geo.h"
#include "nm_angle.h"
#include "nm_wmm.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

#define SIM_SRC   ND_SRC_N2K(1)
#define SIM_MAXEV 512
#define KNOT      ND_KN_TO_MS
#define DEGR      (ND_PI / 180.0)
#define SIM_UTC0  1782864000000.0   /* 2026-07-01T00:00:00Z */

typedef struct {
    nc_t        nc;
    nd_time_ms_t t;

    /* truth */
    nd_pos_t truth;
    double   hdg;        /**< true heading, rad */
    double   stw;        /**< true speed through water, m/s */
    double   leeway;     /**< actual leeway, rad (+ = CTW right of heading) */
    double   heel;       /**< roll sent, rad */
    double   cur_set, cur_drift;
    double   decl;       /**< WMM declination at the truth (computed each step) */

    /* sensors */
    bool     gnss_on, hdg_on, stw_on, hdg_true_only, wind_on, ext_wind_on, depth_on, ais_on;
    double   noise_m;
    double   stw_override;       /**< NAN = truth */
    double   var_sensor_override;/**< NAN = decl */
    nd_vec2_t spoof_off;         /**< metres E/N added to the GNSS position */
    nd_vec2_t drag_v;            /**< m/s: spoof_off grows by this; SOG/COG follow */
    bool     frozen;
    nd_pos_t frozen_pos;
    double   utc_err_ms;
    double   hdop, alt;
    int      sats, fix_type;
    double   snr_min, snr_max;
    double   tws, twd;           /**< true wind (from), m/s, rad */
    double   tws_ext, twa_ext;
    double   depth;

    uint32_t rng;
    nd_event_t ev[SIM_MAXEV];
    int      nev;
} sim_t;

static inline void sim_sink(const nd_event_t *ev, void *ctx)
{
    sim_t *s = (sim_t *)ctx;
    if (s->nev < SIM_MAXEV) s->ev[s->nev++] = *ev;
}

static inline double sim_rand(sim_t *s)
{
    s->rng = s->rng * 1664525u + 1013904223u;
    return ((double)(s->rng >> 8) + 0.5) / 16777216.0;
}

static inline double sim_gauss(sim_t *s)
{
    double u1 = sim_rand(s), u2 = sim_rand(s);
    return sqrt(-2.0 * log(u1)) * cos(2.0 * ND_PI * u2);
}

static inline void sim_init(sim_t *s, const nc_config_t *cfg)
{
    memset(s, 0, sizeof(*s));
    bd_init();
    nc_init(&s->nc, cfg, sim_sink, s);
    s->t = 1000;
    s->truth.lat_deg = 60.0;
    s->truth.lon_deg = 24.5;
    s->hdg = 70.0 * DEGR;
    s->stw = 6.0 * KNOT;
    s->cur_set = 200.0 * DEGR;
    s->cur_drift = 0.5 * KNOT;
    s->gnss_on = s->hdg_on = s->stw_on = true;
    s->noise_m = 2.0;
    s->stw_override = NAN;
    s->var_sensor_override = NAN;
    s->hdop = 0.9; s->alt = 20.0; s->sats = 12; s->fix_type = ND_FIX_GNSS;
    s->snr_min = 30.0; s->snr_max = 48.0;
    s->tws = 12.0 * KNOT; s->twd = 220.0 * DEGR;
    s->depth = 12.0;
    s->rng = 12345u;
}

static inline nd_vec2_t sim_ground_v(const sim_t *s)
{
    nd_vec2_t w = nm_vec_from_polar(s->stw, s->hdg + s->leeway);
    nd_vec2_t c = nm_vec_from_polar(s->cur_drift, s->cur_set);
    nd_vec2_t g = {w.e + c.e, w.n + c.n};
    return g;
}

static inline double sim_utc(const sim_t *s) { return SIM_UTC0 + (double)s->t; }

/** Advance by dt_ms, write sensors, run nc_step. */
static inline void sim_step_dt(sim_t *s, uint32_t dt_ms)
{
    double dt = dt_ms / 1000.0;
    for (uint32_t k = 0; k < dt_ms / 1000u; k++) {   /* move the truth in 1-s steps */
        s->truth = nm_dead_reckon(s->truth, sim_ground_v(s), 1.0);
        s->spoof_off.e += s->drag_v.e;
        s->spoof_off.n += s->drag_v.n;
    }
    (void)dt;
    s->t += dt_ms;
    nd_time_ms_t t = s->t;
    double year = nm_wmm_decimal_year((nd_utc_ms_t)sim_utc(s));
    nm_wmm_declination(s->truth.lat_deg, s->truth.lon_deg, 0.0, year, &s->decl);

    if (s->gnss_on) {
        nd_pos_t p;
        if (s->frozen) {
            p = s->frozen_pos;
        } else {
            nd_vec2_t off = {s->spoof_off.e + s->noise_m * sim_gauss(s),
                             s->spoof_off.n + s->noise_m * sim_gauss(s)};
            p = nm_dead_reckon(s->truth, off, 1.0);
        }
        nd_vec2_t g = sim_ground_v(s);
        g.e += s->drag_v.e + 0.02 * sim_gauss(s);
        g.n += s->drag_v.n + 0.02 * sim_gauss(s);
        double sog, cog;
        nm_vec_to_polar(g, &sog, &cog);
        bd_set(ND_F_GNSS_LAT, p.lat_deg, SIM_SRC, t);
        bd_set(ND_F_GNSS_LON, p.lon_deg, SIM_SRC, t);
        bd_set(ND_F_GNSS_SOG, sog, SIM_SRC, t);
        bd_set(ND_F_GNSS_COG, cog, SIM_SRC, t);
        bd_set(ND_F_GNSS_FIX_TYPE, s->fix_type, SIM_SRC, t);
        bd_set(ND_F_GNSS_SATS, s->sats, SIM_SRC, t);
        bd_set(ND_F_GNSS_HDOP, s->hdop, SIM_SRC, t);
        bd_set(ND_F_GNSS_ALT, s->alt, SIM_SRC, t);
        bd_set(ND_F_GNSS_UTC, sim_utc(s) + s->utc_err_ms, SIM_SRC, t);
        bd_set(ND_F_GNSS_SATS_VIEW, 14, SIM_SRC, t);
        bd_set(ND_F_GNSS_SNR_MIN, s->snr_min, SIM_SRC, t);
        bd_set(ND_F_GNSS_SNR_MAX, s->snr_max, SIM_SRC, t);
    }
    if (s->hdg_on) {
        double vs = isnan(s->var_sensor_override) ? s->decl : s->var_sensor_override;
        if (s->hdg_true_only) bd_set(ND_F_HDG_TRUE_SENSOR, nm_wrap_2pi(s->hdg + 0.0), SIM_SRC, t);
        else bd_set(ND_F_HDG_MAG, nm_wrap_2pi(s->hdg - s->decl), SIM_SRC, t);
        bd_set(ND_F_VARIATION_SENSOR, vs, SIM_SRC, t);
        bd_set(ND_F_ROT, 0.0, SIM_SRC, t);
        bd_set(ND_F_ROLL, s->heel, SIM_SRC, t);
    }
    if (s->stw_on) bd_set(ND_F_STW, isnan(s->stw_override) ? s->stw : s->stw_override, SIM_SRC, t);
    if (s->ais_on && (t / 1000u) % 10u == 0u) bd_set(ND_F_AIS_BASE_UTC, sim_utc(s), ND_SRC_N2K(5), t);
    if (s->wind_on) {
        /* apparent = true wind velocity - boat water velocity (along the bow) */
        nd_vec2_t w = nm_vec_from_polar(s->tws, s->twd + ND_PI);   /* towards */
        nd_vec2_t b = nm_vec_from_polar(s->stw, s->hdg);
        nd_vec2_t a = {w.e - b.e, w.n - b.n};
        double aws, ato;
        nm_vec_to_polar(a, &aws, &ato);
        bd_set(ND_F_AWS, aws, ND_SRC_N2K(2), t);
        bd_set(ND_F_AWA, nm_wrap_pi(ato + ND_PI - s->hdg), ND_SRC_N2K(2), t);
    }
    if (s->ext_wind_on) {
        bd_set(ND_F_TWS_EXT, s->tws_ext, SIM_SRC, t);
        bd_set(ND_F_TWA_EXT, s->twa_ext, SIM_SRC, t);
    }
    if (s->depth_on) bd_set(ND_F_DEPTH_TRANSDUCER, s->depth, ND_SRC_N2K(3), t);

    static bd_snapshot_t snap;
    bd_snapshot(&snap);
    TEST_ASSERT_EQUAL(ND_OK, nc_step(&s->nc, &snap, t));
}

static inline void sim_step(sim_t *s) { sim_step_dt(s, 1000); }
static inline void sim_run(sim_t *s, int seconds) { for (int i = 0; i < seconds; i++) sim_step(s); }

/** Run until TRUSTED (fails after max_s). */
static inline void sim_until_trusted(sim_t *s, int max_s)
{
    for (int i = 0; i < max_s && nc_state(&s->nc) != ND_INTEGRITY_TRUSTED; i++) sim_step(s);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&s->nc));
}

static inline double sim_ep_err(const sim_t *s)
{
    nd_pos_t ep;
    double r;
    TEST_ASSERT_TRUE(nc_get_ep(&s->nc, &ep, &r));
    return nm_distance_m(ep, s->truth);
}

static inline double sim_ep_r(const sim_t *s)
{
    nd_pos_t ep;
    double r = NAN;
    nc_get_ep(&s->nc, &ep, &r);
    return r;
}

static inline int sim_count(const sim_t *s, nd_event_type_t type)
{
    int n = 0;
    for (int i = 0; i < s->nev; i++) if (s->ev[i].type == type) n++;
    return n;
}

static inline bool sim_field(nd_field_t f, double *v)
{
    nd_value_t x;
    if (!bd_get(f, &x)) return false;
    if (v) *v = x.v;
    return true;
}

/** Every INTEGRITY_CHANGED event is a real change and chains from the previous one. */
static inline void sim_assert_event_chain(const sim_t *s)
{
    int prev = ND_INTEGRITY_UNKNOWN;
    for (int i = 0; i < s->nev; i++) {
        if (s->ev[i].type != ND_EV_INTEGRITY_CHANGED) continue;
        TEST_ASSERT_EQUAL_INT(prev, s->ev[i].a);
        TEST_ASSERT_NOT_EQUAL(s->ev[i].a, s->ev[i].b);
        prev = s->ev[i].b;
    }
    TEST_ASSERT_EQUAL_INT(prev, nc_state(&s->nc));
}
