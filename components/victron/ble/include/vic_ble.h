/**
 * @file vic_ble.h
 * @brief Victron Instant Readout BLE scanner (NimBLE observer). TARGET ONLY.
 *
 * UNCOMPILED: written against ESP-IDF 5.5.4 NimBLE, not built in the restricted
 * root build. Verify at HW-4.
 *
 * Call order: bd_init(), settings loaded, then vic_ble_start().
 * After settings change (MAC / key edited, config.json imported) call
 * vic_ble_reconfigure(). Results go to boatdata via the mapper in vic_map.h;
 * status for Settings -> Victron comes from vic_map_get_status() and
 * vic_map_unconf_*().
 *
 * Keys are never logged; the log shows slot numbers and error classes only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Passive scan: interval 320 ms (0x0200 * 0.625 ms), window 96.25 ms (0x009A) = 30 % duty. */
#define VIC_SCAN_ITVL   0x0200
#define VIC_SCAN_WINDOW 0x009A

/** Init NimBLE (first call only), load slots from settings and start scanning. */
esp_err_t vic_ble_start(void);

/** Stop scanning (NimBLE stays initialised). Idempotent. */
esp_err_t vic_ble_stop(void);

/** Re-read the three MAC/key slots from settings; takes effect immediately. */
esp_err_t vic_ble_reconfigure(void);

bool vic_ble_is_running(void);

/**
 * Manufacturer data of one other company (not Victron), received by the same
 * passive scan. Called in the NimBLE host task (small stack, keep it short).
 * mac is in text order; data starts with the company id (little endian).
 */
typedef void (*vic_ble_mfg_cb_t)(const uint8_t mac[6], int8_t rssi, const uint8_t *data, size_t len);

/** Register the handler for one company id (one handler; NULL removes it). Call before vic_ble_start(). */
void vic_ble_set_mfg_handler(uint16_t company, vic_ble_mfg_cb_t cb);

#ifdef __cplusplus
}
#endif
