/**
 * PGN decoders. Field offsets, widths, resolutions and signedness come from
 * canboat 9.2.0 (docs/canboat.json); offsets below are in BITS from the start
 * of the payload, exactly as listed there.
 */
#include "n2k_pgn.h"

#include <math.h>
#include <string.h>

#define TWO_PI  (2.0 * ND_PI)

/* ---- Bit access ------------------------------------------------------------------ */

typedef struct {
    const uint8_t *d;
    unsigned       len;   /* bytes */
} rd_t;

static uint64_t mask_bits(unsigned blen)
{
    return blen >= 64 ? ~(uint64_t)0 : (((uint64_t)1 << blen) - 1u);
}

/** Little-endian bit field. A field that lies (partly) beyond the payload reads as all ones. */
static uint64_t get_bits(const rd_t *r, unsigned boff, unsigned blen)
{
    uint64_t v = 0;
    unsigned bit = 0;

    if (boff + blen > r->len * 8u) {
        return mask_bits(blen);
    }
    while (bit < blen) {
        unsigned pos  = boff + bit;
        unsigned sh   = pos & 7u;
        unsigned take = 8u - sh;
        if (take > blen - bit) {
            take = blen - bit;
        }
        v |= (uint64_t)((r->d[pos >> 3] >> sh) & ((1u << take) - 1u)) << bit;
        bit += take;
    }
    return v;
}

static uint8_t get_u8(const rd_t *r, unsigned boff, unsigned blen)
{
    return (uint8_t)get_bits(r, boff, blen);
}

static bool get_flag(const rd_t *r, unsigned boff)
{
    return get_bits(r, boff, 1) != 0;
}

/** Unsigned number * resolution; all ones (not available) and all ones - 1 (error) give NAN. */
static double get_u(const rd_t *r, unsigned boff, unsigned blen, double res)
{
    uint64_t v  = get_bits(r, boff, blen);
    uint64_t mx = mask_bits(blen);

    if (v == mx || (blen >= 8 && v == mx - 1u)) {
        return NAN;
    }
    return (double)v * res;
}

/** Signed number * resolution; 0x7FFF... (not available) and 0x7FFE... (error) give NAN. */
static double get_s(const rd_t *r, unsigned boff, unsigned blen, double res)
{
    uint64_t v = get_bits(r, boff, blen);
    int64_t  s;
    int64_t  mx = (int64_t)(mask_bits(blen) >> 1);

    if (blen < 64 && ((v >> (blen - 1u)) & 1u)) {
        v |= ~mask_bits(blen);
    }
    s = (int64_t)v;
    if (s == mx || (blen >= 8 && s == mx - 1)) {
        return NAN;
    }
    return (double)s * res;
}

/** Unsigned integer with "not available" flag (all ones, or all ones - 1 for >= 8 bits). */
static bool get_uint_valid(const rd_t *r, unsigned boff, unsigned blen, uint32_t *out)
{
    uint64_t v  = get_bits(r, boff, blen);
    uint64_t mx = mask_bits(blen);

    *out = (uint32_t)v;
    return !(v == mx || (blen >= 8 && v == mx - 1u));
}

static double wrap_2pi(double v)
{
    if (isnan(v)) {
        return v;
    }
    v = fmod(v, TWO_PI);
    if (v < 0.0) {
        v += TWO_PI;
    }
    return v;
}

/** Normalise to (-pi, pi]. */
static double wrap_pi(double v)
{
    if (isnan(v)) {
        return v;
    }
    v = wrap_2pi(v);
    if (v > ND_PI) {
        v -= TWO_PI;
    }
    return v;
}

/* ---- Strings ---------------------------------------------------------------------- */

/**
 * Fixed-length string field. Stops at NUL, 0xFF or '@'; trailing spaces are
 * removed; bytes >= 0x80 become '?'. `dst_size` must be >= nbytes + 1.
 */
static void get_str(const rd_t *r, unsigned byte_off, unsigned nbytes, char *dst, size_t dst_size)
{
    size_t n = 0;

    for (unsigned i = 0; i < nbytes && n + 1 < dst_size; i++) {
        uint8_t c;
        if (byte_off + i >= r->len) {
            break;
        }
        c = r->d[byte_off + i];
        if (c == 0x00 || c == 0xFF || c == '@') {
            break;
        }
        dst[n++] = (c >= 0x80 || c < 0x20) ? '?' : (char)c;
    }
    while (n > 0 && dst[n - 1] == ' ') {
        n--;
    }
    dst[n] = '\0';
}

/** STRING_LAU: [total length incl. these two bytes][0 = UTF-16LE, 1 = 8 bit][chars...]. */
static void get_str_lau(const rd_t *r, unsigned byte_off, char *dst, size_t dst_size)
{
    size_t n = 0;

    dst[0] = '\0';
    if (byte_off + 2 > r->len) {
        return;
    }
    unsigned total = r->d[byte_off];
    unsigned ctrl  = r->d[byte_off + 1];
    if (total < 2 || total == 0xFF) {
        return;
    }
    unsigned avail = r->len - byte_off;
    if (total > avail) {
        total = avail;
    }
    unsigned step = (ctrl == 0) ? 2u : 1u;
    for (unsigned i = 2; i + step <= total && n + 1 < dst_size; i += step) {
        uint8_t c = r->d[byte_off + i];
        if (step == 2 && r->d[byte_off + i + 1] != 0) {
            c = '?';
        }
        if (c == 0x00 || c == 0xFF || c == '@') {
            break;
        }
        dst[n++] = (c >= 0x80 || c < 0x20) ? '?' : (char)c;
    }
    while (n > 0 && dst[n - 1] == ' ') {
        n--;
    }
    dst[n] = '\0';
}

/* ---- Time ------------------------------------------------------------------------- */

nd_utc_ms_t n2k_utc_from_days_seconds(uint32_t days, double seconds)
{
    return (nd_utc_ms_t)days * 86400000LL + (nd_utc_ms_t)llround(seconds * 1000.0);
}

/** DATE (days since 1970, 16 bit) + TIME (0.1 ms, 32 bit) -> UTC ms. */
static bool get_utc(const rd_t *r, unsigned date_boff, unsigned time_boff, nd_utc_ms_t *out)
{
    uint32_t days, tod;

    *out = 0;
    if (!get_uint_valid(r, date_boff, 16, &days)) {
        return false;
    }
    if (get_bits(r, time_boff, 32) == 0xFFFFFFFFu) {
        return false;
    }
    tod = (uint32_t)get_bits(r, time_boff, 32);
    if (tod > 864000000u) {         /* more than 86400 s: not a time of day */
        return false;
    }
    *out = (nd_utc_ms_t)days * 86400000LL + (nd_utc_ms_t)((tod + 5u) / 10u);
    return true;
}

/* ---- Small decoders ---------------------------------------------------------------- */

static double lat_ok(double v)
{
    return (!isnan(v) && fabs(v) <= 90.0) ? v : NAN;
}

static double lon_ok(double v)
{
    return (!isnan(v) && fabs(v) <= 180.0) ? v : NAN;
}

/** Length/beam in 0.1 m: 0 is "not available" in AIS. */
static double get_dim(const rd_t *r, unsigned boff)
{
    double v = get_u(r, boff, 16, 0.1);
    return (isnan(v) || v <= 0.0) ? NAN : v;
}

static bool mmsi_ok(uint32_t m)
{
    return m != 0 && m < 0xFFFFFFFDu;
}

static n2k_dir_ref_t dir_ref(uint8_t v)
{
    return (n2k_dir_ref_t)(v & 3u);
}

static nd_err_t dec_system_time(const rd_t *r, n2k_system_time_t *o)
{
    if (r->len < 8) return ND_ERR_FORMAT;
    o->sid         = get_u8(r, 0, 8);
    o->time_source = get_u8(r, 8, 4);
    o->utc_valid   = get_utc(r, 16, 32, &o->utc_ms);
    return ND_OK;
}

static nd_err_t dec_heartbeat(const rd_t *r, n2k_heartbeat_t *o)
{
    if (r->len < 4) return ND_ERR_FORMAT;
    o->interval_s        = get_u(r, 0, 16, 0.001);
    o->sequence          = get_u8(r, 16, 8);
    o->controller1_state = get_u8(r, 24, 2);
    o->controller2_state = get_u8(r, 26, 2);
    o->equipment_status  = get_u8(r, 28, 2);
    return ND_OK;
}

static nd_err_t dec_product_info(const rd_t *r, n2k_product_info_t *o)
{
    uint32_t pc;

    if (r->len < 4) return ND_ERR_FORMAT;
    o->n2k_version         = get_u(r, 0, 16, 0.001);
    o->product_code_valid  = get_uint_valid(r, 16, 16, &pc);
    o->product_code        = (uint16_t)pc;
    get_str(r, 4,   32, o->model_id,         N2K_STR_MAX);
    get_str(r, 36,  32, o->software_version, N2K_STR_MAX);
    get_str(r, 68,  32, o->model_version,    N2K_STR_MAX);
    get_str(r, 100, 32, o->serial,           N2K_STR_MAX);
    o->certification_level = get_u8(r, 1056, 8);
    o->load_equivalency    = get_u8(r, 1064, 8);
    return ND_OK;
}

static nd_err_t dec_heading(const rd_t *r, n2k_heading_t *o)
{
    if (r->len < 8) return ND_ERR_FORMAT;
    o->sid           = get_u8(r, 0, 8);
    o->heading_rad   = wrap_2pi(get_u(r, 8, 16, 1e-4));
    o->deviation_rad = get_s(r, 24, 16, 1e-4);
    o->variation_rad = get_s(r, 40, 16, 1e-4);
    o->reference     = dir_ref(get_u8(r, 56, 2));
    return ND_OK;
}

static nd_err_t dec_rot(const rd_t *r, n2k_rot_t *o)
{
    if (r->len < 5) return ND_ERR_FORMAT;
    o->sid       = get_u8(r, 0, 8);
    o->rate_rads = get_s(r, 8, 32, 3.125e-8);
    return ND_OK;
}

static nd_err_t dec_attitude(const rd_t *r, n2k_attitude_t *o)
{
    if (r->len < 7) return ND_ERR_FORMAT;
    o->sid       = get_u8(r, 0, 8);
    o->yaw_rad   = get_s(r, 8, 16, 1e-4);
    o->pitch_rad = get_s(r, 24, 16, 1e-4);
    o->roll_rad  = get_s(r, 40, 16, 1e-4);
    return ND_OK;
}

static nd_err_t dec_variation(const rd_t *r, n2k_variation_t *o)
{
    uint32_t age;

    if (r->len < 6) return ND_ERR_FORMAT;
    o->sid           = get_u8(r, 0, 8);
    o->source        = get_u8(r, 8, 4);
    o->age_valid     = get_uint_valid(r, 16, 16, &age);
    o->age_days      = (uint16_t)age;
    o->variation_rad = get_s(r, 32, 16, 1e-4);
    return ND_OK;
}

static nd_err_t dec_speed(const rd_t *r, n2k_speed_t *o)
{
    uint8_t t;

    if (r->len < 6) return ND_ERR_FORMAT;
    o->sid       = get_u8(r, 0, 8);
    o->stw_mps   = get_u(r, 8, 16, 0.01);
    o->sog_mps   = get_u(r, 24, 16, 0.01);
    t            = get_u8(r, 40, 8);
    o->type      = (t <= N2K_SPEED_ELECTRO_MAG) ? (n2k_speed_type_t)t : N2K_SPEED_TYPE_NA;
    o->direction = get_u8(r, 48, 4);
    return ND_OK;
}

static nd_err_t dec_depth(const rd_t *r, n2k_depth_t *o)
{
    if (r->len < 5) return ND_ERR_FORMAT;
    o->sid      = get_u8(r, 0, 8);
    o->depth_m  = get_u(r, 8, 32, 0.01);
    o->offset_m = get_s(r, 40, 16, 0.001);
    o->range_m  = get_u(r, 56, 8, 10.0);
    return ND_OK;
}

static nd_err_t dec_dist_log(const rd_t *r, n2k_dist_log_t *o)
{
    if (r->len < 10) return ND_ERR_FORMAT;
    o->utc_valid = get_utc(r, 0, 16, &o->utc_ms);
    o->total_m   = get_u(r, 48, 32, 1.0);
    o->trip_m    = get_u(r, 80, 32, 1.0);
    return ND_OK;
}

static nd_err_t dec_pos_rapid(const rd_t *r, n2k_pos_rapid_t *o)
{
    if (r->len < 8) return ND_ERR_FORMAT;
    o->lat_deg = lat_ok(get_s(r, 0, 32, 1e-7));
    o->lon_deg = lon_ok(get_s(r, 32, 32, 1e-7));
    return ND_OK;
}

static nd_err_t dec_cog_sog(const rd_t *r, n2k_cog_sog_t *o)
{
    if (r->len < 6) return ND_ERR_FORMAT;
    o->sid           = get_u8(r, 0, 8);
    o->cog_reference = dir_ref(get_u8(r, 8, 2));
    o->cog_rad       = wrap_2pi(get_u(r, 16, 16, 1e-4));
    o->sog_mps       = get_u(r, 32, 16, 0.01);
    return ND_OK;
}

static nd_err_t dec_gnss_pos(const rd_t *r, n2k_gnss_pos_t *o)
{
    uint32_t v;

    if (r->len < 33) return ND_ERR_FORMAT;
    o->sid        = get_u8(r, 0, 8);
    o->utc_valid  = get_utc(r, 8, 24, &o->utc_ms);
    o->lat_deg    = lat_ok(get_s(r, 56, 64, 1e-16));
    o->lon_deg    = lon_ok(get_s(r, 120, 64, 1e-16));
    o->altitude_m = get_s(r, 184, 64, 1e-6);
    o->gnss_type  = get_u8(r, 248, 4);
    o->method     = get_u8(r, 252, 4);
    o->has_fix    = (o->method >= N2K_GNSS_FIX && o->method <= N2K_GNSS_RTK_FLOAT);
    o->integrity  = get_u8(r, 256, 2);
    o->sats_valid = get_uint_valid(r, 264, 8, &v);
    o->sats       = (uint8_t)v;
    o->hdop       = get_s(r, 272, 16, 0.01);
    o->pdop       = get_s(r, 288, 16, 0.01);
    o->geoid_sep_m = get_s(r, 304, 32, 0.01);
    o->ref_stations_valid = get_uint_valid(r, 336, 8, &v);
    o->ref_stations = (uint8_t)v;
    o->dgnss_age_s = get_u(r, 360, 16, 0.01);
    return ND_OK;
}

static nd_err_t dec_gnss_dops(const rd_t *r, n2k_gnss_dops_t *o)
{
    if (r->len < 8) return ND_ERR_FORMAT;
    o->sid          = get_u8(r, 0, 8);
    o->desired_mode = get_u8(r, 8, 3);
    o->actual_mode  = get_u8(r, 11, 3);
    o->hdop         = get_s(r, 16, 16, 0.01);
    o->vdop         = get_s(r, 32, 16, 0.01);
    o->tdop         = get_s(r, 48, 16, 0.01);
    return ND_OK;
}

static nd_err_t dec_gnss_sats(const rd_t *r, n2k_gnss_sats_t *o)
{
    uint32_t inview;
    unsigned avail, n;
    double   sum = 0.0;

    if (r->len < 3) return ND_ERR_FORMAT;
    o->sid           = get_u8(r, 0, 8);
    o->in_view_valid = get_uint_valid(r, 16, 8, &inview);
    o->sats_in_view  = (uint8_t)inview;

    avail = (r->len - 3u) / 12u;
    n = avail;
    if (o->in_view_valid && inview < n) {
        n = inview;
    }
    if (n > N2K_MAX_SATS) {
        n = N2K_MAX_SATS;
    }
    o->count       = (uint8_t)n;
    o->snr_min_db  = NAN;
    o->snr_max_db  = NAN;
    o->snr_mean_db = NAN;

    for (unsigned i = 0; i < n; i++) {
        unsigned b = 24u + 96u * i;
        n2k_gnss_sat_t *s = &o->sat[i];
        s->prn           = get_u8(r, b, 8);
        s->elevation_rad = get_s(r, b + 8, 16, 1e-4);
        s->azimuth_rad   = get_u(r, b + 24, 16, 1e-4);
        s->snr_db        = get_s(r, b + 40, 16, 0.01);
        s->status        = get_u8(r, b + 88, 4);
        s->system        = get_u8(r, b + 92, 4);
        if (s->status == 2 || s->status == 5) {
            o->n_used++;
        }
        if (!isnan(s->snr_db)) {
            if (o->n_snr == 0 || s->snr_db < o->snr_min_db) o->snr_min_db = s->snr_db;
            if (o->n_snr == 0 || s->snr_db > o->snr_max_db) o->snr_max_db = s->snr_db;
            sum += s->snr_db;
            o->n_snr++;
        }
    }
    if (o->n_snr > 0) {
        o->snr_mean_db = sum / o->n_snr;
    }
    return ND_OK;
}

static nd_err_t dec_wind(const rd_t *r, n2k_wind_t *o)
{
    uint8_t ref;
    double  a;

    if (r->len < 6) return ND_ERR_FORMAT;
    o->sid       = get_u8(r, 0, 8);
    o->speed_mps = get_u(r, 8, 16, 0.01);
    ref          = get_u8(r, 40, 3);
    o->reference = (ref <= N2K_WIND_TRUE_WATER) ? (n2k_wind_ref_t)ref : N2K_WIND_REF_NA;
    a            = get_u(r, 24, 16, 1e-4);
    o->angle_relative = (o->reference == N2K_WIND_APPARENT || o->reference == N2K_WIND_TRUE_BOAT ||
                         o->reference == N2K_WIND_TRUE_WATER);
    o->angle_rad = o->angle_relative ? wrap_pi(a) : wrap_2pi(a);
    return ND_OK;
}

static nd_err_t dec_env_old(const rd_t *r, n2k_env_old_t *o)
{
    if (r->len < 7) return ND_ERR_FORMAT;
    o->sid          = get_u8(r, 0, 8);
    o->water_temp_k = get_u(r, 8, 16, 0.01);
    o->air_temp_k   = get_u(r, 24, 16, 0.01);
    o->pressure_pa  = get_u(r, 40, 16, 100.0);
    return ND_OK;
}

static nd_err_t dec_env(const rd_t *r, n2k_env_t *o)
{
    if (r->len < 8) return ND_ERR_FORMAT;
    o->sid                = get_u8(r, 0, 8);
    o->temperature_source = get_u8(r, 8, 6);
    o->humidity_source    = get_u8(r, 14, 2);
    o->temperature_k      = get_u(r, 16, 16, 0.01);
    o->humidity_pct       = get_s(r, 32, 16, 0.004);
    o->pressure_pa        = get_u(r, 48, 16, 100.0);
    return ND_OK;
}

static nd_err_t dec_temperature(const rd_t *r, uint32_t pgn, n2k_temperature_t *o)
{
    if (r->len < 6) return ND_ERR_FORMAT;
    o->sid      = get_u8(r, 0, 8);
    o->instance = get_u8(r, 8, 8);
    o->source   = get_u8(r, 16, 8);
    if (pgn == 130316) {
        o->temperature_k     = get_u(r, 24, 24, 0.001);
        o->set_temperature_k = get_u(r, 48, 16, 0.1);
    } else {
        o->temperature_k     = get_u(r, 24, 16, 0.01);
        o->set_temperature_k = get_u(r, 40, 16, 0.01);
    }
    return ND_OK;
}

static nd_err_t dec_pressure(const rd_t *r, n2k_pressure_t *o)
{
    if (r->len < 7) return ND_ERR_FORMAT;
    o->sid         = get_u8(r, 0, 8);
    o->instance    = get_u8(r, 8, 8);
    o->source      = get_u8(r, 16, 8);
    o->pressure_pa = get_s(r, 24, 32, 0.1);
    return ND_OK;
}

/* ---- AIS --------------------------------------------------------------------------- */

static nd_err_t dec_ais_pos(const rd_t *r, uint32_t pgn, n2k_ais_pos_t *o)
{
    uint32_t mmsi;
    uint32_t v;
    bool     mmsi_valid;

    o->length_m = o->beam_m = o->ref_stbd_m = o->ref_bow_m = NAN;
    o->rot_rads = NAN;

    if (pgn == 129038)      { if (r->len < 26) return ND_ERR_FORMAT; o->cls = N2K_AIS_CLASS_A; }
    else if (pgn == 129039) { if (r->len < 23) return ND_ERR_FORMAT; o->cls = N2K_AIS_CLASS_B; }
    else                    { if (r->len < 32) return ND_ERR_FORMAT; o->cls = N2K_AIS_CLASS_B; }

    o->message_id = get_u8(r, 0, 6);
    o->repeat     = get_u8(r, 6, 2);
    mmsi_valid    = get_uint_valid(r, 8, 32, &mmsi);
    o->mmsi       = mmsi_ok(mmsi) && mmsi_valid ? mmsi : 0;
    o->lon_deg    = lon_ok(get_s(r, 40, 32, 1e-7));
    o->lat_deg    = lat_ok(get_s(r, 72, 32, 1e-7));
    o->accuracy_high = get_flag(r, 104);
    o->raim       = get_flag(r, 105);
    o->timestamp_s = get_u8(r, 106, 6);
    o->cog_rad    = wrap_2pi(get_u(r, 112, 16, 1e-4));
    o->sog_mps    = get_u(r, 128, 16, 0.01);

    if (pgn == 129038) {
        o->heading_rad      = wrap_2pi(get_u(r, 168, 16, 1e-4));
        o->rot_rads         = get_s(r, 184, 16, 3.125e-5);
        v                   = get_u8(r, 200, 4);
        o->nav_status       = (uint8_t)v;
        o->nav_status_valid = (v != 15);
        o->special_maneuver = get_u8(r, 204, 2);
    } else if (pgn == 129039) {
        o->heading_rad = wrap_2pi(get_u(r, 168, 16, 1e-4));
        o->unit_cs     = get_flag(r, 194);
    } else {
        o->ship_type       = get_u8(r, 160, 8);
        o->ship_type_valid = (o->ship_type != 0 && o->ship_type != 0xFF);
        o->heading_rad     = wrap_2pi(get_u(r, 168, 16, 1e-4));
        o->length_m        = get_dim(r, 192);
        o->beam_m          = get_dim(r, 208);
        o->ref_stbd_m      = get_u(r, 224, 16, 0.1);
        o->ref_bow_m       = get_u(r, 240, 16, 0.1);
        get_str(r, 32, 20, o->name, N2K_AIS_NAME_MAX);
    }
    return mmsi_valid && o->mmsi != 0 ? ND_OK : ND_ERR_RANGE;
}

static nd_err_t dec_ais_aton(const rd_t *r, n2k_ais_aton_t *o)
{
    uint32_t mmsi;
    bool     mmsi_valid;

    if (r->len < 24) return ND_ERR_FORMAT;
    mmsi_valid     = get_uint_valid(r, 8, 32, &mmsi);
    o->mmsi        = mmsi_ok(mmsi) && mmsi_valid ? mmsi : 0;
    o->lon_deg     = lon_ok(get_s(r, 40, 32, 1e-7));
    o->lat_deg     = lat_ok(get_s(r, 72, 32, 1e-7));
    o->accuracy_high = get_flag(r, 104);
    o->raim        = get_flag(r, 105);
    o->timestamp_s = get_u8(r, 106, 6);
    o->length_m    = get_dim(r, 112);
    o->beam_m      = get_dim(r, 128);
    o->ref_stbd_m  = get_u(r, 144, 16, 0.1);
    o->ref_north_m = get_u(r, 160, 16, 0.1);
    o->aton_type   = get_u8(r, 176, 5);
    o->off_position = get_flag(r, 181);
    o->virtual_aton = get_flag(r, 182);
    o->assigned_mode = get_flag(r, 183);
    get_str_lau(r, 26, o->name, N2K_AIS_ATON_NAME_MAX);
    return o->mmsi != 0 ? ND_OK : ND_ERR_RANGE;
}

static nd_err_t dec_ais_utc(const rd_t *r, n2k_ais_utc_t *o)
{
    uint32_t mmsi;
    bool     mmsi_valid;

    if (r->len < 23) return ND_ERR_FORMAT;
    mmsi_valid     = get_uint_valid(r, 8, 32, &mmsi);
    o->mmsi        = mmsi_ok(mmsi) && mmsi_valid ? mmsi : 0;
    o->lon_deg     = lon_ok(get_s(r, 40, 32, 1e-7));
    o->lat_deg     = lat_ok(get_s(r, 72, 32, 1e-7));
    o->accuracy_high = get_flag(r, 104);
    o->raim        = get_flag(r, 105);
    o->utc_valid   = get_utc(r, 168, 112, &o->utc_ms);
    o->gnss_type   = get_u8(r, 188, 4);
    return o->mmsi != 0 ? ND_OK : ND_ERR_RANGE;
}

static nd_err_t dec_ais_static(const rd_t *r, uint32_t pgn, n2k_ais_static_t *o)
{
    uint32_t mmsi, imo;
    bool     mmsi_valid;

    o->length_m = o->beam_m = o->ref_stbd_m = o->ref_bow_m = o->draft_m = NAN;

    if (pgn == 129794)      { if (r->len < 53) return ND_ERR_FORMAT; }
    else if (pgn == 129809) { if (r->len < 25) return ND_ERR_FORMAT; }
    else                    { if (r->len < 28) return ND_ERR_FORMAT; }

    o->message_id = get_u8(r, 0, 6);
    mmsi_valid    = get_uint_valid(r, 8, 32, &mmsi);
    o->mmsi       = mmsi_ok(mmsi) && mmsi_valid ? mmsi : 0;

    if (pgn == 129794) {
        o->cls = N2K_AIS_CLASS_A;
        o->imo = get_uint_valid(r, 40, 32, &imo) ? imo : 0;
        get_str(r, 9, 7, o->call_sign, N2K_AIS_CALL_MAX);
        get_str(r, 16, 20, o->name, N2K_AIS_NAME_MAX);
        o->ship_type       = get_u8(r, 288, 8);
        o->ship_type_valid = (o->ship_type != 0 && o->ship_type != 0xFF);
        o->length_m        = get_dim(r, 296);
        o->beam_m          = get_dim(r, 312);
        o->ref_stbd_m      = get_u(r, 328, 16, 0.1);
        o->ref_bow_m       = get_u(r, 344, 16, 0.1);
        o->eta_valid       = get_utc(r, 360, 376, &o->eta_utc_ms);
        o->draft_m         = get_u(r, 408, 16, 0.01);
        get_str(r, 53, 20, o->destination, N2K_AIS_DEST_MAX);
    } else if (pgn == 129809) {
        o->cls = N2K_AIS_CLASS_B;
        get_str(r, 5, 20, o->name, N2K_AIS_NAME_MAX);
    } else {
        o->cls = N2K_AIS_CLASS_B;
        o->ship_type       = get_u8(r, 40, 8);
        o->ship_type_valid = (o->ship_type != 0 && o->ship_type != 0xFF);
        get_str(r, 6, 7, o->vendor_id, N2K_AIS_CALL_MAX);
        get_str(r, 13, 7, o->call_sign, N2K_AIS_CALL_MAX);
        o->length_m        = get_dim(r, 160);
        o->beam_m          = get_dim(r, 176);
        o->ref_stbd_m      = get_u(r, 192, 16, 0.1);
        o->ref_bow_m       = get_u(r, 208, 16, 0.1);
        o->mothership_mmsi = get_uint_valid(r, 224, 32, &mmsi) && mmsi_ok(mmsi) ? mmsi : 0;
    }
    return o->mmsi != 0 ? ND_OK : ND_ERR_RANGE;
}

/* ---- Dispatch ----------------------------------------------------------------------- */

typedef struct {
    uint32_t    pgn;
    const char *name;
} pgn_name_t;

static const pgn_name_t k_names[] = {
    { 59904,  "ISO Request" },
    { 60928,  "ISO Address Claim" },
    { 126992, "System Time" },
    { 126993, "Heartbeat" },
    { 126996, "Product Information" },
    { 127250, "Vessel Heading" },
    { 127251, "Rate of Turn" },
    { 127257, "Attitude" },
    { 127258, "Magnetic Variation" },
    { 128259, "Speed" },
    { 128267, "Water Depth" },
    { 128275, "Distance Log" },
    { 129025, "Position, Rapid Update" },
    { 129026, "COG & SOG, Rapid Update" },
    { 129029, "GNSS Position Data" },
    { 129038, "AIS Class A Position Report" },
    { 129039, "AIS Class B Position Report" },
    { 129040, "AIS Class B Extended Position Report" },
    { 129041, "AIS Aids to Navigation Report" },
    { 129539, "GNSS DOPs" },
    { 129540, "GNSS Satellites in View" },
    { 129793, "AIS UTC and Date Report" },
    { 129794, "AIS Class A Static and Voyage Data" },
    { 129809, "AIS Class B Static Data Part A" },
    { 129810, "AIS Class B Static Data Part B" },
    { 130306, "Wind Data" },
    { 130310, "Environmental Parameters (obsolete)" },
    { 130311, "Environmental Parameters" },
    { 130312, "Temperature" },
    { 130314, "Actual Pressure" },
    { 130316, "Temperature, Extended Range" },
};

const char *n2k_pgn_name(uint32_t pgn)
{
    for (size_t i = 0; i < sizeof(k_names) / sizeof(k_names[0]); i++) {
        if (k_names[i].pgn == pgn) {
            return k_names[i].name;
        }
    }
    return NULL;
}

bool n2k_pgn_is_decoded(uint32_t pgn)
{
    return n2k_pgn_name(pgn) != NULL;
}

nd_err_t n2k_decode(const n2k_msg_t *msg, n2k_decoded_t *out)
{
    rd_t r;

    if (msg == NULL || out == NULL) {
        return ND_ERR_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->pgn  = msg->id.pgn;
    out->kind = N2K_K_UNKNOWN;
    r.d   = msg->data;
    r.len = msg->len > N2K_MAX_PAYLOAD ? N2K_MAX_PAYLOAD : msg->len;

    nd_err_t e;
    switch (msg->id.pgn) {
    case 59904:
        if (r.len < 3) return ND_ERR_FORMAT;
        out->kind = N2K_K_ISO_REQUEST;
        out->u.iso_request.requested_pgn = (uint32_t)get_bits(&r, 0, 24);
        return ND_OK;
    case 60928:
        if (r.len < 8) return ND_ERR_FORMAT;
        out->kind = N2K_K_ADDRESS_CLAIM;
        out->u.address_claim.name = n2k_name_decode(n2k_name_from_bytes(r.d));
        return ND_OK;
    case 126992: out->kind = N2K_K_SYSTEM_TIME; return dec_system_time(&r, &out->u.system_time);
    case 126993: out->kind = N2K_K_HEARTBEAT;   return dec_heartbeat(&r, &out->u.heartbeat);
    case 126996: out->kind = N2K_K_PRODUCT_INFO; return dec_product_info(&r, &out->u.product_info);
    case 127250: out->kind = N2K_K_HEADING;     return dec_heading(&r, &out->u.heading);
    case 127251: out->kind = N2K_K_ROT;         return dec_rot(&r, &out->u.rot);
    case 127257: out->kind = N2K_K_ATTITUDE;    return dec_attitude(&r, &out->u.attitude);
    case 127258: out->kind = N2K_K_VARIATION;   return dec_variation(&r, &out->u.variation);
    case 128259: out->kind = N2K_K_SPEED;       return dec_speed(&r, &out->u.speed);
    case 128267: out->kind = N2K_K_DEPTH;       return dec_depth(&r, &out->u.depth);
    case 128275: out->kind = N2K_K_DIST_LOG;    return dec_dist_log(&r, &out->u.dist_log);
    case 129025: out->kind = N2K_K_POS_RAPID;   return dec_pos_rapid(&r, &out->u.pos_rapid);
    case 129026: out->kind = N2K_K_COG_SOG;     return dec_cog_sog(&r, &out->u.cog_sog);
    case 129029: out->kind = N2K_K_GNSS_POS;    return dec_gnss_pos(&r, &out->u.gnss_pos);
    case 129539: out->kind = N2K_K_GNSS_DOPS;   return dec_gnss_dops(&r, &out->u.gnss_dops);
    case 129540: out->kind = N2K_K_GNSS_SATS;   return dec_gnss_sats(&r, &out->u.gnss_sats);
    case 129038:
    case 129039:
    case 129040:
        out->kind = N2K_K_AIS_POS;
        e = dec_ais_pos(&r, msg->id.pgn, &out->u.ais_pos);
        return e;
    case 129041: out->kind = N2K_K_AIS_ATON;    return dec_ais_aton(&r, &out->u.ais_aton);
    case 129793: out->kind = N2K_K_AIS_UTC;     return dec_ais_utc(&r, &out->u.ais_utc);
    case 129794:
    case 129809:
    case 129810:
        out->kind = N2K_K_AIS_STATIC;
        return dec_ais_static(&r, msg->id.pgn, &out->u.ais_static);
    case 130306: out->kind = N2K_K_WIND;        return dec_wind(&r, &out->u.wind);
    case 130310: out->kind = N2K_K_ENV_OLD;     return dec_env_old(&r, &out->u.env_old);
    case 130311: out->kind = N2K_K_ENV;         return dec_env(&r, &out->u.env);
    case 130312:
    case 130316:
        out->kind = N2K_K_TEMPERATURE;
        return dec_temperature(&r, msg->id.pgn, &out->u.temperature);
    case 130314: out->kind = N2K_K_PRESSURE;    return dec_pressure(&r, &out->u.pressure);
    default:
        return ND_ERR_NOT_FOUND;
    }
}
