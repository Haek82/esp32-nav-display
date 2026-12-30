#include "mon.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* HOLD: inside the hysteresis band. PAUSE: no usable value (RuuviTag rules): nothing starts or
 * counts, an active alarm stays. */
typedef enum { C_OK, C_BAD, C_HOLD, C_PAUSE } cond_t;

#define MON_DEG "\xC2\xB0" "C"    /* degree sign, UTF-8 */

void mon_config_default(mon_config_t *c)
{
    memset(c, 0, sizeof *c);
    c->debounce_s = 5.0;
    c->shallow_en = true;
    c->shallow_m = 2.5;
    c->depth_hyst_m = 0.3;
    c->deep_en = false;
    c->deep_m = 30.0;
    c->soc_en = true;
    c->soc_low = 0.20;
    c->soc_hyst = 0.02;
    c->vlow_en = true;
    c->v_low = 12.8;
    c->vhigh_en = true;
    c->v_high = 14.6;
    c->volt_hyst = 0.1;
    c->starter_en = true;
    c->starter_v_low = 12.2;
    c->vicerr_en = true;
    c->n2k_en = true;
    c->n2k_silent_s = 5.0;
    c->ais_unrel_en = true;
    c->ais_unrel_m = 0.5 * 1852.0;
    c->ais_unrel_hyst_m = 0.1 * 1852.0;
    c->data_en = true;
    c->underway_ms = 1.0 * ND_KN_TO_MS;
    c->ruu_press_en = true;
    c->ruu_press_pa = 400.0;
    c->ruu_silent_en = true;
}

void mon_init(mon_t *m, const mon_config_t *cfg)
{
    memset(m, 0, sizeof *m);
    if (cfg) m->cfg = *cfg; else mon_config_default(&m->cfg);
}

bool mon_rule_active(const mon_t *m, mon_rule_t r)
{
    return (int)r >= 0 && r < MON_R_COUNT && m->r[r].on;
}

/* ---- rule bookkeeping ---------------------------------------------------- */

typedef struct { nd_alarm_id_t id; uint32_t key; } rule_alarm_t;

static const rule_alarm_t RULE_ALARM[MON_R_COUNT] = {
    [MON_R_SHALLOW]    = { ND_ALARM_SHALLOW_WATER, 0 },
    [MON_R_DEEP]       = { ND_ALARM_DEEP_WATER, 0 },
    [MON_R_SOC]        = { ND_ALARM_BATT_SOC_LOW, 0 },
    [MON_R_VLOW]       = { ND_ALARM_BATT_VOLT_LOW, 0 },
    [MON_R_VHIGH]      = { ND_ALARM_BATT_VOLT_HIGH, 0 },
    [MON_R_STARTER]    = { ND_ALARM_STARTER_BATT_LOW, 0 },
    [MON_R_VIC_ORION]  = { ND_ALARM_VICTRON_ERROR, MON_VIC_KEY_ORION },
    [MON_R_VIC_IP22]   = { ND_ALARM_VICTRON_ERROR, MON_VIC_KEY_IP22 },
    [MON_R_N2K]        = { ND_ALARM_N2K_BUS_SILENT, 0 },
    [MON_R_DATA_HDG]   = { ND_ALARM_DATA_MISSING, ND_F_HDG_MAG },
    [MON_R_DATA_STW]   = { ND_ALARM_DATA_MISSING, ND_F_STW },
    [MON_R_DATA_WIND]  = { ND_ALARM_DATA_MISSING, ND_F_AWA },
    [MON_R_DATA_DEPTH] = { ND_ALARM_DATA_MISSING, ND_F_DEPTH_TRANSDUCER },
    [MON_R_DRAFT]      = { ND_ALARM_DATA_MISSING, ND_F_DEPTH_KEEL },
    [MON_R_AIS_UNREL]  = { ND_ALARM_AIS_UNRELIABLE, 0 },
    [MON_R_PRESS_FALL] = { ND_ALARM_PRESSURE_FALLING, 0 },
};

static void rule_off(mon_t *m, mon_rule_t ri, nd_time_ms_t now)
{
    mon_rule_state_t *r = &m->r[ri];
    if (r->on) alm_clear(RULE_ALARM[ri].id, RULE_ALARM[ri].key, now);
    memset(r, 0, sizeof *r);
}

/* ---- RuuviTag timers ------------------------------------------------------ */

/**
 * Remove the alarm at once (tag removed or replaced, rule switched off), so no
 * cleared entry waits for an ACK, and forget the timer. A normal clear keeps the
 * alarm listed until ACK (alarm rules), but this one must not.
 */
static void tim_clear(mon_tim_t *t, nd_alarm_id_t id, uint32_t key, nd_time_ms_t now)
{
    if (t->on) {
        alm_clear(id, key, now);
        alm_ack(id, key, now);      /* cleared and acknowledged = removed */
    }
    memset(t, 0, sizeof *t);
}

/** Restart the streak (a limit changed or the condition was lost). An alarm that is on keeps its state. */
static void tim_restart(mon_tim_t *t)
{
    t->run = false;
    t->have_last = false;
    t->acc_ms = 0;
}

/**
 * Raise after delay_ms of continuous BAD time (counted over steps that both have a value),
 * clear at once on OK, keep state on HOLD and PAUSE. Raised alarms are refreshed every step.
 */
static void tim_apply(mon_tim_t *t, nd_alarm_id_t id, uint32_t key, cond_t c, uint64_t delay_ms,
                      const char *text, nd_time_ms_t now)
{
    switch (c) {
    case C_BAD:
        if (!t->on) {
            if (!t->run) { t->run = true; t->acc_ms = 0; t->have_last = false; }
            if (t->have_last) t->acc_ms += now - t->last_t;
            t->last_t = now;
            t->have_last = true;
            if (t->acc_ms >= delay_ms) t->on = true;
        }
        break;
    case C_PAUSE:
        t->have_last = false;       /* the time while there is no value is not counted */
        break;
    case C_HOLD:
        if (!t->on) tim_restart(t);
        break;
    default:                        /* C_OK */
        if (t->on) { t->on = false; alm_clear(id, key, now); }
        tim_restart(t);
        break;
    }
    /* On PAUSE there is no current value: keep the text with the last real one. */
    if (t->on && c != C_PAUSE) alm_raise(id, key, alm_default_prio(id), text, now);
}

/** Clear every alarm and timer of one slot and forget its tag. */
static void slot_clear(mon_t *m, size_t i, nd_time_ms_t now)
{
    mon_ruu_slot_t *s = &m->ruu[i];
    const uint32_t k = (uint32_t)i;
    tim_clear(&s->lo, ND_ALARM_TAG_TEMP_LOW, k, now);
    tim_clear(&s->hi, ND_ALARM_TAG_TEMP_HIGH, k, now);
    tim_clear(&s->rh, ND_ALARM_TAG_HUMID_HIGH, k, now);
    tim_clear(&s->silent, ND_ALARM_TAG_SILENT, k, now);
    tim_clear(&s->batt, ND_ALARM_TAG_BATT_LOW, k, now);
    memset(s, 0, sizeof *s);
}

/** Copy a name for a text: at most 16 bytes, cut at a UTF-8 character boundary. */
static void name16(char dst[17], const char *src)
{
    size_t n = strlen(src);
    if (n > 16) {
        n = 16;
        while (n > 0 && ((unsigned char)src[n] & 0xC0u) == 0x80u) n--;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/** Debounced raise/clear. While on, alm_raise is repeated each step to refresh the text. */
static void apply(mon_t *m, mon_rule_t ri, cond_t c, double debounce_s, const char *text, nd_time_ms_t now)
{
    mon_rule_state_t *r = &m->r[ri];
    const uint64_t deb = (uint64_t)(debounce_s * 1000.0 + 0.5);
    const rule_alarm_t *a = &RULE_ALARM[ri];

    if (c == C_BAD) {
        r->ok_set = false;
        if (!r->bad_set) { r->bad_set = true; r->bad_t = now; }
        if (!r->on && now - r->bad_t >= deb) r->on = true;
    } else if (c == C_OK) {
        r->bad_set = false;
        if (r->on) {
            if (!r->ok_set) { r->ok_set = true; r->ok_t = now; }
            if (now - r->ok_t >= deb) {
                alm_clear(a->id, a->key, now);
                r->on = false;
                r->ok_set = false;
            }
        } else {
            r->ok_set = false;
        }
    } else {            /* HOLD: neither streak counts */
        r->bad_set = false;
        r->ok_set = false;
    }
    if (r->on) alm_raise(a->id, a->key, alm_default_prio(a->id), text, now);
}

/* ---- snapshot helpers ---------------------------------------------------- */

static bool fresh(const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now)
{
    return bd_is_fresh(&s->f[f], f, now) && isfinite(s->f[f].v);
}

static cond_t low_cond(double v, double limit, double hyst)
{
    if (v < limit) return C_BAD;
    if (v > limit + hyst) return C_OK;
    return C_HOLD;
}

static cond_t high_cond(double v, double limit, double hyst)
{
    if (v > limit) return C_BAD;
    if (v < limit - hyst) return C_OK;
    return C_HOLD;
}

void mon_set_config(mon_t *m, const mon_config_t *cfg, nd_time_ms_t now)
{
    if (!cfg) return;
    m->cfg = *cfg;
    const mon_config_t *c = &m->cfg;
    if (!c->shallow_en) { rule_off(m, MON_R_SHALLOW, now); rule_off(m, MON_R_DRAFT, now); }
    if (!c->deep_en)    rule_off(m, MON_R_DEEP, now);
    if (!c->soc_en)     rule_off(m, MON_R_SOC, now);
    if (!c->vlow_en)    rule_off(m, MON_R_VLOW, now);
    if (!c->vhigh_en)   rule_off(m, MON_R_VHIGH, now);
    if (!c->starter_en) rule_off(m, MON_R_STARTER, now);
    if (!c->vicerr_en) { rule_off(m, MON_R_VIC_ORION, now); rule_off(m, MON_R_VIC_IP22, now); }
    if (!c->n2k_en)     rule_off(m, MON_R_N2K, now);
    if (!c->ais_unrel_en) rule_off(m, MON_R_AIS_UNREL, now);
    if (!c->ruu_press_en) rule_off(m, MON_R_PRESS_FALL, now);
    if (!c->ruu_silent_en) {
        for (size_t i = 0; i < MON_RUU_SLOTS; i++) {
            tim_clear(&m->ruu[i].silent, ND_ALARM_TAG_SILENT, (uint32_t)i, now);
            tim_clear(&m->ruu[i].batt, ND_ALARM_TAG_BATT_LOW, (uint32_t)i, now);
        }
    }
    if (!c->data_en) {
        for (int i = MON_R_DATA_HDG; i <= MON_R_DATA_DEPTH; i++) rule_off(m, (mon_rule_t)i, now);
    }
}

void mon_step(mon_t *m, const bd_snapshot_t *s, uint32_t n2k_frames, nd_time_ms_t now)
{
    const mon_config_t *c = &m->cfg;
    const double deb = c->debounce_s;
    char txt[ALM_TEXT_MAX];

    for (int f = 0; f < ND_F_COUNT; f++) {
        if (!m->seen[f] && fresh(s, (nd_field_t)f, now)) m->seen[f] = true;
    }

    /* ---- Depth (F-DEP-2) ---- */
    const bool keel_ok = fresh(s, ND_F_DEPTH_KEEL, now);
    const double keel = s->f[ND_F_DEPTH_KEEL].v;

    if (c->shallow_en) {
        snprintf(txt, sizeof txt, "Shallow water %.1f m", keel);
        apply(m, MON_R_SHALLOW, keel_ok ? low_cond(keel, c->shallow_m, c->depth_hyst_m) : C_OK,
              deb, txt, now);
        /* Draft not set: the transducer is alive but no depth below keel exists. Never alarm on
         * transducer depth; tell the user to set the draft instead. */
        bool no_draft = !keel_ok && fresh(s, ND_F_DEPTH_TRANSDUCER, now);
        apply(m, MON_R_DRAFT, no_draft ? C_BAD : C_OK, deb, "Set boat draft for the shallow alarm", now);
    }
    if (c->deep_en) {
        snprintf(txt, sizeof txt, "Deep water %.1f m", keel);
        apply(m, MON_R_DEEP, keel_ok ? high_cond(keel, c->deep_m, c->depth_hyst_m) : C_OK, deb, txt, now);
    }

    /* ---- House battery ---- */
    if (c->soc_en) {
        bool ok = fresh(s, ND_F_HOUSE_SOC, now);
        double v = s->f[ND_F_HOUSE_SOC].v;
        snprintf(txt, sizeof txt, "House battery %.0f %%", v * 100.0);
        apply(m, MON_R_SOC, ok ? low_cond(v, c->soc_low, c->soc_hyst) : C_OK, deb, txt, now);
    }
    {
        bool ok = fresh(s, ND_F_HOUSE_V, now);
        double v = s->f[ND_F_HOUSE_V].v;
        if (c->vlow_en) {
            snprintf(txt, sizeof txt, "House battery low %.2f V", v);
            apply(m, MON_R_VLOW, ok ? low_cond(v, c->v_low, c->volt_hyst) : C_OK, deb, txt, now);
        }
        if (c->vhigh_en) {
            snprintf(txt, sizeof txt, "House battery high %.2f V", v);
            apply(m, MON_R_VHIGH, ok ? high_cond(v, c->v_high, c->volt_hyst) : C_OK, deb, txt, now);
        }
    }

    /* ---- Starter battery (F-VIC-8): only while the engine is not running ---- */
    if (c->starter_en) {
        bool ok = fresh(s, ND_F_STARTER_V, now);
        double v = s->f[ND_F_STARTER_V].v;
        bool eng_on = fresh(s, ND_F_ENGINE_STATE, now) &&
                      (int)(s->f[ND_F_ENGINE_STATE].v + 0.5) == (int)ND_ENGINE_ON;
        snprintf(txt, sizeof txt, "Starter battery low %.2f V", v);
        apply(m, MON_R_STARTER, (ok && !eng_on) ? low_cond(v, c->starter_v_low, c->volt_hyst) : C_OK,
              deb, txt, now);
    }

    /* ---- Victron device errors ---- */
    if (c->vicerr_en) {
        bool ok = fresh(s, ND_F_ORION_ERROR, now);
        int e = (int)(s->f[ND_F_ORION_ERROR].v + 0.5);
        snprintf(txt, sizeof txt, "Orion error %d", e);
        apply(m, MON_R_VIC_ORION, (ok && e != 0) ? C_BAD : C_OK, deb, txt, now);
        ok = fresh(s, ND_F_CHG_ERROR, now);
        e = (int)(s->f[ND_F_CHG_ERROR].v + 0.5);
        snprintf(txt, sizeof txt, "IP22 charger error %d", e);
        apply(m, MON_R_VIC_IP22, (ok && e != 0) ? C_BAD : C_OK, deb, txt, now);
    }

    /* ---- N2K bus silent ---- */
    if (!m->n2k_init) {
        m->n2k_init = true;
        m->n2k_last_frames = n2k_frames;
        m->n2k_change_t = now;
    } else if (n2k_frames != m->n2k_last_frames) {
        m->n2k_last_frames = n2k_frames;
        m->n2k_change_t = now;
    }
    if (c->n2k_en) {
        double quiet_s = (double)(now - m->n2k_change_t) / 1000.0;
        snprintf(txt, sizeof txt, "N2K bus silent for %.0f s", quiet_s);
        apply(m, MON_R_N2K, quiet_s >= c->n2k_silent_s ? C_BAD : C_OK, 0.0, txt, now);
    }

    /* ---- AIS collision check unreliable: own position is an EP with large
     * uncertainty, or no position at all (EP_INVALID). CPA alarms are then
     * not trustworthy in either direction (T42a replay finding). ---- */
    if (c->ais_unrel_en) {
        double st = s->f[ND_F_INTEGRITY_STATE].v;
        bool st_ok = fresh(s, ND_F_INTEGRITY_STATE, now);
        int ist = st_ok ? (int)st : ND_INTEGRITY_UNKNOWN;
        bool ep_mode = ist == ND_INTEGRITY_REJECTED || ist == ND_INTEGRITY_LOST;
        double r = s->f[ND_F_EP_RADIUS].v;
        bool r_ok = fresh(s, ND_F_EP_RADIUS, now) && isfinite(r);
        cond_t cu;
        if (ist == ND_INTEGRITY_EP_INVALID) {
            cu = C_BAD;
            snprintf(txt, sizeof txt, "AIS check unreliable: no position");
        } else if (ep_mode && r_ok) {
            cu = high_cond(r, c->ais_unrel_m, c->ais_unrel_hyst_m);
            /* Bounded so it always fits ALM_TEXT_MAX (48): r shown in tenths of NM, capped at 99.9. */
            unsigned tenths = (unsigned)(r / 185.2 + 0.5);
            if (tenths > 999u) tenths = 999u;
            snprintf(txt, sizeof txt, "AIS check unreliable: EP +-%u.%u NM", tenths / 10u, tenths % 10u);
        } else {
            cu = C_OK;
            txt[0] = 0;
        }
        apply(m, MON_R_AIS_UNREL, cu, deb, txt, now);
    }

    /* ---- Data missing while underway (visual, Low) ---- */
    if (c->data_en) {
        const double sog = s->f[ND_F_BEST_SOG].v, stw = s->f[ND_F_STW].v;
        const bool underway = (fresh(s, ND_F_BEST_SOG, now) && sog > c->underway_ms) ||
                              (fresh(s, ND_F_STW, now) && stw > c->underway_ms);
        static const struct { mon_rule_t r; nd_field_t f; const char *txt; } D[] = {
            { MON_R_DATA_HDG,   ND_F_HDG_MAG,          "Heading data missing" },
            { MON_R_DATA_STW,   ND_F_STW,              "Speed log data missing" },
            { MON_R_DATA_WIND,  ND_F_AWA,              "Wind data missing" },
            { MON_R_DATA_DEPTH, ND_F_DEPTH_TRANSDUCER, "Depth data missing" },
        };
        for (size_t i = 0; i < sizeof D / sizeof D[0]; i++) {
            /* Only instruments that have been heard from. Judged while underway; once raised it
             * stays until the data is back. */
            bool stale = m->seen[D[i].f] && !fresh(s, D[i].f, now);
            cond_t cc = !stale ? C_OK : ((underway || m->r[D[i].r].on) ? C_BAD : C_HOLD);
            apply(m, D[i].r, cc, deb, D[i].txt, now);
        }
    }

    /* ---- Barometer falling (SPEC F-RUU-6): 3 h change of the pressure, immediate.
     * Not fresh counts as "no fall". ND_F_PRESSURE_3H is Pa, negative when falling. ---- */
    if (c->ruu_press_en) {
        const double fall = -s->f[ND_F_PRESSURE_3H].v;
        cond_t cc = C_OK;
        if (fresh(s, ND_F_PRESSURE_3H, now)) {
            if (fall >= c->ruu_press_pa) cc = C_BAD;
            else if (fall > c->ruu_press_pa - MON_RUU_PRESS_HYST_PA) cc = C_HOLD;
        }
        snprintf(txt, sizeof txt, "Pressure falling %.1f hPa in 3 h", fall / 100.0);
        apply(m, MON_R_PRESS_FALL, cc, 0.0, txt, now);
    }
}

/* ---- RuuviTag rules (SPEC F-RUU-6) ----------------------------------------- */

void mon_ruu_step(mon_t *m, const mon_ruu_tag_t *tags, size_t n, nd_time_ms_t now)
{
    const mon_config_t *c = &m->cfg;
    char txt[ALM_TEXT_MAX];
    char nm[17];

    if (n > MON_RUU_SLOTS) n = MON_RUU_SLOTS;
    for (size_t i = 0; i < n; i++) {
        const mon_ruu_tag_t *in = &tags[i];
        mon_ruu_slot_t *s = &m->ruu[i];
        const uint32_t k = (uint32_t)i;

        /* Removed tag, or another MAC in the slot: the old tag's alarms and timers go at once. */
        if (s->used && (!in->used || memcmp(s->mac, in->mac, sizeof s->mac) != 0)) slot_clear(m, i, now);
        if (!in->used) continue;
        if (!s->used) { s->used = true; memcpy(s->mac, in->mac, sizeof s->mac); }

        name16(nm, in->name);
        const bool silent = in->last_seen != 0 && now >= in->last_seen &&
                            now - in->last_seen >= MON_RUU_SILENT_MS;

        /* Limit or enable change: a rule that is not on restarts its streak at once. */
        if (in->lo_en != s->lo_en || in->lo_c != s->lo_c) { if (!s->lo.on) tim_restart(&s->lo); }
        if (in->hi_en != s->hi_en || in->hi_c != s->hi_c) { if (!s->hi.on) tim_restart(&s->hi); }
        if (in->rh_en != s->rh_en || in->rh_limit_pct != s->rh_limit_pct) { if (!s->rh.on) tim_restart(&s->rh); }
        s->lo_en = in->lo_en; s->lo_c = in->lo_c;
        s->hi_en = in->hi_en; s->hi_c = in->hi_c;
        s->rh_en = in->rh_en; s->rh_limit_pct = in->rh_limit_pct;

        /* Temperature low: beyond the limit, clears 0.5 degC back inside. */
        if (!in->lo_en) {
            tim_clear(&s->lo, ND_ALARM_TAG_TEMP_LOW, k, now);
        } else {
            cond_t cc;
            if (silent) cc = C_OK;
            else if (!in->fresh_temp) cc = C_PAUSE;
            else if (in->temp_c < in->lo_c) cc = C_BAD;
            else if (in->temp_c >= in->lo_c + MON_RUU_TEMP_HYST_C) cc = C_OK;
            else cc = C_HOLD;
            snprintf(txt, sizeof txt, "%s %.1f " MON_DEG ": below %.1f " MON_DEG, nm, in->temp_c, in->lo_c);
            tim_apply(&s->lo, ND_ALARM_TAG_TEMP_LOW, k, cc, MON_RUU_TEMP_MS, txt, now);
        }

        /* Temperature high: beyond the limit, clears 0.5 degC back inside. */
        if (!in->hi_en) {
            tim_clear(&s->hi, ND_ALARM_TAG_TEMP_HIGH, k, now);
        } else {
            cond_t cc;
            if (silent) cc = C_OK;
            else if (!in->fresh_temp) cc = C_PAUSE;
            else if (in->temp_c > in->hi_c) cc = C_BAD;
            else if (in->temp_c <= in->hi_c - MON_RUU_TEMP_HYST_C) cc = C_OK;
            else cc = C_HOLD;
            snprintf(txt, sizeof txt, "%s %.1f " MON_DEG ": above %.1f " MON_DEG, nm, in->temp_c, in->hi_c);
            tim_apply(&s->hi, ND_ALARM_TAG_TEMP_HIGH, k, cc, MON_RUU_TEMP_MS, txt, now);
        }

        /* Humidity high: above the limit for 60 min, clears 3 % below. */
        if (!in->rh_en) {
            tim_clear(&s->rh, ND_ALARM_TAG_HUMID_HIGH, k, now);
        } else {
            cond_t cc;
            if (silent) cc = C_OK;
            else if (!in->fresh_rh) cc = C_PAUSE;
            else if (in->rh_pct > in->rh_limit_pct) cc = C_BAD;
            else if (in->rh_pct <= in->rh_limit_pct - MON_RUU_RH_HYST_PCT) cc = C_OK;
            else cc = C_HOLD;
            snprintf(txt, sizeof txt, "%s: humidity %.0f %%, above %.0f %%", nm, in->rh_pct, in->rh_limit_pct);
            tim_apply(&s->rh, ND_ALARM_TAG_HUMID_HIGH, k, cc, MON_RUU_RH_MS, txt, now);
        }

        if (!c->ruu_silent_en) {
            tim_clear(&s->silent, ND_ALARM_TAG_SILENT, k, now);
            tim_clear(&s->batt, ND_ALARM_TAG_BATT_LOW, k, now);
            continue;
        }

        /* Silent: heard at least once since start-up, then nothing for 15 min. Clears at the next advert. */
        snprintf(txt, sizeof txt, "%s: no signal for 15 min", nm);
        tim_apply(&s->silent, ND_ALARM_TAG_SILENT, k, silent ? C_BAD : C_OK, 0, txt, now);

        /* Battery low: below 2.5 V (2.3 V under 0 degC, 2.0 V under -20 degC) for 60 min,
         * clears 0.1 V above the limit in use. */
        {
            double thr = MON_RUU_BATT_V;
            if (in->fresh_temp) {
                if (in->temp_c < -20.0) thr = 2.0;
                else if (in->temp_c < 0.0) thr = 2.3;
            }
            cond_t cc;
            if (silent) cc = C_OK;
            else if (!in->fresh_batt) cc = C_PAUSE;
            else if (in->batt_v < thr) cc = C_BAD;
            else if (in->batt_v >= thr + MON_RUU_BATT_HYST_V) cc = C_OK;
            else cc = C_HOLD;
            snprintf(txt, sizeof txt, "%s: battery low %.2f V", nm, in->batt_v);
            tim_apply(&s->batt, ND_ALARM_TAG_BATT_LOW, k, cc, MON_RUU_BATT_MS, txt, now);
        }
    }
}
