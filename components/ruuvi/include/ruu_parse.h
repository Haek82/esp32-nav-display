/**
 * @file ruu_parse.h
 * @brief RuuviTag data format 5 (RAWv2) parser. Pure C, no heap, no clocks.
 *
 * Input: the BLE manufacturer-specific AD data INCLUDING the company id
 * (0x99 0x04, little endian for manufacturer 0x0499), then 24 payload bytes
 * big endian (format byte 5 first). Longer input is accepted.
 *
 * Values are SI (kelvin, pascal, volts) except humidity, which is a fraction
 * 0..1 (the tag sends 163.835 % as its maximum value; the parser returns it
 * as sent, the table limits it). "Not available" is NAN for the doubles and
 * a cleared has_* flag for the integers.
 *
 * Format reference: docs/SPEC.md section 18 and
 * https://docs.ruuvi.com/communication/bluetooth-advertisements/data-format-5-rawv2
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

/** Bluetooth SIG manufacturer id of Ruuvi Innovations (0x0499, little endian on air). */
#define RUU_COMPANY_ID 0x0499u

typedef struct {
    double   temp_k;         /**< kelvin, NAN = n/a */
    double   rh;             /**< relative humidity 0..1 as sent (may exceed 1), NAN = n/a */
    double   pressure_pa;    /**< pascal, NAN = n/a */
    double   batt_v;         /**< volts, NAN = n/a */
    int8_t   tx_dbm;         /**< TX power, valid only if has_tx_dbm */
    bool     has_tx_dbm;
    uint8_t  movement;       /**< movement counter, valid only if has_movement */
    bool     has_movement;
    uint16_t seq;            /**< sequence counter, valid only if has_seq */
    bool     has_seq;
    uint8_t  mac[6];         /**< tag MAC, text order, valid only if has_mac */
    bool     has_mac;
} ruu_data_t;

/**
 * Decode one data-format-5 advertisement.
 *
 * @return ND_OK; ND_ERR_ARG if mfg or out is NULL; ND_ERR_FORMAT for a wrong
 *         company id, a format byte other than 5, or fewer than 26 bytes.
 *         On error *out is not written.
 */
nd_err_t ruu_parse_adv(const uint8_t *mfg, size_t len, ruu_data_t *out);

/**
 * Dew point from temperature (kelvin) and relative humidity (0..1), Magnus
 * formula with a = 17.62, b = 243.12 degC.
 *
 * @return dew point in kelvin; NAN if an input is NAN, rh <= 0 or rh > 1.
 */
double ruu_dew_point_k(double temp_k, double rh);

#ifdef __cplusplus
}
#endif
