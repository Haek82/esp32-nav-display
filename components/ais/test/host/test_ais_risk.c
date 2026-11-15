/* Risk rules, suppressions, harbour mode, ack, position jumps, EP flag. */
#include "ais_test_util.h"

#define T0 1000000ULL
#define M1 244000001u
#define OWN_V 5.0   /* own ship 5 m/s north in most tests */

/** Step with own ship having advanced north at OWN_V since T0 (keeps relative geometry constant). */
static void step_moving(nd_time_ms_t now)
{
    set_own(OWN_V, 0, ND_INTEGRITY_TRUSTED, now);
    set_f(ND_F_BEST_LAT, place(0, OWN_V * (double)(now - T0) / 1000.0).lat_deg, now);
    step_at(now);
}

/* ---- F-AIS-7 geometries (hand calculated, closing speeds in m/s) ---------------- */

static void test_head_on_danger(void)
{
    /* 6500 m ahead, 5 m/s each: closing 10 -> tcpa 650 s (10.8 min), cpa 0 */
    send_pos(M1, N2K_AIS_CLASS_A, 0, 6500, 0, -5, T0);
    step_own(OWN_V, 0, T0);
    const ais_target_t *t = tgt(M1);
    TEST_ASSERT_TRUE(t->cpa_valid);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 650.0, t->tcpa_s);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 0.0, t->cpa_m);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, t->risk);
    const nd_event_t *e = ev_last(ND_EV_AIS_RISK_CHANGED, M1);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, e->a);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, e->b);
    TEST_ASSERT_EQUAL(0, e->c);
    /* steady state: no new event */
    int n = ev_count(ND_EV_AIS_RISK_CHANGED, M1);
    step_own(OWN_V, 0, T0 + 1000);
    TEST_ASSERT_EQUAL(n, ev_count(ND_EV_AIS_RISK_CHANGED, M1));
}

static void test_head_on_warning_by_time(void)
{
    /* 8000 m: tcpa 800 s = 13.3 min (> 12, < 20) -> warning */
    send_pos(M1, N2K_AIS_CLASS_A, 0, 8000, 0, -5, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
    /* 13000 m: tcpa 1300 s = 21.7 min -> nothing */
    ais_setup();
    send_pos(M1, N2K_AIS_CLASS_A, 0, 13000, 0, -5, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
}

static void test_crossing(void)
{
    /* target at (3000 E, 2000 N) heading west 5 m/s; rel v = (-5,-5); tcpa 500 s;
       closest rel point (500,-500): cpa 707.1 m = 0.38 NM -> danger */
    send_pos(M1, N2K_AIS_CLASS_A, 3000, 2000, -5, 0, T0);
    step_own(OWN_V, 0, T0);
    const ais_target_t *t = tgt(M1);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 500.0, t->tcpa_s);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 707.1, t->cpa_m);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, t->risk);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 0.9828, t->bearing_rad);   /* ~56 deg true (atan(3000/2000)) */
}

static void test_head_on_offset_warning_by_cpa(void)
{
    /* 1400 m to the side, 6000 m ahead: cpa 1400 m (0.76 NM) >= 0.5 NM, < 1 NM; tcpa 600 s */
    send_pos(M1, N2K_AIS_CLASS_A, 1400, 6000, 0, -5, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 1400.0, tgt(M1)->cpa_m);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 600.0, tgt(M1)->tcpa_s);
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
    /* 2000 m to the side: cpa 1.08 NM -> none */
    ais_setup();
    send_pos(M1, N2K_AIS_CLASS_A, 2000, 6000, 0, -5, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
}

static void test_overtaking(void)
{
    /* we overtake a slower boat 2000 m dead ahead (3 m/s north): closing 2 m/s, tcpa 1000 s */
    send_pos(M1, N2K_AIS_CLASS_B, 0, 2000, 0, 3, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 1000.0, tgt(M1)->tcpa_s);
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
    /* a faster boat overtakes us from 2000 m astern (7 m/s) */
    ais_setup();
    send_pos(M1, N2K_AIS_CLASS_B, 0, -2000, 0, 7, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 1000.0, tgt(M1)->tcpa_s);
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
}

static void test_diverging_and_parallel_have_no_cpa_risk(void)
{
    /* ahead and faster: diverging */
    send_pos(M1, N2K_AIS_CLASS_A, 0, 3000, 0, 8, T0);
    /* passed and leaving: astern, we move away */
    send_pos(M1 + 1, N2K_AIS_CLASS_A, 100, -800, 0, 5, T0);
    /* same course and speed, 800 m abeam: relative velocity 0 -> tcpa NAN */
    send_pos(M1 + 2, N2K_AIS_CLASS_A, 800, 0, 0, 5, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_FALSE(tgt(M1)->cpa_valid);
    TEST_ASSERT_TRUE(isnan(tgt(M1)->tcpa_s));
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1 + 1));   /* range ~800 m > 0.25 NM */
    TEST_ASSERT_FALSE(tgt(M1 + 2)->cpa_valid);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1 + 2));
}

static void test_proximity_also_when_diverging_or_parallel(void)
{
    /* 0.25 NM = 463 m. Parallel at 400 m -> proximity, at 500 m -> none */
    send_pos(M1, N2K_AIS_CLASS_A, 400, 0, 0, 5, T0);
    send_pos(M1 + 1, N2K_AIS_CLASS_A, 500, 0, 0, 5, T0);
    /* diverging at 300 m */
    send_pos(M1 + 2, N2K_AIS_CLASS_A, 0, 300, 0, 8, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_PROXIMITY, risk_of(M1));
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1 + 1));
    TEST_ASSERT_EQUAL(AIS_RISK_PROXIMITY, risk_of(M1 + 2));
}

static void test_thresholds_configurable(void)
{
    ais_config_t c;
    ais_config_default(&c);
    c.danger_cpa_m = 100.0;           /* the crossing (cpa 707 m) is no longer danger ... */
    c.warn_cpa_m = 800.0;             /* ... but is still a warning */
    ais_setup_cap(10, &c);
    send_pos(M1, N2K_AIS_CLASS_A, 3000, 2000, -5, 0, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
}

static void test_own_ship_fields(void)
{
    /* own course 90 deg, 5 m/s; target dead ahead (east) 2000 m, stationary: tcpa 400 s */
    send_pos(M1, N2K_AIS_CLASS_A, 2000, 0, 0, 0, T0);
    step_own(5, ND_PI / 2, T0);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 400.0, tgt(M1)->tcpa_s);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
}

/* ---- F-AIS-8 --------------------------------------------------------------------- */

static void test_both_at_rest_suppresses_cpa_rules(void)
{
    /* 500 m apart (> 463 m), closing head-on at 0.25 + 0.25 m/s (both < 0.5 kn = 0.257 m/s) */
    send_pos(M1, N2K_AIS_CLASS_B, 0, 500, 0, -0.25, T0);
    step_own(0.25, 0, T0);
    TEST_ASSERT_TRUE(tgt(M1)->cpa_valid);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 1000.0, tgt(M1)->tcpa_s);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    /* own ship moving (0.5 m/s): the same target is a warning */
    ais_setup();
    send_pos(M1, N2K_AIS_CLASS_B, 0, 700, 0, -0.25, T0);   /* closing 0.75 m/s: tcpa 933 s */
    step_own(0.5, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
    /* target moving, own at rest: warning */
    ais_setup();
    send_pos(M1, N2K_AIS_CLASS_B, 0, 700, 0, -0.5, T0);
    step_own(0.25, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
}

static void test_both_at_rest_proximity_follows_config(void)
{
    send_pos(M1, N2K_AIS_CLASS_B, 300, 0, 0, 0, T0);
    step_own(0, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_PROXIMITY, risk_of(M1));   /* literal SPEC: only anchored/moored is exempt */
    ais_config_t c;
    ais_config_default(&c);
    c.rest_suppresses_proximity = true;
    ais_setup_cap(10, &c);
    send_pos(M1, N2K_AIS_CLASS_B, 300, 0, 0, 0, T0);
    step_own(0, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
}

static void test_anchored_moored_proximity_exception(void)
{
    send_pos_nav(M1, N2K_AIS_CLASS_A, 200, 0, 0, 0, 1, T0);       /* at anchor, still */
    send_pos_nav(M1 + 1, N2K_AIS_CLASS_A, -200, 0, 0, 0, 5, T0);  /* moored, still */
    send_pos_nav(M1 + 2, N2K_AIS_CLASS_A, 0, 200, 0, 0, 0, T0);   /* under way, still */
    send_pos_nav(M1 + 3, N2K_AIS_CLASS_A, 0, -200, 1.5, 0, 1, T0);/* "anchored" but moving 1.5 m/s */
    send_pos(M1 + 4, N2K_AIS_CLASS_B, 150, 150, 0, 0, T0);        /* class B, no status */
    step_own(0, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1 + 1));
    TEST_ASSERT_EQUAL(AIS_RISK_PROXIMITY, risk_of(M1 + 2));
    TEST_ASSERT_EQUAL(AIS_RISK_PROXIMITY, risk_of(M1 + 3));
    TEST_ASSERT_EQUAL(AIS_RISK_PROXIMITY, risk_of(M1 + 4));
}

static void test_aton_no_alarm_by_default(void)
{
    n2k_decoded_t m;
    memset(&m, 0, sizeof m);
    m.kind = N2K_K_AIS_ATON;
    m.u.ais_aton.mmsi = 992441234;
    m.u.ais_aton.lat_deg = place(100, 0).lat_deg;
    m.u.ais_aton.lon_deg = place(100, 0).lon_deg;
    m.u.ais_aton.length_m = m.u.ais_aton.beam_m = NAN;
    ais_on_message(&g_ais, &m, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(992441234));
    ais_config_t c;
    ais_config_default(&c);
    c.aton_alarms = true;
    ais_set_config(&g_ais, &c);
    step_own(OWN_V, 0, T0 + 1000);
    TEST_ASSERT_EQUAL(AIS_RISK_PROXIMITY, risk_of(992441234));
}

static void test_harbour_mode_no_timer(void)
{
    ais_config_t c;
    ais_config_default(&c);
    c.harbour_ms = 0;                                            /* 0 = no timer */
    ais_set_config(&g_ais, &c);
    send_pos(M1, N2K_AIS_CLASS_B, 0, 6500, 0, -5, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    ais_set_harbour_mode(&g_ais, true, T0);
    TEST_ASSERT_EQUAL_UINT32(AIS_HARBOUR_NO_TIMER, ais_harbour_remaining_ms(&g_ais, T0 + 1000));
    nd_time_ms_t late = T0 + 7ull * 24 * 3600 * 1000;           /* a week later: still on */
    send_pos(M1, N2K_AIS_CLASS_B, 0, 6500, 0, -5, late);
    step_own(OWN_V, 0, late);
    TEST_ASSERT_TRUE(ais_harbour_mode(&g_ais, late));
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    ais_set_harbour_mode(&g_ais, false, late);                   /* switched off by hand */
    step_own(OWN_V, 0, late + 1000);
    TEST_ASSERT_FALSE(ais_harbour_mode(&g_ais, late + 1000));
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
}

static void test_harbour_mode_and_expiry(void)
{
    send_pos(M1, N2K_AIS_CLASS_B, 0, 6500, 0, -5, T0);
    send_pos(970000001, N2K_AIS_CLASS_B, 5000, 5000, 0, 0, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    ais_set_harbour_mode(&g_ais, true, T0);
    TEST_ASSERT_TRUE(ais_harbour_mode(&g_ais, T0 + 1));
    TEST_ASSERT_EQUAL_UINT32(3600000u - 1000u, ais_harbour_remaining_ms(&g_ais, T0 + 1000));
    step_own(OWN_V, 0, T0 + 1000);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    const nd_event_t *e = ev_last(ND_EV_AIS_RISK_CHANGED, M1);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, e->a);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, e->b);
    TEST_ASSERT_EQUAL(AIS_RISK_SART, risk_of(970000001));       /* never muted */
    /* keep the target alive and dangerous (own ship fixed, target re-reported on its track) */
    nd_time_ms_t t1 = T0 + 3600000 - 1000;
    send_pos(M1, N2K_AIS_CLASS_B, 0, 6500, 0, -5, t1);
    send_pos(970000001, N2K_AIS_CLASS_B, 5000, 5000, 0, 0, t1);
    step_own(OWN_V, 0, t1);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    TEST_ASSERT_TRUE(ais_harbour_mode(&g_ais, t1));
    nd_time_ms_t t2 = T0 + 3600000;                              /* exactly 1 h: expired */
    send_pos(M1, N2K_AIS_CLASS_B, 0, 6500, 0, -5, t2);
    step_own(OWN_V, 0, t2);
    TEST_ASSERT_FALSE(ais_harbour_mode(&g_ais, t2));
    TEST_ASSERT_EQUAL_UINT32(0, ais_harbour_remaining_ms(&g_ais, t2));
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    /* switching it off manually */
    ais_set_harbour_mode(&g_ais, true, t2);
    ais_set_harbour_mode(&g_ais, false, t2);
    TEST_ASSERT_FALSE(ais_harbour_mode(&g_ais, t2));
}

/* ---- F-AIS-9 --------------------------------------------------------------------- */

static void crossing_target(nd_time_ms_t now)
{
    send_pos(M1, N2K_AIS_CLASS_B, 3000, 2000, -5, 0, now);
}

static void test_ack_silences_until_tcpa_halves(void)
{
    crossing_target(T0);                       /* cpa 707 m, tcpa 500 s */
    step_moving(T0);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    TEST_ASSERT_EQUAL(ND_ERR_NOT_FOUND, ais_ack(&g_ais, 999));
    TEST_ASSERT_EQUAL(ND_OK, ais_ack(&g_ais, M1));
    TEST_ASSERT_TRUE(tgt(M1)->silenced);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));         /* raw level unchanged */
    int n = ev_count(ND_EV_AIS_RISK_CHANGED, M1);
    step_moving(T0 + 200000);                          /* tcpa 300 s */
    TEST_ASSERT_TRUE(tgt(M1)->silenced);
    step_moving(T0 + 249000);                          /* tcpa 251 s: not yet half of 500 */
    TEST_ASSERT_TRUE(tgt(M1)->silenced);
    TEST_ASSERT_EQUAL(n, ev_count(ND_EV_AIS_RISK_CHANGED, M1));
    step_moving(T0 + 251000);                          /* tcpa 249 s <= 250 */
    TEST_ASSERT_FALSE(tgt(M1)->silenced);
    const nd_event_t *e = ev_last(ND_EV_AIS_RISK_CHANGED, M1);
    TEST_ASSERT_EQUAL(n + 1, ev_count(ND_EV_AIS_RISK_CHANGED, M1));
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, e->a);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, e->b);
    TEST_ASSERT_EQUAL(1, e->c);                               /* re-trigger marker */
    /* can be acked again */
    TEST_ASSERT_EQUAL(ND_OK, ais_ack(&g_ais, M1));
    TEST_ASSERT_TRUE(tgt(M1)->silenced);
}

static void test_ack_retriggers_when_cpa_shrinks_0_2nm(void)
{
    crossing_target(T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(ND_OK, ais_ack(&g_ais, M1));
    /* 10 s later the target is where it should be (2950, 2000) but turns slightly: v = (-5, +0.5).
       rel v = (-5,-4.5): tcpa 525 s, cpa 487 m: 220 m smaller (< 0.2 NM = 370.4 m), tcpa not halved */
    send_pos(M1, N2K_AIS_CLASS_B, 2950, 2000, -5, 0.5, T0 + 10000);
    step_own(OWN_V, 0, T0 + 10000);
    TEST_ASSERT_FALSE(tgt(M1)->pos_suspect);
    TEST_ASSERT_TRUE(tgt(M1)->cpa_m < 500.0f);
    TEST_ASSERT_TRUE(tgt(M1)->cpa_m > 480.0f);
    TEST_ASSERT_TRUE(tgt(M1)->silenced);
}

static void test_ack_cpa_retrigger_clean(void)
{
    crossing_target(T0);
    step_own(OWN_V, 0, T0);
    ais_ack(&g_ais, M1);
    /* target at 10 s: (2950, 2000), now steering straight at our position */
    send_pos(M1, N2K_AIS_CLASS_B, 2950, 2000, -8.85, -1.0, T0 + 10000);
    step_own(OWN_V, 0, T0 + 10000);
    TEST_ASSERT_FALSE(tgt(M1)->pos_suspect);
    TEST_ASSERT_FLOAT_WITHIN(5.0, 0.0, tgt(M1)->cpa_m);
    TEST_ASSERT_TRUE(tgt(M1)->tcpa_s > 300.0f);               /* tcpa not halved: it is the CPA rule */
    TEST_ASSERT_FALSE(tgt(M1)->silenced);
    TEST_ASSERT_EQUAL(1, ev_last(ND_EV_AIS_RISK_CHANGED, M1)->c);
}

static void test_ack_cleared_when_risk_ends_or_rises(void)
{
    send_pos(M1, N2K_AIS_CLASS_B, 0, 8000, 0, -5, T0);        /* warning, tcpa 800 s */
    step_moving(T0);
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
    ais_ack(&g_ais, M1);
    step_moving(T0 + 60000);                           /* tcpa 740, still warning */
    TEST_ASSERT_TRUE(tgt(M1)->silenced);
    step_moving(T0 + 100000);                          /* tcpa 700 s < 720: danger, higher */
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    TEST_ASSERT_FALSE(tgt(M1)->silenced);
    /* ack, then the risk disappears: ack is forgotten */
    ais_ack(&g_ais, M1);
    send_pos(M1, N2K_AIS_CLASS_B, 0, 14000, 0, 5, T0 + 100000 + 1000);   /* now outbound */
    step_moving(T0 + 101000);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    TEST_ASSERT_FALSE(tgt(M1)->silenced);
    TEST_ASSERT_EQUAL(ND_ERR_STATE, ais_ack(&g_ais, M1));     /* nothing to ack */
}

/* ---- 6.8 position jumps ------------------------------------------------------------ */

static void test_pos_jump_speed_and_recovery(void)
{
    send_pos(M1, N2K_AIS_CLASS_B, 0, 3000, 0, -5, T0);        /* head-on, 5 m/s south */
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    /* +10 s: expected 2950; reports 2500: 500 m in 10 s = 50 m/s = 97 kn */
    send_pos(M1, N2K_AIS_CLASS_B, 0, 2500, 0, -5, T0 + 10000);
    step_own(OWN_V, 0, T0 + 10000);
    TEST_ASSERT_TRUE(tgt(M1)->pos_suspect);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));            /* excluded though head-on */
    TEST_ASSERT_TRUE(tgt(M1)->has_pos);
    TEST_ASSERT_FLOAT_WITHIN(5.0, 2500.0 * 0.998, tgt(M1)->range_m);   /* kept in the list */
    const nd_event_t *e = ev_last(ND_EV_AIS_RISK_CHANGED, M1);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, e->a);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, e->b);
    /* two consistent reports (5 m/s): still suspect */
    send_pos(M1, N2K_AIS_CLASS_B, 0, 2450, 0, -5, T0 + 20000);
    send_pos(M1, N2K_AIS_CLASS_B, 0, 2400, 0, -5, T0 + 30000);
    step_own(OWN_V, 0, T0 + 30000);
    TEST_ASSERT_TRUE(tgt(M1)->pos_suspect);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    /* the third clears the flag */
    send_pos(M1, N2K_AIS_CLASS_B, 0, 2350, 0, -5, T0 + 40000);
    step_own(OWN_V, 0, T0 + 40000);
    TEST_ASSERT_FALSE(tgt(M1)->pos_suspect);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
}

static void test_pos_jump_distance_with_low_implied_speed(void)
{
    /* stationary class B reports every 5 min, then 2222 m (1.2 NM) away: 7.4 m/s implied, but > 1 NM */
    send_pos(M1, N2K_AIS_CLASS_B, 0, 4000, 0, 0, T0);
    send_pos(M1, N2K_AIS_CLASS_B, 0, 4000, 0, 0, T0 + 300000);
    TEST_ASSERT_FALSE(tgt(M1)->pos_suspect);
    send_pos(M1, N2K_AIS_CLASS_B, 0, 4000 + 2222, 0, 0, T0 + 600000);
    TEST_ASSERT_TRUE(tgt(M1)->pos_suspect);
    /* another jump while suspect restarts the count */
    send_pos(M1, N2K_AIS_CLASS_B, 0, 4000 + 2222, 0, 0, T0 + 610000);
    send_pos(M1, N2K_AIS_CLASS_B, 0, 4000, 0, 0, T0 + 620000);
    TEST_ASSERT_TRUE(tgt(M1)->pos_suspect);
    TEST_ASSERT_EQUAL(0, tgt(M1)->pos_ok_cnt);
}

static void test_no_false_jump_for_fast_legit_target_and_gap(void)
{
    /* 30 kn (15.4 m/s) boat reporting every 10 s */
    for (int i = 0; i < 5; i++)
        send_pos(M1, N2K_AIS_CLASS_A, 0, 5000 + i * 154.0, 0, 15.4, T0 + i * 10000ULL);
    TEST_ASSERT_FALSE(tgt(M1)->pos_suspect);
    /* a 2.5 min gap (reception loss): extrapolation covers it */
    send_pos(M1, N2K_AIS_CLASS_A, 0, 5000 + 4 * 154.0 + 15.4 * 150, 0, 15.4, T0 + 40000 + 150000);
    TEST_ASSERT_FALSE(tgt(M1)->pos_suspect);
    /* duplicate position within the same second (129039 + 129040) is no jump */
    send_pos(M1, N2K_AIS_CLASS_A, 0, 5000 + 4 * 154.0 + 15.4 * 150, 0, 15.4, T0 + 190000);
    TEST_ASSERT_FALSE(tgt(M1)->pos_suspect);
}

/* ---- CPA based on EP ------------------------------------------------------------------ */

static void test_cpa_based_on_ep_flag(void)
{
    send_pos(M1, N2K_AIS_CLASS_A, 0, 6500, 0, -5, T0);
    set_own(OWN_V, 0, ND_INTEGRITY_TRUSTED, T0);
    step_at(T0);
    TEST_ASSERT_FALSE(ais_cpa_based_on_ep(&g_ais));
    TEST_ASSERT_TRUE(ais_own_valid(&g_ais));
    set_own(OWN_V, 0, ND_INTEGRITY_SUSPECT, T0 + 1000);
    step_at(T0 + 1000);
    TEST_ASSERT_FALSE(ais_cpa_based_on_ep(&g_ais));
    set_own(OWN_V, 0, ND_INTEGRITY_REJECTED, T0 + 2000);
    step_at(T0 + 2000);
    TEST_ASSERT_TRUE(ais_cpa_based_on_ep(&g_ais));
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));           /* EP position and velocity are used */
    set_own(OWN_V, 0, ND_INTEGRITY_LOST, T0 + 3000);
    step_at(T0 + 3000);
    TEST_ASSERT_TRUE(ais_cpa_based_on_ep(&g_ais));
    set_own(OWN_V, 0, ND_INTEGRITY_TRUSTED, T0 + 4000);
    step_at(T0 + 4000);
    TEST_ASSERT_FALSE(ais_cpa_based_on_ep(&g_ais));
}

static void test_ep_invalid_holds_levels(void)
{
    send_pos(M1, N2K_AIS_CLASS_A, 0, 6500, 0, -5, T0);
    step_own(OWN_V, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    set_own(OWN_V, 0, ND_INTEGRITY_EP_INVALID, T0 + 1000);
    step_at(T0 + 1000);
    TEST_ASSERT_FALSE(ais_own_valid(&g_ais));
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
}

static void test_no_own_position_never_crashes(void)
{
    send_pos(M1, N2K_AIS_CLASS_A, 0, 6500, 0, -5, T0);
    step_at(T0);   /* empty snapshot */
    TEST_ASSERT_FALSE(ais_own_valid(&g_ais));
    TEST_ASSERT_TRUE(isnan(tgt(M1)->range_m));
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, ais_init(NULL, g_store, 1, NULL, NULL, NULL));
}


/* ---- anti-chatter: smoothing, hysteresis, dwell ------------------------------------------ */

static void test_own_velocity_smoothing_and_gap_reset(void)
{
    set_own(5, 0, ND_INTEGRITY_TRUSTED, T0);
    step_at(T0);
    TEST_ASSERT_FLOAT_WITHIN(1e-6, 5.0, g_ais.own_v_s.n);
    set_own(0, 0, ND_INTEGRITY_TRUSTED, T0 + 1000);          /* raw drops to 0 */
    step_at(T0 + 1000);
    TEST_ASSERT_FLOAT_WITHIN(1e-4, 5.0 * exp(-0.1), g_ais.own_v_s.n);   /* tau 10 s, dt 1 s */
    set_own(0, 0, ND_INTEGRITY_TRUSTED, T0 + 12001);         /* gap 11 s > 10 s: restart */
    step_at(T0 + 12001);
    TEST_ASSERT_FLOAT_WITHIN(1e-9, 0.0, g_ais.own_v_s.n);
    /* tau 0 switches smoothing off */
    ais_config_t c;
    ais_config_default(&c);
    c.own_v_tau_s = 0.0;
    ais_setup_cap(10, &c);
    set_own(5, 0, ND_INTEGRITY_TRUSTED, T0);
    step_at(T0);
    set_own(1, 0, ND_INTEGRITY_TRUSTED, T0 + 1000);
    step_at(T0 + 1000);
    TEST_ASSERT_FLOAT_WITHIN(1e-9, 1.0, g_ais.own_v_s.n);
}

static void step_own_west(double west_m, nd_time_ms_t now)
{
    set_own(0, 0, ND_INTEGRITY_TRUSTED, now);
    set_f(ND_F_BEST_LON, place(-west_m, 0).lon_deg, now);
    step_at(now);
}

static void test_hysteresis_cpa(void)
{
    ais_config_t c;
    ais_config_default(&c);
    c.min_dwell_ms = 0;
    ais_setup_cap(10, &c);
    send_pos(M1, N2K_AIS_CLASS_B, 0, 4000, 0, -5, T0);       /* own at rest, tcpa ~800 s */
    /* own ship west of the track by x: rel cpa = x. Warning limit 1852 m, release at 2129.8 m */
    step_own_west(1900, T0 + 1000);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));           /* not inside the limit: no entry */
    step_own_west(1800, T0 + 2000);
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
    step_own_west(2100, T0 + 3000);                          /* between 1852 and 2130: held */
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
    step_own_west(2200, T0 + 4000);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    step_own_west(1900, T0 + 5000);                          /* not re-entered until < 1852 */
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
}

static void test_hysteresis_tcpa(void)
{
    ais_config_t c;
    ais_config_default(&c);
    c.min_dwell_ms = 0;
    c.own_v_tau_s = 0.0;
    ais_setup_cap(10, &c);
    send_pos(M1, N2K_AIS_CLASS_B, 0, 11000, 0, -5, T0);      /* head-on, tcpa = 11000 / (own + 5) */
    step_own(5.0, 0, T0);                                    /* 1100 s < 1200: warning */
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
    step_own(3.5, 0, T0);                                    /* 1294 s: > 1200, < 1320: held */
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(M1));
    step_own(2.5, 0, T0);                                    /* 1467 s: released */
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    step_own(3.5, 0, T0);                                    /* 1294 s: needs < 1200 to enter */
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
}

static void test_min_dwell_before_lowering(void)
{
    ais_config_t c;
    ais_config_default(&c);
    c.own_v_tau_s = 0.0;
    ais_setup_cap(10, &c);
    send_pos(M1, N2K_AIS_CLASS_B, 0, 6500, 0, -5, T0);
    step_own(5, 0, T0);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));         /* raising is immediate */
    step_own(5, ND_PI, T0 + 1000);                               /* raw level now NONE (own ship runs parallel) */
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    step_own(5, ND_PI, T0 + 15999);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    step_own(5, ND_PI, T0 + 16000);                              /* 15 s after the lowering began */
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    /* a relapse inside the window cancels the pending lowering and restarts the timer */
    ais_setup_cap(10, &c);
    send_pos(M1, N2K_AIS_CLASS_B, 0, 6500, 0, -5, T0);
    step_own(5, 0, T0);
    step_own(5, ND_PI, T0 + 1000);
    step_own(5, 0, T0 + 6000);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    step_own(5, ND_PI, T0 + 7000);
    step_own(5, ND_PI, T0 + 21000);                              /* only 14 s since the new start */
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(M1));
    step_own(5, ND_PI, T0 + 22000);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(M1));
    TEST_ASSERT_EQUAL(2, ev_count(ND_EV_AIS_RISK_CHANGED, M1));   /* DANGER, NONE */
}

static int count_dir(uint32_t mmsi, bool up)
{
    int n = 0;
    for (int i = 0; i < g_nev && i < 256; i++)
        if (g_ev[i].type == ND_EV_AIS_RISK_CHANGED && g_ev[i].u == mmsi &&
            (up ? g_ev[i].b > g_ev[i].a : g_ev[i].b < g_ev[i].a)) n++;
    return n;
}

/* Near-parallel track right on the warning line with noisy own SOG/COG. */
static void run_jitter(const ais_config_t *c, int *raises, int *clears)
{
    uint32_t rng = 12345;
    ais_setup_cap(10, c);
    send_pos(M1, N2K_AIS_CLASS_B, 1850, 600, 0, 3.0, T0);    /* cpa 1850 m (line: 1852), tcpa ~300 s */
    for (int i = 0; i <= 90; i++) {
        nd_time_ms_t now = T0 + 1000ULL * (nd_time_ms_t)i;
        rng = rng * 1103515245u + 12345u;
        double dsog = (((rng >> 16) & 0x7fff) / 32768.0 - 0.5) * 1.0;
        rng = rng * 1103515245u + 12345u;
        double dcog = (((rng >> 16) & 0x7fff) / 32768.0 - 0.5) * 0.2;
        set_own(5.0 + dsog, dcog, ND_INTEGRITY_TRUSTED, now);
        set_f(ND_F_BEST_LAT, place(0, 5.0 * i).lat_deg, now);
        step_at(now);
        if (i % 10 == 0)   /* keep the target alive on its track */
            send_pos(M1, N2K_AIS_CLASS_B, 1850, 600 + 3.0 * i, 0, 3.0, now);
    }
    *raises = count_dir(M1, true);
    *clears = count_dir(M1, false);
}

static void test_jitter_does_not_chatter(void)
{
    int r, k;
    ais_config_t raw;
    ais_config_default(&raw);                 /* everything switched off: the old behaviour */
    raw.own_v_tau_s = 0.0; raw.hyst_dist_factor = 1.0; raw.hyst_tcpa_s = 0.0; raw.min_dwell_ms = 0;
    run_jitter(&raw, &r, &k);
    TEST_ASSERT_TRUE_MESSAGE(r >= 3, "scenario must chatter without the filters");
    ais_config_t c;
    ais_config_default(&c);
    run_jitter(&c, &r, &k);
    TEST_ASSERT_LESS_OR_EQUAL(1, r);
    TEST_ASSERT_LESS_OR_EQUAL(1, k);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_head_on_danger);
    RUN_TEST(test_head_on_warning_by_time);
    RUN_TEST(test_crossing);
    RUN_TEST(test_head_on_offset_warning_by_cpa);
    RUN_TEST(test_overtaking);
    RUN_TEST(test_diverging_and_parallel_have_no_cpa_risk);
    RUN_TEST(test_proximity_also_when_diverging_or_parallel);
    RUN_TEST(test_thresholds_configurable);
    RUN_TEST(test_own_ship_fields);
    RUN_TEST(test_both_at_rest_suppresses_cpa_rules);
    RUN_TEST(test_both_at_rest_proximity_follows_config);
    RUN_TEST(test_anchored_moored_proximity_exception);
    RUN_TEST(test_aton_no_alarm_by_default);
    RUN_TEST(test_harbour_mode_and_expiry);
    RUN_TEST(test_harbour_mode_no_timer);
    RUN_TEST(test_ack_silences_until_tcpa_halves);
    RUN_TEST(test_ack_retriggers_when_cpa_shrinks_0_2nm);
    RUN_TEST(test_ack_cpa_retrigger_clean);
    RUN_TEST(test_ack_cleared_when_risk_ends_or_rises);
    RUN_TEST(test_pos_jump_speed_and_recovery);
    RUN_TEST(test_pos_jump_distance_with_low_implied_speed);
    RUN_TEST(test_no_false_jump_for_fast_legit_target_and_gap);
    RUN_TEST(test_cpa_based_on_ep_flag);
    RUN_TEST(test_ep_invalid_holds_levels);
    RUN_TEST(test_no_own_position_never_crashes);
    RUN_TEST(test_own_velocity_smoothing_and_gap_reset);
    RUN_TEST(test_hysteresis_cpa);
    RUN_TEST(test_hysteresis_tcpa);
    RUN_TEST(test_min_dwell_before_lowering);
    RUN_TEST(test_jitter_does_not_chatter);
    return UNITY_END();
}
