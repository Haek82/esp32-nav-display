#include "vic_map.h"

#include <math.h>
#include <string.h>

#include "bd.h"
#include "nd_fields.h"
#include "nd_port.h"

typedef struct {
    vic_slot_status_t st;
    nd_time_ms_t      win_start;
    uint32_t          win_count;
    uint32_t          prev_count;   /* adverts in the previous full window */
    bool              have_prev;
} slot_t;

static nd_mutex_t  *s_mu;
static slot_t       s_slot[VIC_SLOTS];
static vic_unconf_t s_unconf[VIC_UNCONF_MAX];
static int          s_unconf_n;

static void lock(void)   { if (s_mu) nd_mutex_lock(s_mu); }
static void unlock(void) { if (s_mu) nd_mutex_unlock(s_mu); }

static int8_t clamp_rssi(int r)
{
    return (int8_t)(r < -127 ? -127 : (r > 20 ? 20 : r));
}

uint8_t vic_slot_rec_type(int slot)
{
    switch (slot) {
    case 0: return VIC_REC_BATTERY_MONITOR;
    case 1: return VIC_REC_ORION_XS;
    case 2: return VIC_REC_AC_CHARGER;
    default: return 0;
    }
}

void vic_map_init(void)
{
    if (!s_mu) {
        s_mu = nd_mutex_create();
    }
    lock();
    memset(s_slot, 0, sizeof s_slot);
    memset(s_unconf, 0, sizeof s_unconf);
    s_unconf_n = 0;
    unlock();
}

void vic_map_set_configured(int slot, bool configured)
{
    if (slot < 0 || slot >= VIC_SLOTS) return;
    lock();
    if (s_slot[slot].st.configured != configured) {
        memset(&s_slot[slot], 0, sizeof s_slot[slot]);
        s_slot[slot].st.configured = configured;
    }
    unlock();
}

/* Count one advert in the rate window (lock held). */
static void count_advert(slot_t *s, nd_time_ms_t now)
{
    if (!s->st.seen) {
        s->win_start = now;
    } else if (now >= s->win_start + 2u * VIC_RATE_WINDOW_MS) {
        s->prev_count = 0;                 /* silent for a whole window */
        s->have_prev = true;
        s->win_count = 0;
        s->win_start = now;
    } else if (now >= s->win_start + VIC_RATE_WINDOW_MS) {
        s->prev_count = s->win_count;
        s->have_prev = true;
        s->win_count = 0;
        s->win_start += VIC_RATE_WINDOW_MS;
    }
    s->win_count++;
}

static void note_seen(slot_t *s, int rssi, nd_time_ms_t now)
{
    count_advert(s, now);                  /* before 'seen' is set */
    s->st.seen = true;
    s->st.last_seen = now;
    s->st.rssi = clamp_rssi(rssi);
}

static void put(nd_field_t f, double v, nd_src_t src, nd_time_ms_t now)
{
    if (!isnan(v)) {
        bd_set(f, v, src, now);
    }
}

static void put_u8(nd_field_t f, uint8_t v, nd_src_t src, nd_time_ms_t now)
{
    if (v != VIC_U8_NA) {
        bd_set(f, (double)v, src, now);
    }
}

nd_err_t vic_map_record(int slot, const vic_record_t *rec, int rssi, nd_time_ms_t now)
{
    if (!rec || slot < 0 || slot >= VIC_SLOTS) return ND_ERR_ARG;

    lock();
    slot_t *s = &s_slot[slot];
    note_seen(s, rssi, now);
    if ((uint8_t)rec->type != vic_slot_rec_type(slot)) {
        s->st.last_err = VIC_ERR_TYPE;
        unlock();
        return ND_ERR_FORMAT;
    }
    s->st.last_err = VIC_ERR_NONE;
    s->st.last_ok = now;
    s->st.model_id = rec->model_id;
    unlock();

    const nd_src_t src = ND_SRC_BLE(slot);
    switch (rec->type) {
    case VIC_REC_BATTERY_MONITOR: {
        const vic_bmv_t *b = &rec->u.bmv;
        put(ND_F_HOUSE_V, b->voltage_v, src, now);
        put(ND_F_HOUSE_I, b->current_a, src, now);
        put(ND_F_HOUSE_SOC, b->soc_pct / 100.0, src, now);
        put(ND_F_HOUSE_CONSUMED_AH, b->consumed_ah, src, now);
        put(ND_F_HOUSE_TTG, b->ttg_s, src, now);
        bd_set(ND_F_HOUSE_ALARM, (double)b->alarm, src, now);
        if (b->aux_mode == VIC_AUX_STARTER_VOLTAGE) {
            put(ND_F_STARTER_V, b->starter_v, src, now);
        }
        break;
    }
    case VIC_REC_ORION_XS: {
        const vic_orion_t *o = &rec->u.orion;
        put_u8(ND_F_ORION_STATE, o->state, src, now);
        put_u8(ND_F_ORION_ERROR, o->error, src, now);
        bd_set(ND_F_ORION_OFF_REASON, (double)o->off_reason, src, now);
        put(ND_F_ORION_IN_V, o->input_v, src, now);
        put(ND_F_ORION_IN_I, o->input_a, src, now);
        put(ND_F_ORION_OUT_V, o->output_v, src, now);
        put(ND_F_ORION_OUT_I, o->output_a, src, now);
        break;
    }
    case VIC_REC_AC_CHARGER: {
        const vic_charger_t *c = &rec->u.charger;
        put_u8(ND_F_CHG_STATE, c->state, src, now);
        put_u8(ND_F_CHG_ERROR, c->error, src, now);
        put(ND_F_CHG_V, c->batt_v[0], src, now);
        put(ND_F_CHG_I, c->batt_a[0], src, now);
        put(ND_F_CHG_TEMP, c->temperature_k, src, now);
        put(ND_F_CHG_AC_I, c->ac_a, src, now);
        break;
    }
    default:
        break;
    }
    return ND_OK;
}

void vic_map_note_error(int slot, nd_err_t parse_err, int rssi, nd_time_ms_t now)
{
    if (slot < 0 || slot >= VIC_SLOTS) return;
    lock();
    note_seen(&s_slot[slot], rssi, now);
    s_slot[slot].st.last_err = (parse_err == ND_ERR_STATE) ? VIC_ERR_WRONG_KEY : VIC_ERR_FORMAT;
    unlock();
}

bool vic_map_get_status(int slot, vic_slot_status_t *out, nd_time_ms_t now)
{
    if (!out || slot < 0 || slot >= VIC_SLOTS) return false;
    lock();
    const slot_t *s = &s_slot[slot];
    *out = s->st;
    uint64_t rate = 0;
    if (s->st.seen) {
        const uint64_t W = VIC_RATE_WINDOW_MS;
        uint64_t el = now >= s->win_start ? now - s->win_start : 0;
        if (el >= 2 * W) {
            rate = 0;                              /* silent for two windows */
        } else if (el >= W) {
            /* window not rolled yet: the running window is the most recent minute */
            rate = s->win_count * W / el;
        } else if (s->have_prev) {
            /* previous full window, blended with the running extrapolation */
            uint64_t run = el > 0 ? s->win_count * W / el : s->prev_count;
            rate = (s->prev_count * (W - el) + run * el) / W;
        } else {
            uint64_t e = el < 5000 ? 5000 : el;    /* first window: extrapolate */
            rate = s->win_count * W / e;
        }
        if (rate > 0xFFFFu) rate = 0xFFFFu;
    }
    out->adverts_per_min = (uint16_t)rate;
    unlock();
    return true;
}

bool vic_peek_adv(const uint8_t *mfr, size_t len, uint16_t *model_id, uint8_t *rec_type)
{
    if (!mfr || len < 10) return false;
    if (mfr[0] != (VIC_COMPANY_ID & 0xFFu) || mfr[1] != (VIC_COMPANY_ID >> 8)) return false;
    if (mfr[2] != 0x10) return false;
    if (model_id) *model_id = (uint16_t)(mfr[4] | (mfr[5] << 8));
    if (rec_type) *rec_type = mfr[6];
    return true;
}

void vic_map_note_unconfigured(const uint8_t mac[6], uint16_t model_id, uint8_t rec_type,
                               int rssi, nd_time_ms_t now)
{
    if (!mac) return;
    lock();
    int idx = -1;
    for (int i = 0; i < s_unconf_n; i++) {
        if (memcmp(s_unconf[i].mac, mac, 6) == 0) { idx = i; break; }
    }
    if (idx < 0) {
        if (s_unconf_n < VIC_UNCONF_MAX) {
            idx = s_unconf_n++;
        } else {
            idx = 0;                               /* evict the oldest */
            for (int i = 1; i < s_unconf_n; i++) {
                if (s_unconf[i].last_seen < s_unconf[idx].last_seen) idx = i;
            }
        }
        memcpy(s_unconf[idx].mac, mac, 6);
    }
    s_unconf[idx].model_id = model_id;
    s_unconf[idx].rec_type = rec_type;
    s_unconf[idx].rssi = clamp_rssi(rssi);
    s_unconf[idx].last_seen = now;
    unlock();
}

int vic_map_unconf_count(void)
{
    lock();
    int n = s_unconf_n;
    unlock();
    return n;
}

bool vic_map_unconf_get(int i, vic_unconf_t *out)
{
    if (!out || i < 0) return false;
    lock();
    int pick = -1;
    for (int a = 0; a < s_unconf_n && pick < 0; a++) {
        int newer = 0;                             /* rank by recency, ties by index */
        for (int b = 0; b < s_unconf_n; b++) {
            if (b != a && (s_unconf[b].last_seen > s_unconf[a].last_seen ||
                           (s_unconf[b].last_seen == s_unconf[a].last_seen && b < a))) {
                newer++;
            }
        }
        if (newer == i) pick = a;
    }
    if (pick >= 0) *out = s_unconf[pick];
    unlock();
    return pick >= 0;
}

void vic_map_unconf_clear(void)
{
    lock();
    memset(s_unconf, 0, sizeof s_unconf);
    s_unconf_n = 0;
    unlock();
}
