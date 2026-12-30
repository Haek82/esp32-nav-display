#include "unity.h"
#include "set_ruuvi.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Key/value fake of the NVS backend (keys ruu0..ruu7). */
typedef struct { uint8_t d[64]; size_t len; bool used; } ent_t;
static ent_t    s_kv[8];
static unsigned s_writes, s_commits;
static bool     s_fail;

static int idx(const char *k)
{
    TEST_ASSERT_EQUAL_INT(0, strncmp(k, "ruu", 3));
    return k[3] - '0';
}
static nd_err_t rd(void *c, const char *k, void *buf, size_t cap, size_t *len)
{
    (void)c;
    ent_t *e = &s_kv[idx(k)];
    if (!e->used) return ND_ERR_NOT_FOUND;
    if (e->len > cap) return ND_ERR_FULL;
    memcpy(buf, e->d, e->len);
    *len = e->len;
    return ND_OK;
}
static nd_err_t wr(void *c, const char *k, const void *d, size_t len)
{
    (void)c;
    s_writes++;
    if (s_fail) return ND_ERR_IO;
    ent_t *e = &s_kv[idx(k)];
    memcpy(e->d, d, len);
    e->len = len;
    e->used = true;
    return ND_OK;
}
static nd_err_t cm(void *c) { (void)c; s_commits++; return s_fail ? ND_ERR_IO : ND_OK; }
static const set_backend_t BE = { NULL, rd, wr, cm };

static const uint8_t A[6] = { 1, 2, 3, 4, 0x88, 0x4F };
static const uint8_t B[6] = { 2, 2, 3, 4, 5, 6 };
static const uint8_t C[6] = { 3, 2, 3, 4, 5, 6 };

void setUp(void)
{
    memset(s_kv, 0, sizeof s_kv);
    s_writes = s_commits = 0;
    s_fail = false;
    set_ruuvi_load(&BE);
}
void tearDown(void) {}

static set_ruuvi_tag_t mk(const uint8_t mac[6], const char *name, set_ruuvi_use_t use)
{
    set_ruuvi_tag_t t;
    set_ruuvi_defaults(&t);
    memcpy(t.mac, mac, 6);
    set_ruuvi_name_cut(t.name, name);
    t.use = (uint8_t)use;
    return t;
}
static set_ruuvi_tag_t get(int s)
{
    set_ruuvi_tag_t t;
    TEST_ASSERT_TRUE(set_ruuvi_get(s, &t));
    return t;
}
static void put(int s, set_ruuvi_tag_t t) { TEST_ASSERT_EQUAL_INT(ND_OK, set_ruuvi_put(s, &t, NULL)); }

void test_defaults_and_first_barometer(void)
{
    TEST_ASSERT_FALSE(get(0).used);
    TEST_ASSERT_EQUAL_INT(0, set_ruuvi_first_free());
    put(0, mk(A, "Cabin", SET_RUUVI_USE_CABIN));
    set_ruuvi_tag_t t = get(0);
    TEST_ASSERT_TRUE(t.used && t.baro);
    TEST_ASSERT_FALSE(t.lo_en || t.hi_en || t.rh_en);
    TEST_ASSERT_EQUAL_DOUBLE(3.0, t.lo_c);
    TEST_ASSERT_EQUAL_DOUBLE(30.0, t.hi_c);
    TEST_ASSERT_EQUAL_DOUBLE(80.0, t.rh_pct);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, t.corr_hpa);
    put(1, mk(B, "Outside", SET_RUUVI_USE_OUTSIDE));
    TEST_ASSERT_FALSE(get(1).baro);
    TEST_ASSERT_EQUAL_INT(0, set_ruuvi_find(A));
    TEST_ASSERT_EQUAL_INT(1, set_ruuvi_find(B));
    TEST_ASSERT_EQUAL_INT(-1, set_ruuvi_find(C));
    TEST_ASSERT_EQUAL_INT(2, set_ruuvi_first_free());
}

void test_one_tag_per_use_and_one_barometer(void)
{
    put(0, mk(A, "a", SET_RUUVI_USE_CABIN));
    put(1, mk(B, "b", SET_RUUVI_USE_OUTSIDE));
    set_ruuvi_tag_t t = mk(C, "c", SET_RUUVI_USE_CABIN);
    t.baro = true;
    uint8_t others = 0;
    TEST_ASSERT_EQUAL_INT(ND_OK, set_ruuvi_put(2, &t, &others));
    TEST_ASSERT_EQUAL_HEX8(0x01, others);
    TEST_ASSERT_EQUAL_INT(SET_RUUVI_USE_NONE, get(0).use);
    TEST_ASSERT_FALSE(get(0).baro);
    TEST_ASSERT_EQUAL_INT(SET_RUUVI_USE_CABIN, get(2).use);
    TEST_ASSERT_TRUE(get(2).baro);
    TEST_ASSERT_EQUAL_INT(SET_RUUVI_USE_OUTSIDE, get(1).use);
    /* a later update may switch the barometer off everywhere */
    t.baro = false;
    put(2, t);
    TEST_ASSERT_FALSE(get(2).baro);
}

void test_validation(void)
{
    static const uint8_t Z[6] = {0};
    set_ruuvi_tag_t t = mk(Z, "z", SET_RUUVI_USE_NONE);
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_ruuvi_put(0, &t, NULL));
    t = mk(A, "a", SET_RUUVI_USE_NONE);
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_ruuvi_put(8, &t, NULL));
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_ruuvi_put(-1, &t, NULL));
    t.use = 3;
    TEST_ASSERT_EQUAL_INT(ND_ERR_ARG, set_ruuvi_put(0, &t, NULL));
    t.use = 0;
    t.corr_hpa = 20.1;
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_ruuvi_put(0, &t, NULL));
    t.corr_hpa = NAN;
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_ruuvi_put(0, &t, NULL));
    t.corr_hpa = -20.0;
    t.rh_pct = 101;
    TEST_ASSERT_EQUAL_INT(ND_ERR_RANGE, set_ruuvi_put(0, &t, NULL));
    t.rh_pct = 80;
    t.corr_hpa = -0.54;
    put(0, t);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, -0.5, get(0).corr_hpa);
    TEST_ASSERT_EQUAL_INT(ND_ERR_STATE, set_ruuvi_put(1, &t, NULL));   /* same MAC */
}

void test_name_cut_at_character_boundary(void)
{
    char out[SET_RUUVI_NAME_MAX + 1];
    set_ruuvi_name_cut(out, "abcdefghijklmnopqrstuv\xc3\xa4z");   /* 22 + 2 bytes + 1 */
    TEST_ASSERT_EQUAL_STRING("abcdefghijklmnopqrstuv", out);
    set_ruuvi_name_cut(out, "abcdefghijklmnopqrstu\xc3\xa4z");
    TEST_ASSERT_EQUAL_STRING("abcdefghijklmnopqrstu\xc3\xa4", out);
    set_ruuvi_name_cut(out, NULL);
    TEST_ASSERT_EQUAL_STRING("", out);
    put(0, mk(A, "", SET_RUUVI_USE_NONE));
    TEST_ASSERT_EQUAL_STRING("Ruuvi 884F", get(0).name);
}

void test_flush_is_deferred_and_round_trips(void)
{
    set_ruuvi_tag_t t = mk(A, "J\xc3\xa4\xc3\xa4kaappi", SET_RUUVI_USE_OUTSIDE);
    t.corr_hpa = -0.5;
    t.lo_en = t.rh_en = true;
    t.lo_c = -12.3;
    t.hi_c = 8.0;
    t.rh_pct = 75;
    put(3, t);
    TEST_ASSERT_TRUE(set_ruuvi_dirty());
    TEST_ASSERT_EQUAL_UINT(0, s_writes);                  /* put writes nothing */
    TEST_ASSERT_EQUAL_INT(ND_OK, set_ruuvi_flush(1000, false));
    TEST_ASSERT_EQUAL_UINT(1, s_writes);
    TEST_ASSERT_EQUAL_UINT(1, s_commits);
    TEST_ASSERT_EQUAL_size_t(SET_RUUVI_REC_LEN, s_kv[3].len);
    put(1, mk(B, "b", SET_RUUVI_USE_NONE));
    TEST_ASSERT_EQUAL_INT(ND_ERR_STATE, set_ruuvi_flush(30000, false));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_ruuvi_flush(62000, false));

    const set_ruuvi_tag_t before = get(3);
    TEST_ASSERT_EQUAL_INT(ND_OK, set_ruuvi_load(&BE));
    const set_ruuvi_tag_t after = get(3);
    TEST_ASSERT_EQUAL_MEMORY(&before, &after, sizeof before);
    TEST_ASSERT_TRUE(get(1).used);
    TEST_ASSERT_FALSE(set_ruuvi_dirty());

    TEST_ASSERT_EQUAL_INT(ND_OK, set_ruuvi_clear(3));
    TEST_ASSERT_EQUAL_INT(ND_OK, set_ruuvi_flush(100000, true));
    set_ruuvi_load(&BE);
    TEST_ASSERT_FALSE(get(3).used);
    TEST_ASSERT_TRUE(get(1).used);
}

void test_write_failure_stays_dirty(void)
{
    put(0, mk(A, "a", 0));
    s_fail = true;
    TEST_ASSERT_EQUAL_INT(ND_ERR_IO, set_ruuvi_flush(1000, true));
    TEST_ASSERT_TRUE(set_ruuvi_dirty());
    s_fail = false;
    TEST_ASSERT_EQUAL_INT(ND_OK, set_ruuvi_flush(1001, true));
    TEST_ASSERT_FALSE(set_ruuvi_dirty());
}

void test_corrupt_records_read_as_empty(void)
{
    put(0, mk(A, "a", 0));
    set_ruuvi_flush(0, true);
    ent_t good = s_kv[0];

    s_kv[0].d[0] = 2;                                   /* unknown version */
    set_ruuvi_load(&BE);
    TEST_ASSERT_FALSE(get(0).used);
    s_kv[0] = good;
    s_kv[0].len = 10;                                   /* short */
    set_ruuvi_load(&BE);
    TEST_ASSERT_FALSE(get(0).used);
    s_kv[0] = good;
    s_kv[0].len = 64;                                   /* longer than a record */
    TEST_ASSERT_EQUAL_INT(ND_OK, set_ruuvi_load(&BE));
    TEST_ASSERT_FALSE(get(0).used);
    s_kv[0] = good;
    memset(s_kv[0].d + 8, 'x', 24);                     /* name without NUL */
    set_ruuvi_load(&BE);
    TEST_ASSERT_FALSE(get(0).used);
    s_kv[0] = good;
    s_kv[0].d[32] = 9;                                  /* unknown use */
    set_ruuvi_load(&BE);
    TEST_ASSERT_FALSE(get(0).used);
    s_kv[0] = good;
    s_kv[1] = good;                                     /* duplicate MAC */
    set_ruuvi_load(&BE);
    TEST_ASSERT_TRUE(get(0).used);
    TEST_ASSERT_FALSE(get(1).used);
}

void test_transient_is_never_stored(void)
{
    put(0, mk(A, "a", 0));
    set_ruuvi_flush(0, true);
    set_ruuvi_clear(0);                                 /* removal still pending ... */
    set_ruuvi_tag_t demo = mk(B, "demo", SET_RUUVI_USE_CABIN);
    TEST_ASSERT_EQUAL_INT(ND_OK, set_ruuvi_put_transient(0, &demo, NULL));
    TEST_ASSERT_TRUE(set_ruuvi_is_transient(0));
    set_ruuvi_flush(1, true);                           /* ... and is written as empty */
    demo.lo_en = true;
    put(0, demo);                                       /* a later edit stays transient */
    TEST_ASSERT_FALSE(set_ruuvi_dirty());
    set_ruuvi_clear(0);
    TEST_ASSERT_FALSE(set_ruuvi_dirty());
    TEST_ASSERT_FALSE(set_ruuvi_is_transient(0));
    set_ruuvi_load(&BE);
    TEST_ASSERT_FALSE(get(0).used);
}

void test_reset_all_and_set_flush_cover_tags(void)
{
    set_init();
    put(2, mk(A, "a", 0));
    TEST_ASSERT_TRUE(set_dirty());
    static set_ram_t ram;
    set_backend_t be;
    set_ram_backend_init(&ram, &be);
    set_set_backend(&be);
    TEST_ASSERT_EQUAL_INT(ND_OK, set_flush(0, true));   /* no table setting dirty */
    TEST_ASSERT_EQUAL_UINT(1, s_writes);
    TEST_ASSERT_EQUAL_UINT(0, ram.writes);
    const uint32_t g = set_ruuvi_generation();
    set_reset_all();
    TEST_ASSERT_FALSE(get(2).used);
    TEST_ASSERT_TRUE(set_ruuvi_generation() != g);
    TEST_ASSERT_TRUE(set_ruuvi_dirty());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_defaults_and_first_barometer);
    RUN_TEST(test_one_tag_per_use_and_one_barometer);
    RUN_TEST(test_validation);
    RUN_TEST(test_name_cut_at_character_boundary);
    RUN_TEST(test_flush_is_deferred_and_round_trips);
    RUN_TEST(test_write_failure_stays_dirty);
    RUN_TEST(test_corrupt_records_read_as_empty);
    RUN_TEST(test_transient_is_never_stored);
    RUN_TEST(test_reset_all_and_set_flush_cover_tags);
    return UNITY_END();
}
