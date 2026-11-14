#include "nm_angle.h"
#include <math.h>
#include "nd_types.h"

#define TWO_PI (2.0 * ND_PI)

double nm_wrap_2pi(double a)
{
    if (!isfinite(a)) return NAN;
    double r = fmod(a, TWO_PI);
    if (r < 0.0) r += TWO_PI;
    if (r >= TWO_PI) r = 0.0;   /* tiny negative + 2pi can round up to 2pi */
    return r;
}

double nm_wrap_pi(double a)
{
    if (!isfinite(a)) return NAN;
    double r = nm_wrap_2pi(a);
    if (r > ND_PI) r -= TWO_PI;
    return r;
}

double nm_angle_diff(double a, double b)
{
    return nm_wrap_pi(a - b);
}

void nm_circ_init(nm_circ_t *c)
{
    c->sum_sin = c->sum_cos = c->sum_w = 0.0;
    c->n = 0;
}

void nm_circ_add(nm_circ_t *c, double angle, double weight)
{
    if (!c || !isfinite(angle) || !isfinite(weight) || weight <= 0.0) return;
    c->sum_sin += weight * sin(angle);
    c->sum_cos += weight * cos(angle);
    c->sum_w += weight;
    c->n++;
}

double nm_circ_mean(const nm_circ_t *c)
{
    if (!c || c->n == 0) return NAN;
    if (hypot(c->sum_sin, c->sum_cos) < 1e-9 * c->sum_w) return NAN;
    return nm_wrap_2pi(atan2(c->sum_sin, c->sum_cos));
}

double nm_circ_r(const nm_circ_t *c)
{
    if (!c || c->n == 0 || c->sum_w <= 0.0) return NAN;
    return hypot(c->sum_sin, c->sum_cos) / c->sum_w;
}

double nm_circ_mean_array(const double *angles, size_t n)
{
    nm_circ_t c;
    nm_circ_init(&c);
    for (size_t i = 0; i < n; i++) nm_circ_add(&c, angles[i], 1.0);
    return nm_circ_mean(&c);
}
