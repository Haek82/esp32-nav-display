#include <string.h>

#include "unity.h"
#include "vic_aes128.h"

void setUp(void) {}
void tearDown(void) {}

static void test_fips197_appendix_c1(void)
{
    static const uint8_t key[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
    static const uint8_t pt[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                   0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    static const uint8_t ct[16] = {0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
                                   0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a};
    vic_aes128_t ctx;
    uint8_t out[16];
    vic_aes128_init(&ctx, key);
    vic_aes128_encrypt_block(&ctx, pt, out);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(ct, out, 16);
}

static void test_fips197_appendix_b(void)
{
    static const uint8_t key[16] = {0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
                                    0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c};
    static const uint8_t pt[16] = {0x32, 0x43, 0xf6, 0xa8, 0x88, 0x5a, 0x30, 0x8d,
                                   0x31, 0x31, 0x98, 0xa2, 0xe0, 0x37, 0x07, 0x34};
    static const uint8_t ct[16] = {0x39, 0x25, 0x84, 0x1d, 0x02, 0xdc, 0x09, 0xfb,
                                   0xdc, 0x11, 0x85, 0x97, 0x19, 0x6a, 0x0b, 0x32};
    vic_aes128_t ctx;
    uint8_t buf[16];
    memcpy(buf, pt, 16);
    vic_aes128_init(&ctx, key);
    vic_aes128_encrypt_block(&ctx, buf, buf); /* in-place */
    TEST_ASSERT_EQUAL_HEX8_ARRAY(ct, buf, 16);
}

static void test_ctr_is_involution_and_multiblock(void)
{
    uint8_t key[16], in[40], enc[40], dec[40];
    for (int i = 0; i < 16; i++) key[i] = (uint8_t)(i * 7 + 1);
    for (int i = 0; i < 40; i++) in[i] = (uint8_t)i;
    vic_aes128_ctr_victron(key, 0xBEEF, in, enc, sizeof in);
    TEST_ASSERT_TRUE(memcmp(in, enc, sizeof in) != 0);
    vic_aes128_ctr_victron(key, 0xBEEF, enc, dec, sizeof in);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(in, dec, sizeof in);

    /* first keystream block = AES(key, iv little endian, zeros) */
    {
        vic_aes128_t ctx;
        uint8_t ctr[16] = {0xEF, 0xBE}, ks[16], zeros[16] = {0}, z[16];
        vic_aes128_init(&ctx, key);
        vic_aes128_encrypt_block(&ctx, ctr, ks);
        vic_aes128_ctr_victron(key, 0xBEEF, zeros, z, 16);
        TEST_ASSERT_EQUAL_HEX8_ARRAY(ks, z, 16);
        /* second block uses counter byte 0 incremented (LE) */
        ctr[0] = 0xF0;
        vic_aes128_encrypt_block(&ctx, ctr, ks);
        {
            uint8_t z2[32], zz[32] = {0};
            vic_aes128_ctr_victron(key, 0xBEEF, zz, z2, 32);
            TEST_ASSERT_EQUAL_HEX8_ARRAY(ks, z2 + 16, 16);
        }
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fips197_appendix_c1);
    RUN_TEST(test_fips197_appendix_b);
    RUN_TEST(test_ctr_is_involution_and_multiblock);
    return UNITY_END();
}
