/**
 * @file ais.c
 * @brief AIS target table, CPA/TCPA and risk levels. See ais.h and README.md.
 */
#include "ais.h"
#include "nm_geo.h"
#include "nm_cpa.h"
#include <math.h>
#include <string.h>

/* ---- configuration ----------------------------------------------------------- */

void ais_config_default(ais_config_t *c)
{
    if (!c) return;
    memset(c, 0, sizeof *c);
    c->danger_cpa_m   = 0.5 * ND_NM_TO_M;
    c->danger_tcpa_s  = 12.0 * 60.0;
    c->warn_cpa_m     = 1.0 * ND_NM_TO_M;
    c->warn_tcpa_s    = 20.0 * 60.0;
    c->prox_range_m   = 0.25 * ND_NM_TO_M;
    c->rest_speed_mps = 0.5 * ND_KN_TO_MS;
    c->harbour_ms     = 60u * 60u * 1000u;
    c->rest_suppresses_proximity = false;
    c->aton_alarms    = false;
    c->ack_cpa_delta_m = 0.2 * ND_NM_TO_M;
    c->ack_tcpa_ratio = 0.5;
    c->lost_a_ms      = 3u * 60u * 1000u;
    c->lost_b_ms      = 6u * 60u * 1000u;
    c->lost_aton_ms   = 10u * 60u * 1000u;
    c->remove_factor  = 2;
    c->jump_speed_mps = 50.0 * ND_KN_TO_MS;
    c->jump_dist_m    = 1.0 * ND_NM_TO_M;
    c->pos_consistent_reports = 3;
    c->own_v_tau_s = 10.0;
    c->own_v_gap_ms = 10000;
    c->hyst_dist_factor = 1.15;
    c->hyst_tcpa_s = 120.0;
    c->min_dwell_ms = 15000;
}

nd_err_t ais_init(ais_t *ais, ais_target_t *storage, size_t capacity,
                  const ais_config_t *cfg, nd_event_sink_fn sink, void *sink_ctx)
{
    if (!ais || !storage || capacity == 0 || capacity > 65535u) return ND_ERR_ARG;
    memset(ais, 0, sizeof *ais);
    memset(storage, 0, capacity * sizeof *storage);
    if (cfg) ais->cfg = *cfg; else ais_config_default(&ais->cfg);
    ais->tgt = storage;
    ais->cap = (uint16_t)capacity;
    ais->sink = sink;
    ais->sink_ctx = sink_ctx;
    return ND_OK;
}

void ais_set_config(ais_t *ais, const ais_config_t *cfg)
{
    if (ais && cfg) ais->cfg = *cfg;
}

/* ---- helpers ----------------------------------------------------------------- */

ais_special_t ais_special_from_mmsi(uint32_t mmsi)
{
    switch (mmsi / 1000000u) {
    case 970: return AIS_SPECIAL_SART;
    case 972: return AIS_SPECIAL_MOB;
    case 974: return AIS_SPECIAL_EPIRB;
    default:  return AIS_SPECIAL_NONE;
    }
}

static uint32_t lost_ms(const ais_t *a, uint8_t cls)
{
    switch (cls) {
    case N2K_AIS_CLASS_A:    return a->cfg.lost_a_ms;
    case N2K_AIS_CLASS_ATON: return a->cfg.lost_aton_ms;
    default:                 return a->cfg.lost_b_ms;
    }
}

static nd_time_ms_t since(nd_time_ms_t now, nd_time_ms_t t)
{
    return now > t ? now - t : 0;
}

nd_time_ms_t ais_age_ms(const ais_target_t *t, nd_time_ms_t now)
{
    if (!t) return 0;
    return since(now, t->has_pos ? t->t_pos : t->t_seen);
}

static nd_vec2_t tgt_velocity(const ais_target_t *t)
{
    nd_vec2_t v = {0.0, 0.0};
    if (t->cls != N2K_AIS_CLASS_ATON && isfinite(t->sog_mps) && isfinite(t->cog_rad) && t->sog_mps >= 0.0f)
        v = nm_vec_from_polar(t->sog_mps, t->cog_rad);
    return v;
}

/** Position of the target at `now`, from the last report; age capped at the class lost time. */
static nd_pos_t extrapolate(const ais_t *a, const ais_target_t *t, nd_time_ms_t now)
{
    nd_pos_t p = { t->lat_deg, t->lon_deg };
    double age = (double)since(now, t->t_pos) / 1000.0;
    double cap = (double)lost_ms(a, t->cls) / 1000.0;
    if (age > cap) age = cap;
    if (age <= 0.0) return p;
    return nm_dead_reckon(p, tgt_velocity(t), age);
}

static void copy_str(char *dst, size_t n, const char *src)
{
    if (!src || src[0] == '\0' || n == 0) return;
    size_t len = strnlen(src, n - 1);   /* bounded copy, always terminated */
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void emit(ais_t *a, const ais_target_t *t, int old_lvl, int new_lvl, int retrig, nd_time_ms_t now)
{
    nd_event_t ev;
    if (!a->sink) return;
    memset(&ev, 0, sizeof ev);
    ev.type = ND_EV_AIS_RISK_CHANGED;
    ev.time = now;
    ev.a = old_lvl; ev.b = new_lvl; ev.c = retrig;
    ev.u = t->mmsi;
    ev.f = t->cpa_valid ? (double)t->cpa_m : (double)NAN;
    ev.g = t->cpa_valid ? (double)t->tcpa_s : (double)NAN;
    ev.pos.lat_deg = t->lat_deg; ev.pos.lon_deg = t->lon_deg;
    a->sink(&ev, a->sink_ctx);
}

/* ---- table ------------------------------------------------------------------- */

static void target_init(ais_target_t *t, uint32_t mmsi)
{
    memset(t, 0, sizeof *t);
    t->mmsi = mmsi;
    t->sog_mps = t->cog_rad = t->heading_rad = NAN;
    t->length_m = t->beam_m = NAN;
    t->range_m = t->bearing_rad = t->cpa_m = t->tcpa_s = NAN;
    t->ack_cpa_m = t->ack_tcpa_s = NAN;
    t->cls = N2K_AIS_CLASS_UNKNOWN;
    t->special = (uint8_t)ais_special_from_mmsi(mmsi);
}

/** Slot to reuse when the table is full: farthest lost target, else the oldest. NULL if all are protected. */
static ais_target_t *pick_victim(ais_t *a)
{
    ais_target_t *best_lost = NULL, *best_old = NULL;
    double best_key = -1.0;
    for (uint16_t i = 0; i < a->cap; i++) {
        ais_target_t *t = &a->tgt[i];
        if (t->risk != AIS_RISK_NONE || t->special != AIS_SPECIAL_NONE) continue;  /* never a dangerous one */
        if (t->lost) {
            double key = isfinite(t->range_m) ? (double)t->range_m : INFINITY;
            if (!best_lost || key > best_key ||
                (key == best_key && t->t_seen < best_lost->t_seen)) {
                best_lost = t; best_key = key;
            }
        }
        if (!best_old || t->t_seen < best_old->t_seen) best_old = t;
    }
    return best_lost ? best_lost : best_old;
}

/** Find by MMSI or create. *created tells which; returns NULL when full and nothing may be replaced. */
static ais_target_t *get_or_create(ais_t *a, uint32_t mmsi, bool *created)
{
    ais_target_t *free_slot = NULL;
    *created = false;
    for (uint16_t i = 0; i < a->cap; i++) {
        ais_target_t *t = &a->tgt[i];
        if (t->mmsi == mmsi) return t;
        if (t->mmsi == 0 && !free_slot) free_slot = t;
    }
    if (free_slot) {
        a->count++;
    } else {
        free_slot = pick_victim(a);
        if (!free_slot) return NULL;
    }
    target_init(free_slot, mmsi);
    *created = true;
    return free_slot;
}

const ais_target_t *ais_find(const ais_t *a, uint32_t mmsi)
{
    if (!a || mmsi == 0) return NULL;
    for (uint16_t i = 0; i < a->cap; i++)
        if (a->tgt[i].mmsi == mmsi) return &a->tgt[i];
    return NULL;
}

const ais_target_t *ais_target_at(const ais_t *a, uint16_t slot)
{
    if (!a || slot >= a->cap || a->tgt[slot].mmsi == 0) return NULL;
    return &a->tgt[slot];
}

size_t ais_count(const ais_t *a) { return a ? a->count : 0; }

/* ---- message merge ------------------------------------------------------------- */

static bool pos_ok(double lat, double lon)
{
    return isfinite(lat) && isfinite(lon) && fabs(lat) <= 90.0 && fabs(lon) <= 180.0;
}

/** Position report: plausibility check (6.8), then store. */
static void apply_position(ais_t *a, ais_target_t *t, double lat, double lon, nd_time_ms_t now)
{
    if (t->has_pos) {
        nd_time_ms_t dt_ms = since(now, t->t_pos);
        if (dt_ms <= lost_ms(a, t->cls)) {
            nd_pos_t prev = { t->lat_deg, t->lon_deg };
            nd_pos_t np = { lat, lon };
            nd_pos_t expected = extrapolate(a, t, now);
            double dt_s = (double)dt_ms / 1000.0;
            if (dt_s < 1.0) dt_s = 1.0;
            double implied = nm_distance_m(prev, np) / dt_s;
            double dev = nm_distance_m(expected, np);
            if (implied > a->cfg.jump_speed_mps || dev > a->cfg.jump_dist_m) {
                t->pos_suspect = true;
                t->pos_ok_cnt = 0;
            } else if (t->pos_suspect && dt_ms >= 1000) {
                if (++t->pos_ok_cnt >= a->cfg.pos_consistent_reports) {
                    t->pos_suspect = false;
                    t->pos_ok_cnt = 0;
                }
            }
        } else {
            /* the track was lost: this is a fresh start, nothing to compare with */
            t->pos_suspect = false;
            t->pos_ok_cnt = 0;
        }
    }
    t->lat_deg = lat; t->lon_deg = lon;
    t->t_pos = now;
    t->has_pos = true;
}

static void set_class(ais_target_t *t, n2k_ais_class_t c)
{
    if (c != N2K_AIS_CLASS_UNKNOWN && c != N2K_AIS_CLASS_BASE) t->cls = (uint8_t)c;
}

static void merge_pos(ais_t *a, ais_target_t *t, const n2k_ais_pos_t *m, nd_time_ms_t now)
{
    bool ext = (m->message_id == 19);
    set_class(t, m->cls);
    if (pos_ok(m->lat_deg, m->lon_deg)) apply_position(a, t, m->lat_deg, m->lon_deg, now);
    if (!ext || isfinite(m->sog_mps)) t->sog_mps = isfinite(m->sog_mps) ? (float)m->sog_mps : NAN;
    if (!ext || isfinite(m->cog_rad)) t->cog_rad = isfinite(m->cog_rad) ? (float)m->cog_rad : NAN;
    if (!ext || isfinite(m->heading_rad)) t->heading_rad = isfinite(m->heading_rad) ? (float)m->heading_rad : NAN;
    if (m->nav_status_valid && m->nav_status < 15) {
        t->nav_status = m->nav_status;
        t->nav_status_valid = true;
    }
    if (m->ship_type_valid) { t->ship_type = m->ship_type; t->ship_type_valid = true; }
    if (isfinite(m->length_m)) t->length_m = (float)m->length_m;
    if (isfinite(m->beam_m)) t->beam_m = (float)m->beam_m;
    copy_str(t->name, sizeof t->name, m->name);
}

static void merge_aton(ais_t *a, ais_target_t *t, const n2k_ais_aton_t *m, nd_time_ms_t now)
{
    t->cls = N2K_AIS_CLASS_ATON;
    if (pos_ok(m->lat_deg, m->lon_deg)) apply_position(a, t, m->lat_deg, m->lon_deg, now);
    t->sog_mps = 0.0f;
    t->ship_type = m->aton_type; t->ship_type_valid = true;
    if (isfinite(m->length_m)) t->length_m = (float)m->length_m;
    if (isfinite(m->beam_m)) t->beam_m = (float)m->beam_m;
    copy_str(t->name, sizeof t->name, m->name);
}

static void merge_static(ais_target_t *t, const n2k_ais_static_t *m)
{
    set_class(t, m->cls);
    copy_str(t->name, sizeof t->name, m->name);
    copy_str(t->call_sign, sizeof t->call_sign, m->call_sign);
    if (m->ship_type_valid) { t->ship_type = m->ship_type; t->ship_type_valid = true; }
    if (isfinite(m->length_m)) t->length_m = (float)m->length_m;
    if (isfinite(m->beam_m)) t->beam_m = (float)m->beam_m;
}

nd_err_t ais_on_message(ais_t *a, const n2k_decoded_t *msg, nd_time_ms_t now)
{
    uint32_t mmsi;
    if (!a || !msg) return ND_ERR_ARG;
    switch (msg->kind) {
    case N2K_K_AIS_POS:    mmsi = msg->u.ais_pos.mmsi; break;
    case N2K_K_AIS_ATON:   mmsi = msg->u.ais_aton.mmsi; break;
    case N2K_K_AIS_STATIC: mmsi = msg->u.ais_static.mmsi; break;
    case N2K_K_AIS_UTC:    return ND_OK;   /* base station: time source, not a target */
    default:               return ND_ERR_FORMAT;
    }
    if (mmsi == 0 || mmsi > 999999999u) return ND_ERR_FORMAT;

    bool created;
    ais_target_t *t = get_or_create(a, mmsi, &created);
    if (!t) return ND_ERR_FULL;

    t->t_seen = now;
    switch (msg->kind) {
    case N2K_K_AIS_POS:    merge_pos(a, t, &msg->u.ais_pos, now); break;
    case N2K_K_AIS_ATON:   merge_aton(a, t, &msg->u.ais_aton, now); break;
    default:               merge_static(t, &msg->u.ais_static); break;
    }

    if (created && t->special != AIS_SPECIAL_NONE && a->sink) {
        nd_event_t ev;
        memset(&ev, 0, sizeof ev);
        ev.type = ND_EV_AIS_SART;
        ev.time = now;
        ev.u = mmsi;
        ev.a = t->special;
        ev.pos.lat_deg = t->lat_deg; ev.pos.lon_deg = t->lon_deg;
        a->sink(&ev, a->sink_ctx);
    }
    return ND_OK;
}

/* ---- harbour mode ---------------------------------------------------------------- */

void ais_set_harbour_mode(ais_t *a, bool on, nd_time_ms_t now)
{
    if (!a) return;
    a->harbour = on;
    /* harbour_ms == 0: no timer, stays on until switched off (owner request). */
    a->harbour_until = !on ? 0 : (a->cfg.harbour_ms ? now + a->cfg.harbour_ms : AIS_HARBOUR_FOREVER);
}

bool ais_harbour_mode(const ais_t *a, nd_time_ms_t now)
{
    return a && a->harbour && now < a->harbour_until;
}

uint32_t ais_harbour_remaining_ms(const ais_t *a, nd_time_ms_t now)
{
    if (!ais_harbour_mode(a, now)) return 0;
    if (a->harbour_until == AIS_HARBOUR_FOREVER) return AIS_HARBOUR_NO_TIMER;
    uint64_t rem = a->harbour_until - now;
    return rem >= AIS_HARBOUR_NO_TIMER ? AIS_HARBOUR_NO_TIMER - 1u : (uint32_t)rem;
}

bool ais_own_valid(const ais_t *a) { return a && a->own_valid; }
bool ais_cpa_based_on_ep(const ais_t *a) { return a && a->cpa_on_ep; }

/* ---- step ------------------------------------------------------------------------- */

typedef struct {
    bool       harbour;
    bool       own_at_rest;
} step_ctx_t;

/** Rules that mute a target outright (immediate, no dwell). */
static bool muted(const ais_t *a, const ais_target_t *t, const step_ctx_t *s)
{
    return s->harbour || t->pos_suspect ||
           (t->cls == N2K_AIS_CLASS_ATON && !a->cfg.aton_alarms);
}

/** Geometry level. The currently applied level widens the limits (hysteresis). */
static ais_risk_t evaluate(const ais_t *a, const ais_target_t *t, const step_ctx_t *s)
{
    const ais_config_t *c = &a->cfg;
    ais_risk_t prev = (ais_risk_t)t->risk;
    double hf = c->hyst_dist_factor < 1.0 ? 1.0 : c->hyst_dist_factor;
    bool in_prox = prev == AIS_RISK_PROXIMITY;
    bool in_dng = prev == AIS_RISK_DANGER;
    bool in_wrn = prev == AIS_RISK_WARNING || prev == AIS_RISK_DANGER;

    bool tgt_rest = isfinite(t->sog_mps) && t->sog_mps < c->rest_speed_mps;
    bool both_rest = tgt_rest && s->own_at_rest;
    bool anchored = t->nav_status_valid && (t->nav_status == 1 || t->nav_status == 5);
    ais_risk_t r = AIS_RISK_NONE;

    /* proximity: not for an anchored/moored target that is not moving */
    if (t->range_m < c->prox_range_m * (in_prox ? hf : 1.0) && !(tgt_rest && anchored) &&
        !(both_rest && c->rest_suppresses_proximity))
        r = AIS_RISK_PROXIMITY;

    /* collision rules: need a converging CPA with TCPA > 0 (parallel/diverging: none) */
    if (!both_rest && t->cpa_valid && t->tcpa_s > 0.0f) {
        if (t->cpa_m < c->danger_cpa_m * (in_dng ? hf : 1.0) &&
            t->tcpa_s < c->danger_tcpa_s + (in_dng ? c->hyst_tcpa_s : 0.0))
            return AIS_RISK_DANGER;
        if (t->cpa_m < c->warn_cpa_m * (in_wrn ? hf : 1.0) &&
            t->tcpa_s < c->warn_tcpa_s + (in_wrn ? c->hyst_tcpa_s : 0.0) && r < AIS_RISK_WARNING)
            r = AIS_RISK_WARNING;
    }
    return r;
}

static bool fresh(const bd_snapshot_t *s, nd_field_t f, nd_time_ms_t now)
{
    return bd_is_fresh(&s->f[f], f, now) && isfinite(s->f[f].v);
}

static double cur_cpa(const ais_target_t *t) { return t->cpa_valid ? t->cpa_m : t->range_m; }

void ais_step(ais_t *a, const bd_snapshot_t *snap, nd_time_ms_t now)
{
    if (!a || !snap) return;

    if (a->harbour && now >= a->harbour_until) { a->harbour = false; a->harbour_until = 0; }

    /* own ship: BEST_* (navcore puts EP there when GNSS is rejected) */
    int integrity = ND_INTEGRITY_UNKNOWN;
    if (snap->f[ND_F_INTEGRITY_STATE].t != 0 && isfinite(snap->f[ND_F_INTEGRITY_STATE].v))
        integrity = (int)(snap->f[ND_F_INTEGRITY_STATE].v + 0.5);
    a->cpa_on_ep = (integrity == ND_INTEGRITY_REJECTED || integrity == ND_INTEGRITY_LOST);
    bool own_ok = fresh(snap, ND_F_BEST_LAT, now) && fresh(snap, ND_F_BEST_LON, now) &&
                  integrity != ND_INTEGRITY_EP_INVALID;
    a->own_valid = own_ok;

    nd_pos_t own = { snap->f[ND_F_BEST_LAT].v, snap->f[ND_F_BEST_LON].v };
    nd_vec2_t own_v = {0.0, 0.0};
    bool have_v = false;
    step_ctx_t sc;
    sc.harbour = ais_harbour_mode(a, now);
    sc.own_at_rest = false;
    if (fresh(snap, ND_F_BEST_SOG, now)) {
        double sog = snap->f[ND_F_BEST_SOG].v;
        sc.own_at_rest = sog < a->cfg.rest_speed_mps;
        if (fresh(snap, ND_F_BEST_COG, now)) {
            own_v = nm_vec_from_polar(sog, snap->f[ND_F_BEST_COG].v);
            have_v = true;
        }
    }
    /* smooth the own velocity used for CPA (raw GNSS SOG/COG scatters) */
    if (!have_v) {
        a->own_v_valid = false;
    } else {
        if (!a->own_v_valid || a->cfg.own_v_tau_s <= 0.0 ||
            since(now, a->own_v_t) > a->cfg.own_v_gap_ms) {
            a->own_v_s = own_v;
        } else {
            double dt = (double)since(now, a->own_v_t) / 1000.0;
            double k = 1.0 - exp(-dt / a->cfg.own_v_tau_s);
            a->own_v_s.e += k * (own_v.e - a->own_v_s.e);
            a->own_v_s.n += k * (own_v.n - a->own_v_s.n);
        }
        a->own_v_valid = true;
        a->own_v_t = now;
        own_v = a->own_v_s;
    }
    nm_ltp_t ltp;
    if (own_ok) {
        if (!pos_ok(own.lat_deg, own.lon_deg)) own_ok = a->own_valid = false;
        else nm_ltp_init(&ltp, own);
    }

    for (uint16_t i = 0; i < a->cap; i++) {
        ais_target_t *t = &a->tgt[i];
        if (t->mmsi == 0) continue;

        /* F-AIS-2 timers */
        nd_time_ms_t age = since(now, t->has_pos ? t->t_pos : t->t_seen);
        uint32_t lost = lost_ms(a, t->cls);
        if (age > (nd_time_ms_t)lost * a->cfg.remove_factor) {
            if (t->risk != AIS_RISK_NONE) emit(a, t, t->risk, AIS_RISK_NONE, 0, now);
            memset(t, 0, sizeof *t);
            a->count--;
            continue;
        }
        t->lost = age > lost;

        /* geometry */
        if (own_ok && t->has_pos) {
            nd_pos_t tp = extrapolate(a, t, now);
            nd_vec2_t rel = nm_ltp_to_xy(&ltp, tp);
            double cpa, tcpa;
            t->range_m = (float)nm_distance_m(own, tp);
            t->bearing_rad = (float)nm_bearing_rad(own, tp);
            t->cpa_valid = false;
            t->cpa_m = t->tcpa_s = NAN;
            if (!t->lost && nm_cpa(rel, own_v, tgt_velocity(t), &cpa, &tcpa) == ND_OK &&
                isfinite(tcpa) && tcpa >= 0.0) {
                t->cpa_valid = true;
                t->cpa_m = (float)cpa;
                t->tcpa_s = (float)tcpa;
            }
        }

        /* risk level */
        ais_risk_t nr;
        bool pending = false;
        if (t->special != AIS_SPECIAL_NONE) nr = AIS_RISK_SART;
        else if (t->lost) nr = AIS_RISK_NONE;
        else if (own_ok && t->has_pos) {
            if (muted(a, t, &sc)) nr = AIS_RISK_NONE;
            else {
                nr = evaluate(a, t, &sc);
                /* minimum dwell: raise at once, lower only after the lower level held */
                if (nr < (ais_risk_t)t->risk) {
                    if (!t->lowering) {
                        t->lowering = true;
                        t->lower_since_ms = (uint32_t)now;
                        t->lower_max = (uint8_t)nr;
                    } else if (nr > (ais_risk_t)t->lower_max) {
                        t->lower_max = (uint8_t)nr;
                    }
                    if ((uint32_t)((uint32_t)now - t->lower_since_ms) >= a->cfg.min_dwell_ms)
                        nr = (ais_risk_t)t->lower_max;
                    else {
                        nr = (ais_risk_t)t->risk;
                        pending = true;
                    }
                }
            }
        }
        else nr = (ais_risk_t)t->risk;   /* own position unknown: hold */
        if (!pending) t->lowering = false;

        /* F-AIS-9 ack handling */
        int retrig = 0;
        if (t->silenced) {
            if (nr == AIS_RISK_NONE || nr > (ais_risk_t)t->acked_risk) {
                t->silenced = false;
            } else if (own_ok && t->has_pos) {
                bool shrink = isfinite(cur_cpa(t)) && isfinite(t->ack_cpa_m) &&
                              cur_cpa(t) <= (double)t->ack_cpa_m - a->cfg.ack_cpa_delta_m;
                bool halved = t->cpa_valid && isfinite(t->ack_tcpa_s) &&
                              t->tcpa_s <= a->cfg.ack_tcpa_ratio * (double)t->ack_tcpa_s;
                if (shrink || halved) { t->silenced = false; retrig = 1; }
            }
        }

        int old = t->risk;
        t->risk = (uint8_t)nr;
        if ((int)nr != old || retrig) emit(a, t, old, (int)nr, retrig, now);
    }
}

nd_err_t ais_ack(ais_t *a, uint32_t mmsi)
{
    if (!a || mmsi == 0) return ND_ERR_ARG;
    for (uint16_t i = 0; i < a->cap; i++) {
        ais_target_t *t = &a->tgt[i];
        if (t->mmsi != mmsi) continue;
        if (t->risk == AIS_RISK_NONE || t->special != AIS_SPECIAL_NONE) return ND_ERR_STATE;
        t->silenced = true;
        t->acked_risk = t->risk;
        t->ack_cpa_m = (float)cur_cpa(t);
        t->ack_tcpa_s = t->cpa_valid ? t->tcpa_s : NAN;
        return ND_OK;
    }
    return ND_ERR_NOT_FOUND;
}

/* ---- UI queries ------------------------------------------------------------------- */

size_t ais_count_within_nm(const ais_t *a, double nm)
{
    size_t n = 0;
    if (!a) return 0;
    for (uint16_t i = 0; i < a->cap; i++) {
        const ais_target_t *t = &a->tgt[i];
        if (t->mmsi != 0 && !t->lost && isfinite(t->range_m) && (double)t->range_m <= nm * ND_NM_TO_M) n++;
    }
    return n;
}

/** <0 if slot x sorts before slot y. */
static int cmp_range(const ais_target_t *x, const ais_target_t *y)
{
    bool fx = isfinite(x->range_m), fy = isfinite(y->range_m);
    if (fx != fy) return fx ? -1 : 1;
    if (!fx) return 0;
    return (x->range_m < y->range_m) ? -1 : (x->range_m > y->range_m) ? 1 : 0;
}

static int cmp_targets(ais_sort_t order, const ais_target_t *x, const ais_target_t *y)
{
    if (order == AIS_SORT_RISK) {
        if (x->risk != y->risk) return x->risk > y->risk ? -1 : 1;
        if (x->lost != y->lost) return x->lost ? 1 : -1;
        return cmp_range(x, y);
    }
    if (x->lost != y->lost) return x->lost ? 1 : -1;
    if (order == AIS_SORT_TCPA) {
        if (x->cpa_valid != y->cpa_valid) return x->cpa_valid ? -1 : 1;
        if (x->cpa_valid && x->tcpa_s != y->tcpa_s) return x->tcpa_s < y->tcpa_s ? -1 : 1;
    }
    return cmp_range(x, y);
}

size_t ais_sorted(const ais_t *a, ais_sort_t order, uint16_t *slots, size_t max)
{
    size_t n = 0;
    if (!a || !slots) return 0;
    for (uint16_t i = 0; i < a->cap; i++) {
        if (a->tgt[i].mmsi == 0) continue;
        /* stable insertion sort; if full, the last (worst) entry is dropped */
        size_t j = (n < max) ? n : max;
        if (max == 0) break;
        if (n < max) n++;
        else if (cmp_targets(order, &a->tgt[i], &a->tgt[slots[max - 1]]) >= 0) continue;
        else j = max - 1;
        while (j > 0 && cmp_targets(order, &a->tgt[i], &a->tgt[slots[j - 1]]) < 0) {
            slots[j] = slots[j - 1];
            j--;
        }
        slots[j] = i;
    }
    return n;
}
