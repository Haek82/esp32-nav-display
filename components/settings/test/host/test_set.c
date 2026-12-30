#include "unity.h"
#include "set.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static set_ram_t     ram;
static set_backend_t be;

void setUp(void)
{
    set_init();
    set_ram_backend_init(&ram, &be);
    set_set_backend(&be);
}
void tearDown(void) {}

/* ---- Table sanity ---------------------------------------------------------------- */
void test_table_keys_and_ranges(void)
{
    for (int i = 0; i < (int)SET_COUNT; i++) {
        const set_def_t *d = set_def((set_id_t)i);
        TEST_ASSERT_NOT_NULL(d);
        TEST_ASSERT_NOT_NULL(d->key);
        TEST_ASSERT_TRUE_MESSAGE(strlen(d->key) >= 1 && strlen(d->key) <= SET_KEY_MAX, d->key);
        TEST_ASSERT_EQUAL_INT_MESSAGE(i, set_id_from_key(d->key), d->key);   /* unique */
        if (d->type == SET_T_STRING) {
            TEST_ASSERT_TRUE_MESSAGE(d->len <= SET_STR_MAX && strlen(d->def_str) <= d->len, d->key);
        } else if (d->type == SET_T_BLOB) {
            TEST_ASSERT_TRUE_MESSAGE(d->len >= 1 && d->len <= SET_BLOB_MAX, d->key);
        } else {
            TEST_ASSERT_TRUE_MESSAGE(d->min <= d->max, d->key);
            TEST_ASSERT_TRUE_MESSAGE(d->def >= d->min && d->def <= d->max, d->key);
        }
    }
    TEST_ASSERT_NULL(set_def(SET_COUNT));
    TEST_ASSERT_EQUAL_INT(SET_COUNT, set_id_from_key("nonsense"));
    TEST_ASSERT_TRUE(SET_COUNT > 150);
}

void test_secrets_are_keys_and_router_credentials(void)
{
    int n = 0;
    for (int i = 0; i < (int)SET_COUNT; i++) {
        if (set_def((set_id_t)i)->secret) {
            n++;
            TEST_ASSERT_EQUAL_INT(SET_BLOB_MAX, set_def((set_id_t)i)->len);
        }
    }
    TEST_ASSERT_EQUAL_INT(3 + 6, n);      /* 3 Victron keys + router SSID (2) and password (4) blobs */
    for (int s = 0; s < SET_VIC_SLOTS; s++) {
        TEST_ASSERT_TRUE(set_def(set_vic_key_id((set_vic_slot_t)s))->secret);
        TEST_ASSERT_FALSE(set_def(set_vic_mac_id((set_vic_slot_t)s))->secret);
        TEST_ASSERT_EQUAL_INT(6, set_def(set_vic_mac_id((set_vic_slot_t)s))->len);
    }
}

/* ---- Defaults match the SPEC ---------------------------------------------------- */
void test_defaults_match_spec(void)
{
    TEST_ASSERT_EQUAL_DOUBLE(2.5, set_get_f(SET_DEPTH_SHALLOW));          /* F-DEP-2 */
    TEST_ASSERT_EQUAL_DOUBLE(0.3, set_get_f(SET_DEPTH_HYST));
    TEST_ASSERT_EQUAL_DOUBLE(0.0, set_get_f(SET_BOAT_LEEWAY_K));          /* 6.2 */
    TEST_ASSERT_FALSE(set_get_b(SET_BOAT_HDG_GNSS));                      /* F-HDG-4 */
    TEST_ASSERT_EQUAL_INT(SET_TW_OWN, set_get_i(SET_BOAT_TW_SOURCE));     /* F-WIND-2a */
    TEST_ASSERT_TRUE(set_get_b(SET_BOAT_EP_CURRENT));                     /* 6.3 */
    TEST_ASSERT_FALSE(set_get_b(SET_BOAT_WIND_HEEL));                     /* F-WIND-3 */
    TEST_ASSERT_FALSE(set_get_b(SET_BOAT_DEV_ENABLE));
    for (int i = 0; i < 8; i++) {
        TEST_ASSERT_EQUAL_DOUBLE(0.0, set_get_f((set_id_t)(SET_BOAT_DEV0 + i)));
    }

    /* 6.4 */
    TEST_ASSERT_EQUAL_DOUBLE(3.0, set_get_f(SET_G1_SUSP_S));
    TEST_ASSERT_EQUAL_DOUBLE(10.0, set_get_f(SET_G1_REJ_S));
    TEST_ASSERT_EQUAL_INT(5, set_get_i(SET_G2_SATS_SUSP));
    TEST_ASSERT_EQUAL_DOUBLE(4.0, set_get_f(SET_G2_HDOP_SUSP));
    TEST_ASSERT_EQUAL_INT(4, set_get_i(SET_G2_SATS_REJ));
    TEST_ASSERT_EQUAL_DOUBLE(50.0, set_get_f(SET_G3_SUSP_M));
    TEST_ASSERT_EQUAL_DOUBLE(3.0, set_get_f(SET_G3_SUSP_K));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.3 * 1852.0, set_get_f(SET_G3_REJ_M));
    TEST_ASSERT_EQUAL_DOUBLE(5.0, set_get_f(SET_G3_REJ_K));
    TEST_ASSERT_EQUAL_DOUBLE(15.0, set_get_f(SET_G3_REJ_S));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 20.0 * 1852.0 / 3600.0, set_get_f(SET_G4_SUSP));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 40.0 * 1852.0 / 3600.0, set_get_f(SET_G4_REJ));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2.0 * 1852.0 / 3600.0, set_get_f(SET_G5_SUSP));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 5.0 * 1852.0 / 3600.0, set_get_f(SET_G5_REJ));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 30.0 * ND_PI / 180.0, set_get_f(SET_G6_SUSP));
    TEST_ASSERT_EQUAL_DOUBLE(2.0, set_get_f(SET_G7_SUSP_S));
    TEST_ASSERT_EQUAL_DOUBLE(60.0, set_get_f(SET_G7_REJ_S));
    TEST_ASSERT_EQUAL_DOUBLE(100.0, set_get_f(SET_G8_SUSP_M));
    TEST_ASSERT_EQUAL_DOUBLE(500.0, set_get_f(SET_G8_REJ_M));
    TEST_ASSERT_EQUAL_DOUBLE(100.0, set_get_f(SET_G9_SUSP_M));
    TEST_ASSERT_EQUAL_DOUBLE(45.0, set_get_f(SET_G10_SNR_MIN));
    TEST_ASSERT_EQUAL_DOUBLE(30.0, set_get_f(SET_G11_SUSP_S));
    TEST_ASSERT_EQUAL_DOUBLE(60.0, set_get_f(SET_G11_REJ_S));

    /* 6.5 */
    TEST_ASSERT_EQUAL_DOUBLE(10.0, set_get_f(SET_EP_R_FIX));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.1 * 1852.0, set_get_f(SET_EP_R_FIX_MANUAL));
    TEST_ASSERT_EQUAL_DOUBLE(0.04, set_get_f(SET_EP_A));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.25 * 1852.0 / 3600.0, set_get_f(SET_EP_B));

    /* 7 */
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.5 * 1852.0, set_get_f(SET_AIS_DNG_CPA));
    TEST_ASSERT_EQUAL_DOUBLE(720.0, set_get_f(SET_AIS_DNG_TCPA));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1852.0, set_get_f(SET_AIS_WRN_CPA));
    TEST_ASSERT_EQUAL_DOUBLE(1200.0, set_get_f(SET_AIS_WRN_TCPA));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.25 * 1852.0, set_get_f(SET_AIS_PRX_RANGE));
    TEST_ASSERT_EQUAL_DOUBLE(180.0, set_get_f(SET_AIS_LOST_A_S));
    TEST_ASSERT_EQUAL_DOUBLE(360.0, set_get_f(SET_AIS_LOST_B_S));
    TEST_ASSERT_EQUAL_DOUBLE(600.0, set_get_f(SET_AIS_LOST_ATON_S));

    /* 8, F-VIC-8, F-VIC-9 */
    TEST_ASSERT_EQUAL_DOUBLE(0.20, set_get_f(SET_BAT_SOC_LOW));
    TEST_ASSERT_EQUAL_DOUBLE(12.8, set_get_f(SET_BAT_V_LOW));
    TEST_ASSERT_EQUAL_DOUBLE(14.6, set_get_f(SET_BAT_V_HIGH));
    TEST_ASSERT_EQUAL_DOUBLE(12.2, set_get_f(SET_STARTER_V_LOW));
    TEST_ASSERT_EQUAL_DOUBLE(100.0, set_get_f(SET_ENG_SVC_HOURS));
    TEST_ASSERT_EQUAL_DOUBLE(10.0, set_get_f(SET_ENG_ON_S));
    TEST_ASSERT_EQUAL_DOUBLE(30.0, set_get_f(SET_ENG_OFF_S));

    /* 11, 10, 4.1 */
    TEST_ASSERT_EQUAL_INT(SET_THEME_DAY, set_get_i(SET_DISP_THEME));
    TEST_ASSERT_TRUE(set_get_f(SET_BRIGHT_NIGHT) <= 0.10);
    TEST_ASSERT_EQUAL_INT(SET_SPEED_KN, set_get_i(SET_UNIT_SPEED));
    TEST_ASSERT_EQUAL_INT(SET_COORD_DDM, set_get_i(SET_COORD_FORMAT));
    char tz[40];
    TEST_ASSERT_EQUAL_INT(ND_OK, set_get_str(SET_TZ_NAME, tz, sizeof tz));
    TEST_ASSERT_EQUAL_STRING("Europe/Helsinki", tz);
    TEST_ASSERT_EQUAL_INT(SET_N2K_LISTEN_ONLY, set_get_i(SET_N2K_MODE));
    TEST_ASSERT_EQUAL_INT(ND_F_BEST_SOG, set_get_i(SET_DASH_0));
    TEST_ASSERT_FALSE(set_dirty());
}

/* ---- Range / type rejection -------------------------------------------------------- */
void test_range_and_type_rejection(void)
{
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_f(SET_DEPTH_SHALLOW, -1.0));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_f(SET_DEPTH_SHALLOW, 1000.0));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_f(SET_DEPTH_SHALLOW, NAN));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_f(SET_DEPTH_SHALLOW, INFINITY));
    TEST_ASSERT_EQUAL_DOUBLE(2.5, set_get_f(SET_DEPTH_SHALLOW));
    TEST_ASSERT_FALSE(set_dirty());

    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_i(SET_DISP_THEME, 3));     /* enum */
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_i(SET_DISP_THEME, -1));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_f(SET_BRIGHT_NIGHT, 0.5)); /* night max 10 % */
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_i(SET_DASH_0, ND_F_COUNT));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_f(SET_BOAT_DEV3, 1.0));    /* > 30 deg */

    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_i(SET_DEPTH_SHALLOW, 3));    /* wrong type */
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_f(SET_DISP_THEME, 1.0));
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_b(SET_DISP_THEME, true));
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_f(SET_COUNT, 1.0));
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_str(SET_DEPTH_SHALLOW, "x"));

    char big[64];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = 0;
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_str(SET_TZ_NAME, big));
    uint8_t k[15] = {0};
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_blob(SET_VIC0_KEY, k, sizeof k));

    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_f(SET_DEPTH_SHALLOW, 3.0));
    TEST_ASSERT_EQUAL_DOUBLE(3.0, set_get_f(SET_DEPTH_SHALLOW));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_i(SET_DISP_THEME, SET_THEME_NIGHT));
    TEST_ASSERT_EQUAL_INT(SET_THEME_NIGHT, set_get_i(SET_DISP_THEME));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_b(SET_ALM_DEEP_EN, true));
    TEST_ASSERT_TRUE(set_get_b(SET_ALM_DEEP_EN));
}

/* ---- Dirty + flush rate limit (NF-4) ------------------------------------------------- */
void test_dirty_and_flush_rate_limit(void)
{
    TEST_ASSERT_FALSE(set_dirty());
    set_put_f(SET_DEPTH_SHALLOW, 3.0);
    TEST_ASSERT_TRUE(set_dirty());

    TEST_ASSERT_EQUAL_INT(ND_OK, set_flush(1000, false));      /* first flush: allowed */
    TEST_ASSERT_FALSE(set_dirty());
    TEST_ASSERT_EQUAL_UINT(1, ram.writes);                      /* only the changed key */
    TEST_ASSERT_EQUAL_UINT(1, ram.commits);

    set_put_f(SET_DEPTH_SHALLOW, 3.5);
    TEST_ASSERT_EQUAL_INT(ND_ERR_STATE, set_flush(1000 + 59999, false));
    TEST_ASSERT_TRUE(set_dirty());
    TEST_ASSERT_EQUAL_UINT(1, ram.writes);
    TEST_ASSERT_EQUAL_INT(ND_OK, set_flush(1000 + 60000, false));
    TEST_ASSERT_FALSE(set_dirty());
    TEST_ASSERT_EQUAL_UINT(2, ram.writes);

    set_put_f(SET_DEPTH_SHALLOW, 4.0);
    TEST_ASSERT_EQUAL_INT(ND_ERR_STATE, set_flush(61100, false));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_flush(61100, true));       /* forced */
    TEST_ASSERT_EQUAL_UINT(3, ram.writes);

    TEST_ASSERT_EQUAL_INT(ND_OK, set_flush(61101, false));      /* nothing dirty: no write */
    TEST_ASSERT_EQUAL_UINT(3, ram.writes);
    TEST_ASSERT_EQUAL_UINT(3, ram.commits);
}

void test_unchanged_put_is_not_dirty(void)
{
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_f(SET_DEPTH_SHALLOW, 2.5));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_str(SET_TZ_NAME, "Europe/Helsinki"));
    TEST_ASSERT_FALSE(set_dirty());
    uint32_t g = set_generation();
    set_put_f(SET_DEPTH_SHALLOW, 2.6);
    TEST_ASSERT_TRUE(set_generation() != g);
}

void test_flush_failure_stays_dirty(void)
{
    set_put_i(SET_UI_PAGE, 3);
    ram.fail = true;
    TEST_ASSERT_EQUAL_INT(ND_ERR_IO, set_flush(1000, false));
    TEST_ASSERT_TRUE(set_dirty());
    TEST_ASSERT_EQUAL_INT(ND_ERR_STATE, set_flush(2000, false));  /* still rate limited */
    ram.fail = false;
    TEST_ASSERT_EQUAL_INT(ND_OK, set_flush(2000, true));
    TEST_ASSERT_FALSE(set_dirty());
}

void test_flush_without_backend(void)
{
    set_set_backend(NULL);
    set_put_i(SET_UI_PAGE, 2);
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_flush(0, true));
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_load());
}

/* ---- Round trip through the RAM backend ------------------------------------------------ */
void test_ram_backend_round_trip(void)
{
    uint8_t key[16], mac[6], got[16];
    for (int i = 0; i < 16; i++) key[i] = (uint8_t)(0xA0 + i);
    for (int i = 0; i < 6; i++) mac[i] = (uint8_t)(0x10 + i);

    set_put_f(SET_BOAT_DRAFT, 1.85);
    set_put_f(SET_BOAT_DEV2, ND_DEG2RAD(-3.0));
    set_put_i(SET_DISP_THEME, SET_THEME_DUSK);
    set_put_b(SET_BOAT_HDG_GNSS, true);
    set_put_i(SET_UI_PAGE, 4);
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_str(SET_TZ_NAME, "Europe/Stockholm"));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_blob(SET_VIC1_KEY, key, sizeof key));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_blob(SET_VIC1_MAC, mac, sizeof mac));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_flush(5000, true));

    set_init();                                  /* "reboot": defaults again, backend kept */
    TEST_ASSERT_EQUAL_DOUBLE(0.0, set_get_f(SET_BOAT_DRAFT));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_load());
    TEST_ASSERT_FALSE(set_dirty());
    TEST_ASSERT_EQUAL_DOUBLE(1.85, set_get_f(SET_BOAT_DRAFT));
    TEST_ASSERT_EQUAL_DOUBLE(ND_DEG2RAD(-3.0), set_get_f(SET_BOAT_DEV2));
    TEST_ASSERT_EQUAL_INT(SET_THEME_DUSK, set_get_i(SET_DISP_THEME));
    TEST_ASSERT_TRUE(set_get_b(SET_BOAT_HDG_GNSS));
    TEST_ASSERT_EQUAL_INT(4, set_get_i(SET_UI_PAGE));
    char tz[40];
    set_get_str(SET_TZ_NAME, tz, sizeof tz);
    TEST_ASSERT_EQUAL_STRING("Europe/Stockholm", tz);
    TEST_ASSERT_EQUAL_INT(ND_OK, set_get_blob(SET_VIC1_KEY, got, sizeof got));
    TEST_ASSERT_EQUAL_MEMORY(key, got, 16);
    set_get_blob(SET_VIC1_MAC, got, sizeof got);
    TEST_ASSERT_EQUAL_MEMORY(mac, got, 6);
    TEST_ASSERT_EQUAL_DOUBLE(2.5, set_get_f(SET_DEPTH_SHALLOW));   /* untouched default */
}

void test_load_rejects_corrupt_values(void)
{
    /* Store an out-of-range float and a wrong-length blob directly in the backend. */
    double bad = 999.0;
    int idx = set_id_from_key("depth_shal_m");
    memcpy(ram.e[idx].data, &bad, sizeof bad);
    ram.e[idx].len = sizeof bad;
    ram.e[idx].used = true;
    idx = set_id_from_key("vic0_key");
    ram.e[idx].len = 5;
    ram.e[idx].used = true;
    set_put_f(SET_BOAT_DRAFT, 2.0);                 /* dirty; load must clear it */
    TEST_ASSERT_EQUAL_INT(ND_OK, set_load());
    TEST_ASSERT_EQUAL_DOUBLE(2.5, set_get_f(SET_DEPTH_SHALLOW));
    uint8_t k[16], zero[16] = {0};
    set_get_blob(SET_VIC0_KEY, k, sizeof k);
    TEST_ASSERT_EQUAL_MEMORY(zero, k, 16);
    TEST_ASSERT_FALSE(set_dirty());
}

void test_reset(void)
{
    set_put_f(SET_DEPTH_SHALLOW, 4.0);
    set_flush(0, true);
    TEST_ASSERT_FALSE(set_dirty());
    TEST_ASSERT_EQUAL_INT(ND_OK, set_reset(SET_DEPTH_SHALLOW));
    TEST_ASSERT_EQUAL_DOUBLE(2.5, set_get_f(SET_DEPTH_SHALLOW));
    TEST_ASSERT_TRUE(set_dirty());
    set_flush(1, true);
    set_reset_all();
    TEST_ASSERT_FALSE(set_dirty());                 /* everything already default */
    set_put_i(SET_UI_PAGE, 5);
    set_reset_all();
    TEST_ASSERT_EQUAL_INT(0, set_get_i(SET_UI_PAGE));
}

/* ---- Dump masks secrets (NF-9) --------------------------------------------------------- */
void test_dump_masks_keys(void)
{
    uint8_t key[16] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x23, 0x45, 0x67,
                       0x89, 0xAB, 0xCD, 0xEF, 0xFE, 0xDC, 0xBA, 0x98};
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_victron(SET_VIC_ORION, "AA:BB:CC:DD:EE:FF",
                                                 "DEADBEEF0123456789ABCDEFFEDCBA98"));
    static char out[16384];
    size_t need = set_dump(out, sizeof out);
    TEST_ASSERT_TRUE(need < sizeof out);
    TEST_ASSERT_EQUAL_UINT(strlen(out), need);
    TEST_ASSERT_NOT_NULL(strstr(out, "vic1_key=<set>\n"));
    TEST_ASSERT_NOT_NULL(strstr(out, "vic0_key=<unset>\n"));
    TEST_ASSERT_NULL(strstr(out, "DEADBEEF"));
    TEST_ASSERT_NULL(strstr(out, "deadbeef"));
    for (size_t i = 0; i + 16 <= need; i++) {
        TEST_ASSERT_TRUE(memcmp(out + i, key, 16) != 0);
    }
    TEST_ASSERT_NOT_NULL(strstr(out, "vic1_mac=AABBCCDDEEFF\n"));    /* MACs are not secret */
    TEST_ASSERT_NOT_NULL(strstr(out, "depth_shal_m=2.5\n"));
    TEST_ASSERT_NOT_NULL(strstr(out, "tz_name=Europe/Helsinki\n"));

    /* truncation: returns the needed size, stays terminated */
    char small[32];
    size_t n2 = set_dump(small, sizeof small);
    TEST_ASSERT_EQUAL_UINT(need, n2);
    TEST_ASSERT_EQUAL_UINT(sizeof small - 1, strlen(small));
    TEST_ASSERT_EQUAL_UINT(need, set_dump(NULL, 0));
}

/* ---- Hex parsing / Victron put ------------------------------------------------------------ */
void test_parse_hex_and_victron(void)
{
    uint8_t m[6];
    TEST_ASSERT_EQUAL_INT(ND_OK, set_parse_hex("aa:bb-CC dd:ee:0f", m, 6));
    TEST_ASSERT_EQUAL_HEX8(0xAA, m[0]);
    TEST_ASSERT_EQUAL_HEX8(0xCC, m[2]);
    TEST_ASSERT_EQUAL_HEX8(0x0F, m[5]);
    TEST_ASSERT_EQUAL_INT(ND_ERR_FORMAT, set_parse_hex("AABBCCDDEEF", m, 6));     /* short */
    TEST_ASSERT_EQUAL_INT(ND_ERR_FORMAT, set_parse_hex("AABBCCDDEEFF00", m, 6));  /* long */
    TEST_ASSERT_EQUAL_INT(ND_ERR_FORMAT, set_parse_hex("AABBCCDDEEGG", m, 6));    /* bad digit */
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_parse_hex(NULL, m, 6));

    /* bad key leaves the MAC unchanged: all or nothing */
    TEST_ASSERT_EQUAL_INT(ND_ERR_FORMAT, set_put_victron(SET_VIC_BMV, "AA:BB:CC:DD:EE:FF", "1234"));
    uint8_t got[6], zero[6] = {0};
    set_get_blob(SET_VIC0_MAC, got, sizeof got);
    TEST_ASSERT_EQUAL_MEMORY(zero, got, 6);
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_victron(SET_VIC_SLOTS, "AA:BB:CC:DD:EE:FF",
                                                      "00112233445566778899AABBCCDDEEFF"));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_victron(SET_VIC_IP22, "AA:BB:CC:DD:EE:FF",
                                                 "00112233445566778899AABBCCDDEEFF"));
    uint8_t k[16];
    set_get_blob(SET_VIC2_KEY, k, sizeof k);
    TEST_ASSERT_EQUAL_HEX8(0x00, k[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, k[15]);
    TEST_ASSERT_TRUE(set_dirty());
}

/* ---- Router credentials and weather settings (W3) ----------------------------------------- */
void test_weather_defaults(void)
{
    TEST_ASSERT_FALSE(set_get_b(SET_WX_ENABLE));              /* F-WX-6: off by default */
    TEST_ASSERT_EQUAL_INT(30, set_get_i(SET_WX_INTERVAL_MIN));    /* F-WX-2: 30 min */
    TEST_ASSERT_EQUAL_INT(3, set_get_i(SET_WX_RANGE_DAYS));      /* "~2.5 days", capped at 66 h by wx_window */
    TEST_ASSERT_EQUAL_INT(25, set_get_i(SET_WX_RADIUS_NM));      /* F-WX-6: 25 NM */
    TEST_ASSERT_EQUAL_INT(30, set_get_i(SET_WX_HIST_DAYS));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_i(SET_WX_INTERVAL_MIN, 9));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_i(SET_WX_INTERVAL_MIN, 10));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_i(SET_WX_INTERVAL_MIN, 361));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_i(SET_WX_RANGE_DAYS, 0));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_i(SET_WX_RANGE_DAYS, 4));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_i(SET_WX_RADIUS_NM, 4));
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_put_i(SET_WX_RADIUS_NM, 51));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_i(SET_WX_RADIUS_NM, 50));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_i(SET_WX_HIST_DAYS, 365));
    TEST_ASSERT_FALSE(set_wifi_is_set());
}

void test_wifi_credentials(void)
{
    char ssid[SET_WIFI_SSID_MAX + 1], pw[SET_WIFI_PW_MAX + 1];
    TEST_ASSERT_EQUAL_INT(ND_ERR_NOT_FOUND, set_get_wifi(ssid, sizeof ssid, pw, sizeof pw));
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_get_wifi(ssid, 10, pw, sizeof pw));      /* buffers too small */

    const char *s32 = "0123456789abcdef0123456789ABCDEF";                       /* 32 bytes, no NUL padding */
    const char *p63 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcde";
    TEST_ASSERT_EQUAL_UINT(32, strlen(s32));
    TEST_ASSERT_EQUAL_UINT(63, strlen(p63));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_wifi(s32, p63));
    TEST_ASSERT_TRUE(set_wifi_is_set());
    TEST_ASSERT_EQUAL_INT(ND_OK, set_get_wifi(ssid, sizeof ssid, pw, sizeof pw));
    TEST_ASSERT_EQUAL_STRING(s32, ssid);
    TEST_ASSERT_EQUAL_STRING(p63, pw);

    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_wifi("Boat 5G", "short-ish pw"));        /* shorter value clears the tail */
    TEST_ASSERT_EQUAL_INT(ND_OK, set_get_wifi(ssid, sizeof ssid, pw, sizeof pw));
    TEST_ASSERT_EQUAL_STRING("Boat 5G", ssid);
    TEST_ASSERT_EQUAL_STRING("short-ish pw", pw);

    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_wifi("OpenNet", ""));                       /* open network */
    set_get_wifi(ssid, sizeof ssid, pw, sizeof pw);
    TEST_ASSERT_EQUAL_STRING("", pw);

    /* bad input changes nothing */
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_wifi("", "12345678"));
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_wifi("x", "1234567"));                 /* WPA2 minimum is 8 */
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_wifi("0123456789abcdef0123456789ABCDEFG", "12345678"));
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_wifi("x", "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_put_wifi(NULL, ""));
    set_get_wifi(ssid, sizeof ssid, pw, sizeof pw);
    TEST_ASSERT_EQUAL_STRING("OpenNet", ssid);

    /* survives a restart through the backend, and is gone after clear */
    TEST_ASSERT_EQUAL_INT(ND_OK, set_put_wifi("Boat 5G", "hunter2hunter2"));
    set_flush(1, true);
    set_init();
    TEST_ASSERT_FALSE(set_wifi_is_set());
    TEST_ASSERT_EQUAL_INT(ND_OK, set_load());
    TEST_ASSERT_TRUE(set_wifi_is_set());
    set_get_wifi(ssid, sizeof ssid, pw, sizeof pw);
    TEST_ASSERT_EQUAL_STRING("hunter2hunter2", pw);
    TEST_ASSERT_EQUAL_INT(ND_OK, set_clear_wifi());
    TEST_ASSERT_FALSE(set_wifi_is_set());
    TEST_ASSERT_EQUAL_INT(ND_ERR_NOT_FOUND, set_get_wifi(ssid, sizeof ssid, pw, sizeof pw));
}

void test_wifi_never_in_dump(void)
{
    set_put_wifi("SecretNet-77", "pa55w0rd-Zq9x");
    static char out[16384];
    size_t need = set_dump(out, sizeof out);
    TEST_ASSERT_TRUE(need < sizeof out);
    TEST_ASSERT_NULL(strstr(out, "SecretNet"));
    TEST_ASSERT_NULL(strstr(out, "pa55w0rd"));
    TEST_ASSERT_NULL(strstr(out, "5365637265744E")); /* hex of "SecretN" */
    TEST_ASSERT_NOT_NULL(strstr(out, "wifi_ssid0=<set>\n"));
    TEST_ASSERT_NOT_NULL(strstr(out, "wifi_pw0=<set>\n"));
    TEST_ASSERT_NOT_NULL(strstr(out, "wifi_pw3=<unset>\n"));
    TEST_ASSERT_NOT_NULL(strstr(out, "wx_en=false\n"));
}

/* F-RUU-6 alarm settings: on by default, 4.0 hPa limit stored in Pa, range 1..10 hPa */
void test_ruuvi_alarm_settings(void)
{
    TEST_ASSERT_TRUE(set_get_b(SET_ALM_RUU_PRESS_EN));
    TEST_ASSERT_EQUAL_DOUBLE(400.0, set_get_f(SET_ALM_RUU_PRESS_PA));
    TEST_ASSERT_EQUAL_DOUBLE(100.0, set_def(SET_ALM_RUU_PRESS_PA)->min);
    TEST_ASSERT_EQUAL_DOUBLE(1000.0, set_def(SET_ALM_RUU_PRESS_PA)->max);
    TEST_ASSERT_TRUE(set_get_b(SET_ALM_RUU_SB_EN));
    TEST_ASSERT_EQUAL(SET_ALM_RUU_PRESS_EN, set_id_from_key("alm_press_en"));
    TEST_ASSERT_EQUAL(SET_ALM_RUU_SB_EN, set_id_from_key("alm_ruu_sb_en"));
    TEST_ASSERT_EQUAL(ND_ERR_RANGE, set_put_f(SET_ALM_RUU_PRESS_PA, 2000.0));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_table_keys_and_ranges);
    RUN_TEST(test_secrets_are_keys_and_router_credentials);
    RUN_TEST(test_ruuvi_alarm_settings);
    RUN_TEST(test_defaults_match_spec);
    RUN_TEST(test_range_and_type_rejection);
    RUN_TEST(test_dirty_and_flush_rate_limit);
    RUN_TEST(test_unchanged_put_is_not_dirty);
    RUN_TEST(test_flush_failure_stays_dirty);
    RUN_TEST(test_flush_without_backend);
    RUN_TEST(test_ram_backend_round_trip);
    RUN_TEST(test_load_rejects_corrupt_values);
    RUN_TEST(test_reset);
    RUN_TEST(test_dump_masks_keys);
    RUN_TEST(test_parse_hex_and_victron);
    RUN_TEST(test_weather_defaults);
    RUN_TEST(test_wifi_credentials);
    RUN_TEST(test_wifi_never_in_dump);
    return UNITY_END();
}
