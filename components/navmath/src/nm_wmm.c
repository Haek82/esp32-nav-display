/*
 * WMM spherical-harmonic evaluation (declination only).
 * Algorithm: WMM Technical Report (Chulliat et al.), geodetic -> geocentric
 * conversion, Schmidt semi-normalised associated Legendre functions with
 * theta-derivatives, secular variation applied linearly from the epoch.
 */
#include "nm_wmm.h"
#include <math.h>
#include "wmm2025_cof.h"

#define WGS84_A_KM   6378.137
#define WGS84_F      (1.0 / 298.257223563)
#define REF_RADIUS   6371.2   /* geomagnetic reference radius, km */

double nm_wmm_decimal_year(nd_utc_ms_t utc_ms)
{
    if (utc_ms <= 0) return NAN;
    double days = (double)utc_ms / 86400000.0;          /* since 1970-01-01 */
    /* civil date from days (Howard Hinnant's algorithm) */
    long long z = (long long)floor(days) + 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    long long doe = z - era * 146097;
    long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = yoe + era * 400;
    long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long long mp = (5 * doy + 2) / 153;
    long long m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    long long ym = y - 1;   /* days since 1970-01-01 of Jan 1 of year y */
    long long era0 = ym / 400;
    long long yoe0 = ym - era0 * 400;
    long long doe0 = yoe0 * 365 + yoe0 / 4 - yoe0 / 100 + 306;
    long long d_start = era0 * 146097 + doe0 - 719468;
    bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
    return (double)y + (days - (double)d_start) / (leap ? 366.0 : 365.0);
}

nd_err_t nm_wmm_declination(double lat_deg, double lon_deg, double alt_m,
                            double decimal_year, double *decl_rad)
{
    if (!decl_rad) return ND_ERR_ARG;
    *decl_rad = NAN;
    if (!isfinite(lat_deg) || !isfinite(lon_deg) || !isfinite(alt_m) ||
        !isfinite(decimal_year)) return ND_ERR_ARG;
    if (lat_deg < -90.0 || lat_deg > 90.0) return ND_ERR_RANGE;
    if (decimal_year < NM_WMM_EPOCH || decimal_year >= NM_WMM_VALID_UNTIL) return ND_ERR_RANGE;

    /* geodetic -> geocentric spherical */
    const double e2 = WGS84_F * (2.0 - WGS84_F);
    double phi = ND_DEG2RAD(lat_deg);
    double sphi = sin(phi), cphi = cos(phi);
    double h_km = alt_m / 1000.0;
    double rc = WGS84_A_KM / sqrt(1.0 - e2 * sphi * sphi);
    double p = (rc + h_km) * cphi;
    double z = (rc * (1.0 - e2) + h_km) * sphi;
    double r = sqrt(p * p + z * z);
    double phi_c = asin(z / r);                   /* geocentric latitude */
    double theta = ND_PI / 2.0 - phi_c;           /* colatitude */
    const double eps = 1e-9;                      /* keep sin(theta) > 0 at the poles */
    if (theta < eps) theta = eps;
    if (theta > ND_PI - eps) theta = ND_PI - eps;
    double lambda = ND_DEG2RAD(fmod(lon_deg, 360.0));
    double ct = cos(theta), st = sin(theta);
    double dt = decimal_year - nm_wmm2025_epoch;

    /* Schmidt semi-normalised Legendre functions and d/dtheta */
    double P[NM_WMM_NMAX + 1][NM_WMM_NMAX + 1];
    double dP[NM_WMM_NMAX + 1][NM_WMM_NMAX + 1];
    for (int n = 0; n <= NM_WMM_NMAX; n++)
        for (int m = 0; m <= NM_WMM_NMAX; m++) { P[n][m] = 0.0; dP[n][m] = 0.0; }
    P[0][0] = 1.0;
    for (int n = 1; n <= NM_WMM_NMAX; n++) {
        for (int m = 0; m <= n; m++) {
            if (m == n) {
                if (n == 1) {
                    P[1][1] = st;
                    dP[1][1] = ct;
                } else {
                    double k = sqrt(1.0 - 1.0 / (2.0 * n));
                    P[n][n] = k * st * P[n - 1][n - 1];
                    dP[n][n] = k * (st * dP[n - 1][n - 1] + ct * P[n - 1][n - 1]);
                }
            } else {
                double den = sqrt((double)n * n - (double)m * m);
                double c2 = (n >= 2) ? sqrt(((double)n - 1) * ((double)n - 1) - (double)m * m) : 0.0;
                double p2 = (n >= 2) ? P[n - 2][m] : 0.0;
                double dp2 = (n >= 2) ? dP[n - 2][m] : 0.0;
                P[n][m] = ((2.0 * n - 1.0) * ct * P[n - 1][m] - c2 * p2) / den;
                dP[n][m] = ((2.0 * n - 1.0) * (ct * dP[n - 1][m] - st * P[n - 1][m]) - c2 * dp2) / den;
            }
        }
    }

    double cm[NM_WMM_NMAX + 1], sm[NM_WMM_NMAX + 1];
    for (int m = 0; m <= NM_WMM_NMAX; m++) {
        cm[m] = cos(m * lambda);
        sm[m] = sin(m * lambda);
    }

    double x_sph = 0.0;   /* north, geocentric */
    double y_sph = 0.0;   /* east */
    double z_sph = 0.0;   /* down */
    double ar = REF_RADIUS / r;
    double arn = ar * ar;   /* (a/r)^(n+2), starts at n = 0 */
    int idx = 0;
    for (int n = 1; n <= NM_WMM_NMAX; n++) {
        arn *= ar;
        for (int m = 0; m <= n; m++, idx++) {
            const nm_wmm_coef_t *c = &nm_wmm2025_cof[idx];
            double g = c->g + dt * c->gd;
            double h = c->h + dt * c->hd;
            double t1 = g * cm[m] + h * sm[m];
            double t2 = g * sm[m] - h * cm[m];
            x_sph += arn * t1 * dP[n][m];
            y_sph += arn * (double)m * t2 * P[n][m] / st;
            z_sph -= arn * (n + 1.0) * t1 * P[n][m];
        }
    }

    /* rotate to geodetic */
    double psi = phi_c - phi;
    double x = x_sph * cos(psi) - z_sph * sin(psi);
    double y = y_sph;
    *decl_rad = atan2(y, x);
    return ND_OK;
}
