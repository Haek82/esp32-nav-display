/* Settings -> component configuration (T40b).
 *
 * Settings are SI (m, m/s, rad, s, V, fractions); navcore, AIS and the monitor are SI too.
 * Conversions are only: seconds -> ms (AIS), float -> int (counts, factors) and the
 * enum -> enum maps. Fields without a setting keep the component default (see README).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "nvs.h"

#include "app.h"
#include "app_cfg.h"
#include "brd.h"
#include "set.h"

static const char *TAG = "app_cfg";

#define SF(id) set_get_f(SET_##id)
#define SI(id) set_get_i(SET_##id)
#define SB(id) set_get_b(SET_##id)

static uint32_t s_to_ms(double s)
{
    return (s <= 0.0) ? 0u : (uint32_t)(s * 1000.0 + 0.5);
}

/* ---- navcore --------------------------------------------------------------- */

void app_cfg_navcore(nc_config_t *c)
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
    c->g9_susp_m = SF(G9_SUSP_M);   c->g9_rej_m = SF(G9_REJ_M);   /* has_second_gnss stays false */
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
    c->leeway_k       = SF(BOAT_LEEWAY_K);     /* rad*kn^2/rad: same definition on both sides */
    c->use_current    = SB(BOAT_EP_CURRENT);

    c->cur_tau_s   = SF(CUR_TAU_S);
    c->cur_stw_min = SF(CUR_STW_MIN);
    c->cur_rot_max = SF(CUR_ROT_MAX);          /* rad/s on both sides */
    c->cur_warm_s  = SF(CUR_WARM_S);

    c->logf_stw = SF(LOGF_STW);  c->logf_sog = SF(LOGF_SOG);  c->logf_time_s = SF(LOGF_TIME_S);

    c->hdg_hold_s = SF(HDG_HOLD_S);
    c->hdg_lost_k = SF(HDG_LOST_K);
    c->heading_is_gnss_based = SB(BOAT_HDG_GNSS);
    c->dev_enable = SB(BOAT_DEV_ENABLE);
    for (int i = 0; i < 8; i++) {
        c->dev_rad[i] = set_get_f((set_id_t)(SET_BOAT_DEV0 + i));
    }

    c->drleg_s = SF(DRLEG_S);

    c->true_wind_source = (SI(BOAT_TW_SOURCE) == SET_TW_ORCA) ? NC_TW_EXT : NC_TW_OWN;
    c->wind_heel_correct = SB(BOAT_WIND_HEEL);

    c->draft_m       = SF(BOAT_DRAFT);
    c->xdcr_depth_m  = SF(BOAT_XDCR_DEPTH);
    c->keel_offset_m = SF(BOAT_KEEL_OFFSET);
}

/* ---- AIS --------------------------------------------------------------------- */

void app_cfg_ais(ais_config_t *c)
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

/* ---- Engine ------------------------------------------------------------------ */

#define ENG_NVS_NS   "nav_eng"
#define ENG_NVS_KEY  "persist"
#define ENG_BLOB_MAGIC 0x45473031u   /* "EG01" */

typedef struct {
    uint32_t      magic;
    uint32_t      size;           /* sizeof(eng_persist_t), guards against struct changes */
    eng_persist_t p;
} eng_blob_t;

static void eng_config_from_settings(eng_config_t *c)
{
    eng_config_default(c);
    c->service_interval_h      = SF(ENG_SVC_HOURS);
    c->service_interval_months = (uint32_t)SI(ENG_SVC_MONTHS);
    c->hour_meter_offset_h     = SF(ENG_HOUR_OFFSET);
}

void app_cfg_engine(eng_config_t *c, eng_persist_t *saved)
{
    eng_config_from_settings(c);
    *saved = (eng_persist_t){0};

    bool have = false;
    nvs_handle_t h;
    if (nvs_open(ENG_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        eng_blob_t b;
        size_t len = sizeof b;
        if (nvs_get_blob(h, ENG_NVS_KEY, &b, &len) == ESP_OK && len == sizeof b &&
            b.magic == ENG_BLOB_MAGIC && b.size == sizeof(eng_persist_t)) {
            *saved = b.p;
            have = true;
        }
        nvs_close(h);
    }
    if (!have) {
        /* No counters yet: only the last-service marker can come from the settings. */
        saved->last_service_total_s = SF(ENG_SVC_LAST_H) * 3600.0;
        saved->last_service_utc_ms  = (nd_utc_ms_t)(SF(ENG_SVC_LAST_UTC) * 1000.0);
    }
    ESP_LOGI(TAG, "engine counters %s: total %.1f h", have ? "restored" : "not found",
             saved->total_s / 3600.0);
}

void app_cfg_save_engine(const eng_persist_t *p)
{
    eng_blob_t b = { .magic = ENG_BLOB_MAGIC, .size = sizeof(eng_persist_t), .p = *p };
    nvs_handle_t h;
    esp_err_t e = nvs_open(ENG_NVS_NS, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_set_blob(h, ENG_NVS_KEY, &b, sizeof b);
        if (e == ESP_OK) e = nvs_commit(h);
        nvs_close(h);
    }
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "engine persist failed: %s", esp_err_to_name(e));
    }
    /* Keep the settings view of the last service in step (settings write only when changed). */
    set_put_f(SET_ENG_SVC_LAST_H, p->last_service_total_s / 3600.0);
    set_put_f(SET_ENG_SVC_LAST_UTC, (double)p->last_service_utc_ms / 1000.0);
}

/* ---- Alarm enables ----------------------------------------------------------- */

void app_cfg_alarm_enables(nd_time_ms_t now)
{
    const bool ais = SB(AIS_ENABLE);
    alm_set_enabled(ND_ALARM_AIS_DANGER, ais, now);
    alm_set_enabled(ND_ALARM_AIS_PROXIMITY, ais, now);     /* SART cannot be disabled */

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

/* ---- Monitor ------------------------------------------------------------------ */

void app_cfg_monitor(mon_config_t *c)
{
    mon_config_default(c);
    c->shallow_en    = SB(ALM_DEPTH_EN);
    c->shallow_m     = SF(DEPTH_SHALLOW);
    c->depth_hyst_m  = SF(DEPTH_HYST);
    c->deep_en       = SB(ALM_DEEP_EN);
    c->deep_m        = SF(DEPTH_DEEP);
    c->soc_en        = SB(ALM_SOC_EN);
    c->soc_low       = SF(BAT_SOC_LOW);
    c->vlow_en       = SB(ALM_VLOW_EN);
    c->v_low         = SF(BAT_V_LOW);
    c->vhigh_en      = SB(ALM_VHIGH_EN);
    c->v_high        = SF(BAT_V_HIGH);
    c->starter_en    = SB(ALM_STARTER_EN);
    c->starter_v_low = SF(STARTER_V_LOW);
    c->vicerr_en     = SB(ALM_VICERR_EN);
    c->n2k_en        = SB(ALM_N2K_EN);
    c->n2k_silent_s  = SF(ALM_N2K_SILENT_S);
    c->data_en       = SB(ALM_DATA_EN);
    c->ruu_press_en  = SB(ALM_RUU_PRESS_EN);
    c->ruu_press_pa  = SF(ALM_RUU_PRESS_PA);
    c->ruu_silent_en = SB(ALM_RUU_SB_EN);
}

/* ---- Display ------------------------------------------------------------------ */

uint8_t app_cfg_backlight_pct(void)
{
    switch (set_get_i(SET_DISP_THEME)) {
    case SET_THEME_NIGHT: return (uint8_t)(set_get_f(SET_BRIGHT_NIGHT) * 100.0 + 0.5);
    case SET_THEME_DUSK:  return (uint8_t)(set_get_f(SET_BRIGHT_DUSK) * 100.0 + 0.5);
    default:              return (uint8_t)(set_get_f(SET_BRIGHT_DAY) * 100.0 + 0.5);
    }
}

/* ---- Reload ------------------------------------------------------------------- */

void app_cfg_reload(nd_time_ms_t now)
{
    /* Read the settings before taking the app lock (set_* has its own mutex). */
    nc_config_t ncc;   app_cfg_navcore(&ncc);
    ais_config_t aic;  app_cfg_ais(&aic);
    eng_config_t ec;   eng_config_from_settings(&ec);
    mon_config_t mc;   app_cfg_monitor(&mc);

    app_lock();
    nc_set_config(&g_app.nc, &ncc);
    ais_set_config(&g_app.ais, &aic);
    g_app.eng.cfg = ec;            /* eng has no setter; cfg is plain data, counters are kept */
    app_cfg_alarm_enables(now);
    app_monitor_reconfigure(&mc, now);
    bool boost = alm_backlight_boost();
    app_unlock();

    char tz[SET_STR_MAX + 1];
    if (set_get_str(SET_TZ_POSIX, tz, sizeof tz) == ND_OK && tz[0]) {
        setenv("TZ", tz, 1);
        tzset();
    }
    brd_backlight_set(boost ? 100 : app_cfg_backlight_pct());
}
