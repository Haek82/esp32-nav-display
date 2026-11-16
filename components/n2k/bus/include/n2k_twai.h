/**
 * @file n2k_twai.h
 * @brief TWAI platform layer of the NMEA 2000 bus: driver, RX task, TX path, error recovery.
 *
 * Target only (ESP-IDF 5.5 new TWAI driver, esp_twai.h / esp_twai_onchip.h, the same
 * API family as components/board brd_can.c). Integration must call brd_can_select(true)
 * and stop the board helper (brd_can_listen_stop) before n2k_bus_init(): only one TWAI
 * node exists at a time, and this module does not assume the helper ran.
 *
 * Threading: one RX task owns the n2k_core_t. Other tasks read it only between
 * n2k_bus_lock() and n2k_bus_unlock() (short, never while blocking), and send
 * commands with n2k_bus_request_device_info() / n2k_bus_set_listen_only().
 */
#pragma once

#include "esp_err.h"
#include "n2k_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Called in the RX task for every received frame (and for sent frames with tx = true). Must not block. */
typedef void (*n2k_raw_hook_fn)(const n2k_raw_frame_t *f, void *ctx);

typedef struct {
    int               tx_gpio;        /**< 20 */
    int               rx_gpio;        /**< 19 */
    n2k_core_config_t core;           /**< node.listen_only selects the initial mode */
    uint32_t          rx_queue_len;   /**< frames, >= 64 (NF-3); default 256 */
    uint32_t          tx_queue_depth; /**< frames in flight, default 32 */
    int               task_priority;  /**< default 10 */
    uint32_t          task_stack;     /**< bytes, default 6144 */
    int               task_core;      /**< -1 = any */
    bool              virtual_bus;    /**< no TWAI node: frames only come from n2k_bus_inject_frame() (T42b replay); forces listen-only */
} n2k_bus_config_t;

void n2k_bus_config_default(n2k_bus_config_t *cfg);

/**
 * Allocate the core (PSRAM), create the TWAI node and the RX task and start receiving.
 * ESP_ERR_INVALID_STATE when already running.
 */
esp_err_t n2k_bus_init(const n2k_bus_config_t *cfg);

/** Stop the task, disable and delete the node, free the core. */
esp_err_t n2k_bus_deinit(void);

/** Lock and return the core for reading registry / monitor / statistics. NULL if not initialised. */
n2k_core_t *n2k_bus_lock(void);
void        n2k_bus_unlock(void);

/** "Request device info" (F-N2K-3). Executed by the RX task; ignored in listen-only mode. */
esp_err_t n2k_bus_request_device_info(void);

/** Switch listen-only <-> normal at run time (re-creates the TWAI node). */
esp_err_t n2k_bus_set_listen_only(bool listen_only);

/**
 * Feed one frame into the RX queue as if the TWAI ISR had received it (same queue, same
 * task, same bus lock; T42b serial replay). Never blocks. ESP_ERR_NO_MEM when the queue is
 * full (counted as a dropped frame), ESP_ERR_INVALID_STATE when the bus is not running.
 */
esp_err_t n2k_bus_inject_frame(uint32_t id, const uint8_t *data, uint8_t dlc);

/** Most frames ever waiting in the RX queue (high-water mark; queue length = rx_queue_len). */
uint32_t n2k_bus_rxq_hwm(void);

/** Raw frame hook for the candump recorder; NULL removes it. */
void n2k_bus_set_raw_hook(n2k_raw_hook_fn fn, void *ctx);

#ifdef __cplusplus
}
#endif
