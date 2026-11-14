/**
 * @file n2k_name.h
 * @brief ISO 11783 / NMEA 2000 64-bit NAME (PGN 60928) and manufacturer codes.
 *
 * Layout (canboat 9.2.0, PGN 60928): bits 0-20 unique number, 21-31
 * manufacturer code, 32-34 device instance lower, 35-39 device instance upper,
 * 40-47 device function, 48 reserved, 49-55 device class, 56-59 system
 * instance, 60-62 industry group, 63 arbitrary address capable.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Manufacturer codes, from canboat MANUFACTURER_CODE lookup (v9.2.0). */
#define N2K_MFR_AIRMAR       135
#define N2K_MFR_LOWRANCE     140
#define N2K_MFR_GARMIN       229
#define N2K_MFR_ACTISENSE    273
#define N2K_MFR_NAVICO       275
#define N2K_MFR_VICTRON      358
#define N2K_MFR_ORCA         1151   /**< "Orca Technologies" */
#define N2K_MFR_RAYMARINE    1851
#define N2K_MFR_FURUNO       1855
#define N2K_MFR_SIMRAD       1857

#define N2K_INDUSTRY_MARINE  4

typedef struct {
    uint32_t unique_number;       /**< 21 bit */
    uint16_t manufacturer_code;   /**< 11 bit */
    uint8_t  device_instance;     /**< 8 bit: (upper << 3) | lower */
    uint8_t  device_function;     /**< 8 bit */
    uint8_t  reserved;            /**< 1 bit, kept so that encode(decode(x)) == x */
    uint8_t  device_class;        /**< 7 bit */
    uint8_t  system_instance;     /**< 4 bit */
    uint8_t  industry_group;      /**< 3 bit; 4 = marine */
    bool     arbitrary_address;   /**< arbitrary address capable */
    uint64_t raw;                 /**< the 64-bit NAME as decoded (set by decode only) */
} n2k_name_t;

/** Unpack a 64-bit NAME. */
n2k_name_t n2k_name_decode(uint64_t raw);

/** Pack the fields into a 64-bit NAME (fields are masked to their widths; `raw` is ignored). */
uint64_t n2k_name_encode(const n2k_name_t *name);

/** Read a NAME from 8 payload bytes (little endian, as in PGN 60928). */
uint64_t n2k_name_from_bytes(const uint8_t b[8]);

/** Write a NAME as 8 little-endian bytes. */
void n2k_name_to_bytes(uint64_t raw, uint8_t b[8]);

/** Manufacturer name for a code, or NULL if the code is not in the table. */
const char *n2k_manufacturer_name(uint16_t code);

/** Like n2k_manufacturer_name() but never NULL ("Unknown"). */
const char *n2k_manufacturer_name_or_unknown(uint16_t code);

#ifdef __cplusplus
}
#endif
