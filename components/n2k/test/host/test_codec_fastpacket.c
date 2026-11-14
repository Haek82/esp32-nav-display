/* Fast-packet assembler: in-order, missing frame, interleaving, timeout, restart. */
#include "unity.h"
#include "n2k_test_util.h"

void setUp(void) {}
void tearDown(void) {}

/* Build the frames of a fast-packet message: payload[len] -> frames, returns frame count. */
static int build_frames(uint8_t seq, const uint8_t *payload, uint8_t len,
                        uint8_t frames[][8])
{
    int n = 0;
    unsigned off = 0;

    memset(frames[0], 0xFF, 8);
    frames[0][0] = (uint8_t)((seq << 5) | 0);
    frames[0][1] = len;
    for (unsigned i = 0; i < 6 && off < len; i++) {
        frames[0][2 + i] = payload[off++];
    }
    n = 1;
    while (off < len) {
        memset(frames[n], 0xFF, 8);
        frames[n][0] = (uint8_t)((seq << 5) | n);
        for (unsigned i = 0; i < 7 && off < len; i++) {
            frames[n][1 + i] = payload[off++];
        }
        n++;
    }
    return n;
}

static n2k_id_t fid(uint32_t pgn, uint8_t src)
{
    n2k_id_t id = { .priority = 6, .pgn = pgn, .source = src, .dest = 0xFF };
    return id;
}

static void fill_pattern(uint8_t *p, unsigned len, uint8_t base)
{
    for (unsigned i = 0; i < len; i++) {
        p[i] = (uint8_t)(base + i);
    }
}

static void test_single_frame_passthrough(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    n2k_fp_init(&fp);
    n2k_id_t id = fid(130306, 7);
    const uint8_t d[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    TEST_ASSERT_EQUAL(ND_OK, n2k_fp_add(&fp, &id, d, 8, 100, &m));
    TEST_ASSERT_EQUAL_UINT8(8, m.len);
    TEST_ASSERT_EQUAL_UINT32(130306, m.id.pgn);
    TEST_ASSERT_EQUAL_UINT8(7, m.id.source);
    TEST_ASSERT_EQUAL_MEMORY(d, m.data, 8);
    TEST_ASSERT_EQUAL_UINT64(100, m.rx_ms);
    TEST_ASSERT_EQUAL_INT(0, n2k_fp_active_count(&fp));
}

static void test_in_order_assembly(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[40], frames[8][8];
    n2k_fp_init(&fp);
    fill_pattern(payload, sizeof(payload), 10);
    int n = build_frames(3, payload, sizeof(payload), frames);
    TEST_ASSERT_EQUAL_INT(1 + (40 - 6 + 6) / 7, n);

    n2k_id_t id = fid(129029, 0x42);
    for (int i = 0; i < n - 1; i++) {
        TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[i], 8, 1000 + i, &m));
    }
    TEST_ASSERT_EQUAL_INT(1, n2k_fp_active_count(&fp));
    TEST_ASSERT_EQUAL(ND_OK, n2k_fp_add(&fp, &id, frames[n - 1], 8, 1000 + n, &m));
    TEST_ASSERT_EQUAL_UINT8(40, m.len);
    TEST_ASSERT_EQUAL_MEMORY(payload, m.data, 40);
    TEST_ASSERT_EQUAL_UINT32(129029, m.id.pgn);
    TEST_ASSERT_EQUAL_UINT8(0x42, m.id.source);
    TEST_ASSERT_EQUAL_UINT8(6, m.id.priority);
    TEST_ASSERT_EQUAL_INT(0, n2k_fp_active_count(&fp));
    TEST_ASSERT_EQUAL_UINT32(1, fp.stats.completed);
}

static void test_max_length_223(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[223], frames[32][8];
    n2k_fp_init(&fp);
    fill_pattern(payload, sizeof(payload), 1);
    int n = build_frames(7, payload, 223, frames);
    TEST_ASSERT_EQUAL_INT(32, n);   /* 6 + 31*7 = 223 */
    n2k_id_t id = fid(129540, 1);
    nd_err_t e = ND_ERR_INCOMPLETE;
    for (int i = 0; i < n; i++) {
        e = n2k_fp_add(&fp, &id, frames[i], 8, 50 + i, &m);
    }
    TEST_ASSERT_EQUAL(ND_OK, e);
    TEST_ASSERT_EQUAL_UINT8(223, m.len);
    TEST_ASSERT_EQUAL_MEMORY(payload, m.data, 223);
}

static void test_length_over_223_rejected(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    n2k_fp_init(&fp);
    n2k_id_t id = fid(129029, 1);
    const uint8_t f0[8] = { 0x00, 224, 1, 2, 3, 4, 5, 6 };
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, f0, 8, 0, &m));
    const uint8_t f1[8] = { 0x00, 0, 1, 2, 3, 4, 5, 6 };
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, f1, 8, 0, &m));
    TEST_ASSERT_EQUAL_INT(0, n2k_fp_active_count(&fp));
}

static void test_short_message_in_one_frame(void)
{
    /* a fast-packet PGN whose total length fits in frame 0 */
    n2k_fp_t fp;
    n2k_msg_t m;
    n2k_fp_init(&fp);
    n2k_id_t id = fid(129029, 1);
    const uint8_t f0[8] = { 0x20, 4, 9, 8, 7, 6, 0xFF, 0xFF };
    TEST_ASSERT_EQUAL(ND_OK, n2k_fp_add(&fp, &id, f0, 8, 0, &m));
    TEST_ASSERT_EQUAL_UINT8(4, m.len);
    TEST_ASSERT_EQUAL_UINT8(9, m.data[0]);
    TEST_ASSERT_EQUAL_UINT8(6, m.data[3]);
}

static void test_missing_frame_drops_session(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[30], frames[6][8];
    n2k_fp_init(&fp);
    fill_pattern(payload, sizeof(payload), 0);
    build_frames(1, payload, sizeof(payload), frames);   /* 1 + 4 frames */
    n2k_id_t id = fid(129038, 9);

    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[0], 8, 0, &m));
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[1], 8, 1, &m));
    /* frame 2 lost; frame 3 arrives */
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, frames[3], 8, 2, &m));
    TEST_ASSERT_EQUAL_INT(0, n2k_fp_active_count(&fp));
    TEST_ASSERT_EQUAL_UINT32(1, fp.stats.dropped_order);
    /* the late frames 2 and 4 must not complete a message (orphans) */
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, frames[2], 8, 3, &m));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, frames[4], 8, 4, &m));
    TEST_ASSERT_EQUAL_UINT32(0, fp.stats.completed);
}

static void test_missing_last_frame_never_completes(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[20], frames[4][8];
    n2k_fp_init(&fp);
    fill_pattern(payload, sizeof(payload), 0);
    int n = build_frames(0, payload, sizeof(payload), frames);   /* 1 + 2 frames */
    n2k_id_t id = fid(129038, 9);
    for (int i = 0; i < n - 1; i++) {
        TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[i], 8, i, &m));
    }
    TEST_ASSERT_EQUAL_INT(1, n2k_fp_active_count(&fp));
    TEST_ASSERT_EQUAL_UINT32(0, fp.stats.completed);
}

static void test_out_of_order_frames(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[20], frames[4][8];
    n2k_fp_init(&fp);
    fill_pattern(payload, sizeof(payload), 0);
    build_frames(2, payload, sizeof(payload), frames);
    n2k_id_t id = fid(129794, 5);
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[0], 8, 0, &m));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, frames[2], 8, 1, &m));  /* 2 before 1 */
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, frames[1], 8, 2, &m));  /* session gone */
    TEST_ASSERT_EQUAL_UINT32(0, fp.stats.completed);
}

static void test_wrong_sequence_id_mid_message(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[20], a[4][8], b[4][8];
    n2k_fp_init(&fp);
    fill_pattern(payload, sizeof(payload), 0);
    build_frames(2, payload, sizeof(payload), a);
    build_frames(5, payload, sizeof(payload), b);
    n2k_id_t id = fid(129794, 5);
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, a[0], 8, 0, &m));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, b[1], 8, 1, &m));  /* seq 5 into seq 2 session */
    TEST_ASSERT_EQUAL_INT(0, n2k_fp_active_count(&fp));
}

static void test_new_sequence_restarts(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t p1[20], p2[20], a[4][8], b[4][8];
    n2k_fp_init(&fp);
    fill_pattern(p1, 20, 0);
    fill_pattern(p2, 20, 100);
    build_frames(1, p1, 20, a);
    int n = build_frames(2, p2, 20, b);
    n2k_id_t id = fid(129794, 5);
    /* message A is interrupted after 2 frames, B starts with a new sequence id */
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, a[0], 8, 0, &m));
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, a[1], 8, 1, &m));
    nd_err_t e = ND_ERR_INCOMPLETE;
    for (int i = 0; i < n; i++) {
        e = n2k_fp_add(&fp, &id, b[i], 8, 2 + i, &m);
    }
    TEST_ASSERT_EQUAL(ND_OK, e);
    TEST_ASSERT_EQUAL_MEMORY(p2, m.data, 20);
    TEST_ASSERT_EQUAL_UINT32(1, fp.stats.restarted);
    TEST_ASSERT_EQUAL_INT(0, n2k_fp_active_count(&fp));
}

static void test_interleaved_two_sources(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t pa[45], pb[45], fa[8][8], fb[8][8];
    n2k_fp_init(&fp);
    fill_pattern(pa, 45, 0x10);
    fill_pattern(pb, 45, 0x80);
    int na = build_frames(4, pa, 45, fa);
    int nb = build_frames(4, pb, 45, fb);       /* same sequence id on purpose */
    TEST_ASSERT_EQUAL_INT(na, nb);
    n2k_id_t ia = fid(129029, 0x10), ib = fid(129029, 0x20);

    int got = 0;
    for (int i = 0; i < na; i++) {
        nd_err_t e = n2k_fp_add(&fp, &ia, fa[i], 8, 100 + 2 * i, &m);
        if (e == ND_OK) {
            TEST_ASSERT_EQUAL_UINT8(0x10, m.id.source);
            TEST_ASSERT_EQUAL_MEMORY(pa, m.data, 45);
            got++;
        }
        e = n2k_fp_add(&fp, &ib, fb[i], 8, 101 + 2 * i, &m);
        if (e == ND_OK) {
            TEST_ASSERT_EQUAL_UINT8(0x20, m.id.source);
            TEST_ASSERT_EQUAL_MEMORY(pb, m.data, 45);
            got++;
        }
    }
    TEST_ASSERT_EQUAL_INT(2, got);
    TEST_ASSERT_EQUAL_UINT32(2, fp.stats.completed);
}

static void test_interleaved_two_pgns_same_source(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t pa[25], pb[25], fa[8][8], fb[8][8];
    n2k_fp_init(&fp);
    fill_pattern(pa, 25, 1);
    fill_pattern(pb, 25, 50);
    int na = build_frames(1, pa, 25, fa);
    int nb = build_frames(2, pb, 25, fb);
    n2k_id_t ia = fid(129038, 0x2B), ib = fid(129794, 0x2B);
    int got = 0;
    for (int i = 0; i < na; i++) {
        if (n2k_fp_add(&fp, &ia, fa[i], 8, 10 + i, &m) == ND_OK) {
            TEST_ASSERT_EQUAL_UINT32(129038, m.id.pgn);
            TEST_ASSERT_EQUAL_MEMORY(pa, m.data, 25);
            got++;
        }
        if (i < nb && n2k_fp_add(&fp, &ib, fb[i], 8, 10 + i, &m) == ND_OK) {
            TEST_ASSERT_EQUAL_UINT32(129794, m.id.pgn);
            TEST_ASSERT_EQUAL_MEMORY(pb, m.data, 25);
            got++;
        }
    }
    TEST_ASSERT_EQUAL_INT(2, got);
}

static void test_sixteen_plus_concurrent_sessions(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[20], frames[4][8];
    n2k_fp_init(&fp);
    TEST_ASSERT_TRUE(N2K_FP_SESSIONS >= 16);
    fill_pattern(payload, 20, 0);
    int n = build_frames(1, payload, 20, frames);

    /* 16 different sources each send frame 0, then frame 1, ... in lock step */
    for (int f = 0; f < n - 1; f++) {
        for (int s = 0; s < 16; s++) {
            n2k_id_t id = fid(129029, (uint8_t)(0x30 + s));
            TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[f], 8, 10 + f, &m));
        }
    }
    TEST_ASSERT_EQUAL_INT(16, n2k_fp_active_count(&fp));
    int done = 0;
    for (int s = 0; s < 16; s++) {
        n2k_id_t id = fid(129029, (uint8_t)(0x30 + s));
        if (n2k_fp_add(&fp, &id, frames[n - 1], 8, 40, &m) == ND_OK) {
            TEST_ASSERT_EQUAL_UINT8((uint8_t)(0x30 + s), m.id.source);
            TEST_ASSERT_EQUAL_MEMORY(payload, m.data, 20);
            done++;
        }
    }
    TEST_ASSERT_EQUAL_INT(16, done);
    TEST_ASSERT_EQUAL_UINT32(0, fp.stats.evicted);
}

static void test_table_full_evicts_oldest(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[20], frames[4][8];
    n2k_fp_init(&fp);
    fill_pattern(payload, 20, 0);
    build_frames(1, payload, 20, frames);
    for (int s = 0; s < N2K_FP_SESSIONS; s++) {
        n2k_id_t id = fid(129029, (uint8_t)s);
        TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[0], 8, 100 + s, &m));
    }
    n2k_id_t extra = fid(129029, 0xA0);
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &extra, frames[0], 8, 200, &m));
    TEST_ASSERT_EQUAL_UINT32(1, fp.stats.evicted);
    TEST_ASSERT_EQUAL_INT(N2K_FP_SESSIONS, n2k_fp_active_count(&fp));
    /* source 0 (the oldest) lost its session; source 1 still has it */
    n2k_id_t i0 = fid(129029, 0), i1 = fid(129029, 1);
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &i0, frames[1], 8, 201, &m));
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &i1, frames[1], 8, 201, &m));
}

static void test_timeout_750ms(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[20], frames[4][8];
    n2k_fp_init(&fp);
    fill_pattern(payload, 20, 0);
    int n = build_frames(1, payload, 20, frames);
    n2k_id_t id = fid(129794, 5);

    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[0], 8, 1000, &m));
    /* exactly 750 ms later is still accepted */
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[1], 8, 1750, &m));
    /* 751 ms after the previous frame: expired, continuation becomes an orphan */
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, frames[2], 8, 2501, &m));
    TEST_ASSERT_EQUAL_UINT32(1, fp.stats.dropped_timeout);
    TEST_ASSERT_EQUAL_INT(0, n2k_fp_active_count(&fp));
    (void)n;
}

static void test_timeout_swept_by_other_traffic(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[20], frames[4][8];
    n2k_fp_init(&fp);
    fill_pattern(payload, 20, 0);
    build_frames(1, payload, 20, frames);
    n2k_id_t id = fid(129794, 5), other = fid(130306, 7);
    const uint8_t d[8] = { 0 };
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[0], 8, 0, &m));
    TEST_ASSERT_EQUAL_INT(1, n2k_fp_active_count(&fp));
    TEST_ASSERT_EQUAL(ND_OK, n2k_fp_add(&fp, &other, d, 8, 800, &m));   /* any later frame sweeps */
    TEST_ASSERT_EQUAL_INT(0, n2k_fp_active_count(&fp));
}

static void test_new_message_after_timeout_works(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    uint8_t payload[20], frames[4][8];
    n2k_fp_init(&fp);
    fill_pattern(payload, 20, 7);
    int n = build_frames(1, payload, 20, frames);
    n2k_id_t id = fid(129794, 5);
    TEST_ASSERT_EQUAL(ND_ERR_INCOMPLETE, n2k_fp_add(&fp, &id, frames[0], 8, 0, &m));
    nd_err_t e = ND_ERR_INCOMPLETE;
    for (int i = 0; i < n; i++) {
        e = n2k_fp_add(&fp, &id, frames[i], 8, 5000 + i, &m);   /* restart long after */
    }
    TEST_ASSERT_EQUAL(ND_OK, e);
    TEST_ASSERT_EQUAL_MEMORY(payload, m.data, 20);
}

static void test_bad_arguments_and_short_frames(void)
{
    n2k_fp_t fp;
    n2k_msg_t m;
    n2k_fp_init(&fp);
    n2k_id_t id = fid(129029, 1);
    const uint8_t d[8] = { 0 };
    TEST_ASSERT_EQUAL(ND_ERR_ARG, n2k_fp_add(NULL, &id, d, 8, 0, &m));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, n2k_fp_add(&fp, NULL, d, 8, 0, &m));
    TEST_ASSERT_EQUAL(ND_ERR_ARG, n2k_fp_add(&fp, &id, d, 9, 0, &m));
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, d, 0, 0, &m));
    /* frame 0 claims 20 bytes but carries only 4 data bytes */
    const uint8_t f0[8] = { 0x00, 20, 1, 2, 3, 4, 0, 0 };
    TEST_ASSERT_EQUAL(ND_ERR_FORMAT, n2k_fp_add(&fp, &id, f0, 4, 0, &m));
    TEST_ASSERT_EQUAL_INT(0, n2k_fp_active_count(&fp));
}

static void test_real_captured_fast_packets(void)
{
    /* canboat samples: 129029 (43 bytes, 7 frames), 129540 (147 bytes, 22 frames),
     * 129794 (76 bytes, 11 frames), 126996 (134 bytes, 20 frames) */
    n2k_msg_t m;
    n2k_fp_t fp;
    n2k_fp_init(&fp);
    TEST_ASSERT_EQUAL(ND_OK, feed_frames(&fp, S_129029, S_129029_N, 0, &m));
    TEST_ASSERT_EQUAL_UINT8(43, m.len);
    TEST_ASSERT_EQUAL_UINT32(129029, m.id.pgn);
    TEST_ASSERT_EQUAL(ND_OK, feed_frames(&fp, S_129540, S_129540_N, 100, &m));
    TEST_ASSERT_EQUAL_UINT8(147, m.len);
    TEST_ASSERT_EQUAL(ND_OK, feed_frames(&fp, S_129794, S_129794_N, 200, &m));
    TEST_ASSERT_EQUAL_UINT8(76, m.len);
    TEST_ASSERT_EQUAL(ND_OK, feed_frames(&fp, S_126996_GARMIN, S_126996_GARMIN_N, 300, &m));
    TEST_ASSERT_EQUAL_UINT8(134, m.len);
    TEST_ASSERT_EQUAL_UINT32(4, fp.stats.completed);
    TEST_ASSERT_EQUAL_UINT32(0, fp.stats.dropped_order);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_single_frame_passthrough);
    RUN_TEST(test_in_order_assembly);
    RUN_TEST(test_max_length_223);
    RUN_TEST(test_length_over_223_rejected);
    RUN_TEST(test_short_message_in_one_frame);
    RUN_TEST(test_missing_frame_drops_session);
    RUN_TEST(test_missing_last_frame_never_completes);
    RUN_TEST(test_out_of_order_frames);
    RUN_TEST(test_wrong_sequence_id_mid_message);
    RUN_TEST(test_new_sequence_restarts);
    RUN_TEST(test_interleaved_two_sources);
    RUN_TEST(test_interleaved_two_pgns_same_source);
    RUN_TEST(test_sixteen_plus_concurrent_sessions);
    RUN_TEST(test_table_full_evicts_oldest);
    RUN_TEST(test_timeout_750ms);
    RUN_TEST(test_timeout_swept_by_other_traffic);
    RUN_TEST(test_new_message_after_timeout_works);
    RUN_TEST(test_bad_arguments_and_short_frames);
    RUN_TEST(test_real_captured_fast_packets);
    return UNITY_END();
}
