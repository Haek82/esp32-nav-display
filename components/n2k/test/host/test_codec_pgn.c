/* Navigation / environment PGN decoders (everything except AIS). Real frames come from
 * canboat samples; the rest are built bit by bit from the canboat 9.2.0 layouts. */
#include "unity.h"
#include "n2k_test_util.h"

void setUp(void) {}
void tearDown(void) {}

#define D1E9(exp, act) TEST_ASSERT_DOUBLE_WITHIN(1e-9, (exp), (act))
#define D1E6(exp, act) TEST_ASSERT_DOUBLE_WITHIN(1e-6, (exp), (act))

static const double TWO_PI_ = 2.0 * 3.14159265358979323846;

static n2k_decoded_t dec_payload(uint32_t pgn, const uint8_t *pl, size_t len, nd_err_t expect)
{
    n2k_decoded_t d;
    n2k_msg_t m = make_msg(pgn, 0x20, pl, len);
    TEST_ASSERT_EQUAL(expect, n2k_decode(&m, &d));
    TEST_ASSERT_EQUAL_UINT32(pgn, d.pgn);
    return d;
}

/* ---- 126992 / 126993 ---------------------------------------------------------------- */

static void test_system_time_real_and_na(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_126992, S_126992_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_SYSTEM_TIME, d.kind);
    TEST_ASSERT_EQUAL_UINT8(0, d.u.system_time.sid);
    TEST_ASSERT_EQUAL_UINT8(0, d.u.system_time.time_source);   /* GPS */
    TEST_ASSERT_TRUE(d.u.system_time.utc_valid);
    /* canboat: date 16500 days, time 17770.0 s */
    TEST_ASSERT_EQUAL_INT64((16500LL * 86400LL + 17770LL) * 1000LL, d.u.system_time.utc_ms);
    TEST_ASSERT_EQUAL_INT64((nd_utc_ms_t)((16500LL * 86400LL + 17770LL) * 1000LL),
                            n2k_utc_from_days_seconds(16500, 17770.0));

    uint8_t pl[8];
    payload_na(pl, 8);
    d = dec_payload(126992, pl, 8, ND_OK);
    TEST_ASSERT_FALSE(d.u.system_time.utc_valid);
    TEST_ASSERT_EQUAL_UINT8(255, d.u.system_time.sid);

    /* time of day beyond 86400 s is not a time */
    payload_na(pl, 8);
    put_bits(pl, 16, 16, 18000);
    put_bits(pl, 32, 32, 900000001ULL);
    d = dec_payload(126992, pl, 8, ND_OK);
    TEST_ASSERT_FALSE(d.u.system_time.utc_valid);

    m = make_msg(126992, 1, pl, 7);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

static void test_heartbeat(void)
{
    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 0, 16, 60000);     /* 60 s */
    put_bits(pl, 16, 8, 17);
    put_bits(pl, 24, 2, 0);
    put_bits(pl, 26, 2, 3);
    put_bits(pl, 28, 2, 1);
    n2k_decoded_t d = dec_payload(126993, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_K_HEARTBEAT, d.kind);
    D1E9(60.0, d.u.heartbeat.interval_s);
    TEST_ASSERT_EQUAL_UINT8(17, d.u.heartbeat.sequence);
    TEST_ASSERT_EQUAL_UINT8(0, d.u.heartbeat.controller1_state);
    TEST_ASSERT_EQUAL_UINT8(3, d.u.heartbeat.controller2_state);
    TEST_ASSERT_EQUAL_UINT8(1, d.u.heartbeat.equipment_status);

    put_bits(pl, 0, 16, 0xFFFF);
    d = dec_payload(126993, pl, 8, ND_OK);
    ASSERT_NAN(d.u.heartbeat.interval_s);
}

/* ---- 127250 heading ------------------------------------------------------------------- */

static void test_heading_real_magnetic_with_negative_variation(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_127250, S_127250_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_HEADING, d.kind);
    D1E9(3.9324, d.u.heading.heading_rad);
    ASSERT_NAN(d.u.heading.deviation_rad);            /* 0x7FFF */
    D1E9(-0.257, d.u.heading.variation_rad);          /* negative = west */
    TEST_ASSERT_EQUAL(N2K_DIR_MAGNETIC, d.u.heading.reference);
}

static void test_heading_true_wrap_and_na(void)
{
    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 0, 8, 5);
    put_bits(pl, 8, 16, 12345);
    put_sbits(pl, 24, 16, -314);
    put_sbits(pl, 40, 16, 1750);
    put_bits(pl, 56, 2, 0);
    n2k_decoded_t d = dec_payload(127250, pl, 8, ND_OK);
    D1E9(1.2345, d.u.heading.heading_rad);
    D1E9(-0.0314, d.u.heading.deviation_rad);
    D1E9(0.175, d.u.heading.variation_rad);
    TEST_ASSERT_EQUAL(N2K_DIR_TRUE, d.u.heading.reference);
    TEST_ASSERT_EQUAL_UINT8(5, d.u.heading.sid);

    /* 65000 * 1e-4 = 6.5 rad > 2 pi: normalised into [0, 2 pi) */
    put_bits(pl, 8, 16, 65000);
    d = dec_payload(127250, pl, 8, ND_OK);
    D1E9(6.5 - TWO_PI_, d.u.heading.heading_rad);

    put_bits(pl, 8, 16, 0xFFFF);
    put_bits(pl, 56, 2, 3);
    d = dec_payload(127250, pl, 8, ND_OK);
    ASSERT_NAN(d.u.heading.heading_rad);
    TEST_ASSERT_EQUAL(N2K_DIR_NA, d.u.heading.reference);
}

/* ---- 127251 / 127257 / 127258 -------------------------------------------------------- */

static void test_rot_real_negative_positive_na(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_127251, S_127251_N, &d, &m));
    D1E9(-46122 * 3.125e-8, d.u.rot.rate_rads);
    TEST_ASSERT_TRUE(d.u.rot.rate_rads < 0.0);

    uint8_t pl[8];
    payload_na(pl, 8);
    put_sbits(pl, 8, 32, 1000000);
    d = dec_payload(127251, pl, 8, ND_OK);
    D1E9(0.03125, d.u.rot.rate_rads);

    put_bits(pl, 8, 32, 0x7FFFFFFFULL);
    d = dec_payload(127251, pl, 8, ND_OK);
    ASSERT_NAN(d.u.rot.rate_rads);
}

static void test_attitude_real_and_negative(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_127257, S_127257_N, &d, &m));
    ASSERT_NAN(d.u.attitude.yaw_rad);                 /* 0x7FFF */
    D1E9(0.0159, d.u.attitude.pitch_rad);
    D1E9(0.0007, d.u.attitude.roll_rad);

    uint8_t pl[8];
    payload_na(pl, 8);
    put_sbits(pl, 8, 16, -15708);
    put_sbits(pl, 24, 16, -87);
    put_sbits(pl, 40, 16, -4363);       /* about -25 deg */
    d = dec_payload(127257, pl, 8, ND_OK);
    D1E9(-1.5708, d.u.attitude.yaw_rad);
    D1E9(-0.0087, d.u.attitude.pitch_rad);
    D1E9(-0.4363, d.u.attitude.roll_rad);
}

static void test_variation_real_and_na(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_127258, S_127258_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_VARIATION, d.kind);
    TEST_ASSERT_EQUAL_UINT8(6, d.u.variation.source);          /* WMM 2010 */
    TEST_ASSERT_FALSE(d.u.variation.age_valid);               /* 0xFFFF */
    D1E9(-0.257, d.u.variation.variation_rad);

    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 8, 4, 9);
    put_bits(pl, 16, 16, 20000);
    put_sbits(pl, 32, 16, 1200);
    d = dec_payload(127258, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL_UINT8(9, d.u.variation.source);
    TEST_ASSERT_TRUE(d.u.variation.age_valid);
    TEST_ASSERT_EQUAL_UINT16(20000, d.u.variation.age_days);
    D1E9(0.12, d.u.variation.variation_rad);
    put_bits(pl, 32, 16, 0x7FFF);
    d = dec_payload(127258, pl, 8, ND_OK);
    ASSERT_NAN(d.u.variation.variation_rad);
}

/* ---- 128259 / 128267 / 128275 -------------------------------------------------------- */

static void test_speed_real_paddle_wheel(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_128259, S_128259_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_SPEED, d.kind);
    D1E9(0.18, d.u.speed.stw_mps);
    ASSERT_NAN(d.u.speed.sog_mps);                            /* 0xFFFF */
    TEST_ASSERT_EQUAL(N2K_SPEED_PADDLE_WHEEL, d.u.speed.type);
    TEST_ASSERT_EQUAL_UINT8(15, d.u.speed.direction);
}

static void test_speed_types_and_na(void)
{
    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 8, 16, 257);          /* 2.57 m/s ~ 5 kn */
    put_bits(pl, 24, 16, 300);
    for (unsigned t = 0; t <= 4; t++) {
        put_bits(pl, 40, 8, t);
        n2k_decoded_t d = dec_payload(128259, pl, 8, ND_OK);
        TEST_ASSERT_EQUAL((int)t, (int)d.u.speed.type);
        D1E9(2.57, d.u.speed.stw_mps);
        D1E9(3.0, d.u.speed.sog_mps);
    }
    put_bits(pl, 40, 8, 0xFF);
    n2k_decoded_t d = dec_payload(128259, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_SPEED_TYPE_NA, d.u.speed.type);
    put_bits(pl, 40, 8, 9);            /* undefined value */
    d = dec_payload(128259, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_SPEED_TYPE_NA, d.u.speed.type);
    put_bits(pl, 8, 16, 0xFFFF);
    d = dec_payload(128259, pl, 8, ND_OK);
    ASSERT_NAN(d.u.speed.stw_mps);
    /* 0xFFFE is the "error" code */
    put_bits(pl, 8, 16, 0xFFFE);
    d = dec_payload(128259, pl, 8, ND_OK);
    ASSERT_NAN(d.u.speed.stw_mps);
}

static void test_depth_real_negative_offset(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_128267, S_128267_N, &d, &m));
    D1E9(2.08, d.u.depth.depth_m);
    D1E9(-0.001, d.u.depth.offset_m);
    ASSERT_NAN(d.u.depth.range_m);                            /* 0xFF */

    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 8, 32, 1234567);     /* 12345.67 m: needs the full 32 bits */
    put_sbits(pl, 40, 16, 500);
    put_bits(pl, 56, 8, 20);          /* 200 m */
    d = dec_payload(128267, pl, 8, ND_OK);
    D1E6(12345.67, d.u.depth.depth_m);
    D1E9(0.5, d.u.depth.offset_m);
    D1E9(200.0, d.u.depth.range_m);

    payload_na(pl, 8);
    put_signed_na(pl, 40, 16);
    d = dec_payload(128267, pl, 8, ND_OK);
    ASSERT_NAN(d.u.depth.depth_m);
    ASSERT_NAN(d.u.depth.offset_m);
}

static void test_dist_log_real(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_128275, S_128275_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_DIST_LOG, d.kind);
    TEST_ASSERT_FALSE(d.u.dist_log.utc_valid);               /* date/time not sent */
    D1E9(2378524.0, d.u.dist_log.total_m);
    D1E9(889.0, d.u.dist_log.trip_m);

    uint8_t pl[14];
    payload_na(pl, 14);
    put_bits(pl, 0, 16, 18000);
    put_bits(pl, 16, 32, 10 * 36000000ULL / 10);  /* 3600 s in 0.1 ms units */
    d = dec_payload(128275, pl, 14, ND_OK);
    TEST_ASSERT_TRUE(d.u.dist_log.utc_valid);
    TEST_ASSERT_EQUAL_INT64((18000LL * 86400LL + 3600LL) * 1000LL, d.u.dist_log.utc_ms);
    ASSERT_NAN(d.u.dist_log.total_m);
    ASSERT_NAN(d.u.dist_log.trip_m);
}

/* ---- 129025 / 129026 ------------------------------------------------------------------- */

static void test_position_real_negative_longitude(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_129025, S_129025_N, &d, &m));
    D1E9(42.478308, d.u.pos_rapid.lat_deg);
    D1E9(-71.4232898, d.u.pos_rapid.lon_deg);

    uint8_t pl[8];
    put_sbits(pl, 0, 32, -338688000);       /* 33.8688 S */
    put_sbits(pl, 32, 32, 1512093000);      /* 151.2093 E */
    d = dec_payload(129025, pl, 8, ND_OK);
    D1E9(-33.8688, d.u.pos_rapid.lat_deg);
    D1E9(151.2093, d.u.pos_rapid.lon_deg);

    payload_na(pl, 8);
    put_bits(pl, 0, 32, 0x7FFFFFFF);
    put_bits(pl, 32, 32, 0x7FFFFFFF);
    d = dec_payload(129025, pl, 8, ND_OK);
    ASSERT_NAN(d.u.pos_rapid.lat_deg);
    ASSERT_NAN(d.u.pos_rapid.lon_deg);
}

static void test_cog_sog_real_and_hand(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_129026, S_129026_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_COG_SOG, d.kind);
    TEST_ASSERT_EQUAL(N2K_DIR_TRUE, d.u.cog_sog.cog_reference);
    ASSERT_NAN(d.u.cog_sog.cog_rad);                          /* 0xFFFF */
    D1E9(0.0, d.u.cog_sog.sog_mps);

    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 0, 8, 1);
    put_bits(pl, 8, 2, 1);
    put_bits(pl, 16, 16, 31416);
    put_bits(pl, 32, 16, 322);        /* 3.22 m/s ~ 6.26 kn */
    d = dec_payload(129026, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_DIR_MAGNETIC, d.u.cog_sog.cog_reference);
    D1E9(3.1416, d.u.cog_sog.cog_rad);
    D1E9(3.22, d.u.cog_sog.sog_mps);
}

/* ---- 129029 --------------------------------------------------------------------------- */

static void test_gnss_pos_real(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_129029, S_129029_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_GNSS_POS, d.kind);
    const n2k_gnss_pos_t *g = &d.u.gnss_pos;
    TEST_ASSERT_TRUE(g->utc_valid);
    TEST_ASSERT_EQUAL_INT64((16500LL * 86400LL + 17770LL) * 1000LL, g->utc_ms);
    D1E9(42.478308, g->lat_deg);
    D1E9(-71.42328983333333, g->lon_deg);
    D1E6(63.29, g->altitude_m);
    TEST_ASSERT_EQUAL_UINT8(2, g->gnss_type);       /* GPS+GLONASS */
    TEST_ASSERT_EQUAL_UINT8(N2K_GNSS_FIX, g->method);
    TEST_ASSERT_TRUE(g->has_fix);
    TEST_ASSERT_EQUAL_UINT8(0, g->integrity);
    TEST_ASSERT_TRUE(g->sats_valid);
    TEST_ASSERT_EQUAL_UINT8(0, g->sats);
    D1E9(1.9, g->hdop);
    D1E9(3.4, g->pdop);
    D1E9(-33.59, g->geoid_sep_m);                    /* negative */
    TEST_ASSERT_TRUE(g->ref_stations_valid);
    TEST_ASSERT_EQUAL_UINT8(0, g->ref_stations);
    ASSERT_NAN(g->dgnss_age_s);                      /* payload ends before it */
}

static void test_gnss_pos_hand_built_southern_hemisphere(void)
{
    uint8_t pl[47];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 0, 8, 7);
    put_bits(pl, 8, 16, 18000);
    put_bits(pl, 24, 32, 432000000ULL);                 /* 12:00:00 */
    put_sbits(pl, 56, 64, -338688000000000000LL);       /* -33.8688 */
    put_sbits(pl, 120, 64, 1512093000000000000LL);      /* 151.2093 */
    put_sbits(pl, 184, 64, 12345000LL);                 /* 12.345 m */
    put_bits(pl, 248, 4, 8);                            /* Galileo */
    put_bits(pl, 252, 4, 2);                            /* DGNSS fix */
    put_bits(pl, 256, 2, 1);
    put_bits(pl, 264, 8, 11);
    put_sbits(pl, 272, 16, 85);
    put_sbits(pl, 288, 16, 140);
    put_sbits(pl, 304, 32, 2250);
    put_bits(pl, 336, 8, 1);
    put_bits(pl, 344, 4, 0);
    put_bits(pl, 348, 12, 0x123);
    put_bits(pl, 360, 16, 50);
    n2k_decoded_t d = dec_payload(129029, pl, sizeof(pl), ND_OK);
    const n2k_gnss_pos_t *g = &d.u.gnss_pos;
    TEST_ASSERT_EQUAL_UINT8(7, g->sid);
    TEST_ASSERT_TRUE(g->utc_valid);
    TEST_ASSERT_EQUAL_INT64((18000LL * 86400LL + 43200LL) * 1000LL, g->utc_ms);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, -33.8688, g->lat_deg);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 151.2093, g->lon_deg);
    D1E6(12.345, g->altitude_m);
    TEST_ASSERT_EQUAL_UINT8(8, g->gnss_type);
    TEST_ASSERT_EQUAL_UINT8(N2K_GNSS_DGNSS, g->method);
    TEST_ASSERT_TRUE(g->has_fix);
    TEST_ASSERT_EQUAL_UINT8(1, g->integrity);
    TEST_ASSERT_EQUAL_UINT8(11, g->sats);
    D1E9(0.85, g->hdop);
    D1E9(1.4, g->pdop);
    D1E9(22.5, g->geoid_sep_m);
    TEST_ASSERT_EQUAL_UINT8(1, g->ref_stations);
    D1E9(0.5, g->dgnss_age_s);

    /* method "no GNSS" -> no fix */
    put_bits(pl, 252, 4, 0);
    d = dec_payload(129029, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_FALSE(d.u.gnss_pos.has_fix);
    /* estimated (dead reckoning) is not a GNSS fix */
    put_bits(pl, 252, 4, N2K_GNSS_ESTIMATED);
    d = dec_payload(129029, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_FALSE(d.u.gnss_pos.has_fix);
}

static void test_gnss_pos_not_available(void)
{
    uint8_t pl[43];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 252, 4, 0xF);
    put_signed_na(pl, 56, 64);
    put_signed_na(pl, 120, 64);
    put_signed_na(pl, 184, 64);
    put_signed_na(pl, 272, 16);
    put_signed_na(pl, 288, 16);
    put_signed_na(pl, 304, 32);
    n2k_decoded_t d = dec_payload(129029, pl, sizeof(pl), ND_OK);
    const n2k_gnss_pos_t *g = &d.u.gnss_pos;
    TEST_ASSERT_FALSE(g->utc_valid);
    ASSERT_NAN(g->lat_deg);
    ASSERT_NAN(g->lon_deg);
    ASSERT_NAN(g->altitude_m);
    ASSERT_NAN(g->hdop);
    ASSERT_NAN(g->pdop);
    ASSERT_NAN(g->geoid_sep_m);
    TEST_ASSERT_FALSE(g->sats_valid);
    TEST_ASSERT_FALSE(g->ref_stations_valid);
    TEST_ASSERT_FALSE(g->has_fix);
    /* all-ones in a signed field is -1 (a valid value), not "not available" */
    memset(pl, 0xFF, sizeof(pl));
    d = dec_payload(129029, pl, sizeof(pl), ND_OK);
    D1E9(-1e-16, d.u.gnss_pos.lat_deg);
    /* too short */
    n2k_msg_t m = make_msg(129029, 1, pl, 20);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

/* ---- 129539 / 129540 --------------------------------------------------------------------- */

static void test_gnss_dops_real_and_hand(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_129539, S_129539_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_GNSS_DOPS, d.kind);
    TEST_ASSERT_EQUAL_UINT8(3, d.u.gnss_dops.desired_mode);
    TEST_ASSERT_EQUAL_UINT8(2, d.u.gnss_dops.actual_mode);
    D1E9(1.9, d.u.gnss_dops.hdop);
    D1E9(2.8, d.u.gnss_dops.vdop);
    ASSERT_NAN(d.u.gnss_dops.tdop);                           /* 0x7FFF */

    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 8, 3, 1);
    put_bits(pl, 11, 3, 1);
    put_sbits(pl, 16, 16, 120);
    put_sbits(pl, 32, 16, 99);
    put_sbits(pl, 48, 16, 50);
    d = dec_payload(129539, pl, 8, ND_OK);
    D1E9(1.2, d.u.gnss_dops.hdop);
    D1E9(0.99, d.u.gnss_dops.vdop);
    D1E9(0.5, d.u.gnss_dops.tdop);
}

static void test_gnss_sats_real_summary(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_129540, S_129540_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_GNSS_SATS, d.kind);
    const n2k_gnss_sats_t *s = &d.u.gnss_sats;
    TEST_ASSERT_TRUE(s->in_view_valid);
    TEST_ASSERT_EQUAL_UINT8(12, s->sats_in_view);
    TEST_ASSERT_EQUAL_UINT8(12, s->count);
    TEST_ASSERT_EQUAL_UINT8(12, s->n_used);
    TEST_ASSERT_EQUAL_UINT8(12, s->n_snr);
    D1E9(0.0, s->snr_min_db);
    D1E9(33.0, s->snr_max_db);
    D1E9(21.5, s->snr_mean_db);
    TEST_ASSERT_EQUAL_UINT8(1, s->sat[0].prn);
    D1E9(0.733, s->sat[0].elevation_rad);
    D1E9(0.8726, s->sat[0].azimuth_rad);
    D1E9(25.0, s->sat[0].snr_db);
    TEST_ASSERT_EQUAL_UINT8(2, s->sat[0].status);
    TEST_ASSERT_EQUAL_UINT8(15, s->sat[0].system);
    TEST_ASSERT_EQUAL_UINT8(71, s->sat[11].prn);
    D1E9(33.0, s->sat[11].snr_db);
}

static void test_gnss_sats_hand_built_na_snr_and_truncation(void)
{
    uint8_t pl[3 + 12 * 4];
    memset(pl, 0xFF, sizeof(pl));
    put_bits(pl, 0, 8, 1);
    put_bits(pl, 8, 2, 0);
    put_bits(pl, 16, 8, 4);
    const int snr[4] = { 4500, 4600, 0x7FFF, 4450 };
    const int st[4]  = { 2, 5, 0, 1 };
    for (int i = 0; i < 4; i++) {
        unsigned b = 24 + 96u * (unsigned)i;
        put_bits(pl, b, 8, (uint64_t)(10 + i));
        put_sbits(pl, b + 8, 16, 5000 + i);
        put_bits(pl, b + 24, 16, 10000 + i);
        put_sbits(pl, b + 40, 16, snr[i]);
        put_sbits(pl, b + 56, 32, 0);
        put_bits(pl, b + 88, 4, (uint64_t)st[i]);
        put_bits(pl, b + 92, 4, 3);                      /* BeiDou */
    }
    n2k_decoded_t d = dec_payload(129540, pl, sizeof(pl), ND_OK);
    const n2k_gnss_sats_t *s = &d.u.gnss_sats;
    TEST_ASSERT_EQUAL_UINT8(4, s->count);
    TEST_ASSERT_EQUAL_UINT8(2, s->n_used);              /* status 2 and 5 */
    TEST_ASSERT_EQUAL_UINT8(3, s->n_snr);
    D1E9(44.5, s->snr_min_db);
    D1E9(46.0, s->snr_max_db);
    D1E9((45.0 + 46.0 + 44.5) / 3.0, s->snr_mean_db);
    ASSERT_NAN(s->sat[2].snr_db);
    TEST_ASSERT_EQUAL_UINT8(3, s->sat[1].system);
    TEST_ASSERT_EQUAL_UINT8(11, s->sat[1].prn);

    /* announced count larger than the payload: limited by the payload */
    put_bits(pl, 16, 8, 20);
    d = dec_payload(129540, pl, sizeof(pl), ND_OK);
    TEST_ASSERT_EQUAL_UINT8(20, d.u.gnss_sats.sats_in_view);
    TEST_ASSERT_EQUAL_UINT8(4, d.u.gnss_sats.count);    /* limited by the 4 entries in the payload */
}

static void test_gnss_sats_empty_and_not_available(void)
{
    uint8_t pl[3] = { 0, 0xFC, 0xFF };
    n2k_decoded_t d = dec_payload(129540, pl, 3, ND_OK);
    TEST_ASSERT_FALSE(d.u.gnss_sats.in_view_valid);
    TEST_ASSERT_EQUAL_UINT8(0, d.u.gnss_sats.count);
    ASSERT_NAN(d.u.gnss_sats.snr_min_db);
    ASSERT_NAN(d.u.gnss_sats.snr_mean_db);
    pl[2] = 0;
    d = dec_payload(129540, pl, 3, ND_OK);
    TEST_ASSERT_TRUE(d.u.gnss_sats.in_view_valid);
    TEST_ASSERT_EQUAL_UINT8(0, d.u.gnss_sats.sats_in_view);
    n2k_msg_t m = make_msg(129540, 1, pl, 2);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

/* ---- 130306 wind -------------------------------------------------------------------------- */

static void test_wind_real_apparent(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_130306, S_130306_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_WIND, d.kind);
    D1E9(4.02, d.u.wind.speed_mps);
    D1E9(1.973, d.u.wind.angle_rad);
    TEST_ASSERT_EQUAL(N2K_WIND_APPARENT, d.u.wind.reference);
    TEST_ASSERT_TRUE(d.u.wind.angle_relative);

    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_130306_ZG, S_130306_ZG_N, &d, &m));
    D1E9(0.0, d.u.wind.speed_mps);
    D1E9(0.1269, d.u.wind.angle_rad);
    TEST_ASSERT_EQUAL(N2K_WIND_APPARENT, d.u.wind.reference);
}

static void wind_payload(uint8_t *pl, unsigned spd, unsigned ang, unsigned ref)
{
    payload_na(pl, 8);
    put_bits(pl, 0, 8, 0);
    put_bits(pl, 8, 16, spd);
    put_bits(pl, 24, 16, ang);
    put_bits(pl, 40, 3, ref);
}

static void test_wind_reference_variants(void)
{
    uint8_t pl[8];
    n2k_decoded_t d;
    /* angle 5.0 rad (286 deg) = 50000 */
    wind_payload(pl, 1030, 50000, 2);      /* apparent: relative -> (-pi, pi] */
    d = dec_payload(130306, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_WIND_APPARENT, d.u.wind.reference);
    TEST_ASSERT_TRUE(d.u.wind.angle_relative);
    D1E9(5.0 - TWO_PI_, d.u.wind.angle_rad);        /* port side: negative */
    D1E9(10.3, d.u.wind.speed_mps);

    wind_payload(pl, 1030, 50000, 3);      /* true, boat referenced: relative */
    d = dec_payload(130306, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_WIND_TRUE_BOAT, d.u.wind.reference);
    TEST_ASSERT_TRUE(d.u.wind.angle_relative);
    D1E9(5.0 - TWO_PI_, d.u.wind.angle_rad);

    wind_payload(pl, 1030, 50000, 4);      /* true, water referenced: relative */
    d = dec_payload(130306, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_WIND_TRUE_WATER, d.u.wind.reference);
    TEST_ASSERT_TRUE(d.u.wind.angle_relative);
    D1E9(5.0 - TWO_PI_, d.u.wind.angle_rad);

    wind_payload(pl, 1030, 50000, 0);      /* true, ground referenced to north: a bearing */
    d = dec_payload(130306, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_WIND_TRUE_NORTH, d.u.wind.reference);
    TEST_ASSERT_FALSE(d.u.wind.angle_relative);
    D1E9(5.0, d.u.wind.angle_rad);

    wind_payload(pl, 1030, 50000, 1);      /* magnetic: a bearing */
    d = dec_payload(130306, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_WIND_MAGNETIC, d.u.wind.reference);
    TEST_ASSERT_FALSE(d.u.wind.angle_relative);
    D1E9(5.0, d.u.wind.angle_rad);

    for (unsigned r = 5; r <= 7; r++) {    /* undefined values */
        wind_payload(pl, 1030, 50000, r);
        d = dec_payload(130306, pl, 8, ND_OK);
        TEST_ASSERT_EQUAL(N2K_WIND_REF_NA, d.u.wind.reference);
    }
}

static void test_wind_starboard_and_na(void)
{
    uint8_t pl[8];
    wind_payload(pl, 515, 7854, 2);        /* 5.15 m/s, 0.7854 rad = 45 deg starboard */
    n2k_decoded_t d = dec_payload(130306, pl, 8, ND_OK);
    D1E9(5.15, d.u.wind.speed_mps);
    D1E9(0.7854, d.u.wind.angle_rad);

    wind_payload(pl, 515, 31416, 2);       /* exactly 180 deg stays +pi side (3.1416 > pi -> wraps) */
    d = dec_payload(130306, pl, 8, ND_OK);
    TEST_ASSERT_TRUE(fabs(fabs(d.u.wind.angle_rad) - 3.1416) < 1e-3);

    wind_payload(pl, 0xFFFF, 0xFFFF, 2);
    d = dec_payload(130306, pl, 8, ND_OK);
    ASSERT_NAN(d.u.wind.speed_mps);
    ASSERT_NAN(d.u.wind.angle_rad);

    n2k_msg_t m = make_msg(130306, 1, pl, 5);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_decode(&m, &d));
}

/* ---- Environment ---------------------------------------------------------------------------- */

static void test_env_real_130311(void)
{
    n2k_decoded_t d; n2k_msg_t m;
    TEST_ASSERT_EQUAL(ND_OK, load_decode(S_130311, S_130311_N, &d, &m));
    TEST_ASSERT_EQUAL(N2K_K_ENV, d.kind);
    TEST_ASSERT_EQUAL_UINT8(0, d.u.env.temperature_source);   /* sea */
    TEST_ASSERT_EQUAL_UINT8(3, d.u.env.humidity_source);
    D1E9(298.15, d.u.env.temperature_k);
    ASSERT_NAN(d.u.env.humidity_pct);
    ASSERT_NAN(d.u.env.pressure_pa);
}

static void test_env_hand_built(void)
{
    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 0, 8, 3);
    put_bits(pl, 8, 6, 1);              /* outside */
    put_bits(pl, 14, 2, 1);
    put_bits(pl, 16, 16, 28315);        /* 283.15 K */
    put_sbits(pl, 32, 16, 12500);       /* 50 % */
    put_bits(pl, 48, 16, 10132);        /* 1013.2 hPa */
    n2k_decoded_t d = dec_payload(130311, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL_UINT8(1, d.u.env.temperature_source);
    TEST_ASSERT_EQUAL_UINT8(1, d.u.env.humidity_source);
    D1E9(283.15, d.u.env.temperature_k);
    D1E9(50.0, d.u.env.humidity_pct);
    D1E9(1013200.0, d.u.env.pressure_pa);
}

static void test_env_obsolete_130310(void)
{
    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 8, 16, 29000);         /* water 290.00 K */
    put_bits(pl, 24, 16, 0xFFFF);       /* air n/a */
    put_bits(pl, 40, 16, 10050);
    n2k_decoded_t d = dec_payload(130310, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_K_ENV_OLD, d.kind);
    D1E9(290.0, d.u.env_old.water_temp_k);
    ASSERT_NAN(d.u.env_old.air_temp_k);
    D1E9(1005000.0, d.u.env_old.pressure_pa);
}

static void test_temperature_130312_and_130316(void)
{
    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 0, 8, 1);
    put_bits(pl, 8, 8, 2);
    put_bits(pl, 16, 8, 0);             /* sea */
    put_bits(pl, 24, 16, 28870);        /* 288.70 K */
    n2k_decoded_t d = dec_payload(130312, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_K_TEMPERATURE, d.kind);
    TEST_ASSERT_EQUAL_UINT8(2, d.u.temperature.instance);
    TEST_ASSERT_EQUAL_UINT8(0, d.u.temperature.source);
    D1E9(288.7, d.u.temperature.temperature_k);
    ASSERT_NAN(d.u.temperature.set_temperature_k);

    /* extended range: 24 bit, 0.001 K; set temp 16 bit 0.1 K */
    payload_na(pl, 8);
    put_bits(pl, 8, 8, 0);
    put_bits(pl, 16, 8, 14);            /* exhaust gas */
    put_bits(pl, 24, 24, 773150);       /* 773.150 K */
    put_bits(pl, 48, 16, 0xFFFF);
    d = dec_payload(130316, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL_UINT8(14, d.u.temperature.source);
    D1E9(773.15, d.u.temperature.temperature_k);
    ASSERT_NAN(d.u.temperature.set_temperature_k);

    put_bits(pl, 24, 24, 0xFFFFFF);
    d = dec_payload(130316, pl, 8, ND_OK);
    ASSERT_NAN(d.u.temperature.temperature_k);
}

static void test_pressure_130314_signed(void)
{
    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 8, 8, 0);
    put_bits(pl, 16, 8, 0);             /* atmospheric */
    put_sbits(pl, 24, 32, 1013250);     /* 101325.0 Pa */
    n2k_decoded_t d = dec_payload(130314, pl, 8, ND_OK);
    TEST_ASSERT_EQUAL(N2K_K_PRESSURE, d.kind);
    D1E6(101325.0, d.u.pressure.pressure_pa);
    TEST_ASSERT_EQUAL_UINT8(0, d.u.pressure.source);

    put_sbits(pl, 24, 32, -5000);       /* negative gauge pressure */
    d = dec_payload(130314, pl, 8, ND_OK);
    D1E6(-500.0, d.u.pressure.pressure_pa);

    put_bits(pl, 24, 32, 0x7FFFFFFF);
    d = dec_payload(130314, pl, 8, ND_OK);
    ASSERT_NAN(d.u.pressure.pressure_pa);
}

/* ---- Generic behaviour ------------------------------------------------------------------------- */

static void test_unknown_pgn_and_bad_args(void)
{
    uint8_t pl[8] = { 0 };
    n2k_decoded_t d;
    n2k_msg_t m = make_msg(127245, 1, pl, 8);      /* Rudder: not decoded */
    TEST_ASSERT_EQUAL(ND_ERR_NOT_FOUND, n2k_decode(&m, &d));
    TEST_ASSERT_EQUAL(N2K_K_UNKNOWN, d.kind);
    TEST_ASSERT_EQUAL_UINT32(127245, d.pgn);
    TEST_ASSERT_EQUAL(ND_ERR_ARG, n2k_decode(NULL, &d));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, n2k_decode(&m, NULL));
}

static void test_short_payloads_rejected(void)
{
    uint8_t pl[8] = { 0 };
    n2k_decoded_t d;
    const struct { uint32_t pgn; size_t len; } c[] = {
        { 127250, 7 }, { 127251, 4 }, { 127257, 6 }, { 127258, 5 }, { 128259, 5 }, { 128267, 4 },
        { 128275, 9 }, { 129025, 7 }, { 129026, 5 }, { 129539, 7 }, { 130306, 5 }, { 130310, 6 },
        { 130311, 7 }, { 130312, 5 }, { 130314, 6 }, { 130316, 5 }, { 126993, 3 },
    };
    for (size_t i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        n2k_msg_t m = make_msg(c[i].pgn, 1, pl, c[i].len);
        TEST_ASSERT_EQUAL_MESSAGE(ND_ERR_FORMAT, n2k_decode(&m, &d), "short payload accepted");
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_system_time_real_and_na);
    RUN_TEST(test_heartbeat);
    RUN_TEST(test_heading_real_magnetic_with_negative_variation);
    RUN_TEST(test_heading_true_wrap_and_na);
    RUN_TEST(test_rot_real_negative_positive_na);
    RUN_TEST(test_attitude_real_and_negative);
    RUN_TEST(test_variation_real_and_na);
    RUN_TEST(test_speed_real_paddle_wheel);
    RUN_TEST(test_speed_types_and_na);
    RUN_TEST(test_depth_real_negative_offset);
    RUN_TEST(test_dist_log_real);
    RUN_TEST(test_position_real_negative_longitude);
    RUN_TEST(test_cog_sog_real_and_hand);
    RUN_TEST(test_gnss_pos_real);
    RUN_TEST(test_gnss_pos_hand_built_southern_hemisphere);
    RUN_TEST(test_gnss_pos_not_available);
    RUN_TEST(test_gnss_dops_real_and_hand);
    RUN_TEST(test_gnss_sats_real_summary);
    RUN_TEST(test_gnss_sats_hand_built_na_snr_and_truncation);
    RUN_TEST(test_gnss_sats_empty_and_not_available);
    RUN_TEST(test_wind_real_apparent);
    RUN_TEST(test_wind_reference_variants);
    RUN_TEST(test_wind_starboard_and_na);
    RUN_TEST(test_env_real_130311);
    RUN_TEST(test_env_hand_built);
    RUN_TEST(test_env_obsolete_130310);
    RUN_TEST(test_temperature_130312_and_130316);
    RUN_TEST(test_pressure_130314_signed);
    RUN_TEST(test_unknown_pgn_and_bad_args);
    RUN_TEST(test_short_payloads_rejected);
    return UNITY_END();
}
