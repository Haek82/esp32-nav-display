/* Own node: address claim, conflicts, ISO request responses, heartbeat, listen-only silence. */
#include "n2k_bus_test_util.h"
#include "n2k_node.h"

static n2k_node_t node;
static txcap_t cap;
static n2k_node_config_t cfg;

void setUp(void)
{
    memset(&cap, 0, sizeof cap);
    n2k_node_config_default(&cfg);
    cfg.listen_only = false;
}
void tearDown(void) {}

static void start_node(void)
{
    n2k_node_init(&node, &cfg, cap_tx, &cap);
}

static void claimed_node(nd_time_ms_t t0)
{
    start_node();
    TEST_ASSERT_EQUAL(ND_OK, n2k_node_start(&node, t0));
    n2k_node_tick(&node, t0 + 250);
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMED, node.state);
}

static void test_name_per_spec(void)
{
    n2k_name_t n = n2k_name_decode(n2k_node_name(&cfg));
    TEST_ASSERT_EQUAL_UINT8(4, n.industry_group);          /* marine */
    TEST_ASSERT_EQUAL_UINT8(120, n.device_class);          /* display */
    TEST_ASSERT_EQUAL_UINT8(130, n.device_function);
    TEST_ASSERT_TRUE(n.arbitrary_address);
    TEST_ASSERT_TRUE(cfg.preferred_address >= 0x80);
}

static void test_claim_sequence(void)
{
    start_node();
    TEST_ASSERT_EQUAL(ND_OK, n2k_node_start(&node, 1000));
    TEST_ASSERT_EQUAL(1, cap.n);
    n2k_id_t id = frame_id(&cap.f[0]);
    TEST_ASSERT_EQUAL_UINT32(60928, id.pgn);
    TEST_ASSERT_EQUAL_UINT8(0x80, id.source);
    TEST_ASSERT_EQUAL_UINT8(0xFF, id.dest);
    TEST_ASSERT_EQUAL_UINT8(6, id.priority);
    TEST_ASSERT_EQUAL_UINT64(node.name, n2k_name_from_bytes(cap.f[0].data));
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMING, node.state);

    n2k_node_tick(&node, 1249);
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMING, node.state);
    TEST_ASSERT_EQUAL(1, cap.n);

    n2k_node_tick(&node, 1250);
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMED, node.state);
    /* then: ask everyone for 60928 and 126996 (F-N2K-3), first heartbeat */
    TEST_ASSERT_EQUAL(4, cap.n);
    TEST_ASSERT_EQUAL_UINT32(59904, frame_id(&cap.f[1]).pgn);
    TEST_ASSERT_EQUAL_UINT8(0xFF, frame_id(&cap.f[1]).dest);
    TEST_ASSERT_EQUAL_UINT8(60928 & 0xFF, cap.f[1].data[0]);
    TEST_ASSERT_EQUAL_UINT8((60928 >> 8) & 0xFF, cap.f[1].data[1]);
    TEST_ASSERT_EQUAL_UINT32(59904, frame_id(&cap.f[2]).pgn);
    TEST_ASSERT_EQUAL_UINT8(126996 & 0xFF, cap.f[2].data[0]);
    TEST_ASSERT_EQUAL_UINT8((126996 >> 8) & 0xFF, cap.f[2].data[1]);
    TEST_ASSERT_EQUAL_UINT8((126996 >> 16) & 0xFF, cap.f[2].data[2]);
    TEST_ASSERT_EQUAL_UINT32(126993, frame_id(&cap.f[3]).pgn);
}

static void test_no_ask_everyone_when_disabled(void)
{
    cfg.request_all_on_claim = false;
    claimed_node(0);
    for (int i = 0; i < cap.n; i++) {
        TEST_ASSERT_NOT_EQUAL(59904, frame_id(&cap.f[i]).pgn);
    }
}

static void test_conflict_we_win_defends(void)
{
    claimed_node(0);
    int before = cap.n;
    n2k_node_on_claim(&node, 0x80, node.name + 1, 5000);   /* higher NAME = lower priority */
    TEST_ASSERT_EQUAL(before + 1, cap.n);
    TEST_ASSERT_EQUAL_UINT32(60928, frame_id(&cap.f[before]).pgn);
    TEST_ASSERT_EQUAL_UINT8(0x80, frame_id(&cap.f[before]).source);
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMED, node.state);
    TEST_ASSERT_EQUAL_UINT8(0x80, node.address);
}

static void test_conflict_we_lose_moves_to_new_address(void)
{
    claimed_node(0);
    int before = cap.n;
    n2k_node_on_claim(&node, 0x81, test_name(1), 4000);    /* a neighbour on 0x81 */
    n2k_node_on_claim(&node, 0x80, node.name - 1, 5000);   /* lower NAME wins 0x80 */
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMING, node.state);
    TEST_ASSERT_EQUAL_UINT8(0x82, node.address);           /* next free after 0x80, 0x81 is used */
    TEST_ASSERT_EQUAL(before + 1, cap.n);
    n2k_id_t id = frame_id(&cap.f[before]);
    TEST_ASSERT_EQUAL_UINT32(60928, id.pgn);
    TEST_ASSERT_EQUAL_UINT8(0x82, id.source);
    n2k_node_tick(&node, 5249);
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMING, node.state);
    n2k_node_tick(&node, 5250);
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMED, node.state);
    TEST_ASSERT_EQUAL_UINT32(1, node.conflicts);
}

static void test_claim_of_other_address_is_no_conflict(void)
{
    claimed_node(0);
    int before = cap.n;
    n2k_node_on_claim(&node, 0x40, node.name - 1, 5000);
    TEST_ASSERT_EQUAL(before, cap.n);
    TEST_ASSERT_EQUAL(N2K_NODE_CLAIMED, node.state);
}

static void test_cannot_claim_when_not_arbitrary(void)
{
    cfg.arbitrary_address = false;
    claimed_node(0);
    int before = cap.n;
    n2k_node_on_claim(&node, 0x80, node.name - 1, 5000);
    TEST_ASSERT_EQUAL(N2K_NODE_CANNOT_CLAIM, node.state);
    TEST_ASSERT_EQUAL(before + 1, cap.n);
    TEST_ASSERT_EQUAL_UINT8(N2K_ADDR_NULL, frame_id(&cap.f[before]).source);   /* "cannot claim" from 254 */
    TEST_ASSERT_EQUAL_UINT32(60928, frame_id(&cap.f[before]).pgn);

    /* a request for the claim is answered from 254, nothing else is sent, no heartbeat */
    before = cap.n;
    n2k_node_on_request(&node, 0x20, 0xFF, 60928, 6000);
    TEST_ASSERT_EQUAL(before + 1, cap.n);
    TEST_ASSERT_EQUAL_UINT8(N2K_ADDR_NULL, frame_id(&cap.f[before]).source);
    n2k_node_on_request(&node, 0x20, 0xFF, 126996, 6000);
    n2k_node_tick(&node, 200000);
    TEST_ASSERT_EQUAL(before + 1, cap.n);
}

static void test_cannot_claim_when_no_free_address(void)
{
    claimed_node(0);
    for (int a = 128; a <= 247; a++) {
        if (a != 0x80) {
            n2k_node_on_claim(&node, (uint8_t)a, node.name + 1, 1000);   /* all lower priority than us */
        }
    }
    int before = cap.n;
    n2k_node_on_claim(&node, 0x80, node.name - 1, 5000);
    TEST_ASSERT_EQUAL(N2K_NODE_CANNOT_CLAIM, node.state);
    TEST_ASSERT_EQUAL(before + 1, cap.n);
    TEST_ASSERT_EQUAL_UINT8(N2K_ADDR_NULL, frame_id(&cap.f[before]).source);
}

static void test_request_claim_answered(void)
{
    claimed_node(0);
    cap.n = 0;
    n2k_node_on_request(&node, 0x20, 0xFF, 60928, 3000);
    TEST_ASSERT_EQUAL(1, cap.n);
    TEST_ASSERT_EQUAL_UINT32(60928, frame_id(&cap.f[0]).pgn);
    TEST_ASSERT_EQUAL_UINT8(0x80, frame_id(&cap.f[0]).source);
    cap.n = 0;
    n2k_node_on_request(&node, 0x20, 0x80, 60928, 3000);        /* addressed to us */
    TEST_ASSERT_EQUAL(1, cap.n);
    cap.n = 0;
    n2k_node_on_request(&node, 0x20, 0x44, 60928, 3000);        /* addressed to someone else */
    TEST_ASSERT_EQUAL(0, cap.n);
}

static void test_request_product_info_answered(void)
{
    strcpy(cfg.product.model_id, "NavDisp");
    strcpy(cfg.product.software_version, "1.2.3");
    claimed_node(0);
    cap.n = 0;
    n2k_node_on_request(&node, 0x20, 0x80, 126996, 3000);
    TEST_ASSERT_EQUAL(1 + (134 - 6 + 6) / 7, cap.n);            /* fast packet: 20 frames */
    n2k_msg_t m[2];
    TEST_ASSERT_EQUAL(1, reassemble(&cap, 0, m, 2));
    TEST_ASSERT_EQUAL_UINT32(126996, m[0].id.pgn);
    TEST_ASSERT_EQUAL_UINT8(0x80, m[0].id.source);
    TEST_ASSERT_EQUAL(134, m[0].len);
    n2k_decoded_t d;
    TEST_ASSERT_EQUAL(ND_OK, n2k_decode(&m[0], &d));
    TEST_ASSERT_EQUAL(N2K_K_PRODUCT_INFO, d.kind);
    TEST_ASSERT_EQUAL_STRING("NavDisp", d.u.product_info.model_id);
    TEST_ASSERT_EQUAL_STRING("1.2.3", d.u.product_info.software_version);
    TEST_ASSERT_EQUAL_UINT16(cfg.product.product_code, d.u.product_info.product_code);
    D1E9(2.1, d.u.product_info.n2k_version);
}

static bool list_has(const n2k_msg_t *m, uint32_t pgn)
{
    for (int i = 1; i + 2 < m->len; i += 3) {
        uint32_t p = m->data[i] | ((uint32_t)m->data[i + 1] << 8) | ((uint32_t)m->data[i + 2] << 16);
        if (p == pgn) {
            return true;
        }
    }
    return false;
}

static void test_request_pgn_list_answered(void)
{
    claimed_node(0);
    cap.n = 0;
    n2k_node_on_request(&node, 0x20, 0x80, 126464, 3000);
    n2k_msg_t m[4];
    TEST_ASSERT_EQUAL(2, reassemble(&cap, 0, m, 4));
    TEST_ASSERT_EQUAL_UINT32(126464, m[0].id.pgn);
    TEST_ASSERT_EQUAL_UINT8(0x20, m[0].id.dest);                 /* addressed reply */
    TEST_ASSERT_EQUAL_UINT8(0, m[0].data[0]);                    /* transmit list */
    TEST_ASSERT_TRUE(list_has(&m[0], 60928));
    TEST_ASSERT_TRUE(list_has(&m[0], 126996));
    TEST_ASSERT_TRUE(list_has(&m[0], 126993));
    TEST_ASSERT_FALSE(list_has(&m[0], 127250));                  /* we never send navigation data */
    TEST_ASSERT_EQUAL_UINT8(1, m[1].data[0]);                    /* receive list */
    TEST_ASSERT_TRUE(list_has(&m[1], 130306));
    TEST_ASSERT_TRUE(list_has(&m[1], 127250));
}

static void test_unsupported_addressed_request_is_nacked(void)
{
    claimed_node(0);
    cap.n = 0;
    n2k_node_on_request(&node, 0x20, 0x80, 127250, 3000);
    TEST_ASSERT_EQUAL(1, cap.n);
    n2k_id_t id = frame_id(&cap.f[0]);
    TEST_ASSERT_EQUAL_UINT32(59392, id.pgn);
    TEST_ASSERT_EQUAL_UINT8(0x20, id.dest);
    TEST_ASSERT_EQUAL_UINT8(1, cap.f[0].data[0]);                /* NAK */
    TEST_ASSERT_EQUAL_UINT8(127250 & 0xFF, cap.f[0].data[5]);
    TEST_ASSERT_EQUAL_UINT8((127250 >> 8) & 0xFF, cap.f[0].data[6]);
    TEST_ASSERT_EQUAL_UINT8((127250 >> 16) & 0xFF, cap.f[0].data[7]);
    cap.n = 0;
    n2k_node_on_request(&node, 0x20, 0xFF, 127250, 3000);        /* global request: silence */
    TEST_ASSERT_EQUAL(0, cap.n);
}

static void test_requests_ignored_while_claiming(void)
{
    start_node();
    n2k_node_start(&node, 0);
    cap.n = 0;
    n2k_node_on_request(&node, 0x20, 0xFF, 60928, 100);
    TEST_ASSERT_EQUAL(0, cap.n);
}

static void test_heartbeat_period(void)
{
    cfg.request_all_on_claim = false;
    claimed_node(0);                                              /* first heartbeat at 250 */
    TEST_ASSERT_EQUAL(2, cap.n);
    n2k_msg_t m;
    n2k_id_t id = frame_id(&cap.f[1]);
    TEST_ASSERT_EQUAL_UINT32(126993, id.pgn);
    m = make_msg(126993, id.source, cap.f[1].data, 8);
    n2k_decoded_t d;
    TEST_ASSERT_EQUAL(ND_OK, n2k_decode(&m, &d));
    D1E9(60.0, d.u.heartbeat.interval_s);
    TEST_ASSERT_EQUAL_UINT8(0, d.u.heartbeat.sequence);

    for (nd_time_ms_t t = 300; t < 250 + 60000; t += 100) {
        n2k_node_tick(&node, t);
    }
    TEST_ASSERT_EQUAL(2, cap.n);                                  /* nothing in between */
    n2k_node_tick(&node, 250 + 60000);
    TEST_ASSERT_EQUAL(3, cap.n);
    TEST_ASSERT_EQUAL_UINT32(126993, frame_id(&cap.f[2]).pgn);
    TEST_ASSERT_EQUAL_UINT8(1, cap.f[2].data[2]);                 /* sequence counter */
    n2k_node_tick(&node, 250 + 119999);
    TEST_ASSERT_EQUAL(3, cap.n);
    n2k_node_tick(&node, 250 + 120000);
    TEST_ASSERT_EQUAL(4, cap.n);
}

static void test_request_all_needs_claimed_address(void)
{
    start_node();
    TEST_ASSERT_EQUAL(ND_ERR_STATE, n2k_node_request_all(&node, 0));
    n2k_node_start(&node, 0);
    TEST_ASSERT_EQUAL(ND_ERR_STATE, n2k_node_request_all(&node, 10));
    n2k_node_tick(&node, 250);
    cap.n = 0;
    TEST_ASSERT_EQUAL(ND_OK, n2k_node_request_all(&node, 300));
    TEST_ASSERT_EQUAL(2, cap.n);
    cap.n = 0;
    TEST_ASSERT_EQUAL(ND_OK, n2k_node_request(&node, 0x31, 126996, 300));   /* one device */
    TEST_ASSERT_EQUAL(1, cap.n);
    TEST_ASSERT_EQUAL_UINT8(0x31, frame_id(&cap.f[0]).dest);
}

static void test_tx_failure_is_counted(void)
{
    claimed_node(0);
    cap.fail = true;
    cap.n = 0;
    n2k_node_on_request(&node, 0x20, 0xFF, 60928, 3000);
    TEST_ASSERT_EQUAL(0, cap.n);
    TEST_ASSERT_TRUE(node.tx_failed > 0);
}

/* ---- NF-8: listen-only never transmits ------------------------------------------------------ */

static void hammer(n2k_node_t *n)
{
    static const uint32_t pgns[] = { 60928, 126996, 126464, 126993, 127250, 59904, 1 };
    n2k_node_on_claim(n, 0x80, 1, 10);                      /* conflict that would make a normal node answer */
    n2k_node_on_claim(n, 0x80, ~0ull, 11);
    for (size_t i = 0; i < sizeof pgns / sizeof pgns[0]; i++) {
        n2k_node_on_request(n, 0x20, 0xFF, pgns[i], 20);
        n2k_node_on_request(n, 0x20, 0x80, pgns[i], 20);
    }
    n2k_node_request_all(n, 30);
    n2k_node_request(n, 0x31, 126996, 30);
    for (nd_time_ms_t t = 0; t < 400000; t += 50) {
        n2k_node_tick(n, t);
    }
}

static void test_listen_only_emits_nothing(void)
{
    cfg.listen_only = true;
    n2k_node_init(&node, &cfg, cap_tx, &cap);
    TEST_ASSERT_EQUAL(N2K_NODE_LISTEN_ONLY, node.state);
    TEST_ASSERT_EQUAL(ND_ERR_STATE, n2k_node_start(&node, 0));
    hammer(&node);
    TEST_ASSERT_EQUAL(0, cap.n);
    TEST_ASSERT_EQUAL_UINT32(0, node.tx_frames);
    TEST_ASSERT_EQUAL(N2K_NODE_LISTEN_ONLY, node.state);
}

static void test_switch_to_listen_only_stops_everything(void)
{
    claimed_node(0);
    n2k_node_set_listen_only(&node, true);
    cap.n = 0;
    hammer(&node);
    TEST_ASSERT_EQUAL(0, cap.n);
    /* and back to normal: a start is needed */
    n2k_node_set_listen_only(&node, false);
    TEST_ASSERT_EQUAL(N2K_NODE_OFF, node.state);
    TEST_ASSERT_EQUAL(ND_OK, n2k_node_start(&node, 500000));
    TEST_ASSERT_EQUAL(1, cap.n);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_name_per_spec);
    RUN_TEST(test_claim_sequence);
    RUN_TEST(test_no_ask_everyone_when_disabled);
    RUN_TEST(test_conflict_we_win_defends);
    RUN_TEST(test_conflict_we_lose_moves_to_new_address);
    RUN_TEST(test_claim_of_other_address_is_no_conflict);
    RUN_TEST(test_cannot_claim_when_not_arbitrary);
    RUN_TEST(test_cannot_claim_when_no_free_address);
    RUN_TEST(test_request_claim_answered);
    RUN_TEST(test_request_product_info_answered);
    RUN_TEST(test_request_pgn_list_answered);
    RUN_TEST(test_unsupported_addressed_request_is_nacked);
    RUN_TEST(test_requests_ignored_while_claiming);
    RUN_TEST(test_heartbeat_period);
    RUN_TEST(test_request_all_needs_claimed_address);
    RUN_TEST(test_tx_failure_is_counted);
    RUN_TEST(test_listen_only_emits_nothing);
    RUN_TEST(test_switch_to_listen_only_stops_everything);
    return UNITY_END();
}
