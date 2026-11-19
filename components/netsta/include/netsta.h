/**
 * Wi-Fi station client for short HTTPS fetches over the boat's router (W3, SPEC 17 F-WX-2).
 *
 * One call = one duty cycle: bring Wi-Fi up, connect to the router stored in the settings
 * (set_get_wifi), HTTPS GET with the IDF certificate bundle, stream the body in small chunks to
 * a callback (never buffered whole), disconnect and stop Wi-Fi completely to give the RAM back.
 * The work runs in a worker task that exists only during the call; the caller blocks (call it
 * from the weather task, never from the UI, N2K or alarm tasks).
 *
 * Not for update mode (SoftAP): that is a separate boot mode, the two never run together.
 * Credentials are never logged. No NTP: time stamps come from the callback given to
 * wifi_sta_init (the GNSS based clock, F-WX-7).
 *
 * Lock order: this module takes no application lock. The sink callback runs in the worker task;
 * if it needs locks they follow n2k_bus_lock -> app_lock -> app_rings_lock (docs/ARCHITECTURE.md).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WSTA_OK = 0,
    WSTA_ERR_ARG,            /**< bad url / callback */
    WSTA_ERR_NOT_CONFIGURED, /**< no router SSID stored */
    WSTA_ERR_BUSY,           /**< another fetch is running */
    WSTA_ERR_LOW_RAM,        /**< internal RAM below the safe margin at start, or fell to the floor: nothing started / aborted */
    WSTA_ERR_WIFI_INIT,      /**< esp_wifi / netif start failed, or the worker task could not be created */
    WSTA_ERR_NO_AP,          /**< router not found, wrong password or association failed */
    WSTA_ERR_NO_IP,          /**< associated, but no DHCP address in time */
    WSTA_ERR_HTTP,           /**< DNS / TCP / TLS / HTTP transport failure */
    WSTA_ERR_STATUS,         /**< HTTP status other than 200 */
    WSTA_ERR_SINK,           /**< the sink callback asked to stop */
    WSTA_ERR_TIMEOUT,        /**< overall timeout */
    WSTA_ERR_INCOMPLETE,     /**< connection ended before the whole body arrived */
} wsta_err_t;

/** Receives body chunks in order. Return 0 to continue, non-zero to abort (WSTA_ERR_SINK). */
typedef int (*wifi_sta_sink_fn)(const uint8_t *data, size_t len, void *ctx);

/** Outcome and measurements of one fetch. */
typedef struct {
    wsta_err_t err;
    int        http_status;       /**< 0 if no response */
    int        esp_err;           /**< underlying esp_err_t of the failing step, 0 if none */
    uint32_t   bytes;             /**< body bytes delivered to the sink */
    uint32_t   duration_ms;       /**< whole call, Wi-Fi up to Wi-Fi down */
    uint32_t   connect_ms;        /**< Wi-Fi start to IP address */
    int8_t     rssi;              /**< dBm at the router, 0 if not associated */
    uint8_t    attempts;          /**< HTTP attempts made */
    uint32_t   int_free_start;    /**< internal RAM free before Wi-Fi started */
    uint32_t   int_free_low;      /**< lowest internal free sampled during the call (50 ms) */
    uint32_t   int_min_ever;      /**< heap_caps_get_minimum_free_size(INTERNAL) after the call: exact watermark since boot */
    uint32_t   int_free_end;      /**< internal RAM free after Wi-Fi was stopped */
    uint32_t   stack_hwm;         /**< unused worker stack, bytes (smallest seen) */
    int64_t    utc_ms;            /**< UTC at the end of the call (0 = clock unknown) */
} wsta_result_t;

typedef struct {
    uint32_t      fetches;          /**< calls that started Wi-Fi or were refused */
    uint32_t      ok;
    uint32_t      failed;
    uint32_t      consecutive_fail;
    int64_t       last_success_utc_ms;  /**< 0 = never */
    wsta_result_t last;
    bool          running;
} wsta_stats_t;

/** UTC in ms (0 = unknown). May be NULL. */
typedef int64_t (*wsta_utc_fn)(void);

/** Create the lock. Call once at boot (cheap: no Wi-Fi or network stack is started). */
void wifi_sta_init(wsta_utc_fn utc);

/**
 * Fetch url (https://...) and stream the body to sink. Blocks the caller for at most about
 * timeout_ms + 15 s. res may be NULL. Returns res->err.
 * Refuses (WSTA_ERR_LOW_RAM) when internal RAM is below WSTA_MIN_FREE_START; aborts when it
 * falls to WSTA_FLOOR_FREE while running.
 */
wsta_err_t wifi_sta_fetch(const char *url, wifi_sta_sink_fn sink, void *ctx, uint32_t timeout_ms,
                          wsta_result_t *res);

/** One request of a session. url must stay valid until the done callback of that request. */
typedef struct {
    const char       *url;    /**< https://... */
    wifi_sta_sink_fn  sink;
    void             *ctx;    /**< passed to sink */
    bool              error_body; /**< on a non-200 status also pass the first body chunk (up to 2 KB) to the sink; the request still fails */
} wsta_req_t;

/** Session: supplies request idx (0, 1, ...) or returns false when there are no more (at most 16). Runs in the worker task. */
typedef bool (*wsta_next_fn)(void *ctx, unsigned idx, wsta_req_t *req);
/** Called after each request, in the worker task, with its own outcome (also for failures). May be NULL. */
typedef void (*wsta_done_fn)(void *ctx, unsigned idx, wsta_err_t err, int http_status, uint32_t bytes);

/**
 * Several HTTPS GETs in one Wi-Fi duty cycle (one connect, one disconnect, a TLS handshake per request, hosts may differ).
 * A failed request does not stop the session (except LOW_RAM / TIMEOUT); the next request is asked for. The callbacks
 * run in the netsta worker task (PSRAM stack: never write flash from them; SD writes are fine). Blocks the caller.
 * res->err = session level failure, else the first request failure, else WSTA_OK; res->bytes is the total.
 * The same RAM guards as wifi_sta_fetch apply before and during every request.
 */
wsta_err_t wifi_sta_session(wsta_next_fn next, wsta_done_fn done, void *ctx, uint32_t timeout_ms, wsta_result_t *res);

void wifi_sta_get_stats(wsta_stats_t *out);
const char *wifi_sta_err_str(wsta_err_t e);

/** Test builds: let the Wi-Fi driver log at INFO (connection steps; prints the SSID, never the password). */
void wifi_sta_set_verbose(bool on);

/** Seconds to wait before the next try after n consecutive failures: 60, 300, 900, 1800 (capped). Pure. */
uint32_t wifi_sta_backoff_s(uint32_t consecutive_failures);

/** Log one line with the result (no credentials). */
void wifi_sta_log_result(const wsta_result_t *r);

#define WSTA_MIN_FREE_START   (72u * 1024u)   /**< refuse to start below this much internal RAM (48 KB floor + ~24 KB measured Wi-Fi/TLS need) */
#define WSTA_FLOOR_FREE       (48u * 1024u)   /**< SPEC F-WX-2: internal RAM must never drop below this; a fetch aborts at 50 KB */

#ifdef __cplusplus
}
#endif
