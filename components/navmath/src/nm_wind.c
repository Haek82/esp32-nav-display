#include "nm_wind.h"
#include <math.h>
#include "nm_angle.h"

#define WIND_EPS 1e-6   /* m/s: below this the wind direction is undefined */

/* Wind velocity relative to a frame moving with boat velocity (bx fwd, by stbd)
 * in boat axes, given apparent wind. Returns speed and from-angle (boat frame). */
static void wind_rel(double aws, double awa, double bx, double by,
                     double *spd, double *from_rel)
{
    /* apparent air velocity (relative to boat) = -(aws cos, aws sin);
     * air velocity in the other frame = apparent + boat velocity.
     * from-angle = direction of the negated velocity. */
    double fx = aws * cos(awa) - bx;
    double fy = aws * sin(awa) - by;
    *spd = hypot(fx, fy);
    *from_rel = (*spd < WIND_EPS) ? NAN : atan2(fy, fx);
}

nd_err_t nm_true_wind(double aws, double awa, double stw, double heel,
                      bool heel_correct, double *tws, double *twa)
{
    if (!tws || !twa) return ND_ERR_ARG;
    *tws = NAN;
    *twa = NAN;
    if (!isfinite(aws) || !isfinite(awa) || !isfinite(stw) || aws < 0.0) return ND_ERR_ARG;
    if (heel_correct && isfinite(heel)) {
        awa = atan2(sin(awa), cos(awa) * cos(heel));
    }
    double ang;
    wind_rel(aws, awa, stw, 0.0, tws, &ang);
    *twa = isfinite(ang) ? nm_wrap_pi(ang) : NAN;
    return ND_OK;
}

double nm_wind_direction(double twa, double hdg_true)
{
    return nm_wrap_2pi(hdg_true + twa);
}

nd_err_t nm_ground_wind(double aws, double awa, double hdg_true, double sog,
                        double cog, double *gws, double *gwd)
{
    if (!gws || !gwd) return ND_ERR_ARG;
    *gws = NAN;
    *gwd = NAN;
    if (!isfinite(aws) || !isfinite(awa) || !isfinite(hdg_true) ||
        !isfinite(sog) || !isfinite(cog) || aws < 0.0) return ND_ERR_ARG;
    double rel = cog - hdg_true;   /* course over ground relative to the bow */
    double ang;
    wind_rel(aws, awa, sog * cos(rel), sog * sin(rel), gws, &ang);
    *gwd = isfinite(ang) ? nm_wrap_2pi(hdg_true + ang) : NAN;
    return ND_OK;
}

double nm_vmg(double stw, double twa)
{
    return stw * cos(twa);
}
