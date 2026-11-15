/* Device registry: provisional/claimed merge, address change, states, expected devices, guess text. */
#include "n2k_bus_test_util.h"
#include "n2k_registry.h"

static n2k_registry_t reg;
static evcap_t ev;

void setUp(void)
{
    memset(&ev, 0, sizeof ev);
    n2k_reg_init(&reg, cap_ev, &ev);
}
void tearDown(void) {}

static void test_provisional_then_claim_merges(void)
{
    int a = n2k_reg_on_message(&reg, 0x05, 127250, 100);
    TEST_ASSERT_EQUAL(0, a);
    TEST_ASSERT_FALSE(reg.dev[a].has_name);
    TEST_ASSERT_EQUAL(1, ev_count(&ev, ND_EV_N2K_DEVICE_NEW));

    int b = n2k_reg_on_claim(&reg, 0x05, test_name(77), 200);
    TEST_ASSERT_EQUAL(a, b);                       /* same index: stable handle */
    TEST_ASSERT_TRUE(reg.dev[b].has_name);
    TEST_ASSERT_EQUAL_UINT16(229, reg.dev[b].name_info.manufacturer_code);
    TEST_ASSERT_EQUAL(1, n2k_reg_count(&reg));
    TEST_ASSERT_EQUAL(1, ev_count(&ev, ND_EV_N2K_DEVICE_NEW));
    TEST_ASSERT_EQUAL(0, ev_count(&ev, ND_EV_N2K_ADDRESS_CHANGED));
    TEST_ASSERT_EQUAL(a, n2k_reg_find_by_name(&reg, test_name(77)));
    TEST_ASSERT_EQUAL(a, n2k_reg_find_by_addr(&reg, 0x05));
    /* its PGNs heard before the claim are kept */
    TEST_ASSERT_TRUE(reg.dev[a].n_pgns >= 2);
}

static void test_address_change_tracked_by_name(void)
{
    uint64_t n = test_name(5);
    int i = n2k_reg_on_claim(&reg, 0x10, n, 100);
    int j = n2k_reg_on_claim(&reg, 0x22, n, 5000);
    TEST_ASSERT_EQUAL(i, j);
    TEST_ASSERT_EQUAL_UINT8(0x22, reg.dev[i].address);
    TEST_ASSERT_EQUAL(-1, n2k_reg_find_by_addr(&reg, 0x10));
    TEST_ASSERT_EQUAL(i, n2k_reg_find_by_addr(&reg, 0x22));
    TEST_ASSERT_EQUAL_UINT32(1, reg.dev[i].address_changes);
    const nd_event_t *e = ev_find(&ev, ND_EV_N2K_ADDRESS_CHANGED);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL(i, e->a);
    TEST_ASSERT_EQUAL(0x10, e->b);
    TEST_ASSERT_EQUAL(0x22, e->c);
    /* traffic from the new address stays with the same device */
    TEST_ASSERT_EQUAL(i, n2k_reg_on_message(&reg, 0x22, 129025, 5100));
    TEST_ASSERT_EQUAL(1, n2k_reg_count(&reg));
}

static void test_moved_device_provisional_entry_is_dropped(void)
{
    uint64_t n = test_name(5);
    int i = n2k_reg_on_claim(&reg, 0x10, n, 100);
    int p = n2k_reg_on_message(&reg, 0x22, 127250, 200);   /* heard before its new claim */
    TEST_ASSERT_NOT_EQUAL(i, p);
    TEST_ASSERT_EQUAL(2, n2k_reg_count(&reg));
    int j = n2k_reg_on_claim(&reg, 0x22, n, 300);
    TEST_ASSERT_EQUAL(i, j);
    TEST_ASSERT_EQUAL(1, n2k_reg_count(&reg));
    TEST_ASSERT_NULL(n2k_reg_get(&reg, p));
    TEST_ASSERT_EQUAL(1, ev_count(&ev, ND_EV_N2K_ADDRESS_CHANGED));
}

static void test_claim_displaces_previous_owner(void)
{
    int a = n2k_reg_on_claim(&reg, 0x10, test_name(1), 100);
    int b = n2k_reg_on_claim(&reg, 0x10, test_name(2), 200);
    TEST_ASSERT_NOT_EQUAL(a, b);
    TEST_ASSERT_EQUAL_UINT8(N2K_ADDR_NULL, reg.dev[a].address);
    TEST_ASSERT_EQUAL(b, n2k_reg_find_by_addr(&reg, 0x10));
    /* the loser claims another address later: change event from its old address */
    n2k_reg_on_claim(&reg, 0x11, test_name(1), 300);
    const nd_event_t *e = ev_find(&ev, ND_EV_N2K_ADDRESS_CHANGED);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL(a, e->a);
    TEST_ASSERT_EQUAL(0x10, e->b);
    TEST_ASSERT_EQUAL(0x11, e->c);
}

static void test_cannot_claim_entry(void)
{
    int i = n2k_reg_on_claim(&reg, N2K_ADDR_NULL, test_name(9), 100);
    TEST_ASSERT_TRUE(i >= 0);
    TEST_ASSERT_EQUAL_UINT8(N2K_ADDR_NULL, reg.dev[i].address);
    TEST_ASSERT_EQUAL(-1, n2k_reg_on_message(&reg, N2K_ADDR_NULL, 1, 100));   /* no entry by address 254 */
    TEST_ASSERT_EQUAL(i, n2k_reg_on_claim(&reg, 0x30, test_name(9), 200));
    TEST_ASSERT_EQUAL(0, ev_count(&ev, ND_EV_N2K_ADDRESS_CHANGED));          /* had no real address before */
}

static void test_online_silent_gone_timing(void)
{
    int i = n2k_reg_on_message(&reg, 0x05, 127250, 1000);
    n2k_reg_tick(&reg, 1000 + 10000);
    TEST_ASSERT_EQUAL(N2K_DEV_ONLINE, reg.dev[i].state);          /* exactly 10 s: still online */
    n2k_reg_tick(&reg, 1000 + 10001);
    TEST_ASSERT_EQUAL(N2K_DEV_SILENT, reg.dev[i].state);
    n2k_reg_tick(&reg, 1000 + 60000);
    TEST_ASSERT_EQUAL(N2K_DEV_SILENT, reg.dev[i].state);
    TEST_ASSERT_EQUAL(0, ev_count(&ev, ND_EV_N2K_DEVICE_GONE));
    n2k_reg_tick(&reg, 1000 + 60001);
    TEST_ASSERT_EQUAL(N2K_DEV_GONE, reg.dev[i].state);
    TEST_ASSERT_EQUAL(1, ev_count(&ev, ND_EV_N2K_DEVICE_GONE));
    n2k_reg_tick(&reg, 1000 + 90000);
    TEST_ASSERT_EQUAL(1, ev_count(&ev, ND_EV_N2K_DEVICE_GONE));   /* only once */
    n2k_reg_on_message(&reg, 0x05, 127250, 100000);
    TEST_ASSERT_EQUAL(N2K_DEV_ONLINE, reg.dev[i].state);
}

typedef struct { int calls; bool missing; int idx; int exp; } expcb_t;
static void exp_cb(int ei, const n2k_expected_t *e, bool missing, int reg_index, nd_time_ms_t now, void *ctx)
{
    expcb_t *c = ctx;
    (void)e; (void)now;
    c->calls++;
    c->missing = missing;
    c->idx = reg_index;
    c->exp = ei;
}

static n2k_product_info_t product(const char *model)
{
    n2k_product_info_t p;
    memset(&p, 0, sizeof p);
    strcpy(p.model_id, model);
    p.n2k_version = 2.1;
    return p;
}

static void test_expected_device_gone_and_back(void)
{
    expcb_t cb = { 0 };
    n2k_expected_t list[2];
    memset(list, 0, sizeof list);
    strcpy(list[0].label, "GST 43");
    list[0].mfr_code = 229;
    strcpy(list[0].model_prefix, "gst");
    list[0].critical = true;
    strcpy(list[1].label, "Orca");
    list[1].mfr_code = 1151;
    n2k_reg_set_expected(&reg, list, 2, exp_cb, &cb, 0);

    int i = n2k_reg_on_claim(&reg, 0x31, test_name(3), 1000);   /* manufacturer 229 */
    n2k_product_info_t p = product("GST 43");
    n2k_reg_on_product_info(&reg, 0x31, &p, 1100);
    n2k_reg_tick(&reg, 2000);
    TEST_ASSERT_EQUAL(0, cb.calls);
    TEST_ASSERT_EQUAL(0, reg.dev[i].expected);

    n2k_reg_tick(&reg, 1100 + 60001);                          /* gone; and the never-heard Orca after grace */
    TEST_ASSERT_EQUAL(2, cb.calls);
    const nd_event_t *e = ev_find(&ev, ND_EV_N2K_DEVICE_GONE);
    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL(i, e->a);
    TEST_ASSERT_EQUAL(0, e->b);          /* expected index */
    TEST_ASSERT_EQUAL(1, e->c);          /* critical */
    TEST_ASSERT_TRUE(cb.missing);
    TEST_ASSERT_EQUAL(-1, cb.idx);       /* Orca never heard (last call) */
    TEST_ASSERT_EQUAL(1, cb.exp);

    n2k_reg_on_message(&reg, 0x31, 128259, 70000);
    n2k_reg_tick(&reg, 70500);
    TEST_ASSERT_EQUAL(3, cb.calls);
    TEST_ASSERT_FALSE(cb.missing);
    TEST_ASSERT_EQUAL(0, cb.exp);
}

static void test_never_heard_not_reported_before_grace(void)
{
    expcb_t cb = { 0 };
    n2k_expected_t e;
    memset(&e, 0, sizeof e);
    e.mfr_code = 1151;
    n2k_reg_set_expected(&reg, &e, 1, exp_cb, &cb, 5000);
    n2k_reg_tick(&reg, 5000 + 59999);
    TEST_ASSERT_EQUAL(0, cb.calls);
    n2k_reg_tick(&reg, 5000 + 60000);
    TEST_ASSERT_EQUAL(1, cb.calls);
    TEST_ASSERT_TRUE(cb.missing);
}

static void test_rates(void)
{
    for (int k = 0; k <= 20; k++) {
        n2k_reg_on_message(&reg, 0x05, 127250, (nd_time_ms_t)k * 100);
    }
    n2k_reg_tick(&reg, 2000);
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 10.0f, reg.dev[0].msg_rate_hz);
    TEST_ASSERT_EQUAL(1, reg.dev[0].n_pgns);
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 10.0f, reg.dev[0].pgn[0].rate_hz);
    TEST_ASSERT_EQUAL_UINT32(100, reg.dev[0].pgn[0].interval_ms);
    n2k_reg_tick(&reg, 4500);                                   /* stopped */
    TEST_ASSERT_EQUAL_FLOAT(0.0f, reg.dev[0].msg_rate_hz);
}

static void test_pgn_set_sorted(void)
{
    n2k_reg_on_message(&reg, 0x05, 129025, 1);
    n2k_reg_on_message(&reg, 0x05, 127257, 2);
    n2k_reg_on_message(&reg, 0x05, 128259, 3);
    TEST_ASSERT_EQUAL_UINT32(127257, reg.dev[0].pgn[0].pgn);
    TEST_ASSERT_EQUAL_UINT32(128259, reg.dev[0].pgn[1].pgn);
    TEST_ASSERT_EQUAL_UINT32(129025, reg.dev[0].pgn[2].pgn);
}

static void test_guess_text(void)
{
    char buf[160];
    n2k_reg_on_message(&reg, 0x05, 127257, 1);
    n2k_reg_on_message(&reg, 0x05, 129025, 2);
    n2k_reg_guess_text(&reg.dev[0], buf, sizeof buf);
    TEST_ASSERT_NOT_NULL(strstr(buf, "0x05"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "sends 127257, 129025"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "(Orca Core 2?)"));
    TEST_ASSERT_NULL(strstr(buf, "\342\200\246"));              /* no ellipsis with 2 PGNs */
    n2k_reg_on_message(&reg, 0x05, 129029, 3);
    n2k_reg_on_message(&reg, 0x05, 129026, 4);
    n2k_reg_guess_text(&reg.dev[0], buf, sizeof buf);
    TEST_ASSERT_NOT_NULL(strstr(buf, "\342\200\246"));

    n2k_reg_on_message(&reg, 0x06, 128259, 1);
    TEST_ASSERT_EQUAL_STRING("speed sensor (GST 43?)", n2k_reg_guess_type(&reg.dev[1]));
    n2k_reg_on_message(&reg, 0x07, 130306, 1);
    TEST_ASSERT_EQUAL_STRING("wind sensor (GND 10?)", n2k_reg_guess_type(&reg.dev[2]));
    n2k_reg_on_message(&reg, 0x08, 129038, 1);
    TEST_ASSERT_NOT_NULL(strstr(n2k_reg_guess_type(&reg.dev[3]), "AIS"));
    n2k_reg_on_message(&reg, 0x09, 65280, 1);
    TEST_ASSERT_NULL(n2k_reg_guess_type(&reg.dev[4]));
}

static void test_table_full(void)
{
    for (int a = 0; a < N2K_REG_MAX; a++) {
        TEST_ASSERT_EQUAL(a, n2k_reg_on_message(&reg, (uint8_t)a, 127250, 1));
    }
    TEST_ASSERT_EQUAL(-1, n2k_reg_on_message(&reg, 200, 127250, 2));
    TEST_ASSERT_EQUAL_UINT32(1, reg.overflow);
    TEST_ASSERT_EQUAL(N2K_REG_MAX, n2k_reg_count(&reg));
}

static void test_self_entry_stays_online(void)
{
    int s = n2k_reg_set_self(&reg, test_name(100), 0x80, 100);
    TEST_ASSERT_TRUE(reg.dev[s].is_self);
    n2k_reg_tick(&reg, 500000);
    TEST_ASSERT_EQUAL(N2K_DEV_ONLINE, reg.dev[s].state);
    TEST_ASSERT_EQUAL(0, ev_count(&ev, ND_EV_N2K_DEVICE_GONE));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_provisional_then_claim_merges);
    RUN_TEST(test_address_change_tracked_by_name);
    RUN_TEST(test_moved_device_provisional_entry_is_dropped);
    RUN_TEST(test_claim_displaces_previous_owner);
    RUN_TEST(test_cannot_claim_entry);
    RUN_TEST(test_online_silent_gone_timing);
    RUN_TEST(test_expected_device_gone_and_back);
    RUN_TEST(test_never_heard_not_reported_before_grace);
    RUN_TEST(test_rates);
    RUN_TEST(test_pgn_set_sorted);
    RUN_TEST(test_guess_text);
    RUN_TEST(test_table_full);
    RUN_TEST(test_self_entry_stays_online);
    return UNITY_END();
}
