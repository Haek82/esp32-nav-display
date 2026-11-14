#include "n2k_fastpacket.h"

#include <string.h>

/* Fast-packet PGNs: every PGN canboat 9.2.0 marks "Fast" (generated list, sorted). */
static const uint32_t k_fast_pgns[] = {
#include "n2k_fast_pgns.inc"
};

bool n2k_pgn_is_fast_packet(uint32_t pgn)
{
    size_t lo = 0;
    size_t hi = sizeof(k_fast_pgns) / sizeof(k_fast_pgns[0]);

    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (k_fast_pgns[mid] == pgn) {
            return true;
        }
        if (k_fast_pgns[mid] < pgn) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return false;
}

void n2k_fp_init(n2k_fp_t *fp)
{
    memset(fp, 0, sizeof(*fp));
}

int n2k_fp_active_count(const n2k_fp_t *fp)
{
    int n = 0;
    for (int i = 0; i < N2K_FP_SESSIONS; i++) {
        if (fp->s[i].active) {
            n++;
        }
    }
    return n;
}

static void expire_sessions(n2k_fp_t *fp, nd_time_ms_t now)
{
    for (int i = 0; i < N2K_FP_SESSIONS; i++) {
        n2k_fp_session_t *s = &fp->s[i];
        if (s->active && now > s->t_last && (now - s->t_last) > N2K_FP_TIMEOUT_MS) {
            s->active = false;
            fp->stats.dropped_timeout++;
        }
    }
}

static n2k_fp_session_t *find_session(n2k_fp_t *fp, const n2k_id_t *id)
{
    for (int i = 0; i < N2K_FP_SESSIONS; i++) {
        n2k_fp_session_t *s = &fp->s[i];
        if (s->active && s->source == id->source && s->pgn == id->pgn) {
            return s;
        }
    }
    return NULL;
}

static n2k_fp_session_t *alloc_session(n2k_fp_t *fp)
{
    n2k_fp_session_t *oldest = &fp->s[0];

    for (int i = 0; i < N2K_FP_SESSIONS; i++) {
        n2k_fp_session_t *s = &fp->s[i];
        if (!s->active) {
            return s;
        }
        if (s->t_last < oldest->t_last) {
            oldest = s;
        }
    }
    fp->stats.evicted++;
    return oldest;
}

static void finish(n2k_fp_t *fp, n2k_fp_session_t *s, nd_time_ms_t now, n2k_msg_t *out)
{
    out->id.priority = s->priority;
    out->id.pgn      = s->pgn;
    out->id.source   = s->source;
    out->id.dest     = s->dest;
    out->len         = s->total;
    out->rx_ms       = now;
    memcpy(out->data, s->data, s->total);
    s->active = false;
    fp->stats.completed++;
}

nd_err_t n2k_fp_add(n2k_fp_t *fp, const n2k_id_t *id, const uint8_t data[8],
                    uint8_t len, nd_time_ms_t now, n2k_msg_t *out)
{
    if (fp == NULL || id == NULL || data == NULL || out == NULL || len > 8) {
        return ND_ERR_ARG;
    }

    expire_sessions(fp, now);   /* every frame, fast packet or not, advances the clock */

    if (!n2k_pgn_is_fast_packet(id->pgn)) {
        out->id    = *id;
        out->len   = len;
        out->rx_ms = now;
        memcpy(out->data, data, len);
        return ND_OK;
    }

    if (len < 1) {
        fp->stats.dropped_format++;
        return ND_ERR_FORMAT;
    }

    uint8_t seq = (uint8_t)(data[0] >> 5);
    uint8_t ctr = (uint8_t)(data[0] & 0x1F);
    n2k_fp_session_t *s = find_session(fp, id);

    if (ctr == 0) {
        /* First frame: always starts (or restarts) the session. */
        if (len < 2 || data[1] == 0 || data[1] > N2K_MAX_PAYLOAD) {
            if (s) {
                s->active = false;
            }
            fp->stats.dropped_format++;
            return ND_ERR_FORMAT;
        }
        uint8_t total = data[1];
        uint8_t n = total < 6 ? total : 6;
        if (len < (uint8_t)(2 + n)) {
            if (s) {
                s->active = false;
            }
            fp->stats.dropped_format++;
            return ND_ERR_FORMAT;
        }
        if (s) {
            fp->stats.restarted++;
        } else {
            s = alloc_session(fp);
        }
        s->active   = true;
        s->source   = id->source;
        s->pgn      = id->pgn;
        s->priority = id->priority;
        s->dest     = id->dest;
        s->seq      = seq;
        s->next_ctr = 1;
        s->total    = total;
        s->received = n;
        s->t_last   = now;
        memcpy(s->data, &data[2], n);
    } else {
        if (s == NULL) {
            fp->stats.dropped_orphan++;
            return ND_ERR_FORMAT;
        }
        if (seq != s->seq || ctr != s->next_ctr) {
            s->active = false;
            fp->stats.dropped_order++;
            return ND_ERR_FORMAT;
        }
        uint8_t remaining = (uint8_t)(s->total - s->received);
        uint8_t n = remaining < 7 ? remaining : 7;
        if (len < (uint8_t)(1 + n)) {
            s->active = false;
            fp->stats.dropped_format++;
            return ND_ERR_FORMAT;
        }
        memcpy(&s->data[s->received], &data[1], n);
        s->received = (uint8_t)(s->received + n);
        s->next_ctr++;
        s->t_last = now;
        s->priority = id->priority;
    }

    if (s->received >= s->total) {
        finish(fp, s, now, out);
        return ND_OK;
    }
    return ND_ERR_INCOMPLETE;
}
