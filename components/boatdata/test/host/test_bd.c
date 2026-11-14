#include "unity.h"
#include "bd.h"
#include "nd_port.h"
#include <math.h>

#define SRC_A ND_SRC_N2K(1)
#define SRC_B ND_SRC_N2K(2)

void setUp(void)    { bd_init(); }
void tearDown(void) {}

static uint32_t stale(nd_field_t f) { return nd_field_info(f)->stale_ms; }

void test_set_get(void)
{
    nd_value_t v;
    TEST_ASSERT_FALSE(bd_get(ND_F_STW, &v));
    bd_set(ND_F_STW, 3.5, SRC_A, 1000);
    TEST_ASSERT_TRUE(bd_get(ND_F_STW, &v));
    TEST_ASSERT_EQUAL_DOUBLE(3.5, v.v);
    TEST_ASSERT_EQUAL_UINT64(1000, v.t);
    TEST_ASSERT_EQUAL_UINT16(SRC_A, v.src);
    TEST_ASSERT_FALSE(bd_get(ND_F_AWS, &v));
}

void test_set_at_time_zero_counts_as_set(void)
{
    nd_value_t v;
    bd_set(ND_F_STW, 1.0, SRC_A, 0);
    TEST_ASSERT_TRUE(bd_get(ND_F_STW, &v));
    TEST_ASSERT_TRUE(v.t != 0);
}

void test_invalid_field_ignored(void)
{
    nd_value_t v;
    bd_set(ND_F_COUNT, 1.0, SRC_A, 10);
    TEST_ASSERT_FALSE(bd_get(ND_F_COUNT, &v));
    bd_invalidate(ND_F_COUNT);
    bd_set_preferred_source(ND_F_COUNT, SRC_A);
}

void test_staleness_boundary(void)
{
    nd_value_t v;
    nd_time_ms_t t0 = 10000;
    uint32_t s = stale(ND_F_STW);
    bd_set(ND_F_STW, 2.0, SRC_A, t0);
    TEST_ASSERT_TRUE(bd_get(ND_F_STW, &v));
    TEST_ASSERT_TRUE(bd_is_fresh(&v, ND_F_STW, t0));
    TEST_ASSERT_TRUE(bd_is_fresh(&v, ND_F_STW, t0 + s - 1));
    TEST_ASSERT_TRUE(bd_is_fresh(&v, ND_F_STW, t0 + s));        /* exactly stale_ms */
    TEST_ASSERT_FALSE(bd_is_fresh(&v, ND_F_STW, t0 + s + 1));
    TEST_ASSERT_TRUE(bd_is_fresh(&v, ND_F_STW, t0 - 5));        /* clock skew */
}

void test_is_fresh_unset(void)
{
    nd_value_t v = {0};
    TEST_ASSERT_FALSE(bd_is_fresh(&v, ND_F_STW, 5));
    TEST_ASSERT_FALSE(bd_is_fresh(NULL, ND_F_STW, 5));
}

void test_automatic_first_source_wins(void)
{
    nd_value_t v;
    bd_set(ND_F_GNSS_LAT, 60.0, SRC_A, 1000);
    bd_set(ND_F_GNSS_LAT, 61.0, SRC_B, 1100);       /* A is fresh: ignored */
    bd_get(ND_F_GNSS_LAT, &v);
    TEST_ASSERT_EQUAL_DOUBLE(60.0, v.v);
    TEST_ASSERT_EQUAL_UINT16(SRC_A, v.src);
    bd_set(ND_F_GNSS_LAT, 60.1, SRC_A, 1200);       /* same source updates */
    bd_get(ND_F_GNSS_LAT, &v);
    TEST_ASSERT_EQUAL_DOUBLE(60.1, v.v);
}

void test_automatic_takeover_when_stale(void)
{
    nd_value_t v;
    uint32_t s = stale(ND_F_GNSS_LAT);
    bd_set(ND_F_GNSS_LAT, 60.0, SRC_A, 1000);
    bd_set(ND_F_GNSS_LAT, 61.0, SRC_B, 1000 + s);   /* exactly stale_ms: still fresh */
    bd_get(ND_F_GNSS_LAT, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_A, v.src);
    bd_set(ND_F_GNSS_LAT, 61.0, SRC_B, 1000 + s + 1);
    bd_get(ND_F_GNSS_LAT, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_B, v.src);
    TEST_ASSERT_EQUAL_DOUBLE(61.0, v.v);
    /* A is now the loser until B goes stale */
    bd_set(ND_F_GNSS_LAT, 62.0, SRC_A, 1000 + s + 2);
    bd_get(ND_F_GNSS_LAT, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_B, v.src);
}

void test_preferred_with_fallback_and_return(void)
{
    nd_value_t v;
    uint32_t s = stale(ND_F_DEPTH_TRANSDUCER);
    nd_field_t f = ND_F_DEPTH_TRANSDUCER;
    bd_set_preferred_source(f, SRC_B);

    /* B never heard: A is accepted as fallback */
    bd_set(f, 5.0, SRC_A, 1000);
    bd_get(f, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_A, v.src);

    /* B appears: accepted at once, even though A is fresh */
    bd_set(f, 6.0, SRC_B, 1500);
    bd_get(f, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_B, v.src);

    /* A ignored while B is fresh (including exactly at stale_ms) */
    bd_set(f, 7.0, SRC_A, 1500 + s);
    bd_get(f, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_B, v.src);
    TEST_ASSERT_EQUAL_DOUBLE(6.0, v.v);

    /* B stale: A takes over */
    bd_set(f, 7.5, SRC_A, 1500 + s + 1);
    bd_get(f, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_A, v.src);
    TEST_ASSERT_EQUAL_DOUBLE(7.5, v.v);

    /* B returns: wins immediately */
    bd_set(f, 8.0, SRC_B, 1500 + s + 100);
    bd_get(f, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_B, v.src);
}

void test_preferred_fallback_among_others_is_automatic(void)
{
    nd_value_t v;
    nd_field_t f = ND_F_STW;
    bd_set_preferred_source(f, ND_SRC_N2K(9));
    bd_set(f, 1.0, SRC_A, 1000);
    bd_set(f, 2.0, SRC_B, 1100);                    /* A fresh fallback: B ignored */
    bd_get(f, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_A, v.src);
}

void test_clearing_preference_returns_to_automatic(void)
{
    nd_value_t v;
    nd_field_t f = ND_F_STW;
    bd_set_preferred_source(f, SRC_B);
    bd_set(f, 1.0, SRC_B, 1000);
    bd_set(f, 2.0, SRC_A, 1100);                    /* ignored */
    bd_set_preferred_source(f, ND_SRC_NONE);
    bd_set(f, 3.0, SRC_A, 1200);                    /* B holds it, fresh: ignored */
    bd_get(f, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_B, v.src);
}

void test_invalidate(void)
{
    nd_value_t v;
    bd_set(ND_F_STW, 2.0, SRC_A, 1000);
    bd_invalidate(ND_F_STW);
    TEST_ASSERT_FALSE(bd_get(ND_F_STW, &v));
    bd_set(ND_F_STW, 4.0, SRC_B, 1001);             /* any source now */
    bd_get(ND_F_STW, &v);
    TEST_ASSERT_EQUAL_UINT16(SRC_B, v.src);
    TEST_ASSERT_EQUAL_DOUBLE(4.0, v.v);
}

void test_snapshot_consistent(void)
{
    bd_snapshot_t s;
    bd_set(ND_F_GNSS_LAT, 60.5, SRC_A, 2000);
    bd_set(ND_F_GNSS_LON, 21.5, SRC_A, 2000);
    bd_set(ND_F_STW, 3.0, ND_SRC_COMPUTED, 2100);
    bd_snapshot(&s);
    /* later writes do not change the copy */
    bd_set(ND_F_GNSS_LAT, 99.0, SRC_A, 2200);
    bd_invalidate(ND_F_STW);
    TEST_ASSERT_EQUAL_DOUBLE(60.5, s.f[ND_F_GNSS_LAT].v);
    TEST_ASSERT_EQUAL_DOUBLE(21.5, s.f[ND_F_GNSS_LON].v);
    TEST_ASSERT_EQUAL_UINT64(2100, s.f[ND_F_STW].t);
    TEST_ASSERT_EQUAL_UINT16(ND_SRC_COMPUTED, s.f[ND_F_STW].src);
    TEST_ASSERT_EQUAL_UINT64(0, s.f[ND_F_AWS].t);   /* never set */
    bd_snapshot(NULL);                               /* must not crash */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_set_get);
    RUN_TEST(test_set_at_time_zero_counts_as_set);
    RUN_TEST(test_invalid_field_ignored);
    RUN_TEST(test_staleness_boundary);
    RUN_TEST(test_is_fresh_unset);
    RUN_TEST(test_automatic_first_source_wins);
    RUN_TEST(test_automatic_takeover_when_stale);
    RUN_TEST(test_preferred_with_fallback_and_return);
    RUN_TEST(test_preferred_fallback_among_others_is_automatic);
    RUN_TEST(test_clearing_preference_returns_to_automatic);
    RUN_TEST(test_invalidate);
    RUN_TEST(test_snapshot_consistent);
    return UNITY_END();
}
