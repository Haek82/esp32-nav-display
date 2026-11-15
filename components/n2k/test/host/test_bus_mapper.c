/* Mapper: n2k_decoded_t -> bd_set routing for every mapped PGN. */
#include "n2k_bus_test_util.h"
#include "n2k_mapper.h"

#define SRC ND_SRC_N2K(7)
#define NOW 1000

static n2k_mapper_t map;
static int ais_calls;
static n2k_kind_t ais_kind;
static nd_src_t ais_src;

static void ais_cb(const n2k_decoded_t *d, nd_src_t src, nd_time_ms_t now, void *ctx)
{
    (void)now;
    (void)ctx;
    ais_calls++;
    ais_kind = d->kind;
    ais_src  = src;
}

void setUp(void)
{
    bd_init();
    ais_calls = 0;
    n2k_mapper_init(&map, ais_cb, NULL);
}
void tearDown(void) {}

static n2k_decoded_t D(n2k_kind_t k, uint32_t pgn)
{
    n2k_decoded_t d;
    memset(&d, 0, sizeof d);
    d.kind = k;
    d.pgn  = pgn;
    return d;
}

static n2k_wind_t wind(n2k_wind_ref_t ref, double ang, double spd)
{
    n2k_wind_t w;
    memset(&w, 0, sizeof w);
    w.reference = ref;
    w.angle_rad = ang;
    w.speed_mps = spd;
    return w;
}

static bool has(nd_field_t f)
{
    nd_value_t v;
    return bd_get(f, &v);
}

static double val(nd_field_t f)
{
    nd_value_t v;
    TEST_ASSERT_TRUE_MESSAGE(bd_get(f, &v), nd_field_info(f)->key);
    TEST_ASSERT_EQUAL_UINT16(SRC, v.src);
    TEST_ASSERT_EQUAL_UINT64(NOW, v.t);
    return v.v;
}

static int apply(const n2k_decoded_t *d)
{
    return n2k_mapper_apply(&map, d, SRC, NOW);
}

/* ---- 130306: every reference ------------------------------------------------------------------ */

static void test_wind_apparent(void)
{
    n2k_decoded_t d = D(N2K_K_WIND, 130306);
    d.u.wind = wind(N2K_WIND_APPARENT, -0.7, 6.0);
    TEST_ASSERT_EQUAL(2, apply(&d));
    D1E9(-0.7, val(ND_F_AWA));
    D1E9(6.0, val(ND_F_AWS));
    TEST_ASSERT_FALSE(has(ND_F_TWA_EXT));
    TEST_ASSERT_FALSE(has(ND_F_TWS_EXT));
    TEST_ASSERT_FALSE(has(ND_F_TWD_EXT));
    TEST_ASSERT_FALSE(has(ND_F_GWS_EXT));
}

static void test_wind_true_boat_and_water(void)
{
    n2k_decoded_t d = D(N2K_K_WIND, 130306);
    d.u.wind = wind(N2K_WIND_TRUE_BOAT, 0.9, 7.0);
    apply(&d);
    D1E9(0.9, val(ND_F_TWA_EXT));
    D1E9(7.0, val(ND_F_TWS_EXT));
    bd_init();
    d.u.wind = wind(N2K_WIND_TRUE_WATER, -1.2, 8.0);
    apply(&d);
    D1E9(-1.2, val(ND_F_TWA_EXT));
    D1E9(8.0, val(ND_F_TWS_EXT));
    TEST_ASSERT_FALSE(has(ND_F_AWA));
    TEST_ASSERT_FALSE(has(ND_F_AWS));
    TEST_ASSERT_FALSE(has(ND_F_TWD_EXT));
}

static void test_wind_true_north_ground(void)
{
    n2k_decoded_t d = D(N2K_K_WIND, 130306);
    d.u.wind = wind(N2K_WIND_TRUE_NORTH, 4.0, 9.0);
    apply(&d);
    D1E9(4.0, val(ND_F_TWD_EXT));
    D1E9(4.0, val(ND_F_GWD_EXT));
    D1E9(9.0, val(ND_F_GWS_EXT));
    TEST_ASSERT_FALSE(has(ND_F_AWA));
    TEST_ASSERT_FALSE(has(ND_F_TWA_EXT));
    TEST_ASSERT_FALSE(has(ND_F_TWS_EXT));
}

static void test_wind_magnetic_ground_only_speed(void)
{
    n2k_decoded_t d = D(N2K_K_WIND, 130306);
    d.u.wind = wind(N2K_WIND_MAGNETIC, 4.0, 9.0);
    apply(&d);
    D1E9(9.0, val(ND_F_GWS_EXT));
    TEST_ASSERT_FALSE(has(ND_F_TWD_EXT));       /* a magnetic bearing is not stored as true */
    TEST_ASSERT_FALSE(has(ND_F_GWD_EXT));
}

static void test_wind_na_reference_and_nan_values(void)
{
    n2k_decoded_t d = D(N2K_K_WIND, 130306);
    d.u.wind = wind(N2K_WIND_REF_NA, 1.0, 1.0);
    TEST_ASSERT_EQUAL(0, apply(&d));
    d.u.wind = wind(N2K_WIND_APPARENT, NAN, 5.0);
    TEST_ASSERT_EQUAL(1, apply(&d));
    TEST_ASSERT_FALSE(has(ND_F_AWA));            /* NAN is never written */
    D1E9(5.0, val(ND_F_AWS));
}

/* ---- 127250 -------------------------------------------------------------------------------------- */

static void test_heading_magnetic(void)
{
    n2k_decoded_t d = D(N2K_K_HEADING, 127250);
    d.u.heading.heading_rad   = 3.0;
    d.u.heading.deviation_rad = 0.02;
    d.u.heading.variation_rad = -0.1;
    d.u.heading.reference     = N2K_DIR_MAGNETIC;
    TEST_ASSERT_EQUAL(3, apply(&d));
    D1E9(3.0, val(ND_F_HDG_MAG));
    D1E9(0.02, val(ND_F_DEVIATION_SENSOR));
    D1E9(-0.1, val(ND_F_VARIATION_SENSOR));
    TEST_ASSERT_FALSE(has(ND_F_HDG_TRUE_SENSOR));
}

static void test_heading_true(void)
{
    n2k_decoded_t d = D(N2K_K_HEADING, 127250);
    d.u.heading.heading_rad   = 2.0;
    d.u.heading.deviation_rad = NAN;
    d.u.heading.variation_rad = 0.05;
    d.u.heading.reference     = N2K_DIR_TRUE;
    apply(&d);
    D1E9(2.0, val(ND_F_HDG_TRUE_SENSOR));
    D1E9(0.05, val(ND_F_VARIATION_SENSOR));
    TEST_ASSERT_FALSE(has(ND_F_HDG_MAG));
    TEST_ASSERT_FALSE(has(ND_F_DEVIATION_SENSOR));
}

static void test_heading_reference_error_na(void)
{
    n2k_decoded_t d = D(N2K_K_HEADING, 127250);
    d.u.heading.heading_rad   = 2.0;
    d.u.heading.deviation_rad = NAN;
    d.u.heading.variation_rad = NAN;
    d.u.heading.reference     = N2K_DIR_NA;
    TEST_ASSERT_EQUAL(0, apply(&d));
    TEST_ASSERT_FALSE(has(ND_F_HDG_MAG));
    TEST_ASSERT_FALSE(has(ND_F_HDG_TRUE_SENSOR));
}

/* ---- the other motion / water PGNs -------------------------------------------------------------- */

static void test_rot_attitude_variation(void)
{
    n2k_decoded_t d = D(N2K_K_ROT, 127251);
    d.u.rot.rate_rads = -0.01;
    apply(&d);
    D1E9(-0.01, val(ND_F_ROT));
    d = D(N2K_K_ATTITUDE, 127257);
    d.u.attitude.yaw_rad = 1.0;
    d.u.attitude.pitch_rad = 0.03;
    d.u.attitude.roll_rad = -0.2;
    TEST_ASSERT_EQUAL(2, apply(&d));
    D1E9(0.03, val(ND_F_PITCH));
    D1E9(-0.2, val(ND_F_ROLL));
    d = D(N2K_K_VARIATION, 127258);
    d.u.variation.variation_rad = 0.07;
    apply(&d);
    D1E9(0.07, val(ND_F_VARIATION_SENSOR));
}

static void test_speed_depth_log(void)
{
    n2k_decoded_t d = D(N2K_K_SPEED, 128259);
    d.u.speed.stw_mps = 3.2;
    d.u.speed.sog_mps = NAN;
    TEST_ASSERT_EQUAL(1, apply(&d));
    D1E9(3.2, val(ND_F_STW));

    d = D(N2K_K_DEPTH, 128267);
    d.u.depth.depth_m = 7.4;
    d.u.depth.offset_m = 0.35;
    d.u.depth.range_m = NAN;
    TEST_ASSERT_EQUAL(2, apply(&d));
    D1E9(7.4, val(ND_F_DEPTH_TRANSDUCER));
    D1E9(0.35, val(ND_F_DEPTH_OFFSET_SENSOR));

    d = D(N2K_K_DIST_LOG, 128275);
    d.u.dist_log.total_m = 123456.0;
    d.u.dist_log.trip_m = 1852.0;
    TEST_ASSERT_EQUAL(2, apply(&d));
    D1E9(123456.0, val(ND_F_LOG_TOTAL));
    D1E9(1852.0, val(ND_F_LOG_TRIP));
}

/* ---- GNSS ----------------------------------------------------------------------------------------- */

static void test_position_and_cog_sog(void)
{
    n2k_decoded_t d = D(N2K_K_POS_RAPID, 129025);
    d.u.pos_rapid.lat_deg = 60.15;
    d.u.pos_rapid.lon_deg = 24.95;
    TEST_ASSERT_EQUAL(2, apply(&d));
    D1E9(60.15, val(ND_F_GNSS_LAT));
    D1E9(24.95, val(ND_F_GNSS_LON));
    d.u.pos_rapid.lat_deg = NAN;
    TEST_ASSERT_EQUAL(0, apply(&d));

    d = D(N2K_K_COG_SOG, 129026);
    d.u.cog_sog.cog_reference = N2K_DIR_TRUE;
    d.u.cog_sog.cog_rad = 1.1;
    d.u.cog_sog.sog_mps = 2.5;
    TEST_ASSERT_EQUAL(2, apply(&d));
    D1E9(1.1, val(ND_F_GNSS_COG));
    D1E9(2.5, val(ND_F_GNSS_SOG));

    bd_init();
    d.u.cog_sog.cog_reference = N2K_DIR_MAGNETIC;      /* COG is a true bearing field: not stored */
    TEST_ASSERT_EQUAL(1, apply(&d));
    TEST_ASSERT_FALSE(has(ND_F_GNSS_COG));
    D1E9(2.5, val(ND_F_GNSS_SOG));
}

static void test_gnss_position_data(void)
{
    n2k_decoded_t d = D(N2K_K_GNSS_POS, 129029);
    n2k_gnss_pos_t *g = &d.u.gnss_pos;
    g->utc_valid = true;
    g->utc_ms = 1700000000123LL;
    g->lat_deg = -33.8;
    g->lon_deg = 151.2;
    g->altitude_m = 12.5;
    g->method = N2K_GNSS_DGNSS;
    g->sats_valid = true;
    g->sats = 11;
    g->hdop = 0.9;
    g->pdop = 1.4;
    TEST_ASSERT_EQUAL(8, apply(&d));
    D1E9(-33.8, val(ND_F_GNSS_LAT));
    D1E9(151.2, val(ND_F_GNSS_LON));
    D1E9(2.0, val(ND_F_GNSS_FIX_TYPE));
    D1E9(11.0, val(ND_F_GNSS_SATS));
    D1E9(0.9, val(ND_F_GNSS_HDOP));
    D1E9(1.4, val(ND_F_GNSS_PDOP));
    D1E9(12.5, val(ND_F_GNSS_ALT));
    D1E9(1700000000123.0, val(ND_F_GNSS_UTC));

    bd_init();
    memset(g, 0, sizeof *g);
    g->lat_deg = g->lon_deg = g->altitude_m = g->hdop = g->pdop = NAN;
    g->method = 15;                                    /* n/a */
    TEST_ASSERT_EQUAL(0, apply(&d));
}

static void test_gnss_dops_and_sats(void)
{
    n2k_decoded_t d = D(N2K_K_GNSS_DOPS, 129539);
    d.u.gnss_dops.hdop = 1.1;
    d.u.gnss_dops.vdop = 2.0;
    d.u.gnss_dops.tdop = NAN;
    TEST_ASSERT_EQUAL(1, apply(&d));
    D1E9(1.1, val(ND_F_GNSS_HDOP));

    d = D(N2K_K_GNSS_SATS, 129540);
    d.u.gnss_sats.in_view_valid = true;
    d.u.gnss_sats.sats_in_view = 14;
    d.u.gnss_sats.n_snr = 12;
    d.u.gnss_sats.snr_min_db = 22.0;
    d.u.gnss_sats.snr_max_db = 47.0;
    TEST_ASSERT_EQUAL(3, apply(&d));
    D1E9(14.0, val(ND_F_GNSS_SATS_VIEW));
    D1E9(22.0, val(ND_F_GNSS_SNR_MIN));
    D1E9(47.0, val(ND_F_GNSS_SNR_MAX));

    bd_init();
    d.u.gnss_sats.n_snr = 0;
    d.u.gnss_sats.snr_min_db = d.u.gnss_sats.snr_max_db = NAN;
    TEST_ASSERT_EQUAL(1, apply(&d));
    TEST_ASSERT_FALSE(has(ND_F_GNSS_SNR_MIN));
}

/* ---- time references -------------------------------------------------------------------------------- */

static void test_system_time_and_ais_base_utc(void)
{
    n2k_decoded_t d = D(N2K_K_SYSTEM_TIME, 126992);
    d.u.system_time.utc_valid = true;
    d.u.system_time.utc_ms = 1700000001000LL;
    TEST_ASSERT_EQUAL(1, apply(&d));
    D1E9(1700000001000.0, val(ND_F_N2K_SYS_UTC));
    d.u.system_time.utc_valid = false;
    bd_init();
    TEST_ASSERT_EQUAL(0, apply(&d));

    d = D(N2K_K_AIS_UTC, 129793);
    d.u.ais_utc.mmsi = 2288213;
    d.u.ais_utc.utc_valid = true;
    d.u.ais_utc.utc_ms = 1500000000000LL;
    TEST_ASSERT_EQUAL(1, apply(&d));
    D1E9(1500000000000.0, val(ND_F_AIS_BASE_UTC));
    TEST_ASSERT_EQUAL(1, ais_calls);                   /* also offered to the AIS component */
    TEST_ASSERT_EQUAL(N2K_K_AIS_UTC, ais_kind);
}

/* ---- environment ------------------------------------------------------------------------------------- */

static void test_temperatures_by_source(void)
{
    n2k_decoded_t d = D(N2K_K_TEMPERATURE, 130312);
    d.u.temperature.source = 0;                        /* sea */
    d.u.temperature.temperature_k = 290.15;
    TEST_ASSERT_EQUAL(1, apply(&d));
    D1E9(290.15, val(ND_F_WATER_TEMP));
    d.u.temperature.source = 1;                        /* outside */
    d.u.temperature.temperature_k = 285.15;
    apply(&d);
    D1E9(285.15, val(ND_F_AIR_TEMP));
    bd_init();
    d.u.temperature.source = 3;                        /* engine room: not mapped */
    TEST_ASSERT_EQUAL(0, apply(&d));
    d.u.temperature.source = 2;                        /* inside: not mapped */
    TEST_ASSERT_EQUAL(0, apply(&d));
    TEST_ASSERT_FALSE(has(ND_F_WATER_TEMP));
    TEST_ASSERT_FALSE(has(ND_F_AIR_TEMP));

    d = D(N2K_K_TEMPERATURE, 130316);                   /* extended range, same struct */
    d.u.temperature.source = 0;
    d.u.temperature.temperature_k = 280.0;
    apply(&d);
    D1E9(280.0, val(ND_F_WATER_TEMP));
}

static void test_environment_pgns(void)
{
    n2k_decoded_t d = D(N2K_K_ENV, 130311);
    d.u.env.temperature_source = 1;
    d.u.env.temperature_k = 288.0;
    d.u.env.pressure_pa = 101300.0;
    TEST_ASSERT_EQUAL(2, apply(&d));
    D1E9(288.0, val(ND_F_AIR_TEMP));
    D1E9(101300.0, val(ND_F_PRESSURE));

    bd_init();
    d = D(N2K_K_ENV_OLD, 130310);
    d.u.env_old.water_temp_k = 287.0;
    d.u.env_old.air_temp_k = NAN;
    d.u.env_old.pressure_pa = 100000.0;
    TEST_ASSERT_EQUAL(2, apply(&d));
    D1E9(287.0, val(ND_F_WATER_TEMP));
    D1E9(100000.0, val(ND_F_PRESSURE));
    TEST_ASSERT_FALSE(has(ND_F_AIR_TEMP));

    bd_init();
    d = D(N2K_K_PRESSURE, 130314);
    d.u.pressure.source = 0;
    d.u.pressure.pressure_pa = 99000.0;
    TEST_ASSERT_EQUAL(1, apply(&d));
    D1E9(99000.0, val(ND_F_PRESSURE));
    bd_init();
    d.u.pressure.source = 1;                           /* water pressure: not the barometer */
    TEST_ASSERT_EQUAL(0, apply(&d));
}

/* ---- AIS: callback only -------------------------------------------------------------------------------- */

static void test_ais_pgns_go_to_callback_not_fields(void)
{
    n2k_decoded_t d = D(N2K_K_AIS_POS, 129038);
    d.u.ais_pos.mmsi = 123456789;
    TEST_ASSERT_EQUAL(0, apply(&d));
    TEST_ASSERT_EQUAL(1, ais_calls);
    TEST_ASSERT_EQUAL(N2K_K_AIS_POS, ais_kind);
    TEST_ASSERT_EQUAL_UINT16(SRC, ais_src);
    d = D(N2K_K_AIS_ATON, 129041);
    apply(&d);
    TEST_ASSERT_EQUAL(N2K_K_AIS_ATON, ais_kind);
    d = D(N2K_K_AIS_STATIC, 129794);
    apply(&d);
    TEST_ASSERT_EQUAL(N2K_K_AIS_STATIC, ais_kind);
    TEST_ASSERT_EQUAL(3, ais_calls);
    TEST_ASSERT_EQUAL_UINT32(3, map.ais_msgs);
    for (int f = 0; f < ND_F_COUNT; f++) {
        TEST_ASSERT_FALSE(has((nd_field_t)f));
    }
}

static void test_non_data_kinds_do_nothing(void)
{
    n2k_decoded_t d = D(N2K_K_HEARTBEAT, 126993);
    TEST_ASSERT_EQUAL(0, apply(&d));
    d = D(N2K_K_PRODUCT_INFO, 126996);
    TEST_ASSERT_EQUAL(0, apply(&d));
    d = D(N2K_K_ISO_REQUEST, 59904);
    TEST_ASSERT_EQUAL(0, apply(&d));
    TEST_ASSERT_EQUAL(0, ais_calls);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_wind_apparent);
    RUN_TEST(test_wind_true_boat_and_water);
    RUN_TEST(test_wind_true_north_ground);
    RUN_TEST(test_wind_magnetic_ground_only_speed);
    RUN_TEST(test_wind_na_reference_and_nan_values);
    RUN_TEST(test_heading_magnetic);
    RUN_TEST(test_heading_true);
    RUN_TEST(test_heading_reference_error_na);
    RUN_TEST(test_rot_attitude_variation);
    RUN_TEST(test_speed_depth_log);
    RUN_TEST(test_position_and_cog_sog);
    RUN_TEST(test_gnss_position_data);
    RUN_TEST(test_gnss_dops_and_sats);
    RUN_TEST(test_system_time_and_ais_base_utc);
    RUN_TEST(test_temperatures_by_source);
    RUN_TEST(test_environment_pgns);
    RUN_TEST(test_ais_pgns_go_to_callback_not_fields);
    RUN_TEST(test_non_data_kinds_do_nothing);
    return UNITY_END();
}
