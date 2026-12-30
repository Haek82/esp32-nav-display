/**
 * @file nd_fields.h
 * @brief Identifiers for every live quantity held in the boat data store.
 *
 * Owned by the orchestrator (T00). To add a field, ask the orchestrator:
 * the table in src/nd_fields.c must stay in the same order as this enum.
 *
 * All values are stored as double in SI units (see nd_types.h).
 * Enumerations (fix type, charger state, ...) are stored as their integer
 * value in the double.
 */
#pragma once

#include "nd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    /* ---- GNSS (raw, from the receiver; NOT the "best" position) ---------- */
    ND_F_GNSS_LAT = 0,      /**< deg */
    ND_F_GNSS_LON,          /**< deg */
    ND_F_GNSS_SOG,          /**< m/s */
    ND_F_GNSS_COG,          /**< rad, true */
    ND_F_GNSS_FIX_TYPE,     /**< nd_gnss_fix_t */
    ND_F_GNSS_SATS,         /**< count used in fix */
    ND_F_GNSS_HDOP,
    ND_F_GNSS_PDOP,
    ND_F_GNSS_ALT,          /**< m above geoid */
    ND_F_GNSS_UTC,          /**< UTC ms since epoch (as double) */
    ND_F_GNSS_SATS_VIEW,    /**< count in view (129540) */
    ND_F_GNSS_SNR_MIN,      /**< dB-Hz, min over sats in view */
    ND_F_GNSS_SNR_MAX,      /**< dB-Hz, max over sats in view */

    /* ---- Heading / attitude ---------------------------------------------- */
    ND_F_HDG_MAG,           /**< rad, magnetic (sensor) */
    ND_F_HDG_TRUE_SENSOR,   /**< rad, true as sent by the sensor (if any) */
    ND_F_VARIATION_SENSOR,  /**< rad, east positive, from 127258 / 127250 */
    ND_F_DEVIATION_SENSOR,  /**< rad, from 127250 */
    ND_F_ROT,               /**< rad/s, positive = turning to starboard */
    ND_F_ROLL,              /**< rad, positive = heel to starboard */
    ND_F_PITCH,             /**< rad, positive = bow up */

    /* ---- Water / depth / environment ------------------------------------- */
    ND_F_STW,               /**< m/s */
    ND_F_LOG_TOTAL,         /**< m (128275) */
    ND_F_LOG_TRIP,          /**< m (128275) */
    ND_F_DEPTH_TRANSDUCER,  /**< m below transducer (128267) */
    ND_F_DEPTH_OFFSET_SENSOR, /**< m, offset as sent in 128267 */
    ND_F_WATER_TEMP,        /**< K */
    ND_F_AIR_TEMP,          /**< K */
    ND_F_PRESSURE,          /**< Pa */

    /* ---- Wind as received ------------------------------------------------- */
    ND_F_AWA,               /**< rad, -pi..+pi, positive = starboard */
    ND_F_AWS,               /**< m/s */
    ND_F_TWA_EXT,           /**< rad, true wind (water ref) from another device (Orca) */
    ND_F_TWS_EXT,           /**< m/s */
    ND_F_TWD_EXT,           /**< rad, true north ref, from another device */
    ND_F_GWS_EXT,           /**< m/s ground wind from another device */
    ND_F_GWD_EXT,           /**< rad */

    /* ---- Time references --------------------------------------------------- */
    ND_F_N2K_SYS_UTC,       /**< UTC ms, 126992 */
    ND_F_AIS_BASE_UTC,      /**< UTC ms, 129793 (independent of own GNSS) */

    /* ---- Computed by this display ------------------------------------------ */
    ND_F_HDG_TRUE,          /**< rad, our true heading (mag + dev + var) */
    ND_F_VARIATION,         /**< rad, the variation we use (sensor or WMM) */
    ND_F_TWS,               /**< m/s, our true wind (water referenced) */
    ND_F_TWA,               /**< rad */
    ND_F_TWD,               /**< rad, true */
    ND_F_GWS,               /**< m/s, our ground wind */
    ND_F_GWD,               /**< rad */
    ND_F_VMG,               /**< m/s, to wind */
    ND_F_DEPTH_KEEL,        /**< m below keel */
    ND_F_DEPTH_SURFACE,     /**< m below surface */
    ND_F_BEST_LAT,          /**< deg, GNSS if trusted else EP */
    ND_F_BEST_LON,          /**< deg */
    ND_F_BEST_SOG,          /**< m/s */
    ND_F_BEST_COG,          /**< rad */
    ND_F_EP_LAT,            /**< deg */
    ND_F_EP_LON,            /**< deg */
    ND_F_EP_RADIUS,         /**< m, EP uncertainty r(t) */
    ND_F_GNSS_EP_DIST,      /**< m, |GNSS - EP| */
    ND_F_CURRENT_SET,       /**< rad, true (direction current flows towards) */
    ND_F_CURRENT_DRIFT,     /**< m/s */
    ND_F_INTEGRITY_STATE,   /**< nd_integrity_t */

    /* ---- Victron ------------------------------------------------------------ */
    ND_F_HOUSE_V,           /**< V  (BMV-712) */
    ND_F_HOUSE_I,           /**< A, positive = charging */
    ND_F_HOUSE_SOC,         /**< 0..1 */
    ND_F_HOUSE_CONSUMED_AH, /**< Ah, negative = consumed */
    ND_F_HOUSE_TTG,         /**< s, time to go */
    ND_F_HOUSE_ALARM,       /**< BMV alarm reason bits */
    ND_F_STARTER_V,         /**< V  (BMV aux input) */
    ND_F_ORION_STATE,       /**< Victron device state code */
    ND_F_ORION_ERROR,       /**< Victron charger error code */
    ND_F_ORION_OFF_REASON,  /**< Victron off-reason bits */
    ND_F_ORION_IN_V,
    ND_F_ORION_IN_I,
    ND_F_ORION_OUT_V,
    ND_F_ORION_OUT_I,
    ND_F_CHG_STATE,         /**< IP22 device state code */
    ND_F_CHG_ERROR,
    ND_F_CHG_V,
    ND_F_CHG_I,
    ND_F_CHG_TEMP,          /**< K */
    ND_F_CHG_AC_I,

    /* ---- Engine (computed, engine component) -------------------------------- */
    ND_F_ENGINE_STATE,      /**< nd_engine_state_t */
    ND_F_ENGINE_RUN_S,      /**< s, current run */

    /* ---- RuuviTags (SPEC 18). New fields go at the END: Dash tiles are stored by number. */
    ND_F_AIR_RH,            /**< 0..1, outside air */
    ND_F_CABIN_TEMP,        /**< K */
    ND_F_CABIN_RH,          /**< 0..1 */
    ND_F_PRESSURE_3H,       /**< Pa, change of ND_F_PRESSURE over the last 3 h (negative = falling); only written when 3 h of history exist */

    ND_F_COUNT
} nd_field_t;

/** GNSS fix type, as in N2K 129029 "Method". */
typedef enum {
    ND_FIX_NONE = 0,
    ND_FIX_GNSS = 1,
    ND_FIX_DGNSS = 2,
    ND_FIX_PRECISE = 3,
    ND_FIX_RTK_INT = 4,
    ND_FIX_RTK_FLOAT = 5,
    ND_FIX_ESTIMATED = 6,
    ND_FIX_MANUAL = 7,
    ND_FIX_SIMULATED = 8,
} nd_gnss_fix_t;

/** GNSS integrity state (SPEC §6.6). */
typedef enum {
    ND_INTEGRITY_UNKNOWN = 0,  /**< after boot, before 60 s of clean GNSS */
    ND_INTEGRITY_TRUSTED,
    ND_INTEGRITY_SUSPECT,
    ND_INTEGRITY_REJECTED,     /**< GNSS present but rejected; EP in use */
    ND_INTEGRITY_LOST,         /**< no GNSS data; EP in use */
    ND_INTEGRITY_EP_INVALID,   /**< no heading either; position unknown (§6.9) */
} nd_integrity_t;

typedef enum {
    ND_ENGINE_UNKNOWN = 0,
    ND_ENGINE_OFF,
    ND_ENGINE_ON,
} nd_engine_state_t;

/** Static description of a field. */
typedef struct {
    const char *key;        /**< short stable id for logs/CSV, e.g. "stw" */
    const char *unit;       /**< SI unit string, e.g. "m/s" */
    uint32_t    stale_ms;   /**< older than this = stale (shown as ---) */
} nd_field_info_t;

/** Returns the static info for a field (never NULL for valid ids). */
const nd_field_info_t *nd_field_info(nd_field_t f);

#ifdef __cplusplus
}
#endif
