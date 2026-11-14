/**
 * @file vic_parse.h
 * @brief Victron Instant Readout (BLE "extra manufacturer data") parser.
 *
 * Pure C, no heap, no clocks. Decrypts and decodes one advertisement into a
 * typed record with SI values (NAN = "not available"). Supported record
 * types: 0x02 battery monitor (BMV-712), 0x08 AC charger (Blue Smart IP22),
 * 0x0F Orion XS.
 *
 * Input layout (manufacturer-specific AD data, company id included):
 *   [0..1]  0xE1 0x02          company id 0x02E1 (little endian)
 *   [2]     0x10               Victron "product advertisement"
 *   [3]     (length/unused, ignored)
 *   [4..5]  model id, little endian
 *   [6]     record type
 *   [7..8]  nonce / IV, little endian
 *   [9]     key-check byte (= key[0])
 *   [10..]  AES-128-CTR encrypted record payload
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VIC_COMPANY_ID 0x02E1u

typedef enum {
    VIC_REC_BATTERY_MONITOR = 0x02,
    VIC_REC_AC_CHARGER      = 0x08,
    VIC_REC_ORION_XS        = 0x0F,
} vic_rec_type_t;

/** "Not available" marker for 8-bit state / error fields. */
#define VIC_U8_NA 0xFF

/** Device-state values (VE.Direct "operation mode"). */
enum {
    VIC_STATE_OFF = 0, VIC_STATE_LOW_POWER = 1, VIC_STATE_FAULT = 2,
    VIC_STATE_BULK = 3, VIC_STATE_ABSORPTION = 4, VIC_STATE_FLOAT = 5,
    VIC_STATE_STORAGE = 6, VIC_STATE_EQUALIZE = 7, VIC_STATE_INVERTING = 9,
    VIC_STATE_POWER_SUPPLY = 11, VIC_STATE_STARTING_UP = 245,
    VIC_STATE_REPEATED_ABSORPTION = 246, VIC_STATE_RECONDITION = 247,
    VIC_STATE_BATTERY_SAFE = 248, VIC_STATE_ACTIVE = 249,
    VIC_STATE_EXTERNAL_CONTROL = 252,
};

/** Off-reason bit mask values (Orion XS). */
enum {
    VIC_OFF_NO_INPUT_POWER      = 0x001,
    VIC_OFF_SWITCH              = 0x002,
    VIC_OFF_DEVICE_MODE         = 0x004,
    VIC_OFF_REMOTE_INPUT        = 0x008,
    VIC_OFF_PROTECTION          = 0x010,
    VIC_OFF_PAYGO               = 0x020,
    VIC_OFF_BMS                 = 0x040,
    VIC_OFF_ENGINE_SHUTDOWN     = 0x080,
    VIC_OFF_ANALYSING_INPUT     = 0x100,
};

/** Battery-monitor alarm-reason bit mask values. */
enum {
    VIC_ALARM_LOW_VOLTAGE = 1u << 0, VIC_ALARM_HIGH_VOLTAGE = 1u << 1,
    VIC_ALARM_LOW_SOC = 1u << 2, VIC_ALARM_LOW_STARTER = 1u << 3,
    VIC_ALARM_HIGH_STARTER = 1u << 4, VIC_ALARM_LOW_TEMP = 1u << 5,
    VIC_ALARM_HIGH_TEMP = 1u << 6, VIC_ALARM_MID_VOLTAGE = 1u << 7,
};

typedef enum {
    VIC_AUX_STARTER_VOLTAGE = 0,
    VIC_AUX_MIDPOINT_VOLTAGE = 1,
    VIC_AUX_TEMPERATURE = 2,
    VIC_AUX_NONE = 3,
} vic_aux_mode_t;

/** Battery monitor (0x02). */
typedef struct {
    double   ttg_s;          /**< time to go, s (NAN = n/a or infinite) */
    double   voltage_v;
    uint16_t alarm;          /**< VIC_ALARM_* bit mask */
    vic_aux_mode_t aux_mode;
    double   starter_v;      /**< NAN unless aux_mode == STARTER_VOLTAGE (may be negative) */
    double   midpoint_v;     /**< NAN unless aux_mode == MIDPOINT_VOLTAGE */
    double   temperature_k;  /**< NAN unless aux_mode == TEMPERATURE */
    double   current_a;      /**< positive = charging the battery */
    double   consumed_ah;    /**< zero or negative, as VictronConnect shows it */
    double   soc_pct;        /**< 0..100 */
} vic_bmv_t;

/** Orion XS DC-DC converter (0x0F). */
typedef struct {
    uint8_t  state;          /**< VIC_STATE_*, VIC_U8_NA = n/a */
    uint8_t  error;          /**< charger error code, 0 = none, VIC_U8_NA = n/a */
    double   output_v, output_a, input_v, input_a;
    uint32_t off_reason;     /**< VIC_OFF_* bit mask */
} vic_orion_t;

/** AC charger (0x08). Outputs 2 and 3 are parsed but unused on the IP22 12/30 (1). */
typedef struct {
    uint8_t  state;
    uint8_t  error;
    double   batt_v[3];
    double   batt_a[3];
    double   temperature_k;
    double   ac_a;
} vic_charger_t;

typedef struct {
    vic_rec_type_t type;
    uint16_t model_id;       /**< Victron product id (e.g. 0xA389) */
    uint16_t iv;             /**< nonce of this advertisement */
    union {
        vic_bmv_t     bmv;
        vic_orion_t   orion;
        vic_charger_t charger;
    } u;
} vic_record_t;

/**
 * Check, decrypt and decode one advertisement.
 *
 * @return ND_OK; ND_ERR_ARG on NULL; ND_ERR_FORMAT for a wrong company id /
 *         prefix, a short buffer or an unsupported record type;
 *         ND_ERR_STATE when the key-check byte does not match key[0]
 *         (wrong key).
 */
nd_err_t vic_parse_adv(const uint8_t *mfr_data, size_t len, const uint8_t key[16],
                       vic_record_t *out);

/** True for states in which a DC-DC converter / charger is delivering
 *  power: bulk, absorption, float, storage, equalize, repeated absorption,
 *  recondition. Off, fault, n/a etc. are false. (F-VIC-7) */
bool vic_state_is_charging(uint8_t state);

/** Short English name of a device state ("Bulk"), "Unknown" if not in table. */
const char *vic_state_name(uint8_t state);

/** Name of a charger error code ("Battery temperature too high"); unknown
 *  codes return "Unknown error" (the UI may append the number). */
const char *vic_charger_error_name(uint8_t code);

/** Name of one off-reason bit (mask with exactly one bit set), else NULL. */
const char *vic_off_reason_bit_name(uint32_t bit);

/** Write the names of all set off-reason bits, comma separated, into buf.
 *  Empty mask gives "None". Always NUL-terminated (if size > 0). */
void vic_off_reason_describe(uint32_t mask, char *buf, size_t size);

#ifdef __cplusplus
}
#endif
