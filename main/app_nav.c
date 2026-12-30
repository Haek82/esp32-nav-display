/* 1 Hz navigation loop (T40): navcore -> AIS -> engine -> monitor -> logger. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "app.h"
#include "app_perf.h"
#include "app_ruuvi.h"
#include "bd.h"
#include "log_csv.h"
#include "log_sd.h"
#include "set.h"

static const char *TAG = "app_nav";

/* Snapshots are ~2 KB each; keep them off the task stack. */
static EXT_RAM_BSS_ATTR bd_snapshot_t s_snap;

static log_pos_src_t pos_source(nd_integrity_t s)
{
    switch (s) {
    case ND_INTEGRITY_TRUSTED:
    case ND_INTEGRITY_SUSPECT:
    case ND_INTEGRITY_UNKNOWN:  return LOG_POS_GNSS;
    case ND_INTEGRITY_REJECTED:
    case ND_INTEGRITY_LOST:     return LOG_POS_EP;
    default:                    return LOG_POS_NONE;
    }
}

static void post_row(log_file_t f, const log_row_meta_t *m, nd_time_ms_t now)
{
    static char line[640];
    size_t n = log_csv_row_snapshot(f, m, &s_snap, now, line, sizeof line);
    if (n > 0) {
        log_sd_post(f, m->utc_ms, line, n);
    }
}

/* Local calendar day (SPEC: time zone from settings) for the engine summary. */
static int local_yday(nd_utc_ms_t utc, int *y, int *mo, int *d)
{
    time_t t = (time_t)(utc / 1000);
    struct tm tm;
    localtime_r(&t, &tm);
    *y = tm.tm_year + 1900; *mo = tm.tm_mon + 1; *d = tm.tm_mday;
    return tm.tm_year * 400 + tm.tm_yday;
}

static void boot_refill_task(void *arg)
{
    (void)arg;
    nd_utc_ms_t now_utc = app_utc_now(nd_now_ms());
    log_refill_stats_t st;
    memset(&st, 0, sizeof st);
    int64_t t0 = esp_timer_get_time();
    app_rings_lock();
    esp_err_t e = log_sd_refill(g_app.rings, "/sdcard", now_utc, 4, &st);
    app_rings_unlock();
    ESP_LOGI(TAG, "ring refill from SD: %s, %lu rows (%lu bad, %lu skipped) in %.1f s (ring sampling paused meanwhile)",
             esp_err_to_name(e), (unsigned long)st.rows, (unsigned long)st.bad, (unsigned long)st.skipped,
             (double)(esp_timer_get_time() - t0) / 1e6);
    app_ruuvi_refill(app_utc_now(nd_now_ms()));   /* without the rings lock */
    vTaskDelete(NULL);
}

static volatile uint32_t s_nav_ticks;
uint32_t app_nav_ticks(void) { return s_nav_ticks; }

static void nav_task(void *arg)
{
    (void)arg;
    TickType_t wake = xTaskGetTickCount();
    bool rings_offset_set = false;
    int last_day = -1;
    unsigned tick = 0;

    {   /* POSIX TZ for the local day boundary (default Europe/Helsinki). */
        char tz[64];
        if (set_get_str(SET_TZ_POSIX, tz, sizeof tz) == ND_OK && tz[0]) {
            setenv("TZ", tz, 1);
            tzset();
        }
    }

    esp_task_wdt_add(NULL);   /* NF-6 */
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(1000));
        esp_task_wdt_reset();
#if CONFIG_ND_PERF
        int64_t perf_wake_us = esp_timer_get_time();
#endif
        nd_time_ms_t now = nd_now_ms();
        tick++;
        s_nav_ticks = tick;   /* O2 health check */

        app_lock();
        bd_snapshot(&s_snap);
        nc_step(&g_app.nc, &s_snap, now);
        bd_snapshot(&s_snap);                 /* include navcore's computed fields */
        ais_step(&g_app.ais, &s_snap, now);
        nd_utc_ms_t utc = nc_utc_now(&g_app.nc, now, NULL);
        if (utc > 0) {
            eng_set_utc(&g_app.eng, utc);
            /* System clock follows navcore's clock (GNSS or AIS base-station UTC, already
             * protected against spoofed time by G7), so FAT file dates and localtime()
             * are right. Only corrected when off by > 2 s. */
            struct timeval tv;
            gettimeofday(&tv, NULL);
            int64_t sys_ms = (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
            if (llabs(sys_ms - (int64_t)utc) > 2000) {
                tv.tv_sec = (time_t)(utc / 1000);
                tv.tv_usec = (suseconds_t)((utc % 1000) * 1000);
                settimeofday(&tv, NULL);
            }
        }
        eng_step(&g_app.eng, &s_snap, now);
        bd_snapshot(&s_snap);                 /* include engine fields */
        app_monitor_step(&s_snap, now);
        nd_integrity_t integ = nc_state(&g_app.nc);
        bool persist = eng_persist_due(&g_app.eng, now);
        eng_persist_t ep = eng_get_persist(&g_app.eng);
        app_unlock();

        if (persist) {
            app_cfg_save_engine(&ep);
        }

        /* Rings: the time base is UTC once known (logger README). */
        if (g_app.rings) {
            if (!rings_offset_set && utc > 0) {
                app_rings_lock();
                log_rings_set_time_offset(g_app.rings, (int64_t)utc - (int64_t)now);
                app_rings_unlock();
                rings_offset_set = true;
                app_ruuvi_clock(utc, now);
                if (g_app.sd_ok) {   /* rebuild 24 h / 7 d graphs in the background */
                    xTaskCreatePinnedToCore(boot_refill_task, "log_refill", 6144,
                                            NULL, 2, NULL, 0);
                }
            }
            if (rings_offset_set && app_rings_trylock()) {   /* skip while refill runs */
                log_rings_sample(g_app.rings, &s_snap, now);
                app_rings_unlock();
            }
        }

        /* CSV logs: nav + wind every second, energy every 10 s. */
        if (g_app.sd_ok) {
            log_row_meta_t m = { .utc_ms = utc, .uptime_ms = now, .pos_source = pos_source(integ) };
            post_row(LOG_FILE_NAV, &m, now);
            post_row(LOG_FILE_WIND, &m, now);
            if (tick % 10 == 0) {
                post_row(LOG_FILE_ENERGY, &m, now);
            }
        }

        /* Local midnight: engine daily summary (F-VIC-9). */
        if (utc > 0) {
            int y, mo, d;
            int day = local_yday(utc, &y, &mo, &d);
            if (last_day >= 0 && day != last_day) {
                eng_day_summary_t sum = {0};
                app_lock();
                eng_new_day(&g_app.eng, &sum);
                app_unlock();
                if (g_app.sd_ok) {
                    log_engine_day_t ed = {
                        .year = y, .month = mo, .day = d, .runs = sum.runs,
                        .hours = sum.engine_s / 3600.0, .nm_engine = sum.motor_nm,
                        .nm_sail = sum.sail_nm,
                    };
                    char line[160];
                    log_row_meta_t m = { .utc_ms = utc, .uptime_ms = now, .pos_source = LOG_POS_NONE };
                    size_t n = log_csv_row_engine(&m, &ed, line, sizeof line);
                    if (n > 0) log_sd_post(LOG_FILE_ENGINE, utc, line, n);
                }
            }
            last_day = day;
        }

        /* Settings: batched NVS writes, at most once a minute (NF-4). */
        app_ruuvi_step(now, utc);
        set_flush(now, false);

        if (tick % 600 == 0) {
            ESP_LOGI(TAG, "heap: internal %u B (min %u), PSRAM %u B",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        }
#if CONFIG_ND_PERF
        app_perf_nav(perf_wake_us, esp_timer_get_time());
#endif
    }
}

void app_nav_start(void)
{
    xTaskCreatePinnedToCore(nav_task, "app_nav", 8192, NULL, 7, NULL, 1);
}
