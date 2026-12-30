#include "set_ruuvi.h"
#include "nd_port.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

/* Record, version 1 (little endian):
 *  0 version, 1 flags, 2..7 MAC, 8..31 name (NUL terminated), 32 use,
 *  33 correction, 35 low limit, 37 high limit (all int16, 0.1 units), 39 RH %. */
#define REC_VERSION   1
#define F_USED        0x01
#define F_BARO        0x02
#define F_LO          0x04
#define F_HI          0x08
#define F_RH          0x10

static nd_mutex_t   *s_mu;
static EXT_RAM_BSS_ATTR set_ruuvi_tag_t s_tag[SET_RUUVI_SLOTS];
static uint8_t       s_dirty;        /* bit per slot */
static uint8_t       s_transient;    /* bit per slot */
static uint32_t      s_gen;
static set_backend_t s_be;
static bool          s_have_be;
static bool          s_flushed_once;
static nd_time_ms_t  s_last_flush;

static void lock(void)
{
    if (!s_mu) {
        s_mu = nd_mutex_create();    /* first use is at boot, single threaded */
    }
    nd_mutex_lock(s_mu);
}
static void unlock(void) { nd_mutex_unlock(s_mu); }

static bool slot_ok(int slot) { return slot >= 0 && slot < SET_RUUVI_SLOTS; }

static const char *key_of(int slot)
{
    static const char *const k[SET_RUUVI_SLOTS] = {
        "ruu0", "ruu1", "ruu2", "ruu3", "ruu4", "ruu5", "ruu6", "ruu7" };
    return k[slot];
}

void set_ruuvi_defaults(set_ruuvi_tag_t *t)
{
    memset(t, 0, sizeof *t);
    t->lo_c = 3.0;
    t->hi_c = 30.0;
    t->rh_pct = 80.0;
}

void set_ruuvi_name_cut(char dst[SET_RUUVI_NAME_MAX + 1], const char *src)
{
    size_t n = src ? strlen(src) : 0;
    if (n > SET_RUUVI_NAME_MAX) {
        n = SET_RUUVI_NAME_MAX;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) {
            n--;                       /* do not split a multi-byte character */
        }
    }
    if (n) {
        memmove(dst, src, n);
    }
    memset(dst + n, 0, SET_RUUVI_NAME_MAX + 1 - n);
}

static bool mac_zero(const uint8_t mac[6])
{
    return (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0;
}

static bool in_range(double v, double lo, double hi)
{
    return isfinite(v) && v >= lo && v <= hi;
}

static double tenth(double v) { return round(v * 10.0) / 10.0; }

/* Range check and rounding to the stored resolution. */
static nd_err_t normalize(set_ruuvi_tag_t *t)
{
    if (mac_zero(t->mac) || t->use > SET_RUUVI_USE_CABIN) {
        return ND_ERR_ARG;
    }
    if (!in_range(t->corr_hpa, -SET_RUUVI_CORR_MAX, SET_RUUVI_CORR_MAX) ||
        !in_range(t->lo_c, SET_RUUVI_TEMP_MIN, SET_RUUVI_TEMP_MAX) ||
        !in_range(t->hi_c, SET_RUUVI_TEMP_MIN, SET_RUUVI_TEMP_MAX) ||
        !in_range(t->rh_pct, SET_RUUVI_RH_MIN, SET_RUUVI_RH_MAX)) {
        return ND_ERR_RANGE;
    }
    t->corr_hpa = tenth(t->corr_hpa);
    t->lo_c = tenth(t->lo_c);
    t->hi_c = tenth(t->hi_c);
    t->rh_pct = round(t->rh_pct);
    return ND_OK;
}

static void put16(uint8_t *p, double v)
{
    uint16_t u = (uint16_t)(int16_t)lround(v * 10.0);
    p[0] = (uint8_t)u;
    p[1] = (uint8_t)(u >> 8);
}

static double get16(const uint8_t *p)
{
    return (int16_t)(uint16_t)(p[0] | (p[1] << 8)) / 10.0;
}

static void encode(const set_ruuvi_tag_t *t, uint8_t r[SET_RUUVI_REC_LEN])
{
    memset(r, 0, SET_RUUVI_REC_LEN);
    r[0] = REC_VERSION;
    if (!t->used) {
        return;                         /* empty slot: flags 0 */
    }
    r[1] = (uint8_t)(F_USED | (t->baro ? F_BARO : 0) | (t->lo_en ? F_LO : 0) |
                     (t->hi_en ? F_HI : 0) | (t->rh_en ? F_RH : 0));
    memcpy(r + 2, t->mac, 6);
    memcpy(r + 8, t->name, SET_RUUVI_NAME_MAX + 1);
    r[32] = t->use;
    put16(r + 33, t->corr_hpa);
    put16(r + 35, t->lo_c);
    put16(r + 37, t->hi_c);
    r[39] = (uint8_t)t->rh_pct;
}

static bool decode(const uint8_t *r, size_t n, set_ruuvi_tag_t *t)
{
    set_ruuvi_defaults(t);
    if (n != SET_RUUVI_REC_LEN || r[0] != REC_VERSION || !(r[1] & F_USED) ||
        r[8 + SET_RUUVI_NAME_MAX] != 0) {
        return false;
    }
    t->used = true;
    t->baro = (r[1] & F_BARO) != 0;
    t->lo_en = (r[1] & F_LO) != 0;
    t->hi_en = (r[1] & F_HI) != 0;
    t->rh_en = (r[1] & F_RH) != 0;
    memcpy(t->mac, r + 2, 6);
    set_ruuvi_name_cut(t->name, (const char *)(r + 8));
    t->use = r[32];
    t->corr_hpa = get16(r + 33);
    t->lo_c = get16(r + 35);
    t->hi_c = get16(r + 37);
    t->rh_pct = r[39];
    return normalize(t) == ND_OK;
}

void set_ruuvi_init(void)
{
    lock();
    for (int i = 0; i < SET_RUUVI_SLOTS; i++) {
        set_ruuvi_defaults(&s_tag[i]);
    }
    s_dirty = 0;
    s_transient = 0;
    s_flushed_once = false;
    s_last_flush = 0;
    s_gen++;
    unlock();
}

nd_err_t set_ruuvi_load(const set_backend_t *be)
{
    if (!be || !be->read) {
        return ND_ERR_ARG;
    }
    set_ruuvi_init();
    lock();
    s_be = *be;
    s_have_be = true;
    unlock();

    nd_err_t result = ND_OK;
    for (int i = 0; i < SET_RUUVI_SLOTS; i++) {
        uint8_t rec[SET_RUUVI_REC_LEN];
        size_t len = 0;
        nd_err_t e = be->read(be->ctx, key_of(i), rec, sizeof rec, &len);
        if (e != ND_OK) {
            if (e != ND_ERR_NOT_FOUND && e != ND_ERR_FULL) {   /* FULL: longer (unknown) record */
                result = ND_ERR_IO;
            }
            continue;
        }
        set_ruuvi_tag_t t;
        if (!decode(rec, len, &t)) {
            continue;
        }
        lock();
        bool dup = false;
        for (int k = 0; k < i; k++) {
            if (!s_tag[k].used) {
                continue;
            }
            dup = dup || memcmp(s_tag[k].mac, t.mac, 6) == 0;
            if (t.use != SET_RUUVI_USE_NONE && s_tag[k].use == t.use) {
                t.use = SET_RUUVI_USE_NONE;
            }
            if (s_tag[k].baro) {
                t.baro = false;
            }
        }
        if (!dup) {
            s_tag[i] = t;
            s_gen++;
        }
        unlock();
    }
    return result;
}

bool set_ruuvi_get(int slot, set_ruuvi_tag_t *out)
{
    if (!out || !slot_ok(slot)) {
        return false;
    }
    lock();
    *out = s_tag[slot];
    unlock();
    return true;
}

static int find_locked(const uint8_t mac[6])
{
    for (int i = 0; i < SET_RUUVI_SLOTS; i++) {
        if (s_tag[i].used && memcmp(s_tag[i].mac, mac, 6) == 0) {
            return i;
        }
    }
    return -1;
}

int set_ruuvi_find(const uint8_t mac[6])
{
    if (!mac) {
        return -1;
    }
    lock();
    int r = find_locked(mac);
    unlock();
    return r;
}

int set_ruuvi_first_free(void)
{
    int r = -1;
    lock();
    for (int i = 0; i < SET_RUUVI_SLOTS && r < 0; i++) {
        if (!s_tag[i].used) {
            r = i;
        }
    }
    unlock();
    return r;
}

static nd_err_t put(int slot, const set_ruuvi_tag_t *in, uint8_t *others, bool transient)
{
    if (others) {
        *others = 0;
    }
    if (!slot_ok(slot) || !in) {
        return ND_ERR_ARG;
    }
    set_ruuvi_tag_t t = *in;
    t.used = true;
    nd_err_t e = normalize(&t);
    if (e != ND_OK) {
        return e;
    }
    char name[SET_RUUVI_NAME_MAX + 1];
    memcpy(name, in->name, SET_RUUVI_NAME_MAX);
    name[SET_RUUVI_NAME_MAX] = '\0';
    set_ruuvi_name_cut(t.name, name);
    if (t.name[0] == '\0') {
        snprintf(t.name, sizeof t.name, "Ruuvi %02X%02X", t.mac[4], t.mac[5]);
    }

    lock();
    int at = find_locked(t.mac);
    if (at >= 0 && at != slot) {
        unlock();
        return ND_ERR_STATE;
    }
    bool have_baro = false;
    for (int i = 0; i < SET_RUUVI_SLOTS; i++) {
        have_baro = have_baro || (i != slot && s_tag[i].used && s_tag[i].baro);
    }
    if (!s_tag[slot].used && !have_baro) {
        t.baro = true;
    }
    uint8_t changed = 0;
    for (int i = 0; i < SET_RUUVI_SLOTS; i++) {
        set_ruuvi_tag_t *o = &s_tag[i];
        if (i == slot || !o->used) {
            continue;
        }
        if (t.use != SET_RUUVI_USE_NONE && o->use == t.use) {
            o->use = SET_RUUVI_USE_NONE;
            changed |= (uint8_t)(1u << i);
        }
        if (t.baro && o->baro) {
            o->baro = false;
            changed |= (uint8_t)(1u << i);
        }
    }
    s_dirty |= (uint8_t)(changed & ~s_transient);
    bool was_transient = (s_transient >> slot) & 1u;
    if (transient && !s_tag[slot].used) {
        s_transient |= (uint8_t)(1u << slot);      /* a pending "removed" write stays pending */
        was_transient = true;
    }
    if (memcmp(&s_tag[slot], &t, sizeof t) != 0 || changed) {
        s_tag[slot] = t;
        if (!was_transient) {
            s_dirty |= (uint8_t)(1u << slot);
        }
        s_gen++;
    }
    unlock();
    if (others) {
        *others = changed;
    }
    return ND_OK;
}

nd_err_t set_ruuvi_put(int slot, const set_ruuvi_tag_t *t, uint8_t *others)
{
    return put(slot, t, others, false);
}

nd_err_t set_ruuvi_put_transient(int slot, const set_ruuvi_tag_t *t, uint8_t *others)
{
    return put(slot, t, others, true);
}

bool set_ruuvi_is_transient(int slot)
{
    if (!slot_ok(slot)) {
        return false;
    }
    lock();
    bool r = (s_transient >> slot) & 1u;
    unlock();
    return r;
}

static void clear_locked(int slot)
{
    const uint8_t bit = (uint8_t)(1u << slot);
    if (s_tag[slot].used) {
        set_ruuvi_defaults(&s_tag[slot]);
        if (!(s_transient & bit)) {
            s_dirty |= bit;
        }
        s_gen++;
    }
    s_transient &= (uint8_t)~bit;
}

nd_err_t set_ruuvi_clear(int slot)
{
    if (!slot_ok(slot)) {
        return ND_ERR_ARG;
    }
    lock();
    clear_locked(slot);
    unlock();
    return ND_OK;
}

void set_ruuvi_clear_all(void)
{
    lock();
    for (int i = 0; i < SET_RUUVI_SLOTS; i++) {
        clear_locked(i);
    }
    unlock();
}

uint32_t set_ruuvi_generation(void)
{
    lock();
    uint32_t g = s_gen;
    unlock();
    return g;
}

bool set_ruuvi_dirty(void)
{
    lock();
    bool d = s_dirty != 0;
    unlock();
    return d;
}

nd_err_t set_ruuvi_flush(nd_time_ms_t now, bool force)
{
    set_backend_t be;

    lock();
    if (s_dirty == 0) {
        unlock();
        return ND_OK;
    }
    if (!s_have_be || !s_be.write) {
        unlock();
        return ND_ERR_ARG;
    }
    if (!force && s_flushed_once && now >= s_last_flush &&
        (now - s_last_flush) < SET_FLUSH_INTERVAL_MS) {
        unlock();
        return ND_ERR_STATE;
    }
    s_flushed_once = true;
    s_last_flush = now;
    be = s_be;
    unlock();

    uint8_t written = 0;
    bool failed = false;
    for (int i = 0; i < SET_RUUVI_SLOTS; i++) {
        const uint8_t bit = (uint8_t)(1u << i);
        uint8_t rec[SET_RUUVI_REC_LEN];
        lock();
        if (!(s_dirty & bit)) {
            unlock();
            continue;
        }
        if (s_transient & bit) {               /* never store a transient tag: the slot is empty */
            set_ruuvi_tag_t none;
            set_ruuvi_defaults(&none);
            encode(&none, rec);
        } else {
            encode(&s_tag[i], rec);
        }
        s_dirty &= (uint8_t)~bit;              /* a concurrent put re-marks it */
        unlock();
        if (be.write(be.ctx, key_of(i), rec, sizeof rec) != ND_OK) {
            lock();
            s_dirty |= bit;
            unlock();
            failed = true;
        } else {
            written |= bit;
        }
    }
    if (!failed && be.commit && be.commit(be.ctx) != ND_OK) {
        lock();
        s_dirty |= written;
        unlock();
        failed = true;
    }
    return failed ? ND_ERR_IO : ND_OK;
}
