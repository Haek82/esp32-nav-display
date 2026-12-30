/* nav_display entry point (T40): boot sequence. See app.h for the task map. */
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "app.h"
#include "app_ota.h"
#include "app_update.h"
#include "app_wifi.h"
#include "app_weather.h"
#include "app_perf.h"
#include "ui.h"
#include "bd.h"
#include "brd.h"
#include "n2k_twai.h"
#include "set.h"
#include "set_nvs.h"
#include "set_ruuvi.h"
#include "app_ruuvi.h"
#include "vic_ble.h"
#include "vic_map.h"
#include "log_sd.h"
#if CONFIG_ND_REPLAY
#include "replay.h"
#endif

static const char *TAG = "nav";

EXT_RAM_BSS_ATTR app_t g_app;   /* PSRAM: 5.8 KB of internal RAM saved; only tasks touch it, never an ISR */

static SemaphoreHandle_t s_app_mtx;
static SemaphoreHandle_t s_rings_mtx;

void app_lock(void)   { xSemaphoreTakeRecursive(s_app_mtx, portMAX_DELAY); }
void app_unlock(void) { xSemaphoreGiveRecursive(s_app_mtx); }
bool app_rings_trylock(void) { return xSemaphoreTake(s_rings_mtx, 0) == pdTRUE; }
void app_rings_lock(void)    { xSemaphoreTake(s_rings_mtx, portMAX_DELAY); }
void app_rings_unlock(void)  { xSemaphoreGive(s_rings_mtx); }

nd_utc_ms_t app_utc_now(nd_time_ms_t now)
{
#if AW_TESTHOOKS
    if (app_weather_test_utc_ms() > 0) {      /* test builds only: "wx pos" / "PERF WXPOS" clock */
        return (nd_utc_ms_t)app_weather_test_utc_ms();
    }
#endif
    app_lock();
    nd_utc_ms_t t = nc_utc_now(&g_app.nc, now, NULL);
    app_unlock();
    return t;
}

/* ---- Weak defaults for parts delivered later (T40b monitor, W3 UI) ------- */
__attribute__((weak)) void app_monitor_init(void) {}
__attribute__((weak)) void app_monitor_step(const bd_snapshot_t *snap, nd_time_ms_t now) { (void)snap; (void)now; }
__attribute__((weak)) void app_ui_start(void) {}
__attribute__((weak)) void app_ui_banner(const alm_banner_t *b) { (void)b; }
__attribute__((weak)) void app_ui_page_jump(alm_page_t page) { (void)page; }

/* ---- Alarm outputs ------------------------------------------------------- */
static void on_alm_banner(void *ctx, const alm_banner_t *b) { (void)ctx; app_ui_banner(b); }
static void on_alm_page(void *ctx, alm_page_t p)            { (void)ctx; app_ui_page_jump(p); }
static void on_alm_boost(void *ctx, bool boost)
{
    (void)ctx;
    /* SPEC §8: full backlight while a High alarm is unacknowledged, even in Night. */
    brd_backlight_set(boost ? 100 : app_cfg_backlight_pct());
}
static void on_alm_buzzer(void *ctx, alm_buzzer_t p)
{
    (void)ctx;
    (void)p;   /* v1.0: no buzzer fitted (SPEC §2.2). GPIO6 stays reserved. */
}

/* ---- AIS messages arrive from the N2K RX task ---------------------------- */
static void on_ais_msg(const n2k_decoded_t *d, nd_src_t src, nd_time_ms_t now, void *ctx)
{
    (void)src; (void)ctx;
    app_lock();
    ais_on_message(&g_app.ais, d, now);
    app_unlock();
}

static void init_settings(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS reformatted (%s)", esp_err_to_name(e));
        nvs_flash_erase();
        e = nvs_flash_init();
    }
    set_init();
    static set_backend_t be;
    if (e == ESP_OK && set_nvs_backend_init(&be) == ND_OK) {
        set_set_backend(&be);
        set_load();
        set_ruuvi_load(&be);
    } else {
        ESP_LOGE(TAG, "NVS unavailable, running on defaults");
    }
}

static void init_logic(nd_time_ms_t now)
{
    nc_config_t ncc;
    app_cfg_navcore(&ncc);
    nc_init(&g_app.nc, &ncc, app_event_sink, NULL);

    ais_config_t aic;
    app_cfg_ais(&aic);
    const size_t n_ais = 300;
    ais_target_t *tbl = heap_caps_calloc(n_ais, sizeof(ais_target_t), MALLOC_CAP_SPIRAM);
    if (!tbl) {
        ESP_LOGE(TAG, "AIS table alloc failed");
    }
    ais_init(&g_app.ais, tbl, tbl ? n_ais : 0, &aic, app_event_sink, NULL);

    eng_config_t ec;
    eng_persist_t ep;
    app_cfg_engine(&ec, &ep);
    eng_init(&g_app.eng, &ec, &ep, app_event_sink, NULL);

    alm_callbacks_t cb = {
        .ctx = NULL,
        .banner = on_alm_banner,
        .backlight_boost = on_alm_boost,
        .page_jump = on_alm_page,
        .buzzer_pattern = on_alm_buzzer,
        .event = app_event_sink,
    };
    alm_init(&cb);
    app_cfg_alarm_enables(now);
    app_monitor_init();

    log_rings_cfg_t rc = log_rings_default_cfg();
    /* T41: T3 (7 days) in 5-min buckets instead of 1-min: 387 KB instead of 1.94 MB of PSRAM.
     * With 1-min buckets only ~33 KB PSRAM stayed free and opening every page ran LVGL out of
     * memory (crash in the SD writer, internal RAM exhausted by LVGL's fallback). The 7-day graph
     * shows 240 points (42 min each), so 5-min buckets still give 8 samples per point. */
    rc.t3_slot_s = 300;
    rc.t3_slots = 7 * 24 * 12;
    /* R7: T2 (24 h) in 15-s buckets instead of 10 s: 1.11 MB instead of 1.66 MB. With the weather and RuuviTag
     * pages all opened, Settings > Advanced left only 5 KB of PSRAM in the test image. The 24-hour graph
     * shows 6 min per point, the 6-hour graph 90 s. */
    rc.t2_slot_s = 15;
    rc.t2_slots = 24 * 60 * 4;
    g_app.rings = log_rings_create_psram(&rc);
    if (!g_app.rings) {
        ESP_LOGE(TAG, "log rings alloc failed (%u B PSRAM needed)", (unsigned)log_rings_size(&rc));
    }
}

#if CONFIG_ND_REPLAY   /* ---- T42b serial replay: status probe for components/replay ---- */
static void replay_probe(replay_probe_t *p)
{
    alm_banner_t b;
    app_lock();
    nd_integrity_t st = nc_state(&g_app.nc);
    p->integrity = (int)st;
    p->integrity_name = nc_state_name(st);
    alm_get_banner(&b);
    app_unlock();
    snprintf(p->banner, sizeof p->banner, "%s", b.valid ? b.text : "");
}
#endif

static void init_n2k(void)
{
    brd_can_select(true);
    n2k_bus_config_t bc;
    n2k_bus_config_default(&bc);
    bc.core.node.listen_only = (set_get_i(SET_N2K_MODE) == SET_N2K_LISTEN_ONLY);
    bc.core.node.preferred_address = (uint8_t)set_get_i(SET_N2K_SRC_ADDR);
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);   /* NAME unique number: 21 bits from the MAC */
    bc.core.node.unique_number = (((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) | mac[5]) & 0x1FFFFF;
    bc.core.sink = app_event_sink;
    bc.core.ais_fn = on_ais_msg;
    bc.task_core = 0;
#if CONFIG_ND_REPLAY   /* T42b: no TWAI driver, frames are injected from UART0 */
    bc.virtual_bus = true;
#endif
    esp_err_t e = n2k_bus_init(&bc);
#if CONFIG_ND_REPLAY
    if (e == ESP_OK) {
        ESP_LOGW(TAG, "REPLAY BUILD: TWAI off, N2K frames come from UART0 (tools/serial_replay)");
        (void)replay_start(replay_probe);
    }
#endif
    g_app.n2k_ok = (e == ESP_OK);
    ESP_LOGI(TAG, "N2K %s (%s)", g_app.n2k_ok ? "started" : "FAILED",
             bc.core.node.listen_only ? "listen-only" : "address claim");
}

void app_main(void)
{
    bool update_mode = app_update_boot_take_flag();   /* O3: first thing, clears the RTC flag */
    s_app_mtx = xSemaphoreCreateRecursiveMutex();
    s_rings_mtx = xSemaphoreCreateMutex();
    nd_time_ms_t now = nd_now_ms();

    ESP_LOGI(TAG, "nav_display starting; PSRAM free %u B, internal free %u B",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    /* 1. Board: I2C, IO extension, LCD (black), touch. */
    ESP_ERROR_CHECK(brd_init());
#if CONFIG_ND_SELFTEST
    int failed = brd_selftest_run();
    ESP_LOGW(TAG, "board self-test: %d failed step(s); continuing to the app", failed);
#endif

    /* 2. Settings (NVS), then optional config.json from SD. */
    init_settings();
    g_app.sd_ok = (brd_sd_mount() == ESP_OK);
    if (update_mode) {
        /* O3: firmware update mode. Only board, settings, SD (for the log download, O4) and the
         * update screen + Wi-Fi + web server run. No bd/navcore/AIS/alarms, no N2K, BLE or logger. */
        brd_backlight_set(app_cfg_backlight_pct());
        ui_start_update_mode();
        app_update_run();
        ESP_LOGI(TAG, "update mode up in %u ms", (unsigned)(nd_now_ms() - now));
        return;
    }
    if (g_app.sd_ok) {
        set_json_result_t jr;
        if (set_config_json_import("/sdcard/config.json", &jr) == ND_OK) {
            ESP_LOGI(TAG, "config.json: %d Victron slot(s) set, %d error(s)",
                     jr.victron_slots_set, jr.errors);
            set_flush(now, true);
        }
    } else {
        ESP_LOGW(TAG, "no SD card: logging off");
    }
    brd_backlight_set(app_cfg_backlight_pct());

    /* 3. Data store and logic. */
    bd_init();
    init_logic(now);

    /* 4. Tasks that consume data, then the producers. */
    app_events_start();
    if (g_app.sd_ok) {
        log_sd_cfg_t lc = LOG_SD_CFG_DEFAULT();
        /* T41: raw capture at a full bus (~1800 frames/s, ~80 KB/s of candump text) lost 1.6 % of
         * the lines with 32 KB batches: each batch costs a file open/close. 128 KB batches (x2, PSRAM). */
        lc.raw_batch_bytes = 128 * 1024;
        if (log_sd_start(&lc) != ESP_OK) {
            ESP_LOGE(TAG, "SD logger did not start");
            g_app.sd_ok = false;
        }
    }
    app_nav_start();
    app_ui_start();

    init_n2k();
    vic_map_init();
    app_ruuvi_init();   /* saved RuuviTags; registers with the BLE scan below */
    /* The BLE controller crashes (instead of returning an error) when internal RAM
     * runs out during init: seen when the SD logger still used internal buffers.
     * Refuse to start it rather than boot-loop. */
    size_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    ESP_LOGI(TAG, "internal free at the BLE guard: %u B (largest %u B)", (unsigned)int_free,
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    if (int_free < 48 * 1024) {
        ESP_LOGE(TAG, "only %u B internal RAM free: Victron BLE NOT started", (unsigned)int_free);
        g_app.ble_ok = false;
    } else {
        g_app.ble_ok = (vic_ble_start() == ESP_OK);
    }

#if CONFIG_ND_UPDATE_TEST
    app_update_test_console_start();
#endif
    app_wifi_start();   /* W3: Wi-Fi station client lock only; Wi-Fi itself starts per fetch */
    app_weather_start();/* W4: weather fetch task (waits for settings, SD, GNSS time and position) */
    app_ota_start();    /* O2: rollback self-test (acts only on a pending-verify image) */
    app_perf_start();   /* T41: replay build only (CONFIG_ND_PERF) */

    ESP_LOGI(TAG, "boot done in %u ms; PSRAM free %u B, internal free %u B",
             (unsigned)(nd_now_ms() - now),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}
