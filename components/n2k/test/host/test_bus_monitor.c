/* PGN monitor table and its text formatter. */
#include "n2k_bus_test_util.h"
#include "n2k_monitor.h"

static n2k_monitor_t mon;

void setUp(void) { n2k_mon_init(&mon); }
void tearDown(void) {}

static void test_one_entry_per_pgn_and_source(void)
{
    uint8_t d[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    n2k_msg_t a = make_msg(127250, 0x05, d, 8);
    n2k_msg_t b = make_msg(127250, 0x06, d, 8);
    n2k_mon_update(&mon, &a, 100);
    n2k_mon_update(&mon, &b, 110);
    n2k_mon_update(&mon, &a, 200);
    TEST_ASSERT_EQUAL(2, mon.count);
    const n2k_mon_entry_t *e = n2k_mon_find(&mon, 127250, 0x05);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_UINT32(2, e->count);
    TEST_ASSERT_EQUAL_UINT32(100, e->interval_ms);
    TEST_ASSERT_TRUE(e->decodable);
    TEST_ASSERT_FALSE(e->fast_packet);
    TEST_ASSERT_NULL(n2k_mon_find(&mon, 127250, 0x07));
}

static void test_undecoded_pgn_listed_raw_only(void)
{
    uint8_t d[8] = { 0x3B, 0x9F, 1, 2, 3, 4, 5, 6 };
    n2k_msg_t m = make_msg(65280, 0x22, d, 8);          /* manufacturer proprietary, not decoded */
    n2k_mon_update(&mon, &m, 50);
    const n2k_mon_entry_t *e = n2k_mon_find(&mon, 65280, 0x22);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_FALSE(e->decodable);
    char t[64], h[64];
    n2k_mon_format(e, t, sizeof t);
    TEST_ASSERT_NOT_NULL(strstr(t, "raw only"));
    n2k_mon_hex(e, h, sizeof h);
    TEST_ASSERT_EQUAL_STRING("3B 9F 01 02 03 04 05 06", h);
}

static void test_rate(void)
{
    uint8_t d[8] = { 0 };
    n2k_msg_t m = make_msg(127250, 0x05, d, 8);
    for (int k = 0; k <= 20; k++) {
        n2k_mon_update(&mon, &m, (nd_time_ms_t)k * 100);
    }
    n2k_mon_tick(&mon, 2000);
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 10.0f, n2k_mon_find(&mon, 127250, 0x05)->rate_hz);
    n2k_mon_tick(&mon, 4500);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, n2k_mon_find(&mon, 127250, 0x05)->rate_hz);
}

static void test_format_wind_and_heading(void)
{
    uint8_t pl[8];
    char t[96];
    payload_na(pl, 8);
    put_bits(pl, 0, 8, 0);
    put_bits(pl, 8, 16, 1030);        /* 10.30 m/s */
    put_bits(pl, 24, 16, 15708);      /* 90 deg */
    put_bits(pl, 40, 3, 2);           /* apparent */
    n2k_msg_t w = make_msg(130306, 0x10, pl, 8);
    n2k_mon_update(&mon, &w, 1);
    n2k_mon_format(n2k_mon_find(&mon, 130306, 0x10), t, sizeof t);
    TEST_ASSERT_NOT_NULL(strstr(t, "angle 90.0 deg"));
    TEST_ASSERT_NOT_NULL(strstr(t, "speed 20.0 kn"));
    TEST_ASSERT_NOT_NULL(strstr(t, "(apparent)"));

    payload_na(pl, 8);
    put_bits(pl, 0, 8, 1);
    put_bits(pl, 8, 16, 31416);       /* 180 deg */
    put_signed_na(pl, 24, 16);
    put_signed_na(pl, 40, 16);
    put_bits(pl, 56, 2, 1);           /* magnetic */
    n2k_msg_t h = make_msg(127250, 0x11, pl, 8);
    n2k_mon_update(&mon, &h, 1);
    n2k_mon_format(n2k_mon_find(&mon, 127250, 0x11), t, sizeof t);
    TEST_ASSERT_NOT_NULL(strstr(t, "HDG 180.0 deg M"));
    TEST_ASSERT_NOT_NULL(strstr(t, "dev --"));            /* n/a shows as -- */
}

static void test_format_real_gnss_and_time(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    char t[128];
    n2k_fp_init(&fp);
    TEST_ASSERT_EQUAL(ND_OK, feed_frames(&fp, S_126992, S_126992_N, 0, &m));
    n2k_mon_update(&mon, &m, 1);
    n2k_mon_format(n2k_mon_find(&mon, 126992, m.id.source), t, sizeof t);
    TEST_ASSERT_NOT_NULL(strstr(t, "UTC 20"));
    TEST_ASSERT_EQUAL(ND_OK, feed_frames(&fp, S_129029, S_129029_N, 10, &m));
    n2k_mon_update(&mon, &m, 11);
    const n2k_mon_entry_t *e = n2k_mon_find(&mon, 129029, m.id.source);
    TEST_ASSERT_TRUE(e->fast_packet);
    TEST_ASSERT_EQUAL_UINT8(m.len, e->len);
    n2k_mon_format(e, t, sizeof t);
    TEST_ASSERT_NOT_NULL(strstr(t, "lat "));
    TEST_ASSERT_NOT_NULL(strstr(t, "sats"));
}

static void test_table_full_evicts_oldest(void)
{
    uint8_t d[8] = { 0 };
    for (int i = 0; i < N2K_MON_MAX; i++) {
        n2k_msg_t m = make_msg(65280 + (uint32_t)i, 0x01, d, 8);
        n2k_mon_update(&mon, &m, (nd_time_ms_t)(1000 + i));
    }
    TEST_ASSERT_EQUAL(N2K_MON_MAX, mon.count);
    n2k_msg_t extra = make_msg(130000, 0x01, d, 8);
    n2k_mon_update(&mon, &extra, 5000);
    TEST_ASSERT_EQUAL_UINT32(1, mon.evicted);
    TEST_ASSERT_NULL(n2k_mon_find(&mon, 65280, 0x01));          /* oldest is gone */
    TEST_ASSERT_NOT_NULL(n2k_mon_find(&mon, 130000, 0x01));
    TEST_ASSERT_NOT_NULL(n2k_mon_find(&mon, 65281, 0x01));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_one_entry_per_pgn_and_source);
    RUN_TEST(test_undecoded_pgn_listed_raw_only);
    RUN_TEST(test_rate);
    RUN_TEST(test_format_wind_and_heading);
    RUN_TEST(test_format_real_gnss_and_time);
    RUN_TEST(test_table_full_evicts_oldest);
    return UNITY_END();
}
