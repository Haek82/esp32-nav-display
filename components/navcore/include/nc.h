/**
 * @file nc.h
 * @brief navcore: dead reckoning / estimated position, current estimate,
 *        GNSS integrity monitor and derived navigation fields (SPEC §6).
 *
 * Pure C11. No clocks: every call takes `now` (monotonic ms). No malloc:
 * the caller owns the nc_t storage. Not thread safe: call every nc_*
 * function from one task (the 1 Hz nav task, T40). Read-only getters may be
 * called from another task only if the caller serialises them.
 *
 * Usage:
 * @code
 *   static nc_t nc;
 *   nc_config_t cfg; nc_config_defaults(&cfg);   // then fill from settings
 *   nc_init(&nc, &cfg, sink, ctx);
 *   every second: bd_snapshot(&snap); nc_step(&nc, &snap, now);
 * @endcode
 *
 * nc_step() reads raw fields from the snapshot and writes the computed
 * fields (ND_F_HDG_TRUE … ND_F_INTEGRITY_STATE) with
 * bd_set(…, ND_SRC_COMPUTED, t). Fields that are not valid in this step are
 * bd_invalidate()d at once, so they never linger as "fresh".
 *
 * See README.md for the state machine, every check and the defaults.
 */
#pragma once

#include "nd_types.h"
#include "nd_fields.h"
#include "nd_events.h"
#include "bd.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Check bits (ND_EV_INTEGRITY_CHANGED .c, nc_check_bits()) -----------
 * Bit (n-1) = check Gn is "suspect"; bit (16 + n-1) = check Gn "rejects".
 */
typedef uint32_t nc_check_bits_t;

#define NC_CHK(n)        ((nc_check_bits_t)1u << ((n) - 1))          /**< Gn suspect */
#define NC_CHK_REJ(n)    ((nc_check_bits_t)1u << (16 + (n) - 1))     /**< Gn reject  */
#define NC_CHK_SUSP_MASK ((nc_check_bits_t)0x0000FFFFu)
#define NC_CHK_REJ_MASK  ((nc_check_bits_t)0xFFFF0000u)

/* ---- Status flags (nc_status_t.flags) ------------------------------------ */
#define NC_FL_LOG_FAILED      (1u << 0)  /**< STW log failed (§6.2): EP uses SOG/COG-derived speed */
#define NC_FL_SPEED_EST       (1u << 1)  /**< EP speed is STW_est (log failed or STW stale) */
#define NC_FL_NO_SPEED        (1u << 2)  /**< no STW and no estimate: EP not moving (degraded) */
#define NC_FL_HDG_LOST        (1u << 3)  /**< heading stale > hdg_stale_s */
#define NC_FL_HDG_HOLD        (1u << 4)  /**< EP running on the last heading (§6.9) */
#define NC_FL_HDG_GNSS_BASED  (1u << 5)  /**< config heading_is_gnss_based (F-HDG-4 warning) */
#define NC_FL_VAR_FROZEN      (1u << 6)  /**< variation frozen at the last good value (F-HDG-5) */
#define NC_FL_VAR_PROVISIONAL (1u << 7)  /**< variation from an unverified position (boot) */
#define NC_FL_CUR_LOW_CONF    (1u << 8)  /**< current: turning or < cur_warm_s of data */
#define NC_FL_CUR_FROZEN      (1u << 9)  /**< current not being updated */
#define NC_FL_GNSS_OUTSIDE_R  (1u << 10) /**< EP mode, GNSS back but outside r(t): ask the user */
#define NC_FL_WIND_EXT        (1u << 11) /**< true wind shown is the Orca's (*_EXT) */
#define NC_FL_HDG_BACKCOMP    (1u << 12) /**< magnetic heading back-computed from true (F-HDG-5) */
#define NC_FL_DEPTH_NO_KEEL   (1u << 13) /**< draft not configured: DEPTH_KEEL not written */

typedef enum {
    NC_TW_OWN = 0,     /**< own calculation (default, F-WIND-2a) */
    NC_TW_EXT = 1,     /**< the Orca's true wind (*_EXT fields) */
} nc_tw_source_t;

typedef enum {
    NC_WIND_NONE = 0,
    NC_WIND_OWN,
    NC_WIND_EXT,
} nc_wind_src_t;

typedef enum {
    NC_CLK_NONE = 0,   /**< time unknown (logs use uptime) */
    NC_CLK_AIS,        /**< set from AIS base-station UTC (129793) */
    NC_CLK_GNSS,       /**< set from GNSS UTC (129029) */
} nc_clock_src_t;

/** Every tunable. SI units. nc_config_defaults() gives the SPEC values. */
typedef struct {
    /* G1 data present */
    double g1_susp_s, g1_rej_s;                 /**< 3, 10 */
    /* G2 fix quality */
    int    g2_sats_susp, g2_sats_rej;           /**< suspect < 5, reject < 4 */
    double g2_hdop_susp;                        /**< 4 */
    /* G3 innovation */
    double g3_susp_m, g3_susp_k;                /**< max(50 m, 3 sigma) */
    double g3_rej_m, g3_rej_k;                  /**< max(0.3 NM, 5 sigma) */
    double g3_rej_s;                            /**< suspect 15 s -> reject */
    double g3_window_s;                         /**< long-baseline window, 900 s (0 = off) */
    double g3_anchor_s;                         /**< long-baseline anchor spacing, 30 s */
    /* G4 implied speed */
    double g4_susp_ms, g4_rej_ms;               /**< 20 kn, 40 kn */
    double g4_noise_m;                          /**< noise allowance subtracted from the jump, 10 m */
    /* G5 SOG vs EP speed */
    double g5_susp_ms, g5_rej_ms, g5_time_s;    /**< 2 kn, 5 kn, 30 s */
    /* G6 COG vs CTW + current */
    double g6_susp_rad, g6_time_s, g6_stw_min;  /**< 30 deg, 60 s, STW > 2 kn */
    /* G7 time */
    double g7_susp_s, g7_rej_s;                 /**< 2 s, 60 s */
    /* G8 altitude */
    double g8_susp_m, g8_rej_m;                 /**< 100, 500 */
    /* G9 second GNSS */
    bool   has_second_gnss;                     /**< false on this boat (§2.4) */
    double g9_susp_m, g9_rej_m;                 /**< 100 m, 0.3 NM */
    /* G10 SNR pattern */
    double g10_span_db, g10_snr_min;            /**< +-2 dB, 45 dB-Hz */
    int    g10_min_sats;                        /**< judge only with >= 4 satellites in view */
    /* G11 frozen */
    double g11_susp_s, g11_rej_s, g11_stw_min;  /**< 30 s, 60 s, STW > 1 kn */

    /* State machine (§6.6, §6.8) */
    double startup_s;                           /**< clean GNSS before first TRUSTED, 60 s */
    double clear_s;                             /**< SUSPECT -> TRUSTED after 10 s clean */
    double rec_s;                               /**< auto-recover after 60 s inside r(t) */
    double rec_hdop;                            /**< ... with HDOP <= 2 */

    /* EP (§6.2, §6.5) */
    double r_fix_m;                             /**< 10 m */
    double r_fix_manual_m;                      /**< 0.1 NM */
    double ep_a;                                /**< 0.05 */
    double ep_b_ms;                             /**< 0.3 kn */
    double leeway_k;                            /**< 0 = off; leeway = K * heel / STW_kn^2 */
    double leeway_max_rad;                      /**< clamp, 15 deg */
    bool   use_current;                         /**< EP uses current, true */

    /* Current (§6.3) */
    double cur_tau_s;                           /**< EMA tau, 600 s */
    double cur_stw_min;                         /**< 1 kn */
    double cur_rot_max;                         /**< low confidence above 10 deg/min */
    double cur_warm_s;                          /**< low confidence for first 600 s */

    /* Log failed (§6.2) */
    double logf_stw, logf_sog, logf_time_s;     /**< STW < 0.3 kn, SOG > 2 kn, 60 s */

    /* Heading (§6.9, F-HDG) */
    double hdg_stale_s;                         /**< 5 s */
    double hdg_hold_s;                          /**< 120 s on the last heading */
    double hdg_lost_k;                          /**< x3 uncertainty growth */
    bool   heading_is_gnss_based;               /**< F-HDG-4 */
    bool   dev_enable;                          /**< F-HDG-3 */
    double dev_rad[8];                          /**< deviation at magnetic 000, 045, ... 315 */
    double wmm_fallback_year;                   /**< decimal year when the clock is unknown, 2027.0 */

    /* DR legs (§6.7) */
    double drleg_s;                             /**< 3600 s */

    /* Wind (F-WIND) */
    nc_tw_source_t true_wind_source;            /**< own */
    bool   wind_heel_correct;                   /**< F-WIND-3, false */

    /* Depth (F-DEP-1) */
    double draft_m;                             /**< keel below waterline, 0 = not set */
    double xdcr_depth_m;                        /**< transducer below waterline, 0 = not set */
    double keel_offset_m;                       /**< extra correction added to depth below keel */
} nc_config_t;

/** Fill `cfg` with the SPEC defaults. */
void nc_config_defaults(nc_config_t *cfg);

/* ---- Instance state (treat as opaque; caller provides storage) --------- */

#define NC_ANCHOR_MAX   32
#define NC_LEG_HIST     16

typedef struct { bool on; nd_time_ms_t t; } nc_timer_t;

typedef struct {
    nd_vec2_t m;       /**< EMA accumulator */
    double    norm;    /**< bias-correction weight (0 = no data) */
    double    time_s;  /**< seconds of data */
} nc_ema_t;

typedef struct {
    bool         used;
    nd_time_ms_t t0;      /**< time of the GNSS fix it started from */
    nd_pos_t     start;   /**< that fix */
    nd_pos_t     dr;      /**< water-only DR integrated to the last step */
    double       r;       /**< r(t) grown since t0 */
    double       drun;    /**< distance run through water, m */
    nc_ema_t     cur;     /**< current estimate at t0 (frozen) */
} nc_anchor_t;

/** One finished DR leg (§6.7). */
typedef struct {
    nd_time_ms_t t_end;
    double dur_s;
    double drun_m;        /**< distance run through water */
    double ep_err_m;      /**< |EP_leg - GNSS| */
    double ep_err_brg;    /**< bearing GNSS -> leg EP, rad */
    double dr_err_m;      /**< |DR_leg - GNSS| (water only) */
    double ep_err_pct;    /**< ep_err / drun * 100, NAN if drun ~ 0 */
} nc_leg_result_t;

typedef struct {
    bool         active;
    bool         manual;
    nd_time_ms_t t0;
    nd_pos_t     start;
    nd_pos_t     dr, ep;
    nd_vec2_t    cur;     /**< current frozen at leg start */
    double       drun;
} nc_leg_t;

/** Instance state. Treat as opaque: use the functions below. */
typedef struct nc {
    nc_config_t      cfg;
    nd_event_sink_fn sink;
    void            *sink_ctx;

    bool             started;
    nd_time_ms_t     last_step;

    nd_integrity_t   state;
    nd_time_ms_t     state_since;
    nd_time_ms_t     ep_mode_since;    /**< when EP mode (REJECTED/LOST) began */
    nc_check_bits_t  bits;
    uint32_t         flags;

    /* GNSS tracking, keyed on the ND_F_GNSS_LAT timestamp */
    bool             have_fix, have_prev, fix_new;
    nd_time_ms_t     fix_t, prev_t;
    nd_pos_t         fix, prev;
    double           sog, cog;         /**< GNSS SOG/COG if fresh, else NAN */
    nd_time_ms_t     sog_t, cog_t;

    /* per-check state */
    bool             g3_s, g3_r, g3_eval, inside_r;
    double           innov_m;
    nc_timer_t       g3_t;
    int              g3b_idx;          /**< oldest tripping long-baseline anchor, -1 = none */
    bool             g4_s, g4_r;
    nc_timer_t       g5s_t, g5r_t, g6_t;
    bool             g7_s, g7_r;
    nd_time_ms_t     utc_t;            /**< timestamp of the last GNSS UTC sample used */
    nd_time_ms_t     ais_t;            /**< timestamp of the last AIS UTC sample used */
    double           frozen_s;         /**< G11: seconds of identical fixes while moving */

    /* state machine timers */
    nc_timer_t       clean_t;          /**< UNKNOWN start-up and SUSPECT clear */
    nc_timer_t       rec_t;            /**< EP-mode auto-recovery */

    /* EP / DR (6.2, 6.5) */
    bool             ep_valid;
    nd_pos_t         ep, dr, anchor;
    nd_time_ms_t     anchor_t, ep_t;
    double           r, drun;
    nd_vec2_t        v_water, v_ep, v_pred;
    double           speed;            /**< speed used for v_water, m/s (NAN = none) */
    double           gnss_ep_dist, gnss_ep_brg;
    bool             gnss_ep_ok;

    /* heading */
    bool             hdg_ok, hdg_seen, hdg_lost;
    double           hdg_true, hdg_last;
    nd_time_ms_t     hdg_lost_t;

    /* variation */
    bool             var_ok, var_good_ok, var_sens_good_ok;
    double           var, var_good, var_sens_good;

    /* speed through water */
    bool             log_failed, stw_est_ok;
    double           stw_est;
    nc_timer_t       logf_t, logf_clear_t;

    /* current (6.3) */
    nc_ema_t         cur;
    double           rot;

    /* long-baseline anchors (G3) */
    nc_anchor_t      anc[NC_ANCHOR_MAX];
    nd_time_ms_t     anc_last;

    /* DR legs (6.7) */
    nc_leg_t         leg;
    nc_leg_result_t  hist[NC_LEG_HIST];
    int              hist_n, hist_head;

    /* clock (6.8) */
    nc_clock_src_t   clk_src;
    nd_utc_ms_t      clk_utc;
    nd_time_ms_t     clk_mono;

    /* G9 second GNSS (only with has_second_gnss) */
    bool             g2nd_ok;
    nd_pos_t         g2nd;
    nd_time_ms_t     g2nd_t;
    bool             g9_s, g9_r;

    nc_wind_src_t    wind_src;
} nc_t;

/** Snapshot of navcore's view for the UI (Nav page, banners, DR calibration). */
typedef struct {
    nd_integrity_t  state;
    nd_time_ms_t    state_since;
    nd_time_ms_t    ep_mode_since;  /**< start of EP mode ("EP since 14:32") */
    nc_check_bits_t bits;
    uint32_t        flags;          /**< NC_FL_* */

    bool            ep_valid;       /**< false before the first trusted/manual fix */
    nd_pos_t        ep;             /**< EP (last value; greyed in EP_INVALID) */
    nd_pos_t        dr;             /**< water-only DR from the same anchor */
    nd_time_ms_t    ep_t;           /**< time the EP was last advanced */
    double          r_m;            /**< r(t) */
    nd_pos_t        anchor;         /**< trusted fix (GNSS or manual) */
    nd_time_ms_t    anchor_t;

    bool            gnss_ep_ok;
    double          gnss_ep_dist_m; /**< |GNSS - EP| */
    double          gnss_ep_brg;    /**< bearing EP -> GNSS, rad */

    bool            cur_valid;
    double          cur_set;        /**< rad true, towards */
    double          cur_drift;      /**< m/s */

    double          variation;      /**< rad, NAN if unknown */
    double          speed_used;     /**< m/s used for DR (STW or STW_est), NAN = none */
    nc_wind_src_t   wind_src;
} nc_status_t;

/** The DR leg now running (6.7). */
typedef struct {
    bool         active;
    bool         manual;
    nd_time_ms_t t0;
    double       dur_s;
    double       drun_m;
    double       ep_err_m;      /**< vs the latest GNSS fix; NAN if none */
    double       ep_err_brg;    /**< bearing GNSS -> leg EP */
    double       ep_err_pct;
    double       dr_err_m;
} nc_leg_info_t;

/**
 * Initialise. `cfg` NULL = defaults. `sink` may be NULL (events dropped).
 * State starts at ND_INTEGRITY_UNKNOWN with no EP.
 * @return ND_OK, ND_ERR_ARG if nc is NULL.
 */
nd_err_t nc_init(nc_t *nc, const nc_config_t *cfg, nd_event_sink_fn sink, void *ctx);

/** Replace the configuration at run time (settings changed). State is kept. */
nd_err_t nc_set_config(nc_t *nc, const nc_config_t *cfg);

/**
 * One cycle (1 Hz nominal; irregular intervals and gaps are fine).
 * Reads raw fields from `snap`, advances EP/DR/legs over the time since the
 * last call, runs G1-G11 and the state machine, writes computed fields with
 * bd_set(..., ND_SRC_COMPUTED, ...) and emits events.
 */
nd_err_t nc_step(nc_t *nc, const bd_snapshot_t *snap, nd_time_ms_t now);

/**
 * Manual fix (6.6): sets the trusted fix and resets r(t) to `accuracy_m`
 * (<= 0 or NAN: cfg.r_fix_manual_m). From TRUSTED/SUSPECT the state is kept
 * if the GNSS fix lies within accuracy_m of the manual fix, otherwise EP mode
 * starts (REJECTED, or LOST without GNSS data). From UNKNOWN it always starts
 * EP mode. In EP_INVALID with the heading still lost the state stays
 * EP_INVALID (the EP cannot run without heading). Emits ND_EV_MANUAL_FIX
 * (+ ND_EV_INTEGRITY_CHANGED on a change).
 * @return ND_OK, ND_ERR_ARG for a bad position.
 */
nd_err_t nc_manual_fix(nc_t *nc, nd_pos_t pos, double accuracy_m, nd_time_ms_t now);

/**
 * User "Accept GNSS": trust the current GNSS fix (re-anchor EP, r = r_fix,
 * state TRUSTED). Checks keep running, so a GNSS that still fails a reject
 * check other than G3 is rejected again on the next step.
 * @return ND_OK; ND_ERR_STATE in UNKNOWN (boot rule: 60 s clean first) or
 *         without a fresh GNSS fix.
 */
nd_err_t nc_accept_gnss(nc_t *nc, nd_time_ms_t now);

/**
 * Start a DR leg from the current fix (6.7). A running leg of >= 60 s is
 * finished first (ND_EV_DR_LEG_DONE). @return ND_ERR_STATE unless TRUSTED
 * with a fresh fix and heading.
 */
nd_err_t nc_start_dr_leg(nc_t *nc, nd_time_ms_t now);

/**
 * Position from a second GNSS for G9 (used only with cfg.has_second_gnss).
 * Counts as present for g1_susp_s after `t`.
 */
void nc_second_gnss(nc_t *nc, nd_pos_t pos, nd_time_ms_t t);

/* ---- Getters ------------------------------------------------------------- */
nd_integrity_t  nc_state(const nc_t *nc);
nc_check_bits_t nc_check_bits(const nc_t *nc);
uint32_t        nc_flags(const nc_t *nc);
void            nc_get_status(const nc_t *nc, nc_status_t *out);
/** EP position and r(t) (m). @return false if there is no valid EP. Either pointer may be NULL. */
bool            nc_get_ep(const nc_t *nc, nd_pos_t *pos, double *r_m);
/** Current set (rad, towards), drift (m/s). @return false if never estimated. Pointers may be NULL. */
bool            nc_get_current(const nc_t *nc, double *set, double *drift, bool *low_conf);
/** GNSS - EP offset (distance m, bearing EP -> GNSS rad). @return false if unknown. */
bool            nc_get_gnss_ep_offset(const nc_t *nc, double *dist_m, double *brg);
void            nc_get_dr_leg(const nc_t *nc, nc_leg_info_t *out);
/** Finished legs, newest first. @return number copied (<= max, <= NC_LEG_HIST). */
int             nc_get_leg_history(const nc_t *nc, nc_leg_result_t *out, int max);
/** Median ep_err_pct over the finished legs, NAN if none. */
double          nc_leg_median_pct(const nc_t *nc);
/** UTC now from navcore's clock (6.8). 0 = unknown. `src` may be NULL. */
nd_utc_ms_t     nc_utc_now(const nc_t *nc, nd_time_ms_t now, nc_clock_src_t *src);
nc_wind_src_t   nc_wind_source(const nc_t *nc);
/** Short name of a state ("TRUSTED", ...). */
const char     *nc_state_name(nd_integrity_t s);

#ifdef __cplusplus
}
#endif

