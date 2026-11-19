/**
 * @file app_weather.h
 * @brief Weather fetch service (wave 6, task W4; SPEC section 17, F-WX-1..4, F-WX-7).
 *
 * One low-priority task. When wx_en is on, router credentials are stored, an SD card is mounted and GNSS UTC and
 * a BEST position are valid, it fetches FMI data over the Wi-Fi station client (components/netsta, ONE Wi-Fi
 * session for all requests): MEPS point forecast, WAM wave forecast, the RSS list of warnings and each sea
 * CAP warning in it. Every response is streamed to /sdcard/weather/YYYY-MM-DD/<name>-HHMM.xml.part and fed to
 * the W5 parser at the same time; only a complete HTTP 200 that parses OK is renamed to its final name. The
 * last good forecast, waves and warnings are kept in PSRAM and are restored from the card after a restart.
 *
 * Schedule: first fetch about 30 s after boot once UTC + position are valid (skipped if the restored fetch is
 * younger than 15 min), then every wx_int_min minutes, after a failure at wifi_sta_backoff_s (60 s .. 30 min,
 * never later than the interval), and on app_weather_update_now(). No NTP: the clock is the GNSS based one.
 *
 * Threads / locks: the snapshot has its own mutex which is a LEAF (nothing else is taken while it is held;
 * the position and UTC are read before it is taken). app_weather_get() copies and returns at once: never hold
 * anything while the UI draws. app_weather_get() and app_weather_update_now() may be called from any task
 * (UI). The service never takes n2k_bus_lock / app_lock / app_rings_lock while holding its mutex.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wx_parse.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AW_MAX_WARN 6      /**< relevant sea warnings kept (= WX_RSS_MAX_LINKS) */

typedef enum {
    AW_OFF = 0,        /**< "off": wx_en is off */
    AW_NO_WIFI,        /**< "no Wi-Fi settings" */
    AW_NO_SD,          /**< "no SD card" */
    AW_WAIT_TIME,      /**< "waiting for GNSS time" */
    AW_WAIT_POS,       /**< "waiting for position" */
    AW_IDLE,           /**< "waiting for the first fetch" (nothing fetched yet since boot) */
    AW_FETCHING,       /**< "fetching" */
    AW_OK,             /**< "OK" (last fetch got the forecast) */
    AW_FAILED,         /**< "failed: <last_error>" */
    AW_LOW_RAM,        /**< "low RAM" (internal RAM guard refused or aborted the fetch) */
} aw_state_t;

typedef struct {
    aw_state_t state;
    char       status[72];        /**< ready for display: "off", "no Wi-Fi settings", "no SD card", "waiting for GNSS time",
                                   *   "waiting for position", "fetching", "OK", "failed: <reason>", "low RAM" ... */
    char       last_error[64];    /**< reason of the last failed fetch or part, "" if none */
    char       note[64];          /**< OK with remarks, e.g. "waves failed: HTTP 400", "" if none */

    /* Last good data (each part independent; *_fetch_utc is the UTC second the fetch that delivered it started) */
    bool       have_forecast;
    wx_series_t forecast;         /**< analysis_utc inside; rows start 3 h before that fetch's hour */
    uint32_t   forecast_fetch_utc;
    bool       have_waves;       /**< false also when FMI has no wave data for the position (HTTP 400 / NaN rows) */
    wx_series_t waves;
    uint32_t   waves_fetch_utc;
    bool       warn_known;       /**< warnings were fetched (or restored): n_warn == 0 then means "no FMI sea warning" */
    uint32_t   warn_fetch_utc;
    uint8_t    n_warn;           /**< relevant sea warnings still in force now (expired ones are dropped on copy) */
    wx_cap_t   warn[AW_MAX_WARN];
    uint8_t    n_sea_total;      /**< sea warnings FMI lists in total */
    uint8_t    n_relevant;       /**< of them relevant for the position (before expiry filtering) */
    bool       warn_partial;     /**< more sea warnings listed than the 6 links fetched */

    /* Position the data was fetched for (BEST at that time) */
    bool       have_pos;
    double     lat, lon;

    /* Schedule and stats */
    uint32_t   last_ok_utc;      /**< last fetch that delivered the forecast, 0 = none yet */
    uint32_t   last_attempt_utc; /**< 0 = none since boot */
    uint32_t   next_fetch_utc;   /**< 0 = not scheduled (waiting for conditions) */
    uint32_t   consecutive_fail;
    uint32_t   fetches, fetches_ok;
    uint32_t   bytes;            /**< last fetch */
    uint32_t   duration_ms;      /**< last fetch, Wi-Fi up to Wi-Fi down */
    int8_t     rssi;             /**< last fetch, dBm, 0 = unknown */
    uint32_t   int_min_ever;     /**< internal RAM low-water mark after the last fetch (B) */
    uint32_t   int_free_low;     /**< lowest internal free during the last fetch (B) */
    uint8_t    n_req, n_req_ok;  /**< requests of the last fetch / of them OK */
} aw_snapshot_t;                 /**< about 6 KB: keep it in PSRAM or static, not on a small stack */

/** Start the task (call after the SD card is mounted and app_wifi_start()). Harmless without SD / settings. */
void app_weather_start(void);

/** Copy of the current state. Never blocks for more than ~100 ms. false (out zeroed, state AW_OFF) before start. */
bool app_weather_get(aw_snapshot_t *out);

/**
 * Request a fetch now ("Update now"). Ignores the interval and the back-off, not the preconditions.
 * @return false when it cannot run now (state is not IDLE/OK/FAILED/LOW_RAM) or a fetch is already running.
 */
bool app_weather_update_now(void);

#ifdef __cplusplus
}
#endif
