/* navcore: boot rule, defaults, manual fix / accept, G9 inactive by default. */
#include "nc_sim.h"

static sim_t S;

void setUp(void) {}
void tearDown(void) {}

void test_defaults_match_spec(void)
{
    nc_config_t c;
    nc_config_defaults(&c);
    TEST_ASSERT_EQUAL_DOUBLE(3.0, c.g1_susp_s);
    TEST_ASSERT_EQUAL_DOUBLE(10.0, c.g1_rej_s);
    TEST_ASSERT_EQUAL_INT(5, c.g2_sats_susp);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 555.6, c.g3_rej_m);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 20.0 * KNOT, c.g4_susp_ms);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.25 * KNOT, c.ep_b_ms);
    TEST_ASSERT_EQUAL_DOUBLE(0.04, c.ep_a);
    TEST_ASSERT_EQUAL_DOUBLE(600.0, c.cur_tau_s);
    TEST_ASSERT_EQUAL_DOUBLE(60.0, c.startup_s);
    TEST_ASSERT_EQUAL_DOUBLE(120.0, c.hdg_hold_s);
    TEST_ASSERT_FALSE(c.has_second_gnss);
    TEST_ASSERT_TRUE(c.use_current);
    TEST_ASSERT_EQUAL_INT(NC_TW_OWN, c.true_wind_source);
}

void test_null_args(void)
{
    bd_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nc_init(NULL, NULL, NULL, NULL));
    sim_init(&S, NULL);
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nc_step(NULL, &snap, 1));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nc_step(&S.nc, NULL, 1));
    nd_pos_t bad = {95.0, 0.0};
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nc_manual_fix(&S.nc, bad, 10.0, 1));
}

void test_boot_unknown_until_60s_clean(void)
{
    sim_init(&S, NULL);
    for (int i = 0; i < 59; i++) {
        sim_step(&S);
        TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_UNKNOWN, nc_state(&S.nc));
        /* unverified GNSS published as best from the first fix; state stays UNKNOWN */
        double lat, st;
        nd_value_t g;
        TEST_ASSERT_TRUE(sim_field(ND_F_BEST_LAT, &lat));
        TEST_ASSERT_TRUE(bd_get(ND_F_GNSS_LAT, &g));
        TEST_ASSERT_EQUAL_DOUBLE(g.v, lat);
        TEST_ASSERT_TRUE(sim_field(ND_F_INTEGRITY_STATE, &st));
        TEST_ASSERT_EQUAL_DOUBLE(ND_INTEGRITY_UNKNOWN, st);
        TEST_ASSERT_FALSE(nc_get_ep(&S.nc, NULL, NULL));      /* no trusted fix yet */
    }
    sim_run(&S, 3);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
    TEST_ASSERT_TRUE(sim_field(ND_F_BEST_LAT, NULL));
    double v;
    TEST_ASSERT_TRUE(sim_field(ND_F_INTEGRITY_STATE, &v));
    TEST_ASSERT_EQUAL_DOUBLE(ND_INTEGRITY_TRUSTED, v);
    TEST_ASSERT_EQUAL_INT(1, sim_count(&S, ND_EV_INTEGRITY_CHANGED));
    TEST_ASSERT_LESS_THAN_DOUBLE(20.0, sim_ep_err(&S));
}

void test_boot_dirty_gnss_restarts_clean_timer(void)
{
    sim_init(&S, NULL);
    S.hdop = 5.0;                 /* G2 suspect */
    sim_run(&S, 40);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_UNKNOWN, nc_state(&S.nc));
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK(2));
    TEST_ASSERT_FALSE(sim_field(ND_F_BEST_LAT, NULL));       /* bad fix: no best position */
    S.hdop = 0.9;
    sim_step(&S);
    TEST_ASSERT_TRUE(sim_field(ND_F_BEST_LAT, NULL));        /* clean fix: published at once */
    sim_run(&S, 58);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_UNKNOWN, nc_state(&S.nc));
    sim_run(&S, 4);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
}

void test_boot_jump_in_startup_window_restarts_timer(void)
{
    sim_init(&S, NULL);
    sim_run(&S, 50);
    S.spoof_off.n = 20.0 * ND_NM_TO_M;   /* one jump: G4 for that fix */
    sim_step(&S);
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK_REJ(4));
    TEST_ASSERT_FALSE(sim_field(ND_F_BEST_LAT, NULL));       /* the jumped fix is not published */
    sim_run(&S, 30);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_UNKNOWN, nc_state(&S.nc));
    sim_run(&S, 35);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
}

void test_no_gnss_at_boot_then_manual_fix(void)
{
    sim_init(&S, NULL);
    S.gnss_on = false;
    sim_run(&S, 120);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_UNKNOWN, nc_state(&S.nc));
    TEST_ASSERT_FALSE(nc_get_ep(&S.nc, NULL, NULL));
    TEST_ASSERT_EQUAL(ND_ERR_STATE, nc_accept_gnss(&S.nc, S.t));

    TEST_ASSERT_EQUAL(ND_OK, nc_manual_fix(&S.nc, S.truth, 0.0, S.t));
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_LOST, nc_state(&S.nc));
    TEST_ASSERT_EQUAL_INT(1, sim_count(&S, ND_EV_MANUAL_FIX));
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 185.2, sim_ep_r(&S));    /* default 0.1 NM */
    sim_run(&S, 600);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_LOST, nc_state(&S.nc));
    double lat;
    TEST_ASSERT_TRUE(sim_field(ND_F_BEST_LAT, &lat));        /* best = EP */
    TEST_ASSERT_TRUE(sim_field(ND_F_HDG_TRUE, NULL));       /* variation from WMM at the EP */
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_VAR_PROVISIONAL);
    /* no current known: EP error ~ current * t = 0.5 kn * 10 min = 154 m, inside r */
    TEST_ASSERT_TRUE(sim_ep_err(&S) <= sim_ep_r(&S));

    /* GNSS comes back consistent: REJECTED, then TRUSTED after 60 s inside r(t) */
    S.gnss_on = true;
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    sim_run(&S, 58);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    sim_run(&S, 3);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
    sim_assert_event_chain(&S);
}

void test_manual_fix_while_trusted_consistent_keeps_state(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    TEST_ASSERT_EQUAL(ND_OK, nc_manual_fix(&S.nc, S.truth, 50.0, S.t));
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
    nd_pos_t far = nm_dead_reckon(S.truth, (nd_vec2_t){0.0, 2000.0}, 1.0);
    TEST_ASSERT_EQUAL(ND_OK, nc_manual_fix(&S.nc, far, 50.0, S.t));
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    sim_run(&S, 120);   /* GNSS 2 km from the fix: never auto-accepted */
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_GNSS_OUTSIDE_R);
    TEST_ASSERT_EQUAL(ND_OK, nc_accept_gnss(&S.nc, S.t));
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
    sim_run(&S, 30);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
    sim_assert_event_chain(&S);
}

void test_g9_inactive_by_default(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    for (int i = 0; i < 30; i++) {
        nc_second_gnss(&S.nc, nm_dead_reckon(S.truth, (nd_vec2_t){5000.0, 0.0}, 1.0), S.t);
        sim_step(&S);
        TEST_ASSERT_FALSE(nc_check_bits(&S.nc) & (NC_CHK(9) | NC_CHK_REJ(9)));
    }
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
}

void test_g9_active_with_second_gnss(void)
{
    nc_config_t c;
    nc_config_defaults(&c);
    c.has_second_gnss = true;
    sim_init(&S, &c);
    sim_until_trusted(&S, 70);
    /* second receiver 300 m away: suspect */
    nc_second_gnss(&S.nc, nm_dead_reckon(S.truth, (nd_vec2_t){300.0, 0.0}, 1.0), S.t + 1000);
    sim_step(&S);
    TEST_ASSERT_TRUE(nc_check_bits(&S.nc) & NC_CHK(9));
    TEST_ASSERT_FALSE(nc_check_bits(&S.nc) & NC_CHK_REJ(9));
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_SUSPECT, nc_state(&S.nc));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_defaults_match_spec);
    RUN_TEST(test_null_args);
    RUN_TEST(test_boot_unknown_until_60s_clean);
    RUN_TEST(test_boot_dirty_gnss_restarts_clean_timer);
    RUN_TEST(test_boot_jump_in_startup_window_restarts_timer);
    RUN_TEST(test_no_gnss_at_boot_then_manual_fix);
    RUN_TEST(test_manual_fix_while_trusted_consistent_keeps_state);
    RUN_TEST(test_g9_inactive_by_default);
    RUN_TEST(test_g9_active_with_second_gnss);
    return UNITY_END();
}
