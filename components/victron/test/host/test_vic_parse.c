#include <math.h>
#include <string.h>

#include "unity.h"
#include "vic_aes128.h"
#include "vic_parse.h"

void setUp(void) {}
void tearDown(void) {}

/* ---- helpers ------------------------------------------------------------ */

static int hexval(char c)
{
    return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10;
}

static size_t from_hex(const char *s, uint8_t *out)
{
    size_t n = strlen(s) / 2;
    for (size_t i = 0; i < n; i++) {
        out[i] = (uint8_t)(hexval(s[2 * i]) * 16 + hexval(s[2 * i + 1]));
    }
    return n;
}

/** Library advertisement (starts at the 0x10 prefix) -> full mfr data with company id. */
static size_t lib_adv(const char *hex, uint8_t *out)
{
    out[0] = 0xE1;
    out[1] = 0x02;
    return 2 + from_hex(hex, out + 2);
}

/** Build an advertisement from a plaintext record (synthetic / re-encrypted). */
static size_t make_adv(uint8_t rtype, uint16_t model, uint16_t iv, const uint8_t key[16],
                       const uint8_t *plain, size_t plen, uint8_t *out)
{
    out[0] = 0xE1; out[1] = 0x02; out[2] = 0x10; out[3] = 0x00;
    out[4] = (uint8_t)model; out[5] = (uint8_t)(model >> 8);
    out[6] = rtype;
    out[7] = (uint8_t)iv; out[8] = (uint8_t)(iv >> 8);
    out[9] = key[0];
    vic_aes128_ctr_victron(key, iv, plain, out + 10, plen);
    return 10 + plen;
}

/** LSB-first bit packer, mirrors the Victron record layout. */
typedef struct { uint8_t b[16]; unsigned pos; } packer_t;
static void put(packer_t *p, unsigned nbits, uint32_t v)
{
    for (unsigned i = 0; i < nbits; i++, p->pos++) {
        if ((v >> i) & 1u) p->b[p->pos >> 3] |= (uint8_t)(1u << (p->pos & 7));
    }
}
static void init_packer(packer_t *p)
{
    memset(p, 0, sizeof *p);
}
/* unused bits in the last byte are set, as the Victron doc says */
static void pad_ones(packer_t *p)
{
    while (p->pos < 128) put(p, 1, 1);
}

static const uint8_t KEY_A[16] = {0xaf, 0xf4, 0xd0, 0x99, 0x5b, 0x7d, 0x1e, 0x17,
                                  0x6c, 0x0c, 0x33, 0xec, 0xb9, 0xe7, 0x0d, 0xcd};
static const uint8_t KEY_B[16] = {0xc1, 0x29, 0xcf, 0x8f, 0x75, 0xc3, 0xfe, 0x5a,
                                  0x16, 0x55, 0xb4, 0x81, 0xe2, 0x05, 0xfb, 0x7d};

/* own check: the harness Unity build may not enable double asserts */
#define NEAR(e, a) TEST_ASSERT_TRUE_MESSAGE(fabs((e) - (a)) < 1e-9, "value mismatch: " #a)

/* ---- reference-library vectors ------------------------------------------- */

static void test_bmv_reference_advertisement(void)
{
    uint8_t adv[64];
    vic_record_t r;
    size_t n = lib_adv("100289a302b040af925d09a4d89aa0128bdef48c6298a9", adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));
    TEST_ASSERT_EQUAL(VIC_REC_BATTERY_MONITOR, r.type);
    TEST_ASSERT_EQUAL_HEX16(0xA389, r.model_id);
    TEST_ASSERT_EQUAL(VIC_AUX_NONE, r.u.bmv.aux_mode);
    NEAR(-50.0, r.u.bmv.consumed_ah);
    NEAR(0.0, r.u.bmv.current_a);
    NEAR(50.0, r.u.bmv.soc_pct);
    NEAR(12.53, r.u.bmv.voltage_v);
    TEST_ASSERT_TRUE(isnan(r.u.bmv.ttg_s));
    TEST_ASSERT_EQUAL_HEX16(0, r.u.bmv.alarm);
    TEST_ASSERT_TRUE(isnan(r.u.bmv.starter_v));
    TEST_ASSERT_TRUE(isnan(r.u.bmv.midpoint_v));
    TEST_ASSERT_TRUE(isnan(r.u.bmv.temperature_k));
}

static void test_charger_reference_advertisement(void)
{
    uint8_t adv[64];
    vic_record_t r;
    size_t n = lib_adv("100030a308f926c1b5170a0d2280335bf12d5ed083", adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_B, &r));
    TEST_ASSERT_EQUAL(VIC_REC_AC_CHARGER, r.type);
    TEST_ASSERT_EQUAL_HEX16(0xA330, r.model_id);
    TEST_ASSERT_EQUAL(VIC_STATE_STORAGE, r.u.charger.state);
    TEST_ASSERT_EQUAL(0, r.u.charger.error);
    NEAR(13.49, r.u.charger.batt_v[0]);
    NEAR(0.4, r.u.charger.batt_a[0]);
    TEST_ASSERT_TRUE(isnan(r.u.charger.batt_v[1]));
    TEST_ASSERT_TRUE(isnan(r.u.charger.batt_a[1]));
    TEST_ASSERT_TRUE(isnan(r.u.charger.batt_a[2]));
    TEST_ASSERT_TRUE(isnan(r.u.charger.ac_a));
    NEAR(21.0 + 273.15, r.u.charger.temperature_k);
}

/* Library "decrypted" vectors, re-encrypted with our CTR so the full path runs. */
static void test_bmv_reference_decrypted_payloads(void)
{
    uint8_t plain[16], adv[64];
    vic_record_t r;
    size_t n;

    from_hex("ffffe50400000000030000f40140df03", plain);
    n = make_adv(0x02, 0xA389, 0x1234, KEY_A, plain, 16, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));
    NEAR(12.53, r.u.bmv.voltage_v);
    NEAR(50.0, r.u.bmv.soc_pct);
    TEST_ASSERT_EQUAL_HEX16(0x1234, r.iv);

    from_hex("ffffe6040000feff010000000080fe0c", plain); /* aux = midpoint */
    n = make_adv(0x02, 0xA389, 1, KEY_A, plain, 16, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));
    TEST_ASSERT_EQUAL(VIC_AUX_MIDPOINT_VOLTAGE, r.u.bmv.aux_mode);
    NEAR(655.34, r.u.bmv.midpoint_v);

    from_hex("ffffe6040000feff000000000080feac", plain); /* aux = starter, signed */
    n = make_adv(0x02, 0xA389, 2, KEY_A, plain, 16, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));
    TEST_ASSERT_EQUAL(VIC_AUX_STARTER_VOLTAGE, r.u.bmv.aux_mode);
    NEAR(-0.02, r.u.bmv.starter_v);
    TEST_ASSERT_TRUE(isnan(r.u.bmv.midpoint_v));

    from_hex("ffffe6040000ffff020000000080fede", plain); /* aux = temperature */
    n = make_adv(0x02, 0xA389, 3, KEY_A, plain, 16, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));
    TEST_ASSERT_EQUAL(VIC_AUX_TEMPERATURE, r.u.bmv.aux_mode);
    NEAR(655.35, r.u.bmv.temperature_k);
}

static void test_charger_reference_decrypted_payload(void)
{
    uint8_t plain[16], adv[64];
    vic_record_t r;
    size_t n;
    from_hex("060046a500ffffffffffffbdffeb3d1f", plain);
    n = make_adv(0x08, 0xA330, 7, KEY_B, plain, 16, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_B, &r));
    TEST_ASSERT_EQUAL(VIC_STATE_STORAGE, r.u.charger.state);
    NEAR(13.5, r.u.charger.batt_v[0]);
    NEAR(0.5, r.u.charger.batt_a[0]);
    TEST_ASSERT_TRUE(isnan(r.u.charger.batt_a[1]));
    NEAR(21.0 + 273.15, r.u.charger.temperature_k);
}

/* ---- synthetic records ----------------------------------------------------- */

static void test_bmv_negative_current_and_fields(void)
{
    uint8_t adv[64];
    vic_record_t r;
    packer_t p;
    size_t n;
    init_packer(&p);
    put(&p, 16, 90);                       /* TTG 90 min */
    put(&p, 16, 1318);                     /* 13.18 V */
    put(&p, 16, VIC_ALARM_LOW_STARTER | VIC_ALARM_LOW_SOC);
    put(&p, 16, 1245);                     /* aux 12.45 V */
    put(&p, 2, 0);                         /* starter voltage */
    put(&p, 22, (uint32_t)(-12345) & 0x3FFFFF); /* -12.345 A */
    put(&p, 20, 1234);                     /* consumed 123.4 Ah */
    put(&p, 10, 873);                      /* 87.3 % */
    pad_ones(&p);
    n = make_adv(0x02, 0xA389, 0xABCD, KEY_A, p.b, 16, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));
    NEAR(5400.0, r.u.bmv.ttg_s);
    NEAR(13.18, r.u.bmv.voltage_v);
    NEAR(-12.345, r.u.bmv.current_a);
    NEAR(-123.4, r.u.bmv.consumed_ah);
    NEAR(87.3, r.u.bmv.soc_pct);
    NEAR(12.45, r.u.bmv.starter_v);
    TEST_ASSERT_EQUAL_HEX16(VIC_ALARM_LOW_STARTER | VIC_ALARM_LOW_SOC, r.u.bmv.alarm);
}

static void test_bmv_extremes_and_not_available(void)
{
    uint8_t adv[64];
    vic_record_t r;
    packer_t p;
    size_t n;

    init_packer(&p);
    put(&p, 16, 0xFFFF);
    put(&p, 16, 0x7FFF);
    put(&p, 16, 0);
    put(&p, 16, 0);
    put(&p, 2, 3);
    put(&p, 22, 0x3FFFFF);
    put(&p, 20, 0xFFFFF);
    put(&p, 10, 0x3FF);
    pad_ones(&p);
    n = make_adv(0x02, 0xA389, 5, KEY_A, p.b, 16, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));
    TEST_ASSERT_TRUE(isnan(r.u.bmv.ttg_s));
    TEST_ASSERT_TRUE(isnan(r.u.bmv.voltage_v));
    TEST_ASSERT_TRUE(isnan(r.u.bmv.current_a));
    TEST_ASSERT_TRUE(isnan(r.u.bmv.consumed_ah));
    TEST_ASSERT_TRUE(isnan(r.u.bmv.soc_pct));

    /* most negative current, -2097.152 A; and +1.000 A */
    init_packer(&p);
    put(&p, 16, 0); put(&p, 16, 1200); put(&p, 16, 0); put(&p, 16, 0); put(&p, 2, 3);
    put(&p, 22, 0x200000);
    put(&p, 20, 0); put(&p, 10, 1000);
    pad_ones(&p);
    n = make_adv(0x02, 0xA389, 6, KEY_A, p.b, 16, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));
    NEAR(-2097.152, r.u.bmv.current_a);
    NEAR(100.0, r.u.bmv.soc_pct);
    NEAR(0.0, r.u.bmv.consumed_ah);
}

static void test_orion_xs_synthetic(void)
{
    /* No real Orion XS advertisement exists in the reference sources: this is a
     * synthetic record packed per the reverse-engineered 0x0F layout. */
    uint8_t adv[64];
    vic_record_t r;
    packer_t p;
    size_t n;
    init_packer(&p);
    put(&p, 8, VIC_STATE_BULK);
    put(&p, 8, 0);
    put(&p, 16, 1432);   /* out 14.32 V */
    put(&p, 16, 421);    /* out 42.1 A */
    put(&p, 16, 1385);   /* in 13.85 V */
    put(&p, 16, 489);    /* in 48.9 A */
    put(&p, 32, 0);
    n = make_adv(0x0F, 0xA3F0, 0x0101, KEY_A, p.b, 14, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));
    TEST_ASSERT_EQUAL(VIC_REC_ORION_XS, r.type);
    TEST_ASSERT_EQUAL(VIC_STATE_BULK, r.u.orion.state);
    TEST_ASSERT_EQUAL(0, r.u.orion.error);
    NEAR(14.32, r.u.orion.output_v);
    NEAR(42.1, r.u.orion.output_a);
    NEAR(13.85, r.u.orion.input_v);
    NEAR(48.9, r.u.orion.input_a);
    TEST_ASSERT_EQUAL_HEX32(0, r.u.orion.off_reason);
    TEST_ASSERT_TRUE(vic_state_is_charging(r.u.orion.state));

    /* engine stopped: off, engine shutdown detection, outputs n/a */
    init_packer(&p);
    put(&p, 8, VIC_STATE_OFF);
    put(&p, 8, 0);
    put(&p, 16, 0xFFFF); put(&p, 16, 0xFFFF);
    put(&p, 16, 1315);   put(&p, 16, 0xFFFF);
    put(&p, 32, VIC_OFF_ENGINE_SHUTDOWN);
    n = make_adv(0x0F, 0xA3F0, 0x0102, KEY_A, p.b, 14, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));
    TEST_ASSERT_FALSE(vic_state_is_charging(r.u.orion.state));
    TEST_ASSERT_TRUE(isnan(r.u.orion.output_v));
    TEST_ASSERT_TRUE(isnan(r.u.orion.output_a));
    TEST_ASSERT_TRUE(isnan(r.u.orion.input_a));
    NEAR(13.15, r.u.orion.input_v);
    TEST_ASSERT_EQUAL_HEX32(VIC_OFF_ENGINE_SHUTDOWN, r.u.orion.off_reason);
}

static void test_charger_synthetic_all_outputs(void)
{
    uint8_t adv[64];
    vic_record_t r;
    packer_t p;
    size_t n;
    init_packer(&p);
    put(&p, 8, VIC_STATE_BULK); put(&p, 8, 0);
    put(&p, 13, 1440); put(&p, 11, 255);     /* 14.40 V 25.5 A */
    put(&p, 13, 1000); put(&p, 11, 10);
    put(&p, 13, 0x1FFF); put(&p, 11, 0x7FF);
    put(&p, 7, 0);                            /* -40 C */
    put(&p, 9, 33);                           /* 3.3 A */
    pad_ones(&p);
    n = make_adv(0x08, 0xA330, 9, KEY_B, p.b, 16, adv);
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_B, &r));
    NEAR(14.40, r.u.charger.batt_v[0]);
    NEAR(25.5, r.u.charger.batt_a[0]);
    NEAR(10.0, r.u.charger.batt_v[1]);
    NEAR(1.0, r.u.charger.batt_a[1]);
    TEST_ASSERT_TRUE(isnan(r.u.charger.batt_v[2]));
    NEAR(-40.0 + 273.15, r.u.charger.temperature_k);
    NEAR(3.3, r.u.charger.ac_a);
}

/* ---- error handling ------------------------------------------------------------ */

static void test_wrong_key_is_state_error(void)
{
    uint8_t adv[64], bad[16];
    vic_record_t r;
    size_t n = lib_adv("100289a302b040af925d09a4d89aa0128bdef48c6298a9", adv);
    memcpy(bad, KEY_A, 16);
    bad[0] ^= 0x01;
    TEST_ASSERT_EQUAL(ND_ERR_STATE, vic_parse_adv(adv, n, bad, &r));
    /* the library's own key-mismatch vector, all-0xFF key */
    {
        uint8_t ff[16];
        memset(ff, 0xFF, 16);
        n = lib_adv("100289a302bb01af129087600b9b97bc2c32867c8238da", adv);
        TEST_ASSERT_EQUAL(ND_ERR_STATE, vic_parse_adv(adv, n, ff, &r));
    }
}

static void test_format_errors(void)
{
    uint8_t adv[64];
    vic_record_t r;
    size_t n = lib_adv("100289a302b040af925d09a4d89aa0128bdef48c6298a9", adv);

    adv[0] = 0x4C; adv[1] = 0x00; /* Apple */
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, vic_parse_adv(adv, n, KEY_A, &r));
    adv[0] = 0xE1; adv[1] = 0x02;

    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, vic_parse_adv(adv, 0, KEY_A, &r));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, vic_parse_adv(adv, 9, KEY_A, &r));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, vic_parse_adv(adv, 10, KEY_A, &r));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, vic_parse_adv(adv, n - 1, KEY_A, &r)); /* 14 payload bytes, needs 15 */
    TEST_ASSERT_EQUAL(ND_OK, vic_parse_adv(adv, n, KEY_A, &r));

    adv[2] = 0x11; /* not a product advertisement */
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, vic_parse_adv(adv, n, KEY_A, &r));
    adv[2] = 0x10;

    adv[6] = 0x01; /* solar charger: unsupported */
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, vic_parse_adv(adv, n, KEY_A, &r));
    adv[6] = 0x02;

    TEST_ASSERT_EQUAL(ND_ERR_ARG, vic_parse_adv(NULL, n, KEY_A, &r));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, vic_parse_adv(adv, n, NULL, &r));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, vic_parse_adv(adv, n, KEY_A, NULL));

    /* DC/DC converter (0x04) from the reference library: unsupported here */
    n = lib_adv("1000c0a304121d64ca8d442b90bbdf6a8cba", adv);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, vic_parse_adv(adv, n, KEY_A, &r));
}

/* ---- tables ----------------------------------------------------------------------- */

static void test_tables(void)
{
    char buf[128];
    TEST_ASSERT_TRUE(vic_state_is_charging(VIC_STATE_BULK));
    TEST_ASSERT_TRUE(vic_state_is_charging(VIC_STATE_ABSORPTION));
    TEST_ASSERT_TRUE(vic_state_is_charging(VIC_STATE_FLOAT));
    TEST_ASSERT_TRUE(vic_state_is_charging(VIC_STATE_STORAGE));
    TEST_ASSERT_FALSE(vic_state_is_charging(VIC_STATE_OFF));
    TEST_ASSERT_FALSE(vic_state_is_charging(VIC_STATE_FAULT));
    TEST_ASSERT_FALSE(vic_state_is_charging(VIC_U8_NA));
    TEST_ASSERT_EQUAL_STRING("Bulk", vic_state_name(3));
    TEST_ASSERT_EQUAL_STRING("Unknown", vic_state_name(100));
    TEST_ASSERT_EQUAL_STRING("No error", vic_charger_error_name(0));
    TEST_ASSERT_EQUAL_STRING("Battery temperature too high", vic_charger_error_name(1));
    TEST_ASSERT_EQUAL_STRING("Unknown error", vic_charger_error_name(250));
    TEST_ASSERT_EQUAL_STRING("Engine shutdown detection", vic_off_reason_bit_name(VIC_OFF_ENGINE_SHUTDOWN));
    TEST_ASSERT_NULL(vic_off_reason_bit_name(0x3));
    vic_off_reason_describe(0, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("None", buf);
    vic_off_reason_describe(VIC_OFF_NO_INPUT_POWER | VIC_OFF_ENGINE_SHUTDOWN, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("No input power, Engine shutdown detection", buf);
    vic_off_reason_describe(0x80000000u, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("0x80000000", buf);
    vic_off_reason_describe(VIC_OFF_NO_INPUT_POWER | VIC_OFF_BMS, buf, 8); /* truncation */
    TEST_ASSERT_EQUAL(7, strlen(buf));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_bmv_reference_advertisement);
    RUN_TEST(test_charger_reference_advertisement);
    RUN_TEST(test_bmv_reference_decrypted_payloads);
    RUN_TEST(test_charger_reference_decrypted_payload);
    RUN_TEST(test_bmv_negative_current_and_fields);
    RUN_TEST(test_bmv_extremes_and_not_available);
    RUN_TEST(test_orion_xs_synthetic);
    RUN_TEST(test_charger_synthetic_all_outputs);
    RUN_TEST(test_wrong_key_is_state_error);
    RUN_TEST(test_format_errors);
    RUN_TEST(test_tables);
    return UNITY_END();
}
