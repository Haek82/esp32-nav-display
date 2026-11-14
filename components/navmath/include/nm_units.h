/**
 * @file nm_units.h
 * @brief Unit conversions, Beaufort scale and lat/lon formatting.
 */
#pragma once
#include <stddef.h>
#include "nd_types.h"
#ifdef __cplusplus
extern "C" {
#endif

static inline double nm_ms_to_kn(double ms)   { return ms * ND_MS_TO_KN; }
static inline double nm_kn_to_ms(double kn)   { return kn * ND_KN_TO_MS; }
static inline double nm_m_to_nm(double m)     { return m * ND_M_TO_NM; }
static inline double nm_nm_to_m(double nm)    { return nm * ND_NM_TO_M; }
static inline double nm_rad_to_deg(double r)  { return ND_RAD2DEG(r); }
static inline double nm_deg_to_rad(double d)  { return ND_DEG2RAD(d); }
static inline double nm_k_to_c(double k)      { return k - ND_KELVIN_OFFSET; }
static inline double nm_c_to_k(double c)      { return c + ND_KELVIN_OFFSET; }

/** Beaufort force 0..12 from wind speed in m/s (WMO lower limits). Negative/NAN -> 0. */
int nm_beaufort(double ms);
/** Short English description, e.g. "Gentle breeze". Out of range -> "". */
const char *nm_beaufort_name(int force);

/** Degree sign used in formatted positions. UTF-8 by default; override with
 *  -DNM_DEG_STR="\"\\xB0\"" if the display font uses a different encoding. */
#ifndef NM_DEG_STR
#define NM_DEG_STR "\xC2\xB0"
#endif

/** Position formats (SPEC F-POS-1). */
typedef enum {
    NM_LL_DDM = 0,   /**< DD deg MM.mmm' N   (default) */
    NM_LL_DD,        /**< DD.ddddd deg N */
    NM_LL_DMS        /**< DD deg MM' SS.s" N */
} nm_ll_fmt_t;

/** Recommended buffer size for the format functions. */
#define NM_LL_BUF 24

/**
 * Format latitude / longitude. The value is rounded to the displayed
 * resolution first, so minutes/seconds never print as 60 (59.9999999 deg
 * N -> `60 00.000' N`). Latitude uses 2 degree digits, longitude 3.
 * NAN or out-of-range -> "---".
 * @return number of characters written (excluding NUL), or -1 on invalid
 *         value/buffer (buffer then holds "---" if it fits).
 */
int nm_format_lat(char *buf, size_t n, double lat_deg, nm_ll_fmt_t fmt);
int nm_format_lon(char *buf, size_t n, double lon_deg, nm_ll_fmt_t fmt);

#ifdef __cplusplus
}
#endif
