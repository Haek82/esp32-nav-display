/* Theme tokens (mockup .dev CSS variables) and the shared styles that follow them. */
#include <string.h>

#include "ui_priv.h"

static ui_theme_t s_theme;
static set_theme_t s_theme_id = SET_THEME_DAY;

static lv_style_t s_base, s_panel, s_panel2, s_lbl;
static lv_style_t s_tone[UI_TONE_COUNT];
static ui_styles_t s_st;

#define C(hex) lv_color_hex(0x##hex)

/* Values copied from docs/mockup/ui-mockup.html (.dev, .dev[data-t=dusk], .dev[data-t=night]). */
static void load_tokens(set_theme_t t)
{
    ui_theme_t *k = &s_theme;
    switch (t) {
    case SET_THEME_DUSK:
        k->bg = C(07090b); k->panel = C(0d1115); k->panel2 = C(11171c); k->line = C(1a2229);
        k->tx = C(9eadb8); k->dim = C(56636d); k->acc = C(3a8db5); k->ok = C(2c9466);
        k->warn = C(b0832b); k->al = C(c0453f); k->port = C(c0453f); k->stbd = C(2c9466); k->grid = C(141b21);
        break;
    case SET_THEME_NIGHT:
        k->bg = C(000000); k->panel = C(0b0000); k->panel2 = C(120201); k->line = C(2b0805);
        k->tx = C(e0362b); k->dim = C(7a1a14); k->acc = C(ff4436); k->ok = C(c22b21);
        k->warn = C(e0362b); k->al = C(ff5a4c); k->port = C(ff5a4c); k->stbd = C(a3241b); k->grid = C(1d0503);
        break;
    default:
        k->bg = C(0d1318); k->panel = C(141c23); k->panel2 = C(1a242d); k->line = C(26323d);
        k->tx = C(e8eef3); k->dim = C(8193a2); k->acc = C(5cc8f5); k->ok = C(3fd18f);
        k->warn = C(f6b73c); k->al = C(ff5d55); k->port = C(ff5d55); k->stbd = C(3fd18f); k->grid = C(1f2a33);
        break;
    }
    k->ok_bg = lv_color_mix(k->ok, k->panel, 51);       /* 20 % */
    k->warn_bg = lv_color_mix(k->warn, k->panel, 51);
}

static void set_styles(void)
{
    const ui_theme_t *k = &s_theme;

    lv_style_set_bg_color(&s_panel, k->panel);
    lv_style_set_border_color(&s_panel, k->line);

    lv_style_set_bg_color(&s_panel2, k->panel2);
    lv_style_set_border_color(&s_panel2, k->line);

    lv_style_set_text_color(&s_lbl, k->dim);

    const lv_color_t tones[UI_TONE_COUNT] = { k->tx, k->dim, k->acc, k->ok, k->warn, k->al,
                                              k->stbd, k->port };
    for (int i = 0; i < UI_TONE_COUNT; i++) {
        lv_style_set_text_color(&s_tone[i], tones[i]);
    }
}

void ui_theme_init(set_theme_t t)
{
    s_theme_id = t;
    load_tokens(t);

    lv_style_init(&s_base);
    lv_style_set_bg_opa(&s_base, LV_OPA_TRANSP);
    lv_style_set_border_width(&s_base, 0);
    lv_style_set_outline_width(&s_base, 0);
    lv_style_set_shadow_width(&s_base, 0);
    lv_style_set_radius(&s_base, 0);
    lv_style_set_pad_all(&s_base, 0);
    lv_style_set_pad_row(&s_base, 0);
    lv_style_set_pad_column(&s_base, 0);

    lv_style_init(&s_panel);
    lv_style_set_bg_opa(&s_panel, LV_OPA_COVER);
    lv_style_set_border_width(&s_panel, 1);
    lv_style_set_radius(&s_panel, 8);

    lv_style_init(&s_panel2);
    lv_style_set_bg_opa(&s_panel2, LV_OPA_COVER);
    lv_style_set_border_width(&s_panel2, 1);
    lv_style_set_radius(&s_panel2, 6);

    lv_style_init(&s_lbl);
    lv_style_set_text_font(&s_lbl, &nd_ui_12);
    lv_style_set_text_letter_space(&s_lbl, 1);

    for (int i = 0; i < UI_TONE_COUNT; i++) {
        lv_style_init(&s_tone[i]);
    }
    set_styles();

    s_st.base = &s_base;
    s_st.panel = &s_panel;
    s_st.panel2 = &s_panel2;
    s_st.lbl = &s_lbl;
    for (int i = 0; i < UI_TONE_COUNT; i++) {
        s_st.tone[i] = &s_tone[i];
    }
}

void ui_theme_apply(set_theme_t t)
{
    s_theme_id = t;
    load_tokens(t);
    set_styles();
}

const ui_theme_t *ui_theme(void) { return &s_theme; }
set_theme_t ui_theme_id(void) { return s_theme_id; }
const ui_styles_t *ui_st(void) { return &s_st; }

const char *ui_theme_name(set_theme_t t)
{
    return t == SET_THEME_DUSK ? "DUSK" : t == SET_THEME_NIGHT ? "NIGHT" : "DAY";
}

void ui_set_tone(lv_obj_t *obj, ui_tone_t tone)
{
    const ui_theme_t *k = &s_theme;
    const lv_color_t tones[UI_TONE_COUNT] = { k->tx, k->dim, k->acc, k->ok, k->warn, k->al,
                                              k->stbd, k->port };
    if (lv_color_eq(lv_obj_get_style_text_color(obj, LV_PART_MAIN), tones[tone])) {
        return;   /* already shows this tone: no style churn, no redraw */
    }
    for (int i = 0; i < UI_TONE_COUNT; i++) {
        if (i != (int)tone) {
            lv_obj_remove_style(obj, &s_tone[i], 0);
        }
    }
    lv_obj_add_style(obj, &s_tone[tone], 0);
}

lv_obj_t *ui_obj(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_add_style(o, &s_base, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

lv_obj_t *ui_label(lv_obj_t *parent, const lv_font_t *font, ui_tone_t tone, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_add_style(l, &s_tone[tone], 0);
    lv_label_set_text(l, text ? text : "");
    return l;
}
