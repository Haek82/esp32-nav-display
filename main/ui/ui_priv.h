/* UI core internals shared between the ui_*.c files. Not for pages. */
#pragma once

#include "ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Everything the UI task gathers per tick, outside ui_lock. */
typedef struct {
    const bd_snapshot_t *snap;
    nd_time_ms_t         now;
    nd_time_ms_t         sched;             /**< real ms for update scheduling: == now, except in the
                                                 replay build where now runs N times faster (T41) */
    nd_utc_ms_t          utc;               /**< 0 = unknown */
    alm_counts_t         counts;
    alm_banner_t         banner;
    bool                 tab_alarm[UI_PAGE_COUNT];  /**< unacked alarm belongs to this tab */
    bool                 sd_ok, n2k_ok, ble_ok;
    bool                 ais_muted;                 /**< harbour mode on (AIS MUTED badge) */
} ui_tick_t;

/* ui_theme.c */
void ui_theme_init(set_theme_t t);
void ui_theme_apply(set_theme_t t);                   /* styles only */
const char *ui_theme_name(set_theme_t t);

/* ui_frame.c */
void ui_frame_create(void);
void ui_frame_update(const ui_tick_t *t);
void ui_frame_theme_changed(void);
lv_obj_t *ui_frame_content(void);
void ui_frame_set_tab(int idx);
void ui_frame_bench_poke(int i);                      /* dirties the status bar for the redraw benchmark */

/* ui_pages.c */
void ui_pages_init(lv_obj_t *content);
void ui_pages_tick(const ui_tick_t *t);
void ui_pages_theme_changed(void);

/* ui_core.c: requests from widgets (they run inside lv_timer_handler, ui_lock held) */
void ui_core_req_ack(void);
void ui_core_req_theme_next(void);

/* ui_update.c (wave 5, O3): the update-mode screen. Both with ui_lock held, in the UI task. */
void ui_update_create(void);
void ui_update_tick(void);

/* ui_fmt.c */
void ui_fmt_tick(nd_utc_ms_t utc);

#if CONFIG_ND_PERF
/* ui_page_settings.c: T41 UI exerciser */
int  ui_settings_exercise_count(void);
void ui_settings_exercise_show(int sec);
#endif

#ifdef __cplusplus
}
#endif
