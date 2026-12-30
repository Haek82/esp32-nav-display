/* Service logic: use/barometer mapping, sources, staleness, immediate removal. */
#include "unity.h"
#include "ruu_svc.h"
#include "bd.h"
#include <math.h>
#include <string.h>

static const uint8_t A[6] = { 0xA, 2, 3, 4, 5, 6 };
static const uint8_t B[6] = { 0xB, 2, 3, 4, 5, 6 };
#define N2K ND_SRC_N2K(3)

void setUp(void)
{
    bd_init();
    set_ruuvi_init();
    ruu_svc_init(1);
}
void tearDown(void) {}

/* Data format 5 advert: temperature degC, humidity %, pressure Pa. */
static void adv(const uint8_t mac[6], double t, double rh, unsigned pa, nd_time_ms_t now)
{
    uint8_t p[26] = { 0x99, 0x04, 0x05 };
    unsigned it = (uint16_t)(int16_t)lround(t / 0.005), ih = (unsigned)lround(rh / 0.0025), ip = pa - 50000;
    p[3] = (uint8_t)(it >> 8); p[4] = (uint8_t)it;
    p[5] = (uint8_t)(ih >> 8); p[6] = (uint8_t)ih;
    p[7] = (uint8_t)(ip >> 8); p[8] = (uint8_t)ip;
    memcpy(p + 20, mac, 6);
    ruu_svc_adv(mac, -60, p, sizeof p, now);
}
static double val(nd_field_t f, nd_src_t *src)
{
    nd_value_t v;
    TEST_ASSERT_TRUE(bd_get(f, &v));
    if (src) *src = v.src;
    return v.v;
}
static bool has(nd_field_t f) { nd_value_t v; return bd_get(f, &v); }

void test_fields_are_appended_and_stale_after_180_s(void)
{
    TEST_ASSERT_EQUAL_INT(ND_F_ENGINE_RUN_S + 1, ND_F_AIR_RH);
    TEST_ASSERT_EQUAL_INT(ND_F_AIR_RH + 1, ND_F_CABIN_TEMP);
    TEST_ASSERT_EQUAL_INT(ND_F_CABIN_TEMP + 1, ND_F_CABIN_RH);
    TEST_ASSERT_EQUAL_INT(ND_F_CABIN_RH + 1, ND_F_PRESSURE_3H);
    TEST_ASSERT_EQUAL_INT(ND_F_PRESSURE_3H + 1, ND_F_COUNT);
    const nd_field_t f[] = { ND_F_AIR_TEMP, ND_F_PRESSURE, ND_F_AIR_RH, ND_F_CABIN_TEMP, ND_F_CABIN_RH };
    for (int i = 0; i < 5; i++) TEST_ASSERT_EQUAL_UINT32(180000, nd_field_info(f[i])->stale_ms);
    TEST_ASSERT_TRUE(ND_SRC_IS_BLE(RUU_SRC(0)));
    TEST_ASSERT_TRUE(ND_SRC_INDEX(RUU_SRC(0)) >= 8);   /* never a Victron slot */
}

void test_mapping_by_use_and_barometer(void)
{
    int a = -1, b = -1;
    TEST_ASSERT_EQUAL_INT(ND_OK, ruu_svc_add(A, "Cabin", SET_RUUVI_USE_CABIN, 10, &a));
    TEST_ASSERT_EQUAL_INT(ND_OK, ruu_svc_add(B, "Outside", SET_RUUVI_USE_OUTSIDE, 10, &b));
    adv(A, 19.4, 52.0, 100800, 1000);
    adv(B, 5.2, 88.0, 100900, 1000);
    nd_src_t s;
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 292.55, val(ND_F_CABIN_TEMP, &s));
    TEST_ASSERT_EQUAL_HEX16(RUU_SRC(a), s);
    TEST_ASSERT_DOUBLE_WITHIN(1e-4, 0.52, val(ND_F_CABIN_RH, NULL));
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 278.35, val(ND_F_AIR_TEMP, &s));
    TEST_ASSERT_EQUAL_HEX16(RUU_SRC(b), s);
    TEST_ASSERT_DOUBLE_WITHIN(1e-4, 0.88, val(ND_F_AIR_RH, NULL));
    TEST_ASSERT_DOUBLE_WITHIN(0.5, 100800, val(ND_F_PRESSURE, &s));   /* first tag = barometer */
    TEST_ASSERT_EQUAL_HEX16(RUU_SRC(a), s);
}

void test_correction_applies_at_once(void)
{
    int a;
    ruu_svc_add(A, "a", SET_RUUVI_USE_NONE, 10, &a);
    adv(A, 10, 50, 100800, 1000);
    ruu_info_t i;
    TEST_ASSERT_TRUE(ruu_svc_info(a, 2000, &i));
    set_ruuvi_tag_t c = i.cfg;
    c.corr_hpa = -0.5;
    TEST_ASSERT_EQUAL_INT(ND_OK, ruu_svc_update(a, &c, 2000));
    TEST_ASSERT_DOUBLE_WITHIN(0.5, 100750, val(ND_F_PRESSURE, NULL));
    ruu_svc_info(a, 2000, &i);
    TEST_ASSERT_DOUBLE_WITHIN(0.5, 100750, i.pressure_pa);
    TEST_ASSERT_TRUE(i.heard);
    TEST_ASSERT_FALSE(isnan(i.dew_k));
}

void test_tag_wins_over_n2k_and_n2k_takes_over(void)
{
    bd_set(ND_F_AIR_TEMP, 280.0, N2K, 500);
    ruu_svc_add(A, "a", SET_RUUVI_USE_OUTSIDE, 600, NULL);
    bd_set(ND_F_AIR_TEMP, 280.5, N2K, 700);            /* tag not heard yet: N2K stays */
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 280.5, val(ND_F_AIR_TEMP, NULL));
    adv(A, 5.0, 50, 100000, 1000);
    nd_src_t s;
    bd_set(ND_F_AIR_TEMP, 281.0, N2K, 2000);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 278.15, val(ND_F_AIR_TEMP, &s));
    TEST_ASSERT_TRUE(ND_SRC_IS_BLE(s));
    bd_set(ND_F_AIR_TEMP, 281.0, N2K, 181001);         /* silent for > 180 s */
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 281.0, val(ND_F_AIR_TEMP, &s));
    TEST_ASSERT_EQUAL_HEX16(N2K, s);
    adv(A, 6.0, 50, 100000, 182000);                   /* back at once */
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 279.15, val(ND_F_AIR_TEMP, NULL));
}

void test_remove_and_use_change_drop_values(void)
{
    int a, b;
    ruu_svc_add(A, "a", SET_RUUVI_USE_CABIN, 10, &a);
    ruu_svc_add(B, "b", SET_RUUVI_USE_NONE, 10, &b);
    adv(A, 19, 50, 100000, 1000);
    adv(B, 4, 60, 101000, 1000);
    ruu_info_t i;
    ruu_svc_info(b, 1100, &i);
    set_ruuvi_tag_t c = i.cfg;
    c.use = SET_RUUVI_USE_CABIN;                       /* B takes the cabin: its last values at once */
    TEST_ASSERT_EQUAL_INT(ND_OK, ruu_svc_update(b, &c, 1100));
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 277.15, val(ND_F_CABIN_TEMP, NULL));
    c.use = SET_RUUVI_USE_NONE;
    ruu_svc_update(b, &c, 1200);
    TEST_ASSERT_FALSE(has(ND_F_CABIN_TEMP));
    TEST_ASSERT_FALSE(has(ND_F_CABIN_RH));
    TEST_ASSERT_TRUE(has(ND_F_PRESSURE));              /* A is still the barometer */
    TEST_ASSERT_EQUAL_INT(ND_OK, ruu_svc_remove(a, 1300));
    TEST_ASSERT_FALSE(has(ND_F_PRESSURE));
    adv(A, 19, 50, 100000, 1400);                      /* now only "nearby" */
    TEST_ASSERT_FALSE(has(ND_F_PRESSURE));
    ruu_near_t n[4];
    TEST_ASSERT_EQUAL_INT(1, ruu_tab_nearby(n, 4, 1500));
    TEST_ASSERT_EQUAL_INT(ND_ERR_NOT_FOUND, ruu_svc_remove(a, 1600));
}

void test_removing_keeps_an_n2k_value(void)
{
    int a;
    ruu_svc_add(A, "a", SET_RUUVI_USE_OUTSIDE, 10, &a);
    bd_set(ND_F_AIR_TEMP, 280.0, N2K, 500);
    ruu_svc_remove(a, 600);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 280.0, val(ND_F_AIR_TEMP, NULL));
}

void test_add_errors_and_counts(void)
{
    uint8_t m[6] = { 1, 0, 0, 0, 0, 0 };
    for (int i = 0; i < RUU_SLOTS; i++) {
        m[5] = (uint8_t)i;
        TEST_ASSERT_EQUAL_INT(ND_OK, ruu_svc_add(m, NULL, SET_RUUVI_USE_NONE, 10, NULL));
    }
    TEST_ASSERT_EQUAL_INT(ND_ERR_STATE, ruu_svc_add(m, NULL, SET_RUUVI_USE_NONE, 10, NULL));
    TEST_ASSERT_EQUAL_INT(ND_ERR_FULL, ruu_svc_add(A, NULL, SET_RUUVI_USE_NONE, 10, NULL));
    adv(m, 1, 50, 100000, 1000);
    int heard, added;
    ruu_svc_count(2000, &heard, &added);
    TEST_ASSERT_EQUAL_INT(1, heard);
    TEST_ASSERT_EQUAL_INT(8, added);
    ruu_svc_count(182000, &heard, &added);
    TEST_ASSERT_EQUAL_INT(0, heard);
}

void test_reset_all_is_applied(void)
{
    ruu_svc_add(A, "a", SET_RUUVI_USE_CABIN, 10, NULL);
    adv(A, 19, 50, 100000, 1000);
    set_ruuvi_clear_all();
    ruu_svc_step(1100);
    TEST_ASSERT_FALSE(has(ND_F_CABIN_TEMP));
    TEST_ASSERT_FALSE(has(ND_F_PRESSURE));
    int added;
    ruu_svc_count(1100, NULL, &added);
    TEST_ASSERT_EQUAL_INT(0, added);
}

void test_other_data_is_ignored(void)
{
    const uint8_t junk[10] = { 0x99, 0x04, 0x03 };
    ruu_svc_adv(A, -60, junk, sizeof junk, 1000);
    ruu_near_t n[2];
    TEST_ASSERT_EQUAL_INT(0, ruu_tab_nearby(n, 2, 1000));
}

/* 3 h of the barometer tag, one advert per 5 min, pressure falling. */
static nd_time_ms_t fall(const uint8_t mac[6], int from, int to)
{
    nd_time_ms_t t = 0;
    for (int i = from; i < to; i++) {
        t = 1000u + (nd_time_ms_t)i * 300000u;
        adv(mac, 5.0, 50.0, (unsigned)(101000 - 10 * i), t);
        ruu_svc_step(t);
    }
    return t;
}

void test_pressure_trend_from_the_barometer_tags_raw_history(void)
{
    int slot;
    ruu_svc_clock(6000000LL * 300000, 1);
    TEST_ASSERT_EQUAL(ND_OK, ruu_svc_add(A, "Cabin", SET_RUUVI_USE_CABIN, 1, &slot));
    nd_time_ms_t t = fall(A, 0, 34);
    TEST_ASSERT_FALSE(has(ND_F_PRESSURE_3H));                  /* not 3 h yet */
    t = fall(A, 34, 44);
    nd_src_t src;
    TEST_ASSERT_TRUE(has(ND_F_PRESSURE_3H));
    TEST_ASSERT_TRUE(val(ND_F_PRESSURE_3H, &src) < -20.0);
    TEST_ASSERT_EQUAL(RUU_SRC(slot), src);
    const double before = val(ND_F_PRESSURE_3H, NULL);

    set_ruuvi_tag_t c;                                         /* a new correction changes nothing */
    TEST_ASSERT_TRUE(set_ruuvi_get(slot, &c));
    c.corr_hpa = 5.0;
    TEST_ASSERT_EQUAL(ND_OK, ruu_svc_update(slot, &c, t));
    ruu_svc_step(t + 60000u);
    TEST_ASSERT_DOUBLE_WITHIN(3.0, before, val(ND_F_PRESSURE_3H, NULL));

    double lo, hi, raw_lo, raw_hi;                             /* screens see the corrected pressure */
    TEST_ASSERT_TRUE(ruu_svc_range(slot, RUU_Q_PRESSURE, RUU_SPAN_24H_MS, &lo, &hi));
    TEST_ASSERT_TRUE(ruu_hist_range(slot, RUU_Q_PRESSURE, RUU_SPAN_24H_MS, &raw_lo, &raw_hi));
    TEST_ASSERT_DOUBLE_WITHIN(0.1, raw_lo + 500.0, lo);
    ruu_hist_point_t p[24];
    size_t n = ruu_svc_series(slot, RUU_Q_PRESSURE, RUU_SPAN_24H_MS, p, 24);
    TEST_ASSERT_TRUE(n > 0 && p[n - 1].v > 100500.0);

    int other;                                                 /* another barometer: no history, no trend */
    TEST_ASSERT_EQUAL(ND_OK, ruu_svc_add(B, "Fridge", SET_RUUVI_USE_NONE, t, &other));
    TEST_ASSERT_TRUE(set_ruuvi_get(other, &c));
    c.baro = true;
    TEST_ASSERT_EQUAL(ND_OK, ruu_svc_update(other, &c, t));
    TEST_ASSERT_FALSE(has(ND_F_PRESSURE_3H));
    ruu_svc_step(t + 61000u);
    TEST_ASSERT_FALSE(has(ND_F_PRESSURE_3H));
}

void test_pressure_trend_goes_when_the_tag_falls_silent(void)
{
    ruu_svc_clock(6000000LL * 300000, 1);
    TEST_ASSERT_EQUAL(ND_OK, ruu_svc_add(A, "Cabin", SET_RUUVI_USE_CABIN, 1, NULL));
    nd_time_ms_t t = fall(A, 0, 44);
    TEST_ASSERT_TRUE(has(ND_F_PRESSURE_3H));
    ruu_svc_step(t + 900000u);
    TEST_ASSERT_FALSE(has(ND_F_PRESSURE_3H));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fields_are_appended_and_stale_after_180_s);
    RUN_TEST(test_mapping_by_use_and_barometer);
    RUN_TEST(test_correction_applies_at_once);
    RUN_TEST(test_tag_wins_over_n2k_and_n2k_takes_over);
    RUN_TEST(test_remove_and_use_change_drop_values);
    RUN_TEST(test_removing_keeps_an_n2k_value);
    RUN_TEST(test_add_errors_and_counts);
    RUN_TEST(test_reset_all_is_applied);
    RUN_TEST(test_other_data_is_ignored);
    RUN_TEST(test_pressure_trend_from_the_barometer_tags_raw_history);
    RUN_TEST(test_pressure_trend_goes_when_the_tag_falls_silent);
    return UNITY_END();
}
