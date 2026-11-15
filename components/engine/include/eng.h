/**
 * @file eng.h
 * @brief Engine running detection, engine hours, service reminder, sail/motor split (SPEC F-VIC-7, F-VIC-9).
 *
 * Pure C, no heap, no clocks. Time is passed in. The caller owns eng_state_t.
 *
 * Usage (one tick per second, from the logic task):
 *   eng_init(&s, &cfg, &saved, sink, ctx);      once, at boot
 *   eng_set_utc(&s, utc_ms);                     whenever a UTC time is known
 *   eng_step(&s, &snap, now);                    every second (also emits the service events, once a minute)
 *   if (eng_persist_due(&s, now)) save(eng_get_persist(&s));
 *   eng_new_day(&s, &summary);                   at local midnight
 *
 * Engine state is derived from the Orion XS device state only (see README.md).
 * Distances: metres internally; eng_day_summary_t reports NM.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "bd.h"
#include "nd_events.h"
#include "nd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Settings (SPEC F-VIC-9). */
typedef struct {
    double   service_interval_h;      /**< engine hours between services, default 100; 0 = off */
    uint32_t service_interval_months; /**< months between services, default 0 = off */
    double   hour_meter_offset_h;     /**< added to the counted total so it matches the engine hour meter */
} eng_config_t;

/** Values that survive a reboot (saved to NVS about once a minute while running). */
typedef struct {
    double         total_s;               /**< engine seconds, lifetime */
    double         season_s;              /**< engine seconds, season */
    double         trip_s;                /**< engine seconds, trip */
    double         last_service_total_s;  /**< total_s at the last service */
    nd_utc_ms_t    last_service_utc_ms;   /**< UTC at the last service, 0 = unknown */
} eng_persist_t;

/** Caller-owned state. Initialise with eng_init() only. Fields are private. */
typedef struct {
    eng_config_t     cfg;
    nd_event_sink_fn sink;
    void            *sink_ctx;

    nd_engine_state_t state;      /**< state seen at the last step */
    bool              run_open;   /**< a run is in progress (ON, or UNKNOWN while paused) */

    /* Previous sample, for crediting the interval [last_now, now]. */
    bool              have_last;
    nd_time_ms_t      last_now;
    bool              last_known;     /**< previous Orion value was usable */
    bool              last_raw;       /**< previous sample was a charging state */
    double            last_speed;     /**< m/s at the previous sample */

    /* Charging / idle streaks (back-dating anchors). */
    bool              charge_timing;
    nd_time_ms_t      charge_since;   /**< first charging sample of the streak */
    bool              idle_timing;
    nd_time_ms_t      idle_since;     /**< first not-charging sample of the streak */

    /* Window whose side is not yet decided: charging seen while the run is closed, or
     * not charging while it is open. It resolves to the state the streak confirms
     * (start / stop) or reverts to (blip / resumed charging). */
    double            pend_dt;
    double            pend_m;

    nd_time_ms_t      next_persist;
    nd_time_ms_t      next_service_check;
    nd_utc_ms_t       utc_ms;         /**< latest known UTC, 0 = unknown */

    double            run_s;          /**< current run, seconds (excludes the pending window) */
    double            today_s, trip_s, season_s, total_s;
    uint32_t          runs_today;
    double            motor_today_m, sail_today_m, motor_trip_m, sail_trip_m;

    double            last_service_total_s;
    nd_utc_ms_t       last_service_utc_ms;
    bool              service_notified;
} eng_state_t;

/** Daily summary written by eng_new_day(). */
typedef struct {
    uint32_t runs;          /**< out: runs started today */
    double   engine_s;      /**< out: engine seconds today */
    double   motor_nm;      /**< out: distance under engine, NM */
    double   sail_nm;       /**< out: distance under sail, NM */
    double   alternator_ah; /**< IN: Ah from the alternator today (caller supplies it; copied through unchanged) */
} eng_day_summary_t;

/** Fill cfg with the defaults: 100 h, months off, offset 0. */
void eng_config_default(eng_config_t *cfg);

/**
 * Initialise the state. cfg and saved may be NULL (defaults / zeros).
 * sink may be NULL (no events). The engine starts UNKNOWN until fresh Orion data arrives.
 */
void eng_init(eng_state_t *s, const eng_config_t *cfg, const eng_persist_t *saved,
              nd_event_sink_fn sink, void *ctx);

/** Remember the latest known UTC (used by the month rule of the service reminder). 0 is ignored. */
void eng_set_utc(eng_state_t *s, nd_utc_ms_t utc_ms);

/**
 * One logic step. Call about once per second; the interval is the time since the previous call.
 * Writes ND_F_ENGINE_STATE and ND_F_ENGINE_RUN_S (ND_SRC_COMPUTED). Checks the service
 * reminder once a minute (emits ND_EV_SERVICE_DUE when it becomes due).
 */
void eng_step(eng_state_t *s, const bd_snapshot_t *snap, nd_time_ms_t now);

/** Engine hours counted (total seconds / 3600 + hour-meter offset). */
double eng_total_hours(const eng_state_t *s);

/**
 * True when a service is due: hours since the last service >= interval (if enabled), or
 * months since it >= interval (if enabled, needs utc_now > 0). Emits ND_EV_SERVICE_DUE
 * once when it becomes due. eng_step() calls this once a minute; the UI may call it too.
 * If no last-service UTC is known yet, the first valid utc_now is taken as the anchor.
 */
bool eng_service_due(eng_state_t *s, nd_utc_ms_t utc_now, nd_time_ms_t now);

/** Record a service: resets the counter, clears the due flag, emits ND_EV_SERVICE_DONE. */
void eng_service_done(eng_state_t *s, nd_utc_ms_t utc_now, nd_time_ms_t now);

/** Clear the trip counters: trip engine seconds, trip motor and sail distance. */
void eng_reset_trip(eng_state_t *s);

/** Clear the season engine seconds. */
void eng_reset_season(eng_state_t *s);

/** Fill out with today's figures and reset today's counters. out->alternator_ah is not changed. */
void eng_new_day(eng_state_t *s, eng_day_summary_t *out);

/** Today's figures so far, without resetting (for the UI). out->alternator_ah is not changed. */
void eng_get_today(const eng_state_t *s, eng_day_summary_t *out);

/** True once per 60 s while a run is open (the first one 60 s after the start). */
bool eng_persist_due(eng_state_t *s, nd_time_ms_t now);

/** The values to save. */
eng_persist_t eng_get_persist(const eng_state_t *s);

#ifdef __cplusplus
}
#endif
