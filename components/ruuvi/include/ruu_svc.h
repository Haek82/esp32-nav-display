/**
 * @file ruu_svc.h
 * @brief RuuviTag service logic: saved tags (set_ruuvi) -> tag table (ruu_tab)
 *        -> boat data. Pure C; main/app_ruuvi.c is the thin target glue.
 *
 * Mapping: the "outside air" tag writes ND_F_AIR_TEMP and ND_F_AIR_RH, the
 * "cabin" tag ND_F_CABIN_TEMP and ND_F_CABIN_RH, the barometer ND_F_PRESSURE
 * (correction applied), all with source RUU_SRC(slot). The owning tag is set
 * as the preferred source of its fields (bd_set_preferred_source), so it wins
 * over NMEA 2000 while fresh (180 s) and N2K takes over when it goes silent.
 * None of these fields is pinnable in Settings -> Data sources today.
 * Every received value also goes into the tag's history (ruu_hist), and the
 * barometer's history gives ND_F_PRESSURE_3H.
 *
 * Thread safe: one mutex, above the set_ruuvi, ruu_tab and boatdata locks.
 * bd_init() and set_ruuvi_load() come before ruu_svc_init().
 */
#pragma once

#include "nd_types.h"
#include "ruu_hist.h"
#include "ruu_tab.h"
#include "set_ruuvi.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Source id of a tag slot. BLE class (ND_SRC_IS_BLE), above the Victron slots 0..7. */
#define RUU_SRC(slot)   ((nd_src_t)(ND_SRC_BLE_BASE + 0x40 + (slot)))

/** Everything about one slot, from one call. */
typedef struct {
    set_ruuvi_tag_t cfg;          /**< saved record (cfg.used = false: empty slot) */
    ruu_tag_t       live;         /**< raw table data: last values, times, RSSI, rate, battery */
    bool            heard;        /**< an advert within RUU_STALE_MS */
    bool            moved;        /**< "moved just now" */
    double          temp_k;       /**< fresh value or NAN */
    double          rh;           /**< 0..1, fresh or NAN */
    double          pressure_pa;  /**< fresh, correction applied, or NAN */
    double          dew_k;        /**< dew point, or NAN */
} ruu_info_t;

/** Reset the tag table and apply the saved tags. */
void ruu_svc_init(nd_time_ms_t now);
/** UTC became known (utc_ms at uptime `now`): re-bases the history. Once is enough. */
void ruu_svc_clock(int64_t utc_ms, nd_time_ms_t now);
/**
 * Call about once a second: applies the saved tags if they changed (e.g. Reset
 * all), moves the history on and, once a minute, writes ND_F_PRESSURE_3H.
 */
void ruu_svc_step(nd_time_ms_t now);
/** One advertisement (manufacturer data including the company id, MAC in text order). */
void ruu_svc_adv(const uint8_t mac[6], int8_t rssi, const uint8_t *mfg, size_t len, nd_time_ms_t now);

/**
 * Add a tag to the first free slot.
 * @return ND_OK; ND_ERR_FULL (8 tags); ND_ERR_STATE (already added); ND_ERR_ARG.
 */
nd_err_t ruu_svc_add(const uint8_t mac[6], const char *name, set_ruuvi_use_t use, nd_time_ms_t now, int *slot);
/** As ruu_svc_add, but the tag is never stored (demo). */
nd_err_t ruu_svc_add_transient(const uint8_t mac[6], const char *name, set_ruuvi_use_t use,
                               nd_time_ms_t now, int *slot);
/** Change a used slot (see set_ruuvi_put). ND_ERR_NOT_FOUND for an empty slot. */
nd_err_t ruu_svc_update(int slot, const set_ruuvi_tag_t *t, nd_time_ms_t now);
/** Remove a tag; its values disappear at once. ND_ERR_NOT_FOUND for an empty slot. */
nd_err_t ruu_svc_remove(int slot, nd_time_ms_t now);

/** ruu_hist_series of a slot, with the barometer correction added to pressure. */
size_t ruu_svc_series(int slot, ruu_q_t q, int64_t span_ms, ruu_hist_point_t *out, size_t max);
/** ruu_hist_range of a slot, with the correction added to pressure. */
bool ruu_svc_range(int slot, ruu_q_t q, int64_t span_ms, double *lo, double *hi);

/** false only for a bad slot or NULL. */
bool ruu_svc_info(int slot, nd_time_ms_t now, ruu_info_t *out);
/** Added tags, and how many of them were heard within RUU_STALE_MS. */
void ruu_svc_count(nd_time_ms_t now, int *heard, int *added);

#ifdef __cplusplus
}
#endif
