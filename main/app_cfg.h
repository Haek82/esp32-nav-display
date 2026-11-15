/**
 * @file app_cfg.h
 * @brief Settings -> component configuration, run-time reload (T40b).
 *
 * Declarations that are not in app.h. Include "app_cfg.h" where needed.
 */
#pragma once

#include "app.h"
#include "mon.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Fill the monitor config from the settings (alarm thresholds, SI). */
void app_cfg_monitor(mon_config_t *c);

/** Hand a new config to the running monitor (called by app_cfg_reload under app_lock()). */
void app_monitor_reconfigure(const mon_config_t *c, nd_time_ms_t now);

/**
 * Call when settings changed (UI, config.json import). Re-reads every setting and applies it to
 * the running navcore, AIS, engine, monitor and alarm enable flags under app_lock(), and updates
 * the time zone and the backlight. Safe from any task except from inside an alarm/event callback.
 * Not re-applied (need a restart): N2K mode/address, Victron slots, logger intervals.
 */
void app_cfg_reload(nd_time_ms_t now);

#ifdef __cplusplus
}
#endif
