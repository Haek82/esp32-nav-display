#include "nm_cpa.h"
#include <math.h>

nd_err_t nm_cpa(nd_vec2_t rel_pos_m, nd_vec2_t own_v, nd_vec2_t tgt_v,
                double *cpa_m, double *tcpa_s)
{
    if (!cpa_m || !tcpa_s) return ND_ERR_ARG;
    *cpa_m = NAN;
    *tcpa_s = NAN;
    if (!isfinite(rel_pos_m.e) || !isfinite(rel_pos_m.n) ||
        !isfinite(own_v.e) || !isfinite(own_v.n) ||
        !isfinite(tgt_v.e) || !isfinite(tgt_v.n)) return ND_ERR_ARG;

    double vx = tgt_v.e - own_v.e;
    double vy = tgt_v.n - own_v.n;
    double range = hypot(rel_pos_m.e, rel_pos_m.n);
    double v2 = vx * vx + vy * vy;

    if (v2 < NM_CPA_PARALLEL_MS * NM_CPA_PARALLEL_MS) {
        *cpa_m = range;
        *tcpa_s = NAN;
        return ND_OK;
    }
    double t = -(rel_pos_m.e * vx + rel_pos_m.n * vy) / v2;
    *tcpa_s = t;
    if (t <= 0.0) {
        *cpa_m = range;
        if (t == 0.0) *tcpa_s = 0.0;   /* avoid -0.0 */
    } else {
        *cpa_m = hypot(rel_pos_m.e + vx * t, rel_pos_m.n + vy * t);
    }
    return ND_OK;
}
