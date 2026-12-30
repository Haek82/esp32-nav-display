#include "unity.h"
#include "log_rings.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int CH_STW, CH_COG, CH_PITCH, CH_HOUSE_V;

void setUp(void)
{
    CH_STW = log_channel_find("stw");
    CH_COG = log_channel_find("best_cog");
    CH_PITCH = log_channel_find("pitch");
    CH_HOUSE_V = log_channel_find("house_v");
}
void tearDown(void) {}

static log_rings_t *make(const log_rings_cfg_t *cfg, void **mem)
{
    log_rings_t *r = malloc(sizeof *r);
    *mem = malloc(log_rings_size(cfg));
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_NOT_NULL(*mem);
    TEST_ASSERT_EQUAL(ND_OK, log_rings_init(r, cfg, *mem, log_rings_size(cfg)));
    return r;
}

static void put1(log_rings_t *r, int64_t sec, int ch, int16_t v)
{
    int16_t raw[LOG_MAX_CHANNELS];
    for (int i = 0; i < LOG_MAX_CHANNELS; i++) {
        raw[i] = LOG_NODATA;
    }
    raw[ch] = v;
    TEST_ASSERT_EQUAL(ND_OK, log_rings_put(r, sec * 1000, raw, LOG_TIERS_ALL));
}

void test_channel_table_shape(void)
{
    TEST_ASSERT_EQUAL(48, log_channel_count());
    int t23 = 0;
    for (int i = 0; i < 48; i++) {
        t23 += log_channel(i)->t23;
    }
    TEST_ASSERT_EQUAL(32, t23);
    TEST_ASSERT_EQUAL(24, log_channels_in_file(LOG_FILE_NAV));
    TEST_ASSERT_EQUAL(10, log_channels_in_file(LOG_FILE_WIND));
    TEST_ASSERT_EQUAL(14, log_channels_in_file(LOG_FILE_ENERGY));
}

void test_size_default(void)
{
    log_rings_cfg_t c = log_rings_default_cfg();
    TEST_ASSERT_EQUAL(345600, log_rings_bytes_t1(&c));
    TEST_ASSERT_EQUAL(1658880, log_rings_bytes_t2(&c));
    TEST_ASSERT_EQUAL(1935360, log_rings_bytes_t3(&c));
    TEST_ASSERT_EQUAL(3939840, log_rings_size(&c));
}

/* T41: T3 bucket length is configurable (the target uses 5 min for 7 days = 2016 slots). */
void test_t3_slot_length(void)
{
    log_rings_cfg_t cfg = { 48, 32, 10, 6, 4, 300, 0 };
    TEST_ASSERT_EQUAL(4 * 32 * 6, log_rings_bytes_t3(&cfg));
    void *mem;
    log_rings_t *r = make(&cfg, &mem);
    for (int s = 0; s <= 1000; s++) {
        put1(r, s, CH_STW, (int16_t)s);
    }
    int16_t v[3];
    /* bucket b = seconds 300b..300b+299; open bucket 3 holds 900..1000 */
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_3, CH_STW, 3, v));
    TEST_ASSERT_EQUAL_INT16(900, v[0]);
    TEST_ASSERT_EQUAL_INT16(950, v[1]);
    TEST_ASSERT_EQUAL_INT16(1000, v[2]);
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_3, CH_STW, 1, v));
    TEST_ASSERT_EQUAL_INT16(300, v[0]);
    TEST_ASSERT_EQUAL_INT16(599, v[2]);
    free(r);
    free(mem);
}

/* R7: T2 bucket length is configurable (the target uses 15 s for 24 h = 5760 slots). */
void test_t2_slot_length(void)
{
    log_rings_cfg_t cfg = log_rings_default_cfg();
    cfg.t1_slots = 10;
    cfg.t2_slots = 24 * 60 * 4;
    cfg.t2_slot_s = 15;
    TEST_ASSERT_EQUAL(1105920, log_rings_bytes_t2(&cfg));
    void *mem;
    log_rings_t *r = make(&cfg, &mem);
    for (int s = 0; s < 3600; s += 10) {        /* energy rows after a refill: one per 10 s */
        put1(r, s, CH_STW, (int16_t)s);
    }
    int16_t v[3];
    for (int k = 0; k < 239; k++) {             /* every 15-s bucket gets a row: no gaps */
        TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_STW, k, v));
        TEST_ASSERT_TRUE(v[0] >= 15 * k && v[2] < 15 * (k + 1));
    }
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_STW, 2, v));   /* 30 and 40 */
    TEST_ASSERT_EQUAL_INT16(30, v[0]);
    TEST_ASSERT_EQUAL_INT16(35, v[1]);
    TEST_ASSERT_EQUAL_INT16(40, v[2]);
    free(r);
    free(mem);
}

void test_scale_values_and_saturation(void)
{
    TEST_ASSERT_EQUAL_INT16(583, log_chan_encode(CH_STW, 3.0));            /* 5.83 kn */
    TEST_ASSERT_EQUAL_INT16(1325, log_chan_encode(log_channel_find("pressure"), 101325.0)); /* 1013.25 hPa - 1000 */
    TEST_ASSERT_EQUAL_INT16(1500, log_chan_encode(log_channel_find("water_temp"), 288.15));
    TEST_ASSERT_EQUAL_INT16(LOG_NODATA, log_chan_encode(CH_STW, NAN));
    TEST_ASSERT_EQUAL_INT16(32767, log_chan_encode(CH_STW, 1000.0));       /* saturates */
    TEST_ASSERT_EQUAL_INT16(-32767, log_chan_encode(CH_STW, -1000.0));
    TEST_ASSERT_EQUAL_INT16(32767, log_chan_encode(CH_STW, INFINITY));
    TEST_ASSERT_EQUAL_INT16(0, log_chan_encode(CH_COG, 2.0 * ND_PI));      /* 360 deg wraps to 0 */
    TEST_ASSERT_EQUAL_INT16(-1800, log_chan_encode(log_channel_find("awa"), ND_PI));
    TEST_ASSERT_EQUAL_INT16(-900, log_chan_encode(log_channel_find("awa"), -ND_PI / 2));
    TEST_ASSERT_EQUAL_DOUBLE(5.83, log_chan_decode(CH_STW, 583));
    TEST_ASSERT_EQUAL_DOUBLE(1013.25, log_chan_decode(log_channel_find("pressure"), 1325));
    TEST_ASSERT_TRUE(isnan(log_chan_decode(CH_STW, LOG_NODATA)));
}

void test_t1_wraparound(void)
{
    log_rings_cfg_t cfg = { 48, 32, 10, 6, 4, 0, 0 };
    void *mem;
    log_rings_t *r = make(&cfg, &mem);
    for (int s = 100; s < 125; s++) {
        put1(r, s, CH_STW, (int16_t)s);
    }
    int16_t v[3];
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_1, CH_STW, 124, v));
    TEST_ASSERT_EQUAL_INT16(124, v[1]);
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_1, CH_STW, 115, v));
    TEST_ASSERT_EQUAL_INT16(115, v[1]);
    TEST_ASSERT_FALSE(log_rings_get(r, LOG_TIER_1, CH_STW, 114, v));   /* overwritten */
    TEST_ASSERT_FALSE(log_rings_get(r, LOG_TIER_1, CH_STW, 125, v));   /* future */
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_1, CH_PITCH, 120, v));
    TEST_ASSERT_EQUAL_INT16(LOG_NODATA, v[1]);
    free(r);
    free(mem);
}

void test_t2_t3_wraparound(void)
{
    log_rings_cfg_t cfg = { 48, 32, 10, 6, 4, 0, 0 };
    void *mem;
    log_rings_t *r = make(&cfg, &mem);
    for (int s = 0; s <= 1000; s++) {
        put1(r, s, CH_STW, (int16_t)s);
    }
    int16_t v[3];
    /* T2: bucket k = seconds 10k..10k+9, last (open) bucket 100 holds only 1000 */
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_STW, 100, v));
    TEST_ASSERT_EQUAL_INT16(1000, v[0]);
    TEST_ASSERT_EQUAL_INT16(1000, v[2]);
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_STW, 95, v));
    TEST_ASSERT_EQUAL_INT16(950, v[0]);
    TEST_ASSERT_EQUAL_INT16(955, v[1]);    /* 954.5 rounds half up */
    TEST_ASSERT_EQUAL_INT16(959, v[2]);
    TEST_ASSERT_FALSE(log_rings_get(r, LOG_TIER_2, CH_STW, 94, v));
    /* T3: minute m = seconds 60m..60m+59, last minute 16 holds 960..1000 */
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_3, CH_STW, 16, v));
    TEST_ASSERT_EQUAL_INT16(960, v[0]);
    TEST_ASSERT_EQUAL_INT16(980, v[1]);
    TEST_ASSERT_EQUAL_INT16(1000, v[2]);
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_3, CH_STW, 13, v));
    TEST_ASSERT_EQUAL_INT16(780, v[0]);
    TEST_ASSERT_EQUAL_INT16(810, v[1]);    /* 809.5 */
    TEST_ASSERT_EQUAL_INT16(839, v[2]);
    TEST_ASSERT_FALSE(log_rings_get(r, LOG_TIER_3, CH_STW, 12, v));
    /* channel not in T2/T3 */
    TEST_ASSERT_FALSE(log_rings_get(r, LOG_TIER_2, CH_PITCH, 99, v));
    free(r);
    free(mem);
}

void test_aggregation_with_stale_gaps(void)
{
    log_rings_cfg_t cfg = { 48, 32, 100, 20, 10, 0, 0 };
    void *mem;
    log_rings_t *r = make(&cfg, &mem);
    /* bucket 0: secs 0..9, values 10..19, seconds 2,3,4,5 stale */
    for (int s = 0; s < 10; s++) {
        put1(r, s, CH_STW, (s >= 2 && s <= 5) ? LOG_NODATA : (int16_t)(10 + s));
    }
    /* bucket 1 (10..19): nothing but stale; bucket 2 (20..29): one sample; buckets 3..5 skipped */
    for (int s = 10; s < 20; s++) {
        put1(r, s, CH_STW, LOG_NODATA);
        put1(r, s, CH_HOUSE_V, 1250);          /* other channel keeps the slot alive */
    }
    put1(r, 25, CH_STW, 7);
    put1(r, 60, CH_STW, -4);                    /* bucket 6 */
    int16_t v[3];
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_STW, 0, v));
    TEST_ASSERT_EQUAL_INT16(10, v[0]);
    TEST_ASSERT_EQUAL_INT16(15, v[1]);          /* mean(10,11,16,17,18,19) = 15.17 */
    TEST_ASSERT_EQUAL_INT16(19, v[2]);
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_STW, 1, v));
    TEST_ASSERT_EQUAL_INT16(LOG_NODATA, v[0]);
    TEST_ASSERT_EQUAL_INT16(LOG_NODATA, v[1]);
    TEST_ASSERT_EQUAL_INT16(LOG_NODATA, v[2]);
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_HOUSE_V, 1, v));
    TEST_ASSERT_EQUAL_INT16(1250, v[1]);
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_STW, 2, v));
    TEST_ASSERT_EQUAL_INT16(7, v[1]);
    for (int b = 3; b <= 5; b++) {              /* time gap -> no-data slots */
        TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_STW, b, v));
        TEST_ASSERT_EQUAL_INT16(LOG_NODATA, v[1]);
    }
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_STW, 6, v));
    TEST_ASSERT_EQUAL_INT16(-4, v[0]);
    TEST_ASSERT_EQUAL_INT16(-4, v[1]);
    /* T1 gap seconds */
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_1, CH_STW, 40, v));
    TEST_ASSERT_EQUAL_INT16(LOG_NODATA, v[1]);
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_1, CH_STW, 3, v));
    TEST_ASSERT_EQUAL_INT16(LOG_NODATA, v[1]);
    free(r);
    free(mem);
}

void test_circular_aggregation(void)
{
    log_rings_cfg_t cfg = { 48, 32, 100, 20, 10, 0, 0 };
    void *mem;
    log_rings_t *r = make(&cfg, &mem);
    const int16_t vals[4] = { 3550, 3590, 10, 50 };    /* 355.0, 359.0, 1.0, 5.0 deg */
    for (int i = 0; i < 4; i++) {
        put1(r, i, CH_COG, vals[i]);
    }
    int16_t v[3];
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, CH_COG, 0, v));
    TEST_ASSERT_EQUAL_INT16(3550, v[0]);
    TEST_ASSERT_EQUAL_INT16(0, v[1]);      /* ref 3550, diffs 0,40,60,100 -> mean 50 -> 3600 wraps to 0 */
    TEST_ASSERT_EQUAL_INT16(50, v[2]);
    free(r);
    free(mem);
}

void test_time_backwards_dropped(void)
{
    log_rings_cfg_t cfg = { 48, 32, 100, 20, 10, 0, 0 };
    void *mem;
    log_rings_t *r = make(&cfg, &mem);
    put1(r, 500, CH_STW, 1);
    int16_t raw[LOG_MAX_CHANNELS];
    for (int i = 0; i < LOG_MAX_CHANNELS; i++) {
        raw[i] = 5;
    }
    TEST_ASSERT_EQUAL(ND_ERR_STATE, log_rings_put(r, 400 * 1000, raw, LOG_TIERS_ALL));
    TEST_ASSERT_EQUAL(1, r->dropped);
    free(r);
    free(mem);
}

void test_sample_from_snapshot(void)
{
    log_rings_cfg_t cfg = { 48, 32, 100, 20, 10, 0, 0 };
    void *mem;
    log_rings_t *r = make(&cfg, &mem);
    log_rings_set_time_offset(r, 1700000000000LL);
    bd_snapshot_t snap;
    memset(&snap, 0, sizeof snap);
    snap.f[ND_F_STW].v = 3.0;
    snap.f[ND_F_STW].t = 10000;
    snap.f[ND_F_AIR_TEMP].v = 280.0;
    snap.f[ND_F_AIR_TEMP].t = 100;      /* 9.9 s old, air temp times out after 30 s: fresh */
    TEST_ASSERT_EQUAL(ND_OK, log_rings_sample(r, &snap, 10000));
    int64_t slot = (10000 + 1700000000000LL) / 1000;
    int16_t v[3];
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_1, CH_STW, slot, v));
    TEST_ASSERT_EQUAL_INT16(583, v[1]);
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_1, log_channel_find("hdg_true"), slot, v));
    TEST_ASSERT_EQUAL_INT16(LOG_NODATA, v[1]);              /* never set */
    /* a value older than its stale time is not logged */
    snap.f[ND_F_STW].t = 1;
    TEST_ASSERT_EQUAL(ND_OK, log_rings_sample(r, &snap, 20000));
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_1, CH_STW, slot + 10, v));
    TEST_ASSERT_EQUAL_INT16(LOG_NODATA, v[1]);
    free(r);
    free(mem);
}

/* ---- tier selection and decimation on a 2-day record ---------------------- */

static log_rings_t *s_big;
static void *s_big_mem;
static const int64_t T_END = 172800;   /* seconds */

static void build_big(void)
{
    if (s_big) {
        return;
    }
    log_rings_cfg_t cfg = log_rings_default_cfg();
    s_big = make(&cfg, &s_big_mem);
    int16_t raw[LOG_MAX_CHANNELS];
    for (int i = 0; i < LOG_MAX_CHANNELS; i++) {
        raw[i] = LOG_NODATA;
    }
    for (int64_t s = 0; s <= T_END; s++) {
        raw[CH_STW] = (int16_t)(s % 1000);
        raw[CH_PITCH] = (int16_t)(s % 100);
        TEST_ASSERT_EQUAL(ND_OK, log_rings_put(s_big, s * 1000, raw, LOG_TIERS_ALL));
    }
}

void test_tier_selection_by_span(void)
{
    build_big();
    int64_t T = T_END * 1000;
    TEST_ASSERT_EQUAL(0, log_query_pick_tier(s_big, CH_STW, T - 30 * 60000, T));
    TEST_ASSERT_EQUAL(0, log_query_pick_tier(s_big, CH_STW, T - 3600000, T));
    TEST_ASSERT_EQUAL(1, log_query_pick_tier(s_big, CH_STW, T - 2 * 3600000, T));
    TEST_ASSERT_EQUAL(1, log_query_pick_tier(s_big, CH_STW, T - 24 * 3600000, T));
    TEST_ASSERT_EQUAL(2, log_query_pick_tier(s_big, CH_STW, T - 30 * 3600000, T));
    TEST_ASSERT_EQUAL(2, log_query_pick_tier(s_big, CH_STW, T - 48 * 3600000, T));
    /* short span but in the past: T1 no longer holds it */
    TEST_ASSERT_EQUAL(1, log_query_pick_tier(s_big, CH_STW, T - 11 * 3600000, T - 10 * 3600000));
    TEST_ASSERT_EQUAL(2, log_query_pick_tier(s_big, CH_STW, T - 40 * 3600000, T - 39 * 3600000));
    /* channel only in T1: always T1, even for long spans */
    TEST_ASSERT_EQUAL(0, log_query_pick_tier(s_big, CH_PITCH, T - 48 * 3600000, T));

    log_point_t pts[8];
    size_t n;
    log_tier_t tier;
    TEST_ASSERT_EQUAL(ND_OK, log_query(s_big, CH_STW, T - 2 * 3600000, T, 8, pts, &n, &tier));
    TEST_ASSERT_EQUAL(LOG_TIER_2, tier);
    TEST_ASSERT_EQUAL(ND_OK, log_query(s_big, CH_STW, T - 48 * 3600000, T, 8, pts, &n, &tier));
    TEST_ASSERT_EQUAL(LOG_TIER_3, tier);
    TEST_ASSERT_EQUAL(ND_ERR_NOT_FOUND, log_query(s_big, 99, T - 1000, T, 8, pts, &n, &tier));
}

void test_decimation_limit(void)
{
    build_big();
    int64_t T = T_END * 1000;
    log_point_t pts[100];
    size_t n = 0;
    log_tier_t tier;
    /* 1 h of T1 = 3600 slots into at most 100 points */
    TEST_ASSERT_EQUAL(ND_OK, log_query(s_big, CH_STW, T - 3599000, T, 100, pts, &n, &tier));
    TEST_ASSERT_EQUAL(LOG_TIER_1, tier);
    TEST_ASSERT_EQUAL(100, n);
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_TRUE(pts[i].min <= pts[i].avg + 1e-9);
        TEST_ASSERT_TRUE(pts[i].avg <= pts[i].max + 1e-9);
    }
    TEST_ASSERT_EQUAL_INT64(pts[0].t_ms + 36000, pts[1].t_ms);   /* 36 slots per point */
    /* fewer slots than max_points: undecimated */
    TEST_ASSERT_EQUAL(ND_OK, log_query(s_big, CH_STW, T - 59000, T, 100, pts, &n, &tier));
    TEST_ASSERT_EQUAL(60, n);
    TEST_ASSERT_EQUAL_DOUBLE(((T_END - 59) % 1000) / 100.0, pts[0].avg);
    /* a single point spans everything */
    TEST_ASSERT_EQUAL(ND_OK, log_query(s_big, CH_STW, T - 59000, T, 1, pts, &n, &tier));
    TEST_ASSERT_EQUAL(1, n);
    TEST_ASSERT_EQUAL_DOUBLE(((T_END - 59) % 1000) / 100.0, pts[0].min);
    TEST_ASSERT_EQUAL_DOUBLE((T_END % 1000) / 100.0, pts[0].max);
    /* 7 d span on T3 into 50 points */
    log_point_t p50[50];
    TEST_ASSERT_EQUAL(ND_OK, log_query(s_big, CH_STW, 0, T, 50, p50, &n, &tier));
    TEST_ASSERT_EQUAL(LOG_TIER_3, tier);
    TEST_ASSERT_TRUE(n <= 50 && n > 0);
    TEST_ASSERT_EQUAL(ND_ERR_ARG, log_query(s_big, CH_STW, 0, T, 0, p50, &n, &tier));
}

void test_zzz_cleanup(void)
{
    free(s_big);
    free(s_big_mem);
    s_big = NULL;
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_channel_table_shape);
    RUN_TEST(test_size_default);
    RUN_TEST(test_scale_values_and_saturation);
    RUN_TEST(test_t1_wraparound);
    RUN_TEST(test_t2_t3_wraparound);
    RUN_TEST(test_t3_slot_length);
    RUN_TEST(test_t2_slot_length);
    RUN_TEST(test_aggregation_with_stale_gaps);
    RUN_TEST(test_circular_aggregation);
    RUN_TEST(test_time_backwards_dropped);
    RUN_TEST(test_sample_from_snapshot);
    RUN_TEST(test_tier_selection_by_span);
    RUN_TEST(test_decimation_limit);
    RUN_TEST(test_zzz_cleanup);
    return UNITY_END();
}
