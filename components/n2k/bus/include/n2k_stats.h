/**
 * @file n2k_stats.h
 * @brief Bus statistics for F-N2K-1: frames/s, bus load estimate, error and drop counters.
 *
 * Pure C. Bus load is estimated from the frames seen (RX + TX): bits per
 * extended frame = 67 + 8*dlc plus typical bit stuffing (about 1 bit in 15 of
 * the stuffable region). At 8 data bytes that is 138 bits, so 250 kbit/s is
 * full at about 1800 frames/s, as in SPEC NF-3.
 */
#pragma once

#include <stdint.h>

#include "nd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define N2K_STATS_WINDOW_MS 1000u

typedef enum {
    N2K_HW_ERROR_ACTIVE = 0,
    N2K_HW_ERROR_WARNING,
    N2K_HW_ERROR_PASSIVE,
    N2K_HW_BUS_OFF
} n2k_hw_state_t;

/** Cumulative platform counters, copied in by the platform layer. */
typedef struct {
    n2k_hw_state_t state;
    uint16_t rx_err_count;     /**< controller REC */
    uint16_t tx_err_count;     /**< controller TEC */
    uint32_t bus_errors;       /**< cumulative bus errors (stuff, form, bit, ack ...) */
    uint32_t bus_off_events;   /**< cumulative */
    uint32_t dropped_frames;   /**< cumulative frames lost by this display (RX queue full) */
} n2k_hw_status_t;

typedef struct {
    uint32_t       bitrate;
    uint32_t       rx_frames;
    uint32_t       tx_frames;
    n2k_hw_status_t hw;
    bool           started;
    nd_time_ms_t   win_start;
    uint32_t       win_frames;
    uint64_t       win_bits;
    double         fps;            /**< last full window */
    double         load_pct;       /**< last full window, 0..100+ */
    double         load_peak_pct;
} n2k_stats_t;

/** Bits one extended frame occupies on the wire (typical stuffing). */
uint32_t n2k_frame_bits(uint8_t dlc);
/** Same with worst-case stuffing. */
uint32_t n2k_frame_bits_worst(uint8_t dlc);

void n2k_stats_init(n2k_stats_t *s, uint32_t bitrate);
void n2k_stats_on_rx(n2k_stats_t *s, uint8_t dlc, nd_time_ms_t now);
void n2k_stats_on_tx(n2k_stats_t *s, uint8_t dlc, nd_time_ms_t now);
/** Close the window when a second has passed (also when the bus is silent). */
void n2k_stats_tick(n2k_stats_t *s, nd_time_ms_t now);
void n2k_stats_set_hw(n2k_stats_t *s, const n2k_hw_status_t *hw);

#ifdef __cplusplus
}
#endif
