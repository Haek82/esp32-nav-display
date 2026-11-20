# Scenario generator (T28)

Generates NMEA 2000 candump logs and a JSON truth file per scenario for the navcore tests (T22), the replay suite (T42) and the AIS tests. Standard library only (Python 3), plus gcc for the decode check.

## Files

| File | Purpose |
|---|---|
| `n2kgen.py` | N2K encoder (canboat v9.2.0 layouts, same reference as the T13 codec), fast-packet splitting, candump writer, device table |
| `boatsim.py` | Yacht simulator (10 Hz), wind/polar/heel/leeway/current model, local geodesy |
| `gen_scenarios.py` | GNSS fault model, AIS targets, scenario list, truth files |
| `check_decode.c`, `check.ps1`, `verify_truth.py` | Decode every file with the committed codec, report counts and errors, compare decoded values with the truth |

## Regenerate and check

```powershell
$py = "$env:USERPROFILE\scoop\apps\python313\current\python.exe"
& $py tools\scenarios\gen_scenarios.py                       # writes tools\scenarios\out\*
& $py tools\scenarios\gen_scenarios.py --only gnss_frozen    # one scenario
& $py tools\scenarios\gen_scenarios.py --normal-duration 7200   # 2 h normal sail (about 34 MB, over the 20 MB limit)
powershell -File tools\scenarios\check.ps1                   # builds check_decode.exe, checks all of out\
```

Output is deterministic (fixed seeds, start time 2026-07-18 10:00:00 UTC). `out/` is not committed (about 130 MB), see `.gitignore`.

## Format

candump text, one frame per line: `(sec.usec) can0 1CFF0123#0011223344556677`. Timestamps are real UTC (epoch of the sail start = `start_epoch_s` in the truth file), so the scenario time `t` of the truth file is `timestamp - start_epoch_s`. A GNSS time jump therefore does not change frame timestamps.

## Boat and bus

Start 60.07 N 22.20 E (Archipelago Sea), route to the SW, wind 330 deg / 12 kn (OU gusts and shifts), current 0.4 kn towards 210 deg, leeway = 10 * heel / STW^2 (deg), helm wander 1.5 deg, STW about 5 to 7 kn. Hidden sensor errors (not reported anywhere on the bus): Orca compass error +0.8 deg, paddlewheel reads 1 % low. Geodesy is WGS-84 local metres per degree, not navmath; differences are far below 1 m per NM.

| Device | Addr | Sends |
|---|---|---|
| Orca Core 2 (mfr 1151) | 21 | 129025, 129026 (10 Hz), 129029, 129539, 129540, 126992 (1 Hz), 127250 magnetic heading with deviation and variation n/a (10 Hz), 127251, 127257 (5 Hz), 127258 (1 Hz), 130306 true-water (2 Hz) |
| Garmin GST 43 | 35 | 128259 (1 Hz), 128275 (0.2 Hz), 130312 sea temperature |
| Garmin GDT 43 | 36 | 128267 (1 Hz), 130312 |
| Garmin GND 10 | 40 | 130306 apparent (10 Hz) |
| Raymarine AIS 350 | 52 | 129038/129039, 129794/129809/129810, 129793 (two base stations 2300102 and 2300109, every 10 s each) |
| Garmin GPS 19x | 24 | second GNSS, only in `gnss_second_source`, 1 Hz 129025/6/29 |

All devices send 60928 at t=0 and 126996 at t=0.5 s. Class A positions every 10 s (moving) or 3 min (anchored), Class B every 30 s, statics every 6 min. Roll is starboard-down positive. Frame timestamps have a few ms of per-stream offset, so the nominal sample time (a whole second for 129025/129029) is within 10 ms of the frame time.

## Scenarios (t in seconds from start; all start with good GNSS, TRUSTED expected by 75 s)

| File | Duration | Timeline |
|---|---|---|
| `normal_sail` | 3600 | Good GNSS, 3 AIS targets passing at 0.9 to 2.4 NM. No alarms. (1 h to stay under 20 MB.) |
| `helsinki_sail` | 15676 | Live desk simulation, **only generated with `--only helsinki_sail`** (72 MB, skipped by `check.ps1` and `tools\replay\run_all.ps1`): closed 23 NM loop in the Gulf of Finland south of Helsinki, SW wind 12 kn, depth 21-55 m, Helsinki-Tallinn ferries, GNSS trusted. Streamed by `tools\serial_replay\run_helsinki.ps1` with the times rebased to now (docs/BUILD.md 3h). |
| `gnss_dropout_30min` | 3600 | (a) 900: 129025/6/29 and 126992 stop, 129540 shows 3 weak sats. 2700: positions return. |
| `gnss_dropout_nofix` | 2400 | (a2) 900-1500: receiver sends method 0, NA positions, 3 weak untracked sats. |
| `gnss_jump_20nm` | 2400 | (b) 600-1500: position +20 NM at bearing 010 (inland), altitude 650 m, GNSS time +12 s, all SNR 47 dB (G10). Track keeps its shape. At 1500 the true position returns. |
| `gnss_drag_2kn` | 2400 | (c) from 600: offset grows 2 kn perpendicular to COG (starboard), COG/SOG consistent with the dragged track. Never ends. |
| `gnss_frozen` | 2400 | (d) 600-1200: lat/lon/COG/SOG frozen, time runs on. At 1200 live positions resume, about 1 NM away. |
| `gnss_time_jump_3h` | 2400 | (e) 600-1200: 126992 and 129029 time +10800 s; positions fine; 129793 base-station UTC stays correct. |
| `gnss_second_source` | 2400 | (f) Garmin GPS at address 24 appears at 300 s. 600-900: 150 m off; 1200-1500: 0.5 NM off. Orca stays correct. |
| `orca_heading_loss_ep` | 3000 | 6.9: GNSS silent 600-1800; heading (127250/1/7, 127258, true wind) silent 720-1500; GNSS back at 1800. |
| `paddlewheel_fouled` | 3000 | STW 0.2 kn from 600 while SOG about 6 kn; GNSS silent 1500-2100 (EP must use the SOG-derived model). |
| `ais_geometries` | 2400 | Steady course 240 deg. Targets: 230100001 head-on (CPA 0.10 NM at 1200), 230100002 crossing from starboard (0.30 NM at 1500), 230100003 Class B overtaking (0.12 NM at about 1500), 276100004 diverging (CPA in the past), 970123456 AIS-SART (900-1500, nav status 14), 230100005 anchored (nav status 1, passes 0.20 NM abeam at 1800), 230777001 spoofed position (reports offset 600-1200 so that it looks like a 0.1 NM collision course; alternates true/false 1500-1580). |

## Truth file (`<name>.truth.json`)

```
format, scenario, description, start_utc, start_epoch_s, duration_s, frames
meta       start_pos, current{set_deg_towards,drift_kn}, leeway_k, hidden_compass_error_deg,
           hidden_log_factor, wind, devices{key:{addr,name64,model}}, base_stations, roll_sign
startup    trusted_by_s (display must not be TRUSTED in the first 60 s, SPEC 6.8)
track      per whole second t_s[]: lat[], lon[] (true), hdg_true_deg[], ctw_deg[], stw_kn[] (true),
           sog_kn[], cog_deg[] (true over ground), tws_kn[], twd_deg[], heel_deg[]
gnss_reported  lat[], lon[] per second as the Orca encodes them (null = not sent / no fix)
events     [{id, t_s, type, desc}]
expect     [{event, state_in[], reached_by_s, hold_through_s, ...}]
ais_targets [{mmsi, class, name, nav_status, sog_kn, cog_deg, true_closest_approach_m/_t_s,
              expected_alarm_timeline[{t_s, level}], pos_suspect_expected[{from_s, cleared_by_s}],
              reports[[t_s, lat, lon, sog_kn, cog_deg]]}]
extra
```

`expect` semantics: between `reached_by_s` (deadline for the transition after the event) and `hold_through_s` the integrity state must be one of `state_in` (`REJECTED` and `LOST` are both EP mode). Between the event and `reached_by_s` anything is allowed. Optional keys: `checks` (integrity checks that should be the cause), `alarm`, `alarm_by_s`, `ep_error_within_r_t` (EP error vs `track` must stay inside the SPEC 6.5 radius), `ep_valid`, `ep_uses`, `clock_must_stay_within_s`, `g9_active`, `advisory` (open question, do not fail on it). Deadlines come from SPEC 6.4/6.6 thresholds plus about 5 to 10 s of margin for the 1 Hz cycle.

AIS `expected_alarm_timeline` is computed per second from the SPEC F-AIS-7/F-AIS-8 rules (danger CPA < 0.5 NM and TCPA < 12 min, warning 1 NM / 20 min, proximity < 0.25 NM except anchored/moored below 0.5 kn, SART always, both vessels at rest suppresses CPA alarms, targets flagged position-suspect excluded) using the smoothed true own velocity; allow about +-30 s. Position-suspect (6.8): flagged on a report with implied speed > 50 kn or a jump > 1 NM, cleared by the third report at the new position.

## Notes for consumers

- Open question in `orca_heading_loss_ep`: after GNSS returns with EP invalid, SPEC 6.6/6.9 do not say whether the state may auto-recover; the expectation is `advisory`.
- `gnss_drag_2kn`: the 2 kn drag is perpendicular, so SOG changes by only about 0.3 kn and COG by about 18 deg: only G3 catches it.
- Frames of a fast-packet message are 0.6 ms apart; sequence ids increment per source and PGN.
- 129029 carries 0 reference stations (43 bytes). Variation (127258) is a smooth approximation near +9 deg, not WMM2025.

## Revision notes (replay findings)

- 129540 is 12 bytes per satellite (was 14, fixed); `check.ps1` now also decodes the SNR min/max and requires the flat 47 dB pattern (G10) exactly inside the `gnss_jump_20nm` spoof window.
- EP uncertainty model used for deadlines (`extra.ep_model`, same as navcore): r = 10 m + (0.04 * STW + 0.25 kn) * t from the anchor, x3 while running on the last heading, (speed + b) per second in EP_INVALID.
- `gnss_drag_2kn`: G3 suspects at max(50 m, 3 r(t)); with 30 s anchors the SUSPECT time lies in `extra.drag_suspect_window_s` (t=688..876 s). Expected: SUSPECT or REJECTED by 881 s, REJECTED by 901 s (suspect + 15 s + 5 s margin).
- `orca_heading_loss_ep`: LOST by 612; heading_lost alarm by 730; EP_INVALID (heading lost 720 + 5 s stale + 120 s hold, reached by 855) until heading returns at 1500 (`ep_valid` true, `ep_fields_valid` false); LOST 1506-1800; TRUSTED by 1885 (auto-recovery allowed). Alarm window `ais_unreliable` expected from `extra.r_exceeds_0p5nm_at_s` (about 1091 s, +-30 s) until recovery.
- AIS geometries: alarming targets have CPA <= 0.6 x limit (head-on 0.10, crossing 0.25, overtaker 0.10 at 11 kn, anchored 0.12 NM), non-alarming ones CPA >= 1.5 x limit (traffic 1.6 to 2.2 NM, spoof target true CPA 2 NM). Alarm timelines end at the class lost time (A and SART 3 min, B 6 min) after the last report.
- pos? flag: the jump report does not count; cleared by the third consistent report after it.
- AIS expected timelines follow the ais anti-chatter rules: own velocity = trailing 10 s mean (EMA tau 10 s), a level is entered at the limit and held until CPA/range > limit x 1.15 or TCPA > limit + 120 s, lowering only after 15 s, raising immediate; SART until the class lost time. Each target also has `cpa_tcpa_series` (every 30 s: range, CPA, TCPA from the linear-motion model). SEA BREEZE danger is expected at about 575 s: the linear TCPA falls slower than 1 s/s because own speed rises while the overtaker is constant, so TCPA < 720 s is reached 920 s before the true closest approach (1496 s). The earlier 676 s came from a centred 60 s own-velocity average.
- Crossing target now passes at 0.10 NM so that it clearly raises PROXIMITY (range < 0.25 NM, any moving target) after DANGER; the model includes hysteresis 0.25 x 1.15 NM and the 15 s dwell. SART (sent as Class A, 129038 message 1) keeps its alarm until the target is removed (2 x 3 min after the last report), as in components/ais/README.md.
