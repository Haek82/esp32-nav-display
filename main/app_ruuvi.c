/* RuuviTags (SPEC 18, wave 7 R3): glue between the BLE scan and components/ruuvi. */
#include "app_ruuvi.h"

#include <math.h>
#include <string.h>

#include "esp_log.h"

#include "log_sd.h"
#include "nd_port.h"
#include "vic_ble.h"

static const char *TAG = "ruuvi";

/* NimBLE host task, small stack: no logging, no large locals. */
static void on_mfg(const uint8_t mac[6], int8_t rssi, const uint8_t *data, size_t len)
{
    ruu_svc_adv(mac, rssi, data, len, nd_now_ms());
}

void app_ruuvi_init(void)
{
    ruu_svc_init(nd_now_ms());
    vic_ble_set_mfg_handler(RUU_COMPANY_ID, on_mfg);
    int added = 0;
    ruu_svc_count(nd_now_ms(), NULL, &added);
    ESP_LOGI(TAG, "%d tag(s) saved", added);
}

#define CSV_PERIOD_MS 300000

/* One climate.csv row per added tag that has a fresh value. Demo tags never. */
static void write_rows(nd_time_ms_t now, nd_utc_ms_t utc)
{
    for (int s = 0; s < RUU_SLOTS; s++) {
        ruu_info_t i;
        if (set_ruuvi_is_transient(s) || !ruu_svc_info(s, now, &i) || !i.cfg.used || !i.heard) {
            continue;
        }
        if (isnan(i.temp_k) && isnan(i.rh) && isnan(i.pressure_pa)) {
            continue;
        }
        log_climate_t r = {
            .utc_ms = (int64_t)utc,
            .temp_c = i.temp_k - 273.15,
            .rh_pct = i.rh * 100.0,
            .pressure_hpa = i.pressure_pa / 100.0,
            .batt_v = ruu_fresh(i.live.batt_at, now) ? i.live.batt_v : NAN,
            .rssi_dbm = i.live.rssi,
            .corr_hpa = i.cfg.corr_hpa,
        };
        memcpy(r.mac, i.cfg.mac, 6);
        strlcpy(r.name, i.cfg.name, sizeof r.name);
        char line[160];
        size_t n = log_csv_row_climate(&r, line, sizeof line);
        if (n > 0) {
            (void)log_sd_post(LOG_FILE_CLIMATE, r.utc_ms, line, n);
        }
    }
}

#if CONFIG_ND_PERF
static void demo_history(void);
#endif

void app_ruuvi_step(nd_time_ms_t now, nd_utc_ms_t utc)
{
    static int64_t s_row_period;

    if (utc > 0 && !ruu_hist_has_utc()) {
        ruu_svc_clock((int64_t)utc, now);
    }
    ruu_svc_step(now);
#if CONFIG_ND_PERF
    demo_history();
#endif
    /* In the middle of each 5-min period, so a reloaded row lands in the bucket it describes. */
    if (utc > 0 && (int64_t)utc / CSV_PERIOD_MS != s_row_period && (int64_t)utc % CSV_PERIOD_MS >= CSV_PERIOD_MS / 2) {
        s_row_period = (int64_t)utc / CSV_PERIOD_MS;
        write_rows(now, utc);
    }
}

void app_ruuvi_clock(nd_utc_ms_t utc, nd_time_ms_t now)
{
    ruu_svc_clock((int64_t)utc, now);
}

static void refill_row(void *ctx, const log_climate_t *r)
{
    (void)ctx;
    const double corr = isnan(r->corr_hpa) ? 0.0 : r->corr_hpa;
    (void)ruu_hist_put(r->mac, r->utc_ms, r->temp_c + 273.15, r->rh_pct / 100.0,
                       (r->pressure_hpa - corr) * 100.0);
}

void app_ruuvi_refill(nd_utc_ms_t now_utc)
{
    log_refill_stats_t st;
    const nd_time_ms_t t0 = nd_now_ms();
    const esp_err_t e = log_sd_refill_climate("/sdcard", (int64_t)now_utc, refill_row, NULL, &st);
    ESP_LOGI(TAG, "history refill from SD: %s, %lu rows (%lu bad, %lu skipped) in %lu ms",
             esp_err_to_name(e), (unsigned long)st.rows, (unsigned long)st.bad, (unsigned long)st.skipped,
             (unsigned long)(nd_now_ms() - t0));
}

bool app_ruuvi_time_is_utc(void)
{
    return ruu_hist_has_utc();
}

size_t app_ruuvi_series(int slot, ruu_q_t q, int64_t span_ms, ruu_hist_point_t *out, size_t max)
{
    return ruu_svc_series(slot, q, span_ms, out, max);
}

bool app_ruuvi_range(int slot, ruu_q_t q, int64_t span_ms, double *lo, double *hi)
{
    return ruu_svc_range(slot, q, span_ms, lo, hi);
}

nd_err_t app_ruuvi_add(const uint8_t mac[6], const char *name, set_ruuvi_use_t use, int *slot)
{
    return ruu_svc_add(mac, name, use, nd_now_ms(), slot);
}

nd_err_t app_ruuvi_update(int slot, const set_ruuvi_tag_t *cfg)
{
    return ruu_svc_update(slot, cfg, nd_now_ms());
}

nd_err_t app_ruuvi_remove(int slot)
{
    return ruu_svc_remove(slot, nd_now_ms());
}

bool app_ruuvi_get(int slot, ruu_info_t *out)
{
    return ruu_svc_info(slot, nd_now_ms(), out);
}

int app_ruuvi_nearby(ruu_near_t *out, int max)
{
    return ruu_tab_nearby(out, max, nd_now_ms());
}

void app_ruuvi_count(nd_time_ms_t now, int *heard, int *added)
{
    ruu_svc_count(now, heard, added);
}

/* ---- Demo tags (replay build only) ---------------------------------------- */
#if CONFIG_ND_PERF

#include "esp_timer.h"

typedef struct {
    const char     *name;       /* NULL = left unconfigured */
    set_ruuvi_use_t use;
    double          temp_c, rh_pct, swing_c;
    int8_t          rssi;
    bool            moves;
} demo_t;

static const demo_t k_demo[] = {
    { "Cabin",   SET_RUUVI_USE_CABIN,   19.4, 52.0, 0.8, -58, false },
    { "Outside", SET_RUUVI_USE_OUTSIDE,  5.2, 88.0, 1.5, -76, false },
    { "Fridge",  SET_RUUVI_USE_NONE,     5.6, 61.0, 1.2, -82, false },
    { NULL,      SET_RUUVI_USE_NONE,    12.3, 70.0, 0.5, -68, false },
    { NULL,      SET_RUUVI_USE_NONE,    21.0, 45.0, 0.3, -50, true  },
};
#define DEMO_N ((int)(sizeof k_demo / sizeof k_demo[0]))

static esp_timer_handle_t s_demo_timer;
static uint32_t s_demo_tick;
static volatile bool s_demo_silent;     /* "Outside" stops sending */

void app_ruuvi_perf_silence(bool on) { s_demo_silent = on; }

static void demo_mac(int i, uint8_t mac[6])
{
    const uint8_t m[6] = { 0xDE, 0x40, 0x00, 0x00, 0x88, (uint8_t)(0x40 + i) };
    for (int k = 0; k < 6; k++) mac[k] = m[k];
}

static void be16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void demo_tick(void *arg)
{
    (void)arg;
    const uint32_t t = ++s_demo_tick;            /* seconds */
    for (int i = 0; i < DEMO_N; i++) {
        const demo_t *d = &k_demo[i];
        if (s_demo_silent && d->use == SET_RUUVI_USE_OUTSIDE) {
            continue;
        }
        const double w = sin(t / 600.0 * 6.2831853 + i);
        const double temp = d->temp_c + d->swing_c * w;
        const double rh = d->rh_pct - 2.0 * w;
        const double pa = 100800.0 - t * (130.0 / 3600.0) + i * 3;   /* falls 1.3 hPa per hour */
        uint8_t p[26] = { 0x99, 0x04, 0x05 };
        be16(p + 3, (uint16_t)(int16_t)lround(temp / 0.005));
        be16(p + 5, (unsigned)lround(rh / 0.0025));
        be16(p + 7, (unsigned)lround(pa - 50000.0));
        be16(p + 13, 1000);                                          /* 1 g downwards */
        be16(p + 15, (unsigned)((2960 - 1600) << 5) | 22u);          /* 2.96 V, +4 dBm */
        p[17] = d->moves ? (uint8_t)((t / 30) % 250) : 7;
        be16(p + 18, t & 0xFFFF);
        demo_mac(i, p + 20);
        on_mfg(p + 20, d->rssi, p, sizeof p);
    }
}

static volatile bool s_demo_fill;       /* history still to be made up */

/* 7 days of made-up 5-min history for the demo tags, matching the live demo at
 * age 0, with a one hour gap. Memory only: nothing goes to the card or NVS. */
static void demo_history(void)
{
    if (!s_demo_fill) {
        return;
    }
    s_demo_fill = false;
    const int64_t newest = ruu_hist_newest_ms();
    for (int i = 0; i < DEMO_N; i++) {
        uint8_t mac[6];
        demo_mac(i, mac);
        const int slot = set_ruuvi_find(mac);
        if (!k_demo[i].name || slot < 0 || !set_ruuvi_is_transient(slot)) {
            continue;
        }
        for (int k = 0; k < RUU_HIST_BUCKETS; k++) {
            const double age_h = k / 12.0;
            if (age_h >= 30.0 && age_h < 31.0) {
                continue;
            }
            const double w = sin(age_h / 24.0 * 6.2831853 + i);
            const double pa = 100800.0 + i * 3 + 130.0 * (age_h < 12.0 ? age_h : 12.0) + 300.0 * sin(age_h / 30.0);
            (void)ruu_hist_put(mac, newest - (int64_t)k * RUU_HIST_BUCKET_MS,
                               k_demo[i].temp_c + 2.0 * k_demo[i].swing_c * w + 273.15,
                               (k_demo[i].rh_pct - 5.0 * w) / 100.0, pa);
        }
    }
}

void app_ruuvi_perf_demo(bool on)
{
    s_demo_silent = false;
    if (on) {
        for (int i = 0; i < DEMO_N; i++) {
            if (!k_demo[i].name) continue;
            set_ruuvi_use_t use = k_demo[i].use;
            for (int s = 0; s < SET_RUUVI_SLOTS; s++) {
                set_ruuvi_tag_t c;
                if (set_ruuvi_get(s, &c) && c.used && c.use == (uint8_t)use) use = SET_RUUVI_USE_NONE;
            }
            uint8_t mac[6];
            demo_mac(i, mac);
            nd_err_t e = ruu_svc_add_transient(mac, k_demo[i].name, use, nd_now_ms(), NULL);
            if (e != ND_OK && e != ND_ERR_STATE) ESP_LOGW(TAG, "demo tag %s not added (%d)", k_demo[i].name, (int)e);
        }
        s_demo_fill = true;
        if (!s_demo_timer) {
            const esp_timer_create_args_t a = { .callback = demo_tick, .name = "ruudemo" };
            if (esp_timer_create(&a, &s_demo_timer) != ESP_OK) return;
        }
        if (!esp_timer_is_active(s_demo_timer)) {
            demo_tick(NULL);
            (void)esp_timer_start_periodic(s_demo_timer, 1000000);
        }
    } else {
        s_demo_fill = false;
        if (s_demo_timer && esp_timer_is_active(s_demo_timer)) (void)esp_timer_stop(s_demo_timer);
        for (int s = 0; s < SET_RUUVI_SLOTS; s++) {
            if (set_ruuvi_is_transient(s)) (void)app_ruuvi_remove(s);
        }
    }
    ESP_LOGW(TAG, "RuuviTag demo %s", on ? "ON" : "OFF");
}

#endif /* CONFIG_ND_PERF */
