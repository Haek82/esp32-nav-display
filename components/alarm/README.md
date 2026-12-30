# alarm (T24)

Pure C11 alarm manager (`alm_*`, `nd_alarm_id_t`). No clocks, no malloc after init, no hardware: outputs go through `alm_callbacks_t`. Single-task use (the alarm task); do not call `alm_*` from inside a callback. Tests: `powershell -ExecutionPolicy Bypass -File tools/test.ps1 alarm`.

## Alarm ids and keys

An alarm instance is `(id, key)`. Up to 32 are active at once. `key` is 0 for singletons.

| id | key | default prio | page | default |
|---|---|---|---|---|
| AIS_DANGER, AIS_PROXIMITY | MMSI | High | AIS | on |
| AIS_SART | MMSI (970/972/974) | High | AIS | on, **cannot be disabled** |
| GNSS_REJECTED, GNSS_LOST | 0 | High | NAV | on |
| GNSS_SUSPECT | 0 | Medium | NAV | on |
| SHALLOW_WATER | 0 | High | NAV | on |
| DEEP_WATER (F-DEP-2, optional) | 0 | Medium | NAV | **off** |
| BATT_SOC_LOW, BATT_VOLT_LOW, BATT_VOLT_HIGH, STARTER_BATT_LOW | 0 | Medium | ENERGY | on |
| VICTRON_ERROR | device index | Medium | ENERGY | on |
| SERVICE_DUE | 0 | Low | ENERGY | on |
| N2K_BUS_SILENT | 0 | Medium | DASH | on |
| N2K_DEVICE_MISSING | registry index | Low (High for the Orca: caller passes) | DASH | on |
| DATA_MISSING | `nd_field_t` | Low | DASH | on |
| HEADING_LOST | 0 | High in EP mode, otherwise Medium (caller passes) | NAV | on |
| DR_NOT_POSSIBLE | 0 | High | NAV | on |
| TAG_TEMP_LOW, TAG_TEMP_HIGH, TAG_HUMID_HIGH | RuuviTag slot 0..7 | Medium | DASH | on (per tag: off unless set) |
| TAG_SILENT, TAG_BATT_LOW | RuuviTag slot 0..7 | Low | DASH | on (one setting for both) |
| PRESSURE_FALLING | 0 | Medium | DASH | on (setting) |

The priority is an argument to `alm_raise` (`alm_default_prio()` gives the table value). Page jumps only happen for High.

## Lifecycle rules

State per instance: `active` (condition present) and `acked`.

- **Shown** until it is both acked and cleared (SPEC §8).
- `alm_raise` on a new instance: added, `ND_EV_ALARM_RAISED`, High: page jump (unless touched in the last 30 s) + boost + fast beeps; Medium: chime window.
- `alm_raise` on an **existing** instance (the caller may call it every cycle): only the text is refreshed. No event, no jump. Ack state is kept, so an acked alarm stays acked. Exceptions:
  - Condition came back while cleared-but-unacked: becomes active again, RAISED event, no second page jump.
  - **Escalation** (Low->Medium, or anything->High, e.g. Heading lost entering EP mode): the ack is dropped and the alarm alerts as new. De-escalation just changes the priority and keeps the ack state.
- `alm_reraise` is the explicit "alert again" (F-AIS-9: the AIS component decides when CPA/TCPA got worse): clears the ack, new RAISED event, page jump, boost, buzzer. `ND_ERR_NOT_FOUND` if the instance is not present (use `alm_raise`).
- `alm_clear` (condition gone): CLEARED event once. Acked: removed. Unacked: stays shown as inactive until ACK. Clearing an unknown instance returns `ND_ERR_NOT_FOUND` with no event.
- `alm_ack` (tap ACK): ACKED event. Still active: the alarm **stays listed and in the banner, but acked** (banner `acked=true` so the UI stops flashing; boost and beeps stop). Already cleared: removed. `alm_ack_banner` acks the banner alarm, `alm_ack_all` everything.
- Every raise/ack/clear emits `ND_EV_ALARM_RAISED/ACKED/CLEARED` with `a = id`, `b = priority`, `u = key`, `time = now`.
- **Enable flags** (`alm_set_enabled`): per id. Raising a disabled id returns `ND_ERR_STATE`. Disabling removes its instances with CLEARED events, so the AIS component can suppress/disable (harbour mode) and clear cleanly. Disabling SART returns `ND_ERR_STATE` and leaves it on.
- **Table full:** a new instance of equal or lower priority than everything in the table returns `ND_ERR_FULL`. A more important one displaces the worst entry (lowest priority, acked before unacked, newest first) with a CLEARED event for it. `alm_dropped_count()` counts refusals/displacements.

## Outputs (callbacks, called only on change, from inside the `alm_*` call)

- `banner(b)`: `valid=false` means none. Choice: **unacked before acked**, then highest priority, then oldest raise, then insertion order. So an acked High never hides an unacked Medium. If everything is acked but still active, the highest-priority acked alarm remains (greyed, `acked=true`). `more` = other alarms shown. Low alarms are included: the UI shows Low as a status-bar icon only (SPEC §8).
- `backlight_boost(bool)`: true while any High alarm is **unacknowledged** (including cleared-but-unacked). Ack drops it even if the condition remains.
- `page_jump(page)`: once per High raise/escalation/reraise, not when the user touched the screen within 30 s (`alm_user_activity(now)`, suppressed while `now - last_touch < 30000`). Boost is not suppressed by touch. Page by id: AIS, NAV, DASH, ENERGY (table above).
- `buzzer_pattern(p)`: level output. `FAST_BEEPS` while any High is unacked. `CHIMES3` for 3 s (`ALM_CHIME_MS`) after a Medium raise, only while a Medium is unacked; `alm_tick(now)` (2 Hz) ends the window. Low: none. **Night mute** (`alm_set_night_mute`) forces NONE for Medium/Low only; High is never muted, and mute does not affect banners, boost or page jumps.
- `event`: see above (the callback `ctx` is passed as the sink ctx).

## Query API

`alm_list(out, max)` sorted by priority (High first), then raise time, then insertion order. `alm_counts()` (total/unacked and per priority). `alm_find()`, `alm_get_banner()`, `alm_backlight_boost()`, `alm_buzzer_pattern()`.
