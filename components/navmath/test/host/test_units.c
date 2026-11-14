#include <math.h>
#include <string.h>
#include "unity.h"
#include "nm_units.h"

void setUp(void) {}
void tearDown(void) {}

#define D NM_DEG_STR

static void test_conversions(void)
{
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 1852.0 / 3600.0, nm_kn_to_ms(1.0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 10.0, nm_ms_to_kn(nm_kn_to_ms(10.0)));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 1852.0, nm_nm_to_m(1.0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 2.0, nm_m_to_nm(3704.0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 180.0, nm_rad_to_deg(ND_PI));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, ND_PI / 2.0, nm_deg_to_rad(90.0));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 0.0, nm_k_to_c(273.15));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 293.15, nm_c_to_k(20.0));
}

static void test_beaufort(void)
{
    TEST_ASSERT_EQUAL(0, nm_beaufort(0.0));
    TEST_ASSERT_EQUAL(0, nm_beaufort(0.2));
    TEST_ASSERT_EQUAL(1, nm_beaufort(0.3));
    TEST_ASSERT_EQUAL(2, nm_beaufort(1.6));
    TEST_ASSERT_EQUAL(3, nm_beaufort(5.4));
    TEST_ASSERT_EQUAL(4, nm_beaufort(5.5));
    TEST_ASSERT_EQUAL(5, nm_beaufort(10.7));
    TEST_ASSERT_EQUAL(6, nm_beaufort(10.8));
    TEST_ASSERT_EQUAL(8, nm_beaufort(17.2));
    TEST_ASSERT_EQUAL(11, nm_beaufort(32.6));
    TEST_ASSERT_EQUAL(12, nm_beaufort(32.7));
    TEST_ASSERT_EQUAL(12, nm_beaufort(60.0));
    TEST_ASSERT_EQUAL(0, nm_beaufort(-3.0));
    TEST_ASSERT_EQUAL(0, nm_beaufort(NAN));
    /* 15 kn = 7.7 m/s -> force 4 */
    TEST_ASSERT_EQUAL(4, nm_beaufort(nm_kn_to_ms(15.0)));
    TEST_ASSERT_EQUAL_STRING("Calm", nm_beaufort_name(0));
    TEST_ASSERT_EQUAL_STRING("Gale", nm_beaufort_name(8));
    TEST_ASSERT_EQUAL_STRING("Hurricane", nm_beaufort_name(12));
    TEST_ASSERT_EQUAL_STRING("", nm_beaufort_name(13));
    TEST_ASSERT_EQUAL_STRING("", nm_beaufort_name(-1));
}

static void check(int rc, const char *expect, const char *got)
{
    TEST_ASSERT_EQUAL_STRING(expect, got);
    TEST_ASSERT_EQUAL((int)strlen(expect), rc);
}

static void test_format_ddm(void)
{
    char b[NM_LL_BUF];
    check(nm_format_lat(b, sizeof b, 60.1699, NM_LL_DDM), "60" D " 10.194' N", b);
    check(nm_format_lon(b, sizeof b, 24.9384, NM_LL_DDM), "024" D " 56.304' E", b);
    check(nm_format_lat(b, sizeof b, -33.5, NM_LL_DDM), "33" D " 30.000' S", b);
    check(nm_format_lon(b, sizeof b, -122.25, NM_LL_DDM), "122" D " 15.000' W", b);
    check(nm_format_lat(b, sizeof b, 5.0, NM_LL_DDM), "05" D " 00.000' N", b);
    check(nm_format_lat(b, sizeof b, 90.0, NM_LL_DDM), "90" D " 00.000' N", b);
    check(nm_format_lon(b, sizeof b, 180.0, NM_LL_DDM), "180" D " 00.000' E", b);
    check(nm_format_lon(b, sizeof b, -180.0, NM_LL_DDM), "180" D " 00.000' W", b);
    check(nm_format_lat(b, sizeof b, 0.0, NM_LL_DDM), "00" D " 00.000' N", b);
    /* tiny negative rounds to zero: hemisphere letter must not be S */
    check(nm_format_lat(b, sizeof b, -1e-9, NM_LL_DDM), "00" D " 00.000' N", b);
}

static void test_format_rounding_carry(void)
{
    char b[NM_LL_BUF];
    /* 59.999999 deg: minutes would be 59.99994 -> must carry to the next degree, never "59 60.000'" */
    check(nm_format_lat(b, sizeof b, 59.999999, NM_LL_DDM), "60" D " 00.000' N", b);
    check(nm_format_lon(b, sizeof b, 24.999999, NM_LL_DDM), "025" D " 00.000' E", b);
    check(nm_format_lat(b, sizeof b, -59.999999, NM_LL_DDM), "60" D " 00.000' S", b);
    check(nm_format_lat(b, sizeof b, 10.9999999, NM_LL_DDM), "11" D " 00.000' N", b);
    /* just below the carry threshold stays */
    check(nm_format_lat(b, sizeof b, 59.99999, NM_LL_DDM), "59" D " 59.999' N", b);
    TEST_ASSERT_NULL(strstr(b, "60."));
    /* seconds format carries too */
    check(nm_format_lat(b, sizeof b, 59.99999999, NM_LL_DMS), "60" D " 00' 00.0\" N", b);
    check(nm_format_lat(b, sizeof b, 59.9999, NM_LL_DMS), "59" D " 59' 59.6\" N", b);
    check(nm_format_lat(b, sizeof b, 59.99999, NM_LL_DMS), "60" D " 00' 00.0\" N", b);
}

static void test_format_dd_dms(void)
{
    char b[NM_LL_BUF];
    check(nm_format_lat(b, sizeof b, 60.1699, NM_LL_DD), "60.16990" D " N", b);
    check(nm_format_lon(b, sizeof b, 24.9384, NM_LL_DD), "024.93840" D " E", b);
    check(nm_format_lon(b, sizeof b, -1.5, NM_LL_DD), "001.50000" D " W", b);
    check(nm_format_lat(b, sizeof b, 60.1699, NM_LL_DMS), "60" D " 10' 11.6\" N", b);
    check(nm_format_lon(b, sizeof b, 24.9384, NM_LL_DMS), "024" D " 56' 18.2\" E", b);
    check(nm_format_lat(b, sizeof b, -0.5, NM_LL_DMS), "00" D " 30' 00.0\" S", b);
}

static void test_format_errors(void)
{
    char b[NM_LL_BUF];
    TEST_ASSERT_EQUAL(-1, nm_format_lat(b, sizeof b, NAN, NM_LL_DDM));
    TEST_ASSERT_EQUAL_STRING("---", b);
    TEST_ASSERT_EQUAL(-1, nm_format_lat(b, sizeof b, 90.5, NM_LL_DDM));
    TEST_ASSERT_EQUAL(-1, nm_format_lon(b, sizeof b, 181.0, NM_LL_DDM));
    TEST_ASSERT_EQUAL(-1, nm_format_lat(b, sizeof b, INFINITY, NM_LL_DD));
    TEST_ASSERT_EQUAL(-1, nm_format_lat(NULL, 10, 1.0, NM_LL_DDM));
    char small[6];
    TEST_ASSERT_EQUAL(-1, nm_format_lat(small, sizeof small, 60.1699, NM_LL_DDM));
    TEST_ASSERT_EQUAL(-1, nm_format_lat(b, 0, 60.1699, NM_LL_DDM));
    /* the longest legal output fits NM_LL_BUF */
    TEST_ASSERT_TRUE(nm_format_lon(b, sizeof b, -179.99999, NM_LL_DMS) > 0);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_conversions);
    RUN_TEST(test_beaufort);
    RUN_TEST(test_format_ddm);
    RUN_TEST(test_format_rounding_carry);
    RUN_TEST(test_format_dd_dms);
    RUN_TEST(test_format_errors);
    return UNITY_END();
}
