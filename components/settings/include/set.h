/**
 * @file set.h
 * @brief Settings model: a table of every configurable value (pure C).
 *
 * All physical values are stored in SI like the rest of the firmware
 * (m, m/s, rad, s, V, fractions 0..1), so thresholds can be compared with
 * boatdata values directly. The table descriptions give the human value.
 * Engine time is the exception and is in hours.
 *
 * Persistence goes through a set_backend_t (key/value bytes). Values are
 * written only by set_flush(), at most once per 60 s unless forced (NF-4),
 * and only the changed ones. Platform backends: set_nvs.h (target), the RAM
 * backend below (tests). Secrets (Victron keys) are never printed by
 * set_dump() (NF-9).
 *
 * Thread safety: one nd_mutex_t; backend calls are made without holding it.
 * Call set_init() once at boot, before set_load().
 *
 * Adding a setting = one line in SET_LIST (plus a row in README.md). The host
 * test checks key lengths, uniqueness and that every default is inside its range.
 */
#pragma once

#include "nd_types.h"
#include "nd_fields.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Enumerated values ---------------------------------------------------- */
typedef enum { SET_TW_OWN = 0, SET_TW_ORCA = 1 } set_tw_source_t;
typedef enum { SET_DEPTH_KEEL = 0, SET_DEPTH_SURFACE = 1 } set_depth_ref_t;
typedef enum { SET_THEME_DAY = 0, SET_THEME_DUSK, SET_THEME_NIGHT } set_theme_t;
typedef enum { SET_SPEED_KN = 0, SET_SPEED_MS, SET_SPEED_KMH } set_unit_speed_t;
typedef enum { SET_DIST_NM = 0, SET_DIST_KM } set_unit_dist_t;
typedef enum { SET_DEPTH_M = 0, SET_DEPTH_FT } set_unit_depth_t;
typedef enum { SET_TEMP_C = 0, SET_TEMP_F } set_unit_temp_t;
typedef enum { SET_HDG_MAG = 0, SET_HDG_TRUE } set_hdg_ref_t;
typedef enum { SET_COORD_DDM = 0, SET_COORD_DD, SET_COORD_DMS } set_coord_fmt_t;
typedef enum { SET_N2K_LISTEN_ONLY = 0, SET_N2K_ADDRESS = 1 } set_n2k_mode_t;

/** Victron slots: one fixed device per slot. */
typedef enum { SET_VIC_BMV = 0, SET_VIC_ORION = 1, SET_VIC_IP22 = 2, SET_VIC_SLOTS = 3 } set_vic_slot_t;

#define SET_KN   ND_KN_TO_MS
#define SET_NM   ND_NM_TO_M
#define SET_DEG  (ND_PI / 180.0)
#define SET_MIN  60.0

/* ---- The table ------------------------------------------------------------
 * F(id, key, def, min, max, unit, desc)     float (double)
 * I(id, key, def, min, max, unit, desc)     integer (int32)
 * B(id, key, def, desc)                     bool
 * E(id, key, def, count, desc)              enum, 0..count-1
 * S(id, key, def_str, maxlen, desc)         string, maxlen <= 31
 * X(id, key, len, secret, desc)             blob of len bytes (<= 16), all zero = unset
 * key: NVS key, at most 15 characters. SI values are written as expressions.
 */
#define SET_LIST(F, I, B, E, S, X) \
    /* ---- Boat (F-DEP, F-HDG, F-WIND, 3.4, 6.2, 6.3, 11.2) ---- */ \
    F(BOAT_DRAFT,      "boat_draft",   0.0, 0.0, 10.0, "m", "Keel draft below waterline (SPEC gives no default: 0 = not set)") \
    F(BOAT_XDCR_DEPTH, "xdcr_depth",   0.0, 0.0, 10.0, "m", "Depth transducer below waterline (0 = not set)") \
    F(BOAT_KEEL_OFFSET,"keel_offset",  0.0, -5.0, 5.0, "m", "Extra correction added to depth below keel; keel is draft minus transducer depth") \
    E(DEPTH_REF,       "depth_ref",    SET_DEPTH_KEEL, 2, "Depth shown: 0 below keel, 1 below surface") \
    B(BOAT_DEV_ENABLE, "dev_enable",   false, "Apply the 8-point deviation table (F-HDG-3)") \
    F(BOAT_DEV0,       "dev_0",        0.0, -30.0*SET_DEG, 30.0*SET_DEG, "rad", "Deviation at magnetic heading 000 (+/-30 deg)") \
    F(BOAT_DEV1,       "dev_1",        0.0, -30.0*SET_DEG, 30.0*SET_DEG, "rad", "Deviation at 045") \
    F(BOAT_DEV2,       "dev_2",        0.0, -30.0*SET_DEG, 30.0*SET_DEG, "rad", "Deviation at 090") \
    F(BOAT_DEV3,       "dev_3",        0.0, -30.0*SET_DEG, 30.0*SET_DEG, "rad", "Deviation at 135") \
    F(BOAT_DEV4,       "dev_4",        0.0, -30.0*SET_DEG, 30.0*SET_DEG, "rad", "Deviation at 180") \
    F(BOAT_DEV5,       "dev_5",        0.0, -30.0*SET_DEG, 30.0*SET_DEG, "rad", "Deviation at 225") \
    F(BOAT_DEV6,       "dev_6",        0.0, -30.0*SET_DEG, 30.0*SET_DEG, "rad", "Deviation at 270") \
    F(BOAT_DEV7,       "dev_7",        0.0, -30.0*SET_DEG, 30.0*SET_DEG, "rad", "Deviation at 315") \
    F(BOAT_LEEWAY_K,   "leeway_k",     0.0, 0.0, 100.0, "kn^2", "Leeway K: leeway = K*heel/STW_kn^2 (6.2); 0 = off") \
    B(BOAT_HDG_GNSS,   "hdg_gnss",     false, "heading_is_gnss_based: permanent warning on Nav page (F-HDG-4)") \
    E(BOAT_TW_SOURCE,  "tw_source",    SET_TW_OWN, 2, "true_wind_source: 0 own, 1 Orca (F-WIND-2a)") \
    B(BOAT_EP_CURRENT, "ep_current",   true, "EP uses current (6.3)") \
    B(BOAT_WIND_HEEL,  "wind_heel",    false, "Heel correction of AWA (F-WIND-3)") \
    X(SRC_GNSS,        "pref_gnss",    8, false, "Pinned N2K NAME for GNSS (3.4); zero = automatic") \
    X(SRC_HEADING,     "pref_hdg",     8, false, "Pinned N2K NAME for heading/attitude; zero = automatic") \
    X(SRC_STW,         "pref_stw",     8, false, "Pinned N2K NAME for STW/log; zero = automatic") \
    X(SRC_DEPTH,       "pref_depth",   8, false, "Pinned N2K NAME for depth; zero = automatic") \
    X(SRC_WIND,        "pref_wind",    8, false, "Pinned N2K NAME for apparent wind; zero = automatic") \
    /* ---- Wind (F-WIND-2a, F-WIND-4) ---- */ \
    F(WIND_CMP_SPEED,  "wcmp_ms",      2.0*SET_KN, 0.1*SET_KN, 20.0*SET_KN, "m/s", "Own vs Orca true wind: speed difference hint, 2 kn") \
    F(WIND_CMP_ANGLE,  "wcmp_rad",     10.0*SET_DEG, 1.0*SET_DEG, 90.0*SET_DEG, "rad", "Own vs Orca true wind: angle difference hint, 10 deg") \
    F(WIND_CMP_TIME,   "wcmp_s",       5.0*SET_MIN, 10.0, 3600.0, "s", "Own vs Orca true wind: sustained for 5 min") \
    F(WIND_AVG_S,      "wnd_avg_s",    10.0*SET_MIN, 60.0, 3600.0, "s", "Wind average and gust window, 10 min") \
    F(WIND_GUST_S,     "wnd_gust_s",   3.0, 1.0, 30.0, "s", "Gust averaging time, 3 s") \
    /* ---- GNSS integrity thresholds (6.4) ---- */ \
    F(G1_SUSP_S,       "g1_susp_s",    3.0, 0.5, 60.0, "s", "G1 no GNSS data: suspect after 3 s") \
    F(G1_REJ_S,        "g1_rej_s",     10.0, 1.0, 300.0, "s", "G1 no GNSS data: reject (LOST) after 10 s") \
    I(G2_SATS_SUSP,    "g2_sats_susp", 5, 1, 30, "", "G2 suspect when satellites used < 5") \
    F(G2_HDOP_SUSP,    "g2_hdop_susp", 4.0, 0.5, 50.0, "", "G2 suspect when HDOP > 4") \
    I(G2_SATS_REJ,     "g2_sats_rej",  4, 1, 30, "", "G2 reject when satellites used < 4") \
    F(G3_SUSP_M,       "g3_susp_m",    50.0, 1.0, 10000.0, "m", "G3 suspect: innovation > max(50 m, K*sigma)") \
    F(G3_SUSP_K,       "g3_susp_k",    3.0, 0.5, 20.0, "", "G3 suspect sigma multiplier, 3") \
    F(G3_REJ_M,        "g3_rej_m",     0.3*SET_NM, 1.0, 100000.0, "m", "G3 reject: innovation > max(0.3 NM, K*sigma)") \
    F(G3_REJ_K,        "g3_rej_k",     5.0, 0.5, 50.0, "", "G3 reject sigma multiplier, 5") \
    F(G3_REJ_S,        "g3_rej_s",     15.0, 1.0, 600.0, "s", "G3 reject when suspect for 15 s") \
    F(G4_SUSP,         "g4_susp_ms",   20.0*SET_KN, 1.0*SET_KN, 200.0*SET_KN, "m/s", "G4 implied speed: suspect > 20 kn") \
    F(G4_REJ,          "g4_rej_ms",    40.0*SET_KN, 1.0*SET_KN, 200.0*SET_KN, "m/s", "G4 implied speed: reject > 40 kn") \
    F(G5_SUSP,         "g5_susp_ms",   2.0*SET_KN, 0.1*SET_KN, 50.0*SET_KN, "m/s", "G5 SOG vs EP speed: suspect |diff| > 2 kn") \
    F(G5_REJ,          "g5_rej_ms",    5.0*SET_KN, 0.1*SET_KN, 50.0*SET_KN, "m/s", "G5 reject |diff| > 5 kn") \
    F(G5_TIME_S,       "g5_time_s",    30.0, 1.0, 600.0, "s", "G5 duration, 30 s") \
    F(G6_SUSP,         "g6_susp_rad",  30.0*SET_DEG, 1.0*SET_DEG, 180.0*SET_DEG, "rad", "G6 COG vs CTW+current: suspect > 30 deg (suspect only)") \
    F(G6_TIME_S,       "g6_time_s",    60.0, 1.0, 600.0, "s", "G6 duration, 60 s") \
    F(G6_STW_MIN,      "g6_stw_min",   2.0*SET_KN, 0.0, 20.0*SET_KN, "m/s", "G6 only when STW > 2 kn") \
    F(G7_SUSP_S,       "g7_susp_s",    2.0, 0.1, 600.0, "s", "G7 time jump / AIS base-station UTC diff: suspect > 2 s") \
    F(G7_REJ_S,        "g7_rej_s",     60.0, 1.0, 3600.0, "s", "G7 reject > 60 s") \
    F(G8_SUSP_M,       "g8_susp_m",    100.0, 1.0, 10000.0, "m", "G8 altitude: suspect |alt| > 100 m") \
    F(G8_REJ_M,        "g8_rej_m",     500.0, 1.0, 10000.0, "m", "G8 reject |alt| > 500 m") \
    F(G9_SUSP_M,       "g9_susp_m",    100.0, 1.0, 100000.0, "m", "G9 multi-source cross-check: suspect > 100 m") \
    F(G9_REJ_M,        "g9_rej_m",     0.3*SET_NM, 1.0, 100000.0, "m", "G9 reject > 0.3 NM") \
    F(G10_SPAN_DB,     "g10_span_db",  2.0, 0.1, 20.0, "dB", "G10 SNR spread of all satellites within +/-2 dB ...") \
    F(G10_SNR_MIN,     "g10_snr_min",  45.0, 20.0, 60.0, "dBHz", "G10 ... and above 45 dB-Hz (suspect only)") \
    F(G11_SUSP_S,      "g11_susp_s",   30.0, 1.0, 600.0, "s", "G11 frozen position: suspect after 30 s") \
    F(G11_REJ_S,       "g11_rej_s",    60.0, 1.0, 600.0, "s", "G11 reject after 60 s") \
    F(G11_STW_MIN,     "g11_stw_min",  1.0*SET_KN, 0.0, 20.0*SET_KN, "m/s", "G11 only while STW > 1 kn") \
    F(INT_STARTUP_S,   "int_startup_s",60.0, 1.0, 600.0, "s", "Clean GNSS needed after boot before TRUSTED (6.9)") \
    F(INT_CLEAR_S,     "int_clear_s",  10.0, 1.0, 600.0, "s", "SUSPECT cleared after 10 s of clean checks (6.6)") \
    F(INT_REC_S,       "int_rec_s",    60.0, 1.0, 3600.0, "s", "Auto-recover: GNSS consistent with EP for 60 s (6.6)") \
    F(INT_REC_HDOP,    "int_rec_hdop", 2.0, 0.5, 20.0, "", "Auto-recover: HDOP <= 2") \
    /* ---- DR / EP (6.2, 6.3, 6.5, 6.7, 6.9) ---- */ \
    F(EP_R_FIX,        "ep_r_fix",     10.0, 1.0, 1000.0, "m", "EP r_fix after a GNSS fix, 10 m") \
    F(EP_R_FIX_MANUAL, "ep_r_fix_man", 0.1*SET_NM, 1.0, 20.0*SET_NM, "m", "EP r_fix after a manual fix, 0.1 NM") \
    F(EP_A,            "ep_a",         0.04, 0.0, 1.0, "", "EP a: fraction of distance run, 0.04 (tighten after sea trial)") \
    F(EP_B,            "ep_b_ms",      0.25*SET_KN, 0.0, 5.0*SET_KN, "m/s", "EP b: current uncertainty, 0.25 kn (tighten after sea trial)") \
    F(CUR_TAU_S,       "cur_tau_s",    10.0*SET_MIN, 60.0, 7200.0, "s", "Current EMA time constant, 10 min (6.3)") \
    F(CUR_STW_MIN,     "cur_stw_min",  1.0*SET_KN, 0.0, 10.0*SET_KN, "m/s", "Current estimated only with STW > 1 kn") \
    F(CUR_ROT_MAX,     "cur_rot_max",  10.0*SET_DEG/SET_MIN, 0.1*SET_DEG/SET_MIN, 180.0*SET_DEG/SET_MIN, "rad/s", "Low confidence above |ROT| 10 deg/min") \
    F(CUR_WARM_S,      "cur_warm_s",   10.0*SET_MIN, 0.0, 7200.0, "s", "Low confidence for first 10 min") \
    F(LOGF_STW,        "logf_stw",     0.3*SET_KN, 0.0, 5.0*SET_KN, "m/s", "Log failed when STW < 0.3 kn ...") \
    F(LOGF_SOG,        "logf_sog",     2.0*SET_KN, 0.0, 20.0*SET_KN, "m/s", "... while SOG > 2 kn ...") \
    F(LOGF_TIME_S,     "logf_time_s",  60.0, 5.0, 3600.0, "s", "... for more than 60 s with trusted GNSS (6.2)") \
    F(HDG_HOLD_S,      "hdg_hold_s",   2.0*SET_MIN, 10.0, 3600.0, "s", "EP continues on last heading for 2 min after heading loss (6.9)") \
    F(HDG_LOST_K,      "hdg_lost_k",   3.0, 1.0, 20.0, "", "Uncertainty grows x3 faster while heading is lost") \
    F(DRLEG_S,         "drleg_s",      60.0*SET_MIN, 60.0, 86400.0, "s", "DR leg auto-restart interval, 60 min (6.7)") \
    /* ---- AIS (7) ---- */ \
    B(AIS_ENABLE,      "ais_en",       true, "AIS alarms on (SART/MOB/EPIRB cannot be disabled)") \
    F(AIS_DNG_CPA,     "ais_dng_cpa",  0.5*SET_NM, 10.0, 20.0*SET_NM, "m", "Danger: CPA < 0.5 NM ...") \
    F(AIS_DNG_TCPA,    "ais_dng_tcpa", 12.0*SET_MIN, 10.0, 7200.0, "s", "... and 0 < TCPA < 12 min") \
    F(AIS_WRN_CPA,     "ais_wrn_cpa",  1.0*SET_NM, 10.0, 20.0*SET_NM, "m", "Warning: CPA < 1.0 NM ...") \
    F(AIS_WRN_TCPA,    "ais_wrn_tcpa", 20.0*SET_MIN, 10.0, 7200.0, "s", "... and 0 < TCPA < 20 min") \
    F(AIS_PRX_RANGE,   "ais_prx_rng",  0.25*SET_NM, 10.0, 10.0*SET_NM, "m", "Proximity alarm: range < 0.25 NM") \
    F(AIS_PRX_SOG,     "ais_prx_sog",  0.5*SET_KN, 0.0, 5.0*SET_KN, "m/s", "Proximity exempt if target SOG < 0.5 kn and anchored/moored") \
    F(AIS_REST_SOG,    "ais_rest_sog", 0.5*SET_KN, 0.0, 5.0*SET_KN, "m/s", "No CPA alarm when both own and target SOG < 0.5 kn (F-AIS-8)") \
    F(AIS_HARBOUR_S,   "ais_harb_s",   60.0*SET_MIN, 0.0, 86400.0, "s", "Harbour mode mute time, 1 h; 0 = no timer (until switched off)") \
    F(AIS_ACK_CPA,     "ais_ack_cpa",  0.2*SET_NM, 1.0, 5.0*SET_NM, "m", "Ack re-alarms when CPA becomes 0.2 NM smaller (F-AIS-9)") \
    F(AIS_ACK_TCPA_K,  "ais_ack_tk",   0.5, 0.1, 0.99, "", "Ack re-alarms when TCPA falls to this fraction (halves)") \
    F(AIS_LOST_A_S,    "ais_lost_a",   3.0*SET_MIN, 30.0, 7200.0, "s", "Class A target lost after 3 min (F-AIS-2)") \
    F(AIS_LOST_B_S,    "ais_lost_b",   6.0*SET_MIN, 30.0, 7200.0, "s", "Class B target lost after 6 min") \
    F(AIS_LOST_ATON_S, "ais_lost_aton",10.0*SET_MIN, 30.0, 7200.0, "s", "AtoN lost after 10 min") \
    F(AIS_REMOVE_K,    "ais_rm_k",     2.0, 1.0, 10.0, "", "Target removed after 2x the lost time") \
    F(AIS_POSQ_SPEED,  "ais_pos_ms",   50.0*SET_KN, 5.0*SET_KN, 500.0*SET_KN, "m/s", "AIS pos? flag: implied speed > 50 kn (6.8)") \
    F(AIS_POSQ_JUMP,   "ais_pos_jump", 1.0*SET_NM, 10.0, 50.0*SET_NM, "m", "AIS pos? flag: jump > 1 NM") \
    I(AIS_POSQ_N,      "ais_pos_n",    3, 1, 20, "", "Consistent reports needed to clear pos?") \
    /* ---- Alarms (8) and depth alarms (F-DEP-2) ---- */ \
    B(ALM_GNSS_REJ_EN, "alm_gnssr_en", true, "GNSS rejected / lost alarm") \
    B(ALM_GNSS_SUSP_EN,"alm_gnsss_en", true, "GNSS suspect (visual only)") \
    B(ALM_DEPTH_EN,    "alm_depth_en", true, "Shallow water alarm") \
    F(DEPTH_SHALLOW,   "depth_shal_m", 2.5, 0.1, 100.0, "m", "Shallow alarm below keel, 2.5 m") \
    F(DEPTH_HYST,      "depth_hyst_m", 0.3, 0.0, 5.0, "m", "Shallow alarm hysteresis, 0.3 m") \
    B(ALM_DEEP_EN,     "alm_deep_en",  false, "Deep alarm (anchor watch helper), optional") \
    F(DEPTH_DEEP,      "depth_deep_m", 30.0, 1.0, 1000.0, "m", "Deep alarm depth (SPEC gives no default)") \
    B(ALM_SOC_EN,      "alm_soc_en",   true, "House battery SOC low alarm") \
    B(ALM_VLOW_EN,     "alm_vlow_en",  true, "House battery voltage low alarm") \
    B(ALM_VHIGH_EN,    "alm_vhigh_en", true, "House battery voltage high alarm") \
    B(ALM_VICERR_EN,   "alm_vicerr_en",true, "Victron device error alarm") \
    B(ALM_N2K_EN,      "alm_n2k_en",   true, "N2K bus silent alarm") \
    B(ALM_DATA_EN,     "alm_data_en",  true, "Data missing alarm (visual)") \
    B(ALM_STARTER_EN,  "alm_start_en", true, "Starter battery low alarm (F-VIC-8)") \
    B(ALM_SERVICE_EN,  "alm_svc_en",   true, "Engine service due alarm (low priority)") \
    F(ALM_N2K_SILENT_S,"alm_n2k_s",    5.0, 1.0, 600.0, "s", "N2K bus silent after 5 s without frames") \
    F(ALM_TOUCH_S,     "alm_touch_s",  30.0, 0.0, 600.0, "s", "No page switch if touched within 30 s") \
    B(ALM_RUU_PRESS_EN,"alm_press_en", true, "Pressure falling alarm (barometer tag, F-RUU-6)") \
    F(ALM_RUU_PRESS_PA,"alm_press_pa", 400.0, 100.0, 1000.0, "Pa", "Pressure falling alarm: 4.0 hPa in 3 h (range 1..10 hPa)") \
    B(ALM_RUU_SB_EN,   "alm_ruu_sb_en", true, "RuuviTag silent (15 min) or battery low alarm") \
    /* ---- Batteries (8, F-VIC-8) ---- */ \
    F(BAT_SOC_LOW,     "bat_soc_low",  0.20, 0.01, 0.99, "frac", "House SOC low < 20 %") \
    F(BAT_V_LOW,       "bat_v_low",    12.8, 8.0, 16.0, "V", "House LiFePO4 voltage low < 12.8 V") \
    F(BAT_V_HIGH,      "bat_v_high",   14.6, 12.0, 18.0, "V", "House LiFePO4 voltage high > 14.6 V") \
    F(STARTER_V_LOW,   "stb_v_low",    12.2, 8.0, 16.0, "V", "Starter (lead-acid) low < 12.2 V, engine off") \
    /* ---- Engine (F-VIC-7, F-VIC-9) ---- */ \
    F(ENG_ON_S,        "eng_on_s",     10.0, 1.0, 300.0, "s", "Engine on: Orion charging for 10 s") \
    F(ENG_OFF_S,       "eng_off_s",    30.0, 1.0, 600.0, "s", "Engine off: Orion off/idle for 30 s") \
    F(ENG_STALE_S,     "eng_stale_s",  60.0, 5.0, 3600.0, "s", "Engine unknown when Orion data older than 60 s") \
    F(ENG_SVC_HOURS,   "svc_h",        100.0, 0.0, 10000.0, "h", "Service interval in engine hours, 100 h (0 = off)") \
    I(ENG_SVC_MONTHS,  "svc_months",   0, 0, 120, "months", "Service interval in months (SPEC gives no default: 0 = off)") \
    F(ENG_HOUR_OFFSET, "eng_h_offset", 0.0, -100000.0, 100000.0, "h", "Offset to match the engine's own hour meter") \
    F(ENG_SVC_LAST_H,  "svc_last_h",   0.0, 0.0, 1e7, "h", "Total engine hours at last 'service done'") \
    F(ENG_SVC_LAST_UTC,"svc_last_utc", 0.0, 0.0, 1e11, "s", "UTC seconds of last 'service done' (0 = never)") \
    /* ---- Display (11.2, 11.3) ---- */ \
    E(DISP_THEME,      "disp_theme",   SET_THEME_DAY, 3, "Theme: 0 Day, 1 Dusk, 2 Night") \
    F(BRIGHT_DAY,      "bright_day",   1.0, 0.05, 1.0, "frac", "Backlight in Day theme") \
    F(BRIGHT_DUSK,     "bright_dusk",  0.5, 0.05, 1.0, "frac", "Backlight in Dusk theme") \
    F(BRIGHT_NIGHT,    "bright_night", 0.10, 0.02, 0.10, "frac", "Backlight in Night theme, max 10 % (11.3)") \
    E(UNIT_SPEED,      "unit_speed",   SET_SPEED_KN, 3, "Speed: 0 kn, 1 m/s, 2 km/h") \
    E(UNIT_WIND,       "unit_wind",    SET_SPEED_KN, 3, "Wind speed: 0 kn, 1 m/s, 2 km/h") \
    E(UNIT_DIST,       "unit_dist",    SET_DIST_NM, 2, "Distance: 0 NM, 1 km") \
    E(UNIT_DEPTH,      "unit_depth",   SET_DEPTH_M, 2, "Depth: 0 m, 1 ft") \
    E(UNIT_TEMP,       "unit_temp",    SET_TEMP_C, 2, "Temperature: 0 C, 1 F") \
    E(HDG_REF_DISPLAY, "disp_hdg_ref", SET_HDG_MAG, 2, "Heading shown: 0 magnetic, 1 true (SPEC gives no default)") \
    E(COORD_FORMAT,    "coord_fmt",    SET_COORD_DDM, 3, "Coordinates: 0 DD MM.mmm, 1 DD.ddddd, 2 DD MM SS.s (F-POS-1)") \
    S(TZ_NAME,         "tz_name",      "Europe/Helsinki", 31, "Time zone name") \
    S(TZ_POSIX,        "tz_posix",     "EET-2EEST,M3.5.0/3,M10.5.0/4", 31, "POSIX TZ string used for local time (matches tz_name)") \
    I(UI_PAGE,         "ui_page",      0, 0, 7, "", "Last page (0 Dash .. 6 Weather, 7 Settings), remembered over reboot") \
    I(DASH_0,          "dash_0",       ND_F_BEST_SOG, 0, ND_F_COUNT - 1, "field", "Dash tile 1 quantity (nd_field_t)") \
    I(DASH_1,          "dash_1",       ND_F_STW, 0, ND_F_COUNT - 1, "field", "Dash tile 2") \
    I(DASH_2,          "dash_2",       ND_F_HDG_MAG, 0, ND_F_COUNT - 1, "field", "Dash tile 3") \
    I(DASH_3,          "dash_3",       ND_F_BEST_COG, 0, ND_F_COUNT - 1, "field", "Dash tile 4") \
    I(DASH_4,          "dash_4",       ND_F_TWS, 0, ND_F_COUNT - 1, "field", "Dash tile 5") \
    I(DASH_5,          "dash_5",       ND_F_AWA, 0, ND_F_COUNT - 1, "field", "Dash tile 6") \
    I(DASH_6,          "dash_6",       ND_F_DEPTH_KEEL, 0, ND_F_COUNT - 1, "field", "Dash tile 7") \
    I(DASH_7,          "dash_7",       ND_F_ROLL, 0, ND_F_COUNT - 1, "field", "Dash tile 8") \
    I(DASH_8,          "dash_8",       ND_F_HOUSE_SOC, 0, ND_F_COUNT - 1, "field", "Dash tile 9") \
    /* ---- Logging (10) ---- */ \
    F(LOG_FREE_MIN,    "log_free_min", 0.10, 0.02, 0.5, "frac", "Oldest days deleted when SD free space < 10 %") \
    F(LOG_BATCH_S,     "log_batch_s",  10.0, 1.0, 60.0, "s", "SD write batch interval") \
    F(LOG_FSYNC_S,     "log_fsync_s",  60.0, 10.0, 600.0, "s", "SD fsync interval") \
    /* ---- NMEA 2000 (4.1, 11.5) ---- */ \
    E(N2K_MODE,        "n2k_mode",     SET_N2K_LISTEN_ONLY, 2, "Mode: 0 listen-only (sends nothing, NF-8), 1 address claim") \
    I(N2K_SRC_ADDR,    "n2k_addr",     128, 0, 251, "", "Preferred source address in address mode (0x80)") \
    F(N2K_DEV_SILENT_S,"n2k_silent_s", 10.0, 1.0, 600.0, "s", "Device 'silent' after 10 s (F-N2K-2)") \
    F(N2K_DEV_GONE_S,  "n2k_gone_s",   60.0, 5.0, 3600.0, "s", "Device 'gone' after 60 s") \
    F(N2K_EXPECT_S,    "n2k_expect_s", 60.0, 5.0, 3600.0, "s", "Expected-device alarm after 60 s (F-N2K-7)") \
    /* ---- Victron (4.2, 9) ---- */ \
    F(VIC_NOSIG_S,     "vic_nosig_s",  10.0*SET_MIN, 60.0, 86400.0, "s", "Device 'no signal' after 10 min") \
    X(VIC0_MAC,        "vic0_mac",     6, false, "Slot 0 BMV-712 BLE MAC") \
    X(VIC0_KEY,        "vic0_key",     16, true,  "Slot 0 BMV-712 encryption key (secret)") \
    X(VIC1_MAC,        "vic1_mac",     6, false, "Slot 1 Orion XS BLE MAC") \
    X(VIC1_KEY,        "vic1_key",     16, true,  "Slot 1 Orion XS encryption key (secret)") \
    X(VIC2_MAC,        "vic2_mac",     6, false, "Slot 2 IP22 BLE MAC") \
    X(VIC2_KEY,        "vic2_key",     16, true,  "Slot 2 IP22 encryption key (secret)")     /* ---- Weather over the boat's router (SPEC 17, F-WX-2, F-WX-6) ---- */     B(WX_ENABLE,       "wx_en",        false, "Weather fetching on (off by default)")     I(WX_INTERVAL_MIN, "wx_int_min",   30, 10, 360, "min", "Fetch interval, 30 min")     I(WX_RANGE_DAYS,   "wx_range_d",   3, 1, 3, "d", "Forecast range, 3 = ~2.5 days (66 h model limit)")     I(WX_RADIUS_NM,    "wx_radius_nm", 25, 5, 50, "NM", "Observation station radius, 25 NM")     I(WX_HIST_DAYS,    "wx_hist_d",    30, 1, 365, "d", "Days of forecasts kept on the SD card, 30")     X(WIFI_SSID0,      "wifi_ssid0",   16, true,  "Router network name, bytes 0-15 (zero padded; secret: never shown)")     X(WIFI_SSID1,      "wifi_ssid1",   16, true,  "Router network name, bytes 16-31 (secret)")     X(WIFI_PW0,        "wifi_pw0",     16, true,  "Router password, bytes 0-15 (zero padded; secret)")     X(WIFI_PW1,        "wifi_pw1",     16, true,  "Router password, bytes 16-31 (secret)")     X(WIFI_PW2,        "wifi_pw2",     16, true,  "Router password, bytes 32-47 (secret)")     X(WIFI_PW3,        "wifi_pw3",     16, true,  "Router password, bytes 48-63 (secret)")

/* ---- Ids -------------------------------------------------------------------- */
#define SET__ID(id, ...) SET_##id,
typedef enum {
    SET_LIST(SET__ID, SET__ID, SET__ID, SET__ID, SET__ID, SET__ID)
    SET_COUNT
} set_id_t;
#undef SET__ID

#define SET_KEY_MAX      15   /**< NVS key length limit */
#define SET_STR_MAX      31
#define SET_BLOB_MAX     16

typedef enum { SET_T_BOOL, SET_T_INT, SET_T_FLOAT, SET_T_ENUM, SET_T_STRING, SET_T_BLOB } set_type_t;

typedef struct {
    const char *key;     /**< NVS key and dump name, <= 15 chars */
    const char *desc;
    const char *unit;
    set_type_t  type;
    bool        secret;  /**< never printed (NF-9) */
    uint8_t     len;     /**< blob length, or max string length */
    double      def;     /**< default for numeric types */
    double      min, max;/**< range (enum: 0..count-1) */
    const char *def_str; /**< default string */
} set_def_t;

/** Table entry for id, NULL if id is invalid. */
const set_def_t *set_def(set_id_t id);
/** Reverse lookup by key; returns SET_COUNT if unknown. */
set_id_t set_id_from_key(const char *key);

/* ---- Backend ------------------------------------------------------------------ */
/** Key/value byte store. Value encodings are fixed per type (see set.c). */
typedef struct {
    void *ctx;
    /** Read up to cap bytes; *len = stored length. ND_ERR_NOT_FOUND if absent. */
    nd_err_t (*read)(void *ctx, const char *key, void *buf, size_t cap, size_t *len);
    nd_err_t (*write)(void *ctx, const char *key, const void *data, size_t len);
    /** Make the writes since the last commit durable. May be NULL. */
    nd_err_t (*commit)(void *ctx);
} set_backend_t;

/* ---- Core ----------------------------------------------------------------------- */
/** Create the mutex (first call only) and reset every setting to its default. Clears dirty. Keeps the backend. */
void set_init(void);
/** Select the persistence backend (copied). NULL detaches. */
void set_set_backend(const set_backend_t *be);

/** Load every setting from the backend. Missing or invalid entries become the default (replaces current values). Clears dirty. */
nd_err_t set_load(void);

/** Numeric getters work for every numeric type (bool, int, enum, float). Invalid id returns 0. */
double  set_get_f(set_id_t id);
int32_t set_get_i(set_id_t id);
bool    set_get_b(set_id_t id);
/** Copy a string (always NUL terminated). */
nd_err_t set_get_str(set_id_t id, char *out, size_t cap);
/** Copy a blob; cap must be >= its length. */
nd_err_t set_get_blob(set_id_t id, uint8_t *out, size_t cap);

/** Put functions validate type and range (ND_ERR_ARG / ND_ERR_RANGE) and mark dirty only on change. */
nd_err_t set_put_f(set_id_t id, double v);       /**< float settings */
nd_err_t set_put_i(set_id_t id, int32_t v);      /**< int and enum settings */
nd_err_t set_put_b(set_id_t id, bool v);
nd_err_t set_put_str(set_id_t id, const char *s);
nd_err_t set_put_blob(set_id_t id, const uint8_t *data, size_t len);  /**< len must equal the blob length */

/** Back to default (marks dirty if it changed). */
nd_err_t set_reset(set_id_t id);
void     set_reset_all(void);

/** true if a change is waiting to be written. */
bool     set_dirty(void);
/** Incremented on every change; lets the UI notice updates cheaply. */
uint32_t set_generation(void);

/**
 * Write the changed settings and commit.
 * Not forced: at most one attempt per 60 s (NF-4), measured from the previous attempt.
 * Returns ND_OK when written or nothing was dirty, ND_ERR_STATE when deferred by the
 * rate limit (still dirty), ND_ERR_ARG when there is no backend, ND_ERR_IO on backend
 * failure (stays dirty; retried after the interval, or at once if forced).
 */
nd_err_t set_flush(nd_time_ms_t now, bool force);
#define SET_FLUSH_INTERVAL_MS 60000u

/**
 * Text dump "key=value\n" of all settings. Secrets print as "<set>" / "<unset>",
 * never their bytes (NF-9). Always NUL terminated; returns the full length
 * needed (like snprintf), so truncation is detectable.
 */
size_t set_dump(char *buf, size_t cap);

/* ---- Helpers --------------------------------------------------------------------- */
/** Parse hex into out[out_len]: exactly 2*out_len digits, ':' '-' ' ' separators ignored. */
nd_err_t set_parse_hex(const char *s, uint8_t *out, size_t out_len);
/** Set MAC (12 hex digits) and key (32 hex digits) of a Victron slot. All or nothing. */
nd_err_t set_put_victron(set_vic_slot_t slot, const char *mac_hex, const char *key_hex);
/** MAC / key setting ids of a slot (SET_COUNT if slot is invalid). */
set_id_t set_vic_mac_id(set_vic_slot_t slot);
set_id_t set_vic_key_id(set_vic_slot_t slot);

/* ---- Router credentials (stored as secret blobs, like the Victron keys) ---- */
#define SET_WIFI_SSID_MAX 32   /**< bytes of an SSID */
#define SET_WIFI_PW_MAX   63   /**< characters of a WPA2 passphrase */
/**
 * Store the router network. ssid: 1..32 bytes; pass: "" (open network) or 8..63 characters.
 * Never logged. All or nothing (ND_ERR_ARG on a bad length).
 */
nd_err_t set_put_wifi(const char *ssid, const char *pass);
/** Forget the router network (both blobs zero). */
nd_err_t set_clear_wifi(void);
/** true if an SSID is stored. This is all the UI may show ("set" / "not set"). */
bool set_wifi_is_set(void);
/**
 * Copy the stored credentials as NUL terminated strings. ssid_cap >= 33, pass_cap >= 64.
 * ND_ERR_NOT_FOUND if no SSID is stored. For the Wi-Fi client only: never log or display.
 */
nd_err_t set_get_wifi(char *ssid, size_t ssid_cap, char *pass, size_t pass_cap);

/* ---- RAM backend (host tests; also usable as a scratch store) -------------------- */
typedef struct {
    struct { bool used; uint8_t len; uint8_t data[SET_STR_MAX + 1]; } e[SET_COUNT];
    unsigned writes;    /**< number of write calls */
    unsigned commits;
    bool     fail;      /**< make write/commit return ND_ERR_IO */
} set_ram_t;

/** Clear ram and fill be to point at it. */
void set_ram_backend_init(set_ram_t *ram, set_backend_t *be);

#ifdef __cplusplus
}
#endif
