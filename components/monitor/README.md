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

`n2k_frames` is any value that changes whenever the bus delivers data; the monitor does not depend on the n2k component. `alm_set_enabled` is separate: a disabled alarm id refuses the raise, and the monitor's `*_en` flags additionally stop evaluating and clear the alarm.

`mon_rule_active(m, MON_R_*)` tells whether a rule currently holds its alarm.
