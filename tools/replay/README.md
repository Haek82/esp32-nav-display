# Host replay suite (T42a)

Runs every recorded scenario (`tools/scenarios/out/*.candump`) through the real firmware logic on the PC and checks the result against the scenario truth file. No hardware needed.

```powershell
powershell -File tools\replay\run_all.ps1            # build, replay all 11, verify, summary table, exit 1 on any FAIL
powershell -File tools\replay\run_all.ps1 -Scenario gnss_frozen
powershell -File tools\replay\run_all.ps1 -G9Diag    # extra diagnostic row: gnss_second_source with G9 enabled
```

Files: `replay.c` (CLI), `build.ps1` (gcc against the host sources listed in the `host_sources.cmake` files), `verify.py`, `run_all.ps1`. Output lands in `tools/replay/out/` (not committed). Whole suite: about 15 s.

## What replay.exe does

`replay <in.candump> <truth.json> <out.json> [--g9] [--second-addr N] [--trace f.csv --trace-mmsi N]`

- Per frame: `n2k_core_on_frame` (listen-only) with a fake clock from the frame time stamp (`now = t + 1 s`, so that 0 stays "never set"). The AIS callback goes to `ais_on_message`. `n2k_core_tick` runs every 100 ms of simulated time.
- Every simulated second (the 1 Hz loop of `main/app_nav.c`): `bd_snapshot`, `nc_step`, `bd_snapshot`, `ais_step`, `eng_set_utc` / `eng_step`, `bd_snapshot`, `mon_step`, plus `alm_tick`.
- Events go through a queue (like the target) and a copy of the router of `main/app_events.c` (integrity, heading, log failed, AIS risk and SART, service, N2K device) into `alm_raise/clear/reraise`. The alarm module's own events are the alarm timeline.
- Configuration is copied from `main/app_cfg.c` (`app_cfg_navcore/ais/monitor`, alarm enables) on top of the settings defaults, so the values equal a freshly flashed unit. One deliberate difference: the boat draft is set to 1.9 m, otherwise the monitor raises its "Set boat draft" hint (`DATA_MISSING`, key `ND_F_DEPTH_KEEL`) in every scenario.
- `--g9` is a diagnostic: it sets `has_second_gnss` and feeds `nc_second_gnss` from 129025 of address 24. The target does neither.
- Output JSON: `events` (integrity changes with check bits, alarm raise/clear/ack, AIS risk changes with CPA/TCPA, AIS pos? changes, heading lost/restored, log failed), `samples` every 10 s (state, EP valid, |EP - truth|, |BEST - truth|, r(t), flags, check bits, clock error), `states` (one state digit per second) and `bits` (check bits per second). `--trace` writes a per-second CSV for debugging.
- Truth positions are read from the `track` block of the truth file with a small number-array scanner (no JSON library).

## What verify.py checks

PASS/FAIL per check. Entries the truth file marks `advisory` are printed as ADVISORY and never fail. Nothing is loosened beyond what the truth README states (AIS +-30 s).

| Check | Meaning |
|---|---|
| replay covers scenario | steps >= duration - 5 s |
| start-up | not TRUSTED in the first 60 s, TRUSTED by `trusted_by_s` (SPEC 6.8) |
| `Ex#n state` | every second in `reached_by_s .. hold_through_s` is in `state_in` |
| `check Gn active` | integrity check bit Gn (suspect or reject) is set at some second between the event and `hold_through_s`; each listed check separately |
| `alarm X` | the alarm (or event) was raised after the event and by `alarm_by_s` (default `reached_by_s`) |
| `EP error <= r(t)` | all 10 s samples in EP mode between event and hold: \|EP - truth\| <= r(t) |
| `ep_valid`, `ep_uses`, `clock` | `ep_valid` sample flag; navcore flags LOG_FAILED/SPEED_EST for `sog_derived_stw`; \|UTC error\| <= limit |
| `G9 check active` | the replayed configuration has G9 enabled (the target does not) |
| AIS risk timeline +-30 s | for every second the actual risk level equals the expected level at some time within +-30 s |
| AIS pos? | flagged within 5 s of the jump, cleared by `cleared_by_s` |
| normal_sail | no non-AIS alarm, exactly one integrity change |

The INFO line shows the maximum EP/BEST error and the number of AIS risk reversals within 10 s (alarm chatter).

## Current results (regenerated scenarios, 12 runs: 11 scenarios + target-config assertion)

| Scenario | Pass | Fail |
|---|---|---|
| ais_geometries | 13 | 0 |
| gnss_drag_2kn | 11 | 0 |
| gnss_dropout_30min | 10 | 0 |
| gnss_dropout_nofix | 8 | 0 |
| gnss_frozen | 12 | 0 |
| gnss_jump_20nm | 14 | 0 |
| gnss_second_source (replayed with `--g9`: boat with two GNSS receivers) | 14 | 0 |
| gnss_second_source (target cfg, no G9: G9 never active, state stays TRUSTED) | 4 | 0 |
| gnss_time_jump_3h | 10 | 0 |
| normal_sail | 9 | 0 |
| orca_heading_loss_ep | 16 | 1 |
| paddlewheel_fouled | 12 | 0 |

Remaining failure, orca_heading_loss_ep `alarm window ais_unreliable`: the truth expects the alarm from 1091 s +-30 s (r(t) > 0.5 NM). The firmware raises it at 851 s, when the state becomes EP_INVALID (position unknown, 846 s plus 5 s debounce), and clears it at 1866 s. SPEC F-AIS-11 raises the alarm in both cases ("r(t) > 0.5 NM, or while no position exists (EP_INVALID)"), so the truth window should start at the EP_INVALID entry (about 851 s). Truth file issue, firmware follows the SPEC.

Unknown truth keys never crash verify.py: they produce a SKIP line. `cpa_tcpa_series` is informational and not compared.
