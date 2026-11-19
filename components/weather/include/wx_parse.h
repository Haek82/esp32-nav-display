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
    WX_KIND_RSS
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
} wx_cap_t;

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
    uint8_t  attr_n, attr_quote, attr_is_name, selfclose, elem;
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
    double   v_lat, f_lat, f_lon, p_lat, p_lon;
    uint8_t  poly_n, poly_in, area_hit, have_lat, in_item, title_match, have_link, link_long;
    char     pname[16];
    char     area_name[WX_AREA_NAME_MAX];
    char     area_code[WX_METAREA_MAX];
    /* --- result --- */
    union {
        wx_series_t series;
        wx_cap_t    cap;
        wx_rss_t    rss;
    } r;
    char     errtext[WX_ERRTEXT_MAX];
} wx_parser_t;

/**
 * Start a parse. lat/lon (WGS-84 degrees) are used by WX_KIND_CAP only (the BEST position).
 */
void wx_parser_init(wx_parser_t *p, wx_kind_t kind, double lat, double lon);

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

/** First ExceptionText of an ExceptionReport (truncated, UTF-8 safe), "" otherwise. */
const char *wx_parser_error_text(const wx_parser_t *p);

const char *wx_status_str(wx_status_t s);

/** ISO 8601 "YYYY-MM-DDTHH:MM:SS" + "Z" | "+hh:mm" | "-hh:mm" to UTC seconds. false on bad input. */
bool wx_parse_iso_utc(const char *s, uint32_t *out);

#ifdef __cplusplus
}
#endif
