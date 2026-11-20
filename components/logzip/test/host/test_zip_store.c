/* Host tests for the streamed ZIP writer and CRC-32 (components/logzip). */
#include "unity.h"
#include "zip_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Same content as zip_check.py. */
static const char NAV[] = "utc_iso,uptime_ms\n2026-11-18T10:00:00.000Z,1000\n";
#define PATTERN_LEN 20000
static uint8_t s_pattern[PATTERN_LEN];

/* Collects the archive in memory (test only; the device sends it to the socket). */
typedef struct {
    uint8_t *buf;
    size_t   len, cap;
    int      fail_after;     /* >0: the sink fails once this many calls have succeeded */
    int      calls;
} mem_t;

static int mem_sink(void *ctx, const void *data, size_t n)
{
    mem_t *m = (mem_t *)ctx;
    if (m->fail_after > 0 && m->calls >= m->fail_after) {
        return -1;
    }
    m->calls++;
    if (m->len + n > m->cap) {
        return -1;
    }
    memcpy(m->buf + m->len, data, n);
    m->len += n;
    return 0;
}

static void mem_init(mem_t *m, size_t cap)
{
    memset(m, 0, sizeof *m);
    m->buf = malloc(cap);
    m->cap = cap;
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Archive with nav.csv, pattern.bin (fed in 1000-byte chunks) and an empty engine.csv.
 * The C side of the same archive that zip_check.py reads. */
static size_t build_archive(mem_t *m)
{
    mem_init(m, 64 * 1024);
    zip_writer_t w;
    zip_begin(&w, mem_sink, m);
    uint16_t dt = zip_dos_time(10, 0, 0), dd = zip_dos_date(2026, 11, 18);
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_begin(&w, "nav.csv", dt, dd));
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_data(&w, NAV, strlen(NAV)));
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_end(&w));
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_begin(&w, "pattern.bin", dt, dd));
    for (size_t off = 0; off < PATTERN_LEN; off += 1000) {
        TEST_ASSERT_EQUAL(ZIP_OK, zip_file_data(&w, s_pattern + off, 1000));
    }
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_end(&w));
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_begin(&w, "engine.csv", dt, dd));
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_end(&w));
    TEST_ASSERT_EQUAL(ZIP_OK, zip_finish(&w));
    return m->len;
}

void setUp(void)
{
    for (size_t i = 0; i < PATTERN_LEN; i++) {
        s_pattern[i] = (uint8_t)(i * 31 + 7);
    }
}
void tearDown(void) {}

void test_crc32_check_value(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, zip_crc32("123456789", 9));
    TEST_ASSERT_EQUAL_HEX32(0u, zip_crc32(NULL, 0));
    /* chunked feeding gives the same CRC as one call */
    uint32_t c = 0;
    c = zip_crc32_update(c, "12345", 5);
    c = zip_crc32_update(c, "6789", 4);
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, c);
}

void test_dos_time_clamps(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x0021, zip_dos_date(1970, 1, 1));   /* clamped to 1980-01-01 */
    TEST_ASSERT_EQUAL_HEX16((uint16_t)((46 << 9) | (11 << 5) | 18), zip_dos_date(2026, 11, 18));
    TEST_ASSERT_EQUAL_HEX16((uint16_t)(10 << 11), zip_dos_time(10, 0, 0));
    TEST_ASSERT_EQUAL_HEX16((uint16_t)((23 << 11) | (59 << 5) | 29), zip_dos_time(99, 99, 99));
}

void test_archive_structure(void)
{
    mem_t m;
    size_t len = build_archive(&m);
    const uint8_t *z = m.buf;

    /* size prediction matches what was written */
    const char *names[] = {"nav.csv", "pattern.bin", "engine.csv"};
    uint64_t sizes[] = {strlen(NAV), PATTERN_LEN, 0};
    TEST_ASSERT_EQUAL_UINT64(len, zip_expected_size(3, names, sizes));

    /* start: local header of nav.csv, flag bit 3, STORED, CRC and sizes zero (descriptor) */
    TEST_ASSERT_EQUAL_HEX32(0x04034B50u, rd32(z));
    TEST_ASSERT_EQUAL_HEX16(0x0008, rd16(z + 6));
    TEST_ASSERT_EQUAL_HEX16(0, rd16(z + 8));
    TEST_ASSERT_EQUAL_HEX32(0, rd32(z + 14));

    /* end record */
    const uint8_t *e = z + len - 22;
    TEST_ASSERT_EQUAL_HEX32(0x06054B50u, rd32(e));
    TEST_ASSERT_EQUAL(3, rd16(e + 8));
    TEST_ASSERT_EQUAL(3, rd16(e + 10));
    uint32_t cd_size = rd32(e + 12), cd_off = rd32(e + 16);
    TEST_ASSERT_EQUAL(len - 22, (size_t)cd_off + cd_size);

    /* central directory: CRC and sizes match the data, offsets point at the local headers,
     * and the data descriptor after the data repeats CRC and sizes */
    const uint8_t *c = z + cd_off;
    for (int i = 0; i < 3; i++) {
        TEST_ASSERT_EQUAL_HEX32(0x02014B50u, rd32(c));
        uint16_t nl = rd16(c + 28);
        TEST_ASSERT_EQUAL(strlen(names[i]), nl);
        TEST_ASSERT_EQUAL_MEMORY(names[i], c + 46, nl);
        uint32_t crc = rd32(c + 16), csize = rd32(c + 20), usize = rd32(c + 24), loff = rd32(c + 42);
        TEST_ASSERT_EQUAL(sizes[i], csize);
        TEST_ASSERT_EQUAL(sizes[i], usize);
        const uint8_t *lh = z + loff;
        TEST_ASSERT_EQUAL_HEX32(0x04034B50u, rd32(lh));
        TEST_ASSERT_EQUAL_MEMORY(names[i], lh + 30, nl);
        const uint8_t *data = lh + 30 + nl;
        const uint8_t *src = i == 0 ? (const uint8_t *)NAV : (i == 1 ? s_pattern : NULL);
        if (sizes[i]) {
            TEST_ASSERT_EQUAL_HEX32(zip_crc32(src, sizes[i]), crc);
            TEST_ASSERT_EQUAL_MEMORY(src, data, sizes[i]);
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, crc);
        }
        const uint8_t *d = data + sizes[i];
        TEST_ASSERT_EQUAL_HEX32(0x08074B50u, rd32(d));
        TEST_ASSERT_EQUAL_HEX32(crc, rd32(d + 4));
        TEST_ASSERT_EQUAL(sizes[i], rd32(d + 8));
        TEST_ASSERT_EQUAL(sizes[i], rd32(d + 12));
        c += 46 + nl;
    }
    /* the DOS date of nav.csv is 2026-11-18 */
    TEST_ASSERT_EQUAL_HEX16(zip_dos_date(2026, 11, 18), rd16(z + 12));

    /* keep the archive for the Python check (ctest runs this in the build directory) */
    FILE *f = fopen("zip_store_test.zip", "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL(len, fwrite(m.buf, 1, len, f));
    fclose(f);
    free(m.buf);
}

/* Runs zip_check.py on the archive written above. The script sits next to this file. */
void test_python_zipfile_reads_it(void)
{
    char script[512];
    snprintf(script, sizeof script, "%s", __FILE__);
    char *slash = strrchr(script, '/');
    TEST_ASSERT_NOT_NULL(slash);
    strcpy(slash + 1, "zip_check.py");
    char cmd[700];
    snprintf(cmd, sizeof cmd, "python -I \"%s\" zip_store_test.zip", script);
    int rc = system(cmd);
    TEST_ASSERT_EQUAL_MESSAGE(0, rc, "python zipfile check failed (python on PATH?)");
}

void test_sink_failure_is_sticky(void)
{
    mem_t m;
    mem_init(&m, 4096);
    m.fail_after = 3;
    zip_writer_t w;
    zip_begin(&w, mem_sink, &m);
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_begin(&w, "a.csv", 0, 0));    /* sink calls 1 (header), 2 (name) */
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_data(&w, "x", 1));            /* sink call 3 */
    TEST_ASSERT_EQUAL(ZIP_ERR_SINK, zip_file_end(&w));               /* call 4 refused */
    TEST_ASSERT_EQUAL(ZIP_ERR_SINK, zip_file_data(&w, "y", 1));
    TEST_ASSERT_EQUAL(ZIP_ERR_SINK, zip_finish(&w));
    free(m.buf);
}

void test_rejects_bad_use(void)
{
    mem_t m;
    zip_writer_t w;

    mem_init(&m, 4096);
    zip_begin(&w, mem_sink, &m);
    TEST_ASSERT_EQUAL(ZIP_ERR_STATE, zip_file_data(&w, "x", 1));     /* no file open: fresh writer */
    free(m.buf);

    const char *bad[] = {"../etc", "", "sp ace.csv", "/abs.csv", "a//b.csv", "dir/", "a/../b.csv", "a/./b.csv", "weather\\x.xml"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        mem_init(&m, 4096);
        zip_begin(&w, mem_sink, &m);
        TEST_ASSERT_EQUAL(ZIP_ERR_NAME, zip_file_begin(&w, bad[i], 0, 0));
        free(m.buf);
    }
    char longname[ZIP_MAX_NAME_LEN + 2];
    memset(longname, 'a', sizeof longname - 1);
    longname[sizeof longname - 1] = 0;
    mem_init(&m, 4096);
    zip_begin(&w, mem_sink, &m);
    TEST_ASSERT_EQUAL(ZIP_ERR_NAME, zip_file_begin(&w, longname, 0, 0));
    free(m.buf);

    /* folders in names are allowed (weather files), the entry after ZIP_MAX_ENTRIES is refused */
    mem_init(&m, 400000);
    zip_writer_t *wp = malloc(sizeof *wp);
    TEST_ASSERT_NOT_NULL(wp);
    zip_begin(wp, mem_sink, &m);
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_begin(wp, "weather/forecast-1101.xml", 0, 0));
    TEST_ASSERT_EQUAL(ZIP_OK, zip_file_end(wp));
    for (int i = 1; i < ZIP_MAX_ENTRIES; i++) {
        char nm[32];
        snprintf(nm, sizeof nm, "weather/f%03d.xml", i);
        TEST_ASSERT_EQUAL(ZIP_OK, zip_file_begin(wp, nm, 0, 0));
        TEST_ASSERT_EQUAL(ZIP_OK, zip_file_end(wp));
    }
    TEST_ASSERT_EQUAL(ZIP_ERR_TOO_MANY, zip_file_begin(wp, "one-too-many.csv", 0, 0));
    free(wp);
    free(m.buf);
}

void test_empty_archive(void)
{
    mem_t m;
    mem_init(&m, 64);
    zip_writer_t w;
    zip_begin(&w, mem_sink, &m);
    TEST_ASSERT_EQUAL(ZIP_OK, zip_finish(&w));
    TEST_ASSERT_EQUAL(22, (int)m.len);
    TEST_ASSERT_EQUAL_HEX32(0x06054B50u, rd32(m.buf));
    free(m.buf);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_crc32_check_value);
    RUN_TEST(test_dos_time_clamps);
    RUN_TEST(test_archive_structure);
    RUN_TEST(test_python_zipfile_reads_it);
    RUN_TEST(test_sink_failure_is_sticky);
    RUN_TEST(test_rejects_bad_use);
    RUN_TEST(test_empty_archive);
    return UNITY_END();
}
