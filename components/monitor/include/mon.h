/**
 * @file mon.h
 * @brief Threshold alarm monitor (SPEC §8, F-DEP-2, F-VIC-8, F-VIC-9 errors).
 *
 * Pure C11. No clocks (time is a parameter), no malloc, no hardware. Reads a
 * bd_snapshot_t and raises/clears the alarms nobody else owns through
 * alm_raise / alm_clear. Single task use (the nav task, under app_lock()).
 * See README.md for every rule.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "nd_types.h"
#include "bd.h"
#include "alm.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Every tunable. SI units. mon_config_default() gives the SPEC values. */
typedef struct {
    double debounce_s;      /**< condition must hold this long to raise, and to clear (5) */

    bool   shallow_en;      /**< SHALLOW_WATER (and the "set draft" hint) */
    double shallow_m;       /**< alarm when DEPTH_KEEL < this (2.5) */
    double depth_hyst_m;    /**< clears above shallow_m + hyst; deep clears below deep_m - hyst (0.3) */
    bool   deep_en;         /**< DEEP_WATER, default off */
    double deep_m;          /**< alarm when DEPTH_KEEL > this (30) */

    bool   soc_en;          /**< BATT_SOC_LOW */
    double soc_low;         /**< fraction, alarm below (0.20) */
    double soc_hyst;        /**< fraction (0.02) */
    bool   vlow_en;         /**< BATT_VOLT_LOW */
    double v_low;           /**< alarm below (12.8 V, LiFePO4) */
    bool   vhigh_en;        /**< BATT_VOLT_HIGH */
    double v_high;          /**< alarm above (14.6 V) */
    double volt_hyst;       /**< V (0.1) */
    bool   starter_en;      /**< STARTER_BATT_LOW, only while the engine is not ON */
    double starter_v_low;   /**< alarm below (12.2 V, lead-acid) */

    bool   vicerr_en;       /**< VICTRON_ERROR (key 1 Orion, key 2 IP22) */

    bool   n2k_en;          /**< N2K_BUS_SILENT */
    double n2k_silent_s;    /**< frame counter unchanged for this long (5). Not debounced further. */

    bool   ais_unrel_en;    /**< AIS_UNRELIABLE: AIS CPA computed from an uncertain EP */
    double ais_unrel_m;     /**< raise when EP uncertainty r(t) > this in EP mode (0.5 NM) */
    double ais_unrel_hyst_m;/**< clears below ais_unrel_m - hyst (0.1 NM) */

    bool   data_en;         /**< DATA_MISSING while underway */
    double underway_ms;     /**< BEST_SOG (or STW) above this = underway (1 kn) */
} mon_config_t;

/** Instance key of VICTRON_ERROR. */
#define MON_VIC_KEY_ORION 1u
#define MON_VIC_KEY_IP22  2u

typedef enum {
    MON_R_SHALLOW, MON_R_DEEP, MON_R_SOC, MON_R_VLOW, MON_R_VHIGH, MON_R_STARTER,
    MON_R_VIC_ORION, MON_R_VIC_IP22, MON_R_N2K,
    MON_R_DATA_HDG, MON_R_DATA_STW, MON_R_DATA_WIND, MON_R_DATA_DEPTH, MON_R_DRAFT,
    MON_R_AIS_UNREL,
    MON_R_COUNT
} mon_rule_t;

typedef struct {
    bool         on;            /**< alarm raised by this rule */
    bool         bad_set, ok_set;
    nd_time_ms_t bad_t, ok_t;   /**< start of the current bad / ok streak */
} mon_rule_state_t;

/** Instance state (caller provides storage; fields are private). */
typedef struct {
    mon_config_t     cfg;
    mon_rule_state_t r[MON_R_COUNT];
    bool             seen[ND_F_COUNT];  /**< field was fresh at least once (no instrument = no alarm) */
    bool             n2k_init;
    uint32_t         n2k_last_frames;
    nd_time_ms_t     n2k_change_t;
} mon_t;

void mon_config_default(mon_config_t *cfg);

/** Initialise. cfg NULL = defaults. No alarms are raised. */
void mon_init(mon_t *m, const mon_config_t *cfg);

/** Replace the configuration (settings changed). Alarms of rules that became disabled are cleared. */
void mon_set_config(mon_t *m, const mon_config_t *cfg, nd_time_ms_t now);

/**
 * One cycle (1 Hz nominal).
 * @param n2k_frames count of received N2K frames (any value that changes whenever
 *        a frame arrives; wraps are fine). The monitor does not depend on n2k.
 */
void mon_step(mon_t *m, const bd_snapshot_t *snap, uint32_t n2k_frames, nd_time_ms_t now);

/** true if the rule currently has its alarm raised. */
bool mon_rule_active(const mon_t *m, mon_rule_t r);

#ifdef __cplusplus
}
#endif
