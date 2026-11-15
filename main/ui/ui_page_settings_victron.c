/**
 * @file ui_page_settings_victron.c
 * @brief Settings section "Victron devices" (T37b, SPEC 4.2, F-VIC-5).
 *
 * Three fixed slots (BMV-712 house, Orion XS alternator, IP22 shore) with their status from
 * vic_map_get_status(), an edit dialog with a hex-only keyboard (64 px keys) for MAC and key,
 * and a "Seen nearby" list of unconfigured Victron devices (tap = prefill the MAC).
 *
 * The stored key is never shown (NF-9): only "key set" / "no key". A key typed into the dialog
 * is visible while it is typed and is wiped from the dialog state when the dialog closes.
 *
 * Locking: vic_map has its own mutex, settings their own; no bus or app lock is taken here.
 */
#include <stdio.h>
#include <string.h>

#include "nd_port.h"
#include "ui_settings.h"
#include "vic_ble.h"
#include "vic_map.h"
#include "vic_parse.h"

#define PW          s_pw
#define CARD_H      68
#define CARD_GAP    4
#define NEAR_N      5
#define NEAR_H      34
#define NEAR_Y0     240

static const char *const k_slot_name[VIC_SLOTS] = { "House battery: BMV-712", "Alternator: Orion XS",
                                                    "Shore charger: Blue Smart IP22" };

static lv_style_t s_prs;
static lv_obj_t *s_root;

typedef struct {
    lv_obj_t *l_title, *l_err, *l_cfg, *l_stat, *btn_edit;
} card_t;
static card_t s_card[VIC_SLOTS];

typedef struct {
    lv_obj_t *row, *mac, *model, *type, *rssi;
} nrow_t;
static nrow_t s_nr[NEAR_N];
static int s_pw = 716, s_ph = 436, s_nn = 4;
static lv_obj_t *s_near_hdr, *s_note, *s_msg;

static vic_unconf_t s_un[NEAR_N];
static int s_un_n;
static nd_time_ms_t s_msg_until;

/* ---- Edit dialog state (internal RAM, tiny) ------------------------------------------ */
static lv_obj_t *s_sc;                       /* scrim */
static int  s_slot;
static char s_mac[13];
static char s_key[33];
static int  s_focus;                         /* 0 = MAC, 1 = key */
static bool s_fresh;                         /* focused field holds a prefill: first key replaces it */
static bool s_rm_armed;
static lv_obj_t *s_fld[2], *s_fld_l[2], *s_err, *s_rm_lbl, *s_rm_btn;

/* ---- Helpers ------------------------------------------------------------------------------ */
static void set_txt(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static lv_obj_t *mk_btn(lv_obj_t *parent, int x, int y, int w, int h, const lv_font_t *f, const char *txt,
                        lv_event_cb_t cb, intptr_t id, lv_obj_t **lbl_out)
{
    lv_obj_t *b = ui_obj(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_add_style(b, ui_st()->panel2, 0);
    lv_obj_add_style(b, &s_prs, LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = ui_label(b, f, UI_TONE_TX, txt);
    lv_obj_center(l);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)id);
    }
    if (lbl_out) {
        *lbl_out = l;
    }
    return b;
}

static lv_obj_t *mk_lbl(lv_obj_t *p, const lv_font_t *f, ui_tone_t tone, int x, int y, int w)
{
    lv_obj_t *l = ui_label(p, f, tone, "");
    lv_obj_set_pos(l, x, y);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(l, w);
    return l;
}

static void fmt_mac(char *b, size_t n, const uint8_t m[6])
{
    snprintf(b, n, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

static bool blob_set(set_id_t id, size_t len)
{
    uint8_t b[16] = { 0 };
    if (len > sizeof b || set_get_blob(id, b, sizeof b) != ND_OK) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (b[i]) {
            memset(b, 0, sizeof b);
            return true;
        }
    }
    return false;
}

static const char *err_text(vic_err_t e)
{
    switch (e) {
    case VIC_ERR_WRONG_KEY: return "wrong key";
    case VIC_ERR_FORMAT:    return "format error";
    case VIC_ERR_TYPE:      return "wrong device type";
    default:                return "";
    }
}

static const char *rec_name(uint8_t t)
{
    switch (t) {
    case VIC_REC_BATTERY_MONITOR: return "Battery monitor";
    case VIC_REC_ORION_XS:        return "DC-DC (Orion XS)";
    case VIC_REC_AC_CHARGER:      return "AC charger";
    case 0x01:                    return "Solar charger";
    case 0x03:                    return "Inverter";
    case 0x04:                    return "DC-DC converter";
    default:                      return "Other record";
    }
}

static int slot_for_rec(uint8_t t)
{
    for (int i = 0; i < VIC_SLOTS; i++) {
        if (vic_slot_rec_type(i) == t) {
            return i;
        }
    }
    return -1;
}

static void fmt_age(char *b, size_t n, nd_time_ms_t now, nd_time_ms_t t)
{
    unsigned s = t && now > t ? (unsigned)((now - t) / 1000u) : 0u;
    if (s < 60u) {
        snprintf(b, n, "%u s ago", s);
    } else if (s < 3600u) {
        snprintf(b, n, "%u min ago", s / 60u);
    } else {
        snprintf(b, n, "%u h ago", s / 3600u);
    }
}

/* ---- Edit dialog ---------------------------------------------------------------------------- */
static void wipe(void)
{
    memset(s_key, 0, sizeof s_key);
    memset(s_mac, 0, sizeof s_mac);
}

static void close_dlg(void)
{
    if (s_sc) {
        lv_obj_delete_async(s_sc);
    }
    s_sc = NULL;
    s_fld[0] = s_fld[1] = s_fld_l[0] = s_fld_l[1] = s_err = s_rm_lbl = s_rm_btn = NULL;
    wipe();
}

static void dlg_refresh(void)
{
    if (!s_sc) {
        return;
    }
    char m[24], k[48];
    int ml = (int)strlen(s_mac), kl = (int)strlen(s_key);
    int o = 0;
    for (int i = 0; i < 12; i++) {
        m[o++] = i < ml ? s_mac[i] : '_';
        if ((i & 1) && i < 11) {
            m[o++] = ':';
        }
    }
    m[o] = '\0';
    o = 0;
    for (int i = 0; i < 32; i++) {
        k[o++] = i < kl ? s_key[i] : '_';
        if ((i & 7) == 7 && i < 31) {
            k[o++] = ' ';
        }
    }
    k[o] = '\0';
    set_txt(s_fld_l[0], m);
    set_txt(s_fld_l[1], k);
    const ui_theme_t *th = ui_theme();
    for (int f = 0; f < 2; f++) {
        lv_obj_set_style_border_color(s_fld[f], s_focus == f ? th->acc : th->line, 0);
        lv_obj_set_style_border_width(s_fld[f], s_focus == f ? 3 : 1, 0);
    }
}

static void key_cb(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    char *buf = s_focus ? s_key : s_mac;
    int max = s_focus ? 32 : 12;
    int len = (int)strlen(buf);
    if (id < 16) {
        if (s_fresh) {
            len = 0;
            buf[0] = '\0';
            s_fresh = false;
        }
        if (len < max) {
            buf[len] = "0123456789ABCDEF"[id];
            buf[len + 1] = '\0';
            len++;
        }
        if (!s_focus && len == 12) {
            s_focus = 1;
            s_fresh = false;
        }
    } else if (id == 16) {                       /* Del */
        if (s_fresh) {
            buf[0] = '\0';
            s_fresh = false;
        } else if (len > 0) {
            buf[len - 1] = '\0';
        }
    } else {                                      /* Clr */
        buf[0] = '\0';
        s_fresh = false;
    }
    set_txt(s_err, "");
    dlg_refresh();
}

static void fld_cb(lv_event_t *e)
{
    s_focus = (int)(intptr_t)lv_event_get_user_data(e);
    s_fresh = false;
    dlg_refresh();
}

static void cancel_cb(lv_event_t *e)
{
    (void)e;
    close_dlg();
}

static void save_cb(lv_event_t *e)
{
    (void)e;
    if (strlen(s_mac) != 12) {
        set_txt(s_err, "Enter all 12 digits of the MAC address");
        return;
    }
    if (strlen(s_key) != 32) {
        set_txt(s_err, "Enter all 32 digits of the encryption key");
        return;
    }
    nd_err_t r = set_put_victron((set_vic_slot_t)s_slot, s_mac, s_key);
    if (r != ND_OK) {
        set_txt(s_err, "Rejected: MAC or key not valid");
        return;
    }
    vic_ble_reconfigure();
    close_dlg();
}

static void remove_cb(lv_event_t *e)
{
    (void)e;
    if (!s_rm_armed) {
        s_rm_armed = true;
        set_txt(s_rm_lbl, "Tap again to remove");
        return;
    }
    uint8_t z[16] = { 0 };
    set_put_blob(set_vic_mac_id((set_vic_slot_t)s_slot), z, 6);
    set_put_blob(set_vic_key_id((set_vic_slot_t)s_slot), z, 16);
    vic_ble_reconfigure();
    close_dlg();
}

/** Open the edit dialog for `slot`. mac12: optional prefill (12 upper-case hex digits). */
static void dlg_open(int slot, const char *mac12)
{
    if (s_sc || slot < 0 || slot >= VIC_SLOTS) {
        return;
    }
    wipe();
    s_slot = slot;
    s_rm_armed = false;
    bool cfg = blob_set(set_vic_mac_id((set_vic_slot_t)slot), 6);
    if (mac12) {
        snprintf(s_mac, sizeof s_mac, "%s", mac12);
    } else if (cfg) {
        uint8_t m[6];
        if (set_get_blob(set_vic_mac_id((set_vic_slot_t)slot), m, sizeof m) == ND_OK) {
            snprintf(s_mac, sizeof s_mac, "%02X%02X%02X%02X%02X%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
        }
    }
    s_focus = (strlen(s_mac) == 12) ? 1 : 0;
    s_fresh = (s_focus == 0 && s_mac[0] != '\0');

    s_sc = ui_obj(lv_layer_top());
    lv_obj_set_size(s_sc, UI_W, UI_H);
    lv_obj_add_flag(s_sc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s_sc, ui_theme()->bg, 0);
    lv_obj_set_style_bg_opa(s_sc, LV_OPA_80, 0);
    lv_obj_t *d = ui_obj(s_sc);
    lv_obj_set_size(d, 900, 560);
    lv_obj_center(d);
    lv_obj_add_style(d, ui_st()->panel, 0);

    char t[64];
    snprintf(t, sizeof t, "Edit %s", k_slot_name[slot]);
    lv_obj_t *tt = ui_label(d, &nd_ui_18, UI_TONE_TX, t);
    lv_obj_set_pos(tt, 20, 14);
    lv_obj_t *hh = ui_label(d, &nd_ui_14, UI_TONE_DIM,
                            "VictronConnect: device > Settings > Product info > Instant readout via Bluetooth: "
                            "enable, then Show the encryption key.");
    lv_obj_set_pos(hh, 20, 42);
    lv_obj_set_width(hh, 860);
    lv_label_set_long_mode(hh, LV_LABEL_LONG_MODE_DOTS);

    static const char *const cap[2] = { "MAC ADDRESS (12 hex digits)", "ENCRYPTION KEY (32 hex digits)" };
    static const int fy[2] = { 96, 200 };
    static const int fh[2] = { 64, 64 };
    for (int f = 0; f < 2; f++) {
        lv_obj_t *c = ui_label(d, &nd_ui_12, UI_TONE_DIM, cap[f]);
        lv_obj_set_pos(c, 20, fy[f] - 18);
        s_fld[f] = ui_obj(d);
        lv_obj_set_pos(s_fld[f], 20, fy[f]);
        lv_obj_set_size(s_fld[f], 500, fh[f]);
        lv_obj_add_style(s_fld[f], ui_st()->panel2, 0);
        lv_obj_add_flag(s_fld[f], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_fld[f], fld_cb, LV_EVENT_CLICKED, (void *)(intptr_t)f);
        s_fld_l[f] = ui_label(s_fld[f], f == 0 ? &nd_num_34 : &nd_num_24, UI_TONE_TX, "");
        lv_obj_center(s_fld_l[f]);
    }
    lv_obj_t *note = ui_label(d, &nd_ui_14, UI_TONE_DIM,
                              cfg ? "The stored key is never shown. Enter the MAC and the key again to replace them."
                                  : "No device stored in this slot.");
    lv_obj_set_pos(note, 20, 276);
    lv_obj_set_width(note, 500);
    lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_WRAP);
    s_err = ui_label(d, &nd_ui_15, UI_TONE_AL, "");
    lv_obj_set_pos(s_err, 20, 340);
    lv_obj_set_width(s_err, 500);
    lv_label_set_long_mode(s_err, LV_LABEL_LONG_MODE_WRAP);

    /* Hex keyboard: 4 x 4 keys of 64 px + Del / Clr */
    static const int order[16] = { 7, 8, 9, 10, 4, 5, 6, 11, 1, 2, 3, 12, 0, 13, 14, 15 };
    for (int i = 0; i < 16; i++) {
        char k[2] = { "0123456789ABCDEF"[order[i]], '\0' };
        mk_btn(d, 560 + (i % 4) * 80, 96 + (i / 4) * 76, 72, 64, &nd_ui_18, k, key_cb, order[i], NULL);
    }
    mk_btn(d, 560, 96 + 4 * 76, 152, 64, &nd_ui_18, "Del", key_cb, 16, NULL);
    mk_btn(d, 728, 96 + 4 * 76, 152, 64, &nd_ui_18, "Clr", key_cb, 17, NULL);

    mk_btn(d, 20, 476, 200, 64, &nd_ui_18, "Cancel", cancel_cb, 0, NULL);
    if (cfg) {
        s_rm_btn = mk_btn(d, 240, 476, 220, 64, &nd_ui_15, "Remove device", remove_cb, 0, &s_rm_lbl);
        lv_obj_set_style_border_color(s_rm_btn, ui_theme()->al, 0);
    }
    lv_obj_t *sl;
    lv_obj_t *sv = mk_btn(d, 680, 476, 200, 64, &nd_ui_18, "Save", save_cb, 0, &sl);
    lv_obj_set_style_border_color(sv, ui_theme()->acc, 0);
    ui_set_tone(sl, UI_TONE_ACC);
    dlg_refresh();
}

static void edit_cb(lv_event_t *e)
{
    dlg_open((int)(intptr_t)lv_event_get_user_data(e), NULL);
}

static void near_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_un_n) {
        return;
    }
    int slot = slot_for_rec(s_un[i].rec_type);
    if (slot < 0) {
        set_txt(s_msg, "This record type has no slot: only BMV-712, Orion XS and IP22 are supported.");
        s_msg_until = nd_now_ms() + 6000;
        return;
    }
    char m[13];
    snprintf(m, sizeof m, "%02X%02X%02X%02X%02X%02X", s_un[i].mac[0], s_un[i].mac[1], s_un[i].mac[2],
             s_un[i].mac[3], s_un[i].mac[4], s_un[i].mac[5]);
    dlg_open(slot, m);
}

/* ---- Section ---------------------------------------------------------------------------------- */
static void vic_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    (void)snap;
    if (!s_root) {
        return;
    }
    lv_style_set_bg_color(&s_prs, ui_theme()->line);
    for (int i = 0; i < VIC_SLOTS; i++) {
        vic_slot_status_t st;
        memset(&st, 0, sizeof st);
        vic_map_get_status(i, &st, now);
        bool have_mac = blob_set(set_vic_mac_id((set_vic_slot_t)i), 6);
        bool have_key = blob_set(set_vic_key_id((set_vic_slot_t)i), 16);
        char b[128], a[24];

        snprintf(b, sizeof b, "Configured: %s", st.configured ? "yes" : "no");
        if (have_mac) {
            uint8_t m[6];
            char ms[20];
            if (set_get_blob(set_vic_mac_id((set_vic_slot_t)i), m, sizeof m) == ND_OK) {
                fmt_mac(ms, sizeof ms, m);
                size_t u = strlen(b);
                snprintf(b + u, sizeof b - u, "    MAC %s", ms);
            }
        }
        size_t u = strlen(b);
        snprintf(b + u, sizeof b - u, "    %s", have_key ? "key set" : "no key");
        set_txt(s_card[i].l_cfg, b);

        if (!st.configured) {
            snprintf(b, sizeof b, "Not scanning for this device");
        } else if (!st.seen) {
            snprintf(b, sizeof b, "No adverts received yet");
        } else {
            fmt_age(a, sizeof a, now, st.last_seen);
            snprintf(b, sizeof b, "Last seen %s    RSSI %d dBm    %u adverts/min", a, (int)st.rssi,
                     (unsigned)st.adverts_per_min);
        }
        set_txt(s_card[i].l_stat, b);

        const char *et = st.configured ? err_text(st.last_err) : "";
        snprintf(b, sizeof b, "%s%s", et[0] ? "Error: " : "", et);
        set_txt(s_card[i].l_err, b);
    }

    s_un_n = 0;
    int total = vic_map_unconf_count();
    for (int i = 0; i < total && s_un_n < s_nn; i++) {
        if (vic_map_unconf_get(i, &s_un[s_un_n])) {
            s_un_n++;
        }
    }
    char h[64];
    snprintf(h, sizeof h, "SEEN NEARBY, NOT CONFIGURED%s", total > s_nn ? "  (newest shown)" : "");
    set_txt(s_near_hdr, h);
    for (int i = 0; i < s_nn; i++) {
        nrow_t *r = &s_nr[i];
        if (i >= s_un_n) {
            lv_obj_add_flag(r->row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(r->row, LV_OBJ_FLAG_HIDDEN);
        char b[40];
        fmt_mac(b, sizeof b, s_un[i].mac);
        set_txt(r->mac, b);
        snprintf(b, sizeof b, "Model 0x%04X", (unsigned)s_un[i].model_id);
        set_txt(r->model, b);
        snprintf(b, sizeof b, "%s (0x%02X)", rec_name(s_un[i].rec_type), (unsigned)s_un[i].rec_type);
        set_txt(r->type, b);
        snprintf(b, sizeof b, "%d dBm", (int)s_un[i].rssi);
        set_txt(r->rssi, b);
    }
    if (total == 0) {
        set_txt(s_msg, "Nothing nearby yet. Devices with Instant readout enabled show up here within a minute.");
    } else if (s_msg_until <= now) {
        set_txt(s_msg, "Tap a device to enter its MAC in the matching slot, then add the key.");
    }
}

static void vic_hide(void)
{
    close_dlg();
    /* The page deletes the container right after this returns. */
    s_root = NULL;
    memset(s_card, 0, sizeof s_card);
    memset(s_nr, 0, sizeof s_nr);
    s_near_hdr = s_note = s_msg = NULL;
    s_un_n = 0;
}

static void vic_create(lv_obj_t *parent)
{
    static bool s_prs_init;
    if (!s_prs_init) {
        lv_style_init(&s_prs);       /* once: the style outlives the widgets of earlier shows */
        s_prs_init = true;
    }
    lv_style_set_bg_color(&s_prs, ui_theme()->line);
    s_msg_until = 0;
    s_root = ui_obj(parent);
    lv_obj_update_layout(parent);
    s_pw = lv_obj_get_content_width(parent);
    s_ph = lv_obj_get_content_height(parent);
    if (s_pw < 600) {
        s_pw = 600;
    }
    if (s_ph < 300) {
        s_ph = 300;
    }
    s_nn = (s_ph - NEAR_Y0 - 40) / (NEAR_H + 2);   /* leave room for the message and the note */
    s_nn = s_nn < 1 ? 1 : (s_nn > NEAR_N ? NEAR_N : s_nn);
    lv_obj_set_size(s_root, s_pw, s_ph);

    for (int i = 0; i < VIC_SLOTS; i++) {
        card_t *c = &s_card[i];
        lv_obj_t *p = ui_obj(s_root);
        lv_obj_set_pos(p, 0, i * (CARD_H + CARD_GAP));
        lv_obj_set_size(p, PW, CARD_H);
        lv_obj_add_style(p, ui_st()->panel, 0);
        c->l_title = ui_label(p, &nd_ui_18, UI_TONE_TX, k_slot_name[i]);
        lv_obj_set_pos(c->l_title, 14, 6);
        c->l_err = mk_lbl(p, &nd_ui_15, UI_TONE_WARN, 300, 8, 250);
        c->l_cfg = mk_lbl(p, &nd_ui_14, UI_TONE_TX, 14, 28, PW - 150);
        c->l_stat = mk_lbl(p, &nd_ui_14, UI_TONE_DIM, 14, 47, PW - 150);
        c->btn_edit = mk_btn(p, PW - 130, 2, 124, 64, &nd_ui_18, "Edit...", edit_cb, i, NULL);
    }

    s_near_hdr = ui_label(s_root, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_set_pos(s_near_hdr, 6, NEAR_Y0 - 20);
    for (int i = 0; i < s_nn; i++) {
        nrow_t *r = &s_nr[i];
        r->row = ui_obj(s_root);
        lv_obj_set_pos(r->row, 0, NEAR_Y0 + i * (NEAR_H + 2));
        lv_obj_set_size(r->row, PW, NEAR_H);
        lv_obj_add_style(r->row, ui_st()->panel, 0);
        lv_obj_add_style(r->row, &s_prs, LV_STATE_PRESSED);
        lv_obj_add_flag(r->row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(r->row, near_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        r->mac = mk_lbl(r->row, &nd_ui_15, UI_TONE_TX, 14, 9, 190);
        r->model = mk_lbl(r->row, &nd_ui_15, UI_TONE_DIM, 220, 9, 130);
        r->type = mk_lbl(r->row, &nd_ui_15, UI_TONE_TX, 366, 9, 230);
        r->rssi = mk_lbl(r->row, &nd_ui_15, UI_TONE_DIM, PW - 104, 9, 90);
        lv_obj_set_style_text_align(r->rssi, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_add_flag(r->row, LV_OBJ_FLAG_HIDDEN);
    }
    s_msg = mk_lbl(s_root, &nd_ui_14, UI_TONE_DIM, 6, NEAR_Y0 + s_nn * (NEAR_H + 2) + 2, PW - 12);
    s_note = ui_label(s_root, &nd_ui_14, UI_TONE_DIM,
                      "Or put config.json on the SD card: it is read at start-up (easier than typing 32 digits).");
    lv_obj_set_pos(s_note, 6, NEAR_Y0 + s_nn * (NEAR_H + 2) + 22);
    lv_obj_set_width(s_note, PW - 12);
    lv_label_set_long_mode(s_note, LV_LABEL_LONG_MODE_DOTS);
}

const ui_set_section_t ui_set_sec_victron = {
    .name = "Victron devices",
    .create = vic_create,
    .update = vic_update,
    .on_hide = vic_hide,
};
