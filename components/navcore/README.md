# navcore

DR/EP, current estimate, GNSS integrity monitor and derived navigation fields (T22, SPEC §5, §6).
Pure C11: no ESP-IDF, no clocks (`now` is a parameter), no malloc (the caller owns `nc_t`).
Depends on `common`, `navmath`, `boatdata`. It does not depend on `settings`: T40 fills `nc_config_t` from settings.

## API (`include/nc.h`)

| Function | Purpose |
|---|---|
| `nc_config_defaults(cfg)` | SPEC defaults (table below) |
| `nc_init(nc, cfg, sink, ctx)` | `cfg` NULL = defaults; starts in `UNKNOWN`, no EP |
| `nc_set_config(nc, cfg)` | change settings at run time, keeps state |
| `nc_step(nc, snap, now)` | one cycle (1 Hz; irregular intervals and gaps are fine) |
| `nc_manual_fix(nc, pos, acc_m, now)` | manual fix; `acc_m <= 0` → 0.1 NM |
| `nc_accept_gnss(nc, now)` | user "Accept GNSS" (not allowed in `UNKNOWN` or without a fresh fix) |
| `nc_start_dr_leg(nc, now)` | manual DR leg (TRUSTED only) |
| `nc_second_gnss(nc, pos, t)` | second-receiver position for G9 (only with `has_second_gnss`) |
| `nc_state`, `nc_check_bits`, `nc_flags`, `nc_get_status` | UI state, check bits, `NC_FL_*` flags, everything at once |
| `nc_get_ep`, `nc_get_current`, `nc_get_gnss_ep_offset` | EP + r(t); set/drift + low confidence; GNSS−EP distance/bearing |
| `nc_get_dr_leg`, `nc_get_leg_history`, `nc_leg_median_pct` | running leg, last 16 legs, median error % of distance run |
| `nc_utc_now(nc, now, &src)` | navcore's UTC clock (§6.8), source AIS / GNSS / none |
| `nc_wind_source`, `nc_state_name` | own / Orca true wind; state name text |

Not thread safe: call from the nav task only. **Check bits:** bit `n-1` = Gn suspect (`NC_CHK(n)`),
bit `16+n-1` = Gn reject (`NC_CHK_REJ(n)`). A reject also sets the suspect bit.

### Fields written (`ND_SRC_COMPUTED`)

Fields that are not valid in a step are `bd_invalidate()`d at once, so they never stay "fresh" for 5 s.

| Field | Rule |
|---|---|
| `HDG_TRUE` | mag + deviation + variation (F-HDG-1); invalid when no heading source is fresh (5 s) |
| `VARIATION` | see *Variation* below |
| `TWS/TWA/TWD/VMG` | F-WIND-2a: own (AWA/AWS + STW, optional heel correction) by default; Orca `*_EXT` when own inputs are stale or the log has failed; with `NC_TW_EXT` the other way round. TWD = our HDG_TRUE + TWA. VMG needs a good STW. |
| `GWS/GWD` | only while TRUSTED (own from SOG/COG, else `*_EXT`) |
| `DEPTH_SURFACE` | depth + transducer depth (config, else positive 128267 offset, else 0) |
| `DEPTH_KEEL` | depth − (draft − transducer depth) + keel offset; with draft 0, a negative 128267 offset; otherwise **not written** (`NC_FL_DEPTH_NO_KEEL`) |
| `BEST_*` | GNSS (with the fix's own timestamp) in TRUSTED/SUSPECT while the fix is fresh, else EP (v_EP for SOG/COG). In UNKNOWN: the unverified GNSS fix if it passes G1, G2, G4, G8 and G11 (so AIS CPA works from boot; `INTEGRITY_STATE` stays UNKNOWN), else invalid. Invalid in EP_INVALID |
| `EP_LAT/LON/RADIUS` | while an EP exists and is not EP_INVALID |
| `GNSS_EP_DIST` | \|GNSS − EP\| while both exist |
| `CURRENT_SET/DRIFT` | once estimated (kept frozen afterwards) |
| `INTEGRITY_STATE` | every step |

### Events

| Event | When | Payload |
|---|---|---|
| `ND_EV_INTEGRITY_CHANGED` | every state change, exactly once | a = old, b = new, c = check bits |
| `ND_EV_LOG_FAILED` | log-failed detection (once per failure) | f = STW, g = SOG |
| `ND_EV_HEADING_LOST` / `_RESTORED` | heading stale > 5 s / back (only after heading was once seen) | a = integrity state at that moment (alarm priority, §8) |
| `ND_EV_MANUAL_FIX` | `nc_manual_fix` | pos, f = accuracy m |
| `ND_EV_DR_LEG_DONE` | leg finished (60 min, or a manual restart after ≥ 60 s) | pos = GNSS fix, f = EP error m, g = distance run m |

## State machine (§6.6, §6.8, §6.9)

```
                        60 s clean GNSS (all checks clear, fix fresh)
  boot ─► UNKNOWN ────────────────────────────────────────────────┐
             │ manual fix                                          ▼
             │                   any suspect bit          ┌──── TRUSTED ◄───────────────┐
             │                 ┌──────────────────────────┤  trusted fix = every fix    │
             │                 ▼                          │                             │
             │             SUSPECT ── 10 s clean AND GNSS within max(50 m, r(t)) of EP ─┘
             │       (trusted fix frozen; best = GNSS)
             │                 │ any reject (G3: also "suspect 15 s")      ▲
             │                 ▼                                           │ inside r(t) for 60 s,
             └─────────► REJECTED  ◄──── data back ────  LOST              │ HDOP <= 2, no reject bit,
                         (EP mode, best = EP)            (G1 reject:       │ G7/G8/G9/G10 clear
                           │  ▲                           no data 10 s)    │ ("Accept GNSS" also)
                           │  │ heading back                               │
     heading lost > 2 min  ▼  │                                            │
                        EP_INVALID ───────────────────────────────────────┘
                (no heading: EP frozen and greyed, r grows by full distance run)
```

- TRUSTED → REJECTED / LOST directly on any reject bit (LOST if G1 rejects).
- REJECTED, LOST and EP_INVALID are "EP mode". Inside EP mode the state follows the data:
  LOST while G1 rejects, EP_INVALID while DR is impossible (heading lost for more than `hdg_hold_s`), else REJECTED.
  The recovery timer keeps running across these sub-states.
- **Never auto-accept a jump:** leaving EP mode always needs the GNSS to stay inside r(t) for 60 s.
  When the GNSS is back but outside r(t), `NC_FL_GNSS_OUTSIDE_R` tells the UI to ask for "Accept GNSS" or "Manual fix".
- UNKNOWN has no EP and no trusted fix. The best position is the unverified GNSS fix while it passes the per-fix checks (G1, G2, G4, G8, G11). The first TRUSTED is reached only after 60 s of continuous clean GNSS.
- Manual fix: from TRUSTED/SUSPECT the state is kept if the GNSS is within the given accuracy of the fix, otherwise EP mode starts.
  From UNKNOWN, EP mode always starts. In EP_INVALID with heading still lost, the state stays EP_INVALID.
- Accept GNSS: re-anchor on the current fix, state TRUSTED. Other reject checks still run on the next step.
- The heading-lost overlay (§6.9): while TRUSTED the position stays on GNSS and the current is frozen.
  In EP mode the EP continues on the last heading for `hdg_hold_s` with `hdg_lost_k`× uncertainty growth, then EP_INVALID.
  A GNSS failure while the heading has already been lost for more than 2 min goes straight to EP_INVALID.

## Checks (§6.4)

All evaluated every step. G3, G4 and G11 are evaluated on each new fix (by the `ND_F_GNSS_LAT` timestamp) and held until the next one.

| # | Suspect | Reject | Notes |
|---|---|---|---|
| G1 | fix age > 3 s | > 10 s (→ LOST) | age of the last `GNSS_LAT` update |
| G2 | sats < 5, HDOP > 4 | sats < 4, fix type NONE / ESTIMATED / MANUAL / SIMULATED | each sub-check only if its field is fresh |
| G3 | innovation > max(50 m, 3·r(t)) | > max(0.3 NM, 5·r(t)), or suspect for 15 s | innovation = GNSS vs EP predicted to the fix time. Also **long baseline**, see below |
| G4 | implied speed > 20 kn | > 40 kn | (distance − 10 m noise allowance) / real fix interval |
| G5 | \|SOG − \|v_pred\|\| > 2 kn for 30 s | > 5 kn for 30 s | off while the EP speed is not independent (STW stale / failing / log failed, no heading) |
| G6 | \|COG − course(v_pred)\| > 30° for 60 s | — | STW > 2 kn, same conditions as G5 |
| G7 | GNSS UTC vs navcore clock or AIS base UTC > 2 s | > 60 s, or UTC before 2025 | per new UTC sample |
| G8 | \|alt\| > 100 m | > 500 m | |
| G9 | 2nd GNSS differs > 100 m | > 0.3 NM and ours is the one farther from EP | only with `has_second_gnss` (off on this boat) |
| G10 | SNR max − min ≤ 2·2 dB and min > 45 dB-Hz | — | needs ≥ 4 satellites in view |
| G11 | identical lat/lon for 30 s while STW > 1 kn | 60 s | time accumulates only over identical consecutive fixes |

`v_pred` = v_water + current estimate (used by the checks even with `use_current` off).

**G3 long baseline.** In TRUSTED the trusted fix moves every second, so the 1-s innovation cannot see a slow drag (§13.2 c).
navcore therefore also keeps up to 32 *anchors*: a trusted fix every `g3_anchor_s` (30 s), kept for `g3_window_s` (900 s).
Each anchor has its own water-only DR, r(t), and the current estimate frozen at the time of the anchor.
Each fix is compared with the prediction from every anchor at least 30 s old, using the same G3 thresholds.
If an anchor trips, the state goes to SUSPECT and the EP, r(t), the trusted fix and the current estimate are **rolled back** to the oldest anchor that tripped.
So the trusted fix ends up on the true track, not on the dragged one.
Anchors exist only while TRUSTED, with heading and an independent STW, after ≥ 30 s of current estimate.

## DR / EP (§6.2, §6.3, §6.5)

- `CTW = HDG_T + leeway`, leeway = K·heel/STW_kn² (clamped to ±15°, only with STW > 1 kn).
  `v_water = speed·[sin CTW, cos CTW]`, `v_EP = v_water + current` (if `use_current`).
- EP and DR are integrated with `nm_dead_reckon` over the real step interval. In TRUSTED both are re-anchored on every fix (advanced from the fix time to now).
- **r(t)** grows incrementally: `r += k·(a·|v_water|·dt + b·dt)`, with k = 3 while running on the last heading.
  Without heading (EP_INVALID): `r += (speed + b)·dt` (the boat may go anywhere).
  r = r_fix (10 m) at a GNSS anchor, or the accuracy given for a manual fix.
- **Speed:** STW. The EP uses `STW_est = |v_GPS − v_current|` (learnt while TRUSTED, held afterwards) whenever STW is stale or the log has failed.
  It also uses it while STW < 0.3 kn with SOG > 2 kn, that is during the 60-s detection window.
  **Log failed** = (STW < 0.3 kn or stale) and SOG > 2 kn for 60 s while TRUSTED.
  It clears after 60 s of STW ≥ 0.3 kn.
- **Current:** bias-corrected EMA, τ = 10 min, one sample per new fix while TRUSTED, with heading and STW > 1 kn and no log failure.
  Low confidence (`NC_FL_CUR_LOW_CONF`) when |ROT| > 10°/min or there is less than 10 min of data. Frozen in every other state.

## Variation and heading (F-HDG)

- **TRUSTED:** sensor variation (127258) if fresh, else WMM2025 at the GNSS fix. It becomes the "last good" value only if the step ends TRUSTED.
  So a spoofed 127258 that arrives together with the spoofed position is not kept.
- **Any other state:** frozen at the last good value (`NC_FL_VAR_FROZEN`). Before the first TRUSTED: WMM at the EP (manual fix) or at the unverified GNSS fix, else the sensor value (`NC_FL_VAR_PROVISIONAL`).
- WMM year: from navcore's clock, else `wmm_fallback_year`, clamped into the model validity.
- Heading: magnetic preferred. True = mag + deviation (table if enabled, else 127250 deviation) + variation.
  If only true heading is sent: mag = true − (source variation while TRUSTED, else the last good source variation), then true = mag + our variation (F-HDG-5, `NC_FL_HDG_BACKCOMP`).

## Clock (§6.8)

The UTC clock is set from AIS base-station UTC when it is unknown. It is then disciplined from GNSS UTC only while TRUSTED and G7 is clear.
It switches to AIS when G7 trips or in EP mode, and otherwise free-runs on monotonic time.

## DR legs (§6.7)

A leg starts automatically on TRUSTED and restarts every `drleg_s` (60 min); `nc_start_dr_leg` restarts it manually.
It runs a water-only DR and an EP with the current frozen at leg start, which is what a GNSS loss at that moment would have given.
It is aborted outside TRUSTED, without heading, or when STW is not independent. The last 16 results are kept, and `nc_leg_median_pct` gives the median.

## Config defaults (`nc_config_defaults`)

| Field | Default | Field | Default |
|---|---|---|---|
| g1_susp_s / g1_rej_s | 3 / 10 s | startup_s | 60 s |
| g2_sats_susp / rej, g2_hdop_susp | 5 / 4, 4 | clear_s | 10 s |
| g3_susp_m / k | 50 m / 3 | rec_s / rec_hdop | 60 s / 2 |
| g3_rej_m / k / s | 0.3 NM / 5 / 15 s | r_fix_m / r_fix_manual_m | 10 m / 0.1 NM |
| g3_window_s / g3_anchor_s | 900 s / 30 s | ep_a / ep_b_ms | 0.04 / 0.25 kn (interim; tighten to 0.03 / 0.2 kn after sea trial) |
| g4_susp / rej / noise | 20 kn / 40 kn / 10 m | leeway_k / max | 0 (off) / 15° |
| g5_susp / rej / time | 2 kn / 5 kn / 30 s | use_current | true |
| g6_susp / time / stw_min | 30° / 60 s / 2 kn | cur_tau_s / stw_min | 600 s / 1 kn |
| g7_susp_s / rej_s | 2 / 60 s | cur_rot_max / cur_warm_s | 10°/min / 600 s |
| g8_susp_m / rej_m | 100 / 500 m | logf_stw / sog / time | 0.3 kn / 2 kn / 60 s |
| has_second_gnss, g9 | false, 100 m / 0.3 NM | hdg_stale_s / hold_s / lost_k | 5 s / 120 s / 3 |
| g10_span_db / snr_min / min_sats | 2 dB / 45 dB-Hz / 4 | heading_is_gnss_based, dev_enable | false, false |
| g11_susp / rej / stw_min | 30 s / 60 s / 1 kn | wmm_fallback_year | 2027.0 |
| drleg_s | 3600 s | true_wind_source, wind_heel_correct | own, false |
| draft / xdcr / keel_offset | 0 (not set) | | |

`g3_window_s`, `g3_anchor_s`, `g4_noise_m`, `g10_min_sats`, `leeway_max_rad`, `hdg_stale_s` and `wmm_fallback_year` have no settings entry yet. The defaults are fine.

## Limits

- **Slow-drag sensitivity** follows from the SPEC thresholds. A 2-kn drag perpendicular to the track is caught after about 1.5 / 2.5 / 4.5 min at 3 / 5 / 6 kn.
  From about 6.5 kn up it is inside 3·r(t) (a = 5 % + b = 0.3 kn grow faster), so it is not detected by G3. G5 and G6 catch only along-track or large-angle drags.
- Heading is sampled at 1 Hz from the snapshot (no ≥ 5 Hz averaging; the bus layer could average).
- With no STW and no learnt STW_est the EP cannot move (`NC_FL_NO_SPEED`), and r(t) grows only by b·t.

## Tests

`powershell -ExecutionPolicy Bypass -File tools/test.ps1 navcore`. `test/host/nc_sim.h` is a small boat and sensor simulator (heading, STW, leeway, current, GNSS noise, jump, drag, frozen, time error, AIS UTC, wind, depth).

| File | Covers |
|---|---|
| `test_nc_boot.c` | defaults, boot rule, startup jumps, no GNSS + manual fix + recovery, manual fix / accept, G9 inactive / active |
| `test_nc_scenarios.c` | §13.2 (a)–(f), G2, G5, G8, G10 |
| `test_nc_current.c` | current within 0.05 kn after 30 min, leeway, frozen current, `use_current` off, 3-h soak with tacks + sensor errors (no false alarm) |
| `test_nc_heading.c` | true heading, WMM fallback, deviation table, frozen variation while REJECTED, true-only source, heading loss in EP mode and while TRUSTED |
| `test_nc_misc.c` | log failed (and missing STW), wind own / EXT fallback / setting, ground wind invalid, depth, SUSPECT keeps the trusted fix, DR legs, irregular steps, event count |
