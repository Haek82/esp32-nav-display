# settings (T16)

Settings model for the nav display: a table-driven list of every configurable value in the SPEC. It has a pure-C core (`set.c`, host-tested), a RAM backend for tests (`set_ram.c`), and two target-only files (`set_nvs.c`, `set_config_json.c`) that are not in `host_sources.cmake` and were written without a target build (see below).

## API (`set.h`)

- `set_init()`, `set_set_backend(&be)`, `set_load()` (missing or invalid stored values become the default).
- Getters: `set_get_f/i/b`, `set_get_str`, `set_get_blob`. Numeric getters work for every numeric type.
- Setters: `set_put_f/i/b/str/blob` validate type and range (`ND_ERR_ARG`, `ND_ERR_RANGE`) and mark dirty only on a real change. `set_reset(id)`, `set_reset_all()`.
- `set_dirty()`, `set_generation()`, `set_flush(now, force)`: writes only the changed keys, then commits, at most once per 60 s unless forced (NF-4). Returns `ND_OK`, `ND_ERR_STATE` (deferred by the rate limit), `ND_ERR_IO` (backend failed, stays dirty) or `ND_ERR_ARG` (no backend).
- `set_dump(buf, cap)`: `key=value` text. Victron keys print as `<set>` / `<unset>` only (NF-9).
- `set_put_victron(slot, mac_hex, key_hex)`, `set_parse_hex()`. Slots: 0 BMV-712, 1 Orion XS, 2 IP22.
- Router credentials for the weather client (W3): `set_put_wifi(ssid, pass)`, `set_clear_wifi()`, `set_wifi_is_set()` (all the UI may show: "set" / "not set"), `set_get_wifi(ssid, cap, pass, cap)` (for the Wi-Fi client only). The SSID (32 bytes) and password (63 characters, the WPA2 maximum) do not fit a settings string (31), so they are stored as zero padded secret blobs like the Victron keys (`wifi_ssid0/1`, `wifi_pw0..3`). `set_dump()` prints them as `<set>` / `<unset>`. Never log them.
- Target only (`set_nvs.h`): `set_nvs_backend_init()`, `set_nvs_erase_all()`, `set_config_json_import("/sdcard/config.json", &res)`, `set_config_json_apply(text, len, &res)`.

Boot sequence: `nvs_flash_init()`; `set_init()`; `set_nvs_backend_init(&be)`; `set_set_backend(&be)`; `set_load()`; `set_config_json_import(...)` (ignore `ND_ERR_NOT_FOUND`). Then call `set_flush(now, false)` from a 1 Hz platform task, and `set_flush(now, true)` before a planned reboot.

Storage: every setting is one NVS blob under its key in namespace `nd_set` (bool 1 byte, int/enum int32, float double, string with NUL, blob raw bytes). A stored value that is out of range or has the wrong size is ignored and the default is used.

## Saved RuuviTags (`set_ruuvi.h`, SPEC 18)

8 slots, one 40-byte versioned record per slot (NVS keys `ruu0`..`ruu7`, same namespace), not part of the table below. Record: MAC, name (UTF-8, 23 bytes, cut at a character boundary), use (none / outside air / cabin), barometer, pressure correction (-20..+20 hPa, 0.1), low/high temperature alarm (on + degC) and high humidity alarm (on + %). New tag: alarms off, 3 degC, 30 degC, 80 %, correction 0.

- `set_ruuvi_load(&be)` after `set_load()`; `get`, `put`, `clear`, `find`, `first_free`, `generation`.
- `put` keeps a MAC in one slot and at most one tag per use and one barometer (taken from the other slot, reported in `others`); a tag added when there is no barometer becomes it.
- Missing, corrupt or unknown-version records read as empty. An empty slot is stored as a record with no "used" flag.
- Deferred writes: `set_flush()` flushes the tags too (60 s limit unless forced), `set_dirty()` includes them, `set_reset_all()` clears them.
- `set_ruuvi_put_transient()`: a slot that is never stored (demo tags).

## config.json (SD card)

```json
{ "victron": {
    "bmv":   { "mac": "AA:BB:CC:DD:EE:FF", "key": "32 hex digits" },
    "orion": { "mac": "...", "key": "..." },
    "ip22":  { "mac": "...", "key": "..." } },
  "wifi": { "ssid": "router network", "password": "8..63 characters, or empty for an open network" } }
```

The `wifi` entry is the test hook for the weather client until the Settings page exists (W6): put the file on the SD card, boot once, then delete the `wifi` entry (the values are now in NVS). `config.json` is in `.gitignore`.

MAC separators `:`, `-` or space are ignored. A slot with a bad MAC or key is skipped as a whole and counted in `errors`. Keys are never logged.

## Units

SI like the rest of the firmware: metres, m/s, radians, seconds, volts, fractions 0..1. The Meaning column gives the human value. Exceptions: engine time (hours), `leeway_k` (kn^2), `log_raw_mb` (MB). Durations are in seconds, so 12 min is 720.

## Table of all settings

Ids are `SET_<Id>`. Defaults are the SPEC values converted to SI. Where the SPEC gives no value, the Meaning column says so.

| Id | NVS key | Type | Default | Range | Unit | Meaning |
|---|---|---|---|---|---|---|
| `BOAT_DRAFT` | `boat_draft` | float | 0 | 0 .. 10 | m | Keel draft below waterline (SPEC gives no default: 0 = not set) |
| `BOAT_XDCR_DEPTH` | `xdcr_depth` | float | 0 | 0 .. 10 | m | Depth transducer below waterline (0 = not set) |
| `BOAT_KEEL_OFFSET` | `keel_offset` | float | 0 | -5 .. 5 | m | Extra correction added to depth below keel; keel is draft minus transducer depth |
| `DEPTH_REF` | `depth_ref` | enum | 0 | 0 .. 1 |  | Depth shown: 0 below keel, 1 below surface |
| `BOAT_DEV_ENABLE` | `dev_enable` | bool | false | - |  | Apply the 8-point deviation table (F-HDG-3) |
| `BOAT_DEV0` | `dev_0` | float | 0 | -0.523599 .. 0.523599 | rad | Deviation at magnetic heading 000 (+/-30 deg) |
| `BOAT_DEV1` | `dev_1` | float | 0 | -0.523599 .. 0.523599 | rad | Deviation at 045 |
| `BOAT_DEV2` | `dev_2` | float | 0 | -0.523599 .. 0.523599 | rad | Deviation at 090 |
| `BOAT_DEV3` | `dev_3` | float | 0 | -0.523599 .. 0.523599 | rad | Deviation at 135 |
| `BOAT_DEV4` | `dev_4` | float | 0 | -0.523599 .. 0.523599 | rad | Deviation at 180 |
| `BOAT_DEV5` | `dev_5` | float | 0 | -0.523599 .. 0.523599 | rad | Deviation at 225 |
| `BOAT_DEV6` | `dev_6` | float | 0 | -0.523599 .. 0.523599 | rad | Deviation at 270 |
| `BOAT_DEV7` | `dev_7` | float | 0 | -0.523599 .. 0.523599 | rad | Deviation at 315 |
| `BOAT_LEEWAY_K` | `leeway_k` | float | 0 | 0 .. 100 | kn^2 | Leeway K: leeway = K*heel/STW_kn^2 (6.2); 0 = off |
| `BOAT_HDG_GNSS` | `hdg_gnss` | bool | false | - |  | heading_is_gnss_based: permanent warning on Nav page (F-HDG-4) |
| `BOAT_TW_SOURCE` | `tw_source` | enum | 0 | 0 .. 1 |  | true_wind_source: 0 own, 1 Orca (F-WIND-2a) |
| `BOAT_EP_CURRENT` | `ep_current` | bool | true | - |  | EP uses current (6.3) |
| `BOAT_WIND_HEEL` | `wind_heel` | bool | false | - |  | Heel correction of AWA (F-WIND-3) |
| `SRC_GNSS` | `pref_gnss` | blob | zero (unset) | 8 bytes |  | Pinned N2K NAME for GNSS (3.4); zero = automatic |
| `SRC_HEADING` | `pref_hdg` | blob | zero (unset) | 8 bytes |  | Pinned N2K NAME for heading/attitude; zero = automatic |
| `SRC_STW` | `pref_stw` | blob | zero (unset) | 8 bytes |  | Pinned N2K NAME for STW/log; zero = automatic |
| `SRC_DEPTH` | `pref_depth` | blob | zero (unset) | 8 bytes |  | Pinned N2K NAME for depth; zero = automatic |
| `SRC_WIND` | `pref_wind` | blob | zero (unset) | 8 bytes |  | Pinned N2K NAME for apparent wind; zero = automatic |
| `WIND_CMP_SPEED` | `wcmp_ms` | float | 1.02889 | 0.0514444 .. 10.2889 | m/s | Own vs Orca true wind: speed difference hint, 2 kn |
| `WIND_CMP_ANGLE` | `wcmp_rad` | float | 0.174533 | 0.0174533 .. 1.5708 | rad | Own vs Orca true wind: angle difference hint, 10 deg |
| `WIND_CMP_TIME` | `wcmp_s` | float | 300 | 10 .. 3600 | s | Own vs Orca true wind: sustained for 5 min |
| `WIND_AVG_S` | `wnd_avg_s` | float | 600 | 60 .. 3600 | s | Wind average and gust window, 10 min |
| `WIND_GUST_S` | `wnd_gust_s` | float | 3 | 1 .. 30 | s | Gust averaging time, 3 s |
| `G1_SUSP_S` | `g1_susp_s` | float | 3 | 0.5 .. 60 | s | G1 no GNSS data: suspect after 3 s |
| `G1_REJ_S` | `g1_rej_s` | float | 10 | 1 .. 300 | s | G1 no GNSS data: reject (LOST) after 10 s |
| `G2_SATS_SUSP` | `g2_sats_susp` | int | 5 | 1 .. 30 |  | G2 suspect when satellites used < 5 |
| `G2_HDOP_SUSP` | `g2_hdop_susp` | float | 4 | 0.5 .. 50 |  | G2 suspect when HDOP > 4 |
| `G2_SATS_REJ` | `g2_sats_rej` | int | 4 | 1 .. 30 |  | G2 reject when satellites used < 4 |
| `G3_SUSP_M` | `g3_susp_m` | float | 50 | 1 .. 10000 | m | G3 suspect: innovation > max(50 m, K*sigma) |
| `G3_SUSP_K` | `g3_susp_k` | float | 3 | 0.5 .. 20 |  | G3 suspect sigma multiplier, 3 |
| `G3_REJ_M` | `g3_rej_m` | float | 555.6 | 1 .. 100000 | m | G3 reject: innovation > max(0.3 NM, K*sigma) |
| `G3_REJ_K` | `g3_rej_k` | float | 5 | 0.5 .. 50 |  | G3 reject sigma multiplier, 5 |
| `G3_REJ_S` | `g3_rej_s` | float | 15 | 1 .. 600 | s | G3 reject when suspect for 15 s |
| `G4_SUSP` | `g4_susp_ms` | float | 10.2889 | 0.514444 .. 102.889 | m/s | G4 implied speed: suspect > 20 kn |
| `G4_REJ` | `g4_rej_ms` | float | 20.5778 | 0.514444 .. 102.889 | m/s | G4 implied speed: reject > 40 kn |
| `G5_SUSP` | `g5_susp_ms` | float | 1.02889 | 0.0514444 .. 25.7222 | m/s | G5 SOG vs EP speed: suspect \|diff\| > 2 kn |
| `G5_REJ` | `g5_rej_ms` | float | 2.57222 | 0.0514444 .. 25.7222 | m/s | G5 reject \|diff\| > 5 kn |
| `G5_TIME_S` | `g5_time_s` | float | 30 | 1 .. 600 | s | G5 duration, 30 s |
| `G6_SUSP` | `g6_susp_rad` | float | 0.523599 | 0.0174533 .. 3.14159 | rad | G6 COG vs CTW+current: suspect > 30 deg (suspect only) |
| `G6_TIME_S` | `g6_time_s` | float | 60 | 1 .. 600 | s | G6 duration, 60 s |
| `G6_STW_MIN` | `g6_stw_min` | float | 1.02889 | 0 .. 10.2889 | m/s | G6 only when STW > 2 kn |
| `G7_SUSP_S` | `g7_susp_s` | float | 2 | 0.1 .. 600 | s | G7 time jump / AIS base-station UTC diff: suspect > 2 s |
| `G7_REJ_S` | `g7_rej_s` | float | 60 | 1 .. 3600 | s | G7 reject > 60 s |
| `G8_SUSP_M` | `g8_susp_m` | float | 100 | 1 .. 10000 | m | G8 altitude: suspect \|alt\| > 100 m |
| `G8_REJ_M` | `g8_rej_m` | float | 500 | 1 .. 10000 | m | G8 reject \|alt\| > 500 m |
| `G9_SUSP_M` | `g9_susp_m` | float | 100 | 1 .. 100000 | m | G9 multi-source cross-check: suspect > 100 m |
| `G9_REJ_M` | `g9_rej_m` | float | 555.6 | 1 .. 100000 | m | G9 reject > 0.3 NM |
| `G10_SPAN_DB` | `g10_span_db` | float | 2 | 0.1 .. 20 | dB | G10 SNR spread of all satellites within +/-2 dB ... |
| `G10_SNR_MIN` | `g10_snr_min` | float | 45 | 20 .. 60 | dBHz | G10 ... and above 45 dB-Hz (suspect only) |
| `G11_SUSP_S` | `g11_susp_s` | float | 30 | 1 .. 600 | s | G11 frozen position: suspect after 30 s |
| `G11_REJ_S` | `g11_rej_s` | float | 60 | 1 .. 600 | s | G11 reject after 60 s |
| `G11_STW_MIN` | `g11_stw_min` | float | 0.514444 | 0 .. 10.2889 | m/s | G11 only while STW > 1 kn |
| `INT_STARTUP_S` | `int_startup_s` | float | 60 | 1 .. 600 | s | Clean GNSS needed after boot before TRUSTED (6.9) |
| `INT_CLEAR_S` | `int_clear_s` | float | 10 | 1 .. 600 | s | SUSPECT cleared after 10 s of clean checks (6.6) |
| `INT_REC_S` | `int_rec_s` | float | 60 | 1 .. 3600 | s | Auto-recover: GNSS consistent with EP for 60 s (6.6) |
| `INT_REC_HDOP` | `int_rec_hdop` | float | 2 | 0.5 .. 20 |  | Auto-recover: HDOP <= 2 |
| `EP_R_FIX` | `ep_r_fix` | float | 10 | 1 .. 1000 | m | EP r_fix after a GNSS fix, 10 m |
| `EP_R_FIX_MANUAL` | `ep_r_fix_man` | float | 185.2 | 1 .. 37040 | m | EP r_fix after a manual fix, 0.1 NM |
| `EP_A` | `ep_a` | float | 0.04 | 0 .. 1 |  | EP a: fraction of distance run, 0.04 (tighten after sea trial) |
| `EP_B` | `ep_b_ms` | float | 0.128611 | 0 .. 2.57222 | m/s | EP b: current uncertainty, 0.25 kn (tighten after sea trial) |
| `CUR_TAU_S` | `cur_tau_s` | float | 600 | 60 .. 7200 | s | Current EMA time constant, 10 min (6.3) |
| `CUR_STW_MIN` | `cur_stw_min` | float | 0.514444 | 0 .. 5.14444 | m/s | Current estimated only with STW > 1 kn |
| `CUR_ROT_MAX` | `cur_rot_max` | float | 0.00290888 | 2.90888e-05 .. 0.0523599 | rad/s | Low confidence above \|ROT\| 10 deg/min |
| `CUR_WARM_S` | `cur_warm_s` | float | 600 | 0 .. 7200 | s | Low confidence for first 10 min |
| `LOGF_STW` | `logf_stw` | float | 0.154333 | 0 .. 2.57222 | m/s | Log failed when STW < 0.3 kn ... |
| `LOGF_SOG` | `logf_sog` | float | 1.02889 | 0 .. 10.2889 | m/s | ... while SOG > 2 kn ... |
| `LOGF_TIME_S` | `logf_time_s` | float | 60 | 5 .. 3600 | s | ... for more than 60 s with trusted GNSS (6.2) |
| `HDG_HOLD_S` | `hdg_hold_s` | float | 120 | 10 .. 3600 | s | EP continues on last heading for 2 min after heading loss (6.9) |
| `HDG_LOST_K` | `hdg_lost_k` | float | 3 | 1 .. 20 |  | Uncertainty grows x3 faster while heading is lost |
| `DRLEG_S` | `drleg_s` | float | 3600 | 60 .. 86400 | s | DR leg auto-restart interval, 60 min (6.7) |
| `AIS_ENABLE` | `ais_en` | bool | true | - |  | AIS alarms on (SART/MOB/EPIRB cannot be disabled) |
| `AIS_DNG_CPA` | `ais_dng_cpa` | float | 926 | 10 .. 37040 | m | Danger: CPA < 0.5 NM ... |
| `AIS_DNG_TCPA` | `ais_dng_tcpa` | float | 720 | 10 .. 7200 | s | ... and 0 < TCPA < 12 min |
| `AIS_WRN_CPA` | `ais_wrn_cpa` | float | 1852 | 10 .. 37040 | m | Warning: CPA < 1.0 NM ... |
| `AIS_WRN_TCPA` | `ais_wrn_tcpa` | float | 1200 | 10 .. 7200 | s | ... and 0 < TCPA < 20 min |
| `AIS_PRX_RANGE` | `ais_prx_rng` | float | 463 | 10 .. 18520 | m | Proximity alarm: range < 0.25 NM |
| `AIS_PRX_SOG` | `ais_prx_sog` | float | 0.257222 | 0 .. 2.57222 | m/s | Proximity exempt if target SOG < 0.5 kn and anchored/moored |
| `AIS_REST_SOG` | `ais_rest_sog` | float | 0.257222 | 0 .. 2.57222 | m/s | No CPA alarm when both own and target SOG < 0.5 kn (F-AIS-8) |
| `AIS_HARBOUR_S` | `ais_harb_s` | float | 3600 | 0 .. 86400 | s | Harbour mode mute time, 1 h; 0 = no timer (until switched off) |
| `AIS_ACK_CPA` | `ais_ack_cpa` | float | 370.4 | 1 .. 9260 | m | Ack re-alarms when CPA becomes 0.2 NM smaller (F-AIS-9) |
| `AIS_ACK_TCPA_K` | `ais_ack_tk` | float | 0.5 | 0.1 .. 0.99 |  | Ack re-alarms when TCPA falls to this fraction (halves) |
| `AIS_LOST_A_S` | `ais_lost_a` | float | 180 | 30 .. 7200 | s | Class A target lost after 3 min (F-AIS-2) |
| `AIS_LOST_B_S` | `ais_lost_b` | float | 360 | 30 .. 7200 | s | Class B target lost after 6 min |
| `AIS_LOST_ATON_S` | `ais_lost_aton` | float | 600 | 30 .. 7200 | s | AtoN lost after 10 min |
| `AIS_REMOVE_K` | `ais_rm_k` | float | 2 | 1 .. 10 |  | Target removed after 2x the lost time |
| `AIS_POSQ_SPEED` | `ais_pos_ms` | float | 25.7222 | 2.57222 .. 257.222 | m/s | AIS pos? flag: implied speed > 50 kn (6.8) |
| `AIS_POSQ_JUMP` | `ais_pos_jump` | float | 1852 | 10 .. 92600 | m | AIS pos? flag: jump > 1 NM |
| `AIS_POSQ_N` | `ais_pos_n` | int | 3 | 1 .. 20 |  | Consistent reports needed to clear pos? |
| `ALM_GNSS_REJ_EN` | `alm_gnssr_en` | bool | true | - |  | GNSS rejected / lost alarm |
| `ALM_GNSS_SUSP_EN` | `alm_gnsss_en` | bool | true | - |  | GNSS suspect (visual only) |
| `ALM_DEPTH_EN` | `alm_depth_en` | bool | true | - |  | Shallow water alarm |
| `DEPTH_SHALLOW` | `depth_shal_m` | float | 2.5 | 0.1 .. 100 | m | Shallow alarm below keel, 2.5 m |
| `DEPTH_HYST` | `depth_hyst_m` | float | 0.3 | 0 .. 5 | m | Shallow alarm hysteresis, 0.3 m |
| `ALM_DEEP_EN` | `alm_deep_en` | bool | false | - |  | Deep alarm (anchor watch helper), optional |
| `DEPTH_DEEP` | `depth_deep_m` | float | 30 | 1 .. 1000 | m | Deep alarm depth (SPEC gives no default) |
| `ALM_SOC_EN` | `alm_soc_en` | bool | true | - |  | House battery SOC low alarm |
| `ALM_VLOW_EN` | `alm_vlow_en` | bool | true | - |  | House battery voltage low alarm |
| `ALM_VHIGH_EN` | `alm_vhigh_en` | bool | true | - |  | House battery voltage high alarm |
| `ALM_VICERR_EN` | `alm_vicerr_en` | bool | true | - |  | Victron device error alarm |
| `ALM_N2K_EN` | `alm_n2k_en` | bool | true | - |  | N2K bus silent alarm |
| `ALM_DATA_EN` | `alm_data_en` | bool | true | - |  | Data missing alarm (visual) |
| `ALM_STARTER_EN` | `alm_start_en` | bool | true | - |  | Starter battery low alarm (F-VIC-8) |
| `ALM_SERVICE_EN` | `alm_svc_en` | bool | true | - |  | Engine service due alarm (low priority) |
| `ALM_N2K_SILENT_S` | `alm_n2k_s` | float | 5 | 1 .. 600 | s | N2K bus silent after 5 s without frames |
| `ALM_TOUCH_S` | `alm_touch_s` | float | 30 | 0 .. 600 | s | No page switch if touched within 30 s |
| `ALM_RUU_PRESS_EN` | `alm_press_en` | bool | true | - |  | Pressure falling alarm (barometer tag, F-RUU-6) |
| `ALM_RUU_PRESS_PA` | `alm_press_pa` | float | 400 | 100 .. 1000 | Pa | Pressure falling alarm: 4.0 hPa in 3 h (range 1..10 hPa) |
| `ALM_RUU_SB_EN` | `alm_ruu_sb_en` | bool | true | - |  | RuuviTag silent (15 min) or battery low alarm |
| `BAT_SOC_LOW` | `bat_soc_low` | float | 0.2 | 0.01 .. 0.99 | frac | House SOC low < 20 % |
| `BAT_V_LOW` | `bat_v_low` | float | 12.8 | 8 .. 16 | V | House LiFePO4 voltage low < 12.8 V |
| `BAT_V_HIGH` | `bat_v_high` | float | 14.6 | 12 .. 18 | V | House LiFePO4 voltage high > 14.6 V |
| `STARTER_V_LOW` | `stb_v_low` | float | 12.2 | 8 .. 16 | V | Starter (lead-acid) low < 12.2 V, engine off |
| `ENG_ON_S` | `eng_on_s` | float | 10 | 1 .. 300 | s | Engine on: Orion charging for 10 s |
| `ENG_OFF_S` | `eng_off_s` | float | 30 | 1 .. 600 | s | Engine off: Orion off/idle for 30 s |
| `ENG_STALE_S` | `eng_stale_s` | float | 60 | 5 .. 3600 | s | Engine unknown when Orion data older than 60 s |
| `ENG_SVC_HOURS` | `svc_h` | float | 100 | 0 .. 10000 | h | Service interval in engine hours, 100 h (0 = off) |
| `ENG_SVC_MONTHS` | `svc_months` | int | 0 | 0 .. 120 | months | Service interval in months (SPEC gives no default: 0 = off) |
| `ENG_HOUR_OFFSET` | `eng_h_offset` | float | 0 | -100000 .. 100000 | h | Offset to match the engine's own hour meter |
| `ENG_SVC_LAST_H` | `svc_last_h` | float | 0 | 0 .. 1e+07 | h | Total engine hours at last 'service done' |
| `ENG_SVC_LAST_UTC` | `svc_last_utc` | float | 0 | 0 .. 1e+11 | s | UTC seconds of last 'service done' (0 = never) |
| `DISP_THEME` | `disp_theme` | enum | 0 | 0 .. 2 |  | Theme: 0 Day, 1 Dusk, 2 Night |
| `BRIGHT_DAY` | `bright_day` | float | 1 | 0.05 .. 1 | frac | Backlight in Day theme |
| `BRIGHT_DUSK` | `bright_dusk` | float | 0.5 | 0.05 .. 1 | frac | Backlight in Dusk theme |
| `BRIGHT_NIGHT` | `bright_night` | float | 0.1 | 0.02 .. 0.1 | frac | Backlight in Night theme, max 10 % (11.3) |
| `UNIT_SPEED` | `unit_speed` | enum | 0 | 0 .. 2 |  | Speed: 0 kn, 1 m/s, 2 km/h |
| `UNIT_DIST` | `unit_dist` | enum | 0 | 0 .. 1 |  | Distance: 0 NM, 1 km |
| `UNIT_DEPTH` | `unit_depth` | enum | 0 | 0 .. 1 |  | Depth: 0 m, 1 ft |
| `UNIT_TEMP` | `unit_temp` | enum | 0 | 0 .. 1 |  | Temperature: 0 C, 1 F |
| `HDG_REF_DISPLAY` | `disp_hdg_ref` | enum | 0 | 0 .. 1 |  | Heading shown: 0 magnetic, 1 true (SPEC gives no default) |
| `COORD_FORMAT` | `coord_fmt` | enum | 0 | 0 .. 2 |  | Coordinates: 0 DD MM.mmm, 1 DD.ddddd, 2 DD MM SS.s (F-POS-1) |
| `TZ_NAME` | `tz_name` | string | `Europe/Helsinki` | len <= 31 |  | Time zone name |
| `TZ_POSIX` | `tz_posix` | string | `EET-2EEST,M3.5.0/3,M10.5.0/4` | len <= 31 |  | POSIX TZ string used for local time (matches tz_name) |
| `UI_PAGE` | `ui_page` | int | 0 | 0 .. 6 |  | Last page (0 Dash .. 6 Settings), remembered over reboot |
| `DASH_0` | `dash_0` | int | 49 | 0 .. 79 | field | Dash tile 1 quantity (nd_field_t) |
| `DASH_1` | `dash_1` | int | 20 | 0 .. 79 | field | Dash tile 2 |
| `DASH_2` | `dash_2` | int | 13 | 0 .. 79 | field | Dash tile 3 |
| `DASH_3` | `dash_3` | int | 50 | 0 .. 79 | field | Dash tile 4 |
| `DASH_4` | `dash_4` | int | 39 | 0 .. 79 | field | Dash tile 5 |
| `DASH_5` | `dash_5` | int | 28 | 0 .. 79 | field | Dash tile 6 |
| `DASH_6` | `dash_6` | int | 45 | 0 .. 79 | field | Dash tile 7 |
| `DASH_7` | `dash_7` | int | 18 | 0 .. 79 | field | Dash tile 8 |
| `DASH_8` | `dash_8` | int | 60 | 0 .. 79 | field | Dash tile 9 |
| `LOG_FREE_MIN` | `log_free_min` | float | 0.1 | 0.02 .. 0.5 | frac | Oldest days deleted when SD free space < 10 % |
| `LOG_BATCH_S` | `log_batch_s` | float | 10 | 1 .. 60 | s | SD write batch interval |
| `LOG_FSYNC_S` | `log_fsync_s` | float | 60 | 10 .. 600 | s | SD fsync interval |
| `N2K_MODE` | `n2k_mode` | enum | 0 | 0 .. 1 |  | Mode: 0 listen-only (sends nothing, NF-8), 1 address claim |
| `N2K_SRC_ADDR` | `n2k_addr` | int | 128 | 0 .. 251 |  | Preferred source address in address mode (0x80) |
| `N2K_DEV_SILENT_S` | `n2k_silent_s` | float | 10 | 1 .. 600 | s | Device 'silent' after 10 s (F-N2K-2) |
| `N2K_DEV_GONE_S` | `n2k_gone_s` | float | 60 | 5 .. 3600 | s | Device 'gone' after 60 s |
| `N2K_EXPECT_S` | `n2k_expect_s` | float | 60 | 5 .. 3600 | s | Expected-device alarm after 60 s (F-N2K-7) |
| `VIC_NOSIG_S` | `vic_nosig_s` | float | 600 | 60 .. 86400 | s | Device 'no signal' after 10 min |
| `VIC0_MAC` | `vic0_mac` | blob | zero (unset) | 6 bytes |  | Slot 0 BMV-712 BLE MAC |
| `VIC0_KEY` | `vic0_key` | blob | zero (unset) | 16 bytes, **secret** |  | Slot 0 BMV-712 encryption key (secret) |
| `VIC1_MAC` | `vic1_mac` | blob | zero (unset) | 6 bytes |  | Slot 1 Orion XS BLE MAC |
| `VIC1_KEY` | `vic1_key` | blob | zero (unset) | 16 bytes, **secret** |  | Slot 1 Orion XS encryption key (secret) |
| `VIC2_MAC` | `vic2_mac` | blob | zero (unset) | 6 bytes |  | Slot 2 IP22 BLE MAC |
| `VIC2_KEY` | `vic2_key` | blob | zero (unset) | 16 bytes, **secret** |  | Slot 2 IP22 encryption key (secret) |
| `WX_ENABLE` | `wx_en` | bool | false | - |  | Weather fetching on (off by default) |
| `WX_INTERVAL_MIN` | `wx_int_min` | int | 30 | 10 .. 360 | min | Fetch interval, 30 min |
| `WX_RANGE_DAYS` | `wx_range_d` | int | 3 | 1 .. 3 | d | Forecast range, 3 = ~2.5 days (66 h model limit) |
| `WX_RADIUS_NM` | `wx_radius_nm` | int | 25 | 5 .. 50 | NM | Observation station radius, 25 NM |
| `WX_HIST_DAYS` | `wx_hist_d` | int | 30 | 1 .. 365 | d | Days of forecasts kept on the SD card, 30 |
| `WIFI_SSID0` | `wifi_ssid0` | blob | zero (unset) | 16 bytes, **secret** |  | Router network name, bytes 0-15 (zero padded; secret: never shown) |
| `WIFI_SSID1` | `wifi_ssid1` | blob | zero (unset) | 16 bytes, **secret** |  | Router network name, bytes 16-31 (secret) |
| `WIFI_PW0` | `wifi_pw0` | blob | zero (unset) | 16 bytes, **secret** |  | Router password, bytes 0-15 (zero padded; secret) |
| `WIFI_PW1` | `wifi_pw1` | blob | zero (unset) | 16 bytes, **secret** |  | Router password, bytes 16-31 (secret) |
| `WIFI_PW2` | `wifi_pw2` | blob | zero (unset) | 16 bytes, **secret** |  | Router password, bytes 32-47 (secret) |
| `WIFI_PW3` | `wifi_pw3` | blob | zero (unset) | 16 bytes, **secret** |  | Router password, bytes 48-63 (secret) |

Total: 172 settings.

