/* 5-minute history: averages, gaps, wrap, clock, slot owners, decimation, min/max, 3-h trend. */
#include "unity.h"
#include "ruu_hist.h"
#include <math.h>
#include <string.h>

static const uint8_t A[6] = { 0xA, 2, 3, 4, 5, 6 };
static const uint8_t B[6] = { 0xB, 2, 3, 4, 5, 6 };

#define M5     ((int64_t)RUU_HIST_BUCKET_MS)
#define EPOCH  (6000000LL * RUU_HIST_BUCKET_MS)   /* an UTC on a bucket boundary */
#define K(c)   ((c) + 273.15)

static ruu_hist_point_t pts[RUU_HIST_BUCKETS];

void setUp(void)
{
    ruu_hist_init();
    ruu_hist_set_slot(0, A);
    ruu_hist_set_time(EPOCH, 1);
}
void tearDown(void) {}

/* Uptime inside bucket i (i = 0 is the first one). */
static nd_time_ms_t at(int i) { return (nd_time_ms_t)(i * M5 + 1000); }
static void add(int slot, int i, double c, double rh, double pa) { ruu_hist_add(slot, K(c), rh, pa, at(i)); }
static size_t get(ruu_q_t q, int64_t span, size_t max) { return ruu_hist_series(0, q, span, pts, max); }
static double newest(ruu_q_t q) { size_t n = get(q, RUU_SPAN_24H_MS, 288); return pts[n - 1].v; }

void test_bucket_average_and_open_bucket(void)
{
    add(0, 0, 10.0, 0.40, 100000);
    add(0, 0, 11.0, 0.50, 100100);
    ruu_hist_add(0, NAN, NAN, NAN, at(0) + 10);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(10.5), newest(RUU_Q_TEMP));
    TEST_ASSERT_DOUBLE_WITHIN(1e-4, 0.45, newest(RUU_Q_RH));
    TEST_ASSERT_DOUBLE_WITHIN(2.0, 100050, newest(RUU_Q_PRESSURE));
    add(0, 1, 20.0, 1.4, NAN);                             /* closes bucket 0; rh limited */
    TEST_ASSERT_EQUAL_UINT(288, get(RUU_Q_TEMP, RUU_SPAN_24H_MS, 288));
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(10.5), pts[286].v);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(20.0), pts[287].v);
    TEST_ASSERT_EQUAL_INT64(EPOCH + M5, pts[287].t_ms);
    TEST_ASSERT_EQUAL_INT64(EPOCH, pts[286].t_ms);
    TEST_ASSERT_DOUBLE_WITHIN(1e-4, 1.0, newest(RUU_Q_RH));
    TEST_ASSERT_TRUE(isnan(newest(RUU_Q_PRESSURE)));
}

void test_gaps_are_no_data(void)
{
    add(0, 0, 1.0, 0.1, 100000);
    add(0, 4, 2.0, 0.2, 100000);
    size_t n = get(RUU_Q_TEMP, RUU_SPAN_24H_MS, 288);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(1.0), pts[n - 5].v);
    for (int i = 4; i >= 2; i--) TEST_ASSERT_TRUE(isnan(pts[n - i].v));
    ruu_hist_tick(at(6));                                  /* silence shows as a gap */
    n = get(RUU_Q_TEMP, RUU_SPAN_24H_MS, 288);
    TEST_ASSERT_TRUE(isnan(pts[n - 1].v));
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(2.0), pts[n - 3].v);
}

void test_wraps_after_seven_days(void)
{
    for (int i = 0; i < RUU_HIST_BUCKETS + 10; i++) add(0, i, i * 0.01, 0.5, 100000);
    size_t n = get(RUU_Q_TEMP, RUU_SPAN_7D_MS, RUU_HIST_BUCKETS);
    TEST_ASSERT_EQUAL_UINT(RUU_HIST_BUCKETS, n);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(0.10), pts[0].v);    /* buckets 0..9 are gone */
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K((RUU_HIST_BUCKETS + 9) * 0.01), pts[n - 1].v);
    ruu_hist_tick(at(3 * RUU_HIST_BUCKETS));               /* longer than the whole window */
    double lo, hi;
    TEST_ASSERT_FALSE(ruu_hist_range(0, RUU_Q_TEMP, RUU_SPAN_7D_MS, &lo, &hi));
}

void test_nothing_without_a_clock(void)
{
    ruu_hist_init();
    ruu_hist_set_slot(0, A);
    add(0, 0, 5.0, 0.5, 100000);
    ruu_hist_tick(at(3));
    TEST_ASSERT_FALSE(ruu_hist_has_time());
    TEST_ASSERT_EQUAL_INT64(0, ruu_hist_newest_ms());
    TEST_ASSERT_EQUAL_UINT(0, get(RUU_Q_TEMP, RUU_SPAN_24H_MS, 288));
    TEST_ASSERT_FALSE(ruu_hist_put(A, EPOCH, K(1), 0.5, 100000));
    TEST_ASSERT_TRUE(isnan(ruu_hist_trend3h(0)));
    ruu_hist_set_time(EPOCH, at(3));
    add(0, 3, 6.0, 0.5, 100000);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(6.0), newest(RUU_Q_TEMP));
    TEST_ASSERT_TRUE(isnan(pts[284].v));                   /* what came before is not invented */
}

void test_clock_steps(void)
{
    add(0, 10, 5.0, 0.5, 100000);
    ruu_hist_set_time(EPOCH - 3 * M5, at(10));             /* back: samples dropped until caught up */
    add(0, 10, 50.0, 0.5, 100000);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(5.0), newest(RUU_Q_TEMP));
    add(0, 14, 7.0, 0.5, 100000);                          /* ring bucket 11 */
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(7.0), newest(RUU_Q_TEMP));
    ruu_hist_set_time(EPOCH + 100 * M5, at(14));           /* forward: a gap */
    size_t n = get(RUU_Q_TEMP, RUU_SPAN_24H_MS, 288);
    TEST_ASSERT_EQUAL_INT64(EPOCH + 114 * M5, pts[n - 1].t_ms);
    TEST_ASSERT_TRUE(isnan(pts[n - 1].v));
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(7.0), pts[n - 1 - 103].v);
}

void test_history_belongs_to_the_mac(void)
{
    add(0, 0, 5.0, 0.5, 100000);
    add(0, 1, 6.0, 0.5, 100000);
    ruu_hist_set_slot(0, A);                               /* same tag: kept */
    double lo, hi;
    TEST_ASSERT_TRUE(ruu_hist_range(0, RUU_Q_TEMP, RUU_SPAN_24H_MS, &lo, &hi));
    ruu_hist_set_slot(0, B);
    TEST_ASSERT_FALSE(ruu_hist_range(0, RUU_Q_TEMP, RUU_SPAN_24H_MS, &lo, &hi));
    TEST_ASSERT_FALSE(ruu_hist_put(A, EPOCH, K(1), 0.5, 100000));
    add(0, 2, 8.0, 0.5, 100000);
    ruu_hist_set_slot(0, NULL);
    TEST_ASSERT_FALSE(ruu_hist_range(0, RUU_Q_TEMP, RUU_SPAN_24H_MS, &lo, &hi));
    add(0, 3, 8.0, 0.5, 100000);                           /* no owner: ignored */
    add(5, 3, 8.0, 0.5, 100000);
    TEST_ASSERT_FALSE(ruu_hist_range(5, RUU_Q_TEMP, RUU_SPAN_24H_MS, &lo, &hi));
}

void test_put_fills_only_empty_cells_and_live_wins(void)
{
    ruu_hist_tick(at(20));
    TEST_ASSERT_TRUE(ruu_hist_put(A, EPOCH + 5 * M5 + 7, K(3), 0.3, 99000));
    TEST_ASSERT_FALSE(ruu_hist_put(A, EPOCH + 5 * M5 + 9, K(4), 0.4, 99900));
    TEST_ASSERT_FALSE(ruu_hist_put(A, EPOCH + 21 * M5, K(4), 0.4, 99900));          /* future */
    TEST_ASSERT_FALSE(ruu_hist_put(A, EPOCH + (20 - RUU_HIST_BUCKETS) * M5, K(4), 0.4, 99900));
    TEST_ASSERT_TRUE(ruu_hist_put(A, EPOCH + 20 * M5, K(1), NAN, NAN));             /* open bucket */
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(1), newest(RUU_Q_TEMP));
    add(0, 20, 9.0, 0.5, 100000);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(9), newest(RUU_Q_TEMP));
    size_t n = get(RUU_Q_TEMP, RUU_SPAN_24H_MS, 288);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(3), pts[n - 16].v);
    ruu_hist_tick(at(21));
    n = get(RUU_Q_TEMP, RUU_SPAN_24H_MS, 288);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(9), pts[n - 2].v);
}

void test_decimation(void)
{
    for (int i = 0; i < 600; i++) add(0, i, 10.0 + (i % 2), 0.5, 100000);
    for (size_t max = 1; max <= 300; max += 7) {
        size_t n = get(RUU_Q_TEMP, RUU_SPAN_24H_MS, max);
        TEST_ASSERT_TRUE(n >= 1 && n <= max);
        for (size_t i = 1; i < n; i++) TEST_ASSERT_TRUE(pts[i].t_ms > pts[i - 1].t_ms);
        TEST_ASSERT_FALSE(isnan(pts[n - 1].v));
        TEST_ASSERT_TRUE(pts[0].t_ms >= EPOCH + (599 - 287) * M5);
    }
    size_t n = get(RUU_Q_TEMP, RUU_SPAN_24H_MS, 100);       /* groups of 3 */
    TEST_ASSERT_TRUE(n >= 96);
    TEST_ASSERT_DOUBLE_WITHIN(0.6, K(10.5), pts[50].v);
    TEST_ASSERT_EQUAL_UINT(0, get(RUU_Q_TEMP, RUU_SPAN_24H_MS, 0));
    TEST_ASSERT_EQUAL_UINT(0, ruu_hist_series(8, RUU_Q_TEMP, RUU_SPAN_24H_MS, pts, 10));
}

void test_range_over_a_span(void)
{
    add(0, 0, -15.5, 0.9, 98000);
    add(0, 400, 25.0, 0.2, 103000);
    add(0, 401, 12.0, 0.5, 101000);
    double lo, hi;
    TEST_ASSERT_TRUE(ruu_hist_range(0, RUU_Q_TEMP, RUU_SPAN_24H_MS, &lo, &hi));
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(12), lo);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(25), hi);
    TEST_ASSERT_TRUE(ruu_hist_range(0, RUU_Q_TEMP, RUU_SPAN_7D_MS, &lo, &hi));
    TEST_ASSERT_DOUBLE_WITHIN(0.01, K(-15.5), lo);
    TEST_ASSERT_TRUE(ruu_hist_range(0, RUU_Q_PRESSURE, RUU_SPAN_7D_MS, &lo, &hi));
    TEST_ASSERT_DOUBLE_WITHIN(2, 98000, lo);
    TEST_ASSERT_DOUBLE_WITHIN(2, 103000, hi);
}

static void ramp(int n, double pa_per_bucket)
{
    for (int i = 0; i < n; i++) add(0, i, 5, 0.5, 100000 + pa_per_bucket * i);
}

void test_trend_falling_and_rising(void)
{
    ramp(60, -10.0);                                       /* 36 buckets = 360 Pa */
    TEST_ASSERT_DOUBLE_WITHIN(3, -360, ruu_hist_trend3h(0));
    setUp();
    ramp(60, 5.0);
    TEST_ASSERT_DOUBLE_WITHIN(3, 180, ruu_hist_trend3h(0));
}

void test_trend_needs_both_ends(void)
{
    ramp(34, -10.0);                                       /* less than 3 h */
    TEST_ASSERT_TRUE(isnan(ruu_hist_trend3h(0)));
    add(0, 34, 5, 0.5, 100000);
    add(0, 35, 5, 0.5, 100000);
    add(0, 36, 5, 0.5, 100000);                            /* the old end appears */
    TEST_ASSERT_FALSE(isnan(ruu_hist_trend3h(0)));
    ruu_hist_tick(at(37));                                 /* previous bucket still has data */
    TEST_ASSERT_FALSE(isnan(ruu_hist_trend3h(0)));
    ruu_hist_tick(at(38));                                 /* tag silent for 2 buckets */
    TEST_ASSERT_TRUE(isnan(ruu_hist_trend3h(0)));
    TEST_ASSERT_TRUE(isnan(ruu_hist_trend3h(-1)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_bucket_average_and_open_bucket);
    RUN_TEST(test_gaps_are_no_data);
    RUN_TEST(test_wraps_after_seven_days);
    RUN_TEST(test_nothing_without_a_clock);
    RUN_TEST(test_clock_steps);
    RUN_TEST(test_history_belongs_to_the_mac);
    RUN_TEST(test_put_fills_only_empty_cells_and_live_wins);
    RUN_TEST(test_decimation);
    RUN_TEST(test_range_over_a_span);
    RUN_TEST(test_trend_falling_and_rising);
    RUN_TEST(test_trend_needs_both_ends);
    return UNITY_END();
}
