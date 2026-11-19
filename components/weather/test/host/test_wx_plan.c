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
    RUN_TEST(test_names);
    RUN_TEST(test_days_and_retention);
    RUN_TEST(test_newest);
    RUN_TEST(test_misc);
    RUN_TEST(test_meta);
    return UNITY_END();
}
