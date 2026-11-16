/**
 * @file app.h
 * @brief Integration layer (T40): shared instances, locking and hooks.
 *
 * Task map (SPEC §3.2):
 *   n2k_rx   core 0  prio 10  (n2k/bus, own task)      frames -> boatdata, AIS
 *   nimble   core 0  (NimBLE host task)                 Victron -> boatdata
 *   app_ev   core 1  prio 6   event queue -> alarms, events.csv
 *   app_nav  core 1  prio 7   1 Hz: navcore, AIS, engine, monitor, logger
 *   app_alm  core 1  prio 5   2 Hz alm_tick, backlight
 *   log_sd   core 0  prio 3   (logger, own task)       SD writes
 *   ui       core 1          (W3, LVGL)
 *
 * Locking: alarm, navcore, AIS and engine are single-threaded libraries.
 * Every call into them takes app_lock(). Callbacks they make (event sinks,
 * alarm outputs) never block: events go to a queue, outputs to UI hooks.
 *
 * LOCK ORDER (deadlock rule): n2k_bus_lock() -> app_lock() -> app_rings_lock().
 * The N2K RX task holds the bus lock while it calls the AIS callback, which
 * takes app_lock(). So never call n2k_bus_lock() while holding app_lock():
 * UI code that shows N2K diagnostics must copy what it needs from the bus
 * first, release it, and only then take app_lock().
 *
 * Engine counters: app_cfg_save_engine() runs automatically only while the
 * engine runs. After "service done" or a counter reset, the UI must call it
 * itself (with eng_get_persist()).
 */
#pragma once

#include <stdbool.h>

#include "nd_types.h"
#include "nd_events.h"
#include "nd_port.h"
#include "alm.h"
#include "nc.h"
#include "ais.h"
#include "eng.h"
#include "log_rings.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    nc_t         nc;
    ais_t        ais;
    eng_state_t  eng;
    log_rings_t *rings;      /**< PSRAM, NULL if allocation failed */
    bool         sd_ok;
    bool         n2k_ok;
    bool         ble_ok;
} app_t;

extern app_t g_app;

void app_lock(void);
void app_unlock(void);

/** Rings have their own lock (boot refill runs in a separate task). */
bool app_rings_trylock(void);
void app_rings_lock(void);
void app_rings_unlock(void);

/** nd_event_sink_fn that queues an event for the router (never blocks). */
void app_event_sink(const nd_event_t *ev, void *ctx);

/** Current UTC (0 = unknown) and its source, from navcore's clock. */
nd_utc_ms_t app_utc_now(nd_time_ms_t now);

/* ---- Started by app_main ------------------------------------------------- */
void app_events_start(void);
void app_nav_start(void);
/** Event queue: events dropped (queue full) and most events ever waiting (queue length 64). */
void app_events_stats(uint32_t *dropped, uint32_t *hwm);

/* ---- Settings -> component configuration (app_cfg.c, T40b) ---------------- */
void app_cfg_navcore(nc_config_t *c);
void app_cfg_ais(ais_config_t *c);
void app_cfg_engine(eng_config_t *c, eng_persist_t *saved);
void app_cfg_save_engine(const eng_persist_t *p);
void app_cfg_alarm_enables(nd_time_ms_t now);
uint8_t app_cfg_backlight_pct(void);   /**< for the current theme */

/* ---- Threshold alarms (monitor, T40b). Weak default does nothing. --------- */
void app_monitor_init(void);
void app_monitor_step(const bd_snapshot_t *snap, nd_time_ms_t now);

/* ---- UI hooks (W3). Weak defaults do nothing. ------------------------------ */
void app_ui_start(void);
void app_ui_banner(const alm_banner_t *b);
void app_ui_page_jump(alm_page_t page);

#ifdef __cplusplus
}
#endif
