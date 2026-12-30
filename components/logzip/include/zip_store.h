/**
 * @file zip_store.h
 * @brief Streamed ZIP writer, STORED method only (wave 5, O4; SPEC 16 F-OTA-8).
 *
 * Writes a ZIP archive through a sink callback, one file at a time, so nothing is ever held
 * whole in RAM. Each entry: local header with general-purpose flag bit 3 (sizes and CRC follow
 * the data in a data descriptor), so the CRC is computed while streaming. The central directory
 * and the end record are written by zip_finish(). Opens in Windows Explorer and 7-Zip.
 *
 * Limits: sizes and offsets are 32-bit (archive below 4 GB), at most ZIP_MAX_ENTRIES files,
 * names of ASCII letters, digits, '.', '-' and '_' up to ZIP_MAX_NAME_LEN characters; '/' separates folders
 * ("weather/forecast-1101.xml"): no empty, "." or ".." part, no leading or trailing '/'.
 *
 * No ESP-IDF headers: the sink is the only output, time is passed in as DOS date/time fields.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZIP_MAX_ENTRIES   700   /* a log day: 8 files + up to 640 weather files (W7: was 32); the writer is ~45 KB, allocate it on the heap */
#define ZIP_MAX_NAME_LEN  47
#define ZIP_MAX_BYTES     0xFFFFFFF0ull   /**< archive size limit (sizes and offsets are 32-bit) */

typedef enum {
    ZIP_OK = 0,
    ZIP_ERR_SINK = -1,      /**< the sink returned an error (e.g. the socket is gone) */
    ZIP_ERR_TOO_MANY = -2,  /**< more than ZIP_MAX_ENTRIES files */
    ZIP_ERR_TOO_BIG = -3,   /**< would exceed ZIP_MAX_BYTES */
    ZIP_ERR_NAME = -4,      /**< empty, too long or not allowed characters */
    ZIP_ERR_STATE = -5,     /**< call order wrong (file not open, writer already failed) */
} zip_err_t;

/** Receives archive bytes in order. Return 0 on success, non-zero to abort the archive. */
typedef int (*zip_sink_fn)(void *ctx, const void *data, size_t n);

typedef struct {
    char     name[ZIP_MAX_NAME_LEN + 1];
    uint32_t crc;
    uint32_t size;
    uint32_t offset;        /**< local header offset in the archive */
    uint16_t dos_time;
    uint16_t dos_date;
} zip_entry_t;

typedef struct {
    zip_sink_fn sink;
    void       *ctx;
    uint64_t    written;               /**< archive bytes emitted so far */
    uint16_t    n;                     /**< completed entries */
    zip_entry_t ent[ZIP_MAX_ENTRIES];  /**< completed entries (central directory) */
    zip_entry_t cur;                   /**< entry being written */
    bool        open;                  /**< between zip_file_begin and zip_file_end */
    zip_err_t   err;                   /**< first error; everything after it fails */
} zip_writer_t;

/** Start an archive. Nothing is emitted until the first file. */
void zip_begin(zip_writer_t *w, zip_sink_fn sink, void *ctx);

/** Start an entry. dos_time/dos_date as in MS-DOS (see zip_dos_time/zip_dos_date). */
zip_err_t zip_file_begin(zip_writer_t *w, const char *name, uint16_t dos_time, uint16_t dos_date);

/** Append data to the open entry (any size; the caller chooses the chunk size). */
zip_err_t zip_file_data(zip_writer_t *w, const void *data, size_t n);

/** Close the open entry: data descriptor with CRC and sizes. */
zip_err_t zip_file_end(zip_writer_t *w);

/** Central directory and end record. The archive is complete after this returns ZIP_OK. */
zip_err_t zip_finish(zip_writer_t *w);

/* ---- CRC-32 (zip polynomial 0xEDB88320) ---------------------------------------------------- */
/** Running CRC: start with crc = 0 (as zip uses it), feed chunks, the result is the CRC of all. */
uint32_t zip_crc32_update(uint32_t crc, const void *data, size_t n);
uint32_t zip_crc32(const void *data, size_t n);

/* ---- DOS time stamps ---------------------------------------------------------------------- */
/** Clamped to the DOS range: years before 1980 become 1980, hours/minutes/seconds to range. */
uint16_t zip_dos_time(int hour, int minute, int second);
uint16_t zip_dos_date(int year, int month, int day);

/* ---- Size prediction (tests and the on-board check) ------------------------------------- */
/** Archive size for files with these names and sizes (the same layout zip_* writes). */
uint64_t zip_expected_size(size_t count, const char *const *names, const uint64_t *sizes);

#ifdef __cplusplus
}
#endif
