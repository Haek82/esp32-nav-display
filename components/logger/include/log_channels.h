/**
 * @file log_channels.h
 * @brief Logged channel table, int16 scaling and the CSV file kinds (SPEC 10.1).
 *
 * Pure C. Every channel is one nd_field_t stored as a scaled int16 ("raw").
 *
 *   logged = si * mul + add            (display unit of the log, e.g. kn, deg, degC)
 *   scaled = round(logged * 10^decimals)
 *   raw    = scaled - offset_raw       (clamped to -32767..32767)
 *
 * The resolution of a channel is therefore 10^-decimals logged units. CSV text
 * is the integer `raw + offset_raw` printed with `decimals` decimals, so
 * raw -> text -> raw is exact (the ring refill depends on that).
 *
 * INT16_MIN (LOG_NODATA) is reserved for "no data" (stale, never set, NaN).
 *
 * Circular channels (bearings, wind angles) wrap modulo circ_period raw units.
 * Their min/avg/max are computed on the circle, so a bucket straddling north
 * may have min > max (e.g. min 355, max 5); a band is drawn from min through
 * the wrap to max.
 */
#pragma once

#include "nd_types.h"
#include "nd_fields.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LOG_NODATA        ((int16_t)INT16_MIN)
#define LOG_MAX_CHANNELS  64

/** The files written per day. ais.csv is not handled here. */
typedef enum {
    LOG_FILE_NAV = 0,   /**< nav.csv    1 s  */
    LOG_FILE_WIND,      /**< wind.csv   1 s  */
    LOG_FILE_ENERGY,    /**< energy.csv 10 s */
    LOG_FILE_EVENTS,    /**< events.csv      */
    LOG_FILE_ENGINE,    /**< engine.csv daily summary */
    LOG_FILE_CLIMATE,   /**< climate.csv RuuviTags, 5 min per tag */
    LOG_FILE_COUNT
} log_file_t;

#define LOG_FILE_SAMPLED_COUNT 3   /**< NAV, WIND, ENERGY carry channels */

typedef struct {
    const char *key;        /**< column name stem, e.g. "stw" */
    const char *unit;       /**< ASCII unit suffix: kn, deg, degC, m, V, A, ... */
    nd_field_t  field;
    double      mul;        /**< SI -> logged unit */
    double      add;        /**< added after mul (e.g. -273.15 for K -> degC) */
    int8_t      decimals;   /**< resolution = 10^-decimals logged units */
    int32_t     offset_raw; /**< raw = scaled - offset_raw */
    int16_t     circ_period;/**< 0 = linear; else wrap period in raw units */
    bool        circ_signed;/**< wrap range [-p/2, p/2) instead of [0, p) */
    uint8_t     file;       /**< log_file_t whose CSV carries this channel */
    bool        t23;        /**< also kept in tiers 2 and 3 */
} log_channel_t;

/** Number of channels in the table (48). Table index = channel number. */
int log_channel_count(void);
const log_channel_t *log_channel(int ch);                 /**< NULL if out of range */
int log_channel_find(const char *key);                    /**< -1 if unknown */
int log_channels_in_file(log_file_t f);                   /**< number of channels in that CSV */
int log_channel_in_file(log_file_t f, int idx);           /**< idx-th channel of a file, -1 if none */

/** SI value -> raw. NaN -> LOG_NODATA, out of range saturates at +-32767. */
int16_t log_chan_encode(int ch, double si);
/** raw -> value in the channel's logged unit (NaN for LOG_NODATA). */
double  log_chan_decode(int ch, int16_t raw);
/** Wrap a raw value of a circular channel into its range (linear: unchanged). */
int32_t log_chan_wrap(int ch, int32_t raw);

/** Print raw as CSV text ("" for LOG_NODATA). Returns chars written (no NUL counted), -1 if cap too small. */
int  log_chan_format(int ch, int16_t raw, char *buf, size_t cap);
/** Parse CSV text; empty -> LOG_NODATA. Returns false on malformed text. */
bool log_chan_parse(int ch, const char *s, size_t len, int16_t *raw);

#ifdef __cplusplus
}
#endif
