/* UI core (T30): LVGL port on the RGB panel (direct mode, 2 PSRAM framebuffers, swap on the
 * panel's frame boundary), tick, UI task, ui_lock, touch, UI hooks, measurements.
 *
 * Display sync (why not simply "wait for VSYNC"): the RGB driver reads the frame buffer through
 * a bounce buffer. esp_lcd_panel_draw_bitmap(panel, ..., one of the panel's own framebuffers)
 * only sets cur_fb_index; the bounce path picks it up when it has copied the LAST rows of the
 * frame being displayed (that is when on_frame_buf_complete fires, a few lines before VSYNC).
 * From that moment the old framebuffer is no longer read at all, so LVGL may draw into it.
 * Waiting for VSYNC instead would be too early in ~12 % of the frames (swap requested between
 * the last bounce fill and VSYNC): LVGL would draw into a buffer still shown for one more frame.
 * on_vsync is used to count the real panel refresh rate for the measurements. */
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "app.h"
#include "brd.h"
#include "nd_port.h"
#include "ui_priv.h"
#include "ui_ruuvi.h"
#include "ui_settings.h"
#if CONFIG_ND_REPLAY
#include "replay.h"
#endif

static const char *TAG = "ui";

#define UI_TASK_STACK   12288
#define UI_TASK_PRIO    5
#define UI_TASK_CORE    1
#define UI_TICK_MS      200      /* snapshot + widget update period (pages choose 200 ms .. n s) */
#define TOUCH_POLL_MS   30
#define FB_BYTES        (UI_W * UI_H * 2)

static SemaphoreHandle_t s_mtx;
static QueueHandle_t s_banner_q, s_jump_q, s_page_q;
static volatile bool s_ready;
static bool s_update_mode;   /* O3: firmware update mode, only the update screen (ui_update.c) */

static lv_display_t *s_disp;
static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_swap_sem;
static StaticSemaphore_t s_swap_sem_buf;
static volatile uint32_t s_frame_cnt, s_vsync_cnt;
/* scan-out monitor (see on_vsync) */
static volatile size_t *s_eof_cnt;      /* NULL: field not found, monitor off */
static size_t s_eof_expect, s_eof_last;
static volatile uint32_t s_lcd_glitch;  /* frames with a wrong EOF count since boot */
static volatile uint32_t s_lcd_odd;     /* frames shown with the bounce-buffer parity flipped (RESTART_IN_VSYNC only) */
static volatile uint32_t s_vs_cyc_last, s_vs_cyc_min = UINT32_MAX, s_vs_cyc_max;
static volatile int64_t s_wait_us;            /* time the UI task spent waiting for a swap */
static volatile uint32_t s_swaps;

/* requests raised by widgets (inside lv_timer_handler, ui_lock held), served by the task loop */
static volatile bool s_req_ack;
static volatile int  s_req_theme = -1;
static volatile bool s_force_tick;
static volatile bool s_boost;                 /* High-alarm backlight boost, cached from the tick */

static EXT_RAM_BSS_ATTR bd_snapshot_t s_snap;
static EXT_RAM_BSS_ATTR alm_info_t s_alist[ALM_MAX_ACTIVE];
static ui_tick_t s_tick;

static volatile bool s_tpressed;
static volatile uint16_t s_tx, s_ty;

/* Real-time ms for the UI's own scheduling (touch poll, tick period, page update periods).
 * Identical to nd_now_ms() except in the replay build, where nd_now_ms() runs N times faster
 * in fast-forward and the UI would otherwise tick N times more often than on the boat (T41). */
static inline nd_time_ms_t sched_ms(void)
{
#if CONFIG_ND_REPLAY
    return (nd_time_ms_t)(esp_timer_get_time() / 1000);
#else
    return nd_now_ms();
#endif
}

#if CONFIG_ND_PERF   /* ---- T41 measurements (replay build only) ------------------------------- */
static portMUX_TYPE s_pf_mux = portMUX_INITIALIZER_UNLOCKED;
static ui_perf_t s_pf;
static int64_t s_pf_tick_us, s_pf_age_us = -1, s_pf_loop_us;
static bool s_pf_pending;
static uint32_t s_pf_swaps0;
static int64_t s_pf_wait0;
#ifdef CONFIG_ND_UI_EXERCISE
static volatile bool s_exer_on = true;
#else
static volatile bool s_exer_on = false;
#endif
static volatile int s_pf_page_req = -1;
static unsigned s_exer_step;
static nd_time_ms_t s_exer_t;

static void pf_max(int64_t *m, int64_t v) { if (v > *m) *m = v; }

/* After a panel swap (UI task, flush_cb): first frame shown since the last tick. */
static void pf_on_swap(void)
{
    if (!s_pf_pending) {
        return;
    }
    s_pf_pending = false;
    int64_t d = esp_timer_get_time() - s_pf_tick_us;
    portENTER_CRITICAL(&s_pf_mux);
    s_pf.lat_n++;
    s_pf.lat_sum_us += d;
    pf_max(&s_pf.lat_max_us, d);
    if (s_pf_age_us >= 0) {
        int64_t e = d + s_pf_age_us;
        s_pf.e2e_n++;
        s_pf.e2e_sum_us += e;
        pf_max(&s_pf.e2e_max_us, e);
    }
    portEXIT_CRITICAL(&s_pf_mux);
}

/* At a tick (UI task): remember when the snapshot was taken and how old the wind angle was. */
static void pf_on_tick(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    const nd_value_t *v = &snap->f[ND_F_AWA];
    double sc = replay_clock_scale();
    portENTER_CRITICAL(&s_pf_mux);
    s_pf.ticks++;
    if (s_pf_pending) {
        s_pf.noswap++;
    }
    portEXIT_CRITICAL(&s_pf_mux);
    s_pf_tick_us = esp_timer_get_time();
    s_pf_age_us = (v->t != 0 && now >= v->t) ? (int64_t)((double)(now - v->t) * 1000.0 / (sc > 0 ? sc : 1.0)) : -1;
    s_pf_pending = true;
}

void ui_perf_take(ui_perf_t *out)
{
    uint32_t sw = s_swaps;
    int64_t wt = s_wait_us;
    portENTER_CRITICAL(&s_pf_mux);
    *out = s_pf;
    memset(&s_pf, 0, sizeof s_pf);
    portEXIT_CRITICAL(&s_pf_mux);
    out->swaps = sw - s_pf_swaps0;
    out->wait_us = wt - s_pf_wait0;
    out->render_us -= out->wait_us;
    s_pf_swaps0 = sw;
    s_pf_wait0 = wt;
    out->page = ui_page_current();
    out->exer = s_exer_on;
    out->lcd_mon = s_eof_cnt != NULL;
    out->lcd_glitch = s_lcd_glitch;
    out->lcd_odd = s_lcd_odd;
    out->vs_min_us = s_vs_cyc_min == UINT32_MAX ? 0 : s_vs_cyc_min / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    out->vs_max_us = s_vs_cyc_max / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    s_vs_cyc_min = UINT32_MAX;
    s_vs_cyc_max = 0;
}

void ui_exercise_enable(bool on) { s_exer_on = on; }
static volatile bool s_shot_req;
void ui_perf_shot(void) { s_shot_req = true; }

/* Runs in the UI task (ui_lock held): the task watchdog is fed between lines. */
static void shot_do(void)
{
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!s_disp) {
        return;
    }
    lv_draw_buf_t *db = lv_display_get_buf_active(s_disp);
    const uint8_t *fb = db ? (const uint8_t *)db->data : NULL;
    if (fb) {
        printf("SHOT:BAUD 921600\n");
        fflush(stdout);
        uart_wait_tx_done(UART_NUM_0, pdMS_TO_TICKS(500));
        uart_set_baudrate(UART_NUM_0, 921600);
        vTaskDelay(pdMS_TO_TICKS(400));
        printf("SHOT:BEGIN %d %d\n", UI_W, UI_H);
        char line[128];
        const int per = 72;
        for (int off = 0, ln = 0; off < UI_W * UI_H * 2; off += per, ln++) {
            int n = (UI_W * UI_H * 2 - off) < per ? (UI_W * UI_H * 2 - off) : per;
            int o = snprintf(line, sizeof line, "SHOT:%05d:", ln);
            for (int i = 0; i < n; i += 3) {
                uint32_t v = (uint32_t)fb[off + i] << 16;
                if (i + 1 < n) v |= (uint32_t)fb[off + i + 1] << 8;
                if (i + 2 < n) v |= fb[off + i + 2];
                line[o++] = B64[(v >> 18) & 63];
                line[o++] = B64[(v >> 12) & 63];
                line[o++] = (i + 1 < n) ? B64[(v >> 6) & 63] : '=';
                line[o++] = (i + 2 < n) ? B64[v & 63] : '=';
            }
            line[o++] = '\n';
            line[o] = '\0';
            fputs(line, stdout);
            if ((ln & 15) == 15) {
                esp_task_wdt_reset();
                vTaskDelay(2);   /* let the idle tasks run */
            }
        }
        printf("SHOT:END\n");
        fflush(stdout);
        uart_wait_tx_done(UART_NUM_0, pdMS_TO_TICKS(500));
        uart_set_baudrate(UART_NUM_0, 115200);
    }
}

void ui_perf_page(int idx) { s_pf_page_req = idx; }

void ui_perf_theme(int t)
{
    ui_lock();
    ui_theme_set((set_theme_t)t, false);
    ui_unlock();
}

void ui_perf_section(int sec, bool dialog)
{
    ui_lock();
    ui_page_select(UI_PAGE_SETTINGS, false);
    ui_settings_exercise_show(sec);
    if (dialog) {
        ui_wifi_entry_open();
    }
    ui_unlock();
}

/* "PERF RUUVIEW ..." and the exerciser (ui_lock held): the RuuviTag views without touching the screen. */
static int first_tag_slot(void)
{
    ruu_info_t in;
    for (int i = 0; i < RUU_SLOTS; i++) {
        if (app_ruuvi_get(i, &in) && in.cfg.used) {
            return i;
        }
    }
    return -1;
}

static void ruu_view(const char *v, int slot, bool week)
{
    if (slot < 0) {
        slot = first_tag_slot();
    }
    if (!strcmp(v, "LIST") || !strcmp(v, "ADD") || !strcmp(v, "EDIT")) {
        const ui_ruu_view_t view = v[0] == 'L' ? UI_RUU_LIST : v[0] == 'A' ? UI_RUU_ADD : UI_RUU_EDIT;
        ui_set_ruuvi_want(view, slot);
        ui_settings_open_ruuvi(-1);
        ui_set_ruuvi_perf(view, slot);
    } else {                                    /* BOARD, TAG */
        ui_page_select(UI_PAGE_WEATHER, false);
        ui_weather_show_onboard();
        ui_onboard_set_span(week);
        if (!strcmp(v, "TAG")) {
            ui_onboard_show_tag(slot);
        }
    }
}

void ui_perf_ruuvi(const char *view, int slot, bool week)
{
    ui_lock();
    ruu_view(view, slot, week);
    ui_unlock();
}

/* UI exerciser (ui_lock held): Dash .. Weather, then Settings with every section in turn, then the RuuviTag
 * views (On board, tag graph, Add, Edit). */
static void exer_step(void)
{
    static const char *const RUU[] = { "BOARD", "TAG", "ADD", "EDIT" };
    unsigned nsec = (unsigned)ui_settings_exercise_count();
    unsigned k = s_exer_step++ % (UI_PAGE_SETTINGS + nsec + 4u);
    if (k < UI_PAGE_SETTINGS) {
        if (k == UI_PAGE_WEATHER) {
            ui_weather_show_forecast();
        }
        ui_page_select((int)k, false);
    } else if (k < UI_PAGE_SETTINGS + nsec) {
        ui_page_select(UI_PAGE_SETTINGS, false);
        ui_settings_exercise_show((int)(k - UI_PAGE_SETTINGS));
    } else {
        ruu_view(RUU[k - UI_PAGE_SETTINGS - nsec], -1, false);
    }
}
#endif


/* ---- Lock ---------------------------------------------------------------------- */
void ui_lock(void)   { if (s_mtx) xSemaphoreTakeRecursive(s_mtx, portMAX_DELAY); }
void ui_unlock(void) { if (s_mtx) xSemaphoreGiveRecursive(s_mtx); }
bool ui_ready(void)  { return s_ready; }

/* ---- Panel callbacks (ISR, IRAM) ------------------------------------------------ */
static IRAM_ATTR bool on_frame_buf_complete(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *e, void *ctx)
{
    (void)panel; (void)e; (void)ctx;
    BaseType_t hp = pdFALSE;
    s_frame_cnt++;
    xSemaphoreGiveFromISR(s_swap_sem, &hp);
    return hp == pdTRUE;
}

/* ---- Scan-out monitor (T41, NF-4) --------------------------------------------------------------
 * The RGB driver copies the PSRAM framebuffer into two internal bounce buffers, 10 rows at a time,
 * from the GDMA EOF interrupt; it picks the buffer to refill as (EOF count % 2). One frame = 60 EOFs.
 * If the ISR is serviced too late (two EOFs merged into one interrupt, or the VSYNC interrupt arrives
 * after the next frame has started), one frame sees 59 or 61 EOFs. With LCD_RGB_RESTART_IN_VSYNC the
 * driver restarts the DMA at bounce buffer 0 every frame but never resets the EOF count, so after an
 * odd frame every refill goes into the wrong buffer: the picture stays shifted by 10 rows (top rows at
 * the bottom) until another odd frame flips it back. Without RESTART_IN_VSYNC (our setting since T41)
 * the driver resets the count every VSYNC and restarts the DMA when EOFs were missing, so a glitch lasts
 * one or two frames. This monitor reads the driver's EOF counter (private field, located once at start
 * by its neighbours, which are our own callback pointers) and counts frames whose EOF count was wrong. */

static IRAM_ATTR bool on_vsync(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *e, void *ctx)
{
    (void)panel; (void)e; (void)ctx;
    s_vsync_cnt++;
    uint32_t cyc = esp_cpu_get_cycle_count();   /* same core every time: the ISR is pinned */
    if (s_vs_cyc_last) {
        uint32_t d = cyc - s_vs_cyc_last;
        if (d < s_vs_cyc_min) s_vs_cyc_min = d;
        if (d > s_vs_cyc_max) s_vs_cyc_max = d;
    }
    s_vs_cyc_last = cyc;
    if (s_eof_cnt) {
        size_t c = *s_eof_cnt;              /* read before the driver's own VSYNC handling */
#if CONFIG_LCD_RGB_RESTART_IN_VSYNC
        size_t d = c - s_eof_last;
        s_eof_last = c;
        if (c & 1u) {
            s_lcd_odd++;
        }
#else
        size_t d = c;                       /* the driver resets it right after this callback */
#endif
        if (d != s_eof_expect) {
            s_lcd_glitch++;
        }
    }
    return false;
}

static void lcd_monitor_locate(void)
{
    const uintptr_t *w = (const uintptr_t *)s_panel;
    const size_t expect = UI_H / CONFIG_BRD_LCD_BOUNCE_ROWS;
    for (int k = 4; k < 120; k++) {
        if (w[k] == (uintptr_t)on_frame_buf_complete && w[k + 1] == (uintptr_t)on_vsync && w[k - 2] == expect) {
            s_eof_expect = expect;
            s_eof_last = w[k - 3];
            s_eof_cnt = (volatile size_t *)&w[k - 3];
            ESP_LOGI(TAG, "scan-out monitor on (%u bounce fills per frame)", (unsigned)expect);
            return;
        }
    }
    ESP_LOGW(TAG, "scan-out monitor off: driver layout not recognised");
}

uint32_t ui_lcd_glitches(void) { return s_lcd_glitch; }

/* ---- LVGL glue ------------------------------------------------------------------- */
static uint32_t tick_cb(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void lv_log_cb(lv_log_level_t level, const char *buf)
{
    (void)level;
    ESP_LOGW("lvgl", "%s", buf);
}

static void flush_cb(lv_display_t *d, const lv_area_t *area, uint8_t *px_map)
{
    (void)area;
    if (lv_display_flush_is_last(d)) {
        /* px_map is one of the panel's own framebuffers: this only switches the displayed buffer. */
        xSemaphoreTake(s_swap_sem, 0);                       /* drop a frame event that is already pending */
        esp_lcd_panel_draw_bitmap(s_panel, 0, 0, UI_W, UI_H, px_map);
        int64_t t0 = esp_timer_get_time();
        if (xSemaphoreTake(s_swap_sem, pdMS_TO_TICKS(150)) != pdTRUE) {
            ESP_LOGW(TAG, "panel did not report a frame end within 150 ms");
        }
        s_wait_us += esp_timer_get_time() - t0;
        s_swaps++;
#if CONFIG_ND_PERF
        pf_on_swap();
#endif
    }
    lv_display_flush_ready(d);
}

static void indev_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point.x = s_tx;
    data->point.y = s_ty;
    data->state = s_tpressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static bool init_display(void)
{
    s_panel = brd_lcd_panel();
    if (!s_panel) {
        ESP_LOGE(TAG, "no LCD panel: UI disabled");
        return false;
    }
    void *fb0 = NULL, *fb1 = NULL;
    if (esp_lcd_rgb_panel_get_frame_buffer(s_panel, 2, &fb0, &fb1) != ESP_OK || !fb0 || !fb1) {
        ESP_LOGE(TAG, "panel has no 2 framebuffers: UI disabled");
        return false;
    }
    memset(fb1, 0, FB_BYTES);          /* fb0 was cleared by brd_lcd_init */

    s_swap_sem = xSemaphoreCreateBinaryStatic(&s_swap_sem_buf);
    const esp_lcd_rgb_panel_event_callbacks_t cbs = {
        .on_frame_buf_complete = on_frame_buf_complete,
        .on_vsync = on_vsync,
    };
    esp_err_t e = esp_lcd_rgb_panel_register_event_callbacks(s_panel, &cbs, NULL);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "panel callbacks: %s", esp_err_to_name(e));
        return false;
    }
    lcd_monitor_locate();

    s_disp = lv_display_create(UI_W, UI_H);
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    /* buf1 = fb1: the first frame is drawn into the buffer that is not on screen yet. */
    lv_display_set_buffers(s_disp, fb1, fb0, FB_BYTES, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(s_disp, flush_cb);

    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, indev_read_cb);
    lv_indev_set_display(in, s_disp);
    return true;
}

/* ---- Requests from widgets --------------------------------------------------------- */
void ui_core_req_ack(void) { s_req_ack = true; }
void ui_core_req_theme_next(void) { s_req_theme = (ui_theme_id() + 1) % 3; }

void ui_theme_set(set_theme_t t, bool persist)
{
    ui_theme_apply(t);
    ui_frame_theme_changed();
    ui_pages_theme_changed();
    if (persist) {
        set_put_i(SET_DISP_THEME, (int32_t)t);   /* flushed by the nav loop; theme is rare, rate limit is fine */
        brd_backlight_set(s_boost ? 100 : app_cfg_backlight_pct());
    }
    s_force_tick = true;
}

void ui_request_page(int idx)
{
    if (s_page_q) {
        xQueueSend(s_page_q, &idx, 0);
    }
}

/* ---- Hooks (called from other tasks, app_lock held: post only) -------------------------- */
void app_ui_banner(const alm_banner_t *b)
{
    if (s_banner_q && b) {
        xQueueOverwrite(s_banner_q, b);   /* wake-up; the UI re-reads the alarm state itself, outside this lock */
    }
}

void app_ui_page_jump(alm_page_t page)
{
    if (s_jump_q) {
        int p = (int)page;
        xQueueSend(s_jump_q, &p, 0);
    }
}

/* ---- Per-tick data gathering (no ui_lock held) ---------------------------------------------- */
static int tab_for_alarm(nd_alarm_id_t id)
{
    switch (id) {
    case ND_ALARM_AIS_DANGER:
    case ND_ALARM_AIS_PROXIMITY:
    case ND_ALARM_AIS_SART:           return UI_PAGE_AIS;
    case ND_ALARM_GNSS_REJECTED:
    case ND_ALARM_GNSS_LOST:
    case ND_ALARM_GNSS_SUSPECT:
    case ND_ALARM_HEADING_LOST:
    case ND_ALARM_DR_NOT_POSSIBLE:    return UI_PAGE_NAV;
    case ND_ALARM_SHALLOW_WATER:
    case ND_ALARM_DEEP_WATER:
    case ND_ALARM_DATA_MISSING:       return UI_PAGE_DASH;
    case ND_ALARM_BATT_SOC_LOW:
    case ND_ALARM_BATT_VOLT_LOW:
    case ND_ALARM_BATT_VOLT_HIGH:
    case ND_ALARM_STARTER_BATT_LOW:
    case ND_ALARM_VICTRON_ERROR:
    case ND_ALARM_SERVICE_DUE:        return UI_PAGE_ENERGY;
    case ND_ALARM_TAG_TEMP_LOW:
    case ND_ALARM_TAG_TEMP_HIGH:
    case ND_ALARM_TAG_HUMID_HIGH:
    case ND_ALARM_TAG_SILENT:
    case ND_ALARM_TAG_BATT_LOW:
    case ND_ALARM_PRESSURE_FALLING:   return UI_PAGE_WEATHER;
    case ND_ALARM_N2K_BUS_SILENT:
    case ND_ALARM_N2K_DEVICE_MISSING: return UI_PAGE_SETTINGS;
    default:                          return -1;
    }
}

static int page_for_jump(alm_page_t p)
{
    switch (p) {
    case ALM_PAGE_AIS:    return UI_PAGE_AIS;
    case ALM_PAGE_NAV:    return UI_PAGE_NAV;
    case ALM_PAGE_DASH:   return UI_PAGE_DASH;
    case ALM_PAGE_ENERGY: return UI_PAGE_ENERGY;
    case ALM_PAGE_WEATHER: return UI_PAGE_WEATHER;
    default:              return -1;
    }
}

static void gather(ui_tick_t *t, nd_time_ms_t now)
{
    bd_snapshot(&s_snap);               /* one snapshot per tick, no other lock held */
    t->snap = &s_snap;
    t->now = now;
    t->sched = sched_ms();
    t->utc = app_utc_now(now);

    app_lock();
    alm_counts(&t->counts);
    alm_get_banner(&t->banner);
    size_t n = alm_list(s_alist, ALM_MAX_ACTIVE);
    s_boost = alm_backlight_boost();
    t->ais_muted = ais_harbour_mode(&g_app.ais, now);
    app_unlock();

    memset(t->tab_alarm, 0, sizeof t->tab_alarm);
    for (size_t i = 0; i < n; i++) {
        int tab = tab_for_alarm(s_alist[i].id);
        if (tab >= 0 && !s_alist[i].acked && s_alist[i].prio >= ALM_PRIO_MEDIUM) {
            t->tab_alarm[tab] = true;
        }
    }
    t->sd_ok = g_app.sd_ok;
    t->n2k_ok = g_app.n2k_ok;
    t->ble_ok = g_app.ble_ok;
}

static void poll_touch(nd_time_ms_t now)
{
    uint16_t x, y;
    bool down = brd_touch_get(&x, &y);
    if (down) {
        s_tx = x;
        s_ty = y;
        if (s_update_mode) {
            s_tpressed = true;     /* no alarm module running in update mode */
            return;
        }
        app_lock();                      /* SPEC 8: no page jump within 30 s of a touch */
        alm_user_activity(now);
        app_unlock();
    }
    s_tpressed = down;
}

/* ---- Measurements (once, ~4 s after start) ---------------------------------------------------- */
static void log_measurements(void)
{
    size_t ps = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t in = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    ESP_LOGI(TAG, "MEM: PSRAM free %u B, internal free %u B (largest internal block %u B, min internal ever %u B)",
             (unsigned)ps, (unsigned)in, (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));

#if CONFIG_ND_PERF   /* the status-bar benchmark overwrites the UTC label (00:00..00:39) for about a second: test builds only */
    /* Panel refresh rate from the real VSYNC interrupt. */
    uint32_t v0 = s_vsync_cnt;
    int64_t t0 = esp_timer_get_time();
    vTaskDelay(pdMS_TO_TICKS(1000));
    uint32_t dv = s_vsync_cnt - v0;
    double hz = dv * 1e6 / (double)(esp_timer_get_time() - t0);

    /* Status-bar update: change the UTC label, force a real refresh, 40 times. */
    const int N = 40;
    int64_t wait0, total = 0, wait_total = 0, worst = 0;
    ui_lock();
    for (int i = 0; i < N; i++) {
        ui_frame_bench_poke(i);
        wait0 = s_wait_us;
        int64_t a = esp_timer_get_time();
        lv_refr_now(s_disp);
        int64_t d = esp_timer_get_time() - a;
        total += d;
        wait_total += s_wait_us - wait0;
        if (d > worst) {
            worst = d;
        }
    }
    s_force_tick = true;
    ui_unlock();
    double tot_ms = total / 1000.0 / N, wait_ms = wait_total / 1000.0 / N;
    double work_ms = tot_ms - wait_ms;
    ESP_LOGI(TAG, "PERF: panel refresh %.1f Hz (%u vsyncs/s); status-bar redraw: %.1f ms render+sync, %.1f ms waiting for the panel swap, "
             "%.1f ms total/redraw (worst %.1f ms) -> UI can do %.1f fps (panel-limited to %.1f)",
             hz, (unsigned)dv, work_ms, wait_ms, tot_ms, worst / 1000.0, 1000.0 / (work_ms > 1e-3 ? work_ms : 1e-3), hz);
#endif
    ESP_LOGI(TAG, "UI task stack high-water mark: %u B free of %d",
             (unsigned)uxTaskGetStackHighWaterMark(NULL), UI_TASK_STACK);
}

/* ---- The UI task ------------------------------------------------------------------------------- */
static void ui_task(void *arg)
{
    (void)arg;
    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_log_register_print_cb(lv_log_cb);
    if (!init_display()) {
        vTaskDelete(NULL);
        return;
    }

    set_theme_t theme = (set_theme_t)set_get_i(SET_DISP_THEME);
    ui_lock();
    ui_theme_init(theme);
    if (s_update_mode) {
        ui_update_create();
    } else {
        ui_frame_create();
        ui_fmt_tick(0);
        ui_pages_init(ui_frame_content());
    }
    ui_unlock();
    s_ready = true;
    if (s_update_mode) {
        ESP_LOGI(TAG, "UI up (update mode): LVGL %d.%d.%d, direct mode, 2 framebuffers, theme %s",
                 LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH, ui_theme_name(theme));
    } else {
        ESP_LOGI(TAG, "UI up: LVGL %d.%d.%d, direct mode, 2 framebuffers, theme %s, page %d",
                 LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH, ui_theme_name(theme), ui_page_current());
    }

    nd_time_ms_t t_start = sched_ms(), t_touch = 0, t_tick = 0, t_lcd = 0, t_glitch_log = 0;
    uint32_t glitch_logged = 0;
    bool measured = false;
    s_force_tick = true;

    esp_task_wdt_add(NULL);   /* NF-6: a stuck UI (deadlock, LVGL assert loop) reboots in 10 s */
    for (;;) {
        esp_task_wdt_reset();
        nd_time_ms_t now = nd_now_ms();
        nd_time_ms_t st = sched_ms();
#if CONFIG_ND_PERF
        {
            int64_t lu = esp_timer_get_time();
            if (s_pf_loop_us) {
                portENTER_CRITICAL(&s_pf_mux);
                pf_max(&s_pf.gap_max_us, lu - s_pf_loop_us);
                portEXIT_CRITICAL(&s_pf_mux);
            }
            s_pf_loop_us = lu;
        }
#endif

        if (st - t_touch >= TOUCH_POLL_MS) {
            t_touch = st;
            poll_touch(now);
        }

        /* queues: wake-ups and page requests */
        alm_banner_t bn;
        if (xQueueReceive(s_banner_q, &bn, 0) == pdTRUE) {
            s_force_tick = true;
        }
        int jump = -1, req = -1, p;
        while (xQueueReceive(s_jump_q, &p, 0) == pdTRUE) {
            jump = page_for_jump((alm_page_t)p);
        }
        while (xQueueReceive(s_page_q, &p, 0) == pdTRUE) {
            req = p;
        }

        bool tick_due = s_force_tick || (st - t_tick >= UI_TICK_MS);
        if (tick_due && s_update_mode) {
            s_force_tick = false;
            t_tick = st;
            ui_lock();
            ui_update_tick();
            ui_unlock();
            tick_due = false;
        } else if (tick_due) {
            s_force_tick = false;
            t_tick = st;
            gather(&s_tick, now);
#if CONFIG_ND_PERF
            pf_on_tick(&s_snap, now);
#endif
        }

        ui_lock();
        if (s_req_theme >= 0) {
            set_theme_t nt = (set_theme_t)s_req_theme;
            s_req_theme = -1;
            ui_theme_set(nt, true);
        }
        if (req >= 0) {
            ui_page_select(req, true);
        }
        if (jump >= 0) {
            ui_page_select(jump, false);   /* alarm page jump (already filtered by the 30 s touch rule) */
            if (jump == UI_PAGE_WEATHER) {
                ui_weather_show_onboard();   /* only tag and pressure alarms lead here */
            }
        }
#if CONFIG_ND_PERF
        if (s_pf_page_req >= 0) {
            ui_page_select(s_pf_page_req, false);
            s_pf_page_req = -1;
        }
        if (s_shot_req) {
            s_shot_req = false;
            shot_do();
        }
        if (s_exer_on && st - s_exer_t >= (nd_time_ms_t)CONFIG_ND_UI_EXERCISE_S * 1000) {
            s_exer_t = st;
            exer_step();
        }
        int64_t pu0 = esp_timer_get_time();
#endif
        if (tick_due) {
            ui_fmt_tick(s_tick.utc);
            ui_frame_update(&s_tick);
            ui_pages_tick(&s_tick);
        }
#if CONFIG_ND_PERF
        int64_t pu1 = esp_timer_get_time();
#endif
        uint32_t wait = lv_timer_handler();
#if CONFIG_ND_PERF
        {
            int64_t pu2 = esp_timer_get_time();
            portENTER_CRITICAL(&s_pf_mux);
            if (tick_due) {
                s_pf.upd_sum_us += pu1 - pu0;
                pf_max(&s_pf.upd_max_us, pu1 - pu0);
            }
            s_pf.render_us += pu2 - pu1;
            pf_max(&s_pf.handler_max_us, pu2 - pu1);
            portEXIT_CRITICAL(&s_pf_mux);
        }
#endif
        ui_unlock();

        if (s_req_ack) {                  /* outside ui_lock: alarm lock only */
            s_req_ack = false;
            app_lock();
            alm_ack_banner(now);
            app_unlock();
            s_force_tick = true;
        }

        /* NF-4: a DMA restart in the next VBlank re-aligns the scan-out with the framebuffer (resets
         * the LCD FIFO and the bounce-buffer state). Invisible when the picture is right; repairs any
         * desync the driver's own EOF check does not catch within 5 s. */
        if (st - t_lcd >= 5000) {
            t_lcd = st;
#if !CONFIG_LCD_RGB_RESTART_IN_VSYNC
            esp_lcd_rgb_panel_restart(s_panel);
#endif
            uint32_t g = s_lcd_glitch;
            if (g != glitch_logged && st - t_glitch_log >= 60000) {
                ESP_LOGW(TAG, "LCD scan-out: %lu bounce-buffer timing glitch(es) since boot (each repaired at the next VSYNC)",
                         (unsigned long)g);
                glitch_logged = g;
                t_glitch_log = st;
            }
        }

        if (!measured && !s_update_mode && st - t_start >= 4000) {
            measured = true;
            log_measurements();
        }

        if (wait > 10) {
            wait = 10;
        } else if (wait < 2) {
            wait = 2;
        }
        vTaskDelay(pdMS_TO_TICKS(wait));
    }
}

/* ---- Start (strong override of the weak hook in main.c) ------------------------------------------ */
void ui_start_update_mode(void)
{
    s_update_mode = true;
    app_ui_start();
}

void app_ui_start(void)
{
    if (s_mtx) {
        return;
    }
    s_mtx = xSemaphoreCreateRecursiveMutex();
    s_banner_q = xQueueCreate(1, sizeof(alm_banner_t));
    s_jump_q = xQueueCreate(4, sizeof(int));
    s_page_q = xQueueCreate(4, sizeof(int));
    if (!s_mtx || !s_banner_q || !s_jump_q || !s_page_q ||
        xTaskCreatePinnedToCore(ui_task, "ui", UI_TASK_STACK, NULL, UI_TASK_PRIO, NULL, UI_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "UI task start failed");
    }
}
