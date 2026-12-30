#include <math.h>
#include <string.h>

#include "unity.h"
#include "ruu_tab.h"

void setUp(void)
{
    ruu_tab_init();
}
void tearDown(void) {}

static const uint8_t MAC_A[6] = { 0xCB, 0xB8, 0x33, 0x4C, 0x88, 0x4F };
static const uint8_t MAC_B[6] = { 0xD0, 0x01, 0x02, 0x03, 0x04, 0x05 };
static const uint8_t MAC_C[6] = { 0xD0, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E };

/* A complete, valid reading at 20 C, 50 %, 100 kPa, 3.0 V. */
static ruu_data_t full(void)
{
    ruu_data_t d;
    memset(&d, 0, sizeof d);
    d.temp_k = 293.15;
    d.rh = 0.50;
    d.pressure_pa = 100000.0;
    d.batt_v = 3.0;
    d.tx_dbm = 4;
    d.has_tx_dbm = true;
    d.movement = 0;
    d.has_movement = true;
    d.seq = 1;
    d.has_seq = true;
    return d;
}

static ruu_data_t none(void)
{
    ruu_data_t d = full();
    d.temp_k = NAN;
    d.rh = NAN;
    d.pressure_pa = NAN;
    d.batt_v = NAN;
    d.has_movement = false;
    return d;
}

static int nearby_count(nd_time_ms_t now)
{
    ruu_near_t list[RUU_NEAR_MAX];
    return ruu_tab_nearby(list, RUU_NEAR_MAX, now);
}

static bool nearby_has(const uint8_t mac[6], nd_time_ms_t now)
{
    ruu_near_t list[RUU_NEAR_MAX];
    int n = ruu_tab_nearby(list, RUU_NEAR_MAX, now);
    for (int i = 0; i < n; i++) {
        if (memcmp(list[i].mac, mac, 6) == 0) return true;
    }
    return false;
}

/* ---- slots ----------------------------------------------------------------- */

static void test_set_slot_and_feed(void)
{
    ruu_tab_set_slot(0, MAC_A);
    ruu_data_t d = full();
    TEST_ASSERT_EQUAL(0, ruu_tab_feed(MAC_A, -70, &d, 1000));
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_TRUE(t.configured);
    TEST_ASSERT_TRUE(t.seen);
    TEST_ASSERT_EQUAL_UINT64(1000, t.last_seen);
    TEST_ASSERT_EQUAL_INT8(-70, t.rssi);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 293.15, t.temp_k);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.5, t.rh);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 100000.0, t.pressure_pa);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 3.0, t.batt_v);
    TEST_ASSERT_EQUAL_UINT64(1000, t.temp_at);
    TEST_ASSERT_EQUAL_UINT64(1000, t.rh_at);
    TEST_ASSERT_EQUAL_UINT64(1000, t.pressure_at);
    TEST_ASSERT_EQUAL_UINT64(1000, t.batt_at);
    TEST_ASSERT_EQUAL_UINT64(0, t.moved_at);
}

static void test_feed_unconfigured_returns_minus_one(void)
{
    ruu_tab_set_slot(0, MAC_A);
    ruu_data_t d = full();
    TEST_ASSERT_EQUAL(-1, ruu_tab_feed(MAC_B, -60, &d, 1000));
    TEST_ASSERT_TRUE(nearby_has(MAC_B, 1000));
    TEST_ASSERT_FALSE(nearby_has(MAC_A, 1000));
}

static void test_feed_null_arguments(void)
{
    ruu_data_t d = full();
    TEST_ASSERT_EQUAL(-1, ruu_tab_feed(NULL, -60, &d, 1000));
    TEST_ASSERT_EQUAL(-1, ruu_tab_feed(MAC_B, -60, NULL, 1000));
    TEST_ASSERT_EQUAL(0, nearby_count(1000));
}

static void test_slot_same_mac_keeps_data(void)
{
    ruu_tab_set_slot(2, MAC_A);
    ruu_data_t d = full();
    ruu_tab_feed(MAC_A, -70, &d, 1000);
    ruu_tab_set_slot(2, MAC_A);
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(2, &t));
    TEST_ASSERT_TRUE(t.seen);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.5, t.rh);
}

static void test_slot_changed_mac_resets_data(void)
{
    ruu_tab_set_slot(2, MAC_A);
    ruu_data_t d = full();
    ruu_tab_feed(MAC_A, -70, &d, 1000);
    ruu_tab_set_slot(2, MAC_B);
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(2, &t));
    TEST_ASSERT_TRUE(t.configured);
    TEST_ASSERT_EQUAL_MEMORY(MAC_B, t.mac, 6);
    TEST_ASSERT_FALSE(t.seen);
    TEST_ASSERT_EQUAL_UINT64(0, t.last_seen);
    TEST_ASSERT_TRUE(isnan(t.temp_k));
    TEST_ASSERT_TRUE(isnan(t.rh));
    TEST_ASSERT_TRUE(isnan(t.pressure_pa));
    TEST_ASSERT_TRUE(isnan(t.batt_v));
    TEST_ASSERT_EQUAL_UINT64(0, t.temp_at);
}

static void test_slot_clear(void)
{
    ruu_tab_set_slot(4, MAC_A);
    ruu_data_t d = full();
    ruu_tab_feed(MAC_A, -70, &d, 1000);
    ruu_tab_set_slot(4, NULL);
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(4, &t));
    TEST_ASSERT_FALSE(t.configured);
    TEST_ASSERT_FALSE(t.seen);
    /* the MAC is no longer configured: it is heard as a nearby tag */
    TEST_ASSERT_EQUAL(-1, ruu_tab_feed(MAC_A, -70, &d, 2000));
    TEST_ASSERT_TRUE(nearby_has(MAC_A, 2000));
}

static void test_slot_bounds(void)
{
    ruu_tag_t t;
    TEST_ASSERT_FALSE(ruu_tab_get(-1, &t));
    TEST_ASSERT_FALSE(ruu_tab_get(RUU_SLOTS, &t));
    TEST_ASSERT_FALSE(ruu_tab_get(0, NULL));
    TEST_ASSERT_TRUE(ruu_tab_get(RUU_SLOTS - 1, &t));
    TEST_ASSERT_FALSE(t.configured);
    ruu_tab_set_slot(-1, MAC_A);          /* ignored */
    ruu_tab_set_slot(RUU_SLOTS, MAC_A);   /* ignored */
    TEST_ASSERT_EQUAL(-1, ruu_tab_feed(MAC_A, -70, &(ruu_data_t){ .temp_k = NAN }, 1000));
}

static void test_same_mac_in_two_slots_both_updated(void)
{
    ruu_tab_set_slot(3, MAC_A);
    ruu_tab_set_slot(5, MAC_A);
    ruu_data_t d = full();
    TEST_ASSERT_EQUAL(3, ruu_tab_feed(MAC_A, -70, &d, 1000));
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(5, &t));
    TEST_ASSERT_TRUE(t.seen);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.5, t.rh);
}

/* ---- n/a and limits ------------------------------------------------------- */

static void test_na_keeps_old_values_with_own_times(void)
{
    ruu_tab_set_slot(0, MAC_A);
    ruu_data_t d = full();
    ruu_tab_feed(MAC_A, -70, &d, 1000);

    ruu_data_t partial = none();
    partial.temp_k = 300.0;              /* only temperature good at 2000 */
    ruu_tab_feed(MAC_A, -70, &partial, 2000);

    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 300.0, t.temp_k);
    TEST_ASSERT_EQUAL_UINT64(2000, t.temp_at);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.5, t.rh);
    TEST_ASSERT_EQUAL_UINT64(1000, t.rh_at);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 100000.0, t.pressure_pa);
    TEST_ASSERT_EQUAL_UINT64(1000, t.pressure_at);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 3.0, t.batt_v);
    TEST_ASSERT_EQUAL_UINT64(1000, t.batt_at);
    /* the advert still counts as seen */
    TEST_ASSERT_EQUAL_UINT64(2000, t.last_seen);
}

static void test_na_first_packet_leaves_never(void)
{
    ruu_tab_set_slot(0, MAC_A);
    ruu_data_t d = none();
    ruu_tab_feed(MAC_A, -70, &d, 1000);
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_TRUE(t.seen);
    TEST_ASSERT_TRUE(isnan(t.temp_k));
    TEST_ASSERT_EQUAL_UINT64(0, t.temp_at);
    TEST_ASSERT_EQUAL_UINT64(0, t.batt_at);
}

static void test_humidity_limited_to_one(void)
{
    ruu_tab_set_slot(0, MAC_A);
    ruu_data_t d = full();
    d.rh = 1.63835;                      /* the maximum vector */
    ruu_tab_feed(MAC_A, -70, &d, 1000);
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 1.0, t.rh);
    d.rh = 1.0;                          /* exactly 1 is kept */
    ruu_tab_feed(MAC_A, -70, &d, 2000);
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 1.0, t.rh);
}

static void test_humidity_limited_in_nearby(void)
{
    ruu_data_t d = full();
    d.rh = 1.5;
    ruu_tab_feed(MAC_C, -60, &d, 1000);
    ruu_near_t list[RUU_NEAR_MAX];
    TEST_ASSERT_EQUAL(1, ruu_tab_nearby(list, RUU_NEAR_MAX, 1000));
    TEST_ASSERT_DOUBLE_WITHIN(1e-12, 1.0, list[0].rh);
}

/* ---- staleness ------------------------------------------------------------- */

static void test_fresh_limits(void)
{
    const nd_time_ms_t t = 1000;
    TEST_ASSERT_TRUE(ruu_fresh(t, t));
    TEST_ASSERT_TRUE(ruu_fresh(t, t + RUU_STALE_MS));           /* exactly at the limit */
    TEST_ASSERT_FALSE(ruu_fresh(t, t + RUU_STALE_MS + 1));      /* 1 ms over */
    TEST_ASSERT_FALSE(ruu_fresh(0, 1000));                      /* never */
    TEST_ASSERT_TRUE(ruu_fresh(t, t - 5));                      /* clock behind: age 0 */
}

/* ---- nearby list ------------------------------------------------------------ */

static void test_nearby_order_strongest_first(void)
{
    ruu_data_t d = full();
    ruu_tab_feed(MAC_B, -80, &d, 1000);
    ruu_tab_feed(MAC_C, -55, &d, 1000);
    ruu_tab_feed(MAC_A, -70, &d, 1000);
    ruu_near_t list[RUU_NEAR_MAX];
    int n = ruu_tab_nearby(list, RUU_NEAR_MAX, 1000);
    TEST_ASSERT_EQUAL(3, n);
    TEST_ASSERT_EQUAL_MEMORY(MAC_C, list[0].mac, 6);
    TEST_ASSERT_EQUAL_MEMORY(MAC_A, list[1].mac, 6);
    TEST_ASSERT_EQUAL_MEMORY(MAC_B, list[2].mac, 6);
    TEST_ASSERT_EQUAL_INT8(-55, list[0].rssi);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 293.15, list[0].temp_k);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.5, list[0].rh);
    TEST_ASSERT_EQUAL_UINT64(1000, list[0].last_seen);

    /* max limits the copy */
    TEST_ASSERT_EQUAL(2, ruu_tab_nearby(list, 2, 1000));
    TEST_ASSERT_EQUAL_MEMORY(MAC_C, list[0].mac, 6);
    TEST_ASSERT_EQUAL(0, ruu_tab_nearby(list, 0, 1000));
    TEST_ASSERT_EQUAL(0, ruu_tab_nearby(NULL, 4, 1000));
}

static void test_nearby_updates_rssi_in_place(void)
{
    ruu_data_t d = full();
    ruu_tab_feed(MAC_B, -80, &d, 1000);
    ruu_tab_feed(MAC_C, -60, &d, 1000);
    ruu_tab_feed(MAC_B, -50, &d, 1500);       /* now the strongest */
    ruu_near_t list[RUU_NEAR_MAX];
    TEST_ASSERT_EQUAL(2, ruu_tab_nearby(list, RUU_NEAR_MAX, 1500));
    TEST_ASSERT_EQUAL_MEMORY(MAC_B, list[0].mac, 6);
    TEST_ASSERT_EQUAL_INT8(-50, list[0].rssi);
}

static void test_nearby_expiry(void)
{
    ruu_data_t d = full();
    ruu_tab_feed(MAC_B, -70, &d, 1000);
    TEST_ASSERT_TRUE(nearby_has(MAC_B, 1000 + RUU_NEAR_KEEP_MS));      /* at the limit */
    TEST_ASSERT_FALSE(nearby_has(MAC_B, 1000 + RUU_NEAR_KEEP_MS + 1)); /* 1 ms over */
}

static void test_nearby_full_replacement(void)
{
    ruu_data_t d = full();
    uint8_t mac[6] = { 0x10, 0, 0, 0, 0, 0 };
    for (int i = 0; i < RUU_NEAR_MAX; i++) {
        mac[1] = (uint8_t)i;
        ruu_tab_feed(mac, -80, &d, 1000);
    }
    TEST_ASSERT_EQUAL(RUU_NEAR_MAX, nearby_count(1000));

    /* equal to the weakest: not stronger, dropped */
    const uint8_t same[6] = { 0x20, 0, 0, 0, 0, 0 };
    ruu_tab_feed(same, -80, &d, 1000);
    TEST_ASSERT_EQUAL(RUU_NEAR_MAX, nearby_count(1000));
    TEST_ASSERT_FALSE(nearby_has(same, 1000));

    /* stronger than the weakest: replaces it */
    const uint8_t strong[6] = { 0x21, 0, 0, 0, 0, 0 };
    ruu_tab_feed(strong, -70, &d, 1000);
    TEST_ASSERT_EQUAL(RUU_NEAR_MAX, nearby_count(1000));
    TEST_ASSERT_TRUE(nearby_has(strong, 1000));

    /* weaker than all: dropped */
    const uint8_t weak[6] = { 0x22, 0, 0, 0, 0, 0 };
    ruu_tab_feed(weak, -90, &d, 1000);
    TEST_ASSERT_FALSE(nearby_has(weak, 1000));
}

static void test_nearby_expired_replaced_first(void)
{
    ruu_data_t d = full();
    uint8_t mac[6] = { 0x10, 0, 0, 0, 0, 0 };
    for (int i = 0; i < RUU_NEAR_MAX; i++) {
        mac[1] = (uint8_t)i;
        ruu_tab_feed(mac, -40, &d, 1000);         /* all strong */
    }
    /* keep the first one alive, all others expire */
    mac[1] = 0;
    ruu_tab_feed(mac, -40, &d, 1000 + RUU_NEAR_KEEP_MS);
    const nd_time_ms_t now = 1000 + RUU_NEAR_KEEP_MS + 1;
    TEST_ASSERT_EQUAL(1, nearby_count(now));

    /* a weak new tag still gets in, because an expired entry is free */
    const uint8_t weak[6] = { 0x30, 0, 0, 0, 0, 0 };
    ruu_tab_feed(weak, -95, &d, now);
    TEST_ASSERT_TRUE(nearby_has(weak, now));
    TEST_ASSERT_EQUAL(2, nearby_count(now));
}

static void test_moving_tag_from_nearby_to_slot(void)
{
    ruu_data_t d = full();
    ruu_tab_feed(MAC_B, -70, &d, 1000);
    TEST_ASSERT_TRUE(nearby_has(MAC_B, 1000));
    ruu_tab_set_slot(6, MAC_B);
    TEST_ASSERT_FALSE(nearby_has(MAC_B, 1000));
    TEST_ASSERT_EQUAL(0, nearby_count(1000));
    TEST_ASSERT_EQUAL(6, ruu_tab_feed(MAC_B, -70, &d, 2000));
    TEST_ASSERT_EQUAL(0, nearby_count(2000));
}

/* ---- movement ---------------------------------------------------------------- */

static void test_movement_first_packet_not_a_move(void)
{
    ruu_tab_set_slot(0, MAC_A);
    ruu_data_t d = full();
    d.movement = 66;
    ruu_tab_feed(MAC_A, -70, &d, 1000);
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_EQUAL_UINT64(0, t.moved_at);
}

static void test_movement_change_sets_moved_at(void)
{
    ruu_tab_set_slot(0, MAC_A);
    ruu_data_t d = full();
    d.movement = 10;
    ruu_tab_feed(MAC_A, -70, &d, 1000);
    d.movement = 10;                     /* same counter: no move */
    ruu_tab_feed(MAC_A, -70, &d, 2000);
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_EQUAL_UINT64(0, t.moved_at);
    d.movement = 11;
    ruu_tab_feed(MAC_A, -70, &d, 3000);
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_EQUAL_UINT64(3000, t.moved_at);
}

static void test_movement_wrap_254_to_0(void)
{
    ruu_tab_set_slot(0, MAC_A);
    ruu_data_t d = full();
    d.movement = 254;
    ruu_tab_feed(MAC_A, -70, &d, 1000);
    d.movement = 0;
    ruu_tab_feed(MAC_A, -70, &d, 1500);
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_EQUAL_UINT64(1500, t.moved_at);
}

static void test_movement_na_ignored(void)
{
    ruu_tab_set_slot(0, MAC_A);
    ruu_data_t d = full();
    d.movement = 5;
    ruu_tab_feed(MAC_A, -70, &d, 1000);
    d.has_movement = false;              /* n/a: no change, no baseline change */
    d.movement = 77;
    ruu_tab_feed(MAC_A, -70, &d, 2000);
    ruu_tag_t t;
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_EQUAL_UINT64(0, t.moved_at);
    d.has_movement = true;
    d.movement = 5;                      /* back to the baseline: still no move */
    ruu_tab_feed(MAC_A, -70, &d, 3000);
    TEST_ASSERT_TRUE(ruu_tab_get(0, &t));
    TEST_ASSERT_EQUAL_UINT64(0, t.moved_at);
}

static void test_movement_nearby_window(void)
{
    ruu_data_t d = full();
    d.movement = 5;
    ruu_tab_feed(MAC_B, -70, &d, 1000);
    d.movement = 6;
    ruu_tab_feed(MAC_B, -70, &d, 5000);  /* moved */
    ruu_near_t list[RUU_NEAR_MAX];
    TEST_ASSERT_EQUAL(1, ruu_tab_nearby(list, RUU_NEAR_MAX, 5000));
    TEST_ASSERT_TRUE(list[0].moved);
    TEST_ASSERT_EQUAL(1, ruu_tab_nearby(list, RUU_NEAR_MAX, 5000 + RUU_MOVED_MS));
    TEST_ASSERT_TRUE(list[0].moved);
    TEST_ASSERT_EQUAL(1, ruu_tab_nearby(list, RUU_NEAR_MAX, 5000 + RUU_MOVED_MS + 1));
    TEST_ASSERT_FALSE(list[0].moved);
}

static void test_nearby_first_packet_not_moved(void)
{
    ruu_data_t d = full();
    d.movement = 9;
    ruu_tab_feed(MAC_B, -70, &d, 1000);
    ruu_near_t list[RUU_NEAR_MAX];
    TEST_ASSERT_EQUAL(1, ruu_tab_nearby(list, RUU_NEAR_MAX, 1000));
    TEST_ASSERT_FALSE(list[0].moved);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_set_slot_and_feed);
    RUN_TEST(test_feed_unconfigured_returns_minus_one);
    RUN_TEST(test_feed_null_arguments);
    RUN_TEST(test_slot_same_mac_keeps_data);
    RUN_TEST(test_slot_changed_mac_resets_data);
    RUN_TEST(test_slot_clear);
    RUN_TEST(test_slot_bounds);
    RUN_TEST(test_same_mac_in_two_slots_both_updated);
    RUN_TEST(test_na_keeps_old_values_with_own_times);
    RUN_TEST(test_na_first_packet_leaves_never);
    RUN_TEST(test_humidity_limited_to_one);
    RUN_TEST(test_humidity_limited_in_nearby);
    RUN_TEST(test_fresh_limits);
    RUN_TEST(test_nearby_order_strongest_first);
    RUN_TEST(test_nearby_updates_rssi_in_place);
    RUN_TEST(test_nearby_expiry);
    RUN_TEST(test_nearby_full_replacement);
    RUN_TEST(test_nearby_expired_replaced_first);
    RUN_TEST(test_moving_tag_from_nearby_to_slot);
    RUN_TEST(test_movement_first_packet_not_a_move);
    RUN_TEST(test_movement_change_sets_moved_at);
    RUN_TEST(test_movement_wrap_254_to_0);
    RUN_TEST(test_movement_na_ignored);
    RUN_TEST(test_movement_nearby_window);
    RUN_TEST(test_nearby_first_packet_not_moved);
    return UNITY_END();
}
