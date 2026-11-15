/* Bus statistics: frames/s, load estimate, counters. */
#include "n2k_bus_test_util.h"
#include "n2k_stats.h"

void setUp(void) {}
void tearDown(void) {}

static void test_frame_bits(void)
{
    TEST_ASSERT_EQUAL_UINT32(138, n2k_frame_bits(8));          /* 250 kbit/s / 138 = ~1800 fps (NF-3) */
    TEST_ASSERT_EQUAL_UINT32(70, n2k_frame_bits(0));
    TEST_ASSERT_TRUE(n2k_frame_bits_worst(8) > n2k_frame_bits(8));
    TEST_ASSERT_TRUE(n2k_frame_bits_worst(8) <= 160);
    TEST_ASSERT_TRUE(n2k_frame_bits(3) < n2k_frame_bits(8));
    TEST_ASSERT_EQUAL_UINT32(n2k_frame_bits(8), n2k_frame_bits(200));   /* dlc is clamped */
}

static void test_load_sanity(void)
{
    n2k_stats_t s;
    n2k_stats_init(&s, 250000);
    for (int i = 0; i < 1000; i++) {
        n2k_stats_on_rx(&s, 8, (nd_time_ms_t)i);
    }
    n2k_stats_tick(&s, 1000);
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 1000.0, s.fps);
    TEST_ASSERT_DOUBLE_WITHIN(0.5, 55.2, s.load_pct);          /* 138000 bits of 250000 */
    TEST_ASSERT_EQUAL_UINT32(1000, s.rx_frames);
}

static void test_full_bus_is_about_100_percent(void)
{
    n2k_stats_t s;
    n2k_stats_init(&s, 250000);
    for (int i = 0; i < 1812; i++) {
        n2k_stats_on_rx(&s, 8, (nd_time_ms_t)(i * 1000 / 1812));
    }
    n2k_stats_tick(&s, 1000);
    TEST_ASSERT_DOUBLE_WITHIN(3.0, 100.0, s.load_pct);
    TEST_ASSERT_TRUE(s.load_peak_pct >= s.load_pct);
}

static void test_tx_counts_and_silent_bus(void)
{
    n2k_stats_t s;
    n2k_stats_init(&s, 250000);
    n2k_stats_on_rx(&s, 8, 0);
    n2k_stats_on_tx(&s, 8, 10);
    TEST_ASSERT_EQUAL_UINT32(1, s.tx_frames);
    n2k_stats_tick(&s, 1000);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 2.0, s.fps);
    n2k_stats_tick(&s, 2000);                                  /* nothing came in */
    TEST_ASSERT_EQUAL_DOUBLE(0.0, s.fps);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, s.load_pct);
}

static void test_window_not_closed_early(void)
{
    n2k_stats_t s;
    n2k_stats_init(&s, 250000);
    n2k_stats_on_rx(&s, 8, 0);
    n2k_stats_tick(&s, 999);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, s.fps);
    n2k_stats_tick(&s, 1000);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 1.0, s.fps);
}

static void test_hw_counters_copied(void)
{
    n2k_stats_t s;
    n2k_hw_status_t hw = { N2K_HW_ERROR_PASSIVE, 130, 5, 77, 2, 9 };
    n2k_stats_init(&s, 0);
    TEST_ASSERT_EQUAL_UINT32(250000, s.bitrate);
    n2k_stats_set_hw(&s, &hw);
    TEST_ASSERT_EQUAL(N2K_HW_ERROR_PASSIVE, s.hw.state);
    TEST_ASSERT_EQUAL_UINT16(130, s.hw.rx_err_count);
    TEST_ASSERT_EQUAL_UINT32(77, s.hw.bus_errors);
    TEST_ASSERT_EQUAL_UINT32(2, s.hw.bus_off_events);
    TEST_ASSERT_EQUAL_UINT32(9, s.hw.dropped_frames);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_frame_bits);
    RUN_TEST(test_load_sanity);
    RUN_TEST(test_full_bus_is_about_100_percent);
    RUN_TEST(test_tx_counts_and_silent_bus);
    RUN_TEST(test_window_not_closed_early);
    RUN_TEST(test_hw_counters_copied);
    return UNITY_END();
}
