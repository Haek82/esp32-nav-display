#include <math.h>
#include <string.h>

#include "unity.h"
#include "ruu_parse.h"

void setUp(void) {}
void tearDown(void) {}

/* Official test vectors, company id 99 04 included (26 bytes). */
static const uint8_t VALID[26] = {
    0x99, 0x04,
    0x05, 0x12, 0xFC, 0x53, 0x94, 0xC3, 0x7C, 0x00, 0x04, 0xFF, 0xFC, 0x04, 0x0C,
    0xAC, 0x36, 0x42, 0x00, 0xCD, 0xCB, 0xB8, 0x33, 0x4C, 0x88, 0x4F,
};
static const uint8_t MAXIMUM[26] = {
    0x99, 0x04,
    0x05, 0x7F, 0xFF, 0xFF, 0xFE, 0xFF, 0xFE, 0x7F, 0xFF, 0x7F, 0xFF, 0x7F, 0xFF,
    0xFF, 0xDE, 0xFE, 0xFF, 0xFE, 0xCB, 0xB8, 0x33, 0x4C, 0x88, 0x4F,
};
static const uint8_t MINIMUM[26] = {
    0x99, 0x04,
    0x05, 0x80, 0x01, 0x00, 0x00, 0x00, 0x00, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0xCB, 0xB8, 0x33, 0x4C, 0x88, 0x4F,
};
static const uint8_t INVALID[26] = {
    0x99, 0x04,
    0x05, 0x80, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x80, 0x00, 0x80, 0x00, 0x80, 0x00,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};

#define TOL 1e-6

static void test_valid_vector(void)
{
    ruu_data_t d;
    TEST_ASSERT_EQUAL(ND_OK, ruu_parse_adv(VALID, sizeof VALID, &d));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 24.3 + ND_KELVIN_OFFSET, d.temp_k);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.5349, d.rh);
    TEST_ASSERT_DOUBLE_WITHIN(TOL, 100044.0, d.pressure_pa);
    TEST_ASSERT_DOUBLE_WITHIN(TOL, 2.977, d.batt_v);
    TEST_ASSERT_TRUE(d.has_tx_dbm);
    TEST_ASSERT_EQUAL_INT8(4, d.tx_dbm);
    TEST_ASSERT_TRUE(d.has_movement);
    TEST_ASSERT_EQUAL_UINT8(66, d.movement);
    TEST_ASSERT_TRUE(d.has_seq);
    TEST_ASSERT_EQUAL_UINT16(205, d.seq);
    TEST_ASSERT_TRUE(d.has_mac);
    const uint8_t mac[6] = { 0xCB, 0xB8, 0x33, 0x4C, 0x88, 0x4F };
    TEST_ASSERT_EQUAL_MEMORY(mac, d.mac, 6);
}

static void test_maximum_vector(void)
{
    ruu_data_t d;
    TEST_ASSERT_EQUAL(ND_OK, ruu_parse_adv(MAXIMUM, sizeof MAXIMUM, &d));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 163.835 + ND_KELVIN_OFFSET, d.temp_k);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1.63835, d.rh);      /* returned as sent */
    TEST_ASSERT_DOUBLE_WITHIN(TOL, 115534.0, d.pressure_pa);
    TEST_ASSERT_DOUBLE_WITHIN(TOL, 3.646, d.batt_v);
    TEST_ASSERT_TRUE(d.has_tx_dbm);
    TEST_ASSERT_EQUAL_INT8(20, d.tx_dbm);
    TEST_ASSERT_TRUE(d.has_movement);
    TEST_ASSERT_EQUAL_UINT8(254, d.movement);
    TEST_ASSERT_TRUE(d.has_seq);
    TEST_ASSERT_EQUAL_UINT16(65534, d.seq);
}

static void test_minimum_vector(void)
{
    ruu_data_t d;
    TEST_ASSERT_EQUAL(ND_OK, ruu_parse_adv(MINIMUM, sizeof MINIMUM, &d));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -163.835 + ND_KELVIN_OFFSET, d.temp_k);
    TEST_ASSERT_DOUBLE_WITHIN(TOL, 0.0, d.rh);
    TEST_ASSERT_DOUBLE_WITHIN(TOL, 50000.0, d.pressure_pa);
    TEST_ASSERT_DOUBLE_WITHIN(TOL, 1.600, d.batt_v);
    TEST_ASSERT_TRUE(d.has_tx_dbm);
    TEST_ASSERT_EQUAL_INT8(-40, d.tx_dbm);
    TEST_ASSERT_TRUE(d.has_movement);
    TEST_ASSERT_EQUAL_UINT8(0, d.movement);
    TEST_ASSERT_TRUE(d.has_seq);
    TEST_ASSERT_EQUAL_UINT16(0, d.seq);
}

static void test_invalid_vector_all_na(void)
{
    ruu_data_t d;
    TEST_ASSERT_EQUAL(ND_OK, ruu_parse_adv(INVALID, sizeof INVALID, &d));
    TEST_ASSERT_TRUE(isnan(d.temp_k));
    TEST_ASSERT_TRUE(isnan(d.rh));
    TEST_ASSERT_TRUE(isnan(d.pressure_pa));
    TEST_ASSERT_TRUE(isnan(d.batt_v));
    TEST_ASSERT_FALSE(d.has_tx_dbm);
    TEST_ASSERT_FALSE(d.has_movement);
    TEST_ASSERT_FALSE(d.has_seq);
    TEST_ASSERT_FALSE(d.has_mac);
}

static void test_null_arguments(void)
{
    ruu_data_t d;
    TEST_ASSERT_EQUAL(ND_ERR_ARG, ruu_parse_adv(NULL, 26, &d));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, ruu_parse_adv(VALID, sizeof VALID, NULL));
}

static void test_wrong_company(void)
{
    uint8_t b[26];
    ruu_data_t d;
    memcpy(b, VALID, sizeof b);
    b[0] = 0x59;                       /* 0x0459, Nordic */
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, ruu_parse_adv(b, sizeof b, &d));
    memcpy(b, VALID, sizeof b);
    b[1] = 0x05;                       /* 0x0599 */
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, ruu_parse_adv(b, sizeof b, &d));
    memcpy(b, VALID, sizeof b);
    b[0] = 0x04;                       /* big endian order */
    b[1] = 0x99;
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, ruu_parse_adv(b, sizeof b, &d));
}

static void test_wrong_format(void)
{
    uint8_t b[26];
    ruu_data_t d;
    const uint8_t formats[] = { 0, 3, 4, 6, 0xE1, 0xFF };
    for (unsigned i = 0; i < sizeof formats; i++) {
        memcpy(b, VALID, sizeof b);
        b[2] = formats[i];
        TEST_ASSERT_EQUAL(ND_ERR_FORMAT, ruu_parse_adv(b, sizeof b, &d));
    }
}

static void test_too_short_lengths(void)
{
    ruu_data_t d;
    for (size_t len = 0; len <= 25; len++) {
        TEST_ASSERT_EQUAL_MESSAGE(ND_ERR_FORMAT, ruu_parse_adv(VALID, len, &d), "length");
    }
}

static void test_longer_data_accepted(void)
{
    uint8_t b[30];
    ruu_data_t d;
    memcpy(b, VALID, sizeof VALID);
    memset(b + sizeof VALID, 0xAA, sizeof b - sizeof VALID);
    TEST_ASSERT_EQUAL(ND_OK, ruu_parse_adv(b, sizeof b, &d));
    TEST_ASSERT_EQUAL_UINT16(205, d.seq);
    TEST_ASSERT_DOUBLE_WITHIN(TOL, 100044.0, d.pressure_pa);
}

static void test_error_leaves_output_untouched(void)
{
    ruu_data_t d;
    d.temp_k = 123.0;
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, ruu_parse_adv(VALID, 10, &d));
    TEST_ASSERT_DOUBLE_WITHIN(TOL, 123.0, d.temp_k);
}

static void test_dew_point(void)
{
    /* 19.4 C / 52 % -> about 9.3 C */
    TEST_ASSERT_DOUBLE_WITHIN(0.1, 9.3, ruu_dew_point_k(19.4 + ND_KELVIN_OFFSET, 0.52) - ND_KELVIN_OFFSET);
    /* 5.2 C / 88 % -> about 3.4 C */
    TEST_ASSERT_DOUBLE_WITHIN(0.1, 3.4, ruu_dew_point_k(5.2 + ND_KELVIN_OFFSET, 0.88) - ND_KELVIN_OFFSET);
    /* 100 % -> the temperature itself */
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 21.0 + ND_KELVIN_OFFSET, ruu_dew_point_k(21.0 + ND_KELVIN_OFFSET, 1.0));
}

static void test_dew_point_bad_input(void)
{
    TEST_ASSERT_TRUE(isnan(ruu_dew_point_k(NAN, 0.5)));
    TEST_ASSERT_TRUE(isnan(ruu_dew_point_k(293.15, NAN)));
    TEST_ASSERT_TRUE(isnan(ruu_dew_point_k(293.15, 0.0)));
    TEST_ASSERT_TRUE(isnan(ruu_dew_point_k(293.15, -0.1)));
    TEST_ASSERT_TRUE(isnan(ruu_dew_point_k(293.15, 1.01)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_valid_vector);
    RUN_TEST(test_maximum_vector);
    RUN_TEST(test_minimum_vector);
    RUN_TEST(test_invalid_vector_all_na);
    RUN_TEST(test_null_arguments);
    RUN_TEST(test_wrong_company);
    RUN_TEST(test_wrong_format);
    RUN_TEST(test_too_short_lengths);
    RUN_TEST(test_longer_data_accepted);
    RUN_TEST(test_error_leaves_output_untouched);
    RUN_TEST(test_dew_point);
    RUN_TEST(test_dew_point_bad_input);
    return UNITY_END();
}
