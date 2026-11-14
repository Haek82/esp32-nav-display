/**
 * @file nm_wind.h
 * @brief True/ground wind, TWD and VMG. SI units, radians, starboard positive.
 *
 * Wind angles are the direction the wind comes FROM, relative to the bow.
 * Leeway is ignored (STW is taken as speed along the bow).
 */
#pragma once
#include "nd_types.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * Water-referenced true wind from apparent wind and STW.
 * @param aws   apparent wind speed (m/s, >= 0)
 * @param awa   apparent wind angle (rad, starboard +, any range)
 * @param stw   speed through water (m/s)
 * @param heel  heel angle (rad, starboard +) or NAN
 * @param heel_correct  if true and heel is finite, AWA is corrected with
 *              tan(AWA_corr) = tan(AWA) / cos(heel) (SPEC F-WIND-3); AWS unchanged
 * @param tws   out: true wind speed (m/s)
 * @param twa   out: true wind angle (-pi, pi]; NAN when TWS is ~0 (direction undefined)
 * @return ND_OK, or ND_ERR_ARG on NAN/NULL inputs (outputs are then NAN).
 */
nd_err_t nm_true_wind(double aws, double awa, double stw, double heel,
                      bool heel_correct, double *tws, double *twa);

/** True wind direction (rad [0, 2pi), from-direction): heading + TWA. NAN if an input is NAN. */
double nm_wind_direction(double twa, double hdg_true);

/**
 * Ground-referenced wind from apparent wind, heading, SOG and COG.
 * @param gwd out: direction wind comes from, true, [0, 2pi); NAN when GWS ~0
 * @return ND_OK or ND_ERR_ARG.
 */
nd_err_t nm_ground_wind(double aws, double awa, double hdg_true, double sog,
                        double cog, double *gws, double *gwd);

/** Velocity made good to wind: STW * cos(TWA). */
double nm_vmg(double stw, double twa);

#ifdef __cplusplus
}
#endif
