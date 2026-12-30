/* Settings page (T37a, SPEC 11.2 item 7, mockup pSettings()).
 *
 * Left: section list, 240 px wide, 52 px rows. Right: the selected section (created the first
 * time it is shown). Boat, Alarms, Data sources, Display & units, Logging, Advanced and About
 * are built here from item tables: labels are written here, descriptions come from set_def().
 * NMEA 2000 bus, Victron devices and DR calibration are T37b sections in their own files, linked
 * by name (ui_settings.h). Weak placeholders below keep the page linking until those exist.
 *
 * Display <-> SI (SI is what set_* stores): m -> m or ft (depth settings) and NM or km (distance
 * settings); m/s -> kn, m/s or km/h; rad -> deg; rad/s -> deg/min; fraction -> %; s -> s or min
 * (min when the setting's max is above 600 s); h as is; V as is. Steps are in display units
 * (0.1 m, 0.05 NM, 1 deg, 1 %, 0.1 V, 1 min, ...). See get_disp().
 *
 * Every change: set_put_*(), then app_cfg_reload(now). That call also sets the backlight for the
 * current theme (boost-aware), so brightness needs no extra call here.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "app_cfg.h"
#include "app_ota.h"
#include "app_weather.h"
#include "app_update.h"
#include "ui_ruuvi.h"
#include "ui_settings.h"

#define PICK_MAX    12
#define PICK_TZ     (-1)
#define ELLIPSIS    "\xE2\x80\xA6"
#define MIDDOT      "\xC2\xB7"
#define DEG_SIGN    "\xC2\xB0"
#define SUP2        "\xC2\xB2"
#define SAFETY_TEXT "The display is an aid. It never replaces the chartplotter, paper chart, lookout or a watchkeeper's judgement."

enum {
    SEC_BOAT, SEC_ALARMS, SEC_SOURCES, SEC_N2K, SEC_VICTRON, SEC_RUUVI, SEC_WIFI, SEC_DISPLAY, SEC_DR, SEC_LOGGING,
    SEC_ADVANCED, SEC_ABOUT, SEC_COUNT
};

static const char *TAG = "ui_settings";

static const char *const SEC_NAME[SEC_COUNT] = {
    "Boat", "Alarms", "Data sources", "NMEA 2000 bus", "Victron devices", "RuuviTags", "Wi-Fi & weather",
    "Display & units", "DR calibration", "Logging", "Advanced", "About",
};

/* ---- Weak placeholders for the T37b sections ---------------------------------------- */
static void ph_create(lv_obj_t *parent)
{
    lv_obj_t *l = ui_label(parent, &nd_ui_18, UI_TONE_DIM, "Coming in T37b");
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 12, 12);
}

__attribute__((weak)) const ui_set_section_t ui_set_sec_n2k = {
    .name = "NMEA 2000 bus", .create = ph_create, .update = NULL, .on_hide = NULL,
};
__attribute__((weak)) const ui_set_section_t ui_set_sec_victron = {
    .name = "Victron devices", .create = ph_create, .update = NULL, .on_hide = NULL,
};
__attribute__((weak)) const ui_set_section_t ui_set_sec_drcal = {
    .name = "DR calibration", .create = ph_create, .update = NULL, .on_hide = NULL,
};

static const ui_set_section_t *const s_ext[SEC_COUNT] = {
    [SEC_N2K] = &ui_set_sec_n2k,
    [SEC_VICTRON] = &ui_set_sec_victron,
    [SEC_DR] = &ui_set_sec_drcal,
    [SEC_RUUVI] = &ui_set_sec_ruuvi,
};

/* ---- Item tables --------------------------------------------------------------------- */
/* id >= 0: a setting row. Negative ids are pseudo rows. */
#define IT_GROUP (-1)   /* small caps heading, label = text */
#define IT_NOTE  (-2)   /* dim paragraph, label = text */
#define IT_WARN  (-3)   /* warn paragraph, shown while the draft is 0 */
#define IT_WIFI_NET  (-4)   /* Wi-Fi & weather: router network + password row (custom) */
#define IT_WIFI_LAST (-5)   /* Wi-Fi & weather: last fetch row (custom) */

typedef struct {
    int         id;
    const char *label;
} item_t;

static const char *s_desc_ovr;   /* set by items_build around row_build */

static const item_t IT_BOAT[] = {
    { IT_WARN,  "Set the draft: the shallow-water alarm needs it" },
    { IT_GROUP, "Depth" },
    { SET_BOAT_DRAFT,       "Draft" },
    { SET_BOAT_XDCR_DEPTH,  "Transducer depth" },
    { SET_BOAT_KEEL_OFFSET, "Keel offset" },
    { SET_DEPTH_REF,        "Depth shown" },
    { IT_GROUP, "Compass deviation" },
    { SET_BOAT_DEV_ENABLE,  "Apply deviation table" },
    { SET_BOAT_DEV0, "Deviation at 000" },
    { SET_BOAT_DEV1, "Deviation at 045" },
    { SET_BOAT_DEV2, "Deviation at 090" },
    { SET_BOAT_DEV3, "Deviation at 135" },
    { SET_BOAT_DEV4, "Deviation at 180" },
    { SET_BOAT_DEV5, "Deviation at 225" },
    { SET_BOAT_DEV6, "Deviation at 270" },
    { SET_BOAT_DEV7, "Deviation at 315" },
    { IT_GROUP, "Heading, wind and drift" },
    { SET_BOAT_LEEWAY_K,    "Leeway K" },
    { SET_BOAT_HDG_GNSS,    "Heading is GNSS-based" },
    { SET_BOAT_TW_SOURCE,   "True wind source" },
    { SET_BOAT_EP_CURRENT,  "EP uses current" },
    { SET_BOAT_WIND_HEEL,   "Heel correction of AWA" },
    { IT_GROUP, "Engine" },
    { SET_ENG_SVC_HOURS,    "Service interval, hours" },
    { SET_ENG_SVC_MONTHS,   "Service interval, months" },
    { SET_ENG_HOUR_OFFSET,  "Hour-meter offset" },
};

static const item_t IT_ALARMS[] = {
    { IT_GROUP, "AIS" },
    { SET_AIS_ENABLE,      "AIS alarms on" },
    { SET_AIS_DNG_CPA,     "Danger: CPA" },
    { SET_AIS_DNG_TCPA,    "Danger: TCPA" },
    { SET_AIS_WRN_CPA,     "Warning: CPA" },
    { SET_AIS_WRN_TCPA,    "Warning: TCPA" },
    { SET_AIS_PRX_RANGE,   "Proximity range" },
    { SET_AIS_HARBOUR_S,   "Harbour mode time" },
    { IT_GROUP, "Depth" },
    { SET_ALM_DEPTH_EN,    "Shallow water alarm" },
    { SET_DEPTH_SHALLOW,   "Shallow below keel" },
    { SET_ALM_DEEP_EN,     "Deep water alarm" },
    { SET_DEPTH_DEEP,      "Deep alarm depth" },
    { IT_GROUP, "House batteries and starter" },
    { SET_ALM_SOC_EN,      "House SOC low alarm" },
    { SET_BAT_SOC_LOW,     "House SOC low limit" },
    { SET_ALM_VLOW_EN,     "House voltage low alarm" },
    { SET_BAT_V_LOW,       "House voltage low limit" },
    { SET_ALM_VHIGH_EN,    "House voltage high alarm" },
    { SET_BAT_V_HIGH,      "House voltage high limit" },
    { SET_ALM_STARTER_EN,  "Starter battery low alarm" },
    { SET_STARTER_V_LOW,   "Starter voltage low limit" },
    { IT_GROUP, "Air pressure and RuuviTags" },
    { SET_ALM_RUU_PRESS_EN, "Pressure falling" },
    { SET_ALM_RUU_PRESS_PA, "Pressure falling limit" },
    { SET_ALM_RUU_SB_EN,    "RuuviTag silent or battery low" },
    { IT_GROUP, "Other" },
    { SET_ALM_GNSS_REJ_EN,  "GNSS rejected / lost" },
    { SET_ALM_GNSS_SUSP_EN, "GNSS suspect" },
    { SET_ALM_VICERR_EN,    "Victron device error" },
    { SET_ALM_N2K_EN,       "N2K bus silent" },
    { SET_ALM_DATA_EN,      "Data missing" },
    { SET_ALM_SERVICE_EN,   "Engine service due" },
};

static const item_t IT_SOURCES[] = {
    { IT_NOTE, "Read only here. Pinning a source is done from Settings, NMEA 2000 bus." },
    { SET_SRC_GNSS,    "GNSS position" },
    { SET_SRC_HEADING, "Heading and attitude" },
    { SET_SRC_STW,     "Speed through water" },
    { SET_SRC_DEPTH,   "Depth" },
    { SET_SRC_WIND,    "Apparent wind" },
};

static const item_t IT_DISPLAY[] = {
    { IT_GROUP, "Theme and backlight" },
    { SET_DISP_THEME,   "Theme" },
    { SET_BRIGHT_DAY,   "Backlight, Day" },
    { SET_BRIGHT_DUSK,  "Backlight, Dusk" },
    { SET_BRIGHT_NIGHT, "Backlight, Night" },
    { IT_GROUP, "Units" },
    { SET_UNIT_SPEED,      "Boat speed" },
    { SET_UNIT_WIND,       "Wind speed" },
    { SET_UNIT_DIST,       "Distance" },
    { SET_UNIT_DEPTH,      "Depth" },
    { SET_UNIT_TEMP,       "Temperature" },
    { SET_HDG_REF_DISPLAY, "Heading shown" },
    { SET_COORD_FORMAT,    "Coordinates" },
    { IT_GROUP, "Time" },
    { SET_TZ_NAME,         "Time zone" },
};

/* Mockup v0.7 "Wi-Fi & weather": the descriptions are the mockup's (replace the settings' short ones). */
static const item_t IT_WIFI[] = {
    { IT_WIFI_NET,          "Router network" },
    { SET_WX_ENABLE,        "Weather from FMI" },
    { SET_WX_INTERVAL_MIN,  "Fetch weather every" },
    { SET_WX_RANGE_DAYS,    "Forecast range" },
    { SET_WX_RADIUS_NM,     "Observation stations within" },
    { SET_WX_HIST_DAYS,     "Keep weather on SD card" },
    { IT_WIFI_LAST,         "Last fetch" },
};

static const struct { int id; const char *desc; } DESC_OVR[] = {
    { SET_ALM_RUU_PRESS_EN, "From the RuuviTag barometer" },
    { SET_ALM_RUU_PRESS_PA, "Fall within 3 hours that raises the alarm" },
    { SET_ALM_RUU_SB_EN, "A tag not heard for 15 min, or with a weak battery" },
    { IT_WIFI_NET, "Joined only for a few seconds per fetch. Password stored on the display, never shown again" },
    { SET_WX_ENABLE, "Point forecast, wave forecast, sea warnings and station observations for the current "
                     "position (EP while GNSS is rejected)" },
    { SET_WX_INTERVAL_MIN, "Also once at start-up and on \"Update now\". Observations are only as fresh as the "
                           "last fetch" },
    { SET_WX_RANGE_DAYS, "FMI's model reaches about 2.5 days ahead; anything later is shown as \"beyond "
                         "forecast\"" },
    { SET_WX_RADIUS_NM, "FMI coastal and lighthouse stations, nearest first" },
    { SET_WX_HIST_DAYS, "Every fetch is saved per day next to the logs (download from the maintenance page)" },
    { SET_DEPTH_REF, "On the Dash depth tile (its label says keel or surface). The shallow-water alarm always "
                     "uses depth below keel" },
};

static const char *desc_ovr(int id)
{
    for (size_t i = 0; i < sizeof DESC_OVR / sizeof DESC_OVR[0]; i++) {
        if (DESC_OVR[i].id == id) {
            return DESC_OVR[i].desc;
        }
    }
    return NULL;
}

static const item_t IT_LOGGING[] = {
    { IT_NOTE, "Raw N2K recording is started from Settings > NMEA 2000 bus > Record to SD (stops at 500 MB)." },
    { SET_LOG_FREE_MIN,   "Keep free space above" },
    { SET_LOG_BATCH_S,    "Write batch" },
    { SET_LOG_FSYNC_S,    "Flush to card (fsync)" },
};

/* Settings listed by the tables above (Advanced shows every other one). */
static const item_t *const ALL_TABLES[] = { IT_BOAT, IT_ALARMS, IT_SOURCES, IT_DISPLAY, IT_LOGGING, IT_WIFI };
static const int ALL_COUNTS[] = {
    (int)(sizeof IT_BOAT / sizeof IT_BOAT[0]),
    (int)(sizeof IT_ALARMS / sizeof IT_ALARMS[0]),
    (int)(sizeof IT_SOURCES / sizeof IT_SOURCES[0]),
    (int)(sizeof IT_DISPLAY / sizeof IT_DISPLAY[0]),
    (int)(sizeof IT_LOGGING / sizeof IT_LOGGING[0]),
    (int)(sizeof IT_WIFI / sizeof IT_WIFI[0]),
};

/* ---- Enum labels and time zones --------------------------------------------------------- */
static const char *const OPT_DEPTH_REF[] = { "Below keel", "Below surface" };
static const char *const OPT_TW[]        = { "Own", "Orca" };
static const char *const OPT_THEME[]     = { "Day", "Dusk", "Night" };
static const char *const OPT_SPEED[]     = { "kn", "m/s", "km/h" };
static const char *const OPT_DIST[]      = { "NM", "km" };
static const char *const OPT_DEPTH_U[]   = { "m", "ft" };
static const char *const OPT_TEMP[]      = { "Celsius", "Fahrenheit" };
static const char *const OPT_HDG[]       = { "Magnetic", "True" };
static const char *const OPT_COORD[]     = { "DD MM.mmm", "DD.ddddd", "DD MM SS.s" };
static const char *const OPT_N2K[]       = { "Listen-only", "Address claim" };

static const char *const *enum_opts(int id, int *n)
{
    const char *const *o = NULL;
    int c = 0;
    switch (id) {
    case SET_DEPTH_REF:       o = OPT_DEPTH_REF; c = 2; break;
    case SET_BOAT_TW_SOURCE:  o = OPT_TW; c = 2; break;
    case SET_DISP_THEME:      o = OPT_THEME; c = 3; break;
    case SET_UNIT_SPEED:      o = OPT_SPEED; c = 3; break;
    case SET_UNIT_WIND:       o = OPT_SPEED; c = 3; break;
    case SET_UNIT_DIST:       o = OPT_DIST; c = 2; break;
    case SET_UNIT_DEPTH:      o = OPT_DEPTH_U; c = 2; break;
    case SET_UNIT_TEMP:       o = OPT_TEMP; c = 2; break;
    case SET_HDG_REF_DISPLAY: o = OPT_HDG; c = 2; break;
    case SET_COORD_FORMAT:    o = OPT_COORD; c = 3; break;
    case SET_N2K_MODE:        o = OPT_N2K; c = 2; break;
    default: break;
    }
    *n = c;
    return o;
}

/* Common zones. The first one is the default (Europe/Helsinki). */
static const char *const TZ_NAMES[] = {
    "Europe/Helsinki", "Europe/Stockholm", "Europe/Berlin", "Europe/London", "UTC",
    "America/New_York", "America/Los_Angeles", "Australia/Sydney", "Pacific/Auckland", "Asia/Tokyo",
};
static const char *const TZ_POSIX[] = {
    "EET-2EEST,M3.5.0/3,M10.5.0/4", "CET-1CEST,M3.5.0,M10.5.0/3", "CET-1CEST,M3.5.0,M10.5.0/3",
    "GMT0BST,M3.5.0/1,M10.5.0", "UTC0", "EST5EDT,M3.5.0,M11.1.0", "PST8PDT,M3.5.0,M11.1.0",
    "AEST-10AEDT,M10.1.0,M4.1.0/3", "NZST-12NZDT,M9.5.0,M4.1.0/3", "JST-9",
};
#define TZ_N ((int)(sizeof TZ_NAMES / sizeof TZ_NAMES[0]))

/* ---- Unit conversion ---------------------------------------------------------------------- */
typedef struct {
    const char *unit;   /* text shown after the number */
    double      scale;  /* display = SI * scale (all conversions here are linear) */
    double      step;   /* +/- step in display units */
    int         dec;    /* decimals shown */
} disp_t;

static bool is_depth(int id)
{
    switch (id) {
    case SET_BOAT_DRAFT: case SET_BOAT_XDCR_DEPTH: case SET_BOAT_KEEL_OFFSET:
    case SET_DEPTH_SHALLOW: case SET_DEPTH_HYST: case SET_DEPTH_DEEP:
        return true;
    default:
        return false;
    }
}

static bool is_dist(int id)
{
    switch (id) {
    case SET_AIS_DNG_CPA: case SET_AIS_WRN_CPA: case SET_AIS_ACK_CPA: case SET_AIS_PRX_RANGE:
    case SET_AIS_POSQ_JUMP: case SET_G3_REJ_M: case SET_G9_REJ_M: case SET_EP_R_FIX_MANUAL:
        return true;
    default:
        return false;
    }
}

/* Steps that differ from the unit default (display units). */
static const struct { int id; double step; } STEP_OVR[] = {
    { SET_BRIGHT_DAY, 5.0 },  { SET_BRIGHT_DUSK, 5.0 },
    { SET_AIS_HARBOUR_S, 5.0 }, { SET_DRLEG_S, 5.0 },
    { SET_LOG_FSYNC_S, 10.0 },
    { SET_ENG_SVC_HOURS, 10.0 },
    { SET_WX_INTERVAL_MIN, 10.0 }, { SET_WX_RADIUS_NM, 5.0 }, { SET_WX_HIST_DAYS, 10.0 },
};

static int decs_of(double step)
{
    int d = 0;
    double s = step;
    while (d < 4 && fabs(s - round(s)) > 1e-9) {
        s *= 10.0;
        d++;
    }
    return d;
}

/* Round up to 1, 2 or 5 times a power of ten. */
static double nice_step(double raw)
{
    if (raw <= 0.0) {
        return 1.0;
    }
    double p = pow(10.0, floor(log10(raw)));
    double m = raw / p;
    double f = m <= 1.0 ? 1.0 : m <= 2.0 ? 2.0 : m <= 5.0 ? 5.0 : 10.0;
    return f * p;
}

static void get_disp(int id, const set_def_t *d, disp_t *o)
{
    const ui_units_t *u = ui_units();
    const char *ut = d->unit;
    o->unit = ut;
    o->scale = 1.0;
    o->step = 0.0;

    if (strcmp(ut, "m") == 0) {
        if (is_depth(id)) {
            if (u->depth == SET_DEPTH_FT) { o->unit = "ft"; o->scale = 3.280839895; o->step = 0.5; }
            else                          { o->unit = "m";  o->scale = 1.0;         o->step = 0.1; }
        } else if (is_dist(id)) {
            if (u->dist == SET_DIST_KM) { o->unit = "km"; o->scale = 0.001;           o->step = 0.1;  }
            else                        { o->unit = "NM"; o->scale = 1.0 / SET_NM;    o->step = 0.05; }
        }
    } else if (strcmp(ut, "m/s") == 0) {
        switch (u->speed) {
        case SET_SPEED_MS:  o->unit = "m/s"; o->scale = 1.0; o->step = 0.1; break;
        case SET_SPEED_KMH: o->unit = "km/h"; o->scale = 3.6; o->step = 0.5; break;
        default:            o->unit = "kn"; o->scale = ND_MS_TO_KN; o->step = 0.1; break;
        }
    } else if (strcmp(ut, "s") == 0) {
        if (d->max >= 1e9) {
            o->unit = "";                                        /* UTC seconds: raw */
        } else if (d->max > 600.0) {
            o->unit = "min"; o->scale = 1.0 / 60.0; o->step = 1.0;
        } else {
            o->unit = "s"; o->step = 1.0;
        }
    } else if (strcmp(ut, "h") == 0) {
        o->unit = "h"; o->step = 1.0;
    } else if (strcmp(ut, "rad") == 0) {
        o->unit = DEG_SIGN; o->scale = 1.0 / SET_DEG; o->step = 1.0;
    } else if (strcmp(ut, "rad/s") == 0) {
        o->unit = DEG_SIGN "/min"; o->scale = 60.0 / SET_DEG; o->step = 1.0;
    } else if (strcmp(ut, "frac") == 0) {
        o->unit = "%"; o->scale = 100.0; o->step = 1.0;
    } else if (strcmp(ut, "Pa") == 0) {
        o->unit = "hPa"; o->scale = 0.01; o->step = 0.5;
    } else if (strcmp(ut, "V") == 0) {
        o->unit = "V"; o->step = 0.1;
    } else if (strcmp(ut, "dB") == 0 || strcmp(ut, "dBHz") == 0) {
        o->step = 0.5;
    } else if (strcmp(ut, "kn^2") == 0) {
        o->unit = "kn" SUP2; o->step = 0.1;
    } else if (strcmp(ut, "field") == 0) {
        o->unit = "";
    }

    if (o->step == 0.0) {                                        /* unit without a step: from the range */
        o->step = (d->type == SET_T_FLOAT) ? nice_step((d->max - d->min) / 50.0) : 1.0;
    }
    for (size_t i = 0; i < sizeof STEP_OVR / sizeof STEP_OVR[0]; i++) {
        if (STEP_OVR[i].id == id) {
            o->step = STEP_OVR[i].step;
        }
    }
    if (o->step < 1.0 && d->type != SET_T_FLOAT) {
        o->step = 1.0;
    }
    o->dec = (d->type == SET_T_FLOAT) ? decs_of(o->step) : 0;
}

/* ---- Row widgets ------------------------------------------------------------------------- */
typedef enum { RK_BOOL, RK_NUM, RK_ENUM, RK_TZ, RK_RO } rk_t;

typedef struct {
    int         id;
    const char *label;     /* also the picker title */
    rk_t        kind;
    lv_obj_t   *box;
    lv_obj_t   *val;       /* NUM value, or RO text */
    lv_obj_t   *unit;      /* NUM unit */
    lv_obj_t   *minus, *plus;
    lv_obj_t   *ctl;       /* BOOL toggle, ENUM / TZ picker button */
    lv_obj_t   *ctl_lbl;   /* text of ctl */
} row_t;

typedef struct {
    lv_obj_t *root;
    bool      built;
    row_t    *rows;
    int       nrows;
} sec_t;

/* Only the current section exists as widgets: leaving it deletes its container (see leave_section). */
static sec_t s_sec[SEC_COUNT];
static int   s_cur = -1;         /* section whose container exists, -1 = none */
static int   s_want = SEC_BOAT;  /* section to show when the page is (re)shown */
static lv_obj_t *s_right;        /* right-hand panel: parent of every section container */

#define ADV_PAGE 30              /* Advanced rows per page */
static int     s_adv_page, s_adv_n;
static int16_t s_adv_ids[SET_COUNT];
static lv_obj_t *s_adv_box, *s_adv_pg, *s_adv_prev, *s_adv_next;

typedef struct { lv_obj_t *row, *bar, *lbl; } lst_t;
static lst_t s_lst[SEC_COUNT];
static lv_obj_t *s_draft_warn;

static lv_obj_t *s_about_fw, *s_about_idf, *s_about_built, *s_about_ram, *s_about_psram, *s_about_up;
static lv_obj_t *s_about_slot, *s_about_other, *s_about_msg;
static double s_sog_ms = NAN;   /* BEST_SOG of the last update(), NAN = no fresh value */

/* Overlays (page-level, drawn over the sections). */
static struct {
    lv_obj_t *root, *title, *item[PICK_MAX], *lbl[PICK_MAX];
    int target;      /* set id, or PICK_TZ */
    int n;
} s_pick;

static struct {
    lv_obj_t *root, *msg, *ok_lbl;
    int mode;        /* 0 = reset all settings, 1 = restart into firmware update mode (O3) */
} s_conf;

/* Shared styles, theme-following (colours refreshed by styles_refresh()). */
static lv_style_t s_sep;   /* row separator: 1 px line at the bottom */
static lv_style_t s_bar;   /* accent bar of the selected list row */
static bool       s_styles_ready;

static void styles_refresh(void)
{
    const ui_theme_t *k = ui_theme();
    if (!s_styles_ready) {
        lv_style_init(&s_sep);
        lv_style_set_border_width(&s_sep, 1);
        lv_style_set_border_side(&s_sep, LV_BORDER_SIDE_BOTTOM);
        lv_style_init(&s_bar);
        lv_style_set_bg_opa(&s_bar, LV_OPA_COVER);
        lv_style_set_radius(&s_bar, 2);
        s_styles_ready = true;
    }
    lv_style_set_border_color(&s_sep, k->line);
    lv_style_set_bg_color(&s_bar, k->acc);
    lv_obj_report_style_change(&s_sep);
    lv_obj_report_style_change(&s_bar);
}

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

static void set_font(lv_obj_t *o, const lv_font_t *f)
{
    if (lv_obj_get_style_text_font(o, LV_PART_MAIN) != f) {
        lv_obj_set_style_text_font(o, f, 0);
    }
}

static nd_time_ms_t now_ms(void)
{
    return (nd_time_ms_t)(esp_timer_get_time() / 1000);
}

static lv_obj_t *mk_btn(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, const char *txt,
                        const lv_font_t *f, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = ui_obj(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_add_style(b, ui_st()->panel2, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(b, ud);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = ui_label(b, f, UI_TONE_TX, txt);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);   /* one line, never wrapped per character */
    lv_obj_center(l);
    return b;
}

/* Read-only text of a row: pinned sources, UTC of the last service. */
static void ro_text(int id, char *buf, size_t n)
{
    if (id == SET_SRC_GNSS || id == SET_SRC_HEADING || id == SET_SRC_STW ||
        id == SET_SRC_DEPTH || id == SET_SRC_WIND) {
        uint8_t b[8];
        bool any = false;
        if (set_get_blob((set_id_t)id, b, sizeof b) == ND_OK) {
            for (size_t i = 0; i < sizeof b; i++) {
                any = any || b[i] != 0;
            }
        }
        if (!any) {
            snprintf(buf, n, "Automatic");
        } else {
            snprintf(buf, n, "Pinned %02X%02X%02X%02X%02X%02X%02X%02X", b[0], b[1], b[2], b[3],
                     b[4], b[5], b[6], b[7]);
        }
    } else if (id == SET_ENG_SVC_LAST_UTC) {
        double v = set_get_f((set_id_t)id);
        if (v <= 0.0) {
            snprintf(buf, n, "Never");
        } else {
            time_t t = (time_t)v;
            struct tm tm;
            gmtime_r(&t, &tm);
            strftime(buf, n, "%Y-%m-%d %H:%M UTC", &tm);
        }
    } else {
        snprintf(buf, n, "%.1f", set_get_f((set_id_t)id));
    }
}

static rk_t kind_of(int id, const set_def_t *d)
{
    if (id == SET_TZ_NAME) {
        return RK_TZ;
    }
    switch (d->type) {
    case SET_T_BOOL:  return RK_BOOL;
    case SET_T_INT:
    case SET_T_FLOAT: return RK_NUM;
    case SET_T_ENUM:  return RK_ENUM;
    default:          return RK_RO;
    }
}

static void row_refresh(row_t *r)
{
    const set_def_t *d = set_def((set_id_t)r->id);
    char buf[48];
    if (!d) {
        return;
    }
    switch (r->kind) {
    case RK_BOOL: {
        bool on = set_get_b((set_id_t)r->id);
        set_text(r->ctl_lbl, on ? "On" : "Off");
        ui_set_tone(r->ctl_lbl, on ? UI_TONE_ACC : UI_TONE_DIM);
        break;
    }
    case RK_NUM: {
        disp_t dp;
        get_disp(r->id, d, &dp);
        double si = (d->type == SET_T_FLOAT) ? set_get_f((set_id_t)r->id) : (double)set_get_i((set_id_t)r->id);
        if (r->id == SET_WX_RANGE_DAYS) {   /* 3 = the model's limit of about 2.5 days (66 h) */
            set_font(r->val, &nd_ui_18);
            set_text(r->val, "");
            set_font(r->unit, &nd_ui_18);
            if (lv_obj_get_style_width(r->unit, LV_PART_MAIN) != 130) {   /* fixed box: a CLIP label kept its first width */
                lv_obj_set_width(r->unit, 130);
                lv_obj_set_style_text_align(r->unit, LV_TEXT_ALIGN_RIGHT, 0);
            }
            set_text(r->unit, si >= 3.0 ? "~2.5 days" : si >= 2.0 ? "2 days" : "1 day");
        } else if (r->id == SET_AIS_HARBOUR_S && si == 0.0) {
            set_font(r->val, &nd_ui_18);
            set_text(r->val, "No timer");
            set_text(r->unit, "");
        } else {
            set_font(r->val, &nd_num_24);
            snprintf(buf, sizeof buf, "%.*f", dp.dec, si * dp.scale);
            set_text(r->val, buf);
            set_text(r->unit, dp.unit);
        }
        ui_set_tone(lv_obj_get_child(r->minus, 0), si <= d->min + 1e-9 ? UI_TONE_DIM : UI_TONE_TX);
        ui_set_tone(lv_obj_get_child(r->plus, 0), si >= d->max - 1e-9 ? UI_TONE_DIM : UI_TONE_TX);
        break;
    }
    case RK_ENUM: {
        int n = 0;
        const char *const *o = enum_opts(r->id, &n);
        int v = set_get_i((set_id_t)r->id);
        if (o && v >= 0 && v < n) {
            set_text(r->ctl_lbl, o[v]);
        } else {
            snprintf(buf, sizeof buf, "%d", v);
            set_text(r->ctl_lbl, buf);
        }
        break;
    }
    case RK_TZ:
        if (set_get_str(SET_TZ_NAME, buf, sizeof buf) == ND_OK) {
            set_text(r->ctl_lbl, buf);
        }
        break;
    case RK_RO:
        ro_text(r->id, buf, sizeof buf);
        set_text(r->val, buf);
        break;
    }
}

static void row_step(row_t *r, int dir)
{
    const set_def_t *d = set_def((set_id_t)r->id);
    disp_t dp;
    if (!d) {
        return;
    }
    get_disp(r->id, d, &dp);
    if (d->type == SET_T_FLOAT) {
        double cur = set_get_f((set_id_t)r->id);
        double n = round(cur * dp.scale / dp.step) + dir;
        double si = (n * dp.step) / dp.scale;
        if (si < d->min) si = d->min;
        if (si > d->max) si = d->max;
        if (fabs(si - cur) < 1e-12) {
            return;
        }
        set_put_f((set_id_t)r->id, si);
    } else {
        int32_t cur = set_get_i((set_id_t)r->id);
        double n = (double)cur + dir * dp.step;
        if (n < d->min) n = d->min;
        if (n > d->max) n = d->max;
        if ((int32_t)n == cur) {
            return;
        }
        set_put_i((set_id_t)r->id, (int32_t)n);
    }
}

/* Forward declarations for the change path. */
static void own_refresh(void);

/* Every change: settings are written, then the running components are reloaded. */
static void changed(int id)
{
    app_cfg_reload(now_ms());
    (void)id;
    own_refresh();
}

static void minus_cb(lv_event_t *e)
{
    row_t *r = lv_obj_get_user_data(lv_event_get_current_target(e));
    row_step(r, -1);
    changed(r->id);
}

static void plus_cb(lv_event_t *e)
{
    row_t *r = lv_obj_get_user_data(lv_event_get_current_target(e));
    row_step(r, +1);
    changed(r->id);
}

static void toggle_cb(lv_event_t *e)
{
    row_t *r = lv_obj_get_user_data(lv_event_get_current_target(e));
    set_put_b((set_id_t)r->id, !set_get_b((set_id_t)r->id));
    changed(r->id);
}

/* ---- Picker --------------------------------------------------------------------------- */
static void pick_close(void)
{
    if (s_pick.root) {
        lv_obj_add_flag(s_pick.root, LV_OBJ_FLAG_HIDDEN);
    }
}

static void pick_open(int target, const char *title, int n, const char *const *labels, int cur)
{
    set_text(s_pick.title, title);
    s_pick.target = target;
    s_pick.n = n;
    for (int i = 0; i < PICK_MAX; i++) {
        if (i < n) {
            set_text(s_pick.lbl[i], labels[i]);
            ui_set_tone(s_pick.lbl[i], i == cur ? UI_TONE_ACC : UI_TONE_TX);
            lv_obj_remove_flag(s_pick.item[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_pick.item[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    lv_obj_remove_flag(s_pick.root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_pick.root);
}

static void pick_cancel_cb(lv_event_t *e)
{
    (void)e;
    pick_close();
}

static void pick_item_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    int target = s_pick.target;
    int n = s_pick.n;
    pick_close();
    if (i < 0 || i >= n) {
        return;
    }
    if (target == PICK_TZ) {
        set_put_str(SET_TZ_NAME, TZ_NAMES[i]);
        set_put_str(SET_TZ_POSIX, TZ_POSIX[i]);
        changed(SET_TZ_NAME);
    } else if (target == SET_DISP_THEME) {
        ui_theme_set((set_theme_t)i, true);   /* stores the theme, sets the backlight */
        changed(target);
    } else {
        set_put_i((set_id_t)target, i);
        changed(target);
    }
}

static void pick_btn_cb(lv_event_t *e)
{
    row_t *r = lv_obj_get_user_data(lv_event_get_current_target(e));
    char title[48];
    snprintf(title, sizeof title, "%s", r->label);
    if (r->kind == RK_TZ) {
        char z[SET_STR_MAX + 1];
        int cur = -1;
        if (set_get_str(SET_TZ_NAME, z, sizeof z) == ND_OK) {
            for (int i = 0; i < TZ_N; i++) {
                if (strcmp(z, TZ_NAMES[i]) == 0) {
                    cur = i;
                }
            }
        }
        pick_open(PICK_TZ, title, TZ_N, TZ_NAMES, cur);
    } else {
        int n = 0;
        const char *const *o = enum_opts(r->id, &n);
        if (o && n > 0) {
            pick_open(r->id, title, n, o, set_get_i((set_id_t)r->id));
        }
    }
}

static void picker_create(lv_obj_t *parent)
{
    lv_obj_t *p = ui_obj(parent);
    lv_obj_set_size(p, LV_PCT(100), LV_PCT(100));
    lv_obj_add_style(p, ui_st()->panel, 0);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
    s_pick.root = p;

    s_pick.title = ui_label(p, &nd_ui_18, UI_TONE_TX, "");
    lv_obj_align(s_pick.title, LV_ALIGN_TOP_LEFT, 14, 14);

    /* Two columns, up to 6 rows; each cell is about 480 x 58 px. */
    lv_obj_t *grid = ui_obj(p);
    lv_obj_set_size(grid, LV_PCT(100), LV_PCT(100));
    static const int32_t col[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    static const int32_t row[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1),
                                   LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    lv_obj_set_layout(grid, LV_LAYOUT_GRID);
    lv_obj_set_grid_dsc_array(grid, col, row);
    lv_obj_set_style_pad_top(grid, 72, 0);
    lv_obj_set_style_pad_row(grid, 8, 0);
    lv_obj_set_style_pad_column(grid, 10, 0);

    for (int i = 0; i < PICK_MAX; i++) {
        lv_obj_t *b = ui_obj(grid);
        lv_obj_set_grid_cell(b, LV_GRID_ALIGN_STRETCH, i % 2, 1, LV_GRID_ALIGN_STRETCH, i / 2, 1);
        lv_obj_add_style(b, ui_st()->panel2, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, pick_item_cb, LV_EVENT_CLICKED, NULL);
        s_pick.item[i] = b;
        s_pick.lbl[i] = ui_label(b, &nd_ui_18, UI_TONE_TX, "");
        lv_obj_center(s_pick.lbl[i]);
    }

    /* Cancel last, so it is above the grid (the grid covers the whole overlay). */
    lv_obj_t *cancel = mk_btn(p, 150, 56, "Cancel", &nd_ui_18, pick_cancel_cb, NULL);
    lv_obj_align(cancel, LV_ALIGN_TOP_RIGHT, -10, 8);
    lv_obj_move_foreground(cancel);
}

/* ---- Confirmation dialog (reset all) ----------------------------------------------------- */
static void conf_close(void)
{
    if (s_conf.root) {
        lv_obj_add_flag(s_conf.root, LV_OBJ_FLAG_HIDDEN);
    }
}

static void do_reset_all(void)
{
    set_reset_all();
    set_theme_t t = (set_theme_t)set_get_i(SET_DISP_THEME);
    if (t != ui_theme_id()) {
        ui_theme_set(t, false);
    }
    changed(-1);
}

static void conf_ok_cb(lv_event_t *e)
{
    (void)e;
    conf_close();
    if (s_conf.mode == 1) {
        app_update_enter();       /* saves, sets the flag, restarts: does not return */
    } else {
        do_reset_all();
    }
}

static void conf_cancel_cb(lv_event_t *e)
{
    (void)e;
    conf_close();
}

static void conf_open(int mode)
{
    if (!s_conf.root) {
        return;
    }
    s_conf.mode = mode;
    if (mode == 1) {
        lv_label_set_text(s_conf.msg,
                          "Restart into firmware update mode? The display restarts and opens its own Wi-Fi "
                          "network. Navigation, AIS, alarms, NMEA 2000, Victron and logging are OFF until the "
                          "update is finished or cancelled (it returns to normal by itself after 10 minutes "
                          "without activity). Settings, Victron keys and engine hours are kept.");
        lv_label_set_text(s_conf.ok_lbl, "Restart for update");
        ui_set_tone(s_conf.ok_lbl, UI_TONE_WARN);
    } else {
        lv_label_set_text(s_conf.msg,
                          "Reset all settings to their defaults? This also clears the Victron "
                          "MAC addresses and keys and the pinned NMEA 2000 sources. It cannot be undone.");
        lv_label_set_text(s_conf.ok_lbl, "Reset all");
        ui_set_tone(s_conf.ok_lbl, UI_TONE_AL);
    }
    lv_obj_remove_flag(s_conf.root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_conf.root);
}

static void reset_btn_cb(lv_event_t *e)
{
    (void)e;
    conf_open(0);
}

/* "Firmware update..." (F-OTA-1): refused while underway or while the new image is unverified. */
static void fw_update_cb(lv_event_t *e)
{
    (void)e;
    char why[96];
    if (app_update_refusal(s_sog_ms, why, sizeof why)) {
        if (s_about_msg) {
            lv_label_set_text(s_about_msg, why);
            lv_obj_remove_flag(s_about_msg, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    if (s_about_msg) {
        lv_obj_add_flag(s_about_msg, LV_OBJ_FLAG_HIDDEN);
    }
    conf_open(1);
}

static void conf_create(lv_obj_t *parent)
{
    lv_obj_t *o = ui_obj(parent);
    lv_obj_set_size(o, LV_PCT(100), LV_PCT(100));
    lv_obj_add_style(o, ui_st()->panel, 0);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    s_conf.root = o;

    lv_obj_t *box = ui_obj(o);
    lv_obj_set_size(box, 600, 300);
    lv_obj_align(box, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_style(box, ui_st()->panel2, 0);

    lv_obj_t *msg = ui_label(box, &nd_ui_15, UI_TONE_TX, "");
    s_conf.msg = msg;
    lv_obj_set_width(msg, 560);
    lv_label_set_long_mode(msg, LV_LABEL_LONG_WRAP);
    lv_obj_align(msg, LV_ALIGN_TOP_LEFT, 20, 20);

    lv_obj_t *cancel = mk_btn(box, 200, 64, "Cancel", &nd_ui_18, conf_cancel_cb, NULL);
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_LEFT, 20, -20);

    lv_obj_t *ok = mk_btn(box, 240, 64, "Reset all", &nd_ui_18, conf_ok_cb, NULL);
    lv_obj_align(ok, LV_ALIGN_BOTTOM_RIGHT, -20, -20);
    s_conf.ok_lbl = lv_obj_get_child(ok, 0);
    ui_set_tone(s_conf.ok_lbl, UI_TONE_AL);
}

/* ---- Row building ---------------------------------------------------------------------- */
static void row_build(lv_obj_t *parent, int id, const char *label, row_t *r)
{
    const set_def_t *d = set_def((set_id_t)id);
    r->id = id;
    r->label = label;
    r->kind = kind_of(id, d);

    r->box = ui_obj(parent);
    lv_obj_set_width(r->box, LV_PCT(100));
    lv_obj_set_height(r->box, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r->box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r->box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(r->box, 6, 0);
    lv_obj_set_style_pad_bottom(r->box, 6, 0);
    lv_obj_set_style_pad_column(r->box, 12, 0);
    lv_obj_add_style(r->box, &s_sep, 0);

    /* Name and description (set_def) on the left. */
    /* Width 0 + grow: takes the space left over by the control, so wrapped text has a width. */
    lv_obj_t *tc = ui_obj(r->box);
    lv_obj_set_width(tc, 0);
    lv_obj_set_flex_grow(tc, 1);
    lv_obj_set_height(tc, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(tc, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tc, 2, 0);
    lv_obj_t *nl = ui_label(tc, &nd_ui_15, UI_TONE_TX, label);
    lv_obj_set_width(nl, LV_PCT(100));
    lv_label_set_long_mode(nl, LV_LABEL_LONG_WRAP);
    if (d) {
        lv_obj_t *dl = ui_label(tc, &nd_ui_14, UI_TONE_DIM, s_desc_ovr ? s_desc_ovr : d->desc);
        lv_obj_set_width(dl, LV_PCT(100));
        lv_label_set_long_mode(dl, LV_LABEL_LONG_WRAP);
    }

    /* Control on the right. */
    lv_obj_t *ctl = ui_obj(r->box);
    lv_obj_set_size(ctl, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(ctl, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ctl, 8, 0);

    switch (r->kind) {
    case RK_NUM: {
        lv_obj_t *vb = ui_obj(ctl);
        /* Fixed widths: the content-sized group kept the width it had before the buttons were added, and the
         * value was cut off at the left. 134 px fits "12.80 V", "~2.5 days", "0 months" and "No timer".
         * Labels are CLIP, not WRAP: a wrapped number was breaking into single digits. */
        lv_obj_set_width(ctl, 134 + 2 * (8 + 52));
        lv_obj_set_size(vb, 134, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(vb, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(vb, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(vb, 4, 0);
        r->val = ui_label(vb, &nd_num_24, UI_TONE_TX, "");
        lv_label_set_long_mode(r->val, LV_LABEL_LONG_CLIP);
        r->unit = ui_label(vb, &nd_ui_15, UI_TONE_DIM, "");
        lv_label_set_long_mode(r->unit, LV_LABEL_LONG_CLIP);
        r->minus = mk_btn(ctl, 52, 44, "-", &nd_ui_18, minus_cb, r);
        r->plus = mk_btn(ctl, 52, 44, "+", &nd_ui_18, plus_cb, r);
        break;
    }
    case RK_BOOL:
        r->ctl = mk_btn(ctl, 110, 44, "", &nd_ui_15, toggle_cb, r);
        r->ctl_lbl = lv_obj_get_child(r->ctl, 0);
        break;
    case RK_ENUM:
    case RK_TZ:
        r->ctl = mk_btn(ctl, 240, 44, "", &nd_ui_18, pick_btn_cb, r);
        r->ctl_lbl = lv_obj_get_child(r->ctl, 0);
        break;
    case RK_RO:
        r->val = ui_label(ctl, &nd_ui_15, UI_TONE_TX, "");
        lv_obj_set_width(r->val, 280);
        lv_label_set_long_mode(r->val, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_align(r->val, LV_TEXT_ALIGN_RIGHT, 0);
        break;
    }
    row_refresh(r);
}

/* ---- Wi-Fi & weather: the two custom rows (router network, last fetch) ---------------------------- */
static struct {
    lv_obj_t *net_val, *net_btn;
    lv_obj_t *last_val, *last_desc, *last_btn, *last_btn_lbl;
    aw_snapshot_t *aw;          /* PSRAM copy, only while the section exists */
    nd_time_ms_t   next_get;
    nd_time_ms_t   fb_until;
    const char    *fb_text;
    char           ssid[SET_WIFI_SSID_MAX + 1];
    bool           have_aw;
} s_wf;

static void wifi_change_cb(lv_event_t *e)
{
    (void)e;
    ui_wifi_entry_open();
}

static void wifi_update_cb(lv_event_t *e)
{
    (void)e;
    s_wf.fb_text = app_weather_update_now() ? "Requested" : "Not possible now";
    s_wf.fb_until = now_ms() + 3500;
    s_wf.next_get = 0;
}

/* Row frame like row_build(): name + description on the left, control on the right. */
static void wifi_row_build(lv_obj_t *parent, int id, const char *label, const char *desc)
{
    lv_obj_t *box = ui_obj(parent);
    lv_obj_set_width(box, LV_PCT(100));
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(box, 6, 0);
    lv_obj_set_style_pad_bottom(box, 6, 0);
    lv_obj_set_style_pad_column(box, 12, 0);
    lv_obj_add_style(box, &s_sep, 0);

    lv_obj_t *tc = ui_obj(box);
    lv_obj_set_width(tc, 0);
    lv_obj_set_flex_grow(tc, 1);
    lv_obj_set_height(tc, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(tc, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tc, 2, 0);
    lv_obj_t *nl = ui_label(tc, &nd_ui_15, UI_TONE_TX, label);
    lv_obj_set_width(nl, LV_PCT(100));
    lv_label_set_long_mode(nl, LV_LABEL_LONG_WRAP);
    lv_obj_t *dl = ui_label(tc, &nd_ui_14, UI_TONE_DIM, desc ? desc : "");
    lv_obj_set_width(dl, LV_PCT(100));
    lv_label_set_long_mode(dl, LV_LABEL_LONG_WRAP);

    lv_obj_t *ctl = ui_obj(box);
    lv_obj_set_size(ctl, 400, LV_SIZE_CONTENT);   /* fixed width: a content-sized group kept a stale width and clipped the value */
    lv_obj_set_flex_flow(ctl, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ctl, 8, 0);

    lv_obj_t *val = ui_label(ctl, &nd_ui_18, UI_TONE_TX, "");
    lv_obj_set_width(val, 250);
    lv_label_set_long_mode(val, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_RIGHT, 0);
    if (id == IT_WIFI_NET) {
        s_wf.net_val = val;
        s_wf.net_btn = mk_btn(ctl, 140, 44, "Change" ELLIPSIS, &nd_ui_15, wifi_change_cb, NULL);
    } else {
        s_wf.last_val = val;
        s_wf.last_desc = dl;
        s_wf.last_btn = mk_btn(ctl, 140, 44, "Update now", &nd_ui_15, wifi_update_cb, NULL);
        s_wf.last_btn_lbl = lv_obj_get_child(s_wf.last_btn, 0);
    }
}

static void wifi_age(char *b, size_t n, uint32_t s)
{
    if (s < 90) {
        snprintf(b, n, "just now");
    } else if (s < 5400) {
        snprintf(b, n, "%u min ago", (unsigned)((s + 30) / 60));
    } else if (s < 172800) {
        snprintf(b, n, "%u h ago", (unsigned)((s + 1800) / 3600));
    } else {
        snprintf(b, n, "%u d ago", (unsigned)(s / 86400));
    }
}

/* 1 Hz while the section is visible (called from own_refresh). */
static void wifi_refresh(void)
{
    if (!s_wf.net_val) {
        return;
    }
    char b[200];
    if (set_wifi_is_set()) {
        char pw[SET_WIFI_PW_MAX + 1];
        if (set_get_wifi(s_wf.ssid, sizeof s_wf.ssid, pw, sizeof pw) != ND_OK) {
            s_wf.ssid[0] = '\0';
        }
        memset(pw, 0, sizeof pw);   /* the password is never kept or shown */
        char nm[28];                 /* long names: first 22 bytes (not inside a UTF-8 sequence) and an ellipsis */
        size_t n = strlen(s_wf.ssid);
        if (n > 22) {
            n = 22;
            while (n > 0 && ((unsigned char)s_wf.ssid[n] & 0xC0) == 0x80) {
                n--;
            }
            snprintf(nm, sizeof nm, "%.*s" ELLIPSIS, (int)n, s_wf.ssid);
        } else {
            snprintf(nm, sizeof nm, "%s", s_wf.ssid);
        }
        snprintf(b, sizeof b, "%s " MIDDOT " pw set", nm);
        set_text(s_wf.net_val, b);
        ui_set_tone(s_wf.net_val, UI_TONE_TX);
    } else {
        s_wf.ssid[0] = '\0';
        set_text(s_wf.net_val, "not set");
        ui_set_tone(s_wf.net_val, UI_TONE_WARN);
    }
    if (!s_wf.last_val) {
        return;
    }
    nd_time_ms_t now = now_ms();
    if (!s_wf.aw) {
        s_wf.aw = heap_caps_calloc(1, sizeof(aw_snapshot_t), MALLOC_CAP_SPIRAM);
    }
    if (s_wf.aw && (now >= s_wf.next_get || !s_wf.have_aw)) {
        s_wf.next_get = now + 2000;
        s_wf.have_aw = app_weather_get(s_wf.aw);
    }
    const aw_snapshot_t *a = s_wf.aw;
    if (!a || !s_wf.have_aw) {
        return;
    }
    char hm[12] = "--:--";
    uint32_t t = a->last_attempt_utc;
    if (t) {
        time_t tt = (time_t)t;
        struct tm l;
        localtime_r(&tt, &l);
        snprintf(hm, sizeof hm, "%02d:%02d", l.tm_hour, l.tm_min);
    }
    if (a->state == AW_FETCHING) {
        snprintf(b, sizeof b, "fetching" ELLIPSIS);
        ui_set_tone(s_wf.last_val, UI_TONE_ACC);
    } else if (!t) {
        snprintf(b, sizeof b, "%s", a->status);
        ui_set_tone(s_wf.last_val, a->state == AW_FAILED ? UI_TONE_WARN : UI_TONE_DIM);
    } else if (a->state == AW_FAILED || a->state == AW_LOW_RAM) {
        snprintf(b, sizeof b, "%s failed", hm);
        ui_set_tone(s_wf.last_val, UI_TONE_WARN);
    } else {
        snprintf(b, sizeof b, "%s %s", hm, a->status);
        ui_set_tone(s_wf.last_val, UI_TONE_OK);
    }
    if (strlen(b) > 24) {            /* the value is content-sized and sits next to a button: keep it short */
        size_t n = 23;
        while (n > 0 && ((unsigned char)b[n] & 0xC0) == 0x80) {
            n--;
        }
        snprintf(b + n, sizeof b - n, ELLIPSIS);
    }
    set_text(s_wf.last_val, b);
    if (t) {
        char ag[24], sig[28] = "no signal reading";
        uint32_t u = (uint32_t)(ui_utc() / 1000);
        wifi_age(ag, sizeof ag, u > t ? u - t : 0);
        if (a->rssi) {
            snprintf(sig, sizeof sig, "Signal %d dBm", (int)a->rssi);
        }
        snprintf(b, sizeof b, "%s " MIDDOT " %u KB saved to SD " MIDDOT " %u s incl. connecting " MIDDOT " %s%s%s", sig,
                 (unsigned)((a->bytes + 512) / 1024), (unsigned)((a->duration_ms + 500) / 1000), ag,
                 a->last_error[0] ? " " MIDDOT " " : "", a->last_error);
    } else {
        snprintf(b, sizeof b, "Nothing fetched since start-up");
    }
    set_text(s_wf.last_desc, b);
    if (s_wf.fb_text && now < s_wf.fb_until) {
        set_text(s_wf.last_btn_lbl, s_wf.fb_text);
    } else {
        set_text(s_wf.last_btn_lbl, a->state == AW_FETCHING ? "Fetching" ELLIPSIS : "Update now");
    }
}

static void wifi_leave(void)
{
    ui_wifi_entry_close();
    heap_caps_free(s_wf.aw);
    memset(&s_wf, 0, sizeof s_wf);
}

/* Build a list of item rows (groups, notes and settings) into root. */
static void items_build(lv_obj_t *root, const item_t *it, int n, sec_t *s)
{
    int nrows = 0;
    for (int i = 0; i < n; i++) {
        if (it[i].id >= 0) {
            nrows++;
        }
    }
    s->rows = calloc((size_t)nrows, sizeof(row_t));
    s->nrows = 0;
    for (int i = 0; i < n; i++) {
        switch (it[i].id) {
        case IT_GROUP: {
            lv_obj_t *g = ui_label(root, &nd_ui_12, UI_TONE_DIM, it[i].label);
            lv_obj_add_style(g, ui_st()->lbl, 0);
            lv_obj_set_style_pad_top(g, 14, 0);
            break;
        }
        case IT_NOTE: {
            lv_obj_t *t = ui_label(root, &nd_ui_14, UI_TONE_DIM, it[i].label);
            lv_obj_set_width(t, LV_PCT(100));
            lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_pad_top(t, 8, 0);
            break;
        }
        case IT_WARN: {
            lv_obj_t *w = ui_label(root, &nd_ui_15, UI_TONE_WARN, it[i].label);
            lv_obj_set_width(w, LV_PCT(100));
            lv_label_set_long_mode(w, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_pad_top(w, 8, 0);
            s_draft_warn = w;
            break;
        }
        case IT_WIFI_NET:
        case IT_WIFI_LAST:
            wifi_row_build(root, it[i].id, it[i].label, desc_ovr(it[i].id));
            break;
        default:
            if (s->rows && s->nrows < nrows) {
                s_desc_ovr = desc_ovr(it[i].id);
                row_build(root, it[i].id, it[i].label, &s->rows[s->nrows]);
                s_desc_ovr = NULL;
                s->nrows++;
            }
            break;
        }
    }
}

/* Advanced paging: only the rows of one page exist as widgets. */
static int adv_pages(void)
{
    return (s_adv_n + ADV_PAGE - 1) / ADV_PAGE;
}

static void adv_build_page(sec_t *s)
{
    if (!s_adv_box) {
        return;
    }
    if (s_adv_page >= adv_pages()) {
        s_adv_page = adv_pages() - 1;
    }
    if (s_adv_page < 0) {
        s_adv_page = 0;
    }
    lv_obj_clean(s_adv_box);          /* deletes the old page's widgets first */
    free(s->rows);
    s->rows = calloc(ADV_PAGE, sizeof(row_t));
    s->nrows = 0;
    if (!s->rows) {
        return;
    }
    int first = s_adv_page * ADV_PAGE;
    int last = first + ADV_PAGE;
    if (last > s_adv_n) {
        last = s_adv_n;
    }
    for (int k = first; k < last; k++) {
        int id = s_adv_ids[k];
        row_build(s_adv_box, id, set_def((set_id_t)id)->key, &s->rows[s->nrows]);
        s->nrows++;
    }
    char t[40];
    snprintf(t, sizeof t, "Page %d of %d", s_adv_page + 1, adv_pages());
    set_text(s_adv_pg, t);
    ui_set_tone(lv_obj_get_child(s_adv_prev, 0), s_adv_page > 0 ? UI_TONE_TX : UI_TONE_DIM);
    ui_set_tone(lv_obj_get_child(s_adv_next, 0), s_adv_page + 1 < adv_pages() ? UI_TONE_TX : UI_TONE_DIM);
}

static void adv_prev_cb(lv_event_t *e)
{
    (void)e;
    if (s_adv_page > 0) {
        s_adv_page--;
        adv_build_page(&s_sec[SEC_ADVANCED]);
    }
}

static void adv_next_cb(lv_event_t *e)
{
    (void)e;
    if (s_adv_page + 1 < adv_pages()) {
        s_adv_page++;
        adv_build_page(&s_sec[SEC_ADVANCED]);
    }
}

static void build_advanced(lv_obj_t *root, sec_t *s)
{
    /* Reset first: a single destructive action, with a confirmation dialog. */
    lv_obj_t *rb = mk_btn(root, 300, 56, "Reset all settings" ELLIPSIS, &nd_ui_15, reset_btn_cb, NULL);
    ui_set_tone(lv_obj_get_child(rb, 0), UI_TONE_AL);
    lv_obj_t *note = ui_label(root, &nd_ui_12, UI_TONE_DIM,
                              "Sets every setting back to its default, including the Victron keys and "
                              "pinned sources. Asks first.");
    lv_obj_set_width(note, LV_PCT(100));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_top(note, 6, 0);

    /* Paging bar: ADV_PAGE rows at a time, so only one page of widgets exists. */
    lv_obj_t *bar = ui_obj(root);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(bar, 12, 0);
    s_adv_prev = mk_btn(bar, 200, 56, "Previous 30", &nd_ui_15, adv_prev_cb, NULL);
    s_adv_pg = ui_label(bar, &nd_ui_15, UI_TONE_DIM, "");
    s_adv_next = mk_btn(bar, 200, 56, "Next 30", &nd_ui_15, adv_next_cb, NULL);
    s_adv_box = ui_obj(root);
    lv_obj_set_size(s_adv_box, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_adv_box, LV_FLEX_FLOW_COLUMN);

    /* Every setting not listed in another section, except blobs (pinned sources, Victron
     * MAC/keys) and strings. */
    static bool claimed[SET_COUNT];
    memset(claimed, 0, sizeof claimed);
    for (size_t t = 0; t < sizeof ALL_TABLES / sizeof ALL_TABLES[0]; t++) {
        for (int i = 0; i < ALL_COUNTS[t]; i++) {
            if (ALL_TABLES[t][i].id >= 0) {
                claimed[ALL_TABLES[t][i].id] = true;
            }
        }
    }
    claimed[SET_TZ_POSIX] = true;   /* companion of the TZ row */

    s_adv_n = 0;
    for (int id = 0; id < SET_COUNT; id++) {
        const set_def_t *d = set_def((set_id_t)id);
        if (d && !claimed[id] && d->type != SET_T_BLOB && d->type != SET_T_STRING) {
            s_adv_ids[s_adv_n++] = (int16_t)id;
        }
    }
    s_adv_page = 0;
    adv_build_page(s);
}

/* ---- About -------------------------------------------------------------------------------- */
static lv_obj_t *about_line(lv_obj_t *parent, const char *name, const char *value)
{
    lv_obj_t *r = ui_obj(parent);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(r, 5, 0);
    lv_obj_set_style_pad_bottom(r, 5, 0);
    lv_obj_add_style(r, &s_sep, 0);
    ui_label(r, &nd_ui_15, UI_TONE_DIM, name);
    return ui_label(r, &nd_ui_15, UI_TONE_TX, value);
}

static void about_update(void)
{
    char buf[80];
    app_ota_info_t oi;
    app_ota_get_info(&oi);
    snprintf(buf, sizeof buf, "slot %s (%s)%s", app_ota_slot_letter(oi.running_slot), oi.running_slot,
             oi.pending_verify ? " \xC2\xB7 being checked" : "");
    set_text(s_about_slot, buf);
    if (oi.other_valid) {
        snprintf(buf, sizeof buf, "slot %s (%s) \xC2\xB7 v%s", app_ota_slot_letter(oi.other_slot), oi.other_slot,
                 oi.other_version);
    } else {
        snprintf(buf, sizeof buf, "slot %s (%s) \xC2\xB7 empty", app_ota_slot_letter(oi.other_slot), oi.other_slot);
    }
    set_text(s_about_other, buf);
    snprintf(buf, sizeof buf, "internal %u KB \xC2\xB7 PSRAM %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    set_text(s_about_ram, buf);
    unsigned sec = (unsigned)(esp_timer_get_time() / 1000000LL);
    snprintf(buf, sizeof buf, "%ud %02u:%02u:%02u", sec / 86400, (sec / 3600) % 24, (sec / 60) % 60, sec % 60);
    set_text(s_about_up, buf);
}

static void build_about(lv_obj_t *root)
{
    const esp_app_desc_t *ad = esp_app_get_description();
    char buf[64];

    s_about_fw = about_line(root, "Firmware version", ad->version);
    snprintf(buf, sizeof buf, "%s %s", ad->date, ad->time);
    s_about_built = about_line(root, "Built", buf);
    s_about_slot = about_line(root, "Running from", "");
    s_about_other = about_line(root, "Other slot", "");
    s_about_idf = about_line(root, "ESP-IDF version", esp_get_idf_version());
    s_about_up = about_line(root, "Uptime", "");
    s_about_ram = about_line(root, "Free memory", "");

    /* Firmware update (O3, F-OTA-1): 64 px button, refusal message under it. */
    lv_obj_t *b = mk_btn(root, 300, 64, "Firmware update" ELLIPSIS, &nd_ui_18, fw_update_cb, NULL);
    lv_obj_set_style_margin_top(b, 14, 0);
    ui_set_tone(lv_obj_get_child(b, 0), UI_TONE_ACC);
    s_about_msg = ui_label(root, &nd_ui_15, UI_TONE_WARN, "");
    lv_obj_set_width(s_about_msg, LV_PCT(100));
    lv_label_set_long_mode(s_about_msg, LV_LABEL_LONG_WRAP);
    lv_obj_add_flag(s_about_msg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *hint = ui_label(root, &nd_ui_14, UI_TONE_DIM,
                              "Restarts into update mode: navigation, AIS and alarms are OFF until the update is "
                              "done or cancelled. Not possible while underway (SOG over 1 kn).");
    lv_obj_set_width(hint, LV_PCT(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_top(hint, 6, 0);

    lv_obj_t *safety = ui_label(root, &nd_ui_14, UI_TONE_WARN, SAFETY_TEXT);
    lv_obj_set_width(safety, LV_PCT(100));
    lv_label_set_long_mode(safety, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_top(safety, 14, 0);
    about_update();
}

/* ---- Sections ------------------------------------------------------------------------- */
static void own_refresh(void)
{
    if (s_cur < 0 || s_ext[s_cur] || !s_sec[s_cur].built) {
        return;
    }
    sec_t *s = &s_sec[s_cur];
    for (int i = 0; i < s->nrows; i++) {
        row_refresh(&s->rows[i]);
    }
    if (s_cur == SEC_BOAT && s_draft_warn) {
        set_hidden(s_draft_warn, set_get_f(SET_BOAT_DRAFT) != 0.0);
    }
    if (s_cur == SEC_ABOUT) {
        about_update();
    }
    if (s_cur == SEC_WIFI) {
        wifi_refresh();
    }
}

static void build_section(int i)
{
    lv_obj_t *root = s_sec[i].root;
    switch (i) {
    case SEC_BOAT:     items_build(root, IT_BOAT, (int)(sizeof IT_BOAT / sizeof IT_BOAT[0]), &s_sec[i]); break;
    case SEC_ALARMS:   items_build(root, IT_ALARMS, (int)(sizeof IT_ALARMS / sizeof IT_ALARMS[0]), &s_sec[i]); break;
    case SEC_SOURCES:  items_build(root, IT_SOURCES, (int)(sizeof IT_SOURCES / sizeof IT_SOURCES[0]), &s_sec[i]); break;
    case SEC_DISPLAY:  items_build(root, IT_DISPLAY, (int)(sizeof IT_DISPLAY / sizeof IT_DISPLAY[0]), &s_sec[i]); break;
    case SEC_WIFI:     items_build(root, IT_WIFI, (int)(sizeof IT_WIFI / sizeof IT_WIFI[0]), &s_sec[i]); break;
    case SEC_LOGGING:  items_build(root, IT_LOGGING, (int)(sizeof IT_LOGGING / sizeof IT_LOGGING[0]), &s_sec[i]); break;
    case SEC_ADVANCED: build_advanced(root, &s_sec[i]); break;
    case SEC_ABOUT:    build_about(root); break;
    default:
        if (s_ext[i] && s_ext[i]->create) {
            s_ext[i]->create(root);
        }
        break;
    }
    s_sec[i].built = true;
}

static void list_refresh(void)
{
    for (int i = 0; i < SEC_COUNT; i++) {
        bool sel = (i == s_cur);
        if (sel) {
            lv_obj_add_style(s_lst[i].row, ui_st()->panel2, 0);
        } else {
            lv_obj_remove_style(s_lst[i].row, ui_st()->panel2, 0);
        }
        set_hidden(s_lst[i].bar, !sel);
        ui_set_tone(s_lst[i].lbl, sel ? UI_TONE_ACC : UI_TONE_TX);
    }
}

/* Leave the current section: on_hide, delete its widgets, free its bookkeeping, reset pointers. */
static void leave_section(void)
{
    if (s_cur < 0) {
        return;
    }
    int i = s_cur;
    pick_close();
    conf_close();
    if (i == SEC_WIFI) {
        wifi_leave();
    }
    if (s_ext[i] && s_ext[i]->on_hide) {
        s_ext[i]->on_hide();
    }
    lv_obj_delete(s_sec[i].root);
    s_sec[i].root = NULL;
    free(s_sec[i].rows);
    s_sec[i].rows = NULL;
    s_sec[i].nrows = 0;
    s_sec[i].built = false;
    s_draft_warn = NULL;
    s_about_fw = s_about_idf = s_about_built = NULL;
    s_about_ram = s_about_psram = s_about_up = NULL;
    s_about_slot = s_about_other = s_about_msg = NULL;
    s_adv_box = s_adv_pg = s_adv_prev = s_adv_next = NULL;
    s_cur = -1;
    list_refresh();
}

/* Show a section: fresh container, built from scratch. */
static void show_section(int i)
{
    if (i == s_cur) {
        return;
    }
    leave_section();
    s_want = i;
    s_cur = i;

    lv_obj_t *root = ui_obj(s_right);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 14, 0);
    s_sec[i].root = root;

    build_section(i);
    ESP_LOGI(TAG, "section '%s' created, PSRAM free %u KB", SEC_NAME[i],
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    list_refresh();
    own_refresh();
}

static void list_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    show_section(i);
}

/* ---- Page callbacks ------------------------------------------------------------------- */
static void settings_create(lv_obj_t *parent)
{
    styles_refresh();

    lv_obj_t *body = ui_obj(parent);
    lv_obj_set_size(body, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(body, 12, 0);

    /* Section list: 10 x 52 px does not fit the 464 px height, so it scrolls. */
    lv_obj_t *list = ui_obj(body);
    lv_obj_set_size(list, 240, LV_PCT(100));
    lv_obj_add_style(list, ui_st()->panel, 0);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(list, 6, 0);
    lv_obj_set_style_pad_row(list, 4, 0);

    for (int i = 0; i < SEC_COUNT; i++) {
        lv_obj_t *row = ui_obj(list);
        lv_obj_set_size(row, LV_PCT(100), 52);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(row, (void *)(intptr_t)i);
        lv_obj_add_event_cb(row, list_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bar = ui_obj(row);
        lv_obj_set_size(bar, 3, 36);
        lv_obj_align(bar, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_add_style(bar, &s_bar, 0);
        lv_obj_t *lbl = ui_label(row, &nd_ui_15, UI_TONE_TX, SEC_NAME[i]);
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 14, 0);
        s_lst[i].row = row;
        s_lst[i].bar = bar;
        s_lst[i].lbl = lbl;
    }

    /* Right panel: the parent of the current section's container (created on show). */
    s_right = ui_obj(body);
    lv_obj_set_height(s_right, LV_PCT(100));
    lv_obj_set_flex_grow(s_right, 1);
    lv_obj_add_style(s_right, ui_st()->panel, 0);

    /* Overlays last: drawn on top of the body. */
    picker_create(parent);
    conf_create(parent);

    s_cur = -1;
    show_section(s_want);
}

static void settings_update(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    double sog;
    s_sog_ms = ui_get(snap, ND_F_BEST_SOG, now, &sog) ? sog : NAN;   /* for the update refusal (O3) */
    if (s_cur < 0) {
        return;
    }
    if (s_ext[s_cur]) {
        if (s_ext[s_cur]->update) {
            s_ext[s_cur]->update(snap, now);
        }
    } else {
        own_refresh();
    }
}

/* Leaving the Settings tab frees the current section too (PSRAM); showing it again rebuilds it. */
static void settings_on_show(void)
{
    show_section(s_want);
}

static void settings_on_hide(void)
{
    leave_section();
}

/* "+ Add tag" and "Settings..." on the Weather page. */
void ui_settings_open_ruuvi(int slot)
{
    ui_set_ruuvi_want(slot < 0 ? UI_RUU_LIST : UI_RUU_EDIT, slot);
    s_want = SEC_RUUVI;
    ui_page_select(UI_PAGE_SETTINGS, true);
    if (s_right && ui_page_current() == UI_PAGE_SETTINGS) {
        show_section(SEC_RUUVI);                /* already there, on another section */
    }
}

#if CONFIG_ND_PERF   /* T41 UI exerciser: step through every section (create + destroy) */
int ui_settings_exercise_count(void) { return SEC_COUNT; }

void ui_settings_exercise_show(int sec)
{
    if (s_right && sec >= 0 && sec < SEC_COUNT) {
        show_section(sec);
    }
}
#endif

static void settings_on_theme(void)
{
    styles_refresh();
    list_refresh();
}

const ui_page_t ui_page_settings = {
    .name      = "Settings",
    .create    = settings_create,
    .update    = settings_update,
    .on_show   = settings_on_show,
    .on_hide   = settings_on_hide,
    .on_theme  = settings_on_theme,
    .update_ms = 1000,
};
