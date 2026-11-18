/**
 * @file app_update.h
 * @brief Firmware update mode (wave 5, O3; SPEC 16 F-OTA-1..4, 7).
 *
 * Flow: Settings -> About -> "Firmware update..." -> app_update_enter() sets a flag in RTC
 * memory and restarts. app_main() sees the flag (app_update_boot_take_flag), brings up only the
 * board, settings, SD card and a minimal LVGL screen (ui_update.c), then app_update_run():
 *
 *   Wi-Fi SoftAP "NavDisplay-XXXX" (WPA2, random password shown on the screen, 2 clients, ch 6)
 *   -> HTTP server on 192.168.4.1 -> POST /api/firmware streams the image into the inactive slot
 *   -> esp_ota_set_boot_partition -> restart into the new firmware (pending verify, see app_ota.h).
 *
 * Nothing of the normal firmware runs in update mode: no N2K, BLE, logger, navcore or alarms.
 * Cancel (display or web page) and 10 minutes without an HTTP request restart into normal mode.
 *
 * HTTP API (all under http://192.168.4.1):
 *   GET  /                 maintenance page (main/web/maintenance.html, embedded)
 *   GET  /api/status       JSON, see app_update.c
 *   POST /api/firmware     raw .bin body (Content-Length required)
 *   POST /api/cancel       leave update mode (refused while an upload is running)
 *
 * EXTENSION POINT for O4 (log download): define app_update_register_handlers() in your own file
 * (strong definition; the weak empty one in app_update.c is then replaced) and register your
 * URIs there with httpd_register_uri_handler(). The server is created with room for 24 URI
 * handlers and wildcard matching (httpd_uri_match_wildcard), so "/api/logs/ *" style URIs work.
 * Call app_update_activity() while streaming a long download so the 10-minute idle timer does
 * not fire in the middle of it (every request already resets it at the start).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_http_server.h"
#include "app_ota.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    APP_UPD_WAITING = 0,    /**< waiting for a file (an earlier failure reason may be in .error) */
    APP_UPD_UPLOADING,      /**< receiving / writing; Cancel is disabled */
    APP_UPD_DONE,           /**< image written and verified, restart pending */
} app_update_state_t;

typedef struct {
    app_update_state_t state;
    char     ssid[20];
    char     password[12];
    char     ip[16];
    char     error[100];        /**< reason of the last rejected/failed upload, "" if none */
    char     new_version[32];   /**< version in the file being received / received */
    uint32_t bytes_done, bytes_total;
    uint32_t idle_left_s;       /**< seconds until the idle timeout */
    int      clients;           /**< stations on the access point */
    uint32_t last_client_ip;    /**< 0 = none, else the last assigned IPv4 (network order) */
    bool     wifi_ok;           /**< access point and server are up */
} app_update_status_t;

/* ---- Normal mode side (called from the UI) ------------------------------------------------- */
/** Why update mode cannot be started now, or NULL if it can. `sog_ms` = BEST_SOG in m/s, NAN if
 *  unknown/stale. Checks: underway (> 1 kn) and "running image still pending verify". */
const char *app_update_refusal(double sog_ms, char *buf, size_t n);

/** Save what must survive (settings, engine counters, logs), set the flag, restart. No return. */
void app_update_enter(void);

/* ---- Boot side (main.c) ------------------------------------------------------------------- */
/** true (once) if this boot is an update-mode boot; clears the flag. Call first in app_main. */
bool app_update_boot_take_flag(void);

/** Update mode main part: Wi-Fi, HTTP server, watchdog task. UI must be started before. */
void app_update_run(void);

/* ---- Update mode side (UI, O4) ---------------------------------------------------------- */
/** Slot info for the update screen and the web page, read once (cached): never touches flash
 *  again while an upload may be verifying. */
void app_update_get_slot_info(app_ota_info_t *out);
void app_update_get_status(app_update_status_t *out);
/** Cancel button. Returns false (nothing done) while an upload is running. Restarts into normal mode. */
bool app_update_cancel(void);
/** Reset the idle timer (any HTTP activity). */
void app_update_activity(void);

#if CONFIG_ND_UPDATE_TEST
/* Test build only (main/app_update_test.c). */
void app_update_test_console_start(void);   /**< normal mode: console command "update N" */
void app_update_test_start(void);           /**< update mode: loopback self-test scenario N */
#endif

/** O4 hook: register more URI handlers on the running server. Weak empty default. */
void app_update_register_handlers(httpd_handle_t server);

#ifdef __cplusplus
}
#endif
