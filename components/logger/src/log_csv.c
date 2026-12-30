#include "log_csv.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- names ---------------------------------------------------------------- */

static const char *const s_file_names[LOG_FILE_COUNT] = {
    "nav.csv", "wind.csv", "energy.csv", "events.csv", "engine.csv", "climate.csv"
};

const char *log_file_name(log_file_t f)
{
    return (f >= 0 && f < LOG_FILE_COUNT) ? s_file_names[f] : "";
}

static const char *const s_pos_names[LOG_POS_COUNT] = { "none", "gnss", "ep", "manual", "replay" };

const char *log_pos_source_name(log_pos_src_t p)
{
    return (p >= 0 && p < LOG_POS_COUNT) ? s_pos_names[p] : "none";
}

static const char *const s_ev_names[ND_EV_COUNT] = {
    [ND_EV_NONE] = "none",
    [ND_EV_INTEGRITY_CHANGED] = "integrity_changed",
    [ND_EV_LOG_FAILED] = "log_failed",
    [ND_EV_HEADING_LOST] = "heading_lost",
    [ND_EV_HEADING_RESTORED] = "heading_restored",
    [ND_EV_MANUAL_FIX] = "manual_fix",
    [ND_EV_DR_LEG_DONE] = "dr_leg_done",
    [ND_EV_AIS_RISK_CHANGED] = "ais_risk_changed",
    [ND_EV_AIS_SART] = "ais_sart",
    [ND_EV_ALARM_RAISED] = "alarm_raised",
    [ND_EV_ALARM_ACKED] = "alarm_acked",
    [ND_EV_ALARM_CLEARED] = "alarm_cleared",
    [ND_EV_ENGINE_START] = "engine_start",
    [ND_EV_ENGINE_STOP] = "engine_stop",
    [ND_EV_SERVICE_DUE] = "service_due",
    [ND_EV_SERVICE_DONE] = "service_done",
    [ND_EV_N2K_DEVICE_NEW] = "n2k_device_new",
    [ND_EV_N2K_DEVICE_GONE] = "n2k_device_gone",
    [ND_EV_N2K_ADDRESS_CHANGED] = "n2k_address_changed",
    [ND_EV_SETTING_CHANGED] = "setting_changed",
};

const char *log_event_name(nd_event_type_t t)
{
    if ((int)t < 0 || (int)t >= ND_EV_COUNT || !s_ev_names[t]) {
        return "unknown";
    }
    return s_ev_names[t];
}

/* ---- time ------------------------------------------------------------------ */

static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int *y, unsigned *m, unsigned *d)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yy = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)(yy + (*m <= 2));
}

bool log_utc_format(int64_t utc_ms, char out[28])
{
    if (utc_ms <= 0) {
        out[0] = '\0';
        return false;
    }
    int64_t days = utc_ms / 86400000;
    int64_t rem = utc_ms % 86400000;
    int y;
    unsigned mo, d;
    civil_from_days(days, &y, &mo, &d);
    int hh = (int)(rem / 3600000);
    int mm = (int)(rem / 60000 % 60);
    int ss = (int)(rem / 1000 % 60);
    int ms = (int)(rem % 1000);
    snprintf(out, 28, "%04d-%02u-%02uT%02d:%02d:%02d.%03dZ", y, mo, d, hh, mm, ss, ms);
    return true;
}

static bool rd_digits(const char *s, size_t len, size_t pos, size_t n, int *v)
{
    if (pos + n > len) {
        return false;
    }
    int x = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[pos + i];
        if (c < '0' || c > '9') {
            return false;
        }
        x = x * 10 + (c - '0');
    }
    *v = x;
    return true;
}

bool log_day_parse(const char *s, size_t len, int64_t *utc_ms)
{
    int y, mo, d;
    if (len != 10 || !rd_digits(s, len, 0, 4, &y) || s[4] != '-' || !rd_digits(s, len, 5, 2, &mo) ||
        s[7] != '-' || !rd_digits(s, len, 8, 2, &d) || mo < 1 || mo > 12 || d < 1 || d > 31) {
        return false;
    }
    *utc_ms = days_from_civil(y, (unsigned)mo, (unsigned)d) * 86400000;
    return true;
}

bool log_utc_parse(const char *s, size_t len, int64_t *utc_ms)
{
    int hh, mm, ss, ms = 0;
    int64_t day;
    if (len < 20 || !log_day_parse(s, 10, &day) || s[10] != 'T' || !rd_digits(s, len, 11, 2, &hh) ||
        s[13] != ':' || !rd_digits(s, len, 14, 2, &mm) || s[16] != ':' || !rd_digits(s, len, 17, 2, &ss)) {
        return false;
    }
    size_t p = 19;
    if (p < len && s[p] == '.') {
        if (!rd_digits(s, len, p + 1, 3, &ms)) {
            return false;
        }
        p += 4;
    }
    if (p + 1 != len || s[p] != 'Z' || hh > 23 || mm > 59 || ss > 60) {
        return false;
    }
    *utc_ms = day + hh * 3600000LL + mm * 60000LL + ss * 1000LL + ms;
    return true;
}

bool log_day_name(int64_t utc_ms, char out[12])
{
    if (utc_ms <= 0) {
        out[0] = '\0';
        return false;
    }
    int y;
    unsigned mo, d;
    civil_from_days(utc_ms / 86400000, &y, &mo, &d);
    snprintf(out, 12, "%04d-%02u-%02u", y, mo, d);
    return true;
}

/* ---- bounded writer ------------------------------------------------------------ */

typedef struct {
    char  *buf;
    size_t cap, len;
    bool   ovf;
} wb_t;

static void wb_put(wb_t *w, const char *s, size_t n)
{
    if (w->ovf || w->len + n + 1 > w->cap) {
        w->ovf = true;
        return;
    }
    memcpy(w->buf + w->len, s, n);
    w->len += n;
    w->buf[w->len] = '\0';
}

static void wb_str(wb_t *w, const char *s) { wb_put(w, s, strlen(s)); }
static void wb_ch(wb_t *w, char c)         { wb_put(w, &c, 1); }

static void wb_fmt(wb_t *w, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void wb_fmt(wb_t *w, const char *fmt, ...)
{
    char tmp[64];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof tmp) {
        w->ovf = true;
        return;
    }
    wb_put(w, tmp, (size_t)n);
}

static void wb_double(wb_t *w, double v, int dec)
{
    if (isfinite(v)) {
        wb_fmt(w, "%.*f", dec, v);
    }
}

static size_t wb_done(wb_t *w)
{
    if (w->ovf) {
        if (w->cap) {
            w->buf[0] = '\0';
        }
        return 0;
    }
    return w->len;
}

static void wb_meta(wb_t *w, const log_row_meta_t *m)
{
    char iso[28];
    if (log_utc_format(m->utc_ms, iso)) {
        wb_str(w, iso);
    }
    wb_fmt(w, ",%llu,%s", (unsigned long long)m->uptime_ms, log_pos_source_name(m->pos_source));
}

/* ---- per-file extras (full-precision doubles that are not ring channels) ----- */

typedef struct {
    const char *key;
    nd_field_t  field;
} extra_t;

static const extra_t s_nav_extras[] = {
    { "lat", ND_F_BEST_LAT },       { "lon", ND_F_BEST_LON },
    { "gnss_lat", ND_F_GNSS_LAT },  { "gnss_lon", ND_F_GNSS_LON },
    { "ep_lat", ND_F_EP_LAT },      { "ep_lon", ND_F_EP_LON },
};
#define NAV_EXTRAS ((int)(sizeof s_nav_extras / sizeof s_nav_extras[0]))

static int extras_count(log_file_t f) { return f == LOG_FILE_NAV ? NAV_EXTRAS : 0; }

/* ---- headers -------------------------------------------------------------------- */

size_t log_csv_header(log_file_t f, char *buf, size_t cap)
{
    wb_t w = { buf, cap, 0, false };
    if (!buf || cap == 0 || f < 0 || f >= LOG_FILE_COUNT) {
        return 0;
    }
    buf[0] = '\0';
    if (f == LOG_FILE_CLIMATE) {
        wb_str(&w, "utc_iso,mac,name,temp_c,rh_pct,pressure_hpa,batt_v,rssi_dbm,corr_hpa\n");
        return wb_done(&w);
    }
    wb_str(&w, "utc_iso,uptime_ms,pos_source");
    switch (f) {
    case LOG_FILE_NAV:
    case LOG_FILE_WIND:
    case LOG_FILE_ENERGY:
        for (int i = 0; i < extras_count(f); i++) {
            wb_ch(&w, ',');
            wb_str(&w, s_nav_extras[i].key);
        }
        for (int i = 0, n = log_channels_in_file(f); i < n; i++) {
            const log_channel_t *c = log_channel(log_channel_in_file(f, i));
            wb_ch(&w, ',');
            wb_str(&w, c->key);
            if (c->unit[0]) {
                wb_ch(&w, '_');
                wb_str(&w, c->unit);
            }
        }
        break;
    case LOG_FILE_EVENTS:
        wb_str(&w, ",event,a,b,c,u,f,g,lat,lon");
        break;
    default:
        wb_str(&w, ",date,runs,hours,nm_engine,nm_sail,ah_alternator");
        break;
    }
    wb_ch(&w, '\n');
    return wb_done(&w);
}

/* ---- rows ----------------------------------------------------------------------- */

size_t log_csv_row_snapshot(log_file_t f, const log_row_meta_t *m, const bd_snapshot_t *snap,
                            nd_time_ms_t now, char *buf, size_t cap)
{
    wb_t w = { buf, cap, 0, false };
    if (!buf || cap == 0 || !m || !snap || f < 0 || f >= LOG_FILE_SAMPLED_COUNT) {
        return 0;
    }
    buf[0] = '\0';
    wb_meta(&w, m);
    for (int i = 0; i < extras_count(f); i++) {
        nd_field_t fld = s_nav_extras[i].field;
        wb_ch(&w, ',');
        if (bd_is_fresh(&snap->f[fld], fld, now)) {
            wb_double(&w, snap->f[fld].v, 7);
        }
    }
    for (int i = 0, n = log_channels_in_file(f); i < n; i++) {
        int ch = log_channel_in_file(f, i);
        nd_field_t fld = log_channel(ch)->field;
        wb_ch(&w, ',');
        if (bd_is_fresh(&snap->f[fld], fld, now)) {
            char cell[24];
            if (log_chan_format(ch, log_chan_encode(ch, snap->f[fld].v), cell, sizeof cell) > 0) {
                wb_str(&w, cell);
            }
        }
    }
    wb_ch(&w, '\n');
    return wb_done(&w);
}

size_t log_csv_row_event(const log_row_meta_t *m, const nd_event_t *ev, char *buf, size_t cap)
{
    wb_t w = { buf, cap, 0, false };
    if (!buf || cap == 0 || !m || !ev) {
        return 0;
    }
    buf[0] = '\0';
    wb_meta(&w, m);
    wb_fmt(&w, ",%s,%ld,%ld,%ld,%lu,", log_event_name(ev->type), (long)ev->a, (long)ev->b,
           (long)ev->c, (unsigned long)ev->u);
    wb_double(&w, ev->f, 3);
    wb_ch(&w, ',');
    wb_double(&w, ev->g, 3);
    wb_ch(&w, ',');
    if (ev->type == ND_EV_MANUAL_FIX) {
        wb_double(&w, ev->pos.lat_deg, 7);
        wb_ch(&w, ',');
        wb_double(&w, ev->pos.lon_deg, 7);
    } else {
        wb_ch(&w, ',');
    }
    wb_ch(&w, '\n');
    return wb_done(&w);
}

size_t log_csv_row_engine(const log_row_meta_t *m, const log_engine_day_t *d, char *buf, size_t cap)
{
    wb_t w = { buf, cap, 0, false };
    if (!buf || cap == 0 || !m || !d) {
        return 0;
    }
    buf[0] = '\0';
    wb_meta(&w, m);
    wb_fmt(&w, ",%04d-%02d-%02d,%lu,", d->year, d->month, d->day, (unsigned long)d->runs);
    wb_double(&w, d->hours, 2);
    wb_ch(&w, ',');
    wb_double(&w, d->nm_engine, 1);
    wb_ch(&w, ',');
    wb_double(&w, d->nm_sail, 1);
    wb_ch(&w, ',');
    wb_double(&w, d->ah_alternator, 1);
    wb_ch(&w, '\n');
    return wb_done(&w);
}

/* ---- parsing -------------------------------------------------------------------- */

#define MAX_CELLS 80

typedef struct {
    const char *p;
    size_t      n;
} cell_t;

static size_t split_cells(const char *line, size_t len, cell_t *cells, size_t max)
{
    size_t n = 0, start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || line[i] == ',') {
            if (n >= max) {
                return max + 1;
            }
            cells[n].p = line + start;
            cells[n].n = i - start;
            n++;
            start = i + 1;
        }
    }
    return n;
}

static bool parse_u64(const cell_t *c, uint64_t *v)
{
    if (c->n == 0 || c->n > 19) {
        return false;
    }
    uint64_t x = 0;
    for (size_t i = 0; i < c->n; i++) {
        if (c->p[i] < '0' || c->p[i] > '9') {
            return false;
        }
        x = x * 10 + (uint64_t)(c->p[i] - '0');
    }
    *v = x;
    return true;
}

nd_err_t log_csv_parse_line(log_file_t f, const char *line, size_t len, log_parsed_row_t *out)
{
    if (!line || !out || f < 0 || f >= LOG_FILE_SAMPLED_COUNT) {
        return ND_ERR_ARG;
    }
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
        len--;
    }
    size_t k = 0;
    while (k < len && (line[k] == ' ' || line[k] == '\t')) {
        k++;
    }
    if (k == len || (len >= 7 && memcmp(line, "utc_iso", 7) == 0)) {
        return ND_ERR_INCOMPLETE;
    }
    cell_t cells[MAX_CELLS];
    size_t nc = split_cells(line, len, cells, MAX_CELLS);
    int nch = log_channels_in_file(f);
    size_t first_ch = 3 + (size_t)extras_count(f);
    if (nc != first_ch + (size_t)nch) {
        return ND_ERR_FORMAT;
    }
    for (int i = 0; i < LOG_MAX_CHANNELS; i++) {
        out->raw[i] = LOG_NODATA;
    }
    out->utc_ms = 0;
    if (cells[0].n > 0 && !log_utc_parse(cells[0].p, cells[0].n, &out->utc_ms)) {
        return ND_ERR_FORMAT;
    }
    if (!parse_u64(&cells[1], &out->uptime_ms)) {
        return ND_ERR_FORMAT;
    }
    out->pos_source = LOG_POS_COUNT;
    for (int p = 0; p < LOG_POS_COUNT; p++) {
        if (strlen(s_pos_names[p]) == cells[2].n && memcmp(s_pos_names[p], cells[2].p, cells[2].n) == 0) {
            out->pos_source = (log_pos_src_t)p;
        }
    }
    if (out->pos_source == LOG_POS_COUNT) {
        return ND_ERR_FORMAT;
    }
    for (int i = 0; i < nch; i++) {
        int ch = log_channel_in_file(f, i);
        const cell_t *c = &cells[first_ch + (size_t)i];
        if (!log_chan_parse(ch, c->p, c->n, &out->raw[ch])) {
            return ND_ERR_FORMAT;
        }
    }
    return ND_OK;
}

/* ---- climate.csv (RuuviTags) ------------------------------------------------ */

#define CLIMATE_NUMS 6

size_t log_csv_row_climate(const log_climate_t *r, char *buf, size_t cap)
{
    wb_t w = { buf, cap, 0, false };
    char iso[28];
    if (!buf || cap == 0 || !r || !log_utc_format(r->utc_ms, iso)) {
        return 0;
    }
    buf[0] = '\0';
    wb_str(&w, iso);
    wb_fmt(&w, ",%02X:%02X:%02X:%02X:%02X:%02X,\"", r->mac[0], r->mac[1], r->mac[2],
           r->mac[3], r->mac[4], r->mac[5]);
    for (int i = 0; i < LOG_CLIMATE_NAME_MAX - 1 && r->name[i]; i++) {
        const char c = (unsigned char)r->name[i] < 0x20 || r->name[i] == 0x7F ? ' ' : r->name[i];
        if (c == '"') {
            wb_ch(&w, '"');
        }
        wb_ch(&w, c);
    }
    wb_ch(&w, '"');
    const double v[CLIMATE_NUMS] = { r->temp_c, r->rh_pct, r->pressure_hpa, r->batt_v, r->rssi_dbm, r->corr_hpa };
    static const int dec[CLIMATE_NUMS] = { 2, 1, 1, 2, 0, 1 };
    for (int i = 0; i < CLIMATE_NUMS; i++) {
        wb_ch(&w, ',');
        wb_double(&w, v[i], dec[i]);
    }
    wb_ch(&w, '\n');
    return wb_done(&w);
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* Empty cell = NAN; otherwise the whole cell must be a finite number. */
static bool climate_num(const char *s, size_t n, double *out)
{
    char tmp[24];
    if (n == 0) {
        *out = NAN;
        return true;
    }
    if (n >= sizeof tmp) {
        return false;
    }
    memcpy(tmp, s, n);
    tmp[n] = '\0';
    char *end = NULL;
    *out = strtod(tmp, &end);
    return end == tmp + n && isfinite(*out);
}

nd_err_t log_csv_parse_climate(const char *line, size_t len, log_climate_t *out)
{
    if (!line || !out) {
        return ND_ERR_ARG;
    }
    while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
        len--;
    }
    if (len == 0 || (len >= 7 && memcmp(line, "utc_iso", 7) == 0)) {
        return ND_ERR_INCOMPLETE;
    }
    log_climate_t r;
    memset(&r, 0, sizeof r);
    const char *end = line + len;
    const char *p = memchr(line, ',', len);
    if (!p || !log_utc_parse(line, (size_t)(p - line), &r.utc_ms) || r.utc_ms <= 0) {
        return ND_ERR_FORMAT;
    }
    p++;
    if (end - p < 19) {            /* MAC, comma, opening quote */
        return ND_ERR_FORMAT;
    }
    for (int i = 0; i < 6; i++, p += 3) {
        const int hi = hex_digit(p[0]), lo = hex_digit(p[1]);
        if (hi < 0 || lo < 0 || p[2] != (i < 5 ? ':' : ',')) {
            return ND_ERR_FORMAT;
        }
        r.mac[i] = (uint8_t)(hi * 16 + lo);
    }
    if (*p++ != '"') {
        return ND_ERR_FORMAT;
    }
    size_t n = 0;
    for (;;) {
        if (p >= end) {
            return ND_ERR_FORMAT;
        }
        if (*p == '"') {
            if (p + 1 < end && p[1] == '"') {
                p++;
            } else {
                p++;
                break;
            }
        }
        if (n >= sizeof r.name - 1) {
            return ND_ERR_FORMAT;
        }
        r.name[n++] = *p++;
    }
    double *const v[CLIMATE_NUMS] = { &r.temp_c, &r.rh_pct, &r.pressure_hpa, &r.batt_v, &r.rssi_dbm, &r.corr_hpa };
    for (int i = 0; i < CLIMATE_NUMS; i++) {
        if (p >= end || *p != ',') {
            return ND_ERR_FORMAT;
        }
        p++;
        const char *q = memchr(p, ',', (size_t)(end - p));
        const char *stop = q ? q : end;
        if (!climate_num(p, (size_t)(stop - p), v[i])) {
            return ND_ERR_FORMAT;
        }
        p = stop;
    }
    if (p != end) {
        return ND_ERR_FORMAT;
    }
    *out = r;
    return ND_OK;
}
