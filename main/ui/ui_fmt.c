/* Data access and formatting helpers (SPEC 3.3: stale -> "---"; units from settings via navmath). */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "nm_units.h"
#include "ui_priv.h"

static ui_units_t s_units;
static nd_utc_ms_t s_utc;

void ui_fmt_tick(nd_utc_ms_t utc)
{
    s_utc = utc;
    s_units.speed = (set_unit_speed_t)set_get_i(SET_UNIT_SPEED);
    s_units.wind = (set_unit_speed_t)set_get_i(SET_UNIT_WIND);
    s_units.dist = (set_unit_dist_t)set_get_i(SET_UNIT_DIST);
    s_units.depth = (set_unit_depth_t)set_get_i(SET_UNIT_DEPTH);
    s_units.temp = (set_unit_temp_t)set_get_i(SET_UNIT_TEMP);
    s_units.hdg_ref = (set_hdg_ref_t)set_get_i(SET_HDG_REF_DISPLAY);
    s_units.coord = (set_coord_fmt_t)set_get_i(SET_COORD_FORMAT);
}

const ui_units_t *ui_units(void) { return &s_units; }
nd_utc_ms_t ui_utc(void) { return s_utc; }

bool ui_get(const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now, double *v)
{
    if (!s || (unsigned)f >= ND_F_COUNT) {
        return false;
    }
    const nd_value_t *nv = &s->f[f];
    if (!bd_is_fresh(nv, f, now) || isnan(nv->v)) {
        return false;
    }
    if (v) {
        *v = nv->v;
    }
    return true;
}

static bool nodata(char *buf, size_t n)
{
    snprintf(buf, n, UI_NODATA);
    return false;
}

bool ui_fmt_num(char *buf, size_t n, const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now, double scale, int decimals)
{
    double v;
    if (!ui_get(s, f, now, &v)) {
        return nodata(buf, n);
    }
    snprintf(buf, n, "%.*f", decimals, v * scale);
    return true;
}

bool ui_fmt_speed(char *buf, size_t n, const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now)
{
    double v;
    if (!ui_get(s, f, now, &v)) {
        return nodata(buf, n);
    }
    snprintf(buf, n, "%.1f", ui_field_is_wind(f) ? ui_wind_disp(v) : ui_speed_disp(v));
    return true;
}

static double conv_speed(set_unit_speed_t u, double ms)
{
    switch (u) {
    case SET_SPEED_MS:  return ms;
    case SET_SPEED_KMH: return ms * 3.6;
    default:            return nm_ms_to_kn(ms);
    }
}

bool ui_field_is_wind(nd_field_t f)
{
    return f == ND_F_AWS || f == ND_F_TWS || f == ND_F_GWS || f == ND_F_TWS_EXT || f == ND_F_GWS_EXT;
}

double ui_wind_disp(double ms) { return conv_speed(s_units.wind, ms); }

void ui_fmt_wind_ms(char *buf, size_t n, double ms)
{
    if (isnan(ms)) {
        nodata(buf, n);
        return;
    }
    snprintf(buf, n, "%.1f", ui_wind_disp(ms));
}

double ui_speed_disp(double ms) { return conv_speed(s_units.speed, ms); }

void ui_fmt_speed_ms(char *buf, size_t n, double ms)
{
    if (isnan(ms)) {
        nodata(buf, n);
        return;
    }
    snprintf(buf, n, "%.1f", ui_speed_disp(ms));
}

bool ui_fmt_depth(char *buf, size_t n, const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now)
{
    double v;
    if (!ui_get(s, f, now, &v)) {
        return nodata(buf, n);
    }
    if (s_units.depth == SET_DEPTH_FT) {
        v *= 3.280839895;
    }
    snprintf(buf, n, "%.1f", v);
    return true;
}

bool ui_fmt_temp(char *buf, size_t n, const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now)
{
    double v;
    if (!ui_get(s, f, now, &v)) {
        return nodata(buf, n);
    }
    v = nm_k_to_c(v);
    if (s_units.temp == SET_TEMP_F) {
        v = v * 9.0 / 5.0 + 32.0;
    }
    snprintf(buf, n, "%.1f", v);
    return true;
}

bool ui_fmt_angle(char *buf, size_t n, const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now)
{
    double v;
    if (!ui_get(s, f, now, &v)) {
        return nodata(buf, n);
    }
    double d = fmod(nm_rad_to_deg(v), 360.0);
    if (d < 0) {
        d += 360.0;
    }
    int di = (int)(d + 0.5);
    if (di >= 360) {
        di = 0;
    }
    snprintf(buf, n, "%03d", di);
    return true;
}

bool ui_fmt_rel_angle(char *buf, size_t n, const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now)
{
    double v;
    if (!ui_get(s, f, now, &v)) {
        return nodata(buf, n);
    }
    double d = nm_rad_to_deg(v);
    while (d > 180.0) d -= 360.0;
    while (d <= -180.0) d += 360.0;
    snprintf(buf, n, "%+.0f", d);
    return true;
}

bool ui_fmt_pct(char *buf, size_t n, const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now)
{
    return ui_fmt_num(buf, n, s, f, now, 100.0, 0);
}

void ui_fmt_dist_m(char *buf, size_t n, double metres)
{
    if (s_units.dist == SET_DIST_KM) {
        double km = metres / 1000.0;
        snprintf(buf, n, km < 10.0 ? "%.2f" : "%.1f", km);
    } else {
        double nm = nm_m_to_nm(metres);
        snprintf(buf, n, nm < 10.0 ? "%.2f" : "%.1f", nm);
    }
}

static const char *speed_unit_txt(set_unit_speed_t u)
{
    return u == SET_SPEED_MS ? "m/s" : u == SET_SPEED_KMH ? "km/h" : "kn";
}
const char *ui_unit_speed(void) { return speed_unit_txt(s_units.speed); }
const char *ui_unit_wind(void) { return speed_unit_txt(s_units.wind); }
const char *ui_unit_dist(void) { return s_units.dist == SET_DIST_KM ? "km" : "NM"; }
const char *ui_unit_depth(void) { return s_units.depth == SET_DEPTH_FT ? "ft" : "m"; }
const char *ui_unit_temp(void) { return s_units.temp == SET_TEMP_F ? "F" : "C"; }

void ui_fmt_hms(char *buf, size_t n, double seconds)
{
    if (!(seconds >= 0.0)) {
        snprintf(buf, n, UI_NODATA);
        return;
    }
    unsigned total = (unsigned)seconds;
    if (total >= 3600u) {
        snprintf(buf, n, "%u:%02u", total / 3600u, (total / 60u) % 60u);
    } else {
        snprintf(buf, n, "%u:%02u", total / 60u, total % 60u);
    }
}

bool ui_fmt_lat(char *buf, size_t n, const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now)
{
    double v;
    if (!ui_get(s, f, now, &v) || nm_format_lat(buf, n, v, (nm_ll_fmt_t)s_units.coord) < 0) {
        return nodata(buf, n);
    }
    return true;
}

bool ui_fmt_lon(char *buf, size_t n, const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now)
{
    double v;
    if (!ui_get(s, f, now, &v) || nm_format_lon(buf, n, v, (nm_ll_fmt_t)s_units.coord) < 0) {
        return nodata(buf, n);
    }
    return true;
}
