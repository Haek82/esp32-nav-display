# ais (T23)

Pure C11 AIS target table, CPA/TCPA and risk levels (SPEC section 7, 6.8). No clocks, no malloc, no ESP-IDF.
Not thread safe: use one task (or lock outside).

## Memory

- `ais_target_t` = **136 bytes**. 300 targets = **40,800 bytes** (39.8 KiB). `ais_t` itself is 168 bytes.
- The caller provides the storage: `static ais_target_t table[AIS_MAX_TARGETS]` placed in PSRAM (`EXT_RAM_BSS_ATTR` or heap_caps in platform code), then `ais_init(&ais, table, AIS_MAX_TARGETS, NULL, sink, ctx)`.
- Lookup is a linear scan (300 entries, fine at AIS message rates).

## API (ais.h)

| Function | Purpose |
|---|---|
| `ais_config_default`, `ais_init`, `ais_set_config` | setup, thresholds |
| `ais_on_message(ais, decoded, now)` | merge 129038/9/40, 129041, 129794/809/810 by MMSI. 129793 (base station) is ignored |
| `ais_step(ais, snapshot, now)` | 1 Hz: timers, extrapolation, range/bearing/CPA/TCPA, risk, events |
| `ais_ack(ais, mmsi)` | F-AIS-9 |
| `ais_set_harbour_mode`, `ais_harbour_mode`, `ais_harbour_remaining_ms` | F-AIS-8 |
| `ais_own_valid`, `ais_cpa_based_on_ep` | status for the AIS page ("CPA based on EP") |
| `ais_count`, `ais_count_within_nm`, `ais_find`, `ais_target_at`, `ais_sorted`, `ais_age_ms` | UI queries |

`ais_sorted(order, slots, max)` fills slot indexes: RANGE (nearest first), TCPA (converging by TCPA, then the rest by range), RISK (SART, Danger, Proximity, Warning, none; then lost last; then range). Lost targets sort last for RANGE and TCPA. Unknown values sort last.

Events (`nd_event_sink_fn`):

- `ND_EV_AIS_RISK_CHANGED`: `u` = MMSI, `a` = old level, `b` = new level, `c` = 1 if this is an F-AIS-9 re-trigger (then `a == b`), `f` = CPA m, `g` = TCPA s (NAN if no CPA), `pos` = last reported position. Emitted also when a target is removed while it had a level (new = NONE). The alarm component maps Danger/Proximity/SART to its alarms, and `c == 1` to `alm_reraise`.
- `ND_EV_AIS_SART`: `u` = MMSI, `a` = `ais_special_t`. Once, when the target is first created.

Levels (`ais_risk_t`): NONE, WARNING, PROXIMITY, DANGER, SART (ordered by urgency). `ais_target_t.risk` is the raw level; `silenced` is true while acknowledged.

## Rules

**Own ship.** `BEST_LAT/LON` (position), `BEST_SOG/COG` (velocity). navcore puts EP there when GNSS is rejected. If BEST_LAT/LON are stale or the integrity state is EP_INVALID, `own_valid` is false and range, CPA and levels keep their last values (no alarm flapping on a short dropout; nothing new is computed). If SOG/COG are stale the own velocity is zero and "own at rest" is false (conservative). `ais_cpa_based_on_ep()` is true when `ND_F_INTEGRITY_STATE` is REJECTED or LOST.

**Extrapolation.** Each step moves every target from its last position report to `now` with its SOG/COG (dead reckoning). The extrapolated age is capped at the class lost time. A target without SOG/COG, and AtoN, do not move.

**CPA.** Relative position in a local tangent plane at own ship, `nm_cpa`. `cpa_valid` is true only for TCPA >= 0. TCPA = NAN (parallel/equal velocity) and TCPA < 0 (diverging) give `cpa_valid = false`, `tcpa_s = NAN`: no CPA risk, only the proximity rule can apply. Range uses great-circle distance.

**Lost / remove (F-AIS-2).** Age = time since the last position report (since the last message if there is no position yet). Lost when age > 3 min (A), 6 min (B, and unknown class), 10 min (AtoN). Removed when age > 2x that. A lost target has no risk level (except SART/MOB/EPIRB, which stay until removed).

**Table full (F-AIS-1).** A new MMSI replaces the farthest lost target; if none is lost, the oldest (by last message). Targets with a risk level (Warning or higher) and SART/MOB/EPIRB are never replaced. If every slot is protected the message is dropped and `ND_ERR_FULL` is returned.

**Risk (F-AIS-7), defaults.** Highest applicable level wins.

| Level | Condition |
|---|---|
| Danger | CPA < 0.5 NM and 0 < TCPA < 12 min |
| Warning | CPA < 1.0 NM and 0 < TCPA < 20 min |
| Proximity | range < 0.25 NM, unless target SOG < 0.5 kn and nav status anchored (1) or moored (5) |
| SART / MOB / EPIRB | MMSI 970/972/974xxxxxx. Always, also when lost, harbour mode on, own position unknown. Cannot be silenced |

All thresholds are in `ais_config_t`.

**Suppression (F-AIS-8).**

- Both at rest (target SOG < 0.5 kn, own SOG < 0.5 kn): no Danger/Warning. The proximity rule keeps its own anchored/moored exception only (literal SPEC). `rest_suppresses_proximity = true` also mutes proximity for both-at-rest.
- Target SOG unknown counts as not at rest. A class B target has no nav status, so it is never "anchored".
- Harbour mode: `ais_set_harbour_mode(true, now)` mutes all levels except SART for `harbour_ms` (1 h), then expires by itself.
- AtoN raise no alarms unless `aton_alarms = true` (a buoy is not a collision risk).

**Position plausibility (6.8).** On each position report of a known track (previous report not older than the lost time): "pos?" (`pos_suspect`) is set if the implied speed between the two raw reports (time clamped to >= 1 s) is > 50 kn, or the new position is > 1 NM away from where the target was expected (extrapolated). Using the expected position avoids false flags for fast targets after a reception gap. A suspect target stays in the list but gets no risk level (SART excepted). After the jump, 3 consistent reports (each >= 1 s after the previous, no new jump) clear the flag; a new jump restarts the count. A new track after a lost period starts clean.

**Ack (F-AIS-9).** `ais_ack` stores CPA (or the range if there is no CPA) and TCPA. The target is `silenced` until: CPA <= CPA at ack - 0.2 NM, or TCPA <= 0.5 x TCPA at ack (a `c = 1` event is emitted); or the level rises above the level at ack, or drops to NONE (ack forgotten, normal level event). Ack of a target without a level, or of SART/MOB/EPIRB, returns `ND_ERR_STATE`.

## Anti-chatter (all in `ais_config_t`)

- **Own velocity smoothing:** the own velocity vector used for CPA is an EMA of BEST_SOG/COG, `own_v_tau_s` = 10 s (0 = off), restarted after a gap > `own_v_gap_ms` (10 s). "Own at rest" uses the raw SOG.
- **Hysteresis:** a level is entered at the configured limit and held until CPA/range exceed limit x `hyst_dist_factor` (1.15) or TCPA exceeds limit + `hyst_tcpa_s` (120 s).
- **Minimum dwell:** raising is immediate. A level is lowered only after the lower level held for `min_dwell_ms` (15 s) without a relapse (the highest raw level seen in the window is applied). Muting (harbour mode, "pos?", AtoN) and lost targets are immediate. SART/MOB/EPIRB are unchanged (stay until the target is lost).

## Tests

`powershell -ExecutionPolicy Bypass -File tools/test.ps1 ais` (test_ais_table.c, test_ais_risk.c). Geometries are hand calculated (head-on, crossing 707 m / 500 s, overtaking, diverging, parallel) in the comments.
