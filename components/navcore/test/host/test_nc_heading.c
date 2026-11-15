/* navcore: heading / variation (F-HDG, F-HDG-5) and heading loss (§6.9). */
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

void test_true_heading_from_magnetic_and_variation(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_step(&S);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, S.hdg, field(ND_F_HDG_TRUE));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, S.decl, field(ND_F_VARIATION));
    /* Finland ~ +9..+12 deg E */
    TEST_ASSERT_TRUE(S.decl > 7.0 * DEGR && S.decl < 13.0 * DEGR);
}

void test_wmm_used_without_sensor_variation(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    S.var_sensor_override = 0.0;
    bd_invalidate(ND_F_VARIATION_SENSOR);
    /* stop sending 127258: write heading only */
    S.hdg_on = false;
    for (int i = 0; i < 400; i++) {
        bd_set(ND_F_HDG_MAG, nm_wrap_2pi(S.hdg - S.decl), SIM_SRC, S.t + 1000);
        sim_step(&S);
    }
    TEST_ASSERT_DOUBLE_WITHIN(0.05 * DEGR, S.decl, field(ND_F_VARIATION));
    TEST_ASSERT_DOUBLE_WITHIN(0.05 * DEGR, S.hdg, field(ND_F_HDG_TRUE));
}

void test_deviation_table(void)
{
    nc_config_t c;
    nc_config_defaults(&c);
    c.dev_enable = true;
    for (int i = 0; i < 8; i++) c.dev_rad[i] = 0.0;
    c.dev_rad[1] = 4.0 * DEGR;   /* 045 */
    c.dev_rad[2] = 2.0 * DEGR;   /* 090 */
    sim_init(&S, &c);
    sim_until_trusted(&S, 70);
    sim_step(&S);
    double mag = nm_wrap_2pi(S.hdg - S.decl);           /* ~60 deg */
    double f = (mag / DEGR - 45.0) / 45.0;
    double dev = (4.0 * (1.0 - f) + 2.0 * f) * DEGR;
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, nm_wrap_2pi(S.hdg + dev), field(ND_F_HDG_TRUE));
}

void test_variation_frozen_while_rejected(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, 600);
    double h0 = field(ND_F_HDG_TRUE);
    /* spoof: 20 NM jump and the Orca's variation (from its spoofed position) shifts 6 deg */
    S.spoof_off.n = 20.0 * ND_NM_TO_M;
    S.var_sensor_override = S.decl + 6.0 * DEGR;
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    for (int i = 0; i < 600; i++) {
        sim_step(&S);
        TEST_ASSERT_DOUBLE_WITHIN(0.05 * DEGR, h0, field(ND_F_HDG_TRUE));
    }
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_VAR_FROZEN);
}

void test_true_only_heading_back_computed(void)
{
    sim_init(&S, NULL);
    S.hdg_true_only = true;
    sim_until_trusted(&S, 70);
    sim_step(&S);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, S.hdg, field(ND_F_HDG_TRUE));
    TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_HDG_BACKCOMP);
    /* rejected: source variation changes, its true heading does not -> ours does not */
    S.spoof_off.n = 20.0 * ND_NM_TO_M;
    S.var_sensor_override = S.decl - 5.0 * DEGR;
    sim_run(&S, 120);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_REJECTED, nc_state(&S.nc));
    TEST_ASSERT_DOUBLE_WITHIN(0.05 * DEGR, S.hdg, field(ND_F_HDG_TRUE));
}

void test_heading_lost_in_ep_mode_ep_invalid_after_2min(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, 15 * 60);
    S.gnss_on = false;
    sim_run(&S, 60);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_LOST, nc_state(&S.nc));
    double r0 = sim_ep_r(&S);
    sim_run(&S, 60);
    double rate_normal = (sim_ep_r(&S) - r0) / 60.0;

    S.hdg_on = false;
    int t_lost = -1, t_inv = -1;
    for (int i = 0; i < 200; i++) {
        sim_step(&S);
        if (t_lost < 0 && sim_count(&S, ND_EV_HEADING_LOST) == 1) {
            t_lost = i;
            r0 = sim_ep_r(&S);
        }
        if (t_lost >= 0 && i == t_lost + 60) {
            double rate_lost = (sim_ep_r(&S) - r0) / 60.0;
            TEST_ASSERT_DOUBLE_WITHIN(0.05 * rate_normal, 3.0 * rate_normal, rate_lost);
            TEST_ASSERT_TRUE(nc_flags(&S.nc) & NC_FL_HDG_HOLD);
            TEST_ASSERT_TRUE(sim_ep_err(&S) <= sim_ep_r(&S));   /* still on the last heading */
        }
        if (t_inv < 0 && nc_state(&S.nc) == ND_INTEGRITY_EP_INVALID) t_inv = i;
    }
    TEST_ASSERT_TRUE(t_lost >= 4 && t_lost <= 6);       /* stale > 5 s */
    TEST_ASSERT_TRUE(t_inv - t_lost >= 120 && t_inv - t_lost <= 122);
    TEST_ASSERT_FALSE(sim_field(ND_F_BEST_LAT, NULL));  /* position unknown */
    TEST_ASSERT_FALSE(sim_field(ND_F_EP_LAT, NULL));
    nc_status_t st;
    nc_get_status(&S.nc, &st);
    TEST_ASSERT_TRUE(st.ep_valid);                       /* last EP kept for the greyed display */
    TEST_ASSERT_EQUAL_INT(1, sim_count(&S, ND_EV_HEADING_LOST));

    /* heading back: EP continues (LOST), r has grown with full distance run */
    S.hdg_on = true;
    sim_step(&S);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_LOST, nc_state(&S.nc));
    TEST_ASSERT_EQUAL_INT(1, sim_count(&S, ND_EV_HEADING_RESTORED));
    TEST_ASSERT_TRUE(sim_ep_err(&S) <= sim_ep_r(&S));
    sim_assert_event_chain(&S);
}

void test_heading_lost_while_trusted_stays_on_gnss(void)
{
    sim_init(&S, NULL);
    sim_until_trusted(&S, 70);
    sim_run(&S, 15 * 60);
    double d0 = NAN, d1;
    S.hdg_on = false;
    for (int i = 0; i < 10 * 60; i++) {
        sim_step(&S);
        TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));
        if (isnan(d0) && sim_count(&S, ND_EV_HEADING_LOST) == 1)
            TEST_ASSERT_TRUE(nc_get_current(&S.nc, NULL, &d0, NULL));
    }
    nd_value_t lat, glat;
    TEST_ASSERT_TRUE(bd_get(ND_F_BEST_LAT, &lat));
    TEST_ASSERT_TRUE(bd_get(ND_F_GNSS_LAT, &glat));
    TEST_ASSERT_EQUAL_DOUBLE(glat.v, lat.v);
    TEST_ASSERT_FALSE(sim_field(ND_F_HDG_TRUE, NULL));
    TEST_ASSERT_TRUE(nc_get_current(&S.nc, NULL, &d1, NULL));
    TEST_ASSERT_EQUAL_DOUBLE(d0, d1);                   /* current frozen */
    TEST_ASSERT_EQUAL_INT(1, sim_count(&S, ND_EV_HEADING_LOST));

    /* GNSS now fails too, heading lost > 2 min: straight to EP_INVALID */
    S.gnss_on = false;
    sim_run(&S, 12);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_EP_INVALID, nc_state(&S.nc));
    S.hdg_on = true;
    S.gnss_on = true;
    sim_run(&S, 70);
    TEST_ASSERT_EQUAL_INT(ND_INTEGRITY_TRUSTED, nc_state(&S.nc));  /* GNSS inside the grown r */
    sim_assert_event_chain(&S);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_true_heading_from_magnetic_and_variation);
    RUN_TEST(test_wmm_used_without_sensor_variation);
    RUN_TEST(test_deviation_table);
    RUN_TEST(test_variation_frozen_while_rejected);
    RUN_TEST(test_true_only_heading_back_computed);
    RUN_TEST(test_heading_lost_in_ep_mode_ep_invalid_after_2min);
    RUN_TEST(test_heading_lost_while_trusted_stays_on_gnss);
    return UNITY_END();
}
