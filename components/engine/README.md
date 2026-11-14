# engine (T27, pure C)

Engine running detection, engine hours, service reminder and sail/motor split
(SPEC F-VIC-7, F-VIC-9). Pure C: no heap, no clocks. Time is passed in.

API: `include/eng.h`. Tests: `test/host/test_engine.c` (21 tests).
Run: `powershell -ExecutionPolicy Bypass -File tools/test.ps1 engine`.

## Rules

Engine state comes only from the Orion XS device state (`ND_F_ORION_STATE`), via
`vic_state_is_charging()`. No voltage thresholds are used.

- **ON:** the Orion value is fresh and has been a charging state for at least 10 s.
  Emits `ND_EV_ENGINE_START`.
- **OFF:** the Orion value is fresh and has been not charging for at least 30 s.
  Emits `ND_EV_ENGINE_STOP` with `a` = Orion off-reason bits (`ND_F_ORION_OFF_REASON`)
  and `f` = run seconds.
- **UNKNOWN:** the Orion value is older than 60 s, or is 0xFF (not available).
  Counters pause while unknown. The charge and idle timers are reset.
- A run stays open across UNKNOWN. When fresh data returns, the state goes back to
  ON or OFF from the open run, without a new start event. A stop is only emitted by the
  30 s not-charging rule.
- The charge and idle timers restart on every change of charging state, so a charging
  blip shorter than 10 s never starts a run.
- **Back-dating:** the run starts at the first charging sample and stops at the first
  not-charging sample. The 10 s and 30 s confirmation windows are part of the run only
  if the streak confirms. The START event carries the start time, and the STOP event
  carries the stop time and the run seconds, both back-dated the same way. A 20 min run
  therefore reports 1200 s exactly.
- **Counting:** each interval [previous sample, now] is credited by the state at its
  start sample. Run, today, trip, season and total seconds are credited while ON.
  Intervals next to an UNKNOWN sample are not credited. Pending time is dropped when
  the Orion value goes UNKNOWN.
- **Pending window:** while the raw charging state disagrees with the engine state, the
  interval goes to a pending window. The window resolves when the streak confirms or
  reverts:
  - start confirmed (10 s charging): engine time and motor distance, from the first
    charging sample;
  - stop confirmed (30 s not charging): no engine time, sail distance;
  - blip (charging ends before 10 s): sail distance, no engine time;
  - charging resumes before 30 s: engine time and motor distance, as before.
- **Speed:** the speed at the start sample of the interval. `ND_F_BEST_SOG` if fresh,
  otherwise `ND_F_STW` if fresh, otherwise 0.
- **Displayed run:** `ND_F_ENGINE_RUN_S` = run seconds, plus the pending window while a
  run is open.
- **Published:** `ND_F_ENGINE_STATE` (`nd_engine_state_t`) and `ND_F_ENGINE_RUN_S`
  (0 when no run is open), both `ND_SRC_COMPUTED`, written on every step.

### Total hours and service

- `eng_total_hours()` = total seconds / 3600 + `hour_meter_offset_h`.
- Service is due when the hours since the last service reach `service_interval_h`
  (default 100; 0 = off), or when the months since it reach `service_interval_months`
  (default 0 = off). A month is 30.436875 days.
- Months need a UTC time. The first valid `utc_now` passed to `eng_service_due` becomes
  the anchor if none is saved.
- `eng_service_due()` emits `ND_EV_SERVICE_DUE` once, on the transition to due. The
  flag clears in `eng_service_done()`, which also emits `ND_EV_SERVICE_DONE` and sets
  the new reference point.
- `eng_step()` checks the service reminder once a minute, using the UTC from the last
  `eng_set_utc()` call. The UI may also call `eng_service_due()` directly.

### Day summary and persistence

- `eng_new_day()` fills runs started today, engine seconds, motor NM and sail NM, then
  resets today's counters. The open run keeps going. `alternator_ah` is an input: the
  caller sets it before the call, and it is passed through unchanged.
- `eng_persist_due()` returns true once per 60 s while a run is open (the first one
  60 s after the start). Save `eng_get_persist()` when it returns true, and also after
  the stop event.

## Units

Internal distances are metres (`motor_today_m`, and so on). The day summary is in NM.
Seconds are `double`.

## Caller notes

- Call `eng_step()` about once per second. The interval is the time since the previous
  call, so a longer gap is credited in full while the state is known.
- Call `eng_set_utc()` whenever a UTC time is known.
- `eng_reset_trip()` clears trip engine seconds and trip motor/sail distance.
  `eng_reset_season()` clears season engine seconds. Lifetime total and today are not
  touched.
- `eng_state_t` is caller storage. Its fields are private; use only the API.
