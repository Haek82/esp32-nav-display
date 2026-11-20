/* Glue for the Wi-Fi station client (wave 6, W3): UTC source for netsta and, in test builds only
 * (CONFIG_ND_WIFI_TEST, sdkconfig.wifitest), a UART0 console to enter the router credentials and run a
 * test fetch before the Settings page (W6) exists. See docs/BUILD.md "Testing the Wi-Fi client".
 *
 * Console (UART0, 115200, Enter ends a line; arguments may be "quoted"):
 *   wifi set <ssid> <password>   store the router network ("" as password = open network)
 *   wifi clear                   forget it
 *   wifi status                  "set" / "not set" and the statistics (never the values)
 *   wifi test [https-url]        one fetch; logs status, bytes, time, RSSI and internal RAM
 *   wifi testnb [https-url]      the same with the Victron BLE scan paused during the fetch
 *   wx status                    weather service state, data ages, warnings (W4)
 *   wx now                       "Update now": one weather fetch (needs wx_en on, router, SD, GNSS time and position)
 *   wx pos <lat> <lon> <unix>    TEST ONLY: the weather service uses this position and this UTC (seconds, runs on)
 *                                instead of GNSS; "wx pos off" returns to the real sources (W6a desk test)
 * Credentials are never printed or logged by the firmware. Your terminal may echo what you type:
 * use a monitor with local echo off, or the config.json "wifi" entry on the SD card instead. */
#include "sdkconfig.h"

#include "app.h"
#include "app_weather.h"
#include "app_wifi.h"
#include "netsta.h"

static int64_t utc_cb(void)
{
    return (int64_t)app_utc_now(nd_now_ms());
}

#if CONFIG_ND_WIFI_TEST

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "set.h"
#include "vic_ble.h"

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

static void do_test(const char *url, bool pause_ble)
{
    sink_t s = {0};
    bool ble_was = pause_ble && vic_ble_is_running();
    if (ble_was) {
        vic_ble_stop();                     /* experiment: radio time for Wi-Fi only */
        ESP_LOGI(TAG, "Victron BLE scan paused for the test");
    }
    ESP_LOGI(TAG, "test fetch started (internal free %u B)", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    wsta_result_t r;
    wifi_sta_set_verbose(pause_ble);
    wifi_sta_fetch(url, sink_cb, &s, 60000, &r);
    wifi_sta_set_verbose(false);
    wifi_sta_log_result(&r);
    if (ble_was) {
        vic_ble_start();
        ESP_LOGI(TAG, "Victron BLE scan resumed");
    }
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

/* Console input: getchar() on UART0 without a driver hits EOF once and stays at EOF (sticky newlib flag), so
 * install the UART driver (RX buffer only: ESP_LOG keeps its own write path) and read through it. */
static int con_getc(void)
{
    const uart_port_t port = (uart_port_t)CONFIG_ESP_CONSOLE_UART_NUM;
    if (!uart_is_driver_installed(port)) {
        uart_driver_install(port, 512, 0, 0, NULL, 0);
    }
    uint8_t ch;
    return uart_read_bytes(port, &ch, 1, pdMS_TO_TICKS(200)) == 1 ? (int)ch : EOF;
}

static void do_wx_status(void)
{
    static aw_snapshot_t s;      /* 7.5 KB: not on the console stack */
    app_weather_get(&s);
    ESP_LOGI(TAG, "weather: %s; forecast %s (fetched UTC %u, analysis %u), waves %s, warnings %s (%u in force, %u relevant of %u); "
             "last OK UTC %u, next UTC %u, fails in a row %u; last fetch %u B in %u ms, RSSI %d, min internal free %u B",
             s.status, s.have_forecast ? "yes" : "no", (unsigned)s.forecast_fetch_utc, (unsigned)s.forecast.analysis_utc,
             s.have_waves ? "yes" : "no", s.warn_known ? "known" : "unknown", (unsigned)s.n_warn, (unsigned)s.n_relevant,
             (unsigned)s.n_sea_total, (unsigned)s.last_ok_utc, (unsigned)s.next_fetch_utc, (unsigned)s.consecutive_fail,
             (unsigned)s.bytes, (unsigned)s.duration_ms, s.rssi, (unsigned)s.int_min_ever);
    for (unsigned i = 0; i < s.n_warn; i++) {
        ESP_LOGI(TAG, "  warning %u: %s %s %s, wind %d m/s, wave %d dm: %s%s", i, s.warn[i].event_code, s.warn[i].severity,
                 s.warn[i].color, s.warn[i].wind_ms, s.warn[i].wave_dm, s.warn[i].headline,
                 s.warn[i].nearest ? " [NEAREST AREA]" : "");
        ESP_LOGI(TAG, "    nearest area %s (%s) %.1f km, hit areas %u", s.warn[i].near_metarea, s.warn[i].near_name,
                 (double)s.warn[i].near_km, (unsigned)s.warn[i].n_hit);
    }
    ESP_LOGI(TAG, "observations: %s, fetched UTC %u, data UTC %u, %u station(s) listed, %u with wind in %u NM",
             s.have_obs ? "yes" : "no", (unsigned)s.obs_fetch_utc, (unsigned)s.obs.obs_utc, (unsigned)s.obs.n,
             (unsigned)s.obs.n_total, (unsigned)s.obs.radius_nm);
    for (unsigned i = 0; i < s.obs.n; i++) {
        const wx_obs_station_t *o = &s.obs.st[i];
        ESP_LOGI(TAG, "  %-24s %2u %5.1f NM %03u: wind %.1f gust %.1f m/s dir %.0f, %.1f C, %.1f hPa", o->name,
                 (unsigned)o->fmisid % 100, (double)o->dist_nm, (unsigned)o->bearing, (double)wx_obs_value(o, WX_OB_WS),
                 (double)wx_obs_value(o, WX_OB_WG), (double)wx_obs_value(o, WX_OB_WD),
                 (double)wx_obs_value(o, WX_OB_TEMP), (double)wx_obs_value(o, WX_OB_PRES));
    }
}

static void console_task(void *arg)
{
    (void)arg;
    char line[200];
    size_t n = 0;
    ESP_LOGW(TAG, "TEST BUILD: \"wifi set <ssid> <password>\", \"wifi clear\", \"wifi status\", \"wifi test [url]\" + Enter");
    for (;;) {
        int c = con_getc();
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
        char *t[6];
        int k = tokenize(line, t, 6);
        if (k >= 1 && strcmp(t[0], "wifi") == 0) {
            if (k >= 3 && strcmp(t[1], "set") == 0) {
                nd_err_t e = set_put_wifi(t[2], k >= 4 ? t[3] : "");
                if (e == ND_OK) {
                    set_flush(nd_now_ms(), true);
                    set_put_b(SET_WX_ENABLE, true);
                    set_flush(nd_now_ms(), true);
                }
                ESP_LOGI(TAG, "router credentials %s (not shown)", e == ND_OK ? "stored" : "REJECTED (SSID 1..32, password 8..63 chars)");
            } else if (k >= 3 && strcmp(t[1], "check") == 0) {
                /* compares the stored password with the given one; prints only match / differ and lengths */
                char cs[SET_WIFI_SSID_MAX + 1], cp[SET_WIFI_PW_MAX + 1];
                if (set_get_wifi(cs, sizeof cs, cp, sizeof cp) == ND_OK) {
                    bool same = strcmp(cp, t[2]) == 0;
                    ESP_LOGI(TAG, "stored password %s the given one (stored %u chars, given %u)",
                             same ? "MATCHES" : "DIFFERS from", (unsigned)strlen(cp), (unsigned)strlen(t[2]));
                } else {
                    ESP_LOGI(TAG, "no router stored");
                }
                memset(cp, 0, sizeof cp);
                memset(cs, 0, sizeof cs);
            } else if (k >= 2 && strcmp(t[1], "clear") == 0) {
                set_clear_wifi();
                set_flush(nd_now_ms(), true);
                ESP_LOGI(TAG, "router credentials cleared");
            } else if (k >= 2 && strcmp(t[1], "status") == 0) {
                do_status();
            } else if (k >= 2 && strcmp(t[1], "test") == 0) {
                do_test(k >= 3 ? t[2] : DEFAULT_URL, false);
            } else if (k >= 2 && strcmp(t[1], "testnb") == 0) {
                do_test(k >= 3 ? t[2] : DEFAULT_URL, true);
            }
        }
        if (k >= 2 && strcmp(t[0], "wx") == 0) {
            if (strcmp(t[1], "status") == 0) {
                do_wx_status();
            } else if (strcmp(t[1], "pos") == 0) {
                if (k >= 5) {
                    app_weather_test_inject(strtod(t[2], NULL), strtod(t[3], NULL), (uint32_t)strtoul(t[4], NULL, 10));
                    ESP_LOGI(TAG, "weather test position %.4f %.4f, UTC %lu injected", strtod(t[2], NULL), strtod(t[3], NULL),
                             strtoul(t[4], NULL, 10));
                } else {
                    app_weather_test_inject(0, 0, 0);
                    ESP_LOGI(TAG, "weather test position off");
                }
            } else if (strcmp(t[1], "offline") == 0) {
                app_weather_test_offline(k >= 3 && atoi(t[2]) != 0);
                ESP_LOGI(TAG, "weather test offline mode %s", k >= 3 && atoi(t[2]) != 0 ? "ON" : "off");
            } else if (strcmp(t[1], "int") == 0 && k >= 3) {
                set_put_i(SET_WX_INTERVAL_MIN, atoi(t[2]));
                set_flush(nd_now_ms(), true);
                ESP_LOGI(TAG, "weather interval now %d min", (int)set_get_i(SET_WX_INTERVAL_MIN));
            } else if (strcmp(t[1], "now") == 0) {
                ESP_LOGI(TAG, "weather update now: %s", app_weather_update_now() ? "requested" : "not possible now (see wx status)");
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
