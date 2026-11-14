#include <math.h>
#include "unity.h"
#include "nm_angle.h"
#include "nm_cpa.h"
#include "nm_geo.h"
#include "nm_wind.h"

void setUp(void) {}
void tearDown(void) {}

#define DEG(x) ND_DEG2RAD(x)

/* ---- true wind -------------------------------------------------------- */

static void test_true_wind_beam_reach(void)
{
    double tws, twa;
    TEST_ASSERT_EQUAL(ND_OK, nm_true_wind(10.0, DEG(90.0), 5.0, NAN, false, &tws, &twa));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 11.180339887, tws);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, DEG(116.565051), twa);   /* true wind is further aft */
}

static void test_true_wind_beating(void)
{
    double tws, twa;
    TEST_ASSERT_EQUAL(ND_OK, nm_true_wind(9.0, DEG(30.0), 3.0, NAN, false, &tws, &twa));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 6.575304, tws);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, DEG(43.186785), twa);
    /* port tack mirrors */
    TEST_ASSERT_EQUAL(ND_OK, nm_true_wind(9.0, DEG(-30.0), 3.0, NAN, false, &tws, &twa));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 6.575304, tws);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -DEG(43.186785), twa);
}

static void test_true_wind_running(void)
{
    double tws, twa;
    TEST_ASSERT_EQUAL(ND_OK, nm_true_wind(4.0, ND_PI, 5.0, NAN, false, &tws, &twa));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 9.0, tws);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, ND_PI, fabs(twa));
}

static void test_true_wind_stationary_and_calm(void)
{
    double tws, twa;
    TEST_ASSERT_EQUAL(ND_OK, nm_true_wind(7.0, DEG(40.0), 0.0, NAN, false, &tws, &twa));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 7.0, tws);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, DEG(40.0), twa);
    /* apparent wind equals boat speed dead ahead: no true wind, direction undefined */
    TEST_ASSERT_EQUAL(ND_OK, nm_true_wind(5.0, 0.0, 5.0, NAN, false, &tws, &twa));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, tws);
    TEST_ASSERT_TRUE(isnan(twa));
    /* AWA > pi is accepted (0..2pi input): 330 deg == -30 deg */
    double tws2, twa2;
    nm_true_wind(9.0, DEG(330.0), 3.0, NAN, false, &tws, &twa);
    nm_true_wind(9.0, DEG(-30.0), 3.0, NAN, false, &tws2, &twa2);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, twa2, twa);
}

static void test_true_wind_heel(void)
{
    double tws, twa;
    const double heel = DEG(30.0);
    /* stw = 0 so TWA == corrected AWA; tan(c) = tan(45)/cos(30) -> 49.1066 deg */
    nm_true_wind(10.0, DEG(45.0), 0.0, heel, true, &tws, &twa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, DEG(49.106605), twa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 10.0, tws);       /* AWS is not changed by the correction */
    /* correction off: AWA untouched even with a heel value */
    nm_true_wind(10.0, DEG(45.0), 0.0, heel, false, &tws, &twa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, DEG(45.0), twa);
    /* correction on but heel unknown: untouched */
    nm_true_wind(10.0, DEG(45.0), 0.0, NAN, true, &tws, &twa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, DEG(45.0), twa);
    /* heel sign is irrelevant (cos is even) */
    nm_true_wind(10.0, DEG(45.0), 0.0, -heel, true, &tws, &twa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, DEG(49.106605), twa);
    /* port side AWA stays on port; 90 and 180 deg are fixed points */
    nm_true_wind(10.0, DEG(-45.0), 0.0, heel, true, &tws, &twa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -DEG(49.106605), twa);
    nm_true_wind(10.0, DEG(90.0), 0.0, heel, true, &tws, &twa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, DEG(90.0), twa);
    nm_true_wind(10.0, DEG(135.0), 0.0, heel, true, &tws, &twa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, DEG(130.893395), twa);   /* correction pushes the angle toward the beam */
}

static void test_true_wind_bad_input(void)
{
    double tws = 1.0, twa = 1.0;
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nm_true_wind(NAN, 0.0, 1.0, NAN, false, &tws, &twa));
    TEST_ASSERT_TRUE(isnan(tws) && isnan(twa));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nm_true_wind(5.0, NAN, 1.0, NAN, false, &tws, &twa));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nm_true_wind(5.0, 0.0, NAN, NAN, false, &tws, &twa));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nm_true_wind(-1.0, 0.0, 1.0, NAN, false, &tws, &twa));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nm_true_wind(5.0, 0.0, 1.0, NAN, false, NULL, &twa));
}

static void test_wind_direction(void)
{
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, DEG(10.0), nm_wind_direction(DEG(20.0), DEG(350.0)));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, DEG(350.0), nm_wind_direction(DEG(-20.0), DEG(10.0)));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, DEG(180.0), nm_wind_direction(DEG(180.0), 0.0));
    TEST_ASSERT_TRUE(isnan(nm_wind_direction(NAN, 0.0)));
}

static void test_ground_wind(void)
{
    double gws, gwd;
    /* heading north, wind dead ahead 10, moving 5 north: ground wind 5 from north */
    TEST_ASSERT_EQUAL(ND_OK, nm_ground_wind(10.0, 0.0, 0.0, 5.0, 0.0, &gws, &gwd));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 5.0, gws);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, nm_angle_diff(gwd, 0.0));
    /* current sets the boat east while heading north: ground wind from NW, 7.07 */
    TEST_ASSERT_EQUAL(ND_OK, nm_ground_wind(5.0, 0.0, 0.0, 5.0, DEG(90.0), &gws, &gwd));
    TEST_ASSERT_DOUBLE_WITHIN(1e-7, 7.0710678, gws);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, DEG(315.0), gwd);
    /* with COG == HDG and SOG == STW ground wind equals true wind (TWD) */
    double tws, twa;
    nm_true_wind(9.0, DEG(30.0), 3.0, NAN, false, &tws, &twa);
    double twd = nm_wind_direction(twa, DEG(120.0));
    nm_ground_wind(9.0, DEG(30.0), DEG(120.0), 3.0, DEG(120.0), &gws, &gwd);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, tws, gws);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, nm_angle_diff(twd, gwd));
    /* undefined direction, bad input */
    nm_ground_wind(5.0, 0.0, 0.0, 5.0, 0.0, &gws, &gwd);
    TEST_ASSERT_TRUE(isnan(gwd));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nm_ground_wind(5.0, 0.0, NAN, 5.0, 0.0, &gws, &gwd));
}

static void test_vmg(void)
{
    TEST_ASSERT_DOUBLE_WITHIN(1e-7, 3.5355339, nm_vmg(5.0, DEG(45.0)));
    TEST_ASSERT_DOUBLE_WITHIN(1e-7, 3.5355339, nm_vmg(5.0, DEG(-45.0)));
    TEST_ASSERT_DOUBLE_WITHIN(1e-7, -3.5355339, nm_vmg(5.0, DEG(135.0)));   /* downwind is negative */
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, nm_vmg(5.0, DEG(90.0)));
}

/* ---- CPA -------------------------------------------------------------- */

static void test_cpa_head_on(void)
{
    double cpa, tcpa;
    TEST_ASSERT_EQUAL(ND_OK, nm_cpa((nd_vec2_t){ 0, 2000 }, (nd_vec2_t){ 0, 5 }, (nd_vec2_t){ 0, -5 }, &cpa, &tcpa));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 200.0, tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, cpa);
}

static void test_cpa_crossing(void)
{
    double cpa, tcpa;
    /* target 1000 E, 1500 N, heading west at 5; own north at 5 */
    nm_cpa((nd_vec2_t){ 1000, 1500 }, (nd_vec2_t){ 0, 5 }, (nd_vec2_t){ -5, 0 }, &cpa, &tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 250.0, tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 353.553391, cpa);
    /* exact collision course */
    nm_cpa((nd_vec2_t){ 1000, 1000 }, (nd_vec2_t){ 0, 5 }, (nd_vec2_t){ -5, 0 }, &cpa, &tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 200.0, tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 0.0, cpa);
}

static void test_cpa_overtaking(void)
{
    double cpa, tcpa;
    /* we overtake a slower boat 500 m ahead, 100 m to starboard */
    nm_cpa((nd_vec2_t){ 100, 500 }, (nd_vec2_t){ 0, 5 }, (nd_vec2_t){ 0, 3 }, &cpa, &tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 250.0, tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 100.0, cpa);
    /* a faster boat overtakes us from astern, 50 m abeam */
    nm_cpa((nd_vec2_t){ 50, -300 }, (nd_vec2_t){ 0, 5 }, (nd_vec2_t){ 0, 8 }, &cpa, &tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 100.0, tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 50.0, cpa);
}

static void test_cpa_parallel_same_speed(void)
{
    double cpa = 0, tcpa = 0;
    /* identical velocity: range constant, TCPA undefined = NAN, CPA = current range */
    TEST_ASSERT_EQUAL(ND_OK, nm_cpa((nd_vec2_t){ 300, 400 }, (nd_vec2_t){ 3, 4 }, (nd_vec2_t){ 3, 4 }, &cpa, &tcpa));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 500.0, cpa);
    TEST_ASSERT_TRUE(isnan(tcpa));
    /* both at rest */
    nm_cpa((nd_vec2_t){ 300, 400 }, (nd_vec2_t){ 0, 0 }, (nd_vec2_t){ 0, 0 }, &cpa, &tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 500.0, cpa);
    TEST_ASSERT_TRUE(isnan(tcpa));
    /* floating-point noise level difference is still "parallel" */
    nm_cpa((nd_vec2_t){ 300, 400 }, (nd_vec2_t){ 3, 4 }, (nd_vec2_t){ 3 + 1e-9, 4 }, &cpa, &tcpa);
    TEST_ASSERT_TRUE(isnan(tcpa));
}

static void test_cpa_diverging(void)
{
    double cpa, tcpa;
    nm_cpa((nd_vec2_t){ 0, 1000 }, (nd_vec2_t){ 0, 0 }, (nd_vec2_t){ 0, 5 }, &cpa, &tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, -200.0, tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1000.0, cpa);   /* current range, minimum over the future */
    /* passed abeam and opening */
    nm_cpa((nd_vec2_t){ 100, -100 }, (nd_vec2_t){ 0, 5 }, (nd_vec2_t){ 0, 0 }, &cpa, &tcpa);
    TEST_ASSERT_TRUE(tcpa < 0.0);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, hypot(100, 100), cpa);
    /* at the closest point right now */
    nm_cpa((nd_vec2_t){ 100, 0 }, (nd_vec2_t){ 0, 5 }, (nd_vec2_t){ 0, 0 }, &cpa, &tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, tcpa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 100.0, cpa);
}

static void test_cpa_bad_input(void)
{
    double cpa, tcpa;
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nm_cpa((nd_vec2_t){ NAN, 0 }, (nd_vec2_t){ 0, 0 }, (nd_vec2_t){ 0, 0 }, &cpa, &tcpa));
    TEST_ASSERT_TRUE(isnan(cpa) && isnan(tcpa));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nm_cpa((nd_vec2_t){ 1, 0 }, (nd_vec2_t){ 0, 0 }, (nd_vec2_t){ 0, 0 }, NULL, &tcpa));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_true_wind_beam_reach);
    RUN_TEST(test_true_wind_beating);
    RUN_TEST(test_true_wind_running);
    RUN_TEST(test_true_wind_stationary_and_calm);
    RUN_TEST(test_true_wind_heel);
    RUN_TEST(test_true_wind_bad_input);
    RUN_TEST(test_wind_direction);
    RUN_TEST(test_ground_wind);
    RUN_TEST(test_vmg);
    RUN_TEST(test_cpa_head_on);
    RUN_TEST(test_cpa_crossing);
    RUN_TEST(test_cpa_overtaking);
    RUN_TEST(test_cpa_parallel_same_speed);
    RUN_TEST(test_cpa_diverging);
    RUN_TEST(test_cpa_bad_input);
    return UNITY_END();
}
