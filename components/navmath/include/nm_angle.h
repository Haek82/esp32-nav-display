/**
 * @file nm_angle.h
 * @brief Angle normalisation and circular statistics (radians).
 */
#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/** Wrap to [0, 2*pi). Non-finite in -> NAN out. */
double nm_wrap_2pi(double a);
/** Wrap to (-pi, pi]. Non-finite in -> NAN out. */
double nm_wrap_pi(double a);
/** Signed difference a - b wrapped to (-pi, pi] (positive = a is clockwise of b). */
double nm_angle_diff(double a, double b);

/** Running accumulator for the circular mean (e.g. 10-min TWD average). */
typedef struct {
    double sum_sin;
    double sum_cos;
    double sum_w;   /**< sum of weights */
    unsigned n;     /**< number of samples */
} nm_circ_t;

void nm_circ_init(nm_circ_t *c);
/** Add an angle with weight w (> 0; use 1.0 for a plain mean). Non-finite angles are ignored. */
void nm_circ_add(nm_circ_t *c, double angle, double weight);
/** Mean direction in [0, 2*pi), or NAN if empty or the resultant is ~0 (opposite angles). */
double nm_circ_mean(const nm_circ_t *c);
/** Mean resultant length 0..1 (1 = all equal; low = scattered). NAN if empty. */
double nm_circ_r(const nm_circ_t *c);
/** Convenience: circular mean of an array (non-finite entries ignored). */
double nm_circ_mean_array(const double *angles, size_t n);

#ifdef __cplusplus
}
#endif
