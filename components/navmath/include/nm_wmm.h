/**
 * @file nm_wmm.h
 * @brief Magnetic declination (variation) from the World Magnetic Model 2025.
 */
#pragma once
#include "nd_types.h"
#ifdef __cplusplus
extern "C" {
#endif

#define NM_WMM_EPOCH       2025.0
#define NM_WMM_VALID_UNTIL 2030.0   /**< exclusive */

/**
 * Magnetic declination (east positive) at a place and time.
 * @param lat_deg       geodetic latitude, -90..90
 * @param lon_deg       longitude, degrees east (any value; wrapped)
 * @param alt_m         height above the WGS-84 ellipsoid, metres (0 is fine at sea)
 * @param decimal_year  e.g. 2026.45; valid 2025.0 <= t < 2030.0
 * @param decl_rad      out: declination in radians, (-pi, pi]
 * @return ND_OK; ND_ERR_RANGE if the date is outside the model validity or
 *         the latitude is outside +-90; ND_ERR_ARG for NULL or non-finite input.
 *
 * The declination is not meaningful (and WMM itself warns) within ~1300 km
 * of the magnetic poles; the function still returns a value there.
 */
nd_err_t nm_wmm_declination(double lat_deg, double lon_deg, double alt_m,
                            double decimal_year, double *decl_rad);

/** Decimal year from a UTC time in ms since 1970 (0 or negative -> NAN). */
double nm_wmm_decimal_year(nd_utc_ms_t utc_ms);

#ifdef __cplusplus
}
#endif
