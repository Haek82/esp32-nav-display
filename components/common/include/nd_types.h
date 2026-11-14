/**
 * @file nd_types.h
 * @brief Basic types shared by every component of the nav display.
 *
 * Owned by the orchestrator (T00). Agents must not change this file;
 * request changes instead.
 *
 * Conventions (see docs/ARCHITECTURE.md):
 *  - All internal values are SI: metres, m/s, radians, kelvin, pascal,
 *    volts, amps, watts, seconds. Conversion to display units happens only
 *    in the UI (navmath/nm_units.h).
 *  - Latitude/longitude are double, in DEGREES (N/E positive). This is the
 *    only exception to "angles in radians", because positions are read,
 *    logged and typed by humans in degrees.
 *  - Logic code never reads a clock. Every function that depends on time
 *    takes `nd_time_ms_t now` as a parameter. This keeps it testable on the
 *    PC and replayable from logs.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Monotonic milliseconds since boot (target: esp_timer_get_time()/1000). */
typedef uint64_t nd_time_ms_t;

/** UTC time as milliseconds since 1970-01-01. 0 = unknown. */
typedef int64_t nd_utc_ms_t;

#define ND_TIME_NEVER   ((nd_time_ms_t)0)

/** Geographic position in degrees. */
typedef struct {
    double lat_deg;   /**< -90..+90, north positive */
    double lon_deg;   /**< -180..+180, east positive */
} nd_pos_t;

/** Velocity in a local east/north frame, m/s. */
typedef struct {
    double e;
    double n;
} nd_vec2_t;

/* ---- Physical constants and conversions used everywhere ------------------ */
#define ND_PI            3.14159265358979323846
#define ND_DEG2RAD(d)    ((d) * (ND_PI / 180.0))
#define ND_RAD2DEG(r)    ((r) * (180.0 / ND_PI))
#define ND_KN_TO_MS      (1852.0 / 3600.0)
#define ND_MS_TO_KN      (3600.0 / 1852.0)
#define ND_NM_TO_M       1852.0
#define ND_M_TO_NM       (1.0 / 1852.0)
#define ND_KELVIN_OFFSET 273.15

/* ---- Sources --------------------------------------------------------------
 * Every stored value records where it came from. N2K devices are tracked by
 * their 64-bit NAME through the device registry (n2k/bus); the registry index
 * is stable even if the device changes its bus address (F-N2K-4).
 */
typedef uint16_t nd_src_t;

#define ND_SRC_NONE        ((nd_src_t)0x0000)
#define ND_SRC_COMPUTED    ((nd_src_t)0x0001)  /**< calculated by this display */
#define ND_SRC_MANUAL      ((nd_src_t)0x0002)  /**< entered by the user */
#define ND_SRC_REPLAY      ((nd_src_t)0x0003)  /**< from a replayed log */
#define ND_SRC_N2K_BASE    ((nd_src_t)0x0100)  /**< + device registry index (0..252) */
#define ND_SRC_BLE_BASE    ((nd_src_t)0x0200)  /**< + Victron device slot (0..7) */

#define ND_SRC_N2K(idx)    ((nd_src_t)(ND_SRC_N2K_BASE + (idx)))
#define ND_SRC_BLE(slot)   ((nd_src_t)(ND_SRC_BLE_BASE + (slot)))
#define ND_SRC_IS_N2K(s)   (((s) & 0xFF00) == ND_SRC_N2K_BASE)
#define ND_SRC_IS_BLE(s)   (((s) & 0xFF00) == ND_SRC_BLE_BASE)
#define ND_SRC_INDEX(s)    ((uint16_t)((s) & 0x00FF))

/** Result codes for logic modules (no esp_err_t outside platform code). */
typedef enum {
    ND_OK = 0,
    ND_ERR_ARG,        /**< invalid argument */
    ND_ERR_RANGE,      /**< value outside valid range / "not available" */
    ND_ERR_FORMAT,     /**< malformed input (frame, record, file) */
    ND_ERR_INCOMPLETE, /**< more data needed (e.g. fast packet in progress) */
    ND_ERR_FULL,       /**< table or buffer full */
    ND_ERR_NOT_FOUND,
    ND_ERR_STATE,      /**< call not valid in the current state */
    ND_ERR_IO,         /**< platform I/O failure (SD, NVS, bus) */
} nd_err_t;

#ifdef __cplusplus
}
#endif
