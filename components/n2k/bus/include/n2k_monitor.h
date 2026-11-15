/**
 * @file n2k_monitor.h
 * @brief PGN monitor table (F-N2K-5): last message per (PGN, source), including
 *        PGNs this firmware does not decode, with rate, raw payload and a short
 *        decoded text for the UI.
 *
 * Pure C, fixed table. Display units in the text (deg, kn, m, C, hPa) are for
 * the UI only; nothing here feeds boat data.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "n2k_frame.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef N2K_MON_MAX
#define N2K_MON_MAX 192
#endif
#define N2K_MON_WINDOW_MS 2000u

typedef struct {
    bool         used;
    uint32_t     pgn;
    uint8_t      src;
    uint8_t      dest;
    uint8_t      priority;
    bool         fast_packet;
    bool         decodable;        /**< this firmware decodes the PGN */
    uint8_t      len;
    uint8_t      data[N2K_MAX_PAYLOAD];
    uint32_t     count;
    uint32_t     interval_ms;      /**< between the last two messages */
    nd_time_ms_t first_ms;
    nd_time_ms_t last_ms;
    uint32_t     win_count;
    nd_time_ms_t win_start;
    float        rate_hz;
} n2k_mon_entry_t;

typedef struct {
    n2k_mon_entry_t e[N2K_MON_MAX];
    int             count;
    uint32_t        evicted;       /**< entries replaced because the table was full */
} n2k_monitor_t;

void n2k_mon_init(n2k_monitor_t *m);
void n2k_mon_update(n2k_monitor_t *m, const n2k_msg_t *msg, nd_time_ms_t now);
/** Refresh the rates (also of entries that stopped). About once per second. */
void n2k_mon_tick(n2k_monitor_t *m, nd_time_ms_t now);
/** Find the entry for (pgn, src) or NULL. */
const n2k_mon_entry_t *n2k_mon_find(const n2k_monitor_t *m, uint32_t pgn, uint8_t src);
/** Entry by table position (0..N2K_MON_MAX-1), NULL if unused. */
const n2k_mon_entry_t *n2k_mon_at(const n2k_monitor_t *m, int i);

/** Short decoded text, e.g. "AWA -45.0 deg AWS 12.3 kn (apparent)". Undecoded PGNs: "(raw only) N bytes". Returns length. */
size_t n2k_mon_format(const n2k_mon_entry_t *e, char *buf, size_t n);
/** Payload as hex ("1F EE ..."), truncated to fit. Returns length. */
size_t n2k_mon_hex(const n2k_mon_entry_t *e, char *buf, size_t n);

#ifdef __cplusplus
}
#endif
