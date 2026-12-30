/* Shared helpers of the RuuviTag screens (ui_ruuvi.h). */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "mon.h"
#include "nm_units.h"
#include "ui_ruuvi.h"

double ui_ruu_temp_c(double c) { return ui_units()->temp == SET_TEMP_F ? c * 9.0 / 5.0 + 32.0 : c; }
double ui_ruu_temp(double k) { return isnan(k) ? NAN : ui_ruu_temp_c(nm_k_to_c(k)); }

void ui_ruu_num(char *b, size_t n, double v, int decimals)
{
    if (isnan(v)) {
        snprintf(b, n, UI_NODATA);
    } else {
        snprintf(b, n, "%.*f", decimals, v);
    }
}

void ui_ruu_use_text(char *b, size_t n, const set_ruuvi_tag_t *c)
{
    const char *use = c->use == SET_RUUVI_USE_OUTSIDE ? "Outside air" : c->use == SET_RUUVI_USE_CABIN ? "Cabin" : "";
    if (use[0] && strcasecmp(use, c->name) == 0) {
        use = "";
    }
    snprintf(b, n, "%s%s%s", use, use[0] && c->baro ? " " RUU_MIDDOT " " : "", c->baro ? "barometer" : "");
}

void ui_ruu_age(char *b, size_t n, uint32_t s)
{
    if (s < 90) {
        snprintf(b, n, "%u s", (unsigned)s);
    } else if (s < 5400) {
        snprintf(b, n, "%u min", (unsigned)((s + 30) / 60));
    } else if (s < 172800) {
        snprintf(b, n, "%u h", (unsigned)((s + 1800) / 3600));
    } else {
        snprintf(b, n, "%u d", (unsigned)(s / 86400));
    }
}

bool ui_ruu_batt_low(const ruu_info_t *i)
{
    if (!i->heard || isnan(i->live.batt_v)) {
        return false;
    }
    const double c = isnan(i->temp_k) ? 20.0 : nm_k_to_c(i->temp_k);
    const double thr = c < -20.0 ? 2.0 : c < 0.0 ? 2.3 : MON_RUU_BATT_V;
    return i->live.batt_v < thr;
}

const char *ui_ruu_trend_word(double d)
{
    const double a = fabs(d);
    const bool up = d > 0;
    if (a < 0.5) return "steady";
    if (a < 1.6) return up ? "rising slowly" : "falling slowly";
    if (a < 3.6) return up ? "rising" : "falling";
    if (a < 6.1) return up ? "rising quickly" : "falling quickly";
    return up ? "rising very quickly" : "falling very quickly";
}

bool ui_ruu_trend_warn(double d) { return d <= -1.6; }

/* ---- Widgets --------------------------------------------------------------------------------- */
void ui_ruu_set_text(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

void ui_ruu_set_hidden(lv_obj_t *o, bool hidden)
{
    if (o && hidden != lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        if (hidden) {
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

lv_obj_t *ui_ruu_btn(lv_obj_t *parent, int x, int y, int w, int h, const lv_font_t *f, const char *txt,
                     lv_event_cb_t cb, intptr_t ud, lv_obj_t **lbl)
{
    lv_obj_t *b = ui_obj(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_add_style(b, ui_st()->panel2, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = ui_label(b, f, UI_TONE_TX, txt);
    lv_obj_center(l);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    }
    if (lbl) {
        *lbl = l;
    }
    return b;
}

void ui_ruu_pill(lv_obj_t *l, ui_tone_t tone, bool border)
{
    const ui_theme_t *th = ui_theme();
    const lv_color_t c = tone == UI_TONE_OK ? th->ok : th->warn;
    ui_set_tone(l, tone);
    lv_obj_set_style_bg_color(l, tone == UI_TONE_OK ? th->ok_bg : th->warn_bg, 0);
    lv_obj_set_style_bg_opa(l, border ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(l, c, 0);
    lv_obj_set_style_border_width(l, border ? 1 : 0, 0);
    lv_obj_set_style_radius(l, 4, 0);
    lv_obj_set_style_pad_hor(l, 6, 0);
    lv_obj_set_style_pad_ver(l, 2, 0);
}

void ui_seg_apply(ui_seg_t *s)
{
    const ui_theme_t *th = ui_theme();
    for (int i = 0; i < s->n; i++) {
        const bool on = i == s->sel;
        const bool off = (s->off >> i) & 1u;
        lv_obj_set_style_bg_color(s->btn[i], on ? th->acc : th->panel2, 0);
        lv_obj_set_style_text_color(s->lbl[i], on ? lv_color_black() : off ? lv_color_mix(th->dim, th->panel2, 110)
                                                                          : th->dim, 0);
    }
    lv_obj_set_style_border_color(s->box, th->line, 0);
    lv_obj_set_style_bg_color(s->box, th->line, 0);      /* shows as the 1 px separators */
}

void ui_seg_set(ui_seg_t *s, int sel, unsigned off)
{
    if (sel != s->sel || off != s->off) {
        s->sel = sel;
        s->off = off;
        ui_seg_apply(s);
    }
}

void ui_seg_create(ui_seg_t *s, lv_obj_t *parent, int x, int y, const int *widths, int h,
                   const char *const *names, int n, lv_event_cb_t cb)
{
    s->n = n;
    s->sel = 0;
    s->off = 0;
    int total = 2 + (n - 1);
    for (int i = 0; i < n; i++) {
        total += widths[i];
    }
    s->box = ui_obj(parent);
    lv_obj_set_pos(s->box, x, y);
    lv_obj_set_size(s->box, total, h);
    lv_obj_set_style_bg_opa(s->box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s->box, 1, 0);
    lv_obj_set_style_radius(s->box, 8, 0);
    lv_obj_remove_flag(s->box, LV_OBJ_FLAG_CLICKABLE);
    int bx = 0;
    for (int i = 0; i < n; i++) {
        s->btn[i] = ui_obj(s->box);
        lv_obj_set_pos(s->btn[i], bx, 0);
        lv_obj_set_size(s->btn[i], widths[i], h - 2);
        lv_obj_set_style_bg_opa(s->btn[i], LV_OPA_COVER, 0);
        lv_obj_set_style_radius(s->btn[i], i == 0 || i == n - 1 ? 7 : 0, 0);
        lv_obj_add_flag(s->btn[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s->btn[i], cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s->lbl[i] = lv_label_create(s->btn[i]);
        lv_obj_set_style_text_font(s->lbl[i], &nd_ui_15, 0);
        lv_label_set_text(s->lbl[i], names[i]);
        lv_obj_center(s->lbl[i]);
        bx += widths[i] + 1;
    }
    ui_seg_apply(s);
}

/* ---- Drawing --------------------------------------------------------------------------------- */
void ui_dr_line(lv_layer_t *l, lv_color_t c, int w, float x1, float y1, float x2, float y2, int dash, int gap)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = c;
    d.width = w;
    d.p1.x = x1;
    d.p1.y = y1;
    d.p2.x = x2;
    d.p2.y = y2;
    d.round_start = w > 2;
    d.round_end = w > 2;
    d.dash_width = dash;
    d.dash_gap = gap;
    lv_draw_line(l, &d);
}

void ui_dr_dashed(lv_layer_t *l, lv_color_t c, int w, float x1, float y1, float x2, float y2, float dash,
                  float gap, float *phase)
{
    const float dx = x2 - x1, dy = y2 - y1;
    const float len = sqrtf(dx * dx + dy * dy), period = dash + gap;
    if (len <= 0.0f) {
        return;
    }
    for (float d = -*phase; d < len; d += period) {
        const float a = d < 0.0f ? 0.0f : d, b = d + dash > len ? len : d + dash;
        if (b > a) {
            ui_dr_line(l, c, w, x1 + dx * a / len, y1 + dy * a / len, x1 + dx * b / len, y1 + dy * b / len, 0, 0);
        }
    }
    *phase = fmodf(*phase + len, period);
}

void ui_ruu_upper(char *s)
{
    for (unsigned char *p = (unsigned char *)s; *p; p++) {
        if (*p >= 'a' && *p <= 'z') {
            *p -= 32;
        } else if (*p == 0xC3 && p[1] >= 0xA0 && p[1] <= 0xBE && p[1] != 0xB7) {
            p[1] -= 32;                              /* Latin-1 letters in UTF-8 */
            p++;
        }
    }
}

void ui_dr_text(lv_layer_t *l, const lv_font_t *f, lv_color_t c, lv_text_align_t al, int x, int y, int w,
                const char *s)
{
    lv_draw_label_dsc_t ld;
    lv_draw_label_dsc_init(&ld);
    ld.font = f;
    ld.color = c;
    ld.align = al;
    ld.text = s;
    ld.text_local = 1;
    lv_area_t a = { x, y, x + w - 1, y + f->line_height };
    lv_draw_label(l, &ld, &a);
}

void ui_dr_dot(lv_layer_t *l, lv_color_t c, float cx, float cy, int r)
{
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_color = c;
    rd.bg_opa = LV_OPA_COVER;
    rd.radius = LV_RADIUS_CIRCLE;
    lv_area_t a = { (int)cx - r, (int)cy - r, (int)cx + r - 1, (int)cy + r - 1 };
    lv_draw_rect(l, &rd, &a);
}

/* user data: bit 0 = apex down, bit 1 = amber */
static void tri_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    const intptr_t f = (intptr_t)lv_obj_get_user_data(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    lv_draw_triangle_dsc_t td;
    lv_draw_triangle_dsc_init(&td);
    td.color = (f & 2) ? ui_theme()->warn : ui_theme()->tx;
    td.opa = LV_OPA_COVER;
    const int yb = (f & 1) ? a.y1 : a.y2, ya = (f & 1) ? a.y2 : a.y1;
    td.p[0].x = a.x1; td.p[0].y = yb;
    td.p[1].x = a.x2; td.p[1].y = yb;
    td.p[2].x = (a.x1 + a.x2) / 2.0f; td.p[2].y = ya;
    lv_draw_triangle(lv_event_get_layer(e), &td);
}

lv_obj_t *ui_ruu_triangle(lv_obj_t *parent)
{
    lv_obj_t *o = ui_obj(parent);
    lv_obj_set_size(o, 13, 11);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, tri_draw, LV_EVENT_DRAW_MAIN, NULL);
    return o;
}

void ui_ruu_triangle_set(lv_obj_t *tri, bool down, bool warn)
{
    const intptr_t f = (down ? 1 : 0) | (warn ? 2 : 0);
    if ((intptr_t)lv_obj_get_user_data(tri) != f) {
        lv_obj_set_user_data(tri, (void *)f);
        lv_obj_invalidate(tri);
    }
}

/* ---- Time axis ------------------------------------------------------------------------------- */
void ui_ruu_time_ticks(uint32_t utc_now, double from_s, double to_s, bool end_now, ui_tick_fn fn, void *ctx)
{
    static const char *const WDAY[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    const bool week = to_s - from_s > 2.5 * 86400.0;
    char b[16];
    if (!utc_now) {                                  /* no clock: ages */
        const int step = week ? 86400 : 4 * 3600;
        for (int k = (int)(-from_s / step); k >= 1; k--) {
            if (week) {
                snprintf(b, sizeof b, "-%d d", k);
            } else {
                snprintf(b, sizeof b, "-%d h", k * 4);
            }
            fn(ctx, -(double)k * step, b, false);
        }
    } else {
        const uint32_t first = (uint32_t)((double)utc_now + from_s);
        const uint32_t last = (uint32_t)((double)utc_now + to_s);
        for (uint32_t t = (first + 3599u) / 3600u * 3600u; t <= last; t += 3600u) {
            const time_t tt = (time_t)t;
            struct tm l;
            localtime_r(&tt, &l);
            if (week ? l.tm_hour != 12 : l.tm_hour % 4 != 0) {
                continue;
            }
            const bool mid = !week && l.tm_hour == 0;
            if (week || mid) {
                snprintf(b, sizeof b, "%s", WDAY[l.tm_wday % 7]);
            } else {
                snprintf(b, sizeof b, "%02d:00", l.tm_hour);
            }
            fn(ctx, (double)t - (double)utc_now, b, mid);
        }
    }
    if (end_now) {
        fn(ctx, 0.0, "now", false);
    }
}
