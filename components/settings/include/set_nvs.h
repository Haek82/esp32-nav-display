/**
 * @file set_nvs.h
 * @brief NVS backend and SD config.json import for the settings (TARGET ONLY).
 *
 * Not part of the host build. Public headers use nd_err_t only, so including
 * this file does not pull ESP-IDF headers into callers.
 */
#pragma once

#include "set.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Open the "nd_set" NVS namespace (nvs_flash_init() must have been called by the
 * caller, main) and fill `be`. Every setting is one NVS blob under its key.
 * Typical boot: set_init(); set_nvs_backend_init(&be); set_set_backend(&be);
 * set_load(); set_config_json_import("/sdcard/config.json", NULL).
 */
nd_err_t set_nvs_backend_init(set_backend_t *be);

/** Erase the whole settings namespace (factory reset). Does not touch live values. */
nd_err_t set_nvs_erase_all(void);

/** Result of a config.json import. */
typedef struct {
    int victron_slots_set;   /**< slots whose MAC and key were accepted */
    int wifi_set;            /**< 1 if a "wifi" entry (router SSID/password) was accepted */
    int errors;              /**< entries that were present but invalid */
} set_json_result_t;

/**
 * Read a config.json from the SD card and apply it with set_put_*.
 * Returns ND_ERR_NOT_FOUND if the file does not exist (not an error at boot),
 * ND_ERR_FORMAT if it is not valid JSON. Keys are never logged.
 *
 *   { "victron": {
 *       "bmv":   { "mac": "AA:BB:CC:DD:EE:FF", "key": "<32 hex digits>" },
 *       "orion": { "mac": "...", "key": "..." },
 *       "ip22":  { "mac": "...", "key": "..." } },
 *     "wifi": { "ssid": "<router network>", "password": "<8..63 chars, or empty for an open network>" } }
 *
 * The "wifi" entry is the test hook for the weather client until the Settings page exists (W6).
 * The SSID and password are never logged. Remove them from the file after the first boot.
 */
nd_err_t set_config_json_import(const char *path, set_json_result_t *res);

/** Same, from a JSON text already in memory (len bytes). */
nd_err_t set_config_json_apply(const char *json, size_t len, set_json_result_t *res);

#ifdef __cplusplus
}
#endif
