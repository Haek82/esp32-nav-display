/**
 * @file log_candump.h
 * @brief candump -L text format for raw CAN capture and replay (F-N2K-6, SPEC 13), pure C.
 *
 *   (1699999999.123456) can0 1CFF0123#0011223344556677
 *
 * The id has 8 hex digits for 29-bit extended frames (always the case on
 * NMEA 2000) and 3 for 11-bit standard frames. Data is up to 8 bytes, upper
 * case hex without separators. Remote frames are not supported. The output is
 * readable by canboat (candump2analyzer) and the Linux can-utils.
 */
#pragma once

#include "nd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t t_us;       /**< timestamp, microseconds (UTC epoch or uptime, caller's choice) */
    uint32_t id;         /**< 29-bit (ext) or 11-bit id */
    bool     ext;
    uint8_t  dlc;        /**< 0..8 */
    uint8_t  data[8];
} log_can_frame_t;

#define LOG_CANDUMP_LINE_MAX 64   /**< enough for any line incl. '\n' and NUL with a short iface name */

/** Write one line incl. '\n'. Returns its length, 0 if cap is too small or the frame is invalid. */
size_t log_candump_format(const log_can_frame_t *fr, const char *iface, char *buf, size_t cap);

/**
 * Parse one line (trailing \r\n allowed). iface (optional) receives the
 * interface name. ND_ERR_FORMAT on malformed input, ND_ERR_INCOMPLETE for a
 * blank line.
 */
nd_err_t log_candump_parse(const char *line, size_t len, log_can_frame_t *out,
                           char *iface, size_t iface_cap);

#ifdef __cplusplus
}
#endif
