/**
 * @file nm_cpa.h
 * @brief Closest point of approach between two ships moving in a local plane.
 */
#pragma once
#include "nd_types.h"
#ifdef __cplusplus
extern "C" {
#endif

/** Relative speed (m/s) below which the two ships are treated as moving in parallel. */
#define NM_CPA_PARALLEL_MS 1e-4

/**
 * @param rel_pos_m  target position relative to own ship (m east/north)
 * @param own_v      own velocity (m/s)
 * @param tgt_v      target velocity (m/s)
 * @param cpa_m      out: distance at closest approach (m)
 * @param tcpa_s     out: time to closest approach (s)
 *
 * Behaviour:
 *  - Converging: tcpa_s > 0, cpa_m is the minimum distance.
 *  - Diverging (closest point already passed): tcpa_s < 0 (the time since the
 *    closest point). cpa_m is then the CURRENT range, the minimum over the
 *    future; UI shows it as "-" per SPEC F-AIS-4.
 *  - Parallel / same velocity (|relative v| < NM_CPA_PARALLEL_MS): the range
 *    never changes, so cpa_m = current range and tcpa_s = NAN (undefined).
 *  - tcpa_s == 0: at the closest point now.
 * @return ND_OK, or ND_ERR_ARG for NULL pointers or non-finite inputs
 *         (outputs are then NAN).
 */
nd_err_t nm_cpa(nd_vec2_t rel_pos_m, nd_vec2_t own_v, nd_vec2_t tgt_v,
                double *cpa_m, double *tcpa_s);

#ifdef __cplusplus
}
#endif
