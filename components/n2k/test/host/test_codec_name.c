/* NAME decode/encode, 60928 / 59904 / 126996, manufacturer table. */
#include "unity.h"
#include "n2k_name.h"
#include "n2k_test_util.h"

void setUp(void) {}
void tearDown(void) {}

static void test_name_decode_real_raymarine(void)
{
    /* canboat candumpSample3: 18EEFFCC#1fee72e7359650c0 (Raymarine, device class 40) */
    const uint8_t b[8] = { 0x1f, 0xee, 0x72, 0xe7, 0x35, 0x96, 0x50, 0xc0 };
    uint64_t raw = n2k_name_from_bytes(b);
    n2k_name_t n = n2k_name_decode(raw);
    TEST_ASSERT_EQUAL_UINT32(1240607, n.unique_number);
    TEST_ASSERT_EQUAL_UINT16(1851, n.manufacturer_code);
    TEST_ASSERT_EQUAL_UINT8(6 * 8 + 5, n.device_instance);    /* upper 6, lower 5 */
    TEST_ASSERT_EQUAL_UINT8(150, n.device_function);
    TEST_ASSERT_EQUAL_UINT8(40, n.device_class);
    TEST_ASSERT_EQUAL_UINT8(0, n.system_instance);
    TEST_ASSERT_EQUAL_UINT8(4, n.industry_group);
    TEST_ASSERT_TRUE(n.arbitrary_address);
    TEST_ASSERT_EQUAL_UINT64(raw, n.raw);
    TEST_ASSERT_EQUAL_STRING("Raymarine", n2k_manufacturer_name(n.manufacturer_code));
}

static void test_name_decode_second_real_device(void)
{
    /* 18EEFF00#9de06fe71c96a0c0: unique 1040541, Raymarine, class 80 */
    const uint8_t b[8] = { 0x9d, 0xe0, 0x6f, 0xe7, 0x1c, 0x96, 0xa0, 0xc0 };
    n2k_name_t n = n2k_name_decode(n2k_name_from_bytes(b));
    TEST_ASSERT_EQUAL_UINT32(1040541, n.unique_number);
    TEST_ASSERT_EQUAL_UINT16(1851, n.manufacturer_code);
    TEST_ASSERT_EQUAL_UINT8(3 * 8 + 4, n.device_instance);
    TEST_ASSERT_EQUAL_UINT8(150, n.device_function);
    TEST_ASSERT_EQUAL_UINT8(80, n.device_class);
}

static void test_name_roundtrip(void)
{
    const uint64_t samples[] = { 0xC0509635E772EE1FULL, 0, ~(uint64_t)0, 0xC0A0961CE76FE09DULL,
                                 0x8123456789ABCDEFULL };
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        n2k_name_t n = n2k_name_decode(samples[i]);
        TEST_ASSERT_EQUAL_UINT64(samples[i], n2k_name_encode(&n));
    }
}

static void test_name_encode_from_fields(void)
{
    /* our own display: marine, device class 120 Display, function 130, address-capable */
    n2k_name_t n;
    memset(&n, 0, sizeof(n));
    n.unique_number     = 0x1ABCDE;
    n.manufacturer_code = 2000;
    n.device_instance   = 0xA5;          /* lower 5, upper 20 */
    n.device_function   = 130;
    n.device_class      = 120;
    n.system_instance   = 3;
    n.industry_group    = N2K_INDUSTRY_MARINE;
    n.arbitrary_address = true;
    uint64_t raw = n2k_name_encode(&n);

    TEST_ASSERT_EQUAL_UINT32(0x1ABCDE, (uint32_t)(raw & 0x1FFFFF));
    TEST_ASSERT_EQUAL_UINT32(2000, (uint32_t)((raw >> 21) & 0x7FF));
    TEST_ASSERT_EQUAL_UINT32(5, (uint32_t)((raw >> 32) & 7));
    TEST_ASSERT_EQUAL_UINT32(20, (uint32_t)((raw >> 35) & 0x1F));
    TEST_ASSERT_EQUAL_UINT32(130, (uint32_t)((raw >> 40) & 0xFF));
    TEST_ASSERT_EQUAL_UINT32(120, (uint32_t)((raw >> 49) & 0x7F));
    TEST_ASSERT_EQUAL_UINT32(3, (uint32_t)((raw >> 56) & 0xF));
    TEST_ASSERT_EQUAL_UINT32(4, (uint32_t)((raw >> 60) & 7));
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)(raw >> 63));

    n2k_name_t d = n2k_name_decode(raw);
    TEST_ASSERT_EQUAL_UINT32(n.unique_number, d.unique_number);
    TEST_ASSERT_EQUAL_UINT16(n.manufacturer_code, d.manufacturer_code);
    TEST_ASSERT_EQUAL_UINT8(n.device_instance, d.device_instance);
    TEST_ASSERT_EQUAL_UINT8(n.device_function, d.device_function);
    TEST_ASSERT_EQUAL_UINT8(n.device_class, d.device_class);
    TEST_ASSERT_EQUAL_UINT8(n.system_instance, d.system_instance);
    TEST_ASSERT_EQUAL_UINT8(n.industry_group, d.industry_group);
    TEST_ASSERT_TRUE(d.arbitrary_address);

    uint8_t b[8], b2[8];
    n2k_name_to_bytes(raw, b);
    TEST_ASSERT_EQUAL_UINT64(raw, n2k_name_from_bytes(b));
    n2k_name_to_bytes(0x0102030405060708ULL, b2);
    TEST_ASSERT_EQUAL_UINT8(0x08, b2[0]);
    TEST_ASSERT_EQUAL_UINT8(0x01, b2[7]);
}

static void test_name_field_masking(void)
{
    n2k_name_t n;
    memset(&n, 0, sizeof(n));
    n.unique_number     = 0xFFFFFFFF;   /* too wide: must not leak into the manufacturer field */
    n.manufacturer_code = 0;
    uint64_t raw = n2k_name_encode(&n);
    TEST_ASSERT_EQUAL_UINT64(0x1FFFFFULL, raw);
}

static void test_manufacturer_codes_from_canboat(void)
{
    /* codes verified against canboat 9.2.0 MANUFACTURER_CODE */
    TEST_ASSERT_EQUAL_UINT16(229, N2K_MFR_GARMIN);
    TEST_ASSERT_EQUAL_STRING("Garmin", n2k_manufacturer_name(229));
    TEST_ASSERT_EQUAL_STRING("Raymarine", n2k_manufacturer_name(1851));
    TEST_ASSERT_EQUAL_STRING("Navico", n2k_manufacturer_name(275));
    TEST_ASSERT_EQUAL_STRING("Victron Energy", n2k_manufacturer_name(358));
    TEST_ASSERT_EQUAL_STRING("Actisense", n2k_manufacturer_name(273));
    TEST_ASSERT_EQUAL_STRING("Orca Technologies", n2k_manufacturer_name(1151));
    TEST_ASSERT_EQUAL_STRING("Airmar", n2k_manufacturer_name(135));
    TEST_ASSERT_EQUAL_STRING("Lowrance", n2k_manufacturer_name(140));
    TEST_ASSERT_EQUAL_STRING("Simrad", n2k_manufacturer_name(1857));
    TEST_ASSERT_EQUAL_STRING("Furuno", n2k_manufacturer_name(1855));
    TEST_ASSERT_EQUAL_UINT16(N2K_MFR_NAVICO, 275);
    TEST_ASSERT_EQUAL_UINT16(N2K_MFR_VICTRON, 358);
    TEST_ASSERT_EQUAL_UINT16(N2K_MFR_ACTISENSE, 273);
    TEST_ASSERT_EQUAL_UINT16(N2K_MFR_ORCA, 1151);
    TEST_ASSERT_EQUAL_UINT16(N2K_MFR_RAYMARINE, 1851);
}

static void test_manufacturer_lookup_edges(void)
{
    TEST_ASSERT_NULL(n2k_manufacturer_name(0));
    TEST_ASSERT_NULL(n2k_manufacturer_name(2047));
    TEST_ASSERT_NULL(n2k_manufacturer_name(1));
    TEST_ASSERT_EQUAL_STRING("Unknown", n2k_manufacturer_name_or_unknown(0));
    TEST_ASSERT_EQUAL_STRING("Garmin", n2k_manufacturer_name_or_unknown(229));
    /* first and last table entries (binary search ends) */
    TEST_ASSERT_NOT_NULL(n2k_manufacturer_name(69));
    int found = 0;
    for (unsigned c = 0; c < 2048; c++) {
        if (n2k_manufacturer_name((uint16_t)c)) {
            found++;
        }
    }
    TEST_ASSERT_TRUE(found > 250);   /* the whole canboat table is reachable */
}

static void test_decode_60928_and_59904_from_frames(void)
{
    n2k_msg_t m;
    n2k_decoded_t d;
    const uint8_t claim[8] = { 0x1f, 0xee, 0x72, 0xe7, 0x35, 0x96, 0x50, 0xc0 };
    m = make_msg(60928, 0xCC, claim, 8);
    TEST_ASSERT_EQUAL(ND_OK, n2k_decode(&m, &d));
    TEST_ASSERT_EQUAL(N2K_K_ADDRESS_CLAIM, d.kind);
    TEST_ASSERT_EQUAL_UINT16(1851, d.u.address_claim.name.manufacturer_code);
    TEST_ASSERT_EQUAL_UINT8(40, d.u.address_claim.name.device_class);

    /* real frame 18EACCAC#00ee00: request for PGN 60928 */
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_59904, S_59904_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_ISO_REQUEST, d.kind);
    TEST_ASSERT_EQUAL_UINT32(60928, d.u.iso_request.requested_pgn);
    TEST_ASSERT_EQUAL_UINT8(0xCC, m.id.dest);
    TEST_ASSERT_EQUAL_UINT8(0xAC, m.id.source);

    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_60928, S_60928_N, &d, &m));
    TEST_ASSERT_EQUAL_UINT32(1240607, d.u.address_claim.name.unique_number);

    /* short payloads */
    m = make_msg(60928, 1, claim, 7);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
    m = make_msg(59904, 1, claim, 2);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

static void test_product_info_real_garmin_and_airmar(void)
{
    n2k_decoded_t d;
    n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_126996_GARMIN, S_126996_GARMIN_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_PRODUCT_INFO, d.kind);
    const n2k_product_info_t *p = &d.u.product_info;
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1.21, p->n2k_version);
    TEST_ASSERT_TRUE(p->product_code_valid);
    TEST_ASSERT_EQUAL_UINT16(17032, p->product_code);
    TEST_ASSERT_EQUAL_STRING("GPS17x-NMEA2000", p->model_id);
    TEST_ASSERT_EQUAL_STRING("2.80", p->software_version);
    TEST_ASSERT_EQUAL_STRING("1.00", p->model_version);
    TEST_ASSERT_EQUAL_STRING("3618530034", p->serial);
    TEST_ASSERT_EQUAL_UINT8(1, p->certification_level);
    TEST_ASSERT_EQUAL_UINT8(3, p->load_equivalency);

    /* Airmar DST200: space padded model, 0xFF padded other strings */
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_126996_AIRMAR, S_126996_AIRMAR_N, &d, &m));
    p = &d.u.product_info;
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1.3, p->n2k_version);
    TEST_ASSERT_EQUAL_UINT16(14367, p->product_code);
    TEST_ASSERT_EQUAL_STRING("DST200", p->model_id);
    TEST_ASSERT_EQUAL_STRING("1.004,1.022", p->software_version);
    TEST_ASSERT_EQUAL_STRING("44-127-1-03,HW9,OEM0", p->model_version);
    TEST_ASSERT_EQUAL_STRING("2482191", p->serial);
    TEST_ASSERT_EQUAL_UINT8(4, p->load_equivalency);
}

static void test_product_info_not_available_and_truncated(void)
{
    uint8_t pl[134];
    n2k_decoded_t d;
    memset(pl, 0xFF, sizeof(pl));
    n2k_msg_t m = make_msg(126996, 5, pl, sizeof(pl));
    TEST_ASSERT_EQUAL(ND_OK, n2k_decode(&m, &d));
    ASSERT_NAN(d.u.product_info.n2k_version);
    TEST_ASSERT_FALSE(d.u.product_info.product_code_valid);
    TEST_ASSERT_EQUAL_STRING("", d.u.product_info.model_id);
    TEST_ASSERT_EQUAL_STRING("", d.u.product_info.serial);

    /* a device that sends only the first 40 bytes: later strings are empty */
    memset(pl, 0, sizeof(pl));
    put_bits(pl, 0, 16, 1300);
    put_bits(pl, 16, 16, 1234);
    put_str(pl, 4, 32, "ABC", 0);
    m = make_msg(126996, 5, pl, 40);
    TEST_ASSERT_EQUAL(ND_OK, n2k_decode(&m, &d));
    TEST_ASSERT_EQUAL_STRING("ABC", d.u.product_info.model_id);
    TEST_ASSERT_EQUAL_STRING("", d.u.product_info.serial);
    TEST_ASSERT_EQUAL_UINT8(255, d.u.product_info.certification_level);
    m = make_msg(126996, 5, pl, 3);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_name_decode_real_raymarine);
    RUN_TEST(test_name_decode_second_real_device);
    RUN_TEST(test_name_roundtrip);
    RUN_TEST(test_name_encode_from_fields);
    RUN_TEST(test_name_field_masking);
    RUN_TEST(test_manufacturer_codes_from_canboat);
    RUN_TEST(test_manufacturer_lookup_edges);
    RUN_TEST(test_decode_60928_and_59904_from_frames);
    RUN_TEST(test_product_info_real_garmin_and_airmar);
    RUN_TEST(test_product_info_not_available_and_truncated);
    return UNITY_END();
}
