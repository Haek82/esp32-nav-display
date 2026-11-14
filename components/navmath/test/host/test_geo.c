#include <math.h>
#include "unity.h"
#include "nm_angle.h"
#include "nm_geo.h"

void setUp(void) {}
void tearDown(void) {}

#define TWO_PI (2.0 * ND_PI)

static void test_wrap_2pi(void)
{
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.0, nm_wrap_2pi(0.0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.0, nm_wrap_2pi(TWO_PI));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, TWO_PI - 0.1, nm_wrap_2pi(-0.1));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.1, nm_wrap_2pi(TWO_PI + 0.1));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.5, nm_wrap_2pi(0.5 + 10.0 * TWO_PI));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.5, nm_wrap_2pi(0.5 - 10.0 * TWO_PI));
    /* result is strictly below 2pi even for a tiny negative input */
    TEST_ASSERT_TRUE(nm_wrap_2pi(-1e-20) < TWO_PI);
    TEST_ASSERT_TRUE(nm_wrap_2pi(-1e-20) >= 0.0);
    TEST_ASSERT_TRUE(isnan(nm_wrap_2pi(NAN)));
    TEST_ASSERT_TRUE(isnan(nm_wrap_2pi(INFINITY)));
}

static void test_wrap_pi(void)
{
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_PI, nm_wrap_pi(ND_PI));      /* +pi is included */
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_PI, nm_wrap_pi(-ND_PI));     /* -pi maps to +pi */
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.0, nm_wrap_pi(TWO_PI));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, -0.1, nm_wrap_pi(TWO_PI - 0.1));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.1, nm_wrap_pi(-TWO_PI + 0.1));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, -ND_PI + 0.01, nm_wrap_pi(ND_PI + 0.01));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_PI - 0.01, nm_wrap_pi(-ND_PI - 0.01));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, ND_PI, fabs(nm_wrap_pi(3.0 * ND_PI)));
    TEST_ASSERT_TRUE(isnan(nm_wrap_pi(NAN)));
}

static void test_angle_diff_across_north(void)
{
    /* 10 deg vs 350 deg: only 20 deg apart */
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_DEG2RAD(20.0), nm_angle_diff(ND_DEG2RAD(10.0), ND_DEG2RAD(350.0)));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_DEG2RAD(-20.0), nm_angle_diff(ND_DEG2RAD(350.0), ND_DEG2RAD(10.0)));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_DEG2RAD(90.0), nm_angle_diff(ND_DEG2RAD(90.0), 0.0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.0, nm_angle_diff(TWO_PI, 0.0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_PI, nm_angle_diff(0.0, ND_PI));  /* +pi, not -pi */
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_PI, nm_angle_diff(ND_PI, 0.0));
}

static void test_circular_mean(void)
{
    double a[] = { ND_DEG2RAD(350.0), ND_DEG2RAD(10.0) };
    double m = nm_circ_mean_array(a, 2);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, nm_angle_diff(m, 0.0));
    TEST_ASSERT_TRUE(m >= 0.0 && m < TWO_PI);

    double b[] = { ND_DEG2RAD(350.0), ND_DEG2RAD(20.0), ND_DEG2RAD(5.0), NAN };
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 0.0, nm_angle_diff(nm_circ_mean_array(b, 4), ND_DEG2RAD(5.0)));   /* ~5.0 deg */

    /* naive arithmetic mean of 350 and 10 would be 180: make sure we are not that */
    TEST_ASSERT_TRUE(fabs(nm_angle_diff(m, ND_PI)) > 3.0);

    double opp[] = { 0.0, ND_PI };
    TEST_ASSERT_TRUE(isnan(nm_circ_mean_array(opp, 2)));
    TEST_ASSERT_TRUE(isnan(nm_circ_mean_array(opp, 0)));

    nm_circ_t c;
    nm_circ_init(&c);
    TEST_ASSERT_TRUE(isnan(nm_circ_mean(&c)));
    nm_circ_add(&c, ND_DEG2RAD(90.0), 1.0);
    nm_circ_add(&c, ND_DEG2RAD(90.0), 3.0);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_DEG2RAD(90.0), nm_circ_mean(&c));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 1.0, nm_circ_r(&c));
    nm_circ_add(&c, ND_DEG2RAD(270.0), 4.0);   /* cancels: resultant ~0 */
    TEST_ASSERT_TRUE(isnan(nm_circ_mean(&c)));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.0, nm_circ_r(&c));
}

static void test_distance_bearing_known(void)
{
    /* 1 degree of longitude on the equator: R * pi/180 */
    nd_pos_t o = { 0.0, 0.0 }, e = { 0.0, 1.0 }, n = { 1.0, 0.0 }, w = { 0.0, -1.0 };
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 111195.08, nm_distance_m(o, e));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, ND_PI / 2.0, nm_bearing_rad(o, e));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, nm_bearing_rad(o, n));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1.5 * ND_PI, nm_bearing_rad(o, w));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, ND_PI, nm_bearing_rad(n, o));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, nm_distance_m(o, o));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, nm_bearing_rad(o, o));
    TEST_ASSERT_TRUE(isnan(nm_distance_m(o, (nd_pos_t){ NAN, 0.0 })));
    /* across the antimeridian: 179.5E to 179.5W is 1 degree */
    nd_pos_t a = { 0.0, 179.5 }, b = { 0.0, -179.5 };
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 111195.08, nm_distance_m(a, b));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, ND_PI / 2.0, nm_bearing_rad(a, b));
}

static void test_helsinki_tallinn(void)
{
    /* Reference: WGS-84 ellipsoidal geodesic (Vincenty inverse, computed
     * independently) = 82307.8 m = 44.44 NM, initial bearing 187.32 deg.
     * (Round "about 44 NM" is the usual quoted figure; the exact geodesic is
     * 44.44 NM.) The sphere used here is within 0.3 % of the ellipsoid. */
    nd_pos_t hel = { 60.1699, 24.9384 }, tal = { 59.4370, 24.7536 };
    double d = nm_distance_m(hel, tal);
    TEST_ASSERT_DOUBLE_WITHIN(0.15, 44.44, d / 1852.0);       /* +-0.15 NM (0.34 %) */
    TEST_ASSERT_DOUBLE_WITHIN(0.5, 44.2, d / 1852.0);         /* and the quoted ~44.2 */
    TEST_ASSERT_DOUBLE_WITHIN(0.3, 187.32, ND_RAD2DEG(nm_bearing_rad(hel, tal)));
    /* reverse bearing roughly north-north-east */
    TEST_ASSERT_DOUBLE_WITHIN(0.5, 7.2, ND_RAD2DEG(nm_bearing_rad(tal, hel)));
}

static void test_ltp_round_trip(void)
{
    nd_pos_t org = { 60.1699, 24.9384 };
    nm_ltp_t ltp;
    nm_ltp_init(&ltp, org);

    nd_vec2_t o = nm_ltp_to_xy(&ltp, org);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, o.e);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, o.n);

    /* xy -> pos -> xy at 20 km, all four quadrants, must agree to < 1 mm */
    const double pts[][2] = { { 20000, 0 }, { 0, 20000 }, { -14142.1, 14142.1 }, { 20000, -20000 }, { -20000, -20000 } };
    for (size_t i = 0; i < sizeof(pts) / sizeof(pts[0]); i++) {
        nd_vec2_t in = { pts[i][0], pts[i][1] };
        nd_pos_t p = nm_ltp_from_xy(&ltp, in);
        nd_vec2_t out = nm_ltp_to_xy(&ltp, p);
        TEST_ASSERT_DOUBLE_WITHIN(1e-3, in.e, out.e);
        TEST_ASSERT_DOUBLE_WITHIN(1e-3, in.n, out.n);
    }
    /* pos -> xy -> pos */
    nd_pos_t q = { 60.3, 25.2 };
    nd_pos_t q2 = nm_ltp_from_xy(&ltp, nm_ltp_to_xy(&ltp, q));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, q.lat_deg, q2.lat_deg);   /* 1e-9 deg = 0.1 mm */
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, q.lon_deg, q2.lon_deg);

    /* 20 km east is within 0.5 % of the great-circle distance */
    nd_pos_t pe = nm_ltp_from_xy(&ltp, (nd_vec2_t){ 20000.0, 0.0 });
    TEST_ASSERT_DOUBLE_WITHIN(100.0, 20000.0, nm_distance_m(org, pe));
}

static void test_ltp_antimeridian(void)
{
    nd_pos_t org = { 10.0, 179.99 };
    nm_ltp_t ltp;
    nm_ltp_init(&ltp, org);
    nd_pos_t p = nm_ltp_from_xy(&ltp, (nd_vec2_t){ 5000.0, 0.0 });
    TEST_ASSERT_TRUE(p.lon_deg < -179.0 && p.lon_deg >= -180.0);
    nd_vec2_t v = nm_ltp_to_xy(&ltp, p);
    TEST_ASSERT_DOUBLE_WITHIN(1e-3, 5000.0, v.e);
}

static void test_dead_reckon(void)
{
    nd_pos_t s = { 60.0, 25.0 };
    /* 10 kn north for 1 h = 10 NM = 1/6 degree of latitude (approx; WGS-84 at 60N: 111.4 km/deg) */
    nd_pos_t n = nm_dead_reckon(s, nm_vec_from_polar(10.0 * ND_KN_TO_MS, 0.0), 3600.0);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 25.0, n.lon_deg);
    TEST_ASSERT_DOUBLE_WITHIN(0.002, 60.0 + 10.0 / 60.0, n.lat_deg);
    TEST_ASSERT_DOUBLE_WITHIN(0.05, 10.0, nm_distance_m(s, n) / 1852.0);   /* sphere vs ellipsoid: 9.98 */

    /* 5 m/s east for 1 h: 18 km, latitude unchanged */
    nd_pos_t e = nm_dead_reckon(s, (nd_vec2_t){ 5.0, 0.0 }, 3600.0);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 60.0, e.lat_deg);
    TEST_ASSERT_DOUBLE_WITHIN(100.0, 18000.0, nm_distance_m(s, e));
    nm_ltp_t ltp;
    nm_ltp_init(&ltp, s);
    TEST_ASSERT_DOUBLE_WITHIN(1e-3, 18000.0, nm_ltp_to_xy(&ltp, e).e);

    /* dt = 0 and negative dt */
    nd_pos_t z = nm_dead_reckon(s, (nd_vec2_t){ 5.0, 5.0 }, 0.0);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 60.0, z.lat_deg);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 25.0, z.lon_deg);
    nd_pos_t back = nm_dead_reckon(e, (nd_vec2_t){ 5.0, 0.0 }, -3600.0);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 25.0, back.lon_deg);

    /* crossing the antimeridian */
    nd_pos_t a = { 0.0, 179.9995 };
    nd_pos_t b = nm_dead_reckon(a, (nd_vec2_t){ 10.0, 0.0 }, 100.0);
    TEST_ASSERT_TRUE(b.lon_deg < 0.0 && b.lon_deg > -180.0);
}

static void test_polar(void)
{
    nd_vec2_t v = nm_vec_from_polar(10.0, ND_PI / 2.0);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 10.0, v.e);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.0, v.n);
    v = nm_vec_from_polar(2.0, ND_DEG2RAD(225.0));
    TEST_ASSERT_TRUE(v.e < 0.0 && v.n < 0.0);
    double s, b;
    nm_vec_to_polar(v, &s, &b);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 2.0, s);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_DEG2RAD(225.0), b);
    nm_vec_to_polar((nd_vec2_t){ -1.0, 0.0 }, &s, &b);
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 1.5 * ND_PI, b);   /* west = 270 deg, in [0, 2pi) */
    nm_vec_to_polar((nd_vec2_t){ 0.0, 0.0 }, &s, &b);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, s);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, b);
    nm_vec_to_polar((nd_vec2_t){ 3.0, 4.0 }, NULL, NULL);   /* NULL outputs allowed */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_wrap_2pi);
    RUN_TEST(test_wrap_pi);
    RUN_TEST(test_angle_diff_across_north);
    RUN_TEST(test_circular_mean);
    RUN_TEST(test_distance_bearing_known);
    RUN_TEST(test_helsinki_tallinn);
    RUN_TEST(test_ltp_round_trip);
    RUN_TEST(test_ltp_antimeridian);
    RUN_TEST(test_dead_reckon);
    RUN_TEST(test_polar);
    return UNITY_END();
}
