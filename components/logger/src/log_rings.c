#include "log_rings.h"

#include <math.h>
#include <string.h>

#define SLOT_MS_T1 1000u
#define SLOT_MS_T2 10000u
#define SLOT_MS_T3 60000u

/* ---- sizing -------------------------------------------------------------- */

log_rings_cfg_t log_rings_default_cfg(void)
{
    log_rings_cfg_t c = { 48, 32, 3600, 8640, 10080, 0, 0 };
    return c;
}

static unsigned n23_effective(const log_rings_cfg_t *cfg)
{
    unsigned n = 0;
    int cnt = log_channel_count();
    for (int ch = 0; ch < cnt && ch < (int)cfg->n1_ch; ch++) {
        if (log_channel(ch)->t23 && n < cfg->n23_ch) {
            n++;
        }
    }
    return n;
}

size_t log_rings_bytes_t1(const log_rings_cfg_t *cfg)
{
    return (size_t)cfg->t1_slots * cfg->n1_ch * 2u;
}

size_t log_rings_bytes_t2(const log_rings_cfg_t *cfg)
{
    return (size_t)cfg->t2_slots * n23_effective(cfg) * 6u;
}

size_t log_rings_bytes_t3(const log_rings_cfg_t *cfg)
{
    return (size_t)cfg->t3_slots * n23_effective(cfg) * 6u;
}

size_t log_rings_size(const log_rings_cfg_t *cfg)
{
    return log_rings_bytes_t1(cfg) + log_rings_bytes_t2(cfg) + log_rings_bytes_t3(cfg);
}

nd_err_t log_rings_init(log_rings_t *r, const log_rings_cfg_t *cfg, void *mem, size_t mem_bytes)
{
    if (!r || !cfg || !mem || ((uintptr_t)mem & 1u)) {
        return ND_ERR_ARG;
    }
    if (cfg->n1_ch == 0 || cfg->n1_ch > (unsigned)log_channel_count() ||
        cfg->n23_ch > LOG_MAX_CHANNELS || cfg->t1_slots == 0 || cfg->t2_slots == 0 ||
        cfg->t3_slots == 0) {
        return ND_ERR_ARG;
    }
    if (mem_bytes < log_rings_size(cfg)) {
        return ND_ERR_FULL;
    }
    memset(r, 0, sizeof *r);
    r->cfg = *cfg;
    memset(r->t23_index, -1, sizeof r->t23_index);
    memset(r->t23_chan, -1, sizeof r->t23_chan);

    unsigned n23 = 0;
    for (int ch = 0; ch < log_channel_count() && ch < (int)cfg->n1_ch; ch++) {
        if (log_channel(ch)->t23 && n23 < cfg->n23_ch) {
            r->t23_index[ch] = (int8_t)n23;
            r->t23_chan[n23] = (int8_t)ch;
            n23++;
        }
    }

    int16_t *p = (int16_t *)mem;
    r->tier[LOG_TIER_1] = (log_tier_state_t){ .cap = cfg->t1_slots, .slot_ms = SLOT_MS_T1,
                                              .nch = cfg->n1_ch, .data = p };
    p += (size_t)cfg->t1_slots * cfg->n1_ch;
    r->tier[LOG_TIER_2] = (log_tier_state_t){ .cap = cfg->t2_slots,
                                              .slot_ms = cfg->t2_slot_s ? cfg->t2_slot_s * 1000u : SLOT_MS_T2,
                                              .nch = (uint16_t)n23, .data = p };
    p += (size_t)cfg->t2_slots * n23 * 3u;
    r->tier[LOG_TIER_3] = (log_tier_state_t){ .cap = cfg->t3_slots,
                                              .slot_ms = cfg->t3_slot_s ? cfg->t3_slot_s * 1000u : SLOT_MS_T3,
                                              .nch = (uint16_t)n23, .data = p };
    return ND_OK;
}

void log_rings_reset(log_rings_t *r)
{
    for (int t = 0; t < LOG_TIER_COUNT; t++) {
        r->tier[t].started = false;
        r->tier[t].first = r->tier[t].last = 0;
    }
    r->dropped = 0;
}

void log_rings_set_time_offset(log_rings_t *r, int64_t offset_ms)
{
    r->time_offset_ms = offset_ms;
}

/* ---- accumulators -------------------------------------------------------- */

static int32_t div_round(int64_t a, int64_t b)
{
    if (a >= 0) {
        return (int32_t)((2 * a + b) / (2 * b));
    }
    return (int32_t)(-((-2 * a + b) / (2 * b)));
}

static int32_t wrapdiff(int32_t a, int32_t b, int32_t p)
{
    int32_t d = ((a - b) % p + p) % p;
    if (d > p / 2) {
        d -= p;
    }
    return d;
}

static void acc_clear(log_acc_t *a)
{
    a->n = 0;
    a->sum = 0;
    a->ref = a->mn = a->mx = 0;
}

static void acc_add(log_acc_t *a, int ch, int16_t mn, int16_t av, int16_t mx)
{
    int32_t p = log_channel(ch)->circ_period;
    int32_t dmn = mn, dav = av, dmx = mx;
    if (a->n == 0) {
        a->ref = av;
    }
    if (p > 0) {
        dmn = wrapdiff(mn, a->ref, p);
        dav = wrapdiff(av, a->ref, p);
        dmx = wrapdiff(mx, a->ref, p);
    }
    if (a->n == 0) {
        a->mn = (int16_t)dmn;
        a->mx = (int16_t)dmx;
        a->sum = dav;
    } else {
        if (dmn < a->mn) {
            a->mn = (int16_t)dmn;
        }
        if (dmx > a->mx) {
            a->mx = (int16_t)dmx;
        }
        a->sum += dav;
    }
    a->n++;
}

/** false if the accumulator is empty. */
static bool acc_result(const log_acc_t *a, int ch, int16_t out[3])
{
    if (a->n == 0) {
        return false;
    }
    int32_t avg = div_round(a->sum, a->n);
    if (log_channel(ch)->circ_period > 0) {
        out[0] = (int16_t)log_chan_wrap(ch, a->ref + a->mn);
        out[1] = (int16_t)log_chan_wrap(ch, a->ref + avg);
        out[2] = (int16_t)log_chan_wrap(ch, a->ref + a->mx);
    } else {
        out[0] = a->mn;
        out[1] = (int16_t)avg;
        out[2] = a->mx;
    }
    return true;
}

/* ---- tier storage -------------------------------------------------------- */

static int16_t *t1_row(log_tier_state_t *t, int64_t slot)
{
    return t->data + (size_t)((uint64_t)slot % t->cap) * t->nch;
}

static int16_t *agg_cell(log_tier_state_t *t, int64_t slot)
{
    return t->data + (size_t)((uint64_t)slot % t->cap) * t->nch * 3u;
}

static void t1_fill_nodata(log_tier_state_t *t, int64_t slot)
{
    int16_t *row = t1_row(t, slot);
    for (unsigned i = 0; i < t->nch; i++) {
        row[i] = LOG_NODATA;
    }
}

static void agg_write_nodata(log_tier_state_t *t, int64_t slot)
{
    int16_t *cell = agg_cell(t, slot);
    for (unsigned i = 0; i < (unsigned)t->nch * 3u; i++) {
        cell[i] = LOG_NODATA;
    }
}

static void agg_finalize(const log_rings_t *r, log_tier_state_t *t)
{
    int16_t *cell = agg_cell(t, t->last);
    for (unsigned di = 0; di < t->nch; di++) {
        int16_t res[3];
        if (acc_result(&t->acc[di], r->t23_chan[di], res)) {
            cell[di * 3 + 0] = res[0];
            cell[di * 3 + 1] = res[1];
            cell[di * 3 + 2] = res[2];
        } else {
            cell[di * 3 + 0] = cell[di * 3 + 1] = cell[di * 3 + 2] = LOG_NODATA;
        }
    }
}

static void agg_clear_acc(log_tier_state_t *t)
{
    for (unsigned di = 0; di < t->nch; di++) {
        acc_clear(&t->acc[di]);
    }
}

/** Advance a tier to `slot`. false = slot is in the past (rejected). */
static bool tier_advance(log_rings_t *r, int tier, int64_t slot)
{
    log_tier_state_t *t = &r->tier[tier];
    if (!t->started) {
        t->started = true;
        t->first = t->last = slot;
        if (tier == LOG_TIER_1) {
            t1_fill_nodata(t, slot);
        } else {
            agg_clear_acc(t);
        }
        return true;
    }
    if (slot < t->last) {
        return false;
    }
    if (slot == t->last) {
        return true;
    }
    if (tier == LOG_TIER_1) {
        if (slot - t->last >= (int64_t)t->cap) {
            t->first = slot;
            t1_fill_nodata(t, slot);
        } else {
            for (int64_t s = t->last + 1; s <= slot; s++) {
                t1_fill_nodata(t, s);
            }
        }
    } else {
        agg_finalize(r, t);
        if (slot - t->last - 1 >= (int64_t)t->cap) {
            t->first = slot;
        } else {
            for (int64_t s = t->last + 1; s < slot; s++) {
                agg_write_nodata(t, s);
            }
        }
        agg_clear_acc(t);
    }
    t->last = slot;
    return true;
}

nd_err_t log_rings_put(log_rings_t *r, int64_t t_ms, const int16_t *raw, unsigned tier_mask)
{
    if (!r || !raw || t_ms < 0) {
        return ND_ERR_ARG;
    }
    bool ok = true;
    for (int tier = 0; tier < LOG_TIER_COUNT; tier++) {
        if (!(tier_mask & LOG_TIER_MASK(tier))) {
            continue;
        }
        log_tier_state_t *t = &r->tier[tier];
        int64_t slot = t_ms / (int64_t)t->slot_ms;
        if (!tier_advance(r, tier, slot)) {
            ok = false;
            continue;
        }
        if (tier == LOG_TIER_1) {
            int16_t *row = t1_row(t, slot);
            for (unsigned ch = 0; ch < t->nch; ch++) {
                if (raw[ch] != LOG_NODATA) {
                    row[ch] = raw[ch];
                }
            }
        } else {
            for (unsigned di = 0; di < t->nch; di++) {
                int ch = r->t23_chan[di];
                if (raw[ch] != LOG_NODATA) {
                    acc_add(&t->acc[di], ch, raw[ch], raw[ch], raw[ch]);
                }
            }
        }
    }
    if (!ok) {
        r->dropped++;
        return ND_ERR_STATE;
    }
    return ND_OK;
}

void log_snapshot_encode(const bd_snapshot_t *snap, nd_time_ms_t now, int16_t *raw)
{
    int n = log_channel_count();
    for (int ch = 0; ch < n; ch++) {
        nd_field_t f = log_channel(ch)->field;
        const nd_value_t *v = &snap->f[f];
        raw[ch] = bd_is_fresh(v, f, now) ? log_chan_encode(ch, v->v) : LOG_NODATA;
    }
}

nd_err_t log_rings_sample(log_rings_t *r, const bd_snapshot_t *snap, nd_time_ms_t now)
{
    if (!r || !snap) {
        return ND_ERR_ARG;
    }
    int16_t raw[LOG_MAX_CHANNELS];
    log_snapshot_encode(snap, now, raw);
    return log_rings_put(r, (int64_t)now + r->time_offset_ms, raw, LOG_TIERS_ALL);
}

/* ---- reading ------------------------------------------------------------- */

static int64_t window_lo(const log_tier_state_t *t)
{
    int64_t lo = t->last - (int64_t)t->cap + 1;
    return lo > t->first ? lo : t->first;
}

static int dense_index(const log_rings_t *r, log_tier_t tier, int ch)
{
    if (ch < 0 || ch >= log_channel_count()) {
        return -1;
    }
    if (tier == LOG_TIER_1) {
        return ch < (int)r->tier[0].nch ? ch : -1;
    }
    return r->t23_index[ch];
}

bool log_rings_get(const log_rings_t *r, log_tier_t tier, int ch, int64_t slot, int16_t out[3])
{
    if (!r || tier < 0 || tier >= LOG_TIER_COUNT) {
        return false;
    }
    const log_tier_state_t *t = &r->tier[tier];
    int di = dense_index(r, tier, ch);
    if (di < 0 || !t->started || slot < window_lo(t) || slot > t->last) {
        return false;
    }
    if (tier == LOG_TIER_1) {
        int16_t v = t->data[(size_t)((uint64_t)slot % t->cap) * t->nch + (unsigned)di];
        out[0] = out[1] = out[2] = v;
        return true;
    }
    if (slot == t->last) {
        if (!acc_result(&t->acc[di], ch, out)) {
            out[0] = out[1] = out[2] = LOG_NODATA;
        }
        return true;
    }
    const int16_t *cell = t->data + (size_t)((uint64_t)slot % t->cap) * t->nch * 3u + (unsigned)di * 3u;
    out[0] = cell[0];
    out[1] = cell[1];
    out[2] = cell[2];
    return true;
}

int64_t log_rings_last_slot(const log_rings_t *r, log_tier_t tier)
{
    if (!r || tier < 0 || tier >= LOG_TIER_COUNT || !r->tier[tier].started) {
        return -1;
    }
    return r->tier[tier].last;
}

int log_query_pick_tier(const log_rings_t *r, int ch, int64_t t_from_ms, int64_t t_to_ms)
{
    if (!r) {
        return -1;
    }
    int64_t span = t_to_ms - t_from_ms;
    int fallback = -1;
    int64_t fb_start = 0;
    for (int tier = 0; tier < LOG_TIER_COUNT; tier++) {
        if (dense_index(r, (log_tier_t)tier, ch) < 0) {
            continue;
        }
        const log_tier_state_t *t = &r->tier[tier];
        int64_t start_ms = t->started ? window_lo(t) * (int64_t)t->slot_ms : INT64_MAX;
        int64_t nominal = (int64_t)t->cap * t->slot_ms;
        if (t->started && span <= nominal && t_from_ms >= start_ms - (int64_t)t->slot_ms) {
            return tier;
        }
        if (fallback < 0 || start_ms < fb_start) {
            fallback = tier;
            fb_start = start_ms;
        }
    }
    return fallback;
}

nd_err_t log_query(const log_rings_t *r, int ch, int64_t t_from_ms, int64_t t_to_ms,
                   size_t max_points, log_point_t *out, size_t *n_out, log_tier_t *tier_used)
{
    if (!r || !out || !n_out || max_points == 0 || t_to_ms < t_from_ms) {
        return ND_ERR_ARG;
    }
    *n_out = 0;
    int tier = log_query_pick_tier(r, ch, t_from_ms, t_to_ms);
    if (tier < 0) {
        return ND_ERR_NOT_FOUND;
    }
    if (tier_used) {
        *tier_used = (log_tier_t)tier;
    }
    const log_tier_state_t *t = &r->tier[tier];
    if (!t->started) {
        return ND_OK;
    }
    if (t_from_ms < 0) {
        t_from_ms = 0;
    }
    int64_t s_from = t_from_ms / (int64_t)t->slot_ms;
    int64_t s_to = t_to_ms / (int64_t)t->slot_ms;
    int64_t lo = window_lo(t);
    if (s_from < lo) {
        s_from = lo;
    }
    if (s_to > t->last) {
        s_to = t->last;
    }
    if (s_to < s_from) {
        return ND_OK;
    }
    int64_t n = s_to - s_from + 1;
    int64_t group = (n + (int64_t)max_points - 1) / (int64_t)max_points;
    size_t np = 0;
    for (int64_t s = s_from; s <= s_to; s += group) {
        log_acc_t acc;
        acc_clear(&acc);
        for (int64_t k = s; k < s + group && k <= s_to; k++) {
            int16_t v[3];
            if (log_rings_get(r, (log_tier_t)tier, ch, k, v) && v[1] != LOG_NODATA) {
                acc_add(&acc, ch, v[0], v[1], v[2]);
            }
        }
        log_point_t *p = &out[np++];
        p->t_ms = s * (int64_t)t->slot_ms;
        int16_t res[3];
        if (acc_result(&acc, ch, res)) {
            p->min = log_chan_decode(ch, res[0]);
            p->avg = log_chan_decode(ch, res[1]);
            p->max = log_chan_decode(ch, res[2]);
        } else {
            p->min = p->avg = p->max = NAN;
        }
    }
    *n_out = np;
    return ND_OK;
}
