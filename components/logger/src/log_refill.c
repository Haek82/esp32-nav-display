#include "log_refill.h"

#include <string.h>

typedef struct {
    bool             have;
    log_parsed_row_t row;
} head_t;

/** Advance one source to its next usable row. */
static void next_row(const log_line_src_t *s, log_file_t f, head_t *h, int64_t t_now_ms,
                     int64_t oldest_ms, log_refill_stats_t *st)
{
    char line[LOG_REFILL_LINE_MAX];
    h->have = false;
    if (!s->next) {
        return;
    }
    while (s->next(s->ctx, line, sizeof line)) {
        nd_err_t e = log_csv_parse_line(f, line, strlen(line), &h->row);
        if (e == ND_ERR_FORMAT) {
            st->bad++;
            continue;
        }
        if (e != ND_OK || h->row.utc_ms <= 0 || h->row.utc_ms > t_now_ms || h->row.utc_ms < oldest_ms) {
            st->skipped++;
            continue;
        }
        h->have = true;
        return;
    }
}

nd_err_t log_refill(log_rings_t *r, const log_line_src_t src[LOG_FILE_SAMPLED_COUNT],
                    int64_t t_now_ms, log_refill_stats_t *stats)
{
    if (!r || !src) {
        return ND_ERR_ARG;
    }
    log_refill_stats_t local = { 0, 0, 0 };
    log_refill_stats_t *st = stats ? stats : &local;
    memset(st, 0, sizeof *st);

    const log_tier_state_t *t2 = &r->tier[LOG_TIER_2];
    const log_tier_state_t *t3 = &r->tier[LOG_TIER_3];
    int64_t t2_span = (int64_t)t2->cap * t2->slot_ms;
    int64_t t3_span = (int64_t)t3->cap * t3->slot_ms;
    int64_t oldest = t_now_ms - t3_span;
    int64_t t2_oldest = t_now_ms - t2_span;

    head_t h[LOG_FILE_SAMPLED_COUNT];
    for (int i = 0; i < LOG_FILE_SAMPLED_COUNT; i++) {
        next_row(&src[i], (log_file_t)i, &h[i], t_now_ms, oldest, st);
    }
    for (;;) {
        int pick = -1;
        for (int i = 0; i < LOG_FILE_SAMPLED_COUNT; i++) {
            if (h[i].have && (pick < 0 || h[i].row.utc_ms < h[pick].row.utc_ms)) {
                pick = i;
            }
        }
        if (pick < 0) {
            break;
        }
        const log_parsed_row_t *row = &h[pick].row;
        unsigned mask = row->utc_ms >= t2_oldest ? LOG_TIERS_T23 : LOG_TIER_MASK(LOG_TIER_3);
        if (log_rings_put(r, row->utc_ms, row->raw, mask) == ND_OK) {
            st->rows++;
        } else {
            st->skipped++;   /* out of order inside one file */
        }
        next_row(&src[pick], (log_file_t)pick, &h[pick], t_now_ms, oldest, st);
    }
    return ND_OK;
}

void log_refill_climate(const log_line_src_t *src, int64_t oldest_ms, int64_t t_now_ms,
                        log_climate_fn fn, void *ctx, log_refill_stats_t *stats)
{
    if (!src || !src->next || !fn || !stats) {
        return;
    }
    char line[LOG_REFILL_LINE_MAX];
    log_climate_t row;
    while (src->next(src->ctx, line, sizeof line)) {
        nd_err_t e = log_csv_parse_climate(line, strlen(line), &row);
        if (e == ND_ERR_FORMAT) {
            stats->bad++;
        } else if (e != ND_OK || row.utc_ms > t_now_ms || row.utc_ms < oldest_ms) {
            stats->skipped++;
        } else {
            fn(ctx, &row);
            stats->rows++;
        }
    }
}
