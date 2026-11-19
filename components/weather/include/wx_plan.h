/**
 * @file wx_plan.h
 * @brief Pure helpers of the weather fetch service (SPEC section 17, task W4): request URLs and time
 *        window, file names on the SD card, retention and "newest file" selection, the per-fetch
 *        meta file. No ESP-IDF, no malloc, no I/O: host tested (test_wx_plan.c). The service that
 *        uses them is main/app_weather.c.
 *
 * SD layout: /sdcard/weather/YYYY-MM-DD/<name>, the day and HHMM are the UTC of the fetch start.
 *   forecast-HHMM.xml   MEPS multipointcoverage          waves-HHMM.xml   WAM multipointcoverage
 *   rss-HHMM.xml        RSS list of FMI warnings         warn-HHMM-N.xml  one sea CAP warning that is a hit or lies
 *                                                                         within 15 km of the position (N = 0..)
 *   obs-HHMM.xml        FMI station observations (bbox around the position, last 40 min, 10 min steps)
 *   meta-HHMM.txt       small key=value record of the fetch, written last (position, analysis times, counts)
 * A file is written as <name>.part and renamed when complete and parsed OK.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wx_parse.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Queries (one place; README section 1; FMI renamed harmonie -> meps before) ---------------- */
#define WX_HOST_OPENDATA   "https://opendata.fmi.fi/wfs"
#define WX_QUERY_FORECAST  "fmi::forecast::meps::surface::point::multipointcoverage"
#define WX_PARAMS_FORECAST "WindSpeedMS,WindGust,WindDirection,Pressure,Precipitation1h,Temperature"
#define WX_QUERY_WAVES     "fmi::forecast::wam::point::multipointcoverage"
#define WX_PARAMS_WAVES    "SigWaveHeight,WaveDirection,WavePeriod"
#define WX_URL_RSS         "https://alerts.fmi.fi/cap/feed/rss_en-GB.rss"
#define WX_QUERY_OBS       "fmi::observations::weather::multipointcoverage"
#define WX_PARAMS_OBS      "ws_10min,wg_10min,wd_10min,t2m,p_sea"
#define WX_OBS_WINDOW_MIN  40    /**< observation window: [floor10(now) - 40 min, floor10(now)], 10 min steps (5 rows) */

#define WX_PAST_HOURS      3     /**< window starts this many hours before the current hour (measured vs model) */
#define WX_MODEL_HOURS     66    /**< model horizon from the current hour; later hours are NaN */
#define WX_URL_MAX         384   /**< buffer size that fits every URL built here */

typedef enum {
    WXF_FORECAST = 0,
    WXF_WAVES,
    WXF_RSS,
    WXF_WARN,
    WXF_META,
    WXF_OBS,            /**< obs-HHMM.xml, station observations */
    WXF_NONE            /**< not a weather file name */
} wx_file_t;

/** Window of the forecast requests: start = floor_hour(utc) - 3 h, end = floor_hour(utc) + min(range_days*24, 66) h. */
void wx_window(uint32_t utc_s, int range_days, uint32_t *start, uint32_t *end);

/** Observation window: end = floor_10min(utc), start = end - 40 min. */
void wx_obs_window(uint32_t utc_s, uint32_t *start, uint32_t *end);
/** Square around the position covering radius_nm (lon span scaled by 1/cos(lat)), clamped to the globe. */
void wx_obs_bbox(double lat, double lon, double radius_nm, double *min_lon, double *min_lat, double *max_lon, double *max_lat);
/**
 * Observation request URL (bbox=minlon,minlat,maxlon,maxlat, 10 min steps, WX_PARAMS_OBS).
 * @return length, or -1 when it does not fit / position or radius out of range.
 */
int wx_build_obs_url(double lat, double lon, double radius_nm, uint32_t utc_s, char *buf, size_t cap);

/** "YYYY-MM-DDTHH:MM:SSZ" (buf >= 21). */
void wx_fmt_iso(uint32_t utc_s, char *buf, size_t cap);
/** "YYYY-MM-DD" (buf >= 11) and HHMM as a number (e.g. 1430) of a UTC time. */
void wx_fmt_day(uint32_t utc_s, char *buf, size_t cap);
unsigned wx_hhmm(uint32_t utc_s);

/**
 * Request URL of WX_KIND forecast/waves for a position and window. Position with 4 decimals.
 * @return length, or -1 when it does not fit / bad kind / position outside range.
 */
int wx_build_url(wx_file_t kind, double lat, double lon, uint32_t start, uint32_t end, char *buf, size_t cap);

/** File name for a kind. warn_idx only for WXF_WARN. part: append ".part". @return length or -1. */
int wx_file_name(wx_file_t kind, unsigned hhmm, unsigned warn_idx, bool part, char *buf, size_t cap);
/** Full path <root>/<day>/<name>; -1 if it does not fit in cap (never truncates). */
int wx_path(const char *root, const char *day, const char *name, char *buf, size_t cap);
/** Parse a file name made by wx_file_name. part (may be NULL) = has ".part". WXF_NONE when not ours. */
wx_file_t wx_name_parse(const char *name, unsigned *hhmm, unsigned *warn_idx, bool *part);
/** True for "YYYY-MM-DD" with a plausible date. days (may be NULL) = days since 1970-01-01. */
bool wx_day_parse(const char *day, int32_t *days);
/** Days since 1970-01-01 of a UTC time. */
int32_t wx_days_of(uint32_t utc_s);
/** Sortable time stamp: minutes since 1970-01-01 of day + hhmm (bigger = newer). */
int32_t wx_stamp(int32_t days, unsigned hhmm);
/** UTC seconds of a stamp's minute. */
uint32_t wx_stamp_utc(int32_t stamp);

/** Retention: true when the folder name is a valid date older than today - hist_days (days). Other names are never expired. */
bool wx_day_expired(const char *day, int32_t today_days, int hist_days);

/**
 * Which sea warnings are shown for the position (SPEC F-WX-1a). caps[0..n) are the parsed sea warnings that are a
 * hit or have an area within WX_NEAR_KM (parser output; others are never passed in). If any is a hit, only the
 * hits stay (nearest = false). Otherwise the warnings of the single nearest area stay (all warnings whose nearest
 * area has the METAREA of the overall nearest one, distance <= WX_NEAR_KM), with nearest = true. Compacts in
 * place and clears the freed tail. @return the number kept.
 */
uint8_t wx_warn_select(wx_cap_t *caps, uint8_t n);

/** Warnings: still valid at utc_s. expires 0 (absent) counts as valid. */
bool wx_warn_alive(uint32_t expires_utc, uint32_t utc_s);

/** Next fetch time: now + interval, or later after failures (back-off seconds, 0 = none). */
uint32_t wx_next_fetch(uint32_t now_s, uint32_t interval_min, uint32_t backoff_s);

/* ---- Meta file ---------------------------------------------------------------------------------- */
typedef struct {
    uint32_t fetch_utc;
    double   lat, lon;
    uint32_t fc_analysis, wv_analysis;     /**< 0 = that part failed / absent */
    uint8_t  fc_ok, wv_ok, warn_ok;
    uint8_t  obs_ok;                       /**< observations received and parsed */
    uint8_t  obs_n;                        /**< stations listed (within the radius, with wind) */
    uint32_t obs_utc;                      /**< newest observation time step, 0 = none */
    uint8_t  n_sea;                        /**< sea warnings listed by FMI */
    uint8_t  n_rel;                        /**< relevant for the position */
    uint8_t  n_files;                      /**< warn-HHMM-N.xml files saved */
    int8_t   rssi;
    uint32_t bytes, duration_ms, int_min_ever;
} wx_meta_t;

/** key=value text, newline separated. @return length or -1. */
int wx_meta_format(const wx_meta_t *m, char *buf, size_t cap);
/** @return true when the text is a version 1 meta with at least fetch_utc, lat and lon. */
bool wx_meta_parse(const char *text, wx_meta_t *m);

#ifdef __cplusplus
}
#endif
