/**
 * @file ui_page_settings_ruuvi.c
 * @brief Settings > RuuviTags (wave 7, R6; SPEC 18 F-RUU-2/3/6, mockup v0.12 setRuuvi()): the added tags
 *        and those heard nearby, the Add page and the Edit page.
 *
 * Every change goes straight through app_ruuvi_* and takes effect at once (stored by the nav loop). The
 * section rebuilds its container when the view or the set of listed tags changes; a rebuild asked for from a
 * button's own callback is done with lv_async_call, because it deletes that button. The list keeps the order
 * of the nearby tags while the same ones are there, so a row does not move away under the finger.
 *
 * Two dialogs on lv_layer_top(), only while open: the name keyboard and "Remove this tag?".
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_timer.h"
#include "nm_units.h"
#include "ui_ruuvi.h"
#include "ui_settings.h"

#define W            710                  /* content width of the section */
#define NEAR_SHOWN   5
#define ARROW_BACK   "< Tags"

static const char *const PLACES[] = { "Cabin", "Outside", "Fridge", "Freezer", "Engine room", "Battery locker",
                                      "Forepeak", "Aft cabin", "Bilge" };
#define PLACE_N      ((int)(sizeof PLACES / sizeof PLACES[0]))

typedef struct {
    lv_obj_t *val, *hum, *info, *batt, *name, *use, *pill, *rssi;
} lrow_t;

static EXT_RAM_BSS_ATTR struct {
    lv_obj_t     *root;
    ui_ruu_view_t view;
    int           slot;                   /* edit */
    set_theme_t   theme;
    bool          pending;                /* rebuild scheduled */
    /* list */
    uint32_t      key;
    lrow_t        tag[RUU_SLOTS], near[NEAR_SHOWN];
    int           ntag, tag_slot[RUU_SLOTS];
    int           nnear;
    uint8_t       near_mac[NEAR_SHOWN][6];
    lv_obj_t     *msg;
    /* add */
    ruu_near_t    add;
    char          add_name[SET_RUUVI_NAME_MAX + 1];
    int           add_use;
    lv_obj_t     *a_info, *a_place[PLACE_N + 1], *a_place_l[PLACE_N + 1], *a_btn, *a_btn_l;
    ui_seg_t      a_seg;
    /* edit */
    lv_obj_t     *e_name, *e_info, *e_desc_baro, *e_val[4], *e_tog[4], *e_knob[4];
    ui_seg_t      e_seg;
} s;

/* dialogs */
static lv_obj_t *s_kb_sc, *s_kb, *s_kb_fld, *s_kb_err;
static char s_kb_text[SET_RUUVI_NAME_MAX + 1];
static bool s_kb_shift, s_kb_sym, s_kb_rename;
static lv_obj_t *s_rm_sc;
static lv_style_t s_kb_item, s_kb_main;
static bool s_style_init;

static ui_ruu_view_t s_want_view = UI_RUU_LIST;
static int s_want_slot;

static void build(void);

static nd_time_ms_t now_ms(void) { return (nd_time_ms_t)(esp_timer_get_time() / 1000); }

static void build_async(void *p)
{
    (void)p;
    s.pending = false;
    if (s.root) {
        build();
    }
}

static void rebuild(void)
{
    if (s.root && !s.pending) {
        s.pending = true;
        lv_async_call(build_async, NULL);
    }
}

static void show(ui_ruu_view_t v, int slot)
{
    s.view = v;
    s.slot = slot;
    rebuild();
}

/* ---- Widgets --------------------------------------------------------------------------------- */
static lv_obj_t *mk_row(int h, bool line)
{
    lv_obj_t *r = ui_obj(s.root);
    lv_obj_set_size(r, W, h);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_CLICKABLE);
    if (line) {
        lv_obj_set_style_border_width(r, 1, 0);
        lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(r, ui_theme()->line, 0);
    }
    return r;
}

static lv_obj_t *mk_lbl(lv_obj_t *p, const lv_font_t *f, ui_tone_t tone, int x, int y, const char *t)
{
    lv_obj_t *l = ui_label(p, f, tone, t);
    lv_obj_set_pos(l, x, y);
    return l;
}

static lv_obj_t *mk_box(lv_obj_t *p, const lv_font_t *f, ui_tone_t tone, int x, int y, int w, lv_text_align_t al)
{
    lv_obj_t *l = mk_lbl(p, f, tone, x, y, "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(l, w, f->line_height);
    lv_obj_set_style_text_align(l, al, 0);
    return l;
}

static void caption(lv_obj_t *row, int y, const char *t)
{
    char b[64];
    snprintf(b, sizeof b, "%s", t);
    ui_ruu_upper(b);
    lv_obj_t *l = mk_lbl(row, &nd_ui_12, UI_TONE_DIM, 0, y, b);
    lv_obj_add_style(l, ui_st()->lbl, 0);
}

static lv_obj_t *mk_wrap(lv_obj_t *p, const lv_font_t *f, int x, int y, int w, const char *t)
{
    lv_obj_t *l = mk_lbl(p, f, UI_TONE_DIM, x, y, t);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    return l;
}

/* "19.4 °C · 52 %" in the number font (which has no middle dot). */
static void mk_values(lv_obj_t *row, int x, int y, lrow_t *r)
{
    lv_obj_t *b = ui_obj(row);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, 180, nd_num_24.line_height);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(b, 6, 0);
    r->val = ui_label(b, &nd_num_24, UI_TONE_TX, "");
    ui_label(b, &nd_ui_15, UI_TONE_DIM, RUU_MIDDOT);
    r->hum = ui_label(b, &nd_num_24, UI_TONE_TX, "");
}

static void set_values(const lrow_t *r, double temp_k, double rh)
{
    char b[24], v[12];
    ui_ruu_num(v, sizeof v, ui_ruu_temp(temp_k), 1);
    snprintf(b, sizeof b, "%s " RUU_DEG "%s", v, ui_unit_temp());
    ui_ruu_set_text(r->val, b);
    ui_ruu_num(v, sizeof v, rh * 100.0, 0);
    snprintf(b, sizeof b, "%s %%", v);
    ui_ruu_set_text(r->hum, b);
}

/* ---- List ------------------------------------------------------------------------------------- */
static uint32_t mix(uint32_t h, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n--) {
        h = (h ^ *b++) * 16777619u;
    }
    return h;
}

static uint32_t tags_key(void)
{
    uint32_t h = 2166136261u;
    ruu_info_t in;
    for (int i = 0; i < RUU_SLOTS; i++) {
        if (app_ruuvi_get(i, &in) && in.cfg.used) {
            h = mix(h, &i, sizeof i);
            h = mix(h, in.cfg.mac, 6);
            h = mix(h, in.cfg.name, strlen(in.cfg.name));
            h = mix(h, &in.cfg.use, 1);
            h = mix(h, &in.cfg.baro, sizeof in.cfg.baro);
        }
    }
    return h;
}

static const ruu_near_t *near_find(const ruu_near_t *a, int n, const uint8_t mac[6])
{
    for (int i = 0; i < n; i++) {
        if (memcmp(a[i].mac, mac, 6) == 0) {
            return &a[i];
        }
    }
    return NULL;
}

/* The rows to show: just-moved tags first, then the strongest. */
static void near_choose(const ruu_near_t *a, int n)
{
    s.nnear = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n && s.nnear < NEAR_SHOWN; i++) {
            if (a[i].moved == (pass == 0)) {
                memcpy(s.near_mac[s.nnear++], a[i].mac, 6);
            }
        }
    }
}

static bool near_stale(const ruu_near_t *a, int n)
{
    int found = 0;
    for (int i = 0; i < s.nnear; i++) {
        found += near_find(a, n, s.near_mac[i]) != NULL;
    }
    if (found < s.nnear || (s.nnear < NEAR_SHOWN && n > s.nnear)) {
        return true;
    }
    for (int i = 0; i < n; i++) {
        bool shown = false;
        for (int k = 0; k < s.nnear; k++) {
            shown = shown || memcmp(s.near_mac[k], a[i].mac, 6) == 0;
        }
        if (a[i].moved && !shown) {
            return true;
        }
    }
    return false;
}

static void list_refresh(void)
{
    ruu_near_t a[RUU_NEAR_MAX];
    const int n = app_ruuvi_nearby(a, RUU_NEAR_MAX);
    if (tags_key() != s.key || near_stale(a, n)) {
        rebuild();
        return;
    }
    const nd_time_ms_t now = now_ms();
    ruu_info_t in;
    char b[64], v[16];
    for (int i = 0; i < s.ntag; i++) {
        const lrow_t *r = &s.tag[i];
        if (!app_ruuvi_get(s.tag_slot[i], &in)) {
            continue;
        }
        set_values(r, in.temp_k, in.rh);
        if (in.live.seen) {
            ui_ruu_age(v, sizeof v, (uint32_t)((now - in.live.last_seen) / 1000));
            snprintf(b, sizeof b, "%s ago " RUU_MIDDOT " %d dBm", v, (int)in.live.rssi);
        } else {
            snprintf(b, sizeof b, "not heard since start");
        }
        ui_ruu_set_text(r->info, b);
        const bool low = ui_ruu_batt_low(&in);
        if (in.live.seen && !isnan(in.live.batt_v)) {
            snprintf(b, sizeof b, "battery %.2f V%s", in.live.batt_v, low ? " low" : "");
        } else {
            b[0] = '\0';
        }
        ui_ruu_set_text(r->batt, b);
        ui_set_tone(r->batt, low ? UI_TONE_WARN : UI_TONE_DIM);
    }
    for (int i = 0; i < s.nnear; i++) {
        const lrow_t *r = &s.near[i];
        const ruu_near_t *t = near_find(a, n, s.near_mac[i]);
        if (!t) {
            continue;
        }
        set_values(r, t->temp_k, t->rh);
        snprintf(b, sizeof b, "%d dBm " RUU_MIDDOT " %s", (int)t->rssi, t->rssi > -55 ? "very close" : "nearby");
        ui_ruu_set_text(r->rssi, b);
        ui_ruu_set_hidden(r->pill, !t->moved);
    }
}

static void edit_cb(lv_event_t *e)
{
    show(UI_RUU_EDIT, (int)(intptr_t)lv_event_get_user_data(e));
}

static void add_start(const ruu_near_t *t)
{
    s.add = *t;
    s.add_name[0] = '\0';
    s.add_use = SET_RUUVI_USE_NONE;
    show(UI_RUU_ADD, -1);
}

static void add_row_cb(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    int added = 0;
    app_ruuvi_count(now_ms(), NULL, &added);
    if (added >= RUU_SLOTS) {
        ui_ruu_set_text(s.msg, "8 tags is the limit: remove one first.");
        ui_set_tone(s.msg, UI_TONE_WARN);
        return;
    }
    ruu_near_t a[RUU_NEAR_MAX];
    const ruu_near_t *t = near_find(a, app_ruuvi_nearby(a, RUU_NEAR_MAX), s.near_mac[i]);
    if (t) {
        add_start(t);
    }
}

static void build_list(void)
{
    ruu_near_t a[RUU_NEAR_MAX];
    const int n = app_ruuvi_nearby(a, RUU_NEAR_MAX);
    near_choose(a, n);
    s.key = tags_key();
    ruu_info_t in;
    char b[64];

    s.ntag = 0;
    for (int i = 0; i < RUU_SLOTS; i++) {
        if (app_ruuvi_get(i, &in) && in.cfg.used) {
            s.tag_slot[s.ntag++] = i;
        }
    }
    lv_obj_t *r = mk_row(26, false);
    snprintf(b, sizeof b, "Your tags " RUU_MIDDOT " %d of %d", s.ntag, RUU_SLOTS);
    caption(r, 6, b);
    for (int i = 0; i < s.ntag; i++) {
        lrow_t *w = &s.tag[i];
        (void)app_ruuvi_get(s.tag_slot[i], &in);
        r = mk_row(47, true);
        w->name = mk_lbl(r, &nd_ui_15, UI_TONE_TX, 0, 13, in.cfg.name);
        lv_obj_update_layout(w->name);
        const int nw = lv_obj_get_width(w->name);
        ui_ruu_use_text(b, sizeof b, &in.cfg);
        if (!b[0]) {
            snprintf(b, sizeof b, "Ruuvi %02X%02X", in.cfg.mac[4], in.cfg.mac[5]);
        }
        w->use = mk_box(r, &nd_ui_12, UI_TONE_DIM, nw + 8, 16, nw + 8 < 252 ? 252 - nw - 8 : 1, LV_TEXT_ALIGN_LEFT);
        lv_label_set_text(w->use, b);
        mk_values(r, 260, 10, w);
        w->info = mk_box(r, &nd_ui_12, UI_TONE_DIM, 446, 7, 178, LV_TEXT_ALIGN_LEFT);
        w->batt = mk_box(r, &nd_ui_12, UI_TONE_DIM, 446, 23, 178, LV_TEXT_ALIGN_LEFT);
        ui_ruu_btn(r, W - 78, 1, 78, 44, &nd_ui_15, "Edit\xE2\x80\xA6", edit_cb, s.tag_slot[i], NULL);
    }
    if (!s.ntag) {
        r = mk_row(36, true);
        mk_lbl(r, &nd_ui_14, UI_TONE_DIM, 0, 8, "No tags yet. Add one from the list below.");
    }

    r = mk_row(32, false);
    caption(r, 12, "Found nearby, not added");
    lv_obj_t *h = mk_box(r, &nd_ui_12, UI_TONE_DIM, W - 320, 11, 320, LV_TEXT_ALIGN_RIGHT);
    lv_label_set_text(h, "Shake a tag to see which one it is");
    for (int i = 0; i < s.nnear; i++) {
        lrow_t *w = &s.near[i];
        const ruu_near_t *t = near_find(a, n, s.near_mac[i]);
        r = mk_row(47, true);
        snprintf(b, sizeof b, "Ruuvi %02X%02X", t->mac[4], t->mac[5]);
        w->name = mk_lbl(r, &nd_ui_15, UI_TONE_TX, 0, 13, b);
        lv_obj_update_layout(w->name);
        w->pill = mk_lbl(r, &nd_ui_12, UI_TONE_OK, lv_obj_get_width(w->name) + 8, 12, "MOVED JUST NOW");
        ui_ruu_pill(w->pill, UI_TONE_OK, true);
        mk_values(r, 260, 10, w);
        w->rssi = mk_box(r, &nd_ui_12, UI_TONE_DIM, 446, 15, 178, LV_TEXT_ALIGN_LEFT);
        lv_obj_t *l;
        lv_obj_t *btn = ui_ruu_btn(r, W - 78, 1, 78, 44, &nd_ui_15, "Add", add_row_cb, i, &l);
        lv_obj_set_style_border_color(btn, ui_theme()->acc, 0);
        ui_set_tone(l, s.ntag >= RUU_SLOTS ? UI_TONE_DIM : UI_TONE_ACC);
    }
    if (!s.nnear) {
        r = mk_row(38, false);
        mk_lbl(r, &nd_ui_14, UI_TONE_DIM, 0, 10,
               "No other tags heard. A new tag appears here by itself within about 10 seconds.");
    }
    r = mk_row(40, false);
    s.msg = mk_wrap(r, &nd_ui_12, 0, 8, W,
                    "Strongest signal first. Tags from other boats can show up here too; they are ignored unless "
                    "you add them. Up to 8 tags.");
    list_refresh();
}

/* ---- Header of the Add and Edit pages --------------------------------------------------------- */
static void back_cb(lv_event_t *e)
{
    (void)e;
    show(UI_RUU_LIST, -1);
}

static lv_obj_t *header(const char *title, lv_obj_t **info, int right)
{
    lv_obj_t *r = mk_row(58, true);
    ui_ruu_btn(r, 0, 6, 90, 44, &nd_ui_15, ARROW_BACK, back_cb, 0, NULL);
    lv_obj_t *t = mk_box(r, &nd_ui_18, UI_TONE_TX, 102, 17, 260, LV_TEXT_ALIGN_LEFT);
    lv_label_set_text(t, title);
    *info = mk_box(r, &nd_ui_12, UI_TONE_DIM, 370, 20, W - 370 - right, LV_TEXT_ALIGN_RIGHT);
    s.e_name = t;
    return r;
}

/* ---- Name keyboard ---------------------------------------------------------------------------- */
static const char *const k_lower[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\xC3\xA5", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\xC3\xB6", "\xC3\xA4", "\n",
    "Shift", "z", "x", "c", "v", "b", "n", "m", "-", "Del", "\n",
    "?123", "Space", "Done", ""
};
static const char *const k_upper[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\xC3\x85", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\xC3\x96", "\xC3\x84", "\n",
    "SHIFT", "Z", "X", "C", "V", "B", "N", "M", "-", "Del", "\n",
    "?123", "Space", "Done", ""
};
static const char *const k_symbol[] = {
    "!", "?", "#", "&", "(", ")", "+", "=", "/", "%", "\n",
    "-", "_", ".", ",", ":", ";", "'", "\"", "\n",
    "Del", "\n",
    "abc", "Space", "Done", ""
};

static void kb_close(bool async)
{
    if (s_kb_sc) {
        if (async) {
            lv_obj_delete_async(s_kb_sc);
        } else {
            lv_obj_delete(s_kb_sc);
        }
    }
    s_kb_sc = s_kb = s_kb_fld = s_kb_err = NULL;
}

static void kb_field(void)
{
    char b[SET_RUUVI_NAME_MAX + 3];
    snprintf(b, sizeof b, "%s_", s_kb_text);
    ui_ruu_set_text(s_kb_fld, b);
}

static void kb_map(void)
{
    lv_buttonmatrix_set_map(s_kb, s_kb_sym ? k_symbol : s_kb_shift ? k_upper : k_lower);
    if (s_kb_sym) {
        lv_buttonmatrix_set_button_width(s_kb, 19, 3);   /* abc */
        lv_buttonmatrix_set_button_width(s_kb, 20, 8);   /* Space */
        lv_buttonmatrix_set_button_width(s_kb, 21, 3);   /* Done */
    } else {
        lv_buttonmatrix_set_button_width(s_kb, 32, 2);   /* Shift */
        lv_buttonmatrix_set_button_width(s_kb, 41, 2);   /* Del */
        lv_buttonmatrix_set_button_width(s_kb, 42, 3);   /* ?123 */
        lv_buttonmatrix_set_button_width(s_kb, 43, 8);   /* Space */
        lv_buttonmatrix_set_button_width(s_kb, 44, 3);   /* Done */
    }
}

static void place_refresh(void);

static void kb_done(void)
{
    size_t n = strlen(s_kb_text);
    while (n && s_kb_text[n - 1] == ' ') {
        s_kb_text[--n] = '\0';
    }
    const char *t = s_kb_text;
    while (*t == ' ') {
        t++;
    }
    if (!*t) {
        ui_ruu_set_text(s_kb_err, "Enter a name");
        return;
    }
    if (s_kb_rename) {
        ruu_info_t in;
        if (app_ruuvi_get(s.slot, &in) && in.cfg.used) {
            set_ruuvi_name_cut(in.cfg.name, t);
            (void)app_ruuvi_update(s.slot, &in.cfg);
            ui_ruu_set_text(s.e_name, in.cfg.name);
        }
    } else if (s.a_btn) {
        set_ruuvi_name_cut(s.add_name, t);
        place_refresh();
    }
    kb_close(true);
}

static void kb_key_cb(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_target_obj(e);
    const uint32_t id = lv_buttonmatrix_get_selected_button(kb);
    const char *t = id == LV_BUTTONMATRIX_BUTTON_NONE ? NULL : lv_buttonmatrix_get_button_text(kb, id);
    if (!t) {
        return;
    }
    size_t len = strlen(s_kb_text);
    ui_ruu_set_text(s_kb_err, "");
    if (!strcmp(t, "Shift") || !strcmp(t, "SHIFT")) {
        s_kb_shift = !s_kb_shift;
        kb_map();
    } else if (!strcmp(t, "?123") || !strcmp(t, "abc")) {
        s_kb_sym = t[0] == '?';
        kb_map();
    } else if (!strcmp(t, "Del")) {
        while (len > 0 && ((unsigned char)s_kb_text[--len] & 0xC0) == 0x80) {
        }
        s_kb_text[len] = '\0';                /* a whole UTF-8 character */
    } else if (!strcmp(t, "Done")) {
        kb_done();
        return;
    } else {
        const char *c = !strcmp(t, "Space") ? " " : t;
        if (len + strlen(c) <= SET_RUUVI_NAME_MAX) {
            memcpy(s_kb_text + len, c, strlen(c) + 1);
        }
        if (s_kb_shift && !s_kb_sym) {       /* one-shot shift */
            s_kb_shift = false;
            kb_map();
        }
    }
    kb_field();
}

static void kb_cancel_cb(lv_event_t *e)
{
    (void)e;
    kb_close(true);
}

static void kb_save_cb(lv_event_t *e)
{
    (void)e;
    kb_done();
}

static lv_obj_t *scrim(void)
{
    lv_obj_t *o = ui_obj(lv_layer_top());
    lv_obj_set_size(o, UI_W, UI_H);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(o, ui_theme()->bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_80, 0);
    return o;
}

static void kb_open(const char *title, const char *text, bool rename)
{
    if (s_kb_sc) {
        return;
    }
    if (!s_style_init) {
        lv_style_init(&s_kb_item);
        lv_style_init(&s_kb_main);
        s_style_init = true;
    }
    const ui_theme_t *th = ui_theme();
    set_ruuvi_name_cut(s_kb_text, text);
    s_kb_shift = !s_kb_text[0];
    s_kb_sym = false;
    s_kb_rename = rename;

    s_kb_sc = scrim();
    lv_obj_t *d = ui_obj(s_kb_sc);
    lv_obj_set_size(d, 1000, 580);
    lv_obj_center(d);
    lv_obj_add_style(d, ui_st()->panel, 0);
    mk_lbl(d, &nd_ui_18, UI_TONE_TX, 20, 14, title);
    lv_obj_t *c = mk_lbl(d, &nd_ui_12, UI_TONE_DIM, 20, 74, "NAME (up to 23 characters)");
    (void)c;
    lv_obj_t *f = ui_obj(d);
    lv_obj_set_pos(f, 20, 92);
    lv_obj_set_size(f, 640, 56);
    lv_obj_add_style(f, ui_st()->panel2, 0);
    lv_obj_set_style_border_color(f, th->acc, 0);
    lv_obj_set_style_border_width(f, 3, 0);
    s_kb_fld = ui_label(f, &nd_ui_18, UI_TONE_TX, "");
    lv_obj_align(s_kb_fld, LV_ALIGN_LEFT_MID, 12, 0);
    s_kb_err = mk_lbl(d, &nd_ui_15, UI_TONE_AL, 20, 170, "");

    s_kb = lv_buttonmatrix_create(d);
    lv_obj_remove_style_all(s_kb);
    lv_obj_set_pos(s_kb, 20, 204);
    lv_obj_set_size(s_kb, 960, 296);
    lv_style_set_bg_opa(&s_kb_main, LV_OPA_TRANSP);
    lv_style_set_border_width(&s_kb_main, 0);
    lv_style_set_pad_all(&s_kb_main, 0);
    lv_style_set_pad_gap(&s_kb_main, 6);
    lv_obj_add_style(s_kb, &s_kb_main, LV_PART_MAIN);
    lv_style_set_bg_opa(&s_kb_item, LV_OPA_COVER);
    lv_style_set_bg_color(&s_kb_item, th->panel2);
    lv_style_set_border_width(&s_kb_item, 1);
    lv_style_set_border_color(&s_kb_item, th->line);
    lv_style_set_radius(&s_kb_item, 6);
    lv_style_set_text_color(&s_kb_item, th->tx);
    lv_style_set_text_font(&s_kb_item, &nd_ui_18);
    lv_style_set_shadow_width(&s_kb_item, 0);
    lv_obj_add_style(s_kb, &s_kb_item, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_kb, th->line, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(s_kb, th->line, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_kb, kb_key_cb, LV_EVENT_VALUE_CHANGED, NULL);
    kb_map();

    ui_ruu_btn(d, 20, 516, 200, 56, &nd_ui_18, "Cancel", kb_cancel_cb, 0, NULL);
    lv_obj_t *l;
    lv_obj_t *sv = ui_ruu_btn(d, 780, 516, 200, 56, &nd_ui_18, "Save", kb_save_cb, 0, &l);
    lv_obj_set_style_border_color(sv, th->acc, 0);
    ui_set_tone(l, UI_TONE_ACC);
    kb_field();
}

/* ---- Add page --------------------------------------------------------------------------------- */
/* Which tags already have a place name or a use. */
static bool name_taken(const char *name)
{
    ruu_info_t in;
    for (int i = 0; i < RUU_SLOTS; i++) {
        if (app_ruuvi_get(i, &in) && in.cfg.used && strcmp(in.cfg.name, name) == 0) {
            return true;
        }
    }
    return false;
}

static unsigned uses_taken(void)
{
    unsigned m = 0;
    ruu_info_t in;
    for (int i = 0; i < RUU_SLOTS; i++) {
        if (app_ruuvi_get(i, &in) && in.cfg.used && in.cfg.use != SET_RUUVI_USE_NONE) {
            m |= 1u << in.cfg.use;
        }
    }
    return m;
}

static void place_refresh(void)
{
    const ui_theme_t *th = ui_theme();
    bool preset = false;
    for (int i = 0; i <= PLACE_N; i++) {
        const bool other = i == PLACE_N;
        const bool off = !other && name_taken(PLACES[i]);
        const bool sel = other ? s.add_name[0] && !preset : !off && strcmp(s.add_name, PLACES[i]) == 0;
        preset = preset || sel;
        lv_obj_set_style_border_color(s.a_place[i], sel ? th->acc : th->line, 0);
        if (other) {
            ui_ruu_set_text(s.a_place_l[i], sel ? s.add_name : "Other name\xE2\x80\xA6");
        }
        ui_set_tone(s.a_place_l[i], sel ? UI_TONE_ACC : off ? UI_TONE_DIM : UI_TONE_TX);
        lv_obj_set_style_text_color(s.a_place_l[i], lv_color_mix(th->dim, th->panel2, 150), LV_STATE_DISABLED);
        if (off) {
            lv_obj_add_state(s.a_place_l[i], LV_STATE_DISABLED);
            lv_obj_remove_flag(s.a_place[i], LV_OBJ_FLAG_CLICKABLE);
        }
    }
    const bool ok = s.add_name[0] != '\0';
    lv_obj_set_style_border_color(s.a_btn, ok ? th->acc : th->line, 0);
    ui_set_tone(s.a_btn_l, ok ? UI_TONE_ACC : UI_TONE_DIM);
}

static void place_cb(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i == PLACE_N) {
        bool preset = false;
        for (int k = 0; k < PLACE_N; k++) {
            preset = preset || strcmp(s.add_name, PLACES[k]) == 0;
        }
        kb_open("Name of the tag", preset ? "" : s.add_name, false);
        return;
    }
    snprintf(s.add_name, sizeof s.add_name, "%s", PLACES[i]);
    place_refresh();
}

static void add_use_cb(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (!((s.a_seg.off >> i) & 1u)) {
        s.add_use = i;                       /* segment index == set_ruuvi_use_t */
        ui_seg_set(&s.a_seg, i, s.a_seg.off);
    }
}

static void add_tag_cb(lv_event_t *e)
{
    (void)e;
    if (!s.add_name[0]) {
        return;
    }
    const nd_err_t r = app_ruuvi_add(s.add.mac, s.add_name, (set_ruuvi_use_t)s.add_use, NULL);
    if (r == ND_OK || r == ND_ERR_STATE) {
        show(UI_RUU_LIST, -1);
    } else {
        ui_ruu_set_text(s.a_info, r == ND_ERR_FULL ? "8 tags already: remove one first" : "Could not add the tag");
        ui_set_tone(s.a_info, UI_TONE_WARN);
    }
}

static void add_refresh(void)
{
    ruu_near_t a[RUU_NEAR_MAX];
    const ruu_near_t *t = near_find(a, app_ruuvi_nearby(a, RUU_NEAR_MAX), s.add.mac);
    if (t) {
        s.add = *t;
    }
    char b[64], v[12], h[12];
    ui_ruu_num(v, sizeof v, ui_ruu_temp(s.add.temp_k), 1);
    ui_ruu_num(h, sizeof h, s.add.rh * 100.0, 0);
    snprintf(b, sizeof b, "%s " RUU_DEG "%s " RUU_MIDDOT " %s %% " RUU_MIDDOT " %d dBm", v, ui_unit_temp(), h,
             (int)s.add.rssi);
    ui_ruu_set_text(s.a_info, b);
}

static void build_add(void)
{
    static const char *const USE[3] = { "Nothing", "Outside air", "Cabin" };
    static const int UW[3] = { 86, 104, 72 };
    char b[32];
    snprintf(b, sizeof b, "Add Ruuvi %02X%02X", s.add.mac[4], s.add.mac[5]);
    header(b, &s.a_info, 0);

    lv_obj_t *r = mk_row(36, false);
    caption(r, 13, "1 " RUU_MIDDOT " Where is it?");
    r = mk_row(112, false);
    for (int i = 0; i <= PLACE_N; i++) {
        s.a_place[i] = ui_ruu_btn(r, (i % 5) * 144, (i / 5) * 60, i % 5 == 4 ? 134 : 136, 52, &nd_ui_15,
                                  i < PLACE_N ? PLACES[i] : "", place_cb, i, &s.a_place_l[i]);
        if (i == PLACE_N) {
            lv_label_set_long_mode(s.a_place_l[i], LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_size(s.a_place_l[i], 124, nd_ui_15.line_height);
            lv_obj_set_style_text_align(s.a_place_l[i], LV_TEXT_ALIGN_CENTER, 0);
        }
    }
    r = mk_row(42, false);
    caption(r, 20, "2 " RUU_MIDDOT " Use it on the Dash as (optional)");
    r = mk_row(48, false);
    ui_seg_create(&s.a_seg, r, 0, 2, UW, 44, USE, 3, add_use_cb);
    const unsigned taken = uses_taken();
    ui_seg_set(&s.a_seg, s.add_use, taken);      /* bit i = use i (bit 0, "Nothing", is never set) */
    if (taken) {
        mk_lbl(r, &nd_ui_12, UI_TONE_DIM, 278, 17, "Greyed out: another tag already has this use");
    }
    r = mk_row(76, false);
    s.a_btn = ui_ruu_btn(r, 0, 18, 240, 56, &nd_ui_18, "Add tag", add_tag_cb, 0, &s.a_btn_l);
    r = mk_row(30, false);
    mk_lbl(r, &nd_ui_12, UI_TONE_DIM, 0, 10, "It then appears in Weather > On board. Alarms and barometer can be set "
                                             "afterwards with Edit.");
    place_refresh();
    add_refresh();
}

/* ---- Edit page -------------------------------------------------------------------------------- */
enum { E_BARO = 0, E_LO, E_HI, E_RH };

static void toggle_set(int i, bool on)
{
    const ui_theme_t *th = ui_theme();
    lv_obj_t *t = s.e_tog[i], *k = s.e_knob[i];
    lv_obj_set_style_bg_color(t, on ? th->acc : th->panel2, 0);
    lv_obj_set_style_border_color(t, on ? th->acc : th->line, 0);
    lv_obj_set_style_bg_color(k, on ? lv_color_black() : th->dim, 0);
    lv_obj_set_x(k, on ? 33 : 3);
    ui_set_tone(s.e_val[i], on ? UI_TONE_TX : UI_TONE_DIM);
}

static void edit_refresh(void)
{
    ruu_info_t in;
    if (!app_ruuvi_get(s.slot, &in) || !in.cfg.used) {
        show(UI_RUU_LIST, -1);
        return;
    }
    const set_ruuvi_tag_t *c = &in.cfg;
    char b[160], v[12];
    ui_ruu_set_text(s.e_name, c->name);
    ui_ruu_num(v, sizeof v, ui_ruu_temp(in.temp_k), 1);
    snprintf(b, sizeof b, "Ruuvi %02X%02X " RUU_MIDDOT " %s " RUU_DEG "%s " RUU_MIDDOT " %s", c->mac[4], c->mac[5], v,
             ui_unit_temp(), in.heard ? "" : "no signal");
    if (in.heard) {
        const size_t n = strlen(b);
        snprintf(b + n, sizeof b - n, "%d dBm", (int)in.live.rssi);
    }
    ui_ruu_set_text(s.e_info, b);
    ui_seg_set(&s.e_seg, c->use, 0);

    if (c->corr_hpa != 0.0) {
        snprintf(b, sizeof b, "This tag gives the boat's air pressure. Correction %+.1f hPa against a known barometer",
                 c->corr_hpa);
    } else {
        snprintf(b, sizeof b, "This tag gives the boat's air pressure. No correction: set it against a known barometer");
    }
    ui_ruu_set_text(s.e_desc_baro, b);
    snprintf(b, sizeof b, "%+.1f", c->corr_hpa);
    ui_ruu_set_text(s.e_val[E_BARO], c->corr_hpa != 0.0 ? b : "0.0");
    snprintf(b, sizeof b, "%.0f " RUU_DEG "%s", ui_ruu_temp_c(c->lo_c), ui_unit_temp());
    ui_ruu_set_text(s.e_val[E_LO], b);
    snprintf(b, sizeof b, "%.0f " RUU_DEG "%s", ui_ruu_temp_c(c->hi_c), ui_unit_temp());
    ui_ruu_set_text(s.e_val[E_HI], b);
    snprintf(b, sizeof b, "%.0f %%", c->rh_pct);
    ui_ruu_set_text(s.e_val[E_RH], b);
    toggle_set(E_BARO, c->baro);
    toggle_set(E_LO, c->lo_en);
    toggle_set(E_HI, c->hi_en);
    toggle_set(E_RH, c->rh_en);
}

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

/* One step in the display unit, stored in degC. */
static double temp_step(double c, int dir)
{
    const double d = round(ui_ruu_temp_c(c)) + dir;
    const double nc = ui_units()->temp == SET_TEMP_F ? (d - 32.0) * 5.0 / 9.0 : d;
    return clampd(nc, SET_RUUVI_TEMP_MIN, SET_RUUVI_TEMP_MAX);
}

static void step_cb(lv_event_t *e)
{
    const int code = (int)(intptr_t)lv_event_get_user_data(e);       /* (row << 1) | plus */
    const int row = code >> 1, dir = (code & 1) ? 1 : -1;
    ruu_info_t in;
    if (!app_ruuvi_get(s.slot, &in) || !in.cfg.used) {
        return;
    }
    set_ruuvi_tag_t *c = &in.cfg;
    switch (row) {
    case E_BARO:
        c->corr_hpa = clampd((round(c->corr_hpa * 10.0) + dir) / 10.0, -SET_RUUVI_CORR_MAX, SET_RUUVI_CORR_MAX);
        break;
    case E_LO: c->lo_c = temp_step(c->lo_c, dir); break;
    case E_HI: c->hi_c = temp_step(c->hi_c, dir); break;
    default:   c->rh_pct = clampd(c->rh_pct + dir, SET_RUUVI_RH_MIN, SET_RUUVI_RH_MAX); break;
    }
    (void)app_ruuvi_update(s.slot, c);
    edit_refresh();
}

static void toggle_cb(lv_event_t *e)
{
    const int row = (int)(intptr_t)lv_event_get_user_data(e);
    ruu_info_t in;
    if (!app_ruuvi_get(s.slot, &in) || !in.cfg.used) {
        return;
    }
    set_ruuvi_tag_t *c = &in.cfg;
    bool *const f[4] = { &c->baro, &c->lo_en, &c->hi_en, &c->rh_en };
    *f[row] = !*f[row];
    (void)app_ruuvi_update(s.slot, c);
    edit_refresh();
}

static void use_cb(lv_event_t *e)
{
    const int use = (int)(intptr_t)lv_event_get_user_data(e);
    ruu_info_t in;
    if (app_ruuvi_get(s.slot, &in) && in.cfg.used) {
        in.cfg.use = (uint8_t)use;           /* taken from the tag that had it */
        (void)app_ruuvi_update(s.slot, &in.cfg);
        edit_refresh();
    }
}

static lv_obj_t *alarm_row(int i, const char *name, const char *desc)
{
    lv_obj_t *r = mk_row(58, true);
    mk_lbl(r, &nd_ui_15, UI_TONE_TX, 0, 6, name);
    lv_obj_t *d = mk_wrap(r, &nd_ui_12, 0, 26, 420, desc);
    lv_obj_set_style_text_line_space(d, -2, 0);
    s.e_val[i] = mk_box(r, &nd_num_24, UI_TONE_TX, 424, 15, 90, LV_TEXT_ALIGN_RIGHT);
    ui_ruu_btn(r, 524, 6, 52, 44, &nd_ui_18, "-", step_cb, i << 1, NULL);
    ui_ruu_btn(r, 582, 6, 52, 44, &nd_ui_18, "+", step_cb, (i << 1) | 1, NULL);

    lv_obj_t *hit = ui_obj(r);                        /* 44 px high touch target around the 34 px switch */
    lv_obj_set_pos(hit, W - 64, 6);
    lv_obj_set_size(hit, 64, 44);
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(hit, toggle_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_t *t = ui_obj(hit);
    lv_obj_set_pos(t, 0, 5);
    lv_obj_set_size(t, 64, 34);
    lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(t, 17, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_t *k = ui_obj(t);
    lv_obj_set_size(k, 26, 26);
    lv_obj_set_y(k, 3);
    lv_obj_remove_flag(k, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(k, 13, 0);
    lv_obj_set_style_bg_opa(k, LV_OPA_COVER, 0);
    s.e_tog[i] = t;
    s.e_knob[i] = k;
    return d;
}

/* ---- Remove, with a confirmation -------------------------------------------------------------- */
static void rm_close(bool async)
{
    if (s_rm_sc) {
        if (async) {
            lv_obj_delete_async(s_rm_sc);
        } else {
            lv_obj_delete(s_rm_sc);
        }
    }
    s_rm_sc = NULL;
}

static void rm_cancel_cb(lv_event_t *e)
{
    (void)e;
    rm_close(true);
}

static void rm_ok_cb(lv_event_t *e)
{
    (void)e;
    rm_close(true);
    (void)app_ruuvi_remove(s.slot);
    show(UI_RUU_LIST, -1);
}

static void rm_cb(lv_event_t *e)
{
    (void)e;
    ruu_info_t in;
    if (s_rm_sc || !app_ruuvi_get(s.slot, &in) || !in.cfg.used) {
        return;
    }
    s_rm_sc = scrim();
    lv_obj_t *box = ui_obj(s_rm_sc);
    lv_obj_set_size(box, 600, 300);
    lv_obj_center(box);
    lv_obj_add_style(box, ui_st()->panel2, 0);
    char b[220];
    snprintf(b, sizeof b, "Remove the tag \"%s\"? Its name, use, alarms and graphs are forgotten. Rows already "
                          "in climate.csv stay on the SD card. You can add the tag again.", in.cfg.name);
    lv_obj_t *m = ui_label(box, &nd_ui_15, UI_TONE_TX, b);
    lv_obj_set_width(m, 560);
    lv_label_set_long_mode(m, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(m, 20, 20);
    ui_ruu_btn(box, 20, 214, 200, 64, &nd_ui_18, "Cancel", rm_cancel_cb, 0, NULL);
    lv_obj_t *l;
    ui_ruu_btn(box, 338, 214, 240, 64, &nd_ui_18, "Remove", rm_ok_cb, 0, &l);
    ui_set_tone(l, UI_TONE_AL);
}

static void rename_cb(lv_event_t *e)
{
    (void)e;
    ruu_info_t in;
    if (app_ruuvi_get(s.slot, &in) && in.cfg.used) {
        kb_open("Rename the tag", in.cfg.name, true);
    }
}

static void build_edit(void)
{
    static const char *const USE[3] = { "Nothing", "Outside air", "Cabin" };
    static const int UW[3] = { 86, 104, 72 };
    lv_obj_t *r = header("", &s.e_info, 116);
    ui_ruu_btn(r, W - 104, 6, 104, 44, &nd_ui_15, "Rename\xE2\x80\xA6", rename_cb, 0, NULL);

    r = mk_row(62, true);
    mk_lbl(r, &nd_ui_15, UI_TONE_TX, 0, 9, "Used as");
    lv_obj_t *d = mk_wrap(r, &nd_ui_12, 0, 29, 440,
                          "For the Dash tiles; outside air also in Graphs and nav.csv. One tag for each");
    lv_obj_set_style_text_line_space(d, -2, 0);
    ui_seg_create(&s.e_seg, r, W - 266, 8, UW, 44, USE, 3, use_cb);

    s.e_desc_baro = alarm_row(E_BARO, "Barometer", "");
    alarm_row(E_LO, "Low temperature alarm", "Below the limit for 10 min");
    alarm_row(E_HI, "High temperature alarm", "Above the limit for 10 min");
    alarm_row(E_RH, "High humidity alarm", "Above the limit for 60 min");

    r = mk_row(60, false);
    lv_obj_t *l;
    lv_obj_t *b = ui_ruu_btn(r, 0, 10, 170, 48, &nd_ui_15, "Remove this tag", rm_cb, 0, &l);
    lv_obj_set_style_border_color(b, ui_theme()->al, 0);
    ui_set_tone(l, UI_TONE_AL);
    edit_refresh();
}

/* ---- Section ---------------------------------------------------------------------------------- */
static void build(void)
{
    lv_obj_t *root = s.root;
    lv_obj_clean(root);
    lv_obj_scroll_to_y(root, 0, LV_ANIM_OFF);
    s.a_btn = s.a_info = s.msg = s.e_name = s.e_info = s.e_desc_baro = NULL;
    s.theme = ui_theme_id();
    if (s.view == UI_RUU_EDIT) {
        ruu_info_t in;
        if (!app_ruuvi_get(s.slot, &in) || !in.cfg.used) {
            s.view = UI_RUU_LIST;
        }
    }
    if (s.view == UI_RUU_ADD) {
        build_add();
    } else if (s.view == UI_RUU_EDIT) {
        build_edit();
    } else {
        build_list();
    }
}

static void take_want(void)
{
    s.view = s_want_view;
    s.slot = s_want_slot;
    s_want_view = UI_RUU_LIST;
    if (s.view == UI_RUU_ADD) {
        ruu_near_t a[1];
        if (app_ruuvi_nearby(a, 1) == 1) {
            s.add = a[0];
            s.add_name[0] = '\0';
            s.add_use = SET_RUUVI_USE_NONE;
        } else {
            s.view = UI_RUU_LIST;
        }
    }
}

static void sec_create(lv_obj_t *parent)
{
    memset(&s, 0, sizeof s);
    s.root = parent;
    lv_obj_set_style_pad_hor(parent, 18, 0);
    lv_obj_set_style_pad_ver(parent, 4, 0);
    take_want();
    build();
}

static void sec_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    (void)snap;
    (void)now;
    if (!s.root || s.pending) {
        return;
    }
    if (s.theme != ui_theme_id()) {
        rebuild();
    } else if (s.view == UI_RUU_LIST) {
        list_refresh();
    } else if (s.view == UI_RUU_ADD) {
        add_refresh();
    } else {
        edit_refresh();
    }
}

static void sec_hide(void)
{
    if (s.pending) {
        lv_async_call_cancel(build_async, NULL);
    }
    kb_close(false);
    rm_close(false);
    memset(&s, 0, sizeof s);
}

void ui_set_ruuvi_want(ui_ruu_view_t view, int slot)
{
    s_want_view = view;
    s_want_slot = slot;
}

#if CONFIG_ND_PERF
void ui_set_ruuvi_perf(ui_ruu_view_t view, int slot)
{
    ui_set_ruuvi_want(view, slot);
    if (s.root) {
        kb_close(false);
        rm_close(false);
        take_want();
        build();
    }
}
#endif

const ui_set_section_t ui_set_sec_ruuvi = {
    .name = "RuuviTags", .create = sec_create, .update = sec_update, .on_hide = sec_hide,
};
