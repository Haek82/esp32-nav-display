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
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "app.h"
#include "brd.h"
#include "nd_port.h"
#include "ui_priv.h"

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

static lv_display_t *s_disp;
static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_swap_sem;
static StaticSemaphore_t s_swap_sem_buf;
static volatile uint32_t s_frame_cnt, s_vsync_cnt;
static volatile int64_t s_wait_us;            /* time the UI task spent waiting for a swap */
static volatile uint32_t s_swaps;

/* requests raised by widgets (inside lv_timer_handler, ui_lock held), served by the task loop */
static volatile bool s_req_ack;
static volatile int  s_req_theme = -1;
static volatile bool s_force_tick;
static volatile bool s_boost;                 /* High-alarm backlight boost, cached from the tick */

static bd_snapshot_t s_snap;
static alm_info_t s_alist[ALM_MAX_ACTIVE];
static ui_tick_t s_tick;

static volatile bool s_tpressed;
static volatile uint16_t s_tx, s_ty;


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

static IRAM_ATTR bool on_vsync(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *e, void *ctx)
{
    (void)panel; (void)e; (void)ctx;
    s_vsync_cnt++;
    return false;
}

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
    default:              return -1;
    }
}

static void gather(ui_tick_t *t, nd_time_ms_t now)
{
    bd_snapshot(&s_snap);               /* one snapshot per tick, no other lock held */
    t->snap = &s_snap;
    t->now = now;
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
    ui_frame_create();
    ui_fmt_tick(0);
    ui_pages_init(ui_frame_content());
    ui_unlock();
    s_ready = true;
    ESP_LOGI(TAG, "UI up: LVGL %d.%d.%d, direct mode, 2 framebuffers, theme %s, page %d",
             LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH, ui_theme_name(theme), ui_page_current());

    nd_time_ms_t t_start = nd_now_ms(), t_touch = 0, t_tick = 0;
    bool measured = false;
    s_force_tick = true;

    for (;;) {
        nd_time_ms_t now = nd_now_ms();

        if (now - t_touch >= TOUCH_POLL_MS) {
            t_touch = now;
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

        bool tick_due = s_force_tick || (now - t_tick >= UI_TICK_MS);
        if (tick_due) {
            s_force_tick = false;
            t_tick = now;
            gather(&s_tick, now);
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
        }
        if (tick_due) {
            ui_fmt_tick(s_tick.utc);
            ui_frame_update(&s_tick);
            ui_pages_tick(&s_tick);
        }
        uint32_t wait = lv_timer_handler();
        ui_unlock();

        if (s_req_ack) {                  /* outside ui_lock: alarm lock only */
            s_req_ack = false;
            app_lock();
            alm_ack_banner(now);
            app_unlock();
            s_force_tick = true;
        }

        if (!measured && now - t_start >= 4000) {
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
