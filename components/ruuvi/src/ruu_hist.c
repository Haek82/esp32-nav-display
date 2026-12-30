#include "ruu_hist.h"

#include <math.h>
#include <string.h>

#include "nd_port.h"
#include "ruu_tab.h"

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

#define NODATA       INT16_MIN
#define TREND_AVG    3      /* buckets averaged at each end */
#define TREND_BACK   36     /* 3 h */
/* Pressure is stored as (Pa - mid) / 2: 50000..115536 Pa fits, step 0.02 hPa. */
#define PA_MID       82768.0

static nd_mutex_t *s_mu;
static EXT_RAM_BSS_ATTR int16_t s_data[RUU_SLOTS][RUU_Q_COUNT][RUU_HIST_BUCKETS];
static EXT_RAM_BSS_ATTR struct { float sum; uint32_t n; } s_acc[RUU_SLOTS][RUU_Q_COUNT];
static EXT_RAM_BSS_ATTR struct { bool used; uint8_t mac[6]; } s_own[RUU_SLOTS];
/* Provisional ring time = uptime + this, so buckets before power-on exist. */
#define PROV_OFFSET  ((int64_t)RUU_HIST_BUCKETS * RUU_HIST_BUCKET_MS)

static int64_t s_offset;
static int64_t s_last;      /* absolute index of the open bucket */
static bool s_utc;          /* s_offset is real */

static void lock(void)   { nd_mutex_lock(s_mu); }
static void unlock(void) { nd_mutex_unlock(s_mu); }

static unsigned cell_of(int64_t bucket) { return (unsigned)((uint64_t)bucket % RUU_HIST_BUCKETS); }

/* Value -> scaled (not rounded) storage units; NAN stays NAN. */
static double scale(int q, double v)
{
    switch (q) {
    case RUU_Q_TEMP: return (v - 273.15) * 100.0;
    case RUU_Q_RH:   return (v > 1.0 ? 1.0 : v) * 10000.0;
    default:         return (v - PA_MID) / 2.0;
    }
}

static double unscale(int q, double raw)
{
    switch (q) {
    case RUU_Q_TEMP: return raw / 100.0 + 273.15;
    case RUU_Q_RH:   return raw / 10000.0;
    default:         return raw * 2.0 + PA_MID;
    }
}

static int16_t quantise(double raw)
{
    if (raw > INT16_MAX) raw = INT16_MAX;
    if (raw < -INT16_MAX) raw = -INT16_MAX;
    return (int16_t)lround(raw);
}

static void clear_cells(int slot, unsigned cell)
{
    for (int q = 0; q < RUU_Q_COUNT; q++) s_data[slot][q][cell] = NODATA;
}

static void clear_slot(int slot)
{
    for (int q = 0; q < RUU_Q_COUNT; q++) {
        for (int i = 0; i < RUU_HIST_BUCKETS; i++) s_data[slot][q][i] = NODATA;
        s_acc[slot][q].n = 0;
        s_acc[slot][q].sum = 0;
    }
}

static void clear_all(void)
{
    for (int s = 0; s < RUU_SLOTS; s++) clear_slot(s);
}

/* Close the open bucket and open `bucket`; false if it is in the past. */
static bool advance(int64_t bucket)
{
    if (bucket < s_last) return false;
    if (bucket == s_last) return true;
    for (int s = 0; s < RUU_SLOTS; s++) {
        for (int q = 0; q < RUU_Q_COUNT; q++) {
            if (s_acc[s][q].n) {
                s_data[s][q][cell_of(s_last)] = quantise(s_acc[s][q].sum / (float)s_acc[s][q].n);
                s_acc[s][q].n = 0;
                s_acc[s][q].sum = 0;
            }
        }
    }
    if (bucket - s_last >= RUU_HIST_BUCKETS) {
        clear_all();
    } else {
        for (int64_t b = s_last + 1; b <= bucket; b++) {
            for (int s = 0; s < RUU_SLOTS; s++) clear_cells(s, cell_of(b));
        }
    }
    s_last = bucket;
    return true;
}

static void reverse(int16_t *a, unsigned i, unsigned j)     /* [i, j) */
{
    while (i + 1 < j) {
        const int16_t t = a[i];
        a[i++] = a[--j];
        a[j] = t;
    }
}

/* Renumber every bucket by +delta: the cells turn with it, in place. The open
 * bucket's accumulator is not tied to a number. */
static void rebase(int64_t delta)
{
    const unsigned k = (unsigned)(((delta % RUU_HIST_BUCKETS) + RUU_HIST_BUCKETS) % RUU_HIST_BUCKETS);
    s_last += delta;
    if (!k) return;
    for (int s = 0; s < RUU_SLOTS; s++) {
        for (int q = 0; q < RUU_Q_COUNT; q++) {
            int16_t *a = s_data[s][q];
            reverse(a, 0, RUU_HIST_BUCKETS);
            reverse(a, 0, k);
            reverse(a, k, RUU_HIST_BUCKETS);
        }
    }
}

/* Scaled value of a bucket inside the window; false = no data. */
static bool read_cell(int slot, int q, int64_t bucket, double *raw)
{
    if (bucket > s_last || bucket <= s_last - RUU_HIST_BUCKETS || bucket < 0) return false;
    if (bucket == s_last && s_acc[slot][q].n) {
        *raw = s_acc[slot][q].sum / (float)s_acc[slot][q].n;
        return true;
    }
    const int16_t v = s_data[slot][q][cell_of(bucket)];
    if (v == NODATA) return false;
    *raw = v;
    return true;
}

void ruu_hist_init(void)
{
    if (!s_mu) s_mu = nd_mutex_create();
    lock();
    clear_all();
    memset(s_own, 0, sizeof s_own);
    s_offset = PROV_OFFSET;
    s_last = PROV_OFFSET / RUU_HIST_BUCKET_MS;
    s_utc = false;
    unlock();
}

void ruu_hist_set_time(int64_t offset_ms, nd_time_ms_t now)
{
    if (!s_mu) return;
    lock();
    const int64_t bucket = ((int64_t)now + offset_ms) / RUU_HIST_BUCKET_MS;
    if (!s_utc) {
        /* The bucket of `now` on the old base becomes the bucket of `now` in UTC. */
        (void)advance(((int64_t)now + s_offset) / RUU_HIST_BUCKET_MS);
        rebase(bucket - s_last);
        s_utc = true;
    } else {
        (void)advance(bucket);
    }
    s_offset = offset_ms;
    unlock();
}

bool ruu_hist_has_utc(void)
{
    if (!s_mu) return false;
    lock();
    const bool u = s_utc;
    unlock();
    return u;
}

int64_t ruu_hist_newest_ms(void)
{
    if (!s_mu) return 0;
    lock();
    const int64_t t = s_last * RUU_HIST_BUCKET_MS;
    unlock();
    return t;
}

void ruu_hist_tick(nd_time_ms_t now)
{
    if (!s_mu) return;
    lock();
    (void)advance(((int64_t)now + s_offset) / RUU_HIST_BUCKET_MS);
    unlock();
}

void ruu_hist_set_slot(int slot, const uint8_t mac[6])
{
    if (!s_mu || slot < 0 || slot >= RUU_SLOTS) return;
    lock();
    const bool same = mac ? s_own[slot].used && memcmp(s_own[slot].mac, mac, 6) == 0 : !s_own[slot].used;
    if (!same) {
        s_own[slot].used = mac != NULL;
        if (mac) memcpy(s_own[slot].mac, mac, 6);
        clear_slot(slot);
    }
    unlock();
}

void ruu_hist_add(int slot, double temp_k, double rh, double pressure_pa, nd_time_ms_t now)
{
    if (!s_mu || slot < 0 || slot >= RUU_SLOTS) return;
    const double v[RUU_Q_COUNT] = { temp_k, rh, pressure_pa };
    lock();
    if (s_own[slot].used && advance(((int64_t)now + s_offset) / RUU_HIST_BUCKET_MS)) {
        for (int q = 0; q < RUU_Q_COUNT; q++) {
            if (!isnan(v[q])) {
                s_acc[slot][q].sum += (float)scale(q, v[q]);
                s_acc[slot][q].n++;
            }
        }
    }
    unlock();
}

bool ruu_hist_put(const uint8_t mac[6], int64_t utc_ms, double temp_k, double rh, double pressure_pa)
{
    if (!s_mu || !mac || utc_ms <= 0) return false;
    const double v[RUU_Q_COUNT] = { temp_k, rh, pressure_pa };
    bool stored = false;
    lock();
    const int64_t b = utc_ms / RUU_HIST_BUCKET_MS;
    if (b <= s_last && b > s_last - RUU_HIST_BUCKETS) {
        for (int s = 0; s < RUU_SLOTS; s++) {
            if (!s_own[s].used || memcmp(s_own[s].mac, mac, 6) != 0) continue;
            for (int q = 0; q < RUU_Q_COUNT; q++) {
                int16_t *cell = &s_data[s][q][cell_of(b)];
                if (!isnan(v[q]) && *cell == NODATA) {
                    *cell = quantise(scale(q, v[q]));
                    stored = true;
                }
            }
        }
    }
    unlock();
    return stored;
}

static bool args_ok(int slot, ruu_q_t q, int64_t span_ms)
{
    return s_mu && slot >= 0 && slot < RUU_SLOTS && q >= 0 && q < RUU_Q_COUNT &&
           span_ms >= RUU_HIST_BUCKET_MS;
}

static int64_t buckets_in(int64_t span_ms)
{
    const int64_t n = span_ms / RUU_HIST_BUCKET_MS;
    return n > RUU_HIST_BUCKETS ? RUU_HIST_BUCKETS : n;
}

size_t ruu_hist_series(int slot, ruu_q_t q, int64_t span_ms, ruu_hist_point_t *out, size_t max)
{
    if (!args_ok(slot, q, span_ms) || !out || max == 0) return 0;
    size_t np = 0;
    lock();
    const int64_t n = buckets_in(span_ms);
    const int64_t from = s_last - n + 1 > 0 ? s_last - n + 1 : 0;
    /* Smallest clock-aligned group that gives at most `max` points. */
    int64_t group = (s_last - from + (int64_t)max) / (int64_t)max;
    while (s_last / group - from / group + 1 > (int64_t)max) group++;
    for (int64_t g = from / group; g <= s_last / group; g++) {
        double sum = 0, raw;
        int k = 0;
        for (int64_t b = g * group; b < (g + 1) * group; b++) {
            if (b >= from && read_cell(slot, q, b, &raw)) {
                sum += raw;
                k++;
            }
        }
        const int64_t start = g * group > from ? g * group : from;
        out[np].t_ms = start * RUU_HIST_BUCKET_MS;
        out[np].v = k ? unscale(q, sum / k) : NAN;
        np++;
    }
    unlock();
    return np;
}

bool ruu_hist_range(int slot, ruu_q_t q, int64_t span_ms, double *lo, double *hi)
{
    if (!args_ok(slot, q, span_ms) || !lo || !hi) return false;
    double mn = INFINITY, mx = -INFINITY, raw;
    lock();
    for (int64_t b = s_last - buckets_in(span_ms) + 1; b <= s_last; b++) {
        if (read_cell(slot, q, b, &raw)) {
            if (raw < mn) mn = raw;
            if (raw > mx) mx = raw;
        }
    }
    unlock();
    if (mn > mx) return false;
    *lo = unscale(q, mn);
    *hi = unscale(q, mx);
    return true;
}

double ruu_hist_trend3h(int slot)
{
    if (!s_mu || slot < 0 || slot >= RUU_SLOTS) return NAN;
    double now_sum = 0, old_sum = 0, raw;
    int now_n = 0, old_n = 0;
    bool recent = false;
    lock();
    for (int i = 0; i < TREND_AVG; i++) {
        if (read_cell(slot, RUU_Q_PRESSURE, s_last - i, &raw)) {
            now_sum += raw;
            now_n++;
            recent = recent || i < 2;
        }
        if (read_cell(slot, RUU_Q_PRESSURE, s_last - TREND_BACK - i, &raw)) {
            old_sum += raw;
            old_n++;
        }
    }
    unlock();
    if (!recent || !old_n) return NAN;
    return (now_sum / now_n - old_sum / old_n) * 2.0;
}
