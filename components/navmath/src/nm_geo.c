#include "nm_geo.h"
#include <math.h>
#include "nm_angle.h"

#define WGS84_A  6378137.0
#define WGS84_E2 0.00669437999014

static bool pos_ok(nd_pos_t p)
{
    return isfinite(p.lat_deg) && isfinite(p.lon_deg);
}

double nm_distance_m(nd_pos_t a, nd_pos_t b)
{
    if (!pos_ok(a) || !pos_ok(b)) return NAN;
    double la = ND_DEG2RAD(a.lat_deg), lb = ND_DEG2RAD(b.lat_deg);
    double dlat = lb - la;
    double dlon = ND_DEG2RAD(b.lon_deg - a.lon_deg);
    double s1 = sin(dlat / 2.0), s2 = sin(dlon / 2.0);
    double h = s1 * s1 + cos(la) * cos(lb) * s2 * s2;
    if (h > 1.0) h = 1.0;
    return 2.0 * NM_EARTH_RADIUS_M * asin(sqrt(h));
}

double nm_bearing_rad(nd_pos_t a, nd_pos_t b)
{
    if (!pos_ok(a) || !pos_ok(b)) return NAN;
    double la = ND_DEG2RAD(a.lat_deg), lb = ND_DEG2RAD(b.lat_deg);
    double dlon = ND_DEG2RAD(b.lon_deg - a.lon_deg);
    double y = sin(dlon) * cos(lb);
    double x = cos(la) * sin(lb) - sin(la) * cos(lb) * cos(dlon);
    if (x == 0.0 && y == 0.0) return 0.0;
    return nm_wrap_2pi(atan2(y, x));
}

static double wrap_lon_deg(double lon)
{
    double r = fmod(lon + 180.0, 360.0);
    if (r < 0.0) r += 360.0;
    return r - 180.0;   /* [-180, 180) */
}

void nm_ltp_init(nm_ltp_t *ltp, nd_pos_t origin)
{
    double phi = ND_DEG2RAD(origin.lat_deg);
    double s = sin(phi);
    double w = sqrt(1.0 - WGS84_E2 * s * s);
    double rn = WGS84_A / w;                                   /* prime vertical */
    double rm = WGS84_A * (1.0 - WGS84_E2) / (w * w * w);      /* meridian */
    ltp->origin = origin;
    ltp->m_per_deg_lat = rm * (ND_PI / 180.0);
    ltp->m_per_deg_lon = rn * cos(phi) * (ND_PI / 180.0);
}

nd_vec2_t nm_ltp_to_xy(const nm_ltp_t *ltp, nd_pos_t p)
{
    nd_vec2_t v;
    double dlon = wrap_lon_deg(p.lon_deg - ltp->origin.lon_deg);
    v.e = dlon * ltp->m_per_deg_lon;
    v.n = (p.lat_deg - ltp->origin.lat_deg) * ltp->m_per_deg_lat;
    return v;
}

nd_pos_t nm_ltp_from_xy(const nm_ltp_t *ltp, nd_vec2_t xy)
{
    nd_pos_t p;
    p.lat_deg = ltp->origin.lat_deg + xy.n / ltp->m_per_deg_lat;
    double dlon = (ltp->m_per_deg_lon > 1e-9) ? xy.e / ltp->m_per_deg_lon : 0.0;
    p.lon_deg = wrap_lon_deg(ltp->origin.lon_deg + dlon);
    return p;
}

nd_pos_t nm_dead_reckon(nd_pos_t start, nd_vec2_t v_ms, double dt_s)
{
    nm_ltp_t ltp;
    nd_vec2_t d = { v_ms.e * dt_s, v_ms.n * dt_s };
    nm_ltp_init(&ltp, start);
    nd_pos_t p = nm_ltp_from_xy(&ltp, d);
    if (p.lat_deg > 90.0) p.lat_deg = 90.0;
    if (p.lat_deg < -90.0) p.lat_deg = -90.0;
    return p;
}

nd_vec2_t nm_vec_from_polar(double speed, double bearing_rad)
{
    nd_vec2_t v = { speed * sin(bearing_rad), speed * cos(bearing_rad) };
    return v;
}

void nm_vec_to_polar(nd_vec2_t v, double *speed, double *bearing_rad)
{
    double s = hypot(v.e, v.n);
    if (speed) *speed = s;
    if (bearing_rad) *bearing_rad = (s > 0.0) ? nm_wrap_2pi(atan2(v.e, v.n)) : 0.0;
}
