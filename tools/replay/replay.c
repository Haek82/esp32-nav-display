/* T42a host replay: candump -> real firmware logic (n2k bus, boatdata, navcore, ais, engine,
 * monitor, alarm) -> JSON timeline. Mirrors main/app_nav.c (1 Hz loop) and main/app_events.c
 * (event -> alarm routing). Configuration comes from the settings defaults exactly like
 * main/app_cfg.c (those functions are copied here, they cannot be linked: ESP-IDF).
 *
 * usage: replay <in.candump> <truth.json> <out.json> [--g9] [--second-addr N]
 *   --g9  diagnostic: enable navcore G9 and feed it from the second GNSS (the target never does)
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ais.h"
#include "alm.h"
#include "bd.h"
#include "eng.h"
#include "mon.h"
#include "n2k_core.h"
#include "nc.h"
#include "nd_port_host.h"
#include "nm_geo.h"
#include "set.h"

#define T_OFFSET_MS 1000u   /* boot offset: nd_time_ms_t 0 means "never set" */

static n2k_core_t   s_core;
static nc_t         s_nc;
static ais_t        s_ais;
static eng_state_t  s_eng;
static mon_t        s_mon;
static ais_target_t s_tbl[AIS_MAX_TARGETS];
static bd_snapshot_t s_snap;

static FILE *s_out;
static int   s_first_ev = 1;
static int   s_g9 = 0;
static unsigned s_second_addr = 24;

/* ---- truth ---------------------------------------------------------------- */
static double *s_tlat, *s_tlon;
static int     s_tn;

static int load_array(const char *buf, const char *key, double **out)
{
    const char *tr = strstr(buf, "\"track\"");
    if (!tr) return 0;
    char k[32];
    snprintf(k, sizeof k, "\"%s\":[", key);
    const char *p = strstr(tr, k);
    if (!p) return 0;
    p += strlen(k);
    int cap = 4096, n = 0;
    double *a = malloc(cap * sizeof *a);
    while (*p && *p != ']') {
        char *e;
        if (n >= cap) { cap *= 2; a = realloc(a, cap * sizeof *a); }
        a[n++] = strtod(p, &e);
        p = e;
        while (*p == ',' || *p == ' ') p++;
    }
    *out = a;
    return n;
}

static int load_truth(const char *path, double *epoch)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc(sz + 1);
    if (fread(buf, 1, sz, f) != (size_t)sz) { fclose(f); return -1; }
    buf[sz] = 0;
    fclose(f);
    const char *e = strstr(buf, "\"start_epoch_s\":");
    if (!e) return -1;
    *epoch = strtod(e + 16, NULL);
    int n1 = load_array(buf, "lat", &s_tlat);
    int n2 = load_array(buf, "lon", &s_tlon);
    s_tn = n1 < n2 ? n1 : n2;
    free(buf);
    return s_tn > 0 ? 0 : -1;
}

/* ---- JSON helpers ----------------------------------------------------------- */
static double t_s(nd_time_ms_t now) { return ((double)now - T_OFFSET_MS) / 1000.0; }

static void ev_begin(const char *type, nd_time_ms_t now)
{
    fprintf(s_out, "%s{\"t\":%.3f,\"type\":\"%s\"", s_first_ev ? "" : ",\n", t_s(now), type);
    s_first_ev = 0;
}
static void ev_end(void) { fputs("}", s_out); }

static const char *risk_name(int r)
{
    switch (r) {
    case AIS_RISK_NONE: return "none";
    case AIS_RISK_WARNING: return "warning";
    case AIS_RISK_PROXIMITY: return "proximity";
    case AIS_RISK_DANGER: return "danger";
    case AIS_RISK_SART: return "sart";
    default: return "?";
    }
}

/* ---- alarm events (alm callback) --------------------------------------------- */
static void alm_event(const nd_event_t *ev, void *ctx)
{
    (void)ctx;
    const char *act = ev->type == ND_EV_ALARM_RAISED ? "raise" :
                      ev->type == ND_EV_ALARM_CLEARED ? "clear" : "ack";
    ev_begin("alarm", ev->time);
    fprintf(s_out, ",\"action\":\"%s\",\"id\":\"%s\",\"key\":%u,\"prio\":%d",
            act, alm_id_name((nd_alarm_id_t)ev->a), (unsigned)ev->u, (int)ev->b);
    ev_end();
}

/* ---- logic events: queue like the target, route after the step ---------------- */
#define QN 256
static nd_event_t s_q[QN];
static int s_qh, s_qt;
static void sink(const nd_event_t *ev, void *ctx)
{
    (void)ctx;
    int nx = (s_qt + 1) % QN;
    if (nx == s_qh) return;
    s_q[s_qt] = *ev;
    s_qt = nx;
}

static bool ep_mode(nd_integrity_t s)
{
    return s == ND_INTEGRITY_REJECTED || s == ND_INTEGRITY_LOST || s == ND_INTEGRITY_EP_INVALID;
}

/* copy of main/app_events.c route_integrity() */
static void route_integrity(const nd_event_t *ev)
{
    nd_integrity_t s = (nd_integrity_t)ev->b;
    nd_time_ms_t now = ev->time;
    char txt[96];
    if (s == ND_INTEGRITY_REJECTED) {
        nd_pos_t ep; double r = NAN;
        nc_get_ep(&s_nc, &ep, &r);
        snprintf(txt, sizeof txt, "GNSS rejected. Using EP (+-%.2f NM)", r / 1852.0);
        alm_raise(ND_ALARM_GNSS_REJECTED, 0, ALM_PRIO_HIGH, txt, now);
    } else {
        alm_clear(ND_ALARM_GNSS_REJECTED, 0, now);
    }
    if (s == ND_INTEGRITY_LOST) alm_raise(ND_ALARM_GNSS_LOST, 0, ALM_PRIO_HIGH, "GNSS lost. Using EP", now);
    else alm_clear(ND_ALARM_GNSS_LOST, 0, now);
    if (s == ND_INTEGRITY_SUSPECT) alm_raise(ND_ALARM_GNSS_SUSPECT, 0, ALM_PRIO_MEDIUM, "GNSS position suspect", now);
    else alm_clear(ND_ALARM_GNSS_SUSPECT, 0, now);
    if (s == ND_INTEGRITY_EP_INVALID)
        alm_raise(ND_ALARM_DR_NOT_POSSIBLE, 0, ALM_PRIO_HIGH, "DR not possible: no heading. Enter a manual fix", now);
    else alm_clear(ND_ALARM_DR_NOT_POSSIBLE, 0, now);
}

/* copy of main/app_events.c route_ais() */
static void route_ais(const nd_event_t *ev)
{
    uint32_t mmsi = ev->u;
    ais_risk_t lvl = (ais_risk_t)ev->b;
    nd_time_ms_t now = ev->time;
    const ais_target_t *t = ais_find(&s_ais, mmsi);
    const char *name = (t && t->name[0]) ? t->name : NULL;
    char txt[96];
    if (ev->c == 1 && lvl != AIS_RISK_NONE) {
        snprintf(txt, sizeof txt, "%s CPA %.2f NM in %.0f min", name ? name : "AIS target", ev->f / 1852.0, ev->g / 60.0);
        alm_reraise(lvl == AIS_RISK_PROXIMITY ? ND_ALARM_AIS_PROXIMITY : ND_ALARM_AIS_DANGER, mmsi, txt, now);
        return;
    }
    switch (lvl) {
    case AIS_RISK_DANGER:
    case AIS_RISK_WARNING:
        snprintf(txt, sizeof txt, "%s CPA %.2f NM in %.0f min", name ? name : "AIS target", ev->f / 1852.0, ev->g / 60.0);
        alm_raise(ND_ALARM_AIS_DANGER, mmsi, lvl == AIS_RISK_DANGER ? ALM_PRIO_HIGH : ALM_PRIO_MEDIUM, txt, now);
        alm_clear(ND_ALARM_AIS_PROXIMITY, mmsi, now);
        break;
    case AIS_RISK_PROXIMITY:
        snprintf(txt, sizeof txt, "%s within proximity range", name ? name : "AIS target");
        alm_raise(ND_ALARM_AIS_PROXIMITY, mmsi, ALM_PRIO_HIGH, txt, now);
        alm_clear(ND_ALARM_AIS_DANGER, mmsi, now);
        break;
    case AIS_RISK_SART:
        break;
    default:
        alm_clear(ND_ALARM_AIS_DANGER, mmsi, now);
        alm_clear(ND_ALARM_AIS_PROXIMITY, mmsi, now);
        break;
    }
}

static const char *fnum(double v, char *b)
{
    if (isnan(v) || isinf(v)) return "null";
    snprintf(b, 32, "%.1f", v);
    return b;
}

static void route(const nd_event_t *ev)
{
    char nb1[32], nb2[32];
    nd_time_ms_t now = ev->time;
    char txt[96];
    switch (ev->type) {
    case ND_EV_INTEGRITY_CHANGED:
        ev_begin("integrity", now);
        fprintf(s_out, ",\"from\":\"%s\",\"to\":\"%s\",\"bits\":%u", nc_state_name((nd_integrity_t)ev->a),
                nc_state_name((nd_integrity_t)ev->b), (unsigned)ev->c);
        ev_end();
        route_integrity(ev);
        break;
    case ND_EV_HEADING_LOST:
        ev_begin("heading_lost", now); ev_end();
        alm_raise(ND_ALARM_HEADING_LOST, 0, ep_mode(nc_state(&s_nc)) ? ALM_PRIO_HIGH : ALM_PRIO_MEDIUM,
                  "Heading lost (Orca Core 2)", now);
        break;
    case ND_EV_HEADING_RESTORED:
        ev_begin("heading_restored", now); ev_end();
        alm_clear(ND_ALARM_HEADING_LOST, 0, now);
        break;
    case ND_EV_LOG_FAILED:
        ev_begin("log_failed", now); ev_end();
        alm_raise(ND_ALARM_DATA_MISSING, ND_F_STW, ALM_PRIO_LOW, "Speed log failed? Using GNSS-derived water speed", now);
        break;
    case ND_EV_AIS_RISK_CHANGED:
        ev_begin("ais_risk", now);
        fprintf(s_out, ",\"mmsi\":%u,\"from\":\"%s\",\"to\":\"%s\",\"retrigger\":%d,\"cpa_m\":%s,\"tcpa_s\":%s",
                (unsigned)ev->u, risk_name(ev->a), risk_name(ev->b), (int)ev->c, fnum(ev->f, nb1), fnum(ev->g, nb2));
        ev_end();
        route_ais(ev);
        break;
    case ND_EV_AIS_SART:
        ev_begin("ais_sart", now); fprintf(s_out, ",\"mmsi\":%u", (unsigned)ev->u); ev_end();
        snprintf(txt, sizeof txt, "AIS-SART / MOB / EPIRB %09lu", (unsigned long)ev->u);
        alm_raise(ND_ALARM_AIS_SART, ev->u, ALM_PRIO_HIGH, txt, now);
        break;
    case ND_EV_SERVICE_DUE: alm_raise(ND_ALARM_SERVICE_DUE, 0, ALM_PRIO_LOW, "Engine service due", now); break;
    case ND_EV_SERVICE_DONE: alm_clear(ND_ALARM_SERVICE_DUE, 0, now); break;
    case ND_EV_N2K_DEVICE_GONE:
        if (ev->b >= 0) {
            snprintf(txt, sizeof txt, "N2K device %ld not heard", (long)ev->a);
            alm_raise(ND_ALARM_N2K_DEVICE_MISSING, (uint32_t)ev->a, ev->c ? ALM_PRIO_HIGH : ALM_PRIO_LOW, txt, now);
        }
        break;
    case ND_EV_N2K_DEVICE_NEW: alm_clear(ND_ALARM_N2K_DEVICE_MISSING, (uint32_t)ev->a, now); break;
    default: break;
    }
}

static void drain(void)
{
    while (s_qh != s_qt) {
        nd_event_t ev = s_q[s_qh];
        s_qh = (s_qh + 1) % QN;
        route(&ev);
    }
}

/* ---- config: copies of main/app_cfg.c (settings defaults) -------------------- */
#define SF(id) set_get_f(SET_##id)
#define SI(id) set_get_i(SET_##id)
#define SB(id) set_get_b(SET_##id)
static uint32_t s_to_ms(double s) { return (s <= 0.0) ? 0u : (uint32_t)(s * 1000.0 + 0.5); }

static void cfg_navcore(nc_config_t *c)
{
    nc_config_defaults(c);
    c->g1_susp_s = SF(G1_SUSP_S);   c->g1_rej_s = SF(G1_REJ_S);
    c->g2_sats_susp = (int)SI(G2_SATS_SUSP);
    c->g2_sats_rej  = (int)SI(G2_SATS_REJ);
    c->g2_hdop_susp = SF(G2_HDOP_SUSP);
    c->g3_susp_m = SF(G3_SUSP_M);   c->g3_susp_k = SF(G3_SUSP_K);
    c->g3_rej_m  = SF(G3_REJ_M);    c->g3_rej_k  = SF(G3_REJ_K);
    c->g3_rej_s  = SF(G3_REJ_S);
    c->g4_susp_ms = SF(G4_SUSP);    c->g4_rej_ms = SF(G4_REJ);
    c->g5_susp_ms = SF(G5_SUSP);    c->g5_rej_ms = SF(G5_REJ);  c->g5_time_s = SF(G5_TIME_S);
    c->g6_susp_rad = SF(G6_SUSP);   c->g6_time_s = SF(G6_TIME_S); c->g6_stw_min = SF(G6_STW_MIN);
    c->g7_susp_s = SF(G7_SUSP_S);   c->g7_rej_s = SF(G7_REJ_S);
    c->g8_susp_m = SF(G8_SUSP_M);   c->g8_rej_m = SF(G8_REJ_M);
    c->g9_susp_m = SF(G9_SUSP_M);   c->g9_rej_m = SF(G9_REJ_M);
    c->g10_span_db = SF(G10_SPAN_DB); c->g10_snr_min = SF(G10_SNR_MIN);
    c->g11_susp_s = SF(G11_SUSP_S); c->g11_rej_s = SF(G11_REJ_S); c->g11_stw_min = SF(G11_STW_MIN);
    c->startup_s = SF(INT_STARTUP_S);
    c->clear_s   = SF(INT_CLEAR_S);
    c->rec_s     = SF(INT_REC_S);
    c->rec_hdop  = SF(INT_REC_HDOP);
    c->r_fix_m        = SF(EP_R_FIX);
    c->r_fix_manual_m = SF(EP_R_FIX_MANUAL);
    c->ep_a           = SF(EP_A);
    c->ep_b_ms        = SF(EP_B);
    c->leeway_k       = SF(BOAT_LEEWAY_K);
    c->use_current    = SB(BOAT_EP_CURRENT);
    c->cur_tau_s   = SF(CUR_TAU_S);
    c->cur_stw_min = SF(CUR_STW_MIN);
    c->cur_rot_max = SF(CUR_ROT_MAX);
    c->cur_warm_s  = SF(CUR_WARM_S);
    c->logf_stw = SF(LOGF_STW);  c->logf_sog = SF(LOGF_SOG);  c->logf_time_s = SF(LOGF_TIME_S);
    c->hdg_hold_s = SF(HDG_HOLD_S);
    c->hdg_lost_k = SF(HDG_LOST_K);
    c->heading_is_gnss_based = SB(BOAT_HDG_GNSS);
    c->dev_enable = SB(BOAT_DEV_ENABLE);
    for (int i = 0; i < 8; i++) c->dev_rad[i] = set_get_f((set_id_t)(SET_BOAT_DEV0 + i));
    c->drleg_s = SF(DRLEG_S);
    c->true_wind_source = (SI(BOAT_TW_SOURCE) == SET_TW_ORCA) ? NC_TW_EXT : NC_TW_OWN;
    c->wind_heel_correct = SB(BOAT_WIND_HEEL);
    c->draft_m       = SF(BOAT_DRAFT);
    c->xdcr_depth_m  = SF(BOAT_XDCR_DEPTH);
    c->keel_offset_m = SF(BOAT_KEEL_OFFSET);
    if (s_g9) c->has_second_gnss = true;   /* diagnostic only; the target leaves it false */
}

static void cfg_ais(ais_config_t *c)
{
    ais_config_default(c);
    c->danger_cpa_m  = SF(AIS_DNG_CPA);   c->danger_tcpa_s = SF(AIS_DNG_TCPA);
    c->warn_cpa_m    = SF(AIS_WRN_CPA);   c->warn_tcpa_s   = SF(AIS_WRN_TCPA);
    c->prox_range_m  = SF(AIS_PRX_RANGE);
    c->rest_speed_mps = SF(AIS_REST_SOG);
    c->harbour_ms    = s_to_ms(SF(AIS_HARBOUR_S));
    c->ack_cpa_delta_m = SF(AIS_ACK_CPA);
    c->ack_tcpa_ratio  = SF(AIS_ACK_TCPA_K);
    c->lost_a_ms    = s_to_ms(SF(AIS_LOST_A_S));
    c->lost_b_ms    = s_to_ms(SF(AIS_LOST_B_S));
    c->lost_aton_ms = s_to_ms(SF(AIS_LOST_ATON_S));
    c->remove_factor = (uint32_t)(SF(AIS_REMOVE_K) + 0.5);
    if (c->remove_factor < 1) c->remove_factor = 1;
    c->jump_speed_mps = SF(AIS_POSQ_SPEED);
    c->jump_dist_m    = SF(AIS_POSQ_JUMP);
    c->pos_consistent_reports = (uint8_t)SI(AIS_POSQ_N);
}

static void cfg_monitor(mon_config_t *c)
{
    mon_config_default(c);
    c->shallow_en = SB(ALM_DEPTH_EN);  c->shallow_m = SF(DEPTH_SHALLOW);  c->depth_hyst_m = SF(DEPTH_HYST);
    c->deep_en = SB(ALM_DEEP_EN);      c->deep_m = SF(DEPTH_DEEP);
    c->soc_en = SB(ALM_SOC_EN);        c->soc_low = SF(BAT_SOC_LOW);
    c->vlow_en = SB(ALM_VLOW_EN);      c->v_low = SF(BAT_V_LOW);
    c->vhigh_en = SB(ALM_VHIGH_EN);    c->v_high = SF(BAT_V_HIGH);
    c->starter_en = SB(ALM_STARTER_EN); c->starter_v_low = SF(STARTER_V_LOW);
    c->vicerr_en = SB(ALM_VICERR_EN);  c->n2k_en = SB(ALM_N2K_EN);
    c->n2k_silent_s = SF(ALM_N2K_SILENT_S);
    c->data_en = SB(ALM_DATA_EN);
}

static void alarm_enables(nd_time_ms_t now)
{
    const bool ais = SB(AIS_ENABLE);
    alm_set_enabled(ND_ALARM_AIS_DANGER, ais, now);
    alm_set_enabled(ND_ALARM_AIS_PROXIMITY, ais, now);
    const bool rej = SB(ALM_GNSS_REJ_EN);
    alm_set_enabled(ND_ALARM_GNSS_REJECTED, rej, now);
    alm_set_enabled(ND_ALARM_GNSS_LOST, rej, now);
    alm_set_enabled(ND_ALARM_GNSS_SUSPECT, SB(ALM_GNSS_SUSP_EN), now);
    alm_set_enabled(ND_ALARM_SHALLOW_WATER, SB(ALM_DEPTH_EN), now);
    alm_set_enabled(ND_ALARM_DEEP_WATER, SB(ALM_DEEP_EN), now);
    alm_set_enabled(ND_ALARM_BATT_SOC_LOW, SB(ALM_SOC_EN), now);
    alm_set_enabled(ND_ALARM_BATT_VOLT_LOW, SB(ALM_VLOW_EN), now);
    alm_set_enabled(ND_ALARM_BATT_VOLT_HIGH, SB(ALM_VHIGH_EN), now);
    alm_set_enabled(ND_ALARM_STARTER_BATT_LOW, SB(ALM_STARTER_EN), now);
    alm_set_enabled(ND_ALARM_VICTRON_ERROR, SB(ALM_VICERR_EN), now);
    alm_set_enabled(ND_ALARM_SERVICE_DUE, SB(ALM_SERVICE_EN), now);
    alm_set_enabled(ND_ALARM_N2K_BUS_SILENT, SB(ALM_N2K_EN), now);
    alm_set_enabled(ND_ALARM_DATA_MISSING, SB(ALM_DATA_EN), now);
}

/* ---- AIS callback ----------------------------------------------------------------- */
static void on_ais_msg(const n2k_decoded_t *d, nd_src_t src, nd_time_ms_t now, void *ctx)
{
    (void)src; (void)ctx;
    ais_on_message(&s_ais, d, now);
}

/* ---- per-second state ---------------------------------------------------------------- */
static char  *s_states;      /* one char per second: state digit */
static unsigned *s_bits;
static int    s_states_cap;
static int    s_sec;         /* scenario seconds stepped */
static bool   s_sus_prev[AIS_MAX_TARGETS];
static int    s_samples_first = 1;
static FILE  *s_trace;       /* --trace csv (diagnostics) */
static uint32_t s_trace_mmsi;
static FILE  *s_smp;         /* samples temp buffer */
static double s_epoch;

static double dist_truth(double lat, double lon, int ti)
{
    if (ti < 0 || ti >= s_tn || isnan(lat) || isnan(lon)) return NAN;
    nd_pos_t a = { lat, lon }, b = { s_tlat[ti], s_tlon[ti] };
    return nm_distance_m(a, b);
}

static void jnum(FILE *f, const char *k, double v)
{
    if (isnan(v) || isinf(v)) fprintf(f, ",\"%s\":null", k);
    else fprintf(f, ",\"%s\":%.3f", k, v);
}

static void nav_step(nd_time_ms_t now)
{
    bd_snapshot(&s_snap);
    nc_step(&s_nc, &s_snap, now);
    bd_snapshot(&s_snap);
    ais_step(&s_ais, &s_snap, now);
    nc_clock_src_t csrc = NC_CLK_NONE;
    nd_utc_ms_t utc = nc_utc_now(&s_nc, now, &csrc);
    if (utc > 0) eng_set_utc(&s_eng, utc);
    eng_step(&s_eng, &s_snap, now);
    bd_snapshot(&s_snap);
    {   /* app_monitor_step: n2k_activity() */
        nd_time_ms_t newest = 0;
        for (int f = 0; f < ND_F_COUNT; f++) {
            const nd_value_t *v = &s_snap.f[f];
            if (v->t != 0 && ND_SRC_IS_N2K(v->src) && v->t > newest) newest = v->t;
        }
        mon_step(&s_mon, &s_snap, (uint32_t)newest, now);
    }
    nd_integrity_t integ = nc_state(&s_nc);
    drain();

    int sec = (int)((now - T_OFFSET_MS) / 1000);
    if (sec >= 0 && sec < s_states_cap) {
        s_states[sec] = (char)('0' + integ);
        s_bits[sec] = nc_check_bits(&s_nc);
    }
    s_sec = sec + 1;

    /* AIS position-suspect changes */
    for (uint16_t i = 0; i < s_ais.cap; i++) {
        const ais_target_t *t = ais_target_at(&s_ais, i);
        bool sus = t ? t->pos_suspect : false;
        if (sus != s_sus_prev[i]) {
            ev_begin("ais_pos_suspect", now);
            fprintf(s_out, ",\"mmsi\":%u,\"suspect\":%s", (unsigned)(t ? t->mmsi : 0), sus ? "true" : "false");
            ev_end();
            s_sus_prev[i] = sus;
        }
    }

    if (s_trace) {
        nd_value_t sg, cg, bl;
        bool a = bd_get(ND_F_BEST_SOG, &sg), b = bd_get(ND_F_BEST_COG, &cg), c = bd_get(ND_F_BEST_LAT, &bl);
        const ais_target_t *t = s_trace_mmsi ? ais_find(&s_ais, s_trace_mmsi) : NULL;
        fprintf(s_trace, "%d,%s,%u,%.3f,%.3f,%.6f,%d", sec, nc_state_name(integ), (unsigned)nc_check_bits(&s_nc),
                a ? sg.v : NAN, b ? cg.v : NAN, c ? bl.v : NAN, ais_own_valid(&s_ais));
        {
            nd_value_t a1, a2, a3;
            bool g1 = bd_get(ND_F_GNSS_SNR_MIN, &a1), g2 = bd_get(ND_F_GNSS_SNR_MAX, &a2), g3 = bd_get(ND_F_GNSS_SATS_VIEW, &a3);
            fprintf(s_trace, ",snr[%.1f %.1f] view %.0f age %.1f", g1 ? a1.v : NAN, g2 ? a2.v : NAN, g3 ? a3.v : NAN,
                    g1 ? ((double)now - (double)a1.t) / 1000.0 : NAN);
        }
        if (t) fprintf(s_trace, ",%d,%.0f,%.0f,%.0f,%d,%d", t->risk, t->range_m, t->cpa_m, t->tcpa_s, t->cpa_valid, t->pos_suspect);
        fputc(10, s_trace);
    }
    if (sec % 10 == 0) {
        nc_status_t st;
        nc_get_status(&s_nc, &st);
        double bl = NAN, bo = NAN;
        nd_value_t v;
        if (bd_get(ND_F_BEST_LAT, &v)) bl = v.v;
        if (bd_get(ND_F_BEST_LON, &v)) bo = v.v;
        double ep_err = st.ep_valid ? dist_truth(st.ep.lat_deg, st.ep.lon_deg, sec) : NAN;
        double best_err = dist_truth(bl, bo, sec);
        fprintf(s_smp, "%s{\"t\":%d,\"state\":\"%s\",\"ep_valid\":%s,\"flags\":%u,\"bits\":%u,\"clk\":%d",
                s_samples_first ? "" : ",\n", sec, nc_state_name(integ), st.ep_valid ? "true" : "false",
                (unsigned)st.flags, (unsigned)st.bits, (int)csrc);
        s_samples_first = 0;
        {
            nd_value_t e1, e2, e3;
            bool fv = bd_get(ND_F_EP_LAT, &e1) && bd_get(ND_F_EP_LON, &e2) && bd_get(ND_F_EP_RADIUS, &e3) &&
                      bd_is_fresh(&e1, ND_F_EP_LAT, now) && bd_is_fresh(&e2, ND_F_EP_LON, now) &&
                      bd_is_fresh(&e3, ND_F_EP_RADIUS, now) && isfinite(e1.v) && isfinite(e3.v);
            fprintf(s_smp, ",\"ep_fields_valid\":%s", fv ? "true" : "false");
        }
        jnum(s_smp, "ep_err_m", ep_err);
        jnum(s_smp, "best_err_m", best_err);
        jnum(s_smp, "r_m", st.ep_valid ? st.r_m : NAN);
        jnum(s_smp, "utc_err_s", utc > 0 ? ((double)utc / 1000.0 - (s_epoch + sec)) : NAN);
        fputs("}", s_smp);
    }
}

/* ---- candump ------------------------------------------------------------------------------ */
static int parse_line(const char *l, double *ts, uint32_t *id, uint8_t *d, uint8_t *dlc)
{
    char *e;
    if (*l != '(') return 0;
    *ts = strtod(l + 1, &e);
    const char *p = strchr(e, ')');
    if (!p) return 0;
    p = strchr(p, ' ');
    if (!p) return 0;
    p = strchr(p + 1, ' ');   /* skip interface */
    if (!p) return 0;
    *id = (uint32_t)strtoul(p + 1, &e, 16);
    if (*e != '#') return 0;
    e++;
    int n = 0;
    while (e[0] && e[1] && e[0] != '\n' && e[0] != '\r' && n < 8) {
        char h[3] = { e[0], e[1], 0 };
        d[n++] = (uint8_t)strtoul(h, NULL, 16);
        e += 2;
    }
    *dlc = (uint8_t)n;
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: replay in.candump truth.json out.json [--g9] [--second-addr N]\n"); return 2; }
    for (int i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "--g9")) s_g9 = 1;
        else if (!strcmp(argv[i], "--trace") && i + 1 < argc) s_trace = fopen(argv[++i], "w");
        else if (!strcmp(argv[i], "--trace-mmsi") && i + 1 < argc) s_trace_mmsi = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--second-addr") && i + 1 < argc) s_second_addr = (unsigned)atoi(argv[++i]);
    }
    if (load_truth(argv[2], &s_epoch) != 0) { fprintf(stderr, "cannot read truth %s\n", argv[2]); return 2; }
    FILE *in = fopen(argv[1], "rb");
    s_out = fopen(argv[3], "wb");
    { char sp[1024]; snprintf(sp, sizeof sp, "%s.smp", argv[3]); s_smp = fopen(sp, "w+b"); }
    if (!in || !s_out || !s_smp) { fprintf(stderr, "cannot open files\n"); return 2; }

    s_states_cap = s_tn + 600;
    s_states = malloc(s_states_cap);
    s_bits = calloc(s_states_cap, sizeof *s_bits);
    memset(s_states, '-', s_states_cap);

    nd_time_ms_t now0 = T_OFFSET_MS;
    nd_port_host_set_now(now0);
    set_init();
    set_put_f(SET_BOAT_DRAFT, 1.9);   /* a configured boat: otherwise the monitor shows its "set draft" hint */
    bd_init();

    nc_config_t ncc; cfg_navcore(&ncc);
    nc_init(&s_nc, &ncc, sink, NULL);
    ais_config_t aic; cfg_ais(&aic);
    ais_init(&s_ais, s_tbl, AIS_MAX_TARGETS, &aic, sink, NULL);
    eng_config_t ec; eng_persist_t ep;
    eng_config_default(&ec);
    memset(&ep, 0, sizeof ep);
    ec.service_interval_h = SF(ENG_SVC_HOURS);
    ec.service_interval_months = (uint32_t)SI(ENG_SVC_MONTHS);
    ec.hour_meter_offset_h = SF(ENG_HOUR_OFFSET);
    eng_init(&s_eng, &ec, &ep, sink, NULL);
    alm_callbacks_t cb = { .ctx = NULL, .event = alm_event };

    fprintf(s_out, "{\"replay\":1,\"g9\":%d,\"events\":[\n", s_g9);
    alm_init(&cb);
    alarm_enables(now0);
    mon_config_t mc; cfg_monitor(&mc);
    mon_init(&s_mon, &mc);

    n2k_core_config_t nc2;
    n2k_core_config_default(&nc2);
    nc2.node.listen_only = true;
    nc2.sink = sink;
    nc2.ais_fn = on_ais_msg;
    n2k_core_init(&s_core, &nc2);

    static char line[512];
    nd_time_ms_t next_tick = now0 + 100;   /* 100 ms ticks, nav step every 10th */
    unsigned tick_n = 0;
    nd_time_ms_t last = now0;
    long nframes = 0;
    while (fgets(line, sizeof line, in)) {
        double ts; uint32_t id; uint8_t d[8], dlc;
        if (!parse_line(line, &ts, &id, d, &dlc)) continue;
        double ms = (ts - s_epoch) * 1000.0 + T_OFFSET_MS;
        nd_time_ms_t now = ms < 0 ? 0 : (nd_time_ms_t)(ms + 0.5);
        if (now < last) now = last;   /* per-stream jitter: never go back */
        while (next_tick <= now) {
            nd_port_host_set_now(next_tick);
            n2k_core_tick(&s_core, next_tick);
            tick_n++;
            if (tick_n % 10 == 0) {
                alm_tick(next_tick);
                nav_step(next_tick);
            }
            next_tick += 100;
        }
        last = now;
        nd_port_host_set_now(now);
        n2k_core_on_frame(&s_core, id, d, dlc, now);
        nframes++;
        if (s_g9 && dlc == 8 && ((id >> 8) & 0x1FFFF) == 129025u && (id & 0xFF) == s_second_addr) {
            int32_t la, lo;
            memcpy(&la, d, 4); memcpy(&lo, d + 4, 4);
            if (la != INT32_MAX && lo != INT32_MAX) {
                nd_pos_t p = { la * 1e-7, lo * 1e-7 };
                nc_second_gnss(&s_nc, p, now);
            }
        }
    }
    fputs("\n],\n\"samples\":[\n", s_out);
    rewind(s_smp);
    char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, s_smp)) > 0) fwrite(buf, 1, n, s_out);
    fprintf(s_out, "\n],\n\"frames\":%ld,\"steps\":%d,\"states\":\"", nframes, s_sec);
    for (int i = 0; i < s_sec && i < s_states_cap; i++) fputc(s_states[i], s_out);
    fputs("\",\"bits\":[", s_out);
    for (int i = 0; i < s_sec && i < s_states_cap; i++) fprintf(s_out, "%s%u", i ? "," : "", s_bits[i]);
    fprintf(s_out, "],\"decode_errors\":%u}\n", (unsigned)s_core.decode_errors);
    fclose(s_out); fclose(s_smp); { char sp[1024]; snprintf(sp, sizeof sp, "%s.smp", argv[3]); remove(sp); }
    return 0;
}
