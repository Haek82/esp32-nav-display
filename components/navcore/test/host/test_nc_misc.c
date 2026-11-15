/* navcore: log failed, wind, depth, SUSPECT anchor rule, DR legs, events, gaps. */
#include "nc_sim.h"

static sim_t S;

void setUp(void) {}
void tearDown(void) {}

static double field(nd_field_t f)
{
    double v = NAN;
    TEST_ASSERT_TRUE(sim_field(f, &v));
    return v;
}

void test_log_failed_detection_and_fallback(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, 15 * 60);
    S.stw_override = 0.1 * KNOT;       /* fouled paddlewheel */
    sim_run(&S, 58);
    TEST_ASSERT_EQUAL_INT(0, sim_count(&S, ND_EV_LOG_FAILED));
    sim_run(&S, 4);
    TEST_ASSERT_EQUAL_INT(1, sim_count(&S, ND_EV_LOG_FAILED));
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_LOG_FAILED);
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_SPEED_EST);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));   /* G5 not tripped by the log */
    TEST_ASSERT_FALSE(nc_check_bits(&S.nc) & NC_CHK(5));
    TEST_ASSERT_FALSE(sim_field(ND_F_TWS, NULL));                    /* no own true wind on a bad log */
    sim_run(&S, 300);
    TEST_ASSERT_EQUAL_INT(1, sim_count(&S, ND_EV_LOG_FAILED));      /* no repeat */

    /* GNSS lost: EP runs on the learnt STW_est */
    S.gnss_on = false;
    for (int i = 0; i < 20 * 60; i++) {
        sim_step(&S);
        TEST_ASSERT_TRUE(sim_ep_err(&S) <= sim_ep_r(&S));
    }
    TEST_ASSERT_TRUE(sim_ep_err(&S) < 100.0);

    /* log cleaned: recovers after 60 s of plausible STW */
    S.stw_override = NAN;
    sim_run(&S, 62);
    TEST_ASSERT_FALSE(nc_flags(&S.nc) & NC_FL_LOG_FAILED);
}

void test_stw_missing_counts_as_log_failed(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, 600);
    S.stw_on = false;
    sim_run(&S, 70);
    TEST_ASSERT_EQUAL_INT(1, sim_count(&S, ND_EV_LOG_FAILED));
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_SPEED_EST);
}

void test_true_wind_own_values(void)
{
    sim_init(&S, NULL);
    S.wind_on = true;
    sim_until_trusted(&S, 70);
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(NC_WIND_OWN, nc_wind_source(&S.nc));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, S.tws, field(ND_F_TWS));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, S.twd, field(ND_F_TWD));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, nm_wrap_pi(S.twd - S.hdg), field(ND_F_TWA));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, S.stw * cos(nm_wrap_pi(S.twd - S.hdg)), field(ND_F_VMG));
    TEST_ASSERT_TRUE(sim_field(ND_F_GWS, NULL));
}

void test_true_wind_falls_back_to_ext_when_stw_stale(void)
{
    sim_init(&S, NULL);
    S.wind_on = true;
    S.ext_wind_on = true;
    S.tws_ext = 11.0 * KNOT;
    S.twa_ext = -40.0 * DEGR;
    sim_until_trusted(&S, 70);
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(NC_WIND_OWN, nc_wind_source(&S.nc));
    S.stw_on = false;
    sim_run(&S, 7);
    TEST_ASSERT_EQUAL_INT(NC_WIND_EXT, nc_wind_source(&S.nc));
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_WIND_EXT);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, S.tws_ext, field(ND_F_TWS));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, S.twa_ext, field(ND_F_TWA));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, nm_wrap_2pi(S.hdg + S.twa_ext), field(ND_F_TWD));
    TEST_ASSERT_FALSE(sim_field(ND_F_VMG, NULL));
    S.stw_on = true;
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(NC_WIND_OWN, nc_wind_source(&S.nc));
}

void test_true_wind_source_ext_setting(void)
{
    nc_config_t c;
    nc_config_defaults(&c);
    c.true_wind_source = NC_TW_EXT;
    sim_init(&S, &c);
    S.wind_on = true;
    S.ext_wind_on = true;
    S.tws_ext = 9.0 * KNOT;
    S.twa_ext = 50.0 * DEGR;
    sim_until_trusted(&S, 70);
    TEST_ASSERT_EQUAL_INT(NC_WIND_EXT, nc_wind_source(&S.nc));
    S.ext_wind_on = false;
    sim_run(&S, 7);
    TEST_ASSERT_EQUAL_INT(NC_WIND_OWN, nc_wind_source(&S.nc));
}

void test_ground_wind_invalid_when_not_trusted(void)
{
    sim_init(&S, NULL);
    S.wind_on = true;
    sim_until_trusted(&S, 70);
    sim_run(&S, 60);
    TEST_ASSERT_TRUE(sim_field(ND_F_GWS, NULL));
    S.spoof_off.n = 20.0 * ND_NM_TO_M;
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    TEST_ASSERT_FALSE(sim_field(ND_F_GWS, NULL));
    TEST_ASSERT_FALSE(sim_field(ND_F_GWD, NULL));
    TEST_ASSERT_TRUE(sim_field(ND_F_TWD, NULL));         /* own TWD on the trusted heading */
}

void test_depth_offsets(void)
{
    nc_config_t c;
    nc_config_defaults(&c);
    c.draft_m = 1.9;
    c.xdcr_depth_m = 0.5;
    c.keel_offset_m = -0.1;
    sim_init(&S, &c);
    S.depth_on = true;
    S.depth = 8.0;
    sim_step(&S);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 8.5, field(ND_F_DEPTH_SURFACE));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 8.0 - 1.4 - 0.1, field(ND_F_DEPTH_KEEL));

    sim_init(&S, NULL);                                  /* draft not configured */
    S.depth_on = true;
    sim_step(&S);
    TEST_ASSERT_FALSE(sim_field(ND_F_DEPTH_KEEL, NULL));
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_DEPTH_NO_KEEL);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 12.0, field(ND_F_DEPTH_SURFACE));
}

void test_suspect_never_updates_trusted_fix(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, 600);
    S.hdop = 5.0;                                        /* G2 suspect, position fine */
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_SUSPECT, nc_state(&S.nc));
    nc_status_t a, b;
    nc_get_status(&S.nc, &a);
    for (int i = 0; i < 300; i++) {
        sim_step(&S);
        nc_get_status(&S.nc, &b);
        TEST_ASSERT_EQUAL_DOUBLE(a.anchor.lat_deg, b.anchor.lat_deg);
        TEST_ASSERT_EQUAL_DOUBLE(a.anchor.lon_deg, b.anchor.lon_deg);
        TEST_ASSERT_EQUAL_UINT64(a.anchor_t, b.anchor_t);
    }
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_SUSPECT, nc_state(&S.nc));
    double lat;
    nd_value_t g;
    TEST_ASSERT_TRUE(sim_field(ND_F_BEST_LAT, &lat));   /* best is still GNSS */
    TEST_ASSERT_TRUE(bd_get(ND_F_GNSS_LAT, &g));
    TEST_ASSERT_EQUAL_DOUBLE(g.v, lat);
    TEST_ASSERT_TRUE(sim_ep_err(&S) <= sim_ep_r(&S));

    S.hdop = 0.9;
    sim_run(&S, 9);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_SUSPECT, nc_state(&S.nc));
    sim_run(&S, 2);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
    nc_get_status(&S.nc, &b);
    TEST_ASSERT_TRUE(b.anchor_t > a.anchor_t);
}

void test_dr_legs_auto_and_manual(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    nc_leg_info_t li;
    sim_step(&S);
    nc_get_dr_leg(&S.nc, &li);
    TEST_ASSERT_TRUE(li.active);
    TEST_ASSERT_FALSE(li.manual);
    sim_run(&S, 30 * 60);
    nc_get_dr_leg(&S.nc, &li);
    TEST_ASSERT_TRUE(li.drun_m > 5000.0);
    sim_run(&S, 31 * 60);
    TEST_ASSERT_EQUAL_INT(1, sim_count(&S, ND_EV_DR_LEG_DONE));
    nc_leg_result_t h[4];
    TEST_ASSERT_EQUAL_INT(1, nc_get_leg_history(&S.nc, h, 4));
    TEST_ASSERT_DOUBLE_WITHIN(60.0, 3600.0, h[0].dur_s);
    TEST_ASSERT_TRUE(h[0].drun_m > 10000.0);
    /* current frozen at leg start (learnt during the first minutes): small error */
    TEST_ASSERT_TRUE(h[0].ep_err_pct < 5.0);
    TEST_ASSERT_TRUE(h[0].dr_err_m > h[0].ep_err_m);     /* DR has no current */
    TEST_ASSERT_TRUE(isfinite(nc_leg_median_pct(&S.nc)));

    sim_run(&S, 120);
    TEST_ASSERT_EQUAL(ND_OK, nc_start_dr_leg(&S.nc, S.t));
    TEST_ASSERT_EQUAL_INT(2, sim_count(&S, ND_EV_DR_LEG_DONE));
    nc_get_dr_leg(&S.nc, &li);
    TEST_ASSERT_TRUE(li.manual);
    S.gnss_on = false;
    sim_run(&S, 15);
    nc_get_dr_leg(&S.nc, &li);
    TEST_ASSERT_FALSE(li.active);                        /* aborted outside TRUSTED */
    TEST_ASSERT_EQUAL(ND_ERR_STATE, nc_start_dr_leg(&S.nc, S.t));
}

void test_irregular_steps_and_gaps(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, 20 * 60);
    S.gnss_on = false;
    for (int i = 0; i < 400; i++) {
        sim_step_dt(&S, (i % 3 == 0) ? 3000u : 1000u);
        TEST_ASSERT_TRUE(sim_ep_err(&S) <= sim_ep_r(&S));
    }
    sim_step_dt(&S, 60000u);                              /* a one-minute gap */
    TEST_ASSERT_TRUE(sim_ep_err(&S) <= sim_ep_r(&S));
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_LOST, nc_state(&S.nc));
}

void test_no_event_spam(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, 600);
    S.gnss_on = false;          /* T > S > L */
    sim_run(&S, 600);
    S.gnss_on = true;           /* L > R > T */
    sim_run(&S, 120);
    S.spoof_off.n = 30000.0;    /* T > R, then 10 min stuck */
    sim_run(&S, 600);
    TEST_ASSERT_EQUAL_INT(1 + 2 + 2 + 1, sim_count(&S, ND_EV_INTEGRITY_CHANGED));
    sim_assert_event_chain(&S);
    TEST_ASSERT_EQUAL_INT(0, sim_count(&S, ND_EV_HEADING_LOST));
    TEST_ASSERT_EQUAL_INT(0, sim_count(&S, ND_EV_LOG_FAILED));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_log_failed_detection_and_fallback);
    RUN_TEST(test_stw_missing_counts_as_log_failed);
    RUN_TEST(test_true_wind_own_values);
    RUN_TEST(test_true_wind_falls_back_to_ext_when_stw_stale);
    RUN_TEST(test_true_wind_source_ext_setting);
    RUN_TEST(test_ground_wind_invalid_when_not_trusted);
    RUN_TEST(test_depth_offsets);
    RUN_TEST(test_suspect_never_updates_trusted_fix);
    RUN_TEST(test_dr_legs_auto_and_manual);
    RUN_TEST(test_irregular_steps_and_gaps);
    RUN_TEST(test_no_event_spam);
    return UNITY_END();
}
