/* Page registry: lazy creation, show/hide, 1-5 Hz update dispatch, placeholders. */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "ui_priv.h"

static const char *TAG = "ui_pages";

typedef struct {
    lv_obj_t    *root;
    nd_time_ms_t last_update;
} slot_t;

static slot_t s_slot[UI_PAGE_COUNT];
static lv_obj_t *s_content;
static int s_cur = -1;
static const bd_snapshot_t *s_snap;
static nd_time_ms_t s_now;
static nd_time_ms_t s_sched;    /* real ms: update periods (== s_now except in the replay build) */

/* ---- Placeholders (weak: a page task overrides one by defining the symbol) ------ */
static void placeholder_create(lv_obj_t *parent, const char *title, const char *task)
{
    lv_obj_t *box = ui_obj(parent);
    lv_obj_set_size(box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(box, 10, 0);
    lv_obj_add_style(box, ui_st()->panel, 0);
    ui_label(box, &nd_num_34, UI_TONE_TX, title);
    char b[64];
    snprintf(b, sizeof b, "%s page \xE2\x80\x94 coming in %s", title, task);
    ui_label(box, &nd_ui_18, UI_TONE_DIM, b);
}

#define PLACEHOLDER(sym, nm, task)                                              \
    static void sym##_ph_create(lv_obj_t *p) { placeholder_create(p, nm, task); } \
    __attribute__((weak)) const ui_page_t sym = { .name = nm, .create = sym##_ph_create };

PLACEHOLDER(ui_page_dash,     "Dash",     "T31")
PLACEHOLDER(ui_page_nav,      "Nav",      "T32")
PLACEHOLDER(ui_page_wind,     "Wind",     "T33")
PLACEHOLDER(ui_page_ais,      "AIS",      "T34")
PLACEHOLDER(ui_page_energy,   "Energy",   "T35")
PLACEHOLDER(ui_page_graphs,   "Graphs",   "T36")
PLACEHOLDER(ui_page_weather,  "Weather",  "W6b")
PLACEHOLDER(ui_page_settings, "Settings", "T37")

static const ui_page_t *page(int idx)
{
    static const ui_page_t *const tbl[UI_PAGE_COUNT] = {
        &ui_page_dash, &ui_page_nav, &ui_page_wind, &ui_page_ais, &ui_page_energy, &ui_page_graphs, &ui_page_weather,
        &ui_page_settings,
    };
    return (idx >= 0 && idx < UI_PAGE_COUNT) ? tbl[idx] : NULL;
}

static void ensure_created(int idx)
{
    slot_t *s = &s_slot[idx];
    if (s->root) {
        return;
    }
    s->root = ui_obj(s_content);
    lv_obj_set_size(s->root, UI_W, UI_CONTENT_H);
    lv_obj_set_style_pad_all(s->root, UI_PAGE_PAD, 0);
    lv_obj_add_flag(s->root, LV_OBJ_FLAG_HIDDEN);
    const ui_page_t *p = page(idx);
    if (p->create) {
        p->create(s->root);
    }
}

static void run_update(int idx)
{
    const ui_page_t *p = page(idx);
    if (p->update && s_snap) {
        p->update(s_snap, s_now);
    }
    s_slot[idx].last_update = s_sched;
}

void ui_pages_init(lv_obj_t *content)
{
    s_content = content;
    for (int i = 0; i < UI_PAGE_COUNT; i++) {
        if (page(i)->eager) {
            ensure_created(i);   /* history and timers from power-on */
        }
    }
    int idx = set_get_i(SET_UI_PAGE);
    if (idx < 0 || idx >= UI_PAGE_COUNT) {
        idx = UI_PAGE_DASH;
    }
    ui_page_select(idx, false);
}

void ui_page_select(int idx, bool persist)
{
    if (idx < 0 || idx >= UI_PAGE_COUNT || !s_content) {
        return;
    }
    if (idx != s_cur) {
        if (s_cur >= 0) {
            const ui_page_t *old = page(s_cur);
            if (old->on_hide) {
                old->on_hide();
            }
            lv_obj_add_flag(s_slot[s_cur].root, LV_OBJ_FLAG_HIDDEN);
        }
        s_cur = idx;
        ensure_created(idx);
        lv_obj_remove_flag(s_slot[idx].root, LV_OBJ_FLAG_HIDDEN);
        ui_frame_set_tab(idx);
        const ui_page_t *p = page(idx);
        if (p->on_show) {
            p->on_show();
        }
        run_update(idx);
        ESP_LOGI(TAG, "page %s", p->name);
    }
    if (persist) {
        set_put_i(SET_UI_PAGE, idx);   /* written to NVS by the 1 Hz nav loop's set_flush (<= 1 per 60 s) */
    }
}

int ui_page_current(void) { return s_cur; }

lv_obj_t *ui_page_root(int idx)
{
    return (idx >= 0 && idx < UI_PAGE_COUNT) ? s_slot[idx].root : NULL;
}

void ui_pages_tick(const ui_tick_t *t)
{
    s_snap = t->snap;
    s_now = t->now;
    s_sched = t->sched;
    for (int i = 0; i < UI_PAGE_COUNT; i++) {   /* background statistics of hidden pages */
        if (i != s_cur && s_slot[i].root && page(i)->bg_update &&
            s_sched - s_slot[i].last_update >= 1000) {
            run_update(i);
        }
    }
    if (s_cur < 0) {
        return;
    }
    const ui_page_t *p = page(s_cur);
    uint32_t period = p->update_ms ? p->update_ms : 500;
    if (period < 200) {
        period = 200;
    }
    if (s_sched - s_slot[s_cur].last_update + 20 >= period) {   /* 20 ms slack: the tick is 200 ms */
        run_update(s_cur);
    }
}

void ui_pages_theme_changed(void)
{
    for (int i = 0; i < UI_PAGE_COUNT; i++) {
        if (s_slot[i].root && page(i)->on_theme) {
            page(i)->on_theme();
        }
    }
}
