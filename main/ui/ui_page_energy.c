/* Energy page (T35, SPEC 9 + 11.2 item 5, mockup pEnergy()).
 *
 * Top panel: house bank (LiFePO4) V, A, W, SOC, starter V, the charging source
 * (F-VIC-6) and today's Ah in / out. The Ah are integrated here from ND_F_HOUSE_I
 * at 1 Hz (eager + bg_update, so they count while the page is hidden) and reset
 * at local midnight. They are not kept across a reboot.
 *
 * Cards: BMV-712 (vic slot 0), Orion XS alternator (slot 1), IP22 shore (slot 2)
 * and the engine (computed from the Orion charging state, F-VIC-7 / F-VIC-9).
 *
 * Locking: the engine instance is read and changed only inside short app_lock()
 * sections with no LVGL calls in them. vic_map_get_status() has its own lock.
 * Settings are read with set_get_*(), which is cheap. */
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "app.h"
#include "nd_fields.h"
#include "nd_port.h"
#include "set.h"
#include "ui_priv.h"
#include "vic_map.h"
#include "vic_parse.h"

#define CARD_ROWS_MAX  5
#define AH_MAX_GAP_MS  5000u     /* a longer gap (stall, clock jump) is not integrated */
#define SVC_WARN_H     10.0      /* service "in N h" turns amber below this */
#define NOT_CFG_TEXT   "not configured \xE2\x80\x94 add MAC + key in Settings > Victron"

typedef struct {
    lv_obj_t *card;
    lv_obj_t *title;
    lv_obj_t *pill;
    lv_obj_t *pill_lbl;
    lv_obj_t *msg;                       /**< "not configured" text, shown instead of the body */
    lv_obj_t *body;
    lv_obj_t *val[CARD_ROWS_MAX];
    lv_obj_t *note;                      /**< alarm / error / off-reason line, hidden when empty */
    lv_obj_t *foot;                      /**< "seen n s ago" or the source line */
    lv_obj_t *extra;                     /**< optional: the engine's service button */
} card_t;

typedef struct {
    lv_obj_t *val, *unit;
} reading_t;

static struct {
    reading_t    v, i, w, soc, starter;
    lv_obj_t    *from_val;
    lv_obj_t    *soc_bar;
    lv_obj_t    *today;
    card_t       bmv, orion, chg, eng;
    lv_obj_t    *scrim;                  /**< service confirmation, NULL when closed */
    int          day_key;                /**< local year * 400 + day of year, -1 = unknown */
    double       in_ah, out_ah;          /**< today, positive numbers */
    nd_time_ms_t last_now;
    bool         have_last;
} s;

static const char *const k_alarm_name[8] = {
    "Low voltage", "High voltage", "Low SOC", "Low starter",
    "High starter", "Low temp", "High temp", "Mid voltage",
};

/* ---- Small helpers ------------------------------------------------------------------ */
static void set_text(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t) != 0) {
        lv_label_set_text(l, t);
    }
}

static void set_hidden(lv_obj_t *o, bool hidden)
{
    if (hidden != lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        if (hidden) {
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/** Signed number with a unit; no sign on zero. */
static void fmt_sgn(char *b, size_t n, double v, int dec, const char *unit)
{
    double q = (dec == 0) ? 1.0 : (dec == 1 ? 10.0 : 100.0);
    if (fabs(v) * q < 0.5) {
        snprintf(b, n, "%.*f%s", dec, 0.0, unit);
    } else {
        snprintf(b, n, "%+.*f%s", dec, v, unit);
    }
}

static void sgn_field(char *b, size_t n, const bd_snapshot_t *snap, nd_field_t f, nd_time_ms_t now,
                      int dec, const char *unit)
{
    double v;
    if (ui_get(snap, f, now, &v)) {
        fmt_sgn(b, n, v, dec, unit);
    } else {
        snprintf(b, n, "%s", UI_NODATA);
    }
}

static void num_field(char *b, size_t n, const bd_snapshot_t *snap, nd_field_t f, nd_time_ms_t now,
                      int dec, const char *unit)
{
    double v;
    if (ui_get(snap, f, now, &v)) {
        snprintf(b, n, "%.*f%s", dec, v, unit);
    } else {
        snprintf(b, n, "%s", UI_NODATA);
    }
}

/** Device state / error byte from a field; false when stale. VIC_U8_NA is returned as is. */
static bool byte_field(const bd_snapshot_t *snap, nd_field_t f, nd_time_ms_t now, uint8_t *out)
{
    double v;
    if (!ui_get(snap, f, now, &v) || v < 0.0 || v > 255.0) {
        return false;
    }
    *out = (uint8_t)v;
    return true;
}

static bool orion_charging(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    uint8_t st;
    return byte_field(snap, ND_F_ORION_STATE, now, &st) && vic_state_is_charging(st);
}

static bool shore_charging(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    uint8_t st;
    return byte_field(snap, ND_F_CHG_STATE, now, &st) && vic_state_is_charging(st);
}

/** Pill tone for a device state: float green, bulk / absorption amber, fault red, off dim. */
static ui_tone_t state_tone(uint8_t st)
{
    if (st == VIC_U8_NA) {
        return UI_TONE_DIM;
    }
    if (vic_state_is_charging(st)) {
        return (st == VIC_STATE_FLOAT || st == VIC_STATE_STORAGE) ? UI_TONE_OK : UI_TONE_WARN;
    }
    if (st == VIC_STATE_FAULT) {
        return UI_TONE_AL;
    }
    return UI_TONE_DIM;
}

/** Comma-separated names of the set BMV alarm bits (bits 0..7). */
static void alarm_list(uint32_t mask, char *b, size_t n)
{
    b[0] = '\0';
    for (int i = 0; i < 8; i++) {
        if (mask & (1u << i)) {
            size_t len = strlen(b);
            snprintf(b + len, n - len, "%s%s", len ? ", " : "", k_alarm_name[i]);
        }
    }
}

static void seen_text(char *b, size_t n, const vic_slot_status_t *ss, nd_time_ms_t now)
{
    unsigned sec = (now >= ss->last_seen) ? (unsigned)((now - ss->last_seen) / 1000u) : 0u;
    snprintf(b, n, "seen %u s ago \xC2\xB7 %d dBm", sec, (int)ss->rssi);
}

/* ---- Card helpers ----------------------------------------------------------------- */
static void pill_set(card_t *c, const char *t, ui_tone_t tone)
{
    set_text(c->pill_lbl, t);
    ui_set_tone(c->pill_lbl, tone);
}

static void card_val(card_t *c, int i, const char *t, ui_tone_t tone)
{
    set_text(c->val[i], t);
    ui_set_tone(c->val[i], tone);
}

static void card_note(card_t *c, const char *t, ui_tone_t tone)
{
    set_text(c->note, t);
    ui_set_tone(c->note, tone);
    set_hidden(c->note, t[0] == '\0');
}

/** Configured-and-seen devices show their body; others show the setup message. */
static void card_show_body(card_t *c, bool show)
{
    set_hidden(c->msg, show);
    set_hidden(c->body, !show);
    set_hidden(c->foot, !show);
    if (!show) {
        set_hidden(c->note, true);
    }
}

static void label_wrap(lv_obj_t *l)
{
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
}

static void card_create(card_t *c, lv_obj_t *parent, const char *title, const char *const keys[],
                        int nrows, bool with_btn)
{
    c->card = ui_obj(parent);
    lv_obj_add_style(c->card, ui_st()->panel, 0);
    lv_obj_set_flex_flow(c->card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(c->card, 12, 0);
    lv_obj_set_style_pad_row(c->card, 6, 0);

    c->title = ui_label(c->card, &nd_ui_15, UI_TONE_TX, title);

    c->pill = ui_obj(c->card);
    lv_obj_add_style(c->pill, ui_st()->panel2, 0);
    lv_obj_set_size(c->pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(c->pill, 10, 0);
    lv_obj_set_style_pad_ver(c->pill, 3, 0);
    c->pill_lbl = ui_label(c->pill, &nd_ui_14, UI_TONE_DIM, UI_NODATA);

    c->msg = ui_label(c->card, &nd_ui_14, UI_TONE_DIM, NOT_CFG_TEXT);
    label_wrap(c->msg);
    lv_obj_add_flag(c->msg, LV_OBJ_FLAG_HIDDEN);

    c->body = ui_obj(c->card);
    lv_obj_set_size(c->body, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c->body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c->body, 2, 0);
    for (int i = 0; i < nrows; i++) {
        lv_obj_t *row = ui_obj(c->body);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        ui_label(row, &nd_ui_14, UI_TONE_DIM, keys[i]);
        c->val[i] = ui_label(row, &nd_ui_15, UI_TONE_TX, UI_NODATA);
    }

    /* Pushes the note, button and footer to the bottom of the card. */
    lv_obj_t *sp = ui_obj(c->card);
    lv_obj_set_size(sp, LV_PCT(100), 0);
    lv_obj_set_flex_grow(sp, 1);

    c->note = ui_label(c->card, &nd_ui_12, UI_TONE_AL, "");
    label_wrap(c->note);
    lv_obj_add_flag(c->note, LV_OBJ_FLAG_HIDDEN);

    c->extra = NULL;
    if (with_btn) {
        lv_obj_t *b = ui_obj(c->card);
        lv_obj_set_size(b, LV_PCT(100), 64);
        lv_obj_add_style(b, ui_st()->panel2, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *bl = ui_label(b, &nd_ui_15, UI_TONE_TX, "Service done\xE2\x80\xA6");
        lv_obj_center(bl);
        c->extra = b;
    }

    c->foot = ui_label(c->card, &nd_ui_12, UI_TONE_DIM, "");
    label_wrap(c->foot);
}

/* ---- Summary panel ---------------------------------------------------------------- */
static void reading_create(lv_obj_t *p, const char *title, reading_t *r, const char *unit)
{
    lv_obj_t *c = ui_obj(p);
    lv_obj_set_size(c, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(c, 2);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 2, 0);
    lv_obj_t *t = ui_label(c, &nd_ui_12, UI_TONE_DIM, title);
    lv_obj_add_style(t, ui_st()->lbl, 0);

    lv_obj_t *row = ui_obj(c);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(row, 4, 0);
    r->val = ui_label(row, &nd_num_42, UI_TONE_TX, UI_NODATA);
    r->unit = ui_label(row, &nd_num_24, UI_TONE_DIM, unit);
}

static void integrate_ah(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    nd_utc_ms_t utc = ui_utc();
    if (utc > 0) {
        time_t t = (time_t)(utc / 1000);
        struct tm tm;
        localtime_r(&t, &tm);
        int key = (tm.tm_year + 1900) * 400 + tm.tm_yday;
        if (key != s.day_key) {          /* local midnight (or first valid UTC) */
            s.day_key = key;
            s.in_ah = 0.0;
            s.out_ah = 0.0;
        }
    }

    double i;
    if (s.have_last && now > s.last_now) {
        nd_time_ms_t dt = now - s.last_now;
        if (dt <= AH_MAX_GAP_MS && ui_get(snap, ND_F_HOUSE_I, now, &i)) {
            double ah = i * (double)dt / 3600000.0;
            if (ah > 0.0) {
                s.in_ah += ah;
            } else {
                s.out_ah -= ah;
            }
        }
    }
    s.last_now = now;
    s.have_last = true;
}

static void summary_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    char b[32];
    double v = 0.0, i = 0.0;
    bool fv = ui_get(snap, ND_F_HOUSE_V, now, &v);
    bool fi = ui_get(snap, ND_F_HOUSE_I, now, &i);

    num_field(b, sizeof b, snap, ND_F_HOUSE_V, now, 2, "");
    set_text(s.v.val, b);

    fmt_sgn(b, sizeof b, i, 1, "");
    if (!fi) {
        snprintf(b, sizeof b, "%s", UI_NODATA);
    }
    set_text(s.i.val, b);
    ui_set_tone(s.i.val, !fi ? UI_TONE_DIM : (i >= 0.05 ? UI_TONE_OK : UI_TONE_TX));

    if (fi && fv) {
        fmt_sgn(b, sizeof b, v * i, 0, "");
    } else {
        snprintf(b, sizeof b, "%s", UI_NODATA);
    }
    set_text(s.w.val, b);
    ui_set_tone(s.w.val, !(fi && fv) ? UI_TONE_DIM : (i >= 0.05 ? UI_TONE_OK : UI_TONE_TX));

    double soc = 0.0;
    if (ui_get(snap, ND_F_HOUSE_SOC, now, &soc)) {
        ui_fmt_pct(b, sizeof b, snap, ND_F_HOUSE_SOC, now);   /* the field is 0..1 */
        long pct = lround(soc * 100.0);
        lv_bar_set_value(s.soc_bar, (int32_t)(pct < 0 ? 0 : (pct > 100 ? 100 : pct)), LV_ANIM_OFF);
    } else {
        snprintf(b, sizeof b, "%s", UI_NODATA);
        lv_bar_set_value(s.soc_bar, 0, LV_ANIM_OFF);
    }
    set_text(s.soc.val, b);

    num_field(b, sizeof b, snap, ND_F_STARTER_V, now, 2, "");
    set_text(s.starter.val, b);

    /* Charging source (F-VIC-6). */
    bool oc = orion_charging(snap, now);
    bool sc = shore_charging(snap, now);
    const char *from = "\xE2\x80\x94";   /* em dash */
    if (oc && sc) {
        from = "ALTERNATOR \xC2\xB7 ORION + SHORE \xC2\xB7 IP22";
    } else if (oc) {
        from = "ALTERNATOR \xC2\xB7 ORION";
    } else if (sc) {
        from = "SHORE \xC2\xB7 IP22";
    }
    set_text(s.from_val, from);
    ui_set_tone(s.from_val, (oc || sc) ? UI_TONE_WARN : UI_TONE_DIM);

    char t[64];
    snprintf(t, sizeof t, "Today: +%.1f Ah in \xC2\xB7 -%.1f Ah out", s.in_ah, s.out_ah);
    set_text(s.today, t);
}

/* ---- Device cards ----------------------------------------------------------------- */
static void bmv_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    card_t *c = &s.bmv;
    vic_slot_status_t ss;
    bool seen = vic_map_get_status(0, &ss, now) && ss.seen;
    card_show_body(c, seen);
    if (!seen) {
        pill_set(c, UI_NODATA, UI_TONE_DIM);
        return;
    }

    char b[48];
    num_field(b, sizeof b, snap, ND_F_HOUSE_V, now, 2, " V");
    card_val(c, 0, b, UI_TONE_TX);
    sgn_field(b, sizeof b, snap, ND_F_HOUSE_I, now, 1, " A");
    card_val(c, 1, b, UI_TONE_TX);
    sgn_field(b, sizeof b, snap, ND_F_HOUSE_CONSUMED_AH, now, 1, " Ah");
    card_val(c, 2, b, UI_TONE_TX);
    num_field(b, sizeof b, snap, ND_F_STARTER_V, now, 2, " V");
    card_val(c, 3, b, UI_TONE_TX);

    double al = 0.0;
    bool fal = ui_get(snap, ND_F_HOUSE_ALARM, now, &al);
    uint32_t mask = fal ? (uint32_t)al : 0u;
    if (!fal) {
        pill_set(c, UI_NODATA, UI_TONE_DIM);
        card_val(c, 4, UI_NODATA, UI_TONE_DIM);
        card_note(c, "", UI_TONE_AL);
    } else if (mask == 0u) {
        pill_set(c, "OK", UI_TONE_OK);
        card_val(c, 4, "none", UI_TONE_DIM);
        card_note(c, "", UI_TONE_AL);
    } else {
        int first = 0;
        int count = 0;
        for (int k = 0; k < 8; k++) {
            if (mask & (1u << k)) {
                if (count == 0) {
                    first = k;
                }
                count++;
            }
        }
        char p[40];
        if (count > 1) {
            snprintf(p, sizeof p, "%s +%d", k_alarm_name[first], count - 1);
        } else {
            snprintf(p, sizeof p, "%s", k_alarm_name[first]);
        }
        pill_set(c, p, UI_TONE_AL);
        card_val(c, 4, "ALARM", UI_TONE_AL);
        char list[120];
        alarm_list(mask, list, sizeof list);
        card_note(c, list, UI_TONE_AL);
    }

    seen_text(b, sizeof b, &ss, now);
    set_text(c->foot, b);
}

static void orion_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    card_t *c = &s.orion;
    vic_slot_status_t ss;
    bool seen = vic_map_get_status(1, &ss, now) && ss.seen;
    card_show_body(c, seen);
    if (!seen) {
        pill_set(c, UI_NODATA, UI_TONE_DIM);
        return;
    }

    uint8_t st = VIC_U8_NA, er = VIC_U8_NA;
    bool fst = byte_field(snap, ND_F_ORION_STATE, now, &st);
    bool fer = byte_field(snap, ND_F_ORION_ERROR, now, &er);
    bool err = fer && er != 0 && er != VIC_U8_NA;

    if (err) {
        pill_set(c, "ERROR", UI_TONE_AL);
    } else if (fst && st != VIC_U8_NA) {
        pill_set(c, vic_state_name(st), state_tone(st));
    } else {
        pill_set(c, UI_NODATA, UI_TONE_DIM);
    }

    char b[48];
    num_field(b, sizeof b, snap, ND_F_ORION_IN_V, now, 2, " V");
    card_val(c, 0, b, UI_TONE_TX);
    num_field(b, sizeof b, snap, ND_F_ORION_IN_I, now, 1, " A");
    card_val(c, 1, b, UI_TONE_TX);
    num_field(b, sizeof b, snap, ND_F_ORION_OUT_V, now, 2, " V");
    card_val(c, 2, b, UI_TONE_TX);
    num_field(b, sizeof b, snap, ND_F_ORION_OUT_I, now, 1, " A");
    card_val(c, 3, b, UI_TONE_TX);

    double iv, ia, ov, oa;
    bool fe = ui_get(snap, ND_F_ORION_IN_V, now, &iv) && ui_get(snap, ND_F_ORION_IN_I, now, &ia) &&
              ui_get(snap, ND_F_ORION_OUT_V, now, &ov) && ui_get(snap, ND_F_ORION_OUT_I, now, &oa);
    if (fe && iv * ia > 0.5) {
        snprintf(b, sizeof b, "%.1f %%", 100.0 * (ov * oa) / (iv * ia));
    } else {
        snprintf(b, sizeof b, "%s", UI_NODATA);
    }
    card_val(c, 4, b, UI_TONE_TX);

    if (err) {
        char n[64];
        snprintf(n, sizeof n, "Error %u: %s", (unsigned)er, vic_charger_error_name(er));
        card_note(c, n, UI_TONE_AL);
    } else if (fst && st == VIC_STATE_OFF) {
        double rv = 0.0;
        uint32_t mask = ui_get(snap, ND_F_ORION_OFF_REASON, now, &rv) ? (uint32_t)rv : 0u;
        char rs[96], n[128];
        vic_off_reason_describe(mask, rs, sizeof rs);
        snprintf(n, sizeof n, "Off: %s", rs);
        card_note(c, n, UI_TONE_DIM);
    } else {
        card_note(c, "", UI_TONE_DIM);
    }

    seen_text(b, sizeof b, &ss, now);
    set_text(c->foot, b);
}

static void chg_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    card_t *c = &s.chg;
    vic_slot_status_t ss;
    bool seen = vic_map_get_status(2, &ss, now) && ss.seen;
    card_show_body(c, seen);
    if (!seen) {
        pill_set(c, UI_NODATA, UI_TONE_DIM);
        return;
    }

    uint8_t st = VIC_U8_NA, er = VIC_U8_NA;
    bool fst = byte_field(snap, ND_F_CHG_STATE, now, &st);
    bool fer = byte_field(snap, ND_F_CHG_ERROR, now, &er);
    bool err = fer && er != 0 && er != VIC_U8_NA;

    if (err) {
        pill_set(c, "ERROR", UI_TONE_AL);
    } else if (fst && st != VIC_U8_NA) {
        pill_set(c, vic_state_name(st), state_tone(st));
    } else {
        pill_set(c, UI_NODATA, UI_TONE_DIM);
    }

    char b[48];
    num_field(b, sizeof b, snap, ND_F_CHG_I, now, 1, " A");
    card_val(c, 0, b, UI_TONE_TX);
    num_field(b, sizeof b, snap, ND_F_CHG_V, now, 2, " V");
    card_val(c, 1, b, UI_TONE_TX);
    num_field(b, sizeof b, snap, ND_F_CHG_AC_I, now, 1, " A");
    card_val(c, 2, b, UI_TONE_TX);

    if (err) {
        card_val(c, 3, "ERROR", UI_TONE_AL);
        char n[64];
        snprintf(n, sizeof n, "Error %u: %s", (unsigned)er, vic_charger_error_name(er));
        card_note(c, n, UI_TONE_AL);
    } else if (fer && er == 0) {
        card_val(c, 3, "none", UI_TONE_DIM);
        card_note(c, "", UI_TONE_AL);
    } else {
        card_val(c, 3, UI_NODATA, UI_TONE_DIM);
        card_note(c, "", UI_TONE_AL);
    }

    seen_text(b, sizeof b, &ss, now);
    set_text(c->foot, b);
}

/* ---- Engine card ------------------------------------------------------------------ */
static void svc_dialog_close(void)
{
    if (s.scrim) {
        lv_obj_delete_async(s.scrim);
        s.scrim = NULL;
    }
}

static void svc_done_do(void)
{
    nd_time_ms_t now = nd_now_ms();
    nd_utc_ms_t utc = ui_utc();
    eng_persist_t ep;
    app_lock();
    eng_service_done(&g_app.eng, utc, now);
    ep = eng_get_persist(&g_app.eng);
    app_unlock();
    /* The engine saves only while it runs; the counters must be stored now (app.h). */
    app_cfg_save_engine(&ep);
}

static void svc_ok_cb(lv_event_t *e)
{
    (void)e;
    svc_dialog_close();
    svc_done_do();
}

static void svc_cancel_cb(lv_event_t *e)
{
    (void)e;
    svc_dialog_close();
}

static void svc_open_cb(lv_event_t *e)
{
    (void)e;
    if (s.scrim) {
        return;
    }
    const ui_theme_t *k = ui_theme();

    s.scrim = ui_obj(lv_layer_top());
    lv_obj_set_size(s.scrim, UI_W, UI_H);
    lv_obj_add_flag(s.scrim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s.scrim, k->bg, 0);
    lv_obj_set_style_bg_opa(s.scrim, LV_OPA_80, 0);

    lv_obj_t *box = ui_obj(s.scrim);
    lv_obj_set_size(box, 560, 250);
    lv_obj_center(box);
    lv_obj_add_style(box, ui_st()->panel, 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(box, 20, 0);
    lv_obj_set_style_pad_row(box, 14, 0);

    lv_obj_t *t = ui_label(box, &nd_ui_18, UI_TONE_TX, "Service done?");
    (void)t;
    lv_obj_t *txt = ui_label(box, &nd_ui_14, UI_TONE_DIM,
                             "The service counter starts again from the current engine hours. "
                             "The total engine hours are kept.");
    label_wrap(txt);

    lv_obj_t *row = ui_obj(box);
    lv_obj_set_size(row, LV_PCT(100), 64);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *cancel = ui_obj(row);
    lv_obj_set_size(cancel, 240, 64);
    lv_obj_add_style(cancel, ui_st()->panel2, 0);
    lv_obj_add_flag(cancel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cancel, svc_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(ui_label(cancel, &nd_ui_15, UI_TONE_TX, "Cancel"));

    lv_obj_t *ok = ui_obj(row);
    lv_obj_set_size(ok, 240, 64);
    lv_obj_add_style(ok, ui_st()->panel2, 0);
    lv_obj_add_flag(ok, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ok, svc_ok_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(ui_label(ok, &nd_ui_15, UI_TONE_WARN, "Service done"));
}

static void eng_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    card_t *c = &s.eng;

    double es_v = 0.0, run = 0.0;
    bool fs = ui_get(snap, ND_F_ENGINE_STATE, now, &es_v);
    bool fr = ui_get(snap, ND_F_ENGINE_RUN_S, now, &run);
    int es = fs ? (int)es_v : ND_ENGINE_UNKNOWN;

    char b[48];
    if (es == ND_ENGINE_ON) {
        if (fr) {
            unsigned sec = (unsigned)run;
            snprintf(b, sizeof b, "Running %u:%02u", sec / 3600u, (sec / 60u) % 60u);
        } else {
            snprintf(b, sizeof b, "%s", "Running");
        }
        pill_set(c, b, UI_TONE_OK);
    } else if (es == ND_ENGINE_OFF) {
        pill_set(c, "Off", UI_TONE_DIM);
    } else {
        pill_set(c, "Unknown", UI_TONE_DIM);
    }

    double total_h;
    eng_persist_t ep;
    eng_day_summary_t today;
    bool due;
    app_lock();
    total_h = eng_total_hours(&g_app.eng);
    ep = eng_get_persist(&g_app.eng);
    eng_get_today(&g_app.eng, &today);
    due = eng_service_due(&g_app.eng, ui_utc(), now);
    app_unlock();

    /* Today: engine h:mm, then sail / motor distance in NM. */
    unsigned tsec = (unsigned)(today.engine_s < 0.0 ? 0.0 : today.engine_s);
    snprintf(b, sizeof b, "%u:%02u", tsec / 3600u, (tsec / 60u) % 60u);
    card_val(c, 0, b, UI_TONE_TX);
    snprintf(b, sizeof b, "%.1f / %.1f NM", today.sail_nm, today.motor_nm);
    card_val(c, 3, b, UI_TONE_TX);

    snprintf(b, sizeof b, "%.1f h", total_h);
    card_val(c, 1, b, UI_TONE_TX);

    /* Service reminder: hours from the settings (0 = off), counted from the last service. */
    double svc_h = set_get_f(SET_ENG_SVC_HOURS);
    int32_t svc_m = set_get_i(SET_ENG_SVC_MONTHS);
    if (svc_h <= 0.0) {
        card_val(c, 2, svc_m > 0 ? "by months" : "off", UI_TONE_DIM);
    } else if (due) {
        card_val(c, 2, "due now", UI_TONE_AL);
    } else {
        double rem = svc_h - (ep.total_s - ep.last_service_total_s) / 3600.0;
        snprintf(b, sizeof b, "in %.0f h", rem);
        card_val(c, 2, b, rem < SVC_WARN_H ? UI_TONE_WARN : UI_TONE_TX);
    }

    card_show_body(c, true);
    card_note(c, "", UI_TONE_AL);
    set_text(c->foot, "detected from: Orion XS charging");
}

/* ---- Page callbacks -------------------------------------------------------------- */
static void energy_create(lv_obj_t *parent)
{
    const ui_theme_t *k = ui_theme();
    s.day_key = -1;
    s.have_last = false;

    lv_obj_t *g = ui_obj(parent);
    lv_obj_set_size(g, LV_PCT(100), LV_PCT(100));
    static const int32_t col[] = { LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    static const int32_t row[] = { 150, LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    lv_obj_set_layout(g, LV_LAYOUT_GRID);
    lv_obj_set_grid_dsc_array(g, col, row);
    lv_obj_set_style_pad_row(g, 10, 0);

    /* ---- Summary panel ---- */
    lv_obj_t *sum = ui_obj(g);
    lv_obj_set_grid_cell(sum, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 0, 1);
    lv_obj_add_style(sum, ui_st()->panel, 0);
    lv_obj_set_flex_flow(sum, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sum, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(sum, 12, 0);
    lv_obj_set_style_pad_column(sum, 16, 0);

    reading_create(sum, "House LiFePO4", &s.v, "V");
    reading_create(sum, "Current", &s.i, "A");
    reading_create(sum, "Power", &s.w, "W");
    reading_create(sum, "SOC", &s.soc, "%");
    reading_create(sum, "Starter batt", &s.starter, "V");

    lv_obj_t *blk = ui_obj(sum);
    lv_obj_set_size(blk, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(blk, 4);
    lv_obj_set_flex_flow(blk, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(blk, 4, 0);
    lv_obj_t *ct = ui_label(blk, &nd_ui_12, UI_TONE_DIM, "Charging from");
    lv_obj_add_style(ct, ui_st()->lbl, 0);
    s.from_val = ui_label(blk, &nd_ui_14, UI_TONE_DIM, "\xE2\x80\x94");
    s.soc_bar = lv_bar_create(blk);
    lv_obj_set_size(s.soc_bar, LV_PCT(100), 16);
    lv_bar_set_range(s.soc_bar, 0, 100);
    /* No default theme: without these the bar is transparent. */
    lv_obj_set_style_bg_opa(s.soc_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(s.soc_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s.soc_bar, 4, 0);
    lv_obj_set_style_radius(s.soc_bar, 4, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s.soc_bar, k->panel2, 0);
    lv_obj_set_style_bg_color(s.soc_bar, k->ok, LV_PART_INDICATOR);
    s.today = ui_label(blk, &nd_ui_14, UI_TONE_DIM, "");

    /* ---- Cards: three columns plus the engine (4th column, wider) ---- */
    lv_obj_t *cards = ui_obj(g);
    lv_obj_set_grid_cell(cards, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 1, 1);
    static const int32_t ccol[] = { LV_GRID_FR(4), LV_GRID_FR(4), LV_GRID_FR(4), LV_GRID_FR(5), LV_GRID_TEMPLATE_LAST };
    static const int32_t crow[] = { LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    lv_obj_set_layout(cards, LV_LAYOUT_GRID);
    lv_obj_set_grid_dsc_array(cards, ccol, crow);
    lv_obj_set_style_pad_column(cards, 10, 0);

    static const char *const k_bmv[5] = { "Voltage", "Current", "Consumed", "Starter batt", "Alarm" };
    static const char *const k_orion[5] = { "Input V", "Input A", "Output V", "Output A", "Efficiency" };
    static const char *const k_chg[4] = { "Output", "Battery", "AC", "Error" };
    static const char *const k_eng[4] = { "Today", "Total", "Service", "Today sail / motor" };

    card_create(&s.bmv, cards, "BMV-712", k_bmv, 5, false);
    lv_obj_set_grid_cell(s.bmv.card, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 0, 1);

    card_create(&s.orion, cards, "Orion XS \xC2\xB7 alternator", k_orion, 5, false);
    lv_obj_set_grid_cell(s.orion.card, LV_GRID_ALIGN_STRETCH, 1, 1, LV_GRID_ALIGN_STRETCH, 0, 1);

    card_create(&s.chg, cards, "IP22 \xC2\xB7 shore", k_chg, 4, false);
    lv_obj_set_grid_cell(s.chg.card, LV_GRID_ALIGN_STRETCH, 2, 1, LV_GRID_ALIGN_STRETCH, 0, 1);

    card_create(&s.eng, cards, "Engine", k_eng, 4, true);
    lv_obj_set_grid_cell(s.eng.card, LV_GRID_ALIGN_STRETCH, 3, 1, LV_GRID_ALIGN_STRETCH, 0, 1);
    lv_obj_add_event_cb(s.eng.extra, svc_open_cb, LV_EVENT_CLICKED, NULL);
}

static void energy_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    integrate_ah(snap, now);
    summary_update(snap, now);
    bmv_update(snap, now);
    orion_update(snap, now);
    chg_update(snap, now);
    eng_update(snap, now);
}

static void energy_on_hide(void)
{
    svc_dialog_close();
}

static void energy_on_theme(void)
{
    const ui_theme_t *k = ui_theme();
    lv_obj_set_style_bg_color(s.soc_bar, k->panel2, 0);
    lv_obj_set_style_bg_color(s.soc_bar, k->ok, LV_PART_INDICATOR);
}

const ui_page_t ui_page_energy = {
    .name       = "Energy",
    .create     = energy_create,
    .update     = energy_update,
    .on_hide    = energy_on_hide,
    .on_theme   = energy_on_theme,
    .update_ms  = 1000,
    .eager      = true,
    .bg_update  = true,
};
