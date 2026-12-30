/* Stands in for main.c, app_nav.c and the target-only parts behind the app_* and component calls.
 * The logic (navcore, AIS, engine, monitor, alarms, rings) is the real code. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "app_cfg.h"
#include "app_ota.h"
#include "app_ruuvi.h"
#include "app_update.h"
#include "app_weather.h"
#include "bd.h"
#include "brd.h"
#include "log_sd.h"
#include "n2k_twai.h"
#include "set.h"
#include "set_ruuvi.h"
#include "sim.h"
#include "ui.h"
#include "vic_ble.h"
#include "vic_map.h"

app_t g_app;

void app_lock(void) {}
void app_unlock(void) {}
bool app_rings_trylock(void) { return true; }
void app_rings_lock(void) {}
void app_rings_unlock(void) {}

nd_utc_ms_t app_utc_now(nd_time_ms_t now) { return sim_no_utc ? 0 : sim_utc0 + (nd_utc_ms_t)now; }

void app_event_sink(const nd_event_t *ev, void *ctx) { (void)ev; (void)ctx; }
void app_events_stats(uint32_t *dropped, uint32_t *hwm)
{
    if (dropped) *dropped = 0;
    if (hwm) *hwm = 3;
}

static void on_banner(void *ctx, const alm_banner_t *b) { (void)ctx; app_ui_banner(b); }
static void on_page(void *ctx, alm_page_t p) { (void)ctx; app_ui_page_jump(p); }
static void on_boost(void *ctx, bool boost) { (void)ctx; brd_backlight_set(boost ? 100 : app_cfg_backlight_pct()); }
static void on_buzzer(void *ctx, alm_buzzer_t p) { (void)ctx; (void)p; }

void sim_app_init(void)
{
    static set_ram_t ram;
    static set_backend_t be;
    set_init();
    set_ram_backend_init(&ram, &be);
    set_set_backend(&be);
    set_load();
    set_ruuvi_load(&be);

    bd_init();
    nc_config_t ncc;
    app_cfg_navcore(&ncc);
    nc_init(&g_app.nc, &ncc, app_event_sink, NULL);
    ais_config_t aic;
    app_cfg_ais(&aic);
    ais_init(&g_app.ais, calloc(300, sizeof(ais_target_t)), 300, &aic, app_event_sink, NULL);
    eng_config_t ec;
    eng_persist_t ep;
    app_cfg_engine(&ec, &ep);
    eng_init(&g_app.eng, &ec, &ep, app_event_sink, NULL);
    alm_callbacks_t cb = { .banner = on_banner, .backlight_boost = on_boost, .page_jump = on_page,
                           .buzzer_pattern = on_buzzer, .event = app_event_sink };
    alm_init(&cb);
    app_cfg_alarm_enables(nd_now_ms());
    app_monitor_init();

    log_rings_cfg_t rc = log_rings_default_cfg();
    rc.t3_slot_s = 300;                 /* as main.c */
    rc.t3_slots = 7 * 24 * 12;
    rc.t2_slot_s = 15;
    rc.t2_slots = 24 * 60 * 4;
    static log_rings_t rings;
    const size_t n = log_rings_size(&rc);
    log_rings_init(&rings, &rc, calloc(1, n), n);
    g_app.rings = &rings;
    g_app.sd_ok = g_app.n2k_ok = g_app.ble_ok = true;

    vic_map_init();
    app_ruuvi_init();
}

/* app_nav.c without logging and persistence */
void sim_app_step_1hz(void)
{
    static bd_snapshot_t snap;
    static bool offset_set;
    const nd_time_ms_t now = nd_now_ms();
    const nd_utc_ms_t utc = app_utc_now(now);

    sim_demo_step(now);
    bd_snapshot(&snap);
    nc_step(&g_app.nc, &snap, now);
    bd_snapshot(&snap);
    ais_step(&g_app.ais, &snap, now);
    eng_set_utc(&g_app.eng, utc);
    eng_step(&g_app.eng, &snap, now);
    bd_snapshot(&snap);
    app_monitor_step(&snap, now);
    if (!offset_set) {
        log_rings_set_time_offset(g_app.rings, sim_utc0);
        offset_set = true;
        if (!sim_no_utc) {
            app_ruuvi_clock(utc, now);
        }
        sim_demo_history();
    }
    log_rings_sample(g_app.rings, &snap, now);
    app_ruuvi_step(now, utc);
    alm_tick(now);
}

/* ---- Weather service (the data is in sim_demo.c) --------------------------------- */
bool app_weather_update_now(void) { return true; }

/* ---- Firmware update and slots ---------------------------------------------------- */
const char *app_update_refusal(double sog_ms, char *buf, size_t n)
{
    if (sog_ms > 0.52) {
        snprintf(buf, n, "Under way: stop the boat first");
        return buf;
    }
    return NULL;
}
void app_update_enter(void) { printf("uisim: app_update_enter() (restart into update mode)\n"); }
void app_update_get_slot_info(app_ota_info_t *out) { app_ota_get_info(out); }
void app_update_get_status(app_update_status_t *out)
{
    memset(out, 0, sizeof *out);
    strcpy(out->ssid, "NavDisplay-1A2B");
    strcpy(out->password, "k7m3q9x2");
    strcpy(out->ip, "192.168.4.1");
    out->idle_left_s = 600;
    out->wifi_ok = true;
}
bool app_update_cancel(void) { return true; }
void app_ota_get_info(app_ota_info_t *out)
{
    memset(out, 0, sizeof *out);
    strcpy(out->running_slot, "ota_0");
    strlcpy(out->version, UISIM_VERSION, sizeof out->version);
    strcpy(out->other_slot, "ota_1");
    out->other_valid = true;
    strcpy(out->other_version, "0.7.0");
}
const char *app_ota_slot_letter(const char *label)
{
    return !strcmp(label, "ota_0") ? "A" : !strcmp(label, "ota_1") ? "B" : "?";
}

/* ---- SD logger --------------------------------------------------------------------- */
static bool s_raw;
esp_err_t log_sd_post(log_file_t f, int64_t utc_ms, const char *line, size_t len)
{
    (void)f; (void)utc_ms; (void)line; (void)len;
    return ESP_OK;
}
esp_err_t log_sd_post_can(const log_can_frame_t *fr, int64_t utc_ms) { (void)fr; (void)utc_ms; return ESP_OK; }
esp_err_t log_sd_raw_capture(bool on) { s_raw = on; return ESP_OK; }
void log_sd_flush_now(void) {}
void log_sd_get_status(log_sd_status_t *out)
{
    memset(out, 0, sizeof *out);
    out->running = true;
    out->raw_active = s_raw;
    out->free_bytes = 29000000000ull;
    out->total_bytes = 32000000000ull;
}
esp_err_t log_sd_refill_climate(const char *mount, int64_t t_now_utc_ms, log_climate_fn fn, void *ctx,
                                log_refill_stats_t *st)
{
    (void)mount; (void)t_now_utc_ms; (void)fn; (void)ctx;
    memset(st, 0, sizeof *st);
    return ESP_OK;
}

/* ---- BLE ----------------------------------------------------------------------------- */
esp_err_t vic_ble_reconfigure(void) { return ESP_OK; }
void vic_ble_set_mfg_handler(uint16_t company, vic_ble_mfg_cb_t cb) { (void)company; (void)cb; }
bool vic_ble_is_running(void) { return true; }

/* ---- N2K bus: a real core instance with no CAN behind it ------------------------------ */
n2k_core_t *n2k_bus_lock(void)
{
    static n2k_core_t core;
    static bool init;
    if (!init) {
        n2k_core_config_t c;
        n2k_core_config_default(&c);
        n2k_core_init(&core, &c);
        init = true;
    }
    return &core;
}
void n2k_bus_unlock(void) {}
esp_err_t n2k_bus_request_device_info(void) { return ESP_OK; }
esp_err_t n2k_bus_set_listen_only(bool listen_only) { n2k_core_set_listen_only(n2k_bus_lock(), listen_only); return ESP_OK; }
void n2k_bus_set_raw_hook(n2k_raw_hook_fn fn, void *ctx) { (void)fn; (void)ctx; }
uint32_t n2k_bus_rxq_hwm(void) { return 0; }
