/**
 * @file ruu_tab.h
 * @brief RuuviTag table: 8 configured tags (slots) and the list of tags heard
 *        but not configured ("nearby"). Pure C, no clocks, no heap of its own.
 *
 * Times are nd_time_ms_t as passed in by the caller. Time 0 means "never", so
 * always call with now > 0.
 *
 * Thread safety: every function takes one internal mutex (nd_port), like
 * vic_map. Safe to call from the BLE task and the UI task.
 *
 * Storage: both tables are static with EXT_RAM_BSS_ATTR (PSRAM on the target).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "nd_types.h"
#include "ruu_parse.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RUU_SLOTS          8
#define RUU_NEAR_MAX       16
#define RUU_STALE_MS       180000u   /**< a value older than this is "---" (F-RUU-7) */
#define RUU_NEAR_KEEP_MS   60000u    /**< a nearby tag not heard for this long is dropped */
#define RUU_MOVED_MS       10000u    /**< "moved just now" window */

/** One configured tag (copy). */
typedef struct {
    bool         configured;
    uint8_t      mac[6];           /**< text order */
    bool         seen;             /**< any advert since it was configured */
    nd_time_ms_t last_seen;        /**< any advert from this MAC */
    int8_t       rssi;             /**< dBm of the last advert */
    uint16_t     adverts_per_min;  /**< evaluated at the last advert (no `now` in get) */
    double       temp_k;           /**< last good value, NAN = never */
    double       rh;               /**< 0..1, limited to 1.0 */
    double       pressure_pa;
    double       batt_v;
    nd_time_ms_t temp_at;          /**< time of last good value, 0 = never */
    nd_time_ms_t rh_at;
    nd_time_ms_t pressure_at;
    nd_time_ms_t batt_at;
    nd_time_ms_t moved_at;         /**< last change of the movement counter, 0 = never */
} ruu_tag_t;

/** One unconfigured tag heard recently (copy). */
typedef struct {
    uint8_t      mac[6];           /**< text order */
    int8_t       rssi;
    double       temp_k;           /**< NAN = never */
    double       rh;
    nd_time_ms_t last_seen;
    bool         moved;            /**< movement counter changed within RUU_MOVED_MS */
} ruu_near_t;

/** Clear both tables; creates the mutex on first call. */
void ruu_tab_init(void);

/**
 * Configure a slot with a MAC, or empty it when mac is NULL.
 * Same MAC as already configured: nothing changes. Another MAC: the slot's
 * data is reset. The tag is removed from the nearby list.
 */
void ruu_tab_set_slot(int slot, const uint8_t mac[6]);

/**
 * Feed one advert.
 * @param mac  advertiser MAC, text order
 * @return the lowest configured slot (0..7) with this MAC (every slot with
 *         this MAC is updated), or -1 when the MAC is not configured. Then
 *         the tag is put in or updated in the nearby list.
 */
int ruu_tab_feed(const uint8_t mac[6], int8_t rssi, const ruu_data_t *d, nd_time_ms_t now);

/** Copy of a slot. false only for an invalid slot or NULL; an empty slot gives configured = false. */
bool ruu_tab_get(int slot, ruu_tag_t *out);

/** True if t is set and not older than RUU_STALE_MS at now. */
bool ruu_fresh(nd_time_ms_t t, nd_time_ms_t now);

/**
 * Copy the nearby tags heard within RUU_NEAR_KEEP_MS, strongest RSSI first.
 * @return number of entries written (at most max).
 */
int ruu_tab_nearby(ruu_near_t *out, int max, nd_time_ms_t now);

#ifdef __cplusplus
}
#endif
