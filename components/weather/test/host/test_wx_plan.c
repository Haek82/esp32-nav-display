/* Host tests of the weather service's pure helpers: window, URLs, file names, retention, meta. */
#include <string.h>

#include "unity.h"
#include "wx_plan.h"

void setUp(void) {}
void tearDown(void) {}

/* 2026-11-19T14:37:25Z */
#define T0 1795099045u

static void test_formats(void)
{
    char b[32];
    wx_fmt_iso(T0, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("2026-11-19T14:37:25Z", b);
    wx_fmt_day(T0, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("2026-11-19", b);
    TEST_ASSERT_EQUAL_UINT(1437, wx_hhmm(T0));
    wx_fmt_day(951782400u, b, sizeof b);                 /* 2000-02-29 */
    TEST_ASSERT_EQUAL_STRING("2000-02-29", b);
    wx_fmt_iso(0, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("1970-01-01T00:00:00Z", b);
}

static void test_window(void)
{
    uint32_t s, e;
    char a[24], z[24];
    wx_window(T0, 3, &s, &e);                            /* range 3 d is capped at 66 h */
    wx_fmt_iso(s, a, sizeof a);
    wx_fmt_iso(e, z, sizeof z);
    TEST_ASSERT_EQUAL_STRING("2026-11-19T11:00:00Z", a);
    TEST_ASSERT_EQUAL_STRING("2026-11-22T08:00:00Z", z);
    TEST_ASSERT_EQUAL_UINT32(69u * 3600u, e - s);
    wx_window(T0, 1, &s, &e);
    TEST_ASSERT_EQUAL_UINT32(27u * 3600u, e - s);
    wx_window(T0, 10, &s, &e);
    TEST_ASSERT_EQUAL_UINT32(69u * 3600u, e - s);
    wx_window(T0 - T0 % 3600u, 2, &s, &e);               /* exactly on the hour */
    wx_fmt_iso(s, a, sizeof a);
    TEST_ASSERT_EQUAL_STRING("2026-11-19T11:00:00Z", a);
    TEST_ASSERT_TRUE((e - s) / 3600u + 1 <= 73);         /* rows fit wx_series_t */
}

static void test_obs_request(void)
{
    uint32_t s, e;
    char a[24], u[WX_URL_MAX];
    wx_obs_window(T0, &s, &e);                           /* 14:37:25 -> [13:50, 14:30] */
    wx_fmt_iso(s, a, sizeof a);
    TEST_ASSERT_EQUAL_STRING("2026-11-19T13:50:00Z", a);
    wx_fmt_iso(e, a, sizeof a);
    TEST_ASSERT_EQUAL_STRING("2026-11-19T14:30:00Z", a);
    wx_obs_window(T0 - T0 % 600u, &s, &e);               /* exactly on a step */
    TEST_ASSERT_EQUAL_UINT32(40u * 60u, e - s);
    double x0, y0, x1, y1;
    wx_obs_bbox(59.973, 23.437, 25.0, &x0, &y0, &x1, &y1);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 59.5563, y0);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 60.3897, y1);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 22.6043, x0);       /* lon span scaled by 1/cos(lat) */
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 24.2697, x1);
    wx_obs_bbox(89.9, 179.9, 50.0, &x0, &y0, &x1, &y1);   /* clamped to the globe, no division by ~0 */
    TEST_ASSERT_TRUE(y1 <= 90.0 && x1 <= 180.0 && x0 >= -180.0);
    int n = wx_build_obs_url(59.973, 23.437, 25.0, T0, u, sizeof u);
    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_EQUAL_INT((int)strlen(u), n);
    TEST_ASSERT_EQUAL_STRING(
        "https://opendata.fmi.fi/wfs?service=WFS&version=2.0.0&request=getFeature"
        "&storedquery_id=fmi::observations::weather::multipointcoverage"
        "&bbox=22.604,59.556,24.270,60.390&starttime=2026-11-19T13:50:00Z&endtime=2026-11-19T14:30:00Z"
        "&timestep=10&parameters=ws_10min,wg_10min,wd_10min,t2m,p_sea", u);
    TEST_ASSERT_TRUE(n < WX_URL_MAX);
    TEST_ASSERT_EQUAL_INT(-1, wx_build_obs_url(59.973, 23.437, 25.0, T0, u, 100));       /* too small */
    TEST_ASSERT_EQUAL_INT(-1, wx_build_obs_url(91.0, 23.437, 25.0, T0, u, sizeof u));
    TEST_ASSERT_EQUAL_INT(-1, wx_build_obs_url(59.0, 23.0, 0.0, T0, u, sizeof u));
    TEST_ASSERT_EQUAL_INT(-1, wx_build_obs_url(59.0, 23.0, 500.0, T0, u, sizeof u));
    /* file name */
    TEST_ASSERT_EQUAL_INT(12, wx_file_name(WXF_OBS, 1437, 0, false, a, sizeof a));
    TEST_ASSERT_EQUAL_STRING("obs-1437.xml", a);
    wx_file_name(WXF_OBS, 5, 0, true, a, sizeof a);
    TEST_ASSERT_EQUAL_STRING("obs-0005.xml.part", a);
    unsigned hm, idx;
    bool part;
    TEST_ASSERT_EQUAL(WXF_OBS, wx_name_parse("obs-2359.xml", &hm, &idx, &part));
    TEST_ASSERT_EQUAL_UINT(2359, hm);
    TEST_ASSERT_FALSE(part);
    TEST_ASSERT_EQUAL(WXF_OBS, wx_name_parse("obs-0000.xml.part", NULL, NULL, &part));
    TEST_ASSERT_TRUE(part);
    TEST_ASSERT_EQUAL(WXF_NONE, wx_name_parse("obs-2460.xml", NULL, NULL, NULL));
    TEST_ASSERT_EQUAL(WXF_NONE, wx_name_parse("obs-1200.txt", NULL, NULL, NULL));
}

static void test_url(void)
{
    char u[WX_URL_MAX];
    uint32_t s, e;
    wx_window(T0, 3, &s, &e);
    int n = wx_build_url(WXF_FORECAST, 59.95, 24.6, s, e, u, sizeof u);
    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_EQUAL_STRING(
        "https://opendata.fmi.fi/wfs?service=WFS&version=2.0.0&request=getFeature"
        "&storedquery_id=fmi::forecast::meps::surface::point::multipointcoverage"
        "&latlon=59.9500,24.6000&timestep=60&starttime=2026-11-19T11:00:00Z&endtime=2026-11-22T08:00:00Z"
        "&parameters=WindSpeedMS,WindGust,WindDirection,Pressure,Precipitation1h,Temperature", u);
    TEST_ASSERT_EQUAL_INT((int)strlen(u), n);
    n = wx_build_url(WXF_WAVES, -33.12346, -70.5, s, e, u, sizeof u);
    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_NOT_NULL(strstr(u, "wam::point::multipointcoverage"));
    TEST_ASSERT_NOT_NULL(strstr(u, "latlon=-33.1235,-70.5000&"));
    TEST_ASSERT_NOT_NULL(strstr(u, "parameters=SigWaveHeight,WaveDirection,WavePeriod"));
    TEST_ASSERT_EQUAL_INT(-1, wx_build_url(WXF_FORECAST, 59.9, 24.6, s, e, u, 100));      /* too small */
    TEST_ASSERT_EQUAL_INT(-1, wx_build_url(WXF_RSS, 59.9, 24.6, s, e, u, sizeof u));
    TEST_ASSERT_EQUAL_INT(-1, wx_build_url(WXF_FORECAST, 91.0, 24.6, s, e, u, sizeof u));
    TEST_ASSERT_EQUAL_INT(-1, wx_build_url(WXF_FORECAST, 59.9, 24.6, e, s, u, sizeof u));
}

static void test_names(void)
{
    char b[40];
    unsigned hm, idx;
    bool part;
    TEST_ASSERT_EQUAL_INT(17, wx_file_name(WXF_FORECAST, 1437, 0, false, b, sizeof b));
    TEST_ASSERT_EQUAL_STRING("forecast-1437.xml", b);
    wx_file_name(WXF_WAVES, 5, 0, true, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("waves-0005.xml.part", b);
    wx_file_name(WXF_WARN, 1200, 3, false, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("warn-1200-3.xml", b);
    wx_file_name(WXF_META, 2359, 0, false, b, sizeof b);
    TEST_ASSERT_EQUAL_STRING("meta-2359.txt", b);
    TEST_ASSERT_EQUAL_INT(-1, wx_file_name(WXF_FORECAST, 2400, 0, false, b, sizeof b));
    TEST_ASSERT_EQUAL_INT(-1, wx_file_name(WXF_FORECAST, 1200, 0, false, b, 8));

    TEST_ASSERT_EQUAL(WXF_FORECAST, wx_name_parse("forecast-1437.xml", &hm, &idx, &part));
    TEST_ASSERT_EQUAL_UINT(1437, hm);
    TEST_ASSERT_FALSE(part);
    TEST_ASSERT_EQUAL(WXF_WARN, wx_name_parse("warn-0905-12.xml.part", &hm, &idx, &part));
    TEST_ASSERT_EQUAL_UINT(905, hm);
    TEST_ASSERT_EQUAL_UINT(12, idx);
    TEST_ASSERT_TRUE(part);
    TEST_ASSERT_EQUAL(WXF_META, wx_name_parse("meta-0000.txt", &hm, &idx, &part));
    TEST_ASSERT_EQUAL(WXF_RSS, wx_name_parse("rss-2359.xml", NULL, NULL, NULL));
    const char *bad[] = {"forecast-2460.xml", "forecast-1437.csv", "forecast-14.xml", "forecast-1437.xml.bak",
                         "warn-1200.xml", "warn-1200-.xml", "nav.csv", "", "waves-12a0.xml", "../forecast-1200.xml"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        TEST_ASSERT_EQUAL_MESSAGE(WXF_NONE, wx_name_parse(bad[i], NULL, NULL, NULL), bad[i]);
    }
    /* generated names always parse back */
    for (unsigned k = 0; k < 4; k++) {
        wx_file_name((wx_file_t)k, 1015, 2, k % 2, b, sizeof b);
        TEST_ASSERT_EQUAL((wx_file_t)k, wx_name_parse(b, &hm, &idx, &part));
        TEST_ASSERT_EQUAL_UINT(1015, hm);
    }
    char p[64];
    TEST_ASSERT_EQUAL_INT(44, wx_path("/sdcard/weather", "2026-11-19", "forecast-1437.xml", p, sizeof p));
    TEST_ASSERT_EQUAL_STRING("/sdcard/weather/2026-11-19/forecast-1437.xml", p);
    TEST_ASSERT_EQUAL_INT(-1, wx_path("/sdcard/weather", "2026-11-19", "forecast-1437.xml", p, 30));
}

static void test_days_and_retention(void)
{
    int32_t d;
    TEST_ASSERT_TRUE(wx_day_parse("2026-11-19", &d));
    TEST_ASSERT_EQUAL_INT32(wx_days_of(T0), d);
    TEST_ASSERT_FALSE(wx_day_parse("2026-02-30", NULL));
    TEST_ASSERT_FALSE(wx_day_parse("2026-13-01", NULL));
    TEST_ASSERT_FALSE(wx_day_parse("no-utc", NULL));
    TEST_ASSERT_FALSE(wx_day_parse("2026-11-1", NULL));
    TEST_ASSERT_FALSE(wx_day_parse("2026/11/19", NULL));
    TEST_ASSERT_TRUE(wx_day_parse("2028-02-29", NULL));
    TEST_ASSERT_FALSE(wx_day_parse("2027-02-29", NULL));

    int32_t today = wx_days_of(T0);                      /* 2026-11-19, keep 30 days: 2026-10-20 and newer */
    TEST_ASSERT_FALSE(wx_day_expired("2026-11-19", today, 30));
    TEST_ASSERT_FALSE(wx_day_expired("2026-10-20", today, 30));
    TEST_ASSERT_TRUE(wx_day_expired("2026-10-19", today, 30));
    TEST_ASSERT_TRUE(wx_day_expired("2025-01-01", today, 30));
    TEST_ASSERT_FALSE(wx_day_expired("2026-12-01", today, 30));          /* future day (clock was wrong): kept */
    TEST_ASSERT_FALSE(wx_day_expired("lost+found", today, 30));
    TEST_ASSERT_FALSE(wx_day_expired("2026-10-19.bak", today, 30));
    TEST_ASSERT_TRUE(wx_day_expired("2026-11-17", today, 1));
    TEST_ASSERT_FALSE(wx_day_expired("2026-11-18", today, 1));
}

static void test_newest(void)
{
    int32_t d1, d2;
    wx_day_parse("2026-11-18", &d1);
    wx_day_parse("2026-11-19", &d2);
    TEST_ASSERT_TRUE(wx_stamp(d2, 5) > wx_stamp(d1, 2359));
    TEST_ASSERT_TRUE(wx_stamp(d2, 1437) > wx_stamp(d2, 1259));
    TEST_ASSERT_EQUAL_UINT32(T0 - T0 % 60u, wx_stamp_utc(wx_stamp(wx_days_of(T0), wx_hhmm(T0))));
}

static void test_misc(void)
{
    TEST_ASSERT_TRUE(wx_warn_alive(0, T0));
    TEST_ASSERT_TRUE(wx_warn_alive(T0 + 1, T0));
    TEST_ASSERT_FALSE(wx_warn_alive(T0, T0));
    TEST_ASSERT_TRUE(wx_warn_alive(T0 - 1000, 0));       /* UTC unknown: keep */
    TEST_ASSERT_EQUAL_UINT32(1000 + 7200, wx_next_fetch(1000, 120, 0));
    TEST_ASSERT_EQUAL_UINT32(1000 + 300, wx_next_fetch(1000, 120, 300));
    TEST_ASSERT_EQUAL_UINT32(1000 + 900, wx_next_fetch(1000, 15, 1800));   /* back-off never later than the interval */
}

static wx_cap_t mk(bool hit, float km, const char *code)
{
    wx_cap_t c;
    memset(&c, 0, sizeof c);
    c.sea = true;
    c.relevant = hit;
    c.near_km = km;
    strcpy(c.near_metarea, code);
    return c;
}

static void test_warn_select(void)
{
    wx_cap_t c[6];
    /* nothing */
    TEST_ASSERT_EQUAL_UINT8(0, wx_warn_select(c, 0));
    /* a hit wins over nearer-than-15 km candidates; hits keep nearest = false */
    c[0] = mk(false, 5.7f, "B5W");
    c[1] = mk(true, 0.0f, "B4W");
    c[2] = mk(false, 9.0f, "B7E");
    c[3] = mk(true, 0.0f, "B4W");
    TEST_ASSERT_EQUAL_UINT8(2, wx_warn_select(c, 4));
    TEST_ASSERT_TRUE(c[0].relevant && c[1].relevant);
    TEST_ASSERT_FALSE(c[0].nearest);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, c[1].near_km);
    TEST_ASSERT_FALSE(c[2].sea);                          /* freed tail is cleared */
    /* no hit: the warnings of the nearest area (B5W, 5.7 km) stay, flagged nearest; B7E at 9 km does not */
    c[0] = mk(false, 5.7f, "B5W");
    c[1] = mk(false, 9.0f, "B7E");
    c[2] = mk(false, 5.7f, "B5W");
    c[3] = mk(false, 12.0f, "B5W");           /* same area as the nearest, seen from another warning's polygons */
    TEST_ASSERT_EQUAL_UINT8(3, wx_warn_select(c, 4));
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_TRUE(c[i].nearest);
        TEST_ASSERT_EQUAL_STRING("B5W", c[i].near_metarea);
    }
    TEST_ASSERT_EQUAL_FLOAT(12.0f, c[2].near_km);
    /* beyond 15 km nothing is kept; exactly 15 km is kept; a warning without polygons (-1) never */
    c[0] = mk(false, 15.01f, "B5W");
    c[1] = mk(false, -1.0f, "");
    TEST_ASSERT_EQUAL_UINT8(0, wx_warn_select(c, 2));
    c[0] = mk(false, 15.0f, "B5W");
    TEST_ASSERT_EQUAL_UINT8(1, wx_warn_select(c, 1));
    TEST_ASSERT_TRUE(c[0].nearest);
    /* a stale nearest flag from an earlier call is recomputed */
    c[0] = mk(true, 0.0f, "B4W");
    c[0].nearest = true;
    TEST_ASSERT_EQUAL_UINT8(1, wx_warn_select(c, 1));
    TEST_ASSERT_FALSE(c[0].nearest);
}

static void test_meta(void)
{
    wx_meta_t m = {.fetch_utc = T0, .lat = 59.95123, .lon = -24.6, .fc_analysis = T0 - 7000, .wv_analysis = 0,
                   .fc_ok = 1, .wv_ok = 0, .warn_ok = 1, .n_sea = 5, .n_rel = 2, .n_files = 2, .rssi = -67,
                   .bytes = 123456, .duration_ms = 18000, .int_min_ever = 61000};
    char b[400];
    int n = wx_meta_format(&m, b, sizeof b);
    TEST_ASSERT_TRUE(n > 0);
    wx_meta_t r;
    TEST_ASSERT_TRUE(wx_meta_parse(b, &r));
    TEST_ASSERT_EQUAL_UINT32(m.fetch_utc, r.fetch_utc);
    TEST_ASSERT_EQUAL_DOUBLE(59.95123, r.lat);
    TEST_ASSERT_EQUAL_DOUBLE(-24.6, r.lon);
    TEST_ASSERT_EQUAL_UINT32(m.fc_analysis, r.fc_analysis);
    TEST_ASSERT_EQUAL_UINT8(1, r.fc_ok);
    TEST_ASSERT_EQUAL_UINT8(0, r.wv_ok);
    TEST_ASSERT_EQUAL_UINT8(1, r.warn_ok);
    TEST_ASSERT_EQUAL_UINT8(5, r.n_sea);
    TEST_ASSERT_EQUAL_UINT8(2, r.n_rel);
    TEST_ASSERT_EQUAL_UINT8(2, r.n_files);
    TEST_ASSERT_EQUAL_INT8(-67, r.rssi);
    TEST_ASSERT_EQUAL_UINT32(123456, r.bytes);
    TEST_ASSERT_EQUAL_UINT8(0, r.obs_ok);                /* older meta files without the keys */
    m.obs_ok = 1;
    m.obs_n = 5;
    m.obs_utc = T0 - 900;
    n = wx_meta_format(&m, b, sizeof b);
    TEST_ASSERT_TRUE(n > 0 && n < 400);
    TEST_ASSERT_TRUE(wx_meta_parse(b, &r));
    TEST_ASSERT_EQUAL_UINT8(1, r.obs_ok);
    TEST_ASSERT_EQUAL_UINT8(5, r.obs_n);
    TEST_ASSERT_EQUAL_UINT32(T0 - 900, r.obs_utc);
    TEST_ASSERT_EQUAL_INT(-1, wx_meta_format(&m, b, 20));
    /* garbage and truncation are rejected, never half read */
    TEST_ASSERT_FALSE(wx_meta_parse("", &r));
    TEST_ASSERT_FALSE(wx_meta_parse("v=2\nutc=5\nlat=1\nlon=1\n", &r));
    TEST_ASSERT_FALSE(wx_meta_parse("v=1\nutc=5\nlat=1\n", &r));
    TEST_ASSERT_FALSE(wx_meta_parse("v=1\nutc=5\nlat=99\nlon=1\n", &r));
    TEST_ASSERT_FALSE(wx_meta_parse("\x01\x02garbage without equals", &r));
    TEST_ASSERT_TRUE(wx_meta_parse("v=1\nutc=5\nlat=1\nlon=2", &r));   /* last line without newline */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_formats);
    RUN_TEST(test_window);
    RUN_TEST(test_url);
    RUN_TEST(test_obs_request);
    RUN_TEST(test_names);
    RUN_TEST(test_days_and_retention);
    RUN_TEST(test_newest);
    RUN_TEST(test_misc);
    RUN_TEST(test_warn_select);
    RUN_TEST(test_meta);
    return UNITY_END();
}
