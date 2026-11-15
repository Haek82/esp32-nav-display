#include "unity.h"
#include "log_candump.h"
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

void test_format_golden_extended(void)
{
    log_can_frame_t f = { 1699999999123456ULL / 1000000ULL * 1000000ULL + 123456ULL, 0x1CFF0123, true, 8,
                          { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77 } };
    f.t_us = 1699999999ULL * 1000000ULL + 123456ULL;
    char b[LOG_CANDUMP_LINE_MAX];
    size_t n = log_candump_format(&f, "can0", b, sizeof b);
    TEST_ASSERT_EQUAL(strlen(b), n);
    TEST_ASSERT_EQUAL_STRING("(1699999999.123456) can0 1CFF0123#0011223344556677\n", b);
}

void test_format_standard_and_short(void)
{
    log_can_frame_t f = { 5ULL * 1000000ULL + 42ULL, 0x1A, false, 3, { 0xDE, 0xAD, 0x0F } };
    char b[LOG_CANDUMP_LINE_MAX];
    TEST_ASSERT_TRUE(log_candump_format(&f, "can0", b, sizeof b) > 0);
    TEST_ASSERT_EQUAL_STRING("(5.000042) can0 01A#DEAD0F\n", b);
    f.dlc = 0;
    TEST_ASSERT_TRUE(log_candump_format(&f, "can0", b, sizeof b) > 0);
    TEST_ASSERT_EQUAL_STRING("(5.000042) can0 01A#\n", b);
    TEST_ASSERT_EQUAL(0, log_candump_format(&f, "can0", b, 10));
    f.id = 0x800;
    TEST_ASSERT_EQUAL(0, log_candump_format(&f, "can0", b, sizeof b));   /* id too large for 11 bit */
}

void test_round_trip_extended_ids(void)
{
    const uint32_t ids[] = { 0x00000000, 0x09F10D23, 0x0DF80100, 0x15FD0200, 0x1CEEFF05, 0x1FFFFFFF };
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
        log_can_frame_t f, g;
        memset(&f, 0, sizeof f);
        f.id = ids[i];
        f.ext = true;
        f.dlc = (uint8_t)(i + 3);
        for (int k = 0; k < 8; k++) {
            f.data[k] = (uint8_t)(0xF0 - 17 * k + (int)i);
        }
        for (int k = f.dlc; k < 8; k++) {
            f.data[k] = 0;
        }
        f.t_us = 1700000000ULL * 1000000ULL + 999999ULL - i;
        char b[LOG_CANDUMP_LINE_MAX], ifc[8];
        size_t n = log_candump_format(&f, "can1", b, sizeof b);
        TEST_ASSERT_TRUE(n > 0);
        TEST_ASSERT_EQUAL(ND_OK, log_candump_parse(b, n, &g, ifc, sizeof ifc));
        TEST_ASSERT_EQUAL_STRING("can1", ifc);
        TEST_ASSERT_EQUAL_UINT64(f.t_us, g.t_us);
        TEST_ASSERT_EQUAL_UINT32(f.id, g.id);
        TEST_ASSERT_TRUE(g.ext);
        TEST_ASSERT_EQUAL_UINT8(f.dlc, g.dlc);
        TEST_ASSERT_EQUAL_MEMORY(f.data, g.data, 8);
    }
}

void test_parse_variants_and_errors(void)
{
    log_can_frame_t g;
    const char *a = "(1.000001) can0 123#aabb\r\n";
    TEST_ASSERT_EQUAL(ND_OK, log_candump_parse(a, strlen(a), &g, NULL, 0));
    TEST_ASSERT_FALSE(g.ext);
    TEST_ASSERT_EQUAL_UINT32(0x123, g.id);
    TEST_ASSERT_EQUAL_UINT8(2, g.dlc);
    TEST_ASSERT_EQUAL_UINT8(0xBB, g.data[1]);
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, log_candump_parse("\n", 1, &g, NULL, 0));
    const char *bad[] = {
        "1.000001 can0 123#aa", "(1.00001) can0 123#aa", "(1.000001) can0 12#aa",
        "(1.000001) can0 123#a", "(1.000001) can0 123#zz", "(1.000001) can0 20000000#aa",
        "(1.000001) can0 123#001122334455667788", "(1.000001)can0 123#aa", "(1.000001) can0 123",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        TEST_ASSERT_EQUAL_MESSAGE(ND_ERR_FORMAT, log_candump_parse(bad[i], strlen(bad[i]), &g, NULL, 0), bad[i]);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_golden_extended);
    RUN_TEST(test_format_standard_and_short);
    RUN_TEST(test_round_trip_extended_ids);
    RUN_TEST(test_parse_variants_and_errors);
    return UNITY_END();
}
