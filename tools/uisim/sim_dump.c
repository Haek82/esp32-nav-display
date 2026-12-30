/* Object tree dump and simple layout checks on the LVGL objects that are visible now. */
#include <stdio.h>
#include <string.h>

#include "lvgl.h"
#include "lvgl_private.h"
#include "sim.h"
#include "ui.h"

static FILE *s_out;
static int s_problems;

static bool is_label(const lv_obj_t *o) { return lv_obj_check_type(o, &lv_label_class); }
static bool hidden(const lv_obj_t *o) { return lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN); }

/* "ui_page_wind > obj[2] > label" */
static void describe(const lv_obj_t *o, char *buf, size_t n)
{
    if (is_label(o)) {
        snprintf(buf, n, "label \"%.60s\"", lv_label_get_text(o));
        for (char *p = buf; *p; p++) {
            if (*p == '\n') *p = '/';
        }
    } else {
        const char *cls = lv_obj_get_class(o)->name;
        lv_obj_t *c = NULL;
        for (uint32_t i = 0; i < lv_obj_get_child_count(o) && !c; i++) {
            if (is_label(lv_obj_get_child(o, i)) && !hidden(lv_obj_get_child(o, i))) c = lv_obj_get_child(o, i);
        }
        if (c) snprintf(buf, n, "%s(\"%.30s\")", cls ? cls : "obj", lv_label_get_text(c));
        else snprintf(buf, n, "%s", cls ? cls : "obj");
    }
}

static void problem(const lv_obj_t *o, const char *what)
{
    char d[96];
    lv_area_t a;
    describe(o, d, sizeof d);
    lv_obj_get_coords(o, &a);
    fprintf(s_out, "PROBLEM %-12s at %d,%d %dx%d: %s\n", what, (int)a.x1, (int)a.y1, (int)lv_area_get_width(&a),
            (int)lv_area_get_height(&a), d);
    s_problems++;
}

/* Text that does not fit its label. */
static void check_text(lv_obj_t *o)
{
    const char *t = lv_label_get_text(o);
    if (!t[0]) return;
    const lv_label_long_mode_t mode = lv_label_get_long_mode(o);
    if (mode == LV_LABEL_LONG_MODE_SCROLL || mode == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR) return;
    const lv_font_t *font = lv_obj_get_style_text_font(o, LV_PART_MAIN);
    const int32_t w = lv_obj_get_content_width(o), h = lv_obj_get_content_height(o);
    const bool fixed_w = lv_obj_get_style_width(o, LV_PART_MAIN) != LV_SIZE_CONTENT;
    lv_point_t sz;
    lv_text_get_size(&sz, t, font, lv_obj_get_style_text_letter_space(o, LV_PART_MAIN),
                     lv_obj_get_style_text_line_space(o, LV_PART_MAIN), fixed_w ? w : LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const size_t len = strlen(t);
    if (mode == LV_LABEL_LONG_MODE_DOTS && len >= 3 && !strcmp(t + len - 3, "...")) {
        problem(o, "TEXT-DOTS");
    } else if (sz.x > w + 1 || sz.y > h + 1) {
        problem(o, "TEXT-CUT");
    }
    for (const char *p = t; *p;) {           /* characters the font does not have */
        uint32_t i = 0, cp = lv_text_encoded_next(p, &i);
        lv_font_glyph_dsc_t g;
        if (cp >= 32 && (!lv_font_get_glyph_dsc(font, &g, cp, 0) || g.is_placeholder)) {
            problem(o, "NO-GLYPH");
            break;
        }
        p += i ? i : 1;
    }
}

/* Outside the screen, or outside an ancestor that does not scroll in that direction. */
static void check_area(lv_obj_t *o)
{
    /* an invisible container sticking out does no harm; its contents are checked on their own */
    if (lv_obj_check_type(o, &lv_obj_class) && lv_obj_get_style_bg_opa(o, LV_PART_MAIN) == LV_OPA_TRANSP &&
        lv_obj_get_style_border_width(o, LV_PART_MAIN) == 0) {
        return;
    }
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    if (lv_area_get_width(&a) <= 0 || lv_area_get_height(&a) <= 0) return;
    for (lv_obj_t *p = lv_obj_get_parent(o), *c = o; p; c = p, p = lv_obj_get_parent(p)) {
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_FLOATING) && lv_obj_has_flag(p, LV_OBJ_FLAG_OVERFLOW_VISIBLE)) continue;
        lv_area_t pa;
        lv_obj_get_coords(p, &pa);
        const bool scroll = lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE) &&
                            (lv_obj_get_scroll_top(p) > 0 || lv_obj_get_scroll_bottom(p) > 0 ||
                             lv_obj_get_scroll_left(p) > 0 || lv_obj_get_scroll_right(p) > 0);
        if (scroll) return;                  /* scrolled content is meant to be outside */
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_OVERFLOW_VISIBLE)) continue;
        if (a.x1 < pa.x1 - 2 || a.y1 < pa.y1 - 2 || a.x2 > pa.x2 + 2 || a.y2 > pa.y2 + 2) {
            problem(o, "OUT-PARENT");
            return;
        }
    }
    if (a.x1 < -2 || a.y1 < -2 || a.x2 >= UI_W + 2 || a.y2 >= UI_H + 2) problem(o, "OFF-SCREEN");
}

/* Area actually covered by a label's text (the label box is often wider). */
static bool text_area(lv_obj_t *o, lv_area_t *a)
{
    const char *t = lv_label_get_text(o);
    if (!t[0] || !strcmp(t, " ")) return false;
    lv_point_t sz;
    lv_text_get_size(&sz, t, lv_obj_get_style_text_font(o, LV_PART_MAIN),
                     lv_obj_get_style_text_letter_space(o, LV_PART_MAIN),
                     lv_obj_get_style_text_line_space(o, LV_PART_MAIN), lv_obj_get_content_width(o), LV_TEXT_FLAG_NONE);
    lv_obj_get_content_coords(o, a);
    const int32_t w = lv_area_get_width(a);
    const lv_text_align_t al = lv_obj_get_style_text_align(o, LV_PART_MAIN);
    if (al == LV_TEXT_ALIGN_CENTER) a->x1 += (w - sz.x) / 2;
    else if (al == LV_TEXT_ALIGN_RIGHT) a->x1 = a->x2 - sz.x + 1;
    a->x2 = a->x1 + sz.x - 1;
    a->y2 = a->y1 + sz.y - 1;
    return true;
}

static void check_overlap(lv_obj_t *p)
{
    const uint32_t n = lv_obj_get_child_count(p);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *x = lv_obj_get_child(p, i);
        lv_area_t ax, ay;
        if (hidden(x) || !is_label(x) || !text_area(x, &ax)) continue;
        for (uint32_t j = i + 1; j < n; j++) {
            lv_obj_t *y = lv_obj_get_child(p, j);
            if (hidden(y) || !is_label(y) || !text_area(y, &ay)) continue;
            /* more than 2 px in both directions: line boxes of neighbours touch by design */
            const int32_t ox = LV_MIN(ax.x2, ay.x2) - LV_MAX(ax.x1, ay.x1) + 1;
            const int32_t oy = LV_MIN(ax.y2, ay.y2) - LV_MAX(ax.y1, ay.y1) + 1;
            if (ox > 2 && oy > 4) {
                char why[80];
                snprintf(why, sizeof why, "OVERLAP (with \"%.20s\")", lv_label_get_text(y));
                problem(x, why);
            }
        }
    }
}

static void walk(lv_obj_t *o, int depth, bool list)
{
    if (hidden(o)) return;
    if (list) {
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        const char *cls = lv_obj_get_class(o)->name;
        fprintf(s_out, "%*s%s %d,%d %dx%d%s", depth * 2, "", cls ? cls : "obj", (int)a.x1, (int)a.y1,
                (int)lv_area_get_width(&a), (int)lv_area_get_height(&a),
                lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) ? " clickable" : "");
        if (is_label(o)) fprintf(s_out, " \"%s\"", lv_label_get_text(o));
        fputc('\n', s_out);
    }
    if (depth > 0) check_area(o);
    if (is_label(o)) check_text(o);
    check_overlap(o);
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        walk(lv_obj_get_child(o, i), depth + 1, list);
    }
}

static int run(bool list)
{
    s_problems = 0;
    lv_obj_t *roots[] = { lv_screen_active(), lv_layer_top() };
    for (int i = 0; i < 2; i++) {
        lv_obj_update_layout(roots[i]);
        walk(roots[i], 0, list);
    }
    fprintf(s_out, "layout check: %d problem(s)\n", s_problems);
    return s_problems;
}

int sim_dump(const char *path)
{
    s_out = path ? fopen(path, "w") : stdout;
    if (!s_out) {
        fprintf(stderr, "uisim: cannot write %s\n", path);
        return -1;
    }
    const int n = run(true);
    if (path) {
        fclose(s_out);
        printf("dump %s: %d problem(s)\n", path, n);
    }
    return n;
}

int sim_check(void)
{
    s_out = stdout;
    return run(false);
}

static lv_obj_t *find(lv_obj_t *o, const char *text)
{
    if (hidden(o)) return NULL;
    for (int32_t i = (int32_t)lv_obj_get_child_count(o) - 1; i >= 0; i--) {   /* top-most first */
        lv_obj_t *r = find(lv_obj_get_child(o, i), text);
        if (r) return r;
    }
    return (is_label(o) && !strcmp(lv_label_get_text(o), text)) ? o : NULL;
}

struct _lv_obj_t *sim_find_text(const char *text)
{
    lv_obj_t *r = find(lv_layer_top(), text);
    return r ? r : find(lv_screen_active(), text);
}
