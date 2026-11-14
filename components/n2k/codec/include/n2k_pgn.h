/**
 * @file n2k_pgn.h
 * @brief Typed decoders for every PGN listed in SPEC section 4.1.
 *
 * Conventions:
 *  - SI units (m, m/s, rad, rad/s, K, Pa, s). Latitude/longitude in degrees
 *    (nd_types.h).
 *  - "Not available" (all-ones / 0x7FFF... patterns, and the "error" code just
 *    below it) becomes NAN for floating point fields and `*_valid == false`
 *    (or a documented sentinel) for integer fields.
 *  - Bearings (heading, COG, absolute wind direction) are normalised to
 *    [0, 2*pi). Angles relative to the boat (apparent / boat / water
 *    referenced wind angle) are normalised to (-pi, pi], starboard positive.
 *  - Strings are NUL-terminated ASCII (bytes >= 0x80 become '?'), trailing
 *    spaces / '@' / NUL / 0xFF padding removed. An empty string means "not
 *    available".
 *  - Payloads shorter than the canboat length are accepted where trailing
 *    fields are optional; missing bytes read as "not available".
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "nd_types.h"
#include "n2k_frame.h"
#include "n2k_name.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Enumerations (values as on the wire, canboat 9.2.0) -------------------- */

/** DIRECTION_REFERENCE (127250, 129026). */
typedef enum {
    N2K_DIR_TRUE     = 0,
    N2K_DIR_MAGNETIC = 1,
    N2K_DIR_ERROR    = 2,
    N2K_DIR_NA       = 3
} n2k_dir_ref_t;

/**
 * WIND_REFERENCE (130306). canboat has one value for "true, ground referenced
 * to north" (0); there is no separate "true north" and "true ground", so
 * N2K_WIND_TRUE_NORTH covers both (SPEC F-WIND-2a).
 * 3 and 4 give the true wind angle relative to the boat.
 */
typedef enum {
    N2K_WIND_TRUE_NORTH = 0,   /**< true, ground referenced to north (angle is a bearing) */
    N2K_WIND_MAGNETIC   = 1,   /**< ground referenced to magnetic north (angle is a bearing) */
    N2K_WIND_APPARENT   = 2,   /**< apparent, relative to the bow */
    N2K_WIND_TRUE_BOAT  = 3,   /**< true, boat referenced (relative to the bow) */
    N2K_WIND_TRUE_WATER = 4,   /**< true, water referenced (relative to the bow) */
    N2K_WIND_REF_NA     = 255  /**< reserved / error / not available */
} n2k_wind_ref_t;

/** WATER_REFERENCE (128259 speed type, i.e. the sensor kind). 255 = not available. */
typedef enum {
    N2K_SPEED_PADDLE_WHEEL = 0,
    N2K_SPEED_PITOT        = 1,
    N2K_SPEED_DOPPLER      = 2,
    N2K_SPEED_CORRELATION  = 3,
    N2K_SPEED_ELECTRO_MAG  = 4,
    N2K_SPEED_TYPE_NA      = 255
} n2k_speed_type_t;

/** GNS_METHOD (129029). */
typedef enum {
    N2K_GNSS_NO_FIX   = 0,
    N2K_GNSS_FIX      = 1,
    N2K_GNSS_DGNSS    = 2,
    N2K_GNSS_PRECISE  = 3,
    N2K_GNSS_RTK_FIX  = 4,
    N2K_GNSS_RTK_FLOAT = 5,
    N2K_GNSS_ESTIMATED = 6,
    N2K_GNSS_MANUAL   = 7,
    N2K_GNSS_SIMULATE = 8,
    N2K_GNSS_METHOD_NA = 255
} n2k_gnss_method_t;

/** AIS station class a message came from. */
typedef enum {
    N2K_AIS_CLASS_UNKNOWN = 0,
    N2K_AIS_CLASS_A,
    N2K_AIS_CLASS_B,
    N2K_AIS_CLASS_ATON,
    N2K_AIS_CLASS_BASE
} n2k_ais_class_t;

/* ---- Per-PGN message structs ------------------------------------------------- */

/** 59904 ISO Request. */
typedef struct {
    uint32_t requested_pgn;
} n2k_iso_request_t;

/** 60928 ISO Address Claim. The sender's address is in n2k_msg_t.id.source. */
typedef struct {
    n2k_name_t name;
} n2k_address_claim_t;

/** 126992 System Time. */
typedef struct {
    uint8_t      sid;           /**< 255 = not available */
    uint8_t      time_source;   /**< 0 GPS, 1 GLONASS, 2 radio, 3 cesium, 4 rubidium, 5 crystal; 15 = n/a */
    bool         utc_valid;
    nd_utc_ms_t  utc_ms;        /**< ms since 1970-01-01; meaningful only if utc_valid */
} n2k_system_time_t;

/** 126993 Heartbeat. */
typedef struct {
    double   interval_s;        /**< data transmit offset, NAN if n/a */
    uint8_t  sequence;
    uint8_t  controller1_state; /**< 0 error active, 1 error passive, 2 bus off, 3 n/a */
    uint8_t  controller2_state;
    uint8_t  equipment_status;  /**< 0 operational, 1 fault, 3 n/a */
} n2k_heartbeat_t;

#define N2K_STR_MAX 33          /**< 32 chars + NUL */

/** 126996 Product Information. */
typedef struct {
    double   n2k_version;       /**< e.g. 1.21; NAN if n/a */
    bool     product_code_valid;
    uint16_t product_code;
    char     model_id[N2K_STR_MAX];
    char     software_version[N2K_STR_MAX];
    char     model_version[N2K_STR_MAX];
    char     serial[N2K_STR_MAX];
    uint8_t  certification_level;   /**< 255 = n/a */
    uint8_t  load_equivalency;      /**< 255 = n/a; units of 50 mA */
} n2k_product_info_t;

/** 127250 Vessel Heading. */
typedef struct {
    uint8_t       sid;
    double        heading_rad;     /**< [0, 2pi) or NAN */
    double        deviation_rad;   /**< signed, NAN if n/a */
    double        variation_rad;   /**< signed, east positive, NAN if n/a */
    n2k_dir_ref_t reference;       /**< true / magnetic */
} n2k_heading_t;

/** 127251 Rate of Turn. */
typedef struct {
    uint8_t sid;
    double  rate_rads;             /**< rad/s, starboard positive, NAN if n/a */
} n2k_rot_t;

/** 127257 Attitude. Values and signs exactly as sent by the device. */
typedef struct {
    uint8_t sid;
    double  yaw_rad;
    double  pitch_rad;
    double  roll_rad;
} n2k_attitude_t;

/** 127258 Magnetic Variation. */
typedef struct {
    uint8_t  sid;
    uint8_t  source;               /**< 0 manual, 1 chart, 2 table, 3 calculation, 4..9 WMM 2000..2025; 15 = n/a */
    bool     age_valid;
    uint16_t age_days;             /**< days since 1970-01-01 of the model/date */
    double   variation_rad;        /**< signed, east positive, NAN if n/a */
} n2k_variation_t;

/** 128259 Speed, Water Referenced. */
typedef struct {
    uint8_t          sid;
    double           stw_mps;      /**< speed through water, NAN if n/a */
    double           sog_mps;      /**< ground referenced speed field, NAN if n/a (usually not sent) */
    n2k_speed_type_t type;         /**< sensor type; N2K_SPEED_TYPE_NA if not available */
    uint8_t          direction;    /**< 4-bit speed direction, 15 = n/a */
} n2k_speed_t;

/** 128267 Water Depth. */
typedef struct {
    uint8_t sid;
    double  depth_m;               /**< below transducer, NAN if n/a */
    double  offset_m;              /**< transducer offset, signed, NAN if n/a */
    double  range_m;               /**< maximum range, NAN if n/a */
} n2k_depth_t;

/** 128275 Distance Log. */
typedef struct {
    bool         utc_valid;
    nd_utc_ms_t  utc_ms;
    double       total_m;          /**< NAN if n/a */
    double       trip_m;           /**< NAN if n/a */
} n2k_dist_log_t;

/** 129025 Position, Rapid Update. */
typedef struct {
    double lat_deg;                /**< NAN if n/a */
    double lon_deg;
} n2k_pos_rapid_t;

/** 129026 COG & SOG, Rapid Update. */
typedef struct {
    uint8_t       sid;
    n2k_dir_ref_t cog_reference;
    double        cog_rad;         /**< [0, 2pi) or NAN */
    double        sog_mps;         /**< NAN if n/a */
} n2k_cog_sog_t;

/** 129029 GNSS Position Data (reference-station list not decoded). */
typedef struct {
    uint8_t      sid;
    bool         utc_valid;
    nd_utc_ms_t  utc_ms;           /**< date + time of day */
    double       lat_deg;          /**< NAN if n/a */
    double       lon_deg;
    double       altitude_m;       /**< NAN if n/a */
    uint8_t      gnss_type;        /**< GNS: 0 GPS, 1 GLONASS, 2 GPS+GLONASS, ... 8 Galileo; 15 = n/a */
    uint8_t      method;           /**< n2k_gnss_method_t value; 15 = n/a */
    bool         has_fix;          /**< method is GNSS fix, DGNSS, precise or RTK */
    uint8_t      integrity;        /**< 0 none, 1 safe, 2 caution, 3 unsafe */
    bool         sats_valid;
    uint8_t      sats;             /**< number of satellites used */
    double       hdop;             /**< NAN if n/a */
    double       pdop;
    double       geoid_sep_m;
    bool         ref_stations_valid;
    uint8_t      ref_stations;     /**< number of reference stations */
    double       dgnss_age_s;      /**< NAN if n/a */
} n2k_gnss_pos_t;

/** 129539 GNSS DOPs. */
typedef struct {
    uint8_t sid;
    uint8_t desired_mode;          /**< 0 1D, 1 2D, 2 3D, 3 auto, 4 reserved, 5 error; 7 = n/a */
    uint8_t actual_mode;
    double  hdop;
    double  vdop;
    double  tdop;
} n2k_gnss_dops_t;

#define N2K_MAX_SATS 20

/** One satellite of 129540. */
typedef struct {
    uint8_t prn;
    double  elevation_rad;         /**< NAN if n/a */
    double  azimuth_rad;           /**< NAN if n/a */
    double  snr_db;                /**< dB-Hz, NAN if n/a */
    uint8_t status;                /**< 0 not tracked, 1 tracked, 2 used, 3..5 same with differential; 15 = n/a */
    uint8_t system;                /**< 0 GPS, 1 GLONASS, 2 Galileo, 3 BeiDou, 4 QZSS; 15 = n/a */
} n2k_gnss_sat_t;

/** 129540 GNSS Satellites in View, with a summary for the SNR pattern check (G10). */
typedef struct {
    uint8_t         sid;
    bool            in_view_valid;
    uint8_t         sats_in_view;  /**< count announced by the device */
    uint8_t         count;         /**< entries stored in sat[] (<= N2K_MAX_SATS) */
    uint8_t         n_used;        /**< entries with status 2 or 5 (used in the solution) */
    uint8_t         n_snr;         /**< entries with a valid SNR */
    double          snr_min_db;    /**< over entries with valid SNR; NAN if none */
    double          snr_max_db;
    double          snr_mean_db;
    n2k_gnss_sat_t  sat[N2K_MAX_SATS];
} n2k_gnss_sats_t;

/** 130306 Wind Data. */
typedef struct {
    uint8_t        sid;
    double         speed_mps;      /**< NAN if n/a */
    double         angle_rad;      /**< relative refs: (-pi, pi]; ground/magnetic refs: [0, 2pi); NAN if n/a */
    n2k_wind_ref_t reference;
    bool           angle_relative; /**< true when angle_rad is relative to the bow */
} n2k_wind_t;

/** 130310 Environmental Parameters (obsolete layout). */
typedef struct {
    uint8_t sid;
    double  water_temp_k;
    double  air_temp_k;
    double  pressure_pa;
} n2k_env_old_t;

/** 130311 Environmental Parameters. */
typedef struct {
    uint8_t sid;
    uint8_t temperature_source;    /**< TEMPERATURE_SOURCE (0 sea, 1 outside, 2 inside, ...); 63 = n/a */
    uint8_t humidity_source;       /**< 0 inside, 1 outside; 3 = n/a */
    double  temperature_k;
    double  humidity_pct;
    double  pressure_pa;
} n2k_env_t;

/** 130312 Temperature and 130316 Temperature, Extended Range. */
typedef struct {
    uint8_t sid;
    uint8_t instance;
    uint8_t source;                /**< TEMPERATURE_SOURCE: 0 sea, 1 outside, 2 inside, 3 engine room, ... */
    double  temperature_k;
    double  set_temperature_k;
} n2k_temperature_t;

/** 130314 Actual Pressure. */
typedef struct {
    uint8_t sid;
    uint8_t instance;
    uint8_t source;                /**< PRESSURE_SOURCE: 0 atmospheric, 1 water, ... */
    double  pressure_pa;           /**< signed, NAN if n/a */
} n2k_pressure_t;

/* ---- AIS ---------------------------------------------------------------------- */

#define N2K_AIS_NAME_MAX   21   /**< 20 chars + NUL */
#define N2K_AIS_CALL_MAX    8   /**< 7 chars + NUL */
#define N2K_AIS_DEST_MAX   21
#define N2K_AIS_ATON_NAME_MAX 36

/**
 * 129038 Class A / 129039 Class B / 129040 Class B Extended position report.
 * Fields that a PGN does not carry keep their "not available" default.
 */
typedef struct {
    n2k_ais_class_t cls;
    uint8_t  message_id;           /**< AIS message type 1..3, 18, 19 */
    uint8_t  repeat;
    uint32_t mmsi;
    double   lat_deg;              /**< NAN if n/a */
    double   lon_deg;
    bool     accuracy_high;        /**< position accuracy flag */
    bool     raim;
    uint8_t  timestamp_s;          /**< UTC second of the report; 60 = n/a, 61 manual, 62 DR, 63 inoperative */
    double   cog_rad;              /**< [0, 2pi) or NAN */
    double   sog_mps;              /**< NAN if n/a */
    double   heading_rad;          /**< true heading [0, 2pi) or NAN */
    double   rot_rads;             /**< rate of turn (129038 only), NAN if n/a */
    bool     nav_status_valid;     /**< 129038 only; false when 15 (not defined) */
    uint8_t  nav_status;           /**< 0 under way engine, 1 anchor, 2 NUC, 3 restricted, 4 draught, 5 moored,
                                        6 aground, 7 fishing, 8 sailing, 14 AIS-SART */
    uint8_t  special_maneuver;     /**< 129038 only */
    bool     unit_cs;              /**< 129039: carrier-sense unit (true) / SOTDMA (false) */
    /* 129040 only: */
    bool     ship_type_valid;
    uint8_t  ship_type;            /**< AIS ship and cargo type 0..99 */
    double   length_m;             /**< NAN if n/a (also when 0) */
    double   beam_m;
    double   ref_stbd_m;           /**< position reference from starboard edge */
    double   ref_bow_m;            /**< position reference from bow */
    char     name[N2K_AIS_NAME_MAX];
} n2k_ais_pos_t;

/** 129041 AIS Aids to Navigation (AtoN) Report. */
typedef struct {
    uint32_t mmsi;
    double   lat_deg;
    double   lon_deg;
    bool     accuracy_high;
    bool     raim;
    uint8_t  timestamp_s;
    double   length_m;             /**< dimension A+B; NAN if n/a */
    double   beam_m;               /**< dimension C+D */
    double   ref_stbd_m;
    double   ref_north_m;          /**< from the true north facing edge */
    uint8_t  aton_type;            /**< 0..31, ATON_TYPE (canboat) */
    bool     off_position;
    bool     virtual_aton;         /**< virtual AtoN flag */
    bool     assigned_mode;
    char     name[N2K_AIS_ATON_NAME_MAX];
} n2k_ais_aton_t;

/** 129793 AIS UTC and Date Report (base station). */
typedef struct {
    uint32_t mmsi;
    double   lat_deg;
    double   lon_deg;
    bool     accuracy_high;
    bool     raim;
    bool     utc_valid;            /**< position date and time both valid */
    nd_utc_ms_t utc_ms;            /**< UTC from the base station */
    uint8_t  gnss_type;            /**< POSITION_FIX_DEVICE; 15 = n/a */
} n2k_ais_utc_t;

/**
 * 129794 Class A static & voyage / 129809 Class B static part A (name) /
 * 129810 Class B static part B (type, call sign, dimensions).
 * Fields a PGN does not carry keep the "n/a" default (empty string, NAN, 0, false).
 */
typedef struct {
    n2k_ais_class_t cls;
    uint8_t  message_id;
    uint32_t mmsi;
    uint32_t imo;                  /**< 0 = n/a (129794 only) */
    char     call_sign[N2K_AIS_CALL_MAX];
    char     name[N2K_AIS_NAME_MAX];
    bool     ship_type_valid;
    uint8_t  ship_type;            /**< AIS ship and cargo type */
    double   length_m;             /**< NAN if n/a (also when 0) */
    double   beam_m;
    double   ref_stbd_m;
    double   ref_bow_m;
    bool     eta_valid;            /**< 129794 only */
    nd_utc_ms_t eta_utc_ms;
    double   draft_m;              /**< 129794 only; NAN if n/a */
    char     destination[N2K_AIS_DEST_MAX];
    uint32_t mothership_mmsi;      /**< 129810 only; 0 = none */
    char     vendor_id[N2K_AIS_CALL_MAX]; /**< 129810 only */
} n2k_ais_static_t;

/* ---- Tagged union ---------------------------------------------------------------- */

typedef enum {
    N2K_K_UNKNOWN = 0,
    N2K_K_ISO_REQUEST,      /* 59904 */
    N2K_K_ADDRESS_CLAIM,    /* 60928 */
    N2K_K_SYSTEM_TIME,      /* 126992 */
    N2K_K_HEARTBEAT,        /* 126993 */
    N2K_K_PRODUCT_INFO,     /* 126996 */
    N2K_K_HEADING,          /* 127250 */
    N2K_K_ROT,              /* 127251 */
    N2K_K_ATTITUDE,         /* 127257 */
    N2K_K_VARIATION,        /* 127258 */
    N2K_K_SPEED,            /* 128259 */
    N2K_K_DEPTH,            /* 128267 */
    N2K_K_DIST_LOG,         /* 128275 */
    N2K_K_POS_RAPID,        /* 129025 */
    N2K_K_COG_SOG,          /* 129026 */
    N2K_K_GNSS_POS,         /* 129029 */
    N2K_K_GNSS_DOPS,        /* 129539 */
    N2K_K_GNSS_SATS,        /* 129540 */
    N2K_K_AIS_POS,          /* 129038, 129039, 129040 */
    N2K_K_AIS_ATON,         /* 129041 */
    N2K_K_AIS_UTC,          /* 129793 */
    N2K_K_AIS_STATIC,       /* 129794, 129809, 129810 */
    N2K_K_WIND,             /* 130306 */
    N2K_K_ENV_OLD,          /* 130310 */
    N2K_K_ENV,              /* 130311 */
    N2K_K_TEMPERATURE,      /* 130312, 130316 */
    N2K_K_PRESSURE          /* 130314 */
} n2k_kind_t;

/** Result of n2k_decode(): `kind` selects the union member; `pgn` is the source PGN. */
typedef struct {
    n2k_kind_t kind;
    uint32_t   pgn;
    union {
        n2k_iso_request_t   iso_request;
        n2k_address_claim_t address_claim;
        n2k_system_time_t   system_time;
        n2k_heartbeat_t     heartbeat;
        n2k_product_info_t  product_info;
        n2k_heading_t       heading;
        n2k_rot_t           rot;
        n2k_attitude_t      attitude;
        n2k_variation_t     variation;
        n2k_speed_t         speed;
        n2k_depth_t         depth;
        n2k_dist_log_t      dist_log;
        n2k_pos_rapid_t     pos_rapid;
        n2k_cog_sog_t       cog_sog;
        n2k_gnss_pos_t      gnss_pos;
        n2k_gnss_dops_t     gnss_dops;
        n2k_gnss_sats_t     gnss_sats;
        n2k_ais_pos_t       ais_pos;
        n2k_ais_aton_t      ais_aton;
        n2k_ais_utc_t       ais_utc;
        n2k_ais_static_t    ais_static;
        n2k_wind_t          wind;
        n2k_env_old_t       env_old;
        n2k_env_t           env;
        n2k_temperature_t   temperature;
        n2k_pressure_t      pressure;
    } u;
} n2k_decoded_t;

/**
 * Decode a complete message.
 *
 * @return ND_OK            decoded
 *         ND_ERR_NOT_FOUND PGN not decoded by this firmware (out->kind = N2K_K_UNKNOWN)
 *         ND_ERR_FORMAT    payload too short for the PGN
 *         ND_ERR_RANGE     AIS message whose MMSI is not available (out is filled otherwise)
 *         ND_ERR_ARG       null argument
 */
nd_err_t n2k_decode(const n2k_msg_t *msg, n2k_decoded_t *out);

/** True when n2k_decode() handles the PGN. */
bool n2k_pgn_is_decoded(uint32_t pgn);

/** Short name of a decoded PGN, NULL if not decoded. */
const char *n2k_pgn_name(uint32_t pgn);

/**
 * Convert a days-since-1970 date and a time of day in seconds to UTC ms.
 * Exposed for tests and for the bus layer.
 */
nd_utc_ms_t n2k_utc_from_days_seconds(uint32_t days, double seconds);

#ifdef __cplusplus
}
#endif
