/* Host tests of the FMI streaming parser: every fixture at several chunk sizes. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "wx_parse.h"

#define FIXTURE_SUBDIR "components/weather/test/host/fixtures"

static const size_t k_chunks[] = { 1, 7, 64, 512, 0 };   /* 0 = whole file */
#define N_CHUNKS (sizeof(k_chunks) / sizeof(k_chunks[0]))

/* ---- helpers ------------------------------------------------------------------------------ */
static char *load_file(const char *name, size_t *len)
{
    char path[512];
    const char *src = __FILE__;
    const char *slash = strrchr(src, '/');
    const char *bslash = strrchr(src, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    size_t dl = slash ? (size_t)(slash - src) : 0;
    FILE *f = NULL;
    if (dl > 0) {
        snprintf(path, sizeof(path), "%.*s/fixtures/%s", (int)dl, src, name);
        f = fopen(path, "rb");
    }
    if (!f) {
        snprintf(path, sizeof(path), "%s/%s", FIXTURE_SUBDIR, name);
        f = fopen(path, "rb");
    }
    if (!f) {
        snprintf(path, sizeof(path), "../../%s/%s", FIXTURE_SUBDIR, name);
        f = fopen(path, "rb");
    }
    if (!f) TEST_FAIL_MESSAGE(name);
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL((size_t)n, fread(buf, 1, (size_t)n, f));
    fclose(f);
    buf[n] = '\0';
    *len = (size_t)n;
    return buf;
}

static float g_radius;   /* > 0: station radius for WX_KIND_OBS runs */

static wx_status_t run(wx_parser_t *p, wx_kind_t kind, double lat, double lon, const char *data,
                       size_t len, size_t chunk)
{
    wx_parser_init(p, kind, lat, lon);
    if (kind == WX_KIND_OBS && g_radius > 0.0f) wx_parser_set_radius_nm(p, g_radius);
    if (chunk == 0) chunk = len ? len : 1;
    wx_status_t st = WX_OK;
    for (size_t off = 0; off < len && st == WX_OK; off += chunk) {
        size_t n = len - off < chunk ? len - off : chunk;
        st = wx_parser_feed(p, data + off, n);
    }
    if (st != WX_OK) return st;
    return wx_parser_finish(p);
}

static wx_parser_t g_p, g_ref;

/** Parse at every chunk size; all results must be identical. Leaves the whole-file parse in g_ref. */
static wx_status_t run_all(wx_kind_t kind, double lat, double lon, const char *data, size_t len)
{
    wx_status_t ref = run(&g_ref, kind, lat, lon, data, len, 0);
    for (size_t i = 0; i < N_CHUNKS; i++) {
        wx_status_t st = run(&g_p, kind, lat, lon, data, len, k_chunks[i]);
        char msg[64];
        snprintf(msg, sizeof(msg), "chunk %u", (unsigned)k_chunks[i]);
        TEST_ASSERT_EQUAL_MESSAGE(ref, st, msg);
        if (ref == WX_OK) TEST_ASSERT_EQUAL_MESSAGE(0, memcmp(&g_p.r, &g_ref.r, sizeof(g_p.r)), msg);
        TEST_ASSERT_EQUAL_STRING(g_ref.errtext, g_p.errtext);
    }
    return ref;
}

static wx_status_t run_fixture(const char *name, wx_kind_t kind, double lat, double lon)
{
    size_t len;
    char *d = load_file(name, &len);
    wx_status_t st = run_all(kind, lat, lon, d, len);
    free(d);
    return st;
}

/* ---- forecast ----------------------------------------------------------------------------- */
static void test_forecast_gulf_72h(void)
{
    TEST_ASSERT_EQUAL(WX_OK, run_fixture("forecast_mpc_gulf_of_finland_72h.xml", WX_KIND_FORECAST, 0, 0));
    const wx_series_t *s = wx_parser_series(&g_ref);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL(73, s->n);
    TEST_ASSERT_EQUAL(6, s->ncols);
    TEST_ASSERT_EQUAL_UINT32(1795100400u, s->analysis_utc);   /* 2026-11-19T15:00:00Z */
    TEST_ASSERT_EQUAL_UINT32(1795118400u, s->rows[0].t);
    TEST_ASSERT_EQUAL_UINT32(1795377600u, s->rows[72].t);
    TEST_ASSERT_EQUAL_UINT32(0, s->rows[0].missing);
    TEST_ASSERT_EQUAL_INT16(89, s->rows[0].v[WX_FC_WIND]);    /* 8.87 */
    TEST_ASSERT_EQUAL_INT16(122, s->rows[0].v[WX_FC_GUST]);   /* 12.2 */
    TEST_ASSERT_EQUAL_INT16(182, s->rows[0].v[WX_FC_WDIR]);
    TEST_ASSERT_EQUAL_INT16(9848, s->rows[0].v[WX_FC_PRES]);
    TEST_ASSERT_EQUAL_INT16(0, s->rows[0].v[WX_FC_RAIN]);
    TEST_ASSERT_EQUAL_INT16(69, s->rows[0].v[WX_FC_TEMP]);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 984.8f, wx_series_value(s, 0, WX_FC_PRES));
    TEST_ASSERT_TRUE(isnan(wx_series_value(s, 72, WX_FC_WIND)));
    int nan_rows = 0;
    for (unsigned i = 0; i < s->n; i++) {
        if (s->rows[i].missing == 0x3F) nan_rows++;
        else TEST_ASSERT_EQUAL_UINT8(0, s->rows[i].missing);
    }
    TEST_ASSERT_EQUAL(11, nan_rows);
    TEST_ASSERT_EQUAL_UINT8(0x3F, s->rows[62].missing);
    TEST_ASSERT_EQUAL_UINT8(0, s->rows[61].missing);
    for (unsigned i = 1; i < s->n; i++) TEST_ASSERT_EQUAL_UINT32(s->rows[i - 1].t + 3600u, s->rows[i].t);
}

static void test_forecast_aland_48h(void)
{
    TEST_ASSERT_EQUAL(WX_OK, run_fixture("forecast_mpc_aland_48h.xml", WX_KIND_FORECAST, 0, 0));
    const wx_series_t *s = wx_parser_series(&g_ref);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL(49, s->n);
    TEST_ASSERT_EQUAL_UINT32(1795100400u, s->analysis_utc);
    TEST_ASSERT_EQUAL_INT16(59, s->rows[0].v[WX_FC_WIND]);
    TEST_ASSERT_EQUAL_INT16(278, s->rows[0].v[WX_FC_WDIR]);
    TEST_ASSERT_EQUAL_INT16(33, s->rows[0].v[WX_FC_TEMP]);
    TEST_ASSERT_EQUAL_UINT32(1795291200u, s->rows[48].t);
    TEST_ASSERT_EQUAL_INT16(104, s->rows[48].v[WX_FC_WIND]);  /* 10.38 */
    TEST_ASSERT_EQUAL_INT16(133, s->rows[48].v[WX_FC_GUST]);
    TEST_ASSERT_EQUAL_INT16(9, s->rows[48].v[WX_FC_WDIR]);
    TEST_ASSERT_EQUAL_INT16(9977, s->rows[48].v[WX_FC_PRES]);
    TEST_ASSERT_EQUAL_INT16(5, s->rows[48].v[WX_FC_RAIN]);
    TEST_ASSERT_EQUAL_INT16(47, s->rows[48].v[WX_FC_TEMP]);
    for (unsigned i = 0; i < s->n; i++) TEST_ASSERT_EQUAL_UINT8(0, s->rows[i].missing);
}

static void test_waves(void)
{
    TEST_ASSERT_EQUAL(WX_OK, run_fixture("waves_mpc_gulf_of_finland_72h.xml", WX_KIND_WAVES, 0, 0));
    const wx_series_t *s = wx_parser_series(&g_ref);
    TEST_ASSERT_NOT_NULL(s);
    TEST_ASSERT_EQUAL(73, s->n);
    TEST_ASSERT_EQUAL(3, s->ncols);
    TEST_ASSERT_EQUAL_UINT32(1795089600u, s->analysis_utc);   /* 12:00Z */
    TEST_ASSERT_EQUAL_INT16(121, s->rows[0].v[WX_WV_HEIGHT]); /* 1.209 */
    TEST_ASSERT_EQUAL_INT16(168, s->rows[0].v[WX_WV_DIR]);
    TEST_ASSERT_EQUAL_INT16(40, s->rows[0].v[WX_WV_PERIOD]);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.21f, wx_series_value(s, 0, WX_WV_HEIGHT));
    int nan_rows = 0;
    for (unsigned i = 0; i < s->n; i++) if (s->rows[i].missing == 0x07) nan_rows++;
    TEST_ASSERT_EQUAL(14, nan_rows);

    TEST_ASSERT_EQUAL(WX_OK, run_fixture("waves_mpc_aland_48h.xml", WX_KIND_WAVES, 0, 0));
    s = wx_parser_series(&g_ref);
    TEST_ASSERT_EQUAL(49, s->n);
    TEST_ASSERT_EQUAL_INT16(41, s->rows[0].v[WX_WV_HEIGHT]);
    TEST_ASSERT_EQUAL_INT16(269, s->rows[0].v[WX_WV_DIR]);
    TEST_ASSERT_EQUAL_INT16(30, s->rows[0].v[WX_WV_PERIOD]);
    TEST_ASSERT_EQUAL_INT16(79, s->rows[48].v[WX_WV_HEIGHT]);
    TEST_ASSERT_EQUAL_INT16(330, s->rows[48].v[WX_WV_DIR]);
    TEST_ASSERT_EQUAL_INT16(80, s->rows[48].v[WX_WV_PERIOD]);
    TEST_ASSERT_EQUAL_UINT32(1795291200u, s->rows[48].t);
}

static void test_wrong_columns_rejected(void)
{
    /* a forecast file parsed as waves (3 columns) and the reverse must not give OK */
    TEST_ASSERT_NOT_EQUAL(WX_OK, run_fixture("forecast_mpc_aland_48h.xml", WX_KIND_WAVES, 0, 0));
    TEST_ASSERT_NOT_EQUAL(WX_OK, run_fixture("waves_mpc_aland_48h.xml", WX_KIND_FORECAST, 0, 0));
    /* same column count, different names: swap two names in a copy of the forecast */
    size_t len;
    char *d = load_file("forecast_mpc_aland_48h.xml", &len);
    char *q = strstr(d, "swe:field name=\"WindGust\"");
    TEST_ASSERT_NOT_NULL(q);
    memcpy(q + 16, "WindGusT", 8);
    TEST_ASSERT_EQUAL(WX_ERR_FORMAT, run_all(WX_KIND_FORECAST, 0, 0, d, len));
    free(d);
}

static void test_truncated_fixtures(void)
{
    TEST_ASSERT_EQUAL(WX_ERR_TRUNCATED, run_fixture("derived_forecast_mpc_truncated.xml", WX_KIND_FORECAST, 0, 0));
    /* cut a real file at many lengths: never OK */
    const struct { const char *f; wx_kind_t k; size_t step; } cases[] = {
        { "forecast_mpc_aland_48h.xml", WX_KIND_FORECAST, 41 },
        { "waves_mpc_aland_48h.xml", WX_KIND_WAVES, 43 },
        { "warnings_cap_sea_wind_yellow.xml", WX_KIND_CAP, 701 },
        { "warnings_feed_rss_en-GB.rss", WX_KIND_RSS, 37 },
    };
    for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        size_t len;
        char *d = load_file(cases[c].f, &len);
        for (size_t cut = 0; cut < len; cut += cases[c].step) {
            wx_status_t st = run(&g_p, cases[c].k, 60.2, 19.3, d, cut, 64);
            char msg[96];
            snprintf(msg, sizeof(msg), "%s cut %u", cases[c].f, (unsigned)cut);
            TEST_ASSERT_NOT_EQUAL_MESSAGE(WX_OK, st, msg);
            TEST_ASSERT_NULL(wx_parser_series(&g_p));
            TEST_ASSERT_NULL(wx_parser_cap(&g_p));
            TEST_ASSERT_NULL(wx_parser_rss(&g_p));
        }
        /* the file minus its last significant byte */
        size_t end = len;
        while (end > 0 && (d[end - 1] == '\n' || d[end - 1] == '\r' || d[end - 1] == ' ')) end--;
        TEST_ASSERT_NOT_EQUAL(WX_OK, run(&g_p, cases[c].k, 60.2, 19.3, d, end - 1, 512));
        TEST_ASSERT_EQUAL(WX_OK, run(&g_p, cases[c].k, 60.2, 19.3, d, len, 512));
        free(d);
    }
}

static void test_exception_reports(void)
{
    TEST_ASSERT_EQUAL(WX_ERR_EXCEPTION, run_fixture("error_bad_parameter.xml", WX_KIND_FORECAST, 0, 0));
    TEST_ASSERT_EQUAL_STRING("Unknown parameter 'Bogus'", wx_parser_error_text(&g_ref));
    TEST_ASSERT_NULL(wx_parser_series(&g_ref));
    TEST_ASSERT_EQUAL(WX_ERR_EXCEPTION, run_fixture("error_bad_parameter.xml", WX_KIND_WAVES, 0, 0));
    TEST_ASSERT_EQUAL(WX_ERR_EXCEPTION, run_fixture("error_bad_parameter.xml", WX_KIND_CAP, 60.0, 20.0));
    TEST_ASSERT_EQUAL(WX_ERR_EXCEPTION, run_fixture("error_bad_parameter.xml", WX_KIND_RSS, 0, 0));
    TEST_ASSERT_EQUAL(WX_ERR_EXCEPTION, run_fixture("error_no_data_outside_area.xml", WX_KIND_FORECAST, 0, 0));
    TEST_ASSERT_TRUE(strlen(wx_parser_error_text(&g_ref)) > 3);
    TEST_ASSERT_NOT_NULL(strstr(wx_parser_error_text(&g_ref), "data"));
    /* an exception report cut short is still reported as an error (text may be empty) */
    size_t len;
    char *d = load_file("error_bad_parameter.xml", &len);
    TEST_ASSERT_NOT_EQUAL(WX_OK, run(&g_p, WX_KIND_FORECAST, 0, 0, d, len / 2, 16));
    free(d);
}

static void test_simple_fixtures_not_ok(void)
{
    /* the simple format is not supported; it must fail cleanly, not crash or report OK */
    const char *names[] = { "forecast_simple_gulf_of_finland_24h.xml", "forecast_simple_aland_48h.xml",
                            "forecast_timevaluepair_gulf_of_finland_24h.xml", "waves_simple_aland_48h.xml",
                            "derived_forecast_simple_truncated.xml", "derived_forecast_simple_nan_6h.xml" };
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        size_t len;
        char *d = load_file(names[i], &len);
        TEST_ASSERT_NOT_EQUAL(WX_OK, run(&g_p, WX_KIND_FORECAST, 0, 0, d, len, 512));
        TEST_ASSERT_NOT_EQUAL(WX_OK, run(&g_p, WX_KIND_WAVES, 0, 0, d, len, 7));
        free(d);
    }
}

/* ---- CAP ---------------------------------------------------------------------------------- */
static const wx_cap_t *cap_for(const char *file, double lat, double lon)
{
    TEST_ASSERT_EQUAL(WX_OK, run_fixture(file, WX_KIND_CAP, lat, lon));
    const wx_cap_t *c = wx_parser_cap(&g_ref);
    TEST_ASSERT_NOT_NULL(c);
    return c;
}

static void test_cap_wind(void)
{
    const char *f = "warnings_cap_sea_wind_yellow.xml";
    const wx_cap_t *c = cap_for(f, 60.2, 19.3);
    TEST_ASSERT_TRUE(c->relevant);
    TEST_ASSERT_TRUE(c->sea);
    TEST_ASSERT_EQUAL_STRING("seaWind", c->event_code);
    TEST_ASSERT_EQUAL_STRING("Moderate", c->severity);
    TEST_ASSERT_EQUAL_STRING("yellow", c->color);
    TEST_ASSERT_EQUAL_INT16(17, c->wind_ms);
    TEST_ASSERT_EQUAL_INT16(-1, c->wave_dm);
    TEST_ASSERT_EQUAL_UINT32(1795219200u, c->onset_utc);      /* 2026-11-21T02:00+02:00 */
    TEST_ASSERT_EQUAL_UINT32(1795298400u, c->expires_utc);    /* 2026-11-22T00:00+02:00 */
    TEST_ASSERT_EQUAL_STRING("Yellow wind warning for sea area: Locally on all sea areas, Sat 2.00 - Sun 0.00",
                             c->headline);
    TEST_ASSERT_EQUAL(6, c->n_areas);
    TEST_ASSERT_EQUAL(1, c->n_hit);
    TEST_ASSERT_EQUAL_STRING("B4W", c->hit[0].metarea);
    TEST_ASSERT_EQUAL_STRING("Sea of \xC3\x85land", c->hit[0].name);

    /* 59.95N 24.6E is in B5W, which this warning does not cover */
    c = cap_for(f, 59.95, 24.6);
    TEST_ASSERT_FALSE(c->relevant);
    TEST_ASSERT_EQUAL(0, c->n_hit);
    TEST_ASSERT_TRUE(c->sea);
    TEST_ASSERT_EQUAL(6, c->n_areas);
    /* open Baltic Proper: no FMI area */
    c = cap_for(f, 58.0, 20.0);
    TEST_ASSERT_FALSE(c->relevant);
    /* Quark */
    c = cap_for(f, 63.5, 21.0);
    TEST_ASSERT_TRUE(c->relevant);
    TEST_ASSERT_EQUAL_STRING("B2", c->hit[0].metarea);
}

static void test_cap_wave(void)
{
    const char *f = "warnings_cap_sea_wave_orange.xml";
    const wx_cap_t *c = cap_for(f, 60.2, 19.3);
    TEST_ASSERT_TRUE(c->relevant);
    TEST_ASSERT_EQUAL_STRING("seaWaveHeight", c->event_code);
    TEST_ASSERT_EQUAL_STRING("orange", c->color);
    TEST_ASSERT_EQUAL_INT16(40, c->wave_dm);
    TEST_ASSERT_EQUAL_INT16(-1, c->wind_ms);
    TEST_ASSERT_EQUAL_STRING("Orange wave height warning: Locally on all sea areas, Sat 21.00 - Sun 22.00",
                             c->headline);
    TEST_ASSERT_EQUAL(5, c->n_areas);
    TEST_ASSERT_EQUAL_STRING("B4W", c->hit[0].metarea);
    c = cap_for(f, 59.95, 24.6);
    TEST_ASSERT_FALSE(c->relevant);
    c = cap_for(f, 58.0, 20.0);
    TEST_ASSERT_FALSE(c->relevant);
    c = cap_for(f, 59.8, 22.5);
    TEST_ASSERT_TRUE(c->relevant);
    TEST_ASSERT_EQUAL_STRING("B7E", c->hit[0].metarea);
}

static void test_cap_land(void)
{
    const wx_cap_t *c = cap_for("warnings_cap_land_traffic.xml", 60.2, 19.3);
    TEST_ASSERT_FALSE(c->relevant);
    TEST_ASSERT_FALSE(c->sea);
    TEST_ASSERT_EQUAL_STRING("trafficWeather", c->event_code);
    TEST_ASSERT_TRUE(c->n_areas > 0);
    /* inside a land polygon (somewhere in Finland) still not relevant */
    c = cap_for("warnings_cap_land_traffic.xml", 62.0, 22.0);
    TEST_ASSERT_FALSE(c->relevant);
}

static void test_cap_synthetic(void)
{
    static const char doc[] =
        "<?xml version=\"1.0\"?>\r\n<!-- c --><alert xmlns=\"urn:oasis\">\r\n"
        "<info><language>fi-FI</language><eventCode><valueName>v</valueName><value>seaOther</value></eventCode>"
        "<headline>FI headline</headline><area><areaDesc>FI</areaDesc><polygon>0,0 0,10 10,10 10,0</polygon>"
        "<geocode><valueName>METAREA</valueName><value>ZZ</value></geocode></area></info>\r\n"
        "<info><language>en-GB</language><eventCode><valueName>v</valueName><value>seaGale</value></eventCode>"
        "<severity>Severe</severity><onset>2026-07-01T12:00:00+03:00</onset><expires>2026-07-01T12:00:00Z</expires>"
        "<headline><![CDATA[Gale <b> & more]]> and &lt;x&gt; &#xC5;&#197;</headline>"
        "<parameter><valueName>color</valueName><value>red</value></parameter>"
        "<area><areaDesc>A &amp; B &#x00C5;</areaDesc>\n<polygon>\n 0,0   0,10\n10,10 10,0 0,0\n</polygon>"
        "<polygon>20,20 20,30 30,30</polygon>"
        "<geocode><valueName>METAREA</valueName><value>X1</value></geocode></area>"
        "<area><areaDesc>Land</areaDesc><polygon>0,0 0,10 10,10 10,0</polygon>"
        "<geocode><valueName>Other</valueName><value>FI-01</value></geocode></area>"
        "</info></alert>\r\n";
    size_t len = sizeof(doc) - 1;
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_CAP, 5.0, 5.0, doc, len));
    const wx_cap_t *c = wx_parser_cap(&g_ref);
    TEST_ASSERT_TRUE(c->relevant);
    TEST_ASSERT_EQUAL_STRING("seaGale", c->event_code);
    TEST_ASSERT_EQUAL_STRING("Severe", c->severity);
    TEST_ASSERT_EQUAL_STRING("red", c->color);
    TEST_ASSERT_EQUAL_UINT32(1782896400u, c->onset_utc);       /* 2026-07-01T09:00Z */
    TEST_ASSERT_EQUAL_STRING("Gale <b> & more and <x> \xC3\x85\xC3\x85", c->headline);
    TEST_ASSERT_EQUAL(2, c->n_areas);
    TEST_ASSERT_EQUAL(1, c->n_hit);                  /* the "Land" area has no METAREA */
    TEST_ASSERT_EQUAL_STRING("X1", c->hit[0].metarea);
    TEST_ASSERT_EQUAL_STRING("A & B \xC3\x85", c->hit[0].name);
    /* outside the first ring, inside the 2nd (triangle 20,20 20,30 30,30) */
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_CAP, 25.0, 28.0, doc, len));
    TEST_ASSERT_TRUE(wx_parser_cap(&g_ref)->relevant);
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_CAP, 15.0, 15.0, doc, len));
    TEST_ASSERT_FALSE(wx_parser_cap(&g_ref)->relevant);
    /* no en-GB info */
    static const char noen[] = "<alert><info><language>fi-FI</language></info></alert>";
    TEST_ASSERT_EQUAL(WX_ERR_NO_EN, run_all(WX_KIND_CAP, 5.0, 5.0, noen, sizeof(noen) - 1));
}

static void test_headline_utf8_truncation(void)
{
    static char doc[1024];
    int n = snprintf(doc, sizeof(doc),
                     "<alert><info><language>en-GB</language><headline>");
    /* 150 x U+00E4 (2 bytes each) = 300 bytes > text buffer and > headline buffer */
    for (int i = 0; i < 150; i++) { doc[n++] = (char)0xC3; doc[n++] = (char)0xA4; }
    n += snprintf(doc + n, sizeof(doc) - (size_t)n, "</headline></info></alert>");
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_CAP, 0, 0, doc, (size_t)n));
    const char *h = wx_parser_cap(&g_ref)->headline;
    size_t l = strlen(h);
    TEST_ASSERT_TRUE(l > 100 && l < WX_HEADLINE_MAX);
    TEST_ASSERT_EQUAL(0, l % 2);                       /* no split character */
    for (size_t i = 0; i < l; i += 2) {
        TEST_ASSERT_EQUAL_UINT8(0xC3, (uint8_t)h[i]);
        TEST_ASSERT_EQUAL_UINT8(0xA4, (uint8_t)h[i + 1]);
    }
    /* odd byte budget: 3-byte characters (U+20AC) must not be split either */
    n = snprintf(doc, sizeof(doc), "<alert><info><language>en-GB</language><headline>x");
    for (int i = 0; i < 100; i++) { doc[n++] = (char)0xE2; doc[n++] = (char)0x82; doc[n++] = (char)0xAC; }
    n += snprintf(doc + n, sizeof(doc) - (size_t)n, "</headline></info></alert>");
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_CAP, 0, 0, doc, (size_t)n));
    h = wx_parser_cap(&g_ref)->headline;
    l = strlen(h);
    TEST_ASSERT_EQUAL(1, l % 3);
    for (size_t i = 1; i < l; i += 3) TEST_ASSERT_EQUAL_UINT8(0xE2, (uint8_t)h[i]);
}

/* ---- RSS ---------------------------------------------------------------------------------- */
static void test_rss(void)
{
    TEST_ASSERT_EQUAL(WX_OK, run_fixture("warnings_feed_rss_en-GB.rss", WX_KIND_RSS, 0, 0));
    const wx_rss_t *r = wx_parser_rss(&g_ref);
    TEST_ASSERT_NOT_NULL(r);
    TEST_ASSERT_EQUAL(3, r->n);   /* 2 yellow wind + 1 orange wave; 5 land items skipped */
    TEST_ASSERT_EQUAL(3, r->n_total);
    TEST_ASSERT_EQUAL(0, r->n_skipped_long);
    const char *pre = "https://alerts.fmi.fi/cap/2026/11-19/18-18-43Z/2.49.0.1.246.0.0.2026.27886723.";
    TEST_ASSERT_EQUAL(0, strncmp(r->link[0], pre, strlen(pre)));
    TEST_ASSERT_NOT_NULL(strstr(r->link[0], "339798825087883153937181910200762739050.xml"));
    TEST_ASSERT_EQUAL(0, strncmp(r->link[1], pre, strlen(pre)));
    TEST_ASSERT_NOT_NULL(strstr(r->link[1], ".xml"));
    TEST_ASSERT_TRUE(strcmp(r->link[0], r->link[1]) != 0);
    TEST_ASSERT_TRUE(strcmp(r->link[1], r->link[2]) != 0);
    /* Swedish feed: titles are Swedish; must parse OK either way */
    TEST_ASSERT_EQUAL(WX_OK, run_fixture("warnings_feed_rss_sv-FI.rss", WX_KIND_RSS, 0, 0));
    TEST_ASSERT_NOT_NULL(wx_parser_rss(&g_ref));
    TEST_ASSERT_EQUAL(0, wx_parser_rss(&g_ref)->n_total);
}

static void test_rss_synthetic(void)
{
    static const char doc[] =
        "<?xml version=\"1.0\"?>\r\n<rss><channel><title>Sea level news</title><link>http://chan/</link>\r\n"
        "<item><link>http://a/1.xml</link><title>Gale <![CDATA[for SEA]]> area</title></item>\r\n"
        "<item><title>Seasonal road &amp; rail</title><link>http://a/2.xml</link></item>\r\n"
        "<item><title>High WAVE Height &lt;orange&gt;</title><link>\r\n  http://a/3.xml?x=1&amp;y=2  \r\n</link></item>\r\n"
        "<item><title>Rough sea</title><link>http://a/4.xml</link></item>\r\n"
        "<item><title>sea</title><link>http://a/5.xml</link></item>\r\n"
        "<item><title>sea</title><link>http://a/6.xml</link></item>\r\n"
        "<item><title>sea</title><link>http://a/7.xml</link></item>\r\n"
        "<item><title>sea</title><link>http://a/8.xml</link></item>\r\n"
        "</channel></rss>\r\n";
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_RSS, 0, 0, doc, sizeof(doc) - 1));
    const wx_rss_t *r = wx_parser_rss(&g_ref);
    TEST_ASSERT_EQUAL(WX_RSS_MAX_LINKS, r->n);
    TEST_ASSERT_EQUAL(7, r->n_total);
    TEST_ASSERT_EQUAL_STRING("http://a/1.xml", r->link[0]);
    TEST_ASSERT_EQUAL_STRING("http://a/3.xml?x=1&y=2", r->link[1]);
    TEST_ASSERT_EQUAL_STRING("http://a/4.xml", r->link[2]);
    TEST_ASSERT_EQUAL_STRING("http://a/5.xml", r->link[3]);
}

/* ---- synthetic series edge cases ------------------------------------------------------------ */
static int build_mpc(char *out, size_t cap, int pos_rows, int tup_rows, const char *c3)
{
    int n = snprintf(out, cap,
        "<?xml version=\"1.0\"?>\r\n<wfs:FeatureCollection xmlns:wfs=\"w\"><!-- hi -->\n"
        "<om:parameter><om:NamedValue><om:value><gml:TimeInstant gml:id=\"analysis-time-1-1\">"
        "<gml:timePosition>2026-11-19T15:00:00Z</gml:timePosition></gml:TimeInstant></om:value></om:NamedValue></om:parameter>\n"
        "<gmlcov:positions>\r\n");
    for (int i = 0; i < pos_rows; i++)
        n += snprintf(out + n, cap - (size_t)n, "   60.20000 19.30000  %d \r\n", 1795118400 + 3600 * i);
    n += snprintf(out + n, cap - (size_t)n, "</gmlcov:positions><gml:doubleOrNilReasonTupleList>\n");
    for (int i = 0; i < tup_rows; i++)
        n += snprintf(out + n, cap - (size_t)n, "  %d.25 -1.5 NaN 1000.04 0.0 -0.05 \n", i % 30);
    n += snprintf(out + n, cap - (size_t)n,
        "</gml:doubleOrNilReasonTupleList><gmlcov:rangeType><swe:DataRecord>"
        "<swe:field name=\"WindSpeedMS\" xlink:href=\"a&amp;b\"/><swe:field name=\"WindGust\"/>"
        "<swe:field name='WindDirection'/><swe:field name=\"Pressure\"/>"
        "<swe:field name=\"Precipitation1h\"/><swe:field name=\"%s\"/></swe:DataRecord></gmlcov:rangeType>"
        "</wfs:FeatureCollection>", c3);
    return n;
}

static void test_series_synthetic(void)
{
    static char doc[16384];
    int n = build_mpc(doc, sizeof(doc), 3, 3, "Temperature");
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_FORECAST, 0, 0, doc, (size_t)n));
    const wx_series_t *s = wx_parser_series(&g_ref);
    TEST_ASSERT_EQUAL(3, s->n);
    TEST_ASSERT_EQUAL_INT16(3, s->rows[0].v[WX_FC_WIND]);         /* 0.25 -> 2.5 -> 3 */
    TEST_ASSERT_EQUAL_INT16(23, s->rows[2].v[WX_FC_WIND]);
    TEST_ASSERT_EQUAL_INT16(-15, s->rows[1].v[WX_FC_GUST]);
    TEST_ASSERT_EQUAL_UINT8(1u << WX_FC_WDIR, s->rows[2].missing);
    TEST_ASSERT_EQUAL_INT16(10000, s->rows[0].v[WX_FC_PRES]);   /* 1000.04 -> 10000.4 */
    TEST_ASSERT_EQUAL_INT16(-1, s->rows[0].v[WX_FC_TEMP]);      /* -0.05 -> -0.5 -> -1 (half away) */
    TEST_ASSERT_EQUAL_UINT32(1795118400u + 7200u, s->rows[2].t);

    n = build_mpc(doc, sizeof(doc), 3, 2, "Temperature");
    TEST_ASSERT_EQUAL(WX_ERR_ROWS, run_all(WX_KIND_FORECAST, 0, 0, doc, (size_t)n));
    n = build_mpc(doc, sizeof(doc), 2, 3, "Temperature");
    TEST_ASSERT_EQUAL(WX_ERR_ROWS, run_all(WX_KIND_FORECAST, 0, 0, doc, (size_t)n));
    n = build_mpc(doc, sizeof(doc), 3, 3, "Temperatur");
    TEST_ASSERT_EQUAL(WX_ERR_FORMAT, run_all(WX_KIND_FORECAST, 0, 0, doc, (size_t)n));
    n = build_mpc(doc, sizeof(doc), WX_MAX_ROWS, WX_MAX_ROWS, "Temperature");
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_FORECAST, 0, 0, doc, (size_t)n));
    TEST_ASSERT_EQUAL(WX_MAX_ROWS, wx_parser_series(&g_ref)->n);
    n = build_mpc(doc, sizeof(doc), WX_MAX_ROWS + 1, WX_MAX_ROWS + 1, "Temperature");
    TEST_ASSERT_EQUAL(WX_ERR_TOO_MANY, run_all(WX_KIND_FORECAST, 0, 0, doc, (size_t)n));
    /* garbage number */
    n = build_mpc(doc, sizeof(doc), 3, 3, "Temperature");
    char *q = strstr(doc, "-1.5");
    memcpy(q, "-1x5", 4);
    TEST_ASSERT_EQUAL(WX_ERR_VALUE, run_all(WX_KIND_FORECAST, 0, 0, doc, (size_t)n));
}

static void test_iso_time(void)
{
    uint32_t t;
    TEST_ASSERT_TRUE(wx_parse_iso_utc("2026-11-19T20:00:00Z", &t));
    TEST_ASSERT_EQUAL_UINT32(1795118400u, t);
    TEST_ASSERT_TRUE(wx_parse_iso_utc("2026-11-19T22:00:00+02:00", &t));
    TEST_ASSERT_EQUAL_UINT32(1795118400u, t);
    TEST_ASSERT_TRUE(wx_parse_iso_utc("2026-07-01T03:00:00+03:00", &t));
    uint32_t u;
    TEST_ASSERT_TRUE(wx_parse_iso_utc("2026-07-01T00:00:00Z", &u));
    TEST_ASSERT_EQUAL_UINT32(u, t);
    TEST_ASSERT_TRUE(wx_parse_iso_utc("2024-02-29T00:00:00Z", &t));
    TEST_ASSERT_EQUAL_UINT32(1709164800u, t);
    TEST_ASSERT_FALSE(wx_parse_iso_utc("2026-11-19T20:00:00", &t));
    TEST_ASSERT_FALSE(wx_parse_iso_utc("2026-13-19T20:00:00Z", &t));
    TEST_ASSERT_FALSE(wx_parse_iso_utc("garbage", &t));
}

static void test_xml_errors_and_memory(void)
{
    static const char bad[] = "<a><b></a>";   /* mismatched nesting is tolerated; still must end cleanly */
    wx_parser_init(&g_p, WX_KIND_RSS, 0, 0);
    wx_parser_feed(&g_p, bad, sizeof(bad) - 1);
    (void)wx_parser_finish(&g_p);
    static const char junk[] = "< not xml";
    TEST_ASSERT_NOT_EQUAL(WX_OK, run(&g_p, WX_KIND_RSS, 0, 0, junk, sizeof(junk) - 1, 3));
    TEST_ASSERT_NOT_EQUAL(WX_OK, run(&g_p, WX_KIND_RSS, 0, 0, "", 0, 1));
    /* sticky error: feeding more after an error keeps the error */
    wx_parser_init(&g_p, WX_KIND_RSS, 0, 0);
    TEST_ASSERT_EQUAL(WX_ERR_XML, wx_parser_feed(&g_p, "< x", 3));
    TEST_ASSERT_EQUAL(WX_ERR_XML, wx_parser_feed(&g_p, "<a/>", 4));
    /* parser RAM budget: <= 8 KB */
    printf("sizeof(wx_parser_t)=%u wx_series_t=%u wx_cap_t=%u wx_rss_t=%u wx_row_t=%u wx_obs_t=%u wx_obs_station_t=%u\n",
           (unsigned)sizeof(wx_parser_t), (unsigned)sizeof(wx_series_t), (unsigned)sizeof(wx_cap_t),
           (unsigned)sizeof(wx_rss_t), (unsigned)sizeof(wx_row_t), (unsigned)sizeof(wx_obs_t),
           (unsigned)sizeof(wx_obs_station_t));
    TEST_ASSERT_TRUE(sizeof(wx_parser_t) <= 8192);
    TEST_ASSERT_EQUAL(20, sizeof(wx_row_t));
}

/* ---- CAP: nearest area (F-WX-1a) ---------------------------------------------------------- */
static void test_cap_nearest(void)
{
    const char *f = "warnings_cap_sea_wind_b5w_b7e.xml";
    /* Tammisaari harbour 59.973 N 23.437 E is about 5.7 km outside B5W: not a hit, B5W is the nearest area */
    const wx_cap_t *c = cap_for(f, 59.973, 23.437);
    TEST_ASSERT_TRUE(c->sea);
    TEST_ASSERT_FALSE(c->relevant);
    TEST_ASSERT_EQUAL(2, c->n_areas);
    TEST_ASSERT_EQUAL(0, c->n_hit);
    TEST_ASSERT_FLOAT_WITHIN(0.3f, 5.7f, c->near_km);
    TEST_ASSERT_EQUAL_STRING("B5W", c->near_metarea);
    TEST_ASSERT_EQUAL_STRING("Western Gulf of Finland", c->near_name);
    TEST_ASSERT_FALSE(c->nearest);                       /* only the service sets this */
    /* inside B5W: distance 0 */
    c = cap_for(f, 59.95, 24.6);
    TEST_ASSERT_TRUE(c->relevant);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, c->near_km);
    TEST_ASSERT_EQUAL_STRING("B5W", c->near_metarea);
    TEST_ASSERT_EQUAL_STRING("B5W", c->hit[0].metarea);
    /* inside B7E */
    c = cap_for(f, 59.8, 22.5);
    TEST_ASSERT_TRUE(c->relevant);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, c->near_km);
    TEST_ASSERT_EQUAL_STRING("B7E", c->near_metarea);
    /* far inland: the nearest area is known but far away (the service ignores it beyond WX_NEAR_KM) */
    c = cap_for(f, 63.0, 27.0);
    TEST_ASSERT_FALSE(c->relevant);
    TEST_ASSERT_TRUE(c->near_km > 100.0f);
    TEST_ASSERT_TRUE(c->near_metarea[0] != '\0');
    /* an older fixture: Tammisaari is outside every area of the yellow wind warning */
    c = cap_for("warnings_cap_sea_wind_yellow.xml", 59.973, 23.437);
    TEST_ASSERT_FALSE(c->relevant);
    TEST_ASSERT_TRUE(c->near_km > 0.0f);
    /* land warning: no sea polygons are measured */
    c = cap_for("warnings_cap_land_traffic.xml", 59.973, 23.437);
    TEST_ASSERT_TRUE(c->near_km < 0.0f);
    TEST_ASSERT_EQUAL_STRING("", c->near_metarea);
}

static void test_cap_nearest_geometry(void)
{
    /* one sea area, square lat 60..61, lon 24..25 (flat scale: 1 deg lat = 111.195 km) */
    static const char doc[] =
        "<alert><info><language>en-GB</language><eventCode><valueName>v</valueName><value>seaWind</value></eventCode>"
        "<area><areaDesc>Square</areaDesc><polygon>60,24 61,24 61,25 60,25 60,24</polygon>"
        "<geocode><valueName>METAREA</valueName><value>Q1</value></geocode></area>"
        "<area><areaDesc>Far</areaDesc><polygon>70,24 71,24 71,25</polygon>"
        "<geocode><valueName>METAREA</valueName><value>Q2</value></geocode></area></info></alert>";
    size_t len = sizeof(doc) - 1;
    /* south of the square, mid: perpendicular distance to the south edge */
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_CAP, 59.9, 24.5, doc, len));
    const wx_cap_t *c = wx_parser_cap(&g_ref);
    TEST_ASSERT_FALSE(c->relevant);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 0.1f * 111.195f, c->near_km);
    TEST_ASSERT_EQUAL_STRING("Q1", c->near_metarea);
    TEST_ASSERT_EQUAL_STRING("Square", c->near_name);
    /* east of the square: 0.1 deg of longitude at 60.5 N */
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_CAP, 60.5, 25.1, doc, len));
    c = wx_parser_cap(&g_ref);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 0.1f * 111.195f * (float)cos(60.5 * 3.14159265358979 / 180.0), c->near_km);
    /* south-west corner: distance to the vertex */
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_CAP, 59.9, 23.9, doc, len));
    c = wx_parser_cap(&g_ref);
    float dy = 0.1f * 111.195f, dx = 0.1f * 111.195f * (float)cos(59.9 * 3.14159265358979 / 180.0);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, sqrtf(dx * dx + dy * dy), c->near_km);
    /* inside */
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_CAP, 60.5, 24.5, doc, len));
    c = wx_parser_cap(&g_ref);
    TEST_ASSERT_TRUE(c->relevant);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, c->near_km);
    /* a polygon with fewer than 3 vertices does not make a distance */
    static const char deg[] =
        "<alert><info><language>en-GB</language><eventCode><valueName>v</valueName><value>seaWind</value></eventCode>"
        "<area><areaDesc>Dot</areaDesc><polygon>60,24</polygon>"
        "<geocode><valueName>METAREA</valueName><value>Q3</value></geocode></area></info></alert>";
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_CAP, 59.9, 24.5, deg, sizeof(deg) - 1));
    TEST_ASSERT_TRUE(wx_parser_cap(&g_ref)->near_km < 0.0f);
}

/* ---- Station observations ------------------------------------------------------------------ */
static const wx_obs_t *obs_for(const char *file, double lat, double lon, float radius)
{
    g_radius = radius;
    wx_status_t st = run_fixture(file, WX_KIND_OBS, lat, lon);
    g_radius = 0;
    TEST_ASSERT_EQUAL_MESSAGE(WX_OK, st, file);
    const wx_obs_t *o = wx_parser_obs(&g_ref);
    TEST_ASSERT_NOT_NULL(o);
    return o;
}

/* value < 0 means "must be missing" */
static void check_station(const wx_obs_station_t *s, const char *name, uint32_t id, float dist, uint16_t brg,
                          int ws, int wg, int wd, int t, int p)
{
    TEST_ASSERT_EQUAL_STRING(name, s->name);
    TEST_ASSERT_EQUAL_UINT32(id, s->fmisid);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, dist, s->dist_nm);
    TEST_ASSERT_EQUAL_UINT16(brg, s->bearing);
    int vals[5] = { ws, wg, wd, t, p };
    for (int c = 0; c < WX_OBS_COLS; c++) {
        if (vals[c] < 0) {
            TEST_ASSERT_FALSE(wx_obs_has(s, (unsigned)c));
            TEST_ASSERT_TRUE(isnan(wx_obs_value(s, (unsigned)c)));
        } else {
            TEST_ASSERT_TRUE(wx_obs_has(s, (unsigned)c));
            TEST_ASSERT_EQUAL_INT16((int16_t)vals[c], s->v[c]);
        }
    }
}

static void test_obs_tammisaari(void)
{
    const wx_obs_t *o = obs_for("obs_tammisaari_25nm.xml", 59.973, 23.437, 25.0f);
    /* 7 stations in the file, 6 inside 25 NM (Salo Karkka is 25.95 NM away), 2 of those without any wind */
    TEST_ASSERT_EQUAL(4, o->n);
    TEST_ASSERT_EQUAL(4, o->n_total);
    TEST_ASSERT_EQUAL_FLOAT(25.0f, o->radius_nm);
    TEST_ASSERT_EQUAL_UINT32(1795128600u, o->obs_utc);       /* 2026-11-19T22:50:00Z */
    /* nearest first */
    check_station(&o->st[0], "Inkoo Jakobramsj\xC3\xB6", 108020, 16.83f, 85, 26, 52, 265, 45, -1);
    check_station(&o->st[1], "Inkoo B\xC3\xA5gask\xC3\xA4r", 100969, 17.53f, 98, 45, 67, 288, 50, 9864);
    check_station(&o->st[2], "Hanko Tulliniemi", 100946, 18.63f, 238, 48, 60, 258, 64, 9860);
    check_station(&o->st[3], "Hanko Russar\xC3\xB6", 100932, 18.97f, 231, 47, 73, 266, 60, 9862);
    TEST_ASSERT_FLOAT_WITHIN(0.00001f, 59.99464f, o->st[0].lat);
    TEST_ASSERT_FLOAT_WITHIN(0.00001f, 23.99560f, o->st[0].lon);
    TEST_ASSERT_EQUAL_UINT32(1795128600u, o->st[0].t[WX_OB_WS]);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.6f, wx_obs_value(&o->st[0], WX_OB_WS));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 986.4f, wx_obs_value(&o->st[1], WX_OB_PRES));
    for (unsigned i = 1; i < o->n; i++) TEST_ASSERT_TRUE(o->st[i - 1].dist_nm <= o->st[i].dist_nm);
    /* radius filter: 18 NM keeps the 2 stations inside it that have wind */
    o = obs_for("obs_tammisaari_25nm.xml", 59.973, 23.437, 18.0f);
    TEST_ASSERT_EQUAL(2, o->n);
    TEST_ASSERT_EQUAL(2, o->n_total);
    TEST_ASSERT_EQUAL_STRING("Inkoo Jakobramsj\xC3\xB6", o->st[0].name);
    /* 26 NM adds Salo (no wind): still 4 listed */
    o = obs_for("obs_tammisaari_25nm.xml", 59.973, 23.437, 26.0f);
    TEST_ASSERT_EQUAL(4, o->n);
    /* tiny radius: valid and empty */
    o = obs_for("obs_tammisaari_25nm.xml", 59.973, 23.437, 5.0f);
    TEST_ASSERT_EQUAL(0, o->n);
    TEST_ASSERT_EQUAL(0, o->n_total);
    TEST_ASSERT_EQUAL_UINT32(0, o->obs_utc);
    /* default radius (no set call) is 25 NM */
    TEST_ASSERT_EQUAL(WX_OK, run_fixture("obs_tammisaari_25nm.xml", WX_KIND_OBS, 59.973, 23.437));
    TEST_ASSERT_EQUAL(4, wx_parser_obs(&g_ref)->n);
    /* wrong accessors return NULL */
    TEST_ASSERT_NULL(wx_parser_series(&g_ref));
    TEST_ASSERT_NULL(wx_parser_cap(&g_ref));
}

static void test_obs_gulf_and_empty(void)
{
    const wx_obs_t *o = obs_for("obs_gulf_of_finland_25nm.xml", 59.6, 24.5, 25.0f);
    TEST_ASSERT_EQUAL(2, o->n);                           /* Makiluoto 19.7 NM, Bagaskar 24.7 NM; the others are farther */
    check_station(&o->st[0], "Kirkkonummi M\xC3\xA4kiluoto", 100997, 19.73f, 347, 85, 123, 254, 62, -1);
    check_station(&o->st[1], "Inkoo B\xC3\xA5gask\xC3\xA4r", 100969, 24.72f, 324, 45, 67, 288, 50, 9864);
    o = obs_for("obs_gulf_of_finland_25nm.xml", 59.6, 24.5, 45.0f);
    TEST_ASSERT_EQUAL(4, o->n);                           /* Tvarminne has no wind */
    TEST_ASSERT_EQUAL_STRING("Inkoo Jakobramsj\xC3\xB6", o->st[2].name);      /* 28.2 NM */
    TEST_ASSERT_EQUAL_STRING("Porvoo Kalb\xC3\xA5" "dagrund", o->st[3].name);  /* 40.5 NM */
    TEST_ASSERT_EQUAL_UINT8(0, o->st[3].missing);
    /* a request without any station: an empty FeatureCollection is a valid empty result */
    o = obs_for("obs_open_sea_empty.xml", 59.0, 21.0, 25.0f);
    TEST_ASSERT_EQUAL(0, o->n);
    TEST_ASSERT_EQUAL(0, o->n_total);
}

static void test_obs_nan_last_row(void)
{
    /* Russaro's last time step is NaN for wind speed, direction and pressure: the latest valid value of each field is used */
    const wx_obs_t *o = obs_for("derived_obs_last_row_nan.xml", 59.973, 23.437, 25.0f);
    TEST_ASSERT_EQUAL(4, o->n);
    const wx_obs_station_t *s = &o->st[3];
    TEST_ASSERT_EQUAL_STRING("Hanko Russar\xC3\xB6", s->name);
    TEST_ASSERT_EQUAL_INT16(65, s->v[WX_OB_WS]);          /* 6.5 of step 4 */
    TEST_ASSERT_EQUAL_UINT32(1795128000u, s->t[WX_OB_WS]);
    TEST_ASSERT_EQUAL_INT16(73, s->v[WX_OB_WG]);          /* step 5 */
    TEST_ASSERT_EQUAL_UINT32(1795128600u, s->t[WX_OB_WG]);
    TEST_ASSERT_EQUAL_INT16(267, s->v[WX_OB_WD]);
    TEST_ASSERT_EQUAL_UINT32(1795128000u, s->t[WX_OB_WD]);
    TEST_ASSERT_EQUAL_INT16(60, s->v[WX_OB_TEMP]);
    TEST_ASSERT_EQUAL_INT16(9862, s->v[WX_OB_PRES]);      /* 986.2 at step 4 */
    TEST_ASSERT_EQUAL_UINT32(1795128000u, s->t[WX_OB_PRES]);
    TEST_ASSERT_EQUAL_UINT8(0, s->missing);
}

static void test_obs_truncated(void)
{
    size_t len;
    char *d = load_file("derived_obs_truncated.xml", &len);
    TEST_ASSERT_EQUAL(WX_ERR_TRUNCATED, run_all(WX_KIND_OBS, 59.973, 23.437, d, len));
    free(d);
    d = load_file("obs_tammisaari_25nm.xml", &len);
    for (size_t cut = 1; cut < len; cut += 97) {
        TEST_ASSERT_NOT_EQUAL(WX_OK, run(&g_p, WX_KIND_OBS, 59.973, 23.437, d, cut, 0));
        TEST_ASSERT_NULL(wx_parser_obs(&g_p));
    }
    /* byte by byte around the start of the tuple list */
    const char *tl = strstr(d, "<gml:doubleOrNilReasonTupleList>");
    TEST_ASSERT_NOT_NULL(tl);
    for (size_t cut = (size_t)(tl - d) - 5; cut < (size_t)(tl - d) + 60; cut++) {
        TEST_ASSERT_NOT_EQUAL(WX_OK, run(&g_p, WX_KIND_OBS, 59.973, 23.437, d, cut, 0));
    }
    free(d);
    /* an ExceptionReport (bad request) is recognised */
    TEST_ASSERT_EQUAL(WX_ERR_EXCEPTION, run_fixture("error_bad_parameter.xml", WX_KIND_OBS, 59.9, 24.0));
    /* other file kinds are not observations */
    TEST_ASSERT_NOT_EQUAL(WX_OK, run_fixture("forecast_mpc_aland_48h.xml", WX_KIND_OBS, 60.2, 19.3));
}

/* synthetic documents: n stations on a line north of (60, 24), the FARTHEST first in the file */
static int build_obs(char *o, size_t cap, int n, int rows, double step, int variant, const char *name)
{
    int w = snprintf(o, cap, "<?xml version=\"1.0\"?><wfs:FeatureCollection xmlns:gml=\"g\"><wfs:member><om:r>"
                     "<gml:MultiPoint gml:id=\"mp\">");
    for (int k = 0; k < n; k++) {
        char nm[160];
        if (name) snprintf(nm, sizeof nm, "%s", name); else snprintf(nm, sizeof nm, "S%d", k);
        w += snprintf(o + w, cap - (size_t)w,
                      "<gml:pointMember><gml:Point gml:id=\"point-%d\" srsName=\"x\"><gml:name>%s</gml:name>"
                      "<gml:pos>%.5f 24.00000 </gml:pos></gml:Point></gml:pointMember>\n",
                      1000 + k, nm, 60.0 + step * (n - k));
    }
    w += snprintf(o + w, cap - (size_t)w, "</gml:MultiPoint><gmlcov:positions>\n");
    int nr = n * rows;
    for (int i = 0; i < nr; i++) {
        int k = (variant == 1) ? i % n : i / rows;      /* variant 1: interleaved (not contiguous) */
        int r = (variant == 1) ? i / n : i % rows;
        w += snprintf(o + w, cap - (size_t)w, "%.5f 24.00000  %d\n", 60.0 + step * (n - k), 1000000 + 600 * r);
    }
    w += snprintf(o + w, cap - (size_t)w, "</gmlcov:positions><gml:doubleOrNilReasonTupleList>\n");
    int tr = (variant == 2) ? nr - 1 : nr;               /* variant 2: one tuple row too few */
    for (int i = 0; i < tr; i++) {
        int k = (variant == 1) ? i % n : i / rows;
        int r = (variant == 1) ? i / n : i % rows;
        w += snprintf(o + w, cap - (size_t)w, "%d.%d %d.%d %d.0 5.0 %d.0\n", k + 1, r, k + 2, r, 100 + k, 1000 + k);
    }
    w += snprintf(o + w, cap - (size_t)w, "</gml:doubleOrNilReasonTupleList><gmlcov:rangeType>"
                  "<swe:field name=\"ws_10min\"/><swe:field name=\"wg_10min\"/><swe:field name=\"wd_10min\"/>"
                  "<swe:field name=\"t2m\"/><swe:field name=\"%s\"/></gmlcov:rangeType></om:r></wfs:member></wfs:FeatureCollection>",
                  variant == 3 ? "p_air" : "p_sea");
    return w;
}

static char g_doc[160 * 1024];

static void test_obs_synthetic(void)
{
    /* 20 stations at 1.2 NM spacing, farthest first: the 12 nearest are kept, sorted */
    int n = build_obs(g_doc, sizeof g_doc, 20, 5, 0.02, 0, NULL);
    g_radius = 25.0f;
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    const wx_obs_t *o = wx_parser_obs(&g_ref);
    TEST_ASSERT_EQUAL(12, o->n);
    TEST_ASSERT_EQUAL(20, o->n_total);
    TEST_ASSERT_EQUAL_STRING("S19", o->st[0].name);
    TEST_ASSERT_EQUAL_STRING("S8", o->st[11].name);
    TEST_ASSERT_EQUAL_UINT32(1019, o->st[0].fmisid);
    TEST_ASSERT_EQUAL_UINT16(0, o->st[0].bearing);        /* due north */
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 1.2f, o->st[0].dist_nm);
    TEST_ASSERT_EQUAL_INT16(204, o->st[0].v[WX_OB_WS]);   /* k = 19: 20.4 (row 4) */
    TEST_ASSERT_EQUAL_INT16(214, o->st[0].v[WX_OB_WG]);
    TEST_ASSERT_EQUAL_UINT32(1002400u, o->st[0].t[WX_OB_WS]);
    TEST_ASSERT_EQUAL_INT16(10190, o->st[0].v[WX_OB_PRES]);
    /* radius 10 NM: stations within 8 x 1.2 NM */
    g_radius = 10.0f;
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    o = wx_parser_obs(&g_ref);
    TEST_ASSERT_EQUAL(8, o->n);
    TEST_ASSERT_EQUAL(8, o->n_total);
    /* more stations than the parser can track: the first 64 inside the radius, 12 nearest of them listed */
    n = build_obs(g_doc, sizeof g_doc, 70, 3, 0.005, 0, NULL);
    g_radius = 25.0f;
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    o = wx_parser_obs(&g_ref);
    TEST_ASSERT_EQUAL(12, o->n);
    TEST_ASSERT_EQUAL(64, o->n_total);
    TEST_ASSERT_EQUAL_STRING("S63", o->st[0].name);
    /* everything outside a 1 NM radius: empty */
    n = build_obs(g_doc, sizeof g_doc, 3, 5, 0.02, 0, NULL);
    g_radius = 1.0f;
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    TEST_ASSERT_EQUAL(0, wx_parser_obs(&g_ref)->n);
    g_radius = 25.0f;
    /* structure errors */
    n = build_obs(g_doc, sizeof g_doc, 3, 9, 0.02, 0, NULL);                   /* 9 time steps of a kept station */
    TEST_ASSERT_EQUAL(WX_ERR_TOO_MANY, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    n = build_obs(g_doc, sizeof g_doc, 3, 5, 0.02, 1, NULL);                   /* rows not contiguous per station */
    TEST_ASSERT_EQUAL(WX_ERR_FORMAT, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    n = build_obs(g_doc, sizeof g_doc, 3, 5, 0.02, 2, NULL);                   /* tuple rows != position rows */
    TEST_ASSERT_EQUAL(WX_ERR_ROWS, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    n = build_obs(g_doc, sizeof g_doc, 3, 5, 0.02, 3, NULL);                   /* last column is not p_sea */
    TEST_ASSERT_EQUAL(WX_ERR_FORMAT, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    g_radius = 0;
}

static void test_obs_names(void)
{
    /* entities in the name */
    int n = build_obs(g_doc, sizeof g_doc, 1, 2, 0.02, 0, "V&#xE4;rd&#xF6; &amp; Co&#x20;");
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    TEST_ASSERT_EQUAL_STRING("V\xC3\xA4rd\xC3\xB6 & Co", wx_parser_obs(&g_ref)->st[0].name);
    /* 20 x A-ring (2 bytes each) = 40 bytes: cut at 30 bytes, never inside a character */
    char nm[256] = "";
    for (int i = 0; i < 20; i++) strcat(nm, "&#xC5;");
    n = build_obs(g_doc, sizeof g_doc, 1, 2, 0.02, 0, nm);
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    const char *s = wx_parser_obs(&g_ref)->st[0].name;
    TEST_ASSERT_EQUAL(30, strlen(s));
    for (int i = 0; i < 15; i++) TEST_ASSERT_EQUAL_MESSAGE(0, memcmp(s + 2 * i, "\xC3\x85", 2), "char boundary");
    /* an ASCII name of 52 chars is cut at 31 */
    n = build_obs(g_doc, sizeof g_doc, 1, 2, 0.02, 0, "0123456789012345678901234567890123456789012345678901");
    TEST_ASSERT_EQUAL(WX_OK, run_all(WX_KIND_OBS, 60.0, 24.0, g_doc, (size_t)n));
    TEST_ASSERT_EQUAL(31, strlen(wx_parser_obs(&g_ref)->st[0].name));
}

static void test_geo(void)
{
    float d;
    uint16_t b;
    wx_geo_dist_bearing(60.0, 24.0, 61.0, 24.0, &d, &b);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 60.0f, d);
    TEST_ASSERT_EQUAL_UINT16(0, b);
    wx_geo_dist_bearing(60.0, 24.0, 60.0, 25.0, &d, &b);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 30.0f, d);              /* 60 NM x cos(60 deg), a little less on the great circle */
    TEST_ASSERT_EQUAL_UINT16(90, b);
    wx_geo_dist_bearing(60.0, 24.0, 59.0, 23.0, &d, &b);
    TEST_ASSERT_TRUE(b > 180 && b < 270);
    wx_geo_dist_bearing(60.0, 24.0, 60.0, 23.0, &d, &b);
    TEST_ASSERT_EQUAL_UINT16(270, b);
    wx_geo_dist_bearing(60.0, 24.0, 60.0, 24.0, &d, &b);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, d);
}

void setUp(void) {}
void tearDown(void) {}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_iso_time);
    RUN_TEST(test_forecast_gulf_72h);
    RUN_TEST(test_forecast_aland_48h);
    RUN_TEST(test_waves);
    RUN_TEST(test_wrong_columns_rejected);
    RUN_TEST(test_series_synthetic);
    RUN_TEST(test_truncated_fixtures);
    RUN_TEST(test_exception_reports);
    RUN_TEST(test_simple_fixtures_not_ok);
    RUN_TEST(test_cap_wind);
    RUN_TEST(test_cap_wave);
    RUN_TEST(test_cap_land);
    RUN_TEST(test_cap_synthetic);
    RUN_TEST(test_headline_utf8_truncation);
    RUN_TEST(test_rss);
    RUN_TEST(test_rss_synthetic);
    RUN_TEST(test_xml_errors_and_memory);
    RUN_TEST(test_cap_nearest);
    RUN_TEST(test_cap_nearest_geometry);
    RUN_TEST(test_obs_tammisaari);
    RUN_TEST(test_obs_gulf_and_empty);
    RUN_TEST(test_obs_nan_last_row);
    RUN_TEST(test_obs_truncated);
    RUN_TEST(test_obs_synthetic);
    RUN_TEST(test_obs_names);
    RUN_TEST(test_geo);
    return UNITY_END();
}
