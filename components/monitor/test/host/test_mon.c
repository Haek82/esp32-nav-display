#include "unity.h"
#include "mon.h"
#include <string.h>

static mon_t m;
static bd_snapshot_t snap;
static bool live[ND_F_COUNT];
static uint32_t frames;
static nd_time_ms_t T;           /* current time, ms */
static mon_ruu_tag_t tg[MON_RUU_SLOTS];
static bool heard[MON_RUU_SLOTS];  /* an advert arrives every tick */
#define DEG "\xC2\xB0" "C"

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
    for (int i = 0; i < MON_RUU_SLOTS; i++) {
        if (tg[i].used && heard[i]) tg[i].last_seen = T;
    }
    mon_ruu_step(&m, tg, MON_RUU_SLOTS, T);
}
static void run(int n) { while (n-- > 0) tick(); }

static bool active(nd_alarm_id_t id, uint32_t key)
{
    alm_info_t i;
    return alm_find(id, key, &i) && i.active;
}

/* A tag in slot i: fresh values (20 degC, 50 %, 2.9 V), no limits set, heard every tick. */
static void tag_add(int i, const char *name)
{
    mon_ruu_tag_t *t = &tg[i];
    memset(t, 0, sizeof *t);
    t->used = true;
    t->mac[5] = (uint8_t)i;
    strncpy(t->name, name, sizeof t->name - 1);
    t->fresh_temp = true; t->temp_c = 20.0;
    t->fresh_rh = true;   t->rh_pct = 50.0;
    t->fresh_batt = true; t->batt_v = 2.9;
    heard[i] = true;
}

void setUp(void)
{
    memset(&snap, 0, sizeof snap);
    memset(live, 0, sizeof live);
    memset(tg, 0, sizeof tg);
    memset(heard, 0, sizeof heard);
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

/* ---- RuuviTag rules (SPEC F-RUU-6) ------------------------------------------- */

void test_ruu_defaults(void)
{
    mon_config_t c; mon_config_default(&c);
    TEST_ASSERT_TRUE(c.ruu_press_en);
    TEST_ASSERT_EQUAL_DOUBLE(400.0, c.ruu_press_pa);
    TEST_ASSERT_TRUE(c.ruu_silent_en);
}

void test_ruu_temp_low_delay_and_clear(void)
{
    tag_add(0, "Fridge");
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 7.9;
    tick();                                           /* first bad sample */
    run(599);                                         /* 9:59 */
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    run(1);                                           /* 10:00 */
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_TAG_TEMP_LOW, 0, &i));
    TEST_ASSERT_EQUAL(ALM_PRIO_MEDIUM, i.prio);
    TEST_ASSERT_EQUAL_STRING("Fridge 7.9 " DEG ": below 8.0 " DEG, i.text);

    tg[0].temp_c = 8.0;                               /* at the limit: not beyond, inside the band */
    run(5);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    tg[0].temp_c = 8.4;                               /* 0.4 back: not yet 0.5 */
    run(5);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    tg[0].temp_c = 8.5;                               /* 0.5 back inside: clears at once */
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
}

void test_ruu_temp_at_limit_is_not_beyond(void)
{
    tag_add(0, "Fridge");
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 8.0;
    run(1200);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(0, c.total);
}

void test_ruu_temp_interrupted_restarts_streak(void)
{
    tag_add(0, "Cabin");
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 7.0;
    tick();
    run(299);                                         /* 5 min bad */
    tg[0].temp_c = 8.0;                               /* back to the limit: streak is interrupted */
    tick();
    tg[0].temp_c = 7.0;
    tick();
    run(599);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    run(1);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
}

void test_ruu_temp_high_hysteresis(void)
{
    tag_add(1, "Cabin");
    tg[1].hi_en = true; tg[1].hi_c = 30.0;
    tg[1].temp_c = 30.4;
    tick();
    run(599);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_HIGH, 1));
    run(1);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_HIGH, 1));
    tg[1].temp_c = 29.6;                              /* inside the band: stays */
    run(10);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_HIGH, 1));
    tg[1].temp_c = 29.5;                              /* 0.5 below: clears */
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_HIGH, 1));
}

void test_ruu_humidity_delay_and_hysteresis(void)
{
    tag_add(2, "Forepeak");
    tg[2].rh_en = true; tg[2].rh_limit_pct = 80.0;
    tg[2].rh_pct = 81.0;
    tick();
    run(3598);                                        /* 59:58 after the first sample */
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_HUMID_HIGH, 2));
    run(2);                                           /* 60:00 */
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_HUMID_HIGH, 2));
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_TAG_HUMID_HIGH, 2, &i));
    TEST_ASSERT_EQUAL_STRING("Forepeak: humidity 81 %, above 80 %", i.text);
    tg[2].rh_pct = 78.0;                              /* 2 below: stays */
    run(10);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_HUMID_HIGH, 2));
    tg[2].rh_pct = 77.0;                              /* 3 below: clears */
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_HUMID_HIGH, 2));
}

void test_ruu_stale_value_keeps_active_alarm(void)
{
    tag_add(0, "Fridge");
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 7.0;
    run(601);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    tg[0].fresh_temp = false;                         /* no value for 20 min, tag still heard */
    tg[0].temp_c = 0.0;                               /* as app_monitor.c passes it */
    run(1200);
    alm_info_t ai;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_TAG_TEMP_LOW, 0, &ai));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(ai.text, "Fridge 7.0"), ai.text);   /* last real value */
    tg[0].temp_c = 7.0;
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_SILENT, 0));
    tg[0].fresh_temp = true;
    run(3);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
}

void test_ruu_stale_time_is_not_counted(void)
{
    tag_add(0, "Fridge");
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 7.0;
    tick();
    run(299);                                         /* 300 s counted */
    tg[0].fresh_temp = false;
    run(900);                                         /* no value: nothing counted */
    tg[0].fresh_temp = true;
    tick();                                           /* resumes: still 300 s counted */
    run(300);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    run(1);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
}

void test_ruu_silent_after_15_min_and_clears_at_packet(void)
{
    tag_add(0, "Outside");
    tg[0].temp_c = 5.0;
    tick();                                           /* heard */
    heard[0] = false;
    run(899);                                         /* 14:59 since the last advert */
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_SILENT, 0));
    run(1);                                           /* 15:00 */
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_SILENT, 0));
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_TAG_SILENT, 0, &i));
    TEST_ASSERT_EQUAL(ALM_PRIO_LOW, i.prio);
    TEST_ASSERT_EQUAL_STRING("Outside: no signal for 15 min", i.text);
    heard[0] = true;
    tick();                                           /* next packet clears it */
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_SILENT, 0));
}

void test_ruu_never_heard_is_not_silent(void)
{
    tag_add(0, "Outside");
    heard[0] = false;
    run(2000);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_SILENT, 0));
}

void test_ruu_silent_takes_over_from_value_alarm(void)
{
    tag_add(0, "Fridge");
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 7.0;
    run(601);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    heard[0] = false;
    run(900);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));   /* clears when silent */
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_SILENT, 0));
    heard[0] = true;
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_SILENT, 0));
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));    /* a new 10 min is needed */
}

void test_ruu_battery_thresholds_by_temperature(void)
{
    tag_add(0, "Outside");                            /* 20 degC: limit 2.5 V */
    tag_add(1, "Cabin");                              /* -5 degC: limit 2.3 V */
    tag_add(2, "Outside2");                           /* -25 degC: limit 2.0 V */
    tg[0].batt_v = 2.45;
    tg[1].temp_c = -5.0; tg[1].batt_v = 2.45;
    tg[2].temp_c = -25.0; tg[2].batt_v = 2.25;
    tick();
    run(3598);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_BATT_LOW, 0));
    run(2);                                           /* 60 min for tag 0 */
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_BATT_LOW, 0));
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_BATT_LOW, 1));
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_BATT_LOW, 2));
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_TAG_BATT_LOW, 0, &i));
    TEST_ASSERT_EQUAL_STRING("Outside: battery low 2.45 V", i.text);
    tg[0].batt_v = 2.55;                              /* inside the band: stays */
    run(5);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_BATT_LOW, 0));
    tg[0].batt_v = 2.7;                               /* 0.1 V above the limit: clears */
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_BATT_LOW, 0));
}

void test_ruu_battery_stale_pauses(void)
{
    tag_add(0, "Outside");
    tg[0].batt_v = 2.0;
    run(3000);                                        /* 2999 s counted */
    tg[0].fresh_batt = false;
    run(1200);                                        /* no battery value: no time counted */
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_BATT_LOW, 0));
    tg[0].fresh_batt = true;
    tick();                                           /* resumes: the streak goes on, the gap does not count */
    run(600);                                         /* 2999 + 600 = 3599 s */
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_BATT_LOW, 0));
    run(1);                                           /* 3600 s */
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_BATT_LOW, 0));
}

void test_ruu_removed_tag_leaves_nothing_behind(void)
{
    tag_add(0, "Fridge");
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 7.0;
    tick();
    run(599);
    run(1);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    memset(&tg[0], 0, sizeof tg[0]);                  /* slot emptied */
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(0, c.total);

    tag_add(0, "Fridge");                             /* same slot again: new timer from zero */
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 7.0;
    tick();
    run(599);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    run(1);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
}

void test_ruu_other_mac_in_slot_is_new_tag(void)
{
    tag_add(0, "Fridge");
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 7.0;
    run(601);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    tg[0].mac[0] = 0xAA;                              /* another tag in the same slot */
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    run(599);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    run(1);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
}

void test_ruu_switched_off_while_active(void)
{
    tag_add(0, "Fridge");
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 7.0;
    run(601);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    tg[0].lo_en = false;
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));

    /* Settings "RuuviTag silent or battery low" off: silent and battery alarms go at once. */
    heard[0] = false;
    run(900);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_SILENT, 0));
    mon_config_t c = m.cfg; c.ruu_silent_en = false;
    mon_set_config(&m, &c, T);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_SILENT, 0));
}

void test_ruu_limit_change_restarts_timer(void)
{
    tag_add(0, "Fridge");
    tg[0].lo_en = true; tg[0].lo_c = 8.0;
    tg[0].temp_c = 7.0;
    tick();
    run(300);
    tg[0].lo_c = 7.5;                                 /* still beyond: streak restarts at once */
    tick();
    run(599);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    run(1);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    tg[0].lo_c = 7.0;                                 /* raised alarm stays while beyond */
    tick();
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    tg[0].lo_c = 6.5;                                 /* 7.0 is 0.5 inside: clears at once */
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 0));
}

void test_ruu_several_tags_at_once(void)
{
    tag_add(0, "Fridge");
    tag_add(3, "Forepeak");
    tag_add(5, "Cabin");
    tg[0].lo_en = true; tg[0].lo_c = 8.0; tg[0].temp_c = 7.0;
    tg[3].hi_en = true; tg[3].hi_c = 30.0; tg[3].temp_c = 31.0;
    tg[5].rh_en = true; tg[5].rh_limit_pct = 60.0; tg[5].rh_pct = 70.0;
    run(3601);
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_LOW, 0));
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_TEMP_HIGH, 3));
    TEST_ASSERT_TRUE(active(ND_ALARM_TAG_HUMID_HIGH, 5));
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_LOW, 3));
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_TEMP_HIGH, 0));
    alm_counts_t c; alm_counts(&c);
    TEST_ASSERT_EQUAL_INT(3, c.medium);
    tag_add(7, "Silent");                             /* never heard: no alarm */
    heard[7] = false;
    run(1000);
    TEST_ASSERT_FALSE(active(ND_ALARM_TAG_SILENT, 7));
}

void test_ruu_long_name_is_cut_in_text(void)
{
    tag_add(0, "ABCDEFGHIJKLMNOPQRSTUVWX");           /* 24 characters */
    tg[0].rh_en = true; tg[0].rh_limit_pct = 80.0; tg[0].rh_pct = 90.0;
    run(3601);
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_TAG_HUMID_HIGH, 0, &i));
    TEST_ASSERT_EQUAL_STRING("ABCDEFGHIJKLMNOP: humidity 90 %, above 80 %", i.text);
}

/* ---- Barometer falling (F-RUU-6) ----------------------------------------------- */

void test_pressure_falling(void)
{
    set(ND_F_PRESSURE_3H, -500.0);                    /* 5 hPa in 3 h: raised at once */
    tick();
    TEST_ASSERT_TRUE(active(ND_ALARM_PRESSURE_FALLING, 0));
    alm_info_t i;
    TEST_ASSERT_TRUE(alm_find(ND_ALARM_PRESSURE_FALLING, 0, &i));
    TEST_ASSERT_EQUAL(ALM_PRIO_MEDIUM, i.prio);
    TEST_ASSERT_EQUAL_STRING("Pressure falling 5.0 hPa in 3 h", i.text);

    set(ND_F_PRESSURE_3H, -320.0);                    /* 3.2 hPa: inside the band, stays */
    run(5);
    TEST_ASSERT_TRUE(active(ND_ALARM_PRESSURE_FALLING, 0));
    set(ND_F_PRESSURE_3H, -250.0);                    /* 2.5 hPa: 1 hPa under the limit, clears */
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_PRESSURE_FALLING, 0));
}

void test_pressure_not_falling_enough_or_rising(void)
{
    set(ND_F_PRESSURE_3H, -399.0);                    /* just under 4 hPa */
    run(5);
    TEST_ASSERT_FALSE(active(ND_ALARM_PRESSURE_FALLING, 0));
    set(ND_F_PRESSURE_3H, -400.0);                    /* at the limit: raised */
    tick();
    TEST_ASSERT_TRUE(active(ND_ALARM_PRESSURE_FALLING, 0));
    set(ND_F_PRESSURE_3H, 150.0);                     /* rising */
    tick();
    TEST_ASSERT_FALSE(active(ND_ALARM_PRESSURE_FALLING, 0));
}

void test_pressure_unknown_is_no_fall(void)
{
    set(ND_F_PRESSURE_3H, -600.0);
    tick();
    TEST_ASSERT_TRUE(active(ND_ALARM_PRESSURE_FALLING, 0));
    drop(ND_F_PRESSURE_3H);                           /* not fresh (SLOW = 5 min) */
    run(320);
    TEST_ASSERT_FALSE(active(ND_ALARM_PRESSURE_FALLING, 0));
}

void test_pressure_never_known_no_alarm(void)
{
    run(20);
    TEST_ASSERT_FALSE(active(ND_ALARM_PRESSURE_FALLING, 0));
}

void test_pressure_disabled_clears(void)
{
    set(ND_F_PRESSURE_3H, -600.0);
    tick();
    TEST_ASSERT_TRUE(active(ND_ALARM_PRESSURE_FALLING, 0));
    mon_config_t c = m.cfg; c.ruu_press_en = false;
    mon_set_config(&m, &c, T);
    TEST_ASSERT_FALSE(active(ND_ALARM_PRESSURE_FALLING, 0));
    set(ND_F_PRESSURE_3H, -600.0);
    run(5);
    TEST_ASSERT_FALSE(active(ND_ALARM_PRESSURE_FALLING, 0));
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
    RUN_TEST(test_ruu_defaults);
    RUN_TEST(test_ruu_temp_low_delay_and_clear);
    RUN_TEST(test_ruu_temp_at_limit_is_not_beyond);
    RUN_TEST(test_ruu_temp_interrupted_restarts_streak);
    RUN_TEST(test_ruu_temp_high_hysteresis);
    RUN_TEST(test_ruu_humidity_delay_and_hysteresis);
    RUN_TEST(test_ruu_stale_value_keeps_active_alarm);
    RUN_TEST(test_ruu_stale_time_is_not_counted);
    RUN_TEST(test_ruu_silent_after_15_min_and_clears_at_packet);
    RUN_TEST(test_ruu_never_heard_is_not_silent);
    RUN_TEST(test_ruu_silent_takes_over_from_value_alarm);
    RUN_TEST(test_ruu_battery_thresholds_by_temperature);
    RUN_TEST(test_ruu_battery_stale_pauses);
    RUN_TEST(test_ruu_removed_tag_leaves_nothing_behind);
    RUN_TEST(test_ruu_other_mac_in_slot_is_new_tag);
    RUN_TEST(test_ruu_switched_off_while_active);
    RUN_TEST(test_ruu_limit_change_restarts_timer);
    RUN_TEST(test_ruu_several_tags_at_once);
    RUN_TEST(test_ruu_long_name_is_cut_in_text);
    RUN_TEST(test_pressure_falling);
    RUN_TEST(test_pressure_not_falling_enough_or_rising);
    RUN_TEST(test_pressure_unknown_is_no_fall);
    RUN_TEST(test_pressure_never_known_no_alarm);
    RUN_TEST(test_pressure_disabled_clears);
    return UNITY_END();
}
