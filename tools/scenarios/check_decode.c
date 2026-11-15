/* T28 checker: run a candump file through n2k_fp_add + n2k_decode.
 * usage: check_decode <file.candump> [samples.csv]
 * Exit code 0 only if there are no decode errors and no fast-packet errors.
 * samples.csv lines: kind,t_rel_s,src,v1,v2,v3   (used by verify_truth.py)
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "n2k_fastpacket.h"
#include "n2k_frame.h"
#include "n2k_pgn.h"

typedef struct { uint32_t pgn, frames, msgs, ok, err, unknown; } cnt_t;
static cnt_t cnt[256];
static int ncnt;

static cnt_t *get(uint32_t pgn)
{
    for (int i = 0; i < ncnt; i++) if (cnt[i].pgn == pgn) return &cnt[i];
    if (ncnt >= 256) return &cnt[255];
    cnt[ncnt].pgn = pgn;
    return &cnt[ncnt++];
}

static int cmp(const void *a, const void *b)
{
    return (int)((const cnt_t *)a)->pgn - (int)((const cnt_t *)b)->pgn;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s file [samples.csv]\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "r");
    if (!f) { perror(argv[1]); return 2; }
    FILE *csv = argc > 2 ? fopen(argv[2], "w") : NULL;
    static n2k_fp_t fp;
    n2k_fp_init(&fp);
    char line[256];
    long t0s = -1;
    unsigned long lines = 0, bad_lines = 0, decode_err = 0, fp_err = 0, unknown = 0;
    while (fgets(line, sizeof line, f)) {
        lines++;
        long sec = 0, usec = 0;
        char ifc[16]; unsigned id; char hex[32];
        if (sscanf(line, "(%ld.%ld) %15s %x#%31s", &sec, &usec, ifc, &id, hex) != 5) { bad_lines++; continue; }
        if (t0s < 0) t0s = sec;
        double tr = (double)(sec - t0s) + (double)usec * 1e-6;
        uint8_t d[8] = {0};
        size_t n = strlen(hex) / 2;
        if (n > 8) { bad_lines++; continue; }
        for (size_t i = 0; i < n; i++) { unsigned v; sscanf(hex + 2 * i, "%2x", &v); d[i] = (uint8_t)v; }
        n2k_id_t nid = n2k_id_decode(id);
        cnt_t *c = get(nid.pgn);
        c->frames++;
        n2k_msg_t m;
        nd_time_ms_t now = (nd_time_ms_t)(tr * 1000.0 + 0.5) + 1000;
        nd_err_t e = n2k_fp_add(&fp, &nid, d, (uint8_t)n, now, &m);
        if (e == ND_ERR_INCOMPLETE) continue;
        if (e != ND_OK) { fp_err++; fprintf(stderr, "fast-packet error %d line %lu: %s", e, lines, line); continue; }
        c->msgs++;
        n2k_decoded_t o;
        e = n2k_decode(&m, &o);
        if (e == ND_ERR_NOT_FOUND) { c->unknown++; unknown++; decode_err++; continue; }
        if (e != ND_OK) { c->err++; decode_err++; fprintf(stderr, "decode error %d pgn %u line %lu: %s", e, nid.pgn, lines, line); continue; }
        c->ok++;
        if (!csv) continue;
        switch (o.kind) {
        case N2K_K_POS_RAPID: fprintf(csv, "P,%.4f,%u,%.8f,%.8f,0\n", tr, nid.source, o.u.pos_rapid.lat_deg, o.u.pos_rapid.lon_deg); break;
        case N2K_K_GNSS_POS:  fprintf(csv, "G,%.4f,%u,%.10f,%.10f,%.3f\n", tr, nid.source, o.u.gnss_pos.lat_deg, o.u.gnss_pos.lon_deg, o.u.gnss_pos.altitude_m); break;
        case N2K_K_HEADING:   fprintf(csv, "H,%.4f,%u,%.5f,0,0\n", tr, nid.source, ND_RAD2DEG(o.u.heading.heading_rad)); break;
        case N2K_K_SPEED:     fprintf(csv, "S,%.4f,%u,%.4f,0,0\n", tr, nid.source, o.u.speed.stw_mps * ND_MS_TO_KN); break;
        case N2K_K_COG_SOG:   fprintf(csv, "C,%.4f,%u,%.4f,%.4f,0\n", tr, nid.source, ND_RAD2DEG(o.u.cog_sog.cog_rad), o.u.cog_sog.sog_mps * ND_MS_TO_KN); break;
        case N2K_K_SYSTEM_TIME: fprintf(csv, "T,%.4f,%u,%" PRId64 ",0,0\n", tr, nid.source, (int64_t)o.u.system_time.utc_ms); break;
        case N2K_K_AIS_UTC:   fprintf(csv, "U,%.4f,%u,%u,%" PRId64 ",0\n", tr, nid.source, o.u.ais_utc.mmsi, (int64_t)o.u.ais_utc.utc_ms); break;
        case N2K_K_AIS_POS:   fprintf(csv, "A,%.4f,%u,%u,%.8f,%.8f\n", tr, nid.source, o.u.ais_pos.mmsi, o.u.ais_pos.lat_deg, o.u.ais_pos.lon_deg); break;
        case N2K_K_GNSS_SATS: fprintf(csv, "Q,%.4f,%u,%u,%.2f,%.2f\n", tr, nid.source, o.u.gnss_sats.count, o.u.gnss_sats.snr_min_db, o.u.gnss_sats.snr_max_db); break;
        default: break;
        }
    }
    fclose(f);
    if (csv) fclose(csv);
    qsort(cnt, (size_t)ncnt, sizeof cnt[0], cmp);
    printf("%-8s %10s %10s %10s %8s\n", "PGN", "frames", "messages", "decoded", "errors");
    for (int i = 0; i < ncnt; i++)
        printf("%-8u %10u %10u %10u %8u\n", cnt[i].pgn, cnt[i].frames, cnt[i].msgs, cnt[i].ok, cnt[i].err + cnt[i].unknown);
    printf("lines=%lu bad_lines=%lu decode_errors=%lu (unknown_pgn=%lu) fastpacket_errors=%lu\n", lines, bad_lines, decode_err, unknown, fp_err);
    printf("fp stats: completed=%u restarted=%u dropped_order=%u orphan=%u timeout=%u format=%u evicted=%u\n",
           fp.stats.completed, fp.stats.restarted, fp.stats.dropped_order, fp.stats.dropped_orphan,
           fp.stats.dropped_timeout, fp.stats.dropped_format, fp.stats.evicted);
    int bad = decode_err || fp_err || bad_lines || fp.stats.dropped_order || fp.stats.dropped_orphan ||
              fp.stats.dropped_timeout || fp.stats.dropped_format || fp.stats.evicted || fp.stats.restarted;
    return bad ? 1 : 0;
}
