/* navcore: current (set & drift) estimate §6.3, leeway, false-alarm soak. */
#include "nc_sim.h"

static sim_t S;

void setUp(void) {}
void tearDown(void) {}

static void assert_current(double set_deg, double drift_kn, double tol_kn)
{
    double set, drift;
    bool low;
    TEST_ASSERT_TRUE(nc_get_current(&S.nc, &set, &drift, &low));
    nd_vec2_t est = nm_vec_from_polar(drift, set);
    nd_vec2_t tru = nm_vec_from_polar(drift_kn * KNOT, set_deg * DEGR);
    double err = hypot(est.e - tru.e, est.n - tru.n) * ND_MS_TO_KN;
    char msg[80];
    snprintf(msg, sizeof msg, "current error %.3f kn (drift %.3f kn set %.1f)", err,
             drift * ND_MS_TO_KN, set / DEGR);
    TEST_ASSERT_TRUE_MESSAGE(err <= tol_kn, msg);
}

void test_current_converges_within_005kn_after_30min(void)
{
    sim_init(&S, NULL);
    S.cur_set = 120.0 * DEGR;
    S.cur_drift = 0.8 * KNOT;
    S.stw = 5.0 * KNOT;
    sim_until_trusted(&S, 70);
    sim_run(&S, 30 * 60);
    assert_current(120.0, 0.8, 0.05);
    double v;
    TEST_ASSERT_TRUE(sim_field(ND_F_CURRENT_DRIFT, &v));
    TEST_ASSERT_DOUBLE_WITHIN(0.05 * KNOT, 0.8 * KNOT, v);
    TEST_ASSERT_FALSE(nc_flags(&S.nc) & NC_FL_CUR_LOW_CONF);
}

void test_current_low_confidence_first_10min(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, 5 * 60);
    bool low = false;
    TEST_ASSERT_TRUE(nc_get_current(&S.nc, NULL, NULL, &low));
    TEST_ASSERT_TRUE(low);
    sim_run(&S, 6 * 60);
    TEST_ASSERT_TRUE(nc_get_current(&S.nc, NULL, NULL, &low));
    TEST_ASSERT_FALSE(low);
}

void test_current_with_leeway_model(void)
{
    nc_config_t c;
    nc_config_defaults(&c);
    c.leeway_k = 10.0;
    sim_init(&S, &c);
    S.heel = 15.0 * DEGR;
    S.stw = 6.0 * KNOT;
    S.leeway = 10.0 * (15.0 * DEGR) / 36.0;   /* K * heel / STW_kn^2 = 4.2 deg */
    S.cur_set = 300.0 * DEGR;
    S.cur_drift = 0.4 * KNOT;
    sim_until_trusted(&S, 70);
    sim_run(&S, 30 * 60);
    assert_current(300.0, 0.4, 0.05);         /* leeway not absorbed into current */
}

void test_current_frozen_when_not_trusted(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, 20 * 60);
    double set0, d0, set1, d1;
    TEST_ASSERT_TRUE(nc_get_current(&S.nc, &set0, &d0, NULL));
    S.gnss_on = false;
    S.cur_drift = 2.0 * KNOT;                  /* real current changes; estimate must not */
    sim_run(&S, 600);
    TEST_ASSERT_TRUE(nc_get_current(&S.nc, &set1, &d1, NULL));
    TEST_ASSERT_EQUAL_DOUBLE(d0, d1);
    TEST_ASSERT_EQUAL_DOUBLE(set0, set1);
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_CUR_FROZEN);
}

void test_ep_without_current_option(void)
{
    nc_config_t c;
    nc_config_defaults(&c);
    c.use_current = false;
    sim_init(&S, &c);
    S.cur_drift = 0.0;
    sim_until_trusted(&S, 70);
    sim_run(&S, 600);
    S.gnss_on = false;
    sim_run(&S, 1800);
    TEST_ASSERT_TRUE(sim_ep_err(&S) < 30.0);   /* pure DR, no current: exact */
}

/* Normal sailing for 3 h with tacks, 4 % STW error and 3 deg compass error:
 * no false SUSPECT from the long-baseline G3 or anything else. */
void test_soak_no_false_alarms_with_tacks(void)
{
    sim_init(&S, NULL);
    S.cur_set = 250.0 * DEGR;
    S.cur_drift = 0.7 * KNOT;
    sim_until_trusted(&S, 70);
    double hdgs[2] = {40.0 * DEGR, 130.0 * DEGR};
    for (int leg = 0; leg < 9; leg++) {
        double target = hdgs[leg % 2];
        /* turn at 3 deg/s */
        while (fabs(nm_angle_diff(target, S.hdg)) > 3.0 * DEGR) {
            S.hdg = nm_wrap_2pi(S.hdg + (nm_angle_diff(target, S.hdg) > 0 ? 3.0 : -3.0) * DEGR);
            sim_step(&S);
        }
        S.hdg = target;
        /* sensor errors: STW reads 4 % low, magnetic heading 3 deg off */
        S.stw_override = S.stw * 0.96;
        for (int i = 0; i < 20 * 60; i++) {
            /* 3 deg heading error, injected through the sensor variation */
            S.var_sensor_override = S.decl + 3.0 * DEGR;
            sim_step(&S);
            if (nc_state(&S.nc) != ND_INTEGRITY_TRUSTED) {
                char msg[96];
                snprintf(msg, sizeof msg, "false %s at leg %d s %d bits %08x",
                         nc_state_name(nc_state(&S.nc)), leg, i, (unsigned)nc_check_bits(&S.nc));
                TEST_FAIL_MESSAGE(msg);
            }
        }
    }
    TEST_ASSERT_EQUAL_INT(0, sim_count(&S, ND_EV_INTEGRITY_CHANGED) - 1);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_current_converges_within_005kn_after_30min);
    RUN_TEST(test_current_low_confidence_first_10min);
    RUN_TEST(test_current_with_leeway_model);
    RUN_TEST(test_current_frozen_when_not_trusted);
    RUN_TEST(test_ep_without_current_option);
    RUN_TEST(test_soak_no_false_alarms_with_tacks);
    return UNITY_END();
}
