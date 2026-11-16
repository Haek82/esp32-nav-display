/* T42b: serial scenario replay (see replay.h for the protocol). */
#include "sdkconfig.h"

#if CONFIG_ND_REPLAY

#include <stdio.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "bd.h"
#include "n2k_twai.h"
#include "replay.h"

static const char *TAG = "replay";

#define RPL_UART        UART_NUM_0
#define RPL_SYNC        0xA5
#define RPL_FRAME_LEN   19
#define RPL_T_END       0x80
#define RPL_T_NOP       0x81
#define RPL_IDLE_US     (5 * 1000 * 1000)   /* no valid frame for 5 s: back to text mode */
#define RPL_BASE_BAUD   115200
#define MS_TO_KN        1.943844
#define RAD_TO_DEG      57.29577951308232

typedef struct {
    uint32_t frames;       /* valid frames received (data + control) */
    uint32_t injected;     /* data frames handed to the N2K RX queue */
    uint32_t q_drop;       /* data frames the N2K queue could not take */
    uint32_t crc_err;      /* complete 19-byte candidates with a bad CRC */
    uint32_t junk_bytes;   /* bytes skipped while looking for a sync byte */
    uint32_t uart_ovf;     /* UART FIFO overflow / ring buffer full events */
} rpl_stats_t;

static replay_probe_fn s_probe;
static rpl_stats_t     s_st;
static bool            s_binary;
static uint64_t        s_scn_ms;          /* scenario time = sum of the frame deltas */
static int64_t         s_last_ok_us;
static QueueHandle_t   s_evq;

/* ---- Scaled clock -----------------------------------------------------------------------------
 * The whole application takes its time from nd_now_ms(). For fast-forward (--speed N) the clock runs
 * N times faster than real time (linker --wrap=nd_now_ms, set in this component's CMakeLists), so
 * navcore, alarms and the registry see scenario time. Monotonic: a scale change rebases at "now". */
extern nd_time_ms_t __real_nd_now_ms(void);
static portMUX_TYPE s_clk_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t      s_clk_real_us;       /* esp_timer value at the last rebase */
static int64_t      s_clk_virt_us;       /* virtual time at the last rebase */
static double       s_clk_scale = 1.0;

static int64_t clk_virt_us_locked(int64_t real_us)
{
    return s_clk_virt_us + (int64_t)((double)(real_us - s_clk_real_us) * s_clk_scale);
}

nd_time_ms_t __wrap_nd_now_ms(void)
{
    int64_t r = esp_timer_get_time();
    portENTER_CRITICAL(&s_clk_mux);
    int64_t v = clk_virt_us_locked(r);
    portEXIT_CRITICAL(&s_clk_mux);
    return (nd_time_ms_t)(v / 1000);
}

static void clk_set_scale(double scale)
{
    int64_t r = esp_timer_get_time();
    portENTER_CRITICAL(&s_clk_mux);
    s_clk_virt_us = clk_virt_us_locked(r);
    s_clk_real_us = r;
    s_clk_scale = scale;
    portEXIT_CRITICAL(&s_clk_mux);
}

double replay_clock_scale(void)
{
    return s_clk_scale;
}

static uint8_t crc8(const uint8_t *p, size_t n)
{
    uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) {
            c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
        }
    }
    return c;
}

static void set_baud(uint32_t baud)
{
    fflush(stdout);
    uart_wait_tx_done(RPL_UART, pdMS_TO_TICKS(200));
    uart_set_baudrate(RPL_UART, baud);
}

static void enter_binary(uint32_t baud, double speed)
{
    printf("REPLAY-SWITCH %u\n", (unsigned)baud);
    set_baud(baud);
    memset(&s_st, 0, sizeof s_st);
    s_scn_ms = 0;
    s_binary = true;
    clk_set_scale(speed);
    s_last_ok_us = esp_timer_get_time();
    vTaskDelay(pdMS_TO_TICKS(300));   /* the PC switches its baud rate meanwhile, then waits for the line below */
    uart_flush_input(RPL_UART);
    printf("REPLAY-BINARY %u\n", (unsigned)baud);
}

static void leave_binary(const char *why)
{
    set_baud(RPL_BASE_BAUD);
    s_binary = false;
    clk_set_scale(1.0);
    vTaskDelay(pdMS_TO_TICKS(400));   /* give the PC time to follow to the base rate before the summary */
    printf("REPLAY-END (%s): scn %.3f s, frames %u, injected %u, q_drop %u, crc_err %u, junk %u, uart_ovf %u\n",
           why, (double)s_scn_ms / 1000.0, (unsigned)s_st.frames, (unsigned)s_st.injected, (unsigned)s_st.q_drop,
           (unsigned)s_st.crc_err, (unsigned)s_st.junk_bytes, (unsigned)s_st.uart_ovf);
}

static void on_frame(const uint8_t *f)
{
    uint32_t id = (uint32_t)f[1] | ((uint32_t)f[2] << 8) | ((uint32_t)f[3] << 16) | ((uint32_t)f[4] << 24);
    uint8_t  type = f[5];
    uint32_t dt = (uint32_t)f[14] | ((uint32_t)f[15] << 8) | ((uint32_t)f[16] << 16) | ((uint32_t)f[17] << 24);

    s_st.frames++;
    s_last_ok_us = esp_timer_get_time();
    s_scn_ms += dt;
    if (type <= 8) {
        if (n2k_bus_inject_frame(id, &f[6], type) == ESP_OK) {
            s_st.injected++;
        } else {
            s_st.q_drop++;
        }
    } else if (type == RPL_T_END) {
        leave_binary("PC finished");
    }
    /* RPL_T_NOP: only refreshes the idle timer */
}

/* Byte-wise framing with resync: collect 19 bytes starting at a sync byte; on a CRC error drop the
 * sync byte and restart at the next 0xA5 inside what was collected. */
static uint8_t s_acc[RPL_FRAME_LEN];
static int     s_n;

static void feed_binary(const uint8_t *p, int len)
{
    for (int i = 0; i < len && s_binary; i++) {
        uint8_t b = p[i];
        if (s_n == 0 && b != RPL_SYNC) {
            s_st.junk_bytes++;
            continue;
        }
        s_acc[s_n++] = b;
        if (s_n < RPL_FRAME_LEN) {
            continue;
        }
        if (crc8(&s_acc[1], RPL_FRAME_LEN - 2) == s_acc[RPL_FRAME_LEN - 1] &&
            (s_acc[5] <= 8 || s_acc[5] == RPL_T_END || s_acc[5] == RPL_T_NOP)) {
            s_n = 0;
            on_frame(s_acc);
        } else {
            s_st.crc_err++;
            int k = 1;
            while (k < RPL_FRAME_LEN && s_acc[k] != RPL_SYNC) {
                s_st.junk_bytes++;
                k++;
            }
            s_n = RPL_FRAME_LEN - k;
            memmove(s_acc, &s_acc[k], (size_t)s_n);
        }
    }
}

/* Other text lines (T41 "PERF ..." commands) go to the application; weak default ignores them. */
__attribute__((weak)) void replay_text_cmd(const char *line)
{
    (void)line;
}

/* Text mode: look for "RPL BAUD <n>" lines. */
static char s_line[64];
static int  s_ll;

static void feed_text(const uint8_t *p, int len)
{
    for (int i = 0; i < len; i++) {
        char c = (char)p[i];
        if (c == '\n' || c == '\r') {
            s_line[s_ll] = 0;
            unsigned baud = 0;
            double speed = 1.0;
            if (s_ll > 0 && sscanf(s_line, "RPL BAUD %u SPEED %lf", &baud, &speed) >= 1 && baud >= 9600 &&
                baud <= 3000000) {
                if (!(speed >= 0.1 && speed <= 100.0)) {
                    speed = 1.0;
                }
                s_ll = 0;
                s_n = 0;
                enter_binary(baud, speed);
                return;       /* the rest of this buffer is dropped; the PC waits for REPLAY-BINARY */
            }
            if (s_ll > 0) {
                replay_text_cmd(s_line);
            }
            s_ll = 0;
        } else if (s_ll < (int)sizeof s_line - 1) {
            s_line[s_ll++] = c;
        } else {
            s_ll = 0;
        }
    }
}

static void count_events(void)
{
    uart_event_t ev;
    while (xQueueReceive(s_evq, &ev, 0) == pdTRUE) {
        if (ev.type == UART_FIFO_OVF || ev.type == UART_BUFFER_FULL) {
            s_st.uart_ovf++;
        }
    }
}

static void fmt_val(char *b, size_t n, nd_field_t f, double scale)
{
    nd_value_t v;
    if (bd_get(f, &v) && v.t != 0) {
        snprintf(b, n, "%.1f", v.v * scale);
    } else {
        snprintf(b, n, "--");
    }
}

static void status_line(double fps)
{
    char sog[12], hdg[12], tws[12], stw[12], lat[16];
    fmt_val(sog, sizeof sog, ND_F_GNSS_SOG, MS_TO_KN);
    fmt_val(hdg, sizeof hdg, ND_F_HDG_TRUE, RAD_TO_DEG);
    fmt_val(tws, sizeof tws, ND_F_TWS, MS_TO_KN);
    fmt_val(stw, sizeof stw, ND_F_STW, MS_TO_KN);
    nd_value_t v;
    if (bd_get(ND_F_BEST_LAT, &v) && v.t != 0) {
        snprintf(lat, sizeof lat, "%.4f", v.v);
    } else {
        snprintf(lat, sizeof lat, "--");
    }
    uint32_t core_rx = 0, core_drop = 0;
    double core_fps = 0;
    n2k_core_t *c = n2k_bus_lock();
    if (c) {
        core_rx = c->stats.rx_frames;
        core_drop = c->stats.hw.dropped_frames;
        core_fps = c->stats.fps;
        n2k_bus_unlock();
    }
    replay_probe_t p = { .integrity = -1, .integrity_name = "?" };
    if (s_probe) {
        s_probe(&p);
    }
    ESP_LOGI(TAG, "scn %.1fs rx=%u (%.0f/s) injected=%u q_drop=%u crc_err=%u junk=%u uart_ovf=%u | n2k_core rx=%u %.0f/s drop=%u"
             " | SOG %s kn  HDG %s deg  TWS %s kn  STW %s kn  lat %s | %s%s%s",
             (double)s_scn_ms / 1000.0, (unsigned)s_st.frames, fps, (unsigned)s_st.injected, (unsigned)s_st.q_drop,
             (unsigned)s_st.crc_err, (unsigned)s_st.junk_bytes, (unsigned)s_st.uart_ovf,
             (unsigned)core_rx, core_fps, (unsigned)core_drop,
             sog, hdg, tws, stw, lat, p.integrity_name ? p.integrity_name : "?",
             p.banner[0] ? " | ALARM: " : "", p.banner);
}

static void rx_task(void *arg)
{
    (void)arg;
    uint8_t buf[256];
    int64_t next_status_us = 0, last_status_us = 0;
    uint32_t last_frames = 0;
    int last_integ = -2;
    char last_banner[48] = "";

    printf("REPLAY-READY: UART0 waits for \"RPL BAUD %d\" (tools/serial_replay/stream.py)\n", CONFIG_ND_REPLAY_BAUD);
    for (;;) {
        int n = uart_read_bytes(RPL_UART, buf, sizeof buf, pdMS_TO_TICKS(20));
        count_events();
        if (n > 0) {
            if (s_binary) {
                feed_binary(buf, n);
            } else {
                feed_text(buf, n);
            }
        }
        int64_t now = esp_timer_get_time();
        if (s_binary && now - s_last_ok_us > RPL_IDLE_US) {
            leave_binary("idle");
        }
        if (!s_binary) {
            last_integ = -2;
            next_status_us = 0;
            last_status_us = 0;
            last_frames = 0;
            continue;
        }

        /* Integrity / alarm changes are logged as they happen (scenario time included). */
        if (s_probe) {
            replay_probe_t p = { .integrity = -1, .integrity_name = "?" };
            s_probe(&p);
            if (p.integrity != last_integ) {
                ESP_LOGW(TAG, "INTEGRITY %s (scn %.1fs)", p.integrity_name ? p.integrity_name : "?",
                         (double)s_scn_ms / 1000.0);
                last_integ = p.integrity;
            }
            if (strcmp(p.banner, last_banner) != 0) {
                ESP_LOGW(TAG, "ALARM banner: \"%s\" (scn %.1fs)", p.banner, (double)s_scn_ms / 1000.0);
                memcpy(last_banner, p.banner, sizeof last_banner);
            }
        }
        if (now >= next_status_us) {
            double dt = (double)(now - last_status_us) / 1e6;
            double fps = (last_status_us && dt > 0) ? (double)(s_st.frames - last_frames) / dt : 0;
            if (next_status_us != 0) {
                status_line(fps);
            }
            last_status_us = now;
            last_frames = s_st.frames;
            next_status_us = now + (int64_t)CONFIG_ND_REPLAY_STATUS_S * 1000000;
        }
    }
}

esp_err_t replay_start(replay_probe_fn probe)
{
    s_probe = probe;
    esp_err_t e = uart_driver_install(RPL_UART, 8192, 0, 32, &s_evq, 0);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "uart_driver_install: %s", esp_err_to_name(e));
        return e;
    }
    uart_set_rx_full_threshold(RPL_UART, 32);   /* more slack before the 128-byte FIFO overflows */
    if (xTaskCreatePinnedToCore(rx_task, "replay_rx", 4096, NULL, 9, NULL, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

#else  /* !CONFIG_ND_REPLAY */

#include "replay.h"

esp_err_t replay_start(replay_probe_fn probe)
{
    (void)probe;
    return ESP_ERR_NOT_SUPPORTED;
}

double replay_clock_scale(void)
{
    return 1.0;
}

#endif
