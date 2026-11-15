#include "n2k_monitor.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "n2k_fastpacket.h"
#include "n2k_pgn.h"

void n2k_mon_init(n2k_monitor_t *m)
{
    memset(m, 0, sizeof *m);
}

static void rate_close(n2k_mon_entry_t *e, nd_time_ms_t now)
{
    if (now >= e->win_start && now - e->win_start >= N2K_MON_WINDOW_MS) {
        e->rate_hz   = (float)((double)e->win_count * 1000.0 / (double)(now - e->win_start));
        e->win_count = 0;
        e->win_start = now;
    }
}

void n2k_mon_update(n2k_monitor_t *m, const n2k_msg_t *msg, nd_time_ms_t now)
{
    n2k_mon_entry_t *e = NULL;
    int free_i = -1, oldest = 0;

    for (int i = 0; i < N2K_MON_MAX; i++) {
        n2k_mon_entry_t *c = &m->e[i];
        if (!c->used) {
            if (free_i < 0) {
                free_i = i;
            }
            continue;
        }
        if (c->pgn == msg->id.pgn && c->src == msg->id.source) {
            e = c;
            break;
        }
        if (c->last_ms < m->e[oldest].last_ms || !m->e[oldest].used) {
            oldest = i;
        }
    }
    if (e == NULL) {
        if (free_i >= 0) {
            e = &m->e[free_i];
            m->count++;
        } else {
            e = &m->e[oldest];
            m->evicted++;
        }
        memset(e, 0, sizeof *e);
        e->used     = true;
        e->pgn      = msg->id.pgn;
        e->src      = msg->id.source;
        e->first_ms = now;
        e->win_start = now;
    } else {
        e->interval_ms = (uint32_t)(now >= e->last_ms ? now - e->last_ms : 0);
    }
    e->dest        = msg->id.dest;
    e->priority    = msg->id.priority;
    e->fast_packet = n2k_pgn_is_fast_packet(msg->id.pgn);
    e->decodable   = n2k_pgn_is_decoded(msg->id.pgn);
    e->len         = msg->len;
    memcpy(e->data, msg->data, msg->len);
    e->count++;
    e->last_ms = now;
    e->win_count++;
    rate_close(e, now);
}

void n2k_mon_tick(n2k_monitor_t *m, nd_time_ms_t now)
{
    for (int i = 0; i < N2K_MON_MAX; i++) {
        if (m->e[i].used) {
            rate_close(&m->e[i], now);
        }
    }
}

const n2k_mon_entry_t *n2k_mon_find(const n2k_monitor_t *m, uint32_t pgn, uint8_t src)
{
    for (int i = 0; i < N2K_MON_MAX; i++) {
        if (m->e[i].used && m->e[i].pgn == pgn && m->e[i].src == src) {
            return &m->e[i];
        }
    }
    return NULL;
}

const n2k_mon_entry_t *n2k_mon_at(const n2k_monitor_t *m, int i)
{
    if (i < 0 || i >= N2K_MON_MAX || !m->e[i].used) {
        return NULL;
    }
    return &m->e[i];
}

size_t n2k_mon_hex(const n2k_mon_entry_t *e, char *buf, size_t n)
{
    size_t o = 0;
    if (n == 0) {
        return 0;
    }
    for (int i = 0; i < e->len && o + 3 < n; i++) {
        o += (size_t)snprintf(buf + o, n - o, "%s%02X", i ? " " : "", e->data[i]);
    }
    buf[o] = '\0';
    return o;
}

/* ---- text formatting ------------------------------------------------------------- */

typedef struct {
    char  *b;
    size_t n;
    size_t len;
} sb_t;

static void sb_add(sb_t *s, const char *fmt, ...)
{
    va_list ap;
    if (s->len + 1 >= s->n) {
        return;
    }
    va_start(ap, fmt);
    int w = vsnprintf(s->b + s->len, s->n - s->len, fmt, ap);
    va_end(ap);
    if (w > 0) {
        s->len += (size_t)w;
        if (s->len >= s->n) {
            s->len = s->n - 1;
        }
    }
}

/* number or "--" for NAN */
static void sb_num(sb_t *s, const char *label, const char *fmt, double v, const char *unit)
{
    char t[24];
    if (isnan(v)) {
        snprintf(t, sizeof t, "--");
    } else {
        snprintf(t, sizeof t, fmt, v);
    }
    sb_add(s, "%s%s%s%s ", label, t, unit[0] ? " " : "", unit);
}

#define DEG(x) ((x) * (180.0 / 3.14159265358979323846))
#define KN(x)  ((x) * (3600.0 / 1852.0))

static void civil(int64_t ms, char *out, size_t n)
{
    int64_t days = ms / 86400000;
    int64_t rem  = ms % 86400000;
    if (rem < 0) {
        rem += 86400000;
        days--;
    }
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1;
    int64_t mo = mp < 10 ? mp + 3 : mp - 9;
    if (mo <= 2) {
        y++;
    }
    int sec = (int)(rem / 1000);
    snprintf(out, n, "%04d-%02d-%02d %02d:%02d:%02d", (int)y, (int)mo, (int)d, sec / 3600, (sec / 60) % 60, sec % 60);
}

static const char *wind_ref_text(n2k_wind_ref_t r)
{
    switch (r) {
    case N2K_WIND_TRUE_NORTH: return "true, north";
    case N2K_WIND_MAGNETIC:   return "magnetic";
    case N2K_WIND_APPARENT:   return "apparent";
    case N2K_WIND_TRUE_BOAT:  return "true, boat";
    case N2K_WIND_TRUE_WATER: return "true, water";
    default:                  return "ref n/a";
    }
}

size_t n2k_mon_format(const n2k_mon_entry_t *e, char *buf, size_t n)
{
    if (n == 0) {
        return 0;
    }
    buf[0] = '\0';
    sb_t s = { buf, n, 0 };
    n2k_msg_t msg;
    n2k_decoded_t d;

    memset(&msg, 0, sizeof msg);
    msg.id.pgn    = e->pgn;
    msg.id.source = e->src;
    msg.id.dest   = e->dest;
    msg.len       = e->len;
    memcpy(msg.data, e->data, e->len);

    nd_err_t st = n2k_decode(&msg, &d);
    if (st == ND_ERR_NOT_FOUND) {
        sb_add(&s, "(raw only) %u bytes", (unsigned)e->len);
        return s.len;
    }
    if (st != ND_OK && st != ND_ERR_RANGE) {
        sb_add(&s, "(bad payload) %u bytes", (unsigned)e->len);
        return s.len;
    }
    switch (d.kind) {
    case N2K_K_ISO_REQUEST:
        sb_add(&s, "request PGN %u", (unsigned)d.u.iso_request.requested_pgn);
        break;
    case N2K_K_ADDRESS_CLAIM:
        sb_add(&s, "%s class %u fn %u",
               n2k_manufacturer_name_or_unknown(d.u.address_claim.name.manufacturer_code),
               (unsigned)d.u.address_claim.name.device_class, (unsigned)d.u.address_claim.name.device_function);
        break;
    case N2K_K_SYSTEM_TIME: {
        char t[32] = "--";
        if (d.u.system_time.utc_valid) {
            civil(d.u.system_time.utc_ms, t, sizeof t);
        }
        sb_add(&s, "UTC %s", t);
        break;
    }
    case N2K_K_HEARTBEAT:
        sb_add(&s, "seq %u status %u", (unsigned)d.u.heartbeat.sequence, (unsigned)d.u.heartbeat.equipment_status);
        break;
    case N2K_K_PRODUCT_INFO:
        sb_add(&s, "%s sw %s", d.u.product_info.model_id, d.u.product_info.software_version);
        break;
    case N2K_K_HEADING:
        sb_num(&s, "HDG ", "%.1f", DEG(d.u.heading.heading_rad), "deg");
        sb_add(&s, "%s", d.u.heading.reference == N2K_DIR_MAGNETIC ? "M " : d.u.heading.reference == N2K_DIR_TRUE ? "T " : "");
        sb_num(&s, "dev ", "%.1f", DEG(d.u.heading.deviation_rad), "");
        sb_num(&s, "var ", "%.1f", DEG(d.u.heading.variation_rad), "");
        break;
    case N2K_K_ROT:
        sb_num(&s, "ROT ", "%.1f", DEG(d.u.rot.rate_rads) * 60.0, "deg/min");
        break;
    case N2K_K_ATTITUDE:
        sb_num(&s, "roll ", "%.1f", DEG(d.u.attitude.roll_rad), "deg");
        sb_num(&s, "pitch ", "%.1f", DEG(d.u.attitude.pitch_rad), "deg");
        break;
    case N2K_K_VARIATION:
        sb_num(&s, "variation ", "%.1f", DEG(d.u.variation.variation_rad), "deg");
        break;
    case N2K_K_SPEED:
        sb_num(&s, "STW ", "%.2f", KN(d.u.speed.stw_mps), "kn");
        break;
    case N2K_K_DEPTH:
        sb_num(&s, "depth ", "%.1f", d.u.depth.depth_m, "m");
        sb_num(&s, "offset ", "%.2f", d.u.depth.offset_m, "m");
        break;
    case N2K_K_DIST_LOG:
        sb_num(&s, "total ", "%.1f", d.u.dist_log.total_m / 1852.0, "NM");
        sb_num(&s, "trip ", "%.2f", d.u.dist_log.trip_m / 1852.0, "NM");
        break;
    case N2K_K_POS_RAPID:
        sb_num(&s, "lat ", "%.5f", d.u.pos_rapid.lat_deg, "");
        sb_num(&s, "lon ", "%.5f", d.u.pos_rapid.lon_deg, "");
        break;
    case N2K_K_COG_SOG:
        sb_num(&s, "COG ", "%.1f", DEG(d.u.cog_sog.cog_rad), "deg");
        sb_add(&s, "%s", d.u.cog_sog.cog_reference == N2K_DIR_MAGNETIC ? "M " : "T ");
        sb_num(&s, "SOG ", "%.2f", KN(d.u.cog_sog.sog_mps), "kn");
        break;
    case N2K_K_GNSS_POS:
        sb_add(&s, "fix %u sats %u ", (unsigned)d.u.gnss_pos.method, (unsigned)d.u.gnss_pos.sats);
        sb_num(&s, "HDOP ", "%.1f", d.u.gnss_pos.hdop, "");
        sb_num(&s, "lat ", "%.5f", d.u.gnss_pos.lat_deg, "");
        sb_num(&s, "lon ", "%.5f", d.u.gnss_pos.lon_deg, "");
        break;
    case N2K_K_GNSS_DOPS:
        sb_num(&s, "HDOP ", "%.1f", d.u.gnss_dops.hdop, "");
        sb_num(&s, "VDOP ", "%.1f", d.u.gnss_dops.vdop, "");
        break;
    case N2K_K_GNSS_SATS:
        sb_add(&s, "%u in view, SNR ", (unsigned)d.u.gnss_sats.sats_in_view);
        sb_num(&s, "", "%.0f", d.u.gnss_sats.snr_min_db, "");
        sb_num(&s, "- ", "%.0f", d.u.gnss_sats.snr_max_db, "dB-Hz");
        break;
    case N2K_K_AIS_POS:
        sb_add(&s, "MMSI %u ", (unsigned)d.u.ais_pos.mmsi);
        sb_num(&s, "lat ", "%.4f", d.u.ais_pos.lat_deg, "");
        sb_num(&s, "lon ", "%.4f", d.u.ais_pos.lon_deg, "");
        sb_num(&s, "SOG ", "%.1f", KN(d.u.ais_pos.sog_mps), "kn");
        break;
    case N2K_K_AIS_ATON:
        sb_add(&s, "AtoN MMSI %u %s", (unsigned)d.u.ais_aton.mmsi, d.u.ais_aton.name);
        break;
    case N2K_K_AIS_UTC: {
        char t[32] = "--";
        if (d.u.ais_utc.utc_valid) {
            civil(d.u.ais_utc.utc_ms, t, sizeof t);
        }
        sb_add(&s, "base MMSI %u UTC %s", (unsigned)d.u.ais_utc.mmsi, t);
        break;
    }
    case N2K_K_AIS_STATIC:
        sb_add(&s, "MMSI %u %s", (unsigned)d.u.ais_static.mmsi, d.u.ais_static.name);
        break;
    case N2K_K_WIND:
        sb_num(&s, "angle ", "%.1f", DEG(d.u.wind.angle_rad), "deg");
        sb_num(&s, "speed ", "%.1f", KN(d.u.wind.speed_mps), "kn");
        sb_add(&s, "(%s)", wind_ref_text(d.u.wind.reference));
        break;
    case N2K_K_ENV_OLD:
        sb_num(&s, "water ", "%.1f", d.u.env_old.water_temp_k - 273.15, "C");
        sb_num(&s, "air ", "%.1f", d.u.env_old.air_temp_k - 273.15, "C");
        sb_num(&s, "", "%.1f", d.u.env_old.pressure_pa / 100.0, "hPa");
        break;
    case N2K_K_ENV:
        sb_num(&s, "temp ", "%.1f", d.u.env.temperature_k - 273.15, "C");
        sb_num(&s, "", "%.1f", d.u.env.pressure_pa / 100.0, "hPa");
        break;
    case N2K_K_TEMPERATURE:
        sb_add(&s, "src %u ", (unsigned)d.u.temperature.source);
        sb_num(&s, "", "%.1f", d.u.temperature.temperature_k - 273.15, "C");
        break;
    case N2K_K_PRESSURE:
        sb_add(&s, "src %u ", (unsigned)d.u.pressure.source);
        sb_num(&s, "", "%.1f", d.u.pressure.pressure_pa / 100.0, "hPa");
        break;
    default:
        sb_add(&s, "%u bytes", (unsigned)e->len);
        break;
    }
    while (s.len > 0 && buf[s.len - 1] == ' ') {
        buf[--s.len] = '\0';
    }
    return s.len;
}
