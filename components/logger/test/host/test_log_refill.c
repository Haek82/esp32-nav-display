#include "unity.h"
#include "log_refill.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

#define BASE_UTC 1794614400000LL   /* 2026-11-14T00:00:00Z */
#define SECS     7200

typedef struct {
    char  *buf;
    size_t len, cap, pos;
} text_t;

static void text_add(text_t *t, const char *s, size_t n)
{
    TEST_ASSERT_TRUE(t->len + n <= t->cap);
    memcpy(t->buf + t->len, s, n);
    t->len += n;
}

static bool text_next(void *ctx, char *buf, size_t cap)
{
    text_t *t = ctx;
    size_t i = t->pos;
    while (i < t->len && t->buf[i] != '\n') {
        i++;
    }
    if (i >= t->len) {
        return false;                 /* unterminated tail is never returned */
    }
    size_t n = i - t->pos;
    TEST_ASSERT_TRUE(n + 1 <= cap);
    memcpy(buf, t->buf + t->pos, n);
    buf[n] = '\0';
    t->pos = i + 1;
    return true;
}

static void fill_snap(bd_snapshot_t *s, int sec, nd_time_ms_t now)
{
    memset(s, 0, sizeof *s);
    for (int ch = 0; ch < log_channel_count(); ch++) {
        const log_channel_t *c = log_channel(ch);
        bool stale;
        double v;
        if (c->file == LOG_FILE_ENERGY) {
            int blk = sec / 10;                       /* constant inside a 10 s block */
            stale = ((blk + ch) % 7) == 0;
            v = 1.0 + ((blk * (ch + 3)) % 50) * 0.1;
        } else {
            stale = ((sec + ch) % 53) < 3;
            v = 1.0 + ((sec * (ch + 3)) % 500) * 0.01;
        }
        if (c->circ_period > 0) {
            v = ND_DEG2RAD(((sec * (ch + 1)) % 360) - 180.0);   /* crosses north / the +-180 wrap */
        }
        s->f[c->field].v = v;
        s->f[c->field].t = stale ? 0 : now;
    }
}

void test_refill_equals_live(void)
{
    log_rings_cfg_t cfg = { 48, 32, 100, 360, 60, 0, 0 };     /* T2 = 1 h, T3 = 1 h so both wrap */
    log_rings_t *a = malloc(sizeof *a), *b = malloc(sizeof *b);
    void *ma = malloc(log_rings_size(&cfg)), *mb = malloc(log_rings_size(&cfg));
    TEST_ASSERT_EQUAL(ND_OK, log_rings_init(a, &cfg, ma, log_rings_size(&cfg)));
    TEST_ASSERT_EQUAL(ND_OK, log_rings_init(b, &cfg, mb, log_rings_size(&cfg)));
    log_rings_set_time_offset(a, BASE_UTC - 10000);
    log_rings_set_time_offset(b, BASE_UTC - 10000);

    text_t txt[LOG_FILE_SAMPLED_COUNT];
    for (int i = 0; i < LOG_FILE_SAMPLED_COUNT; i++) {
        txt[i] = (text_t){ malloc(4u << 20), 0, 4u << 20, 0 };
        char h[800];
        size_t n = log_csv_header((log_file_t)i, h, sizeof h);
        text_add(&txt[i], h, n);
    }
    bd_snapshot_t snap;
    for (int sec = 0; sec < SECS; sec++) {
        nd_time_ms_t now = (nd_time_ms_t)(sec + 10) * 1000;
        fill_snap(&snap, sec, now);
        TEST_ASSERT_EQUAL(ND_OK, log_rings_sample(a, &snap, now));
        log_row_meta_t m = { BASE_UTC + (int64_t)sec * 1000, now, LOG_POS_GNSS };
        char row[700];
        for (int f = 0; f < LOG_FILE_SAMPLED_COUNT; f++) {
            if (f == LOG_FILE_ENERGY && sec % 10 != 0) {
                continue;
            }
            size_t n = log_csv_row_snapshot((log_file_t)f, &m, &snap, now, row, sizeof row);
            TEST_ASSERT_TRUE(n > 0);
            text_add(&txt[f], row, n);
        }
    }
    text_add(&txt[LOG_FILE_NAV], "2026-11-14T02:00:00.000Z,12", 27);   /* power cut mid-line */

    log_line_src_t src[LOG_FILE_SAMPLED_COUNT];
    for (int i = 0; i < LOG_FILE_SAMPLED_COUNT; i++) {
        src[i].next = text_next;
        src[i].ctx = &txt[i];
    }
    log_refill_stats_t st;
    int64_t t_now = BASE_UTC + (int64_t)(SECS - 1) * 1000;
    TEST_ASSERT_EQUAL(ND_OK, log_refill(b, src, t_now, &st));
    TEST_ASSERT_EQUAL(0, st.bad);
    TEST_ASSERT_TRUE(st.rows > 0);
    TEST_ASSERT_TRUE(st.skipped >= 3);                 /* the three header lines */

    for (int tier = LOG_TIER_2; tier <= LOG_TIER_3; tier++) {
        int64_t last = log_rings_last_slot(a, (log_tier_t)tier);
        TEST_ASSERT_EQUAL_INT64(last, log_rings_last_slot(b, (log_tier_t)tier));
        int64_t cap = a->tier[tier].cap;
        int checked = 0, with_data = 0;
        for (int ch = 0; ch < log_channel_count(); ch++) {
            if (a->t23_index[ch] < 0) {
                continue;
            }
            for (int64_t s = last - cap + 1; s <= last; s++) {
                int16_t va[3], vb[3];
                TEST_ASSERT_TRUE(log_rings_get(a, (log_tier_t)tier, ch, s, va));
                TEST_ASSERT_TRUE(log_rings_get(b, (log_tier_t)tier, ch, s, vb));
                char msg[64];
                snprintf(msg, sizeof msg, "tier %d ch %d slot %lld", tier, ch, (long long)s);
                TEST_ASSERT_EQUAL_INT16_MESSAGE(va[0], vb[0], msg);
                TEST_ASSERT_EQUAL_INT16_MESSAGE(va[1], vb[1], msg);
                TEST_ASSERT_EQUAL_INT16_MESSAGE(va[2], vb[2], msg);
                checked++;
                with_data += va[1] != LOG_NODATA;
            }
        }
        TEST_ASSERT_TRUE(checked > 1000);
        TEST_ASSERT_TRUE(with_data > checked / 2);     /* the comparison is not vacuous */
    }
    for (int i = 0; i < LOG_FILE_SAMPLED_COUNT; i++) {
        free(txt[i].buf);
    }
    free(a);
    free(b);
    free(ma);
    free(mb);
}

void test_refill_skips_bad_and_out_of_range(void)
{
    log_rings_cfg_t cfg = { 48, 32, 100, 360, 60, 0, 0 };
    log_rings_t *r = malloc(sizeof *r);
    void *m = malloc(log_rings_size(&cfg));
    TEST_ASSERT_EQUAL(ND_OK, log_rings_init(r, &cfg, m, log_rings_size(&cfg)));
    const char *wind =
        "utc_iso,uptime_ms,pos_source,awa_deg\n"
        "garbage line\n"
        ",1,none,-45.0,14.00,,,350.0,,,,,\n"                                  /* no utc: skipped */
        "2026-11-14T00:00:10.000Z,1,none,-45.0,14.00,,,350.0,,,,,\n"          /* ok */
        "2026-11-15T00:00:00.000Z,2,none,-45.0,14.00,,,350.0,,,,,\n"          /* in the future */
        "2026-11-13T00:00:00.000Z,2,none,-45.0,14.00,,,350.0,,,,,\n";         /* older than T3 span */
    text_t t = { (char *)wind, strlen(wind), strlen(wind), 0 };
    log_line_src_t src[3] = { { NULL, NULL }, { text_next, &t }, { NULL, NULL } };
    log_refill_stats_t st;
    TEST_ASSERT_EQUAL(ND_OK, log_refill(r, src, BASE_UTC + 60000, &st));
    TEST_ASSERT_EQUAL(1, st.rows);
    TEST_ASSERT_EQUAL(1, st.bad);
    TEST_ASSERT_EQUAL(4, st.skipped);
    int16_t v[3];
    TEST_ASSERT_TRUE(log_rings_get(r, LOG_TIER_2, log_channel_find("aws"), (BASE_UTC + 10000) / 10000, v));
    TEST_ASSERT_EQUAL_INT16(1400, v[1]);
    free(r);
    free(m);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_refill_equals_live);
    RUN_TEST(test_refill_skips_bad_and_out_of_range);
    return UNITY_END();
}
