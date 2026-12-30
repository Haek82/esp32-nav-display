#include "alm.h"
#include <string.h>

typedef struct {
    bool          used;
    nd_alarm_id_t id;
    uint32_t      key;
    alm_prio_t    prio;
    char          text[ALM_TEXT_MAX];
    nd_time_ms_t  raised_at;
    nd_time_ms_t  acked_at;
    bool          acked;
    bool          active;
    uint32_t      seq;
} slot_t;

static struct {
    slot_t          slots[ALM_MAX_ACTIVE];
    alm_callbacks_t cb;
    bool            enabled[ND_ALARM_COUNT];
    bool            night_mute;
    bool            have_touch;
    nd_time_ms_t    last_touch;
    nd_time_ms_t    chime_until;
    uint32_t        seq;
    uint32_t        dropped;
    /* last delivered outputs */
    alm_banner_t    out_banner;
    bool            out_boost;
    alm_buzzer_t    out_buzzer;
} S;

/* ---- tables ---------------------------------------------------------------------- */

static const struct { const char *name; alm_prio_t prio; alm_page_t page; bool def_on; } TBL[ND_ALARM_COUNT] = {
    [ND_ALARM_NONE]               = { "none",              ALM_PRIO_LOW,    ALM_PAGE_NONE,   false },
    [ND_ALARM_AIS_DANGER]         = { "ais_danger",        ALM_PRIO_HIGH,   ALM_PAGE_AIS,    true },
    [ND_ALARM_AIS_PROXIMITY]      = { "ais_proximity",     ALM_PRIO_HIGH,   ALM_PAGE_AIS,    true },
    [ND_ALARM_AIS_SART]           = { "ais_sart",          ALM_PRIO_HIGH,   ALM_PAGE_AIS,    true },
    [ND_ALARM_GNSS_REJECTED]      = { "gnss_rejected",     ALM_PRIO_HIGH,   ALM_PAGE_NAV,    true },
    [ND_ALARM_GNSS_LOST]          = { "gnss_lost",         ALM_PRIO_HIGH,   ALM_PAGE_NAV,    true },
    [ND_ALARM_GNSS_SUSPECT]       = { "gnss_suspect",      ALM_PRIO_MEDIUM, ALM_PAGE_NAV,    true },
    [ND_ALARM_SHALLOW_WATER]      = { "shallow_water",     ALM_PRIO_HIGH,   ALM_PAGE_NAV,    true },
    [ND_ALARM_DEEP_WATER]         = { "deep_water",        ALM_PRIO_MEDIUM, ALM_PAGE_NAV,    false },
    [ND_ALARM_BATT_SOC_LOW]       = { "batt_soc_low",      ALM_PRIO_MEDIUM, ALM_PAGE_ENERGY, true },
    [ND_ALARM_BATT_VOLT_LOW]      = { "batt_volt_low",     ALM_PRIO_MEDIUM, ALM_PAGE_ENERGY, true },
    [ND_ALARM_BATT_VOLT_HIGH]     = { "batt_volt_high",    ALM_PRIO_MEDIUM, ALM_PAGE_ENERGY, true },
    [ND_ALARM_STARTER_BATT_LOW]   = { "starter_batt_low",  ALM_PRIO_MEDIUM, ALM_PAGE_ENERGY, true },
    [ND_ALARM_VICTRON_ERROR]      = { "victron_error",     ALM_PRIO_MEDIUM, ALM_PAGE_ENERGY, true },
    [ND_ALARM_SERVICE_DUE]        = { "service_due",       ALM_PRIO_LOW,    ALM_PAGE_ENERGY, true },
    [ND_ALARM_N2K_BUS_SILENT]     = { "n2k_bus_silent",    ALM_PRIO_MEDIUM, ALM_PAGE_DASH,   true },
    [ND_ALARM_N2K_DEVICE_MISSING] = { "n2k_device_missing",ALM_PRIO_LOW,    ALM_PAGE_DASH,   true },
    [ND_ALARM_DATA_MISSING]       = { "data_missing",      ALM_PRIO_LOW,    ALM_PAGE_DASH,   true },
    [ND_ALARM_HEADING_LOST]       = { "heading_lost",      ALM_PRIO_MEDIUM, ALM_PAGE_NAV,    true },
    [ND_ALARM_DR_NOT_POSSIBLE]    = { "dr_not_possible",   ALM_PRIO_HIGH,   ALM_PAGE_NAV,    true },
    [ND_ALARM_AIS_UNRELIABLE]     = { "ais_unreliable",    ALM_PRIO_MEDIUM, ALM_PAGE_AIS,    true },
    [ND_ALARM_TAG_TEMP_LOW]       = { "tag_temp_low",      ALM_PRIO_MEDIUM, ALM_PAGE_DASH,   true },
    [ND_ALARM_TAG_TEMP_HIGH]      = { "tag_temp_high",     ALM_PRIO_MEDIUM, ALM_PAGE_DASH,   true },
    [ND_ALARM_TAG_HUMID_HIGH]     = { "tag_humid_high",    ALM_PRIO_MEDIUM, ALM_PAGE_DASH,   true },
    [ND_ALARM_TAG_SILENT]         = { "tag_silent",        ALM_PRIO_LOW,    ALM_PAGE_DASH,   true },
    [ND_ALARM_TAG_BATT_LOW]       = { "tag_batt_low",      ALM_PRIO_LOW,    ALM_PAGE_DASH,   true },
    [ND_ALARM_PRESSURE_FALLING]   = { "pressure_falling",  ALM_PRIO_MEDIUM, ALM_PAGE_DASH,   true },
};

static bool valid_id(nd_alarm_id_t id) { return id > ND_ALARM_NONE && id < ND_ALARM_COUNT; }
static bool valid_prio(alm_prio_t p)   { return p >= ALM_PRIO_LOW && p <= ALM_PRIO_HIGH; }

alm_prio_t alm_default_prio(nd_alarm_id_t id) { return valid_id(id) ? TBL[id].prio : ALM_PRIO_LOW; }
const char *alm_id_name(nd_alarm_id_t id)     { return (id >= 0 && id < ND_ALARM_COUNT) ? TBL[id].name : "?"; }

/* ---- helpers --------------------------------------------------------------------- */

static void copy_text(char *dst, const char *src)
{
    if (!src) src = "";
    size_t n = strlen(src);
    if (n >= ALM_TEXT_MAX) n = ALM_TEXT_MAX - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static slot_t *find(nd_alarm_id_t id, uint32_t key)
{
    for (int i = 0; i < ALM_MAX_ACTIVE; i++)
        if (S.slots[i].used && S.slots[i].id == id && S.slots[i].key == key) return &S.slots[i];
    return NULL;
}

static void emit(nd_event_type_t type, const slot_t *s, nd_time_ms_t now)
{
    if (!S.cb.event) return;
    nd_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    ev.time = now;
    ev.a = (int32_t)s->id;
    ev.b = (int32_t)s->prio;
    ev.u = s->key;
    S.cb.event(&ev, S.cb.ctx);
}

/* Display order: priority desc, raise time asc, insertion asc. True if a sorts before b. */
static bool before(const slot_t *a, const slot_t *b)
{
    if (a->prio != b->prio) return a->prio > b->prio;
    if (a->raised_at != b->raised_at) return a->raised_at < b->raised_at;
    return a->seq < b->seq;
}

/* Banner order: unacked first, then display order. */
static bool banner_before(const slot_t *a, const slot_t *b)
{
    if (a->acked != b->acked) return !a->acked;
    return before(a, b);
}

static const slot_t *banner_slot(void)
{
    const slot_t *best = NULL;
    for (int i = 0; i < ALM_MAX_ACTIVE; i++)
        if (S.slots[i].used && (!best || banner_before(&S.slots[i], best))) best = &S.slots[i];
    return best;
}

static void build_banner(alm_banner_t *b)
{
    memset(b, 0, sizeof *b);
    const slot_t *s = banner_slot();
    if (!s) return;
    b->valid = true;
    b->id = s->id;
    b->key = s->key;
    b->prio = s->prio;
    copy_text(b->text, s->text);
    b->acked = s->acked;
    b->active = s->active;
    int n = 0;
    for (int i = 0; i < ALM_MAX_ACTIVE; i++) if (S.slots[i].used) n++;
    b->more = (uint8_t)(n - 1);
}

void alm_counts(alm_counts_t *c)
{
    memset(c, 0, sizeof *c);
    for (int i = 0; i < ALM_MAX_ACTIVE; i++) {
        const slot_t *s = &S.slots[i];
        if (!s->used) continue;
        c->total++;
        if (!s->acked) c->unacked++;
        switch (s->prio) {
        case ALM_PRIO_HIGH:   c->high++;   if (!s->acked) c->high_unacked++;   break;
        case ALM_PRIO_MEDIUM: c->medium++; if (!s->acked) c->medium_unacked++; break;
        default:              c->low++;    if (!s->acked) c->low_unacked++;    break;
        }
    }
}

/* Recompute the three level outputs and notify on change. */
static void update_outputs(nd_time_ms_t now)
{
    alm_counts_t c;
    alm_counts(&c);

    alm_banner_t b;
    build_banner(&b);
    if (memcmp(&b, &S.out_banner, sizeof b) != 0) {
        S.out_banner = b;
        if (S.cb.banner) S.cb.banner(S.cb.ctx, &b);
    }

    bool boost = c.high_unacked > 0;
    if (boost != S.out_boost) {
        S.out_boost = boost;
        if (S.cb.backlight_boost) S.cb.backlight_boost(S.cb.ctx, boost);
    }

    alm_buzzer_t p = ALM_BUZZER_NONE;
    if (c.high_unacked > 0) p = ALM_BUZZER_FAST_BEEPS;
    else if (c.medium_unacked > 0 && !S.night_mute && now < S.chime_until) p = ALM_BUZZER_CHIMES3;
    if (p != S.out_buzzer) {
        S.out_buzzer = p;
        if (S.cb.buzzer_pattern) S.cb.buzzer_pattern(S.cb.ctx, p);
    }
}

/* A newly alerting alarm: page jump (High) / chime window (Medium). */
static void alert(const slot_t *s, nd_time_ms_t now)
{
    if (s->prio == ALM_PRIO_HIGH) {
        bool touched = S.have_touch && now >= S.last_touch && (now - S.last_touch) < ALM_TOUCH_QUIET_MS;
        if (!touched && TBL[s->id].page != ALM_PAGE_NONE && S.cb.page_jump)
            S.cb.page_jump(S.cb.ctx, TBL[s->id].page);
    } else if (s->prio == ALM_PRIO_MEDIUM) {
        S.chime_until = now + ALM_CHIME_MS;
    }
}

static void remove_slot(slot_t *s) { memset(s, 0, sizeof *s); }

/* ---- API ------------------------------------------------------------------------- */

void alm_init(const alm_callbacks_t *cb)
{
    memset(&S, 0, sizeof S);
    if (cb) S.cb = *cb;
    for (int i = 0; i < ND_ALARM_COUNT; i++) S.enabled[i] = TBL[i].def_on;
}

nd_err_t alm_set_enabled(nd_alarm_id_t id, bool enabled, nd_time_ms_t now)
{
    if (!valid_id(id)) return ND_ERR_ARG;
    if (id == ND_ALARM_AIS_SART && !enabled) { S.enabled[id] = true; return ND_ERR_STATE; }
    S.enabled[id] = enabled;
    if (!enabled) {
        for (int i = 0; i < ALM_MAX_ACTIVE; i++) {
            slot_t *s = &S.slots[i];
            if (s->used && s->id == id) {
                emit(ND_EV_ALARM_CLEARED, s, now);
                remove_slot(s);
            }
        }
        update_outputs(now);
    }
    return ND_OK;
}

bool alm_is_enabled(nd_alarm_id_t id) { return valid_id(id) && S.enabled[id]; }

nd_err_t alm_raise(nd_alarm_id_t id, uint32_t key, alm_prio_t prio, const char *text, nd_time_ms_t now)
{
    if (!valid_id(id) || !valid_prio(prio)) return ND_ERR_ARG;
    if (!S.enabled[id]) return ND_ERR_STATE;

    slot_t *s = find(id, key);
    if (s) {
        copy_text(s->text, text);
        alm_prio_t old = s->prio;
        s->prio = prio;
        if (!s->active) {                 /* condition returned before the user acked */
            s->active = true;
            emit(ND_EV_ALARM_RAISED, s, now);
        }
        if ((prio == ALM_PRIO_HIGH && old != ALM_PRIO_HIGH) ||
            (prio == ALM_PRIO_MEDIUM && old == ALM_PRIO_LOW)) {   /* escalation: alert again */
            s->acked = false;
            s->acked_at = 0;
            alert(s, now);
        }
        update_outputs(now);
        return ND_OK;
    }

    for (int i = 0; i < ALM_MAX_ACTIVE && !s; i++)
        if (!S.slots[i].used) s = &S.slots[i];
    if (!s) {
        /* Full: displace the worst entry if the new one is more important. */
        slot_t *worst = NULL;
        for (int i = 0; i < ALM_MAX_ACTIVE; i++) {
            slot_t *c = &S.slots[i];
            if (!worst || c->prio < worst->prio ||
                (c->prio == worst->prio && c->acked && !worst->acked) ||
                (c->prio == worst->prio && c->acked == worst->acked && c->seq > worst->seq))
                worst = c;
        }
        S.dropped++;
        if (!worst || worst->prio >= prio) return ND_ERR_FULL;
        emit(ND_EV_ALARM_CLEARED, worst, now);
        s = worst;
        remove_slot(s);
    }

    memset(s, 0, sizeof *s);
    s->used = true;
    s->id = id;
    s->key = key;
    s->prio = prio;
    copy_text(s->text, text);
    s->raised_at = now;
    s->active = true;
    s->seq = ++S.seq;
    emit(ND_EV_ALARM_RAISED, s, now);
    alert(s, now);
    update_outputs(now);
    return ND_OK;
}

nd_err_t alm_clear(nd_alarm_id_t id, uint32_t key, nd_time_ms_t now)
{
    slot_t *s = find(id, key);
    if (!s) return ND_ERR_NOT_FOUND;
    if (s->active) {
        s->active = false;
        emit(ND_EV_ALARM_CLEARED, s, now);
    }
    if (s->acked) remove_slot(s);
    update_outputs(now);
    return ND_OK;
}

static void ack_slot(slot_t *s, nd_time_ms_t now)
{
    if (!s->acked) {
        s->acked = true;
        s->acked_at = now ? now : 1;
        emit(ND_EV_ALARM_ACKED, s, now);
    }
    if (!s->active) remove_slot(s);
}

nd_err_t alm_ack(nd_alarm_id_t id, uint32_t key, nd_time_ms_t now)
{
    slot_t *s = find(id, key);
    if (!s) return ND_ERR_NOT_FOUND;
    ack_slot(s, now);
    update_outputs(now);
    return ND_OK;
}

nd_err_t alm_ack_banner(nd_time_ms_t now)
{
    const slot_t *b = banner_slot();
    if (!b) return ND_ERR_NOT_FOUND;
    return alm_ack(b->id, b->key, now);
}

int alm_ack_all(nd_time_ms_t now)
{
    int n = 0;
    for (int i = 0; i < ALM_MAX_ACTIVE; i++) {
        slot_t *s = &S.slots[i];
        if (s->used && !s->acked) { ack_slot(s, now); n++; }
    }
    update_outputs(now);
    return n;
}

nd_err_t alm_reraise(nd_alarm_id_t id, uint32_t key, const char *text, nd_time_ms_t now)
{
    slot_t *s = find(id, key);
    if (!s) return ND_ERR_NOT_FOUND;
    if (!S.enabled[id]) return ND_ERR_STATE;
    if (text) copy_text(s->text, text);
    s->acked = false;
    s->acked_at = 0;
    s->active = true;
    s->raised_at = now;
    s->seq = ++S.seq;
    emit(ND_EV_ALARM_RAISED, s, now);
    alert(s, now);
    update_outputs(now);
    return ND_OK;
}

void alm_user_activity(nd_time_ms_t now) { S.have_touch = true; S.last_touch = now; }

void alm_set_night_mute(bool mute, nd_time_ms_t now)
{
    S.night_mute = mute;
    update_outputs(now);
}
bool alm_night_mute(void) { return S.night_mute; }

void alm_tick(nd_time_ms_t now) { update_outputs(now); }

static void fill_info(alm_info_t *o, const slot_t *s)
{
    memset(o, 0, sizeof *o);
    o->id = s->id; o->key = s->key; o->prio = s->prio;
    copy_text(o->text, s->text);
    o->raised_at = s->raised_at; o->acked_at = s->acked_at;
    o->acked = s->acked; o->active = s->active;
}

size_t alm_list(alm_info_t *out, size_t max)
{
    const slot_t *order[ALM_MAX_ACTIVE];
    size_t n = 0;
    for (int i = 0; i < ALM_MAX_ACTIVE; i++) {
        if (!S.slots[i].used) continue;
        size_t j = n++;
        while (j > 0 && before(&S.slots[i], order[j - 1])) { order[j] = order[j - 1]; j--; }
        order[j] = &S.slots[i];
    }
    if (!out) return n;
    if (n > max) n = max;
    for (size_t i = 0; i < n; i++) fill_info(&out[i], order[i]);
    return n;
}

bool alm_find(nd_alarm_id_t id, uint32_t key, alm_info_t *out)
{
    const slot_t *s = find(id, key);
    if (!s) return false;
    if (out) fill_info(out, s);
    return true;
}

void alm_get_banner(alm_banner_t *out) { build_banner(out); }
bool alm_backlight_boost(void)         { return S.out_boost; }
alm_buzzer_t alm_buzzer_pattern(void)  { return S.out_buzzer; }
uint32_t alm_dropped_count(void)       { return S.dropped; }
