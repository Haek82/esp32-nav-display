/**
 * @file ui_page_settings_n2k.c
 * @brief Settings section "NMEA 2000 bus" (T37b, SPEC 11.5 F-N2K-1..7, mockup pN2K).
 *
 * Bus summary, device list (with detail card and "use as source for..."), PGN monitor
 * (pause, filter by device, detail card), request device info, record to SD, mode switch.
 *
 * Locking: update() copies everything it needs under n2k_bus_lock() into page-owned PSRAM
 * buffers (one short critical section, no widget code inside), releases the bus, then builds
 * widgets from the copies. app_lock() is only taken by app_cfg_reload() after the bus lock
 * was released (bus -> app order, ui_settings.h).
 *
 * Widgets: fixed row pools (6 device rows, 7 PGN rows) paged with Up/Down, like the AIS list,
 * so the object count does not depend on the number of devices.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"

#include "app_cfg.h"
#include "log_sd.h"
#include "n2k_twai.h"
#include "ui_settings.h"

/* ---- Geometry: from the parent content size in create(); row counts from what is left ---- */
static int s_pw = 716, s_ph = 436, s_dn = 5, s_pn = 6;
#define PW        s_pw
#define STAT_Y    0
#define STAT_H    52
#define TOOL_Y    58
#define TOOL_H    56
#define LIST_Y    120
#define LIST_H    (s_ph - HINT_H - 4 - LIST_Y)
#define HINT_H    18
#define HINT_Y    (s_ph - HINT_H)
#define DROW_MAX  8
#define PROW_MAX  9
#define PAGER_W   64
#define LIST_W    (PW - PAGER_W - 6)
#define DROW_H    48
#define PROW_H    40
#define ROW_Y0    26

typedef enum { V_DEV = 0, V_PGN = 1 } view_t;
typedef enum { DLG_DEV = 0, DLG_PGN, DLG_MODE, DLG_SRC, DLG_COUNT } dlg_t;

/* ---- Page-owned copies: ONE PSRAM block, allocated in create(), freed in on_hide() ------- */
typedef struct {
    n2k_device_t    vdev[DROW_MAX];          /* visible device rows            */
    n2k_mon_entry_t vmon[PROW_MAX];          /* visible monitor rows           */
    n2k_device_t    cdev;                  /* device detail card             */
    n2k_mon_entry_t cmon;                  /* PGN detail card                */
    uint64_t        dkeys[N2K_REG_MAX];    /* (address << 8) | registry idx  */
    uint64_t        mkeys[N2K_MON_MAX];    /* ((pgn << 8 | src) << 8) | idx  */
    uint8_t         addrs[N2K_REG_MAX];    /* sorted device addresses (filter cycle) */
    char            txt_l[1400];           /* device card, left  */
    char            txt_r[2600];           /* device card, right */
    char            txt_p[1600];           /* PGN card           */
    char            hex[720];
} buf_t;
static buf_t *B;
#define s_txt_l (B->txt_l)
#define s_txt_r (B->txt_r)
#define s_txt_p (B->txt_p)
#define s_hex   (B->hex)

static int  s_ndev, s_nvdev, s_nmsort, s_nvmon, s_naddrs;
static bool s_have_bus, s_mon_valid, s_card_dev_ok, s_card_mon_ok;
static n2k_stats_t s_stats;
static n2k_node_state_t s_nstate;
static uint8_t s_self_addr;

/* ---- State ----------------------------------------------------------------------------- */
static view_t s_view = V_DEV;
static bool   s_paused;
static int    s_filter = -1;               /* source address, -1 = all */
static int    s_off_dev, s_off_pgn;
static nd_time_ms_t s_rec_t0;
static bool   s_hook_set;
static volatile int64_t s_utc_off_us;       /* UTC epoch minus monotonic clock, 0 = unknown */
static char   s_hint_msg[96];
static nd_time_ms_t s_hint_until;

/* Detail keys */
static uint64_t s_dk_name;
static int      s_dk_addr = -1;
static bool     s_dk_has_name;
static uint32_t s_pk_pgn;
static uint8_t  s_pk_src;
static uint64_t s_src_name;
static bool     s_pending_mode_listen;      /* mode the dialog would switch to */

/* ---- Widgets --------------------------------------------------------------------------- */
static lv_style_t s_prs;
static lv_obj_t *s_root, *s_list;
static lv_obj_t *s_st_val[6];
static lv_obj_t *s_seg_b[2], *s_seg_l[2];
static lv_obj_t *s_btn_a, *s_lbl_a, *s_btn_b, *s_lbl_b, *s_btn_rec, *s_lbl_rec, *s_btn_mode, *s_lbl_mode;
static lv_obj_t *s_hint, *s_range, *s_btn_up, *s_btn_dn, *s_lbl_up, *s_lbl_dn;
static lv_obj_t *s_dhdr[6], *s_phdr[5];

typedef struct {
    lv_obj_t *row, *addr, *dev, *dev2, *func, *pg, *rate, *pill, *pill_lbl;
} drow_t;
typedef struct {
    lv_obj_t *row, *pgn, *name, *src, *hz, *txt;
} prow_t;
static drow_t s_dr[DROW_MAX];
static prow_t s_pr[PROW_MAX];

static lv_obj_t *s_sc[DLG_COUNT];            /* scrim of each open dialog */
static lv_obj_t *s_dev_l, *s_dev_r, *s_dev_title;
static lv_obj_t *s_pgn_l, *s_pgn_title;
static lv_obj_t *s_src_btn_l[5], *s_src_btn[5], *s_src_msg, *s_src_cur[5];
static lv_obj_t *s_btn_use, *s_btn_use_lbl;

/* ---- Small helpers ----------------------------------------------------------------------- */
static void set_txt(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static lv_obj_t *mk_btn(lv_obj_t *parent, int x, int y, int w, int h, const char *txt,
                        lv_event_cb_t cb, intptr_t id, lv_obj_t **lbl_out)
{
    lv_obj_t *b = ui_obj(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_add_style(b, ui_st()->panel2, 0);
    lv_obj_add_style(b, &s_prs, LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = ui_label(b, &nd_ui_15, UI_TONE_TX, txt);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, w - 8);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)id);
    }
    if (lbl_out) {
        *lbl_out = l;
    }
    return b;
}

static void btn_enable(lv_obj_t *b, lv_obj_t *lbl, bool en)
{
    if (en) {
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    } else {
        lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
    }
    ui_set_tone(lbl, en ? UI_TONE_TX : UI_TONE_DIM);
}

static void sel_style(lv_obj_t *b, lv_obj_t *l, bool sel)
{
    const ui_theme_t *k = ui_theme();
    lv_obj_set_style_bg_color(b, sel ? k->acc : k->panel2, 0);
    lv_obj_set_style_text_color(l, sel ? k->bg : k->tx, 0);
}

static void show(lv_obj_t *o, bool on)
{
    if (!o) {
        return;
    }
    if (on) {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

static lv_obj_t *mk_lbl(lv_obj_t *p, const lv_font_t *f, ui_tone_t tone, int x, int y, int w)
{
    lv_obj_t *l = ui_label(p, f, tone, "");
    lv_obj_set_pos(l, x, y);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(l, w);
    return l;
}

static void set_hint(const char *m, nd_time_ms_t now)
{
    snprintf(s_hint_msg, sizeof s_hint_msg, "%s", m);
    s_hint_until = now + 6000;
}

/* ---- Names ---------------------------------------------------------------------------------- */
static const char *class_name(uint8_t c)
{
    switch (c) {
    case 10:  return "System tools";
    case 20:  return "Safety";
    case 25:  return "Network";
    case 30:  return "Electrical dist.";
    case 35:  return "Power generation";
    case 40:  return "Steering";
    case 50:  return "Propulsion";
    case 60:  return "Navigation";
    case 70:  return "Communication";
    case 75:  return "Sensor interface";
    case 80:  return "Instrumentation";
    case 85:  return "External env.";
    case 90:  return "Internal env.";
    case 100: return "Deck / fishing";
    case 110: return "Human interface";
    case 120: return "Display";
    case 125: return "Entertainment";
    default:  return NULL;
    }
}

static void fmt_hz(char *b, size_t n, double hz)
{
    if (hz < 0.05) {
        snprintf(b, n, "0");
    } else if (hz < 10.0) {
        snprintf(b, n, "%.1f", hz);
    } else {
        snprintf(b, n, "%.0f", hz);
    }
}

static void fmt_size(char *b, size_t n, uint64_t bytes)
{
    if (bytes < 1024ull * 1024ull) {
        snprintf(b, n, "%u kB", (unsigned)(bytes / 1024ull));
    } else {
        snprintf(b, n, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    }
}

static const char *pgn_name(uint32_t pgn)
{
    const char *s = n2k_pgn_name(pgn);
    return s ? s : "";
}

/* ---- Data copy under the bus lock ------------------------------------------------------------- */
static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* One short critical section: sort keys only, copy just the visible rows and the open cards. */
static void collect(bool want_mon, bool want_card_dev, bool want_card_mon)
{
    n2k_core_t *c = n2k_bus_lock();
    if (!c) {
        s_have_bus = false;
        s_ndev = s_nvdev = s_nmsort = s_nvmon = s_naddrs = 0;
        s_card_dev_ok = s_card_mon_ok = false;
        return;
    }
    s_have_bus = true;
    s_stats = c->stats;
    s_nstate = c->self_state;
    s_self_addr = c->self_addr;

    int n = 0;
    for (int i = 0; i < N2K_REG_MAX; i++) {
        if (c->reg.dev[i].used) {
            B->dkeys[n++] = ((uint64_t)c->reg.dev[i].address << 8) | (uint64_t)i;
        }
    }
    qsort(B->dkeys, (size_t)n, sizeof B->dkeys[0], cmp_u64);
    s_ndev = n;
    int maxoff = n > s_dn ? n - s_dn : 0;
    if (s_off_dev > maxoff) {
        s_off_dev = maxoff;
    }
    if (s_off_dev < 0) {
        s_off_dev = 0;
    }
    s_nvdev = 0;
    for (int k = 0; k < s_dn && s_off_dev + k < n; k++) {
        B->vdev[s_nvdev++] = c->reg.dev[B->dkeys[s_off_dev + k] & 0xFF];
    }
    s_naddrs = 0;
    for (int k = 0; k < n; k++) {
        unsigned a = (unsigned)(B->dkeys[k] >> 8);
        if (a < 254u) {
            B->addrs[s_naddrs++] = (uint8_t)a;
        }
    }
    if (want_card_dev) {
        s_card_dev_ok = false;
        for (int i = 0; i < N2K_REG_MAX; i++) {
            const n2k_device_t *d = &c->reg.dev[i];
            if (d->used && (s_dk_has_name ? (d->has_name && d->name == s_dk_name) : (d->address == s_dk_addr))) {
                B->cdev = *d;
                s_card_dev_ok = true;
                break;
            }
        }
    }
    if (want_mon) {
        int m = 0;
        for (int i = 0; i < N2K_MON_MAX; i++) {
            const n2k_mon_entry_t *e = n2k_mon_at(&c->mon, i);
            if (e && (s_filter < 0 || e->src == (uint8_t)s_filter)) {
                B->mkeys[m++] = ((((uint64_t)e->pgn << 8) | e->src) << 8) | (uint64_t)i;
            }
        }
        qsort(B->mkeys, (size_t)m, sizeof B->mkeys[0], cmp_u64);
        s_nmsort = m;
        int mo = m > s_pn ? m - s_pn : 0;
        if (s_off_pgn > mo) {
            s_off_pgn = mo;
        }
        if (s_off_pgn < 0) {
            s_off_pgn = 0;
        }
        s_nvmon = 0;
        for (int k = 0; k < s_pn && s_off_pgn + k < m; k++) {
            const n2k_mon_entry_t *e = n2k_mon_at(&c->mon, (int)(B->mkeys[s_off_pgn + k] & 0xFF));
            if (e) {
                B->vmon[s_nvmon++] = *e;
            }
        }
        s_mon_valid = true;
    }
    if (want_card_mon) {
        const n2k_mon_entry_t *e = n2k_mon_find(&c->mon, s_pk_pgn, s_pk_src);
        s_card_mon_ok = e != NULL;
        if (e) {
            B->cmon = *e;
        }
    }
    n2k_bus_unlock();
}

static const n2k_device_t *find_dev(void)
{
    return s_card_dev_ok ? &B->cdev : NULL;
}

static const n2k_mon_entry_t *find_mon(void)
{
    return s_card_mon_ok ? &B->cmon : NULL;
}

/* ---- Raw capture ------------------------------------------------------------------------------ */
static void raw_hook(const n2k_raw_frame_t *f, void *ctx)
{
    (void)ctx;
    log_can_frame_t fr;
    memset(&fr, 0, sizeof fr);
    fr.id = f->id;
    fr.ext = true;
    fr.dlc = f->dlc > 8 ? 8 : f->dlc;
    memcpy(fr.data, f->data, fr.dlc);
    int64_t off = s_utc_off_us;
    fr.t_us = off ? (uint64_t)((int64_t)f->ts_us + off) : f->ts_us;
    log_sd_post_can(&fr, off ? (int64_t)fr.t_us / 1000 : 0);
}

static void rec_toggle(nd_time_ms_t now)
{
    log_sd_status_t st;
    log_sd_get_status(&st);
    if (st.raw_active) {
        log_sd_raw_capture(false);
        log_sd_flush_now();
        set_hint("Recording stopped, file closed on the next write", now);
        return;
    }
    if (log_sd_raw_capture(true) != ESP_OK) {
        set_hint("Cannot record: the SD logger is not running", now);
        return;
    }
    if (!s_hook_set) {
        n2k_bus_set_raw_hook(raw_hook, NULL);
        s_hook_set = true;
    }
    nd_utc_ms_t u = ui_utc();
    s_utc_off_us = u ? (int64_t)u * 1000 - (int64_t)(nd_now_ms() * 1000ull) : 0;
    s_rec_t0 = now;
    set_hint("Recording raw frames to n2k.candump on the SD card", now);
}

/* ---- Dialog plumbing ---------------------------------------------------------------------------- */
static lv_obj_t *modal_open(dlg_t id, int w, int h)
{
    lv_obj_t *sc = ui_obj(lv_layer_top());
    s_sc[id] = sc;
    lv_obj_set_size(sc, UI_W, UI_H);
    lv_obj_add_flag(sc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(sc, ui_theme()->bg, 0);
    lv_obj_set_style_bg_opa(sc, LV_OPA_80, 0);
    lv_obj_t *d = ui_obj(sc);
    lv_obj_set_size(d, w, h);
    lv_obj_center(d);
    lv_obj_add_style(d, ui_st()->panel, 0);
    return d;
}

static void modal_close(dlg_t id)
{
    if (s_sc[id]) {
        lv_obj_delete_async(s_sc[id]);
        s_sc[id] = NULL;
    }
    if (id == DLG_DEV) {
        s_dev_l = s_dev_r = s_dev_title = NULL;
        s_btn_use = s_btn_use_lbl = NULL;
    } else if (id == DLG_PGN) {
        s_pgn_l = s_pgn_title = NULL;
    } else if (id == DLG_SRC) {
        s_src_msg = NULL;
    }
}

static void close_cb(lv_event_t *e)
{
    modal_close((dlg_t)(intptr_t)lv_event_get_user_data(e));
}

/* ---- Device card ------------------------------------------------------------------------------- */
static void dev_card_text(const n2k_device_t *d, nd_time_ms_t now)
{
    (void)now;
    char *p = s_txt_l;
    size_t cap = sizeof s_txt_l;
    int n = 0;
#define ADD(...) do { if ((size_t)n < cap) n += snprintf(p + n, cap - (size_t)n, __VA_ARGS__); } while (0)
    ADD("Address       0x%02X%s\n", d->address, d->has_name ? "" : "  (no address claim heard)");
    if (d->has_name) {
        const n2k_name_t *ni = &d->name_info;
        const char *mf = n2k_manufacturer_name(ni->manufacturer_code);
        const char *cn = class_name(ni->device_class);
        ADD("NAME          %08" PRIX32 "%08" PRIX32 "\n", (uint32_t)(d->name >> 32), (uint32_t)d->name);
        ADD("Unique no.    %u\n", (unsigned)ni->unique_number);
        ADD("Manufacturer  %u %s\n", (unsigned)ni->manufacturer_code, mf ? mf : "(unknown)");
        ADD("Instance      device %u, system %u\n", (unsigned)ni->device_instance, (unsigned)ni->system_instance);
        ADD("Function      %u, class %u %s\n", (unsigned)ni->device_function, (unsigned)ni->device_class, cn ? cn : "");
        ADD("Industry      %u%s, arbitrary addr. %s\n", (unsigned)ni->industry_group,
            ni->industry_group == N2K_INDUSTRY_MARINE ? " marine" : "", ni->arbitrary_address ? "yes" : "no");
    }
    ADD("Messages      %u, address changes %u\n", (unsigned)d->msg_count, (unsigned)d->address_changes);
    ADD("\nPRODUCT INFO (126996)\n");
    if (d->has_product) {
        const n2k_product_info_t *pi = &d->product;
        ADD("Model         %s\n", pi->model_id);
        ADD("SW version    %s\n", pi->software_version);
        ADD("Model version %s\n", pi->model_version);
        ADD("Serial        %s\n", pi->serial);
        if (pi->product_code_valid) {
            ADD("Product code  %u\n", (unsigned)pi->product_code);
        }
        if (pi->certification_level != 255) {
            ADD("Certification %u, load %u mA\n", (unsigned)pi->certification_level,
                pi->load_equivalency == 255 ? 0u : (unsigned)pi->load_equivalency * 50u);
        }
    } else {
        char g[96];
        n2k_reg_guess_text(d, g, sizeof g);
        ADD("None received yet.\nGuess from PGNs: %s\n", g);
    }
#undef ADD

    p = s_txt_r;
    cap = sizeof s_txt_r;
    n = 0;
#define ADD(...) do { if ((size_t)n < cap) n += snprintf(p + n, cap - (size_t)n, __VA_ARGS__); } while (0)
    for (int i = 0; i < d->n_pgns; i++) {
        char h[12];
        fmt_hz(h, sizeof h, d->pgn[i].rate_hz);
        ADD("%u  %s  %s Hz\n", (unsigned)d->pgn[i].pgn, pgn_name(d->pgn[i].pgn), h);
    }
    if (d->pgns_overflow) {
        ADD("(more PGNs than the %d remembered)\n", N2K_DEV_MAX_PGNS);
    }
    if (d->n_pgns == 0) {
        ADD("No messages yet.\n");
    }
#undef ADD
}

static void dev_card_refresh(nd_time_ms_t now)
{
    if (!s_sc[DLG_DEV] || !s_dev_l) {
        return;
    }
    const n2k_device_t *d = find_dev();
    if (!d) {
        set_txt(s_dev_l, "Device not on the bus any more.");
        set_txt(s_dev_r, "");
        btn_enable(s_btn_use, s_btn_use_lbl, false);
        return;
    }
    dev_card_text(d, now);
    set_txt(s_dev_l, s_txt_l);
    set_txt(s_dev_r, s_txt_r);
    char t[64];
    snprintf(t, sizeof t, "Device 0x%02X%s", d->address, d->is_self ? "  (this display)" : "");
    set_txt(s_dev_title, t);
    btn_enable(s_btn_use, s_btn_use_lbl, d->has_name && !d->is_self);
}

/* ---- "Use as source for..." ------------------------------------------------------------------------ */
static const set_id_t k_src_id[5] = { SET_SRC_HEADING, SET_SRC_GNSS, SET_SRC_STW, SET_SRC_DEPTH, SET_SRC_WIND };
static const char *const k_src_txt[5] = { "Heading / attitude", "GNSS position", "Speed through water", "Depth", "Apparent wind" };

static bool src_is_pinned(int i)
{
    uint8_t cur[8], mine[8];
    n2k_name_to_bytes(s_src_name, mine);
    return set_get_blob(k_src_id[i], cur, sizeof cur) == ND_OK && memcmp(cur, mine, 8) == 0;
}

static void src_refresh(void)
{
    if (!s_sc[DLG_SRC]) {
        return;
    }
    for (int i = 0; i < 5; i++) {
        set_txt(s_src_cur[i], src_is_pinned(i) ? "pinned to this device" : "automatic or other device");
    }
}

static void src_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    uint8_t blob[8];
    bool unpin = src_is_pinned(i);
    if (unpin) {
        memset(blob, 0, sizeof blob);
    } else {
        n2k_name_to_bytes(s_src_name, blob);
    }
    nd_err_t r = set_put_blob(k_src_id[i], blob, sizeof blob);
    if (r == ND_OK) {
        app_cfg_reload(nd_now_ms());
        set_txt(s_src_msg, unpin ? "Back to automatic selection" : "Pinned. Applies at once.");
    } else {
        set_txt(s_src_msg, "Could not store the setting");
    }
    src_refresh();
}

static void src_open_cb(lv_event_t *e)
{
    (void)e;
    const n2k_device_t *d = find_dev();
    if (!d || !d->has_name || s_sc[DLG_SRC]) {
        return;
    }
    s_src_name = d->name;
    lv_obj_t *dlg = modal_open(DLG_SRC, 560, 520);
    lv_obj_t *t = ui_label(dlg, &nd_ui_18, UI_TONE_TX, "Use this device as source for");
    lv_obj_set_pos(t, 20, 14);
    char b[96];
    snprintf(b, sizeof b, "Pins the NAME %08" PRIX32 "%08" PRIX32 ". Tap again to go back to automatic.",
             (uint32_t)(d->name >> 32), (uint32_t)d->name);
    lv_obj_t *h = ui_label(dlg, &nd_ui_14, UI_TONE_DIM, b);
    lv_obj_set_pos(h, 20, 42);
    for (int i = 0; i < 5; i++) {
        int y = 72 + i * 66;
        s_src_btn[i] = mk_btn(dlg, 20, y, 520, 60, "", src_cb, i, &s_src_btn_l[i]);
        lv_obj_set_style_text_align(s_src_btn_l[i], LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_set_width(s_src_btn_l[i], 260);
        lv_obj_align(s_src_btn_l[i], LV_ALIGN_LEFT_MID, 12, 0);
        lv_label_set_text(s_src_btn_l[i], k_src_txt[i]);
        s_src_cur[i] = ui_label(s_src_btn[i], &nd_ui_12, UI_TONE_DIM, "");
        lv_obj_align(s_src_cur[i], LV_ALIGN_RIGHT_MID, -12, 0);
    }
    s_src_msg = ui_label(dlg, &nd_ui_14, UI_TONE_OK, "");
    lv_obj_set_pos(s_src_msg, 20, 408);
    mk_btn(dlg, 20, 440, 200, 64, "Close", close_cb, DLG_SRC, NULL);
    src_refresh();
}

static void dev_open(int idx)
{
    if (idx < 0 || idx >= s_nvdev || s_sc[DLG_DEV]) {
        return;
    }
    const n2k_device_t *d = &B->vdev[idx];
    B->cdev = *d;
    s_card_dev_ok = true;
    s_dk_has_name = d->has_name;
    s_dk_name = d->name;
    s_dk_addr = d->address;
    lv_obj_t *dlg = modal_open(DLG_DEV, 720, 520);
    s_dev_title = ui_label(dlg, &nd_ui_18, UI_TONE_TX, "");
    lv_obj_set_pos(s_dev_title, 20, 14);
    s_dev_l = ui_label(dlg, &nd_ui_14, UI_TONE_TX, "");
    lv_obj_set_pos(s_dev_l, 20, 48);
    lv_obj_set_width(s_dev_l, 360);
    lv_obj_t *cap = ui_label(dlg, &nd_ui_12, UI_TONE_DIM, "PGNS SENT, MESSAGES PER SECOND");
    lv_obj_set_pos(cap, 400, 50);
    lv_obj_t *sc = ui_obj(dlg);
    lv_obj_set_pos(sc, 400, 70);
    lv_obj_set_size(sc, 300, 372);
    lv_obj_add_style(sc, ui_st()->panel2, 0);
    lv_obj_add_flag(sc, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(sc, LV_DIR_VER);
    s_dev_r = ui_label(sc, &nd_ui_12, UI_TONE_TX, "");
    lv_obj_set_pos(s_dev_r, 8, 6);
    lv_obj_set_width(s_dev_r, 284);
    s_btn_use = mk_btn(dlg, 20, 450, 260, 56, "Use as source for...", src_open_cb, 0, &s_btn_use_lbl);
    mk_btn(dlg, 480, 450, 220, 56, "Close", close_cb, DLG_DEV, NULL);
    dev_card_refresh(nd_now_ms());
}

/* ---- PGN card ------------------------------------------------------------------------------------- */
static void pgn_card_refresh(void)
{
    if (!s_sc[DLG_PGN] || !s_pgn_l) {
        return;
    }
    const n2k_mon_entry_t *e = find_mon();
    if (!e) {
        set_txt(s_pgn_l, "This message is not in the monitor table any more.");
        return;
    }
    char dec[160], hz[12];
    n2k_mon_format(e, dec, sizeof dec);
    n2k_mon_hex(e, s_hex, sizeof s_hex);
    fmt_hz(hz, sizeof hz, e->rate_hz);
    snprintf(s_txt_p, sizeof s_txt_p,
             "Source 0x%02X, destination %s0x%02X, priority %u, %s\n"
             "Messages %u, %s Hz, last interval %u ms\n"
             "This firmware decodes it: %s\n\n"
             "DECODED\n%s\n\nRAW (%u bytes)\n%s",
             e->src, e->dest == 255 ? "all " : "", e->dest, (unsigned)e->priority,
             e->fast_packet ? "fast packet" : "single frame", (unsigned)e->count, hz, (unsigned)e->interval_ms,
             e->decodable ? "yes" : "no", dec, (unsigned)e->len, s_hex);
    set_txt(s_pgn_l, s_txt_p);
    char t[96];
    snprintf(t, sizeof t, "PGN %u  %s", (unsigned)e->pgn, pgn_name(e->pgn));
    set_txt(s_pgn_title, t);
}

static void pgn_open(int idx)
{
    if (idx < 0 || idx >= s_nvmon || s_sc[DLG_PGN]) {
        return;
    }
    B->cmon = B->vmon[idx];
    s_card_mon_ok = true;
    s_pk_pgn = B->cmon.pgn;
    s_pk_src = B->cmon.src;
    lv_obj_t *dlg = modal_open(DLG_PGN, 700, 440);
    s_pgn_title = ui_label(dlg, &nd_ui_18, UI_TONE_TX, "");
    lv_obj_set_pos(s_pgn_title, 20, 14);
    s_pgn_l = ui_label(dlg, &nd_ui_14, UI_TONE_TX, "");
    lv_obj_set_pos(s_pgn_l, 20, 50);
    lv_obj_set_width(s_pgn_l, 660);
    lv_label_set_long_mode(s_pgn_l, LV_LABEL_LONG_MODE_WRAP);
    mk_btn(dlg, 20, 364, 200, 64, "Close", close_cb, DLG_PGN, NULL);
    pgn_card_refresh();
}

/* ---- Mode switch dialog ------------------------------------------------------------------------------ */
static void mode_ok_cb(lv_event_t *e)
{
    (void)e;
    bool listen = s_pending_mode_listen;
    set_put_i(SET_N2K_MODE, listen ? SET_N2K_LISTEN_ONLY : SET_N2K_ADDRESS);
    esp_err_t r = n2k_bus_set_listen_only(listen);
    app_cfg_reload(nd_now_ms());
    set_hint(r == ESP_OK ? (listen ? "Switching to listen-only. The display no longer transmits."
                                   : "Switching to address claim. The display now transmits on the bus.")
                         : "Mode switch failed (bus driver not running)",
             nd_now_ms());
    modal_close(DLG_MODE);
}

static void mode_open_cb(lv_event_t *e)
{
    (void)e;
    if (s_sc[DLG_MODE] || !s_have_bus) {
        return;
    }
    s_pending_mode_listen = s_nstate != N2K_NODE_LISTEN_ONLY;
    lv_obj_t *dlg = modal_open(DLG_MODE, 640, 330);
    lv_obj_t *t = ui_label(dlg, &nd_ui_18, UI_TONE_TX,
                           s_pending_mode_listen ? "Switch to listen-only?" : "Switch to address claim?");
    lv_obj_set_pos(t, 20, 14);
    lv_obj_t *m = ui_label(dlg, &nd_ui_15, UI_TONE_TX,
        s_pending_mode_listen
            ? "Listen-only never transmits. The display releases its bus address and disappears from "
              "the device list of other equipment. Request device info stops working."
            : "Address mode TRANSMITS on the NMEA 2000 bus. The display claims an address (preferred "
              "0x80), announces itself with PGN 60928 / 126996, answers requests and can ask the other "
              "devices for their product info. A faulty claim can disturb the bus, so use it only when "
              "you need it. Listen-only is the safe setting.");
    lv_obj_set_pos(m, 20, 52);
    lv_obj_set_width(m, 600);
    lv_label_set_long_mode(m, LV_LABEL_LONG_MODE_WRAP);
    mk_btn(dlg, 20, 250, 200, 64, "Cancel", close_cb, DLG_MODE, NULL);
    lv_obj_t *ol;
    lv_obj_t *ok = mk_btn(dlg, 340, 250, 280, 64, s_pending_mode_listen ? "Switch to listen-only" : "Switch to address claim",
                          mode_ok_cb, 0, &ol);
    lv_obj_set_style_border_color(ok, ui_theme()->acc, 0);
    ui_set_tone(ol, UI_TONE_ACC);
}

/* ---- Toolbar / list callbacks -------------------------------------------------------------------------- */
static void apply_view(void);

static void view_cb(lv_event_t *e)
{
    s_view = (view_t)(intptr_t)lv_event_get_user_data(e);
    apply_view();
}

static void a_cb(lv_event_t *e)      /* Request device info / Pause */
{
    (void)e;
    nd_time_ms_t now = nd_now_ms();
    if (s_view == V_PGN) {
        s_paused = !s_paused;
        if (!s_paused) {
            s_mon_valid = false;     /* resume: refresh at the next tick */
        }
        return;
    }
    if (!s_have_bus || s_nstate == N2K_NODE_LISTEN_ONLY) {
        set_hint("Request device info needs address claim mode: listen-only never transmits", now);
        return;
    }
    set_hint(n2k_bus_request_device_info() == ESP_OK ? "Request sent. Devices answer within a few seconds."
                                                    : "Request not sent (bus busy or not running)", now);
}

static void b_cb(lv_event_t *e)      /* PGN filter: cycle through the devices */
{
    (void)e;
    int cur = s_filter;
    int best = -1;
    for (int i = 0; i < s_naddrs; i++) {
        int a = B->addrs[i];
        if (a > cur) {
            best = a;
            break;
        }
    }
    s_filter = best;           /* -1 after the last device = all */
    s_off_pgn = 0;
    s_mon_valid = false;       /* re-copy once, even while paused */
}

static void rec_cb(lv_event_t *e)
{
    (void)e;
    rec_toggle(nd_now_ms());
}

static void page_cb(lv_event_t *e)
{
    int dir = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_view == V_DEV) {
        s_off_dev += dir * s_dn;
    } else {
        s_off_pgn += dir * s_pn;
        s_mon_valid = false;
    }
}

static void drow_cb(lv_event_t *e)
{
    dev_open((int)(intptr_t)lv_event_get_user_data(e));
}

static void prow_cb(lv_event_t *e)
{
    pgn_open((int)(intptr_t)lv_event_get_user_data(e));
}

static void apply_view(void)
{
    const bool dev = s_view == V_DEV;
    sel_style(s_seg_b[0], s_seg_l[0], dev);
    sel_style(s_seg_b[1], s_seg_l[1], !dev);
    show(s_btn_b, !dev);
    for (int i = 0; i < 6; i++) {
        show(s_dhdr[i], dev);
    }
    for (int i = 0; i < 5; i++) {
        show(s_phdr[i], !dev);
    }
    for (int i = 0; i < s_dn; i++) {
        show(s_dr[i].row, false);
    }
    for (int i = 0; i < s_pn; i++) {
        show(s_pr[i].row, false);
    }
}

/* ---- Pill ---------------------------------------------------------------------------------------------- */
static void pill_style(lv_obj_t *pill, lv_obj_t *lbl, n2k_dev_state_t st, bool self, bool gone_hide)
{
    (void)gone_hide;
    const ui_theme_t *k = ui_theme();
    const char *txt;
    lv_color_t bg, bd;
    if (self) {
        txt = "THIS"; bg = k->panel2; bd = k->acc;
    } else if (st == N2K_DEV_ONLINE) {
        txt = "ONLINE"; bg = k->ok_bg; bd = k->ok;
    } else if (st == N2K_DEV_SILENT) {
        txt = "SILENT"; bg = k->warn_bg; bd = k->warn;
    } else {
        txt = "GONE"; bg = k->panel2; bd = k->al;
    }
    lv_obj_set_style_bg_color(pill, bg, 0);
    lv_obj_set_style_border_color(pill, bd, 0);
    lv_obj_set_style_text_color(lbl, bd, 0);
    set_txt(lbl, txt);
}

/* ---- Refresh ---------------------------------------------------------------------------------------------- */
static void stats_refresh(void)
{
    char b[40];
    if (!s_have_bus) {
        for (int i = 0; i < 6; i++) {
            set_txt(s_st_val[i], i == 5 ? "No bus" : UI_NODATA);
        }
        return;
    }
    snprintf(b, sizeof b, "%.0f %%", s_stats.load_pct);
    set_txt(s_st_val[0], b);
    ui_set_tone(s_st_val[0], s_stats.load_pct >= 60.0 ? UI_TONE_WARN : UI_TONE_TX);
    snprintf(b, sizeof b, "%.0f", s_stats.fps);
    set_txt(s_st_val[1], b);
    snprintf(b, sizeof b, "%d", s_ndev);
    set_txt(s_st_val[2], b);
    snprintf(b, sizeof b, "%u", (unsigned)s_stats.hw.bus_errors);
    set_txt(s_st_val[3], b);
    ui_set_tone(s_st_val[3], s_stats.hw.bus_errors ? UI_TONE_WARN : UI_TONE_TX);
    snprintf(b, sizeof b, "%u", (unsigned)s_stats.hw.dropped_frames);
    set_txt(s_st_val[4], b);
    ui_set_tone(s_st_val[4], s_stats.hw.dropped_frames ? UI_TONE_AL : UI_TONE_TX);
    switch (s_nstate) {
    case N2K_NODE_LISTEN_ONLY:   snprintf(b, sizeof b, "Listen-only"); break;
    case N2K_NODE_CLAIMED:       snprintf(b, sizeof b, "Address 0x%02X", s_self_addr); break;
    case N2K_NODE_CLAIMING:      snprintf(b, sizeof b, "Claiming..."); break;
    case N2K_NODE_CANNOT_CLAIM:  snprintf(b, sizeof b, "Cannot claim"); break;
    default:                     snprintf(b, sizeof b, "Starting"); break;
    }
    set_txt(s_st_val[5], b);
    ui_set_tone(s_st_val[5], s_nstate == N2K_NODE_CANNOT_CLAIM ? UI_TONE_AL : UI_TONE_TX);
}

static void toolbar_refresh(nd_time_ms_t now)
{
    const bool listen = !s_have_bus || s_nstate == N2K_NODE_LISTEN_ONLY;
    if (s_view == V_DEV) {
        set_txt(s_lbl_a, "Request device info");
        btn_enable(s_btn_a, s_lbl_a, !listen);
    } else {
        set_txt(s_lbl_a, s_paused ? "Resume" : "Pause");
        btn_enable(s_btn_a, s_lbl_a, true);
        sel_style(s_btn_a, s_lbl_a, s_paused);
        char f[32];
        if (s_filter < 0) {
            snprintf(f, sizeof f, "Filter: all");
        } else {
            snprintf(f, sizeof f, "Filter: 0x%02X", s_filter);
        }
        set_txt(s_lbl_b, f);
    }
    if (s_view == V_DEV) {
        sel_style(s_btn_a, s_lbl_a, false);
        if (listen) {
            ui_set_tone(s_lbl_a, UI_TONE_DIM);
        }
    }

    /* Record */
    log_sd_status_t st;
    memset(&st, 0, sizeof st);
    if (g_app.sd_ok) {
        log_sd_get_status(&st);
    }
    char r[64], sz[24];
    if (!g_app.sd_ok) {
        snprintf(r, sizeof r, "Record to SD\n(no SD card)");
    } else if (st.raw_active) {
        fmt_size(sz, sizeof sz, st.raw_bytes);
        if (s_rec_t0) {
            char d[16];
            unsigned sec = (unsigned)((now - s_rec_t0) / 1000u);
            snprintf(d, sizeof d, "%u:%02u", sec / 60u, sec % 60u);
            snprintf(r, sizeof r, "Stop recording\n%s  %s", d, sz);
        } else {
            snprintf(r, sizeof r, "Stop recording\n%s", sz);
        }
        if (!s_utc_off_us) {
            nd_utc_ms_t u = ui_utc();
            if (u) {
                s_utc_off_us = (int64_t)u * 1000 - (int64_t)(nd_now_ms() * 1000ull);
            }
        }
    } else if (st.raw_stopped_by_limit) {
        fmt_size(sz, sizeof sz, st.raw_bytes);
        snprintf(r, sizeof r, "Record to SD\nstopped at limit %s", sz);
    } else {
        snprintf(r, sizeof r, "Record to SD");
    }
    set_txt(s_lbl_rec, r);
    btn_enable(s_btn_rec, s_lbl_rec, g_app.sd_ok);
    sel_style(s_btn_rec, s_lbl_rec, st.raw_active);

    /* Mode */
    set_txt(s_lbl_mode, listen ? "Mode: listen-only\nChange..." : "Mode: address claim\nChange...");
    btn_enable(s_btn_mode, s_lbl_mode, s_have_bus);

    /* Hint line: last message for a while, else the standing explanation */
    const char *h;
    ui_tone_t tone = UI_TONE_DIM;
    if (s_hint_until > now && s_hint_msg[0]) {
        h = s_hint_msg;
        tone = UI_TONE_TX;
    } else if (s_view == V_DEV && listen) {
        h = "Request device info is disabled: listen-only mode never transmits on the bus. "
            "Switch the mode to use it.";
    } else if (s_view == V_PGN && s_paused) {
        h = "Paused. The table is frozen; tap Resume to refresh it.";
    } else {
        h = "Tap a row for details.";
    }
    set_txt(s_hint, h);
    ui_set_tone(s_hint, tone);
}

static void dev_list_refresh(void)
{
    int maxoff = s_ndev > s_dn ? s_ndev - s_dn : 0;
    for (int i = 0; i < s_dn; i++) {
        drow_t *r = &s_dr[i];
        if (i >= s_nvdev) {
            show(r->row, false);
            continue;
        }
        show(r->row, true);
        const n2k_device_t *d = &B->vdev[i];
        char a[8], l1[80], l2[64], fn[40], pg[112], hz[12];
        if (d->address < 254) {
            snprintf(a, sizeof a, "0x%02X", d->address);
        } else {
            snprintf(a, sizeof a, "---");
        }
        const char *mf = d->has_name ? n2k_manufacturer_name(d->name_info.manufacturer_code) : NULL;
        if (d->has_product && d->product.model_id[0]) {
            snprintf(l1, sizeof l1, "%s%s%s", mf ? mf : "", mf ? " " : "", d->product.model_id);
            snprintf(l2, sizeof l2, "SW %s", d->product.software_version[0] ? d->product.software_version : "---");
        } else {
            const char *g = n2k_reg_guess_type(d);
            if (d->is_self) {
                snprintf(l1, sizeof l1, "This display");
                snprintf(l2, sizeof l2, "%s", mf ? mf : "");
            } else {
                snprintf(l1, sizeof l1, "%s", g ? g : (mf ? mf : "Unknown device"));
                snprintf(l2, sizeof l2, "%s%sno product info%s", mf && g ? mf : "", mf && g ? ", " : "",
                         g ? ", guessed from PGNs" : "");
            }
        }
        const char *cn = d->has_name ? class_name(d->name_info.device_class) : NULL;
        if (d->has_name) {
            snprintf(fn, sizeof fn, "%s", cn ? cn : "Function ");
            if (!cn) {
                size_t u = strlen(fn);
                snprintf(fn + u, sizeof fn - u, "%u", (unsigned)d->name_info.device_class);
            }
        } else {
            snprintf(fn, sizeof fn, "no claim yet");
        }
        int n = snprintf(pg, sizeof pg, "%u PGN%s", (unsigned)d->n_pgns, d->n_pgns == 1 ? "" : "s");
        for (int k = 0; k < d->n_pgns && n < (int)sizeof pg - 10; k++) {
            n += snprintf(pg + n, sizeof pg - (size_t)n, "%s%u", k == 0 ? ": " : " ", (unsigned)d->pgn[k].pgn);
        }
        fmt_hz(hz, sizeof hz, d->msg_rate_hz);
        set_txt(r->addr, a);
        set_txt(r->dev, l1);
        set_txt(r->dev2, l2);
        set_txt(r->func, fn);
        set_txt(r->pg, pg);
        set_txt(r->rate, hz);
        pill_style(r->pill, r->pill_lbl, d->state, d->is_self, false);
    }
    char b[32];
    if (s_ndev == 0) {
        snprintf(b, sizeof b, "no devices");
    } else {
        int last = s_off_dev + s_dn < s_ndev ? s_off_dev + s_dn : s_ndev;
        snprintf(b, sizeof b, "%d-%d\nof %d", s_off_dev + 1, last, s_ndev);
    }
    set_txt(s_range, b);
    btn_enable(s_btn_up, s_lbl_up, s_off_dev > 0);
    btn_enable(s_btn_dn, s_lbl_dn, s_off_dev < maxoff);
}

static void pgn_list_refresh(void)
{
    int maxoff = s_nmsort > s_pn ? s_nmsort - s_pn : 0;
    for (int i = 0; i < s_pn; i++) {
        prow_t *r = &s_pr[i];
        if (i >= s_nvmon) {
            show(r->row, false);
            continue;
        }
        show(r->row, true);
        const n2k_mon_entry_t *e = &B->vmon[i];
        char b[24], dec[128], hz[12];
        snprintf(b, sizeof b, "%u", (unsigned)e->pgn);
        set_txt(r->pgn, b);
        set_txt(r->name, e->decodable ? pgn_name(e->pgn) : "(not decoded)");
        snprintf(b, sizeof b, "0x%02X", e->src);
        set_txt(r->src, b);
        fmt_hz(hz, sizeof hz, e->rate_hz);
        set_txt(r->hz, hz);
        n2k_mon_format(e, dec, sizeof dec);
        set_txt(r->txt, dec);
    }
    char b[32];
    if (s_nmsort == 0) {
        snprintf(b, sizeof b, "no PGNs");
    } else {
        int last = s_off_pgn + s_pn < s_nmsort ? s_off_pgn + s_pn : s_nmsort;
        snprintf(b, sizeof b, "%d-%d\nof %d", s_off_pgn + 1, last, s_nmsort);
    }
    set_txt(s_range, b);
    btn_enable(s_btn_up, s_lbl_up, s_off_pgn > 0);
    btn_enable(s_btn_dn, s_lbl_dn, s_off_pgn < maxoff);
}

/* ---- Section hooks ------------------------------------------------------------------------------------------ */
static void n2k_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    (void)snap;
    if (!s_root || !B) {
        return;
    }
    const bool want_mon = (s_view == V_PGN) && (!s_paused || !s_mon_valid);
    collect(want_mon, s_sc[DLG_DEV] != NULL, s_sc[DLG_PGN] != NULL && !s_paused);

    lv_style_set_bg_color(&s_prs, ui_theme()->line);
    stats_refresh();
    toolbar_refresh(now);
    if (s_view == V_DEV) {
        dev_list_refresh();
    } else {
        pgn_list_refresh();
    }
    dev_card_refresh(now);
    pgn_card_refresh();
    src_refresh();
}

static void n2k_hide(void)
{
    for (int i = 0; i < DLG_COUNT; i++) {
        modal_close((dlg_t)i);
    }
    /* The page deletes the container (and all widgets) right after this returns. */
    s_root = s_list = NULL;
    memset(s_st_val, 0, sizeof s_st_val);
    memset(s_seg_b, 0, sizeof s_seg_b);
    memset(s_seg_l, 0, sizeof s_seg_l);
    s_btn_a = s_lbl_a = s_btn_b = s_lbl_b = s_btn_rec = s_lbl_rec = s_btn_mode = s_lbl_mode = NULL;
    s_hint = s_range = s_btn_up = s_btn_dn = s_lbl_up = s_lbl_dn = NULL;
    memset(s_dhdr, 0, sizeof s_dhdr);
    memset(s_phdr, 0, sizeof s_phdr);
    memset(s_dr, 0, sizeof s_dr);
    memset(s_pr, 0, sizeof s_pr);
    memset(s_sc, 0, sizeof s_sc);
    memset(s_src_btn_l, 0, sizeof s_src_btn_l);
    memset(s_src_btn, 0, sizeof s_src_btn);
    memset(s_src_cur, 0, sizeof s_src_cur);
    s_dev_l = s_dev_r = s_dev_title = s_pgn_l = s_pgn_title = s_src_msg = s_btn_use = s_btn_use_lbl = NULL;
    s_card_dev_ok = s_card_mon_ok = false;
    heap_caps_free(B);
    B = NULL;
}

static void n2k_create(lv_obj_t *parent)
{
    static bool s_prs_init;
    if (!s_prs_init) {
        lv_style_init(&s_prs);       /* once: widgets of earlier shows are gone, the style lives on */
        s_prs_init = true;
    }
    lv_style_set_bg_color(&s_prs, ui_theme()->line);

    lv_obj_update_layout(parent);
    s_pw = lv_obj_get_content_width(parent);
    s_ph = lv_obj_get_content_height(parent);
    if (s_pw < 600) {
        s_pw = 600;
    }
    if (s_ph < 300) {
        s_ph = 300;
    }
    s_dn = (LIST_H - ROW_Y0 - 4) / DROW_H;
    s_pn = (LIST_H - ROW_Y0 - 4) / PROW_H;
    s_dn = s_dn < 1 ? 1 : (s_dn > DROW_MAX ? DROW_MAX : s_dn);
    s_pn = s_pn < 1 ? 1 : (s_pn > PROW_MAX ? PROW_MAX : s_pn);

    s_root = ui_obj(parent);
    lv_obj_set_size(s_root, s_pw, s_ph);
    lv_obj_set_pos(s_root, 0, 0);

    s_off_dev = s_off_pgn = 0;
    s_paused = false;
    s_mon_valid = false;
    s_card_dev_ok = s_card_mon_ok = false;
    s_ndev = s_nvdev = s_nmsort = s_nvmon = s_naddrs = 0;
    B = heap_caps_calloc(1, sizeof *B, MALLOC_CAP_SPIRAM);
    if (!B) {
        lv_obj_t *m = ui_label(s_root, &nd_ui_18, UI_TONE_AL, "Not enough memory");
        lv_obj_set_pos(m, 12, 12);
        return;
    }

    /* Stat tiles */
    static const char *const cap[6] = { "BUS LOAD", "FRAMES/S", "DEVICES", "RX ERRORS", "DROPPED", "MODE" };
    int x = 0;
    for (int i = 0; i < 6; i++) {
        int w = i == 5 ? PW - x : 100;
        lv_obj_t *t = ui_obj(s_root);
        lv_obj_set_pos(t, x, STAT_Y);
        lv_obj_set_size(t, w, STAT_H);
        lv_obj_add_style(t, ui_st()->panel, 0);
        lv_obj_t *c = ui_label(t, &nd_ui_12, UI_TONE_DIM, cap[i]);
        lv_obj_set_pos(c, 8, 4);
        s_st_val[i] = ui_label(t, i == 5 ? &nd_ui_18 : &nd_num_24, UI_TONE_TX, "");
        lv_obj_set_pos(s_st_val[i], 8, i == 5 ? 24 : 20);
        x += 106;
    }

    /* Toolbar */
    static const char *const seg[2] = { "Devices", "PGN monitor" };
    for (int i = 0; i < 2; i++) {
        s_seg_b[i] = mk_btn(s_root, i * 88, TOOL_Y, 88, TOOL_H, seg[i], view_cb, i, &s_seg_l[i]);
    }
    const int bw = (PW - 184 - 3 * 6) / 4;
    s_btn_a = mk_btn(s_root, 184, TOOL_Y, bw, TOOL_H, "Request device info", a_cb, 0, &s_lbl_a);
    s_btn_b = mk_btn(s_root, 184 + (bw + 6), TOOL_Y, bw, TOOL_H, "Filter: all", b_cb, 0, &s_lbl_b);
    s_btn_rec = mk_btn(s_root, 184 + 2 * (bw + 6), TOOL_Y, bw, TOOL_H, "Record to SD", rec_cb, 0, &s_lbl_rec);
    s_btn_mode = mk_btn(s_root, 184 + 3 * (bw + 6), TOOL_Y, bw, TOOL_H, "Mode", mode_open_cb, 0, &s_lbl_mode);

    /* List panel */
    s_list = ui_obj(s_root);
    lv_obj_set_pos(s_list, 0, LIST_Y);
    lv_obj_set_size(s_list, LIST_W, LIST_H);
    lv_obj_add_style(s_list, ui_st()->panel, 0);

    static const char *const dh[6] = { "ADDR", "DEVICE", "FUNCTION", "SENDS PGNS", "MSG/S", "STATUS" };
    static const int dx[6] = { 8, 54, 232, 340, 494, 540 };
    static const int dw[6] = { 44, 174, 104, 150, 40, 68 };
    for (int i = 0; i < 6; i++) {
        s_dhdr[i] = mk_lbl(s_list, &nd_ui_12, UI_TONE_DIM, dx[i], 6, dw[i]);
        lv_label_set_text(s_dhdr[i], dh[i]);
    }
    static const char *const ph[5] = { "PGN", "NAME", "SRC", "HZ", "LAST DECODED VALUE" };
    static const int px[5] = { 8, 70, 226, 272, 322 };
    static const int pw[5] = { 58, 150, 44, 46, 316 };
    for (int i = 0; i < 5; i++) {
        s_phdr[i] = mk_lbl(s_list, &nd_ui_12, UI_TONE_DIM, px[i], 6, pw[i]);
        lv_label_set_text(s_phdr[i], ph[i]);
    }

    for (int i = 0; i < s_dn; i++) {
        drow_t *r = &s_dr[i];
        r->row = ui_obj(s_list);
        lv_obj_set_pos(r->row, 0, ROW_Y0 + i * DROW_H);
        lv_obj_set_size(r->row, LIST_W, DROW_H);
        lv_obj_add_flag(r->row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_style(r->row, &s_prs, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(r->row, 1, 0);
        lv_obj_set_style_border_side(r->row, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_color(r->row, ui_theme()->line, 0);
        lv_obj_add_event_cb(r->row, drow_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        r->addr = mk_lbl(r->row, &nd_ui_15, UI_TONE_TX, 8, 14, 44);
        r->dev = mk_lbl(r->row, &nd_ui_15, UI_TONE_TX, 54, 6, 174);
        r->dev2 = mk_lbl(r->row, &nd_ui_12, UI_TONE_DIM, 54, 27, 174);
        lv_obj_set_height(r->dev, nd_ui_15.line_height);    /* one line: a long name ends in an ellipsis */
        lv_obj_set_height(r->dev2, nd_ui_12.line_height);   /* instead of running into the version */
        r->func = mk_lbl(r->row, &nd_ui_14, UI_TONE_TX, 232, 15, 104);
        lv_obj_align(r->func, LV_ALIGN_LEFT_MID, 232, 0);   /* two lines stay inside the row */
        r->pg = mk_lbl(r->row, &nd_ui_12, UI_TONE_DIM, 340, 8, 150);
        lv_label_set_long_mode(r->pg, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_height(r->pg, 32);
        r->rate = mk_lbl(r->row, &nd_ui_15, UI_TONE_TX, 494, 14, 40);
        lv_obj_set_style_text_align(r->rate, LV_TEXT_ALIGN_RIGHT, 0);
        r->pill = ui_obj(r->row);
        lv_obj_set_pos(r->pill, 540, 13);
        lv_obj_set_size(r->pill, 68, 22);
        lv_obj_set_style_bg_opa(r->pill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(r->pill, 1, 0);
        lv_obj_set_style_radius(r->pill, 11, 0);
        r->pill_lbl = ui_label(r->pill, &nd_ui_12, UI_TONE_TX, "");
        lv_obj_center(r->pill_lbl);
    }
    for (int i = 0; i < s_pn; i++) {
        prow_t *r = &s_pr[i];
        r->row = ui_obj(s_list);
        lv_obj_set_pos(r->row, 0, ROW_Y0 + i * PROW_H);
        lv_obj_set_size(r->row, LIST_W, PROW_H);
        lv_obj_add_flag(r->row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_style(r->row, &s_prs, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(r->row, 1, 0);
        lv_obj_set_style_border_side(r->row, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_color(r->row, ui_theme()->line, 0);
        lv_obj_add_event_cb(r->row, prow_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        r->pgn = mk_lbl(r->row, &nd_ui_15, UI_TONE_TX, 8, 10, 58);
        r->name = mk_lbl(r->row, &nd_ui_14, UI_TONE_TX, 70, 11, 150);
        r->src = mk_lbl(r->row, &nd_ui_15, UI_TONE_TX, 226, 10, 44);
        r->hz = mk_lbl(r->row, &nd_ui_15, UI_TONE_TX, 272, 10, 46);
        r->txt = mk_lbl(r->row, &nd_ui_14, UI_TONE_TX, 322, 11, 316);
    }

    /* Pager column */
    s_btn_up = mk_btn(s_root, PW - PAGER_W, LIST_Y, PAGER_W, 64, "Up", page_cb, -1, &s_lbl_up);
    s_btn_dn = mk_btn(s_root, PW - PAGER_W, LIST_Y + 70, PAGER_W, 64, "Down", page_cb, 1, &s_lbl_dn);
    s_range = ui_label(s_root, &nd_ui_12, UI_TONE_DIM, "");
    lv_obj_set_pos(s_range, PW - PAGER_W + 4, LIST_Y + 142);
    lv_obj_set_width(s_range, PAGER_W - 4);

    s_hint = ui_label(s_root, &nd_ui_14, UI_TONE_DIM, "");
    lv_label_set_long_mode(s_hint, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(s_hint, 2, HINT_Y);
    lv_obj_set_size(s_hint, PW - 4, 18);

    apply_view();
}

const ui_set_section_t ui_set_sec_n2k = {
    .name = "NMEA 2000 bus",
    .create = n2k_create,
    .update = n2k_update,
    .on_hide = n2k_hide,
};
