/**
 * @file bd.h
 * @brief Boat data store: the latest value of every live quantity (SPEC 3.3, 3.4).
 *
 * Pure C. One nd_mutex_t guards the store; no callbacks run under the lock.
 * Call bd_init() once before any other function.
 *
 * Staleness: a value is fresh while (now - t) <= nd_field_info(f)->stale_ms,
 * so a value exactly stale_ms old is still fresh and one millisecond more is
 * stale ("older than the timeout"). A timestamp in the future counts as fresh.
 *
 * Source acceptance in bd_set():
 *  - Never set (or invalidated): any source is accepted.
 *  - Automatic (preferred == ND_SRC_NONE): the source that wrote the current
 *    value keeps it; another source is accepted only once the current value
 *    is stale (takeover).
 *  - Preferred source P: values from P are always accepted. Other sources are
 *    accepted only while P is stale or silent, that is while the stored value
 *    is not from P, or is from P but stale. Among the non-preferred sources
 *    the automatic rule applies. When P speaks again it takes over at once.
 */
#pragma once

#include "nd_types.h"
#include "nd_fields.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double       v;
    nd_time_ms_t t;     /**< time of last accepted write; 0 = never set */
    nd_src_t     src;
} nd_value_t;

typedef struct {
    nd_value_t   f[ND_F_COUNT];
    nd_time_ms_t taken;  /**< nd_now_ms() when the snapshot was taken */
} bd_snapshot_t;

/** Create the mutex (first call only), clear all values and preferences. */
void bd_init(void);

/** Store a value if its source is accepted (see file comment). Invalid f is ignored. */
void bd_set(nd_field_t f, double v, nd_src_t src, nd_time_ms_t now);

/** Copy one value. Returns false if the field was never set / invalidated. */
bool bd_get(nd_field_t f, nd_value_t *out);

/** Copy every field under one lock: a consistent view. */
void bd_snapshot(bd_snapshot_t *out);

/** true if v was set and is not older than the field's stale_ms at `now`. */
bool bd_is_fresh(const nd_value_t *v, nd_field_t f, nd_time_ms_t now);

/** Pin a preferred source for a field; ND_SRC_NONE = automatic. */
void bd_set_preferred_source(nd_field_t f, nd_src_t src);

/** Forget the value (t = 0, src = none) so any source is accepted next. */
void bd_invalidate(nd_field_t f);

#ifdef __cplusplus
}
#endif
