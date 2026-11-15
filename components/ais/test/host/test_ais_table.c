/* Target table: merge, timers, replacement, extrapolation, SART, sorting. */
#include "ais_test_util.h"

#define T0 1000000ULL

static void test_merge_static_then_dynamic(void)
{
    TEST_ASSERT_EQUAL(ND_OK, send_static(244123456, N2K_AIS_CLASS_A, "SEA WOLF", "OH1ABC", 36, 12.5, T0));
    TEST_ASSERT_EQUAL(1, ais_count(&g_ais));
    TEST_ASSERT_FALSE(tgt(244123456)->has_pos);
    TEST_ASSERT_EQUAL(ND_OK, send_pos(244123456, N2K_AIS_CLASS_A, 1000, 2000, 0, 5, T0 + 1000));
    TEST_ASSERT_EQUAL(1, ais_count(&g_ais));
    const ais_target_t *t = tgt(244123456);
    TEST_ASSERT_TRUE(t->has_pos);
    TEST_ASSERT_EQUAL_STRING("SEA WOLF", t->name);
    TEST_ASSERT_EQUAL_STRING("OH1ABC", t->call_sign);
    TEST_ASSERT_EQUAL(36, t->ship_type);
    TEST_ASSERT_TRUE(t->ship_type_valid);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 12.5, t->length_m);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 5.0, t->sog_mps);
    TEST_ASSERT_FLOAT_WITHIN(0.001, 0.0, t->cog_rad);
    TEST_ASSERT_EQUAL(N2K_AIS_CLASS_A, t->cls);
    /* a later static message with an empty name keeps the name */
    TEST_ASSERT_EQUAL(ND_OK, send_static(244123456, N2K_AIS_CLASS_A, "", "", 36, NAN, T0 + 2000));
    TEST_ASSERT_EQUAL_STRING("SEA WOLF", tgt(244123456)->name);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 12.5, tgt(244123456)->length_m);
}

static void test_merge_class_b_extended_keeps_speed(void)
{
    n2k_decoded_t m;
    TEST_ASSERT_EQUAL(ND_OK, send_pos(230111222, N2K_AIS_CLASS_B, 500, 500, 0, 3, T0));
    msg_pos(&m, 230111222, N2K_AIS_CLASS_B, 500, 500, NAN, NAN);   /* 129040: no SOG/COG */
    m.u.ais_pos.message_id = 19;
    m.u.ais_pos.ship_type_valid = true;
    m.u.ais_pos.ship_type = 37;
    m.u.ais_pos.length_m = 9.0;
    strcpy(m.u.ais_pos.name, "MINI");
    TEST_ASSERT_EQUAL(ND_OK, ais_on_message(&g_ais, &m, T0 + 100));
    const ais_target_t *t = tgt(230111222);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 3.0, t->sog_mps);
    TEST_ASSERT_EQUAL_STRING("MINI", t->name);
    TEST_ASSERT_EQUAL(37, t->ship_type);
    TEST_ASSERT_FALSE(t->pos_suspect);
}

static void test_aton_and_base_station_and_bad_input(void)
{
    n2k_decoded_t m;
    memset(&m, 0, sizeof m);
    m.kind = N2K_K_AIS_ATON;
    m.u.ais_aton.mmsi = 992441234;
    m.u.ais_aton.lat_deg = place(0, 1000).lat_deg;
    m.u.ais_aton.lon_deg = place(0, 1000).lon_deg;
    m.u.ais_aton.length_m = NAN;
    m.u.ais_aton.beam_m = NAN;
    m.u.ais_aton.aton_type = 9;
    strcpy(m.u.ais_aton.name, "BUOY 7");
    TEST_ASSERT_EQUAL(ND_OK, ais_on_message(&g_ais, &m, T0));
    TEST_ASSERT_EQUAL(N2K_AIS_CLASS_ATON, tgt(992441234)->cls);
    TEST_ASSERT_EQUAL_STRING("BUOY 7", tgt(992441234)->name);

    memset(&m, 0, sizeof m);
    m.kind = N2K_K_AIS_UTC;
    m.u.ais_utc.mmsi = 2440001;
    TEST_ASSERT_EQUAL(ND_OK, ais_on_message(&g_ais, &m, T0));
    TEST_ASSERT_NULL(tgt(2440001));
    TEST_ASSERT_EQUAL(1, ais_count(&g_ais));

    m.kind = N2K_K_WIND;
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, ais_on_message(&g_ais, &m, T0));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, ais_on_message(&g_ais, NULL, T0));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, send_pos(0, N2K_AIS_CLASS_A, 0, 0, 0, 0, T0));
}

/* F-AIS-2: lost after 3/6/10 min, removed after 2x (strictly more than). */
static void check_timing(uint32_t mmsi, n2k_ais_class_t cls, uint32_t lost_ms)
{
    ais_setup();
    set_own(0, 0, ND_INTEGRITY_TRUSTED, T0);
    if (cls == N2K_AIS_CLASS_ATON) {
        n2k_decoded_t m;
        memset(&m, 0, sizeof m);
        m.kind = N2K_K_AIS_ATON;
        m.u.ais_aton.mmsi = mmsi;
        m.u.ais_aton.lat_deg = place(0, 3000).lat_deg;
        m.u.ais_aton.lon_deg = place(0, 3000).lon_deg;
        m.u.ais_aton.length_m = m.u.ais_aton.beam_m = NAN;
        TEST_ASSERT_EQUAL(ND_OK, ais_on_message(&g_ais, &m, T0));
    } else {
        TEST_ASSERT_EQUAL(ND_OK, send_pos(mmsi, cls, 0, 3000, 0, 0, T0));
    }
    step_own(0, 0, T0 + lost_ms);
    TEST_ASSERT_FALSE(tgt(mmsi)->lost);
    step_own(0, 0, T0 + lost_ms + 1);
    TEST_ASSERT_TRUE(tgt(mmsi)->lost);
    step_own(0, 0, T0 + 2ULL * lost_ms);
    TEST_ASSERT_NOT_NULL(tgt(mmsi));
    step_own(0, 0, T0 + 2ULL * lost_ms + 1);
    TEST_ASSERT_NULL(tgt(mmsi));
    TEST_ASSERT_EQUAL(0, ais_count(&g_ais));
    /* a new report revives a lost target */
}

static void test_lost_remove_class_a(void) { check_timing(244000001, N2K_AIS_CLASS_A, 180000); }
static void test_lost_remove_class_b(void) { check_timing(244000002, N2K_AIS_CLASS_B, 360000); }
static void test_lost_remove_aton(void)    { check_timing(992440003, N2K_AIS_CLASS_ATON, 600000); }

static void test_report_revives_lost_target(void)
{
    send_pos(244000001, N2K_AIS_CLASS_A, 0, 3000, 0, 0, T0);
    step_own(0, 0, T0 + 200000);
    TEST_ASSERT_TRUE(tgt(244000001)->lost);
    send_pos(244000001, N2K_AIS_CLASS_A, 0, 3000, 0, 0, T0 + 201000);
    step_own(0, 0, T0 + 202000);
    TEST_ASSERT_FALSE(tgt(244000001)->lost);
}

static void test_table_full_replaces_farthest_lost(void)
{
    ais_setup_cap(3, NULL);
    send_pos(1, N2K_AIS_CLASS_A, 0, 1000, 0, 0, T0 + 500);    /* old, near, will be lost */
    send_pos(2, N2K_AIS_CLASS_A, 0, 5000, 0, 0, T0 + 1000);   /* newer, far, will be lost */
    send_pos(3, N2K_AIS_CLASS_A, 0, 3000, 0, 0, T0 + 150000);
    step_own(0, 0, T0 + 200000);
    TEST_ASSERT_TRUE(tgt(1)->lost);
    TEST_ASSERT_TRUE(tgt(2)->lost);
    TEST_ASSERT_FALSE(tgt(3)->lost);
    TEST_ASSERT_EQUAL(ND_OK, send_pos(4, N2K_AIS_CLASS_A, 2000, 0, 0, 0, T0 + 200000));
    TEST_ASSERT_NULL(tgt(2));      /* farthest lost one went, not the oldest */
    TEST_ASSERT_NOT_NULL(tgt(1));
    TEST_ASSERT_NOT_NULL(tgt(3));
    TEST_ASSERT_NOT_NULL(tgt(4));
    TEST_ASSERT_EQUAL(3, ais_count(&g_ais));
    TEST_ASSERT_TRUE(isnan(tgt(4)->range_m));   /* fresh slot, nothing stale carried over */
    TEST_ASSERT_FALSE(tgt(4)->lost);
}

static void test_table_full_replaces_oldest_when_none_lost(void)
{
    ais_setup_cap(3, NULL);
    send_pos(1, N2K_AIS_CLASS_A, 0, 1000, 0, 0, T0 + 2000);
    send_pos(2, N2K_AIS_CLASS_A, 0, 5000, 0, 0, T0 + 1000);   /* oldest */
    send_pos(3, N2K_AIS_CLASS_A, 0, 3000, 0, 0, T0 + 3000);
    step_own(0, 0, T0 + 4000);
    TEST_ASSERT_EQUAL(ND_OK, send_pos(4, N2K_AIS_CLASS_B, 700, 0, 0, 0, T0 + 5000));
    TEST_ASSERT_NULL(tgt(2));
    TEST_ASSERT_NOT_NULL(tgt(1));
    TEST_ASSERT_NOT_NULL(tgt(3));
}

static void test_table_full_never_replaces_dangerous(void)
{
    ais_setup_cap(3, NULL);
    /* two head-on dangers (own 5 m/s north), one SART */
    send_pos(1, N2K_AIS_CLASS_A, 0, 3000, 0, -5, T0);
    send_pos(2, N2K_AIS_CLASS_A, 0, 4000, 0, -5, T0 + 10);
    send_pos(970000001, N2K_AIS_CLASS_A, 0, 9000, 0, 0, T0 + 20);
    step_own(5, 0, T0 + 1000);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(1));
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(2));
    TEST_ASSERT_EQUAL(AIS_RISK_SART, risk_of(970000001));
    TEST_ASSERT_EQUAL(ND_ERR_FULL, send_pos(5, N2K_AIS_CLASS_B, 100, 100, 0, 0, T0 + 2000));
    TEST_ASSERT_NULL(tgt(5));
    TEST_ASSERT_NOT_NULL(tgt(1));
    TEST_ASSERT_NOT_NULL(tgt(2));
    TEST_ASSERT_NOT_NULL(tgt(970000001));
    /* an update of an existing target still works when the table is full */
    TEST_ASSERT_EQUAL(ND_OK, send_pos(1, N2K_AIS_CLASS_A, 0, 2950, 0, -5, T0 + 3000));
}

static void test_table_full_spares_warning_but_takes_calm_one(void)
{
    ais_setup_cap(2, NULL);
    send_pos(1, N2K_AIS_CLASS_A, 0, 8000, 0, -5, T0);      /* warning (tcpa 800 s) */
    send_pos(2, N2K_AIS_CLASS_A, 0, 20000, 0, 0, T0 + 10);
    step_own(5, 0, T0 + 1000);
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(1));
    TEST_ASSERT_EQUAL(ND_OK, send_pos(3, N2K_AIS_CLASS_A, 0, 9000, 0, 0, T0 + 2000));
    TEST_ASSERT_NOT_NULL(tgt(1));
    TEST_ASSERT_NULL(tgt(2));
}

static void test_extrapolation(void)
{
    send_pos(10, N2K_AIS_CLASS_B, 0, 3000, 0, 5, T0);   /* heading north at 5 m/s */
    step_own(0, 0, T0);
    float r0 = tgt(10)->range_m;
    step_own(0, 0, T0 + 60000);                          /* 60 s later: 300 m further */
    float r1 = tgt(10)->range_m;
    TEST_ASSERT_FLOAT_WITHIN(15.0, 3000.0 * 0.998, r0);  /* haversine vs WGS-84 LTP scale */
    TEST_ASSERT_FLOAT_WITHIN(1.5, 300.0 * 0.998, r1 - r0);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 0.0, tgt(10)->bearing_rad);
    /* reported position itself is unchanged */
    TEST_ASSERT_FLOAT_WITHIN(1e-9, place(0, 3000).lat_deg, tgt(10)->lat_deg);
    /* extrapolation stops at the lost time: 6 min cap for class B */
    step_own(0, 0, T0 + 600000);
    float r2 = tgt(10)->range_m;
    TEST_ASSERT_FLOAT_WITHIN(5.0, (3000.0 + 5.0 * 360.0) * 0.998, r2);
}

static void test_extrapolation_moves_cpa(void)
{
    /* target 6000 m north heading south, own stationary: tcpa shrinks with time */
    send_pos(10, N2K_AIS_CLASS_B, 0, 6000, 0, -5, T0);
    step_own(0, 0, T0);
    TEST_ASSERT_TRUE(tgt(10)->cpa_valid);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 1200.0, tgt(10)->tcpa_s);
    step_own(0, 0, T0 + 100000);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 1100.0, tgt(10)->tcpa_s);
    TEST_ASSERT_FLOAT_WITHIN(1.0, 0.0, tgt(10)->cpa_m);
}

static void test_sart_prefix_event_and_level(void)
{
    TEST_ASSERT_EQUAL(AIS_SPECIAL_SART, ais_special_from_mmsi(970123456));
    TEST_ASSERT_EQUAL(AIS_SPECIAL_MOB, ais_special_from_mmsi(972000001));
    TEST_ASSERT_EQUAL(AIS_SPECIAL_EPIRB, ais_special_from_mmsi(974999999));
    TEST_ASSERT_EQUAL(AIS_SPECIAL_NONE, ais_special_from_mmsi(971000000));
    TEST_ASSERT_EQUAL(AIS_SPECIAL_NONE, ais_special_from_mmsi(244970000));

    send_pos(972000042, N2K_AIS_CLASS_B, 4000, 4000, 0, 0, T0);
    TEST_ASSERT_EQUAL(1, ev_count(ND_EV_AIS_SART, 972000042));
    send_pos(972000042, N2K_AIS_CLASS_B, 4000, 4000, 0, 0, T0 + 1000);   /* not a new target */
    TEST_ASSERT_EQUAL(1, ev_count(ND_EV_AIS_SART, 0));
    step_own(0, 0, T0 + 2000);
    TEST_ASSERT_EQUAL(AIS_RISK_SART, risk_of(972000042));
    TEST_ASSERT_EQUAL(AIS_SPECIAL_MOB, tgt(972000042)->special);
    const nd_event_t *e = ev_last(ND_EV_AIS_RISK_CHANGED, 972000042);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, e->a);
    TEST_ASSERT_EQUAL(AIS_RISK_SART, e->b);
    /* cannot be acked here */
    TEST_ASSERT_EQUAL(ND_ERR_STATE, ais_ack(&g_ais, 972000042));
    /* stays a SART alarm while lost, even when own position is unknown */
    set_f(ND_F_BEST_LAT, T0, 0);
    g_snap.f[ND_F_BEST_LAT].t = 0;
    step_at(T0 + 400000);
    TEST_ASSERT_EQUAL(AIS_RISK_SART, risk_of(972000042));
    TEST_ASSERT_FALSE(ais_own_valid(&g_ais));
}

static void test_sorting_and_counts(void)
{
    send_pos(100, N2K_AIS_CLASS_A, 0, 500, 0, 0, T0);                 /* G: will be lost */
    nd_time_ms_t now = T0 + 300000;
    send_pos(1, N2K_AIS_CLASS_A, 0, 6500, 0, -5, now);                /* C: danger, tcpa 650 */
    send_pos(2, N2K_AIS_CLASS_A, 1400, 6000, 0, -5, now);             /* D: warning, tcpa 600 */
    send_pos(3, N2K_AIS_CLASS_A, 1000, 0, 0, 0, now);                 /* E: abeam, tcpa 0 */
    send_pos(4, N2K_AIS_CLASS_A, 0, -3000, 0, 0, now);                /* F: astern, diverging */
    step_own(5, 0, now);
    TEST_ASSERT_EQUAL(AIS_RISK_DANGER, risk_of(1));
    TEST_ASSERT_EQUAL(AIS_RISK_WARNING, risk_of(2));
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(3));
    TEST_ASSERT_EQUAL(AIS_RISK_NONE, risk_of(4));
    TEST_ASSERT_TRUE(tgt(100)->lost);
    TEST_ASSERT_FALSE(tgt(4)->cpa_valid);

    uint16_t s[10];
    size_t n = ais_sorted(&g_ais, AIS_SORT_RANGE, s, 10);
    TEST_ASSERT_EQUAL(5, n);
    uint32_t want_r[] = { 3, 4, 2, 1, 100 };
    for (size_t i = 0; i < n; i++) TEST_ASSERT_EQUAL(want_r[i], ais_target_at(&g_ais, s[i])->mmsi);

    n = ais_sorted(&g_ais, AIS_SORT_TCPA, s, 10);
    uint32_t want_t[] = { 3, 2, 1, 4, 100 };
    for (size_t i = 0; i < n; i++) TEST_ASSERT_EQUAL(want_t[i], ais_target_at(&g_ais, s[i])->mmsi);

    n = ais_sorted(&g_ais, AIS_SORT_RISK, s, 10);
    uint32_t want_k[] = { 1, 2, 3, 4, 100 };
    for (size_t i = 0; i < n; i++) TEST_ASSERT_EQUAL(want_k[i], ais_target_at(&g_ais, s[i])->mmsi);

    /* a short output buffer keeps the best entries */
    n = ais_sorted(&g_ais, AIS_SORT_RANGE, s, 2);
    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_EQUAL(3, ais_target_at(&g_ais, s[0])->mmsi);
    TEST_ASSERT_EQUAL(4, ais_target_at(&g_ais, s[1])->mmsi);

    TEST_ASSERT_EQUAL(1, ais_count_within_nm(&g_ais, 1.0));   /* E only; G is lost */
    TEST_ASSERT_EQUAL(2, ais_count_within_nm(&g_ais, 2.0));
    TEST_ASSERT_EQUAL(4, ais_count_within_nm(&g_ais, 4.0));
    TEST_ASSERT_EQUAL(4, ais_count_within_nm(&g_ais, 12.0));
    TEST_ASSERT_EQUAL(0, ais_count_within_nm(&g_ais, 0.1));
}

static void test_memory_size(void)
{
    TEST_ASSERT_LESS_OR_EQUAL(128, sizeof(ais_target_t));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_merge_static_then_dynamic);
    RUN_TEST(test_merge_class_b_extended_keeps_speed);
    RUN_TEST(test_aton_and_base_station_and_bad_input);
    RUN_TEST(test_lost_remove_class_a);
    RUN_TEST(test_lost_remove_class_b);
    RUN_TEST(test_lost_remove_aton);
    RUN_TEST(test_report_revives_lost_target);
    RUN_TEST(test_table_full_replaces_farthest_lost);
    RUN_TEST(test_table_full_replaces_oldest_when_none_lost);
    RUN_TEST(test_table_full_never_replaces_dangerous);
    RUN_TEST(test_table_full_spares_warning_but_takes_calm_one);
    RUN_TEST(test_extrapolation);
    RUN_TEST(test_extrapolation_moves_cpa);
    RUN_TEST(test_sart_prefix_event_and_level);
    RUN_TEST(test_sorting_and_counts);
    RUN_TEST(test_memory_size);
    return UNITY_END();
}
