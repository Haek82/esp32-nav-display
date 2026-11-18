#include "unity.h"
#include "fwu.h"
#include <stdlib.h>
#include <string.h>

#define SLOT (0x600000u)

/* A synthetic image start: ESP32-S3 header + segment header + app descriptor. */
static void make_img(uint8_t *b, const char *project, const char *version, uint16_t chip)
{
    memset(b, 0, FWU_HEADER_BYTES);
    b[0] = 0xE9;
    b[1] = 5;                       /* segments */
    b[12] = (uint8_t)(chip & 0xFF);
    b[13] = (uint8_t)(chip >> 8);
    uint8_t *d = b + 32;
    d[0] = 0x32; d[1] = 0x54; d[2] = 0xCD; d[3] = 0xAB;   /* 0xABCD5432 little endian */
    strncpy((char *)d + 16, version, 31);
    strncpy((char *)d + 48, project, 31);
    strncpy((char *)d + 80, "12:34:56", 15);
    strncpy((char *)d + 96, "Nov 17 2026", 15);
}

void setUp(void) {}
void tearDown(void) {}

void test_good_image(void)
{
    uint8_t b[FWU_HEADER_BYTES];
    fwu_info_t i;
    make_img(b, "nav_display", "0.6.1", FWU_CHIP_ID_ESP32S3);
    TEST_ASSERT_EQUAL(FWU_OK, fwu_check_header(b, sizeof b, 1300000, SLOT, &i));
    TEST_ASSERT_EQUAL_STRING("0.6.1", i.version);
    TEST_ASSERT_EQUAL_STRING("nav_display", i.project);
    TEST_ASSERT_EQUAL_STRING("Nov 17 2026", i.date);
    TEST_ASSERT_EQUAL_STRING("12:34:56", i.time);
    TEST_ASSERT_EQUAL_UINT16(9, i.chip_id);
    /* exactly the slot size is fine, one byte more is not */
    TEST_ASSERT_EQUAL(FWU_OK, fwu_check_header(b, sizeof b, SLOT, SLOT, NULL));
    TEST_ASSERT_EQUAL(FWU_ERR_TOO_BIG, fwu_check_header(b, sizeof b, SLOT + 1, SLOT, NULL));
}

void test_rejects(void)
{
    uint8_t b[FWU_HEADER_BYTES];

    make_img(b, "speaker_clock", "1.0", FWU_CHIP_ID_ESP32S3);        /* other project */
    TEST_ASSERT_EQUAL(FWU_ERR_PROJECT, fwu_check_header(b, sizeof b, 1000000, SLOT, NULL));

    make_img(b, "nav_display_x", "1.0", FWU_CHIP_ID_ESP32S3);        /* prefix is not enough */
    TEST_ASSERT_EQUAL(FWU_ERR_PROJECT, fwu_check_header(b, sizeof b, 1000000, SLOT, NULL));

    make_img(b, "nav_displa", "1.0", FWU_CHIP_ID_ESP32S3);
    TEST_ASSERT_EQUAL(FWU_ERR_PROJECT, fwu_check_header(b, sizeof b, 1000000, SLOT, NULL));

    make_img(b, "nav_display", "1.0", 18);                           /* ESP32-P4 */
    TEST_ASSERT_EQUAL(FWU_ERR_CHIP, fwu_check_header(b, sizeof b, 1000000, SLOT, NULL));
    make_img(b, "nav_display", "1.0", 0);                            /* ESP32 */
    TEST_ASSERT_EQUAL(FWU_ERR_CHIP, fwu_check_header(b, sizeof b, 1000000, SLOT, NULL));

    make_img(b, "nav_display", "1.0", FWU_CHIP_ID_ESP32S3);
    b[0] = 0x7F;                                                     /* ELF / text / zip */
    TEST_ASSERT_EQUAL(FWU_ERR_MAGIC, fwu_check_header(b, sizeof b, 1000000, SLOT, NULL));

    make_img(b, "nav_display", "1.0", FWU_CHIP_ID_ESP32S3);
    b[1] = 0;
    TEST_ASSERT_EQUAL(FWU_ERR_SEGMENTS, fwu_check_header(b, sizeof b, 1000000, SLOT, NULL));
    b[1] = 200;
    TEST_ASSERT_EQUAL(FWU_ERR_SEGMENTS, fwu_check_header(b, sizeof b, 1000000, SLOT, NULL));

    make_img(b, "nav_display", "1.0", FWU_CHIP_ID_ESP32S3);
    b[32] = 0;                                                       /* no app descriptor */
    TEST_ASSERT_EQUAL(FWU_ERR_APP_DESC, fwu_check_header(b, sizeof b, 1000000, SLOT, NULL));
}

void test_truncated(void)
{
    uint8_t b[FWU_HEADER_BYTES];
    make_img(b, "nav_display", "1.0", FWU_CHIP_ID_ESP32S3);
    TEST_ASSERT_EQUAL(FWU_ERR_TOO_SHORT, fwu_check_header(b, FWU_HEADER_BYTES - 1, 1000000, SLOT, NULL));
    TEST_ASSERT_EQUAL(FWU_ERR_TOO_SHORT, fwu_check_header(b, sizeof b, 100, SLOT, NULL));   /* declared tiny */
    TEST_ASSERT_EQUAL(FWU_ERR_TOO_SHORT, fwu_check_header(NULL, 0, 0, SLOT, NULL));
    TEST_ASSERT_EQUAL(FWU_ERR_TOO_SHORT, fwu_check_header(b, 0, 1000000, SLOT, NULL));
}

void test_unterminated_strings_are_safe(void)
{
    uint8_t b[FWU_HEADER_BYTES];
    fwu_info_t i;
    make_img(b, "nav_display", "1.0", FWU_CHIP_ID_ESP32S3);
    memset(b + 32 + 48, 'A', 32);                                    /* project fills the field, no NUL */
    TEST_ASSERT_EQUAL(FWU_ERR_PROJECT, fwu_check_header(b, sizeof b, 1000000, SLOT, &i));
    TEST_ASSERT_EQUAL_size_t(31, strlen(i.project));
}

void test_result_text_all(void)
{
    for (int r = FWU_OK; r <= FWU_ERR_TOO_BIG; r++) {
        const char *t = fwu_result_text((fwu_result_t)r);
        TEST_ASSERT_NOT_NULL(t);
        TEST_ASSERT_TRUE(strlen(t) > 1);
    }
}

void test_ssid(void)
{
    const uint8_t mac[6] = {0x34, 0x85, 0x18, 0xAA, 0x1A, 0x2B};
    char s[FWU_SSID_BUF];
    fwu_ssid_from_mac(mac, s);
    TEST_ASSERT_EQUAL_STRING("NavDisplay-1A2B", s);
    const uint8_t mac2[6] = {0, 0, 0, 0, 0x0A, 0x05};
    fwu_ssid_from_mac(mac2, s);
    TEST_ASSERT_EQUAL_STRING("NavDisplay-0A05", s);
}

static uint32_t s_state = 12345;
static uint32_t lcg(void)
{
    s_state = s_state * 1664525u + 1013904223u;
    return s_state;
}

void test_password_format(void)
{
    char seen[256] = {0};
    char prev[FWU_PASSWORD_BUF] = "";
    int differ = 0;
    for (int n = 0; n < 5000; n++) {
        char p[FWU_PASSWORD_BUF];
        fwu_gen_password(lcg, p);
        TEST_ASSERT_EQUAL_size_t(9, strlen(p));
        TEST_ASSERT_EQUAL_CHAR('-', p[4]);
        for (int i = 0; i < 9; i++) {
            if (i == 4) continue;
            TEST_ASSERT_NOT_NULL_MESSAGE(strchr(FWU_PW_ALPHABET, p[i]), p);
            TEST_ASSERT_NULL(strchr("0O1IL", p[i]));
            seen[(unsigned char)p[i]] = 1;
        }
        if (strcmp(p, prev) != 0) differ++;
        strcpy(prev, p);
    }
    TEST_ASSERT_EQUAL_INT(5000, differ);                              /* new each time */
    int used = 0;
    for (int c = 0; c < 256; c++) used += seen[c];
    TEST_ASSERT_EQUAL_INT(31, used);                                  /* every symbol shows up */
}

static uint32_t s_seq[32];
static int s_n, s_pos;
static uint32_t scripted(void) { return s_seq[s_pos++]; }

void test_password_rejection_sampling(void)
{
    /* Values above 31 * floor(2^32 / 31) - 1 would favour the first symbols: they are redrawn. */
    const uint32_t tail = UINT32_MAX;
    char p[FWU_PASSWORD_BUF];

    memset(s_seq, 0, sizeof s_seq);
    s_pos = 0;
    fwu_gen_password(scripted, p);
    TEST_ASSERT_EQUAL_STRING("AAAA-AAAA", p);
    TEST_ASSERT_EQUAL_INT(8, s_pos);

    /* every other draw is a tail value: skipped, so the symbols come from the good draws only */
    s_n = 0;
    for (uint32_t i = 0; i < 8; i++) {
        s_seq[s_n++] = tail;
        s_seq[s_n++] = i;                 /* symbol index i */
    }
    s_pos = 0;
    fwu_gen_password(scripted, p);
    TEST_ASSERT_EQUAL_STRING("ABCD-EFGH", p);
    TEST_ASSERT_EQUAL_INT(16, s_pos);
}

void test_idle_left(void)
{
    TEST_ASSERT_EQUAL_UINT32(600, fwu_idle_left_s(1000, 1000, FWU_IDLE_TIMEOUT_MS));
    TEST_ASSERT_EQUAL_UINT32(600, fwu_idle_left_s(1000, 1001, FWU_IDLE_TIMEOUT_MS));   /* rounds up */
    TEST_ASSERT_EQUAL_UINT32(1, fwu_idle_left_s(0, 599001, FWU_IDLE_TIMEOUT_MS));
    TEST_ASSERT_EQUAL_UINT32(0, fwu_idle_left_s(0, 600000, FWU_IDLE_TIMEOUT_MS));
    TEST_ASSERT_EQUAL_UINT32(0, fwu_idle_left_s(0, 900000, FWU_IDLE_TIMEOUT_MS));
    /* 32-bit clock wrap */
    TEST_ASSERT_EQUAL_UINT32(590, fwu_idle_left_s(0xFFFFFFFFu - 9999u, 0, FWU_IDLE_TIMEOUT_MS));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_good_image);
    RUN_TEST(test_rejects);
    RUN_TEST(test_truncated);
    RUN_TEST(test_unterminated_strings_are_safe);
    RUN_TEST(test_result_text_all);
    RUN_TEST(test_ssid);
    RUN_TEST(test_password_format);
    RUN_TEST(test_password_rejection_sampling);
    RUN_TEST(test_idle_left);
    return UNITY_END();
}
