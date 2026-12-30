#include "nd_fields.h"

/* Staleness defaults from SPEC §3.3: nav 5 s, environment 30 s, Victron 60 s. */
#define NAV   5000u
#define ENV  30000u
#define VIC  60000u
#define SLOW 300000u
#define TAG  180000u   /* RuuviTags are heard only every few seconds, and weakly (F-RUU-7) */

static const nd_field_info_t s_info[ND_F_COUNT] = {
    [ND_F_GNSS_LAT]            = {"gnss_lat", "deg", NAV},
    [ND_F_GNSS_LON]            = {"gnss_lon", "deg", NAV},
    [ND_F_GNSS_SOG]            = {"gnss_sog", "m/s", NAV},
    [ND_F_GNSS_COG]            = {"gnss_cog", "rad", NAV},
    [ND_F_GNSS_FIX_TYPE]       = {"gnss_fix", "", NAV},
    [ND_F_GNSS_SATS]           = {"gnss_sats", "", NAV},
    [ND_F_GNSS_HDOP]           = {"gnss_hdop", "", NAV},
    [ND_F_GNSS_PDOP]           = {"gnss_pdop", "", NAV},
    [ND_F_GNSS_ALT]            = {"gnss_alt", "m", NAV},
    [ND_F_GNSS_UTC]            = {"gnss_utc", "ms", NAV},
    [ND_F_GNSS_SATS_VIEW]      = {"gnss_sats_view", "", ENV},
    [ND_F_GNSS_SNR_MIN]        = {"gnss_snr_min", "dBHz", ENV},
    [ND_F_GNSS_SNR_MAX]        = {"gnss_snr_max", "dBHz", ENV},

    [ND_F_HDG_MAG]             = {"hdg_mag", "rad", NAV},
    [ND_F_HDG_TRUE_SENSOR]     = {"hdg_true_sensor", "rad", NAV},
    [ND_F_VARIATION_SENSOR]    = {"var_sensor", "rad", SLOW},
    [ND_F_DEVIATION_SENSOR]    = {"dev_sensor", "rad", NAV},
    [ND_F_ROT]                 = {"rot", "rad/s", NAV},
    [ND_F_ROLL]                = {"roll", "rad", NAV},
    [ND_F_PITCH]               = {"pitch", "rad", NAV},

    [ND_F_STW]                 = {"stw", "m/s", NAV},
    [ND_F_LOG_TOTAL]           = {"log_total", "m", ENV},
    [ND_F_LOG_TRIP]            = {"log_trip", "m", ENV},
    [ND_F_DEPTH_TRANSDUCER]    = {"depth_xdcr", "m", NAV},
    [ND_F_DEPTH_OFFSET_SENSOR] = {"depth_offset", "m", ENV},
    [ND_F_WATER_TEMP]          = {"water_temp", "K", ENV},
    [ND_F_AIR_TEMP]            = {"air_temp", "K", TAG},
    [ND_F_PRESSURE]            = {"pressure", "Pa", TAG},

    [ND_F_AWA]                 = {"awa", "rad", NAV},
    [ND_F_AWS]                 = {"aws", "m/s", NAV},
    [ND_F_TWA_EXT]             = {"twa_orca", "rad", NAV},
    [ND_F_TWS_EXT]             = {"tws_orca", "m/s", NAV},
    [ND_F_TWD_EXT]             = {"twd_orca", "rad", NAV},
    [ND_F_GWS_EXT]             = {"gws_orca", "m/s", NAV},
    [ND_F_GWD_EXT]             = {"gwd_orca", "rad", NAV},

    [ND_F_N2K_SYS_UTC]         = {"sys_utc", "ms", ENV},
    [ND_F_AIS_BASE_UTC]        = {"ais_base_utc", "ms", SLOW},

    [ND_F_HDG_TRUE]            = {"hdg_true", "rad", NAV},
    [ND_F_VARIATION]           = {"var", "rad", SLOW},
    [ND_F_TWS]                 = {"tws", "m/s", NAV},
    [ND_F_TWA]                 = {"twa", "rad", NAV},
    [ND_F_TWD]                 = {"twd", "rad", NAV},
    [ND_F_GWS]                 = {"gws", "m/s", NAV},
    [ND_F_GWD]                 = {"gwd", "rad", NAV},
    [ND_F_VMG]                 = {"vmg", "m/s", NAV},
    [ND_F_DEPTH_KEEL]          = {"depth_keel", "m", NAV},
    [ND_F_DEPTH_SURFACE]       = {"depth_surface", "m", NAV},
    [ND_F_BEST_LAT]            = {"lat", "deg", NAV},
    [ND_F_BEST_LON]            = {"lon", "deg", NAV},
    [ND_F_BEST_SOG]            = {"sog", "m/s", NAV},
    [ND_F_BEST_COG]            = {"cog", "rad", NAV},
    [ND_F_EP_LAT]              = {"ep_lat", "deg", NAV},
    [ND_F_EP_LON]              = {"ep_lon", "deg", NAV},
    [ND_F_EP_RADIUS]           = {"ep_radius", "m", NAV},
    [ND_F_GNSS_EP_DIST]        = {"gnss_ep_dist", "m", NAV},
    [ND_F_CURRENT_SET]         = {"cur_set", "rad", SLOW},
    [ND_F_CURRENT_DRIFT]       = {"cur_drift", "m/s", SLOW},
    [ND_F_INTEGRITY_STATE]     = {"integrity", "", NAV},

    [ND_F_HOUSE_V]             = {"house_v", "V", VIC},
    [ND_F_HOUSE_I]             = {"house_i", "A", VIC},
    [ND_F_HOUSE_SOC]           = {"house_soc", "", VIC},
    [ND_F_HOUSE_CONSUMED_AH]   = {"house_ah", "Ah", VIC},
    [ND_F_HOUSE_TTG]           = {"house_ttg", "s", VIC},
    [ND_F_HOUSE_ALARM]         = {"house_alarm", "", VIC},
    [ND_F_STARTER_V]           = {"starter_v", "V", VIC},
    [ND_F_ORION_STATE]         = {"orion_state", "", VIC},
    [ND_F_ORION_ERROR]         = {"orion_err", "", VIC},
    [ND_F_ORION_OFF_REASON]    = {"orion_off", "", VIC},
    [ND_F_ORION_IN_V]          = {"orion_in_v", "V", VIC},
    [ND_F_ORION_IN_I]          = {"orion_in_i", "A", VIC},
    [ND_F_ORION_OUT_V]         = {"orion_out_v", "V", VIC},
    [ND_F_ORION_OUT_I]         = {"orion_out_i", "A", VIC},
    [ND_F_CHG_STATE]           = {"chg_state", "", VIC},
    [ND_F_CHG_ERROR]           = {"chg_err", "", VIC},
    [ND_F_CHG_V]               = {"chg_v", "V", VIC},
    [ND_F_CHG_I]               = {"chg_i", "A", VIC},
    [ND_F_CHG_TEMP]            = {"chg_temp", "K", VIC},
    [ND_F_CHG_AC_I]            = {"chg_ac_i", "A", VIC},

    [ND_F_ENGINE_STATE]        = {"engine", "", VIC},
    [ND_F_ENGINE_RUN_S]        = {"engine_run", "s", VIC},

    [ND_F_AIR_RH]              = {"air_rh", "", TAG},
    [ND_F_CABIN_TEMP]          = {"cabin_temp", "K", TAG},
    [ND_F_CABIN_RH]            = {"cabin_rh", "", TAG},
    [ND_F_PRESSURE_3H]         = {"pressure_3h", "Pa", SLOW},
};

static const nd_field_info_t s_unknown = {"?", "", NAV};

const nd_field_info_t *nd_field_info(nd_field_t f)
{
    if ((unsigned)f >= ND_F_COUNT || s_info[f].key == NULL) {
        return &s_unknown;
    }
    return &s_info[f];
}
