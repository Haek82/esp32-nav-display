/* Update-mode screen (wave 5, O3; mockup pUpdate()). Only the board, settings, SD and this
 * screen run: no status bar of the normal UI, no tabs, no pages. Built by the UI task instead of
 * ui_frame_create()/ui_pages_init() when the firmware booted into update mode. */
#include <stdio.h>
#include <string.h>

#include "app_ota.h"
#include "app_update.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fwu.h"
#include "ui_priv.h"

static const char *TAG = "ui_update";

#define BIG   (&lv_font_montserrat_36)
#define MID   (&lv_font_montserrat_28)
#define M     16          /* outer margin and gap */
#define LEFT_W 540
#define STATUS_H 316

static lv_obj_t *s_ssid, *s_pw, *s_url;
static lv_obj_t *s_state, *s_fill, *s_detail, *s_run, *s_other, *s_conn;
static lv_obj_t *s_cancel, *s_cancel_lbl, *s_track;
static bool s_cancelled;
#define CN 128
static EXT_RAM_BSS_ATTR char s_c_state[CN], s_c_detail[CN], s_c_run[CN], s_c_other[CN], s_c_conn[CN];
static int s_c_pct = -1;
static app_update_state_t s_c_st = (app_update_state_t)-1;
static bool s_c_err;

static void set_txt(lv_obj_t *l, char cache[CN], size_t n, const char *t)
{
    (void)n;
    if (strcmp(cache, t) != 0) {
        snprintf(cache, CN, "%s", t);
        lv_label_set_text(l, t);
    }
}

static lv_obj_t *caption(lv_obj_t *p, const char *t)
{
    lv_obj_t *l = ui_label(p, &nd_ui_14, UI_TONE_DIM, t);
    lv_obj_set_style_text_letter_space(l, 1, 0);
    return l;
}

static lv_obj_t *kv_row(lv_obj_t *p, const char *k, lv_obj_t **v)
{
    lv_obj_t *r = ui_obj(p);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_label(r, &nd_ui_15, UI_TONE_DIM, k);
    *v = ui_label(r, &nd_ui_15, UI_TONE_TX, "");
    return r;
}

static void cancel_cb(lv_event_t *e)
{
    (void)e;
    if (s_cancelled) {
        return;
    }
    if (app_update_cancel()) {
        s_cancelled = true;
        lv_label_set_text(s_cancel_lbl, "Restarting...");
    }
}

void ui_update_create(void)
{
    const ui_theme_t *k = ui_theme();
    lv_obj_t *scr = lv_screen_active();
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, k->bg, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* Status bar: UPDATE MODE badge + what is off. */
    lv_obj_t *sb = ui_obj(scr);
    lv_obj_set_pos(sb, 0, 0);
    lv_obj_set_size(sb, UI_W, UI_SB_H);
    lv_obj_set_style_bg_color(sb, k->panel, 0);
    lv_obj_set_style_bg_opa(sb, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(sb, k->line, 0);
    lv_obj_set_style_border_width(sb, 1, 0);
    lv_obj_set_style_border_side(sb, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_flex_flow(sb, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sb, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(sb, M, 0);
    lv_obj_set_style_pad_column(sb, 14, 0);
    lv_obj_t *badge = ui_obj(sb);
    lv_obj_set_size(badge, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(badge, k->warn_bg, 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(badge, k->warn, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_radius(badge, 6, 0);
    lv_obj_set_style_pad_hor(badge, 10, 0);
    lv_obj_set_style_pad_ver(badge, 4, 0);
    lv_obj_t *bl = ui_label(badge, &nd_ui_15, UI_TONE_WARN, "UPDATE MODE");
    lv_obj_set_style_text_letter_space(bl, 1, 0);
    ui_label(sb, &nd_ui_15, UI_TONE_WARN, "Navigation, AIS and alarms are OFF");

    /* Left: how to connect. */
    lv_obj_t *left = ui_obj(scr);
    lv_obj_set_pos(left, M, UI_SB_H + M);
    lv_obj_set_size(left, LEFT_W, UI_H - UI_SB_H - 2 * M);
    lv_obj_add_style(left, ui_st()->panel, 0);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(left, 22, 0);
    lv_obj_set_style_pad_row(left, 8, 0);
    caption(left, "1 \xC2\xB7 CONNECT TO THIS WI-FI NETWORK");
    s_ssid = ui_label(left, BIG, UI_TONE_TX, "...");
    lv_obj_set_style_pad_bottom(s_ssid, 14, 0);
    caption(left, "PASSWORD");
    s_pw = ui_label(left, BIG, UI_TONE_ACC, "...");
    lv_obj_set_style_pad_bottom(s_pw, 14, 0);
    caption(left, "2 \xC2\xB7 OPEN IN A BROWSER");
    s_url = ui_label(left, BIG, UI_TONE_TX, "http://192.168.4.1");
    lv_obj_t *hint = ui_label(left, &nd_ui_14, UI_TONE_DIM,
                              "The phone or laptop may say \"no internet\" on this network. That is "
                              "expected: stay connected. At most 2 devices can join.");
    lv_obj_set_width(hint, LV_PCT(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_top(hint, 18, 0);

    /* Right: status. */
    const int rx = M + LEFT_W + M, rw = UI_W - rx - M;
    lv_obj_t *st = ui_obj(scr);
    lv_obj_set_pos(st, rx, UI_SB_H + M);
    lv_obj_set_size(st, rw, STATUS_H);
    lv_obj_add_style(st, ui_st()->panel, 0);
    lv_obj_set_flex_flow(st, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(st, 20, 0);
    lv_obj_set_style_pad_row(st, 10, 0);
    caption(st, "STATUS");
    s_state = ui_label(st, MID, UI_TONE_ACC, "Starting Wi-Fi...");
    lv_obj_set_width(s_state, LV_PCT(100));
    lv_label_set_long_mode(s_state, LV_LABEL_LONG_CLIP);
    s_track = ui_obj(st);
    lv_obj_set_size(s_track, LV_PCT(100), 22);
    lv_obj_add_style(s_track, ui_st()->panel2, 0);
    s_fill = ui_obj(s_track);
    lv_obj_set_pos(s_fill, 0, 0);
    lv_obj_set_size(s_fill, 0, LV_PCT(100));
    lv_obj_set_style_bg_color(s_fill, k->acc, 0);
    lv_obj_set_style_bg_opa(s_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_fill, 5, 0);
    s_detail = ui_label(st, &nd_ui_14, UI_TONE_DIM, "");
    lv_obj_set_width(s_detail, LV_PCT(100));
    lv_label_set_long_mode(s_detail, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(s_detail, 40);
    lv_obj_t *kv = ui_obj(st);
    lv_obj_set_size(kv, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(kv, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(kv, 4, 0);
    kv_row(kv, "Running", &s_run);
    kv_row(kv, "Other slot", &s_other);
    kv_row(kv, "Connected", &s_conn);

    lv_obj_t *note = ui_obj(scr);
    lv_obj_set_pos(note, rx, UI_SB_H + M + STATUS_H + 12);
    lv_obj_set_size(note, rw, 92);
    lv_obj_add_style(note, ui_st()->panel, 0);
    lv_obj_set_style_pad_all(note, 14, 0);
    lv_obj_t *nl = ui_label(note, &nd_ui_14, UI_TONE_DIM,
                            "Logs can be downloaded from the same page. Settings, Victron keys and "
                            "engine hours are kept.");
    lv_obj_set_width(nl, LV_PCT(100));
    lv_label_set_long_mode(nl, LV_LABEL_LONG_WRAP);

    s_cancel = ui_obj(scr);
    lv_obj_set_size(s_cancel, rw, 64);
    lv_obj_set_pos(s_cancel, rx, UI_H - M - 64);
    lv_obj_add_style(s_cancel, ui_st()->panel2, 0);
    lv_obj_add_flag(s_cancel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_cancel, cancel_cb, LV_EVENT_CLICKED, NULL);
    s_cancel_lbl = ui_label(s_cancel, &nd_ui_18, UI_TONE_AL, "Cancel, back to normal");
    lv_obj_center(s_cancel_lbl);

    /* Layout check for the log: the widest strings against their containers (cannot be seen
     * from the serial port otherwise). */
    lv_obj_update_layout(scr);
    lv_obj_t *last_row = lv_obj_get_child(kv, -1);
    ESP_LOGI(TAG, "layout: status panel content ends at %d of %d px; left panel content ends at %d of %d px; "
             "note panel ends at %d, cancel button y %d",
             (int)(lv_obj_get_y2(last_row) + lv_obj_get_y(kv)), STATUS_H - 20,
             (int)lv_obj_get_y2(hint), UI_H - UI_SB_H - 2 * M - 22,
             (int)(UI_SB_H + M + STATUS_H + 12 + 92), (int)lv_obj_get_y(s_cancel));
}

static void tone_if(lv_obj_t *l, ui_tone_t t) { ui_set_tone(l, t); }

void ui_update_tick(void)
{
    if (!s_ssid) {
        return;
    }
    const ui_theme_t *k = ui_theme();
    app_update_status_t st;
    app_update_get_status(&st);
    app_ota_info_t oi;
    app_update_get_slot_info(&oi);

    static char c_ssid[CN], c_pw[CN], c_url[CN];
    if (st.ssid[0]) {
        set_txt(s_ssid, c_ssid, sizeof c_ssid, st.ssid);
        set_txt(s_pw, c_pw, sizeof c_pw, st.password);
        char u[32];
        snprintf(u, sizeof u, "http://%s", st.ip);
        set_txt(s_url, c_url, sizeof c_url, u);
    }

    char buf[128], det[128] = "";
    ui_tone_t tone = UI_TONE_ACC;
    int pct = 0;
    if (!st.wifi_ok && !st.ssid[0]) {
        snprintf(buf, sizeof buf, "Starting Wi-Fi...");
    } else if (!st.wifi_ok) {
        snprintf(buf, sizeof buf, "Wi-Fi problem");
        tone = UI_TONE_AL;
        snprintf(det, sizeof det, "%s", st.error);
    } else if (st.state == APP_UPD_UPLOADING) {
        pct = st.bytes_total ? (int)((uint64_t)st.bytes_done * 100u / st.bytes_total) : 0;
        snprintf(buf, sizeof buf, "Receiving firmware v%s", st.new_version);
        tone = UI_TONE_WARN;
        snprintf(det, sizeof det, "%u of %u KB \xC2\xB7 do not switch off", (unsigned)(st.bytes_done / 1024),
                 (unsigned)(st.bytes_total / 1024));
    } else if (st.state == APP_UPD_DONE) {
        pct = 100;
        snprintf(buf, sizeof buf, "Update OK, restarting");
        tone = UI_TONE_OK;
        snprintf(det, sizeof det, "The new firmware is checked for 60 s after the restart; if it fails, "
                                  "the old one comes back.");
    } else if (st.error[0]) {
        snprintf(buf, sizeof buf, "Upload rejected");
        tone = UI_TONE_AL;
        snprintf(det, sizeof det, "%s", st.error);
    } else {
        snprintf(buf, sizeof buf, "Waiting for upload");
        snprintf(det, sizeof det, "%u:%02u left before the display returns to normal",
                 (unsigned)(st.idle_left_s / 60), (unsigned)(st.idle_left_s % 60));
    }
    if (s_cancelled) {
        snprintf(buf, sizeof buf, "Restarting into normal mode");
        tone = UI_TONE_DIM;
        det[0] = 0;
    }
    set_txt(s_state, s_c_state, sizeof s_c_state, buf);
    tone_if(s_state, tone);
    set_txt(s_detail, s_c_detail, sizeof s_c_detail, det);
    if (pct != s_c_pct || (int)st.state != (int)s_c_st || (st.error[0] != 0) != s_c_err) {
        s_c_pct = pct;
        s_c_st = st.state;
        s_c_err = st.error[0] != 0;
        lv_obj_set_width(s_fill, (int32_t)((int64_t)lv_obj_get_content_width(s_track) * pct / 100));
        const lv_color_t col = tone == UI_TONE_WARN ? k->warn : tone == UI_TONE_OK ? k->ok : k->acc;
        lv_obj_set_style_bg_color(s_fill, col, 0);
    }

    snprintf(buf, sizeof buf, "v%s (slot %s)", oi.version, app_ota_slot_letter(oi.running_slot));
    set_txt(s_run, s_c_run, sizeof s_c_run, buf);
    if (oi.other_valid) {
        snprintf(buf, sizeof buf, "slot %s \xC2\xB7 v%s", app_ota_slot_letter(oi.other_slot), oi.other_version);
    } else {
        snprintf(buf, sizeof buf, "slot %s \xC2\xB7 empty", app_ota_slot_letter(oi.other_slot));
    }
    set_txt(s_other, s_c_other, sizeof s_c_other, buf);
    if (st.clients > 0 && st.last_client_ip) {
        snprintf(buf, sizeof buf, "%d device%s \xC2\xB7 %u.%u.%u.%u", st.clients, st.clients == 1 ? "" : "s",
                 (unsigned)(st.last_client_ip & 0xFF), (unsigned)((st.last_client_ip >> 8) & 0xFF),
                 (unsigned)((st.last_client_ip >> 16) & 0xFF), (unsigned)(st.last_client_ip >> 24));
    } else if (st.clients > 0) {
        snprintf(buf, sizeof buf, "%d device%s", st.clients, st.clients == 1 ? "" : "s");
    } else {
        snprintf(buf, sizeof buf, "none");
    }
    set_txt(s_conn, s_c_conn, sizeof s_c_conn, buf);

    /* Cancel is disabled while an upload runs (and once pressed). */
    bool can = st.state == APP_UPD_WAITING && !s_cancelled;
    if (can) {
        lv_obj_add_flag(s_cancel, LV_OBJ_FLAG_CLICKABLE);
        ui_set_tone(s_cancel_lbl, UI_TONE_AL);
    } else {
        lv_obj_remove_flag(s_cancel, LV_OBJ_FLAG_CLICKABLE);
        ui_set_tone(s_cancel_lbl, UI_TONE_DIM);
    }
}
