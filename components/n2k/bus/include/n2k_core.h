/**
 * @file n2k_core.h
 * @brief The pure-C bus pipeline: CAN frame -> fast-packet assembler -> decoder ->
 *        registry / monitor / address-claim node / mapper, plus statistics.
 *
 * The platform layer (n2k_twai.c) only moves frames in and out. All of this runs
 * on the host in tests. Not thread safe: the owner serialises calls (the target
 * wrapper holds a mutex around every call). The struct is about 170 KB: allocate
 * it in PSRAM.
 */
#pragma once

#include "n2k_encode.h"
#include "n2k_fastpacket.h"
#include "n2k_mapper.h"
#include "n2k_monitor.h"
#include "n2k_node.h"
#include "n2k_registry.h"
#include "n2k_stats.h"

#ifdef __cplusplus
extern "C" {
#endif

/** A raw frame as received/sent (candump recorder hook, platform layer). */
typedef struct {
    uint64_t ts_us;     /**< monotonic microseconds */
    uint32_t id;        /**< 29-bit id */
    uint8_t  dlc;
    uint8_t  data[8];
    bool     tx;        /**< transmitted by this display */
} n2k_raw_frame_t;

typedef struct {
    n2k_node_config_t node;
    uint32_t          bitrate;      /**< 250000 */
    n2k_tx_fn         tx;
    void             *tx_ctx;
    nd_event_sink_fn  sink;
    void             *sink_ctx;
    n2k_ais_fn        ais_fn;
    void             *ais_ctx;
} n2k_core_config_t;

typedef struct {
    n2k_fp_t       fp;
    n2k_registry_t reg;
    n2k_node_t     node;
    n2k_stats_t    stats;
    n2k_monitor_t  mon;
    n2k_mapper_t   map;
    n2k_tx_fn      user_tx;
    void          *user_tx_ctx;
    int            self_idx;
    uint8_t        self_addr;
    n2k_node_state_t self_state;
    nd_time_ms_t   last_slow;
    nd_time_ms_t   now;            /**< time of the latest call (for TX statistics) */
    uint32_t       decode_errors;
} n2k_core_t;

void n2k_core_config_default(n2k_core_config_t *cfg);

/** Initialise everything. In normal mode call n2k_core_start() afterwards. */
void n2k_core_init(n2k_core_t *c, const n2k_core_config_t *cfg);

/** Send the address claim (no-op returning ND_ERR_STATE in listen-only mode). */
nd_err_t n2k_core_start(n2k_core_t *c, nd_time_ms_t now);

/** Run-time mode switch (the platform layer reconfigures the controller). */
void n2k_core_set_listen_only(n2k_core_t *c, bool listen_only);

/** One received CAN frame (29-bit id, dlc 0..8). */
void n2k_core_on_frame(n2k_core_t *c, uint32_t can_id, const uint8_t *data, uint8_t dlc, nd_time_ms_t now);

/** Timers. Call at 10 Hz or faster; registry/monitor/stats work runs about once per 500 ms. */
void n2k_core_tick(n2k_core_t *c, nd_time_ms_t now);

/** F-N2K-3 "Request device info" button. ND_ERR_STATE in listen-only mode. */
nd_err_t n2k_core_request_device_info(n2k_core_t *c, nd_time_ms_t now);

#ifdef __cplusplus
}
#endif
