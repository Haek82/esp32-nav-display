/**
 * @file eng.c
 * @brief Engine running detection and engine-hour accounting (see include/eng.h).
 *
 * Accounting model. Each interval [previous sample, now] is credited by the charging
 * state at its START sample. Intervals whose start state agrees with the logical engine
 * state are credited at once. Intervals that disagree go to a pending window. The window
 * resolves when the streak confirms or reverts:
 *   - start confirmed (10 s charging): the window is engine time, back-dated to the first
 *     charging sample, and its distance is motor;
 *   - stop confirmed (30 s not charging): the window is not engine time, and its distance
 *     is sail;
 *   - blip (charging ended before 10 s) or charging resumed before 30 s: the window goes
 *     to the side it already was on.
 * Engine time is therefore exact to the sample, and so is the sail/motor split.
 */
#include "eng.h"

#include <math.h>
#include <string.h>

#include "vic_parse.h"

#define ENG_ON_DELAY_MS       10000u   /* charging this long -> engine on   (F-VIC-7) */
#define ENG_OFF_DELAY_MS      30000u   /* not charging this long -> engine off (F-VIC-7) */
#define ENG_ORION_STALE_MS    60000u   /* older Orion value -> UNKNOWN (F-VIC-7) */
#define ENG_PERSIST_MS        60000u   /* save interval while running (F-VIC-9) */
#define ENG_SERVICE_CHECK_MS  60000u   /* service reminder check in eng_step (F-VIC-9) */
#define ENG_DAYS_PER_MONTH    30.436875

static void emit(const eng_state_t *s, nd_event_type_t type, nd_time_ms_t now, int32_t a, double f)
{
    nd_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    ev.time = now;
    ev.a = a;
    ev.f = f;
    if (s->sink) {
        s->sink(&ev, s->sink_ctx);
    }
}

static nd_time_ms_t elapsed_ms(nd_time_ms_t now, nd_time_ms_t since)
{
    return now > since ? now - since : 0;
}

/* True and *state set when the Orion value is fresh and usable. */
static bool orion_known(const nd_value_t *v, nd_time_ms_t now, uint8_t *state)
{
    if (v->t == 0 || elapsed_ms(now, v->t) > ENG_ORION_STALE_MS) {
        return false;
    }
    if (!(v->v >= 0.0 && v->v <= 255.0)) {        /* also rejects NaN */
        return false;
    }
    if ((uint8_t)v->v == VIC_U8_NA) {
        return false;
    }
    *state = (uint8_t)v->v;
    return true;
}

static bool speed_from(const nd_value_t *v, nd_field_t f, nd_time_ms_t now, double *out)
{
    if (!bd_is_fresh(v, f, now) || !isfinite(v->v) || v->v < 0.0) {
        return false;
    }
    *out = v->v;
    return true;
}

/* Speed over ground (m/s) for distance; through the water if no fresh SOG. 0 if neither. */
static double best_speed(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    double sp = 0.0;
    if (speed_from(&snap->f[ND_F_BEST_SOG], ND_F_BEST_SOG, now, &sp)) {
        return sp;
    }
    if (speed_from(&snap->f[ND_F_STW], ND_F_STW, now, &sp)) {
        return sp;
    }
    return 0.0;
}

static int32_t off_reason(const bd_snapshot_t *snap)
{
    const nd_value_t *v = &snap->f[ND_F_ORION_OFF_REASON];
    if (v->t == 0 || !(v->v >= 0.0 && v->v <= 2147483647.0)) {
        return 0;
    }
    return (int32_t)v->v;
}

/* Credit dt seconds (time, engine only) and m metres (distance) to the engine or to sail. */
static void credit(eng_state_t *s, bool engine_on, double dt, double m)
{
    if (engine_on) {
        s->run_s         += dt;
        s->today_s       += dt;
        s->trip_s        += dt;
        s->season_s      += dt;
        s->total_s       += dt;
        s->motor_today_m += m;
        s->motor_trip_m  += m;
    } else {
        s->sail_today_m += m;
        s->sail_trip_m  += m;
    }
}

/* The pending window takes the side it resolved to. Sail gets distance only. */
static void resolve_pending(eng_state_t *s, bool engine_on)
{
    credit(s, engine_on, engine_on ? s->pend_dt : 0.0, s->pend_m);
    s->pend_dt = 0.0;
    s->pend_m = 0.0;
}

/* at: back-dated start (first charging sample). */
static void engine_start(eng_state_t *s, nd_time_ms_t at, nd_time_ms_t now)
{
    s->run_open = true;
    s->run_s = 0.0;
    s->runs_today++;
    s->next_persist = now + ENG_PERSIST_MS;
    emit(s, ND_EV_ENGINE_START, at, 0, 0.0);
    resolve_pending(s, true);
}

/* at: back-dated stop (first not-charging sample). The stop window is not run time. */
static void engine_stop(eng_state_t *s, const bd_snapshot_t *snap, nd_time_ms_t at)
{
    emit(s, ND_EV_ENGINE_STOP, at, off_reason(snap), s->run_s);
    s->run_open = false;
    s->run_s = 0.0;
    resolve_pending(s, false);
}

void eng_config_default(eng_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    cfg->service_interval_h = 100.0;
    cfg->service_interval_months = 0;
    cfg->hour_meter_offset_h = 0.0;
}

void eng_init(eng_state_t *s, const eng_config_t *cfg, const eng_persist_t *saved,
              nd_event_sink_fn sink, void *ctx)
{
    if (!s) {
        return;
    }
    memset(s, 0, sizeof *s);
    if (cfg) {
        s->cfg = *cfg;
    } else {
        eng_config_default(&s->cfg);
    }
    if (saved) {
        s->total_s = saved->total_s;
        s->season_s = saved->season_s;
        s->trip_s = saved->trip_s;
        s->last_service_total_s = saved->last_service_total_s;
        s->last_service_utc_ms = saved->last_service_utc_ms;
    }
    s->sink = sink;
    s->sink_ctx = ctx;
    s->state = ND_ENGINE_UNKNOWN;
}

void eng_set_utc(eng_state_t *s, nd_utc_ms_t utc_ms)
{
    if (s && utc_ms > 0) {
        s->utc_ms = utc_ms;
    }
}

void eng_step(eng_state_t *s, const bd_snapshot_t *snap, nd_time_ms_t now)
{
    if (!s || !snap) {
        return;
    }

    uint8_t orion_state = 0;
    const bool known = orion_known(&snap->f[ND_F_ORION_STATE], now, &orion_state);
    const bool raw = known && vic_state_is_charging(orion_state);
    const double speed = best_speed(snap, now);

    /* 1. Credit the interval [last sample, now] by the state at its start. */
    if (!known) {
        s->pend_dt = 0.0;          /* counters pause while unknown: pending time is dropped */
        s->pend_m = 0.0;
    } else if (s->have_last && s->last_known && now > s->last_now) {
        const double dt = (double)(now - s->last_now) / 1000.0;
        const double m = s->last_speed * dt;
        if (s->last_raw == s->run_open) {
            credit(s, s->run_open, dt, m);
        } else {
            s->pend_dt += dt;
            s->pend_m += m;
        }
    }
    s->have_last = true;
    s->last_now = now;
    s->last_speed = speed;
    s->last_known = known;
    s->last_raw = raw;

    /* 2. Start / stop rules (F-VIC-7), back-dated to the first sample of the streak. */
    if (!known) {
        s->charge_timing = false;
        s->idle_timing = false;
    } else if (raw) {
        s->idle_timing = false;
        if (!s->charge_timing) {
            s->charge_timing = true;
            s->charge_since = now;
        }
        if (!s->run_open && elapsed_ms(now, s->charge_since) >= ENG_ON_DELAY_MS) {
            engine_start(s, s->charge_since, now);
        }
    } else {
        s->charge_timing = false;
        if (!s->idle_timing) {
            s->idle_timing = true;
            s->idle_since = now;
        }
        if (s->run_open && elapsed_ms(now, s->idle_since) >= ENG_OFF_DELAY_MS) {
            engine_stop(s, snap, s->idle_since);
        }
    }

    /* 3. A pending window that now agrees with the logical state is resolved to it
     *    (a stop window that reverted, or a start window that was a blip). */
    if (known && raw == s->run_open) {
        resolve_pending(s, s->run_open);
    }

    /* 4. Publish. The displayed run includes the pending window while it is open. */
    s->state = !known ? ND_ENGINE_UNKNOWN : (s->run_open ? ND_ENGINE_ON : ND_ENGINE_OFF);
    bd_set(ND_F_ENGINE_STATE, (double)s->state, ND_SRC_COMPUTED, now);
    bd_set(ND_F_ENGINE_RUN_S, s->run_open ? s->run_s + s->pend_dt : 0.0, ND_SRC_COMPUTED, now);

    /* 5. Service reminder, checked once a minute. */
    if (now >= s->next_service_check) {
        s->next_service_check = now + ENG_SERVICE_CHECK_MS;
        eng_service_due(s, s->utc_ms, now);
    }
}

double eng_total_hours(const eng_state_t *s)
{
    return s->total_s / 3600.0 + s->cfg.hour_meter_offset_h;
}

bool eng_service_due(eng_state_t *s, nd_utc_ms_t utc_now, nd_time_ms_t now)
{
    if (!s) {
        return false;
    }
    if (s->last_service_utc_ms == 0 && utc_now > 0) {
        s->last_service_utc_ms = utc_now;   /* anchor the month count on first valid UTC */
    }

    const double since_h = (s->total_s - s->last_service_total_s) / 3600.0;
    bool due = s->cfg.service_interval_h > 0.0 && since_h >= s->cfg.service_interval_h;

    if (!due && s->cfg.service_interval_months > 0 &&
        s->last_service_utc_ms > 0 && utc_now > 0) {
        const double days = (double)(utc_now - s->last_service_utc_ms) / 86400000.0;
        due = days >= (double)s->cfg.service_interval_months * ENG_DAYS_PER_MONTH;
    }

    if (due && !s->service_notified) {
        s->service_notified = true;
        emit(s, ND_EV_SERVICE_DUE, now, 0, since_h);
    }
    return due;
}

void eng_service_done(eng_state_t *s, nd_utc_ms_t utc_now, nd_time_ms_t now)
{
    if (!s) {
        return;
    }
    s->last_service_total_s = s->total_s;
    s->last_service_utc_ms = utc_now;
    s->service_notified = false;
    emit(s, ND_EV_SERVICE_DONE, now, 0, s->total_s / 3600.0);
}

void eng_reset_trip(eng_state_t *s)
{
    if (!s) {
        return;
    }
    s->trip_s = 0.0;
    s->motor_trip_m = 0.0;
    s->sail_trip_m = 0.0;
}

void eng_reset_season(eng_state_t *s)
{
    if (s) {
        s->season_s = 0.0;
    }
}

void eng_get_today(const eng_state_t *s, eng_day_summary_t *out)
{
    if (!s || !out) {
        return;
    }
    out->runs = s->runs_today;
    out->engine_s = s->today_s;
    out->motor_nm = s->motor_today_m * ND_M_TO_NM;
    out->sail_nm = s->sail_today_m * ND_M_TO_NM;
}

void eng_new_day(eng_state_t *s, eng_day_summary_t *out)
{
    if (!s || !out) {
        return;
    }
    out->runs = s->runs_today;
    out->engine_s = s->today_s;
    out->motor_nm = s->motor_today_m * ND_M_TO_NM;
    out->sail_nm = s->sail_today_m * ND_M_TO_NM;

    s->runs_today = 0;
    s->today_s = 0.0;
    s->motor_today_m = 0.0;
    s->sail_today_m = 0.0;
}

bool eng_persist_due(eng_state_t *s, nd_time_ms_t now)
{
    if (!s || !s->run_open || now < s->next_persist) {
        return false;
    }
    s->next_persist = now + ENG_PERSIST_MS;
    return true;
}

eng_persist_t eng_get_persist(const eng_state_t *s)
{
    eng_persist_t p;
    memset(&p, 0, sizeof p);
    if (s) {
        p.total_s = s->total_s;
        p.season_s = s->season_s;
        p.trip_s = s->trip_s;
        p.last_service_total_s = s->last_service_total_s;
        p.last_service_utc_ms = s->last_service_utc_ms;
    }
    return p;
}
