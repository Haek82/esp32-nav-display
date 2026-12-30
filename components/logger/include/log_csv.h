/**
 * @file log_csv.h
 * @brief CSV row formatting and parsing for the SD logs (SPEC 10.2), pure C.
 *
 * Every row starts with `utc_iso,uptime_ms,pos_source`. Formatting writes into
 * a caller buffer; on overflow nothing partial is promised and 0 is returned.
 * Rows end with '\n'. Empty cell = no data (stale, never set, NaN).
 *
 *   nav.csv     1 s   utc_iso,uptime_ms,pos_source, lat,lon,gnss_lat,gnss_lon,ep_lat,ep_lon,
 *                     then the 24 nav channels
 *   wind.csv    1 s   meta, 10 wind channels
 *   energy.csv  10 s  meta, 14 energy channels
 *   events.csv        meta, event,a,b,c,u,f,g,lat,lon
 *   engine.csv  daily meta, date,runs,hours,nm_engine,nm_sail,ah_alternator
 *   climate.csv 5 min, one row per RuuviTag, NO meta columns:
 *               utc_iso,mac,name,temp_c,rh_pct,pressure_hpa,batt_v,rssi_dbm,corr_hpa
 *
 * Channel cells are the quantised ring values (log_channels.h), printed as
 * exact decimals, so parsing a row back gives the very int16 the ring held.
 *
 * Power-loss rule for readers: only lines terminated by '\n' are complete.
 * A final line without '\n' (power cut mid-write) must be discarded by the
 * line reader; log_csv_parse_line also rejects rows with a wrong cell count.
 */
#pragma once

#include "nd_types.h"
#include "nd_events.h"
#include "bd.h"
#include "log_channels.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LOG_POS_NONE = 0,
    LOG_POS_GNSS,     /**< position written is the trusted GNSS fix */
    LOG_POS_EP,       /**< estimated position (DR) */
    LOG_POS_MANUAL,
    LOG_POS_REPLAY,
    LOG_POS_COUNT
} log_pos_src_t;

typedef struct {
    int64_t       utc_ms;     /**< <= 0: unknown, utc_iso cell is empty */
    uint64_t      uptime_ms;
    log_pos_src_t pos_source;
} log_row_meta_t;

/** Daily engine summary produced by the engine component (T27). */
typedef struct {
    int      year, month, day;   /**< local or UTC date the summary covers */
    uint32_t runs;
    double   hours;              /**< engine hours that day */
    double   nm_engine;          /**< distance under engine, NM */
    double   nm_sail;            /**< distance under sail, NM */
    double   ah_alternator;      /**< Ah delivered by the Orion XS */
} log_engine_day_t;

#define LOG_CLIMATE_NAME_MAX 24    /**< bytes incl. NUL */

/** One climate.csv row. NAN = no value (empty cell). */
typedef struct {
    int64_t utc_ms;
    uint8_t mac[6];                      /**< text order */
    char    name[LOG_CLIMATE_NAME_MAX];  /**< UTF-8 */
    double  temp_c, rh_pct;
    double  pressure_hpa;                /**< with the barometer correction */
    double  batt_v;
    double  rssi_dbm;
    double  corr_hpa;                    /**< the correction in pressure_hpa (raw = pressure - corr) */
} log_climate_t;

/** Parsed channel row (nav/wind/energy). raw[] is LOG_NODATA for channels not in the file. */
typedef struct {
    int64_t       utc_ms;      /**< 0 if the utc cell was empty */
    uint64_t      uptime_ms;
    log_pos_src_t pos_source;
    int16_t       raw[LOG_MAX_CHANNELS];
} log_parsed_row_t;

const char *log_file_name(log_file_t f);          /**< "nav.csv" ... */
const char *log_pos_source_name(log_pos_src_t p);
const char *log_event_name(nd_event_type_t t);

/** Header line incl. '\n'. Returns length, 0 if cap too small. */
size_t log_csv_header(log_file_t f, char *buf, size_t cap);

/** nav / wind / energy row from a snapshot. `now` is the uptime used for staleness. */
size_t log_csv_row_snapshot(log_file_t f, const log_row_meta_t *m, const bd_snapshot_t *snap,
                            nd_time_ms_t now, char *buf, size_t cap);
size_t log_csv_row_event(const log_row_meta_t *m, const nd_event_t *ev, char *buf, size_t cap);
size_t log_csv_row_engine(const log_row_meta_t *m, const log_engine_day_t *d, char *buf, size_t cap);

/**
 * climate.csv row. The name is always quoted, '"' doubled, control characters
 * replaced by spaces. Returns the length, 0 if cap is too small or utc unknown.
 */
size_t log_csv_row_climate(const log_climate_t *r, char *buf, size_t cap);

/** Parse a climate.csv line. Same return codes as log_csv_parse_line. */
nd_err_t log_csv_parse_climate(const char *line, size_t len, log_climate_t *out);

/**
 * Parse one line (without or with trailing \r\n) of nav/wind/energy.csv.
 * ND_OK: row parsed. ND_ERR_INCOMPLETE: header or blank line (skip).
 * ND_ERR_FORMAT: malformed / wrong cell count. ND_ERR_ARG: file has no channels.
 */
nd_err_t log_csv_parse_line(log_file_t f, const char *line, size_t len, log_parsed_row_t *out);

/* ---- time helpers --------------------------------------------------------- */

/** "2026-11-14T12:34:56.789Z" (24 chars + NUL). false if utc_ms <= 0. */
bool log_utc_format(int64_t utc_ms, char out[28]);
/** Inverse of log_utc_format; seconds-only form without ".mmm" also accepted. */
bool log_utc_parse(const char *s, size_t len, int64_t *utc_ms);
/** "2026-11-14" directory name from UTC ms. false if utc_ms <= 0. */
bool log_day_name(int64_t utc_ms, char out[12]);
/** Parse "YYYY-MM-DD" to UTC ms at 00:00:00. */
bool log_day_parse(const char *s, size_t len, int64_t *utc_ms);

#ifdef __cplusplus
}
#endif
