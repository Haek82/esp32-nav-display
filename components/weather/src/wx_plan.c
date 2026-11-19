/* Pure helpers of the weather fetch service, see wx_plan.h. */
#include "wx_plan.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Howard Hinnant's civil date algorithms (proleptic Gregorian). */
static int32_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

static void civil_from_days(int32_t z, int *y, unsigned *m, unsigned *d)
{
    z += 719468;
    const int era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int yy = (int)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yy + (*m <= 2);
}

int32_t wx_days_of(uint32_t utc_s) { return (int32_t)(utc_s / 86400u); }

void wx_window(uint32_t utc_s, int range_days, uint32_t *start, uint32_t *end)
{
    uint32_t h = utc_s - utc_s % 3600u;
    int hours = range_days * 24;
    if (hours > WX_MODEL_HOURS) {
        hours = WX_MODEL_HOURS;
    }
    if (hours < 1) {
        hours = 1;
    }
    if (start) {
        *start = h >= WX_PAST_HOURS * 3600u ? h - WX_PAST_HOURS * 3600u : 0;
    }
    if (end) {
        *end = h + (uint32_t)hours * 3600u;
    }
}

void wx_fmt_day(uint32_t utc_s, char *buf, size_t cap)
{
    int y;
    unsigned m, d;
    civil_from_days(wx_days_of(utc_s), &y, &m, &d);
    snprintf(buf, cap, "%04d-%02u-%02u", y, m, d);
}

unsigned wx_hhmm(uint32_t utc_s)
{
    unsigned s = utc_s % 86400u;
    return (s / 3600u) * 100u + (s % 3600u) / 60u;
}

void wx_fmt_iso(uint32_t utc_s, char *buf, size_t cap)
{
    int y;
    unsigned m, d;
    civil_from_days(wx_days_of(utc_s), &y, &m, &d);
    unsigned s = utc_s % 86400u;
    snprintf(buf, cap, "%04d-%02u-%02uT%02u:%02u:%02uZ", y, m, d, s / 3600u, (s % 3600u) / 60u, s % 60u);
}

void wx_obs_window(uint32_t utc_s, uint32_t *start, uint32_t *end)
{
    uint32_t e = utc_s - utc_s % 600u;
    if (end) {
        *end = e;
    }
    if (start) {
        *start = e >= WX_OBS_WINDOW_MIN * 60u ? e - WX_OBS_WINDOW_MIN * 60u : 0;
    }
}

void wx_obs_bbox(double lat, double lon, double radius_nm, double *min_lon, double *min_lat, double *max_lon, double *max_lat)
{
    double dlat = radius_nm / 60.0;
    double la = fabs(lat) > 85.0 ? 85.0 : fabs(lat);
    double dlon = dlat / cos(la * 3.14159265358979323846 / 180.0);
    double a = lat - dlat, b = lat + dlat, c = lon - dlon, d = lon + dlon;
    if (a < -90.0) a = -90.0;
    if (b > 90.0) b = 90.0;
    if (c < -180.0) c = -180.0;
    if (d > 180.0) d = 180.0;
    if (min_lat) *min_lat = a;
    if (max_lat) *max_lat = b;
    if (min_lon) *min_lon = c;
    if (max_lon) *max_lon = d;
}

int wx_build_obs_url(double lat, double lon, double radius_nm, uint32_t utc_s, char *buf, size_t cap)
{
    if (!(lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0) || !(radius_nm >= 1.0 && radius_nm <= 200.0) ||
        utc_s < 600u) {
        return -1;
    }
    double x0, y0, x1, y1;
    uint32_t s, e;
    char t0[24], t1[24];
    wx_obs_bbox(lat, lon, radius_nm, &x0, &y0, &x1, &y1);
    wx_obs_window(utc_s, &s, &e);
    wx_fmt_iso(s, t0, sizeof t0);
    wx_fmt_iso(e, t1, sizeof t1);
    int n = snprintf(buf, cap, "%s?service=WFS&version=2.0.0&request=getFeature&storedquery_id=%s"
                     "&bbox=%.3f,%.3f,%.3f,%.3f&starttime=%s&endtime=%s&timestep=10&parameters=%s",
                     WX_HOST_OPENDATA, WX_QUERY_OBS, x0, y0, x1, y1, t0, t1, WX_PARAMS_OBS);
    return (n > 0 && (size_t)n < cap) ? n : -1;
}

int wx_build_url(wx_file_t kind, double lat, double lon, uint32_t start, uint32_t end, char *buf, size_t cap)
{
    const char *q, *par;
    if (kind == WXF_FORECAST) {
        q = WX_QUERY_FORECAST;
        par = WX_PARAMS_FORECAST;
    } else if (kind == WXF_WAVES) {
        q = WX_QUERY_WAVES;
        par = WX_PARAMS_WAVES;
    } else {
        return -1;
    }
    if (!(lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0) || end <= start) {
        return -1;
    }
    char t0[24], t1[24];
    wx_fmt_iso(start, t0, sizeof t0);
    wx_fmt_iso(end, t1, sizeof t1);
    int n = snprintf(buf, cap, "%s?service=WFS&version=2.0.0&request=getFeature&storedquery_id=%s"
                     "&latlon=%.4f,%.4f&timestep=60&starttime=%s&endtime=%s&parameters=%s",
                     WX_HOST_OPENDATA, q, lat, lon, t0, t1, par);
    return (n > 0 && (size_t)n < cap) ? n : -1;
}

int wx_file_name(wx_file_t kind, unsigned hhmm, unsigned warn_idx, bool part, char *buf, size_t cap)
{
    int n;
    const char *ps = part ? ".part" : "";
    if (hhmm > 2359) {
        return -1;
    }
    switch (kind) {
    case WXF_FORECAST: n = snprintf(buf, cap, "forecast-%04u.xml%s", hhmm, ps); break;
    case WXF_WAVES:    n = snprintf(buf, cap, "waves-%04u.xml%s", hhmm, ps); break;
    case WXF_RSS:      n = snprintf(buf, cap, "rss-%04u.xml%s", hhmm, ps); break;
    case WXF_WARN:     n = snprintf(buf, cap, "warn-%04u-%u.xml%s", hhmm, warn_idx, ps); break;
    case WXF_META:     n = snprintf(buf, cap, "meta-%04u.txt%s", hhmm, ps); break;
    case WXF_OBS:      n = snprintf(buf, cap, "obs-%04u.xml%s", hhmm, ps); break;
    default: return -1;
    }
    return (n > 0 && (size_t)n < cap) ? n : -1;
}

int wx_path(const char *root, const char *day, const char *name, char *buf, size_t cap)
{
    int n = snprintf(buf, cap, "%s/%s/%s", root, day, name);
    return (n > 0 && (size_t)n < cap) ? n : -1;
}

static bool digits(const char *s, int n)
{
    for (int i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
    }
    return true;
}

static unsigned num(const char *s, int n)
{
    unsigned v = 0;
    while (n--) {
        v = v * 10 + (unsigned)(*s++ - '0');
    }
    return v;
}

wx_file_t wx_name_parse(const char *name, unsigned *hhmm, unsigned *warn_idx, bool *part)
{
    static const struct { const char *pre; wx_file_t k; const char *ext; } t[] = {
        {"forecast-", WXF_FORECAST, ".xml"}, {"waves-", WXF_WAVES, ".xml"}, {"rss-", WXF_RSS, ".xml"},
        {"warn-", WXF_WARN, ".xml"},         {"meta-", WXF_META, ".txt"},
        {"obs-", WXF_OBS, ".xml"},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        size_t pl = strlen(t[i].pre);
        if (strncmp(name, t[i].pre, pl) != 0) {
            continue;
        }
        const char *p = name + pl;
        if (!digits(p, 4)) {
            return WXF_NONE;
        }
        unsigned hm = num(p, 4);
        if (hm / 100 > 23 || hm % 100 > 59) {
            return WXF_NONE;
        }
        p += 4;
        unsigned idx = 0;
        if (t[i].k == WXF_WARN) {
            if (*p++ != '-' || !digits(p, 1)) {
                return WXF_NONE;
            }
            const char *q = p;
            while (digits(q, 1) && q - p < 3) {
                q++;
            }
            idx = num(p, (int)(q - p));
            p = q;
        }
        if (strncmp(p, t[i].ext, strlen(t[i].ext)) != 0) {
            return WXF_NONE;
        }
        p += strlen(t[i].ext);
        bool is_part = false;
        if (strcmp(p, ".part") == 0) {
            is_part = true;
        } else if (*p) {
            return WXF_NONE;
        }
        if (hhmm) *hhmm = hm;
        if (warn_idx) *warn_idx = idx;
        if (part) *part = is_part;
        return t[i].k;
    }
    return WXF_NONE;
}

bool wx_day_parse(const char *day, int32_t *days)
{
    if (!day || strlen(day) != 10 || !digits(day, 4) || day[4] != '-' || !digits(day + 5, 2) || day[7] != '-' ||
        !digits(day + 8, 2)) {
        return false;
    }
    int y = (int)num(day, 4);
    unsigned m = num(day + 5, 2), d = num(day + 8, 2);
    if (y < 2000 || y > 2200 || m < 1 || m > 12 || d < 1 || d > 31) {
        return false;
    }
    int32_t z = days_from_civil(y, m, d);
    int y2;
    unsigned m2, d2;
    civil_from_days(z, &y2, &m2, &d2);
    if (y2 != y || m2 != m || d2 != d) {
        return false;                       /* 31 February and the like */
    }
    if (days) {
        *days = z;
    }
    return true;
}

int32_t wx_stamp(int32_t days, unsigned hhmm)
{
    return days * 1440 + (int32_t)((hhmm / 100) * 60 + hhmm % 100);
}

uint32_t wx_stamp_utc(int32_t stamp) { return (uint32_t)stamp * 60u; }

bool wx_day_expired(const char *day, int32_t today_days, int hist_days)
{
    int32_t d;
    if (!wx_day_parse(day, &d)) {
        return false;
    }
    return d < today_days - hist_days;
}

uint8_t wx_warn_select(wx_cap_t *caps, uint8_t n)
{
    bool any_hit = false;
    int best = -1;
    for (uint8_t i = 0; i < n; i++) {
        if (caps[i].relevant) {
            any_hit = true;
        } else if (caps[i].near_km >= 0.0f && caps[i].near_km <= WX_NEAR_KM &&
                   (best < 0 || caps[i].near_km < caps[best].near_km)) {
            best = i;
        }
    }
    char code[WX_METAREA_MAX] = "";
    if (!any_hit && best >= 0) {
        memcpy(code, caps[best].near_metarea, sizeof code);
    }
    uint8_t j = 0;
    for (uint8_t i = 0; i < n; i++) {
        bool keep;
        if (any_hit) {
            keep = caps[i].relevant;
        } else {
            keep = best >= 0 && !caps[i].relevant && caps[i].near_km >= 0.0f && caps[i].near_km <= WX_NEAR_KM &&
                   strcmp(caps[i].near_metarea, code) == 0;
        }
        if (!keep) {
            continue;
        }
        if (j != i) {
            caps[j] = caps[i];
        }
        caps[j].nearest = !any_hit;
        j++;
    }
    for (uint8_t i = j; i < n; i++) {
        memset(&caps[i], 0, sizeof caps[i]);
    }
    return j;
}

bool wx_warn_alive(uint32_t expires_utc, uint32_t utc_s)
{
    return expires_utc == 0 || utc_s == 0 || expires_utc > utc_s;
}

uint32_t wx_next_fetch(uint32_t now_s, uint32_t interval_min, uint32_t backoff_s)
{
    uint32_t wait = interval_min * 60u;
    if (backoff_s > 0 && backoff_s < wait) {
        wait = backoff_s;                   /* retry sooner than the normal interval, never later */
    }
    return now_s + wait;
}

/* ---- Meta ----------------------------------------------------------------------------------------- */
int wx_meta_format(const wx_meta_t *m, char *buf, size_t cap)
{
    int n = snprintf(buf, cap,
                     "v=1\nutc=%lu\nlat=%.5f\nlon=%.5f\nfc=%lu\nwv=%lu\nfc_ok=%u\nwv_ok=%u\nwarn_ok=%u\n"
                     "sea=%u\nrel=%u\nfiles=%u\nrssi=%d\nbytes=%lu\nms=%lu\nminfree=%lu\nobs_ok=%u\nobs_n=%u\nobs=%lu\n",
                     (unsigned long)m->fetch_utc, m->lat, m->lon, (unsigned long)m->fc_analysis,
                     (unsigned long)m->wv_analysis, m->fc_ok, m->wv_ok, m->warn_ok, m->n_sea, m->n_rel,
                     m->n_files, m->rssi, (unsigned long)m->bytes, (unsigned long)m->duration_ms,
                     (unsigned long)m->int_min_ever, m->obs_ok, m->obs_n, (unsigned long)m->obs_utc);
    return (n > 0 && (size_t)n < cap) ? n : -1;
}

bool wx_meta_parse(const char *text, wx_meta_t *m)
{
    memset(m, 0, sizeof *m);
    bool ver = false, have_utc = false, have_lat = false, have_lon = false;
    const char *p = text;
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t ll = e ? (size_t)(e - p) : strlen(p);
        char line[48];
        if (ll > 0 && ll < sizeof line) {
            memcpy(line, p, ll);
            line[ll] = 0;
            char *eq = strchr(line, '=');
            if (eq) {
                *eq++ = 0;
                const char *k = line;
                unsigned long u = strtoul(eq, NULL, 10);
                if (!strcmp(k, "v")) ver = (u == 1);
                else if (!strcmp(k, "utc")) { m->fetch_utc = (uint32_t)u; have_utc = u > 0; }
                else if (!strcmp(k, "lat")) { m->lat = strtod(eq, NULL); have_lat = true; }
                else if (!strcmp(k, "lon")) { m->lon = strtod(eq, NULL); have_lon = true; }
                else if (!strcmp(k, "fc")) m->fc_analysis = (uint32_t)u;
                else if (!strcmp(k, "wv")) m->wv_analysis = (uint32_t)u;
                else if (!strcmp(k, "fc_ok")) m->fc_ok = u != 0;
                else if (!strcmp(k, "wv_ok")) m->wv_ok = u != 0;
                else if (!strcmp(k, "warn_ok")) m->warn_ok = u != 0;
                else if (!strcmp(k, "sea")) m->n_sea = (uint8_t)(u > 255 ? 255 : u);
                else if (!strcmp(k, "rel")) m->n_rel = (uint8_t)(u > 255 ? 255 : u);
                else if (!strcmp(k, "files")) m->n_files = (uint8_t)(u > 255 ? 255 : u);
                else if (!strcmp(k, "rssi")) m->rssi = (int8_t)strtol(eq, NULL, 10);
                else if (!strcmp(k, "bytes")) m->bytes = (uint32_t)u;
                else if (!strcmp(k, "ms")) m->duration_ms = (uint32_t)u;
                else if (!strcmp(k, "minfree")) m->int_min_ever = (uint32_t)u;
                else if (!strcmp(k, "obs_ok")) m->obs_ok = u != 0;
                else if (!strcmp(k, "obs_n")) m->obs_n = (uint8_t)(u > 255 ? 255 : u);
                else if (!strcmp(k, "obs")) m->obs_utc = (uint32_t)u;
            }
        }
        if (!e) {
            break;
        }
        p = e + 1;
    }
    return ver && have_utc && have_lat && have_lon && fabs(m->lat) <= 90.0 && fabs(m->lon) <= 180.0;
}
