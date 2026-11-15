/**
 * @file ais.h
 * @brief AIS target table, CPA/TCPA and risk levels (SPEC section 7, 6.8).
 *
 * Pure C. No clocks (time is a parameter), no malloc, no ESP-IDF. The target
 * table lives in caller-provided storage (target: PSRAM). Not thread safe:
 * call every function from one task, or lock outside. Rules are documented in
 * README.md.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "nd_types.h"
#include "nd_fields.h"
#include "nd_events.h"
#include "bd.h"
#include "n2k_pgn.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AIS_MAX_TARGETS 300        /**< F-AIS-1: size the caller's storage with this */
#define AIS_NAME_MAX    N2K_AIS_NAME_MAX
#define AIS_CALL_MAX    N2K_AIS_CALL_MAX

/** Risk level, ordered by urgency (higher = more urgent). */
typedef enum {
    AIS_RISK_NONE = 0,
    AIS_RISK_WARNING,      /**< amber, single chime */
    AIS_RISK_PROXIMITY,    /**< alarm */
    AIS_RISK_DANGER,       /**< alarm */
    AIS_RISK_SART          /**< SART / MOB / EPIRB, cannot be suppressed */
} ais_risk_t;

typedef enum {
    AIS_SPECIAL_NONE = 0,
    AIS_SPECIAL_SART,      /**< MMSI 970xxxxxx */
    AIS_SPECIAL_MOB,       /**< MMSI 972xxxxxx */
    AIS_SPECIAL_EPIRB      /**< MMSI 974xxxxxx */
} ais_special_t;

typedef struct {
    /* F-AIS-7 thresholds */
    double danger_cpa_m;        /**< default 0.5 NM */
    double danger_tcpa_s;       /**< default 12 min */
    double warn_cpa_m;          /**< default 1.0 NM */
    double warn_tcpa_s;         /**< default 20 min */
    double prox_range_m;        /**< default 0.25 NM */
    /* F-AIS-8 */
    double rest_speed_mps;      /**< "at rest" below this SOG, default 0.5 kn */
    uint32_t harbour_ms;        /**< harbour mode duration, default 1 h; 0 = no timer (on until switched off) */
    bool rest_suppresses_proximity; /**< both at rest also mutes the proximity rule (default false) */
    bool aton_alarms;           /**< AtoN can raise Danger/Warning/Proximity (default false) */
    /* F-AIS-9 */
    double ack_cpa_delta_m;     /**< re-trigger when CPA is this much smaller, default 0.2 NM */
    double ack_tcpa_ratio;      /**< re-trigger when TCPA <= ratio * TCPA at ack, default 0.5 */
    /* F-AIS-2 */
    uint32_t lost_a_ms;         /**< default 3 min */
    uint32_t lost_b_ms;         /**< default 6 min (also unknown class) */
    uint32_t lost_aton_ms;      /**< default 10 min */
    uint32_t remove_factor;     /**< removed after factor x lost time, default 2 */
    /* 6.8 position plausibility */
    double jump_speed_mps;      /**< implied speed above this = "pos?", default 50 kn */
    double jump_dist_m;         /**< deviation from the extrapolated position above this, default 1 NM */
    uint8_t pos_consistent_reports; /**< consistent reports to clear "pos?", default 3 */
    /* anti-chatter */
    double   own_v_tau_s;       /**< EMA time constant of the own velocity used for CPA, default 10 s (0 = off) */
    uint32_t own_v_gap_ms;      /**< smoothing restarts after a gap longer than this, default 10 s */
    double   hyst_dist_factor;  /**< a CPA/range level is kept until the value exceeds limit x this, default 1.15 */
    double   hyst_tcpa_s;       /**< a TCPA limit is extended by this while the level is held, default 120 s */
    uint32_t min_dwell_ms;      /**< a level is lowered only after the lower level held this long, default 15 s */
} ais_config_t;

/** One target. Public so the UI can read it; only ais.c writes it. */
typedef struct {
    uint32_t mmsi;              /**< 0 = free slot */
    double   lat_deg, lon_deg;  /**< position of the last position report (not extrapolated) */
    nd_time_ms_t t_pos;         /**< time of the last position report; 0 = none */
    nd_time_ms_t t_seen;        /**< time of the last message of any kind */
    float    sog_mps, cog_rad, heading_rad;  /**< NAN if n/a */
    float    length_m, beam_m;                /**< NAN if n/a */
    /* computed by ais_step (at the step time, from the extrapolated position) */
    float    range_m;           /**< NAN until own position and the target position are known */
    float    bearing_rad;       /**< true bearing from own ship */
    float    cpa_m;             /**< valid only if cpa_valid */
    float    tcpa_s;            /**< NAN unless cpa_valid */
    float    ack_cpa_m, ack_tcpa_s;
    char     name[AIS_NAME_MAX];
    char     call_sign[AIS_CALL_MAX];
    uint8_t  cls;               /**< n2k_ais_class_t */
    uint8_t  nav_status;        /**< valid if nav_status_valid */
    uint8_t  ship_type;         /**< AIS ship type; for AtoN the AtoN type */
    uint8_t  risk;              /**< ais_risk_t (the raw level, also while silenced) */
    uint8_t  acked_risk;        /**< level at ack time, valid while silenced */
    uint8_t  special;           /**< ais_special_t */
    uint8_t  pos_ok_cnt;        /**< consistent reports since the jump */
    uint8_t  lower_max;         /**< highest raw level seen while a lowering is pending */
    bool     lowering;          /**< a lower level is pending (dwell timer running) */
    uint32_t lower_since_ms;    /**< (uint32) time the lowering started */
    bool     has_pos, nav_status_valid, ship_type_valid;
    bool     pos_suspect;       /**< "pos?" (6.8): excluded from risk until consistent */
    bool     lost;              /**< F-AIS-2: greyed */
    bool     cpa_valid;         /**< converging (TCPA >= 0): CPA/TCPA are meaningful */
    bool     silenced;          /**< acknowledged (F-AIS-9) and not re-triggered */
} ais_target_t;

typedef struct {
    ais_config_t     cfg;
    ais_target_t    *tgt;
    uint16_t         cap;
    uint16_t         count;
    nd_event_sink_fn sink;
    void            *sink_ctx;
    bool             harbour;
    nd_time_ms_t     harbour_until;
    bool             own_valid;     /**< own position valid at the last step */
    bool             cpa_on_ep;     /**< own position/velocity are EP (GNSS rejected or lost) */
    nd_vec2_t        own_v_s;       /**< smoothed own velocity (m/s) */
    bool             own_v_valid;
    nd_time_ms_t     own_v_t;
} ais_t;

typedef enum { AIS_SORT_RANGE = 0, AIS_SORT_TCPA, AIS_SORT_RISK } ais_sort_t;

/** Fill `cfg` with the SPEC defaults. */
void ais_config_default(ais_config_t *cfg);

/**
 * Initialise. `storage` has room for `capacity` targets (use AIS_MAX_TARGETS,
 * placed in PSRAM); it is cleared. `cfg` may be NULL (defaults). `sink` may be NULL.
 * ND_ERR_ARG for NULL storage, capacity 0 or capacity > 65535.
 */
nd_err_t ais_init(ais_t *ais, ais_target_t *storage, size_t capacity,
                  const ais_config_t *cfg, nd_event_sink_fn sink, void *sink_ctx);

/** Replace the configuration (takes effect at the next step). */
void ais_set_config(ais_t *ais, const ais_config_t *cfg);

/**
 * Merge an AIS message (N2K_K_AIS_POS / _ATON / _STATIC) into the table by MMSI.
 * @return ND_OK stored (also base-station UTC, which is ignored),
 *         ND_ERR_ARG NULL, ND_ERR_FORMAT not an AIS message or MMSI invalid,
 *         ND_ERR_FULL table full and every target is protected (message dropped).
 */
nd_err_t ais_on_message(ais_t *ais, const n2k_decoded_t *msg, nd_time_ms_t now);

/**
 * 1 Hz: timers, extrapolation, range/bearing/CPA/TCPA, risk levels, events.
 * Own ship = BEST_LAT/LON/SOG/COG from `snap`. If own position is stale or the
 * integrity state is EP_INVALID, range/CPA/risk keep their last values (own_valid=false).
 */
void ais_step(ais_t *ais, const bd_snapshot_t *snap, nd_time_ms_t now);

/** Acknowledge a target's alarm (F-AIS-9). ND_ERR_NOT_FOUND, or ND_ERR_STATE if it has no
 *  risk or is a SART/MOB/EPIRB (cannot be silenced here). */
nd_err_t ais_ack(ais_t *ais, uint32_t mmsi);

/** Harbour mode (F-AIS-8): on = mute everything except SART for cfg.harbour_ms from `now`. */
void     ais_set_harbour_mode(ais_t *ais, bool on, nd_time_ms_t now);
bool     ais_harbour_mode(const ais_t *ais, nd_time_ms_t now);
#define AIS_HARBOUR_FOREVER  UINT64_MAX   /**< harbour_until value for "no timer" */
#define AIS_HARBOUR_NO_TIMER UINT32_MAX   /**< ais_harbour_remaining_ms(): on without a timer */
/** Remaining ms of harbour mode, 0 if off, AIS_HARBOUR_NO_TIMER if on without a timer. */
uint32_t ais_harbour_remaining_ms(const ais_t *ais, nd_time_ms_t now);

/** true if own position was valid at the last step. */
bool ais_own_valid(const ais_t *ais);
/** true if the CPA is based on EP (GNSS rejected or lost): show "CPA based on EP". */
bool ais_cpa_based_on_ep(const ais_t *ais);

/* ---- UI queries ------------------------------------------------------------- */

size_t ais_count(const ais_t *ais);                       /**< targets in the table (incl. lost) */
size_t ais_count_within_nm(const ais_t *ais, double nm);  /**< not lost, range <= nm */
const ais_target_t *ais_find(const ais_t *ais, uint32_t mmsi);
const ais_target_t *ais_target_at(const ais_t *ais, uint16_t slot);  /**< NULL if free/out of range */
/**
 * Write the slots of the targets in view order to `slots` (at most `max`), return how many.
 * RANGE: nearest first. TCPA: converging targets by TCPA, then the rest by range.
 * RISK: highest level first (SART, Danger, Proximity, Warning), then lost last, then by range.
 * Lost targets come last for RANGE and TCPA. Unknown values sort last.
 */
size_t ais_sorted(const ais_t *ais, ais_sort_t order, uint16_t *slots, size_t max);
/** Age of the last position report (or of the last message if there is no position), ms. */
nd_time_ms_t ais_age_ms(const ais_target_t *t, nd_time_ms_t now);
/** 970/972/974 prefix check. */
ais_special_t ais_special_from_mmsi(uint32_t mmsi);

#ifdef __cplusplus
}
#endif
