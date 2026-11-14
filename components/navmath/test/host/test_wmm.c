#include <stdio.h>
#include <math.h>
#include "unity.h"
#include "nm_wmm.h"

void setUp(void) {}
void tearDown(void) {}

/* WMM2025 test values, WMM2025_TEST_VALUES.txt from
 * https://www.ncei.noaa.gov/sites/default/files/2025-01/WMM2025COF.zip
 * columns: decimal year, height above WGS84 ellipsoid (km), lat, lon, declination (deg) */
typedef struct { double year, alt_km, lat, lon, decl_deg; } tv_t;
static const tv_t TV[] = {
    {2025.0, 0.0, 80.0, 0.0, 1.28},
    {2025.0, 0.0, 0.0, 120.0, -0.16},
    {2025.0, 0.0, -80.0, 240.0, 68.78},
    {2025.0, 100.0, 80.0, 0.0, 0.85},
    {2025.0, 100.0, 0.0, 120.0, -0.15},
    {2025.0, 100.0, -80.0, 240.0, 68.21},
    {2027.5, 0.0, 80.0, 0.0, 2.59},
    {2027.5, 0.0, 0.0, 120.0, -0.24},
    {2027.5, 0.0, -80.0, 240.0, 68.49},
    {2027.5, 100.0, 80.0, 0.0, 2.16},
    {2027.5, 100.0, 0.0, 120.0, -0.23},
    {2027.5, 100.0, -80.0, 240.0, 67.93},
};
#define NTV (sizeof(TV) / sizeof(TV[0]))

static void test_wmm_test_values(void)
{
    double max_err = 0.0;
    for (size_t i = 0; i < NTV; i++) {
        double d;
        TEST_ASSERT_EQUAL(ND_OK, nm_wmm_declination(TV[i].lat, TV[i].lon, TV[i].alt_km * 1000.0,
                                                    TV[i].year, &d));
        double err = fabs(ND_RAD2DEG(d) - TV[i].decl_deg);
        if (err > max_err) max_err = err;
        TEST_ASSERT_DOUBLE_WITHIN(0.05, TV[i].decl_deg, ND_RAD2DEG(d));
    }
    printf("WMM max error vs test values: %.4f deg over %u rows\n", max_err, (unsigned)NTV);
}

static void test_wmm_helsinki(void)
{
    double d;
    TEST_ASSERT_EQUAL(ND_OK, nm_wmm_declination(60.17, 24.94, 0.0, 2026.9, &d));
    TEST_ASSERT_TRUE(ND_RAD2DEG(d) > 9.0 && ND_RAD2DEG(d) < 12.0);
}

static void test_wmm_range_and_args(void)
{
    double d = 0.0;
    TEST_ASSERT_EQUAL(ND_ERR_RANGE, nm_wmm_declination(60, 25, 0, 2024.99, &d));
    TEST_ASSERT_TRUE(isnan(d));
    TEST_ASSERT_EQUAL(ND_ERR_RANGE, nm_wmm_declination(60, 25, 0, 2030.0, &d));
    TEST_ASSERT_EQUAL(ND_ERR_RANGE, nm_wmm_declination(60, 25, 0, 2031.5, &d));
    TEST_ASSERT_EQUAL(ND_OK, nm_wmm_declination(60, 25, 0, 2025.0, &d));
    TEST_ASSERT_EQUAL(ND_OK, nm_wmm_declination(60, 25, 0, 2029.999, &d));
    TEST_ASSERT_EQUAL(ND_ERR_RANGE, nm_wmm_declination(90.5, 25, 0, 2026, &d));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nm_wmm_declination(60, 25, 0, 2026, NULL));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, nm_wmm_declination(NAN, 25, 0, 2026, &d));
    /* poles and longitude wrap must not blow up */
    TEST_ASSERT_EQUAL(ND_OK, nm_wmm_declination(90.0, 0, 0, 2026, &d));
    TEST_ASSERT_TRUE(isfinite(d));
    TEST_ASSERT_EQUAL(ND_OK, nm_wmm_declination(-90.0, 0, 0, 2026, &d));
    TEST_ASSERT_TRUE(isfinite(d));
    double a, b;
    nm_wmm_declination(60, 25, 0, 2026, &a);
    nm_wmm_declination(60, 25 - 360, 0, 2026, &b);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, a, b);
}

static void test_wmm_decimal_year(void)
{
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2026.0, nm_wmm_decimal_year(1767225600000LL));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2026.5, nm_wmm_decimal_year(1782993600000LL));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2000.0, nm_wmm_decimal_year(946684800000LL));
    TEST_ASSERT_TRUE(isnan(nm_wmm_decimal_year(0)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_wmm_test_values);
    RUN_TEST(test_wmm_helsinki);
    RUN_TEST(test_wmm_range_and_args);
    RUN_TEST(test_wmm_decimal_year);
    return UNITY_END();
}
