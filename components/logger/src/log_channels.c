#include "log_channels.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define KN   ND_MS_TO_KN
#define DEG  (180.0 / ND_PI)
#define NMI  ND_M_TO_NM

/* key, unit, field, mul, add, decimals, offset_raw, circ_period, circ_signed, file, t23 */
#define LIN(k, u, f, m, a, d, file, t23) { k, u, f, m, a, d, 0, 0, false, file, t23 }
#define CIRC(k, f, sgn, file, t23)       { k, "deg", f, DEG, 0.0, 1, 0, 3600, sgn, file, t23 }

static const log_channel_t s_tab[] = {
    /* ---- nav.csv (0..23) ---- */
    LIN ("best_sog",   "kn",   ND_F_BEST_SOG,     KN,       0.0,     2, LOG_FILE_NAV, true),
    CIRC("best_cog",           ND_F_BEST_COG,     false,             LOG_FILE_NAV, true),
    LIN ("gnss_sog",   "kn",   ND_F_GNSS_SOG,     KN,       0.0,     2, LOG_FILE_NAV, false),
    CIRC("gnss_cog",           ND_F_GNSS_COG,     false,             LOG_FILE_NAV, false),
    LIN ("stw",        "kn",   ND_F_STW,          KN,       0.0,     2, LOG_FILE_NAV, true),
    CIRC("hdg_true",           ND_F_HDG_TRUE,     false,             LOG_FILE_NAV, true),
    CIRC("hdg_mag",            ND_F_HDG_MAG,      false,             LOG_FILE_NAV, false),
    LIN ("roll",       "deg",  ND_F_ROLL,         DEG,      0.0,     1, LOG_FILE_NAV, true),
    LIN ("pitch",      "deg",  ND_F_PITCH,        DEG,      0.0,     1, LOG_FILE_NAV, false),
    LIN ("rot",        "dps",  ND_F_ROT,          DEG,      0.0,     2, LOG_FILE_NAV, false),
    LIN ("depth_keel", "m",    ND_F_DEPTH_KEEL,   1.0,      0.0,     2, LOG_FILE_NAV, true),
    LIN ("water_temp", "degC", ND_F_WATER_TEMP,   1.0, -ND_KELVIN_OFFSET, 2, LOG_FILE_NAV, true),
    LIN ("air_temp",   "degC", ND_F_AIR_TEMP,     1.0, -ND_KELVIN_OFFSET, 2, LOG_FILE_NAV, true),
    { "pressure", "hPa", ND_F_PRESSURE, 0.01, 0.0, 2, 100000, 0, false, LOG_FILE_NAV, true },
    CIRC("cur_set",            ND_F_CURRENT_SET,  false,             LOG_FILE_NAV, false),
    LIN ("cur_drift",  "kn",   ND_F_CURRENT_DRIFT, KN,      0.0,     2, LOG_FILE_NAV, true),
    LIN ("gnss_hdop",  "",     ND_F_GNSS_HDOP,    1.0,      0.0,     2, LOG_FILE_NAV, true),
    LIN ("gnss_sats",  "",     ND_F_GNSS_SATS,    1.0,      0.0,     0, LOG_FILE_NAV, false),
    LIN ("ep_radius",  "NM",   ND_F_EP_RADIUS,    NMI,      0.0,     3, LOG_FILE_NAV, false),
    LIN ("gnss_ep_dist", "NM", ND_F_GNSS_EP_DIST, NMI,      0.0,     3, LOG_FILE_NAV, false),
    LIN ("integrity",  "",     ND_F_INTEGRITY_STATE, 1.0,   0.0,     0, LOG_FILE_NAV, false),
    LIN ("engine_state", "",   ND_F_ENGINE_STATE, 1.0,      0.0,     0, LOG_FILE_NAV, true),
    LIN ("log_trip",   "NM",   ND_F_LOG_TRIP,     NMI,      0.0,     1, LOG_FILE_NAV, false),
    LIN ("variation",  "deg",  ND_F_VARIATION,    DEG,      0.0,     1, LOG_FILE_NAV, false),
    /* ---- wind.csv (24..33) ---- */
    CIRC("awa",                ND_F_AWA,          true,              LOG_FILE_WIND, true),
    LIN ("aws",        "kn",   ND_F_AWS,          KN,       0.0,     2, LOG_FILE_WIND, true),
    CIRC("twa",                ND_F_TWA,          true,              LOG_FILE_WIND, true),
    LIN ("tws",        "kn",   ND_F_TWS,          KN,       0.0,     2, LOG_FILE_WIND, true),
    CIRC("twd",                ND_F_TWD,          false,             LOG_FILE_WIND, true),
    LIN ("gws",        "kn",   ND_F_GWS,          KN,       0.0,     2, LOG_FILE_WIND, true),
    CIRC("gwd",                ND_F_GWD,          false,             LOG_FILE_WIND, true),
    LIN ("vmg",        "kn",   ND_F_VMG,          KN,       0.0,     2, LOG_FILE_WIND, true),
    LIN ("tws_ext",    "kn",   ND_F_TWS_EXT,      KN,       0.0,     2, LOG_FILE_WIND, false),
    CIRC("twd_ext",            ND_F_TWD_EXT,      false,             LOG_FILE_WIND, false),
    /* ---- energy.csv (34..47) ---- */
    LIN ("house_v",    "V",    ND_F_HOUSE_V,      1.0,      0.0,     2, LOG_FILE_ENERGY, true),
    LIN ("house_i",    "A",    ND_F_HOUSE_I,      1.0,      0.0,     2, LOG_FILE_ENERGY, true),
    LIN ("soc",        "pct",  ND_F_HOUSE_SOC,    100.0,    0.0,     1, LOG_FILE_ENERGY, true),
    LIN ("consumed",   "Ah",   ND_F_HOUSE_CONSUMED_AH, 1.0, 0.0,     1, LOG_FILE_ENERGY, true),
    LIN ("ttg",        "min",  ND_F_HOUSE_TTG,    1.0 / 60.0, 0.0,   0, LOG_FILE_ENERGY, true),
    LIN ("starter_v",  "V",    ND_F_STARTER_V,    1.0,      0.0,     2, LOG_FILE_ENERGY, true),
    LIN ("orion_state", "",    ND_F_ORION_STATE,  1.0,      0.0,     0, LOG_FILE_ENERGY, false),
    LIN ("orion_in_i", "A",    ND_F_ORION_IN_I,   1.0,      0.0,     2, LOG_FILE_ENERGY, true),
    LIN ("orion_out_v", "V",   ND_F_ORION_OUT_V,  1.0,      0.0,     2, LOG_FILE_ENERGY, true),
    LIN ("orion_out_i", "A",   ND_F_ORION_OUT_I,  1.0,      0.0,     2, LOG_FILE_ENERGY, true),
    LIN ("chg_state",  "",     ND_F_CHG_STATE,    1.0,      0.0,     0, LOG_FILE_ENERGY, false),
    LIN ("chg_v",      "V",    ND_F_CHG_V,        1.0,      0.0,     2, LOG_FILE_ENERGY, true),
    LIN ("chg_i",      "A",    ND_F_CHG_I,        1.0,      0.0,     2, LOG_FILE_ENERGY, true),
    LIN ("chg_temp",   "degC", ND_F_CHG_TEMP,     1.0, -ND_KELVIN_OFFSET, 2, LOG_FILE_ENERGY, true),
};

#define TAB_N ((int)(sizeof s_tab / sizeof s_tab[0]))

_Static_assert(sizeof s_tab / sizeof s_tab[0] <= LOG_MAX_CHANNELS, "too many channels");

static const double s_pow10[] = { 1, 10, 100, 1000, 10000, 100000 };

int log_channel_count(void) { return TAB_N; }

const log_channel_t *log_channel(int ch)
{
    return (ch >= 0 && ch < TAB_N) ? &s_tab[ch] : NULL;
}

int log_channel_find(const char *key)
{
    if (!key) {
        return -1;
    }
    for (int i = 0; i < TAB_N; i++) {
        if (strcmp(s_tab[i].key, key) == 0) {
            return i;
        }
    }
    return -1;
}

int log_channels_in_file(log_file_t f)
{
    int n = 0;
    for (int i = 0; i < TAB_N; i++) {
        if (s_tab[i].file == (uint8_t)f) {
            n++;
        }
    }
    return n;
}

int log_channel_in_file(log_file_t f, int idx)
{
    for (int i = 0; i < TAB_N; i++) {
        if (s_tab[i].file == (uint8_t)f && idx-- == 0) {
            return i;
        }
    }
    return -1;
}

int32_t log_chan_wrap(int ch, int32_t raw)
{
    const log_channel_t *c = log_channel(ch);
    if (!c || c->circ_period <= 0) {
        return raw;
    }
    int32_t p = c->circ_period;
    int32_t lo = c->circ_signed ? -p / 2 : 0;
    int32_t r = (raw - lo) % p;
    if (r < 0) {
        r += p;
    }
    return r + lo;
}

static int16_t finish_scaled(int ch, int64_t scaled)
{
    const log_channel_t *c = &s_tab[ch];
    int64_t raw = scaled - c->offset_raw;
    if (c->circ_period > 0) {
        raw = log_chan_wrap(ch, (int32_t)(raw % 1000000));
    }
    if (raw > 32767) {
        raw = 32767;
    }
    if (raw < -32767) {
        raw = -32767;
    }
    return (int16_t)raw;
}

int16_t log_chan_encode(int ch, double si)
{
    const log_channel_t *c = log_channel(ch);
    if (!c || isnan(si)) {
        return LOG_NODATA;
    }
    double x = (si * c->mul + c->add) * s_pow10[c->decimals];
    if (x > 1e9) {
        x = 1e9;
    }
    if (x < -1e9) {
        x = -1e9;
    }
    return finish_scaled(ch, (int64_t)floor(x + 0.5));
}

double log_chan_decode(int ch, int16_t raw)
{
    const log_channel_t *c = log_channel(ch);
    if (!c || raw == LOG_NODATA) {
        return NAN;
    }
    return ((double)raw + (double)c->offset_raw) / s_pow10[c->decimals];
}

int log_chan_format(int ch, int16_t raw, char *buf, size_t cap)
{
    const log_channel_t *c = log_channel(ch);
    if (!c || !buf || cap == 0) {
        return -1;
    }
    if (raw == LOG_NODATA) {
        buf[0] = '\0';
        return 0;
    }
    int64_t scaled = (int64_t)raw + c->offset_raw;
    bool neg = scaled < 0;
    uint64_t a = (uint64_t)(neg ? -scaled : scaled);
    uint64_t div = (uint64_t)s_pow10[c->decimals];
    uint64_t ip = a / div, fp = a % div;
    char tmp[48];
    int n = 0;
    if (neg) {
        tmp[n++] = '-';
    }
    n += snprintf(tmp + n, sizeof tmp - (size_t)n, "%llu", (unsigned long long)ip);
    if (c->decimals > 0) {
        n += snprintf(tmp + n, sizeof tmp - (size_t)n, ".%0*llu", c->decimals, (unsigned long long)fp);
    }
    if ((size_t)n + 1 > cap) {
        return -1;
    }
    memcpy(buf, tmp, (size_t)n + 1);
    return n;
}

bool log_chan_parse(int ch, const char *s, size_t len, int16_t *raw)
{
    const log_channel_t *c = log_channel(ch);
    if (!c || !raw || (!s && len)) {
        return false;
    }
    if (len == 0) {
        *raw = LOG_NODATA;
        return true;
    }
    size_t i = 0;
    bool neg = false;
    if (s[i] == '-') {
        neg = true;
        i++;
    }
    int64_t ip = 0;
    size_t nd = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        ip = ip * 10 + (s[i] - '0');
        if (++nd > 12) {
            return false;
        }
        i++;
    }
    int64_t fp = 0;
    int fd = 0;
    int round_digit = 0;
    size_t fdigits = 0;
    if (i < len && s[i] == '.') {
        i++;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            if (fd < c->decimals) {
                fp = fp * 10 + (s[i] - '0');
                fd++;
            } else if (fd == c->decimals && round_digit == 0) {
                round_digit = s[i] - '0';
                fd++;
            }
            fdigits++;
            i++;
        }
    }
    if (i != len || (nd == 0 && fdigits == 0)) {
        return false;
    }
    int dec = c->decimals;
    int have = fd > dec ? dec : fd;
    for (; have < dec; have++) {
        fp *= 10;
    }
    int64_t scaled = ip * (int64_t)s_pow10[dec] + fp;
    if (round_digit >= 5) {
        scaled++;
    }
    if (neg) {
        scaled = -scaled;
    }
    *raw = finish_scaled(ch, scaled);
    return true;
}
