#include "unity.h"
#include "log_csv.h"
#include <math.h>
#include <string.h>

#define T_2026_11_14_123456_789 1794659696789LL

void setUp(void) {}
void tearDown(void) {}

static log_row_meta_t meta(int64_t utc, uint64_t up, log_pos_src_t p)
{
    log_row_meta_t m = { utc, up, p };
    return m;
}

static void set(bd_snapshot_t *s, nd_field_t f, double v, nd_time_ms_t t)
{
    s->f[f].v = v;
    s->f[f].t = t;
}

void test_utc_format_parse(void)
{
    char s[28];
    TEST_ASSERT_TRUE(log_utc_format(1700000000000LL, s));
    TEST_ASSERT_EQUAL_STRING("2023-11-14T22:13:20.000Z", s);
    TEST_ASSERT_TRUE(log_utc_format(T_2026_11_14_123456_789, s));
    TEST_ASSERT_EQUAL_STRING("2026-11-14T12:34:56.789Z", s);
    int64_t back = 0;
    TEST_ASSERT_TRUE(log_utc_parse(s, strlen(s), &back));
    TEST_ASSERT_EQUAL_INT64(T_2026_11_14_123456_789, back);
    TEST_ASSERT_TRUE(log_utc_parse("2026-11-14T12:34:56Z", 20, &back));
    TEST_ASSERT_EQUAL_INT64(T_2026_11_14_123456_789 - 789, back);
    TEST_ASSERT_FALSE(log_utc_parse("2026-11-14 12:34:56Z", 20, &back));
    TEST_ASSERT_FALSE(log_utc_format(0, s));
    /* leap day */
    TEST_ASSERT_TRUE(log_utc_parse("2028-02-29T23:59:59.999Z", 24, &back));
    TEST_ASSERT_TRUE(log_utc_format(back, s));
    TEST_ASSERT_EQUAL_STRING("2028-02-29T23:59:59.999Z", s);
    char d[12];
    TEST_ASSERT_TRUE(log_day_name(T_2026_11_14_123456_789, d));
    TEST_ASSERT_EQUAL_STRING("2026-11-14", d);
    TEST_ASSERT_TRUE(log_day_parse("2026-11-14", 10, &back));
    TEST_ASSERT_EQUAL_INT64(1794614400000LL, back);
}

void test_headers(void)
{
    char b[800];
    TEST_ASSERT_TRUE(log_csv_header(LOG_FILE_WIND, b, sizeof b) > 0);
    TEST_ASSERT_EQUAL_STRING("utc_iso,uptime_ms,pos_source,awa_deg,aws_kn,twa_deg,tws_kn,twd_deg,"
                             "gws_kn,gwd_deg,vmg_kn,tws_ext_kn,twd_ext_deg\n", b);
    TEST_ASSERT_TRUE(log_csv_header(LOG_FILE_EVENTS, b, sizeof b) > 0);
    TEST_ASSERT_EQUAL_STRING("utc_iso,uptime_ms,pos_source,event,a,b,c,u,f,g,lat,lon\n", b);
    TEST_ASSERT_TRUE(log_csv_header(LOG_FILE_ENGINE, b, sizeof b) > 0);
    TEST_ASSERT_EQUAL_STRING("utc_iso,uptime_ms,pos_source,date,runs,hours,nm_engine,nm_sail,ah_alternator\n", b);
    TEST_ASSERT_TRUE(log_csv_header(LOG_FILE_NAV, b, sizeof b) > 0);
    static const char pre[] = "utc_iso,uptime_ms,pos_source,lat,lon,gnss_lat,gnss_lon,ep_lat,ep_lon,"
                              "best_sog_kn,best_cog_deg,gnss_sog_kn,";
    TEST_ASSERT_EQUAL(0, strncmp(b, pre, sizeof pre - 1));
    TEST_ASSERT_NOT_NULL(strstr(b, ",gnss_hdop,gnss_sats,ep_radius_NM,"));
    TEST_ASSERT_NOT_NULL(strstr(b, ",pressure_hPa,"));
    char small[20];
    TEST_ASSERT_EQUAL(0, log_csv_header(LOG_FILE_NAV, small, sizeof small));   /* too small: nothing */
    /* column counts: 3 + extras + channels */
    int commas = 0;
    for (const char *p = b; *p; p++) {
        commas += *p == ',';
    }
    TEST_ASSERT_EQUAL(3 + 6 + 24 - 1, commas);
}

void test_nav_row_golden(void)
{
    bd_snapshot_t s;
    memset(&s, 0, sizeof s);
    set(&s, ND_F_BEST_LAT, 60.1699, 299000);
    set(&s, ND_F_BEST_LON, 24.9384, 299000);
    set(&s, ND_F_BEST_SOG, 3.0, 299000);
    set(&s, ND_F_BEST_COG, ND_DEG2RAD(90.0), 299000);
    set(&s, ND_F_STW, 2.5, 299000);
    set(&s, ND_F_ROLL, -0.1, 299000);
    set(&s, ND_F_WATER_TEMP, 288.15, 299000);
    set(&s, ND_F_PRESSURE, 101325.0, 299000);
    set(&s, ND_F_ENGINE_STATE, 2, 299000);
    set(&s, ND_F_AIR_TEMP, 280.0, 1000);     /* stale (180 s) -> empty */
    char b[600];
    log_row_meta_t m = meta(T_2026_11_14_123456_789, 100000, LOG_POS_GNSS);
    size_t n = log_csv_row_snapshot(LOG_FILE_NAV, &m, &s, 300000, b, sizeof b);
    TEST_ASSERT_EQUAL(strlen(b), n);
    TEST_ASSERT_EQUAL_STRING("2026-11-14T12:34:56.789Z,100000,gnss,60.1699000,24.9384000,,,,,"
                             "5.83,90.0,,,4.86,,,-5.7,,,,15.00,,1013.25,,,,,,,,2,,\n", b);
    TEST_ASSERT_EQUAL(0, log_csv_row_snapshot(LOG_FILE_NAV, &m, &s, 300000, b, 50));
}

void test_wind_and_energy_row_golden(void)
{
    bd_snapshot_t s;
    memset(&s, 0, sizeof s);
    set(&s, ND_F_AWA, ND_DEG2RAD(-45.0), 5000);
    set(&s, ND_F_AWS, 7.2, 5000);
    set(&s, ND_F_TWD, ND_DEG2RAD(350.0), 5000);
    char b[400];
    log_row_meta_t m = meta(0, 5000, LOG_POS_NONE);     /* utc unknown: empty first cell */
    TEST_ASSERT_TRUE(log_csv_row_snapshot(LOG_FILE_WIND, &m, &s, 5000, b, sizeof b) > 0);
    TEST_ASSERT_EQUAL_STRING(",5000,none,-45.0,14.00,,,350.0,,,,,\n", b);

    memset(&s, 0, sizeof s);
    set(&s, ND_F_HOUSE_V, 13.25, 70000);
    set(&s, ND_F_HOUSE_SOC, 0.95, 70000);
    set(&s, ND_F_HOUSE_TTG, 7200.0, 70000);
    set(&s, ND_F_CHG_TEMP, 300.15, 70000);
    m = meta(T_2026_11_14_123456_789, 70000, LOG_POS_EP);
    TEST_ASSERT_TRUE(log_csv_row_snapshot(LOG_FILE_ENERGY, &m, &s, 70000, b, sizeof b) > 0);
    TEST_ASSERT_EQUAL_STRING("2026-11-14T12:34:56.789Z,70000,ep,13.25,,95.0,,120,,,,,,,,,27.00\n", b);
    TEST_ASSERT_EQUAL(0, log_csv_row_snapshot(LOG_FILE_EVENTS, &m, &s, 70000, b, sizeof b));
}

void test_event_and_engine_row_golden(void)
{
    char b[300];
    log_row_meta_t m = meta(T_2026_11_14_123456_789, 123456, LOG_POS_GNSS);
    nd_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = ND_EV_ENGINE_STOP;
    ev.a = 3;
    ev.f = 1234.5;
    ev.g = NAN;
    TEST_ASSERT_TRUE(log_csv_row_event(&m, &ev, b, sizeof b) > 0);
    TEST_ASSERT_EQUAL_STRING("2026-11-14T12:34:56.789Z,123456,gnss,engine_stop,3,0,0,0,1234.500,,,\n", b);

    memset(&ev, 0, sizeof ev);
    ev.type = ND_EV_MANUAL_FIX;
    ev.f = 50.0;
    ev.g = NAN;
    ev.pos.lat_deg = 60.5;
    ev.pos.lon_deg = 24.25;
    m.pos_source = LOG_POS_MANUAL;
    TEST_ASSERT_TRUE(log_csv_row_event(&m, &ev, b, sizeof b) > 0);
    TEST_ASSERT_EQUAL_STRING("2026-11-14T12:34:56.789Z,123456,manual,manual_fix,0,0,0,0,50.000,,60.5000000,24.2500000\n", b);

    log_engine_day_t d = { 2026, 11, 14, 2, 1.456, 5.04, 22.26, 18.04 };
    m.pos_source = LOG_POS_NONE;
    TEST_ASSERT_TRUE(log_csv_row_engine(&m, &d, b, sizeof b) > 0);
    TEST_ASSERT_EQUAL_STRING("2026-11-14T12:34:56.789Z,123456,none,2026-11-14,2,1.46,5.0,22.3,18.0\n", b);
    TEST_ASSERT_EQUAL(0, log_csv_row_engine(&m, &d, b, 30));
    TEST_ASSERT_EQUAL_STRING("alarm_raised", log_event_name(ND_EV_ALARM_RAISED));
}

void test_cell_round_trip_every_channel(void)
{
    static const int16_t samples[] = { -32767, -12345, -1000, -101, -100, -99, -10, -9, -1, 0, 1, 9, 10,
                                       99, 100, 101, 999, 1000, 1799, 3599, 12345, 32767 };
    for (int ch = 0; ch < log_channel_count(); ch++) {
        for (size_t i = 0; i < sizeof samples / sizeof samples[0]; i++) {
            int16_t raw = (int16_t)log_chan_wrap(ch, samples[i]);
            char cell[32];
            TEST_ASSERT_TRUE(log_chan_format(ch, raw, cell, sizeof cell) > 0);
            int16_t back = 0;
            TEST_ASSERT_TRUE(log_chan_parse(ch, cell, strlen(cell), &back));
            TEST_ASSERT_EQUAL_INT16(raw, back);
        }
        int16_t nd = 0;
        TEST_ASSERT_TRUE(log_chan_parse(ch, "", 0, &nd));
        TEST_ASSERT_EQUAL_INT16(LOG_NODATA, nd);
    }
    int16_t v;
    TEST_ASSERT_FALSE(log_chan_parse(0, "1.2x", 4, &v));
    TEST_ASSERT_FALSE(log_chan_parse(0, "-", 1, &v));
    TEST_ASSERT_TRUE(log_chan_parse(log_channel_find("stw"), "4.8649", 6, &v));   /* extra digits round */
    TEST_ASSERT_EQUAL_INT16(486, v);
    TEST_ASSERT_TRUE(log_chan_parse(log_channel_find("stw"), "4.865", 5, &v));
    TEST_ASSERT_EQUAL_INT16(487, v);
    TEST_ASSERT_TRUE(log_chan_parse(log_channel_find("stw"), "5", 1, &v));
    TEST_ASSERT_EQUAL_INT16(500, v);
}

void test_row_round_trip(void)
{
    bd_snapshot_t s;
    memset(&s, 0, sizeof s);
    for (int f = 0; f < ND_F_COUNT; f++) {          /* some value in every field */
        s.f[f].v = 0.37 * f - 3.1;
        s.f[f].t = 50000;
    }
    s.f[ND_F_AWA].v = ND_DEG2RAD(-123.4);
    s.f[ND_F_BEST_COG].v = ND_DEG2RAD(359.96);        /* rounds to 360.0 -> wraps to 0.0 */
    s.f[ND_F_WATER_TEMP].t = 1;                       /* stale -> empty */
    for (int file = 0; file < LOG_FILE_SAMPLED_COUNT; file++) {
        char b[700];
        log_row_meta_t m = meta(T_2026_11_14_123456_789, 51234, LOG_POS_EP);
        TEST_ASSERT_TRUE(log_csv_row_snapshot((log_file_t)file, &m, &s, 51000, b, sizeof b) > 0);
        log_parsed_row_t row;
        TEST_ASSERT_EQUAL(ND_OK, log_csv_parse_line((log_file_t)file, b, strlen(b), &row));
        TEST_ASSERT_EQUAL_INT64(T_2026_11_14_123456_789, row.utc_ms);
        TEST_ASSERT_EQUAL_UINT64(51234, row.uptime_ms);
        TEST_ASSERT_EQUAL(LOG_POS_EP, row.pos_source);
        for (int ch = 0; ch < log_channel_count(); ch++) {
            const log_channel_t *c = log_channel(ch);
            int16_t want = LOG_NODATA;
            if (c->file == file && bd_is_fresh(&s.f[c->field], c->field, 51000)) {
                want = log_chan_encode(ch, s.f[c->field].v);
            }
            TEST_ASSERT_EQUAL_INT16(want, row.raw[ch]);
        }
    }
    TEST_ASSERT_EQUAL_INT16(0, log_chan_encode(log_channel_find("best_cog"), ND_DEG2RAD(359.96)));
}

void test_parse_rejects_and_skips(void)
{
    log_parsed_row_t row;
    char hdr[800];
    log_csv_header(LOG_FILE_WIND, hdr, sizeof hdr);
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, log_csv_parse_line(LOG_FILE_WIND, hdr, strlen(hdr), &row));
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, log_csv_parse_line(LOG_FILE_WIND, "\r\n", 2, &row));
    const char *ok = ",5000,none,-45.0,14.00,,,350.0,,,,,";
    TEST_ASSERT_EQUAL(ND_OK, log_csv_parse_line(LOG_FILE_WIND, ok, strlen(ok), &row));
    TEST_ASSERT_EQUAL_INT64(0, row.utc_ms);
    TEST_ASSERT_EQUAL_INT16(-450, row.raw[log_channel_find("awa")]);
    TEST_ASSERT_EQUAL_INT16(1400, row.raw[log_channel_find("aws")]);
    TEST_ASSERT_EQUAL_INT16(3500, row.raw[log_channel_find("twd")]);
    TEST_ASSERT_EQUAL_INT16(LOG_NODATA, row.raw[log_channel_find("stw")]);
    /* power cut mid-row: fewer cells */
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, log_csv_parse_line(LOG_FILE_WIND, ok, strlen(ok) - 3, &row));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, log_csv_parse_line(LOG_FILE_WIND, ",5000,bogus,-45.0,14.00,,,350.0,,,,,", 35, &row));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, log_csv_parse_line(LOG_FILE_WIND, ",x,none,-45.0,14.00,,,350.0,,,,,", 31, &row));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, log_csv_parse_line(LOG_FILE_WIND, ",5000,none,-4x.0,14.00,,,350.0,,,,,", 35, &row));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, log_csv_parse_line(LOG_FILE_EVENTS, ok, strlen(ok), &row));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_utc_format_parse);
    RUN_TEST(test_headers);
    RUN_TEST(test_nav_row_golden);
    RUN_TEST(test_wind_and_energy_row_golden);
    RUN_TEST(test_event_and_engine_row_golden);
    RUN_TEST(test_cell_round_trip_every_channel);
    RUN_TEST(test_row_round_trip);
    RUN_TEST(test_parse_rejects_and_skips);
    return UNITY_END();
}
