#include <math.h>
#include <string.h>

#include "bd.h"
#include "unity.h"
#include "vic_map.h"

void setUp(void)
{
    bd_init();
    vic_map_init();
    for (int i = 0; i < VIC_SLOTS; i++) vic_map_set_configured(i, true);
}
void tearDown(void) {}

static vic_record_t bmv_rec(void)
{
    vic_record_t r;
    memset(&r, 0, sizeof r);
    r.type = VIC_REC_BATTERY_MONITOR;
    r.model_id = 0xA381;
    r.u.bmv.ttg_s = 7200;
    r.u.bmv.voltage_v = 13.25;
    r.u.bmv.alarm = VIC_ALARM_LOW_SOC | VIC_ALARM_LOW_TEMP;
    r.u.bmv.aux_mode = VIC_AUX_STARTER_VOLTAGE;
    r.u.bmv.starter_v = 12.6;
    r.u.bmv.midpoint_v = NAN;
    r.u.bmv.temperature_k = NAN;
    r.u.bmv.current_a = -3.5;
    r.u.bmv.consumed_ah = -42.5;
    r.u.bmv.soc_pct = 87.5;
    return r;
}

static void expect(nd_field_t f, double v, nd_src_t src)
{
    nd_value_t x;
    TEST_ASSERT_TRUE(bd_get(f, &x));
    TEST_ASSERT_EQUAL_DOUBLE(v, x.v);
    TEST_ASSERT_EQUAL_UINT16(src, x.src);
}

static void test_bmv_all_fields(void)
{
    vic_record_t r = bmv_rec();
    TEST_ASSERT_EQUAL(ND_OK, vic_map_record(0, &r, -70, 1000));
    nd_src_t s = ND_SRC_BLE(0);
    expect(ND_F_HOUSE_V, 13.25, s);
    expect(ND_F_HOUSE_I, -3.5, s);
    expect(ND_F_HOUSE_SOC, 0.875, s);
    expect(ND_F_HOUSE_CONSUMED_AH, -42.5, s);
    expect(ND_F_HOUSE_TTG, 7200, s);
    expect(ND_F_HOUSE_ALARM, (double)(VIC_ALARM_LOW_SOC | VIC_ALARM_LOW_TEMP), s);
    expect(ND_F_STARTER_V, 12.6, s);
}

static void test_bmv_aux_modes_no_starter(void)
{
    vic_aux_mode_t modes[] = { VIC_AUX_MIDPOINT_VOLTAGE, VIC_AUX_TEMPERATURE, VIC_AUX_NONE };
    for (unsigned i = 0; i < 3; i++) {
        bd_init();
        vic_record_t r = bmv_rec();
        r.u.bmv.aux_mode = modes[i];
        r.u.bmv.starter_v = 12.6;   /* must be ignored unless starter mode */
        TEST_ASSERT_EQUAL(ND_OK, vic_map_record(0, &r, -70, 1000));
        nd_value_t x;
        TEST_ASSERT_FALSE(bd_get(ND_F_STARTER_V, &x));
        TEST_ASSERT_TRUE(bd_get(ND_F_HOUSE_V, &x));
    }
}

static void test_bmv_starter_nan_and_negative(void)
{
    vic_record_t r = bmv_rec();
    r.u.bmv.starter_v = NAN;
    vic_map_record(0, &r, -70, 1000);
    nd_value_t x;
    TEST_ASSERT_FALSE(bd_get(ND_F_STARTER_V, &x));
    r.u.bmv.starter_v = -0.3;       /* negative is a valid reading */
    vic_map_record(0, &r, -70, 2000);
    expect(ND_F_STARTER_V, -0.3, ND_SRC_BLE(0));
}

static void test_nan_not_written_keeps_old_value(void)
{
    vic_record_t r = bmv_rec();
    vic_map_record(0, &r, -70, 1000);
    r.u.bmv.ttg_s = NAN;            /* infinite / n/a */
    r.u.bmv.voltage_v = 13.0;
    vic_map_record(0, &r, -70, 2000);
    nd_value_t x;
    TEST_ASSERT_TRUE(bd_get(ND_F_HOUSE_TTG, &x));
    TEST_ASSERT_EQUAL_DOUBLE(7200, x.v);
    TEST_ASSERT_EQUAL_UINT64(1000, x.t);     /* not refreshed: will go stale */
    TEST_ASSERT_TRUE(bd_get(ND_F_HOUSE_V, &x));
    TEST_ASSERT_EQUAL_UINT64(2000, x.t);
}

static void test_never_written_when_nan(void)
{
    vic_record_t r = bmv_rec();
    r.u.bmv.ttg_s = NAN;
    r.u.bmv.consumed_ah = NAN;
    r.u.bmv.soc_pct = NAN;
    vic_map_record(0, &r, -70, 1000);
    nd_value_t x;
    TEST_ASSERT_FALSE(bd_get(ND_F_HOUSE_TTG, &x));
    TEST_ASSERT_FALSE(bd_get(ND_F_HOUSE_CONSUMED_AH, &x));
    TEST_ASSERT_FALSE(bd_get(ND_F_HOUSE_SOC, &x));
}

static void test_soc_fraction_edges(void)
{
    vic_record_t r = bmv_rec();
    r.u.bmv.soc_pct = 0;
    vic_map_record(0, &r, -70, 1000);
    expect(ND_F_HOUSE_SOC, 0.0, ND_SRC_BLE(0));
    bd_init();
    r.u.bmv.soc_pct = 100;
    vic_map_record(0, &r, -70, 1000);
    expect(ND_F_HOUSE_SOC, 1.0, ND_SRC_BLE(0));
}

static void test_orion_all_fields(void)
{
    vic_record_t r;
    memset(&r, 0, sizeof r);
    r.type = VIC_REC_ORION_XS;
    r.u.orion.state = VIC_STATE_BULK;
    r.u.orion.error = 0;
    r.u.orion.input_v = 13.8;
    r.u.orion.input_a = 20.5;
    r.u.orion.output_v = 14.2;
    r.u.orion.output_a = 18.25;
    r.u.orion.off_reason = VIC_OFF_ENGINE_SHUTDOWN | VIC_OFF_SWITCH;
    TEST_ASSERT_EQUAL(ND_OK, vic_map_record(1, &r, -60, 1000));
    nd_src_t s = ND_SRC_BLE(1);
    expect(ND_F_ORION_STATE, VIC_STATE_BULK, s);
    expect(ND_F_ORION_ERROR, 0, s);
    expect(ND_F_ORION_OFF_REASON, 0x82, s);
    expect(ND_F_ORION_IN_V, 13.8, s);
    expect(ND_F_ORION_IN_I, 20.5, s);
    expect(ND_F_ORION_OUT_V, 14.2, s);
    expect(ND_F_ORION_OUT_I, 18.25, s);
}

static void test_orion_na_state_error_and_values(void)
{
    vic_record_t r;
    memset(&r, 0, sizeof r);
    r.type = VIC_REC_ORION_XS;
    r.u.orion.state = VIC_U8_NA;
    r.u.orion.error = VIC_U8_NA;
    r.u.orion.input_v = NAN; r.u.orion.input_a = NAN;
    r.u.orion.output_v = NAN; r.u.orion.output_a = NAN;
    vic_map_record(1, &r, -60, 1000);
    nd_value_t x;
    TEST_ASSERT_FALSE(bd_get(ND_F_ORION_STATE, &x));
    TEST_ASSERT_FALSE(bd_get(ND_F_ORION_ERROR, &x));
    TEST_ASSERT_FALSE(bd_get(ND_F_ORION_IN_V, &x));
    TEST_ASSERT_FALSE(bd_get(ND_F_ORION_OUT_I, &x));
    TEST_ASSERT_TRUE(bd_get(ND_F_ORION_OFF_REASON, &x));
}

static void test_charger_all_fields_output1_only(void)
{
    vic_record_t r;
    memset(&r, 0, sizeof r);
    r.type = VIC_REC_AC_CHARGER;
    r.u.charger.state = VIC_STATE_FLOAT;
    r.u.charger.error = 2;
    r.u.charger.batt_v[0] = 13.6; r.u.charger.batt_v[1] = 9; r.u.charger.batt_v[2] = 9;
    r.u.charger.batt_a[0] = 7.5;  r.u.charger.batt_a[1] = 9; r.u.charger.batt_a[2] = 9;
    r.u.charger.temperature_k = 300.15;
    r.u.charger.ac_a = 1.2;
    TEST_ASSERT_EQUAL(ND_OK, vic_map_record(2, &r, -80, 1000));
    nd_src_t s = ND_SRC_BLE(2);
    expect(ND_F_CHG_STATE, VIC_STATE_FLOAT, s);
    expect(ND_F_CHG_ERROR, 2, s);
    expect(ND_F_CHG_V, 13.6, s);
    expect(ND_F_CHG_I, 7.5, s);
    expect(ND_F_CHG_TEMP, 300.15, s);
    expect(ND_F_CHG_AC_I, 1.2, s);
}

static void test_charger_nan_temp_not_written(void)
{
    vic_record_t r;
    memset(&r, 0, sizeof r);
    r.type = VIC_REC_AC_CHARGER;
    r.u.charger.state = VIC_STATE_BULK;
    r.u.charger.batt_v[0] = 13.0; r.u.charger.batt_a[0] = 1;
    r.u.charger.temperature_k = NAN;
    r.u.charger.ac_a = NAN;
    vic_map_record(2, &r, -80, 1000);
    nd_value_t x;
    TEST_ASSERT_FALSE(bd_get(ND_F_CHG_TEMP, &x));
    TEST_ASSERT_FALSE(bd_get(ND_F_CHG_AC_I, &x));
    TEST_ASSERT_TRUE(bd_get(ND_F_CHG_V, &x));
}

static void test_type_mismatch_rejected(void)
{
    vic_record_t r = bmv_rec();
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, vic_map_record(1, &r, -70, 1000));
    nd_value_t x;
    TEST_ASSERT_FALSE(bd_get(ND_F_HOUSE_V, &x));
    vic_slot_status_t st;
    TEST_ASSERT_TRUE(vic_map_get_status(1, &st, 1000));
    TEST_ASSERT_EQUAL(VIC_ERR_TYPE, st.last_err);
    TEST_ASSERT_EQUAL_UINT64(0, st.last_ok);
    TEST_ASSERT_EQUAL(ND_ERR_ARG, vic_map_record(3, &r, -70, 1000));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, vic_map_record(0, NULL, -70, 1000));
}

static void test_status_updates_and_errors(void)
{
    vic_slot_status_t st;
    TEST_ASSERT_TRUE(vic_map_get_status(0, &st, 0));
    TEST_ASSERT_TRUE(st.configured);
    TEST_ASSERT_FALSE(st.seen);

    vic_map_note_error(0, ND_ERR_STATE, -75, 500);
    vic_map_get_status(0, &st, 500);
    TEST_ASSERT_TRUE(st.seen);
    TEST_ASSERT_EQUAL(VIC_ERR_WRONG_KEY, st.last_err);
    TEST_ASSERT_EQUAL_INT8(-75, st.rssi);
    TEST_ASSERT_EQUAL_UINT64(500, st.last_seen);
    TEST_ASSERT_EQUAL_UINT64(0, st.last_ok);

    vic_map_note_error(0, ND_ERR_FORMAT, -76, 600);
    vic_map_get_status(0, &st, 600);
    TEST_ASSERT_EQUAL(VIC_ERR_FORMAT, st.last_err);

    vic_record_t r = bmv_rec();
    vic_map_record(0, &r, -65, 2000);
    vic_map_get_status(0, &st, 2000);
    TEST_ASSERT_EQUAL(VIC_ERR_NONE, st.last_err);
    TEST_ASSERT_EQUAL_INT8(-65, st.rssi);
    TEST_ASSERT_EQUAL_UINT64(2000, st.last_ok);
    TEST_ASSERT_EQUAL_UINT16(0xA381, st.model_id);

    /* other slots untouched */
    vic_map_get_status(1, &st, 2000);
    TEST_ASSERT_FALSE(st.seen);

    /* reconfigure resets status */
    vic_map_set_configured(0, true);          /* no change: keeps status */
    vic_map_get_status(0, &st, 2000);
    TEST_ASSERT_TRUE(st.seen);
    vic_map_set_configured(0, false);
    vic_map_get_status(0, &st, 2000);
    TEST_ASSERT_FALSE(st.configured);
    TEST_ASSERT_FALSE(st.seen);
}

static void test_rssi_clamped(void)
{
    vic_slot_status_t st;
    vic_map_note_error(0, ND_ERR_FORMAT, -300, 10);
    vic_map_get_status(0, &st, 10);
    TEST_ASSERT_EQUAL_INT8(-127, st.rssi);
}

static void test_rate(void)
{
    vic_record_t r = bmv_rec();
    vic_slot_status_t st;
    /* one advert per second for 30 s: first-window extrapolation ~60/min */
    for (int i = 0; i < 30; i++) vic_map_record(0, &r, -70, 1000 + (nd_time_ms_t)i * 1000);
    vic_map_get_status(0, &st, 30000 + 999);
    TEST_ASSERT_UINT16_WITHIN(3, 60, st.adverts_per_min);

    /* 60 more: window rolled, still ~60/min */
    for (int i = 30; i < 100; i++) vic_map_record(0, &r, -70, 1000 + (nd_time_ms_t)i * 1000);
    vic_map_get_status(0, &st, 1000 + 100u * 1000);
    TEST_ASSERT_UINT16_WITHIN(4, 60, st.adverts_per_min);

    /* silence for more than two windows */
    vic_map_get_status(0, &st, 1000 + 100u * 1000 + 130000);
    TEST_ASSERT_EQUAL_UINT16(0, st.adverts_per_min);
}

static const uint8_t MAC_A[6] = {0xE7, 0x12, 0x34, 0x56, 0x78, 0x9A};
static const uint8_t MAC_B[6] = {0xE7, 0x12, 0x34, 0x56, 0x78, 0x9B};

static void test_unconf_dedupe_and_order(void)
{
    TEST_ASSERT_EQUAL(0, vic_map_unconf_count());
    vic_map_note_unconfigured(MAC_A, 0xA381, 0x02, -80, 100);
    vic_map_note_unconfigured(MAC_B, 0xA3F0, 0x0F, -70, 200);
    vic_map_note_unconfigured(MAC_A, 0xA381, 0x02, -60, 300);   /* dedupe, update */
    TEST_ASSERT_EQUAL(2, vic_map_unconf_count());
    vic_unconf_t u;
    TEST_ASSERT_TRUE(vic_map_unconf_get(0, &u));
    TEST_ASSERT_EQUAL_MEMORY(MAC_A, u.mac, 6);
    TEST_ASSERT_EQUAL_INT8(-60, u.rssi);
    TEST_ASSERT_EQUAL_UINT64(300, u.last_seen);
    TEST_ASSERT_EQUAL_UINT16(0xA381, u.model_id);
    TEST_ASSERT_EQUAL_UINT8(0x02, u.rec_type);
    TEST_ASSERT_TRUE(vic_map_unconf_get(1, &u));
    TEST_ASSERT_EQUAL_MEMORY(MAC_B, u.mac, 6);
    TEST_ASSERT_EQUAL_UINT8(0x0F, u.rec_type);
    TEST_ASSERT_FALSE(vic_map_unconf_get(2, &u));
    TEST_ASSERT_FALSE(vic_map_unconf_get(-1, &u));
    vic_map_unconf_clear();
    TEST_ASSERT_EQUAL(0, vic_map_unconf_count());
}

static void test_unconf_capacity_evicts_oldest(void)
{
    uint8_t mac[6] = {1, 2, 3, 4, 5, 0};
    for (int i = 0; i < VIC_UNCONF_MAX; i++) {
        mac[5] = (uint8_t)i;
        vic_map_note_unconfigured(mac, 1, 2, -70, 1000 + (nd_time_ms_t)i * 10);
    }
    TEST_ASSERT_EQUAL(VIC_UNCONF_MAX, vic_map_unconf_count());
    /* refresh device 0 so device 1 becomes the oldest */
    mac[5] = 0;
    vic_map_note_unconfigured(mac, 1, 2, -70, 5000);
    TEST_ASSERT_EQUAL(VIC_UNCONF_MAX, vic_map_unconf_count());
    mac[5] = 99;
    vic_map_note_unconfigured(mac, 1, 2, -70, 6000);
    TEST_ASSERT_EQUAL(VIC_UNCONF_MAX, vic_map_unconf_count());

    bool has1 = false, has0 = false, has99 = false;
    for (int i = 0; i < VIC_UNCONF_MAX; i++) {
        vic_unconf_t u;
        TEST_ASSERT_TRUE(vic_map_unconf_get(i, &u));
        if (u.mac[5] == 1) has1 = true;
        if (u.mac[5] == 0) has0 = true;
        if (u.mac[5] == 99) has99 = true;
        if (i == 0) TEST_ASSERT_EQUAL_UINT8(99, u.mac[5]);   /* newest first */
    }
    TEST_ASSERT_FALSE(has1);
    TEST_ASSERT_TRUE(has0);
    TEST_ASSERT_TRUE(has99);
}

static void test_peek_adv(void)
{
    uint8_t m[12] = {0xE1, 0x02, 0x10, 0x00, 0x81, 0xA3, 0x02, 0x11, 0x22, 0xAB, 0, 0};
    uint16_t model = 0;
    uint8_t rt = 0;
    TEST_ASSERT_TRUE(vic_peek_adv(m, sizeof m, &model, &rt));
    TEST_ASSERT_EQUAL_UINT16(0xA381, model);
    TEST_ASSERT_EQUAL_UINT8(0x02, rt);
    TEST_ASSERT_FALSE(vic_peek_adv(m, 9, &model, &rt));
    m[1] = 0x03;
    TEST_ASSERT_FALSE(vic_peek_adv(m, sizeof m, &model, &rt));
    m[1] = 0x02; m[2] = 0x01;
    TEST_ASSERT_FALSE(vic_peek_adv(m, sizeof m, &model, &rt));
    TEST_ASSERT_FALSE(vic_peek_adv(NULL, 12, &model, &rt));
}

static void test_slot_rec_types(void)
{
    TEST_ASSERT_EQUAL_UINT8(0x02, vic_slot_rec_type(0));
    TEST_ASSERT_EQUAL_UINT8(0x0F, vic_slot_rec_type(1));
    TEST_ASSERT_EQUAL_UINT8(0x08, vic_slot_rec_type(2));
    TEST_ASSERT_EQUAL_UINT8(0, vic_slot_rec_type(3));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_bmv_all_fields);
    RUN_TEST(test_bmv_aux_modes_no_starter);
    RUN_TEST(test_bmv_starter_nan_and_negative);
    RUN_TEST(test_nan_not_written_keeps_old_value);
    RUN_TEST(test_never_written_when_nan);
    RUN_TEST(test_soc_fraction_edges);
    RUN_TEST(test_orion_all_fields);
    RUN_TEST(test_orion_na_state_error_and_values);
    RUN_TEST(test_charger_all_fields_output1_only);
    RUN_TEST(test_charger_nan_temp_not_written);
    RUN_TEST(test_type_mismatch_rejected);
    RUN_TEST(test_status_updates_and_errors);
    RUN_TEST(test_rssi_clamped);
    RUN_TEST(test_rate);
    RUN_TEST(test_unconf_dedupe_and_order);
    RUN_TEST(test_unconf_capacity_evicts_oldest);
    RUN_TEST(test_peek_adv);
    RUN_TEST(test_slot_rec_types);
    return UNITY_END();
}
