/* navcore: SPEC §13.2 jamming / spoofing scenarios (a)-(f). */
#include "nc_sim.h"

static sim_t S;

void setUp(void) {}
void tearDown(void) {}

/** Boot, get TRUSTED and learn the current for `learn_s`. */
static void warm(int learn_s)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, learn_s);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
}

static void assert_ep_inside_r(void)
{
    double e = sim_ep_err(&S), r = sim_ep_r(&S);
    if (!(e <= r)) {
        char msg[96];
        snprintf(msg, sizeof msg, "EP error %.1f m > r(t) %.1f m at t=%llu", e, r,
                 (unsigned long long)S.t);
        TEST_FAIL_MESSAGE(msg);
    }
}

/* (a) GNSS dropout 30 min */
void test_a_dropout_30min_lost_then_recover(void)
{
    warm(20 * 60);
    S.gnss_on = false;
    sim_run(&S, 4);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_SUSPECT, nc_state(&S.nc));
    sim_run(&S, 7);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_LOST, nc_state(&S.nc));
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK_REJ(1));
    for (int i = 0; i < 30 * 60; i++) {
        sim_step(&S);
        assert_ep_inside_r();
        TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_LOST, nc_state(&S.nc));
    }
    double lat, ep_lat;
    TEST_ASSERT_TRUE(sim_field(ND_F_BEST_LAT, &lat));
    TEST_ASSERT_TRUE(sim_field(ND_F_EP_LAT, &ep_lat));
    TEST_ASSERT_EQUAL_DOUBLE(ep_lat, lat);                 /* best = EP */
    TEST_ASSERT_FALSE(sim_field(ND_F_GWS, NULL));
    /* r(30 min) ~ 10 + 0.04*5.6 km + 0.25 kn*30 min = ~466 m */
    TEST_ASSERT_DOUBLE_WITHIN(50.0, 466.0, sim_ep_r(&S));

    S.gnss_on = true;
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    sim_run(&S, 58);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    sim_run(&S, 3);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
    TEST_ASSERT_LESS_THAN_DOUBLE(20.0, sim_ep_err(&S));     /* re-anchored */
    sim_assert_event_chain(&S);
    TEST_ASSERT_EQUAL_INT(5, sim_count(&S, ND_EV_INTEGRITY_CHANGED)); /* U>T>S>L>R>T */
}

/* (b) sudden 20 NM jump */
void test_b_jump_20nm_rejected_no_auto_recovery(void)
{
    warm(15 * 60);
    S.spoof_off.n = 15.0 * ND_NM_TO_M;
    S.spoof_off.e = -13.0 * ND_NM_TO_M;   /* ~20 NM inland-ish */
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    nc_check_bits_t b = nc_check_bits(&S.nc);
    TEST_ASSERT_TRUE(b & NC_CHK_REJ(3));
    TEST_ASSERT_TRUE(b & NC_CHK_REJ(4));
    nd_event_t last = S.ev[S.nev - 1];
    TEST_ASSERT_EQUAL_INT(ND_EV_INTEGRITY_CHANGED, last.type);
    TEST_ASSERT_TRUE((uint32_t)last.c & NC_CHK_REJ(3));

    for (int i = 0; i < 20 * 60; i++) {
        sim_step(&S);
        TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
        assert_ep_inside_r();
    }
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_GNSS_OUTSIDE_R);
    double d;
    TEST_ASSERT_TRUE(nc_get_gnss_ep_offset(&S.nc, &d, NULL));
    TEST_ASSERT_DOUBLE_WITHIN(1500.0, 20.0 * ND_NM_TO_M, d);

    /* user accepts: TRUSTED on the (spoofed) GNSS, stays there */
    TEST_ASSERT_EQUAL(ND_OK, nc_accept_gnss(&S.nc, S.t));
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
    sim_run(&S, 60);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
    sim_assert_event_chain(&S);
}

void test_b_jump_then_spoof_ends_auto_recovers(void)
{
    warm(15 * 60);
    S.spoof_off.n = 20.0 * ND_NM_TO_M;
    sim_run(&S, 10 * 60);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    S.spoof_off.n = 0.0;               /* real signal back, consistent with EP */
    sim_run(&S, 59);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    sim_run(&S, 3);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
}

/* (c) slow drag 2 kn off the true track */
void test_c_slow_drag_suspect_then_rejected(void)
{
    warm(20 * 60);
    /* 2 kn perpendicular to the track (heading 070 -> drag towards 160) */
    S.drag_v = nm_vec_from_polar(2.0 * KNOT, 160.0 * DEGR);
    bool seen_suspect = false;
    int t_rej = -1;
    nc_status_t st;
    nd_pos_t anchor_at_suspect = {0, 0};
    for (int i = 0; i < 20 * 60; i++) {
        sim_step(&S);
        nd_integrity_t s = nc_state(&S.nc);
        if (s == ND_INTEGRITY_SUSPECT && !seen_suspect) {
            seen_suspect = true;
            TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK(3));
            nc_get_status(&S.nc, &st);
            anchor_at_suspect = st.anchor;
            assert_ep_inside_r();          /* rolled back to before the drag */
        }
        if (seen_suspect && s != ND_INTEGRITY_TRUSTED) {
            nc_get_status(&S.nc, &st);    /* trusted fix never follows the drag */
            TEST_ASSERT_EQUAL_DOUBLE(anchor_at_suspect.lat_deg, st.anchor.lat_deg);
            TEST_ASSERT_EQUAL_DOUBLE(anchor_at_suspect.lon_deg, st.anchor.lon_deg);
        }
        if (s == ND_INTEGRITY_REJECTED && t_rej < 0) t_rej = i;
        if (t_rej >= 0) {
            TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, s);  /* no auto-recovery */
            assert_ep_inside_r();
        }
    }
    TEST_ASSERT_TRUE(seen_suspect);
    TEST_ASSERT_TRUE(t_rej > 0);
    TEST_ASSERT_TRUE(t_rej < 12 * 60);
    /* the trusted fix lies on the true track: within r of where the truth was */
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_GNSS_OUTSIDE_R);
    sim_assert_event_chain(&S);
}

/* (d) frozen position */
void test_d_frozen_position_g11(void)
{
    warm(10 * 60);
    S.frozen = true;
    S.frozen_pos = S.truth;
    sim_run(&S, 25);
    TEST_ASSERT_FALSE(nc_check_bits(&S.nc) & NC_CHK(11));
    sim_run(&S, 7);
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK(11));
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_SUSPECT, nc_state(&S.nc));
    sim_run(&S, 32);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK_REJ(11));
    sim_run(&S, 300);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    assert_ep_inside_r();
}

void test_d_frozen_at_anchor_is_not_g11(void)
{
    warm(5 * 60);
    S.stw = 0.0;
    S.cur_drift = 0.0;
    S.noise_m = 0.0;
    S.frozen = true;
    S.frozen_pos = S.truth;
    sim_run(&S, 120);
    TEST_ASSERT_FALSE(nc_check_bits(&S.nc) & NC_CHK(11));
}

/* (e) time jump */
void test_e_time_jump_suspect_and_ais_preferred(void)
{
    sim_init(&S, NULL);
    S.ais_on = true;
    sim_until_trusted(&S, 70);
    sim_run(&S, 120);
    nc_clock_src_t src;
    nd_utc_ms_t u = nc_utc_now(&S.nc, S.t, &src);
    TEST_ASSERT_EQUAL_INT(NC_CLK_GNSS, src);
    TEST_ASSERT_DOUBLE_WITHIN(5.0, sim_utc(&S), (double)u);

    S.utc_err_ms = 30000.0;                  /* GNSS time +30 s */
    sim_step(&S);
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK(7));
    TEST_ASSERT_FALSE(nc_check_bits(&S.nc) & NC_CHK_REJ(7));
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_SUSPECT, nc_state(&S.nc));
    sim_run(&S, 30);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_SUSPECT, nc_state(&S.nc));
    u = nc_utc_now(&S.nc, S.t, &src);
    TEST_ASSERT_EQUAL_INT(NC_CLK_AIS, src);  /* AIS base-station UTC preferred */
    TEST_ASSERT_DOUBLE_WITHIN(1500.0, sim_utc(&S), (double)u);

    S.utc_err_ms = 3600000.0;                /* +1 h: reject */
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK_REJ(7));
    sim_run(&S, 30);
    u = nc_utc_now(&S.nc, S.t, &src);
    TEST_ASSERT_EQUAL_INT(NC_CLK_AIS, src);
    TEST_ASSERT_DOUBLE_WITHIN(1500.0, sim_utc(&S), (double)u);

    /* GNSS time correct again, position consistent: recovers */
    S.utc_err_ms = 0.0;
    sim_run(&S, 65);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
    sim_assert_event_chain(&S);
}

void test_e_time_jump_without_ais(void)
{
    warm(60);
    S.utc_err_ms = -10000.0;
    sim_step(&S);
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK(7));
    nc_clock_src_t src;
    nd_utc_ms_t u = nc_utc_now(&S.nc, S.t, &src);
    TEST_ASSERT_DOUBLE_WITHIN(1500.0, sim_utc(&S), (double)u);   /* clock ignores the jump */
}

/* (f) two sources disagree: only with has_second_gnss (test_nc_boot covers G9). */
void test_f_g9_skipped_without_second_gnss(void)
{
    warm(60);
    nc_second_gnss(&S.nc, nm_dead_reckon(S.truth, (nd_vec2_t){0.0, 5000.0}, 1.0), S.t + 1000);
    sim_step(&S);
    TEST_ASSERT_FALSE(nc_check_bits(&S.nc) & (NC_CHK(9) | NC_CHK_REJ(9)));
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
}

/* Other checks */
void test_g8_altitude(void)
{
    warm(60);
    S.alt = 150.0;
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_SUSPECT, nc_state(&S.nc));
    S.alt = 800.0;
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
}

void test_g10_snr_pattern_suspect_only(void)
{
    warm(60);
    S.snr_min = 49.0;
    S.snr_max = 50.0;
    sim_run(&S, 120);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_SUSPECT, nc_state(&S.nc));
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK(10));
    S.snr_min = 30.0;
    sim_run(&S, 12);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
}

void test_g2_no_fix_rejects(void)
{
    warm(60);
    S.fix_type = ND_FIX_NONE;
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK_REJ(2));
}

void test_g5_sog_mismatch(void)
{
    warm(10 * 60);
    /* spoofer adds 3 kn along the track: SOG off by 3 kn */
    S.drag_v = nm_vec_from_polar(3.0 * KNOT, 70.0 * DEGR);
    bool g5 = false;
    for (int i = 0; i < 120 && !g5; i++) {
        sim_step(&S);
        g5 = (nc_check_bits(&S.nc) & NC_CHK(5)) != 0;
    }
    TEST_ASSERT_TRUE(g5 || nc_state(&S.nc) != ND_INTEGRITY_TRUSTED);
    TEST_ASSERT_NOT_EQUAL(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_dropout_30min_lost_then_recover);
    RUN_TEST(test_b_jump_20nm_rejected_no_auto_recovery);
    RUN_TEST(test_b_jump_then_spoof_ends_auto_recovers);
    RUN_TEST(test_c_slow_drag_suspect_then_rejected);
    RUN_TEST(test_d_frozen_position_g11);
    RUN_TEST(test_d_frozen_at_anchor_is_not_g11);
    RUN_TEST(test_e_time_jump_suspect_and_ais_preferred);
    RUN_TEST(test_e_time_jump_without_ais);
    RUN_TEST(test_f_g9_skipped_without_second_gnss);
    RUN_TEST(test_g8_altitude);
    RUN_TEST(test_g10_snr_pattern_suspect_only);
    RUN_TEST(test_g2_no_fix_rejects);
    RUN_TEST(test_g5_sog_mismatch);
    return UNITY_END();
}
