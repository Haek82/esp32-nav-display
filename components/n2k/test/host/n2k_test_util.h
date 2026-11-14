/* Helpers shared by the n2k codec host tests. */
#pragma once

#include <math.h>
#include <string.h>

#include "n2k_fastpacket.h"
#include "n2k_frame.h"
#include "n2k_pgn.h"
#include "n2k_codec_samples.h"

#define ASSERT_NAN(x) TEST_ASSERT_TRUE_MESSAGE(isnan(x), #x " should be NAN")

/** Write `blen` bits of `v` at bit offset `boff` (little endian, as in canboat). */
static inline void put_bits(uint8_t *buf, unsigned boff, unsigned blen, uint64_t v)
{
    for (unsigned i = 0; i < blen; i++) {
        unsigned pos = boff + i;
        if ((v >> i) & 1u) {
            buf[pos >> 3] |= (uint8_t)(1u << (pos & 7u));
        } else {
            buf[pos >> 3] &= (uint8_t)~(1u << (pos & 7u));
        }
    }
}

/** Write a signed value of `blen` bits. */
static inline void put_sbits(uint8_t *buf, unsigned boff, unsigned blen, int64_t v)
{
    put_bits(buf, boff, blen, (uint64_t)v);
}

/** "Not available" for a signed field: 0x7FFF... (all ones is -1, a valid value). */
static inline void put_signed_na(uint8_t *buf, unsigned boff, unsigned blen)
{
    put_bits(buf, boff, blen, ((uint64_t)1 << (blen - 1)) - 1u);
}

static inline void put_str(uint8_t *buf, unsigned byte_off, unsigned n, const char *s, uint8_t pad)
{
    size_t l = strlen(s);
    for (unsigned i = 0; i < n; i++) {
        buf[byte_off + i] = i < l ? (uint8_t)s[i] : pad;
    }
}

/** A payload buffer pre-filled with 0xFF ("not available"), like a real device does for unused fields. */
static inline void payload_na(uint8_t *buf, size_t n)
{
    memset(buf, 0xFF, n);
}

/** Build an n2k_msg_t directly (no fast-packet reassembly). */
static inline n2k_msg_t make_msg(uint32_t pgn, uint8_t src, const uint8_t *data, size_t len)
{
    n2k_msg_t m;
    memset(&m, 0, sizeof(m));
    m.id.pgn      = pgn;
    m.id.source   = src;
    m.id.dest     = 0xFF;
    m.id.priority = 6;
    m.len         = (uint8_t)len;
    memcpy(m.data, data, len);
    return m;
}

/** Feed recorded raw frames through the assembler (1 ms apart); returns the last status. */
static inline nd_err_t feed_frames(n2k_fp_t *fp, const sample_frame_t *f, int n,
                                   nd_time_ms_t t0, n2k_msg_t *out)
{
    nd_err_t e = ND_ERR_INCOMPLETE;
    for (int i = 0; i < n; i++) {
        n2k_id_t id = n2k_id_decode(f[i].can_id);
        e = n2k_fp_add(fp, &id, f[i].d, f[i].dlc, t0 + (nd_time_ms_t)i, out);
    }
    return e;
}

/** Reassemble one recorded message and decode it. */
static inline nd_err_t load_decode(const sample_frame_t *f, int n, n2k_decoded_t *d, n2k_msg_t *m)
{
    n2k_fp_t fp;
    n2k_fp_init(&fp);
    nd_err_t e = feed_frames(&fp, f, n, 1000, m);
    if (e != ND_OK) {
        return e;
    }
    return n2k_decode(m, d);
}
