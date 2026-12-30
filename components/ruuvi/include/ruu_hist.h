/**
 * @file ruu_hist.h
 * @brief RuuviTag history: 7 days of 5-minute averages per tag slot (SPEC 18,
 *        F-RUU-5). Pure C, no clocks, no heap of its own.
 *
 * Temperature, humidity and RAW (uncorrected) pressure, int16, static in PSRAM
 * on the target (8 x 3 x 2016 x 2 B = 96768 B).
 *
 * Time base: ring time = now + offset. Until UTC is known it is provisional
 * (uptime + 7 days, so the whole window exists from power-on) and only the
 * differences between times mean anything. The first ruu_hist_set_time moves
 * everything recorded so far to UTC (to within one bucket); from then on ring
 * time = UTC ms, as in the logger's rings. Buckets are absolute (ring time /
 * 5 min); time without data is a gap. A sample older than the newest bucket
 * (clock stepped back) is dropped. The history of a slot belongs to its MAC.
 *
 * Thread safe: one mutex, a leaf lock. Every call is short (the longest reads
 * one slot's 2016 cells), so the BLE host task is not held up.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RUU_HIST_BUCKETS    2016                       /**< 7 days */
#define RUU_HIST_BUCKET_MS  300000                     /**< 5 min */
#define RUU_SPAN_24H_MS     (24LL * 3600 * 1000)
#define RUU_SPAN_7D_MS      (7LL * 24 * 3600 * 1000)

typedef enum { RUU_Q_TEMP = 0, RUU_Q_RH, RUU_Q_PRESSURE, RUU_Q_COUNT } ruu_q_t;

/** One point of a series. */
typedef struct {
    int64_t t_ms;   /**< start of the point's time range, ring time ms (UTC once known) */
    double  v;      /**< temperature K, humidity 0..1 or pressure Pa; NAN = no data */
} ruu_hist_point_t;

/** Forget everything, UTC and the slot owners included; creates the mutex. */
void ruu_hist_init(void);

/**
 * UTC is known: ring time = now + offset_ms. The first call re-bases the
 * recorded history; later calls only move the clock (forward = gap).
 */
void ruu_hist_set_time(int64_t offset_ms, nd_time_ms_t now);
/** false: times are on the provisional base, not clock times. */
bool ruu_hist_has_utc(void);
/** Start of the newest (open) bucket, ring time ms. */
int64_t ruu_hist_newest_ms(void);
/** Move to the bucket of `now` (so time without adverts shows as a gap). */
void ruu_hist_tick(nd_time_ms_t now);

/** Owner of a slot (NULL = none). Another MAC, or NULL, clears the slot's history. */
void ruu_hist_set_slot(int slot, const uint8_t mac[6]);

/** Add one received value to the open bucket. NAN = not available. */
void ruu_hist_add(int slot, double temp_k, double rh, double pressure_pa, nd_time_ms_t now);

/**
 * Restore an old value (SD refill, demo): fills only cells that are still empty,
 * in the bucket of utc_ms, within the last 7 days and not newer than the open
 * bucket. Live data of the same bucket wins. utc_ms is ring time (UTC once
 * known; before that, relative to ruu_hist_newest_ms).
 * @return false when nothing was stored (unknown MAC, out of range).
 */
bool ruu_hist_put(const uint8_t mac[6], int64_t utc_ms, double temp_k, double rh, double pressure_pa);

/**
 * Series of the last span_ms ending with the open bucket, oldest first, at most
 * `max` points. Buckets are averaged in groups of equal length aligned to the
 * clock; a group without data gives NAN. The newest point contains the open
 * bucket. Values are as stored: pressure is RAW.
 * @return number of points; 0 for bad arguments.
 */
size_t ruu_hist_series(int slot, ruu_q_t q, int64_t span_ms, ruu_hist_point_t *out, size_t max);

/** Lowest and highest 5-min average of the last span_ms. false = no data. */
bool ruu_hist_range(int slot, ruu_q_t q, int64_t span_ms, double *lo, double *hi);

/**
 * Pressure change over 3 h in Pa (negative = falling), from the raw history:
 * the mean of the newest 3 buckets (15 min) minus the mean of the 3 buckets
 * 3 h earlier. NAN unless the open or the previous bucket and at least one of
 * the earlier three have data.
 */
double ruu_hist_trend3h(int slot);

#ifdef __cplusplus
}
#endif
