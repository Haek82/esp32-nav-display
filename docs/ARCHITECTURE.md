# Architecture

Companion to [SPEC.md](SPEC.md) and [TASKS.md](TASKS.md). Owned by the orchestrator (T00). Agents follow this document. If something here is wrong or missing, report it in the hand-back and do not work around it.

## 1. Repository layout

```
esp32-nav-display/
├── CMakeLists.txt, sdkconfig.defaults, partitions.csv     T10
├── main/                    app_main, task wiring          T40
│   └── ui/                  LVGL screens                    T30–T37
├── components/
│   ├── common/              shared types, field ids, events, port   T00 (orchestrator only)
│   ├── navmath/             geodesy, units, wind, CPA, WMM          T11, T12   (pure C)
│   ├── n2k/
│   │   ├── codec/           fast packet, PGN decoders, NAME         T13        (pure C)
│   │   └── bus/             TWAI, address claim, registry           T21
│   ├── victron/
│   │   ├── parse/           AES-CTR, record decoders                T14        (pure C)
│   │   └── ble/             NimBLE scanner                          T26
│   ├── boatdata/            live value store                         T15        (pure C)
│   ├── settings/            settings model (pure) + NVS/SD backend   T16
│   ├── board/               IO-extension, LCD, touch, SD, CAN select T20
│   ├── navcore/             DR/EP, current, GNSS integrity           T22        (pure C)
│   ├── ais/                 targets, CPA, AIS alarms                 T23        (pure C)
│   ├── alarm/               alarm lifecycle                          T24        (pure C)
│   ├── logger/              rings (pure) + SD writer                 T25
│   └── engine/              engine hours, service                    T27        (pure C)
├── test/host/               PC test harness (gcc + Unity)            T01
├── tools/                   build.ps1 (T10), test.ps1 (T01), scenarios/ (T28)
└── docs/
```

**Ownership rule:** a task edits only its own directories (above), plus its own `README.md` inside them. `components/common/` is changed only by the orchestrator. If you need a new field, event or type there, say so in the hand-back.

## 2. Coding rules

- C11, `-Wall -Wextra -Werror` on the host. Target builds must be warning-free.
- **Prefixes:** `nm_` navmath, `n2k_` n2k, `vic_` victron, `bd_` boatdata, `set_` settings, `brd_` board, `nc_` navcore, `ais_` ais, `alm_` alarm, `log_` logger, `eng_` engine. Shared types are `nd_`.
- **Pure C components** (marked above) include only the C standard library, `components/common/include/*`, and other pure components' public headers. They never include ESP-IDF, FreeRTOS or LVGL headers. Platform services go through `nd_port.h` (mutex only).
- **No clocks in logic:** time comes in as `nd_time_ms_t now` (nd_types.h).
- **Units:** SI internally, latitude/longitude in degrees (nd_types.h). Angles are radians and normalized: bearings `[0, 2π)`, relative angles `(-π, π]`, starboard positive.
- **Memory:** no `malloc` after init in pure components. Tables are fixed-size (e.g. AIS 300 targets), and a caller-provided storage struct is allowed. Large tables are placed in PSRAM by the platform code that owns the instance.
- **Errors:** pure code returns `nd_err_t`. Platform code returns `esp_err_t`.
- Public API in `include/<prefix>_*.h` with Doxygen-style comments. Internals in `src/`.
- No secrets in logs. Victron keys and the signing key are never printed.

## 3. Host tests

- Every pure component has `host_sources.cmake` (see `components/common/host_sources.cmake`), setting `HOST_SOURCES` and `HOST_INCLUDES` relative to that file. Platform-only `.c` files are not listed.
- Tests live in `components/<comp>/test/host/test_*.c`, with one Unity test file per area. Each test file has its own `main()` that calls `UNITY_BEGIN() … RUN_TEST … UNITY_END()`. Each file becomes its own executable.
- `test/host/CMakeLists.txt` (T01) finds every `components/**/host_sources.cmake` and every `components/**/test/host/test_*.c`. It builds each test file against **all** host sources plus Unity from `C:/esp/v5.5.4/esp-idf/components/unity/unity/src` (not copied into the repo). It runs them with CTest.
- `test/host/nd_port_host.c` (T01) implements `nd_port.h` with no-op mutexes and a fake clock (`nd_port_host_set_now(ms)`).
- Run: `powershell -File tools/test.ps1 [filter]`. It puts `%USERPROFILE%\scoop\apps\gcc\current\bin`, `C:\Espressif\tools\cmake\3.30.2\bin` and `C:\Espressif\tools\ninja\1.12.1` on PATH, configures with Ninja into `test/host/build/`, builds and runs `ctest --output-on-failure`.
- **Before the harness exists**, compile your tests directly, e.g.
  `gcc -std=c11 -Wall -Wextra -Werror -DUNITY_INCLUDE_DOUBLE -I<includes> -IC:/esp/v5.5.4/esp-idf/components/unity/unity/src <sources> C:/esp/v5.5.4/esp-idf/components/unity/unity/src/unity.c test_x.c -lm -o test_x.exe`
  (add `test/host/nd_port_host.c` if you use the mutex).

## 4. Data flow

```
 TWAI ─► n2k/bus ─► n2k/codec ─► (mapper in n2k/bus) ─► boatdata ◄── victron/ble ◄─ NimBLE
                                                          │  ▲
                 navcore (1 Hz) ◄── snapshot ─────────────┤  │ computed fields
                 ais (1 Hz)    ◄── AIS messages from codec │  │
                 engine        ◄── snapshot ──────────────┤  │
                                                          ▼  │
         events (nd_event_t) ─► alarm ─► UI / logger     UI, logger read snapshots
```

- Decoders produce **typed message structs**. They never write to `boatdata`. A mapper in the bus/BLE layer copies them into fields, so decoders stay pure and testable.
- AIS messages go straight from the codec to `ais` (they are not boatdata fields).
- Logic modules (navcore, ais, engine) read a `bd_snapshot_t`, write their computed fields back with `bd_set`, and report events through `nd_event_sink_fn`.

## 5. Interface contracts for wave 1

These are the APIs later tasks will call. Implement them as named. Extra functions are fine, as are renamed internals.

### navmath (T11, T12) — `nm_geo.h`, `nm_angle.h`, `nm_wind.h`, `nm_cpa.h`, `nm_units.h`, `nm_wmm.h`
- `double nm_wrap_2pi(double)`, `double nm_wrap_pi(double)`, `double nm_angle_diff(double a, double b)` (signed a−b in (−π, π]), circular mean helper for wind direction averaging.
- `double nm_distance_m(nd_pos_t a, nd_pos_t b)`, `double nm_bearing_rad(nd_pos_t a, nd_pos_t b)` (great-circle). `nd_pos_t nm_dead_reckon(nd_pos_t start, nd_vec2_t v_ms, double dt_s)`.
- Local tangent plane: `nm_ltp_t` with `nm_ltp_init(nm_ltp_t*, nd_pos_t origin)`, `nd_vec2_t nm_ltp_to_xy(const nm_ltp_t*, nd_pos_t)` (metres E/N), `nd_pos_t nm_ltp_from_xy(const nm_ltp_t*, nd_vec2_t)`.
- `nd_vec2_t nm_vec_from_polar(double speed, double bearing_rad)`, `void nm_vec_to_polar(nd_vec2_t, double *speed, double *bearing_rad)`.
- `nm_true_wind(double aws, double awa, double stw, double heel /*or NAN*/, bool heel_correct, double *tws, double *twa)`. `nm_wind_direction(double twa, double hdg_true)` returns TWD. Ground wind: `nm_ground_wind(double aws, double awa, double hdg_true, double sog, double cog, double *gws, double *gwd)`.
- `double nm_vmg(double stw, double twa)`.
- `nm_cpa(nd_vec2_t rel_pos_m, nd_vec2_t own_v, nd_vec2_t tgt_v, double *cpa_m, double *tcpa_s)`, where the target is at rel_pos from own ship. `tcpa_s < 0` means diverging.
- `nm_units.h`: m/s↔kn, m↔NM, rad↔deg, K↔°C, a Beaufort table, and lat/lon formatting into `DD° MM.mmm′ N` (plus the two alternative formats from F-POS-1).
- `nm_wmm.h`: `nd_err_t nm_wmm_declination(double lat_deg, double lon_deg, double alt_m, double decimal_year, double *decl_rad)` using WMM2025. Coefficients go in `src/wmm2025_cof.c`.

### n2k codec (T13) — `n2k_frame.h`, `n2k_fastpacket.h`, `n2k_pgn.h`, `n2k_name.h`
- `n2k_id_t n2k_id_decode(uint32_t can_id)` → priority, PGN, source, destination (PDU1/PDU2 rules).
- Fast-packet assembler: `n2k_fp_t` storage with a fixed number of concurrent sessions (≥ 16, keyed by source + PGN). `nd_err_t n2k_fp_add(n2k_fp_t*, const n2k_id_t*, const uint8_t data[8], uint8_t len, nd_time_ms_t now, n2k_msg_t *out)` returns `ND_OK` when a message completes, `ND_ERR_INCOMPLETE` while assembling, and drops sessions older than 750 ms. `bool n2k_pgn_is_fast_packet(uint32_t pgn)`.
- `n2k_msg_t` holds id + payload (≤ 223 bytes) + length + receive time.
- `nd_err_t n2k_decode(const n2k_msg_t*, n2k_decoded_t *out)`: `out` is a tagged union of one struct per PGN in SPEC §4.1. Fields that are "not available" in N2K (0x7FFF…, 0xFF…) become `NAN` (or a `*_valid` flag for integers). Values are converted to SI (nd_types.h).
- 130306: includes the wind-reference enum (apparent, true water, true north, true ground, magnetic).
- AIS PGNs: decode MMSI, position, COG/SOG, heading, nav status, class, name, call sign, type, dimensions, destination, AtoN name/type, and base-station UTC.
- `n2k_name_t n2k_name_decode(uint64_t)`, `n2k_name_encode()`, plus 126996 product-info strings. Includes a manufacturer-code→name table that covers at least Garmin (229), Raymarine (1851), Orca and Victron. **Verify every code against canboat; never guess a code.**

### victron parse (T14) — `vic_parse.h`
- `nd_err_t vic_parse_adv(const uint8_t *mfr_data, size_t len, const uint8_t key[16], vic_record_t *out)` checks the manufacturer id 0x02E1, the record type and the key-check byte (`ND_ERR_STATE` = wrong key), then decrypts with AES-128-CTR and decodes.
- `vic_record_t` is a tagged union: battery monitor (0x02), Orion XS (0x0F), AC charger (0x08), converted to SI units with NAN for "not available".
- AES: a small portable AES-128 inside the component (`src/aes128.c`). mbedTLS is not available on the host.

### boatdata (T15) — `bd.h`
```c
typedef struct { double v; nd_time_ms_t t; nd_src_t src; } nd_value_t;   /* t == 0: never set */
typedef struct { nd_value_t f[ND_F_COUNT]; nd_time_ms_t taken; } bd_snapshot_t;
void  bd_init(void);
void  bd_set(nd_field_t f, double v, nd_src_t src, nd_time_ms_t now);   /* ignored if src not accepted */
bool  bd_get(nd_field_t f, nd_value_t *out);
void  bd_snapshot(bd_snapshot_t *out);
bool  bd_is_fresh(const nd_value_t *v, nd_field_t f, nd_time_ms_t now);
void  bd_set_preferred_source(nd_field_t f, nd_src_t src);              /* ND_SRC_NONE = automatic */
void  bd_invalidate(nd_field_t f);
```
- **Automatic source:** the first source heard wins. Another source is accepted only after the current one is stale. Values from a preferred source are always accepted, and other sources are accepted only while the preferred one is stale (SPEC §3.4).
- One `nd_mutex_t` guards the store. No callbacks run while it is held.

### settings (T16) — `set.h`
- `set_id_t` enum with one entry per setting in SPEC (§5–§10, §11.5, F-VIC-7…9). Each entry has a type (bool, int, float, enum, string, blob16 for keys), default, min/max and NVS key ≤ 15 chars.
- Pure core: `set_get_f/i/b`, `set_put_*` (validates range, marks dirty), `set_dirty`, and serialization to and from a key/value interface `set_backend_t` (function pointers). A host test uses a RAM backend.
- Platform backend (`src/set_nvs.c`, target only): NVS read/write, a flush at most once per 60 s or on demand, and `config.json` import from SD via cJSON (`espressif/json` / IDF `json` component) for Victron MACs and keys.
- Secrets (Victron keys) are blob16, and `set_dump()` never prints them.

## 6. SPEC requirement → component map

| Requirement | Component |
|---|---|
| §3.3 data model, staleness, §3.4 source selection | boatdata |
| §4.1 PGNs, §11.5 F-N2K-1…7 | n2k/codec, n2k/bus, ui |
| §4.2, §9 F-VIC-1…6, F-VIC-8 | victron, ui |
| F-VIC-7, F-VIC-9 engine | engine |
| F-POS, F-SPD, F-HDG, F-DEP | navmath + navcore (computed fields) + ui |
| F-WIND-1…7, F-WIND-2a | navmath (formulas), navcore (wind fields, source choice), ui |
| F-ATT | boatdata + ui |
| §6 DR/EP, integrity, §6.9 | navcore |
| §7 AIS | ais, ui |
| §8 alarms | alarm, ui, board (backlight boost) |
| §10 logging | logger |
| §11 UI | main/ui |
| §12 NF-1…10 | main (integration), board, all |
| §13 tests | test/host, tools/scenarios, logger (replay) |

## 7. Wi-Fi station client for weather (wave 6, W3) — `components/netsta`, `main/app_wifi.c`

- **Module:** `netsta` (target only, no host test). `wifi_sta_init(utc_cb)` at boot creates only a lock (no Wi-Fi, no network stack). `wifi_sta_fetch(url, sink, ctx, timeout_ms, &result)` is one duty cycle: Wi-Fi STA up, connect, HTTPS GET (IDF certificate bundle), body streamed in 2 KB chunks to `sink`, Wi-Fi fully stopped and deinitialised. It blocks the caller, so call it only from the weather task (W4), never from UI, N2K, alarm or nav tasks.
- **Task:** `netsta` worker, created per fetch (core 0, priority 3, 12 KB stack in PSRAM, so it must never write flash; Wi-Fi NVS is off and the PHY calibration data is stored by the BLE start), deleted afterwards. Only one fetch at a time (`WSTA_ERR_BUSY`).
- **Normal mode only.** Update mode (SoftAP, `app_update.c`) is a separate boot mode entered by restart; both call `esp_netif_init` / `esp_event_loop_create_default`, but never in the same boot. netsta tolerates an existing default event loop. Wi-Fi buffers are set per call in code (4 static RX, dynamic TX, no AMPDU), so update mode keeps the sdkconfig values.
- **RAM rule (F-WX-2):** refuses with `WSTA_ERR_LOW_RAM` when internal free < 72 KB at start, samples internal free every 50 ms and aborts below 50 KB; every fetch logs start / lowest / min-ever / end internal free and the worker stack headroom. `esp_netif` + the default event loop stay allocated after the first fetch (~9 KB internal, cannot be freed).
- **Credentials:** `set_put_wifi` / `set_get_wifi` (settings, secret blobs). Never logged; the Wi-Fi library's own `wifi` log tag is set to WARN because it prints the SSID at INFO.
- **Time:** no NTP (F-WX-7). `last_success_utc_ms` comes from `app_utc_now()` (GNSS based).
- **Lock order** (unchanged, `main/app.h`): `n2k_bus_lock` -> `app_lock` -> `app_rings_lock`. Never take `n2k_bus_lock` while holding `app_lock`. netsta itself takes no application lock; a sink callback that needs one follows this order. The netsta lock is a leaf: do not call `wifi_sta_fetch` while holding any of the three.

## 8. Weather fetch service (wave 6, W4) — `main/app_weather.c/.h`, `components/weather/wx_plan.*`, `netsta` sessions

- **Task:** `weather` (core 0, priority 2, 8 KB stack in PSRAM: it never writes flash, only the SD card). Wakes every second (or on "update now"), checks the preconditions in this order: `wx_en`, router stored (`set_wifi_is_set`), SD mounted, GNSS UTC valid (`app_utc_now`, no NTP), BEST position fresh (`bd_get(ND_F_BEST_LAT/LON)`; BEST is EP while GNSS is rejected). The first failing one is the state ("off", "no Wi-Fi settings", "no SD card", "waiting for GNSS time", "waiting for position"). First fetch 30 s after boot (skipped if the restored fetch is younger than 15 min), then every `wx_int_min`, after a failure at `wifi_sta_backoff_s` (60 s .. 30 min, never later than the interval), and on `app_weather_update_now()`.
- **One Wi-Fi session per fetch:** `wifi_sta_session(next, done, ctx)` (netsta) does one connect, then up to 16 HTTPS GETs (a TLS handshake each), then disconnect. Requests: 0 MEPS forecast, 1 WAM waves, 2 FMI station observations (bbox around the position, radius `wx_radius_nm`, last 40 min at 10 min), 3 RSS list, 4.. each sea CAP link of the list (max 6). The callbacks run in the netsta worker (PSRAM stack, no flash writes). A failed request does not stop the session; the RAM guards (72 KB to start, abort at 50 KB) apply before and during every request. Non-200 answers pass their first 2 KB to the sink so an HTTP 400 ExceptionReport text is logged and shown as the reason.
- **Window:** start = floor_hour(UTC) - 3 h, end = floor_hour(UTC) + min(`wx_range_d`*24, 66) h (model horizon), so the page can compare measured with model for the past hours. Query names are single constants in `wx_plan.h`.
- **Files:** `/sdcard/weather/YYYY-MM-DD/{forecast,waves,obs,rss}-HHMM.xml`, `warn-HHMM-N.xml` (sea warnings that contain the position or have an area within 15 km of it), `meta-HHMM.txt` (position, analysis times, counts, written last). Each response goes to `<name>.part` and is parsed while it streams; only HTTP 200 + `wx_parser_finish == OK` is fsynced and renamed (FAT cannot rename over a file: the old one is unlinked just before, only matters for two fetches in the same minute). Otherwise the `.part` is deleted and the last good file stays.
- **Last good result:** `s_snap` (PSRAM, about 6 KB) guarded by `s_mtx`, a leaf lock: nothing else is taken while it is held, UTC and position are read before. Forecast, waves, observations and warnings are replaced independently (an observation failure keeps the old list and its age); warnings only when the whole list was read (a missing warning must never look like "none"). `app_weather_get()` copies the snapshot (about 7.5 KB; the UI keeps its own copy, in PSRAM), drops expired warnings and applies `wx_warn_select`: warnings whose area contains the position, else those of the nearest area within 15 km flagged `nearest` with `near_km` (F-WX-1a); the UI never holds a lock while drawing.
- **Observations (W6a):** `wx_parse` kind `WX_KIND_OBS` keeps the nearest 12 stations inside the radius (name, fmisid, distance NM, bearing, latest valid ws/wg/wd/t2m/p_sea each with its time); stations without any wind value are dropped; `aw_snapshot_t.obs` + `obs_fetch_utc`. Settings: `wx_int_min` default 30 (10..360), `wx_radius_nm` default 25 (5..50), `wx_range_d` 1..3 (3 = "~2.5 days": the request window is capped at 66 h).
- **Restart:** after the SD mount the task finds the newest parseable forecast / waves / observation file and the newest meta with warnings, parses them (position from the meta), restores warnings that have not expired (every candidate, the selection is repeated on copy), and deletes stray `.part` files.
- **Retention:** once per UTC day (and at start) day folders older than `wx_hist_d` days (by folder name) are removed, 6 files per pass with 40 ms pauses so the logger keeps writing.
- **Log download:** `app_update_logs.c` lists the weather files in the same day row as `wx-<name>`, and the day's .zip contains them as `weather/<name>`. Days that only have weather files appear too.
- **Lock order** unchanged: `n2k_bus_lock` -> `app_lock` -> `app_rings_lock`. The weather task takes `app_lock` only inside `app_utc_now`, never while holding `s_mtx`; `bd_get` has its own leaf lock.
- **RAM:** all big statics are `EXT_RAM_BSS_ATTR` (about 15 KB PSRAM); internal static growth is under 100 bytes.

## 9. Weather page and Wi-Fi & weather settings (wave 6, W6b) — `main/ui/ui_page_weather.c`, `ui_page_settings.c`, `ui_page_settings_wifi.c`

- **Tab:** `UI_PAGE_WEATHER` (index 6, before Settings, so `UI_PAGE_SETTINGS` is 7 and `SET_UI_PAGE` goes to 0..7; a stored 6 now opens Weather). `UI_PAGE_COUNT` 8: the tab bar, the alarm-dot array and the T41 exerciser (it walks 0..`UI_PAGE_SETTINGS`-1) pick it up without further changes. Cloud icon drawn in `ui_frame.c` like the others.
- **Data:** `app_weather_get()` (7.5 KB copy under the leaf lock) every 3 s at most, into a static PSRAM `aw_snapshot_t`; nothing is held while drawing. The measured TWS comes from `log_query()` on the history rings (channel `tws`, 8 h back, 49 points, every 5 min, `app_rings_trylock` only), so the lock order `n2k_bus_lock` -> `app_lock` -> `app_rings_lock` is untouched; the page takes no other lock.
- **Drawing:** the wind chart, the pressure/rain chart, the station arrows and the full station list are plain objects with one `LV_EVENT_DRAW_MAIN` callback each (lines, triangles, labels): no `lv_chart`, canvas or buffer. They are invalidated only on new data (key of fetch times / state / counts), a 24/48 h change, a theme change, or when the "now" marker moves (150 s buckets). All other widgets are a fixed set of labels written with change detection. Time axis: UTC seconds, origin = the hour 8 h before now; rows come from the series by hour, NaN rows are "beyond forecast".
- **States:** a second container shows a state panel instead of the page when the weather is off, no router is stored, no SD card, no forecast yet or no UTC (`AW_*` text from the snapshot); with a forecast and a failed fetch the page stays and the badge reads `OFFLINE` with the reason and the age.
- **Settings > Wi-Fi & weather** (`SEC_WIFI`, after Victron): the generic item table rows (`wx_en`, `wx_int_min` step 10, `wx_range_d` shown as `~2.5 days`, `wx_radius_nm` step 5, `wx_hist_d` step 10) plus two custom rows (router network with **Change...**, last fetch with **Update now**). The SSID is shown (`set_get_wifi` into a local buffer, the password buffer is wiped at once); the password is never shown. `ui_page_settings_wifi.c` is the entry dialog on `lv_layer_top()`: two fields, one `lv_buttonmatrix` keyboard (lower, upper, symbols maps), Cancel, Save (`set_put_wifi`), Forget network (`set_clear_wifi`, tap twice). Typed text is wiped when the dialog closes.
- **RAM:** page create adds objects only (LVGL pool is PSRAM); statics are 9 KB in PSRAM (`EXT_RAM_BSS_ATTR`); the dialog exists only while open; the Settings section copies the snapshot into a PSRAM buffer that is freed when the section is left.
- **Test aids (replay build, `CONFIG_ND_PERF` only):** console commands `PERF WXDEMO 1` (synthetic snapshot), `PERF SEC <n> [DLG]`, `PERF THEME <0..2>` and `PERF SHOT` (screen dump as base64 RGB565, about 20 s at 921600 baud).

## 10. RuuviTags (wave 7, R3) — `components/ruuvi`, `components/settings/set_ruuvi.*`, `main/app_ruuvi.c`

- **Reception:** the one passive BLE scan in `victron/ble/vic_ble.c` passes manufacturer data of one other company to a registered handler (`vic_ble_set_mfg_handler`), in the NimBLE host task. The scan runs whether or not a Victron device is configured.
- **Logic:** `ruu_svc` (pure, host tested): parse, tag table (`ruu_tab`), use/barometer mapping into boatdata with source `RUU_SRC(slot)` = BLE base + 0x40 + slot. The owning tag is the preferred source of its fields, so it wins over N2K while fresh and N2K takes over after 180 s of silence. None of these fields has a user pin in Settings -> Data sources; adding one later must take priority over this. Removing a tag or changing its use invalidates its values at once. `app_ruuvi.c` is glue and the API for R4-R6.
- **Locks:** `ruu_svc` mutex above `set_ruuvi`, `ruu_tab` and boatdata locks, which are leaves. It takes no application lock.
- **Persistence:** `app_nav` calls `app_ruuvi_step()` then `set_flush()`; nothing else writes, so NimBLE and UI never touch flash.
- **History (R4):** `ruu_hist` (pure): 7 days of 5-min averages per slot (temperature, humidity, raw pressure), 96768 B PSRAM, own leaf lock; ring time is provisional (uptime) until the nav loop knows UTC, then the history is re-based to UTC once. Fed in `ruu_svc_adv`; `ruu_svc_step` moves it on and writes `ND_F_PRESSURE_3H` once a minute from the barometer tag's raw history. Screens read `app_ruuvi_series()` / `app_ruuvi_range()` without the service lock.
- **climate.csv (R4):** the nav loop posts one row per saved tag (never demo tags) in the middle of each 5-min period to the SD writer (2 x 2 KB PSRAM batch). After a restart the `log_refill` task reloads the last 7 days after the ring refill, without the rings lock; live data wins.
- **Screens (R6), `main/ui`:** `ui_page_onboard.c` is the On board view and the tag graph, a container inside the Weather page (not a tab; `ui_page_weather.c` owns the Forecast | On board switch and passes it the weather snapshot). `ui_page_settings_ruuvi.c` is the Settings section (list, Add, Edit; name keyboard and remove confirmation on `lv_layer_top()`). `ui_ruuvi.c/.h` holds what they and the Dash share. Built lazily like the pages; labels change only when the text changes; charts are plain objects with one `DRAW_MAIN` callback. History is read into static PSRAM buffers (On board and graph about 32 KB, forecast pressure 4.6 KB, Dash 1 KB) only when a view opens, the span or the set of (heard) tags changes, or a new 5-min bucket starts; no lock is held while drawing. Lock use from the UI task: `ui_lock` -> `ruu_svc` / leaf locks only. The section rebuilds through `lv_async_call` when the rebuild is asked for by one of its own buttons.
- **Weather tab after an alarm:** tag and pressure alarms are Medium or Low, so there is no page jump; tapping the Weather tab while it has the alarm dot opens On board.
- **Test aids (`CONFIG_ND_PERF`):** `PERF RUUDEMO 0|1|2` (2 = the demo "Outside" tag goes silent), `PERF RUUVIEW BOARD|TAG|LIST|ADD|EDIT [slot] [7D]`; the UI exerciser visits On board, a tag graph, Add and Edit.
- **Fields:** `ND_F_AIR_RH`, `ND_F_CABIN_TEMP`, `ND_F_CABIN_RH` are at the end of `nd_field_t` (Dash tiles are stored by number). Air temperature and pressure are now stale after 180 s (were 30 s), also when N2K is the source.
