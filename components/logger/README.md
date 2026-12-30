# logger (T25)

History rings, CSV formats, candump and SD writer (`log_` prefix).

| Part | Files | Status |
|---|---|---|
| Pure C (host-tested) | `log_channels`, `log_rings`, `log_csv`, `log_candump`, `log_refill` | 26 host tests pass |
| Target only | `src/log_sd.c`, `include/log_sd.h` | **UNCOMPILED** (root build was restricted); not in `host_sources.cmake` |

Tests: `powershell -ExecutionPolicy Bypass -File tools/test.ps1 logger`
(candump 4, csv 8, refill 2, rings 12).

## Channels (48, fixed order = table index)

`logged = si * mul + add`, `raw = round(logged * 10^decimals) - offset`, int16, `-32768` = no data,
saturates at +-32767. Resolution is 10^-decimals. T23 = also kept in T2/T3 (32 channels).
Circular = bearing/angle, wraps; min/avg/max are computed on the circle (min may be > max across north).

| # | key (unit) | resolution | range | T23 | file |
|---|---|---|---|---|---|
| 0 | best_sog (kn) | 0.01 | +-327 | x | nav |
| 1 | best_cog (deg, circ 0..360) | 0.1 | | x | nav |
| 2 | gnss_sog (kn) | 0.01 | | | nav |
| 3 | gnss_cog (deg, circ) | 0.1 | | | nav |
| 4 | stw (kn) | 0.01 | | x | nav |
| 5 | hdg_true (deg, circ) | 0.1 | | x | nav |
| 6 | hdg_mag (deg, circ) | 0.1 | | | nav |
| 7 | roll (deg) | 0.1 | +-180 | x | nav |
| 8 | pitch (deg) | 0.1 | | | nav |
| 9 | rot (deg/s, `dps`) | 0.01 | +-327 | | nav |
| 10 | depth_keel (m) | 0.01 | +-327 m | x | nav |
| 11 | water_temp (degC) | 0.01 | +-327 | x | nav |
| 12 | air_temp (degC) | 0.01 | | x | nav |
| 13 | pressure (hPa) | 0.01, offset 1000 hPa | 673..1327 hPa | x | nav |
| 14 | cur_set (deg, circ) | 0.1 | | | nav |
| 15 | cur_drift (kn) | 0.01 | | x | nav |
| 16 | gnss_hdop | 0.01 | | x | nav |
| 17 | gnss_sats | 1 | | | nav |
| 18 | ep_radius (NM) | 0.001 | 32.7 NM | | nav |
| 19 | gnss_ep_dist (NM) | 0.001 | 32.7 NM | | nav |
| 20 | integrity (enum) | 1 | | | nav |
| 21 | engine_state (enum) | 1 | | x | nav |
| 22 | log_trip (NM) | 0.1 | 3276 NM | | nav |
| 23 | variation (deg) | 0.1 | | | nav |
| 24 | awa (deg, circ -180..180) | 0.1 | | x | wind |
| 25 | aws (kn) | 0.01 | | x | wind |
| 26 | twa (deg, circ -180..180) | 0.1 | | x | wind |
| 27 | tws (kn) | 0.01 | | x | wind |
| 28 | twd (deg, circ) | 0.1 | | x | wind |
| 29 | gws (kn) | 0.01 | | x | wind |
| 30 | gwd (deg, circ) | 0.1 | | x | wind |
| 31 | vmg (kn) | 0.01 | | x | wind |
| 32 | tws_ext (kn) | 0.01 | | | wind |
| 33 | twd_ext (deg, circ) | 0.1 | | | wind |
| 34 | house_v (V) | 0.01 | +-327 | x | energy |
| 35 | house_i (A) | 0.01 | +-327 | x | energy |
| 36 | soc (pct) | 0.1 | | x | energy |
| 37 | consumed (Ah) | 0.1 | +-3276 | x | energy |
| 38 | ttg (min) | 1 | 32767 min | x | energy |
| 39 | starter_v (V) | 0.01 | | x | energy |
| 40 | orion_state | 1 | | | energy |
| 41 | orion_in_i (A) | 0.01 | | x | energy |
| 42 | orion_out_v (V) | 0.01 | | x | energy |
| 43 | orion_out_i (A) | 0.01 | | x | energy |
| 44 | chg_state | 1 | | | energy |
| 45 | chg_v (V) | 0.01 | | x | energy |
| 46 | chg_i (A) | 0.01 | | x | energy |
| 47 | chg_temp (degC) | 0.01 | | x | energy |

Not logged as channels: GNSS UTC, log total, Victron error / alarm bit fields, AIS. Positions go to
`nav.csv` as full-precision doubles, not as int16.

## PSRAM (default configuration, 48 / 32 channels)

| Tier | Slots | Bytes per slot | Bytes |
|---|---|---|---|
| T1 1 s, 1 h | 3600 | 48 x 2 = 96 | 345,600 |
| T2 10 s min/avg/max, 24 h | 8640 | 32 x 6 = 192 | 1,658,880 |
| T3 1 min min/avg/max, 7 d | 10080 | 32 x 6 = 192 | 1,935,360 |
| **Total (ring memory)** | | | **3,939,840 B (3.76 MiB)** |

**On the target (T41) T3 uses 5-min buckets** (`t3_slot_s = 300`, 2016 slots = 7 days, 387,072 B; total
2,391,552 B), set in `main/main.c`: with 1-min buckets only ~33 KB of PSRAM stayed free with the SD logger
running and opening all pages ran LVGL out of memory. The 7-day graph draws 240 points (42 min each), so
nothing visible changes. `t3_slot_s = 0` keeps the 1-min default above (host tests).

**T2 uses 15-s buckets on the target since R7 (2026-12-30)** (`t2_slot_s = 15`, 5760 slots = 24 h, 1,105,920 B; total
1,838,592 B): with the weather and RuuviTag pages the UI exerciser left only 5 KB of PSRAM. `t2_slot_s = 0` = 10 s.

`log_rings_t` itself (about 2.5 KB incl. open-bucket accumulators) lives in internal RAM. Sizing
functions: `log_rings_size`, `log_rings_bytes_t1/2/3`, so integration can trade channels for memory
(`log_rings_cfg_t`). Allocation on target: `log_rings_create_psram`.

## API summary

- `log_rings_sample(rings, snapshot, now)` once per second; `log_rings_set_time_offset(rings, utc_ms - uptime_ms)`
  so ring time is UTC (needed for refill). Samples older than the newest slot are dropped and counted.
- `log_query(rings, ch, t_from, t_to, max_points, out, &n, &tier)`: tier chosen automatically
  (finest tier with the channel, nominal span >= requested span, and still holding `t_from`), decimated to at most
  `max_points` `(t, min, avg, max)` points in logged units, `NAN` = no data.
- `log_rings_get` reads one raw slot; `log_rings_put` is the low-level entry used by refill.
- `log_csv_header/row_snapshot/row_event/row_engine`, `log_csv_parse_line`; `log_candump_format/parse`.
- `log_refill(rings, 3 line sources, t_now, stats)`: merges nav/wind/energy rows by time into T2/T3. Rows older than
  the T2 span go to T3 only. Energy channels have only 1 row per 10 s, so their refilled T2/T3 averages use
  fewer samples than live sampling (identical for slowly varying data).
- Target: `log_sd_start/stop`, `log_sd_post(file, utc_ms, line, len)`, `log_sd_post_can`, `log_sd_raw_capture`,
  `log_sd_refill`, `log_sd_get_status`.

## File formats

Directory `<mount>/log/YYYY-MM-DD/` (UTC day, `no-utc` while time is unknown). Rows end with LF; empty cell = no data.
All rows start with `utc_iso,uptime_ms,pos_source`; `utc_iso` is `2026-11-14T12:34:56.789Z`,
`pos_source` is `none|gnss|ep|manual|replay`.

- `nav.csv` (1 s): `utc_iso,uptime_ms,pos_source,lat,lon,gnss_lat,gnss_lon,ep_lat,ep_lon,` then channels 0..23 as
  `<key>_<unit>` (7 decimals for positions).
- `wind.csv` (1 s): meta + channels 24..33.
- `energy.csv` (10 s): meta + channels 34..47.
- `events.csv`: meta + `event,a,b,c,u,f,g,lat,lon` (lat/lon only for `manual_fix`; event names in `log_csv.c`).
- `engine.csv` (daily): meta + `date,runs,hours,nm_engine,nm_sail,ah_alternator`.
- `climate.csv` (RuuviTags, one row per tag every 5 min, fresh values only; no meta columns):
  `utc_iso,mac,name,temp_c,rh_pct,pressure_hpa,batt_v,rssi_dbm,corr_hpa`. The name is quoted (CSV rules,
  control characters become spaces). `pressure_hpa` includes the barometer correction; raw =
  `pressure_hpa - corr_hpa` (to 0.1 hPa). Reloaded by `log_sd_refill_climate` / `log_refill_climate`.
- `n2k.candump` (raw capture, default off): `(1699999999.123456) can0 1CFF0123#0011223344556677`
  (8-digit id = extended, 3-digit = standard). Stops at 500 MB per capture.
- `ais.csv` is not produced by this component.

Channel cells print the quantised ring value as an exact decimal, so parse gives back the same int16 (refill relies on it).

## Writer behaviour (target; compiled since T40, not yet run with an SD card)

Producers copy lines into a RAM batch; the writer task appends every 10 s (`fopen "ab"`, header if new, `fflush`,
`fclose`), `fsync` every 60 s, so a power cut loses at most about one minute. A final line without LF is ignored by the
refill. Every 60 s, if free space is below 10 %, the oldest day directories are deleted (never the newest). The SD card must
already be mounted (board component).

## Notes / limits

- Boot refill reads up to 7 days of CSV (about 25 MB/day); run it in a low-priority task and consider
  `old_day_stride` (e.g. 10) for days older than yesterday. Measure on hardware.
- A clock step backwards drops samples until time catches up (`rings->dropped`). Set the time offset once, before refill.
- Ring memory is not cleared at init; slots are only read after being written.
