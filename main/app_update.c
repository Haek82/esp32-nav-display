/* Firmware update mode (wave 5, O3). See app_update.h. */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "app.h"
#include "app_cfg.h"
#include "app_ota.h"
#include "app_update.h"
#include "brd.h"
#include "fwu.h"
#include "log_sd.h"
#include "sdkconfig.h"
#include "set.h"
#include "ui.h"

static const char *TAG = "update";

#define AP_CHANNEL     6
#define AP_MAX_CLIENTS 2
#define CHUNK_BYTES    8192
#define RECV_RETRIES   6          /* consecutive 10 s recv timeouts before an upload is abandoned */
#define DRAIN_MAX      (8u * 1024u * 1024u)
#define IDLE_TIMEOUT_MS (CONFIG_ND_UPDATE_IDLE_S * 1000u)
#define UNDERWAY_MS    0.5144     /* 1 kn in m/s */
#define KNOTS          1.943844

extern const uint8_t maint_html_start[] asm("_binary_maintenance_html_start");
extern const uint8_t maint_html_end[]   asm("_binary_maintenance_html_end");

/* ---- Flag in RTC memory --------------------------------------------------------------------
 * RTC_NOINIT survives esp_restart() but is random after power-on. A magic pair plus the reset
 * reason (software reset) makes a random value harmless; the flag is cleared at once on boot. */
#define FLAG_MAGIC 0x55D47E4Fu
static RTC_NOINIT_ATTR uint32_t s_flag[2];

bool app_update_boot_take_flag(void)
{
    bool set = (s_flag[0] == FLAG_MAGIC && s_flag[1] == ~FLAG_MAGIC && esp_reset_reason() == ESP_RST_SW);
    s_flag[0] = s_flag[1] = 0;
    return set;
}

/* ---- Normal mode: refusal and entry -------------------------------------------------------- */
const char *app_update_refusal(double sog_ms, char *buf, size_t n)
{
    app_ota_info_t oi;
    app_ota_get_info(&oi);
    if (oi.pending_verify) {
        snprintf(buf, n, "Not possible yet: the new firmware is still being checked (about 60 s after start).");
        return buf;
    }
    if (!isnan(sog_ms) && sog_ms > UNDERWAY_MS) {
        snprintf(buf, n, "Not possible while underway (SOG %.1f kn, limit 1 kn).", sog_ms * KNOTS);
        return buf;
    }
    return NULL;
}

void app_update_enter(void)
{
    ESP_LOGW(TAG, "entering update mode: saving state and restarting");
    app_lock();
    eng_persist_t ep = eng_get_persist(&g_app.eng);
    app_unlock();
    app_cfg_save_engine(&ep);
    set_flush(nd_now_ms(), true);
    if (g_app.sd_ok) {
        log_sd_stop();      /* flushes the open files */
    }
    s_flag[0] = FLAG_MAGIC;
    s_flag[1] = ~FLAG_MAGIC;
    esp_restart();
}

/* ---- State shared between the HTTP task, the monitor task and the UI --------------------- */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static app_update_status_t s_st;
static volatile uint32_t s_last_act_ms;
static volatile bool s_cancel_req;
static httpd_handle_t s_httpd;
static esp_timer_handle_t s_restart_timer;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* Slot info is read from flash once and cached: it cannot change while update mode runs, and
 * reading otadata (an MMU mapping) while an upload is verifying the image could make that fail. */
static app_ota_info_t s_slot_info;
static bool s_slot_info_ok;

void app_update_get_slot_info(app_ota_info_t *out)
{
    portENTER_CRITICAL(&s_mux);
    bool ok = s_slot_info_ok;
    if (ok) *out = s_slot_info;
    portEXIT_CRITICAL(&s_mux);
    if (!ok) {
        app_ota_info_t tmp;
        app_ota_get_info(&tmp);          /* takes the otadata lock; two first callers just both read */
        portENTER_CRITICAL(&s_mux);
        s_slot_info = tmp;
        s_slot_info_ok = true;
        portEXIT_CRITICAL(&s_mux);
        *out = tmp;
    }
}

void app_update_activity(void) { s_last_act_ms = now_ms(); }

void app_update_get_status(app_update_status_t *out)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_st;
    portEXIT_CRITICAL(&s_mux);
    out->idle_left_s = fwu_idle_left_s(s_last_act_ms, now_ms(), IDLE_TIMEOUT_MS);
}

bool app_update_cancel(void)
{
    bool ok;
    portENTER_CRITICAL(&s_mux);
    ok = (s_st.state != APP_UPD_UPLOADING);
    portEXIT_CRITICAL(&s_mux);
    if (ok) {
        s_cancel_req = true;
    }
    return ok;
}

static void st_set_error(const char *msg)
{
    portENTER_CRITICAL(&s_mux);
    snprintf(s_st.error, sizeof s_st.error, "%s", msg);
    portEXIT_CRITICAL(&s_mux);
}

/* ---- JSON helper ------------------------------------------------------------------------ */
/* Append a JSON string literal (quotes added), non-printable and quote characters replaced. */
static int json_str(char *dst, size_t n, const char *s)
{
    size_t k = 0;
    if (n < 3) return 0;
    dst[k++] = '"';
    for (; *s && k + 2 < n; s++) {
        unsigned char c = (unsigned char)*s;
        dst[k++] = (c < 0x20 || c > 0x7E || c == '"' || c == '\\') ? '?' : (char)c;
    }
    dst[k++] = '"';
    dst[k] = 0;
    return (int)k;
}

/* ---- HTTP handlers ------------------------------------------------------------------------ */
static esp_err_t h_root(httpd_req_t *req)
{
    app_update_activity();
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    /* The embedded file is NUL-terminated (EMBED_TXTFILES): the last byte is not content. */
    return httpd_resp_send(req, (const char *)maint_html_start, (ssize_t)(maint_html_end - maint_html_start - 1));
}

static esp_err_t h_status(httpd_req_t *req)
{
    app_update_activity();
    app_update_status_t st;
    app_update_get_status(&st);
    app_ota_info_t oi;
    app_update_get_slot_info(&oi);
    static const char *const names[] = {"waiting", "uploading", "done"};
    unsigned pct = st.bytes_total ? (unsigned)((uint64_t)st.bytes_done * 100u / st.bytes_total) : 0;

    char ver[48], ov[48], err[128], nv[48], buf[640];
    json_str(ver, sizeof ver, oi.version);
    json_str(ov, sizeof ov, oi.other_version);
    json_str(err, sizeof err, st.error);
    json_str(nv, sizeof nv, st.new_version);
    snprintf(buf, sizeof buf,
             "{\"state\":\"%s\",\"progress\":%u,\"bytes\":%u,\"total\":%u,\"error\":%s,\"new_version\":%s,"
             "\"version\":%s,\"slot\":\"%s\",\"other_slot\":\"%s\",\"other_version\":%s,\"other_valid\":%s,"
             "\"idle_left\":%u,\"clients\":%d}",
             names[st.state], pct, (unsigned)st.bytes_done, (unsigned)st.bytes_total, err, nv,
             ver, app_ota_slot_letter(oi.running_slot), app_ota_slot_letter(oi.other_slot), ov,
             oi.other_valid ? "true" : "false", (unsigned)st.idle_left_s, st.clients);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, buf);
}

static esp_err_t h_cancel(httpd_req_t *req)
{
    app_update_activity();
    httpd_resp_set_type(req, "application/json");
    if (!app_update_cancel()) {
        httpd_resp_set_status(req, "409 Conflict");
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"An upload is running\"}");
    }
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static void restart_cb(void *arg)
{
    (void)arg;
    ESP_LOGW(TAG, "restarting into the new firmware");
    brd_sd_unmount();
    esp_restart();
}

static void send_upload_result(httpd_req_t *req, bool ok, const char *msg)
{
    char esc[140], buf[200];
    json_str(esc, sizeof esc, msg);
    snprintf(buf, sizeof buf, "{\"ok\":%s,\"error\":%s}", ok ? "true" : "false", ok ? "\"\"" : esc);
    httpd_resp_set_type(req, "application/json");
    if (!ok) {
        httpd_resp_set_status(req, "400 Bad Request");
    }
    httpd_resp_sendstr(req, buf);
}

/* Read and throw away the rest of a rejected upload so the browser sees our answer. */
static void drain(httpd_req_t *req, uint8_t *buf, size_t already)
{
    size_t left = req->content_len > already ? req->content_len - already : 0;
    if (left > DRAIN_MAX) {
        return;     /* too much: the answer is sent and the connection is closed by the caller */
    }
    int idle = 0;
    while (left > 0 && idle < 3) {
        int r = httpd_req_recv(req, (char *)buf, left < CHUNK_BYTES ? left : CHUNK_BYTES);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            idle++;
            continue;
        }
        if (r <= 0) {
            return;
        }
        idle = 0;
        left -= (size_t)r;
        app_update_activity();
    }
}

/* Fail an upload: state back to waiting with a reason; nothing was or will be booted.
 * `wipe` = slot that was (partly) written: its first sector is erased so a half image is never
 * listed as "valid" on the display (the bootloader would reject it anyway; otadata is untouched). */
static void upload_fail(httpd_req_t *req, esp_ota_handle_t h, bool have_h, const esp_partition_t *wipe,
                        const char *why)
{
    if (have_h) {
        esp_ota_abort(h);
    }
    if (wipe) {
        esp_partition_erase_range(wipe, 0, 4096);
        portENTER_CRITICAL(&s_mux);
        s_slot_info_ok = false;     /* the other slot is empty now: re-read it for the display */
        portEXIT_CRITICAL(&s_mux);
    }
    ESP_LOGE(TAG, "upload rejected: %s", why);
    portENTER_CRITICAL(&s_mux);
    s_st.state = APP_UPD_WAITING;
    snprintf(s_st.error, sizeof s_st.error, "%s", why);
    s_st.bytes_done = 0;
    portEXIT_CRITICAL(&s_mux);
    app_update_activity();
    send_upload_result(req, false, why);
    httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));   /* never reuse a half-read connection */
}

static esp_err_t h_firmware(httpd_req_t *req)
{
    app_update_activity();
    size_t total = req->content_len;

    bool busy;
    portENTER_CRITICAL(&s_mux);
    busy = (s_st.state != APP_UPD_WAITING);
    if (!busy) {
        s_st.state = APP_UPD_UPLOADING;
        s_st.bytes_done = 0;
        s_st.bytes_total = (uint32_t)total;
        s_st.error[0] = 0;
        s_st.new_version[0] = 0;
    }
    portEXIT_CRITICAL(&s_mux);
    if (busy) {
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_set_type(req, "application/json");
        httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
        return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"Another upload is running or finished\"}");
    }

    uint8_t *buf = heap_caps_malloc(CHUNK_BYTES, MALLOC_CAP_8BIT);
    const esp_partition_t *slot = esp_ota_get_next_update_partition(NULL);
    if (!buf || !slot) {
        upload_fail(req, 0, false, NULL, !buf ? "Out of memory" : "No inactive firmware slot");
        free(buf);
        return ESP_OK;
    }
    ESP_LOGI(TAG, "upload: %u bytes into %s (%u KB slot)", (unsigned)total, slot->label,
             (unsigned)(slot->size / 1024));

    /* 1. The first bytes decide everything; nothing is written before they pass. */
    size_t hdr_n = total < FWU_HEADER_BYTES ? total : FWU_HEADER_BYTES, got = 0;
    int idle = 0;
    while (got < hdr_n && idle < RECV_RETRIES) {
        int r = httpd_req_recv(req, (char *)buf + got, hdr_n - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            idle++;
            continue;
        }
        if (r <= 0) {
            upload_fail(req, 0, false, NULL, "The connection was lost");
            free(buf);
            return ESP_OK;
        }
        got += (size_t)r;
    }
    fwu_info_t info;
    fwu_result_t fr = fwu_check_header(buf, got, total, slot->size, &info);
    if (fr != FWU_OK) {
        drain(req, buf, got);
        upload_fail(req, 0, false, NULL, fwu_result_text(fr));
        free(buf);
        return ESP_OK;
    }
    portENTER_CRITICAL(&s_mux);
    snprintf(s_st.new_version, sizeof s_st.new_version, "%s", info.version);
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "header ok: %s v%s built %s %s", info.project, info.version, info.date, info.time);

    /* 2. Stream into the inactive slot (sectors are erased as the write advances). */
    esp_ota_handle_t h;
    esp_err_t e = esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &h);
    if (e != ESP_OK) {
        upload_fail(req, 0, false, slot, "Could not open the firmware slot for writing");
        free(buf);
        return ESP_OK;
    }
    e = esp_ota_write(h, buf, got);
    size_t done = got;
    idle = 0;
    int64_t t0 = esp_timer_get_time();
    unsigned last_pct_log = 0;
    while (e == ESP_OK && done < total) {
        size_t want = total - done < CHUNK_BYTES ? total - done : CHUNK_BYTES;
        int r = httpd_req_recv(req, (char *)buf, want);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++idle >= RECV_RETRIES) {
                upload_fail(req, h, true, slot, "The upload stopped (no data for 60 s)");
                free(buf);
                return ESP_OK;
            }
            continue;
        }
        if (r <= 0) {
            upload_fail(req, h, true, slot, "The connection was lost during the upload");
            free(buf);
            return ESP_OK;
        }
        idle = 0;
        e = esp_ota_write(h, buf, (size_t)r);
        done += (size_t)r;
        portENTER_CRITICAL(&s_mux);
        s_st.bytes_done = (uint32_t)done;
        portEXIT_CRITICAL(&s_mux);
        app_update_activity();
        unsigned pct = (unsigned)((uint64_t)done * 100u / total);
        if (pct >= last_pct_log + 25) {
            last_pct_log = pct;
            ESP_LOGI(TAG, "upload %u %% (%u of %u KB), internal free %u B", pct, (unsigned)(done / 1024),
                     (unsigned)(total / 1024), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        }
    }
    free(buf);
    if (e != ESP_OK) {
        upload_fail(req, h, true, slot, "Writing to flash failed");
        return ESP_OK;
    }

    /* 3. esp_ota_end() checks the whole image (segment layout, checksum, SHA-256 if appended):
     * a truncated or damaged file fails here and the boot partition stays untouched. */
    app_ota_lock();             /* image verification maps flash: keep the UI tick away from otadata meanwhile */
    e = esp_ota_end(h);
    app_ota_unlock();
    if (e != ESP_OK) {
        upload_fail(req, 0, false, slot, e == ESP_ERR_OTA_VALIDATE_FAILED
                                       ? "The firmware file is damaged or incomplete (checksum failed)"
                                       : "The firmware could not be verified");
        return ESP_OK;
    }
    app_ota_lock();
    e = esp_ota_set_boot_partition(slot);
    app_ota_unlock();
    if (e != ESP_OK) {
        upload_fail(req, 0, false, slot, "Could not select the new firmware for the next start");
        return ESP_OK;
    }
    ESP_LOGW(TAG, "update OK: v%s written to %s in %.1f s; restarting in 3 s", info.version, slot->label,
             (esp_timer_get_time() - t0) / 1e6);
    portENTER_CRITICAL(&s_mux);
    s_st.state = APP_UPD_DONE;
    s_st.bytes_done = s_st.bytes_total;
    portEXIT_CRITICAL(&s_mux);
    send_upload_result(req, true, "");
    esp_timer_start_once(s_restart_timer, 3000 * 1000);
    return ESP_OK;
}

/* Anything else (captive-portal probes of phones, favicon): back to the page. */
static esp_err_t h_404(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    app_update_activity();
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    return httpd_resp_send(req, NULL, 0);
}

__attribute__((weak)) void app_update_register_handlers(httpd_handle_t server) { (void)server; }

static bool start_httpd(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.core_id = 0;                 /* keep the UI core (1) free */
    cfg.max_open_sockets = 4;
    cfg.max_uri_handlers = 24;
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 10;
    cfg.send_wait_timeout = 10;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    if (httpd_start(&s_httpd, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server did not start");
        return false;
    }
    static const httpd_uri_t uris[] = {
        {.uri = "/",             .method = HTTP_GET,  .handler = h_root},
        {.uri = "/api/status",   .method = HTTP_GET,  .handler = h_status},
        {.uri = "/api/firmware", .method = HTTP_POST, .handler = h_firmware},
        {.uri = "/api/cancel",   .method = HTTP_POST, .handler = h_cancel},
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        httpd_register_uri_handler(s_httpd, &uris[i]);
    }
    httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, h_404);
    app_update_register_handlers(s_httpd);   /* O4: log download */
    ESP_LOGI(TAG, "HTTP server up on port 80");
    return true;
}

/* ---- Wi-Fi access point --------------------------------------------------------------------- */
static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        const wifi_event_ap_staconnected_t *e = data;
        portENTER_CRITICAL(&s_mux);
        s_st.clients++;
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGI(TAG, "station connected " MACSTR " (aid %d)", MAC2STR(e->mac), e->aid);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        const wifi_event_ap_stadisconnected_t *e = data;
        portENTER_CRITICAL(&s_mux);
        if (s_st.clients > 0) s_st.clients--;
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGI(TAG, "station disconnected " MACSTR, MAC2STR(e->mac));
    } else if (base == IP_EVENT && id == IP_EVENT_AP_STAIPASSIGNED) {
        const ip_event_ap_staipassigned_t *e = data;
        portENTER_CRITICAL(&s_mux);
        s_st.last_client_ip = e->ip.addr;
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGI(TAG, "station got IP " IPSTR, IP2STR(&e->ip));
    }
}

static void log_mem(const char *what)
{
    ESP_LOGI(TAG, "MEM %s: internal free %u B (largest %u B, min ever %u B), PSRAM free %u B", what,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static bool start_wifi(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    char ssid[FWU_SSID_BUF], pw[FWU_PASSWORD_BUF];
    fwu_ssid_from_mac(mac, ssid);
    fwu_gen_password(esp_random, pw);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *ap = esp_netif_create_default_wifi_ap();   /* 192.168.4.1/24, DHCP server */
    wifi_init_config_t wic = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t e = esp_wifi_init(&wic);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(e));
        return false;
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);   /* never write the network to NVS */
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, wifi_event, NULL));

    wifi_config_t wc = {0};
    snprintf((char *)wc.ap.ssid, sizeof wc.ap.ssid, "%s", ssid);
    wc.ap.ssid_len = (uint8_t)strlen(ssid);
    snprintf((char *)wc.ap.password, sizeof wc.ap.password, "%s", pw);
    wc.ap.channel = AP_CHANNEL;
    wc.ap.max_connection = AP_MAX_CLIENTS;
    wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    wc.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
    wc.ap.beacon_interval = 100;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wc));
    esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
    ESP_ERROR_CHECK(esp_wifi_start());

    esp_netif_ip_info_t ip;
    esp_netif_get_ip_info(ap, &ip);
    portENTER_CRITICAL(&s_mux);
    snprintf(s_st.ssid, sizeof s_st.ssid, "%s", ssid);
    snprintf(s_st.password, sizeof s_st.password, "%s", pw);
    snprintf(s_st.ip, sizeof s_st.ip, IPSTR, IP2STR(&ip.ip));
    portEXIT_CRITICAL(&s_mux);
    /* The password is shown on the display only; it is deliberately not logged. */
    ESP_LOGI(TAG, "access point up: SSID %s, WPA2, channel %d, max %d clients, address %s", ssid, AP_CHANNEL,
             AP_MAX_CLIENTS, s_st.ip);
    return true;
}

/* ---- Monitor: idle timeout, cancel, periodic memory / display-drift log ------------------- */
static void leave_update_mode(const char *why)
{
    ESP_LOGW(TAG, "%s: back to normal mode", why);
    vTaskDelay(pdMS_TO_TICKS(300));
    brd_sd_unmount();
    esp_restart();      /* the RTC flag was cleared at boot: this boots the normal firmware */
}

static void monitor_task(void *arg)
{
    (void)arg;
    uint32_t sec = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        app_update_status_t st;
        app_update_get_status(&st);
        if (st.state == APP_UPD_UPLOADING) {
            app_update_activity();     /* a running upload is activity even while the browser is busy */
        } else if (st.state == APP_UPD_WAITING && st.idle_left_s == 0) {
            leave_update_mode("idle timeout (no HTTP activity)");
        }
        if (s_cancel_req) {
            leave_update_mode("cancelled");
        }
        if (++sec % 120 == 0) {        /* every 30 s */
            log_mem("update mode");
            ESP_LOGI(TAG, "display drift counter: %u shifted frames; clients %d; state %d; idle left %u s",
                     (unsigned)ui_lcd_glitches(), st.clients, (int)st.state, (unsigned)st.idle_left_s);
        }
    }
}

void app_update_run(void)
{
    ESP_LOGW(TAG, "UPDATE MODE: navigation, AIS, alarms, N2K, BLE and logging are off");
    log_mem("start");
    app_update_activity();
    const esp_timer_create_args_t ta = {.callback = restart_cb, .name = "upd_restart"};
    esp_timer_create(&ta, &s_restart_timer);

    bool wifi = start_wifi();
    if (wifi) {
        log_mem("after Wi-Fi");
    }
    bool http = wifi && start_httpd();
    portENTER_CRITICAL(&s_mux);
    s_st.wifi_ok = wifi && http;
    portEXIT_CRITICAL(&s_mux);
    if (!s_st.wifi_ok) {
        st_set_error("Wi-Fi or web server did not start. Cancel and try again.");
    }
    log_mem("after server");
    app_update_activity();
    xTaskCreatePinnedToCore(monitor_task, "upd_mon", 4096, NULL, 4, NULL, 0);
#if CONFIG_ND_UPDATE_TEST
    app_update_test_start();
#endif
}
