/* CAN id decode/encode (PDU1 / PDU2) and PGN tables. */
#include "unity.h"
#include "n2k_test_util.h"

void setUp(void) {}
void tearDown(void) {}

static void test_pdu2_broadcast(void)
{
    /* 129025 Position Rapid Update from canboat candumpSample2: id 09F8017F */
    n2k_id_t id = n2k_id_decode(0x09F8017FUL);
    TEST_ASSERT_EQUAL_UINT32(129025, id.pgn);
    TEST_ASSERT_EQUAL_UINT8(2, id.priority);
    TEST_ASSERT_EQUAL_UINT8(0x7F, id.source);
    TEST_ASSERT_EQUAL_UINT8(0xFF, id.dest);
    TEST_ASSERT_FALSE(n2k_pgn_is_pdu1(id.pgn));
}

static void test_pdu2_data_page_1(void)
{
    /* 126996 Product Information, DP=1: id 19F01400 (Garmin sample) */
    n2k_id_t id = n2k_id_decode(0x19F01400UL);
    TEST_ASSERT_EQUAL_UINT32(126996, id.pgn);
    TEST_ASSERT_EQUAL_UINT8(6, id.priority);
    TEST_ASSERT_EQUAL_UINT8(0x00, id.source);
    TEST_ASSERT_EQUAL_UINT8(0xFF, id.dest);
}

static void test_pdu1_addressed(void)
{
    /* 59904 ISO Request from 0xAC to 0xCC: PS is the destination, not part of the PGN */
    n2k_id_t id = n2k_id_decode(0x18EACCACUL);
    TEST_ASSERT_EQUAL_UINT32(59904, id.pgn);
    TEST_ASSERT_EQUAL_UINT8(6, id.priority);
    TEST_ASSERT_EQUAL_UINT8(0xAC, id.source);
    TEST_ASSERT_EQUAL_UINT8(0xCC, id.dest);
    TEST_ASSERT_TRUE(n2k_pgn_is_pdu1(id.pgn));
}

static void test_pdu1_global_address_claim(void)
{
    n2k_id_t id = n2k_id_decode(0x18EEFFCCUL);   /* 60928 to global */
    TEST_ASSERT_EQUAL_UINT32(60928, id.pgn);
    TEST_ASSERT_EQUAL_UINT8(0xCC, id.source);
    TEST_ASSERT_EQUAL_UINT8(0xFF, id.dest);
}

static void test_pdu1_pf_239_and_pdu2_pf_240_boundary(void)
{
    /* PF=0xEF (239, PDU1): PS=0x23 is dest. PF=0xF0 (240, PDU2): PS=0x23 is in the PGN */
    n2k_id_t a = n2k_id_decode(0x0CEF2305UL);
    TEST_ASSERT_EQUAL_UINT32(0xEF00, a.pgn);
    TEST_ASSERT_EQUAL_UINT8(0x23, a.dest);
    TEST_ASSERT_EQUAL_UINT8(3, a.priority);
    TEST_ASSERT_EQUAL_UINT8(0x05, a.source);

    n2k_id_t b = n2k_id_decode(0x0CF02305UL);
    TEST_ASSERT_EQUAL_UINT32(0xF023, b.pgn);
    TEST_ASSERT_EQUAL_UINT8(0xFF, b.dest);
}

static void test_priority_and_high_bits(void)
{
    n2k_id_t id = n2k_id_decode(0x1DF11280UL | 0xE0000000UL);  /* bits above 28 ignored */
    TEST_ASSERT_EQUAL_UINT8(7, id.priority);
    TEST_ASSERT_EQUAL_UINT32(127250, id.pgn);
    TEST_ASSERT_EQUAL_UINT8(0x80, id.source);

    id = n2k_id_decode(0x00F11280UL);
    TEST_ASSERT_EQUAL_UINT8(0, id.priority);
}

static void test_encode_roundtrip(void)
{
    const uint32_t ids[] = { 0x09F8017FUL, 0x19F01400UL, 0x18EACCACUL, 0x18EEFFCCUL,
                             0x0DF50B74UL, 0x1DEFFFCCUL, 0x09FD0207UL, 0x1DFB012BUL };
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        n2k_id_t id = n2k_id_decode(ids[i]);
        TEST_ASSERT_EQUAL_HEX32(ids[i], n2k_id_encode(&id));
    }
    /* build one from scratch: 59904 ISO request to address 0x23 from 0x80 */
    n2k_id_t id = { .priority = 6, .pgn = 59904, .source = 0x80, .dest = 0x23 };
    TEST_ASSERT_EQUAL_HEX32(0x18EA2380UL, n2k_id_encode(&id));
}

static void test_fast_packet_pgn_list(void)
{
    /* every PGN we decode that canboat defines as Fast */
    const uint32_t fast[] = { 126996, 128275, 129029, 129038, 129039, 129040, 129041,
                              129540, 129793, 129794, 129809, 129810 };
    for (size_t i = 0; i < sizeof(fast) / sizeof(fast[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(n2k_pgn_is_fast_packet(fast[i]), "must be fast");
    }
    /* and the single-frame ones */
    const uint32_t single[] = { 59904, 60928, 126992, 126993, 127250, 127251, 127257, 127258,
                                128259, 128267, 129025, 129026, 129539, 130306, 130310,
                                130311, 130312, 130314, 130316 };
    for (size_t i = 0; i < sizeof(single) / sizeof(single[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(n2k_pgn_is_fast_packet(single[i]), "must be single frame");
    }
    /* a few other well-known fast PGNs seen on a real bus (canboat) */
    TEST_ASSERT_TRUE(n2k_pgn_is_fast_packet(126208));
    TEST_ASSERT_TRUE(n2k_pgn_is_fast_packet(127489));
    TEST_ASSERT_TRUE(n2k_pgn_is_fast_packet(126464));
    TEST_ASSERT_FALSE(n2k_pgn_is_fast_packet(0));
}

static void test_every_spec_pgn_is_decoded(void)
{
    /* SPEC 4.1 */
    const uint32_t spec[] = { 59904, 60928, 126992, 126993, 126996, 127250, 127251, 127257,
                              127258, 128259, 128267, 128275, 129025, 129026, 129029, 129539,
                              129540, 129038, 129039, 129040, 129041, 129793, 129794, 129809,
                              129810, 130306, 130310, 130311, 130312, 130316, 130314 };
    for (size_t i = 0; i < sizeof(spec) / sizeof(spec[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(n2k_pgn_is_decoded(spec[i]), "PGN not decoded");
        TEST_ASSERT_NOT_NULL(n2k_pgn_name(spec[i]));
    }
    TEST_ASSERT_FALSE(n2k_pgn_is_decoded(127245));
    TEST_ASSERT_NULL(n2k_pgn_name(127245));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_pdu2_broadcast);
    RUN_TEST(test_pdu2_data_page_1);
    RUN_TEST(test_pdu1_addressed);
    RUN_TEST(test_pdu1_global_address_claim);
    RUN_TEST(test_pdu1_pf_239_and_pdu2_pf_240_boundary);
    RUN_TEST(test_priority_and_high_bits);
    RUN_TEST(test_encode_roundtrip);
    RUN_TEST(test_fast_packet_pgn_list);
    RUN_TEST(test_every_spec_pgn_is_decoded);
    return UNITY_END();
}
