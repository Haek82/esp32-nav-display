/* Host tests of the FMI streaming parser: every fixture at several chunk sizes. */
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

static wx_status_t run(wx_parser_t *p, wx_kind_t kind, double lat, double lon, const char *data,
                       size_t len, size_t chunk)
{
    wx_parser_init(p, kind, lat, lon);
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
    printf("sizeof(wx_parser_t)=%u wx_series_t=%u wx_cap_t=%u wx_rss_t=%u wx_row_t=%u\n",
           (unsigned)sizeof(wx_parser_t), (unsigned)sizeof(wx_series_t), (unsigned)sizeof(wx_cap_t),
           (unsigned)sizeof(wx_rss_t), (unsigned)sizeof(wx_row_t));
    TEST_ASSERT_TRUE(sizeof(wx_parser_t) <= 8192);
    TEST_ASSERT_EQUAL(20, sizeof(wx_row_t));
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
    return UNITY_END();
}
