/* Wi-Fi station client, see netsta.h. TARGET ONLY. */
#include "netsta.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "set.h"

static const char *TAG = "netsta";

#define WORKER_STACK       12288      /* PSRAM, only while a fetch runs; the hwm is logged. The worker never writes flash
                                       * (Wi-Fi NVS is off; the PHY calibration data was stored by the BLE start) */
#define WORKER_PRIO        3          /* below N2K rx / nav / UI / alarms */
#define WORKER_CORE        0          /* core 0 hosts the Wi-Fi and TCP/IP tasks; the UI is on core 1 */
#define CHUNK_BYTES        2048
#define SAMPLE_MS          50
#define ABORT_FREE         (WSTA_FLOOR_FREE + 2048u)   /* abort while there is still room to unwind */
#define CONNECT_TIMEOUT_MS 20000
#define WSTA_MAX_REQS      16         /* requests per session */
#define CONNECT_RETRIES    4
#define HTTP_ATTEMPTS      3
#define WSTA_STATIC_RX     4
#define WSTA_DYN_RX        8
#define WSTA_DYN_TX        6
#define BIT_GOT_IP        BIT0
#define BIT_FAILED         BIT1

static wsta_utc_fn        s_utc;
static SemaphoreHandle_t  s_lock;     /* held while a fetch runs: one at a time */
static SemaphoreHandle_t  s_done;
static portMUX_TYPE       s_mux = portMUX_INITIALIZER_UNLOCKED;
static wsta_stats_t       s_stats;

typedef struct {
    const char       *url;       /* the request now running */
    wifi_sta_sink_fn  sink;
    void             *ctx;       /* its sink context */
    wsta_next_fn      next;      /* session: where the requests come from */
    wsta_done_fn      done;
    void             *sctx;
    uint32_t          req_bytes; /* bytes of the request now running */
    bool              err_body;  /* deliver the first chunk of a non-200 body to the sink */
    uint32_t          timeout_ms;
    wsta_result_t     r;
    StackType_t      *stack;
    StaticTask_t     *tcb;     /* must be internal RAM */
} job_t;

/* ---- Worker state ---------------------------------------------------------------------- */
static EventGroupHandle_t s_eg;
static volatile int       s_retry;
static volatile bool      s_stopping;
static volatile uint32_t  s_low;          /* lowest sampled internal free */
static volatile int       s_last_reason;
static volatile bool      s_wifi_verbose;      /* test builds: Wi-Fi driver log at INFO (prints the SSID, never the password) */

static int64_t utc_now(void) { return s_utc ? s_utc() : 0; }
static uint32_t ms_now(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static uint32_t int_free(void) { return (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
#define STEP(name) ESP_LOGI(TAG, "RAM %-14s internal free %u B, largest %u B", name, (unsigned)int_free(), \
                            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL))

const char *wifi_sta_err_str(wsta_err_t e)
{
    switch (e) {
    case WSTA_OK:                 return "ok";
    case WSTA_ERR_ARG:            return "bad argument";
    case WSTA_ERR_NOT_CONFIGURED: return "no router configured";
    case WSTA_ERR_BUSY:           return "busy";
    case WSTA_ERR_LOW_RAM:        return "low RAM";
    case WSTA_ERR_WIFI_INIT:      return "Wi-Fi start failed";
    case WSTA_ERR_NO_AP:          return "router not reached (name, password or range)";
    case WSTA_ERR_NO_IP:          return "no IP address";
    case WSTA_ERR_HTTP:           return "connection or TLS error";
    case WSTA_ERR_STATUS:         return "HTTP status not 200";
    case WSTA_ERR_SINK:           return "stopped by receiver";
    case WSTA_ERR_TIMEOUT:        return "timeout";
    case WSTA_ERR_INCOMPLETE:     return "incomplete download";
    }
    return "?";
}

uint32_t wifi_sta_backoff_s(uint32_t n)
{
    static const uint32_t k[] = {0, 60, 300, 900, 1800};
    return n >= sizeof k / sizeof k[0] ? k[sizeof k / sizeof k[0] - 1] : k[n];
}

static void sample_cb(void *arg)
{
    (void)arg;
    uint32_t f = int_free();
    if (f < s_low) {
        s_low = f;
    }
}

static void wifi_ev(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) {
            esp_wifi_connect();
        } else if (id == WIFI_EVENT_STA_DISCONNECTED && !s_stopping) {
            const wifi_event_sta_disconnected_t *d = data;
            s_last_reason = d ? d->reason : 0;
            if (s_retry < CONNECT_RETRIES) {
                s_retry++;
                esp_wifi_connect();
            } else {
                xEventGroupSetBits(s_eg, BIT_FAILED);
            }
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(s_eg, BIT_GOT_IP);
    }
}

/* ---- One HTTPS GET on an up network ------------------------------------------------------ */
static wsta_err_t http_get_once(job_t *j, uint32_t deadline_ms, uint8_t *chunk)
{
    esp_http_client_config_t cfg = {
        .url = j->url,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 1024,
        .buffer_size_tx = 768,
        .keep_alive_enable = false,
        .disable_auto_redirect = true,
        .user_agent = "nav-display",
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        j->r.esp_err = ESP_ERR_NO_MEM;
        return WSTA_ERR_HTTP;
    }
    wsta_err_t out = WSTA_OK;
    esp_err_t e = esp_http_client_open(c, 0);
    if (e != ESP_OK) {
        j->r.esp_err = e;
        out = WSTA_ERR_HTTP;
        goto done;
    }
    int64_t clen = esp_http_client_fetch_headers(c);
    j->r.http_status = esp_http_client_get_status_code(c);
    if (clen < 0 && !esp_http_client_is_chunked_response(c)) {
        j->r.esp_err = (int)clen;
        out = WSTA_ERR_HTTP;
        goto done;
    }
    if (j->r.http_status != 200) {
        out = WSTA_ERR_STATUS;
        if (j->err_body && j->sink) {
            /* Small error body (FMI ExceptionReport text) to the sink; the request stays a failure. */
            int n = esp_http_client_read(c, (char *)chunk, CHUNK_BYTES);
            if (n > 0) {
                (void)j->sink(chunk, (size_t)n, j->ctx);
            }
        }
        goto done;
    }
    for (;;) {
        if (s_low < ABORT_FREE) {
            out = WSTA_ERR_LOW_RAM;
            break;
        }
        if (ms_now() > deadline_ms) {
            out = WSTA_ERR_TIMEOUT;
            break;
        }
        int n = esp_http_client_read(c, (char *)chunk, CHUNK_BYTES);
        if (n > 0) {
            j->req_bytes += (uint32_t)n;
            if (j->sink && j->sink(chunk, (size_t)n, j->ctx) != 0) {
                out = WSTA_ERR_SINK;
                break;
            }
        } else if (n == 0) {
            if (!esp_http_client_is_complete_data_received(c)) {
                out = WSTA_ERR_INCOMPLETE;
            }
            break;
        } else if (n == -ESP_ERR_HTTP_EAGAIN) {
            continue;       /* read timeout slice: the deadline above decides */
        } else {
            j->r.esp_err = n;
            out = j->req_bytes ? WSTA_ERR_INCOMPLETE : WSTA_ERR_HTTP;
            break;
        }
    }
done:
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return out;
}

/* ---- Worker task ------------------------------------------------------------------------- */
static void unwind(esp_netif_t *netif, esp_event_handler_instance_t h1, esp_event_handler_instance_t h2,
                   bool started, bool inited)
{
    s_stopping = true;
    if (started) {
        esp_wifi_disconnect();
        esp_wifi_stop();
    }
    if (h1) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, h1);
    }
    if (h2) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, h2);
    }
    if (inited) {
        esp_wifi_deinit();
    }
    if (netif) {
        esp_netif_destroy_default_wifi(netif);
    }
    if (s_eg) {
        vEventGroupDelete(s_eg);
        s_eg = NULL;
    }
}

static void worker(void *arg)
{
    job_t *j = arg;
    uint32_t t0 = ms_now();
    uint32_t deadline = t0 + j->timeout_ms + CONNECT_TIMEOUT_MS;
    esp_netif_t *netif = NULL;
    esp_event_handler_instance_t h1 = NULL, h2 = NULL;
    bool inited = false, started = false;
    esp_timer_handle_t tmr = NULL;
    uint8_t *chunk = heap_caps_malloc(CHUNK_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    wsta_err_t err = WSTA_OK;
    esp_err_t e = ESP_OK;

    s_low = int_free();
    s_retry = 0;
    s_stopping = false;
    s_last_reason = 0;
    const esp_timer_create_args_t ta = {.callback = sample_cb, .name = "netsta_smp"};
    if (esp_timer_create(&ta, &tmr) == ESP_OK) {
        esp_timer_start_periodic(tmr, SAMPLE_MS * 1000);
    }
    esp_log_level_set("wifi", s_wifi_verbose ? ESP_LOG_INFO : ESP_LOG_WARN);  /* INFO prints the SSID */

    s_eg = xEventGroupCreate();
    if (!chunk || !s_eg) {
        err = WSTA_ERR_LOW_RAM;
        goto out;
    }
    /* esp_netif / the default event loop are created once and kept (they cannot be deleted). Update
     * mode makes the same calls, but never runs in the same boot as this code. */
    STEP("worker up");
    e = esp_netif_init();
    if (e == ESP_OK) {
        e = esp_event_loop_create_default();
        if (e == ESP_ERR_INVALID_STATE) {
            e = ESP_OK;
        }
    }
    if (e == ESP_OK) {
        netif = esp_netif_create_default_wifi_sta();
        if (!netif) {
            e = ESP_FAIL;
        }
    }
    STEP("netif+loop");
    if (e == ESP_OK) {
        wifi_init_config_t wic = WIFI_INIT_CONFIG_DEFAULT();
        wic.nvs_enable = 0;
        /* Lean buffers for a short, low-rate download. The sdkconfig values (16 static RX + 16 static TX
         * buffers, AMPDU) are sized for the update mode's upload and need ~50 KB of internal RAM, which the
         * normal mode does not have next to BLE. These apply to this call only; update mode is unchanged. */
        wic.static_rx_buf_num = WSTA_STATIC_RX;
        wic.dynamic_rx_buf_num = WSTA_DYN_RX;
        wic.tx_buf_type = 1;                      /* dynamic TX buffers (PSRAM first, see sdkconfig.defaults) */
        wic.static_tx_buf_num = 0;
        wic.dynamic_tx_buf_num = WSTA_DYN_TX;
        /* TX buffers live in PSRAM, which the Wi-Fi DMA cannot read: every data frame is copied into a cache
         * buffer in internal RAM first. 0 here broke the WPA2 4-way handshake (EAPOL M2 never sent, reason 15)
         * while auth/assoc (management frames) still worked. sdkconfig default is 32; 8 is enough at 6 TX. */
        wic.cache_tx_buf_num = 8;
        wic.rx_mgmt_buf_type = 1;
        wic.rx_mgmt_buf_num = 5;
        wic.mgmt_sbuf_num = 6;
        wic.ampdu_rx_enable = 0;
        wic.ampdu_tx_enable = 0;
        wic.amsdu_tx_enable = 0;
        e = esp_wifi_init(&wic);
        inited = (e == ESP_OK);
    }
    if (e == ESP_OK) {
        STEP("wifi_init");
        esp_wifi_set_storage(WIFI_STORAGE_RAM);       /* the network is never written to the Wi-Fi NVS area */
        e = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_ev, NULL, &h1);
    }
    if (e == ESP_OK) {
        e = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_ev, NULL, &h2);
    }
    if (e == ESP_OK) {
        char ssid[SET_WIFI_SSID_MAX + 1], pw[SET_WIFI_PW_MAX + 1];
        if (set_get_wifi(ssid, sizeof ssid, pw, sizeof pw) != ND_OK) {
            err = WSTA_ERR_NOT_CONFIGURED;
            goto out;
        }
        wifi_config_t wc = {0};
        memcpy(wc.sta.ssid, ssid, strlen(ssid));          /* <= 32 bytes, NUL not needed */
        memcpy(wc.sta.password, pw, strlen(pw));
        wc.sta.threshold.authmode = pw[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
        wc.sta.pmf_cfg.capable = true;
        wc.sta.pmf_cfg.required = false;
        wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
        wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
        memset(ssid, 0, sizeof ssid);
        memset(pw, 0, sizeof pw);
        e = esp_wifi_set_mode(WIFI_MODE_STA);
        if (e == ESP_OK) {
            e = esp_wifi_set_config(WIFI_IF_STA, &wc);
        }
        memset(&wc, 0, sizeof wc);
    }
    if (e == ESP_OK) {
        e = esp_wifi_start();
        started = (e == ESP_OK);
    }
    if (e != ESP_OK) {
        j->r.esp_err = e;
        err = WSTA_ERR_WIFI_INIT;
        goto out;
    }

    STEP("wifi started");
    uint32_t tc = ms_now();
    EventBits_t b = xEventGroupWaitBits(s_eg, BIT_GOT_IP | BIT_FAILED, pdFALSE, pdFALSE,
                                        pdMS_TO_TICKS(CONNECT_TIMEOUT_MS));
    j->r.connect_ms = ms_now() - tc;
    if (!(b & BIT_GOT_IP)) {
        j->r.esp_err = s_last_reason;
        err = ((b & BIT_FAILED) || s_last_reason) ? WSTA_ERR_NO_AP : WSTA_ERR_NO_IP;
        goto out;
    }
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        j->r.rssi = ap.rssi;
    }
    /* Requests of the session, one after the other on the same Wi-Fi link (a TLS handshake each). */
    for (unsigned idx = 0; idx < WSTA_MAX_REQS; idx++) {
        wsta_req_t rq = {0};
        if (!j->next(j->sctx, idx, &rq)) {
            break;
        }
        wsta_err_t re;
        j->req_bytes = 0;
        j->r.http_status = 0;
        if (!rq.url || !rq.sink || strncmp(rq.url, "https://", 8) != 0) {
            re = WSTA_ERR_ARG;
        } else if (s_low < ABORT_FREE || int_free() < ABORT_FREE) {
            re = WSTA_ERR_LOW_RAM;
        } else {
            j->url = rq.url;
            j->sink = rq.sink;
            j->ctx = rq.ctx;
            j->err_body = rq.error_body;
            re = WSTA_ERR_HTTP;
            for (int a = 1; a <= HTTP_ATTEMPTS; a++) {
                j->r.attempts = (uint8_t)a;
                j->r.http_status = 0;
                re = http_get_once(j, deadline, chunk);
                /* Retry only transport failures before any byte reached the sink (it cannot be rewound). */
                if (re != WSTA_ERR_HTTP || j->req_bytes != 0 || ms_now() > deadline || a == HTTP_ATTEMPTS) {
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(a == 1 ? 2000 : 5000));
            }
        }
        j->r.bytes += j->req_bytes;
        if (j->done) {
            j->done(j->sctx, idx, re, j->r.http_status, j->req_bytes);
        }
        if (re != WSTA_OK && err == WSTA_OK) {
            err = re;                       /* the session reports the first problem */
        }
        if (re == WSTA_ERR_LOW_RAM || re == WSTA_ERR_TIMEOUT) {
            break;
        }
    }
out:
    if (tmr) {
        esp_timer_stop(tmr);
        esp_timer_delete(tmr);
    }
    STEP("before unwind");
    unwind(netif, h1, h2, started, inited);
    free(chunk);
    STEP("after unwind");
    j->r.err = err;
    j->r.int_free_low = s_low;
    j->r.duration_ms = ms_now() - t0;
    j->r.stack_hwm = (uint32_t)uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);
}

/* ---- Public API ---------------------------------------------------------------------------- */
void wifi_sta_init(wsta_utc_fn utc)
{
    s_utc = utc;
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        s_done = xSemaphoreCreateBinary();
    }
}

void wifi_sta_get_stats(wsta_stats_t *out)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_stats;
    portEXIT_CRITICAL(&s_mux);
}

void wifi_sta_set_verbose(bool on)
{
    s_wifi_verbose = on;
}

/* Wi-Fi disconnect reason (wifi_err_reason_t) in plain words, for WSTA_ERR_NO_AP. */
static const char *reason_str(int r)
{
    switch (r) {
    case 0:   return "";
    case 2:   return "auth expired";
    case 15:  /* 4-way handshake timeout */
    case 204: /* handshake timeout */
    case 202: return "password rejected";
    case 201: return "network not found (name, 2.4 GHz band, range)";
    case 203: return "association refused";
    case 205: return "connection failed";
    case 210: return "network found, security mode not supported";
    case 211: return "network found, security below the minimum";
    case 212: return "network found, signal too weak";
    default:  return "other";
    }
}

void wifi_sta_log_result(const wsta_result_t *r)
{
    if (r->err == WSTA_ERR_NO_AP) {
        ESP_LOGW(TAG, "Wi-Fi disconnect reason %d: %s", r->esp_err, reason_str(r->esp_err));
    }
    ESP_LOGI(TAG, "fetch %s: HTTP %d,%" PRIu32 " B in %" PRIu32 " ms (connect %" PRIu32 " ms), RSSI %d dBm, "
             "attempts %u, internal free: start %" PRIu32 " B, lowest during %" PRIu32 " B, min ever %" PRIu32
             " B, end %" PRIu32 " B, worker stack unused %" PRIu32 " B%s",
             wifi_sta_err_str(r->err), r->http_status, r->bytes, r->duration_ms, r->connect_ms, r->rssi,
             (unsigned)r->attempts, r->int_free_start, r->int_free_low, r->int_min_ever, r->int_free_end,
             r->stack_hwm, r->int_min_ever < WSTA_FLOOR_FREE ? "  ** BELOW THE 48 KB FLOOR **" : "");
}

static void record(const wsta_result_t *r)
{
    portENTER_CRITICAL(&s_mux);
    s_stats.fetches++;
    if (r->err == WSTA_OK) {
        s_stats.ok++;
        s_stats.consecutive_fail = 0;
        s_stats.last_success_utc_ms = r->utc_ms;
    } else {
        s_stats.failed++;
        s_stats.consecutive_fail++;
    }
    s_stats.last = *r;
    portEXIT_CRITICAL(&s_mux);
}

wsta_err_t wifi_sta_session(wsta_next_fn next, wsta_done_fn done, void *sctx, uint32_t timeout_ms,
                            wsta_result_t *res)
{
    wsta_result_t local;
    if (!res) {
        res = &local;
    }
    memset(res, 0, sizeof *res);
    if (!s_lock || !next || timeout_ms == 0) {
        res->err = WSTA_ERR_ARG;
        return res->err;
    }
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) {
        res->err = WSTA_ERR_BUSY;
        return res->err;
    }
    portENTER_CRITICAL(&s_mux);
    s_stats.running = true;
    portEXIT_CRITICAL(&s_mux);

    job_t *j = heap_caps_calloc(1, sizeof *j, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j) {
        res->err = WSTA_ERR_LOW_RAM;
    } else if (!set_wifi_is_set()) {
        res->err = WSTA_ERR_NOT_CONFIGURED;
    } else if (int_free() < WSTA_MIN_FREE_START) {
        res->int_free_start = int_free();
        res->err = WSTA_ERR_LOW_RAM;
        ESP_LOGW(TAG, "refused: internal free %" PRIu32 " B < %u B", res->int_free_start,
                 (unsigned)WSTA_MIN_FREE_START);
    } else {
        j->next = next;
        j->done = done;
        j->sctx = sctx;
        j->timeout_ms = timeout_ms;
        j->r.int_free_start = int_free();
        xSemaphoreTake(s_done, 0);
        j->stack = heap_caps_malloc(WORKER_STACK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        j->tcb = heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!j->stack || !j->tcb ||
            !xTaskCreateStaticPinnedToCore(worker, "netsta", WORKER_STACK / sizeof(StackType_t), j, WORKER_PRIO,
                                           j->stack, j->tcb, WORKER_CORE)) {
            res->err = WSTA_ERR_WIFI_INIT;
        } else {
            xSemaphoreTake(s_done, portMAX_DELAY);
            vTaskDelay(pdMS_TO_TICKS(150));        /* let the idle task free the worker's stack */
            *res = j->r;
            res->int_free_end = int_free();
        }
    }
    if (j) {
        free(j->stack);
        free(j->tcb);
    }
    free(j);
    res->utc_ms = utc_now();
    res->int_min_ever = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    record(res);
    portENTER_CRITICAL(&s_mux);
    s_stats.running = false;
    portEXIT_CRITICAL(&s_mux);
    xSemaphoreGive(s_lock);
    return res->err;
}

/* One request = a session of one. */
static bool single_next(void *c, unsigned idx, wsta_req_t *out)
{
    if (idx != 0) {
        return false;
    }
    *out = *(const wsta_req_t *)c;
    return true;
}

wsta_err_t wifi_sta_fetch(const char *url, wifi_sta_sink_fn sink, void *ctx, uint32_t timeout_ms,
                          wsta_result_t *res)
{
    if (!url || !sink || strncmp(url, "https://", 8) != 0) {
        if (res) {
            memset(res, 0, sizeof *res);
            res->err = WSTA_ERR_ARG;
        }
        return WSTA_ERR_ARG;
    }
    wsta_req_t rq = {.url = url, .sink = sink, .ctx = ctx};
    return wifi_sta_session(single_next, NULL, &rq, timeout_ms, res);
}
