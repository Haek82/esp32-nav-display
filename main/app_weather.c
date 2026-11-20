/* Weather fetch service (wave 6, W4, W6a). See app_weather.h and docs/ARCHITECTURE.md section 8.
 *
 * Files: /sdcard/weather/YYYY-MM-DD/{forecast,waves,obs,rss,warn-..,meta}-HHMM... (components/weather/include/wx_plan.h).
 * Every response is written as <name>.part and parsed while it streams in; only HTTP 200 + wx_parser_finish OK
 * is fsynced and renamed to the final name. Nothing here writes flash (NVS): the task stack and the netsta worker
 * stack are in PSRAM, which is only safe for tasks that never write flash (SD card writes are fine). */
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "app.h"
#include "app_weather.h"
#include "bd.h"
#include "brd.h"
#include "netsta.h"
#include "set.h"
#include "wx_plan.h"

static const char *TAG = "weather";

#define WX_ROOT          BRD_SD_MOUNT_POINT "/weather"
#define TASK_STACK       8192          /* PSRAM; the high-water mark is logged after each fetch */
#define TASK_PRIO        2
#define TASK_CORE        0
#define STARTUP_DELAY_S  30            /* first fetch no earlier than this after boot */
#define FRESH_SKIP_S     (15 * 60)     /* a restored fetch younger than this replaces the start-up fetch */
#define SESSION_MS       120000
#define PATH_LEN         96
#define MIN_UTC_S        1700000000u   /* 2023-11: anything below is "clock not set" */

/* ---- State ------------------------------------------------------------------------------------ */
typedef struct {
    uint32_t t0;                         /* UTC second the fetch started (names, meta) */
    char     day[11];
    unsigned hhmm;
    double   lat, lon;
    char     url_fc[WX_URL_MAX];
    char     url_wv[WX_URL_MAX];
    char     url_obs[WX_URL_MAX];
    float    radius_nm;                  /* station radius of this fetch */
    /* request now running */
    wx_file_t kind;
    unsigned warn_idx;
    FILE    *fp;
    char     part_path[PATH_LEN];
    char     final_path[PATH_LEN];
    int      wr_err;
    int64_t  req_t0_us;                  /* start of the request (log only) */
    wx_status_t pst;                     /* first parser error of this request */
    /* results */
    bool     fc_ok, wv_ok, rss_ok, obs_ok;
    wx_series_t fc, wv;
    wx_obs_t obs;
    wx_rss_t rss;
    uint8_t  n_caps_ok, n_caps_failed, n_rel, n_files;
    wx_cap_t warn[AW_MAX_WARN];
    char     err_fc[64];                 /* why the forecast failed */
    char     err_first[64];              /* first failure of anything */
    char     note[64];                   /* failures of the optional parts */
    uint8_t  n_req, n_req_ok;
} fetch_t;

static SemaphoreHandle_t s_mtx;                         /* leaf lock of s_snap */
static EXT_RAM_BSS_ATTR aw_snapshot_t s_snap;
static EXT_RAM_BSS_ATTR fetch_t       s_f;
static EXT_RAM_BSS_ATTR wx_cap_t      s_sel[AW_MAX_WARN];       /* scratch of wx_warn_select (task only) */
static EXT_RAM_BSS_ATTR wx_parser_t   s_parser;         /* one parse at a time: the task or the netsta worker */
static EXT_RAM_BSS_ATTR uint8_t       s_rd[1024];
static TaskHandle_t       s_task;
static volatile bool      s_manual;
static aw_state_t         s_last_result = AW_IDLE;      /* task only */
static int32_t            s_ret_day = -1;
static bool               s_restored, s_first_pending = true;

/* ---- Small helpers ---------------------------------------------------------------------------- */
#if AW_TESTHOOKS
static volatile bool s_inj;
static volatile bool s_offline;
static double        s_inj_lat, s_inj_lon;
static uint32_t      s_inj_utc;
static int64_t       s_inj_t0_us;

void app_weather_test_inject(double lat, double lon, uint32_t utc)
{
    s_inj_lat = lat;
    s_inj_lon = lon;
    s_inj_utc = utc;
    s_inj_t0_us = esp_timer_get_time();
    s_inj = utc >= MIN_UTC_S;
}

int64_t app_weather_test_utc_ms(void)
{
    return s_inj ? (int64_t)s_inj_utc * 1000 + (esp_timer_get_time() - s_inj_t0_us) / 1000 : 0;
}

void app_weather_test_offline(bool on) { s_offline = on; }
#endif

static uint32_t utc_s(void)
{
#if AW_TESTHOOKS
    if (s_inj) {
        return s_inj_utc + (uint32_t)((esp_timer_get_time() - s_inj_t0_us) / 1000000);
    }
#endif
    int64_t u = app_utc_now(nd_now_ms());
    return u >= (int64_t)MIN_UTC_S * 1000 ? (uint32_t)(u / 1000) : 0;
}

static void lock(void) { xSemaphoreTake(s_mtx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mtx); }

/* dst = a + ": " + b, always terminated, never truncated mid-way into a warning */
static void txt2(char *dst, size_t cap, const char *a, const char *b)
{
    size_t n = 0;
    for (const char *p = a; *p && n + 1 < cap; p++) {
        dst[n++] = *p;
    }
    if (b && *b) {
        for (const char *p = ": "; *p && n + 1 < cap; p++) {
            dst[n++] = *p;
        }
        for (const char *p = b; *p && n + 1 < cap; p++) {
            dst[n++] = *p;
        }
    }
    dst[n] = 0;
}

static void set_state(aw_state_t st)
{
    lock();
    s_snap.state = st;
    unlock();
}

static bool position(double *lat, double *lon)
{
#if AW_TESTHOOKS
    if (s_inj) {
        *lat = s_inj_lat;
        *lon = s_inj_lon;
        return true;
    }
#endif
    nd_value_t a, b;
    nd_time_ms_t now = nd_now_ms();
    if (!bd_get(ND_F_BEST_LAT, &a) || !bd_get(ND_F_BEST_LON, &b) || !bd_is_fresh(&a, ND_F_BEST_LAT, now) ||
        !bd_is_fresh(&b, ND_F_BEST_LON, now) || !isfinite(a.v) || !isfinite(b.v) || fabs(a.v) > 90.0 ||
        fabs(b.v) > 180.0) {
        return false;
    }
    *lat = a.v;
    *lon = b.v;
    return true;
}

static wx_kind_t parser_kind(wx_file_t k)
{
    switch (k) {
    case WXF_FORECAST: return WX_KIND_FORECAST;
    case WXF_WAVES:    return WX_KIND_WAVES;
    case WXF_RSS:      return WX_KIND_RSS;
    case WXF_OBS:      return WX_KIND_OBS;
    default:           return WX_KIND_CAP;
    }
}

static const char *kind_name(wx_file_t k)
{
    switch (k) {
    case WXF_FORECAST: return "forecast";
    case WXF_WAVES:    return "waves";
    case WXF_OBS:      return "observations";
    case WXF_RSS:      return "warning list";
    default:           return "warning";
    }
}

/* Replace dst by src; FAT cannot rename over an existing file, so the old one goes first. The new content is
 * complete and synced by then; the window without any file is two directory operations. */
static bool replace_file(const char *src, const char *dst)
{
    struct stat st;
    if (stat(dst, &st) == 0) {
        unlink(dst);
    }
    return rename(src, dst) == 0;
}

static void close_part(fetch_t *f, bool sync)
{
    if (f->fp) {
        fflush(f->fp);
        if (sync) {
            fsync(fileno(f->fp));
        }
        fclose(f->fp);
        f->fp = NULL;
    }
}

/* ---- Fetch session callbacks (run in the netsta worker task) ------------------------------------- */
static bool begin_request(fetch_t *f, wx_file_t kind, unsigned warn_idx)
{
    char name[40], pname[44];
    f->kind = kind;
    f->warn_idx = warn_idx;
    f->req_t0_us = esp_timer_get_time();
    f->wr_err = 0;
    f->pst = WX_OK;
    if (wx_file_name(kind, f->hhmm, warn_idx, false, name, sizeof name) < 0 ||
        wx_file_name(kind, f->hhmm, warn_idx, true, pname, sizeof pname) < 0 ||
        wx_path(WX_ROOT, f->day, name, f->final_path, sizeof f->final_path) < 0 ||
        wx_path(WX_ROOT, f->day, pname, f->part_path, sizeof f->part_path) < 0) {
        return false;
    }
    wx_parser_init(&s_parser, parser_kind(kind), f->lat, f->lon);
    if (kind == WXF_OBS) {
        wx_parser_set_radius_nm(&s_parser, f->radius_nm);
    }
    f->fp = fopen(f->part_path, "wb");
    if (!f->fp) {
        f->wr_err = errno ? errno : EIO;
        ESP_LOGW(TAG, "cannot create %s: errno %d", f->part_path, f->wr_err);
    }
    return true;
}

static int sink_cb(const uint8_t *d, size_t n, void *ctx)
{
    fetch_t *f = ctx;
    if (f->wr_err) {
        return -1;
    }
    if (f->fp && fwrite(d, 1, n, f->fp) != n) {
        f->wr_err = errno ? errno : EIO;
        return -1;
    }
    if (f->pst == WX_OK) {
        wx_status_t st = wx_parser_feed(&s_parser, d, n);
        if (st != WX_OK) {
            f->pst = st;
            if (st != WX_ERR_EXCEPTION) {
                return -1;          /* garbage: stop downloading */
            }
        }
    }
    return 0;
}

static bool sess_next(void *ctx, unsigned idx, wsta_req_t *rq)
{
    fetch_t *f = ctx;
    rq->sink = sink_cb;
    rq->ctx = f;
    rq->error_body = true;
    if (idx == 0) {
        rq->url = f->url_fc;
        return begin_request(f, WXF_FORECAST, 0);
    }
    if (idx == 1) {
        rq->url = f->url_wv;
        return begin_request(f, WXF_WAVES, 0);
    }
    if (idx == 2) {
        rq->url = f->url_obs;
        return begin_request(f, WXF_OBS, 0);
    }
    if (idx == 3) {
        rq->url = WX_URL_RSS;
        return begin_request(f, WXF_RSS, 0);
    }
    unsigned i = idx - 4;
    if (!f->rss_ok || i >= f->rss.n) {
        return false;
    }
    rq->url = f->rss.link[i];
    return begin_request(f, WXF_WARN, i);
}

static void note_failure(fetch_t *f, const char *what, const char *why)
{
    char t[64];
    txt2(t, sizeof t, what, why);
    if (!f->err_first[0]) {
        memcpy(f->err_first, t, sizeof t);
    }
    if (f->kind == WXF_FORECAST) {
        memcpy(f->err_fc, t, sizeof t);
    } else if (!f->note[0]) {
        memcpy(f->note, t, sizeof t);
    }
    ESP_LOGW(TAG, "%s", t);
}

static void sess_done(void *ctx, unsigned idx, wsta_err_t err, int http, uint32_t bytes)
{
    fetch_t *f = ctx;
    const char *what = kind_name(f->kind);
    bool saved = false;
    (void)idx;
    f->n_req++;
    close_part(f, err == WSTA_OK && http == 200);
    if (err == WSTA_OK && http == 200 && !f->wr_err) {
        wx_status_t st = wx_parser_finish(&s_parser);
        if (st == WX_OK) {
            switch (f->kind) {
            case WXF_FORECAST:
                f->fc = *wx_parser_series(&s_parser);
                saved = replace_file(f->part_path, f->final_path);
                f->fc_ok = saved;
                break;
            case WXF_WAVES:
                f->wv = *wx_parser_series(&s_parser);
                saved = replace_file(f->part_path, f->final_path);
                f->wv_ok = saved;
                break;
            case WXF_OBS:
                f->obs = *wx_parser_obs(&s_parser);
                saved = replace_file(f->part_path, f->final_path);
                f->obs_ok = saved;
                break;
            case WXF_RSS:
                f->rss = *wx_parser_rss(&s_parser);
                saved = replace_file(f->part_path, f->final_path);
                f->rss_ok = saved;
                break;
            default: {
                const wx_cap_t *c = wx_parser_cap(&s_parser);
                f->n_caps_ok++;
                /* kept: a hit, or an area within WX_NEAR_KM (F-WX-1a; which of them is shown is decided later) */
                if ((c->relevant || (c->near_km >= 0.0f && c->near_km <= WX_NEAR_KM)) && f->n_files < AW_MAX_WARN) {
                    /* the final name uses the index of the SAVED warnings, so warn-HHMM-0..n-1 are contiguous */
                    char name[40];
                    wx_file_name(WXF_WARN, f->hhmm, f->n_files, false, name, sizeof name);
                    wx_path(WX_ROOT, f->day, name, f->final_path, sizeof f->final_path);
                    f->warn[f->n_files] = *c;
                    saved = replace_file(f->part_path, f->final_path);
                    if (saved) {
                        f->n_files++;
                    }
                } else {
                    unlink(f->part_path);       /* not near this position: not kept */
                    saved = true;
                }
                break;
            }
            }
            if (!saved) {
                note_failure(f, what, "cannot save file");
                f->n_caps_failed += (f->kind == WXF_WARN);
                unlink(f->part_path);
            } else {
                f->n_req_ok++;
                ESP_LOGI(TAG, "%s: %u B ok in %u ms", what, (unsigned)bytes,
                         (unsigned)((esp_timer_get_time() - f->req_t0_us) / 1000));
            }
            return;
        }
        err = WSTA_ERR_SINK;
        f->pst = st;
    }
    /* failure: the .part is thrown away, the last good file stays */
    unlink(f->part_path);
    if (f->kind == WXF_WARN) {
        f->n_caps_failed++;
    }
    char why[64];
    if (f->wr_err) {
        txt2(why, sizeof why, "SD write error", NULL);
    } else if (err == WSTA_ERR_STATUS) {
        wx_status_t st = wx_parser_finish(&s_parser);
        char code[16];
        snprintf(code, sizeof code, "HTTP %d", http);
        if (st == WX_ERR_EXCEPTION || f->pst == WX_ERR_EXCEPTION) {
            txt2(why, sizeof why, code, wx_parser_error_text(&s_parser));
        } else {
            txt2(why, sizeof why, code, NULL);
        }
    } else if (err == WSTA_ERR_SINK && f->pst != WX_OK) {
        txt2(why, sizeof why, "bad data", wx_status_str(f->pst));
    } else {
        txt2(why, sizeof why, wifi_sta_err_str(err), NULL);
    }
    note_failure(f, what, why);
}

/* ---- Files: restore, clean up, retention ------------------------------------------------------ */
typedef struct {
    char     day[11];
    char     name[40];
    unsigned hhmm;
    int32_t  stamp;
} cand_t;

/* Newest complete file of a kind with stamp < before. Stray .part files met on the way are deleted. */
static bool find_newest(wx_file_t kind, int32_t before, cand_t *out)
{
    bool found = false;
    DIR *root = opendir(WX_ROOT);
    if (!root) {
        return false;
    }
    struct dirent *de;
    while ((de = readdir(root)) != NULL) {
        int32_t days;
        if (!wx_day_parse(de->d_name, &days)) {
            continue;
        }
        char dir[PATH_LEN];
        if (wx_path(WX_ROOT, de->d_name, "", dir, sizeof dir) < 0) {
            continue;
        }
        DIR *d = opendir(dir);
        if (!d) {
            continue;
        }
        char strays[6][44];
        int ns = 0;
        struct dirent *fe;
        while ((fe = readdir(d)) != NULL) {
            unsigned hm, idx;
            bool part;
            wx_file_t k = wx_name_parse(fe->d_name, &hm, &idx, &part);
            if (k == WXF_NONE) {
                continue;
            }
            if (part) {
                if (ns < 6 && strlen(fe->d_name) < sizeof strays[0]) {
                    strcpy(strays[ns++], fe->d_name);
                }
                continue;
            }
            int32_t st = wx_stamp(days, hm);
            if (k == kind && st < before && (!found || st > out->stamp)) {
                found = true;
                out->stamp = st;
                out->hhmm = hm;
                strcpy(out->day, de->d_name);
                snprintf(out->name, sizeof out->name, "%.39s", fe->d_name);
            }
        }
        closedir(d);
        for (int i = 0; i < ns; i++) {
            char p[PATH_LEN];
            if (wx_path(WX_ROOT, de->d_name, strays[i], p, sizeof p) > 0) {
                unlink(p);
                ESP_LOGI(TAG, "removed stray %s", strays[i]);
            }
        }
    }
    closedir(root);
    return found;
}

/* Parse a saved file through the shared parser. */
static wx_status_t parse_saved(const cand_t *c, wx_kind_t pk, double lat, double lon)
{
    char path[PATH_LEN];
    if (wx_path(WX_ROOT, c->day, c->name, path, sizeof path) < 0) {
        return WX_ERR_FORMAT;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return WX_ERR_FORMAT;
    }
    wx_parser_init(&s_parser, pk, lat, lon);
    if (pk == WX_KIND_OBS) {
        wx_parser_set_radius_nm(&s_parser, (float)set_get_i(SET_WX_RADIUS_NM));
    }
    wx_status_t st = WX_OK;
    size_t n;
    while (st == WX_OK && (n = fread(s_rd, 1, sizeof s_rd, fp)) > 0) {
        st = wx_parser_feed(&s_parser, s_rd, n);
    }
    fclose(fp);
    return st == WX_OK ? wx_parser_finish(&s_parser) : st;
}

static void read_meta(const cand_t *c, wx_meta_t *m, bool *ok)
{
    char path[PATH_LEN];
    char txt[400];
    *ok = false;
    if (wx_path(WX_ROOT, c->day, c->name, path, sizeof path) < 0) {
        return;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return;
    }
    size_t n = fread(txt, 1, sizeof txt - 1, fp);
    fclose(fp);
    txt[n] = 0;
    *ok = wx_meta_parse(txt, m);
}

/* Restore the last good result after a restart (F-WX-4). */
static void restore(void)
{
    uint32_t now = utc_s();
    int64_t t0 = esp_timer_get_time();
    cand_t c = {0};
    wx_meta_t pos_meta = {0};
    bool have_pos_meta = false;
    int32_t bound = INT32_MAX;
    unsigned tries;

    /* newest meta with a good forecast gives the position; newest with warnings gives the warning set */
    wx_meta_t wm = {0}, om = {0};
    cand_t wc = {0};
    bool have_wm = false, have_om = false;
    bound = INT32_MAX;
    for (tries = 0; tries < 24 && find_newest(WXF_META, bound, &c); tries++) {
        wx_meta_t m;
        bool ok;
        read_meta(&c, &m, &ok);
        bound = c.stamp;
        if (!ok) {
            continue;
        }
        if (!have_pos_meta && (m.fc_ok || m.wv_ok)) {
            pos_meta = m;
            have_pos_meta = true;
        }
        if (!have_wm && m.warn_ok) {
            wm = m;
            wc = c;
            have_wm = true;
        }
        if (!have_om && m.obs_ok) {
            om = m;
            have_om = true;
        }
        if (have_pos_meta && have_wm && have_om) {
            break;
        }
    }

    for (int w = 0; w < 2; w++) {
        wx_file_t k = w ? WXF_WAVES : WXF_FORECAST;
        bound = INT32_MAX;
        for (tries = 0; tries < 3 && find_newest(k, bound, &c); tries++) {
            bound = c.stamp;
            wx_status_t st = parse_saved(&c, w ? WX_KIND_WAVES : WX_KIND_FORECAST, 0, 0);
            if (st != WX_OK) {
                ESP_LOGW(TAG, "saved %s/%s unusable: %s", c.day, c.name, wx_status_str(st));
                continue;
            }
            lock();
            if (w) {
                s_snap.waves = *wx_parser_series(&s_parser);
                s_snap.have_waves = true;
                s_snap.waves_fetch_utc = wx_stamp_utc(c.stamp);
            } else {
                s_snap.forecast = *wx_parser_series(&s_parser);
                s_snap.have_forecast = true;
                s_snap.forecast_fetch_utc = wx_stamp_utc(c.stamp);
                s_snap.last_ok_utc = s_snap.forecast_fetch_utc;
            }
            if (have_pos_meta) {
                s_snap.have_pos = true;
                s_snap.lat = pos_meta.lat;
                s_snap.lon = pos_meta.lon;
            }
            unlock();
            ESP_LOGI(TAG, "restored %s from %s/%s", kind_name(k), c.day, c.name);
            break;
        }
    }

    if (have_om) {
        bound = INT32_MAX;
        for (tries = 0; tries < 3 && find_newest(WXF_OBS, bound, &c); tries++) {
            bound = c.stamp;
            wx_status_t st = parse_saved(&c, WX_KIND_OBS, om.lat, om.lon);
            if (st != WX_OK) {
                ESP_LOGW(TAG, "saved %s/%s unusable: %s", c.day, c.name, wx_status_str(st));
                continue;
            }
            lock();
            s_snap.obs = *wx_parser_obs(&s_parser);
            s_snap.have_obs = true;
            s_snap.obs_fetch_utc = wx_stamp_utc(c.stamp);
            s_snap.obs_lat = om.lat;
            s_snap.obs_lon = om.lon;
            unlock();
            ESP_LOGI(TAG, "restored observations from %s/%s: %u station(s)", c.day, c.name,
                     (unsigned)s_snap.obs.n);
            break;
        }
    }

    if (have_wm) {
        uint8_t n = 0;
        static EXT_RAM_BSS_ATTR wx_cap_t caps[AW_MAX_WARN];
        for (unsigned i = 0; i < wm.n_files && n < AW_MAX_WARN; i++) {
            cand_t wf = wc;
            wx_file_name(WXF_WARN, wc.hhmm, i, false, wf.name, sizeof wf.name);
            if (parse_saved(&wf, WX_KIND_CAP, wm.lat, wm.lon) == WX_OK) {
                const wx_cap_t *cp = wx_parser_cap(&s_parser);
                if ((cp->relevant || (cp->near_km >= 0.0f && cp->near_km <= WX_NEAR_KM)) &&
                    wx_warn_alive(cp->expires_utc, now)) {
                    caps[n++] = *cp;
                }
            }
        }
        lock();
        s_snap.warn_known = true;
        s_snap.warn_fetch_utc = wm.fetch_utc;
        s_snap.n_warn = n;
        memcpy(s_snap.warn, caps, n * sizeof caps[0]);
        s_snap.n_sea_total = wm.n_sea;
        s_snap.n_relevant = wm.n_rel;
        unlock();
        ESP_LOGI(TAG, "restored %u warning(s) of %u saved", (unsigned)n, (unsigned)wm.n_files);
    }
    ESP_LOGI(TAG, "restore from SD took %u ms", (unsigned)((esp_timer_get_time() - t0) / 1000));
}

static void delete_day(const char *day)
{
    for (int round = 0; round < 400; round++) {
        char dir[PATH_LEN];
        char names[6][44];
        int n = 0;
        if (wx_path(WX_ROOT, day, "", dir, sizeof dir) < 0) {
            return;
        }
        DIR *d = opendir(dir);
        if (!d) {
            return;
        }
        struct dirent *fe;
        while (n < 6 && (fe = readdir(d)) != NULL) {
            if (wx_name_parse(fe->d_name, NULL, NULL, NULL) != WXF_NONE && strlen(fe->d_name) < sizeof names[0]) {
                strcpy(names[n++], fe->d_name);
            }
        }
        closedir(d);
        if (n == 0) {
            char p[PATH_LEN];
            if (snprintf(p, sizeof p, "%s/%.10s", WX_ROOT, day) < (int)sizeof p) {
                rmdir(p);                       /* fails (and stays) if the owner put other files there */
            }
            return;
        }
        for (int i = 0; i < n; i++) {
            char p[PATH_LEN];
            if (wx_path(WX_ROOT, day, names[i], p, sizeof p) > 0) {
                unlink(p);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(40));          /* a few files per pass: the logger keeps writing */
    }
}

static void retention(uint32_t now)
{
    int32_t today = wx_days_of(now);
    int hist = set_get_i(SET_WX_HIST_DAYS);
    char victims[16][11];
    int nv = 0;
    DIR *d = opendir(WX_ROOT);
    if (!d) {
        s_ret_day = today;
        return;
    }
    struct dirent *de;
    while (nv < 16 && (de = readdir(d)) != NULL) {
        if (wx_day_expired(de->d_name, today, hist)) {
            strcpy(victims[nv++], de->d_name);
        }
    }
    closedir(d);
    for (int i = 0; i < nv; i++) {
        delete_day(victims[i]);
    }
    if (nv > 0) {
        ESP_LOGI(TAG, "retention: %d day folder(s) older than %d days removed", nv, hist);
    }
    if (nv < 16) {
        s_ret_day = today;                      /* more than 16 expired: the next loop continues */
    }
}

/* ---- One fetch ------------------------------------------------------------------------------------ */
static void write_meta(fetch_t *f, const wsta_result_t *res, bool warn_ok)
{
    wx_meta_t m = {.fetch_utc = f->t0, .lat = f->lat, .lon = f->lon,
                   .fc_analysis = f->fc_ok ? f->fc.analysis_utc : 0, .wv_analysis = f->wv_ok ? f->wv.analysis_utc : 0,
                   .fc_ok = f->fc_ok, .wv_ok = f->wv_ok, .warn_ok = warn_ok, .obs_ok = f->obs_ok,
                   .obs_n = f->obs_ok ? f->obs.n : 0, .obs_utc = f->obs_ok ? f->obs.obs_utc : 0,
                   .n_sea = f->rss_ok ? f->rss.n_total : 0, .n_rel = f->n_rel, .n_files = f->n_files,
                   .rssi = res->rssi, .bytes = res->bytes, .duration_ms = res->duration_ms,
                   .int_min_ever = res->int_min_ever};
    char txt[400], name[40], pname[44];
    int n = wx_meta_format(&m, txt, sizeof txt);
    if (n < 0 || wx_file_name(WXF_META, f->hhmm, 0, false, name, sizeof name) < 0 ||
        wx_file_name(WXF_META, f->hhmm, 0, true, pname, sizeof pname) < 0 ||
        wx_path(WX_ROOT, f->day, name, f->final_path, sizeof f->final_path) < 0 ||
        wx_path(WX_ROOT, f->day, pname, f->part_path, sizeof f->part_path) < 0) {
        return;
    }
    FILE *fp = fopen(f->part_path, "wb");
    if (!fp) {
        return;
    }
    bool ok = fwrite(txt, 1, (size_t)n, fp) == (size_t)n;
    fflush(fp);
    fsync(fileno(fp));
    fclose(fp);
    if (!ok || !replace_file(f->part_path, f->final_path)) {
        unlink(f->part_path);
    }
}

static void do_fetch(uint32_t utc, double lat, double lon)
{
    fetch_t *f = &s_f;
    memset(f, 0, sizeof *f);
    f->t0 = utc;
    f->lat = lat;
    f->lon = lon;
    f->radius_nm = (float)set_get_i(SET_WX_RADIUS_NM);
    wx_fmt_day(utc, f->day, sizeof f->day);
    f->hhmm = wx_hhmm(utc);

    lock();
    s_snap.state = AW_FETCHING;
    s_snap.last_attempt_utc = utc;
    unlock();

    uint32_t ws, we;
    wx_window(utc, set_get_i(SET_WX_RANGE_DAYS), &ws, &we);
    wsta_result_t res;
    memset(&res, 0, sizeof res);
    char dir[PATH_LEN];
    mkdir(WX_ROOT, 0775);
    if (wx_build_url(WXF_FORECAST, lat, lon, ws, we, f->url_fc, sizeof f->url_fc) < 0 ||
        wx_build_url(WXF_WAVES, lat, lon, ws, we, f->url_wv, sizeof f->url_wv) < 0 ||
        wx_build_obs_url(lat, lon, f->radius_nm, utc, f->url_obs, sizeof f->url_obs) < 0 ||
        snprintf(dir, sizeof dir, "%s/%s", WX_ROOT, f->day) >= (int)sizeof dir) {
        res.err = WSTA_ERR_ARG;
        txt2(f->err_fc, sizeof f->err_fc, "bad request", NULL);
    } else {
        mkdir(dir, 0775);
        struct stat st;
        if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
            res.err = WSTA_ERR_ARG;
            txt2(f->err_fc, sizeof f->err_fc, "SD folder cannot be created", NULL);
        } else {
            ESP_LOGI(TAG, "fetch at %s %04u UTC, position %.4f, %.4f", f->day, f->hhmm, lat, lon);
#if AW_TESTHOOKS
            if (s_offline) {
                res.err = WSTA_ERR_NO_AP;               /* test: "router not reached" without touching the credentials */
                vTaskDelay(pdMS_TO_TICKS(300));
                ESP_LOGW(TAG, "TEST: offline mode, fetch not tried");
            } else
#endif
            {
                wifi_sta_session(sess_next, sess_done, f, SESSION_MS, &res);
            }
            wifi_sta_log_result(&res);
        }
    }
    close_part(f, false);

    /* session level failure: no request was even tried */
    if (f->n_req == 0 && !f->err_fc[0]) {
        txt2(f->err_fc, sizeof f->err_fc, wifi_sta_err_str(res.err), NULL);
        if (res.err == WSTA_OK) {
            txt2(f->err_fc, sizeof f->err_fc, "no request made", NULL);
        }
    } else if (!f->fc_ok && !f->err_fc[0]) {
        txt2(f->err_fc, sizeof f->err_fc, "forecast not received", NULL);
    }

    /* The warning set is replaced only when the whole list was read: a missing warning must never look like "none" */
    bool warn_ok = f->rss_ok && f->n_caps_failed == 0 && f->n_caps_ok == f->rss.n;
    /* which of the saved warnings are shown (hits, else the nearest area): only a count here; the snapshot keeps
     * all candidates and app_weather_get() selects again after dropping expired ones */
    memcpy(s_sel, f->warn, sizeof s_sel);
    f->n_rel = wx_warn_select(s_sel, f->n_files);
    if (f->fc_ok || f->wv_ok || warn_ok || f->obs_ok) {
        write_meta(f, &res, warn_ok);
    }
    uint32_t end_utc = utc_s();
    if (end_utc == 0) {
        end_utc = utc;
    }

    lock();
    s_snap.fetches++;
    if (f->fc_ok) {
        s_snap.fetches_ok++;
        s_snap.forecast = f->fc;
        s_snap.have_forecast = true;
        s_snap.forecast_fetch_utc = utc;
        s_snap.last_ok_utc = utc;
        s_snap.consecutive_fail = 0;
    } else {
        s_snap.consecutive_fail++;
    }
    if (f->wv_ok) {
        s_snap.waves = f->wv;
        s_snap.have_waves = true;
        s_snap.waves_fetch_utc = utc;
    }
    if (f->obs_ok) {
        s_snap.obs = f->obs;
        s_snap.have_obs = true;
        s_snap.obs_fetch_utc = utc;
        s_snap.obs_lat = lat;
        s_snap.obs_lon = lon;
    }
    if (warn_ok) {
        s_snap.warn_known = true;
        s_snap.warn_fetch_utc = utc;
        s_snap.n_warn = f->n_files;
        memcpy(s_snap.warn, f->warn, sizeof s_snap.warn);
        s_snap.n_sea_total = f->rss.n_total;
        s_snap.n_relevant = f->n_rel;
        s_snap.warn_partial = f->rss.n_total > f->rss.n;
    }
    if (f->fc_ok || f->wv_ok) {
        s_snap.have_pos = true;
        s_snap.lat = lat;
        s_snap.lon = lon;
    }
    s_snap.bytes = res.bytes;
    s_snap.duration_ms = res.duration_ms;
    s_snap.rssi = res.rssi;
    s_snap.int_min_ever = res.int_min_ever;
    s_snap.int_free_low = res.int_free_low;
    s_snap.n_req = f->n_req;
    s_snap.n_req_ok = f->n_req_ok;
    if (f->fc_ok) {
        s_snap.state = AW_OK;
        s_snap.last_error[0] = 0;
        memcpy(s_snap.note, f->note, sizeof s_snap.note);
        s_last_result = AW_OK;
    } else {
        s_snap.state = res.err == WSTA_ERR_LOW_RAM ? AW_LOW_RAM : AW_FAILED;
        memcpy(s_snap.last_error, f->err_fc, sizeof s_snap.last_error);
        s_snap.note[0] = 0;
        s_last_result = s_snap.state;
    }
    s_snap.next_fetch_utc = wx_next_fetch(end_utc, (uint32_t)set_get_i(SET_WX_INTERVAL_MIN),
                                          f->fc_ok ? 0 : wifi_sta_backoff_s(s_snap.consecutive_fail));
    uint32_t next = s_snap.next_fetch_utc;
    unlock();

    ESP_LOGI(TAG, "fetch %s: %u of %u requests ok, %u B, %u ms, RSSI %d, min internal free %u B; %u warning(s) shown of %u "
             "(%u saved); %u station(s) within %u NM (%u with wind); next in %u s; task stack unused %u B; "
             "free now: internal %u B, PSRAM %u B",
             f->fc_ok ? "OK" : "FAILED", f->n_req_ok, f->n_req, (unsigned)res.bytes, (unsigned)res.duration_ms,
             res.rssi, (unsigned)res.int_min_ever, f->n_rel, f->rss_ok ? f->rss.n_total : 0u, f->n_files,
             f->obs_ok ? (unsigned)f->obs.n : 0u, (unsigned)f->radius_nm, f->obs_ok ? (unsigned)f->obs.n_total : 0u,
             (unsigned)(next - end_utc), (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

/* ---- Task ----------------------------------------------------------------------------------------- */
static aw_state_t preconditions(uint32_t *utc, double *lat, double *lon)
{
    if (!set_get_b(SET_WX_ENABLE)) {
        return AW_OFF;
    }
    if (!set_wifi_is_set()) {
        return AW_NO_WIFI;
    }
    if (!brd_sd_is_mounted()) {
        return AW_NO_SD;
    }
    *utc = utc_s();
    if (*utc == 0) {
        return AW_WAIT_TIME;
    }
    if (!position(lat, lon)) {
        return AW_WAIT_POS;
    }
    return AW_IDLE;                             /* all good */
}

static void weather_task(void *arg)
{
    (void)arg;
    uint32_t boot_s = (uint32_t)(esp_timer_get_time() / 1000000);
#if CONFIG_ND_WX_DESK_TEST      /* W7 desk test image only (sdkconfig.wxdesk), see Kconfig */
    app_weather_test_inject(CONFIG_ND_WX_DESK_LAT_UDEG / 1e6, CONFIG_ND_WX_DESK_LON_UDEG / 1e6, CONFIG_ND_WX_DESK_UTC);
    set_put_i(SET_WX_INTERVAL_MIN, CONFIG_ND_WX_DESK_INT_MIN);
    bool desk_manual_done = false;
#endif
#if CONFIG_ND_SIM_WX_SETUP    /* live simulation image only (sdkconfig.replaywx): weather on, fixed interval */
    set_put_b(SET_WX_ENABLE, true);
    set_put_i(SET_WX_INTERVAL_MIN, CONFIG_ND_SIM_WX_INT_MIN);
#endif
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
#if CONFIG_ND_WX_DESK_TEST
        if (!desk_manual_done && esp_timer_get_time() > 55LL * 60 * 1000000) {
            desk_manual_done = true;
            ESP_LOGW(TAG, "DESK TEST: Update now: %s", app_weather_update_now() ? "requested" : "not possible");
        }
#endif
        bool manual = s_manual;
        s_manual = false;
#if AW_TESTHOOKS
        if (s_inj) {
            nd_time_ms_t tn = nd_now_ms();
            bd_set(ND_F_BEST_LAT, s_inj_lat, ND_SRC_COMPUTED, tn);
            bd_set(ND_F_BEST_LON, s_inj_lon, ND_SRC_COMPUTED, tn);
        }
#endif
        if (!s_restored && brd_sd_is_mounted()) {
            restore();
            s_restored = true;
        }
        uint32_t utc = 0;
        double lat = 0, lon = 0;
        aw_state_t pre = preconditions(&utc, &lat, &lon);
        if (pre != AW_IDLE) {
            set_state(pre);
            lock();
            s_snap.next_fetch_utc = 0;
            unlock();
            continue;
        }
        /* conditions fine: show the result of the last fetch (or "waiting") */
        uint32_t interval_s = (uint32_t)set_get_i(SET_WX_INTERVAL_MIN) * 60u;
        lock();
        s_snap.state = s_last_result;
        if (s_first_pending) {
            s_first_pending = false;
            if (s_snap.last_ok_utc && utc >= s_snap.last_ok_utc && utc - s_snap.last_ok_utc < FRESH_SKIP_S) {
                s_snap.next_fetch_utc = s_snap.last_ok_utc + interval_s;      /* restored fetch is fresh */
            }
        }
        if (s_snap.next_fetch_utc > utc + interval_s) {
            s_snap.next_fetch_utc = utc + interval_s;                         /* interval was shortened */
        }
        uint32_t next = s_snap.next_fetch_utc;
        unlock();

        if (s_ret_day != wx_days_of(utc)) {
            retention(utc);
        }
        uint32_t up_s = (uint32_t)(esp_timer_get_time() / 1000000) - boot_s;
        bool due = manual || (next == 0 ? up_s >= STARTUP_DELAY_S : utc >= next);
        if (due) {
            do_fetch(utc, lat, lon);
        }
    }
}

/* ---- Public API ----------------------------------------------------------------------------------- */
void app_weather_start(void)
{
    if (s_task) {
        return;
    }
    s_mtx = xSemaphoreCreateMutex();
    s_snap.state = AW_IDLE;
    StackType_t *stack = heap_caps_malloc(TASK_STACK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    StaticTask_t *tcb = heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_mtx || !stack || !tcb ||
        !(s_task = xTaskCreateStaticPinnedToCore(weather_task, "weather", TASK_STACK / sizeof(StackType_t), NULL,
                                                 TASK_PRIO, stack, tcb, TASK_CORE))) {
        ESP_LOGE(TAG, "weather task not started");
        free(stack);
        free(tcb);
    }
}

static const char *state_text(aw_state_t s)
{
    switch (s) {
    case AW_OFF:       return "off";
    case AW_NO_WIFI:   return "no Wi-Fi settings";
    case AW_NO_SD:     return "no SD card";
    case AW_WAIT_TIME: return "waiting for GNSS time";
    case AW_WAIT_POS:  return "waiting for position";
    case AW_IDLE:      return "waiting for the first fetch";
    case AW_FETCHING:  return "fetching";
    case AW_OK:        return "OK";
    case AW_FAILED:    return "failed";
    case AW_LOW_RAM:   return "low RAM";
    }
    return "?";
}

#if CONFIG_ND_PERF
/* ---- T41 / W6b test aid (replay build only): synthetic snapshot for the Weather page ("PERF WXDEMO 1") ----------- */
static bool s_demo;
void app_weather_perf_demo(bool on) { s_demo = on; }

static void demo_fill(aw_snapshot_t *o, uint32_t utc)
{
    memset(o, 0, sizeof *o);
    o->state = AW_OK;
    o->have_forecast = o->have_waves = o->have_obs = o->warn_known = o->have_pos = true;
    o->lat = 59.973;
    o->lon = 23.437;
    uint32_t h0 = utc / 3600u * 3600u - 3u * 3600u;
    wx_series_t *f = &o->forecast;
    f->kind = WX_KIND_FORECAST;
    f->ncols = 6;
    static const uint16_t fs[6] = { 10, 10, 1, 10, 10, 10 };
    memcpy(f->scale, fs, sizeof fs);
    f->analysis_utc = utc / 21600u * 21600u;
    f->n = 44;
    for (int i = 0; i < f->n; i++) {
        double base = 9.0 + 7.0 * sin((i - 6) / 9.0) + (i > 26 ? 5.0 * sin((i - 26) / 5.0) : 0.0);
        if (base < 3.0) base = 3.0;
        f->rows[i].t = h0 + (uint32_t)i * 3600u;
        f->rows[i].v[0] = (int16_t)lround(base * 0.5144 * 10.0);
        f->rows[i].v[1] = (int16_t)lround(base * 1.35 * 0.5144 * 10.0);
        f->rows[i].v[2] = (int16_t)lround(fmod(210.0 + i * 2.2 + (i > 30 ? (i - 30) * 4.0 : 0.0), 360.0));
        f->rows[i].v[3] = (int16_t)lround((1014.0 - i * 0.18 - (i > 28 ? (i - 28) * 0.55 : 0.0)) * 10.0);
        f->rows[i].v[4] = (int16_t)lround((i > 30 && i < 40 ? 1.8 * sin((i - 30) / 3.0) + 0.4 : 0.0) * 10.0);
        f->rows[i].v[5] = 60;
    }
    wx_series_t *w = &o->waves;
    w->kind = WX_KIND_WAVES;
    w->ncols = 3;
    static const uint16_t ws[3] = { 100, 1, 10 };
    memcpy(w->scale, ws, sizeof ws);
    w->analysis_utc = f->analysis_utc;
    w->n = 44;
    for (int i = 0; i < w->n; i++) {
        w->rows[i].t = h0 + (uint32_t)i * 3600u;
        w->rows[i].v[0] = (int16_t)lround((0.4 + f->rows[i].v[0] / 10.0 / 0.5144 / 22.0) * 100.0);
        w->rows[i].v[1] = 215;
        w->rows[i].v[2] = 40;
    }
    o->forecast_fetch_utc = o->waves_fetch_utc = o->obs_fetch_utc = o->warn_fetch_utc = utc - 900u;
    o->last_ok_utc = o->last_attempt_utc = utc - 900u;
    o->next_fetch_utc = utc + 900u;
    o->fetches = o->fetches_ok = 3;
    o->bytes = 53000;
    o->duration_ms = 11000;
    o->rssi = -55;
    o->n_req = o->n_req_ok = 10;
    /* one nearest-area warning */
    o->n_warn = 1;
    o->n_sea_total = 2;
    wx_cap_t *c = &o->warn[0];
    c->sea = true;
    c->nearest = true;
    snprintf(c->headline, sizeof c->headline, "Gale · W Gulf of Finland · SW 15-20 m/s from 21:00");
    c->onset_utc = utc - 20u * 60u;
    c->expires_utc = utc + 36000u;
    c->near_km = 5.7f;
    snprintf(c->near_name, sizeof c->near_name, "West Gulf of Finland");
    /* stations */
    static const struct { const char *n; float d; uint16_t b; int ws, wg, wd, t, p; } S[] = {
        { "Tv\xC3\xA4rminne", 10, 262, 53, 78, 205, 74, 10130 }, { "Jakobramsj\xC3\xB6", 16, 248, 62, 87, 95, 70, 10131 },
        { "B\xC3\xA5gask\xC3\xA4r", 17, 253, 56, 82, 110, 71, 10128 }, { "Russar\xC3\xB6", 19, 260, 56, 82, 222, 75, 10127 },
        { "Tulliniemi", 19, 266, 51, 77, 228, 69, 10129 }, { "Porla", 18, 250, 28, 56, 40, 66, 10126 },
    };
    wx_obs_t *ob = &o->obs;
    ob->n = 6;
    ob->n_total = 8;
    ob->radius_nm = 25;
    ob->obs_utc = utc - 17u * 60u;
    for (int i = 0; i < 6; i++) {
        wx_obs_station_t *st = &ob->st[i];
        snprintf(st->name, sizeof st->name, "%s", S[i].n);
        st->dist_nm = S[i].d;
        st->bearing = S[i].b;
        st->v[WX_OB_WS] = (int16_t)S[i].ws;
        st->v[WX_OB_WG] = (int16_t)S[i].wg;
        st->v[WX_OB_WD] = (int16_t)S[i].wd;
        st->v[WX_OB_TEMP] = (int16_t)S[i].t;
        st->v[WX_OB_PRES] = (int16_t)S[i].p;
    }
    snprintf(o->status, sizeof o->status, "OK");
}
#endif

bool app_weather_get(aw_snapshot_t *out)
{
#if CONFIG_ND_PERF
    if (s_demo) {
        demo_fill(out, utc_s() ? utc_s() : 1795130000u);
        return true;
    }
#endif
    uint32_t utc = utc_s();                     /* before the lock: app_utc_now takes app_lock */
    if (!s_mtx || xSemaphoreTake(s_mtx, pdMS_TO_TICKS(100)) != pdTRUE) {
        memset(out, 0, sizeof *out);
        out->state = AW_OFF;
        txt2(out->status, sizeof out->status, state_text(AW_OFF), NULL);
        return false;
    }
    *out = s_snap;
    xSemaphoreGive(s_mtx);

    uint8_t j = 0;                              /* drop warnings that have expired by now */
    for (uint8_t i = 0; i < out->n_warn && i < AW_MAX_WARN; i++) {
        if (wx_warn_alive(out->warn[i].expires_utc, utc)) {
            if (i != j) {
                out->warn[j] = out->warn[i];
            }
            j++;
        }
    }
    for (uint8_t i = j; i < AW_MAX_WARN; i++) {
        memset(&out->warn[i], 0, sizeof out->warn[i]);
    }
    out->n_warn = wx_warn_select(out->warn, j);       /* hits, else the nearest area (F-WX-1a) */
    if (out->state == AW_FAILED && out->last_error[0]) {
        txt2(out->status, sizeof out->status, "failed", out->last_error);
    } else {
        txt2(out->status, sizeof out->status, state_text(out->state), NULL);
    }
    return true;
}

bool app_weather_update_now(void)
{
    if (!s_mtx || !s_task) {
        return false;
    }
    lock();
    aw_state_t st = s_snap.state;
    unlock();
    if (st != AW_IDLE && st != AW_OK && st != AW_FAILED && st != AW_LOW_RAM) {
        return false;
    }
    s_manual = true;
    xTaskNotifyGive(s_task);
    return true;
}
