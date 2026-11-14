#include "nm_units.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Lower limits (m/s) of Beaufort forces 1..12 (WMO). */
static const double s_bft_lower[12] = {
    0.3, 1.6, 3.4, 5.5, 8.0, 10.8, 13.9, 17.2, 20.8, 24.5, 28.5, 32.7
};

static const char *const s_bft_name[13] = {
    "Calm", "Light air", "Light breeze", "Gentle breeze", "Moderate breeze",
    "Fresh breeze", "Strong breeze", "Near gale", "Gale", "Strong gale",
    "Storm", "Violent storm", "Hurricane"
};

int nm_beaufort(double ms)
{
    if (!(ms > 0.0)) return 0;   /* also catches NAN */
    int f = 0;
    while (f < 12 && ms >= s_bft_lower[f]) f++;
    return f;
}

const char *nm_beaufort_name(int force)
{
    return (force >= 0 && force <= 12) ? s_bft_name[force] : "";
}

static int fail(char *buf, size_t n)
{
    if (buf && n >= 4) strcpy(buf, "---");
    return -1;
}

static int format_ll(char *buf, size_t n, double v, double limit, int deg_digits,
                     char pos, char neg, nm_ll_fmt_t fmt)
{
    if (!buf || n == 0) return -1;
    if (!isfinite(v) || fabs(v) > limit) return fail(buf, n);

    char h = (v < 0.0) ? neg : pos;
    double a = fabs(v);
    int len;

    switch (fmt) {
    case NM_LL_DD: {
        long long units = llround(a * 1e5);   /* 1e-5 deg ~ 1 m */
        if (units == 0) h = pos;
        len = snprintf(buf, n, "%0*lld.%05lld%s %c", deg_digits,
                       units / 100000, units % 100000, NM_DEG_STR, h);
        break;
    }
    case NM_LL_DMS: {
        long long t = llround(a * 3600.0 * 10.0);   /* tenths of arc second */
        if (t == 0) h = pos;
        long long deg = t / 36000, rem = t % 36000;
        len = snprintf(buf, n, "%0*lld%s %02lld' %02lld.%lld\" %c", deg_digits, deg,
                       NM_DEG_STR, rem / 600, (rem % 600) / 10, rem % 10, h);
        break;
    }
    case NM_LL_DDM:
    default: {
        long long t = llround(a * 60.0 * 1000.0);   /* thousandths of minute */
        if (t == 0) h = pos;
        long long deg = t / 60000, rem = t % 60000;
        len = snprintf(buf, n, "%0*lld%s %02lld.%03lld' %c", deg_digits, deg,
                       NM_DEG_STR, rem / 1000, rem % 1000, h);
        break;
    }
    }
    if (len < 0 || (size_t)len >= n) {
        buf[0] = '\0';
        return -1;
    }
    return len;
}

int nm_format_lat(char *buf, size_t n, double lat_deg, nm_ll_fmt_t fmt)
{
    return format_ll(buf, n, lat_deg, 90.0, 2, 'N', 'S', fmt);
}

int nm_format_lon(char *buf, size_t n, double lon_deg, nm_ll_fmt_t fmt)
{
    return format_ll(buf, n, lon_deg, 180.0, 3, 'E', 'W', fmt);
}
