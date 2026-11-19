/* Test hooks for the update mode (wave 5, O3). Compiled only with CONFIG_ND_UPDATE_TEST
 * (sdkconfig.updtest, docs/BUILD.md "Testing update mode"). Never part of a release image.
 *
 * Normal mode: console (UART0) command "update N" restarts into update mode with scenario N.
 * Update mode: after the server is up, a task talks to it over 127.0.0.1 (no radio needed):
 *   1  rejects: wrong project, wrong chip, not an image, truncated image; then POST /api/cancel
 *   2  full upload of the running image (read back from its own partition) into the other slot
 *   3  display stress: for 150 s, flash-writing truncated uploads + status polls (watch the drift counter)
 *   4  nothing: waits for the idle timeout (CONFIG_ND_UPDATE_IDLE_S)
 *   5  log download (O4) self-test in app_update_logs.c: listing, files, zip, rejects */
#include "sdkconfig.h"
#if CONFIG_ND_UPDATE_TEST

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "app_update.h"
#include "fwu.h"

static const char *TAG = "upd_test";

static RTC_NOINIT_ATTR uint32_t s_scn[2];
#define SCN_MAGIC 0x7E57C0DEu

/* ---- Normal mode: console ---------------------------------------------------------------------- */
extern void app_update_enter(void);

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

static void console_task(void *arg)
{
    (void)arg;
    char line[32];
    size_t n = 0;
    ESP_LOGW(TAG, "TEST BUILD: type \"update 1\" .. \"update 5\" + Enter to enter update mode");
    for (;;) {
        int c = con_getc();
        if (c == EOF) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (c == '\r' || c == '\n') {
            line[n] = 0;
            n = 0;
            int k = 0;
            if (sscanf(line, "update %d", &k) == 1 && k >= 1 && k <= 5) {
                s_scn[0] = SCN_MAGIC;
                s_scn[1] = (uint32_t)k;
                ESP_LOGW(TAG, "console: entering update mode, scenario %d", k);
                app_update_enter();
            }
        } else if (n + 1 < sizeof line) {
            line[n++] = (char)c;
        }
    }
}

void app_update_test_console_start(void)
{
    xTaskCreate(console_task, "upd_con", 4096, NULL, 1, NULL);
}

/* ---- Update mode: loopback client ------------------------------------------------------------- */
#define HDR 288

typedef struct {
    const esp_partition_t *src;
    size_t len;
    uint8_t head[HDR];
} body_t;

static int http(const char *method, const char *path, const body_t *b, char *resp, size_t rn)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(80), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof a) != 0) {
        ESP_LOGE(TAG, "connect failed");
        if (s >= 0) close(s);
        return -1;
    }
    struct timeval tv = {.tv_sec = 60};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char h[160];
    int hl = snprintf(h, sizeof h, "%s %s HTTP/1.1\r\nHost: 192.168.4.1\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
                      method, path, (unsigned)(b ? b->len : 0));
    send(s, h, hl, 0);
    if (b) {
        send(s, b->head, b->len < HDR ? b->len : HDR, 0);
        uint8_t *buf = malloc(4096);
        for (size_t off = HDR; buf && off < b->len;) {
            size_t n = b->len - off < 4096 ? b->len - off : 4096;
            if (b->src) {
                esp_partition_read(b->src, off, buf, n);
            } else {
                memset(buf, 0, n);
            }
            if (send(s, buf, n, 0) < 0) {
                break;      /* server closed: it answered already */
            }
            off += n;
        }
        free(buf);
    }
    size_t got = 0;
    for (;;) {                      /* until the body is complete (the server keeps the socket open) */
        int r = recv(s, resp + got, rn - 1 - got, 0);
        if (r <= 0) break;
        got += (size_t)r;
        resp[got] = 0;
        const char *he = strstr(resp, "\r\n\r\n");
        const char *cl = strstr(resp, "Content-Length: ");
        if (he && cl && got >= (size_t)(he + 4 - resp) + (size_t)atoi(cl + 16)) break;
    }
    resp[got] = 0;
    close(s);
    int status = 0;
    sscanf(resp, "HTTP/1.1 %d", &status);
    return status;
}

static const char *body_of(const char *resp)
{
    const char *p = strstr(resp, "\r\n\r\n");
    return p ? p + 4 : resp;
}

static void expect(const char *what, int got, int want, const char *resp)
{
    ESP_LOGI(TAG, "%s %s: HTTP %d (want %d): %s", got == want ? "PASS" : "FAIL", what, got, want, body_of(resp));
}

static size_t image_len(const esp_partition_t *p)
{
    uint8_t *b = malloc(4096);
    size_t len = 0;
    for (size_t end = p->size; b && end > 0 && !len;) {
        size_t n = end >= 4096 ? 4096 : end;
        esp_partition_read(p, end - n, b, n);
        for (size_t i = n; i > 0; i--) {
            if (b[i - 1] != 0xFF) {
                len = end - n + i;
                break;
            }
        }
        end -= n;
    }
    free(b);
    return len;
}

extern void app_update_logs_selftest(void);     /* app_update_logs.c (O4), scenario 5 */

static void test_task(void *arg)
{
    (void)arg;
    uint32_t scn = (s_scn[0] == SCN_MAGIC) ? s_scn[1] : 0;
    s_scn[0] = 0;
    vTaskDelay(pdMS_TO_TICKS(3000));
    ESP_LOGW(TAG, "TEST SCENARIO %u", (unsigned)scn);
    char *resp = malloc(1024);
    const esp_partition_t *run = esp_ota_get_running_partition();
    size_t ilen = image_len(run);
    ESP_LOGI(TAG, "running image %s: %u bytes", run->label, (unsigned)ilen);

    expect("GET /api/status", http("GET", "/api/status", NULL, resp, 1024), 200, resp);
    expect("GET /", http("GET", "/", NULL, resp, 1024), 200, "(page)");
    expect("GET /nonexistent (captive portal redirect)", http("GET", "/generate_204", NULL, resp, 1024), 302, "");

    if (scn == 1) {
        body_t b = {.src = run, .len = ilen};
        esp_partition_read(run, 0, b.head, HDR);
        uint8_t good[HDR];
        memcpy(good, b.head, HDR);

        memcpy(b.head + 32 + 48, "speaker_clock", 14);
        expect("wrong project", http("POST", "/api/firmware", &b, resp, 1024), 400, resp);
        memcpy(b.head, good, HDR);
        b.head[12] = 18;
        expect("wrong chip (P4)", http("POST", "/api/firmware", &b, resp, 1024), 400, resp);
        memcpy(b.head, good, HDR);
        memset(b.head, 'x', HDR);
        b.len = 5000;
        expect("not an image (text)", http("POST", "/api/firmware", &b, resp, 1024), 400, resp);
        b.len = 100;
        expect("too short (100 bytes)", http("POST", "/api/firmware", &b, resp, 1024), 400, resp);
        memcpy(b.head, good, HDR);
        b.len = ilen / 2;
        expect("truncated image (half)", http("POST", "/api/firmware", &b, resp, 1024), 400, resp);
        b.len = 7 * 1024 * 1024;
        expect("larger than the slot (7 MB)", http("POST", "/api/firmware", &b, resp, 1024), 400, resp);
        expect("status after rejects", http("GET", "/api/status", NULL, resp, 1024), 200, resp);
        const esp_partition_t *oth = esp_ota_get_next_update_partition(NULL);
        ESP_LOGI(TAG, "boot partition still %s (must be %s)", esp_ota_get_boot_partition()->label, run->label);
        (void)oth;
        expect("POST /api/cancel", http("POST", "/api/cancel", NULL, resp, 1024), 200, resp);
    } else if (scn == 2) {
        body_t b = {.src = run, .len = ilen};
        esp_partition_read(run, 0, b.head, HDR);
        expect("full upload of the running image", http("POST", "/api/firmware", &b, resp, 1024), 200, resp);
        ESP_LOGI(TAG, "boot partition now %s", esp_ota_get_boot_partition()->label);
    } else if (scn == 3) {
        body_t b = {.src = run, .len = ilen / 2};
        esp_partition_read(run, 0, b.head, HDR);
        int ok = 0, n = 0;
        for (int64_t t0 = esp_timer_get_time(); esp_timer_get_time() - t0 < 150LL * 1000000; n++) {
            ok += http("POST", "/api/firmware", &b, resp, 1024) == 400;
            http("GET", "/api/status", NULL, resp, 1024);
            vTaskDelay(pdMS_TO_TICKS(1500));
        }
        ESP_LOGI(TAG, "stress done: %d of %d truncated uploads rejected cleanly; drift counter is logged by the monitor", ok, n);
    } else if (scn == 5) {
        app_update_logs_selftest();
    } else {
        ESP_LOGI(TAG, "scenario %u: idle, waiting for the timeout (%d s)", (unsigned)scn, CONFIG_ND_UPDATE_IDLE_S);
    }
    free(resp);
    vTaskDelete(NULL);
}

void app_update_test_start(void)
{
    xTaskCreate(test_task, "upd_test", 6144, NULL, 3, NULL);
}

#endif /* CONFIG_ND_UPDATE_TEST */
