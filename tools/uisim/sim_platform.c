/* Fakes of ESP-IDF, FreeRTOS, the board and the RGB panel. Single thread, fake time. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "brd.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nd_port.h"
#include "sim.h"

int sim_verbose;
int64_t sim_us;

/* ---- newlib functions (sim_compat.h) ---------------------------------------------- */
size_t sim_strlcpy(char *dst, const char *src, size_t cap)
{
    size_t n = strlen(src);
    if (cap) {
        size_t c = n < cap - 1 ? n : cap - 1;
        memcpy(dst, src, c);
        dst[c] = 0;
    }
    return n;
}

int sim_setenv(const char *name, const char *value, int overwrite)
{
    (void)name; (void)value; (void)overwrite;     /* the zone is fixed below */
    return 0;
}

struct tm *sim_gmtime_r(const time_t *t, struct tm *out)
{
    __time64_t v = *t;
    struct tm *p = _gmtime64(&v);
    if (!p) {
        memset(out, 0, sizeof *out);
        return NULL;
    }
    *out = *p;
    return out;
}

/* last Sunday of March/October at 01:00 UTC (EU summer time) */
static time_t last_sunday_1utc(int year, int month)
{
    struct tm m = { .tm_year = year, .tm_mon = month, .tm_mday = 31, .tm_hour = 1 };
    time_t t = (time_t)_mkgmtime64(&m);
    struct tm g;
    sim_gmtime_r(&t, &g);
    return t - g.tm_wday * 86400;
}

struct tm *sim_localtime_r(const time_t *t, struct tm *out)
{
    struct tm g;
    if (!sim_gmtime_r(t, &g)) {
        return sim_gmtime_r(t, out);
    }
    const bool dst = *t >= last_sunday_1utc(g.tm_year, 2) && *t < last_sunday_1utc(g.tm_year, 9);
    const time_t loc = *t + (dst ? 3 : 2) * 3600;
    sim_gmtime_r(&loc, out);
    out->tm_isdst = dst;
    return out;
}

#undef strftime
size_t sim_strftime(char *s, size_t n, const char *fmt, const struct tm *tm)
{
    char f[64];
    const char *z = strstr(fmt, "%Z");
    if (z) {
        snprintf(f, sizeof f, "%.*s%s%s", (int)(z - fmt), fmt, tm->tm_isdst ? "EEST" : "EET", z + 2);
        fmt = f;
    }
    return strftime(s, n, fmt, tm);
}

/* ---- Clock, nd_port ---------------------------------------------------------------- */
struct nd_mutex { int unused; };
nd_mutex_t *nd_mutex_create(void) { return calloc(1, sizeof(struct nd_mutex)); }
void nd_mutex_lock(nd_mutex_t *m) { (void)m; }
void nd_mutex_unlock(nd_mutex_t *m) { (void)m; }
nd_time_ms_t nd_now_ms(void) { return (nd_time_ms_t)(sim_us / 1000); }
int64_t esp_timer_get_time(void) { return sim_us; }

struct sim_timer {
    esp_timer_create_args_t a;
    uint64_t period;
    int64_t next;
    bool active;
};
static struct sim_timer s_timers[8];
static int s_ntimers;

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    if (s_ntimers >= 8) {
        return ESP_ERR_NO_MEM;
    }
    s_timers[s_ntimers].a = *args;
    *out = &s_timers[s_ntimers++];
    return ESP_OK;
}
esp_err_t esp_timer_start_periodic(esp_timer_handle_t t, uint64_t period_us)
{
    t->period = period_us;
    t->next = sim_us + (int64_t)period_us;
    t->active = true;
    return ESP_OK;
}
esp_err_t esp_timer_stop(esp_timer_handle_t t) { t->active = false; return ESP_OK; }
bool esp_timer_is_active(esp_timer_handle_t t) { return t->active; }

void sim_advance_ms(uint32_t ms)
{
    sim_us += (int64_t)ms * 1000;
    for (int i = 0; i < s_ntimers; i++) {
        struct sim_timer *t = &s_timers[i];
        while (t->active && t->next <= sim_us) {
            t->next += (int64_t)t->period;
            t->a.callback(t->a.arg);
        }
    }
}

/* ---- Heap: fixed, plausible "free" figures (About page) ----------------------------- */
void *heap_caps_malloc(size_t n, uint32_t caps) { (void)caps; return malloc(n); }
void *heap_caps_calloc(size_t n, size_t size, uint32_t caps) { (void)caps; return calloc(n, size); }
void *heap_caps_realloc(void *p, size_t n, uint32_t caps) { (void)caps; return realloc(p, n); }
void heap_caps_free(void *p) { free(p); }
size_t heap_caps_get_free_size(uint32_t c) { return (c & MALLOC_CAP_INTERNAL) ? 96 * 1024 : 4096 * 1024; }
size_t heap_caps_get_total_size(uint32_t c) { return (c & MALLOC_CAP_INTERNAL) ? 320 * 1024 : 8192 * 1024; }
size_t heap_caps_get_largest_free_block(uint32_t c) { return heap_caps_get_free_size(c) / 2; }
size_t heap_caps_get_minimum_free_size(uint32_t c) { return heap_caps_get_free_size(c); }

const char *esp_get_idf_version(void) { return "v5.5.4 (uisim)"; }
const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t d = { .version = UISIM_VERSION, .project_name = "nav_display",
                                      .date = "uisim", .time = "PC", .idf_ver = "v5.5.4" };
    return &d;
}

/* ---- Tasks and queues: only the UI task exists; it runs on the main thread ------------ */
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, uint32_t stack, void *arg,
                                   UBaseType_t prio, TaskHandle_t *out, int core)
{
    (void)name; (void)stack; (void)prio; (void)out; (void)core;
    fn(arg);
    return pdPASS;
}
void vTaskDelete(TaskHandle_t h)
{
    (void)h;
    fprintf(stderr, "uisim: the UI task gave up (see messages above)\n");
    exit(1);
}
/* vTaskDelay is in sim_main.c: it drives the script. */

struct sim_queue {
    unsigned len, item, head, count;
    unsigned char data[];
};
QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t item)
{
    struct sim_queue *q = calloc(1, sizeof *q + (size_t)len * item);
    q->len = len;
    q->item = item;
    return q;
}
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t t)
{
    (void)t;
    if (q->count == q->len) {
        return pdFALSE;
    }
    memcpy(q->data + (size_t)((q->head + q->count++) % q->len) * q->item, item, q->item);
    return pdTRUE;
}
BaseType_t xQueueOverwrite(QueueHandle_t q, const void *item)
{
    q->head = q->count = 0;
    return xQueueSend(q, item, 0);
}
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t t)
{
    (void)t;
    if (!q->count) {
        return pdFALSE;
    }
    memcpy(item, q->data + (size_t)q->head * q->item, q->item);
    q->head = (q->head + 1) % q->len;
    q->count--;
    return pdTRUE;
}

/* ---- Panel: two framebuffers in RAM; "showing" one is remembering its address ----------- */
struct sim_panel { uintptr_t words[128]; };   /* ui_core.c searches the driver struct and finds nothing */
static struct sim_panel s_panel;
static uint16_t s_fb[2][1024 * 600];
static const uint8_t *s_front;

esp_lcd_panel_handle_t brd_lcd_panel(void) { return &s_panel; }
esp_err_t esp_lcd_rgb_panel_get_frame_buffer(esp_lcd_panel_handle_t p, uint32_t n, void **fb0, ...)
{
    (void)p; (void)n;
    va_list ap;
    va_start(ap, fb0);
    void **fb1 = va_arg(ap, void **);
    va_end(ap);
    *fb0 = s_fb[0];
    *fb1 = s_fb[1];
    return ESP_OK;
}
esp_err_t esp_lcd_rgb_panel_register_event_callbacks(esp_lcd_panel_handle_t p,
                                                     const esp_lcd_rgb_panel_event_callbacks_t *cbs, void *ctx)
{
    (void)p; (void)cbs; (void)ctx;
    return ESP_OK;
}
esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t p, int x0, int y0, int x1, int y1, const void *px)
{
    (void)p; (void)x0; (void)y0; (void)x1; (void)y1;
    s_front = px;
    return ESP_OK;
}
const uint8_t *sim_front_buffer(void) { return s_front; }

/* ---- Board ----------------------------------------------------------------------------- */
static bool s_down;
static uint16_t s_x, s_y;
void sim_touch(bool down, int x, int y)
{
    s_down = down;
    s_x = (uint16_t)x;
    s_y = (uint16_t)y;
}
bool brd_touch_get(uint16_t *x, uint16_t *y)
{
    if (s_down) {
        *x = s_x;
        *y = s_y;
    }
    return s_down;
}
static uint8_t s_backlight = 80;
esp_err_t brd_backlight_set(uint8_t pct) { s_backlight = pct; return ESP_OK; }
uint8_t brd_backlight_get(void) { return s_backlight; }
bool brd_sd_is_mounted(void) { return true; }
uint64_t brd_sd_capacity_bytes(void) { return 32000000000ull; }
