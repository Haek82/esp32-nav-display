#include <string.h>

#include "unity.h"
#include "bd.h"
#include "eng.h"
#include "vic_parse.h"

#define SRC_ORION ND_SRC_N2K(1)
#define SRC_SPEED ND_SRC_N2K(2)
#define SRC_WATER ND_SRC_N2K(3)

#define T0        100000u                 /* test start, ms */
#define CHARGING  VIC_STATE_BULK
#define IDLE      VIC_STATE_OFF

#define MAX_EV 64
static nd_event_t evs[MAX_EV];
static int nev;

static eng_state_t S;
static eng_config_t cfg;

static void sink(const nd_event_t *ev, void *ctx)
{
    (void)ctx;
    if (nev < MAX_EV) {
        evs[nev++] = *ev;
    }
}

static int count_ev(nd_event_type_t type)
{
    int n = 0;
    for (int i = 0; i < nev; i++) {
        if (evs[i].type == type) {
            n++;
        }
    }
    return n;
}

static const nd_event_t *find_ev(nd_event_type_t type)
{
    for (int i = 0; i < nev; i++) {
        if (evs[i].type == type) {
            return &evs[i];
        }
    }
    return NULL;
}

static double bd_val(nd_field_t f)
{
    nd_value_t v;
    return bd_get(f, &v) ? v.v : -1.0;
}

/* One step at `now`. orion < 0: no new Orion value. sog / stw < 0: no new speed. */
static void tick(nd_time_ms_t now, double orion, double sog, double stw)
{
    bd_snapshot_t snap;
    if (orion >= 0.0) {
        bd_set(ND_F_ORION_STATE, orion, SRC_ORION, now);
    }
    if (sog >= 0.0) {
        bd_set(ND_F_BEST_SOG, sog, SRC_SPEED, now);
    }
    if (stw >= 0.0) {
        bd_set(ND_F_STW, stw, SRC_WATER, now);
    }
    bd_snapshot(&snap);
    eng_step(&S, &snap, now);
}

/* Steps from `from` to `to` inclusive, one per second. */
static void feed(nd_time_ms_t from, nd_time_ms_t to, double orion, double sog)
{
    for (nd_time_ms_t t = from; t <= to; t += 1000) {
        tick(t, orion, sog, -1.0);
    }
}

void setUp(void)
{
    bd_init();
    eng_config_default(&cfg);
    nev = 0;
    memset(&S, 0, sizeof S);
    eng_init(&S, &cfg, NULL, sink, NULL);
}

void tearDown(void) {}

void test_defaults(void)
{
    eng_config_t c;
    eng_config_default(&c);
    TEST_ASSERT_EQUAL_DOUBLE(100.0, c.service_interval_h);
    TEST_ASSERT_EQUAL_UINT32(0, c.service_interval_months);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, c.hour_meter_offset_h);
}

void test_starts_unknown_until_orion_fresh(void)
{
    bd_snapshot_t snap;
    bd_snapshot(&snap);
    eng_step(&S, &snap, T0);
    TEST_ASSERT_EQUAL(ND_ENGINE_UNKNOWN, bd_val(ND_F_ENGINE_STATE));
    TEST_ASSERT_EQUAL(0, count_ev(ND_EV_ENGINE_START));
}

void test_on_only_after_10s_charging(void)
{
    tick(T0, CHARGING, -1.0, -1.0);
    feed(T0 + 1000, T0 + 9000, CHARGING, -1.0);
    TEST_ASSERT_EQUAL(ND_ENGINE_OFF, bd_val(ND_F_ENGINE_STATE));
    TEST_ASSERT_EQUAL(0, count_ev(ND_EV_ENGINE_START));

    tick(T0 + 10000, CHARGING, -1.0, -1.0);
    TEST_ASSERT_EQUAL(ND_ENGINE_ON, bd_val(ND_F_ENGINE_STATE));
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_ENGINE_START));
    /* Back-dated to the first charging sample. */
    TEST_ASSERT_EQUAL_UINT64(T0, find_ev(ND_EV_ENGINE_START)->time);
}

void test_short_charging_blip_does_not_start(void)
{
    /* 5 s of charging, then idle, twice. */
    feed(T0, T0 + 5000, CHARGING, -1.0);
    feed(T0 + 6000, T0 + 20000, IDLE, -1.0);
    feed(T0 + 21000, T0 + 26000, CHARGING, -1.0);
    feed(T0 + 27000, T0 + 40000, IDLE, -1.0);
    TEST_ASSERT_EQUAL(0, count_ev(ND_EV_ENGINE_START));
    TEST_ASSERT_EQUAL(ND_ENGINE_OFF, bd_val(ND_F_ENGINE_STATE));
}

void test_off_after_30s_not_charging(void)
{
    feed(T0, T0 + 30000, CHARGING, -1.0);       /* run from T0 */

    bd_set(ND_F_ORION_OFF_REASON, VIC_OFF_ENGINE_SHUTDOWN, SRC_ORION, T0 + 31000);
    feed(T0 + 31000, T0 + 60000, IDLE, -1.0);   /* first idle sample T0+31000 */
    TEST_ASSERT_EQUAL(ND_ENGINE_ON, bd_val(ND_F_ENGINE_STATE));
    TEST_ASSERT_EQUAL(0, count_ev(ND_EV_ENGINE_STOP));

    tick(T0 + 61000, IDLE, -1.0, -1.0);
    TEST_ASSERT_EQUAL(ND_ENGINE_OFF, bd_val(ND_F_ENGINE_STATE));
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_ENGINE_STOP));

    const nd_event_t *stop = find_ev(ND_EV_ENGINE_STOP);
    TEST_ASSERT_EQUAL(VIC_OFF_ENGINE_SHUTDOWN, stop->a);
    TEST_ASSERT_EQUAL_UINT64(T0 + 31000, stop->time);      /* back-dated to the first idle sample */
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 31.0, stop->f);         /* T0 .. T0+31000, no stop window */
    TEST_ASSERT_EQUAL_DOUBLE(0.0, bd_val(ND_F_ENGINE_RUN_S));
}

void test_20_min_run_is_exact(void)
{
    const nd_event_t *stop;

    feed(T0, T0 + 1199000, CHARGING, -1.0);      /* charging for 1200 s */
    feed(T0 + 1200000, T0 + 1230000, IDLE, -1.0);
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_ENGINE_START));
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_ENGINE_STOP));

    stop = find_ev(ND_EV_ENGINE_STOP);
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 1200.0, stop->f);
    TEST_ASSERT_EQUAL_UINT64(T0 + 1200000, stop->time);
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 1200.0, S.total_s);
    TEST_ASSERT_DOUBLE_WITHIN(1.0, 1200.0, S.today_s);
}

void test_stale_orion_is_unknown_and_pauses_counters(void)
{
    feed(T0, T0 + 30000, CHARGING, -1.0);       /* run from T0, 30 s so far */
    TEST_ASSERT_EQUAL(ND_ENGINE_ON, bd_val(ND_F_ENGINE_STATE));

    /* No new Orion values from here on. Last one at T0+30000. */
    feed(T0 + 31000, T0 + 90000, -1.0, -1.0);   /* 60 s old at T0+90000: still known */
    TEST_ASSERT_EQUAL(ND_ENGINE_ON, bd_val(ND_F_ENGINE_STATE));
    const double total_at_90 = S.total_s;
    TEST_ASSERT_EQUAL_DOUBLE(90.0, total_at_90);

    feed(T0 + 91000, T0 + 120000, -1.0, -1.0); /* 61 s old from T0+91000 on */
    TEST_ASSERT_EQUAL(ND_ENGINE_UNKNOWN, bd_val(ND_F_ENGINE_STATE));
    TEST_ASSERT_EQUAL_DOUBLE(total_at_90, S.total_s);
    TEST_ASSERT_EQUAL_DOUBLE(90.0, bd_val(ND_F_ENGINE_RUN_S));
    TEST_ASSERT_EQUAL(0, count_ev(ND_EV_ENGINE_STOP));

    /* Orion back, still charging: the open run resumes without a new start event. */
    tick(T0 + 121000, CHARGING, -1.0, -1.0);
    TEST_ASSERT_EQUAL(ND_ENGINE_ON, bd_val(ND_F_ENGINE_STATE));
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_ENGINE_START));
}

void test_total_hours_with_offset(void)
{
    eng_persist_t saved = {0};
    saved.total_s = 7200.0;
    cfg.hour_meter_offset_h = 2.5;
    eng_init(&S, &cfg, &saved, sink, NULL);
    TEST_ASSERT_EQUAL_DOUBLE(4.5, eng_total_hours(&S));

    /* One hour of running on top of that. */
    feed(T0, T0 + 3600000, CHARGING, -1.0);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 10800.0, S.total_s);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 5.5, eng_total_hours(&S));
}

void test_service_due_fires_once(void)
{
    eng_persist_t saved = {0};
    cfg.service_interval_h = 1.0;
    saved.total_s = 3599.0;
    eng_init(&S, &cfg, &saved, sink, NULL);
    TEST_ASSERT_FALSE(eng_service_due(&S, 0, T0));
    TEST_ASSERT_EQUAL(0, count_ev(ND_EV_SERVICE_DUE));

    S.total_s = 3600.0;
    TEST_ASSERT_TRUE(eng_service_due(&S, 0, T0 + 1000));
    TEST_ASSERT_TRUE(eng_service_due(&S, 0, T0 + 2000));
    TEST_ASSERT_TRUE(eng_service_due(&S, 0, T0 + 3000));
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_SERVICE_DUE));
    TEST_ASSERT_EQUAL_UINT64(T0 + 1000, find_ev(ND_EV_SERVICE_DUE)->time);
}

void test_service_done_resets(void)
{
    eng_persist_t saved = {0};
    cfg.service_interval_h = 1.0;
    saved.total_s = 3600.0;
    eng_init(&S, &cfg, &saved, sink, NULL);
    TEST_ASSERT_TRUE(eng_service_due(&S, 0, T0));
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_SERVICE_DUE));

    eng_service_done(&S, 1700000000000LL, T0 + 5000);
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_SERVICE_DONE));
    TEST_ASSERT_FALSE(eng_service_due(&S, 0, T0 + 6000));
    TEST_ASSERT_EQUAL_DOUBLE(3600.0, S.last_service_total_s);

    /* Another full interval of engine time makes it due again, with a new event. */
    S.total_s += 3600.0;
    TEST_ASSERT_TRUE(eng_service_due(&S, 0, T0 + 7000));
    TEST_ASSERT_EQUAL(2, count_ev(ND_EV_SERVICE_DUE));
}

void test_service_due_by_months(void)
{
    eng_persist_t saved = {0};
    const nd_utc_ms_t last = 1700000000000LL;
    cfg.service_interval_h = 0.0;               /* hours off */
    cfg.service_interval_months = 2;
    saved.last_service_utc_ms = last;
    eng_init(&S, &cfg, &saved, sink, NULL);

    TEST_ASSERT_FALSE(eng_service_due(&S, last + 60LL * 86400000LL, T0));
    TEST_ASSERT_EQUAL(0, count_ev(ND_EV_SERVICE_DUE));
    TEST_ASSERT_TRUE(eng_service_due(&S, last + 61LL * 86400000LL, T0));
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_SERVICE_DUE));
}

void test_service_check_runs_in_step_once_a_minute(void)
{
    eng_persist_t saved = {0};
    cfg.service_interval_h = 1.0;
    saved.total_s = 3599.0;
    eng_init(&S, &cfg, &saved, sink, NULL);

    tick(T0, IDLE, -1.0, -1.0);                 /* first step checks: not due yet */
    TEST_ASSERT_EQUAL(0, count_ev(ND_EV_SERVICE_DUE));

    S.total_s = 3600.0;                         /* due now, but not checked yet */
    tick(T0 + 30000, IDLE, -1.0, -1.0);
    TEST_ASSERT_EQUAL(0, count_ev(ND_EV_SERVICE_DUE));

    tick(T0 + 60000, IDLE, -1.0, -1.0);         /* the minute check fires */
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_SERVICE_DUE));

    tick(T0 + 120000, IDLE, -1.0, -1.0);        /* no duplicate */
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_SERVICE_DUE));
}

void test_service_by_months_uses_utc_from_step(void)
{
    eng_persist_t saved = {0};
    const nd_utc_ms_t last = 1700000000000LL;
    cfg.service_interval_h = 0.0;
    cfg.service_interval_months = 2;
    saved.last_service_utc_ms = last;
    eng_init(&S, &cfg, &saved, sink, NULL);

    eng_set_utc(&S, last + 61LL * 86400000LL);  /* latest known UTC */
    tick(T0, IDLE, -1.0, -1.0);
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_SERVICE_DUE));
}

void test_sail_motor_split(void)
{
    eng_day_summary_t sum;

    /* 100 s under sail at 2 m/s. */
    feed(T0, T0 + 100000, IDLE, 2.0);
    eng_new_day(&S, &sum);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, sum.motor_nm);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 200.0 * ND_M_TO_NM, sum.sail_nm);

    /* Charging from T0+101000; the run starts there (back-dated), then 110 s at 3 m/s. */
    feed(T0 + 101000, T0 + 211000, CHARGING, 3.0);
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_ENGINE_START));
    TEST_ASSERT_EQUAL_UINT64(T0 + 101000, find_ev(ND_EV_ENGINE_START)->time);
    eng_new_day(&S, &sum);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 110.0, sum.engine_s);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 330.0 * ND_M_TO_NM, sum.motor_nm);
}

void test_distance_split_at_transitions(void)
{
    /* Charging first sample C = T0+50000, run ON at C (back-dated), stop at idle sample
     * T0+100000 (confirmed at T0+130000). Speed 2 m/s before C, 4 m/s from C on. */
    const nd_time_ms_t C = T0 + 50000;
    const nd_time_ms_t idle_at = T0 + 100000;
    const nd_event_t *start;
    const nd_event_t *stop;
    eng_day_summary_t sum;

    for (nd_time_ms_t t = T0; t <= T0 + 130000; t += 1000) {
        const double orion = (t >= C && t < idle_at) ? CHARGING : IDLE;
        const double sog = (t < C) ? 2.0 : 4.0;
        tick(t, orion, sog, -1.0);
    }

    start = find_ev(ND_EV_ENGINE_START);
    stop = find_ev(ND_EV_ENGINE_STOP);
    TEST_ASSERT_NOT_NULL(start);
    TEST_ASSERT_NOT_NULL(stop);
    TEST_ASSERT_EQUAL_UINT64(C, start->time);
    TEST_ASSERT_EQUAL_UINT64(idle_at, stop->time);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 50.0, stop->f);

    /* Sail: 50 intervals at 2 m/s before C (100 m), and the 30 stop-window intervals at
     * 4 m/s after idle_at (120 m). Motor: 50 intervals at 4 m/s from C (200 m), including
     * the 10 s start window. */
    eng_new_day(&S, &sum);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 50.0, sum.engine_s);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 200.0 * ND_M_TO_NM, sum.motor_nm);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 220.0 * ND_M_TO_NM, sum.sail_nm);
}

void test_blip_distance_goes_to_sail(void)
{
    eng_day_summary_t sum;

    /* Charging for 5 s at 3 m/s (not confirmed), then idle. Everything is sail. */
    for (nd_time_ms_t t = T0; t <= T0 + 30000; t += 1000) {
        const double orion = (t >= T0 + 10000 && t <= T0 + 14000) ? CHARGING : IDLE;
        tick(t, orion, 3.0, -1.0);
    }
    TEST_ASSERT_EQUAL(0, count_ev(ND_EV_ENGINE_START));
    eng_new_day(&S, &sum);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, sum.engine_s);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, sum.motor_nm);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 90.0 * ND_M_TO_NM, sum.sail_nm);
}

void test_speed_falls_back_to_stw(void)
{
    eng_day_summary_t sum;

    /* No BEST_SOG: 10 intervals at STW 1.5 m/s under sail = 15 m. */
    for (nd_time_ms_t t = T0; t < T0 + 10000; t += 1000) {
        tick(t, IDLE, -1.0, 1.5);
    }
    /* Fresh BEST_SOG wins: 10 intervals at 2 m/s = 20 m more. */
    for (nd_time_ms_t t = T0 + 10000; t <= T0 + 20000; t += 1000) {
        tick(t, IDLE, 2.0, 1.5);
    }
    eng_new_day(&S, &sum);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 35.0 * ND_M_TO_NM, sum.sail_nm);
}

void test_new_day_reset(void)
{
    eng_day_summary_t sum;
    const nd_event_t *stop;

    feed(T0, T0 + 10000, CHARGING, -1.0);       /* start back-dated to T0 */
    feed(T0 + 11000, T0 + 60000, CHARGING, -1.0);
    feed(T0 + 61000, T0 + 100000, IDLE, -1.0);  /* stop, back-dated to T0+61000 */
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_ENGINE_STOP));
    stop = find_ev(ND_EV_ENGINE_STOP);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 61.0, stop->f);

    eng_day_summary_t peek = {0};
    eng_get_today(&S, &peek);                   /* UI view: same figures, no reset */
    TEST_ASSERT_EQUAL_UINT32(1, peek.runs);
    TEST_ASSERT_EQUAL_DOUBLE(stop->f, peek.engine_s);
    TEST_ASSERT_TRUE(S.today_s > 0.0);

    sum.alternator_ah = 42.0;                   /* caller's input */
    eng_new_day(&S, &sum);
    TEST_ASSERT_EQUAL_UINT32(1, sum.runs);
    TEST_ASSERT_EQUAL_DOUBLE(stop->f, sum.engine_s);
    TEST_ASSERT_EQUAL_DOUBLE(42.0, sum.alternator_ah);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, sum.motor_nm);

    /* Today's counters are back at zero. Lifetime total is not. */
    TEST_ASSERT_EQUAL_DOUBLE(0.0, S.today_s);
    TEST_ASSERT_TRUE(S.total_s > 0.0);

    eng_new_day(&S, &sum);
    TEST_ASSERT_EQUAL_UINT32(0, sum.runs);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, sum.engine_s);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, sum.motor_nm);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, sum.sail_nm);
}

void test_reset_trip_and_season(void)
{
    eng_day_summary_t sum;

    feed(T0, T0 + 30000, CHARGING, 2.0);        /* run 30 s, motor distance */
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 30.0, S.trip_s);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 30.0, S.season_s);
    TEST_ASSERT_TRUE(S.motor_trip_m > 0.0);

    eng_reset_trip(&S);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, S.trip_s);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, S.motor_trip_m);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, S.sail_trip_m);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 30.0, S.season_s);   /* season and total untouched */
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 30.0, S.total_s);
    eng_new_day(&S, &sum);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 30.0, sum.engine_s); /* today untouched */

    eng_reset_season(&S);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, S.season_s);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 30.0, S.total_s);
}

void test_persist_rate(void)
{
    int due = 0;

    TEST_ASSERT_FALSE(eng_persist_due(&S, T0));  /* not running */

    feed(T0, T0 + 10000, CHARGING, -1.0);        /* run confirmed at T0+10000 */
    for (nd_time_ms_t t = T0 + 11000; t <= T0 + 130000; t += 1000) {
        tick(t, CHARGING, -1.0, -1.0);
        if (eng_persist_due(&S, t)) {
            due++;
            TEST_ASSERT_TRUE(t == T0 + 70000 || t == T0 + 130000);
        }
    }
    TEST_ASSERT_EQUAL(2, due);                   /* 60 s and 120 s after the start */

    /* Stop: no more saves. */
    feed(T0 + 131000, T0 + 161000, IDLE, -1.0);
    TEST_ASSERT_EQUAL(1, count_ev(ND_EV_ENGINE_STOP));
    TEST_ASSERT_FALSE(eng_persist_due(&S, T0 + 200000));
}

void test_init_restores_and_persist_matches(void)
{
    eng_persist_t saved = {0};
    eng_persist_t out;
    saved.total_s = 1000.0;
    saved.season_s = 500.0;
    saved.trip_s = 200.0;
    saved.last_service_total_s = 100.0;
    saved.last_service_utc_ms = 5;
    eng_init(&S, &cfg, &saved, sink, NULL);

    out = eng_get_persist(&S);
    TEST_ASSERT_EQUAL_DOUBLE(1000.0, out.total_s);
    TEST_ASSERT_EQUAL_DOUBLE(500.0, out.season_s);
    TEST_ASSERT_EQUAL_DOUBLE(200.0, out.trip_s);
    TEST_ASSERT_EQUAL_DOUBLE(100.0, out.last_service_total_s);
    TEST_ASSERT_EQUAL_INT64(5, out.last_service_utc_ms);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_defaults);
    RUN_TEST(test_starts_unknown_until_orion_fresh);
    RUN_TEST(test_on_only_after_10s_charging);
    RUN_TEST(test_short_charging_blip_does_not_start);
    RUN_TEST(test_off_after_30s_not_charging);
    RUN_TEST(test_20_min_run_is_exact);
    RUN_TEST(test_stale_orion_is_unknown_and_pauses_counters);
    RUN_TEST(test_total_hours_with_offset);
    RUN_TEST(test_service_due_fires_once);
    RUN_TEST(test_service_done_resets);
    RUN_TEST(test_service_due_by_months);
    RUN_TEST(test_service_check_runs_in_step_once_a_minute);
    RUN_TEST(test_service_by_months_uses_utc_from_step);
    RUN_TEST(test_sail_motor_split);
    RUN_TEST(test_distance_split_at_transitions);
    RUN_TEST(test_blip_distance_goes_to_sail);
    RUN_TEST(test_speed_falls_back_to_stw);
    RUN_TEST(test_new_day_reset);
    RUN_TEST(test_reset_trip_and_season);
    RUN_TEST(test_persist_rate);
    RUN_TEST(test_init_restores_and_persist_matches);
    return UNITY_END();
}
