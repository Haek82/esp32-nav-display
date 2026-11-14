/* AIS PGNs 129038 / 129039 / 129040 / 129041 / 129793 / 129794 / 129809 / 129810. */
#include "unity.h"
#include "n2k_test_util.h"

void setUp(void) {}
void tearDown(void) {}

#define D1E9(exp, act) TEST_ASSERT_DOUBLE_WITHIN(1e-9, (exp), (act))

static n2k_decoded_t dec_payload(uint32_t pgn, const uint8_t *pl, size_t len, nd_err_t expect)
{
    n2k_decoded_t d;
    n2k_msg_t m = make_msg(pgn, 0x2B, pl, len);
    TEST_ASSERT_EQUAL(expect, n2k_decode(&m, &d));
    return d;
}

/* ---- 129038 Class A position report ------------------------------------------------------- */

static void test_class_a_real_stationary_ship(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_129038_A, S_129038_A_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_AIS_POS, d.kind);
    const n2k_ais_pos_t *a = &d.u.ais_pos;
    TEST_ASSERT_EQUAL(N2K_AIS_CLASS_A, a->cls);
    TEST_ASSERT_EQUAL_UINT8(1, a->message_id);
    TEST_ASSERT_EQUAL_UINT32(250428000, a->mmsi);
    D1E9(46.14948, a->lat_deg);
    D1E9(-1.2241782, a->lon_deg);                 /* negative longitude */
    TEST_ASSERT_FALSE(a->accuracy_high);
    TEST_ASSERT_FALSE(a->raim);
    TEST_ASSERT_EQUAL_UINT8(36, a->timestamp_s);
    D1E9(6.0109, a->cog_rad);
    D1E9(0.0, a->sog_mps);
    D1E9(4.3109, a->heading_rad);
    D1E9(0.0, a->rot_rads);
    TEST_ASSERT_TRUE(a->nav_status_valid);
    TEST_ASSERT_EQUAL_UINT8(0, a->nav_status);    /* under way using engine */
    TEST_ASSERT_EQUAL_UINT8(0, a->special_maneuver);
}

static void test_class_a_real_moving_ship(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_129038_B, S_129038_B_N, &d, &m));
    const n2k_ais_pos_t *a = &d.u.ais_pos;
    TEST_ASSERT_EQUAL_UINT32(305882000, a->mmsi);
    D1E9(46.1040116, a->lat_deg);
    D1E9(-1.4011899, a->lon_deg);
    D1E9(1.7401, a->cog_rad);
    D1E9(4.88, a->sog_mps);
    D1E9(1.7104, a->heading_rad);
    TEST_ASSERT_EQUAL_UINT8(2, a->special_maneuver);
    TEST_ASSERT_EQUAL_UINT8(54, a->timestamp_s);
}

static void test_class_a_all_na(void)
{
    uint8_t pl[28];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 0, 6, 1);
    put_bits(pl, 8, 32, 211234560);
    put_signed_na(pl, 40, 32);
    put_signed_na(pl, 72, 32);
    put_signed_na(pl, 184, 16);
    put_bits(pl, 106, 6, 60);
    put_bits(pl, 200, 4, 15);
    n2k_decoded_t d = dec_payload(129038, pl, sizeof(pl), ND_OK);
    const n2k_ais_pos_t *a = &d.u.ais_pos;
    ASSERT_NAN(a->lat_deg);
    ASSERT_NAN(a->lon_deg);
    ASSERT_NAN(a->cog_rad);
    ASSERT_NAN(a->sog_mps);
    ASSERT_NAN(a->heading_rad);
    ASSERT_NAN(a->rot_rads);
    TEST_ASSERT_FALSE(a->nav_status_valid);
    TEST_ASSERT_EQUAL_UINT8(60, a->timestamp_s);

    /* negative rate of turn and sailing status */
    put_sbits(pl, 184, 16, -320);
    put_bits(pl, 200, 4, 8);
    d = dec_payload(129038, pl, sizeof(pl), ND_OK);
    D1E9(-0.01, d.u.ais_pos.rot_rads);
    TEST_ASSERT_TRUE(d.u.ais_pos.nav_status_valid);
    TEST_ASSERT_EQUAL_UINT8(8, d.u.ais_pos.nav_status);

    /* AIS-SART status */
    put_bits(pl, 200, 4, 14);
    d = dec_payload(129038, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_EQUAL_UINT8(14, d.u.ais_pos.nav_status);
}

static void test_ais_invalid_mmsi(void)
{
    uint8_t pl[28];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 8, 32, 0);
    n2k_decoded_t d = dec_payload(129038, pl, sizeof(pl), ND_ERR_RANGE);
    TEST_ASSERT_EQUAL(N2K_K_AIS_POS, d.kind);
    TEST_ASSERT_EQUAL_UINT32(0, d.u.ais_pos.mmsi);
    put_bits(pl, 8, 32, 0xFFFFFFFF);
    dec_payload(129038, pl, sizeof(pl), ND_ERR_RANGE);
    n2k_msg_t m = make_msg(129038, 1, pl, 25);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

/* ---- 129039 Class B ------------------------------------------------------------------------- */

static void test_class_b_real(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_129039, S_129039_N, &d, &m));
    const n2k_ais_pos_t *b = &d.u.ais_pos;
    TEST_ASSERT_EQUAL(N2K_AIS_CLASS_B, b->cls);
    TEST_ASSERT_EQUAL_UINT8(18, b->message_id);
    TEST_ASSERT_EQUAL_UINT32(227421910, b->mmsi);
    D1E9(46.0008433, b->lat_deg);
    D1E9(-1.3214066, b->lon_deg);
    TEST_ASSERT_TRUE(b->accuracy_high);
    TEST_ASSERT_TRUE(b->raim);
    TEST_ASSERT_EQUAL_UINT8(47, b->timestamp_s);
    ASSERT_NAN(b->cog_rad);                       /* 0xFFFF */
    D1E9(0.0, b->sog_mps);
    ASSERT_NAN(b->heading_rad);
    TEST_ASSERT_TRUE(b->unit_cs);
    ASSERT_NAN(b->rot_rads);                      /* class B has no ROT */
    TEST_ASSERT_FALSE(b->nav_status_valid);
    ASSERT_NAN(b->length_m);
}

/* ---- 129040 Class B extended -------------------------------------------------------------------- */

static void test_class_b_extended_hand_built(void)
{
    uint8_t pl[54];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 0, 6, 19);
    put_bits(pl, 6, 2, 0);
    put_bits(pl, 8, 32, 366123456);
    put_sbits(pl, 40, 32, -1224194000LL);       /* -122.4194 */
    put_sbits(pl, 72, 32, 377749000LL);         /* 37.7749 */
    put_bits(pl, 104, 1, 1);
    put_bits(pl, 105, 1, 0);
    put_bits(pl, 106, 6, 33);
    put_bits(pl, 112, 16, 15708);
    put_bits(pl, 128, 16, 309);
    put_bits(pl, 160, 8, 37);                   /* pleasure craft */
    put_bits(pl, 168, 16, 15700);
    put_bits(pl, 192, 16, 125);                 /* 12.5 m */
    put_bits(pl, 208, 16, 39);                  /* 3.9 m */
    put_bits(pl, 224, 16, 19);
    put_bits(pl, 240, 16, 82);
    put_str(pl, 32, 20, "SEA BREEZE", '@');
    n2k_decoded_t d = dec_payload(129040, pl, sizeof(pl), ND_OK);
    const n2k_ais_pos_t *b = &d.u.ais_pos;
    TEST_ASSERT_EQUAL(N2K_AIS_CLASS_B, b->cls);
    TEST_ASSERT_EQUAL_UINT32(366123456, b->mmsi);
    D1E9(37.7749, b->lat_deg);
    D1E9(-122.4194, b->lon_deg);
    TEST_ASSERT_TRUE(b->accuracy_high);
    D1E9(1.5708, b->cog_rad);
    D1E9(3.09, b->sog_mps);
    D1E9(1.57, b->heading_rad);
    TEST_ASSERT_TRUE(b->ship_type_valid);
    TEST_ASSERT_EQUAL_UINT8(37, b->ship_type);
    D1E9(12.5, b->length_m);
    D1E9(3.9, b->beam_m);
    D1E9(1.9, b->ref_stbd_m);
    D1E9(8.2, b->ref_bow_m);
    TEST_ASSERT_EQUAL_STRING("SEA BREEZE", b->name);

    /* ship type 0 / dimensions 0 are "not available" in AIS */
    put_bits(pl, 160, 8, 0);
    put_bits(pl, 192, 16, 0);
    put_bits(pl, 208, 16, 0xFFFF);
    memset(&pl[32], 0xFF, 20);
    d = dec_payload(129040, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_FALSE(d.u.ais_pos.ship_type_valid);
    ASSERT_NAN(d.u.ais_pos.length_m);
    ASSERT_NAN(d.u.ais_pos.beam_m);
    TEST_ASSERT_EQUAL_STRING("", d.u.ais_pos.name);

    n2k_msg_t m = make_msg(129040, 1, pl, 31);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

/* ---- 129041 AtoN -------------------------------------------------------------------------------------- */

static void aton_payload(uint8_t *pl, size_t total, const char *name)
{
    memset(pl, 0xFF, total);
    put_bits(pl, 0, 6, 21);
    put_bits(pl, 8, 32, 992271234);
    put_sbits(pl, 40, 32, -15432100);           /* -1.54321 */
    put_sbits(pl, 72, 32, 507654321);           /* 50.7654321 */
    put_bits(pl, 104, 1, 1);
    put_bits(pl, 105, 1, 0);
    put_bits(pl, 106, 6, 12);
    put_bits(pl, 112, 16, 0);                   /* length 0: n/a */
    put_bits(pl, 128, 16, 0);
    put_bits(pl, 144, 16, 0);
    put_bits(pl, 160, 16, 0);
    put_bits(pl, 176, 5, 14);                   /* fixed beacon: starboard hand */
    put_bits(pl, 181, 1, 0);                    /* on position */
    put_bits(pl, 182, 1, 1);                    /* virtual */
    put_bits(pl, 183, 1, 0);
    put_bits(pl, 192, 8, 0);
    if (total > 26) {
        size_t l = strlen(name);
        pl[26] = (uint8_t)(2 + l);
        pl[27] = 1;                             /* 8 bit characters */
        memcpy(&pl[28], name, l);
    }
}

static void test_aton_virtual_with_name(void)
{
    uint8_t pl[40];
    aton_payload(pl, 28 + 12, "BRAMBLE BANK");
    n2k_decoded_t d = dec_payload(129041, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_EQUAL(N2K_K_AIS_ATON, d.kind);
    const n2k_ais_aton_t *a = &d.u.ais_aton;
    TEST_ASSERT_EQUAL_UINT32(992271234, a->mmsi);
    D1E9(50.7654321, a->lat_deg);
    D1E9(-1.54321, a->lon_deg);
    TEST_ASSERT_TRUE(a->accuracy_high);
    TEST_ASSERT_EQUAL_UINT8(12, a->timestamp_s);
    ASSERT_NAN(a->length_m);
    ASSERT_NAN(a->beam_m);
    TEST_ASSERT_EQUAL_UINT8(14, a->aton_type);
    TEST_ASSERT_FALSE(a->off_position);
    TEST_ASSERT_TRUE(a->virtual_aton);
    TEST_ASSERT_FALSE(a->assigned_mode);
    TEST_ASSERT_EQUAL_STRING("BRAMBLE BANK", a->name);

    /* real AtoN with dimensions, not virtual, off position */
    put_bits(pl, 112, 16, 25);
    put_bits(pl, 128, 16, 25);
    put_bits(pl, 182, 1, 0);
    put_bits(pl, 181, 1, 1);
    put_bits(pl, 176, 5, 29);
    d = dec_payload(129041, pl, sizeof(pl), ND_OK);
    D1E9(2.5, d.u.ais_aton.length_m);
    D1E9(2.5, d.u.ais_aton.beam_m);
    TEST_ASSERT_FALSE(d.u.ais_aton.virtual_aton);
    TEST_ASSERT_TRUE(d.u.ais_aton.off_position);
    TEST_ASSERT_EQUAL_UINT8(29, d.u.ais_aton.aton_type);
}

static void test_aton_name_variants(void)
{
    uint8_t pl[40];
    aton_payload(pl, 28, "");                 /* empty LAU string: length byte 2 */
    n2k_decoded_t d = dec_payload(129041, pl, 28, ND_OK);
    TEST_ASSERT_EQUAL_STRING("", d.u.ais_aton.name);

    aton_payload(pl, 26, "");                 /* name field missing */
    d = dec_payload(129041, pl, 26, ND_OK);
    TEST_ASSERT_EQUAL_STRING("", d.u.ais_aton.name);

    /* UTF-16 name "AB" (control byte 0) */
    aton_payload(pl, 32, "");
    pl[26] = 6; pl[27] = 0; pl[28] = 'A'; pl[29] = 0; pl[30] = 'B'; pl[31] = 0;
    d = dec_payload(129041, pl, 32, ND_OK);
    TEST_ASSERT_EQUAL_STRING("AB", d.u.ais_aton.name);

    /* length byte larger than the payload: clipped, not read past the end */
    aton_payload(pl, 31, "");
    pl[26] = 40; pl[27] = 1; memcpy(&pl[28], "XYZ", 3);
    d = dec_payload(129041, pl, 31, ND_OK);
    TEST_ASSERT_EQUAL_STRING("XYZ", d.u.ais_aton.name);

    /* a 34 character name does not overflow the 36 byte buffer */
    uint8_t big[28 + 40];
    aton_payload(big, sizeof(big), "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789ABCD");
    d = dec_payload(129041, big, sizeof(big), ND_OK);
    TEST_ASSERT_EQUAL_UINT32(35, (uint32_t)strlen(d.u.ais_aton.name));

    n2k_msg_t m = make_msg(129041, 1, pl, 20);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

/* ---- 129793 base station UTC ---------------------------------------------------------------------------- */

static void test_utc_report_real(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_129793, S_129793_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_AIS_UTC, d.kind);
    const n2k_ais_utc_t *u = &d.u.ais_utc;
    TEST_ASSERT_EQUAL_UINT32(2288213, u->mmsi);
    D1E9(46.0469983, u->lat_deg);
    D1E9(-1.4107566, u->lon_deg);
    TEST_ASSERT_TRUE(u->accuracy_high);
    TEST_ASSERT_FALSE(u->raim);
    TEST_ASSERT_TRUE(u->utc_valid);
    TEST_ASSERT_EQUAL_INT64((17395LL * 86400LL + 56871LL) * 1000LL, u->utc_ms);
    TEST_ASSERT_EQUAL_UINT8(7, u->gnss_type);
}

static void test_utc_report_not_available(void)
{
    uint8_t pl[27];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 8, 32, 2288213);
    put_signed_na(pl, 40, 32);
    put_signed_na(pl, 72, 32);
    n2k_decoded_t d = dec_payload(129793, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_FALSE(d.u.ais_utc.utc_valid);
    ASSERT_NAN(d.u.ais_utc.lat_deg);
    ASSERT_NAN(d.u.ais_utc.lon_deg);
    /* date valid but time n/a */
    put_bits(pl, 168, 16, 17395);
    d = dec_payload(129793, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_FALSE(d.u.ais_utc.utc_valid);
}

/* ---- 129794 Class A static ----------------------------------------------------------------------------------- */

static void test_class_a_static_real(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_129794, S_129794_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_AIS_STATIC, d.kind);
    const n2k_ais_static_t *s = &d.u.ais_static;
    TEST_ASSERT_EQUAL(N2K_AIS_CLASS_A, s->cls);
    TEST_ASSERT_EQUAL_UINT32(229569000, s->mmsi);
    TEST_ASSERT_EQUAL_UINT32(9302762, s->imo);
    TEST_ASSERT_EQUAL_STRING("9HA3414", s->call_sign);
    TEST_ASSERT_EQUAL_STRING("NAVIOS TAURUS", s->name);       /* trailing spaces removed */
    TEST_ASSERT_TRUE(s->ship_type_valid);
    TEST_ASSERT_EQUAL_UINT8(79, s->ship_type);
    D1E9(225.0, s->length_m);
    D1E9(32.0, s->beam_m);
    D1E9(10.0, s->ref_stbd_m);
    D1E9(194.0, s->ref_bow_m);
    TEST_ASSERT_TRUE(s->eta_valid);
    TEST_ASSERT_EQUAL_INT64((17436LL * 86400LL + 18000LL) * 1000LL, s->eta_utc_ms);
    D1E9(12.1, s->draft_m);
    TEST_ASSERT_EQUAL_STRING("PEBGB", s->destination);
}

static void test_class_a_static_not_available(void)
{
    uint8_t pl[76];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 0, 6, 5);
    put_bits(pl, 8, 32, 229569000);
    n2k_decoded_t d = dec_payload(129794, pl, sizeof(pl), ND_OK);
    const n2k_ais_static_t *s = &d.u.ais_static;
    TEST_ASSERT_EQUAL_UINT32(0, s->imo);
    TEST_ASSERT_EQUAL_STRING("", s->call_sign);
    TEST_ASSERT_EQUAL_STRING("", s->name);
    TEST_ASSERT_EQUAL_STRING("", s->destination);
    TEST_ASSERT_FALSE(s->ship_type_valid);
    ASSERT_NAN(s->length_m);
    ASSERT_NAN(s->beam_m);
    ASSERT_NAN(s->ref_bow_m);
    TEST_ASSERT_FALSE(s->eta_valid);
    ASSERT_NAN(s->draft_m);

    /* '@' padded name and call sign, as AIS fills them */
    put_str(pl, 9, 7, "OH1ABC", '@');
    put_str(pl, 16, 20, "FINNMAID", '@');
    put_str(pl, 53, 20, "HELSINKI", '@');
    d = dec_payload(129794, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_EQUAL_STRING("OH1ABC", d.u.ais_static.call_sign);
    TEST_ASSERT_EQUAL_STRING("FINNMAID", d.u.ais_static.name);
    TEST_ASSERT_EQUAL_STRING("HELSINKI", d.u.ais_static.destination);

    n2k_msg_t m = make_msg(129794, 1, pl, 52);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

/* ---- 129809 / 129810 Class B static ---------------------------------------------------------------------------- */

static void test_class_b_static_part_a(void)
{
    uint8_t pl[27];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 0, 6, 24);
    put_bits(pl, 8, 32, 230123456);
    put_str(pl, 5, 20, "SY SAMPLE", ' ');
    n2k_decoded_t d = dec_payload(129809, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_EQUAL(N2K_K_AIS_STATIC, d.kind);
    TEST_ASSERT_EQUAL(N2K_AIS_CLASS_B, d.u.ais_static.cls);
    TEST_ASSERT_EQUAL_UINT32(230123456, d.u.ais_static.mmsi);
    TEST_ASSERT_EQUAL_STRING("SY SAMPLE", d.u.ais_static.name);
    TEST_ASSERT_FALSE(d.u.ais_static.ship_type_valid);
    ASSERT_NAN(d.u.ais_static.length_m);
}

static void test_class_b_static_part_b(void)
{
    uint8_t pl[35];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 0, 6, 24);
    put_bits(pl, 8, 32, 230123456);
    put_bits(pl, 40, 8, 37);
    put_str(pl, 6, 7, "ABCDEFG", '@');
    put_str(pl, 13, 7, "OH1ABC", '@');
    put_bits(pl, 160, 16, 113);
    put_bits(pl, 176, 16, 35);
    put_bits(pl, 192, 16, 17);
    put_bits(pl, 208, 16, 95);
    put_bits(pl, 224, 32, 0xFFFFFFFFULL);
    n2k_decoded_t d = dec_payload(129810, pl, sizeof(pl), ND_OK);
    const n2k_ais_static_t *s = &d.u.ais_static;
    TEST_ASSERT_EQUAL(N2K_AIS_CLASS_B, s->cls);
    TEST_ASSERT_EQUAL_UINT32(230123456, s->mmsi);
    TEST_ASSERT_TRUE(s->ship_type_valid);
    TEST_ASSERT_EQUAL_UINT8(37, s->ship_type);
    TEST_ASSERT_EQUAL_STRING("ABCDEFG", s->vendor_id);
    TEST_ASSERT_EQUAL_STRING("OH1ABC", s->call_sign);
    D1E9(11.3, s->length_m);
    D1E9(3.5, s->beam_m);
    D1E9(1.7, s->ref_stbd_m);
    D1E9(9.5, s->ref_bow_m);
    TEST_ASSERT_EQUAL_UINT32(0, s->mothership_mmsi);
    TEST_ASSERT_EQUAL_STRING("", s->name);

    put_bits(pl, 224, 32, 230999999);
    d = dec_payload(129810, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_EQUAL_UINT32(230999999, d.u.ais_static.mothership_mmsi);

    n2k_msg_t m = make_msg(129810, 1, pl, 27);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

static void test_ais_fast_packet_end_to_end(void)
{
    /* build a 129810 message, split it into fast-packet frames, reassemble, decode */
    uint8_t pl[35];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 0, 6, 24);
    put_bits(pl, 8, 32, 230123456);
    put_bits(pl, 40, 8, 36);
    put_str(pl, 13, 7, "OH2XYZ", '@');
    put_bits(pl, 160, 16, 90);

    n2k_fp_t fp;
    n2k_fp_init(&fp);
    n2k_id_t id = n2k_id_decode(0x19FB022BUL);      /* placeholder, set the real PGN below */
    id.pgn = 129810;
    id.source = 0x2B;
    uint8_t f[8];
    n2k_msg_t m;
    memset(f, 0xFF, 8);
    f[0] = 0x60; f[1] = sizeof(pl);
    memcpy(&f[2], pl, 6);
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, f, 8, 0, &m));
    size_t off = 6;
    for (uint8_t c = 1; off < sizeof(pl); c++) {
        memset(f, 0xFF, 8);
        f[0] = (uint8_t)(0x60 | c);
        size_t n = sizeof(pl) - off < 7 ? sizeof(pl) - off : 7;
        memcpy(&f[1], &pl[off], n);
        off += n;
        nd_err_t e = n2k_fp_add(&fp, &id, f, 8, c, &m);
        TEST_ASSERT_EQUAL(off < sizeof(pl) ? ND_ERR_INCOMPLETE : ND_OK, e);
    }
    n2k_decoded_t d;
    TEST_ASSERT_EQUAL(ND_OK, n2k_decode(&m, &d));
    TEST_ASSERT_EQUAL_STRING("OH2XYZ", d.u.ais_static.call_sign);
    D1E9(9.0, d.u.ais_static.length_m);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_class_a_real_stationary_ship);
    RUN_TEST(test_class_a_real_moving_ship);
    RUN_TEST(test_class_a_all_na);
    RUN_TEST(test_ais_invalid_mmsi);
    RUN_TEST(test_class_b_real);
    RUN_TEST(test_class_b_extended_hand_built);
    RUN_TEST(test_aton_virtual_with_name);
    RUN_TEST(test_aton_name_variants);
    RUN_TEST(test_utc_report_real);
    RUN_TEST(test_utc_report_not_available);
    RUN_TEST(test_class_a_static_real);
    RUN_TEST(test_class_a_static_not_available);
    RUN_TEST(test_class_b_static_part_a);
    RUN_TEST(test_class_b_static_part_b);
    RUN_TEST(test_ais_fast_packet_end_to_end);
    return UNITY_END();
}
