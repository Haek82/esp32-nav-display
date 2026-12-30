/* T41 performance instrumentation (CONFIG_ND_PERF, replay build only). See app_perf.h. */
#include "sdkconfig.h"

#if CONFIG_ND_PERF

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "app.h"
#include "app_perf.h"
#include "app_ruuvi.h"
#include "app_weather.h"
#include "log_sd.h"
#include "n2k_twai.h"
#include "replay.h"
#include "ui.h"

static const char *TAG = "perf";

#define MAX_TASKS 40

static TaskHandle_t s_task;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/* ---- Nav loop period / execution time ------------------------------------------------------- */
typedef struct {
    uint32_t n, ne;
    int64_t  pmin, pmax, psum;     /* wake-to-wake period */
    int64_t  emax, esum;           /* loop body */
    int64_t  lmin, lmax;           /* wake time - ideal 1 Hz schedule */
} nav_win_t;

static nav_win_t s_nw;
static int64_t   s_nav_t0, s_nav_last;
static uint32_t  s_nav_k;
static int64_t   s_ev_pmin = INT64_MAX, s_ev_pmax, s_ev_emax, s_ev_lmin = INT64_MAX, s_ev_lmax;
static uint32_t  s_ev_miss;        /* periods outside 1000 +- 100 ms */

void app_perf_nav(int64_t wake, int64_t done)
{
    portENTER_CRITICAL(&s_mux);
    if (s_nav_last) {
        int64_t p = wake - s_nav_last;
        int64_t l = wake - (s_nav_t0 + (int64_t)(++s_nav_k) * 1000000);
        if (s_nw.n == 0 || p < s_nw.pmin) s_nw.pmin = p;
        if (s_nw.n == 0 || p > s_nw.pmax) s_nw.pmax = p;
        if (s_nw.n == 0 || l < s_nw.lmin) s_nw.lmin = l;
        if (s_nw.n == 0 || l > s_nw.lmax) s_nw.lmax = l;
        s_nw.psum += p;
        s_nw.n++;
        if (p < s_ev_pmin) s_ev_pmin = p;
        if (p > s_ev_pmax) s_ev_pmax = p;
        if (l < s_ev_lmin) s_ev_lmin = l;
        if (l > s_ev_lmax) s_ev_lmax = l;
        if (p > 1100000 || p < 900000) s_ev_miss++;
    } else {
        s_nav_t0 = wake;
    }
    s_nav_last = wake;
    int64_t e = done - wake;
    s_nw.esum += e;
    s_nw.ne++;
    if (e > s_nw.emax) s_nw.emax = e;
    if (e > s_ev_emax) s_ev_emax = e;
    portEXIT_CRITICAL(&s_mux);
}

/* ---- Raw N2K capture without the Settings page ("PERF RAW 1") -------------------------------- */
static int64_t s_raw_off_us;

static void raw_hook(const n2k_raw_frame_t *f, void *ctx)
{
    (void)ctx;
    log_can_frame_t fr;
    memset(&fr, 0, sizeof fr);
    fr.id = f->id;
    fr.ext = true;
    fr.dlc = f->dlc > 8 ? 8 : f->dlc;
    memcpy(fr.data, f->data, fr.dlc);
    int64_t off = s_raw_off_us;
    fr.t_us = off ? (uint64_t)((int64_t)f->ts_us + off) : f->ts_us;
    log_sd_post_can(&fr, off ? (int64_t)fr.t_us / 1000 : 0);
}

/* Called by the replay RX task for text lines (before / between replays). */
void replay_text_cmd(const char *line)
{
    if (strncmp(line, "PERF ", 5) != 0) {
        return;
    }
    const char *a = line + 5;
    if (strncmp(a, "RAW ", 4) == 0) {
        bool on = atoi(a + 4) != 0;
        if (on) {
            nd_time_ms_t now = nd_now_ms();
            nd_utc_ms_t u = app_utc_now(now);
            s_raw_off_us = u ? (int64_t)u * 1000 - (int64_t)now * 1000 : 0;
            n2k_bus_set_raw_hook(raw_hook, NULL);
        }
        esp_err_t e = log_sd_raw_capture(on);
        if (!on) {
            log_sd_flush_now();
        }
        ESP_LOGW(TAG, "raw N2K capture %s: %s", on ? "ON" : "OFF", esp_err_to_name(e));
    } else if (strncmp(a, "EXER ", 5) == 0) {
        bool on = atoi(a + 5) != 0;
        ui_exercise_enable(on);
        ESP_LOGW(TAG, "UI exerciser %s", on ? "ON" : "OFF");
    } else if (strncmp(a, "WXPOS", 5) == 0) {          /* PERF WXPOS <lat> <lon> <unix>  |  PERF WXPOS off */
        double la = 0, lo = 0;
        unsigned long u = 0;
        if (sscanf(a + 5, "%lf %lf %lu", &la, &lo, &u) == 3) {
            app_weather_test_inject(la, lo, (uint32_t)u);
        } else {
            app_weather_test_inject(0, 0, 0);
        }
        ESP_LOGW(TAG, "weather test position/UTC %s", u ? "injected" : "off");
    } else if (strncmp(a, "WXNOW", 5) == 0) {
        ESP_LOGW(TAG, "weather update now: %s", app_weather_update_now() ? "requested" : "not possible now");
    } else if (strncmp(a, "WXOFFLINE ", 10) == 0) {
        app_weather_test_offline(atoi(a + 10) != 0);
    } else if (strncmp(a, "WXDEMO ", 7) == 0) {
        app_weather_perf_demo(atoi(a + 7) != 0);
        ESP_LOGW(TAG, "weather demo data %s", atoi(a + 7) != 0 ? "ON" : "OFF");
    } else if (strncmp(a, "RUUDEMO ", 8) == 0) {
        const int m = atoi(a + 8);             /* 0 off, 1 demo tags, 2 = 1 with "Outside" gone silent */
        if (m == 2) {
            app_ruuvi_perf_silence(true);
        } else {
            app_ruuvi_perf_demo(m != 0);
        }
    } else if (strncmp(a, "RUUVIEW ", 8) == 0) {      /* PERF RUUVIEW BOARD|TAG|LIST|ADD|EDIT [slot] [7D] */
        char v[8] = "";
        int slot = -1;
        (void)sscanf(a + 8, "%7s %d", v, &slot);
        ui_perf_ruuvi(v, slot, strstr(a, "7D") != NULL);
    } else if (strncmp(a, "WXVIEW ", 7) == 0) {
        ui_weather_perf_view(atoi(a + 7), strstr(a, "OV") != NULL);
    } else if (strncmp(a, "THEME ", 6) == 0) {
        ui_perf_theme(atoi(a + 6));
    } else if (strncmp(a, "SEC ", 4) == 0) {
        ui_perf_section(atoi(a + 4), strstr(a, "DLG") != NULL);
    } else if (strncmp(a, "SHOT", 4) == 0) {
        ui_perf_shot();
    } else if (strncmp(a, "PAGE ", 5) == 0) {
        ui_perf_page(atoi(a + 5));
    } else if (strncmp(a, "STAT", 4) == 0) {
        if (s_task) {
            xTaskNotifyGive(s_task);
        }
    }
}

/* ---- Status ------------------------------------------------------------------------------------ */
static TaskStatus_t s_ts[MAX_TASKS];
static struct {
    TaskHandle_t h;
    uint32_t     rt;
} s_prev[MAX_TASKS];
static UBaseType_t s_nprev;
static uint32_t    s_prev_total;
static char        s_buf[1024];

static size_t ap(size_t n, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static size_t ap(size_t n, const char *fmt, ...)
{
    if (n >= sizeof s_buf) {
        return n;
    }
    va_list va;
    va_start(va, fmt);
    int w = vsnprintf(s_buf + n, sizeof s_buf - n, fmt, va);
    va_end(va);
    if (w < 0) {
        return n;
    }
    n += (size_t)w;
    return n < sizeof s_buf ? n : sizeof s_buf - 1;
}

static void tasks_lines(void)
{
    uint32_t total = 0;
    UBaseType_t n = uxTaskGetSystemState(s_ts, MAX_TASKS, &total);
    uint32_t dt = total - s_prev_total;
    size_t k = ap(0, "PERF-CPU %%core:");
    for (UBaseType_t i = 0; i < n; i++) {
        uint32_t prev = 0;
        bool found = false;
        for (UBaseType_t j = 0; j < s_nprev; j++) {
            if (s_prev[j].h == s_ts[i].xHandle) {
                prev = s_prev[j].rt;
                found = true;
                break;
            }
        }
        if (!found || dt == 0) {
            continue;
        }
        double pct = 100.0 * (double)(s_ts[i].ulRunTimeCounter - prev) / (double)dt;
        if (pct >= 0.05 || strncmp(s_ts[i].pcTaskName, "IDLE", 4) == 0) {
            k = ap(k, " %s %.1f", s_ts[i].pcTaskName, pct);
        }
    }
    ESP_LOGI(TAG, "%s", s_buf);
    k = ap(0, "PERF-STK free B:");
    for (UBaseType_t i = 0; i < n; i++) {
        k = ap(k, " %s %u", s_ts[i].pcTaskName, (unsigned)s_ts[i].usStackHighWaterMark);
    }
    ESP_LOGI(TAG, "%s", s_buf);
    for (UBaseType_t i = 0; i < n && i < MAX_TASKS; i++) {
        s_prev[i].h = s_ts[i].xHandle;
        s_prev[i].rt = s_ts[i].ulRunTimeCounter;
    }
    s_nprev = n;
    s_prev_total = total;
}

static void status(int64_t dt_us)
{
    static uint32_t rx0;
    double secs = (double)dt_us / 1e6;

    uint32_t rx = 0, drop = 0;
    n2k_core_t *c = n2k_bus_lock();
    if (c) {
        rx = c->stats.rx_frames;
        drop = c->stats.hw.dropped_frames;
        n2k_bus_unlock();
    }
    uint32_t ev_drop, ev_hwm;
    app_events_stats(&ev_drop, &ev_hwm);

    nav_win_t nw;
    portENTER_CRITICAL(&s_mux);
    nw = s_nw;
    memset(&s_nw, 0, sizeof s_nw);
    int64_t ev_pmin = s_ev_pmin, ev_pmax = s_ev_pmax, ev_emax = s_ev_emax, ev_lmin = s_ev_lmin, ev_lmax = s_ev_lmax;
    uint32_t ev_miss = s_ev_miss;
    portEXIT_CRITICAL(&s_mux);

    ui_perf_t u;
    ui_perf_take(&u);

    log_sd_status_t sd;
    log_sd_get_status(&sd);

    size_t k = 0;
    k = ap(k, "PERF up %lus x%.0f | n2k %.0f fps rx %lu drop %lu rxq_hwm %lu | ev drop %lu hwm %lu/64",
           (unsigned long)(esp_timer_get_time() / 1000000), replay_clock_scale(),
           secs > 0 ? (double)(rx - rx0) / secs : 0.0, (unsigned long)rx, (unsigned long)drop,
           (unsigned long)n2k_bus_rxq_hwm(), (unsigned long)ev_drop, (unsigned long)ev_hwm);
    rx0 = rx;
    if (nw.n) {
        k = ap(k, " | nav per %.1f/%.1f/%.1f ms late %+.1f..%+.1f exec avg %.2f max %.1f ms (ever per %.1f..%.1f late %+.1f..%+.1f exec %.1f miss %lu)",
               nw.pmin / 1e3, (double)nw.psum / nw.n / 1e3, nw.pmax / 1e3, nw.lmin / 1e3, nw.lmax / 1e3,
               nw.ne ? (double)nw.esum / nw.ne / 1e3 : 0.0, nw.emax / 1e3,
               ev_pmin / 1e3, ev_pmax / 1e3, ev_lmin / 1e3, ev_lmax / 1e3, ev_emax / 1e3, (unsigned long)ev_miss);
    }
    k = ap(k, " | ui pg %d%s tick %.1f/s fps %.1f render %.1f ms/frame swapwait %.1f hmax %.1f upd avg %.1f max %.1f gap %.0f ms"
              " lat avg %.0f max %.0f e2e avg %.0f max %.0f ms noswap %lu",
           u.page, u.exer ? " EXER" : "", secs > 0 ? u.ticks / secs : 0.0, secs > 0 ? u.swaps / secs : 0.0,
           u.swaps ? (double)u.render_us / u.swaps / 1e3 : 0.0, u.swaps ? (double)u.wait_us / u.swaps / 1e3 : 0.0,
           u.handler_max_us / 1e3, u.ticks ? (double)u.upd_sum_us / u.ticks / 1e3 : 0.0, u.upd_max_us / 1e3,
           u.gap_max_us / 1e3, u.lat_n ? (double)u.lat_sum_us / u.lat_n / 1e3 : 0.0, u.lat_max_us / 1e3,
           u.e2e_n ? (double)u.e2e_sum_us / u.e2e_n / 1e3 : 0.0, u.e2e_max_us / 1e3, (unsigned long)u.noswap);
    k = ap(k, " | lcd %s glitch %lu odd %lu vsync %.2f..%.2f ms", u.lcd_mon ? "mon" : "NOMON",
           (unsigned long)u.lcd_glitch, (unsigned long)u.lcd_odd, u.vs_min_us / 1e3, u.vs_max_us / 1e3);

    size_t i_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t i_min = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    size_t i_blk = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    size_t d_free = heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    size_t d_blk = heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    size_t p_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t p_min = heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM);
    size_t p_blk = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    k = ap(k, " | heap int %u (min %u blk %u frag %.0f%%) dma %u (blk %u) psram %u (min %u blk %u frag %.0f%%)",
           (unsigned)i_free, (unsigned)i_min, (unsigned)i_blk, i_free ? 100.0 * (1.0 - (double)i_blk / i_free) : 0.0,
           (unsigned)d_free, (unsigned)d_blk,
           (unsigned)p_free, (unsigned)p_min, (unsigned)p_blk, p_free ? 100.0 * (1.0 - (double)p_blk / p_free) : 0.0);
    k = ap(k, " | sd %s drop %lu (raw %lu) err %lu raw %s %.2f MB flush max %lu ms free %.0f MB",
           sd.running ? "on" : "OFF", (unsigned long)sd.lines_dropped, (unsigned long)sd.raw_dropped,
           (unsigned long)sd.write_errors, sd.raw_active ? "ON" : "off", (double)sd.raw_bytes / 1e6,
           (unsigned long)sd.flush_max_ms, (double)sd.free_bytes / 1e6);
    (void)k;
    ESP_LOGI(TAG, "%s", s_buf);
    tasks_lines();
}

static void perf_task(void *arg)
{
    (void)arg;
    int64_t last = esp_timer_get_time();
    tasks_lines();   /* baseline for the CPU deltas */
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(CONFIG_ND_PERF_PERIOD_S * 1000));
        int64_t now = esp_timer_get_time();
        status(now - last);
        last = now;
    }
}

void app_perf_start(void)
{
#ifdef CONFIG_ND_UI_EXERCISE
    const bool ui_exer_at_boot = true;
#else
    const bool ui_exer_at_boot = false;
#endif
    ESP_LOGW(TAG, "T41 perf instrumentation on: status every %d s, reset reason %d, UI exerciser %s",
             CONFIG_ND_PERF_PERIOD_S, (int)esp_reset_reason(), ui_exer_at_boot ? "ON" : "off");
    xTaskCreatePinnedToCore(perf_task, "perf", 4096, NULL, 2, &s_task, 0);
}

#endif /* CONFIG_ND_PERF */
