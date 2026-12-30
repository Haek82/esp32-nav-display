/**
 * @file log_rings.h
 * @brief Tiered history rings (SPEC 10.1) and the graph query API.
 *
 *   T1: 1 s,  raw int16 per channel,            1 h   (default 3600 slots)
 *   T2: 10 s, min/avg/max int16 per channel,    24 h  (default 8640 slots)
 *   T3: 1 min, min/avg/max int16 per channel,   7 d   (default 10080 slots)
 *
 * Pure C: no clock, no malloc. The caller provides the ring memory (target:
 * heap_caps_malloc(MALLOC_CAP_SPIRAM), see log_sd.h) sized by
 * log_rings_size(). Slots are absolute: slot = ring_time_ms / slot_ms, where
 * ring time = `now + time_offset_ms`. Set the offset to (utc_ms - uptime_ms)
 * once UTC is known, so ring time is UTC and the CSV refill lines up. Gaps in
 * time are stored as LOG_NODATA slots. A sample older than the newest slot of
 * a tier is dropped (clock stepped back); log_rings_t.dropped counts them.
 *
 * Channels are the first n1_ch entries of the channel table in T1. T2/T3
 * hold the first n23_ch channels flagged `t23` among those.
 *
 * Aggregated tiers keep one open bucket per channel; the open bucket is
 * visible to queries. Stale / unset values (LOG_NODATA) are ignored in
 * min/avg/max, a bucket without any value is LOG_NODATA.
 */
#pragma once

#include "nd_types.h"
#include "bd.h"
#include "log_channels.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { LOG_TIER_1 = 0, LOG_TIER_2 = 1, LOG_TIER_3 = 2, LOG_TIER_COUNT } log_tier_t;
#define LOG_TIER_MASK(t)   (1u << (t))
#define LOG_TIERS_ALL      (LOG_TIER_MASK(LOG_TIER_1) | LOG_TIER_MASK(LOG_TIER_2) | LOG_TIER_MASK(LOG_TIER_3))
#define LOG_TIERS_T23      (LOG_TIER_MASK(LOG_TIER_2) | LOG_TIER_MASK(LOG_TIER_3))

typedef struct {
    uint16_t n1_ch;       /**< channels in T1 (first N of the table) */
    uint16_t n23_ch;      /**< max channels in T2/T3 (first N flagged t23) */
    uint32_t t1_slots;    /**< 3600  = 1 h  of 1 s */
    uint32_t t2_slots;    /**< 8640  = 24 h of 10 s */
    uint32_t t3_slots;    /**< 10080 = 7 d  of 1 min */
    uint32_t t3_slot_s;   /**< T3 bucket length in s; 0 = 60 (1 min). The target uses 300 s (T41: PSRAM) */
    uint32_t t2_slot_s;   /**< T2 bucket length in s; 0 = 10. The target uses 15 s (R7: PSRAM) */
} log_rings_cfg_t;

/** 48 / 32 channels, 3600 / 8640 / 10080 slots. */
log_rings_cfg_t log_rings_default_cfg(void);

/** Bytes of ring memory needed per tier and in total (default: 345600 + 1658880 + 1935360 = 3939840). */
size_t log_rings_bytes_t1(const log_rings_cfg_t *cfg);
size_t log_rings_bytes_t2(const log_rings_cfg_t *cfg);
size_t log_rings_bytes_t3(const log_rings_cfg_t *cfg);
size_t log_rings_size(const log_rings_cfg_t *cfg);

/** Open-bucket accumulator (internal, public only for sizing the struct). */
typedef struct {
    int16_t  ref;
    int16_t  mn, mx;
    int32_t  sum;
    uint32_t n;
} log_acc_t;

typedef struct {
    bool      started;
    int64_t   first;       /**< first slot ever written (since reset) */
    int64_t   last;        /**< newest slot (open bucket for T2/T3) */
    uint32_t  cap;
    uint32_t  slot_ms;
    uint16_t  nch;         /**< channels stored in this tier */
    int16_t  *data;
    log_acc_t acc[LOG_MAX_CHANNELS];   /**< T2/T3 only: indexed by dense index */
} log_tier_state_t;

typedef struct {
    log_rings_cfg_t  cfg;
    int64_t          time_offset_ms;
    uint32_t         dropped;               /**< samples rejected (time went backwards) */
    int8_t           t23_index[LOG_MAX_CHANNELS];   /**< channel -> dense T2/T3 index, -1 = none */
    int8_t           t23_chan[LOG_MAX_CHANNELS];    /**< dense index -> channel */
    log_tier_state_t tier[LOG_TIER_COUNT];
} log_rings_t;

/** Lay the tiers out in `mem` (>= log_rings_size bytes, 2-byte aligned). */
nd_err_t log_rings_init(log_rings_t *r, const log_rings_cfg_t *cfg, void *mem, size_t mem_bytes);
/** Forget all data (memory is not cleared, nothing is read before it is written). */
void     log_rings_reset(log_rings_t *r);
void     log_rings_set_time_offset(log_rings_t *r, int64_t offset_ms);

/**
 * Take one 1 Hz sample from a boat-data snapshot. Values not fresh at `now`
 * (bd_is_fresh) become LOG_NODATA. Ring time = now + time_offset_ms.
 * Returns ND_ERR_STATE if a tier rejected the sample (time went backwards).
 */
nd_err_t log_rings_sample(log_rings_t *r, const bd_snapshot_t *snap, nd_time_ms_t now);

/**
 * Lower-level entry: store raw[0..log_channel_count()) at ring time t_ms into
 * the tiers selected by tier_mask. LOG_NODATA entries are skipped, so several
 * partial rows (nav, wind, energy) can share one slot. Used by the CSV refill.
 */
nd_err_t log_rings_put(log_rings_t *r, int64_t t_ms, const int16_t *raw, unsigned tier_mask);

/** Convert a snapshot to raw values (stale -> LOG_NODATA). raw has log_channel_count() entries. */
void log_snapshot_encode(const bd_snapshot_t *snap, nd_time_ms_t now, int16_t *raw);

/**
 * Read one stored slot. out[0..2] = min, avg, max (T1: all equal the sample).
 * Returns false when the slot is outside the retained window or the channel
 * is not in the tier. LOG_NODATA entries mean "no data".
 */
bool log_rings_get(const log_rings_t *r, log_tier_t tier, int ch, int64_t slot, int16_t out[3]);

/** Newest slot of a tier, or -1 if nothing was written. */
int64_t log_rings_last_slot(const log_rings_t *r, log_tier_t tier);

/* ---- Graph query --------------------------------------------------------- */

typedef struct {
    int64_t t_ms;     /**< start of the (decimated) bucket, ring time */
    double  min, avg, max;   /**< logged units (kn, deg, V ...), NAN = no data */
} log_point_t;

/**
 * Series of one channel over [t_from_ms, t_to_ms] (ring time) for a chart.
 * The tier is chosen automatically: the finest tier that (a) holds the channel,
 * (b) has a nominal span (slots * resolution) >= the requested span and
 * (c) still retains t_from. If none fits, the tier with the oldest retained
 * data (finer wins ties) is used.
 * At most max_points points are written; slots are merged into groups of
 * ceil(N / max_points) (min of mins, max of maxes, mean of avgs). Points
 * before the oldest retained slot are not returned (n_out may be 0).
 * tier_used and the point spacing (t_ms of consecutive points) tell the UI the
 * effective resolution.
 */
nd_err_t log_query(const log_rings_t *r, int ch, int64_t t_from_ms, int64_t t_to_ms,
                   size_t max_points, log_point_t *out, size_t *n_out, log_tier_t *tier_used);

/** Which tier log_query would use (same rule), or -1 if the channel is in no tier. */
int log_query_pick_tier(const log_rings_t *r, int ch, int64_t t_from_ms, int64_t t_to_ms);

#ifdef __cplusplus
}
#endif
