#include "unity.h"
#include "mon.h"
#include <string.h>

static mon_t m;
static bd_snapshot_t snap;
static bool live[ND_F_COUNT];
static uint32_t frames;
static nd_time_ms_t T;           /* current time, ms */

static void set(nd_field_t f, double v) { snap.f[f].v = v; live[f] = true; }
static void drop(nd_field_t f) { live[f] = false; }   /* stops refreshing: goes stale */

/* One 1 Hz step: refresh live fields, bump the frame counter, run the monitor. */
static void tick(void)
{
    T += 1000;
    for (int f = 0; f < ND_F_COUNT; f++) {
        if (live[f]) snap.f[f].t = T;
    }
    frames++;
    mon_step(&m, &snap, frames, T);
}
static void run(int n) { while (n-- > 0) tick(); }

static bool active(nd_alarm_id_t id, uint32_t key)
{
    alm_info_t i;
    return alm_find(id, key, &i) && i.active;
}

void setUp(void)
{
    memset(&snap, 0, sizeof snap);
    memset(live, 0, sizeof live);
    frames = 0;
    T = 100000;
    alm_init(NULL);
    mon_init(&m, NULL);
    mon_config_t c; mon_config_default(&c);
    c.n2k_en = false;            /* most tests do not care */
    mon_set_config(&m, &c, T);
    alm_set_enabled(ND_ALARM_DEEP_WATER, true, T);
}
void tearDown(void) {}

void test_defaults(void)
{
    mon_config_t c; mon_config_default(&c);
    TEST_ASSERT_EQUAL_DOUBLE(2.5, c.shallow_m);
    TEST_ASSERT_EQUAL_DOUBLE(0.3, c.depth_hyst_m);
    TEST_ASSERT_FALSE(c.deep_en);
    TEST_ASSERT_EQUAL_DOUBLE(0.20, c.soc_low);
    TEST_ASSERT_EQUAL_DOUBLE(12.8, c.v_low);
    TEST_ASSERT_EQUAL_DOUBLE(14.6, c.v_high);
    TEST_ASSERT_EQUAL_DOUBLE(12.2, c.starter_v_low);
}

void test_shallow_debounce_and_hysteresis(void)
{
    set(ND_F_DEPTH_KEEL, 5.0);
    set(ND_F_DEPTH_TRANSDUCER, 7.0);
    run(3);
    TEST_ASSERT_FALSE(active(ND_ALARM_SHALLOW_WATER, 0));

    set(ND_F_DEPTH_KEEL, 2.0);
    run(4);                                           /* 4 s bad: not yet */
    TEST_ASSERT_FALSE(active(ND_ALARM_SHALLOW_WATER, 0));
    run(2);                                           /* >= 5 s */
    TEST_ASSERT_TRUE(active(ND_ALARM_SHALLOW_WATER, 0));
    alm_info_t i; alm_find(ND_ALARM_SHALLOW_WATER, 0, &i);
    TEST_ASSERT_EQUAL(ALM_PRIO_HIGH, i.prio);

    set(ND_F_DEPTH_KEEL, 2.6);                        /* above limit, inside hysteresis band */
    run(20);
    TEST_ASSERT_TRUE(active(ND_ALARM_SHALLOW_WATER, 0));

    set(ND_F_DEPTH_KEEL, 2.9);                        /* above 2.5 + 0.3 */
    run(4);
    TEST_ASSERT_TRUE(active(ND_ALARM_SHALLOW_WATER, 0));   /* clear is debounced too */
    run(2);
    TEST_ASSERT_FALSE(active(ND_ALARM_SHALLOW_WATER, 0));
}

void test_single_bad_sample_does_not_alarm(void)
{
    set(ND_F_DEPTH_KEEL, 5.0);
    run(2);
    set(ND_F_DEPTH_KEEL, 0.5);
    tick();
    set(ND_F_DEPTH_KEEL, 5.0);
    run(10);
    TEST_ASSERT_FALSE(active(ND_ALARM_SHALLOW_WATER, 0));
    TEST_ASSERT_EQUAL_INT(0, alm_dropped_count());
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(0, c.total);
}

void test_shallow_band_interrupts_streak(void)
{
    set(ND_F_DEPTH_KEEL, 2.0);
    run(3);
    set(ND_F_DEPTH_KEEL, 5.0);        /* good sample resets the bad streak */
    tick();
    set(ND_F_DEPTH_KEEL, 2.0);
    run(4);
    TEST_ASSERT_FALSE(active(ND_ALARM_SHALLOW_WATER, 0));
    run(2);
    TEST_ASSERT_TRUE(active(ND_ALARM_SHALLOW_WATER, 0));
}

void test_draft_not_set_no_shallow_alarm(void)
{
    /* Transducer depth only, 0.5 m: must NOT raise SHALLOW. DATA_MISSING(DEPTH_KEEL) instead. */
    set(ND_F_DEPTH_TRANSDUCER, 0.5);
    run(4);
    TEST_ASSERT_FALSE(active(ND_ALARM_DATA_MISSING, ND_F_DEPTH_KEEL));
    run(3);
    TEST_ASSERT_FALSE(active(ND_ALARM_SHALLOW_WATER, 0));
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_DATA_MISSING, ND_F_DEPTH_KEEL, &i));
    TEST_ASSERT_EQUAL(ALM_PRIO_LOW, i.prio);
    TEST_ASSERT_EQUAL_STRING("Set boat draft for the shallow alarm", i.text);

    /* Draft gets set: keel depth appears, hint clears. */
    set(ND_F_DEPTH_KEEL, 5.0);
    run(6);
    TEST_ASSERT_FALSE(active(ND_ALARM_DATA_MISSING, ND_F_DEPTH_KEEL));
    TEST_ASSERT_FALSE(active(ND_ALARM_SHALLOW_WATER, 0));
}

void test_no_depth_at_all_no_alarm(void)
{
    run(20);
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(0, c.total);
}

void test_shallow_disabled_by_config(void)
{
    set(ND_F_DEPTH_KEEL, 1.0);
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_SHALLOW_WATER, 0));
    mon_config_t c = m.cfg; c.shallow_en = false;
    mon_set_config(&m, &c, T);
    alm_counts_t n; alm_counts(&n);
    TEST_ASSERT_FALSE(active(ND_ALARM_SHALLOW_WATER, 0));
    run(10);
    TEST_ASSERT_FALSE(mon_rule_active(&m, MON_R_SHALLOW));
}

void test_deep_water_default_off_then_on(void)
{
    set(ND_F_DEPTH_KEEL, 40.0);
    run(10);
    TEST_ASSERT_FALSE(active(ND_ALARM_DEEP_WATER, 0));

    mon_config_t c = m.cfg; c.deep_en = true; c.deep_m = 30.0;
    mon_set_config(&m, &c, T);
    run(4);
    TEST_ASSERT_FALSE(active(ND_ALARM_DEEP_WATER, 0));
    run(2);
    TEST_ASSERT_TRUE(active(ND_ALARM_DEEP_WATER, 0));
    set(ND_F_DEPTH_KEEL, 29.9);                       /* in band (30 - 0.3 .. 30) */
    run(15);
    TEST_ASSERT_TRUE(active(ND_ALARM_DEEP_WATER, 0));
    set(ND_F_DEPTH_KEEL, 25.0);
    run(7);
    TEST_ASSERT_FALSE(active(ND_ALARM_DEEP_WATER, 0));
}

void test_battery_soc(void)
{
    set(ND_F_HOUSE_SOC, 0.15);
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_BATT_SOC_LOW, 0));
    set(ND_F_HOUSE_SOC, 0.21);                        /* inside hysteresis (0.20..0.22) */
    run(10);
    TEST_ASSERT_TRUE(active(ND_ALARM_BATT_SOC_LOW, 0));
    set(ND_F_HOUSE_SOC, 0.30);
    run(7);
    TEST_ASSERT_FALSE(active(ND_ALARM_BATT_SOC_LOW, 0));
}

void test_battery_voltage_low_high(void)
{
    set(ND_F_HOUSE_V, 12.5);
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_BATT_VOLT_LOW, 0));
    TEST_ASSERT_FALSE(active(ND_ALARM_BATT_VOLT_HIGH, 0));
    set(ND_F_HOUSE_V, 12.85);                         /* in band */
    run(10);
    TEST_ASSERT_TRUE(active(ND_ALARM_BATT_VOLT_LOW, 0));
    set(ND_F_HOUSE_V, 13.3);
    run(7);
    TEST_ASSERT_FALSE(active(ND_ALARM_BATT_VOLT_LOW, 0));

    set(ND_F_HOUSE_V, 14.9);
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_BATT_VOLT_HIGH, 0));
    set(ND_F_HOUSE_V, 14.55);                         /* in band */
    run(10);
    TEST_ASSERT_TRUE(active(ND_ALARM_BATT_VOLT_HIGH, 0));
    set(ND_F_HOUSE_V, 13.3);
    run(7);
    TEST_ASSERT_FALSE(active(ND_ALARM_BATT_VOLT_HIGH, 0));
}

void test_stale_battery_data_no_alarm_and_clears(void)
{
    set(ND_F_HOUSE_V, 12.0);
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_BATT_VOLT_LOW, 0));
    drop(ND_F_HOUSE_V);                               /* goes stale after 60 s, then counts as OK */
    run(70);
    TEST_ASSERT_FALSE(active(ND_ALARM_BATT_VOLT_LOW, 0));
}

void test_starter_only_with_engine_not_on(void)
{
    set(ND_F_STARTER_V, 11.8);
    set(ND_F_ENGINE_STATE, ND_ENGINE_ON);
    run(10);
    TEST_ASSERT_FALSE(active(ND_ALARM_STARTER_BATT_LOW, 0));

    set(ND_F_ENGINE_STATE, ND_ENGINE_OFF);
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_STARTER_BATT_LOW, 0));

    set(ND_F_ENGINE_STATE, ND_ENGINE_ON);             /* engine starts: condition ends */
    run(7);
    TEST_ASSERT_FALSE(active(ND_ALARM_STARTER_BATT_LOW, 0));
}

void test_starter_engine_unknown_counts_as_not_on(void)
{
    set(ND_F_STARTER_V, 11.8);                        /* engine field never set */
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_STARTER_BATT_LOW, 0));
}

void test_starter_hysteresis(void)
{
    set(ND_F_ENGINE_STATE, ND_ENGINE_OFF);
    set(ND_F_STARTER_V, 12.0);
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_STARTER_BATT_LOW, 0));
    set(ND_F_STARTER_V, 12.25);                       /* 12.2 .. 12.3 band */
    run(10);
    TEST_ASSERT_TRUE(active(ND_ALARM_STARTER_BATT_LOW, 0));
    set(ND_F_STARTER_V, 12.6);
    run(7);
    TEST_ASSERT_FALSE(active(ND_ALARM_STARTER_BATT_LOW, 0));
}

void test_victron_error_keys(void)
{
    set(ND_F_ORION_ERROR, 0);
    set(ND_F_CHG_ERROR, 0);
    run(10);
    TEST_ASSERT_FALSE(active(ND_ALARM_VICTRON_ERROR, MON_VIC_KEY_ORION));

    set(ND_F_ORION_ERROR, 6);
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_VICTRON_ERROR, MON_VIC_KEY_ORION));
    TEST_ASSERT_FALSE(active(ND_ALARM_VICTRON_ERROR, MON_VIC_KEY_IP22));

    set(ND_F_CHG_ERROR, 17);
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_VICTRON_ERROR, MON_VIC_KEY_IP22));
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_VICTRON_ERROR, MON_VIC_KEY_IP22, &i));
    TEST_ASSERT_EQUAL(ALM_PRIO_MEDIUM, i.prio);

    set(ND_F_ORION_ERROR, 0);
    run(7);
    TEST_ASSERT_FALSE(active(ND_ALARM_VICTRON_ERROR, MON_VIC_KEY_ORION));
    TEST_ASSERT_TRUE(active(ND_ALARM_VICTRON_ERROR, MON_VIC_KEY_IP22));
}

void test_victron_error_stale_is_ignored(void)
{
    set(ND_F_ORION_ERROR, 6);
    drop(ND_F_ORION_ERROR);                           /* stale after 60 s */
    snap.f[ND_F_ORION_ERROR].t = T;
    run(90);
    TEST_ASSERT_FALSE(active(ND_ALARM_VICTRON_ERROR, MON_VIC_KEY_ORION));
}

void test_n2k_bus_silent(void)
{
    mon_config_t c = m.cfg; c.n2k_en = true; c.n2k_silent_s = 5.0;
    mon_set_config(&m, &c, T);
    mon_init(&m, &c);
    /* frames keep counting: no alarm */
    run(10);
    TEST_ASSERT_FALSE(active(ND_ALARM_N2K_BUS_SILENT, 0));

    /* the counter stops */
    uint32_t frozen = frames;
    for (int i = 0; i < 4; i++) { T += 1000; mon_step(&m, &snap, frozen, T); }
    TEST_ASSERT_FALSE(active(ND_ALARM_N2K_BUS_SILENT, 0));   /* 4 s */
    T += 1000; mon_step(&m, &snap, frozen, T);                /* 5 s */
    TEST_ASSERT_TRUE(active(ND_ALARM_N2K_BUS_SILENT, 0));
    alm_info_t i;
    alm_find(ND_ALARM_N2K_BUS_SILENT, 0, &i);
    TEST_ASSERT_EQUAL(ALM_PRIO_MEDIUM, i.prio);

    /* frames return */
    frames = frozen;
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_N2K_BUS_SILENT, 0));
}

void test_data_missing_only_while_underway(void)
{
    set(ND_F_HDG_MAG, 1.0);
    set(ND_F_STW, 3.0);
    set(ND_F_AWA, 0.5);
    set(ND_F_DEPTH_TRANSDUCER, 8.0);
    set(ND_F_DEPTH_KEEL, 6.0);
    set(ND_F_BEST_SOG, 3.0);
    run(3);

    drop(ND_F_AWA);                                   /* wind goes stale after 5 s */
    run(8);
    TEST_ASSERT_FALSE(active(ND_ALARM_DATA_MISSING, ND_F_AWA));   /* 3 s stale: debouncing */
    run(8);
    TEST_ASSERT_TRUE(active(ND_ALARM_DATA_MISSING, ND_F_AWA));
    alm_info_t i;
    alm_find(ND_ALARM_DATA_MISSING, ND_F_AWA, &i);
    TEST_ASSERT_EQUAL(ALM_PRIO_LOW, i.prio);
    TEST_ASSERT_FALSE(active(ND_ALARM_DATA_MISSING, ND_F_HDG_MAG));

    set(ND_F_AWA, 0.5);                               /* data back */
    run(7);
    TEST_ASSERT_FALSE(active(ND_ALARM_DATA_MISSING, ND_F_AWA));
}

void test_data_missing_not_when_at_anchor(void)
{
    set(ND_F_HDG_MAG, 1.0);
    set(ND_F_BEST_SOG, 0.0);
    run(3);
    drop(ND_F_HDG_MAG);
    run(30);
    TEST_ASSERT_FALSE(active(ND_ALARM_DATA_MISSING, ND_F_HDG_MAG));
    set(ND_F_BEST_SOG, 3.0);                          /* underway now */
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_DATA_MISSING, ND_F_HDG_MAG));
}

void test_data_missing_no_instrument_no_alarm(void)
{
    set(ND_F_BEST_SOG, 3.0);                          /* underway, but no wind/STW/heading ever seen */
    run(30);
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(0, c.total);
}

void test_all_rules_clear_when_disabled_via_alarm_enable(void)
{
    set(ND_F_HOUSE_SOC, 0.1);
    run(7);
    TEST_ASSERT_TRUE(active(ND_ALARM_BATT_SOC_LOW, 0));
    alm_set_enabled(ND_ALARM_BATT_SOC_LOW, false, T);
    TEST_ASSERT_FALSE(active(ND_ALARM_BATT_SOC_LOW, 0));
    run(5);                                           /* raise refused (disabled), no crash */
    TEST_ASSERT_FALSE(active(ND_ALARM_BATT_SOC_LOW, 0));
}

static void test_ais_unreliable_on_large_ep_uncertainty(void)
{
    set(ND_F_INTEGRITY_STATE, ND_INTEGRITY_TRUSTED);
    set(ND_F_EP_RADIUS, 2000.0);                      /* large r but GNSS trusted: no alarm */
    run(10);
    TEST_ASSERT_FALSE(active(ND_ALARM_AIS_UNRELIABLE, 0));
    set(ND_F_INTEGRITY_STATE, ND_INTEGRITY_REJECTED);
    set(ND_F_EP_RADIUS, 600.0);                       /* EP mode, r < 0.5 NM: fine */
    run(10);
    TEST_ASSERT_FALSE(active(ND_ALARM_AIS_UNRELIABLE, 0));
    set(ND_F_EP_RADIUS, 1000.0);                      /* > 0.5 NM: raised after debounce */
    run(3);
    TEST_ASSERT_FALSE(active(ND_ALARM_AIS_UNRELIABLE, 0));
    run(5);
    TEST_ASSERT_TRUE(active(ND_ALARM_AIS_UNRELIABLE, 0));
    set(ND_F_EP_RADIUS, 880.0);                       /* inside hysteresis band: stays */
    run(10);
    TEST_ASSERT_TRUE(active(ND_ALARM_AIS_UNRELIABLE, 0));
    set(ND_F_INTEGRITY_STATE, ND_INTEGRITY_TRUSTED);  /* GNSS back: clears */
    run(10);
    TEST_ASSERT_FALSE(active(ND_ALARM_AIS_UNRELIABLE, 0));
    set(ND_F_INTEGRITY_STATE, ND_INTEGRITY_EP_INVALID);   /* no position at all */
    run(10);
    TEST_ASSERT_TRUE(active(ND_ALARM_AIS_UNRELIABLE, 0));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_defaults);
    RUN_TEST(test_shallow_debounce_and_hysteresis);
    RUN_TEST(test_single_bad_sample_does_not_alarm);
    RUN_TEST(test_shallow_band_interrupts_streak);
    RUN_TEST(test_draft_not_set_no_shallow_alarm);
    RUN_TEST(test_no_depth_at_all_no_alarm);
    RUN_TEST(test_shallow_disabled_by_config);
    RUN_TEST(test_deep_water_default_off_then_on);
    RUN_TEST(test_battery_soc);
    RUN_TEST(test_battery_voltage_low_high);
    RUN_TEST(test_stale_battery_data_no_alarm_and_clears);
    RUN_TEST(test_starter_only_with_engine_not_on);
    RUN_TEST(test_starter_engine_unknown_counts_as_not_on);
    RUN_TEST(test_starter_hysteresis);
    RUN_TEST(test_victron_error_keys);
    RUN_TEST(test_victron_error_stale_is_ignored);
    RUN_TEST(test_n2k_bus_silent);
    RUN_TEST(test_data_missing_only_while_underway);
    RUN_TEST(test_data_missing_not_when_at_anchor);
    RUN_TEST(test_data_missing_no_instrument_no_alarm);
    RUN_TEST(test_all_rules_clear_when_disabled_via_alarm_enable);
    RUN_TEST(test_ais_unreliable_on_large_ep_uncertainty);
    return UNITY_END();
}
