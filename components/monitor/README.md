# monitor (T40b)

Pure C11 threshold-alarm monitor (`mon_*`). Raises and clears, through `alm_raise` / `alm_clear`, the SPEC §8 alarms that no other module owns. No clocks, no malloc, no hardware. Single task use (the nav task, under `app_lock()`). Tests: `powershell -ExecutionPolicy Bypass -File tools/test.ps1 monitor`.

```c
mon_t m; mon_config_t c; mon_config_default(&c); mon_init(&m, &c);
every second: bd_snapshot(&snap); mon_step(&m, &snap, n2k_frame_counter, now);
settings changed: mon_set_config(&m, &c, now);   // clears alarms of rules that became disabled
```

## Rules

All thresholds are in `mon_config_t` (SI). `debounce_s` (default 5) applies to raising **and** clearing, so one bad (or good) sample never changes an alarm. Inside a hysteresis band neither streak counts. Stale data counts as "condition gone" (the Data missing alarm covers instrument loss). While an alarm is on, `alm_raise` is repeated every step to refresh its text.

| Alarm (key) | Raised when | Clears when | Prio |
|---|---|---|---|
| SHALLOW_WATER (0) | `DEPTH_KEEL` < 2.5 m | > 2.5 + 0.3 m | High |
| DATA_MISSING (`ND_F_DEPTH_KEEL`) | `DEPTH_KEEL` not fresh but `DEPTH_TRANSDUCER` fresh: "Set boat draft for the shallow alarm". The shallow alarm never uses transducer depth. | keel depth fresh again | Low |
| DEEP_WATER (0), default off | `DEPTH_KEEL` > 30 m | < 30 - 0.3 m | Medium |
| BATT_SOC_LOW (0) | `HOUSE_SOC` < 0.20 | > 0.22 | Medium |
| BATT_VOLT_LOW (0) | `HOUSE_V` < 12.8 V | > 12.9 V | Medium |
| BATT_VOLT_HIGH (0) | `HOUSE_V` > 14.6 V | < 14.5 V | Medium |
| STARTER_BATT_LOW (0) | `STARTER_V` < 12.2 V and `ENGINE_STATE` is not ON (unknown counts as not on) | > 12.3 V, or engine ON | Medium |
| VICTRON_ERROR (1 Orion, 2 IP22) | `ORION_ERROR` / `CHG_ERROR` fresh and non-zero | zero, or stale | Medium |
| N2K_BUS_SILENT (0) | the `n2k_frames` argument unchanged for `n2k_silent_s` (5 s); no extra debounce | counter moves | Medium |
| DATA_MISSING (`ND_F_HDG_MAG`, `ND_F_STW`, `ND_F_AWA`, `ND_F_DEPTH_TRANSDUCER`) | field was heard from once (no instrument = no alarm), is stale now, and `BEST_SOG` or `STW` > 1 kn (underway). Once raised it stays until the data is back. | field fresh | Low |

### RuuviTag rules (SPEC F-RUU-6), `mon_ruu_step`

Input: one `mon_ruu_tag_t` per slot (plain data, filled by `app_monitor.c` from `app_ruuvi_get`; the monitor does not depend on ruuvi or settings). Per-tag limits and enables come from the saved tag. Global switches are in `mon_config_t`: `ruu_press_en` / `ruu_press_pa` (default on, 400 Pa = 4 hPa in 3 h) and `ruu_silent_en` (one setting for silent and battery low).

| Alarm (key = slot) | Raised when | Clears when | Prio |
|---|---|---|---|
| TAG_TEMP_LOW | temp < limit for 10 min (continuous) | temp >= limit + 0.5 degC (at once) | Medium |
| TAG_TEMP_HIGH | temp > limit for 10 min | temp <= limit - 0.5 degC | Medium |
| TAG_HUMID_HIGH | humidity > limit for 60 min | humidity <= limit - 3 % | Medium |
| TAG_SILENT | heard at least once since start-up, then no advert for 15 min | next advert (at once) | Low |
| TAG_BATT_LOW | below 2.5 V (2.3 V under 0 degC, 2.0 V under -20 degC) for 60 min | 0.1 V above the limit in use | Low |
| PRESSURE_FALLING (0) | `ND_F_PRESSURE_3H` fresh and fall >= limit (immediate) | fall <= limit - 1 hPa, or not fresh | Medium |

- A value that is not fresh (`fresh_*` false) pauses its timer: nothing starts and no time is counted across the gap; an active alarm stays. When the tag goes silent, its value alarms clear and TAG_SILENT takes over.
- Turning a rule off, removing a tag, or putting another MAC in the slot removes its alarm and timers at once (no cleared entry waits for ACK).
- Changing a limit restarts the streak of a rule that is not on. A raised alarm stays while the value is still beyond the new limit, and clears at once if it is inside the new band.
- Texts use the tag name cut to 16 bytes and °C (the monitor has no unit setting).

`n2k_frames` is any value that changes whenever the bus delivers data; the monitor does not depend on the n2k component. `alm_set_enabled` is separate: a disabled alarm id refuses the raise, and the monitor's `*_en` flags additionally stop evaluating and clear the alarm.

`mon_rule_active(m, MON_R_*)` tells whether a rule currently holds its alarm.
