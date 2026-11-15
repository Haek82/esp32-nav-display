/**
 * @file n2k_mapper.h
 * @brief Decoded N2K messages -> boat data fields (bd_set), ARCHITECTURE section 4.
 *
 * Source is always ND_SRC_N2K(registry index). NAN values are not written (the
 * field then goes stale instead of showing "not available" as a fresh value).
 *
 * Routing:
 *  - 130306 by wind reference: apparent -> AWA/AWS; true boat / true water ->
 *    TWA_EXT/TWS_EXT; true north (ground, true) -> TWD_EXT, GWS_EXT, GWD_EXT;
 *    magnetic ground -> GWS_EXT only (a magnetic bearing is not stored as true).
 *  - 127250 by reference: magnetic -> HDG_MAG, true -> HDG_TRUE_SENSOR; deviation
 *    and variation in both cases.
 *  - 129026 COG only when the reference is true.
 *  - 130312/130316/130311 by temperature source: 0 sea -> WATER_TEMP, 1 outside -> AIR_TEMP.
 *  - 129793 -> AIS_BASE_UTC and also the AIS callback.
 *  - AIS PGNs (129038/39/40/41, 129793, 129794, 129809, 129810) are not fields: callback only.
 */
#pragma once

#include "bd.h"
#include "n2k_pgn.h"

#ifdef __cplusplus
extern "C" {
#endif

/** AIS message sink (the ais component). Called from the decode task; must not block. */
typedef void (*n2k_ais_fn)(const n2k_decoded_t *d, nd_src_t src, nd_time_ms_t now, void *ctx);

typedef struct {
    n2k_ais_fn ais_fn;
    void      *ais_ctx;
    uint32_t   fields_set;   /**< bd_set calls made */
    uint32_t   ais_msgs;     /**< AIS messages passed to the callback */
} n2k_mapper_t;

void n2k_mapper_init(n2k_mapper_t *m, n2k_ais_fn ais_fn, void *ais_ctx);

/** Map one decoded message. Returns the number of fields written. */
int n2k_mapper_apply(n2k_mapper_t *m, const n2k_decoded_t *d, nd_src_t src, nd_time_ms_t now);

#ifdef __cplusplus
}
#endif
