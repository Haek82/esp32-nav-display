/* ALL demo data of uisim: boat values, wind, Victron, AIS targets, N2K devices, RuuviTags, weather.
 * Change values here. Everything goes in through the real code (boatdata, AIS, vic_map, ruu_svc), so
 * computed values (true wind, CPA, risk, pressure tendency ...) are the firmware's own.
 * demo_values() is also sampled backwards in time to fill the graph history. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "app_cfg.h"
#include "app_ruuvi.h"
#include "app_weather.h"
#include "bd.h"
#include "log_channels.h"
#include "n2k_twai.h"
#include "set.h"
#include "sim.h"
#include "vic_map.h"

nd_utc_ms_t sim_utc0 = 1812445200000LL;     /* 2027-06-08 09:00 UTC (12:00 in Finland) */
bool sim_demo_ruuvi = true;
bool sim_demo_alarms;
bool sim_no_utc;
int  sim_silent_s = -1;

void app_ruuvi_perf_demo(bool on);       /* declared in app_ruuvi.h only for CONFIG_ND_PERF */
void app_ruuvi_perf_silence(bool on);

#define OWN_LAT 60.1400
#define OWN_LON 24.9600
#define D2R     (ND_PI / 180.0)
#define KN      ND_KN_TO_MS

/* Position `east`/`north` metres from the boat. */
static void place(double east, double north, double *lat, double *lon)
{
    *lat = OWN_LAT + north / 111195.0;
    *lon = OWN_LON + east / (111195.0 * cos(OWN_LAT * D2R));
}

/* ---- Boat values ------------------------------------------------------------------- */
typedef void (*put_fn)(void *ctx, nd_field_t f, double v, nd_src_t src);

/* t = seconds relative to the start of the simulation (negative = history). */
static void demo_values(double t, put_fn put, void *ctx)
{
    const double a = sin(t / 900.0), b = sin(t / 3700.0), c = sin(t / 41.0);
    const nd_src_t gps = ND_SRC_N2K(0), wind = ND_SRC_N2K(1), inst = ND_SRC_N2K(2);
    const double sog = (6.2 + 0.6 * a + 0.1 * c) * KN;
    const double cog = (238.0 + 4.0 * b) * D2R;
    double lat, lon;
    const double run = t > 0 ? sog * t : 0.0;
    place(run * sin(cog), run * cos(cog), &lat, &lon);

    put(ctx, ND_F_GNSS_LAT, lat, gps);
    put(ctx, ND_F_GNSS_LON, lon, gps);
    put(ctx, ND_F_GNSS_SOG, sog, gps);
    put(ctx, ND_F_GNSS_COG, cog, gps);
    put(ctx, ND_F_GNSS_FIX_TYPE, ND_FIX_DGNSS, gps);
    put(ctx, ND_F_GNSS_SATS, 14, gps);
    put(ctx, ND_F_GNSS_SATS_VIEW, 19, gps);
    put(ctx, ND_F_GNSS_HDOP, 0.8, gps);
    put(ctx, ND_F_GNSS_PDOP, 1.4, gps);
    put(ctx, ND_F_GNSS_ALT, 1.5, gps);
    put(ctx, ND_F_GNSS_SNR_MIN, 24, gps);
    put(ctx, ND_F_GNSS_SNR_MAX, 47, gps);
    put(ctx, ND_F_GNSS_UTC, (double)(sim_utc0 + (nd_utc_ms_t)(t * 1000)), gps);
    put(ctx, ND_F_N2K_SYS_UTC, (double)(sim_utc0 + (nd_utc_ms_t)(t * 1000)), gps);

    put(ctx, ND_F_HDG_MAG, cog - 9.0 * D2R + 0.02 * c, inst);
    put(ctx, ND_F_ROT, 0.01 * c, inst);
    put(ctx, ND_F_ROLL, (12.0 + 3.0 * c) * D2R, inst);
    put(ctx, ND_F_PITCH, 1.0 * D2R, inst);
    put(ctx, ND_F_STW, sog - 0.2 * KN, inst);
    put(ctx, ND_F_LOG_TOTAL, 2345.6 * 1852.0 + sog * t, inst);
    put(ctx, ND_F_LOG_TRIP, 12.4 * 1852.0 + sog * t, inst);
    put(ctx, ND_F_DEPTH_TRANSDUCER, 14.0 + 6.0 * b + 0.3 * c, inst);
    put(ctx, ND_F_WATER_TEMP, 273.15 + 14.2 + 0.4 * b, inst);
    put(ctx, ND_F_AWA, (-42.0 + 6.0 * a + 2.0 * c) * D2R, wind);
    put(ctx, ND_F_AWS, (15.5 + 2.5 * a + 0.8 * c) * KN, wind);

    /* Victron values come from vic_map (see victron()); these are for the history rings only. */
    if (t < 0) {
        put(ctx, ND_F_HOUSE_V, 12.9 + 0.3 * b, ND_SRC_BLE(0));
        put(ctx, ND_F_HOUSE_I, -6.5 + 3.0 * a, ND_SRC_BLE(0));
        put(ctx, ND_F_HOUSE_SOC, 0.82 + 0.06 * b, ND_SRC_BLE(0));
        put(ctx, ND_F_STARTER_V, 12.75 + 0.05 * b, ND_SRC_BLE(0));
        put(ctx, ND_F_ORION_OUT_I, 0.0, ND_SRC_BLE(1));
        put(ctx, ND_F_CHG_I, 0.0, ND_SRC_BLE(2));
    }
}

/* ---- Victron: BMV-712 and Orion XS heard, IP22 configured but never heard ------------- */
static void victron(double t, nd_time_ms_t now)
{
    const double a = sin(t / 900.0), b = sin(t / 3700.0);
    vic_record_t r;
    memset(&r, 0, sizeof r);
    r.type = VIC_REC_BATTERY_MONITOR;
    r.model_id = 0xA389;
    r.u.bmv = (vic_bmv_t){ .ttg_s = 38.0 * 3600, .voltage_v = 12.9 + 0.3 * b, .aux_mode = VIC_AUX_STARTER_VOLTAGE,
                           .starter_v = 12.75, .midpoint_v = NAN, .temperature_k = NAN,
                           .current_a = -6.5 + 3.0 * a, .consumed_ah = -38.4, .soc_pct = 82.0 + 6.0 * b };
    vic_map_record(SET_VIC_BMV, &r, -62, now);

    memset(&r, 0, sizeof r);
    r.type = VIC_REC_ORION_XS;
    r.model_id = 0xA3F0;
    r.u.orion = (vic_orion_t){ .state = VIC_STATE_OFF, .error = 0, .output_v = 12.9, .output_a = 0.0,
                               .input_v = 12.75, .input_a = 0.0, .off_reason = VIC_OFF_NO_INPUT_POWER };
    vic_map_record(SET_VIC_ORION, &r, -70, now);
}

/* ---- AIS targets: offset from the boat (m), speed (kn), course (deg) -------------------- */
static const struct {
    uint32_t mmsi;
    n2k_ais_class_t cls;
    const char *name, *call;
    uint8_t type;
    double len, east, north, sog, cog;
} k_ais[] = {
    { 230111000, N2K_AIS_CLASS_A, "BALTIC PRINCESS", "OJQI", 60, 212, -2600, -1100, 17.5,  78 },
    { 230222000, N2K_AIS_CLASS_A, "SUOMENLINNA II",  "OI2250", 60, 34,  1500,  900,  8.0, 195 },
    { 230333000, N2K_AIS_CLASS_B, "LUMIMARJA",       "",     36, 11,   -500, -900,  4.8,  20 },
    { 276444000, N2K_AIS_CLASS_A, "EESTI CARRIER",   "ESAB", 70, 148,  3500, -5200, 12.0, 330 },
    { 230555000, N2K_AIS_CLASS_B, "",                "",     37,  9,   5200,  3800,  0.0,   0 },
    { 265666000, N2K_AIS_CLASS_A, "STENA HARMONY OF THE NORTH", "SABC", 80, 183, -7800, 4200, 14.0, 110 },
};

static void ais_targets(double t, nd_time_ms_t now)
{
    for (size_t i = 0; i < sizeof k_ais / sizeof k_ais[0]; i++) {
        n2k_decoded_t m;
        memset(&m, 0, sizeof m);
        m.kind = N2K_K_AIS_POS;
        n2k_ais_pos_t *p = &m.u.ais_pos;
        /* without --alarms the two near targets steer away, so no banner covers the page */
        const double cog = (!sim_demo_alarms && i == 0) ? 265 : (!sim_demo_alarms && i == 2) ? 310 : k_ais[i].cog;
        const double v = k_ais[i].sog * KN, c = cog * D2R;
        p->cls = k_ais[i].cls;
        p->message_id = k_ais[i].cls == N2K_AIS_CLASS_A ? 1 : 18;
        p->mmsi = k_ais[i].mmsi;
        place(k_ais[i].east + v * sin(c) * fmod(t, 600), k_ais[i].north + v * cos(c) * fmod(t, 600),
              &p->lat_deg, &p->lon_deg);
        p->timestamp_s = 30;
        p->cog_rad = c;
        p->sog_mps = v;
        p->heading_rad = c;
        p->rot_rads = 0;
        p->length_m = p->beam_m = p->ref_stbd_m = p->ref_bow_m = NAN;
        ais_on_message(&g_app.ais, &m, now);

        memset(&m, 0, sizeof m);
        m.kind = N2K_K_AIS_STATIC;
        n2k_ais_static_t *s = &m.u.ais_static;
        s->cls = k_ais[i].cls;
        s->mmsi = k_ais[i].mmsi;
        snprintf(s->name, sizeof s->name, "%s", k_ais[i].name);
        snprintf(s->call_sign, sizeof s->call_sign, "%s", k_ais[i].call);
        s->ship_type_valid = true;
        s->ship_type = k_ais[i].type;
        s->length_m = k_ais[i].len;
        s->beam_m = k_ais[i].len / 6;
        s->ref_stbd_m = s->ref_bow_m = s->draft_m = NAN;
        ais_on_message(&g_app.ais, &m, now);
    }
}

/* ---- Live, 1 Hz ---------------------------------------------------------------------- */
static void put_live(void *ctx, nd_field_t f, double v, nd_src_t src)
{
    bd_set(f, v, src, *(const nd_time_ms_t *)ctx);
}

void sim_demo_step(nd_time_ms_t now)
{
    static unsigned n;
    const double t = now / 1000.0;
    if (sim_silent_s >= 0 && t >= sim_silent_s) {
        app_ruuvi_perf_silence(true);
    }
    demo_values(t, put_live, &now);
    victron(t, now);
    if (n++ % 10 == 0) {
        ais_targets(t, now);
    }
}

/* ---- Graph history: T3 7 d, T2 24 h, T1 1 h ------------------------------------------- */
static void put_hist(void *ctx, nd_field_t f, double v, nd_src_t src)
{
    bd_snapshot_t *s = ctx;
    s->f[f] = (nd_value_t){ .v = v, .t = s->taken, .src = src };
}

static void hist_range(double from_s, double to_s, int step_s, unsigned mask)
{
    static bd_snapshot_t s;
    static int16_t raw[64];
    for (double t = from_s; t < to_s; t += step_s) {
        memset(&s, 0, sizeof s);
        s.taken = 1000000;
        demo_values(t, put_hist, &s);
        /* derived fields the graphs offer */
        s.f[ND_F_TWS] = s.f[ND_F_AWS];
        s.f[ND_F_TWS].v *= 0.78;
        s.f[ND_F_TWA] = s.f[ND_F_AWA];
        s.f[ND_F_TWA].v *= 1.35;
        s.f[ND_F_TWD] = s.f[ND_F_GNSS_COG];
        s.f[ND_F_TWD].v += s.f[ND_F_TWA].v;
        s.f[ND_F_BEST_SOG] = s.f[ND_F_GNSS_SOG];
        s.f[ND_F_DEPTH_KEEL] = s.f[ND_F_DEPTH_TRANSDUCER];
        s.f[ND_F_DEPTH_KEEL].v -= 1.2;
        log_snapshot_encode(&s, s.taken, raw);
        log_rings_put(g_app.rings, sim_utc0 + (int64_t)(t * 1000), raw, mask);
    }
}

void sim_demo_history(void)
{
    hist_range(-7 * 86400, -86400, 100, LOG_TIER_MASK(LOG_TIER_3));
    hist_range(-86400, -3600, 10, LOG_TIERS_T23);
    hist_range(-3600, 0, 1, LOG_TIERS_ALL);
}

/* ---- Start: settings, Victron slots, N2K device list, RuuviTags ------------------------- */
static void n2k_devices(void)
{
    static const struct { uint8_t addr; uint64_t name; const char *model, *sw; } dev[] = {
        { 22, 0xC0788C00E7E04312ull, "GS25 GNSS antenna",  "1.3" },
        { 35, 0xC0827800E7E01234ull, "Wind transducer",    "2.0.1" },
        { 36, 0xC0968200E7E05678ull, "Triton depth/speed", "4.2" },
    };
    n2k_core_t *c = n2k_bus_lock();
    for (size_t i = 0; i < sizeof dev / sizeof dev[0]; i++) {
        n2k_product_info_t p;
        memset(&p, 0, sizeof p);
        p.n2k_version = 2.1;
        snprintf(p.model_id, sizeof p.model_id, "%s", dev[i].model);
        snprintf(p.software_version, sizeof p.software_version, "%s", dev[i].sw);
        snprintf(p.serial, sizeof p.serial, "00%u", 4711u + (unsigned)i);
        n2k_reg_on_claim(&c->reg, dev[i].addr, dev[i].name, nd_now_ms());
        n2k_reg_on_product_info(&c->reg, dev[i].addr, &p, nd_now_ms());
    }
    n2k_bus_unlock();
}

void sim_demo_init(void)
{
    set_put_victron(SET_VIC_BMV, "C0FFEE000001", "00112233445566778899AABBCCDDEEFF");
    set_put_victron(SET_VIC_ORION, "C0FFEE000002", "00112233445566778899AABBCCDDEEFF");
    set_put_victron(SET_VIC_IP22, "C0FFEE000003", "00112233445566778899AABBCCDDEEFF");
    for (int i = 0; i < VIC_SLOTS; i++) {
        vic_map_set_configured(i, true);
    }
    set_put_b(SET_WX_ENABLE, true);
    set_put_wifi("BoatRouter", "not-a-real-password");
    n2k_devices();
    set_put_f(SET_BOAT_DRAFT, 1.8);
    set_put_f(SET_BOAT_XDCR_DEPTH, 0.4);
    set_put_b(SET_ALM_RUU_PRESS_EN, sim_demo_alarms);   /* the demo barometer falls 1.3 hPa/h */
    if (sim_demo_ruuvi) {
        app_ruuvi_perf_demo(true);      /* the replay build's RUUDEMO, with 7 days of history */
    }
    app_cfg_reload(nd_now_ms());        /* the settings above reach navcore, monitor and alarms */
}

/* ---- Weather: copy of demo_fill() in main/app_weather.c ("PERF WXDEMO") ------------------ */
bool app_weather_get(aw_snapshot_t *o)
{
    const uint32_t utc = (uint32_t)(app_utc_now(nd_now_ms()) / 1000);
    memset(o, 0, sizeof *o);
    o->state = AW_OK;
    o->have_forecast = o->have_waves = o->have_obs = o->warn_known = o->have_pos = true;
    o->lat = 59.973;
    o->lon = 23.437;
    uint32_t h0 = utc / 3600u * 3600u - 3u * 3600u;
    wx_series_t *f = &o->forecast;
    f->kind = WX_KIND_FORECAST;
    f->ncols = 6;
    static const uint16_t fs[6] = { 10, 10, 1, 10, 10, 10 };
    memcpy(f->scale, fs, sizeof fs);
    f->analysis_utc = utc / 21600u * 21600u;
    f->n = 44;
    for (int i = 0; i < f->n; i++) {
        double base = 9.0 + 7.0 * sin((i - 6) / 9.0) + (i > 26 ? 5.0 * sin((i - 26) / 5.0) : 0.0);
        if (base < 3.0) base = 3.0;
        f->rows[i].t = h0 + (uint32_t)i * 3600u;
        f->rows[i].v[0] = (int16_t)lround(base * 0.5144 * 10.0);
        f->rows[i].v[1] = (int16_t)lround(base * 1.35 * 0.5144 * 10.0);
        f->rows[i].v[2] = (int16_t)lround(fmod(210.0 + i * 2.2 + (i > 30 ? (i - 30) * 4.0 : 0.0), 360.0));
        f->rows[i].v[3] = (int16_t)lround((1014.0 - i * 0.18 - (i > 28 ? (i - 28) * 0.55 : 0.0)) * 10.0);
        f->rows[i].v[4] = (int16_t)lround((i > 30 && i < 40 ? 1.8 * sin((i - 30) / 3.0) + 0.4 : 0.0) * 10.0);
        f->rows[i].v[5] = 60;
    }
    wx_series_t *w = &o->waves;
    w->kind = WX_KIND_WAVES;
    w->ncols = 3;
    static const uint16_t ws[3] = { 100, 1, 10 };
    memcpy(w->scale, ws, sizeof ws);
    w->analysis_utc = f->analysis_utc;
    w->n = 44;
    for (int i = 0; i < w->n; i++) {
        w->rows[i].t = h0 + (uint32_t)i * 3600u;
        w->rows[i].v[0] = (int16_t)lround((0.4 + f->rows[i].v[0] / 10.0 / 0.5144 / 22.0) * 100.0);
        w->rows[i].v[1] = 215;
        w->rows[i].v[2] = 40;
    }
    o->forecast_fetch_utc = o->waves_fetch_utc = o->obs_fetch_utc = o->warn_fetch_utc = utc - 900u;
    o->last_ok_utc = o->last_attempt_utc = utc - 900u;
    o->next_fetch_utc = utc + 900u;
    o->fetches = o->fetches_ok = 3;
    o->bytes = 53000;
    o->duration_ms = 11000;
    o->rssi = -55;
    o->n_req = o->n_req_ok = 10;
    o->n_warn = 1;
    o->n_sea_total = 2;
    wx_cap_t *c = &o->warn[0];
    c->sea = true;
    c->nearest = true;
    snprintf(c->headline, sizeof c->headline, "Gale \xC2\xB7 W Gulf of Finland \xC2\xB7 SW 15-20 m/s from 21:00");
    c->onset_utc = utc - 20u * 60u;
    c->expires_utc = utc + 36000u;
    c->near_km = 5.7f;
    snprintf(c->near_name, sizeof c->near_name, "West Gulf of Finland");
    static const struct { const char *n; float d; uint16_t b; int ws, wg, wd, t, p; } S[] = {
        { "Tv\xC3\xA4rminne", 10, 262, 53, 78, 205, 74, 10130 }, { "Jakobramsj\xC3\xB6", 16, 248, 62, 87, 95, 70, 10131 },
        { "B\xC3\xA5gask\xC3\xA4r", 17, 253, 56, 82, 110, 71, 10128 }, { "Russar\xC3\xB6", 19, 260, 56, 82, 222, 75, 10127 },
        { "Tulliniemi", 19, 266, 51, 77, 228, 69, 10129 }, { "Porla", 18, 250, 28, 56, 40, 66, 10126 },
    };
    wx_obs_t *ob = &o->obs;
    ob->n = 6;
    ob->n_total = 8;
    ob->radius_nm = 25;
    ob->obs_utc = utc - 17u * 60u;
    for (int i = 0; i < 6; i++) {
        wx_obs_station_t *st = &ob->st[i];
        snprintf(st->name, sizeof st->name, "%s", S[i].n);
        st->dist_nm = S[i].d;
        st->bearing = S[i].b;
        st->v[WX_OB_WS] = (int16_t)S[i].ws;
        st->v[WX_OB_WG] = (int16_t)S[i].wg;
        st->v[WX_OB_WD] = (int16_t)S[i].wd;
        st->v[WX_OB_TEMP] = (int16_t)S[i].t;
        st->v[WX_OB_PRES] = (int16_t)S[i].p;
    }
    snprintf(o->status, sizeof o->status, "OK");
    return true;
}
