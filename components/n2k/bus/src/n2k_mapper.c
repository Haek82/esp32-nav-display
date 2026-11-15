#include "n2k_mapper.h"

#include <math.h>

typedef struct {
    n2k_mapper_t *m;
    nd_src_t      src;
    nd_time_ms_t  now;
    int           n;
} ctx_t;

static void put(ctx_t *c, nd_field_t f, double v)
{
    if (isnan(v)) {
        return;
    }
    bd_set(f, v, c->src, c->now);
    c->n++;
    c->m->fields_set++;
}

static void map_wind(ctx_t *c, const n2k_wind_t *w)
{
    switch (w->reference) {
    case N2K_WIND_APPARENT:
        put(c, ND_F_AWA, w->angle_rad);
        put(c, ND_F_AWS, w->speed_mps);
        break;
    case N2K_WIND_TRUE_BOAT:
    case N2K_WIND_TRUE_WATER:
        put(c, ND_F_TWA_EXT, w->angle_rad);
        put(c, ND_F_TWS_EXT, w->speed_mps);
        break;
    case N2K_WIND_TRUE_NORTH:
        put(c, ND_F_TWD_EXT, w->angle_rad);
        put(c, ND_F_GWD_EXT, w->angle_rad);
        put(c, ND_F_GWS_EXT, w->speed_mps);
        break;
    case N2K_WIND_MAGNETIC:
        put(c, ND_F_GWS_EXT, w->speed_mps);
        break;
    default:
        break;
    }
}

static void map_temperature(ctx_t *c, uint8_t source, double k)
{
    if (source == 0) {
        put(c, ND_F_WATER_TEMP, k);
    } else if (source == 1) {
        put(c, ND_F_AIR_TEMP, k);
    }
}

void n2k_mapper_init(n2k_mapper_t *m, n2k_ais_fn ais_fn, void *ais_ctx)
{
    m->ais_fn     = ais_fn;
    m->ais_ctx    = ais_ctx;
    m->fields_set = 0;
    m->ais_msgs   = 0;
}

static void ais_out(n2k_mapper_t *m, const n2k_decoded_t *d, nd_src_t src, nd_time_ms_t now)
{
    m->ais_msgs++;
    if (m->ais_fn != NULL) {
        m->ais_fn(d, src, now, m->ais_ctx);
    }
}

int n2k_mapper_apply(n2k_mapper_t *m, const n2k_decoded_t *d, nd_src_t src, nd_time_ms_t now)
{
    ctx_t c = { m, src, now, 0 };

    switch (d->kind) {
    case N2K_K_SYSTEM_TIME:
        if (d->u.system_time.utc_valid) {
            put(&c, ND_F_N2K_SYS_UTC, (double)d->u.system_time.utc_ms);
        }
        break;
    case N2K_K_HEADING:
        if (d->u.heading.reference == N2K_DIR_MAGNETIC) {
            put(&c, ND_F_HDG_MAG, d->u.heading.heading_rad);
        } else if (d->u.heading.reference == N2K_DIR_TRUE) {
            put(&c, ND_F_HDG_TRUE_SENSOR, d->u.heading.heading_rad);
        }
        put(&c, ND_F_DEVIATION_SENSOR, d->u.heading.deviation_rad);
        put(&c, ND_F_VARIATION_SENSOR, d->u.heading.variation_rad);
        break;
    case N2K_K_ROT:
        put(&c, ND_F_ROT, d->u.rot.rate_rads);
        break;
    case N2K_K_ATTITUDE:
        put(&c, ND_F_ROLL, d->u.attitude.roll_rad);
        put(&c, ND_F_PITCH, d->u.attitude.pitch_rad);
        break;
    case N2K_K_VARIATION:
        put(&c, ND_F_VARIATION_SENSOR, d->u.variation.variation_rad);
        break;
    case N2K_K_SPEED:
        put(&c, ND_F_STW, d->u.speed.stw_mps);
        break;
    case N2K_K_DEPTH:
        put(&c, ND_F_DEPTH_TRANSDUCER, d->u.depth.depth_m);
        put(&c, ND_F_DEPTH_OFFSET_SENSOR, d->u.depth.offset_m);
        break;
    case N2K_K_DIST_LOG:
        put(&c, ND_F_LOG_TOTAL, d->u.dist_log.total_m);
        put(&c, ND_F_LOG_TRIP, d->u.dist_log.trip_m);
        break;
    case N2K_K_POS_RAPID:
        if (!isnan(d->u.pos_rapid.lat_deg) && !isnan(d->u.pos_rapid.lon_deg)) {
            put(&c, ND_F_GNSS_LAT, d->u.pos_rapid.lat_deg);
            put(&c, ND_F_GNSS_LON, d->u.pos_rapid.lon_deg);
        }
        break;
    case N2K_K_COG_SOG:
        if (d->u.cog_sog.cog_reference == N2K_DIR_TRUE) {
            put(&c, ND_F_GNSS_COG, d->u.cog_sog.cog_rad);
        }
        put(&c, ND_F_GNSS_SOG, d->u.cog_sog.sog_mps);
        break;
    case N2K_K_GNSS_POS: {
        const n2k_gnss_pos_t *g = &d->u.gnss_pos;
        if (!isnan(g->lat_deg) && !isnan(g->lon_deg)) {
            put(&c, ND_F_GNSS_LAT, g->lat_deg);
            put(&c, ND_F_GNSS_LON, g->lon_deg);
        }
        if (g->method <= (uint8_t)N2K_GNSS_SIMULATE) {
            put(&c, ND_F_GNSS_FIX_TYPE, (double)g->method);
        }
        if (g->sats_valid) {
            put(&c, ND_F_GNSS_SATS, (double)g->sats);
        }
        put(&c, ND_F_GNSS_HDOP, g->hdop);
        put(&c, ND_F_GNSS_PDOP, g->pdop);
        put(&c, ND_F_GNSS_ALT, g->altitude_m);
        if (g->utc_valid) {
            put(&c, ND_F_GNSS_UTC, (double)g->utc_ms);
        }
        break;
    }
    case N2K_K_GNSS_DOPS:
        put(&c, ND_F_GNSS_HDOP, d->u.gnss_dops.hdop);
        break;
    case N2K_K_GNSS_SATS:
        if (d->u.gnss_sats.in_view_valid) {
            put(&c, ND_F_GNSS_SATS_VIEW, (double)d->u.gnss_sats.sats_in_view);
        }
        if (d->u.gnss_sats.n_snr > 0) {
            put(&c, ND_F_GNSS_SNR_MIN, d->u.gnss_sats.snr_min_db);
            put(&c, ND_F_GNSS_SNR_MAX, d->u.gnss_sats.snr_max_db);
        }
        break;
    case N2K_K_WIND:
        map_wind(&c, &d->u.wind);
        break;
    case N2K_K_ENV_OLD:
        put(&c, ND_F_WATER_TEMP, d->u.env_old.water_temp_k);
        put(&c, ND_F_AIR_TEMP, d->u.env_old.air_temp_k);
        put(&c, ND_F_PRESSURE, d->u.env_old.pressure_pa);
        break;
    case N2K_K_ENV:
        map_temperature(&c, d->u.env.temperature_source, d->u.env.temperature_k);
        put(&c, ND_F_PRESSURE, d->u.env.pressure_pa);
        break;
    case N2K_K_TEMPERATURE:
        map_temperature(&c, d->u.temperature.source, d->u.temperature.temperature_k);
        break;
    case N2K_K_PRESSURE:
        if (d->u.pressure.source == 0) {     /* atmospheric */
            put(&c, ND_F_PRESSURE, d->u.pressure.pressure_pa);
        }
        break;
    case N2K_K_AIS_UTC:
        if (d->u.ais_utc.utc_valid) {
            put(&c, ND_F_AIS_BASE_UTC, (double)d->u.ais_utc.utc_ms);
        }
        ais_out(m, d, src, now);
        break;
    case N2K_K_AIS_POS:
    case N2K_K_AIS_ATON:
    case N2K_K_AIS_STATIC:
        ais_out(m, d, src, now);
        break;
    default:
        break;
    }
    return c.n;
}
