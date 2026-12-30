/* Shared between the uisim sources. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "nd_types.h"

/* sim_platform.c: fake time and panel */
extern int sim_verbose;
extern int64_t sim_us;                 /* uptime; nd_now_ms() and lv_tick follow it */
void sim_advance_ms(uint32_t ms);      /* also fires esp_timer callbacks */
const uint8_t *sim_front_buffer(void); /* RGB565 frame last handed to the panel, NULL before the first */
void sim_touch(bool down, int x, int y);

/* sim_app.c: stands in for main.c and app_nav.c */
void sim_app_init(void);
void sim_app_step_1hz(void);           /* one nav-loop iteration */

/* sim_demo.c: ALL demo data */
extern nd_utc_ms_t sim_utc0;           /* UTC at uptime 0 */
extern bool sim_demo_ruuvi;
extern bool sim_no_utc;                 /* --no-utc: no GNSS time (RuuviTag history, "-4 h" labels) */
extern int  sim_silent_s;               /* --silent S: the "Outside" tag stops after S seconds */
extern bool sim_demo_alarms;            /* --alarms: a dangerous AIS target and falling pressure */
void sim_demo_init(void);              /* settings, Victron, AIS, N2K devices, RuuviTags */
void sim_demo_history(void);           /* fill the graph rings */
void sim_demo_step(nd_time_ms_t now);  /* live values, 1 Hz */

/* sim_dump.c */
struct _lv_obj_t;
int sim_dump(const char *path);        /* object tree + layout problems; returns the problem count. path NULL: stdout */
int sim_check(void);                   /* problems only, to stdout */
struct _lv_obj_t *sim_find_text(const char *text);
