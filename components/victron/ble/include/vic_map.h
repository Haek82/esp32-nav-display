/**
 * @file vic_map.h
 * @brief Victron record -> boatdata mapper, per-slot status table and the
 *        "seen but unconfigured device" list (T26, pure C).
 *
 * Slots are the settings slots: 0 = BMV-712 (record 0x02), 1 = Orion XS (0x0F),
 * 2 = IP22 (0x08). The source id of every value is ND_SRC_BLE(slot).
 *
 * "Not available" (NAN) values are NOT written to boatdata: the field simply
 * goes stale (SPEC 3.3). This includes time-to-go while "infinite", and
 * state / error bytes equal to VIC_U8_NA. The starter voltage is written only
 * when the BMV aux input is in starter-voltage mode.
 *
 * Thread safety: all functions take one internal mutex (nd_port); safe to call
 * from the NimBLE task and the UI task. bd_set is called without that mutex.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nd_types.h"
#include "vic_parse.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VIC_SLOTS          3
#define VIC_UNCONF_MAX     8      /**< capacity of the unconfigured-device list */
#define VIC_RATE_WINDOW_MS 60000u

typedef enum {
    VIC_ERR_NONE = 0,
    VIC_ERR_WRONG_KEY,     /**< key-check byte mismatch (vic_parse_adv: ND_ERR_STATE) */
    VIC_ERR_FORMAT,        /**< malformed / unsupported advertisement */
    VIC_ERR_TYPE,          /**< record type does not match what the slot is for */
} vic_err_t;

typedef struct {
    bool         configured;
    bool         seen;           /**< at least one advert received since configured */
    nd_time_ms_t last_seen;      /**< any advert from this MAC (also bad ones) */
    nd_time_ms_t last_ok;        /**< last advert that decoded and was mapped; 0 = never */
    int8_t       rssi;           /**< dBm of the last advert */
    uint16_t     adverts_per_min;
    vic_err_t    last_err;       /**< cleared by the next good advert */
    uint16_t     model_id;       /**< from the last good record, 0 = unknown */
} vic_slot_status_t;

typedef struct {
    uint8_t      mac[6];         /**< text order (AA:BB:CC:DD:EE:FF -> {AA,..,FF}) */
    uint16_t     model_id;
    uint8_t      rec_type;
    int8_t       rssi;
    nd_time_ms_t last_seen;
} vic_unconf_t;

/** Record type a slot expects; 0 for an invalid slot. */
uint8_t vic_slot_rec_type(int slot);

/** Clear status and unconfigured list; creates the mutex on first call. */
void vic_map_init(void);

/** Mark a slot (un)configured. Resets its status when the flag changes. */
void vic_map_set_configured(int slot, bool configured);

/**
 * Map a decoded record into boatdata and update the slot status.
 * @return ND_OK; ND_ERR_ARG (bad slot / NULL); ND_ERR_FORMAT if the record type
 *         does not match the slot (nothing written, last_err = VIC_ERR_TYPE).
 */
nd_err_t vic_map_record(int slot, const vic_record_t *rec, int rssi, nd_time_ms_t now);

/**
 * Note an advert from a configured slot that failed to parse.
 * @param parse_err result of vic_parse_adv: ND_ERR_STATE = wrong key, else format.
 */
void vic_map_note_error(int slot, nd_err_t parse_err, int rssi, nd_time_ms_t now);

/** Copy the status of a slot (adverts_per_min evaluated at `now`). */
bool vic_map_get_status(int slot, vic_slot_status_t *out, nd_time_ms_t now);

/**
 * Read model id and record type from a raw advert without a key.
 * @return true if the buffer looks like a Victron product advertisement.
 */
bool vic_peek_adv(const uint8_t *mfr, size_t len, uint16_t *model_id, uint8_t *rec_type);

/** Remember an unconfigured Victron device (dedupe by MAC; oldest evicted when full). */
void vic_map_note_unconfigured(const uint8_t mac[6], uint16_t model_id, uint8_t rec_type,
                               int rssi, nd_time_ms_t now);

/** Number of entries, and copy of entry i (0 = most recently seen). */
int  vic_map_unconf_count(void);
bool vic_map_unconf_get(int i, vic_unconf_t *out);
void vic_map_unconf_clear(void);

#ifdef __cplusplus
}
#endif
