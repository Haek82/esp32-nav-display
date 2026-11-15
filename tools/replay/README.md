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

## Current results (11 scenarios, all 11 FAIL)

| Scenario | Pass | Fail | Failing checks |
|---|---|---|---|
| normal_sail | 8 | 1 | KAJSA risk tail (A) |
| gnss_dropout_30min | 9 | 1 | KAJSA (A) |
| gnss_dropout_nofix | 7 | 1 | KAJSA (A) |
| gnss_jump_20nm | 12 | 2 | G10 never active (B), KAJSA (A) |
| gnss_drag_2kn | 5 | 4 | suspect and reject 35 / 25 s late, alarm 25 s late (C), KAJSA (A) |
| gnss_frozen | 11 | 1 | KAJSA (A) |
| gnss_time_jump_3h | 9 | 1 | KAJSA (A) |
| gnss_second_source | 8 | 6 | G9 not active on the target (D), KAJSA (A) |
| orca_heading_loss_ep | 9 | 4 (+1 advisory) | EP_INVALID not in `state_in` x2, `ep_valid` (E), KAJSA (F) |
| paddlewheel_fouled | 11 | 1 | KAJSA (A) |
| ais_geometries | 7 | 6 | SEA BREEZE early warnings, MV LUNA, SART end (G), pos? clear x3 (H) |
| diag: gnss_second_source `--g9` | 13 | 1 | KAJSA only |

All integrity-state, alarm and EP-error checks of dropout_30min, dropout_nofix, frozen, time_jump_3h, paddlewheel_fouled and jump_20nm (except G10) pass.

### Diagnoses

- **(A) KAJSA (230555010, Class B, true CPA 1667 m, 185 m inside the 1 NM warning line).** Own SOG/COG are the raw GNSS values, so CPA scatters 1740-1980 m and the TCPA of this near-parallel pass flips sign. The risk chatters warning/none (12-26 reversals per scenario, each with an alarm raise and clear) and reappears at 1840-1850 s although the truth says none from 1801 s (10 s outside the +-30 s window). Cause: firmware (no smoothing or hysteresis in `ais_step`) plus a marginal scenario.
- **(B) G10 never fires in gnss_jump_20nm.** Scenario generator bug: `tools/scenarios/n2kgen.py:177,181` encodes PGN 129540 with 14 bytes (112 bits) per satellite; the canboat layout and the codec (`components/n2k/codec/src/n2k_pgn.c`, `dec_gnss_sats`, stride 96 bits) use 12 bytes. Decoded SNR is garbage (min -2.5, max 194 dB-Hz with 12 sats), so the flat 47 dB pattern is never seen. Not a firmware bug; the G10 path (`nc.c:610-615`) is untested until the generator is fixed.
- **(C) gnss_drag_2kn.** Firmware: SUSPECT at 700 s (G3), REJECTED at 715 s, alarm at 715 s. Truth expects SUSPECT by 665 and REJECTED by 690 (50 m reached at about 650 s). The firmware applies max(50 m, 3 sigma) (`nc.c:504,524`), the truth note ignores the sigma term. Probable cause, not verified in detail: truth deadline too tight (offset at 700 s is about 100 m).
- **(D) gnss_second_source.** The target never enables G9 (`nc.c:39` `has_second_gnss=false`, `main/app_cfg.c:49`, nobody calls `nc_second_gnss`; SPEC 6.4: inactive on this boat). The scenario cannot pass with target wiring. With `--g9` all state and check expectations pass (diag row), so the navcore G9 logic itself works.
- **(E) orca_heading_loss_ep state and ep_valid.** The truth file is inconsistent with itself: it expects the alarm `dr_not_possible` (raised only in state EP_INVALID, `main/app_events.c`) and `ep_valid False`, but lists only REJECTED/LOST in `state_in`. The firmware enters EP_INVALID at 846 s (heading lost 725 s + 120 s hold; alarm at 846 s, deadline 850 s) and stays until heading returns at 1501 s. `nc_status_t.ep_valid` stays true in EP_INVALID by design (`nc.h`: EP last value, greyed); r(t) keeps growing (2343 m at 1500 s, EP error 2269 m, inside r(t)). Advisory E4: the firmware auto-recovers to TRUSTED at 1861 s (60 s inside r(t) after REJECTED at 1801 s), which answers the open question with "yes, auto-accept".
- **(F) KAJSA in orca_heading_loss_ep (270 s).** In EP_INVALID the EP stops; after heading returns (1501 s) the EP restarts from the 650 s old position, 2.27 km behind. CPA is then computed from the wrong own position (CPA 3681 m, risk none). The truth timeline uses the true position and cannot be met by a receiver without GNSS and heading. The firmware is consistent with r(t), but AIS uses the EP without regard to r (2.3 km).
- **(G) ais_geometries.** SEA BREEZE (Class B overtaking, TCPA near the 1200 s line for a long time): warnings flap at 69-116 s (firmware TCPA 1110-1300 s against about 1430 s true), 87 s outside tolerance. MV LUNA (anchored): flapping at 636-720 s, 5 s outside. Same cause as (A). AIS-SART: the firmware keeps the SART risk until the target is declared lost (to 1856 s, last report 1500 s); the truth expects none at 1504 s. Design difference (keeping a SART alarm 6 minutes after the signal stops is the safer behaviour); SPEC or truth must state which is wanted.
- **(H) pos? clearing.** The firmware clears `pos_suspect` on the third consistent report after the jump report (`components/ais/src/ais.c:221-229`: the jump report resets the counter to 0), so 631 s for a jump at 600 s with reports every 10 s. The truth counts the jump report as the first (cleared by 620 s). One report (10 s) difference; SPEC 6.8 "3 consistent reports" is ambiguous.

### Firmware findings

1. AIS CPA/TCPA use unsmoothed GNSS SOG/COG and have no hysteresis: alarm chatter at the warning/danger boundaries (85 risk reversals within 10 s in ais_geometries, 12-26 per scenario in the others).
2. AIS keeps computing CPA on a frozen EP after a long EP_INVALID phase (F).
3. G9 is never active on the target (by design, D).
