/* Helpers shared by the n2k bus host tests. */
#pragma once

#include "unity.h"
#include "n2k_test_util.h"
#include "n2k_core.h"

#define D1E9(exp, act) TEST_ASSERT_DOUBLE_WITHIN(1e-9, (exp), (act))

/* ---- captured transmit frames ------------------------------------------------ */
typedef struct {
    n2k_can_frame_t f[96];
    int             n;
    bool            fail;
} txcap_t;

static inline bool cap_tx(const n2k_can_frame_t *f, void *ctx)
{
    txcap_t *c = ctx;
    if (c->fail) {
        return false;
    }
    if (c->n < 96) {
        c->f[c->n++] = *f;
    }
    return true;
}

/* ---- captured events ------------------------------------------------------------ */
typedef struct {
    nd_event_t ev[64];
    int        n;
} evcap_t;

static inline void cap_ev(const nd_event_t *e, void *ctx)
{
    evcap_t *c = ctx;
    if (c->n < 64) {
        c->ev[c->n++] = *e;
    }
}

static inline int ev_count(const evcap_t *c, nd_event_type_t t)
{
    int n = 0;
    for (int i = 0; i < c->n; i++) {
        if (c->ev[i].type == t) {
            n++;
        }
    }
    return n;
}

static inline const nd_event_t *ev_find(const evcap_t *c, nd_event_type_t t)
{
    for (int i = 0; i < c->n; i++) {
        if (c->ev[i].type == t) {
            return &c->ev[i];
        }
    }
    return NULL;
}

/* ---- frame helpers --------------------------------------------------------------- */
static inline n2k_id_t frame_id(const n2k_can_frame_t *f)
{
    return n2k_id_decode(f->id);
}

/** Feed one PGN payload into the core as CAN frames (fast packet when the PGN needs it). */
static inline void feed_pgn(n2k_core_t *c, uint32_t pgn, uint8_t src, uint8_t dest,
                            const uint8_t *pl, size_t len, nd_time_ms_t now)
{
    static uint8_t seq;
    n2k_can_frame_t fr[40];
    if (n2k_pgn_is_fast_packet(pgn)) {
        size_t n = n2k_fp_encode(6, pgn, src, dest, seq++, pl, len, fr, 40);
        TEST_ASSERT_TRUE(n > 0);
        for (size_t i = 0; i < n; i++) {
            n2k_core_on_frame(c, fr[i].id, fr[i].data, fr[i].len, now);
        }
    } else {
        fr[0] = n2k_frame_make(6, pgn, src, dest, pl, (uint8_t)len);
        n2k_core_on_frame(c, fr[0].id, fr[0].data, fr[0].len, now);
    }
}

/** Feed recorded sample frames into the core. */
static inline void feed_samples(n2k_core_t *c, const sample_frame_t *f, int n, nd_time_ms_t now)
{
    for (int i = 0; i < n; i++) {
        n2k_core_on_frame(c, f[i].can_id, f[i].d, f[i].dlc, now);
    }
}

/** Reassemble the fast-packet / single messages found in captured frames (in order). */
static inline int reassemble(const txcap_t *c, int from, n2k_msg_t *out, int max)
{
    n2k_fp_t fp;
    int cnt = 0;
    n2k_fp_init(&fp);
    for (int i = from; i < c->n && cnt < max; i++) {
        n2k_id_t id = frame_id(&c->f[i]);
        if (n2k_fp_add(&fp, &id, c->f[i].data, c->f[i].len, 1000, &out[cnt]) == ND_OK) {
            cnt++;
        }
    }
    return cnt;
}

static inline uint64_t test_name(uint32_t unique)
{
    n2k_name_t n;
    memset(&n, 0, sizeof n);
    n.unique_number     = unique;
    n.manufacturer_code = 229;
    n.device_function   = 150;
    n.device_class      = 25;
    n.industry_group    = 4;
    n.arbitrary_address = true;
    return n2k_name_encode(&n);
}
