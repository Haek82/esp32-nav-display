/**
 * @file log_sd.h
 * @brief SD card writer task and PSRAM ring allocation (TARGET ONLY).
 *
 * *** UNCOMPILED: written against the ESP-IDF 5.5 FATFS/VFS API while the root
 * *** build was restricted. Expect small compile fixes on first build.
 *
 * Assumes the SD card is already mounted at cfg.mount (default "/sdcard") by
 * the board component (T20). Producers (any task) post finished CSV lines or
 * candump lines; they only copy into a RAM batch under a short mutex and never
 * touch the card. The writer task:
 *  - every batch_ms (10 s) appends each file's batch: fopen("ab"), header if
 *    the file is new, fwrite, fflush, [fsync every fsync_ms (60 s)], fclose.
 *    Files are closed between batches (power-loss safety, NF-5).
 *  - writes into daily directories <mount>/log/YYYY-MM-DD/ (UTC day of the
 *    line's utc; "no-utc" if unknown).
 *  - every 60 s and after each day change: if free space < min_free_pct (10),
 *    deletes the oldest day directories (never the current one).
 *  - raw capture (n2k.candump) is off by default; it stops by itself after
 *    raw_limit_bytes (500 MB) written in the current capture.
 */
#pragma once

#include "esp_err.h"
#include "log_rings.h"
#include "log_csv.h"
#include "log_candump.h"
#include "log_refill.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *mount;          /**< "/sdcard" */
    uint32_t    batch_ms;       /**< 10000 */
    uint32_t    fsync_ms;       /**< 60000 */
    uint8_t     min_free_pct;   /**< 10 */
    uint64_t    raw_limit_bytes;/**< 500 MB */
    size_t      batch_bytes;    /**< RAM per CSV file kind (x2, double buffer), default 8192 */
    size_t      raw_batch_bytes;/**< RAM for the candump batch (x2), default 32768; flushed early at 50 % */
    int         task_prio;      /**< low, default 3 */
    int         task_core;      /**< default 0 (SPEC 3.2) */
} log_sd_cfg_t;

#define LOG_SD_CFG_DEFAULT() { "/sdcard", 10000, 60000, 10, 500ull * 1024 * 1024, 8192, 32768, 3, 0 }

typedef struct {
    bool     running;
    bool     raw_active;
    bool     raw_stopped_by_limit;
    uint64_t raw_bytes;          /**< written in the current capture */
    uint64_t free_bytes, total_bytes;
    uint32_t lines_dropped;      /**< batch full when posting */
    uint32_t write_errors;
    uint32_t days_deleted;
    uint32_t raw_dropped;        /**< candump lines lost (raw batch full), included in lines_dropped */
    uint32_t flush_max_ms;       /**< longest writer batch (all files) since start */
} log_sd_status_t;

/** Allocate batch buffers, create mutex and the writer task. */
esp_err_t log_sd_start(const log_sd_cfg_t *cfg);
void      log_sd_stop(void);          /**< flushes, then ends the task */

/** Post one finished CSV line (with '\n') for file kind f. utc_ms picks the day directory. */
esp_err_t log_sd_post(log_file_t f, int64_t utc_ms, const char *line, size_t len);
/** Post one raw frame (formatted as candump text internally); ignored when capture is off. */
esp_err_t log_sd_post_can(const log_can_frame_t *fr, int64_t utc_ms);
esp_err_t log_sd_raw_capture(bool on);
void      log_sd_flush_now(void);     /**< wake the writer for an immediate batch + fsync */
void      log_sd_get_status(log_sd_status_t *out);

/** Allocate ring memory in PSRAM (heap_caps_malloc MALLOC_CAP_SPIRAM) and init. NULL on failure. */
log_rings_t *log_rings_create_psram(const log_rings_cfg_t *cfg);

/**
 * Rebuild T2/T3 from the nav/wind/energy CSVs of the last 7 days (SPEC 10.2).
 * Call from a low priority task, after log_rings_set_time_offset (ring time =
 * UTC) and before sampling starts. Days older than yesterday are read with
 * every `old_day_stride`-th line only (1 = all) to bound SD read time.
 */
esp_err_t log_sd_refill(log_rings_t *r, const char *mount, int64_t t_now_utc_ms,
                        unsigned old_day_stride, log_refill_stats_t *stats);

/**
 * Read the climate.csv files of the last 7 days, oldest first, and give every
 * good row to fn. Holds no lock; call from the same low priority task.
 */
esp_err_t log_sd_refill_climate(const char *mount, int64_t t_now_utc_ms, log_climate_fn fn, void *ctx,
                                log_refill_stats_t *stats);

#ifdef __cplusplus
}
#endif
