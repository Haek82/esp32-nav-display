/* Shared helpers for the AIS host tests (header only). */
#pragma once
#pragma GCC diagnostic ignored "-Wunused-function"
#include "unity.h"
#include "ais.h"
#include "nm_geo.h"
#include <math.h>
#include <string.h>

#define T_OWN_LAT 60.0
#define T_OWN_LON 24.0
#define NM        1852.0
#define KN        (1852.0 / 3600.0)

static ais_t           g_ais;
static ais_target_t    g_store[AIS_MAX_TARGETS];
static nd_event_t      g_ev[256];
static int             g_nev;
static bd_snapshot_t   g_snap;

static void ev_sink(const nd_event_t *e, void *ctx)
{
    (void)ctx;
    if (g_nev < 256) g_ev[g_nev] = *e;
    g_nev++;
}

/** Number of recorded events of a type for an MMSI (mmsi 0 = any). */
static int ev_count(nd_event_type_t type, uint32_t mmsi)
{
    int n = 0;
    for (int i = 0; i < g_nev && i < 256; i++)
        if (g_ev[i].type == type && (mmsi == 0 || g_ev[i].u == mmsi)) n++;
    return n;
}

static const nd_event_t *ev_last(nd_event_type_t type, uint32_t mmsi)
{
    for (int i = (g_nev < 256 ? g_nev : 256) - 1; i >= 0; i--)
        if (g_ev[i].type == type && (mmsi == 0 || g_ev[i].u == mmsi)) return &g_ev[i];
    return NULL;
}

static void ais_setup_cap(size_t cap, const ais_config_t *cfg)
{
    g_nev = 0;
    TEST_ASSERT_EQUAL(ND_OK, ais_init(&g_ais, g_store, cap, cfg, ev_sink, NULL));
    memset(&g_snap, 0, sizeof g_snap);
}

static void ais_setup(void) { ais_setup_cap(AIS_MAX_TARGETS, NULL); }

static void set_f(nd_field_t f, double v, nd_time_ms_t now)
{
    g_snap.f[f].v = v;
    g_snap.f[f].t = now;
    g_snap.f[f].src = ND_SRC_COMPUTED;
}

/** Own ship at T_OWN, speed (m/s), course (rad), integrity state. */
static void set_own(double sog, double cog, nd_integrity_t integ, nd_time_ms_t now)
{
    set_f(ND_F_BEST_LAT, T_OWN_LAT, now);
    set_f(ND_F_BEST_LON, T_OWN_LON, now);
    set_f(ND_F_BEST_SOG, sog, now);
    set_f(ND_F_BEST_COG, cog, now);
    set_f(ND_F_INTEGRITY_STATE, (double)integ, now);
}

static void step_at(nd_time_ms_t now)
{
    ais_step(&g_ais, &g_snap, now);
}

/** Step with own ship refreshed at `now`. */
static void step_own(double sog, double cog, nd_time_ms_t now)
{
    set_own(sog, cog, ND_INTEGRITY_TRUSTED, now);
    step_at(now);
}

/** Position `east`/`north` metres from own ship, in the same local plane the module uses. */
static nd_pos_t place(double east, double north)
{
    nm_ltp_t ltp;
    nd_pos_t own = { T_OWN_LAT, T_OWN_LON };
    nd_vec2_t xy = { east, north };
    nm_ltp_init(&ltp, own);
    return nm_ltp_from_xy(&ltp, xy);
}

/** Course (rad, [0,2pi)) of an east/north velocity. */
static double course_of(double ve, double vn)
{
    double c = atan2(ve, vn);
    return c < 0 ? c + 2.0 * ND_PI : c;
}

static void msg_pos(n2k_decoded_t *m, uint32_t mmsi, n2k_ais_class_t cls,
                    double east, double north, double sog, double cog)
{
    nd_pos_t p = place(east, north);
    memset(m, 0, sizeof *m);
    m->kind = N2K_K_AIS_POS;
    m->pgn = (cls == N2K_AIS_CLASS_A) ? 129038 : 129039;
    m->u.ais_pos.cls = cls;
    m->u.ais_pos.message_id = (cls == N2K_AIS_CLASS_A) ? 1 : 18;
    m->u.ais_pos.mmsi = mmsi;
    m->u.ais_pos.lat_deg = p.lat_deg;
    m->u.ais_pos.lon_deg = p.lon_deg;
    m->u.ais_pos.cog_rad = cog;
    m->u.ais_pos.sog_mps = sog;
    m->u.ais_pos.heading_rad = NAN;
    m->u.ais_pos.rot_rads = NAN;
    m->u.ais_pos.length_m = NAN;
    m->u.ais_pos.beam_m = NAN;
    m->u.ais_pos.ref_stbd_m = NAN;
    m->u.ais_pos.ref_bow_m = NAN;
}

/** Send a position report; vel_e/vel_n give SOG/COG. */
static nd_err_t send_pos(uint32_t mmsi, n2k_ais_class_t cls, double east, double north,
                         double ve, double vn, nd_time_ms_t now)
{
    n2k_decoded_t m;
    msg_pos(&m, mmsi, cls, east, north, hypot(ve, vn), course_of(ve, vn));
    return ais_on_message(&g_ais, &m, now);
}

static nd_err_t send_pos_nav(uint32_t mmsi, n2k_ais_class_t cls, double east, double north,
                             double ve, double vn, uint8_t nav, nd_time_ms_t now)
{
    n2k_decoded_t m;
    msg_pos(&m, mmsi, cls, east, north, hypot(ve, vn), course_of(ve, vn));
    m.u.ais_pos.nav_status_valid = true;
    m.u.ais_pos.nav_status = nav;
    return ais_on_message(&g_ais, &m, now);
}

static nd_err_t send_static(uint32_t mmsi, n2k_ais_class_t cls, const char *name,
                            const char *call, uint8_t type, double len, nd_time_ms_t now)
{
    n2k_decoded_t m;
    memset(&m, 0, sizeof m);
    m.kind = N2K_K_AIS_STATIC;
    m.u.ais_static.cls = cls;
    m.u.ais_static.mmsi = mmsi;
    strncpy(m.u.ais_static.name, name, sizeof m.u.ais_static.name - 1);
    strncpy(m.u.ais_static.call_sign, call, sizeof m.u.ais_static.call_sign - 1);
    m.u.ais_static.ship_type_valid = true;
    m.u.ais_static.ship_type = type;
    m.u.ais_static.length_m = len;
    m.u.ais_static.beam_m = NAN;
    m.u.ais_static.ref_stbd_m = NAN;
    m.u.ais_static.ref_bow_m = NAN;
    m.u.ais_static.draft_m = NAN;
    return ais_on_message(&g_ais, &m, now);
}

static const ais_target_t *tgt(uint32_t mmsi)
{
    return ais_find(&g_ais, mmsi);
}

static int risk_of(uint32_t mmsi)
{
    const ais_target_t *t = tgt(mmsi);
    return t ? t->risk : -1;
}

void setUp(void) { ais_setup(); }
void tearDown(void) {}
