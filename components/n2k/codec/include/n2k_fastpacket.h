/**
 * @file n2k_fastpacket.h
 * @brief NMEA 2000 fast-packet reassembly.
 *
 * Frame format: byte 0 = (sequence id << 5) | frame counter. Frame 0 carries
 * the total length in byte 1 and 6 data bytes; later frames carry 7 data
 * bytes. Sessions are keyed by (source address, PGN).
 *
 * Rules:
 *  - a frame 0 always (re)starts the session for its key (new sequence id);
 *  - a later frame must have the session's sequence id and the next frame
 *    counter, otherwise the session is dropped (missing/out-of-order frame);
 *  - a session with no frame for more than N2K_FP_TIMEOUT_MS is dropped;
 *  - when all sessions are busy the least recently updated one is evicted.
 */
#pragma once

#include "n2k_frame.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Concurrent reassembly sessions (>= 16 required). */
#ifndef N2K_FP_SESSIONS
#define N2K_FP_SESSIONS     24
#endif

/** Maximum time between two frames of one message. */
#define N2K_FP_TIMEOUT_MS   750

/** True when canboat defines the PGN as a fast-packet PGN. */
bool n2k_pgn_is_fast_packet(uint32_t pgn);

typedef struct {
    bool         active;
    uint8_t      source;
    uint32_t     pgn;
    uint8_t      priority;
    uint8_t      dest;
    uint8_t      seq;            /**< 3-bit sequence id of the message being assembled */
    uint8_t      next_ctr;       /**< expected frame counter of the next frame */
    uint8_t      total;          /**< total payload length announced in frame 0 */
    uint8_t      received;       /**< payload bytes stored so far */
    nd_time_ms_t t_last;         /**< time of the last accepted frame */
    uint8_t      data[N2K_MAX_PAYLOAD];
} n2k_fp_session_t;

/** Counters for diagnostics (F-N2K-1 / F-N2K-5). */
typedef struct {
    uint32_t completed;      /**< fast-packet messages delivered */
    uint32_t restarted;      /**< frame 0 arrived while a session was open (new sequence) */
    uint32_t dropped_order;  /**< wrong frame counter or sequence id: session dropped */
    uint32_t dropped_orphan; /**< continuation frame without a session */
    uint32_t dropped_timeout;/**< sessions expired after 750 ms */
    uint32_t dropped_format; /**< bad length / short frame */
    uint32_t evicted;        /**< sessions evicted because the table was full */
} n2k_fp_stats_t;

/** Assembler storage. No allocation; embed it wherever needed (about 6 KB). */
typedef struct {
    n2k_fp_session_t s[N2K_FP_SESSIONS];
    n2k_fp_stats_t   stats;
} n2k_fp_t;

/** Reset all sessions and counters. */
void n2k_fp_init(n2k_fp_t *fp);

/**
 * Feed one CAN frame.
 *
 * For a PGN that is not fast packet, the frame is returned immediately as a
 * message (`ND_OK`, payload = the frame data, `len` = DLC), so a caller can
 * pass every frame through this function.
 *
 * @param id    decoded CAN id of the frame
 * @param data  frame data bytes (up to 8)
 * @param len   DLC (0..8)
 * @param now   monotonic ms; used for the 750 ms timeout
 * @param out   filled on ND_OK
 * @return ND_OK            a complete message is in `out`
 *         ND_ERR_INCOMPLETE fast packet in progress (frame accepted)
 *         ND_ERR_FORMAT    frame dropped: out-of-order/missing frame, orphan
 *                          continuation or malformed length (the session, if
 *                          any, is discarded)
 *         ND_ERR_ARG       null argument or len > 8
 */
nd_err_t n2k_fp_add(n2k_fp_t *fp, const n2k_id_t *id, const uint8_t data[8],
                    uint8_t len, nd_time_ms_t now, n2k_msg_t *out);

/** Number of sessions currently being assembled. */
int n2k_fp_active_count(const n2k_fp_t *fp);

#ifdef __cplusplus
}
#endif
