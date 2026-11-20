/**
 * @file ui_page_settings_wifi.c
 * @brief Router network + password entry for Settings > Wi-Fi & weather (W6b, SPEC 17 F-WX-6).
 *
 * A full-screen dialog (same pattern as the Victron key dialog): two fields (network name, password), an
 * on-screen QWERTY keyboard (one lv_buttonmatrix, three maps: lower case, upper case, symbols), Cancel and Save.
 * Save stores both with set_put_wifi(); the stored password is never read back or shown. What is typed is
 * visible while it is typed and is wiped from the dialog state when the dialog closes.
 *
 * The dialog lives on lv_layer_top() and only exists while it is open (nothing is allocated otherwise).
 */
#include <stdio.h>
#include <string.h>

#include "ui_settings.h"

#define KB_X     20
#define KB_Y     204
#define KB_W     960
#define KB_H     296

static lv_obj_t *s_sc;                       /* scrim (dialog root) */
static lv_obj_t *s_fld[2], *s_fld_l[2], *s_err, *s_kb, *s_forget_lbl;
static char s_ssid[SET_WIFI_SSID_MAX + 1];
static char s_pw[SET_WIFI_PW_MAX + 1];
static int  s_focus;                         /* 0 = network, 1 = password */
static bool s_shift, s_sym;
static bool s_forget_armed;
static lv_style_t s_prs, s_kb_item, s_kb_main;
static bool s_style_init;

/* ---- Keyboard maps ---------------------------------------------------------------------------- */
#define LOWER_MAP \
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n", \
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n", \
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n", \
    "Shift", "z", "x", "c", "v", "b", "n", "m", "Del", "\n", \
    "?123", "Space", "Next", ""
static const char *const k_lower[] = { LOWER_MAP };
static const char *const k_upper[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    "SHIFT", "Z", "X", "C", "V", "B", "N", "M", "Del", "\n",
    "?123", "Space", "Next", ""
};
static const char *const k_symbol[] = {
    "!", "@", "#", "$", "%", "^", "&", "*", "(", ")", "\n",
    "-", "_", "=", "+", "[", "]", "{", "}", "\\", "|", "\n",
    ";", ":", "'", "\"", ",", ".", "/", "?", "<", ">", "\n",
    "`", "~", "Del", "\n",
    "abc", "Space", "Next", ""
};

static void set_txt(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static lv_obj_t *mk_btn(lv_obj_t *parent, int x, int y, int w, int h, const lv_font_t *f, const char *txt,
                        lv_event_cb_t cb, lv_obj_t **lbl_out)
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
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    }
    if (lbl_out) {
        *lbl_out = l;
    }
    return b;
}

static void wipe(void)
{
    memset(s_ssid, 0, sizeof s_ssid);
    memset(s_pw, 0, sizeof s_pw);
}

void ui_wifi_entry_close(void)
{
    if (s_sc) {
        lv_obj_delete(s_sc);
    }
    s_sc = NULL;
    s_fld[0] = s_fld[1] = s_fld_l[0] = s_fld_l[1] = s_err = s_kb = s_forget_lbl = NULL;
    wipe();
}

static void close_async(void)
{
    if (s_sc) {
        lv_obj_delete_async(s_sc);
    }
    s_sc = NULL;
    s_fld[0] = s_fld[1] = s_fld_l[0] = s_fld_l[1] = s_err = s_kb = s_forget_lbl = NULL;
    wipe();
}

/* ---- Fields ------------------------------------------------------------------------------------ */
static void fields_refresh(void)
{
    if (!s_sc) {
        return;
    }
    const ui_theme_t *th = ui_theme();
    char b[SET_WIFI_PW_MAX + 4];
    for (int f = 0; f < 2; f++) {
        const char *src = f ? s_pw : s_ssid;
        snprintf(b, sizeof b, "%s%s", src, s_focus == f ? "_" : "");
        set_txt(s_fld_l[f], b);
        lv_obj_set_style_border_color(s_fld[f], s_focus == f ? th->acc : th->line, 0);
        lv_obj_set_style_border_width(s_fld[f], s_focus == f ? 3 : 1, 0);
    }
}

static void map_apply(void)
{
    if (!s_kb) {
        return;
    }
    lv_buttonmatrix_set_map(s_kb, s_sym ? k_symbol : s_shift ? k_upper : k_lower);
    if (s_sym) {
        lv_buttonmatrix_set_button_width(s_kb, 32, 1);
        lv_buttonmatrix_set_button_width(s_kb, 33, 3);   /* abc */
        lv_buttonmatrix_set_button_width(s_kb, 34, 8);   /* Space */
        lv_buttonmatrix_set_button_width(s_kb, 35, 3);   /* Next */
    } else {
        lv_buttonmatrix_set_button_width(s_kb, 29, 2);   /* Shift */
        lv_buttonmatrix_set_button_width(s_kb, 37, 2);   /* Del */
        lv_buttonmatrix_set_button_width(s_kb, 38, 3);   /* ?123 */
        lv_buttonmatrix_set_button_width(s_kb, 39, 8);   /* Space */
        lv_buttonmatrix_set_button_width(s_kb, 40, 3);   /* Next */
    }
}

static void save_cb(lv_event_t *e);

static void key_cb(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_target_obj(e);
    uint32_t id = lv_buttonmatrix_get_selected_button(kb);
    const char *t = lv_buttonmatrix_get_button_text(kb, id);
    if (!t || id == LV_BUTTONMATRIX_BUTTON_NONE) {
        return;
    }
    char *buf = s_focus ? s_pw : s_ssid;
    size_t max = s_focus ? SET_WIFI_PW_MAX : SET_WIFI_SSID_MAX;
    size_t len = strlen(buf);

    if (!strcmp(t, "Shift") || !strcmp(t, "SHIFT")) {
        s_shift = !s_shift;
        map_apply();
    } else if (!strcmp(t, "?123")) {
        s_sym = true;
        map_apply();
    } else if (!strcmp(t, "abc")) {
        s_sym = false;
        map_apply();
    } else if (!strcmp(t, "Del")) {
        if (len > 0) {
            buf[len - 1] = '\0';
        }
    } else if (!strcmp(t, "Next")) {
        if (s_focus == 0) {
            s_focus = 1;
        } else {
            save_cb(NULL);
            return;
        }
    } else {
        char c = !strcmp(t, "Space") ? ' ' : t[0];
        if (len < max) {
            buf[len] = c;
            buf[len + 1] = '\0';
        }
        if (s_shift && !s_sym) {   /* one-shot shift */
            s_shift = false;
            map_apply();
        }
    }
    set_txt(s_err, "");
    fields_refresh();
}

static void fld_cb(lv_event_t *e)
{
    s_focus = (int)(intptr_t)lv_event_get_user_data(e);
    fields_refresh();
}

static void cancel_cb(lv_event_t *e)
{
    (void)e;
    close_async();
}

static void save_cb(lv_event_t *e)
{
    (void)e;
    size_t sl = strlen(s_ssid), pl = strlen(s_pw);
    if (sl < 1) {
        set_txt(s_err, "Enter the network name");
        s_focus = 0;
        fields_refresh();
        return;
    }
    if (pl != 0 && pl < 8) {
        set_txt(s_err, "A password has 8 to 63 characters (leave empty for an open network)");
        s_focus = 1;
        fields_refresh();
        return;
    }
    if (set_put_wifi(s_ssid, s_pw) != ND_OK) {
        set_txt(s_err, "Rejected: name or password not valid");
        return;
    }
    close_async();
}

static void forget_cb(lv_event_t *e)
{
    (void)e;
    if (!s_forget_armed) {
        s_forget_armed = true;
        set_txt(s_forget_lbl, "Tap again to forget");
        return;
    }
    set_clear_wifi();
    close_async();
}

void ui_wifi_entry_open(void)
{
    if (s_sc) {
        return;
    }
    if (!s_style_init) {
        lv_style_init(&s_prs);
        lv_style_init(&s_kb_item);
        lv_style_init(&s_kb_main);
        s_style_init = true;
    }
    const ui_theme_t *th = ui_theme();
    lv_style_set_bg_color(&s_prs, th->line);
    wipe();
    s_focus = 0;
    s_shift = false;
    s_sym = false;
    s_forget_armed = false;

    s_sc = ui_obj(lv_layer_top());
    lv_obj_set_size(s_sc, UI_W, UI_H);
    lv_obj_add_flag(s_sc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s_sc, th->bg, 0);
    lv_obj_set_style_bg_opa(s_sc, LV_OPA_80, 0);
    lv_obj_t *d = ui_obj(s_sc);
    lv_obj_set_size(d, 1000, 580);
    lv_obj_center(d);
    lv_obj_add_style(d, ui_st()->panel, 0);

    lv_obj_t *tt = ui_label(d, &nd_ui_18, UI_TONE_TX, "Router network");
    lv_obj_set_pos(tt, 20, 12);
    static const char *const cap[2] = { "NETWORK NAME (1 to 32 characters)",
                                        "PASSWORD (8 to 63 characters, empty for an open network)" };
    static const int fy[2] = { 58, 132 };
    for (int f = 0; f < 2; f++) {
        lv_obj_t *c = ui_label(d, &nd_ui_12, UI_TONE_DIM, cap[f]);
        lv_obj_set_pos(c, 20, fy[f] - 16);
        s_fld[f] = ui_obj(d);
        lv_obj_set_pos(s_fld[f], 20, fy[f]);
        lv_obj_set_size(s_fld[f], 640, 52);
        lv_obj_add_style(s_fld[f], ui_st()->panel2, 0);
        lv_obj_add_flag(s_fld[f], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_fld[f], fld_cb, LV_EVENT_CLICKED, (void *)(intptr_t)f);
        s_fld_l[f] = ui_label(s_fld[f], &nd_ui_18, UI_TONE_TX, "");
        lv_label_set_long_mode(s_fld_l[f], LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_width(s_fld_l[f], 616);
        lv_obj_align(s_fld_l[f], LV_ALIGN_LEFT_MID, 12, 0);
    }
    lv_obj_t *note = ui_label(d, &nd_ui_14, UI_TONE_DIM,
                              set_wifi_is_set()
                                  ? "The stored password is never shown. Enter the name and password again to replace them."
                                  : "No router network is stored.");
    lv_obj_set_pos(note, 680, 58);
    lv_obj_set_width(note, 300);
    lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_WRAP);
    s_err = ui_label(d, &nd_ui_15, UI_TONE_AL, "");
    lv_obj_set_pos(s_err, 20, 190);
    lv_obj_set_width(s_err, 960);
    lv_label_set_long_mode(s_err, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(s_err, nd_ui_15.line_height);

    /* Keyboard: one button matrix. Styles are set per part so nothing depends on a default theme. */
    s_kb = lv_buttonmatrix_create(d);
    lv_obj_remove_style_all(s_kb);
    lv_obj_set_pos(s_kb, KB_X, KB_Y);
    lv_obj_set_size(s_kb, KB_W, KB_H);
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
    lv_obj_add_event_cb(s_kb, key_cb, LV_EVENT_VALUE_CHANGED, NULL);
    map_apply();

    mk_btn(d, 20, 516, 200, 56, &nd_ui_18, "Cancel", cancel_cb, NULL);
    if (set_wifi_is_set()) {
        lv_obj_t *fb = mk_btn(d, 240, 516, 240, 56, &nd_ui_15, "Forget network", forget_cb, &s_forget_lbl);
        lv_obj_set_style_border_color(fb, th->al, 0);
    }
    lv_obj_t *sl;
    lv_obj_t *sv = mk_btn(d, 780, 516, 200, 56, &nd_ui_18, "Save", save_cb, &sl);
    lv_obj_set_style_border_color(sv, th->acc, 0);
    ui_set_tone(sl, UI_TONE_ACC);
    fields_refresh();
}
