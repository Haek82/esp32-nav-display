/**
 * @file app_perf.h
 * @brief T41 performance instrumentation (CONFIG_ND_PERF, replay build only).
 *
 * One "PERF" status block every CONFIG_ND_PERF_PERIOD_S seconds on the console: per-task CPU %,
 * stack high-water marks, heap (internal / PSRAM free, minimum, largest block), nav-loop period
 * jitter, event-queue and N2K RX-queue high-water marks and drops, LVGL frames/s and render
 * time, frame->display latency, SD logger counters. Commands (UART0 text, see replay.h):
 * "PERF RAW 1|0", "PERF EXER 1|0", "PERF PAGE <n>", "PERF STAT", "PERF RUUDEMO 1|0" (demo RuuviTags, app_ruuvi.h).
 * In other builds every function here is an empty inline.
 */
#pragma once

#include <stdint.h>

#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_ND_PERF
void app_perf_start(void);
/** Nav loop: real time (esp_timer us) of the wake-up and of the end of the loop body. */
void app_perf_nav(int64_t wake_us, int64_t done_us);
#else
static inline void app_perf_start(void) {}
static inline void app_perf_nav(int64_t wake_us, int64_t done_us) { (void)wake_us; (void)done_us; }
#endif

#ifdef __cplusplus
}
#endif
