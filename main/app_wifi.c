/* Glue for the Wi-Fi station client (wave 6, W3): UTC source for netsta and, in test builds only
 * (CONFIG_ND_WIFI_TEST, sdkconfig.wifitest), a UART0 console to enter the router credentials and run a
 * test fetch before the Settings page (W6) exists. See docs/BUILD.md "Testing the Wi-Fi client".
 *
 * Console (UART0, 115200, Enter ends a line; arguments may be "quoted"):
 *   wifi set <ssid> <password>   store the router network ("" as password = open network)
 *   wifi clear                   forget it
 *   wifi status                  "set" / "not set" and the statistics (never the values)
 *   wifi test [https-url]        one fetch; logs status, bytes, time, RSSI and internal RAM
 * Credentials are never printed or logged by the firmware. Your terminal may echo what you type:
 * use a monitor with local echo off, or the config.json "wifi" entry on the SD card instead. */
#include "sdkconfig.h"

#include "app.h"
#include "app_wifi.h"
#include "netsta.h"

static int64_t utc_cb(void)
{
    return (int64_t)app_utc_now(nd_now_ms());
}

#if CONFIG_ND_WIFI_TEST

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "set.h"

static const char *TAG = "wifi_test";

#define DEFAULT_URL "https://opendata.fmi.fi/wfs?service=WFS&version=2.0.0&request=getCapabilities"

typedef struct {
    uint32_t bytes;
    uint32_t sum;        /* trivial checksum: proves the stream is delivered in order, nothing more */
} sink_t;

static int sink_cb(const uint8_t *d, size_t n, void *ctx)
{
    sink_t *s = ctx;
    s->bytes += (uint32_t)n;
    for (size_t i = 0; i < n; i++) {
        s->sum = s->sum * 31u + d[i];
    }
    return 0;
}

/* Split line into up to max tokens in place; "quoted" tokens may contain spaces. */
static int tokenize(char *line, char **tok, int max)
{
    int n = 0;
    char *p = line;
    while (*p && n < max) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (!*p) {
            break;
        }
        if (*p == '"') {
            tok[n++] = ++p;
            while (*p && *p != '"') {
                p++;
            }
        } else {
            tok[n++] = p;
            while (*p && *p != ' ' && *p != '\t') {
                p++;
            }
        }
        if (*p) {
            *p++ = '\0';
        }
    }
    return n;
}

static void do_test(const char *url)
{
    sink_t s = {0};
    ESP_LOGI(TAG, "test fetch started (internal free %u B)", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    wsta_result_t r;
    wifi_sta_fetch(url, sink_cb, &s, 60000, &r);
    wifi_sta_log_result(&r);
    ESP_LOGI(TAG, "test fetch done: %s, sink saw %u B, checksum %08x, UTC %lld ms",
             wifi_sta_err_str(r.err), (unsigned)s.bytes, (unsigned)s.sum, (long long)r.utc_ms);
}

static void do_status(void)
{
    wsta_stats_t st;
    wifi_sta_get_stats(&st);
    ESP_LOGI(TAG, "router: %s; weather %s; fetches %u (ok %u, failed %u), last success UTC %lld ms, last result: %s",
             set_wifi_is_set() ? "set" : "not set", set_get_b(SET_WX_ENABLE) ? "on" : "off",
             (unsigned)st.fetches, (unsigned)st.ok, (unsigned)st.failed, (long long)st.last_success_utc_ms,
             wifi_sta_err_str(st.last.err));
}

static void console_task(void *arg)
{
    (void)arg;
    char line[200];
    size_t n = 0;
    ESP_LOGW(TAG, "TEST BUILD: \"wifi set <ssid> <password>\", \"wifi clear\", \"wifi status\", \"wifi test [url]\" + Enter");
    for (;;) {
        int c = getchar();
        if (c == EOF) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (c != '\r' && c != '\n') {
            if (n + 1 < sizeof line) {
                line[n++] = (char)c;
            }
            continue;
        }
        line[n] = '\0';
        n = 0;
        char *t[4];
        int k = tokenize(line, t, 4);
        if (k >= 1 && strcmp(t[0], "wifi") == 0) {
            if (k >= 3 && strcmp(t[1], "set") == 0) {
                nd_err_t e = set_put_wifi(t[2], k >= 4 ? t[3] : "");
                if (e == ND_OK) {
                    set_flush(nd_now_ms(), true);
                    set_put_b(SET_WX_ENABLE, true);
                    set_flush(nd_now_ms(), true);
                }
                ESP_LOGI(TAG, "router credentials %s (not shown)", e == ND_OK ? "stored" : "REJECTED (SSID 1..32, password 8..63 chars)");
            } else if (k >= 2 && strcmp(t[1], "clear") == 0) {
                set_clear_wifi();
                set_flush(nd_now_ms(), true);
                ESP_LOGI(TAG, "router credentials cleared");
            } else if (k >= 2 && strcmp(t[1], "status") == 0) {
                do_status();
            } else if (k >= 2 && strcmp(t[1], "test") == 0) {
                do_test(k >= 3 ? t[2] : DEFAULT_URL);
            }
        }
        memset(line, 0, sizeof line);     /* the line may have held a password */
    }
}

#endif /* CONFIG_ND_WIFI_TEST */

void app_wifi_start(void)
{
    wifi_sta_init(utc_cb);
#if CONFIG_ND_WIFI_TEST
    xTaskCreate(console_task, "wifi_con", 4096, NULL, 1, NULL);
#endif
}
