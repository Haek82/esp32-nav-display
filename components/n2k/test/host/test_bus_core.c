/* Whole pipeline: CAN frames -> fast packet -> decode -> registry / monitor / node / mapper. */
#include "n2k_bus_test_util.h"
#include "n2k_core.h"

static n2k_core_t core;
static txcap_t cap;
static evcap_t ev;
static n2k_core_config_t cfg;

typedef struct {
    int           n;
    n2k_kind_t    kind[8];
    uint32_t      mmsi[8];
    nd_src_t      src[8];
} aiscap_t;
static aiscap_t ais;

static void ais_cb(const n2k_decoded_t *d, nd_src_t src, nd_time_ms_t now, void *ctx)
{
    aiscap_t *a = ctx;
    (void)now;
    if (a->n < 8) {
        a->kind[a->n] = d->kind;
        a->src[a->n]  = src;
        a->mmsi[a->n] = d->kind == N2K_K_AIS_POS ? d->u.ais_pos.mmsi
                      : d->kind == N2K_K_AIS_STATIC ? d->u.ais_static.mmsi
                      : d->kind == N2K_K_AIS_UTC ? d->u.ais_utc.mmsi : 0;
    }
    a->n++;
}

static void make_core(bool listen_only)
{
    memset(&cap, 0, sizeof cap);
    memset(&ev, 0, sizeof ev);
    memset(&ais, 0, sizeof ais);
    n2k_core_config_default(&cfg);
    cfg.node.listen_only = listen_only;
    cfg.tx = cap_tx;       cfg.tx_ctx = &cap;
    cfg.sink = cap_ev;     cfg.sink_ctx = &ev;
    cfg.ais_fn = ais_cb;   cfg.ais_ctx = &ais;
    n2k_core_init(&core, &cfg);
}

void setUp(void) { bd_init(); }
void tearDown(void) {}

static void test_ais_callback_path_with_real_frames(void)
{
    make_core(true);
    feed_samples(&core, S_129038_A, S_129038_A_N, 1000);      /* class A position, fast packet */
    feed_samples(&core, S_129039, S_129039_N, 1010);          /* class B position */
    feed_samples(&core, S_129794, S_129794_N, 1020);          /* static and voyage */
    feed_samples(&core, S_129793, S_129793_N, 1030);          /* base station UTC */
    TEST_ASSERT_EQUAL(4, ais.n);
    TEST_ASSERT_EQUAL(N2K_K_AIS_POS, ais.kind[0]);
    TEST_ASSERT_EQUAL_UINT32(250428000, ais.mmsi[0]);
    TEST_ASSERT_EQUAL(N2K_K_AIS_POS, ais.kind[1]);
    TEST_ASSERT_EQUAL(N2K_K_AIS_STATIC, ais.kind[2]);
    TEST_ASSERT_EQUAL(N2K_K_AIS_UTC, ais.kind[3]);
    TEST_ASSERT_TRUE(ND_SRC_IS_N2K(ais.src[0]));
    /* AIS does not become boat-data fields, except the base station time */
    nd_value_t v;
    TEST_ASSERT_TRUE(bd_get(ND_F_AIS_BASE_UTC, &v));
    D1E9((17395.0 * 86400.0 + 56871.0) * 1000.0, v.v);
    TEST_ASSERT_FALSE(bd_get(ND_F_GNSS_LAT, &v));
    /* the AIS 350 shows up as one device per source address, with PGN lists */
    TEST_ASSERT_TRUE(n2k_reg_count(&core.reg) >= 1);
    TEST_ASSERT_NOT_NULL(n2k_mon_find(&core.mon, 129038, n2k_id_decode(S_129038_A[0].can_id).source));
}

static void test_provisional_source_index_survives_claim(void)
{
    make_core(true);
    uint8_t pl[8];
    payload_na(pl, 8);
    put_bits(pl, 0, 8, 0);
    put_bits(pl, 8, 16, 500);
    put_bits(pl, 24, 16, 10000);
    put_bits(pl, 40, 3, 2);
    feed_pgn(&core, 130306, 0x33, 0xFF, pl, 8, 100);          /* before any claim: provisional entry */
    nd_value_t v;
    TEST_ASSERT_TRUE(bd_get(ND_F_AWA, &v));
    nd_src_t before = v.src;
    TEST_ASSERT_TRUE(ND_SRC_IS_N2K(before));
    D1E9(1.0, v.v);
    D1E9(5.0, (bd_get(ND_F_AWS, &v), v.v));

    uint8_t cl[8];
    n2k_enc_address_claim(cl, test_name(42));
    feed_pgn(&core, 60928, 0x33, 0xFF, cl, 8, 200);
    int idx = n2k_reg_find_by_name(&core.reg, test_name(42));
    TEST_ASSERT_EQUAL(ND_SRC_INDEX(before), idx);              /* same handle: source selection by NAME holds */

    /* the device renumbers: data keep the same source id */
    feed_pgn(&core, 60928, 0x44, 0xFF, cl, 8, 5000);
    TEST_ASSERT_EQUAL(1, ev_count(&ev, ND_EV_N2K_ADDRESS_CHANGED));
    put_bits(pl, 24, 16, 20000);
    feed_pgn(&core, 130306, 0x44, 0xFF, pl, 8, 5100);
    bd_get(ND_F_AWA, &v);
    TEST_ASSERT_EQUAL_UINT16(before, v.src);
    D1E9(2.0, v.v);
}

static void test_registry_product_info_and_monitor(void)
{
    make_core(true);
    feed_samples(&core, S_126996_GARMIN, S_126996_GARMIN_N, 500);
    uint8_t src = n2k_id_decode(S_126996_GARMIN[0].can_id).source;
    int idx = n2k_reg_find_by_addr(&core.reg, src);
    TEST_ASSERT_TRUE(idx >= 0);
    TEST_ASSERT_TRUE(core.reg.dev[idx].has_product);
    TEST_ASSERT_TRUE(strlen(core.reg.dev[idx].product.model_id) > 0);
    const n2k_mon_entry_t *e = n2k_mon_find(&core.mon, 126996, src);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_TRUE(e->fast_packet);
    TEST_ASSERT_EQUAL_UINT8(134, e->len);
}

static void test_real_claim_creates_named_entry(void)
{
    make_core(true);
    feed_samples(&core, S_60928, S_60928_N, 100);
    int idx = n2k_reg_find_by_addr(&core.reg, 204);
    TEST_ASSERT_TRUE(idx >= 0);
    TEST_ASSERT_TRUE(core.reg.dev[idx].has_name);
    TEST_ASSERT_EQUAL_UINT16(1851, core.reg.dev[idx].name_info.manufacturer_code);
}

static void test_listen_only_core_never_transmits(void)
{
    make_core(true);
    TEST_ASSERT_EQUAL(ND_ERR_STATE, n2k_core_start(&core, 0));
    /* requests aimed at every possible address, conflicting claims, a long run */
    static const uint32_t pgns[] = { 60928, 126996, 126464, 127250 };
    for (size_t i = 0; i < sizeof pgns / sizeof pgns[0]; i++) {
        uint8_t rq[3];
        n2k_enc_iso_request(rq, pgns[i]);
        feed_pgn(&core, 59904, 0x20, 0xFF, rq, 3, 100);
        feed_pgn(&core, 59904, 0x20, 0x80, rq, 3, 100);
    }
    uint8_t cl[8];
    n2k_enc_address_claim(cl, 1);
    feed_pgn(&core, 60928, 0x80, 0xFF, cl, 8, 200);
    for (nd_time_ms_t t = 0; t < 300000; t += 100) {
        n2k_core_tick(&core, t);
    }
    TEST_ASSERT_EQUAL(ND_ERR_STATE, n2k_core_request_device_info(&core, 300000));
    TEST_ASSERT_EQUAL(0, cap.n);
    TEST_ASSERT_EQUAL_UINT32(0, core.stats.tx_frames);
    for (int i = 0; i < N2K_REG_MAX; i++) {
        TEST_ASSERT_FALSE(core.reg.dev[i].used && core.reg.dev[i].is_self);   /* we are not on the bus */
    }
}

static void test_normal_mode_lists_itself_and_answers(void)
{
    make_core(false);
    TEST_ASSERT_EQUAL(ND_OK, n2k_core_start(&core, 1000));
    n2k_core_tick(&core, 1250);
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMED, core.node.state);
    int self = core.self_idx;
    TEST_ASSERT_TRUE(self >= 0);
    TEST_ASSERT_TRUE(core.reg.dev[self].is_self);
    TEST_ASSERT_EQUAL_UINT8(0x80, core.reg.dev[self].address);
    TEST_ASSERT_TRUE(core.reg.dev[self].has_product);
    TEST_ASSERT_EQUAL_UINT32(cap.n, core.stats.tx_frames);       /* TX counted in the bus statistics */
    TEST_ASSERT_TRUE(cap.n >= 4);

    cap.n = 0;
    uint8_t rq[3];
    n2k_enc_iso_request(rq, 126996);
    feed_pgn(&core, 59904, 0x20, 0xFF, rq, 3, 2000);              /* someone asks everyone for product info */
    n2k_msg_t m[2];
    TEST_ASSERT_EQUAL(1, reassemble(&cap, 0, m, 2));
    TEST_ASSERT_EQUAL_UINT32(126996, m[0].id.pgn);
    /* the requester became a provisional device */
    TEST_ASSERT_TRUE(n2k_reg_find_by_addr(&core.reg, 0x20) >= 0);
}

static void test_conflict_through_the_pipeline(void)
{
    make_core(false);
    n2k_core_start(&core, 0);
    n2k_core_tick(&core, 250);
    cap.n = 0;
    uint8_t cl[8];
    n2k_enc_address_claim(cl, core.node.name - 1);                /* a stronger NAME takes 0x80 */
    feed_pgn(&core, 60928, 0x80, 0xFF, cl, 8, 3000);
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMING, core.node.state);
    TEST_ASSERT_NOT_EQUAL(0x80, core.node.address);
    TEST_ASSERT_EQUAL_UINT8(core.node.address, core.reg.dev[core.self_idx].address);   /* "THIS" followed */
    TEST_ASSERT_EQUAL_UINT8(0x80, core.reg.dev[n2k_reg_find_by_name(&core.reg, core.node.name - 1)].address);
}

static void test_mode_switch_runtime(void)
{
    make_core(false);
    n2k_core_start(&core, 0);
    n2k_core_tick(&core, 250);
    n2k_core_set_listen_only(&core, true);
    cap.n = 0;
    for (nd_time_ms_t t = 300; t < 200000; t += 100) {
        n2k_core_tick(&core, t);
    }
    TEST_ASSERT_EQUAL(0, cap.n);
    TEST_ASSERT_EQUAL(ND_ERR_STATE, n2k_core_request_device_info(&core, 200000));
}

static void test_bad_frames_and_decode_errors(void)
{
    make_core(true);
    uint8_t d[8] = { 1, 2, 3 };
    n2k_can_frame_t f = n2k_frame_make(2, 127250, 0x05, 0xFF, d, 3);   /* heading with a 3 byte payload */
    n2k_core_on_frame(&core, f.id, f.data, f.len, 100);
    TEST_ASSERT_EQUAL_UINT32(1, core.decode_errors);
    TEST_ASSERT_EQUAL_UINT32(1, core.stats.rx_frames);
    nd_value_t v;
    TEST_ASSERT_FALSE(bd_get(ND_F_HDG_MAG, &v));
    n2k_core_on_frame(&core, 0x18EEFFFF, d, 8, 100);                    /* source 255 is invalid */
    TEST_ASSERT_EQUAL(1, n2k_reg_count(&core.reg));
}

static void test_tick_runs_registry_and_stats(void)
{
    make_core(true);
    uint8_t pl[8] = { 0 };
    for (nd_time_ms_t t = 0; t < 1000; t += 10) {
        feed_pgn(&core, 127250, 0x05, 0xFF, pl, 8, t);
        n2k_core_tick(&core, t);
    }
    n2k_core_tick(&core, 1000);
    TEST_ASSERT_DOUBLE_WITHIN(2.0, 100.0, core.stats.fps);
    TEST_ASSERT_TRUE(core.stats.load_pct > 5.0 && core.stats.load_pct < 8.0);
    n2k_core_tick(&core, 1000 + 60001);
    TEST_ASSERT_EQUAL(1, ev_count(&ev, ND_EV_N2K_DEVICE_GONE));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ais_callback_path_with_real_frames);
    RUN_TEST(test_provisional_source_index_survives_claim);
    RUN_TEST(test_registry_product_info_and_monitor);
    RUN_TEST(test_real_claim_creates_named_entry);
    RUN_TEST(test_listen_only_core_never_transmits);
    RUN_TEST(test_normal_mode_lists_itself_and_answers);
    RUN_TEST(test_conflict_through_the_pipeline);
    RUN_TEST(test_mode_switch_runtime);
    RUN_TEST(test_bad_frames_and_decode_errors);
    RUN_TEST(test_tick_runs_registry_and_stats);
    return UNITY_END();
}
