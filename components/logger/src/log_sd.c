/*
 * log_sd.c - SD writer task, PSRAM ring allocation and boot refill. TARGET ONLY.
 *
 * UNCOMPILED: written against the ESP-IDF 5.5 FATFS/VFS API while the root
 * build was restricted. Not listed in host_sources.cmake.
 */
#include "log_sd.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "log_sd";

#define KIND_RAW      LOG_FILE_COUNT          /* batch index of n2k.candump */
#define KIND_COUNT    (LOG_FILE_COUNT + 1)
#define DAY_UNKNOWN   INT32_MIN
#define MAX_DAYS      16

typedef struct {
    char  *buf[2];
    size_t len[2];
    size_t cap;
    int    active;
} batch_t;

static struct {
    log_sd_cfg_t     cfg;
    log_sd_status_t  st;
    batch_t          batch[KIND_COUNT];
    SemaphoreHandle_t mx;
    TaskHandle_t     task;
    volatile bool    stop;
    int32_t          cur_day;
    uint64_t         last_fsync_us;
    uint64_t         last_cleanup_us;
} g;

/* ---- helpers -------------------------------------------------------------- */

static int32_t day_of(int64_t utc_ms)
{
    return utc_ms > 0 ? (int32_t)(utc_ms / 86400000) : DAY_UNKNOWN;
}

static void day_dir_name(int32_t day, char out[12])
{
    if (day == DAY_UNKNOWN || !log_day_name((int64_t)day * 86400000 + 1, out)) {
        strcpy(out, "no-utc");
    }
}

static const char *kind_file(int kind)
{
    return kind == KIND_RAW ? "n2k.candump" : log_file_name((log_file_t)kind);
}

static void ensure_dir(const char *path)
{
    if (mkdir(path, 0775) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir %s failed: %d", path, errno);
    }
}

/* ---- posting (any task) ------------------------------------------------------- */

static esp_err_t post(int kind, int64_t utc_ms, const char *data, size_t len)
{
    if (!g.mx || !data || len == 0 || len > 0xFFFF) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = ESP_OK;
    bool early = false;
    int32_t day = day_of(utc_ms);
    xSemaphoreTake(g.mx, portMAX_DELAY);
    batch_t *b = &g.batch[kind];
    size_t need = sizeof(uint32_t) + sizeof(int32_t) + len;
    if (b->len[b->active] + need > b->cap) {
        g.st.lines_dropped++;
        if (kind == KIND_RAW) {
            g.st.raw_dropped++;
        }
        ret = ESP_ERR_NO_MEM;
        early = true;
    } else {
        char *p = b->buf[b->active] + b->len[b->active];
        uint32_t l32 = (uint32_t)len;
        memcpy(p, &l32, 4);
        memcpy(p + 4, &day, 4);
        memcpy(p + 8, data, len);
        b->len[b->active] += need;
        early = (kind == KIND_RAW && b->len[b->active] > b->cap / 2);
    }
    xSemaphoreGive(g.mx);
    if (early && g.task) {
        xTaskNotifyGive(g.task);
    }
    return ret;
}

esp_err_t log_sd_post(log_file_t f, int64_t utc_ms, const char *line, size_t len)
{
    if (f < 0 || f >= LOG_FILE_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    return post((int)f, utc_ms, line, len);
}

esp_err_t log_sd_post_can(const log_can_frame_t *fr, int64_t utc_ms)
{
    if (!g.st.raw_active) {
        return ESP_OK;
    }
    char line[LOG_CANDUMP_LINE_MAX];
    size_t n = log_candump_format(fr, "can0", line, sizeof line);
    return n ? post(KIND_RAW, utc_ms, line, n) : ESP_ERR_INVALID_ARG;
}

esp_err_t log_sd_raw_capture(bool on)
{
    if (!g.mx) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(g.mx, portMAX_DELAY);
    if (on && !g.st.raw_active) {
        g.st.raw_bytes = 0;
        g.st.raw_stopped_by_limit = false;
    }
    g.st.raw_active = on;
    xSemaphoreGive(g.mx);
    return ESP_OK;
}

void log_sd_flush_now(void)
{
    g.last_fsync_us = 0;        /* forces an fsync with the next batch */
    if (g.task) {
        xTaskNotifyGive(g.task);
    }
}

void log_sd_get_status(log_sd_status_t *out)
{
    if (!out) {
        return;
    }
    if (g.mx) {
        xSemaphoreTake(g.mx, portMAX_DELAY);
        *out = g.st;
        xSemaphoreGive(g.mx);
    } else {
        memset(out, 0, sizeof *out);
    }
}

/* ---- writer ---------------------------------------------------------------------- */

/** Append all records in buf to the daily files of `kind`. */
static void write_records(int kind, const char *buf, size_t len, bool sync)
{
    FILE *fp = NULL;
    int32_t open_day = 0;
    size_t pos = 0;
    uint64_t wrote = 0;
    while (pos + 8 <= len) {
        uint32_t l32;
        int32_t day;
        memcpy(&l32, buf + pos, 4);
        memcpy(&day, buf + pos + 4, 4);
        const char *data = buf + pos + 8;
        pos += 8 + l32;
        if (pos > len) {
            break;
        }
        if (fp && day != open_day) {
            if (sync) {
                fflush(fp);
                fsync(fileno(fp));
            }
            fclose(fp);
            fp = NULL;
        }
        if (!fp) {
            char dn[12], dir[96], path[128];
            day_dir_name(day, dn);
            snprintf(dir, sizeof dir, "%s/log", g.cfg.mount);
            ensure_dir(dir);
            snprintf(dir, sizeof dir, "%s/log/%s", g.cfg.mount, dn);
            ensure_dir(dir);
            snprintf(path, sizeof path, "%s/%s", dir, kind_file(kind));
            fp = fopen(path, "ab");
            if (!fp) {
                g.st.write_errors++;
                ESP_LOGW(TAG, "open %s failed: %d", path, errno);
                continue;
            }
            open_day = day;
            if (kind != KIND_RAW && ftell(fp) == 0) {
                static char hdr[800];   /* writer task only; off its 4 KB stack (T41: 650 B were left) */
                size_t hn = log_csv_header((log_file_t)kind, hdr, sizeof hdr);
                if (hn && fwrite(hdr, 1, hn, fp) != hn) {
                    g.st.write_errors++;
                }
            }
            g.cur_day = day;
        }
        if (fwrite(data, 1, l32, fp) != l32) {
            g.st.write_errors++;
        } else {
            wrote += l32;
        }
    }
    if (fp) {
        if (fflush(fp) != 0) {
            g.st.write_errors++;
        }
        if (sync) {
            fsync(fileno(fp));
        }
        fclose(fp);                 /* close between batches: FAT directory entry is updated */
    }
    if (kind == KIND_RAW && wrote) {
        xSemaphoreTake(g.mx, portMAX_DELAY);
        g.st.raw_bytes += wrote;
        if (g.st.raw_bytes >= g.cfg.raw_limit_bytes) {
            g.st.raw_active = false;
            g.st.raw_stopped_by_limit = true;
            ESP_LOGW(TAG, "raw capture stopped at %llu bytes", (unsigned long long)g.st.raw_bytes);
        }
        xSemaphoreGive(g.mx);
    }
}

static void flush_all(bool sync)
{
    for (int k = 0; k < KIND_COUNT; k++) {
        batch_t *b = &g.batch[k];
        int idx = -1;
        xSemaphoreTake(g.mx, portMAX_DELAY);
        if (b->len[b->active] > 0) {
            idx = b->active;
            b->active ^= 1;
            b->len[b->active] = 0;
        }
        xSemaphoreGive(g.mx);
        if (idx >= 0) {
            write_records(k, b->buf[idx], b->len[idx], sync);
            b->len[idx] = 0;
        }
    }
}

static int cmp_name(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

/* Up to MAX_DAYS day directories, sorted. With more on the card: the newest ones
 * (refill) or the oldest ones (cleanup), whatever order readdir returns them in. */
static size_t list_days(const char *mount, char names[MAX_DAYS][11], bool newest)
{
    char dir[96];
    snprintf(dir, sizeof dir, "%s/log", mount);
    DIR *d = opendir(dir);
    if (!d) {
        return 0;
    }
    size_t n = 0;
    struct dirent *e;
    int64_t t;
    while ((e = readdir(d)) != NULL) {
        if (strlen(e->d_name) != 10 || !log_day_parse(e->d_name, 10, &t)) {
            continue;
        }
        if (n < MAX_DAYS) {
            strcpy(names[n++], e->d_name);
            continue;
        }
        size_t out = 0;                     /* the one furthest from what is wanted */
        for (size_t i = 1; i < n; i++) {
            if ((strcmp(names[i], names[out]) < 0) == newest) {
                out = i;
            }
        }
        if ((strcmp(e->d_name, names[out]) > 0) == newest) {
            strcpy(names[out], e->d_name);
        }
    }
    closedir(d);
    qsort(names, n, 11, cmp_name);
    return n;
}

static void delete_day(const char *day)
{
    char dir[96], path[96 + 1 + 256];   /* dir + '/' + longest FAT LFN */
    snprintf(dir, sizeof dir, "%s/log/%s", g.cfg.mount, day);
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] != '.') {
                int w = snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
                if (w > 0 && (size_t)w < sizeof path) {   /* never unlink a truncated path */
                    unlink(path);
                }
            }
        }
        closedir(d);
    }
    rmdir(dir);
    g.st.days_deleted++;
    ESP_LOGW(TAG, "low space: deleted %s", dir);
}

/** Delete oldest day directories until free space >= min_free_pct (never the newest day). */
static void cleanup_space(void)
{
    for (int i = 0; i < MAX_DAYS; i++) {
        uint64_t total = 0, free_b = 0;
        if (esp_vfs_fat_info(g.cfg.mount, &total, &free_b) != ESP_OK || total == 0) {
            return;
        }
        g.st.total_bytes = total;
        g.st.free_bytes = free_b;
        if (free_b * 100u >= total * g.cfg.min_free_pct) {
            return;
        }
        char names[MAX_DAYS][11];
        size_t n = list_days(g.cfg.mount, names, false);
        if (n < 2) {
            return;                 /* keep today's directory */
        }
        delete_day(names[0]);
    }
}

static void writer_task(void *arg)
{
    (void)arg;
    TickType_t period = pdMS_TO_TICKS(g.cfg.batch_ms);
    while (!g.stop) {
        ulTaskNotifyTake(pdTRUE, period);
        uint64_t now = (uint64_t)esp_timer_get_time();
        bool sync = (now - g.last_fsync_us) >= (uint64_t)g.cfg.fsync_ms * 1000u;
        flush_all(sync);
        uint32_t took_ms = (uint32_t)(((uint64_t)esp_timer_get_time() - now) / 1000u);
        if (took_ms > g.st.flush_max_ms) {
            g.st.flush_max_ms = took_ms;
        }
        if (sync) {
            g.last_fsync_us = now;
        }
        if (now - g.last_cleanup_us >= 60ull * 1000000ull) {
            g.last_cleanup_us = now;
            cleanup_space();
        }
    }
    flush_all(true);
    g.task = NULL;
    vTaskDelete(NULL);
}

esp_err_t log_sd_start(const log_sd_cfg_t *cfg)
{
    if (g.mx) {
        return ESP_ERR_INVALID_STATE;
    }
    log_sd_cfg_t def = LOG_SD_CFG_DEFAULT();
    g.cfg = cfg ? *cfg : def;
    memset(&g.st, 0, sizeof g.st);
    g.stop = false;
    for (int k = 0; k < KIND_COUNT; k++) {
        batch_t *b = &g.batch[k];
        /* climate.csv: at most 8 short rows every 5 min. */
        b->cap = (k == KIND_RAW) ? g.cfg.raw_batch_bytes
                 : (k == LOG_FILE_CLIMATE) ? 2048 : g.cfg.batch_bytes;
        b->active = 0;
        b->len[0] = b->len[1] = 0;
        /* PSRAM: 2 x (4 x 8 KB + 32 KB) = 128 KB would exhaust internal RAM; with a card
         * inserted the BLE controller then crashed at init (seen on the board). The data
         * goes through fwrite -> FATFS -> sdspi; spi_master copies non-DMA-capable
         * buffers into an internal bounce buffer itself, so PSRAM is safe here. */
        b->buf[0] = heap_caps_malloc(b->cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        b->buf[1] = heap_caps_malloc(b->cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!b->buf[0] || !b->buf[1]) {
            return ESP_ERR_NO_MEM;
        }
    }
    g.mx = xSemaphoreCreateMutex();
    if (!g.mx) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(writer_task, "logger", 4096, NULL, g.cfg.task_prio, &g.task,
                                g.cfg.task_core) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    g.st.running = true;
    return ESP_OK;
}

void log_sd_stop(void)
{
    g.stop = true;
    if (g.task) {
        xTaskNotifyGive(g.task);
        while (g.task) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    g.st.running = false;
}

/* ---- PSRAM rings ----------------------------------------------------------------- */

log_rings_t *log_rings_create_psram(const log_rings_cfg_t *cfg)
{
    size_t bytes = log_rings_size(cfg);
    log_rings_t *r = heap_caps_calloc(1, sizeof *r, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    void *mem = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!r || !mem || log_rings_init(r, cfg, mem, bytes) != ND_OK) {
        ESP_LOGE(TAG, "ring allocation of %u bytes in PSRAM failed", (unsigned)bytes);
        heap_caps_free(r);
        heap_caps_free(mem);
        return NULL;
    }
    ESP_LOGI(TAG, "history rings: %u bytes in PSRAM", (unsigned)bytes);
    return r;
}

/* ---- boot refill ----------------------------------------------------------------- */

typedef struct {
    const char *mount;
    const char *file;
    char        days[MAX_DAYS][11];
    size_t      ndays, next_day;
    FILE       *fp;
    int64_t     recent_from_ms;     /* days starting before this are thinned */
    unsigned    stride, counter;
    bool        thin;
} refill_src_t;

static bool refill_next(void *ctx, char *buf, size_t cap)
{
    refill_src_t *s = ctx;
    for (;;) {
        if (!s->fp) {
            if (s->next_day >= s->ndays) {
                return false;
            }
            const char *day = s->days[s->next_day++];
            char path[128];
            snprintf(path, sizeof path, "%s/log/%s/%s", s->mount, day, s->file);
            s->fp = fopen(path, "r");
            int64_t dms = 0;
            log_day_parse(day, 10, &dms);
            s->thin = s->stride > 1 && dms < s->recent_from_ms;
            s->counter = 0;
            if (!s->fp) {
                continue;
            }
        }
        if (!fgets(buf, (int)cap, s->fp)) {
            fclose(s->fp);
            s->fp = NULL;
            continue;
        }
        size_t n = strlen(buf);
        if (n == 0 || buf[n - 1] != '\n') {
            if (feof(s->fp)) {              /* unterminated tail (power cut): drop */
                fclose(s->fp);
                s->fp = NULL;
            } else {                        /* longer than the buffer: skip the rest of it */
                int c;
                while ((c = fgetc(s->fp)) != '\n' && c != EOF) {
                }
            }
            continue;
        }
        buf[n - 1] = '\0';
        if (s->thin && (s->counter++ % s->stride) != 0) {
            continue;
        }
        return true;
    }
}

esp_err_t log_sd_refill(log_rings_t *r, const char *mount, int64_t t_now_utc_ms,
                        unsigned old_day_stride, log_refill_stats_t *stats)
{
    static const log_file_t kinds[LOG_FILE_SAMPLED_COUNT] = { LOG_FILE_NAV, LOG_FILE_WIND, LOG_FILE_ENERGY };
    char names[MAX_DAYS][11];
    size_t n = list_days(mount, names, true);
    size_t first = n > 8 ? n - 8 : 0;           /* 7 days + today */
    refill_src_t src[LOG_FILE_SAMPLED_COUNT];
    log_line_src_t ls[LOG_FILE_SAMPLED_COUNT];
    for (int i = 0; i < LOG_FILE_SAMPLED_COUNT; i++) {
        memset(&src[i], 0, sizeof src[i]);
        src[i].mount = mount;
        src[i].file = log_file_name(kinds[i]);
        src[i].ndays = n - first;
        for (size_t d = first; d < n; d++) {
            strcpy(src[i].days[d - first], names[d]);
        }
        src[i].stride = old_day_stride ? old_day_stride : 1;
        src[i].recent_from_ms = (t_now_utc_ms / 86400000 - 1) * 86400000;
        ls[i].next = refill_next;
        ls[i].ctx = &src[i];
    }
    nd_err_t e = log_refill(r, ls, t_now_utc_ms, stats);
    for (int i = 0; i < LOG_FILE_SAMPLED_COUNT; i++) {
        if (src[i].fp) {
            fclose(src[i].fp);
        }
    }
    return e == ND_OK ? ESP_OK : ESP_FAIL;
}

esp_err_t log_sd_refill_climate(const char *mount, int64_t t_now_utc_ms, log_climate_fn fn, void *ctx,
                                log_refill_stats_t *stats)
{
    if (!mount || !fn || !stats) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(stats, 0, sizeof *stats);
    char names[MAX_DAYS][11];
    size_t n = list_days(mount, names, true);
    size_t first = n > 8 ? n - 8 : 0;           /* 7 days + today */
    refill_src_t src;
    memset(&src, 0, sizeof src);
    src.mount = mount;
    src.file = log_file_name(LOG_FILE_CLIMATE);
    src.ndays = n - first;
    src.stride = 1;
    for (size_t d = first; d < n; d++) {
        strcpy(src.days[d - first], names[d]);
    }
    log_line_src_t ls = { refill_next, &src };
    log_refill_climate(&ls, t_now_utc_ms - 7LL * 86400000, t_now_utc_ms, fn, ctx, stats);
    if (src.fp) {
        fclose(src.fp);
    }
    return ESP_OK;
}
