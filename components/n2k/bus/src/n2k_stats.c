#include "n2k_stats.h"

#include <string.h>

uint32_t n2k_frame_bits(uint8_t dlc)
{
    if (dlc > 8) {
        dlc = 8;
    }
    uint32_t stuffable = 54u + 8u * dlc;          /* SOF .. CRC */
    return 67u + 8u * dlc + stuffable / 15u;
}

uint32_t n2k_frame_bits_worst(uint8_t dlc)
{
    if (dlc > 8) {
        dlc = 8;
    }
    uint32_t stuffable = 54u + 8u * dlc;
    return 67u + 8u * dlc + (stuffable - 1u) / 4u;
}

void n2k_stats_init(n2k_stats_t *s, uint32_t bitrate)
{
    memset(s, 0, sizeof *s);
    s->bitrate = bitrate != 0 ? bitrate : 250000u;
}

void n2k_stats_tick(n2k_stats_t *s, nd_time_ms_t now)
{
    if (!s->started) {
        s->started   = true;
        s->win_start = now;
        return;
    }
    if (now < s->win_start || now - s->win_start < N2K_STATS_WINDOW_MS) {
        return;
    }
    double dt = (double)(now - s->win_start) / 1000.0;
    s->fps      = (double)s->win_frames / dt;
    s->load_pct = (double)s->win_bits * 100.0 / ((double)s->bitrate * dt);
    if (s->load_pct > s->load_peak_pct) {
        s->load_peak_pct = s->load_pct;
    }
    s->win_frames = 0;
    s->win_bits   = 0;
    s->win_start  = now;
}

void n2k_stats_on_rx(n2k_stats_t *s, uint8_t dlc, nd_time_ms_t now)
{
    n2k_stats_tick(s, now);
    s->rx_frames++;
    s->win_frames++;
    s->win_bits += n2k_frame_bits(dlc);
}

void n2k_stats_on_tx(n2k_stats_t *s, uint8_t dlc, nd_time_ms_t now)
{
    n2k_stats_tick(s, now);
    s->tx_frames++;
    s->win_frames++;
    s->win_bits += n2k_frame_bits(dlc);
}

void n2k_stats_set_hw(n2k_stats_t *s, const n2k_hw_status_t *hw)
{
    s->hw = *hw;
}
