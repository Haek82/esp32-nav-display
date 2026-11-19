/**
 * @file wx_parse.h
 * @brief Streaming parser for the saved FMI files (SPEC section 17, task W5).
 *
 * Pure C, no malloc, no recursion, no ESP-IDF. The caller feeds the file in chunks of any size
 * (1 byte .. whole file); the XML is never held in RAM. One wx_parser_t is one parse of one
 * file: init, feed..., finish, read the result, (re)init for the next file. Not thread safe.
 *
 * Supported files (details in README.md):
 *  - WX_KIND_FORECAST: FMI WFS multipointcoverage, 6 columns WindSpeedMS, WindGust, WindDirection,
 *    Pressure, Precipitation1h, Temperature.
 *  - WX_KIND_WAVES: same format, 3 columns SigWaveHeight, WaveDirection, WavePeriod.
 *  - WX_KIND_CAP: one FMI CAP warning file (en-GB info), relevance for a position.
 *  - WX_KIND_RSS: FMI warnings RSS list, links of the sea warnings.
 *  - WX_KIND_OBS: FMI station observations (multipointcoverage, 5 columns ws_10min, wg_10min, wd_10min,
 *    t2m, p_sea, several stations): stations within a radius of the position, nearest first.
 * An HTTP 400 ExceptionReport is recognised for every kind (WX_ERR_EXCEPTION).
 * A file that ends before its root element closes is WX_ERR_TRUNCATED: never a partial result.
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WX_KIND_FORECAST = 0,
    WX_KIND_WAVES,
    WX_KIND_CAP,
    WX_KIND_RSS,
    WX_KIND_OBS
} wx_kind_t;

typedef enum {
    WX_OK = 0,
    WX_ERR_XML,          /**< malformed XML (bad nesting, too deep, unterminated token) */
    WX_ERR_TRUNCATED,    /**< the file ended before the root element closed */
    WX_ERR_EXCEPTION,    /**< FMI ExceptionReport; text in wx_parser_error_text() */
    WX_ERR_FORMAT,       /**< structure not as expected (missing part, column names differ) */
    WX_ERR_ROWS,         /**< positions and tuple row counts differ, or ragged rows */
    WX_ERR_TOO_MANY,     /**< more than WX_MAX_ROWS rows */
    WX_ERR_VALUE,        /**< unparsable number or time */
    WX_ERR_NO_EN         /**< CAP file without an en-GB info */
} wx_status_t;

/* ---------------------------------------------------------------------------------------------
 * Forecast / wave series
 * ------------------------------------------------------------------------------------------- */
#define WX_MAX_ROWS 73
#define WX_MAX_COLS 6

/* Forecast columns (WX_KIND_FORECAST), scale in wx_series_t.scale[]: 10, 10, 1, 10, 10, 10 */
#define WX_FC_WIND   0   /**< m/s x10 */
#define WX_FC_GUST   1   /**< m/s x10 */
#define WX_FC_WDIR   2   /**< degrees (from) */
#define WX_FC_PRES   3   /**< hPa x10 */
#define WX_FC_RAIN   4   /**< mm per hour x10 */
#define WX_FC_TEMP   5   /**< deg C x10 */
/* Wave columns (WX_KIND_WAVES), scale 100, 1, 10 */
#define WX_WV_HEIGHT 0   /**< m x100 */
#define WX_WV_DIR    1   /**< degrees (from) */
#define WX_WV_PERIOD 2   /**< s x10 */

/** One hourly row. v[col] is meaningful only when bit col of `missing` is 0. 20 bytes. */
typedef struct {
    uint32_t t;                  /**< UTC seconds */
    int16_t  v[WX_MAX_COLS];     /**< value x scale[col], rounded */
    uint8_t  missing;            /**< bit per column: 1 = NaN / out of int16 range */
} wx_row_t;

typedef struct {
    wx_kind_t kind;
    uint8_t   ncols;             /**< 6 forecast, 3 waves */
    uint8_t   n;                 /**< rows 0..n-1 (n <= WX_MAX_ROWS) */
    uint16_t  scale[WX_MAX_COLS];/**< integer value / scale = physical value */
    uint32_t  analysis_utc;      /**< model analysis time, UTC seconds */
    wx_row_t  rows[WX_MAX_ROWS];
} wx_series_t;

static inline bool wx_row_has(const wx_row_t *r, unsigned col) { return !((r->missing >> col) & 1u); }
/** Physical value, or NAN when missing. */
static inline float wx_series_value(const wx_series_t *s, unsigned row, unsigned col)
{
    if (row >= s->n || col >= s->ncols || !wx_row_has(&s->rows[row], col)) return NAN;
    return (float)s->rows[row].v[col] / (float)s->scale[col];
}

/* ---------------------------------------------------------------------------------------------
 * CAP warning
 * ------------------------------------------------------------------------------------------- */
#define WX_HEADLINE_MAX 128   /**< bytes incl. NUL; cut at a UTF-8 boundary */
#define WX_AREA_NAME_MAX 40
#define WX_METAREA_MAX 8
#define WX_MAX_HIT_AREAS 4

typedef struct {
    char metarea[WX_METAREA_MAX];     /**< e.g. "B4W" */
    char name[WX_AREA_NAME_MAX];      /**< English areaDesc, UTF-8 */
} wx_hit_area_t;

typedef struct {
    bool     relevant;          /**< sea warning AND the position is inside >= 1 of its areas */
    bool     sea;               /**< eventCode starts with "sea" */
    char     event_code[20];    /**< e.g. "seaWind", "seaWaveHeight", "trafficWeather" */
    char     severity[12];      /**< "Moderate", "Severe", ... */
    char     color[10];         /**< "yellow", "orange", "red" */
    int16_t  wind_ms;           /**< parameter windIntensity (m/s), -1 when absent */
    int16_t  wave_dm;           /**< parameter waveHeight x10 (m), -1 when absent */
    uint32_t onset_utc;         /**< UTC seconds, 0 when absent */
    uint32_t expires_utc;       /**< UTC seconds, 0 when absent */
    char     headline[WX_HEADLINE_MAX];
    uint8_t  n_areas;           /**< all areas in the file */
    uint8_t  n_hit;             /**< hit areas stored in hit[] (<= WX_MAX_HIT_AREAS) */
    uint8_t  n_hit_total;       /**< hit areas found (may exceed WX_MAX_HIT_AREAS) */
    wx_hit_area_t hit[WX_MAX_HIT_AREAS];
    /* Nearest area (F-WX-1a): over all areas of a SEA warning, the one closest to the position. */
    float    near_km;           /**< 0 when the position is inside an area, else the distance to the nearest area edge;
                                 *   -1 when no area polygon was seen (non-sea file, or no polygons) */
    char     near_metarea[WX_METAREA_MAX];   /**< that area ("" when near_km < 0) */
    char     near_name[WX_AREA_NAME_MAX];
    bool     nearest;           /**< NOT set by the parser: the service sets it on a warning that is shown as
                                 *   "nearest area" (no warning area contains the position) */
} wx_cap_t;

/** A nearest-area warning is kept when its area is within this distance (km) of the position. */
#define WX_NEAR_KM 15.0f

/* ---------------------------------------------------------------------------------------------
 * RSS list
 * ------------------------------------------------------------------------------------------- */
#define WX_RSS_MAX_LINKS 6
#define WX_RSS_LINK_MAX 168   /**< bytes incl. NUL; longer links are skipped, never truncated */

typedef struct {
    uint8_t n;                  /**< links stored (<= WX_RSS_MAX_LINKS) */
    uint8_t n_total;            /**< matching items found (>= n) */
    uint8_t n_skipped_long;     /**< matching items whose link did not fit */
    char    link[WX_RSS_MAX_LINKS][WX_RSS_LINK_MAX];
} wx_rss_t;

/* ---------------------------------------------------------------------------------------------
 * Station observations (WX_KIND_OBS)
 * ------------------------------------------------------------------------------------------- */
#define WX_OBS_MAX       12   /**< stations kept (nearest first) */
#define WX_OBS_COLS      5
#define WX_OBS_NAME_MAX  32   /**< bytes incl. NUL; cut at a UTF-8 boundary */
#define WX_OBS_ROWS      8    /**< time steps per station the parser accepts (request: 5 at 10 min) */
#define WX_OBS_TRACK     64   /**< stations inside the radius the parser can follow (more are counted, not kept) */
#define WX_OBS_RADIUS_DEFAULT_NM 25.0f

#define WX_OB_WS   0   /**< 10 min mean wind, m/s x10 */
#define WX_OB_WG   1   /**< 10 min gust, m/s x10 */
#define WX_OB_WD   2   /**< wind direction, degrees (from) */
#define WX_OB_TEMP 3   /**< air temperature 2 m, deg C x10 */
#define WX_OB_PRES 4   /**< sea level pressure, hPa x10 */

typedef struct {
    char     name[WX_OBS_NAME_MAX];  /**< e.g. "Hanko Tvärminne", UTF-8 */
    uint32_t fmisid;                 /**< FMI station id (from gml:id "point-<fmisid>"), 0 = unknown */
    float    lat, lon;               /**< WGS-84 degrees */
    float    dist_nm;                /**< from the position given at init */
    uint16_t bearing;                /**< degrees true, 0..359, from the position to the station */
    uint8_t  missing;                /**< bit per field WX_OB_*: 1 = no valid value in any time step */
    int16_t  v[WX_OBS_COLS];         /**< latest valid value of each field x scale (see WX_OB_*) */
    uint32_t t[WX_OBS_COLS];         /**< UTC seconds of the time step that value belongs to */
} wx_obs_station_t;

typedef struct {
    uint8_t  n;                      /**< stations in st[] (<= WX_OBS_MAX), nearest first */
    uint8_t  n_total;                /**< stations inside the radius with any valid wind value (>= n; larger when more
                                      *   than WX_OBS_MAX qualify) */
    uint32_t obs_utc;                /**< newest time step of any value kept, 0 when n == 0 */
    float    radius_nm;
    wx_obs_station_t st[WX_OBS_MAX];
} wx_obs_t;

static inline bool wx_obs_has(const wx_obs_station_t *s, unsigned col) { return !((s->missing >> col) & 1u); }
/** Physical value of a field (m/s, degrees, deg C, hPa), NAN when missing. */
static inline float wx_obs_value(const wx_obs_station_t *s, unsigned col)
{
    static const float k_div[WX_OBS_COLS] = { 10.f, 10.f, 1.f, 10.f, 10.f };
    if (col >= WX_OBS_COLS || !wx_obs_has(s, col)) return NAN;
    return (float)s->v[col] / k_div[col];
}

/* ---------------------------------------------------------------------------------------------
 * Parser (state is private; the struct is public only so the caller can place it statically)
 * ------------------------------------------------------------------------------------------- */
#define WX_ERRTEXT_MAX 96
#define WX_TXT_MAX 192
#define WX_STACK_MAX 32

typedef struct {
    /* --- XML tokenizer --- */
    uint8_t  state, kind, status, depth, sink, ent_n, ent_ret;
    uint8_t  root_closed, exception, done_en, in_en, finished;
    uint8_t  stack[WX_STACK_MAX];
    char     name[44];
    uint8_t  name_n;
    char     attr[12];
    uint8_t  attr_n, attr_quote, attr_is_name, attr_is_id, selfclose, elem;
    char     aval[24];
    uint8_t  aval_n, aval_over, bang_n, cd_brk, dash_n;
    char     bang[8];
    char     ent[10];
    /* --- text / token sinks --- */
    char     txt[WX_TXT_MAX];
    uint16_t txt_n;
    uint8_t  txt_over;
    char     tok[24];
    uint8_t  tok_n;
    /* --- table parsing --- */
    uint8_t  col, have_analysis, fields_seen, fields_ok;
    uint16_t pos_tok, tup_tok, pos_rows, tup_rows;
    /* --- CAP / RSS --- */
    double   plat, plon;          /* the position being tested */
    double   v_lon, v_lat, f_lat, f_lon, p_lat, p_lon;
    double   kx;                  /* km per degree of longitude at the position (CAP distance) */
    double   poly_d2, area_d2;    /* squared km: nearest edge of this polygon / of this area */
    uint8_t  poly_n, poly_in, area_hit, have_lat, in_item, title_match, have_link, link_long;
    char     pname[16];
    char     area_name[WX_AREA_NAME_MAX];
    char     area_code[WX_METAREA_MAX];
    /* --- OBS (station observations) --- */
    uint32_t obs_id;              /* fmisid of the point being read */
    float    obs_radius;
    int32_t  prev_lat5, prev_lon5;/* position of the previous row in gmlcov:positions (1e-5 deg) */
    uint16_t obs_n_in;            /* stations inside the radius (also those beyond WX_OBS_TRACK) */
    uint8_t  obs_npt, obs_ngrp, obs_cur_g, obs_prev_valid, obs_have_data;
    /* --- result --- */
    union {
        wx_series_t series;
        wx_cap_t    cap;
        wx_rss_t    rss;
        struct {
            wx_obs_t obs;
            /* stations inside the radius (position in 1e-5 deg), flag bit0 = has a valid wind value */
            int32_t  pt_lat[WX_OBS_TRACK], pt_lon[WX_OBS_TRACK];
            uint8_t  pt_flag[WX_OBS_TRACK];
            /* row groups of gmlcov:positions in the order they appear: station (index into pt_*), first row, rows */
            uint8_t  g_pt[WX_OBS_TRACK];
            uint16_t g_row0[WX_OBS_TRACK];
            uint16_t g_n[WX_OBS_TRACK];
            /* kept stations (same order as obs.st): index into pt_*, time of each of their rows */
            uint8_t  k_pt[WX_OBS_MAX];
            uint32_t k_t[WX_OBS_MAX][WX_OBS_ROWS];
        } o;
    } r;
    char     errtext[WX_ERRTEXT_MAX];
} wx_parser_t;

/**
 * Start a parse. lat/lon (WGS-84 degrees) are used by WX_KIND_CAP only (the BEST position).
 */
void wx_parser_init(wx_parser_t *p, wx_kind_t kind, double lat, double lon);

/** WX_KIND_OBS only: station radius in NM (default 25). Call after wx_parser_init, before the first feed. */
void wx_parser_set_radius_nm(wx_parser_t *p, float nm);

/**
 * Great-circle distance (NM) and initial bearing (degrees true, 0..359) from point 1 to point 2.
 * Exposed for the host tests and for the request bounding box helper.
 */
void wx_geo_dist_bearing(double lat1, double lon1, double lat2, double lon2, float *dist_nm, uint16_t *bearing);

/**
 * Feed bytes. Returns WX_OK while the parse is healthy (result not yet valid) or the first error;
 * after an error further feeds return the same error and do nothing.
 */
wx_status_t wx_parser_feed(wx_parser_t *p, const void *data, size_t len);

/**
 * End of input. Returns WX_OK only when the document is complete and consistent; only then the
 * result accessors return non-NULL. WX_ERR_TRUNCATED when the file ended early.
 */
wx_status_t wx_parser_finish(wx_parser_t *p);

/** Results (valid after finish == WX_OK, until the next init). NULL otherwise or for another kind. */
const wx_series_t *wx_parser_series(const wx_parser_t *p);
const wx_cap_t    *wx_parser_cap(const wx_parser_t *p);
const wx_rss_t    *wx_parser_rss(const wx_parser_t *p);
const wx_obs_t    *wx_parser_obs(const wx_parser_t *p);

/** First ExceptionText of an ExceptionReport (truncated, UTF-8 safe), "" otherwise. */
const char *wx_parser_error_text(const wx_parser_t *p);

const char *wx_status_str(wx_status_t s);

/** ISO 8601 "YYYY-MM-DDTHH:MM:SS" + "Z" | "+hh:mm" | "-hh:mm" to UTC seconds. false on bad input. */
bool wx_parse_iso_utc(const char *s, uint32_t *out);

#ifdef __cplusplus
}
#endif
