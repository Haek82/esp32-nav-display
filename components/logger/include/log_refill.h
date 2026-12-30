/**
 * @file log_refill.h
 * @brief Rebuild T2/T3 from nav/wind/energy CSV text at boot (SPEC 10.2), pure C.
 *
 * The three files are read through line sources and merged by utc_iso, so
 * rows from different files that fall into the same ring slot are combined as
 * if they had been sampled together. The rings' time offset must already be
 * set so ring time = UTC ms. Rows older than the T3 span, newer than t_now,
 * without utc, or malformed are skipped (and counted). Rows older than the T2
 * span go to T3 only, so a source may thin old days (e.g. every 10th line) to
 * save SD read time; T3 then averages fewer samples per minute.
 *
 * energy.csv has a row every 10 s only, so energy channels refilled into T2
 * have one sample per bucket and T3 six, instead of 10 and 60 when sampled
 * live. For quantities that vary slowly this is invisible.
 */
#pragma once

#include "log_rings.h"
#include "log_csv.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LOG_REFILL_LINE_MAX 512

/**
 * Copy the next complete line (without '\n') into buf (cap bytes, NUL
 * terminated). Return false at end of data. A final line without '\n' (power
 * cut) must not be returned.
 */
typedef bool (*log_line_fn)(void *ctx, char *buf, size_t cap);

typedef struct {
    log_line_fn next;   /**< NULL = this file has no data */
    void       *ctx;
} log_line_src_t;

typedef struct {
    uint32_t rows;      /**< rows fed to the rings */
    uint32_t bad;       /**< malformed lines */
    uint32_t skipped;   /**< headers, blanks, no utc, too old / too new */
} log_refill_stats_t;

/** src[LOG_FILE_NAV], src[LOG_FILE_WIND], src[LOG_FILE_ENERGY]. t_now_ms = ring time now (UTC ms). */
nd_err_t log_refill(log_rings_t *r, const log_line_src_t src[LOG_FILE_SAMPLED_COUNT],
                    int64_t t_now_ms, log_refill_stats_t *stats);

/**
 * Feed every good climate.csv row of one source that lies in [oldest_ms,
 * t_now_ms] to fn. Order does not matter. stats are ADDED to (not cleared).
 */
typedef void (*log_climate_fn)(void *ctx, const log_climate_t *row);
void log_refill_climate(const log_line_src_t *src, int64_t oldest_ms, int64_t t_now_ms,
                        log_climate_fn fn, void *ctx, log_refill_stats_t *stats);

#ifdef __cplusplus
}
#endif
