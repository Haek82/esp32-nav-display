#include "ruu_svc.h"

#include <math.h>
#include <string.h>

#include "bd.h"
#include "nd_port.h"

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

_Static_assert(RUU_SLOTS == SET_RUUVI_SLOTS, "slot counts differ");

typedef enum { Q_TEMP, Q_RH, Q_PRESSURE } quantity_t;

static const struct { nd_field_t field; quantity_t q; uint8_t use; bool baro; } k_map[] = {
    { ND_F_AIR_TEMP,   Q_TEMP,     SET_RUUVI_USE_OUTSIDE, false },
    { ND_F_AIR_RH,     Q_RH,       SET_RUUVI_USE_OUTSIDE, false },
    { ND_F_CABIN_TEMP, Q_TEMP,     SET_RUUVI_USE_CABIN,   false },
    { ND_F_CABIN_RH,   Q_RH,       SET_RUUVI_USE_CABIN,   false },
    { ND_F_PRESSURE,   Q_PRESSURE, SET_RUUVI_USE_NONE,    true  },
};
#define MAP_N ((int)(sizeof k_map / sizeof k_map[0]))

static nd_mutex_t *s_mu;
static EXT_RAM_BSS_ATTR set_ruuvi_tag_t s_cfg[RUU_SLOTS];   /* applied configuration */
static EXT_RAM_BSS_ATTR struct { int8_t slot; uint8_t mac[6]; } s_own[MAP_N];
static uint32_t s_gen;

static void lock(void)   { nd_mutex_lock(s_mu); }
static void unlock(void) { nd_mutex_unlock(s_mu); }

/* Write one quantity of the field's owner. */
static void publish(int m, double v, nd_time_ms_t at)
{
    const int slot = s_own[m].slot;
    if (isnan(v)) {
        return;
    }
    if (k_map[m].q == Q_RH && v > 1.0) {
        v = 1.0;
    }
    if (k_map[m].q == Q_PRESSURE) {
        v += s_cfg[slot].corr_hpa * 100.0;
    }
    bd_set(k_map[m].field, v, RUU_SRC(slot), at);
}

/* Remove the field's value if this tag slot wrote it. */
static void drop_value(nd_field_t f, int slot)
{
    nd_value_t v;
    if (bd_get(f, &v) && v.src == RUU_SRC(slot)) {
        bd_invalidate(f);
    }
}

static void apply_locked(nd_time_ms_t now)
{
    s_gen = set_ruuvi_generation();
    for (int i = 0; i < RUU_SLOTS; i++) {
        (void)set_ruuvi_get(i, &s_cfg[i]);
        ruu_tab_set_slot(i, s_cfg[i].used ? s_cfg[i].mac : NULL);
    }
    for (int m = 0; m < MAP_N; m++) {
        int slot = -1;
        for (int i = 0; i < RUU_SLOTS && slot < 0; i++) {
            if (s_cfg[i].used && (k_map[m].baro ? s_cfg[i].baro : s_cfg[i].use == k_map[m].use)) {
                slot = i;
            }
        }
        const int old = s_own[m].slot;
        const bool changed = slot != old ||
                             (slot >= 0 && memcmp(s_own[m].mac, s_cfg[slot].mac, 6) != 0);
        if (changed) {
            if (old >= 0) {
                drop_value(k_map[m].field, old);
            }
            s_own[m].slot = (int8_t)slot;
            if (slot >= 0) {
                memcpy(s_own[m].mac, s_cfg[slot].mac, 6);
            }
            bd_set_preferred_source(k_map[m].field, slot >= 0 ? RUU_SRC(slot) : ND_SRC_NONE);
        }
        if (slot < 0) {
            continue;
        }
        /* Show what the tag already sent (new owner, new correction) without waiting. */
        ruu_tag_t t;
        if (!ruu_tab_get(slot, &t)) {
            continue;
        }
        double v = k_map[m].q == Q_TEMP ? t.temp_k : k_map[m].q == Q_RH ? t.rh : t.pressure_pa;
        nd_time_ms_t at = k_map[m].q == Q_TEMP ? t.temp_at : k_map[m].q == Q_RH ? t.rh_at : t.pressure_at;
        if (ruu_fresh(at, now)) {
            publish(m, v, at);
        }
    }
}

void ruu_svc_init(nd_time_ms_t now)
{
    if (!s_mu) {
        s_mu = nd_mutex_create();
    }
    lock();
    ruu_tab_init();
    for (int m = 0; m < MAP_N; m++) {
        s_own[m].slot = -1;
    }
    apply_locked(now);
    unlock();
}

void ruu_svc_step(nd_time_ms_t now)
{
    if (!s_mu) {
        return;
    }
    lock();
    if (set_ruuvi_generation() != s_gen) {
        apply_locked(now);
    }
    unlock();
}

/* Runs in the NimBLE host task (small stack): no large locals. */
void ruu_svc_adv(const uint8_t mac[6], int8_t rssi, const uint8_t *mfg, size_t len, nd_time_ms_t now)
{
    ruu_data_t d;
    if (!s_mu || !mac || ruu_parse_adv(mfg, len, &d) != ND_OK) {
        return;
    }
    lock();
    if (set_ruuvi_generation() != s_gen) {
        apply_locked(now);
    }
    const int slot = ruu_tab_feed(mac, rssi, &d, now);
    if (slot >= 0) {
        for (int m = 0; m < MAP_N; m++) {
            if (s_own[m].slot == slot) {
                publish(m, k_map[m].q == Q_TEMP ? d.temp_k : k_map[m].q == Q_RH ? d.rh : d.pressure_pa, now);
            }
        }
    }
    unlock();
}

static nd_err_t add(const uint8_t mac[6], const char *name, set_ruuvi_use_t use, nd_time_ms_t now,
                    int *slot, bool transient)
{
    if (!s_mu || !mac) {
        return ND_ERR_ARG;
    }
    set_ruuvi_tag_t t;
    set_ruuvi_defaults(&t);
    memcpy(t.mac, mac, 6);
    set_ruuvi_name_cut(t.name, name ? name : "");
    t.use = (uint8_t)use;

    lock();
    nd_err_t e;
    const int free_slot = set_ruuvi_first_free();
    if (set_ruuvi_find(mac) >= 0) {
        e = ND_ERR_STATE;
    } else if (free_slot < 0) {
        e = ND_ERR_FULL;
    } else {
        e = transient ? set_ruuvi_put_transient(free_slot, &t, NULL) : set_ruuvi_put(free_slot, &t, NULL);
    }
    if (e == ND_OK) {
        if (slot) {
            *slot = free_slot;
        }
        apply_locked(now);
    }
    unlock();
    return e;
}

nd_err_t ruu_svc_add(const uint8_t mac[6], const char *name, set_ruuvi_use_t use, nd_time_ms_t now, int *slot)
{
    return add(mac, name, use, now, slot, false);
}

nd_err_t ruu_svc_add_transient(const uint8_t mac[6], const char *name, set_ruuvi_use_t use,
                               nd_time_ms_t now, int *slot)
{
    return add(mac, name, use, now, slot, true);
}

nd_err_t ruu_svc_update(int slot, const set_ruuvi_tag_t *t, nd_time_ms_t now)
{
    set_ruuvi_tag_t cur;
    if (!s_mu || !t) {
        return ND_ERR_ARG;
    }
    lock();
    nd_err_t e;
    if (!set_ruuvi_get(slot, &cur)) {
        e = ND_ERR_ARG;
    } else if (!cur.used) {
        e = ND_ERR_NOT_FOUND;
    } else {
        e = set_ruuvi_put(slot, t, NULL);
    }
    if (e == ND_OK) {
        apply_locked(now);
    }
    unlock();
    return e;
}

nd_err_t ruu_svc_remove(int slot, nd_time_ms_t now)
{
    set_ruuvi_tag_t cur;
    if (!s_mu) {
        return ND_ERR_ARG;
    }
    lock();
    nd_err_t e = ND_OK;
    if (!set_ruuvi_get(slot, &cur)) {
        e = ND_ERR_ARG;
    } else if (!cur.used) {
        e = ND_ERR_NOT_FOUND;
    } else {
        (void)set_ruuvi_clear(slot);
        apply_locked(now);
    }
    unlock();
    return e;
}

bool ruu_svc_info(int slot, nd_time_ms_t now, ruu_info_t *out)
{
    if (!out || !s_mu || slot < 0 || slot >= RUU_SLOTS) {
        return false;
    }
    lock();
    if (set_ruuvi_generation() != s_gen) {
        apply_locked(now);
    }
    out->cfg = s_cfg[slot];
    (void)ruu_tab_get(slot, &out->live);
    unlock();
    const ruu_tag_t *t = &out->live;
    out->heard = t->seen && ruu_fresh(t->last_seen, now);
    out->moved = t->moved_at != 0 && (now < t->moved_at || now - t->moved_at <= RUU_MOVED_MS);
    out->temp_k = ruu_fresh(t->temp_at, now) ? t->temp_k : NAN;
    out->rh = ruu_fresh(t->rh_at, now) ? t->rh : NAN;
    out->pressure_pa = ruu_fresh(t->pressure_at, now) ? t->pressure_pa + out->cfg.corr_hpa * 100.0 : NAN;
    out->dew_k = ruu_dew_point_k(out->temp_k, out->rh);
    return true;
}

void ruu_svc_count(nd_time_ms_t now, int *heard, int *added)
{
    int h = 0, a = 0;
    if (s_mu) {
        lock();
        for (int i = 0; i < RUU_SLOTS; i++) {
            ruu_tag_t t;
            if (!s_cfg[i].used || !ruu_tab_get(i, &t)) {
                continue;
            }
            a++;
            h += t.seen && ruu_fresh(t.last_seen, now);
        }
        unlock();
    }
    if (heard) {
        *heard = h;
    }
    if (added) {
        *added = a;
    }
}
