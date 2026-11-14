/**
 * @file nm_geo.h
 * @brief Geodesy: great-circle distance/bearing, dead reckoning, local
 *        tangent plane (LTP) and polar vectors.
 *
 * Distance and bearing use a sphere of radius 6371008.8 m (haversine); the
 * error against WGS-84 is at most ~0.5 % (about 0.2 % at 60N), far below the
 * accuracy of the inputs for a chart-table display. The LTP and dead
 * reckoning use the WGS-84 radii of curvature at the origin, so they are
 * accurate to well under 1 m over the ranges they are used at.
 */
#pragma once
#include <stdbool.h>
#include "nd_types.h"
#ifdef __cplusplus
extern "C" {
#endif

#define NM_EARTH_RADIUS_M 6371008.8

/** Great-circle distance in metres. NAN if an input is not finite. */
double nm_distance_m(nd_pos_t a, nd_pos_t b);
/** Initial great-circle bearing a -> b, radians [0, 2pi). 0 if a == b. NAN on bad input. */
double nm_bearing_rad(nd_pos_t a, nd_pos_t b);
/** Advance `start` by velocity v_ms (east/north, m/s) for dt_s seconds (may be negative). */
nd_pos_t nm_dead_reckon(nd_pos_t start, nd_vec2_t v_ms, double dt_s);

/** Local tangent plane: equirectangular projection with WGS-84 radii at the origin. */
typedef struct {
    nd_pos_t origin;
    double m_per_deg_lat;
    double m_per_deg_lon;
} nm_ltp_t;

void nm_ltp_init(nm_ltp_t *ltp, nd_pos_t origin);
/** Metres east/north of the origin. Longitude difference is wrapped over +-180. */
nd_vec2_t nm_ltp_to_xy(const nm_ltp_t *ltp, nd_pos_t p);
nd_pos_t  nm_ltp_from_xy(const nm_ltp_t *ltp, nd_vec2_t xy);

/** Velocity vector from speed and bearing (radians, clockwise from north). */
nd_vec2_t nm_vec_from_polar(double speed, double bearing_rad);
/** Speed and bearing [0, 2pi) of a vector (bearing 0 when speed is 0). Either pointer may be NULL. */
void nm_vec_to_polar(nd_vec2_t v, double *speed, double *bearing_rad);

#ifdef __cplusplus
}
#endif
