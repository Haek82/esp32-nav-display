#include "ruu_tab.h"

#include <math.h>
#include <string.h>

#include "nd_port.h"

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

#define RATE_WINDOW_MS 60000u

typedef struct {
    bool         configured;
    uint8_t      mac[6];
    bool         seen;
    nd_time_ms_t last_seen;
    int8_t       rssi;
    uint16_t     rate;             /* adverts per minute, see rate_at() */
    double       temp_k, rh, pressure_pa, batt_v;
    nd_time_ms_t temp_at, rh_at, pressure_at, batt_at;
    nd_time_ms_t moved_at;
    uint8_t      movement;         /* last valid counter */
    bool         have_movement;
    nd_time_ms_t win_start;        /* rate window */
    uint32_t     win_count;
    uint32_t     prev_count;
    bool         have_prev;
} slot_t;

typedef struct {
    bool         used;
    uint8_t      mac[6];
    int8_t       rssi;
    double       temp_k, rh;
    nd_time_ms_t last_seen;
    nd_time_ms_t moved_at;
    uint8_t      movement;
    bool         have_movement;
} near_t;

static nd_mutex_t *s_mu;
static EXT_RAM_BSS_ATTR slot_t s_slot[RUU_SLOTS];
static EXT_RAM_BSS_ATTR near_t s_near[RUU_NEAR_MAX];

static void slot_reset(slot_t *s)
{
    memset(s, 0, sizeof *s);
    s->temp_k = NAN;
    s->rh = NAN;
    s->pressure_pa = NAN;
    s->batt_v = NAN;
}

static void lock(void)   { if (s_mu) nd_mutex_lock(s_mu); }
static void unlock(void) { if (s_mu) nd_mutex_unlock(s_mu); }

/* t set and now - t <= limit (a time in the future counts as age 0). */
static bool age_within(nd_time_ms_t t, nd_time_ms_t now, nd_time_ms_t limit)
{
    if (t == 0) return false;
    if (now < t) return true;
    return now - t <= limit;
}

static void count_advert(slot_t *s, nd_time_ms_t now)
{
    if (!s->seen) {
        s->win_start = now;
    } else if (now >= s->win_start + 2u * RATE_WINDOW_MS) {
        s->prev_count = 0;                 /* silent for a whole window */
        s->have_prev = true;
        s->win_count = 0;
        s->win_start = now;
    } else if (now >= s->win_start + RATE_WINDOW_MS) {
        s->prev_count = s->win_count;
        s->have_prev = true;
        s->win_count = 0;
        s->win_start += RATE_WINDOW_MS;
    }
    s->win_count++;
}

/* Rate at now, after count_advert(): the window is never older than one
 * window length here, so only the "running" and "previous" parts are needed. */
static uint16_t rate_at(const slot_t *s, nd_time_ms_t now)
{
    const uint64_t W = RATE_WINDOW_MS;
    uint64_t el = now >= s->win_start ? now - s->win_start : 0;
    if (el >= W) el = W - 1;
    uint64_t rate;
    if (s->have_prev) {
        uint64_t run = el > 0 ? (uint64_t)s->win_count * W / el : s->prev_count;
        rate = ((uint64_t)s->prev_count * (W - el) + run * el) / W;
    } else {
        uint64_t e = el < 5000 ? 5000 : el;   /* first window: extrapolate */
        rate = (uint64_t)s->win_count * W / e;
    }
    return rate > 0xFFFFu ? 0xFFFFu : (uint16_t)rate;
}

/* Movement: the first valid counter is the baseline, any later change
 * (including the wrap 254 -> 0) is a movement. n/a is ignored. */
static void track_movement(uint8_t *last, bool *have, nd_time_ms_t *moved_at,
                           const ruu_data_t *d, nd_time_ms_t now)
{
    if (!d->has_movement) return;
    if (*have && d->movement != *last) *moved_at = now;
    *last = d->movement;
    *have = true;
}

static bool near_live(const near_t *e, nd_time_ms_t now)
{
    return e->used && age_within(e->last_seen, now, RUU_NEAR_KEEP_MS);
}

static void near_note(const uint8_t mac[6], int8_t rssi, const ruu_data_t *d, nd_time_ms_t now)
{
    near_t *e = NULL;
    for (int i = 0; i < RUU_NEAR_MAX && !e; i++) {
        if (s_near[i].used && memcmp(s_near[i].mac, mac, 6) == 0) e = &s_near[i];
    }
    if (!e) {
        int idx = -1;
        for (int i = 0; i < RUU_NEAR_MAX && idx < 0; i++) {
            if (!s_near[i].used) idx = i;                 /* free entry */
        }
        if (idx < 0) {                                    /* oldest expired entry */
            for (int i = 0; i < RUU_NEAR_MAX; i++) {
                if (!near_live(&s_near[i], now) &&
                    (idx < 0 || s_near[i].last_seen < s_near[idx].last_seen)) {
                    idx = i;
                }
            }
        }
        if (idx < 0) {                                    /* weakest, if beaten */
            for (int i = 0; i < RUU_NEAR_MAX; i++) {
                if (idx < 0 || s_near[i].rssi < s_near[idx].rssi) idx = i;
            }
            if (rssi <= s_near[idx].rssi) return;
        }
        e = &s_near[idx];
        memset(e, 0, sizeof *e);
        e->used = true;
        memcpy(e->mac, mac, 6);
        e->temp_k = NAN;
        e->rh = NAN;
    }
    e->rssi = rssi;
    e->last_seen = now;
    if (!isnan(d->temp_k)) e->temp_k = d->temp_k;
    if (!isnan(d->rh)) e->rh = d->rh > 1.0 ? 1.0 : d->rh;
    track_movement(&e->movement, &e->have_movement, &e->moved_at, d, now);
}

static void near_remove(const uint8_t mac[6])
{
    for (int i = 0; i < RUU_NEAR_MAX; i++) {
        if (s_near[i].used && memcmp(s_near[i].mac, mac, 6) == 0) {
            memset(&s_near[i], 0, sizeof s_near[i]);
        }
    }
}

void ruu_tab_init(void)
{
    if (!s_mu) {
        s_mu = nd_mutex_create();
    }
    lock();
    for (int i = 0; i < RUU_SLOTS; i++) slot_reset(&s_slot[i]);
    memset(s_near, 0, sizeof s_near);
    unlock();
}

void ruu_tab_set_slot(int slot, const uint8_t mac[6])
{
    if (slot < 0 || slot >= RUU_SLOTS) return;
    lock();
    slot_t *s = &s_slot[slot];
    if (!mac) {
        slot_reset(s);
    } else if (!(s->configured && memcmp(s->mac, mac, 6) == 0)) {
        slot_reset(s);
        memcpy(s->mac, mac, 6);
        s->configured = true;
        near_remove(mac);
    }
    unlock();
}

int ruu_tab_feed(const uint8_t mac[6], int8_t rssi, const ruu_data_t *d, nd_time_ms_t now)
{
    if (!mac || !d) return -1;
    lock();
    int first = -1;
    for (int i = 0; i < RUU_SLOTS; i++) {
        slot_t *s = &s_slot[i];
        if (!s->configured || memcmp(s->mac, mac, 6) != 0) continue;
        if (first < 0) first = i;
        count_advert(s, now);
        s->seen = true;
        s->last_seen = now;
        s->rssi = rssi;
        s->rate = rate_at(s, now);
        if (!isnan(d->temp_k))      { s->temp_k = d->temp_k;           s->temp_at = now; }
        if (!isnan(d->rh))          { s->rh = d->rh > 1.0 ? 1.0 : d->rh; s->rh_at = now; }
        if (!isnan(d->pressure_pa)) { s->pressure_pa = d->pressure_pa; s->pressure_at = now; }
        if (!isnan(d->batt_v))      { s->batt_v = d->batt_v;           s->batt_at = now; }
        track_movement(&s->movement, &s->have_movement, &s->moved_at, d, now);
    }
    if (first < 0) {
        near_note(mac, rssi, d, now);
    }
    unlock();
    return first;
}

bool ruu_tab_get(int slot, ruu_tag_t *out)
{
    if (!out || slot < 0 || slot >= RUU_SLOTS) return false;
    lock();
    const slot_t *s = &s_slot[slot];
    out->configured = s->configured;
    memcpy(out->mac, s->mac, 6);
    out->seen = s->seen;
    out->last_seen = s->last_seen;
    out->rssi = s->rssi;
    out->adverts_per_min = s->rate;
    out->temp_k = s->temp_k;
    out->rh = s->rh;
    out->pressure_pa = s->pressure_pa;
    out->batt_v = s->batt_v;
    out->temp_at = s->temp_at;
    out->rh_at = s->rh_at;
    out->pressure_at = s->pressure_at;
    out->batt_at = s->batt_at;
    out->moved_at = s->moved_at;
    unlock();
    return true;
}

bool ruu_fresh(nd_time_ms_t t, nd_time_ms_t now)
{
    return age_within(t, now, RUU_STALE_MS);
}

int ruu_tab_nearby(ruu_near_t *out, int max, nd_time_ms_t now)
{
    if (!out || max <= 0) return 0;
    if (max > RUU_NEAR_MAX) max = RUU_NEAR_MAX;
    lock();
    bool taken[RUU_NEAR_MAX];
    memset(taken, 0, sizeof taken);
    int n = 0;
    while (n < max) {
        int best = -1;
        for (int i = 0; i < RUU_NEAR_MAX; i++) {
            if (taken[i] || !near_live(&s_near[i], now)) continue;
            if (best < 0 || s_near[i].rssi > s_near[best].rssi) best = i;
        }
        if (best < 0) break;
        taken[best] = true;
        const near_t *e = &s_near[best];
        memcpy(out[n].mac, e->mac, 6);
        out[n].rssi = e->rssi;
        out[n].temp_k = e->temp_k;
        out[n].rh = e->rh;
        out[n].last_seen = e->last_seen;
        out[n].moved = e->moved_at != 0 && age_within(e->moved_at, now, RUU_MOVED_MS);
        n++;
    }
    unlock();
    return n;
}
