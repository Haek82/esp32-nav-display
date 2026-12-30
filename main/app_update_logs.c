/* Log download on the update-mode web page (wave 5, O4; SPEC 16 F-OTA-8). See app_update.h.
 *
 *   GET /api/logs                 JSON: SD total/free, days newest first, known files with sizes
 *   GET /api/logs/<day>/<file>    one file, streamed (chunked), Content-Disposition attachment
 *   GET /api/logs/<day>.zip       STORED ZIP of all known files of the day, streamed (zip_store.h)
 *
 * <day> is YYYY-MM-DD or "no-utc"; <file> is one of k_files. Nothing else is opened: names are
 * checked character by character and file names against the list, so no path traversal.
 * Files are read in 8 KB chunks; nothing is held whole in RAM. The SD card is mounted by the
 * boot path (main.c) and not written in update mode, so the files are stable while read.
 */
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "sdkconfig.h"

#include "app_update.h"
#include "brd.h"
#include "wx_plan.h"
#include "zip_store.h"

static const char *TAG = "logs";

#define LOG_ROOT    BRD_SD_MOUNT_POINT "/log"
#define CHUNK_BYTES 8192
#define MAX_DAYS    400
#define DAY_MAX     16          /* incl. NUL: "YYYY-MM-DD" and "no-utc" fit */
#define PATH_MAX_LOG 160
#define URI_PREFIX  "/api/logs/"

/* Weather files (wave 6, W4/W7) live in /sdcard/weather/<day>/<name>. They appear in the same day rows as
 * "wx-<name>" (one path segment, so the URL scheme is unchanged) and in the day's .zip as "weather/<name>".
 * Only names made by components/weather/wx_plan.c are served (wx_name_parse), never a .part file. */
#define WX_ROOT      BRD_SD_MOUNT_POINT "/weather"
#define WX_PREFIX    "wx-"
#define MAX_WX_FILES 640     /* 48 fetches a day at 30 min x (forecast, waves, obs, rss, meta, up to 6 warnings) */
#define WXNAME_MAX   40

/* Files the logger writes (components/logger/README.md, SPEC 10). Anything else is not served. */
static const char *const k_files[] = {
    "nav.csv", "wind.csv", "energy.csv", "events.csv", "engine.csv", "climate.csv", "ais.csv", "n2k.candump",
};
#define N_FILES (sizeof k_files / sizeof k_files[0])

/* ---- Name checks -------------------------------------------------------------------------- */
static bool day_ok(const char *d)
{
    size_t n = strlen(d);
    if (n == 0 || n >= DAY_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = d[i];
        bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

static bool wx_file_ok(const char *inner)
{
    bool part = true;
    return strlen(inner) < WXNAME_MAX && wx_name_parse(inner, NULL, NULL, &part) != WXF_NONE && !part;
}

static bool known_file(const char *f)
{
    if (strncmp(f, WX_PREFIX, strlen(WX_PREFIX)) == 0) {
        return wx_file_ok(f + strlen(WX_PREFIX));
    }
    for (size_t i = 0; i < N_FILES; i++) {
        if (strcmp(f, k_files[i]) == 0) {
            return true;
        }
    }
    return false;
}

/* Full path of a known file of a day (log or weather). false if it does not fit. */
static bool file_path(const char *day, const char *file, char *out, size_t cap)
{
    int n;
    if (strncmp(file, WX_PREFIX, strlen(WX_PREFIX)) == 0) {
        n = snprintf(out, cap, WX_ROOT "/%.15s/%.39s", day, file + strlen(WX_PREFIX));
    } else {
        n = snprintf(out, cap, LOG_ROOT "/%.15s/%.15s", day, file);
    }
    return n > 0 && (size_t)n < cap;
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

/* Weather files of a day, sorted, WXNAME_MAX bytes per entry. */
static size_t collect_wx(const char *day, char (*names)[WXNAME_MAX], size_t max)
{
    char dir[PATH_MAX_LOG];
    size_t n = 0;
    snprintf(dir, sizeof dir, WX_ROOT "/%.15s", day);
    DIR *d = opendir(dir);
    if (!d) {
        return 0;
    }
    struct dirent *e;
    while (n < max && (e = readdir(d)) != NULL) {
        if (wx_file_ok(e->d_name)) {
            memcpy(names[n++], e->d_name, strlen(e->d_name) + 1);
        }
    }
    closedir(d);
    qsort(names, n, WXNAME_MAX, cmp_str);
    return n;
}

/* ---- Small helpers ------------------------------------------------------------------------ */
static esp_err_t reply(httpd_req_t *req, const char *status, const char *msg)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, msg);
}

/* Buffered JSON output: small pieces go into one 512-byte chunk, so a listing of many days
 * is a few dozen socket writes and never a big string. */
typedef struct {
    httpd_req_t *req;
    size_t       n;
    char         buf[512];
    esp_err_t    err;
} jw_t;

static void jw_flush(jw_t *j)
{
    if (j->n > 0 && j->err == ESP_OK) {
        j->err = httpd_resp_send_chunk(j->req, j->buf, j->n);
    }
    j->n = 0;
}

static void jw_put(jw_t *j, const char *fmt, ...)
{
    char tmp[192];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (k <= 0) {
        return;
    }
    if ((size_t)k >= sizeof tmp) {
        k = (int)sizeof tmp - 1;
    }
    if (j->n + (size_t)k > sizeof j->buf) {
        jw_flush(j);
    }
    memcpy(j->buf + j->n, tmp, (size_t)k);
    j->n += (size_t)k;
}

static int cmp_day_desc(const void *a, const void *b)
{
    return strcmp((const char *)b, (const char *)a);     /* newest first (YYYY-MM-DD sorts; no-utc last) */
}

/* Day folders under LOG_ROOT with valid names, as a heap array of DAY_MAX strings. */
static void add_days(char *list, size_t *count, const char *root, bool dated_only)
{
    DIR *d = opendir(root);
    if (!d) {
        return;                     /* no folder yet: nothing to add */
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL && *count < MAX_DAYS) {
        if (!day_ok(de->d_name) || (dated_only && !wx_day_parse(de->d_name, NULL))) {
            continue;
        }
        char p[PATH_MAX_LOG];
        snprintf(p, sizeof p, "%s/%.15s", root, de->d_name);      /* day_ok: shorter than DAY_MAX */
        struct stat st;
        if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode)) {
            continue;
        }
        bool dup = false;
        for (size_t i = 0; i < *count && !dup; i++) {
            dup = strcmp(list + i * DAY_MAX, de->d_name) == 0;
        }
        if (!dup) {
            memcpy(list + *count * DAY_MAX, de->d_name, strlen(de->d_name) + 1);
            (*count)++;
        }
    }
    closedir(d);
}

static char *collect_days(size_t *count)
{
    *count = 0;
    char *list = malloc(MAX_DAYS * DAY_MAX);
    if (list) {
        add_days(list, count, LOG_ROOT, false);
        add_days(list, count, WX_ROOT, true);     /* days that only have forecasts count too */
    }
    if (!list) {
        ESP_LOGE(TAG, "out of memory for the day list");
    }
    qsort(list, *count, DAY_MAX, cmp_day_desc);
    return list;
}

/* ---- GET /api/logs ------------------------------------------------------------------------ */
static esp_err_t h_list(httpd_req_t *req)
{
    app_update_activity();
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    bool mounted = brd_sd_is_mounted();
    uint64_t total = 0, freeb = 0;
    if (mounted && esp_vfs_fat_info(BRD_SD_MOUNT_POINT, &total, &freeb) != ESP_OK) {
        total = freeb = 0;
    }
    size_t nd = 0;
    char *days = mounted ? collect_days(&nd) : NULL;

    char (*wxn)[WXNAME_MAX] = mounted ? malloc(MAX_WX_FILES * WXNAME_MAX) : NULL;
    jw_t j = {.req = req, .n = 0, .err = ESP_OK};
    jw_put(&j, "{\"sd\":{\"mounted\":%s,\"total\":%llu,\"free\":%llu},\"days\":[", mounted ? "true" : "false",
           (unsigned long long)total, (unsigned long long)freeb);
    for (size_t i = 0; i < nd; i++) {
        const char *day = days + i * DAY_MAX;
        jw_put(&j, "%s{\"day\":\"%s\",\"files\":[", i ? "," : "", day);
        unsigned long long tot = 0;
        size_t nf = 0;
        for (size_t k = 0; k < N_FILES; k++) {
            char p[PATH_MAX_LOG];
            snprintf(p, sizeof p, LOG_ROOT "/%.15s/%.15s", day, k_files[k]);
            struct stat st;
            if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) {
                jw_put(&j, "%s{\"name\":\"%s\",\"size\":%llu}", nf ? "," : "", k_files[k],
                       (unsigned long long)st.st_size);
                tot += (unsigned long long)st.st_size;
                nf++;
            }
        }
        size_t nw = wxn ? collect_wx(day, wxn, MAX_WX_FILES) : 0;
        for (size_t k = 0; k < nw; k++) {
            char p[PATH_MAX_LOG];
            struct stat st;
            snprintf(p, sizeof p, WX_ROOT "/%.15s/%.39s", day, wxn[k]);
            if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) {
                jw_put(&j, "%s{\"name\":\"" WX_PREFIX "%s\",\"size\":%llu}", nf ? "," : "", wxn[k],
                       (unsigned long long)st.st_size);
                tot += (unsigned long long)st.st_size;
                nf++;
            }
        }
        jw_put(&j, "],\"total\":%llu}", tot);
        app_update_activity();
    }
    jw_put(&j, "]}");
    jw_flush(&j);
    free(wxn);
    free(days);
    if (j.err != ESP_OK) {
        return ESP_FAIL;            /* client gone: closes the connection */
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* ---- GET /api/logs/<day>/<file> ---------------------------------------------------------- */
static esp_err_t send_file(httpd_req_t *req, const char *day, const char *file)
{
    char path[PATH_MAX_LOG];
    struct stat st;
    if (!file_path(day, file, path, sizeof path) || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return reply(req, "404 Not Found", "Not found");
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return reply(req, "500 Internal Server Error", "The file could not be opened");
    }
    char *buf = malloc(CHUNK_BYTES);
    if (!buf) {
        fclose(f);
        return reply(req, "503 Service Unavailable", "Out of memory");
    }
    char cd[112];
    snprintf(cd, sizeof cd, "attachment; filename=\"%.15s-%.43s\"", day, file);
    bool is_wx = strncmp(file, WX_PREFIX, strlen(WX_PREFIX)) == 0;
    httpd_resp_set_type(req, is_wx ? (strstr(file, ".xml") ? "application/xml" : "text/plain; charset=utf-8")
                                   : strcmp(file, "n2k.candump") == 0 ? "text/plain; charset=utf-8"
                                                                      : "text/csv; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Disposition", cd);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    esp_err_t e = ESP_OK;
    size_t n;
    while (e == ESP_OK && (n = fread(buf, 1, CHUNK_BYTES, f)) > 0) {
        app_update_activity();
        e = httpd_resp_send_chunk(req, buf, n);
    }
    fclose(f);
    free(buf);
    if (e != ESP_OK) {
        return ESP_FAIL;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* ---- GET /api/logs/<day>.zip ------------------------------------------------------------- */
static int zip_sink(void *ctx, const void *data, size_t n)
{
    app_update_activity();
    return httpd_resp_send_chunk((httpd_req_t *)ctx, (const char *)data, n) == ESP_OK ? 0 : -1;
}

static esp_err_t send_zip(httpd_req_t *req, const char *day)
{
    char dir[PATH_MAX_LOG];
    snprintf(dir, sizeof dir, LOG_ROOT "/%.15s", day);
    struct stat dst;
    bool have[N_FILES] = {0};
    size_t nf = 0;
    if (stat(dir, &dst) == 0 && S_ISDIR(dst.st_mode)) {
        for (size_t k = 0; k < N_FILES; k++) {
            char p[PATH_MAX_LOG];
            snprintf(p, sizeof p, LOG_ROOT "/%.15s/%.15s", day, k_files[k]);
            struct stat st;
            have[k] = (stat(p, &st) == 0 && S_ISREG(st.st_mode));
            nf += have[k];
        }
    }
    char (*wxn)[WXNAME_MAX] = malloc(MAX_WX_FILES * WXNAME_MAX);
    size_t nw = wxn ? collect_wx(day, wxn, MAX_WX_FILES) : 0;
    nf += nw;
    if (nf == 0) {
        free(wxn);
        return reply(req, "404 Not Found", "No log files for this day");
    }

    zip_writer_t *w = malloc(sizeof *w);
    char *buf = malloc(CHUNK_BYTES);
    if (!w || !buf) {
        free(w);
        free(buf);
        free(wxn);
        return reply(req, "503 Service Unavailable", "Out of memory");
    }
    char cd[80];
    snprintf(cd, sizeof cd, "attachment; filename=\"%.15s.zip\"", day);
    httpd_resp_set_type(req, "application/zip");
    httpd_resp_set_hdr(req, "Content-Disposition", cd);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    int64_t t0 = esp_timer_get_time();
    zip_begin(w, zip_sink, req);
    zip_err_t ze = ZIP_OK;
    unsigned long long bytes = 0;
    for (size_t k = 0; k < N_FILES && ze == ZIP_OK; k++) {
        if (!have[k]) {
            continue;
        }
        char p[PATH_MAX_LOG];
        snprintf(p, sizeof p, LOG_ROOT "/%.15s/%.15s", day, k_files[k]);
        struct stat st;
        if (stat(p, &st) != 0) {
            ze = ZIP_ERR_SINK;
            break;
        }
        FILE *f = fopen(p, "rb");
        if (!f) {
            ze = ZIP_ERR_SINK;
            break;
        }
        struct tm tmv;
        time_t mt = st.st_mtime;
        localtime_r(&mt, &tmv);
        ze = zip_file_begin(w, k_files[k], zip_dos_time(tmv.tm_hour, tmv.tm_min, tmv.tm_sec),
                            zip_dos_date(tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday));
        size_t n;
        while (ze == ZIP_OK && (n = fread(buf, 1, CHUNK_BYTES, f)) > 0) {
            ze = zip_file_data(w, buf, n);
            bytes += n;
        }
        if (ze == ZIP_OK) {
            ze = zip_file_end(w);
        }
        fclose(f);
    }
    for (size_t k = 0; k < nw && ze == ZIP_OK; k++) {
        char p[PATH_MAX_LOG], zn[WXNAME_MAX + 8];
        struct stat st;
        snprintf(p, sizeof p, WX_ROOT "/%.15s/%.39s", day, wxn[k]);
        snprintf(zn, sizeof zn, "weather/%.39s", wxn[k]);
        FILE *f = stat(p, &st) == 0 ? fopen(p, "rb") : NULL;
        if (!f) {
            ze = ZIP_ERR_SINK;
            break;
        }
        struct tm tmv;
        time_t mt = st.st_mtime;
        localtime_r(&mt, &tmv);
        ze = zip_file_begin(w, zn, zip_dos_time(tmv.tm_hour, tmv.tm_min, tmv.tm_sec),
                            zip_dos_date(tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday));
        size_t n;
        while (ze == ZIP_OK && (n = fread(buf, 1, CHUNK_BYTES, f)) > 0) {
            ze = zip_file_data(w, buf, n);
            bytes += n;
        }
        if (ze == ZIP_OK) {
            ze = zip_file_end(w);
        }
        fclose(f);
    }
    if (ze == ZIP_OK) {
        ze = zip_finish(w);
    }
    free(buf);
    free(w);
    free(wxn);
    if (ze != ZIP_OK) {
        ESP_LOGE(TAG, "zip %s incomplete after %llu data bytes: error %d", day, bytes, (int)ze);
        return ESP_FAIL;            /* the connection is closed: the client sees a broken download */
    }
    ESP_LOGI(TAG, "zip %s: %u files, %llu data bytes in %.1f s", day, (unsigned)nf, bytes,
             (esp_timer_get_time() - t0) / 1e6);
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* ---- Dispatch: /api/logs/<day>/<file> and /api/logs/<day>.zip ----------------------------- */
static esp_err_t h_item(httpd_req_t *req)
{
    app_update_activity();
    if (strlen(req->uri) >= PATH_MAX_LOG) {
        return reply(req, "400 Bad Request", "Name too long");
    }
    char p[PATH_MAX_LOG];
    snprintf(p, sizeof p, "%s", req->uri);
    char *q = strchr(p, '?');
    if (q) {
        *q = 0;
    }
    if (strncmp(p, URI_PREFIX, strlen(URI_PREFIX)) != 0) {
        return reply(req, "404 Not Found", "Not found");
    }
    const char *rest = p + strlen(URI_PREFIX);
    if (!brd_sd_is_mounted()) {
        return reply(req, "503 Service Unavailable", "No SD card");
    }

    const char *slash = strchr(rest, '/');
    if (slash) {
        size_t dn = (size_t)(slash - rest);
        if (dn == 0 || dn >= DAY_MAX) {
            return reply(req, "400 Bad Request", "Bad day name");
        }
        char day[DAY_MAX];
        memcpy(day, rest, dn);
        day[dn] = 0;
        if (!day_ok(day)) {
            return reply(req, "400 Bad Request", "Bad day name");
        }
        if (!known_file(slash + 1)) {
            return reply(req, "400 Bad Request", "Not a log file");
        }
        return send_file(req, day, slash + 1);
    }

    size_t rn = strlen(rest);
    if (rn > 4 && strcmp(rest + rn - 4, ".zip") == 0) {
        if (rn - 4 >= DAY_MAX) {
            return reply(req, "400 Bad Request", "Bad day name");
        }
        char day[DAY_MAX];
        memcpy(day, rest, rn - 4);
        day[rn - 4] = 0;
        if (!day_ok(day)) {
            return reply(req, "400 Bad Request", "Bad day name");
        }
        return send_zip(req, day);
    }
    return reply(req, "400 Bad Request", "Use /api/logs/<day>/<file> or /api/logs/<day>.zip");
}

/* ---- O4 hook (app_update.c calls this when it starts the server) -------------------------- */
void app_update_register_handlers(httpd_handle_t server)
{
    static const httpd_uri_t uris[] = {
        {.uri = "/api/logs",   .method = HTTP_GET, .handler = h_list},
        {.uri = "/api/logs/*", .method = HTTP_GET, .handler = h_item},
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        httpd_register_uri_handler(server, &uris[i]);
    }
}

#if CONFIG_ND_UPDATE_TEST
/* ==== Self-test: scenario 5 of the test build (sdkconfig.updtest, app_update_test.c) ======
 * Over 127.0.0.1 (no radio): writes a small test day /sdcard/log/o4-test, then checks the
 * listing, a single file, the zip (size and end record) and the 400/404 rejects, and the
 * newest real day against the card. Removes the test day at the end. */
#include <unistd.h>

#include "lwip/sockets.h"

#define TEST_DAY   "o4-test"
#define TEST_NAV   20000
#define TEST_WIND  100

typedef struct {
    int      s;
    uint8_t  b[1024];
    size_t   p, n;
} rdr_t;

typedef struct {
    size_t   n;             /* decoded body bytes */
    uint32_t crc;
    char    *keep;          /* optional capture of the first keep_cap-1 body bytes */
    size_t   keep_cap, keep_n;
    uint8_t  tail[22];      /* last 22 body bytes (the zip end record) */
    size_t   tail_n;
} acc_t;

static int checks_run, checks_ok;

static void check(const char *what, bool ok)
{
    checks_run++;
    checks_ok += ok ? 1 : 0;
    ESP_LOGI(TAG, "%s %s", ok ? "PASS" : "FAIL", what);
}

static void pattern_fill(uint8_t *b, size_t off, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        b[i] = (uint8_t)((off + i) * 31 + 7);
    }
}

static bool write_pattern(const char *path, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        return false;
    }
    uint8_t b[1024];
    bool ok = true;
    for (size_t off = 0; off < n && ok; off += sizeof b) {
        size_t k = n - off < sizeof b ? n - off : sizeof b;
        pattern_fill(b, off, k);
        ok = fwrite(b, 1, k, f) == k;
    }
    return fclose(f) == 0 && ok;
}

static void acc_add(acc_t *a, const uint8_t *p, size_t k)
{
    a->n += k;
    a->crc = zip_crc32_update(a->crc, p, k);
    if (a->keep) {
        size_t room = a->keep_cap - 1 - a->keep_n;
        size_t c = k < room ? k : room;
        memcpy(a->keep + a->keep_n, p, c);
        a->keep_n += c;
        a->keep[a->keep_n] = 0;
    }
    uint8_t tmp[44];
    size_t t = a->tail_n;
    if (k >= 22) {
        memcpy(a->tail, p + k - 22, 22);
        a->tail_n = 22;
        return;
    }
    memcpy(tmp, a->tail, t);
    memcpy(tmp + t, p, k);
    size_t tot = t + k;
    size_t start = tot > 22 ? tot - 22 : 0;
    a->tail_n = tot - start;
    memcpy(a->tail, tmp + start, a->tail_n);
}

static int rd_fill(rdr_t *r)
{
    int k = recv(r->s, r->b, sizeof r->b, 0);
    r->p = 0;
    r->n = k > 0 ? (size_t)k : 0;
    return k > 0 ? 0 : -1;
}

static int rd_byte(rdr_t *r)
{
    if (r->p >= r->n && rd_fill(r) != 0) {
        return -1;
    }
    return r->b[r->p++];
}

/* Reads one line (CR LF stripped). Returns its length, or -1 at end of connection. */
static int rd_line(rdr_t *r, char *out, size_t cap)
{
    size_t k = 0;
    for (;;) {
        int c = rd_byte(r);
        if (c < 0) {
            out[k] = 0;
            return k ? (int)k : -1;
        }
        if (c == '\n') {
            if (k && out[k - 1] == '\r') {
                k--;
            }
            out[k] = 0;
            return (int)k;
        }
        if (k + 1 < cap) {
            out[k++] = (char)c;
        }
    }
}

/* GET over 127.0.0.1, Connection: close. Decodes a chunked body (or reads to close) into `a`.
 * Returns the HTTP status (or -1) and sets *chunked. */
static int http_get(const char *path, acc_t *a, bool *chunked)
{
    *chunked = false;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(80), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (s < 0 || connect(s, (struct sockaddr *)&addr, sizeof addr) != 0) {
        if (s >= 0) {
            close(s);
        }
        return -1;
    }
    struct timeval tv = {.tv_sec = 60};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char req[256];
    int hl = snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: 192.168.4.1\r\nConnection: close\r\n\r\n", path);
    send(s, req, (size_t)hl, 0);

    rdr_t *r = malloc(sizeof *r);
    char line[200];
    int status = -1;
    long clen = -1;
    bool first = true;
    if (r) {
        r->s = s;
        r->p = r->n = 0;
        for (;;) {
            int k = rd_line(r, line, sizeof line);
            if (k <= 0) {
                break;                              /* end of the headers (or the connection) */
            }
            if (first) {
                sscanf(line, "HTTP/1.1 %d", &status);
                first = false;
            } else if (strstr(line, "Transfer-Encoding: chunked")) {
                *chunked = true;
            } else if (strncmp(line, "Content-Length:", 15) == 0) {
                clen = (long)strtol(line + 15, NULL, 10);
            }
        }
        bool more = true;
        if (*chunked) {
            while (more) {
                int k = rd_line(r, line, sizeof line);
                if (k < 0) {
                    break;
                }
                size_t left = strtoul(line, NULL, 16);
                if (left == 0) {
                    break;                          /* last chunk; trailers are not read */
                }
                while (left > 0) {
                    if (r->p >= r->n && rd_fill(r) != 0) {
                        more = false;
                        break;
                    }
                    size_t take = r->n - r->p;
                    if (take > left) {
                        take = left;
                    }
                    acc_add(a, r->b + r->p, take);
                    r->p += take;
                    left -= take;
                }
                if (more) {
                    rd_line(r, line, sizeof line);  /* CRLF after the chunk data */
                }
            }
        } else {
            /* Content-Length (error replies): stop after it, the server keeps the socket briefly */
            long got = 0;
            for (;;) {
                if (clen >= 0 && got >= clen) {
                    break;
                }
                if (r->p >= r->n && rd_fill(r) != 0) {
                    break;
                }
                size_t take = r->n - r->p;
                if (clen >= 0 && got + (long)take > clen) {
                    take = (size_t)(clen - got);
                }
                acc_add(a, r->b + r->p, take);
                r->p += take;
                got += (long)take;
            }
        }
        free(r);
    }
    close(s);
    return status;
}

/* Reads a small text or binary capture of the listing response. */
static void show(const char *what, const char *txt)
{
    ESP_LOGI(TAG, "%s: %.900s", what, txt);
}

static bool card_size(const char *path, unsigned long long *size)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;
    }
    *size = (unsigned long long)st.st_size;
    return true;
}

void app_update_logs_selftest(void)
{
    ESP_LOGW(TAG, "O4 SELF-TEST: start");
    checks_run = checks_ok = 0;
    mkdir(LOG_ROOT, 0777);
    mkdir(LOG_ROOT "/" TEST_DAY, 0777);
    check("write test files", write_pattern(LOG_ROOT "/" TEST_DAY "/nav.csv", TEST_NAV) &&
                              write_pattern(LOG_ROOT "/" TEST_DAY "/wind.csv", TEST_WIND) &&
                              write_pattern(LOG_ROOT "/" TEST_DAY "/engine.csv", 0));

    /* 1. listing */
    char *txt = malloc(65536);   /* listing incl. weather files of several days */
    acc_t a = {0};
    a.keep = txt;
    a.keep_cap = 65536;
    bool chunked = false;
    int st = http_get("/api/logs", &a, &chunked);
    if (txt) {
        txt[a.keep_n] = 0;
    }
    check("GET /api/logs is 200 and chunked", st == 200 && chunked);
    show("listing", txt ? txt : "");
    check("listing has the test day with nav.csv 20000 and wind.csv 100",
          txt && strstr(txt, "\"day\":\"" TEST_DAY "\"") &&
          strstr(txt, "{\"name\":\"nav.csv\",\"size\":20000}") &&
          strstr(txt, "{\"name\":\"wind.csv\",\"size\":100}") &&
          strstr(txt, "{\"name\":\"engine.csv\",\"size\":0}"));

    /* card vs listing: every valid day folder appears, and the newest real day's files match */
    size_t nd = 0;
    char *days = collect_days(&nd);
    size_t listed = 0;
    for (const char *p = txt; txt && (p = strstr(p, "\"day\":\"")) != NULL; p += 7) {
        listed++;
    }
    check("listing shows every day folder on the card", days && txt && listed == nd);
    char real[DAY_MAX] = "";
    for (size_t i = 0; days && i < nd; i++) {
        if (strcmp(days + i * DAY_MAX, TEST_DAY) != 0) {
            snprintf(real, sizeof real, "%s", days + i * DAY_MAX);
            break;
        }
    }
    ESP_LOGI(TAG, "%u day folder(s) on the card; newest real day: %s", (unsigned)nd, real[0] ? real : "(none)");
    bool sizes_ok = real[0] != 0;
    for (size_t k = 0; real[0] && k < N_FILES; k++) {
        char p[PATH_MAX_LOG];
        snprintf(p, sizeof p, LOG_ROOT "/%s/%s", real, k_files[k]);
        unsigned long long sz;
        if (card_size(p, &sz)) {
            char frag[80];
            snprintf(frag, sizeof frag, "{\"name\":\"%s\",\"size\":%llu}", k_files[k], sz);
            sizes_ok = sizes_ok && txt != NULL && strstr(txt, frag) != NULL;
            ESP_LOGI(TAG, "card %s/%s = %llu bytes", real, k_files[k], sz);
        }
    }
    check("listing sizes match the card for the newest real day", sizes_ok);
    free(days);
    free(txt);

    /* 2. single files */
    uint32_t pat_crc;
    {
        uint8_t *pat = malloc(TEST_NAV);
        pattern_fill(pat, 0, TEST_NAV);
        pat_crc = zip_crc32(pat, TEST_NAV);
        free(pat);
    }
    acc_t f1 = {0};
    st = http_get("/api/logs/" TEST_DAY "/nav.csv", &f1, &chunked);
    check("single file: 200, chunked, 20000 bytes, CRC matches the written data",
          st == 200 && chunked && f1.n == TEST_NAV && f1.crc == pat_crc);
    acc_t f2 = {0};
    st = http_get("/api/logs/" TEST_DAY "/engine.csv", &f2, &chunked);
    check("single empty file: 200 with 0 bytes", st == 200 && f2.n == 0);
    if (real[0]) {
        char p[PATH_MAX_LOG], url[PATH_MAX_LOG];
        snprintf(p, sizeof p, LOG_ROOT "/%s/nav.csv", real);
        unsigned long long sz = 0;
        if (card_size(p, &sz)) {
            snprintf(url, sizeof url, "/api/logs/%s/nav.csv", real);
            acc_t f3 = {0};
            int64_t t0 = esp_timer_get_time();
            st = http_get(url, &f3, &chunked);
            double secs = (esp_timer_get_time() - t0) / 1e6;
            ESP_LOGI(TAG, "real file %s: %u bytes in %.1f s (%.0f KB/s)", url, (unsigned)f3.n, secs,
                     f3.n / 1024.0 / (secs > 0 ? secs : 1));
            check("real nav.csv streamed: byte count equals the card", st == 200 && f3.n == sz);
        } else {
            ESP_LOGI(TAG, "no real nav.csv in %s: skipped", real);
        }
    }

    /* 3. zip of the test day: size and end record */
    const char *names[] = {"nav.csv", "wind.csv", "engine.csv"};
    uint64_t sizes[] = {TEST_NAV, TEST_WIND, 0};
    acc_t z = {0};
    z.keep = malloc(64);
    z.keep_cap = 64;
    st = http_get("/api/logs/" TEST_DAY ".zip", &z, &chunked);
    uint64_t want = zip_expected_size(3, names, sizes);
    int count = z.tail_n == 22 ? z.tail[10] | (z.tail[11] << 8) : -1;
    check("zip of the test day: 200, size = predicted archive size", st == 200 && z.n == want);
    check("zip: starts with PK 03 04 and ends with the end record (3 entries)",
          z.keep_n >= 4 && (uint8_t)z.keep[0] == 'P' && (uint8_t)z.keep[1] == 'K' && (uint8_t)z.keep[2] == 3 &&
          (uint8_t)z.keep[3] == 4 && z.tail[0] == 'P' && z.tail[1] == 'K' && z.tail[2] == 5 && z.tail[3] == 6 &&
          count == 3);
    free(z.keep);
    if (real[0]) {
        /* zip of the newest real day: size from the card */
        char url[PATH_MAX_LOG];
        snprintf(url, sizeof url, "/api/logs/%s.zip", real);
        const char *rn[N_FILES];
        uint64_t rs[N_FILES];
        size_t rc = 0;
        for (size_t k = 0; k < N_FILES; k++) {
            char p[PATH_MAX_LOG];
            snprintf(p, sizeof p, LOG_ROOT "/%s/%s", real, k_files[k]);
            unsigned long long sz;
            if (card_size(p, &sz)) {
                rn[rc] = k_files[k];
                rs[rc] = sz;
                rc++;
            }
        }
        acc_t rz = {0};
        int64_t t0 = esp_timer_get_time();
        st = http_get(url, &rz, &chunked);
        double secs = (esp_timer_get_time() - t0) / 1e6;
        ESP_LOGI(TAG, "real zip %s: %u bytes in %.1f s (%.0f KB/s), %u files", url, (unsigned)rz.n, secs,
                 rz.n / 1024.0 / (secs > 0 ? secs : 1), (unsigned)rc);
        check("zip of the newest real day: 200, size = predicted from the card",
              st == 200 && rz.n == zip_expected_size(rc, rn, rs));
    }

    /* 3b. weather files (wave 6): newest day folder under /sdcard/weather: one file and the day's ZIP */
    {
        char wday[DAY_MAX] = "";
        DIR *wd = opendir(WX_ROOT);
        struct dirent *we;
        while (wd && (we = readdir(wd)) != NULL) {
            if (strlen(we->d_name) < DAY_MAX && wx_day_parse(we->d_name, NULL) && strcmp(we->d_name, wday) > 0) {
                snprintf(wday, sizeof wday, "%s", we->d_name);
            }
        }
        if (wd) {
            closedir(wd);
        }
        char (*wxn)[WXNAME_MAX] = wday[0] ? malloc(MAX_WX_FILES * WXNAME_MAX) : NULL;
        size_t nw = wxn ? collect_wx(wday, wxn, MAX_WX_FILES) : 0;
        if (nw == 0) {
            ESP_LOGI(TAG, "no weather files on the card: weather checks skipped");
        } else {
            char p[PATH_MAX_LOG], url[PATH_MAX_LOG];
            unsigned long long sz = 0;
            snprintf(p, sizeof p, WX_ROOT "/%s/%s", wday, wxn[0]);
            snprintf(url, sizeof url, "/api/logs/%s/" WX_PREFIX "%s", wday, wxn[0]);
            acc_t wf = {0};
            st = http_get(url, &wf, &chunked);
            ESP_LOGI(TAG, "weather day %s: %u file(s); %s = %u bytes", wday, (unsigned)nw, wxn[0], (unsigned)wf.n);
            check("weather file: 200 and the byte count equals the card", st == 200 && card_size(p, &sz) && wf.n == sz);
            const char **zn = malloc((N_FILES + nw) * sizeof *zn);
            uint64_t *zs = malloc((N_FILES + nw) * sizeof *zs);
            char (*zb)[WXNAME_MAX + 8] = malloc(nw * sizeof *zb);
            size_t zc = 0;
            for (size_t k = 0; zn && zs && k < N_FILES; k++) {
                snprintf(p, sizeof p, LOG_ROOT "/%s/%s", wday, k_files[k]);
                if (card_size(p, &sz)) {
                    zn[zc] = k_files[k];
                    zs[zc++] = sz;
                }
            }
            for (size_t k = 0; zn && zs && zb && k < nw; k++) {
                snprintf(p, sizeof p, WX_ROOT "/%s/%s", wday, wxn[k]);
                snprintf(zb[k], sizeof zb[k], "weather/%s", wxn[k]);
                if (card_size(p, &sz)) {
                    zn[zc] = zb[k];
                    zs[zc++] = sz;
                }
            }
            snprintf(url, sizeof url, "/api/logs/%s.zip", wday);
            acc_t wz = {0};
            int64_t t0 = esp_timer_get_time();
            st = (zn && zs && zb) ? http_get(url, &wz, &chunked) : 0;
            ESP_LOGI(TAG, "weather day zip %s: %u bytes in %.1f s, %u entries", url, (unsigned)wz.n,
                     (esp_timer_get_time() - t0) / 1e6, (unsigned)zc);
            check("zip of the newest weather day: 200, size = predicted from the card (log + weather files)",
                  st == 200 && wz.n == zip_expected_size(zc, zn, zs));
            free(zn);
            free(zs);
            free(zb);
        }
        free(wxn);
    }

    /* 4. rejects */
    acc_t e1 = {0}, e2 = {0}, e3 = {0}, e4 = {0}, e5 = {0}, e6 = {0};
    check("reject: ../ in the day name -> 400", http_get("/api/logs/../x", &e1, &chunked) == 400);
    check("reject: file not in the list -> 400", http_get("/api/logs/" TEST_DAY "/secret.txt", &e2, &chunked) == 400);
    check("reject: no file and no .zip -> 400", http_get("/api/logs/" TEST_DAY, &e3, &chunked) == 400);
    check("reject: unknown day -> 404", http_get("/api/logs/1999-01-01/nav.csv", &e4, &chunked) == 404);
    check("reject: unknown day zip -> 404", http_get("/api/logs/1999-01-01.zip", &e5, &chunked) == 404);
    check("reject: path traversal in the file name -> 400",
          http_get("/api/logs/" TEST_DAY "/..%2fnav.csv", &e6, &chunked) == 400);
    acc_t w1 = {0};
    check("single file wind.csv still served after the rejects",
          http_get("/api/logs/" TEST_DAY "/wind.csv", &w1, &chunked) == 200 && w1.n == TEST_WIND);

    /* 5. clean up */
    unlink(LOG_ROOT "/" TEST_DAY "/nav.csv");
    unlink(LOG_ROOT "/" TEST_DAY "/wind.csv");
    unlink(LOG_ROOT "/" TEST_DAY "/engine.csv");
    rmdir(LOG_ROOT "/" TEST_DAY);
    ESP_LOGW(TAG, "O4 SELF-TEST: %d of %d checks PASS (test day removed)", checks_ok, checks_run);
}
#endif /* CONFIG_ND_UPDATE_TEST */
