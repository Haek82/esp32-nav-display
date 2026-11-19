/**
 * @file wx_parse.c
 * @brief Streaming FMI XML parser (see wx_parse.h and README.md).
 *
 * Structure: a byte-at-a-time XML tokenizer (tags, attributes, comments, PI, CDATA, entities)
 * calls on_open / on_close / text_char. The element stack holds one small id per level, so there
 * is no recursion and no dynamic memory. Text is routed to one of five sinks chosen when the
 * element opens: nothing, a bounded text buffer, the positions table, the tuple table, or the
 * streaming polygon ray-cast (which also tracks the distance to the nearest polygon edge).
 * Station observations (WX_KIND_OBS): the stations (gml:Point: name, gml:id, gml:pos) come before the
 * data; the nearest WX_OBS_MAX inside the radius are kept sorted, the rows of gmlcov:positions are
 * grouped by position and the tuples are joined to the groups by row number.
 */
#include "wx_parse.h"

#include <string.h>

/* ---- element ids (local names, namespace prefix removed) ---------------------------------- */
enum {
    E_OTHER = 0, E_POSITIONS, E_TUPLES, E_TIMEPOS, E_PARAMETER, E_FIELD,
    E_LANGUAGE, E_EVENTCODE, E_VALUE, E_VALUENAME, E_SEVERITY, E_ONSET, E_EXPIRES,
    E_HEADLINE, E_AREA, E_AREADESC, E_POLYGON, E_GEOCODE, E_INFO,
    E_ITEM, E_TITLE, E_LINK, E_EXCREPORT, E_EXCTEXT, E_POINT, E_NAME, E_POS
};

static const struct { const char *n; uint8_t id; } k_names[] = {
    { "positions", E_POSITIONS }, { "doubleOrNilReasonTupleList", E_TUPLES },
    { "timePosition", E_TIMEPOS }, { "parameter", E_PARAMETER }, { "field", E_FIELD },
    { "language", E_LANGUAGE }, { "eventCode", E_EVENTCODE }, { "value", E_VALUE },
    { "valueName", E_VALUENAME }, { "severity", E_SEVERITY }, { "onset", E_ONSET },
    { "expires", E_EXPIRES }, { "headline", E_HEADLINE }, { "area", E_AREA },
    { "areaDesc", E_AREADESC }, { "polygon", E_POLYGON }, { "geocode", E_GEOCODE },
    { "info", E_INFO }, { "item", E_ITEM }, { "title", E_TITLE }, { "link", E_LINK },
    { "ExceptionReport", E_EXCREPORT }, { "ExceptionText", E_EXCTEXT },
    { "Point", E_POINT }, { "name", E_NAME }, { "pos", E_POS },
};

/* ---- tokenizer states and text sinks ------------------------------------------------------ */
enum { S_TEXT = 0, S_LT, S_NAME, S_ATTRS, S_ANAME, S_AEQ, S_AVAL, S_CLOSE, S_PI, S_BANG,
       S_COMMENT, S_CDATA, S_SKIPGT, S_ENT };
enum { SK_NONE = 0, SK_TXT, SK_POS, SK_TUP, SK_POLY };

static const char *const k_fc_cols[] = { "WindSpeedMS", "WindGust", "WindDirection",
                                         "Pressure", "Precipitation1h", "Temperature" };
static const char *const k_wv_cols[] = { "SigWaveHeight", "WaveDirection", "WavePeriod" };
static const char *const k_ob_cols[] = { "ws_10min", "wg_10min", "wd_10min", "t2m", "p_sea" };
/* scale of the OBS columns: value x scale = stored integer */
static const uint16_t k_ob_scale[WX_OBS_COLS] = { 10, 10, 1, 10, 10 };
#define OBS_MAX_ROWS 12000u   /* rows of gmlcov:positions the parser accepts (positions and tuple counters are 16 bit) */
#define PI_D 3.14159265358979323846

/* ---- small helpers ------------------------------------------------------------------------ */
static inline bool is_ws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static inline bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static inline char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static void set_err(wx_parser_t *p, wx_status_t st)
{
    if (p->status == WX_OK) p->status = (uint8_t)st;
}

/** Largest n' <= n so that s[0..n') does not end inside a UTF-8 multibyte sequence. */
static size_t utf8_valid_prefix(const char *s, size_t n)
{
    if (n == 0) return 0;
    size_t i = n - 1;
    size_t back = 0;
    while (i > 0 && back < 3 && ((uint8_t)s[i] & 0xC0u) == 0x80u) { i--; back++; }
    uint8_t lead = (uint8_t)s[i];
    size_t need = 1;
    if (lead >= 0xF0u) need = 4;
    else if (lead >= 0xE0u) need = 3;
    else if (lead >= 0xC0u) need = 2;
    if (lead >= 0x80u && lead < 0xC0u) return n;   /* stray continuation bytes: leave */
    return (i + need > n) ? i : n;
}

/** Copy src[0..len) to dst (size dsz), cut at a UTF-8 boundary, NUL terminated. */
static void copy_utf8(char *dst, size_t dsz, const char *src, size_t len)
{
    size_t n = len < dsz - 1 ? len : dsz - 1;
    n = utf8_valid_prefix(src, n);
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static size_t utf8_encode(uint32_t cp, char *o)
{
    if (cp < 0x80u) { o[0] = (char)cp; return 1; }
    if (cp < 0x800u) { o[0] = (char)(0xC0u | (cp >> 6)); o[1] = (char)(0x80u | (cp & 0x3Fu)); return 2; }
    if (cp < 0x10000u) {
        o[0] = (char)(0xE0u | (cp >> 12)); o[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        o[2] = (char)(0x80u | (cp & 0x3Fu)); return 3;
    }
    if (cp < 0x110000u) {
        o[0] = (char)(0xF0u | (cp >> 18)); o[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        o[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu)); o[3] = (char)(0x80u | (cp & 0x3Fu)); return 4;
    }
    return 0;
}

/** Decimal number, optional sign and fraction. 0 = ok, 1 = NaN, -1 = error. */
static int parse_dec(const char *s, size_t n, double *out)
{
    static const double p10[] = { 1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
                                  1e12, 1e13, 1e14, 1e15 };
    if (n == 3 && lower(s[0]) == 'n' && lower(s[1]) == 'a' && lower(s[2]) == 'n') return 1;
    size_t i = 0;
    bool neg = false;
    if (i < n && (s[i] == '-' || s[i] == '+')) { neg = (s[i] == '-'); i++; }
    double m = 0;
    unsigned digits = 0, frac = 0;
    bool dot = false;
    for (; i < n; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            digits++;
            if (!dot) m = m * 10 + (c - '0');
            else if (frac < 15) { m = m * 10 + (c - '0'); frac++; }
        } else if (c == '.' && !dot) {
            dot = true;
        } else {
            return -1;
        }
    }
    if (digits == 0) return -1;
    double v = m / p10[frac];
    *out = neg ? -v : v;
    return 0;
}

static bool parse_u32(const char *s, size_t n, uint32_t *out)
{
    if (n == 0 || n > 10) return false;
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (uint64_t)(s[i] - '0');
    }
    if (v > 0xFFFFFFFFull) return false;
    *out = (uint32_t)v;
    return true;
}

static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static bool dig2(const char *s, int *v)
{
    if (s[0] < '0' || s[0] > '9' || s[1] < '0' || s[1] > '9') return false;
    *v = (s[0] - '0') * 10 + (s[1] - '0');
    return true;
}

bool wx_parse_iso_utc(const char *s, uint32_t *out)
{
    if (!s || strlen(s) < 20) return false;
    int Y, Mo, D, h, mi, se;
    int y1, y2;
    if (!dig2(s, &y1) || !dig2(s + 2, &y2) || s[4] != '-' || !dig2(s + 5, &Mo) || s[7] != '-' ||
        !dig2(s + 8, &D) || (s[10] != 'T' && s[10] != ' ') || !dig2(s + 11, &h) || s[13] != ':' ||
        !dig2(s + 14, &mi) || s[16] != ':' || !dig2(s + 17, &se)) return false;
    Y = y1 * 100 + y2;
    if (Mo < 1 || Mo > 12 || D < 1 || D > 31 || h > 23 || mi > 59 || se > 60) return false;
    const char *z = s + 19;
    if (*z == '.') { z++; while (*z >= '0' && *z <= '9') z++; }
    int64_t off = 0;
    if (*z == 'Z' && z[1] == '\0') {
        off = 0;
    } else if ((*z == '+' || *z == '-') && strlen(z) == 6 && z[3] == ':') {
        int oh, om;
        if (!dig2(z + 1, &oh) || !dig2(z + 4, &om)) return false;
        off = (int64_t)(oh * 3600 + om * 60);
        if (*z == '-') off = -off;
    } else {
        return false;
    }
    int64_t t = days_from_civil(Y, (unsigned)Mo, (unsigned)D) * 86400 + h * 3600 + mi * 60 + se - off;
    if (t < 0 || t > 0xFFFFFFFFll) return false;
    *out = (uint32_t)t;
    return true;
}

/* ---- text buffer -------------------------------------------------------------------------- */
static void txt_reset(wx_parser_t *p) { p->txt_n = 0; p->txt_over = 0; p->txt[0] = '\0'; }

static void txt_add(wx_parser_t *p, char c)
{
    if (p->txt_n == 0 && is_ws(c)) return;
    if (p->txt_n < WX_TXT_MAX - 1) p->txt[p->txt_n++] = c;
    else p->txt_over = 1;
}

static void txt_finish(wx_parser_t *p)
{
    while (p->txt_n > 0 && is_ws(p->txt[p->txt_n - 1])) p->txt_n--;
    p->txt[p->txt_n] = '\0';
}

static bool txt_is(const wx_parser_t *p, const char *s)
{
    return !p->txt_over && strlen(s) == p->txt_n && memcmp(p->txt, s, p->txt_n) == 0;
}

static bool find_ci(const char *h, size_t hn, const char *needle, bool word)
{
    size_t nn = strlen(needle);
    for (size_t i = 0; i + nn <= hn; i++) {
        size_t k = 0;
        while (k < nn && lower(h[i + k]) == needle[k]) k++;
        if (k < nn) continue;
        if (word) {
            if (i > 0 && is_alpha(h[i - 1])) continue;
            if (i + nn < hn && is_alpha(h[i + nn])) continue;
        }
        return true;
    }
    return false;
}

/* ---- Geometry ----------------------------------------------------------------------------- */
void wx_geo_dist_bearing(double lat1, double lon1, double lat2, double lon2, float *dist_nm, uint16_t *bearing)
{
    const double r = PI_D / 180.0;
    double p1 = lat1 * r, p2 = lat2 * r, dl = (lon2 - lon1) * r;
    double sa = sin((p2 - p1) / 2.0), sb = sin(dl / 2.0);
    double a = sa * sa + cos(p1) * cos(p2) * sb * sb;
    if (a > 1.0) a = 1.0;
    if (dist_nm) *dist_nm = (float)(2.0 * asin(sqrt(a)) * 3440.065);   /* mean earth radius 6371.009 km / 1.852 */
    if (bearing) {
        double y = sin(dl) * cos(p2);
        double x = cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl);
        double b = atan2(y, x) / r;
        if (b < 0) b += 360.0;
        int bi = (int)(b + 0.5);
        *bearing = (uint16_t)(bi % 360);
    }
}

/** Squared distance (km^2) from the position to the segment A-B, local flat projection. */
static void poly_dist(wx_parser_t *p, double alat, double alon, double blat, double blon)
{
    const double ky = 111.195;
    double ax = (alon - p->plon) * p->kx, ay = (alat - p->plat) * ky;
    double bx = (blon - p->plon) * p->kx, by = (blat - p->plat) * ky;
    double dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy, t = 0.0;
    if (l2 > 0.0) {
        t = -(ax * dx + ay * dy) / l2;
        if (t < 0.0) t = 0.0;
        else if (t > 1.0) t = 1.0;
    }
    double cx = ax + t * dx, cy = ay + t * dy, d2 = cx * cx + cy * cy;
    if (d2 < p->poly_d2) p->poly_d2 = d2;
}

static void poly_edge(wx_parser_t *p, double alat, double alon, double blat, double blon)
{
    poly_dist(p, alat, alon, blat, blon);
    if ((alat > p->plat) != (blat > p->plat)) {
        double x = alon + (p->plat - alat) * (blon - alon) / (blat - alat);
        if (p->plon < x) p->poly_in ^= 1u;
    }
}

static void poly_vertex(wx_parser_t *p, double lat, double lon)
{
    if (p->poly_n == 0) { p->f_lat = lat; p->f_lon = lon; }
    else poly_edge(p, p->p_lat, p->p_lon, lat, lon);
    p->p_lat = lat;
    p->p_lon = lon;
    if (p->poly_n < 255) p->poly_n++;
}

static void poly_flush(wx_parser_t *p, bool comma)
{
    if (p->tok_n == 0) return;
    double d;
    int rc = parse_dec(p->tok, p->tok_n, &d);
    p->tok_n = 0;
    if (rc != 0) { set_err(p, WX_ERR_VALUE); return; }
    if (comma) { p->v_lat = d; p->have_lat = 1; }
    else if (p->have_lat) { poly_vertex(p, p->v_lat, d); p->have_lat = 0; }
    else set_err(p, WX_ERR_VALUE);
}

/* ---- table sinks -------------------------------------------------------------------------- */
static int obs_kept_index(const wx_parser_t *p, unsigned pt)
{
    for (unsigned j = 0; j < p->r.o.obs.n; j++) if (p->r.o.k_pt[j] == pt) return (int)j;
    return -1;
}

static int32_t e5(double deg) { return (int32_t)(deg * 1e5 + (deg >= 0 ? 0.5 : -0.5)); }

/** One row of gmlcov:positions: lat/lon in p->v_lat/p->v_lon, time t. */
static void obs_row(wx_parser_t *p, unsigned row, uint32_t t)
{
    int32_t la = e5(p->v_lat), lo = e5(p->v_lon);
    if (!p->obs_prev_valid || la != p->prev_lat5 || lo != p->prev_lon5) {
        p->prev_lat5 = la;
        p->prev_lon5 = lo;
        p->obs_prev_valid = 1;
        p->obs_cur_g = 0xFF;
        for (unsigned i = 0; i < p->obs_npt; i++) {
            if (p->r.o.pt_lat[i] != la || p->r.o.pt_lon[i] != lo) continue;
            for (unsigned g = 0; g < p->obs_ngrp; g++) {
                if (p->r.o.g_pt[g] == i) { set_err(p, WX_ERR_FORMAT); return; }   /* a station's rows must be contiguous */
            }
            p->r.o.g_pt[p->obs_ngrp] = (uint8_t)i;
            p->r.o.g_row0[p->obs_ngrp] = (uint16_t)row;
            p->r.o.g_n[p->obs_ngrp] = 0;
            p->obs_cur_g = p->obs_ngrp++;
            break;
        }
    }
    if (p->obs_cur_g == 0xFF) return;
    unsigned g = p->obs_cur_g;
    int j = obs_kept_index(p, p->r.o.g_pt[g]);
    if (j >= 0) {
        if (p->r.o.g_n[g] >= WX_OBS_ROWS) { set_err(p, WX_ERR_TOO_MANY); return; }
        p->r.o.k_t[j][p->r.o.g_n[g]] = t;
    }
    if (p->r.o.g_n[g] < 65535u) p->r.o.g_n[g]++;
}

/** One valid value (physical units) of row/col from the tuple list. */
static void obs_value(wx_parser_t *p, unsigned row, unsigned col, double v)
{
    unsigned g = p->obs_cur_g;
    while (g < p->obs_ngrp && row >= (unsigned)p->r.o.g_row0[g] + p->r.o.g_n[g]) g++;
    p->obs_cur_g = (uint8_t)g;
    if (g >= p->obs_ngrp || row < p->r.o.g_row0[g]) return;
    unsigned pt = p->r.o.g_pt[g];
    double d = v * k_ob_scale[col];
    d += (d >= 0) ? 0.5 : -0.5;
    if (d > 32767.0 || d < -32768.0) return;
    if (col <= WX_OB_WD) p->r.o.pt_flag[pt] |= 1u;
    int j = obs_kept_index(p, pt);
    if (j < 0) return;
    wx_obs_station_t *s = &p->r.o.obs.st[j];
    uint32_t t = p->r.o.k_t[j][row - p->r.o.g_row0[g]];
    if (!wx_obs_has(s, col) || t >= s->t[col]) {
        s->v[col] = (int16_t)(int32_t)d;
        s->t[col] = t;
        s->missing &= (uint8_t)~(1u << col);
    }
}

/** A gml:Point is complete: keep it when inside the radius and among the nearest. */
static void obs_point_done(wx_parser_t *p)
{
    if (!p->have_lat) return;
    p->obs_have_data = 1;
    float d;
    uint16_t brg;
    wx_geo_dist_bearing(p->plat, p->plon, p->f_lat, p->f_lon, &d, &brg);
    if (d > p->obs_radius) return;
    if (p->obs_n_in < 65535u) p->obs_n_in++;
    if (p->obs_npt >= WX_OBS_TRACK) return;
    unsigned idx = p->obs_npt++;
    p->r.o.pt_lat[idx] = e5(p->f_lat);
    p->r.o.pt_lon[idx] = e5(p->f_lon);
    p->r.o.pt_flag[idx] = 0;
    wx_obs_t *ob = &p->r.o.obs;
    unsigned pos = 0;
    while (pos < ob->n && ob->st[pos].dist_nm <= d) pos++;
    if (pos >= WX_OBS_MAX) return;
    unsigned nn = ob->n < WX_OBS_MAX ? (unsigned)ob->n + 1u : WX_OBS_MAX;
    for (unsigned i = nn - 1; i > pos; i--) {
        ob->st[i] = ob->st[i - 1];
        p->r.o.k_pt[i] = p->r.o.k_pt[i - 1];
        memcpy(p->r.o.k_t[i], p->r.o.k_t[i - 1], sizeof(p->r.o.k_t[i]));
    }
    ob->n = (uint8_t)nn;
    wx_obs_station_t *s = &ob->st[pos];
    memset(s, 0, sizeof(*s));
    copy_utf8(s->name, WX_OBS_NAME_MAX, p->area_name, strlen(p->area_name));
    s->fmisid = p->obs_id;
    s->lat = (float)p->f_lat;
    s->lon = (float)p->f_lon;
    s->dist_nm = d;
    s->bearing = brg;
    s->missing = (1u << WX_OBS_COLS) - 1u;
    p->r.o.k_pt[pos] = (uint8_t)idx;
    memset(p->r.o.k_t[pos], 0, sizeof(p->r.o.k_t[pos]));
}

/** "lat lon" of a gml:pos. */
static void obs_pos_text(wx_parser_t *p)
{
    double v[2];
    size_t i = 0;
    for (int k = 0; k < 2; k++) {
        while (i < p->txt_n && is_ws(p->txt[i])) i++;
        size_t b = i;
        while (i < p->txt_n && !is_ws(p->txt[i])) i++;
        if (i == b || parse_dec(p->txt + b, i - b, &v[k]) != 0) { set_err(p, WX_ERR_VALUE); return; }
    }
    if (p->txt_over || v[0] < -90.0 || v[0] > 90.0 || v[1] < -180.0 || v[1] > 180.0) { set_err(p, WX_ERR_VALUE); return; }
    p->f_lat = v[0];
    p->f_lon = v[1];
    p->have_lat = 1;
}

static void table_flush(wx_parser_t *p)
{
    if (p->tok_n == 0) return;
    wx_series_t *s = &p->r.series;
    if (p->kind == WX_KIND_OBS) {
        if (p->sink == SK_POS) {
            unsigned k = p->pos_tok % 3u, row = p->pos_tok / 3u;
            if (row >= OBS_MAX_ROWS) { set_err(p, WX_ERR_TOO_MANY); p->tok_n = 0; return; }
            if (k == 0) {
                if (parse_dec(p->tok, p->tok_n, &p->v_lat) != 0) set_err(p, WX_ERR_VALUE);
            } else if (k == 1) {
                if (parse_dec(p->tok, p->tok_n, &p->v_lon) != 0) set_err(p, WX_ERR_VALUE);
            } else {
                uint32_t t = 0;
                if (!parse_u32(p->tok, p->tok_n, &t)) set_err(p, WX_ERR_VALUE);
                else obs_row(p, row, t);
            }
            p->pos_tok++;
        } else {
            unsigned row = p->tup_tok / WX_OBS_COLS, col = p->tup_tok % WX_OBS_COLS;
            if (p->pos_rows == 0) { set_err(p, WX_ERR_FORMAT); p->tok_n = 0; return; }
            if (row >= p->pos_rows) { set_err(p, WX_ERR_ROWS); p->tok_n = 0; return; }
            double d;
            int rc = parse_dec(p->tok, p->tok_n, &d);
            if (rc < 0) set_err(p, WX_ERR_VALUE);
            else if (rc == 0) obs_value(p, row, col, d);
            p->tup_tok++;
        }
        p->tok_n = 0;
        return;
    }
    if (p->sink == SK_POS) {
        unsigned k = p->pos_tok % 3u, row = p->pos_tok / 3u;
        if (row >= WX_MAX_ROWS) { set_err(p, WX_ERR_TOO_MANY); p->tok_n = 0; return; }
        if (k == 2) {
            uint32_t t = 0;
            if (!parse_u32(p->tok, p->tok_n, &t)) set_err(p, WX_ERR_VALUE);
            s->rows[row].t = t;
        }
        p->pos_tok++;
    } else {
        unsigned nc = s->ncols, row = p->tup_tok / nc, col = p->tup_tok % nc;
        if (p->pos_rows == 0) { set_err(p, WX_ERR_FORMAT); p->tok_n = 0; return; }
        if (row >= p->pos_rows) { set_err(p, WX_ERR_ROWS); p->tok_n = 0; return; }
        double d;
        int rc = parse_dec(p->tok, p->tok_n, &d);
        if (rc < 0) set_err(p, WX_ERR_VALUE);
        bool miss = (rc != 0);
        if (!miss) {
            d *= s->scale[col];
            d += (d >= 0) ? 0.5 : -0.5;
            if (d > 32767.0 || d < -32768.0) miss = true;
            else s->rows[row].v[col] = (int16_t)(int32_t)d;
        }
        if (miss) s->rows[row].missing |= (uint8_t)(1u << col);
        p->tup_tok++;
    }
    p->tok_n = 0;
}

static void text_char(wx_parser_t *p, char c)
{
    switch (p->sink) {
    case SK_TXT:
        txt_add(p, c);
        break;
    case SK_POS:
    case SK_TUP:
        if (is_ws(c)) table_flush(p);
        else if (p->tok_n < sizeof(p->tok)) p->tok[p->tok_n++] = c;
        else set_err(p, WX_ERR_VALUE);
        break;
    case SK_POLY:
        if (c == ',') poly_flush(p, true);
        else if (is_ws(c)) poly_flush(p, false);
        else if (p->tok_n < sizeof(p->tok)) p->tok[p->tok_n++] = c;
        else set_err(p, WX_ERR_VALUE);
        break;
    default:
        break;
    }
}

/* ---- element handlers --------------------------------------------------------------------- */
static uint8_t parent_id(const wx_parser_t *p) { return p->depth >= 2 ? p->stack[p->depth - 2] : 0; }

static bool has_ancestor(const wx_parser_t *p, uint8_t id)
{
    for (unsigned i = 0; i + 1 < p->depth; i++) if (p->stack[i] == id) return true;
    return false;
}

static bool is_series(const wx_parser_t *p) { return p->kind == WX_KIND_FORECAST || p->kind == WX_KIND_WAVES; }

/** Called after the element has been pushed (p->stack[p->depth-1] == id). */
static void on_open(wx_parser_t *p, uint8_t id)
{
    txt_reset(p);
    p->tok_n = 0;
    p->sink = SK_NONE;
    uint8_t par = parent_id(p);

    if (p->depth == 1 && id == E_EXCREPORT) p->exception = 1;
    if (p->exception) {
        if (id == E_EXCTEXT && p->errtext[0] == '\0') p->sink = SK_TXT;
        return;
    }
    switch (p->kind) {
    case WX_KIND_FORECAST:
    case WX_KIND_WAVES:
        if (id == E_POSITIONS) { p->sink = SK_POS; p->pos_tok = 0; }
        else if (id == E_TUPLES) { p->sink = SK_TUP; p->tup_tok = 0; }
        else if (id == E_TIMEPOS && !p->have_analysis && has_ancestor(p, E_PARAMETER)) p->sink = SK_TXT;
        break;
    case WX_KIND_CAP:
        if (id == E_INFO) { p->in_en = 0; }
        else if (id == E_LANGUAGE && par == E_INFO && !p->done_en) p->sink = SK_TXT;
        else if (!p->in_en) { /* other languages: skipped */ }
        else if (id == E_SEVERITY || id == E_ONSET || id == E_EXPIRES || id == E_HEADLINE ||
                 id == E_VALUE || id == E_VALUENAME || id == E_AREADESC) p->sink = SK_TXT;
        else if (id == E_AREA) {
            p->area_hit = 0;
            p->area_d2 = 1e300;
            p->area_name[0] = '\0';
            p->area_code[0] = '\0';
            if (p->r.cap.n_areas < 255) p->r.cap.n_areas++;
        } else if (id == E_POLYGON && p->r.cap.sea) {
            p->sink = SK_POLY;
            p->poly_n = 0;
            p->poly_in = 0;
            p->have_lat = 0;
            p->poly_d2 = 1e300;
        }
        break;
    case WX_KIND_RSS:
        if (id == E_ITEM) { p->in_item = 1; p->title_match = 0; p->have_link = 0; p->link_long = 0; }
        else if ((id == E_TITLE || id == E_LINK) && par == E_ITEM) p->sink = SK_TXT;
        break;
    case WX_KIND_OBS:
        if (id == E_POINT) { p->area_name[0] = '\0'; p->have_lat = 0; p->obs_id = 0; }
        else if ((id == E_NAME || id == E_POS) && par == E_POINT) p->sink = SK_TXT;
        else if (id == E_POSITIONS) { p->sink = SK_POS; p->pos_tok = 0; p->obs_have_data = 1; }
        else if (id == E_TUPLES) { p->sink = SK_TUP; p->tup_tok = 0; p->obs_cur_g = 0; p->obs_have_data = 1; }
        break;
    }
}

static void on_close(wx_parser_t *p, uint8_t id)
{
    uint8_t par = parent_id(p);
    bool txt = (p->sink == SK_TXT);
    if (txt) txt_finish(p);

    if (p->exception) {
        if (id == E_EXCTEXT && txt && p->errtext[0] == '\0') {
            copy_utf8(p->errtext, sizeof(p->errtext), p->txt, p->txt_n);
        }
    } else if (p->kind == WX_KIND_OBS) {
        if (id == E_NAME && txt && par == E_POINT) {
            copy_utf8(p->area_name, WX_OBS_NAME_MAX, p->txt, p->txt_n);
        } else if (id == E_POS && txt && par == E_POINT) {
            obs_pos_text(p);
        } else if (id == E_POINT) {
            obs_point_done(p);
        } else if (id == E_POSITIONS && p->sink == SK_POS) {
            table_flush(p);
            if (p->pos_tok % 3u) set_err(p, WX_ERR_ROWS);
            p->pos_rows = (uint16_t)(p->pos_tok / 3u);
            if (p->pos_rows == 0) set_err(p, WX_ERR_FORMAT);
        } else if (id == E_TUPLES && p->sink == SK_TUP) {
            table_flush(p);
            if (p->tup_tok % WX_OBS_COLS) set_err(p, WX_ERR_ROWS);
            p->tup_rows = (uint16_t)(p->tup_tok / WX_OBS_COLS);
            if (p->tup_rows != p->pos_rows) set_err(p, WX_ERR_ROWS);
        }
    } else if (is_series(p)) {
        wx_series_t *s = &p->r.series;
        if (id == E_POSITIONS && p->sink == SK_POS) {
            table_flush(p);
            if (p->pos_tok % 3u) set_err(p, WX_ERR_ROWS);
            p->pos_rows = (uint16_t)(p->pos_tok / 3u);
            if (p->pos_rows == 0) set_err(p, WX_ERR_FORMAT);
            else s->n = (uint8_t)p->pos_rows;
        } else if (id == E_TUPLES && p->sink == SK_TUP) {
            table_flush(p);
            if (p->tup_tok % s->ncols) set_err(p, WX_ERR_ROWS);
            p->tup_rows = (uint16_t)(p->tup_tok / s->ncols);
            if (p->tup_rows != p->pos_rows) set_err(p, WX_ERR_ROWS);
        } else if (id == E_TIMEPOS && txt) {
            uint32_t t;
            if (!p->txt_over && wx_parse_iso_utc(p->txt, &t)) { s->analysis_utc = t; p->have_analysis = 1; }
            else set_err(p, WX_ERR_VALUE);
        }
    } else if (p->kind == WX_KIND_CAP) {
        wx_cap_t *c = &p->r.cap;
        if (id == E_LANGUAGE && txt) {
            p->in_en = txt_is(p, "en-GB");
        } else if (id == E_INFO) {
            if (p->in_en) p->done_en = 1;
            p->in_en = 0;
        } else if (p->in_en) {
            uint32_t t;
            switch (id) {
            case E_SEVERITY: copy_utf8(c->severity, sizeof(c->severity), p->txt, p->txt_n); break;
            case E_HEADLINE: copy_utf8(c->headline, sizeof(c->headline), p->txt, p->txt_n); break;
            case E_ONSET:
                if (wx_parse_iso_utc(p->txt, &t)) c->onset_utc = t; else set_err(p, WX_ERR_VALUE);
                break;
            case E_EXPIRES:
                if (wx_parse_iso_utc(p->txt, &t)) c->expires_utc = t; else set_err(p, WX_ERR_VALUE);
                break;
            case E_VALUENAME:
                copy_utf8(p->pname, sizeof(p->pname), p->txt, p->txt_n);
                break;
            case E_VALUE:
                if (par == E_EVENTCODE) {
                    bool sea = p->txt_n >= 3 && memcmp(p->txt, "sea", 3) == 0;
                    if (sea || c->event_code[0] == '\0') {
                        copy_utf8(c->event_code, sizeof(c->event_code), p->txt, p->txt_n);
                        if (sea) c->sea = true;
                    }
                } else if (par == E_PARAMETER) {
                    double d;
                    if (strcmp(p->pname, "color") == 0) {
                        copy_utf8(c->color, sizeof(c->color), p->txt, p->txt_n);
                    } else if (strcmp(p->pname, "windIntensity") == 0) {
                        if (parse_dec(p->txt, p->txt_n, &d) == 0 && d >= 0 && d < 1000) c->wind_ms = (int16_t)(d + 0.5);
                    } else if (strcmp(p->pname, "waveHeight") == 0) {
                        if (parse_dec(p->txt, p->txt_n, &d) == 0 && d >= 0 && d < 1000) c->wave_dm = (int16_t)(d * 10.0 + 0.5);
                    }
                } else if (par == E_GEOCODE && strcmp(p->pname, "METAREA") == 0) {
                    copy_utf8(p->area_code, sizeof(p->area_code), p->txt, p->txt_n);
                }
                p->pname[0] = '\0';
                break;
            case E_AREADESC:
                copy_utf8(p->area_name, sizeof(p->area_name), p->txt, p->txt_n);
                break;
            case E_POLYGON:
                if (p->sink == SK_POLY) {
                    poly_flush(p, false);
                    if (p->poly_n >= 3) poly_edge(p, p->p_lat, p->p_lon, p->f_lat, p->f_lon);
                    if (p->poly_in) p->area_hit = 1;
                    if (p->poly_d2 < p->area_d2) p->area_d2 = p->poly_d2;
                }
                break;
            case E_AREA:
                if (c->sea && p->area_hit && p->area_code[0]) {
                    c->relevant = true;
                    if (c->n_hit_total < 255) c->n_hit_total++;
                    if (c->n_hit < WX_MAX_HIT_AREAS) {
                        wx_hit_area_t *h = &c->hit[c->n_hit++];
                        memcpy(h->metarea, p->area_code, sizeof(h->metarea));
                        memcpy(h->name, p->area_name, sizeof(h->name));
                    }
                }
                if (c->sea && p->area_code[0] && (p->area_hit || p->area_d2 < 1e299)) {
                    float km = p->area_hit ? 0.0f : (float)sqrt(p->area_d2);
                    if (c->near_km < 0.0f || km < c->near_km) {
                        c->near_km = km;
                        memcpy(c->near_metarea, p->area_code, sizeof(c->near_metarea));
                        memcpy(c->near_name, p->area_name, sizeof(c->near_name));
                    }
                }
                p->area_hit = 0;
                break;
            default:
                break;
            }
        }
    } else { /* RSS */
        wx_rss_t *r = &p->r.rss;
        if (id == E_TITLE && txt && par == E_ITEM) {
            p->title_match = find_ci(p->txt, p->txt_n, "sea", true) ||
                             find_ci(p->txt, p->txt_n, "wave height", false);
        } else if (id == E_LINK && txt && par == E_ITEM) {
            if (!p->txt_over && p->txt_n > 0 && p->txt_n < WX_RSS_LINK_MAX) {
                p->have_link = 1;
                if (r->n < WX_RSS_MAX_LINKS) memcpy(r->link[r->n], p->txt, p->txt_n + 1u);
            } else {
                p->link_long = 1;
            }
        } else if (id == E_ITEM) {
            if (p->title_match) {
                if (p->have_link) {
                    if (r->n_total < 255) r->n_total++;
                    if (r->n < WX_RSS_MAX_LINKS) r->n++;
                } else if (p->link_long) {
                    if (r->n_skipped_long < 255) r->n_skipped_long++;
                }
            }
            p->in_item = 0;
        }
    }
    p->sink = SK_NONE;
    txt_reset(p);
    p->tok_n = 0;
}

/* ---- XML tokenizer ------------------------------------------------------------------------ */
static uint8_t lookup_id(const char *name, size_t n)
{
    const char *loc = name;
    for (size_t i = 0; i < n; i++) if (name[i] == ':') loc = name + i + 1;
    size_t ln = n - (size_t)(loc - name);
    for (size_t i = 0; i < sizeof(k_names) / sizeof(k_names[0]); i++) {
        if (strlen(k_names[i].n) == ln && memcmp(k_names[i].n, loc, ln) == 0) return k_names[i].id;
    }
    return E_OTHER;
}

static void finish_name(wx_parser_t *p)
{
    uint8_t id = (p->name_n > 43) ? E_OTHER : lookup_id(p->name, p->name_n);
    if (p->depth >= WX_STACK_MAX || p->root_closed) { set_err(p, WX_ERR_XML); return; }
    p->stack[p->depth++] = id;
    p->elem = id;
    p->attr_n = 0;
    p->attr_is_name = 0;
    p->attr_is_id = 0;
    on_open(p, id);
}

static void do_close(wx_parser_t *p)
{
    if (p->depth == 0) { set_err(p, WX_ERR_XML); return; }
    on_close(p, p->stack[p->depth - 1]);
    p->depth--;
    if (p->depth == 0) p->root_closed = 1;
}

static void end_attr(wx_parser_t *p)
{
    if (p->kind == WX_KIND_OBS && p->elem == E_POINT && p->attr_is_id && !p->aval_over && p->aval_n > 6 &&
        memcmp(p->aval, "point-", 6) == 0 && !p->exception) {
        uint32_t id = 0;
        if (parse_u32(p->aval + 6, (size_t)p->aval_n - 6u, &id)) p->obs_id = id;
    }
    if (p->elem == E_FIELD && p->attr_is_name && (is_series(p) || p->kind == WX_KIND_OBS) && !p->exception) {
        const char *const *cols = (p->kind == WX_KIND_FORECAST) ? k_fc_cols
                                  : (p->kind == WX_KIND_OBS) ? k_ob_cols : k_wv_cols;
        unsigned nc = (p->kind == WX_KIND_OBS) ? WX_OBS_COLS : p->r.series.ncols;
        if (p->fields_seen < nc && !p->aval_over && strlen(cols[p->fields_seen]) == p->aval_n &&
            memcmp(cols[p->fields_seen], p->aval, p->aval_n) == 0) p->fields_ok++;
        if (p->fields_seen < 255) p->fields_seen++;
    }
}

static void attr_name_done(wx_parser_t *p)
{
    p->attr_is_name = (p->attr_n == 4 && memcmp(p->attr, "name", 4) == 0);
    p->attr_is_id = (p->attr_n == 6 && memcmp(p->attr, "gml:id", 6) == 0);
}

static void aval_add(wx_parser_t *p, char c)
{
    if (!p->attr_is_name && !p->attr_is_id) return;
    if (p->aval_n < sizeof(p->aval)) p->aval[p->aval_n++] = c;
    else p->aval_over = 1;
}

static void emit_entity(wx_parser_t *p)
{
    char out[4];
    size_t n = 0;
    uint32_t cp = 0;
    bool ok = false;
    p->ent[p->ent_n] = '\0';
    if (strcmp(p->ent, "amp") == 0) { cp = '&'; ok = true; }
    else if (strcmp(p->ent, "lt") == 0) { cp = '<'; ok = true; }
    else if (strcmp(p->ent, "gt") == 0) { cp = '>'; ok = true; }
    else if (strcmp(p->ent, "quot") == 0) { cp = '"'; ok = true; }
    else if (strcmp(p->ent, "apos") == 0) { cp = '\''; ok = true; }
    else if (p->ent[0] == '#' && p->ent_n >= 2) {
        bool hex = (p->ent[1] == 'x' || p->ent[1] == 'X');
        size_t i = hex ? 2 : 1;
        ok = (i < p->ent_n);
        for (; i < p->ent_n && ok; i++) {
            char c = lower(p->ent[i]);
            unsigned d;
            if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
            else if (hex && c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
            else { ok = false; break; }
            cp = cp * (hex ? 16u : 10u) + d;
            if (cp > 0x10FFFFu) { ok = false; break; }
        }
    }
    if (ok) n = utf8_encode(cp, out);
    for (size_t i = 0; i < n; i++) {
        if (p->ent_ret == S_AVAL) aval_add(p, out[i]); else text_char(p, out[i]);
    }
}

static void step(wx_parser_t *p, char c)
{
    switch (p->state) {
    case S_TEXT:
        if (c == '<') p->state = S_LT;
        else if (c == '&') { p->ent_n = 0; p->ent_ret = S_TEXT; p->state = S_ENT; }
        else text_char(p, c);
        break;
    case S_LT:
        if (c == '/') p->state = S_CLOSE;
        else if (c == '?') { p->dash_n = 0; p->state = S_PI; }
        else if (c == '!') { p->bang_n = 0; p->state = S_BANG; }
        else if (is_alpha(c) || c == '_' || c == ':') {
            p->name[0] = c; p->name_n = 1; p->selfclose = 0; p->state = S_NAME;
        } else set_err(p, WX_ERR_XML);
        break;
    case S_NAME:
        if (is_ws(c) || c == '>' || c == '/') {
            finish_name(p);
            if (c == '>') p->state = S_TEXT;
            else { p->selfclose = (c == '/'); p->state = S_ATTRS; }
        } else if (p->name_n < 43) p->name[p->name_n++] = c;
        else p->name_n = 44;
        break;
    case S_ATTRS:
        if (is_ws(c)) break;
        if (c == '>') {
            p->state = S_TEXT;
            if (p->selfclose) do_close(p);
        } else if (c == '/') p->selfclose = 1;
        else { p->attr[0] = c; p->attr_n = 1; p->state = S_ANAME; }
        break;
    case S_ANAME:
        if (c == '=' || is_ws(c)) { attr_name_done(p); p->state = S_AEQ; }
        else if (p->attr_n < sizeof(p->attr)) p->attr[p->attr_n++] = c;
        else p->attr_n = (uint8_t)(sizeof(p->attr) + 1);
        break;
    case S_AEQ:
        if (c == '"' || c == '\'') { p->attr_quote = (uint8_t)c; p->aval_n = 0; p->aval_over = 0; p->state = S_AVAL; }
        else if (c != '=' && !is_ws(c)) set_err(p, WX_ERR_XML);
        break;
    case S_AVAL:
        if ((uint8_t)c == p->attr_quote) { end_attr(p); p->state = S_ATTRS; }
        else if (c == '&') { p->ent_n = 0; p->ent_ret = S_AVAL; p->state = S_ENT; }
        else aval_add(p, c);
        break;
    case S_CLOSE:
        if (c == '>') { p->state = S_TEXT; do_close(p); }
        break;
    case S_PI:
        if (c == '>' && p->dash_n) p->state = S_TEXT;
        p->dash_n = (c == '?');
        break;
    case S_BANG:
        if (p->bang_n < sizeof(p->bang)) p->bang[p->bang_n] = c;
        p->bang_n++;
        if (p->bang[0] == '-') {
            if (p->bang_n == 2) {
                if (p->bang[1] == '-') { p->dash_n = 0; p->state = S_COMMENT; }
                else p->state = S_SKIPGT;
            }
        } else if (p->bang[0] == '[') {
            if (p->bang_n == 7) {
                if (memcmp(p->bang, "[CDATA[", 7) == 0) { p->cd_brk = 0; p->state = S_CDATA; }
                else p->state = S_SKIPGT;
            }
        } else {
            p->state = (c == '>') ? S_TEXT : S_SKIPGT;
        }
        break;
    case S_COMMENT:
        if (c == '>' && p->dash_n >= 2) p->state = S_TEXT;
        else if (c == '-') { if (p->dash_n < 2) p->dash_n++; }
        else p->dash_n = 0;
        break;
    case S_CDATA:
        if (c == ']') {
            if (p->cd_brk == 2) text_char(p, ']'); else p->cd_brk++;
        } else if (c == '>' && p->cd_brk == 2) {
            p->cd_brk = 0;
            p->state = S_TEXT;
        } else {
            while (p->cd_brk > 0) { text_char(p, ']'); p->cd_brk--; }
            text_char(p, c);
        }
        break;
    case S_SKIPGT:
        if (c == '>') p->state = S_TEXT;
        break;
    case S_ENT:
        if (c == ';') { emit_entity(p); p->state = p->ent_ret; }
        else if (p->ent_n < sizeof(p->ent) - 1) p->ent[p->ent_n++] = c;
        else p->state = p->ent_ret;   /* not an entity: drop it */
        break;
    default:
        set_err(p, WX_ERR_XML);
        break;
    }
}

/* ---- public API --------------------------------------------------------------------------- */
void wx_parser_init(wx_parser_t *p, wx_kind_t kind, double lat, double lon)
{
    memset(p, 0, sizeof(*p));
    p->kind = (uint8_t)kind;
    p->plat = lat;
    p->plon = lon;
    p->kx = 111.195 * cos(lat * (PI_D / 180.0));
    p->poly_d2 = p->area_d2 = 1e300;
    if (kind == WX_KIND_FORECAST || kind == WX_KIND_WAVES) {
        wx_series_t *s = &p->r.series;
        s->kind = kind;
        if (kind == WX_KIND_FORECAST) {
            s->ncols = 6;
            static const uint16_t sc[6] = { 10, 10, 1, 10, 10, 10 };
            memcpy(s->scale, sc, sizeof(sc));
        } else {
            s->ncols = 3;
            static const uint16_t sc[3] = { 100, 1, 10 };
            memcpy(s->scale, sc, sizeof(sc));
        }
    } else if (kind == WX_KIND_CAP) {
        p->r.cap.wind_ms = -1;
        p->r.cap.wave_dm = -1;
        p->r.cap.near_km = -1.0f;
    } else if (kind == WX_KIND_OBS) {
        p->obs_radius = WX_OBS_RADIUS_DEFAULT_NM;
        p->r.o.obs.radius_nm = WX_OBS_RADIUS_DEFAULT_NM;
        p->obs_cur_g = 0xFF;
    }
}

void wx_parser_set_radius_nm(wx_parser_t *p, float nm)
{
    if (p->kind != WX_KIND_OBS || !(nm > 0.0f)) return;
    p->obs_radius = nm;
    p->r.o.obs.radius_nm = nm;
}

wx_status_t wx_parser_feed(wx_parser_t *p, const void *data, size_t len)
{
    const uint8_t *b = (const uint8_t *)data;
    for (size_t i = 0; i < len && p->status == WX_OK; i++) step(p, (char)b[i]);
    return (wx_status_t)p->status;
}

wx_status_t wx_parser_finish(wx_parser_t *p)
{
    if (p->finished) return (wx_status_t)p->status;
    if (p->exception) {
        set_err(p, WX_ERR_EXCEPTION);
        p->status = WX_ERR_EXCEPTION;   /* wins over a parse error in the rest of the report */
        return WX_ERR_EXCEPTION;
    }
    if (p->status != WX_OK) return (wx_status_t)p->status;
    if (p->state != S_TEXT || !p->root_closed || p->depth != 0) {
        set_err(p, WX_ERR_TRUNCATED);
        return WX_ERR_TRUNCATED;
    }
    if (is_series(p)) {
        const wx_series_t *s = &p->r.series;
        if (!p->have_analysis || p->pos_rows == 0) set_err(p, WX_ERR_FORMAT);
        else if (p->tup_rows != p->pos_rows) set_err(p, WX_ERR_ROWS);
        else if (p->fields_seen != s->ncols || p->fields_ok != s->ncols) set_err(p, WX_ERR_FORMAT);
    } else if (p->kind == WX_KIND_CAP) {
        if (!p->done_en) set_err(p, WX_ERR_NO_EN);
    } else if (p->kind == WX_KIND_OBS && p->obs_have_data) {
        /* no stations at all (empty FeatureCollection) is a valid, empty result */
        if (p->pos_rows == 0 || p->tup_rows != p->pos_rows) set_err(p, WX_ERR_ROWS);
        else if (p->fields_seen != WX_OBS_COLS || p->fields_ok != WX_OBS_COLS) set_err(p, WX_ERR_FORMAT);
    }
    if (p->status == WX_OK && p->kind == WX_KIND_OBS) {
        wx_obs_t *ob = &p->r.o.obs;
        unsigned n = 0, total = 0;
        uint32_t newest = 0;
        for (unsigned i = 0; i < p->obs_npt; i++) if (p->r.o.pt_flag[i] & 1u) total++;
        for (unsigned i = 0; i < ob->n; i++) {
            wx_obs_station_t *s = &ob->st[i];
            if ((s->missing & 7u) == 7u) continue;           /* no wind value at all: not listed */
            for (unsigned c = 0; c < WX_OBS_COLS; c++) if (wx_obs_has(s, c) && s->t[c] > newest) newest = s->t[c];
            if (n != i) ob->st[n] = *s;
            n++;
        }
        for (unsigned i = n; i < ob->n; i++) memset(&ob->st[i], 0, sizeof(ob->st[i]));
        ob->n = (uint8_t)n;
        ob->n_total = (uint8_t)(total > 255 ? 255 : total);
        ob->obs_utc = newest;
    }
    if (p->status == WX_OK) p->finished = 1;
    return (wx_status_t)p->status;
}

const wx_series_t *wx_parser_series(const wx_parser_t *p)
{
    return (p->finished && p->status == WX_OK && is_series(p)) ? &p->r.series : NULL;
}

const wx_cap_t *wx_parser_cap(const wx_parser_t *p)
{
    return (p->finished && p->status == WX_OK && p->kind == WX_KIND_CAP) ? &p->r.cap : NULL;
}

const wx_rss_t *wx_parser_rss(const wx_parser_t *p)
{
    return (p->finished && p->status == WX_OK && p->kind == WX_KIND_RSS) ? &p->r.rss : NULL;
}

const wx_obs_t *wx_parser_obs(const wx_parser_t *p)
{
    return (p->finished && p->status == WX_OK && p->kind == WX_KIND_OBS) ? &p->r.o.obs : NULL;
}

const char *wx_parser_error_text(const wx_parser_t *p) { return p->errtext; }

const char *wx_status_str(wx_status_t s)
{
    switch (s) {
    case WX_OK: return "ok";
    case WX_ERR_XML: return "malformed XML";
    case WX_ERR_TRUNCATED: return "truncated";
    case WX_ERR_EXCEPTION: return "FMI ExceptionReport";
    case WX_ERR_FORMAT: return "unexpected structure";
    case WX_ERR_ROWS: return "row count mismatch";
    case WX_ERR_TOO_MANY: return "too many rows";
    case WX_ERR_VALUE: return "bad value";
    case WX_ERR_NO_EN: return "no en-GB info";
    }
    return "?";
}
