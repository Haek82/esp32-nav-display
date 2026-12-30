/* climate.csv: format, parse, odd names, damaged and truncated files. */
#include "unity.h"
#include "log_refill.h"
#include <math.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

#define UTC 1794614400000LL   /* 2026-11-14T00:00:00Z */

static log_climate_t row(const char *name)
{
    log_climate_t r = { .utc_ms = UTC, .mac = { 0xDE, 0x40, 1, 2, 0xAB, 0xFF }, .temp_c = -3.456,
                        .rh_pct = 87.65, .pressure_hpa = 1008.34, .batt_v = 2.956,
                        .rssi_dbm = -76, .corr_hpa = -1.3 };
    strncpy(r.name, name, sizeof r.name - 1);
    return r;
}

static void round_trip(const char *name, const char *expect)
{
    log_climate_t in = row(name), out;
    char line[200];
    size_t n = log_csv_row_climate(&in, line, sizeof line);
    TEST_ASSERT_TRUE(n > 0 && line[n - 1] == '\n');
    TEST_ASSERT_NULL(memchr(line, '\n', n - 1));
    TEST_ASSERT_EQUAL(ND_OK, log_csv_parse_climate(line, n, &out));
    TEST_ASSERT_EQUAL_STRING(expect, out.name);
    TEST_ASSERT_EQUAL_INT64(UTC, out.utc_ms);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(in.mac, out.mac, 6);
    TEST_ASSERT_DOUBLE_WITHIN(0.006, in.temp_c, out.temp_c);
    TEST_ASSERT_DOUBLE_WITHIN(0.06, in.rh_pct, out.rh_pct);
    TEST_ASSERT_DOUBLE_WITHIN(0.06, in.pressure_hpa, out.pressure_hpa);
    TEST_ASSERT_DOUBLE_WITHIN(0.006, in.batt_v, out.batt_v);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, -76, out.rssi_dbm);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, -1.3, out.corr_hpa);
}

void test_exact_row_and_header(void)
{
    log_climate_t r = row("Cabin");
    char line[200];
    TEST_ASSERT_TRUE(log_csv_row_climate(&r, line, sizeof line) > 0);
    TEST_ASSERT_EQUAL_STRING("2026-11-14T00:00:00.000Z,DE:40:01:02:AB:FF,\"Cabin\",-3.46,87.7,1008.3,2.96,-76,-1.3\n", line);
    TEST_ASSERT_TRUE(log_csv_header(LOG_FILE_CLIMATE, line, sizeof line) > 0);
    TEST_ASSERT_EQUAL_STRING("utc_iso,mac,name,temp_c,rh_pct,pressure_hpa,batt_v,rssi_dbm,corr_hpa\n", line);
    log_climate_t out;
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, log_csv_parse_climate(line, strlen(line), &out));
    TEST_ASSERT_EQUAL_STRING("climate.csv", log_file_name(LOG_FILE_CLIMATE));
}

void test_names_survive(void)
{
    round_trip("Fridge, left", "Fridge, left");
    round_trip("The \"cold\" one", "The \"cold\" one");
    round_trip("\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"", "\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"");
    round_trip("Hytt p\xC3\xA5 b\xC3\xA5ten", "Hytt p\xC3\xA5 b\xC3\xA5ten");
    round_trip("two\nlines\r\t", "two lines  ");
    round_trip("", "");
}

void test_missing_values_are_empty_cells(void)
{
    log_climate_t r = row("x"), out;
    r.temp_c = r.batt_v = NAN;
    char line[200];
    size_t n = log_csv_row_climate(&r, line, sizeof line);
    TEST_ASSERT_NOT_NULL(strstr(line, "\"x\",,87.7,1008.3,,-76"));
    TEST_ASSERT_EQUAL(ND_OK, log_csv_parse_climate(line, n, &out));
    TEST_ASSERT_TRUE(isnan(out.temp_c));
    TEST_ASSERT_TRUE(isnan(out.batt_v));
    r.utc_ms = 0;
    TEST_ASSERT_EQUAL_UINT(0, log_csv_row_climate(&r, line, sizeof line));
    r.utc_ms = UTC;
    TEST_ASSERT_EQUAL_UINT(0, log_csv_row_climate(&r, line, 30));
}

void test_truncated_and_foreign_lines_are_rejected(void)
{
    log_climate_t r = row("Outside"), out;
    char line[200], two[400];
    size_t n = log_csv_row_climate(&r, line, sizeof line) - 1;
    const size_t full_commas = n - 5;                  /* before the last cell */
    for (size_t len = 1; len <= full_commas; len++) {
        TEST_ASSERT_NOT_EQUAL(ND_OK, log_csv_parse_climate(line, len, &out));
    }
    for (size_t cut = 1; cut < n; cut += 3) {          /* power cut, then the next row appended */
        memcpy(two, line, cut);
        memcpy(two + cut, line, n);
        TEST_ASSERT_NOT_EQUAL(ND_OK, log_csv_parse_climate(two, cut + n, &out));
    }
    const char *bad[] = {
        "2026-11-14T00:00:00.000Z,1234,ep,1,2,3",
        "garbage",
        "2026-11-14T00:00:00.000Z,DE:40:01:02:AB:FF,\"a\",x,1,1,1,1,1",
        "2026-11-14T00:00:00.000Z,DE:40:01:02:AB:ZZ,\"a\",1,1,1,1,1,1",
        "2026-11-14T00:00:00.000Z,DE:40:01:02:AB:FF,\"a,1,1,1,1,1,1",
        "2026-11-14T00:00:00.000Z,DE:40:01:02:AB:FF,\"a\",1,1,1,1,1,1,1",
        "2026-11-14T00:00:00.000Z,DE:40:01:02:AB:FF,\"a name that is much too long for it\",1,1,1,1,1,1",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        TEST_ASSERT_EQUAL(ND_ERR_FORMAT, log_csv_parse_climate(bad[i], strlen(bad[i]), &out));
    }
}

typedef struct { const char *const *lines; int n, i; } src_t;
static bool next(void *ctx, char *buf, size_t cap)
{
    src_t *s = ctx;
    if (s->i >= s->n) return false;
    strncpy(buf, s->lines[s->i++], cap - 1);
    buf[cap - 1] = '\0';
    return true;
}
static void count(void *ctx, const log_climate_t *r) { (void)r; (*(int *)ctx)++; }

void test_refill_window_and_counts(void)
{
    static const char *const lines[] = {
        "utc_iso,mac,name,temp_c,rh_pct,pressure_hpa,batt_v,rssi_dbm,corr_hpa",
        "2026-11-13T23:00:00.000Z,DE:40:01:02:AB:FF,\"a\",1,1,1,1,1,0",
        "nonsense",
        "2026-11-14T00:00:00.000Z,DE:40:01:02:AB:FF,\"a\",1,1,1,1,1,0",
        "2026-11-15T00:00:00.000Z,DE:40:01:02:AB:FF,\"a\",1,1,1,1,1,0",
    };
    src_t s = { lines, 5, 0 };
    log_line_src_t ls = { next, &s };
    log_refill_stats_t st = { 0, 0, 0 };
    int got = 0;
    log_refill_climate(&ls, UTC - 3600000, UTC, count, &got, &st);
    TEST_ASSERT_EQUAL_INT(2, got);
    TEST_ASSERT_EQUAL_UINT32(2, st.rows);
    TEST_ASSERT_EQUAL_UINT32(1, st.bad);
    TEST_ASSERT_EQUAL_UINT32(2, st.skipped);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_exact_row_and_header);
    RUN_TEST(test_names_survive);
    RUN_TEST(test_missing_values_are_empty_cells);
    RUN_TEST(test_truncated_and_foreign_lines_are_rejected);
    RUN_TEST(test_refill_window_and_counts);
    return UNITY_END();
}
