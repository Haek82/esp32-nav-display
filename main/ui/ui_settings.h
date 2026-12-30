/**
 * @file ui_settings.h
 * @brief Contract between the Settings page (T37a) and the sections that live
 *        in their own files (T37b). Owned by the orchestrator.
 *
 * The Settings page (ui_page_settings.c, T37a) shows a section list on the left
 * (mockup: Boat, Alarms, Data sources, NMEA 2000 bus, Victron devices, RuuviTags,
 * Display & units, DR calibration, Logging, Advanced, About) and the selected
 * section on the right.
 *
 * Three sections are implemented by T37b in separate files and linked by name:
 *   ui_page_settings_n2k.c      -> ui_set_sec_n2k      (SPEC 11.5, F-N2K-1..7)
 *   ui_page_settings_victron.c  -> ui_set_sec_victron  (SPEC 4.2, F-VIC-5)
 *   ui_page_settings_drcal.c    -> ui_set_sec_drcal    (SPEC 6.7)
 * T37a provides weak placeholder definitions so the page links either way.
 *
 * Rules for every section:
 *  - ONLY ONE SECTION EXISTS AT A TIME (PSRAM is tight: ~99 KB free at boot).
 *    Showing a section calls create(parent) on a fresh container. Leaving it
 *    calls on_hide(), then the page deletes the container with all widgets.
 *    The next show calls create() again.
 *  - create() builds into `parent` (the right-hand panel, about 744 x 464 px)
 *    and allocates any big buffers on the PSRAM heap
 *    (heap_caps_calloc(..., MALLOC_CAP_SPIRAM)). ui_lock is held.
 *  - update() is called at 1 Hz while the section is visible. ui_lock is held.
 *  - on_hide() (REQUIRED for sections with dialogs or buffers) closes dialogs,
 *    frees the buffers, and resets every static widget pointer to NULL, because
 *    the widgets are deleted right after it returns.
 *  - Settings changes: set_put_*(), then app_cfg_reload(now) (app_cfg.h) so the
 *    running components see them. set_flush() is done by the nav loop.
 *  - Lock order (app.h: bus -> app -> rings): NEVER call n2k_bus_lock() while
 *    holding app_lock(). Inside section callbacks ui_lock is held; taking
 *    n2k_bus_lock() there is fine as long as app_lock() is not held too.
 *    Pattern: n2k_bus_lock(), copy what you need, n2k_bus_unlock(), then (if
 *    needed) app_lock() for other data. Keep bus-lock sections short: the RX
 *    task waits on it.
 */
#pragma once

#include "ui.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;                                       /**< list label */
    void (*create)(lv_obj_t *parent);
    void (*update)(const bd_snapshot_t *snap, nd_time_ms_t now);
    void (*on_hide)(void);
} ui_set_section_t;

extern const ui_set_section_t ui_set_sec_n2k;
extern const ui_set_section_t ui_set_sec_victron;
extern const ui_set_section_t ui_set_sec_drcal;
extern const ui_set_section_t ui_set_sec_ruuvi;          /* ui_page_settings_ruuvi.c (wave 7) */

/* ui_page_settings_wifi.c (W6b): router network + password entry dialog (Settings > Wi-Fi & weather). */
void ui_wifi_entry_open(void);
void ui_wifi_entry_close(void);

#ifdef __cplusplus
}
#endif
