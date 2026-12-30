# Task breakdown — Chart Table Display v1.0

Source: [SPEC.md](SPEC.md) v0.3. Orchestrator: Opus (coordination, interfaces, review, integration).
Model choice rule: **Haiku** = mechanical, fully specified, low risk · **Sonnet** = standard implementation + tests · **Opus** = architecture, safety-critical logic, hard debugging. Escalate one level only after a failed attempt or when review finds design problems.

## Ground rules for parallel work

- Each task owns **one directory** (a component). Agents never edit another task's directory. Shared headers in `components/common/include/` are written by T00 and changed only by the orchestrator.
- Logic components (`navmath`, `navcore`, `n2k` decoding, `ais`, `victron` parsing, `alarm`, `engine`) are **pure C with no ESP-IDF dependencies**, so they build and test on the PC (`test/host/`, Unity + CMake + gcc).
- Every task delivers: code, host tests (where the code is pure logic), and a short note in its component `README.md`. Firmware tasks must pass `tools/build.ps1` with zero warnings.
- Hardware-gated steps (**HW-n**) are done by the owner with the board. Agents can't flash, so the code is written for them to verify.

## Waves and dependencies

```
W0  T00 ──┬── T01
          │
W1        ├── T10 scaffold ─────────────┐
          ├── T11 navmath ──┬── T12 WMM │
          ├── T13 n2k codec │           │
          ├── T14 victron parse         │
          ├── T15 boatdata              │
          └── T16 settings              │
W2  T20 board (T10) ── HW-1             │
    T21 n2k bus (T13,T20) ── HW-2       │
    T22 navcore (T11,T12,T15) ★          │
    T23 ais (T11,T15)   T24 alarm (T15)  │
    T25 logger (T10,T15) T26 ble (T14,T20) ── HW-4
    T27 engine (T14)    T28 scenarios (T13)
W3  UI — needs mockup approval + T20/HW-1
    T30 ui core ── T31…T37 pages (parallel)
W4  T40 integration ★ ── T41 perf/drift ★ (HW) ── T42 replay suite ── T43 docs
    HW-3 Orca heading test · HW-5 sea trial
```
★ = Opus.

## Tasks

| ID | Task | Depends on | Model | Why this model | Acceptance criteria |
|---|---|---|---|---|---|
| **T00** | Architecture skeleton: component layout, `common/` headers (units, `boat_state` field IDs, timestamps/staleness, source/NAME IDs, event queue), task/core map, coding rules | — | **Opus** (orchestrator) | System-wide interfaces; every later task depends on them, so mistakes here are expensive | Headers compile; `docs/ARCHITECTURE.md` maps every SPEC requirement ID to a component |
| T01 | Host test harness: `test/host/CMakeLists.txt`, Unity, `tools/test.ps1` | T00 | Haiku | Boilerplate, fully specified | `tools/test.ps1` builds and runs one sample test with gcc |
| T10 | ESP-IDF project scaffold: CMake, `sdkconfig.defaults` (OPI PSRAM 120 MHz, QIO flash, `CONFIG_LCD_RGB_ISR_IRAM_SAFE`, bounce-buffer settings, UART0 console, NimBLE, Wi-Fi off), `partitions.csv`, `idf_component.yml` (lvgl 9, esp_lcd_touch_gt911), `tools/build.ps1` | T00 | Sonnet | sdkconfig choices interact (PSRAM/cache/IRAM safety); Haiku likely to miss one | Clean build of an empty `app_main` with the v5.5.4 environment; zero warnings |
| T11 | `navmath`: geodesy (local tangent plane, distance/bearing), unit conversion, angle helpers, true/ground wind, heel correction, VMG, CPA/TCPA | T00, T01 | Sonnet | Well-known formulas, needs careful tests | Host tests against hand-calculated cases incl. wrap-around at 0/360° and the antimeridian; CPA cases head-on, crossing, overtaking, diverging |
| T12 | `navmath/wmm`: WMM2025 declination from official coefficients | T11 | Sonnet | Spherical-harmonic code + coefficient table; correctness checked against NOAA test values | Matches the WMM2025 test-value table to ±0.1° |
| T13 | `n2k` codec: frame→fast-packet reassembly, decoders for all PGNs in SPEC §4.1, NAME/126996 parsing, "not available" handling | T00, T01 | Sonnet | Big but mechanical with canboat as reference; fast-packet edge cases need care | Host tests decode recorded/canboat sample frames to the expected values; out-of-order and missing fast-packet frames rejected |
| T14 | `victron` parsing: AES-128-CTR decrypt, key-check byte, records 0x02 BMV, 0x0F Orion XS, 0x08 AC charger (1-output) | T00, T01 | Sonnet | Bit-packed fields + crypto; Victron publishes test vectors | Host tests pass Victron's published example payloads; wrong key detected |
| T15 | `boatdata`: thread-safe store, per-field timestamp/staleness, source selection by NAME, snapshot API | T00 | Sonnet | Concurrency-sensitive but small | Host tests for staleness and source switch; no locks held during callbacks |
| T16 | `settings`: NVS-backed settings with defaults from SPEC, `config.json` import from SD (Victron keys), batched writes ≤ 1/min | T00 | Sonnet | Flash-write timing matters for display drift (NF-4) | Defaults table matches SPEC §5–9; keys never logged (NF-9) |
| T20 | `board`: IO-extension driver (0x24, PWM backlight), RGB panel with SPEC §2.5 pins/timings, GT911 touch, SD over SPI, CAN/USB select, colour test pattern | T10 | Sonnet | Port of proven code (touch-poc) to plain IDF; low ambiguity | Builds; test-pattern firmware ready for **HW-1** |
| HW-1 | Owner: flash test-pattern firmware; check colours, touch, backlight steps, SD read/write | T20 | owner | — | Pure R/G/B and gradients correct; touch coordinates correct; SD file written |
| | **Result 2026-11-15:** colours, gradients, backlight ramp and touch OK. SD and CAN not tested (no card, no bus) → re-check at HW-2. | | | | |
| T21 | `n2k` bus: TWAI driver, listen-only/normal modes, address claim, ISO request/response (60928, 126996, 126464), heartbeat, device registry by NAME, bus statistics, `candump` writer | T13, T20 | Sonnet | Address claim is a clear standard state machine; escalate to Opus only if bus behaviour gets odd | Host tests for claim/conflict logic; **HW-2**: all 8 boat devices listed with model + SW version, 0 dropped frames |
| **T22** | `navcore`: DR/EP integration, current estimate, leeway, EP uncertainty, checks G1–G11, integrity state machine, DR legs, Orca single-point-of-failure handling (SPEC §6) | T11, T12, T15 | **Opus** | Safety-critical core with interacting thresholds and state; wrong behaviour here is the failure the whole project guards against | Host tests for every state transition; scenario tests from T28 all pass (state, alarm, EP error ≤ r(t)) |
| T23 | `ais`: target table (300), merge static/dynamic, lost/remove timers, CPA/TCPA, risk levels, SART, harbour mode, per-target ack, "pos?" jump flag | T11, T15 | Sonnet | Clear rules in SPEC §7 | Host tests for each alarm rule and the ack re-trigger rule |
| T24 | `alarm`: priorities, raise/ack/clear lifecycle, visual-only outputs (banner, backlight boost, page jump), buzzer output stub on GPIO6, event log hook | T15 | Sonnet | State machine, moderate | Host tests for lifecycle incl. "ack but condition still active" |
| T25 | `logger`: PSRAM tiered rings (1 s/10 s/1 min), SD CSV writer with batching/fsync, daily dirs, cleanup, ring refill at boot, raw capture | T10, T15 | Sonnet | Standard but power-loss-safe file handling needs care | Host tests for rings; power-cut test on HW loses ≤ 60 s |
| T26 | `victron` BLE: NimBLE passive scan, MAC filter, feed T14 parser, RSSI/last-seen | T14, T20 | Sonnet | Standard NimBLE observer | **HW-4**: live values match VictronConnect for all three devices |
| T27 | `engine`: engine on/off from Orion state (SPEC F-VIC-7), hour counters, NVS-saved total with offset, service reminder, sail/motor split, `engine.csv` daily line | T14 | Haiku | Small state machine, every rule spelled out in the spec | Host tests: on after 10 s, off after 30 s, stale → unknown + paused, service reset |
| T28 | Scenario generator: Python script producing N2K logs for the 6 jamming scenarios (SPEC §13.2) + AIS geometries | T13 | Sonnet | Needs to simulate consistent boat motion | Generated logs replay through T13 decoders without errors |
| T30 | UI core: LVGL port (direct mode + bounce buffer), theme tokens Day/Dusk/Night from the mockup, fonts, status bar, tab bar, banner layer | T20, mockup approved | Sonnet | Sets the patterns all pages copy | Screenshot on HW matches the mockup layout; theme switch works |
| T31 | Dash page (3×3 tiles, long-press tile picker) | T30 | Haiku | Repetitive widget grid following T30 patterns | Matches mockup; stale values show `---` |
| T32 | Nav page incl. GNSS-vs-EP plot and Manual fix / Accept GNSS dialogs | T30, T22 | Sonnet | Custom drawing + confirmation flows | Matches mockup in both normal and GNSS-rejected states |
| T33 | Wind page: dial, stats, 1-h graph, Orca comparison | T30 | Sonnet | Custom canvas drawing | Matches mockup; needle ≥ 4 Hz (NF-2) |
| T34 | AIS page: list + plot, detail card, range/orientation | T30, T23 | Sonnet | Custom plot + sorting | Matches mockup; 300 targets without frame drops |
| T35 | Energy page: summary, 3 Victron cards, engine card | T30 | Haiku | Cards with label/value pairs | Matches mockup |
| T36 | Graphs page: channel picker, spans, min/max band, cursor | T30, T25 | Sonnet | Chart widget + tier selection | Matches mockup; 7-day graph renders < 500 ms |
| T37a | Settings framework + simple setting rows (boat, alarms, display, logging, about) | T30, T16 | Haiku | Repetitive rows over the settings API | All settings from SPEC editable and persisted |
| T37b | Settings → NMEA 2000 bus diagnostics, Victron devices, DR calibration | T30, T21, T22 | Sonnet | Live tables + detail cards | Matches mockup; F-N2K-1…7 |
| **T40** | Integration: `app_main`, task creation/core pinning, queues, watchdogs, boot sequence ≤ 5 s | all W2 | **Opus** (orchestrator) | Cross-component wiring and timing | Full firmware builds; boots on HW |
| **T41** | Performance and drift tuning: pixel clock, bounce size, PSRAM budget, BLE+SD+NVS load test | T40 | **Opus** | Hard, hardware-dependent debugging | NF-2, NF-3, NF-4 met on HW |
| T42 | Replay suite: on-target "replay from SD", all scenario logs, pass/fail report | T40, T28 | Sonnet | Glue + reporting | All §13.2 scenarios pass on HW |
| T43 | Docs: README, build/flash guide, install guide (wiring, DIP switch, power), user guide | T40 | Haiku | Writing from existing spec text | Owner can build, flash and install from the docs alone |
| HW-3 | Owner: Orca heading-independence test (SPEC §13.7) | T21 | owner | — | Sets `heading_is_gnss_based` |
| HW-5 | Owner: sea trial (SPEC §13.6) | T42 | owner | — | DR parameters tuned |

## Cost control

- Opus is used for 4 tasks only (T00, T22, T40, T41), plus reviews by the orchestrator.
- Review per wave, not per file. Small fixes go back to the same agent through SendMessage, with its context intact.
- Agents get the SPEC sections they need by reference, not the whole conversation.

## Wave 5 — Firmware update over Wi-Fi + log download (**done 2026-11-19**)

Requirements: [SPEC.md §16](SPEC.md). UI approved in mockup v0.5 (Settings → About, update mode screen, maintenance web page).
Decided by the owner: **no signed firmware**, **no SD-card update** (card not reachable in the case), **the display creates its own Wi-Fi network**, **log download included**.

| ID | Task | Depends on | Model | Why this model | Acceptance criteria |
|---|---|---|---|---|---|
| O1 | Mockup: About section, update-mode screen, maintenance web page | — | orchestrator | — | **Done**: mockup v0.5 approved 2026-11-17 |
| O2 | Partition table with two app slots (ota_0/ota_1 ~6 MB each, otadata, nvs at the same offset so settings survive, coredump, spare storage); app rollback (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`); self-test that marks the new app valid after 60 s of healthy running (display up, nav loop running, N2K task alive, no watchdog) | — | Sonnet | Standard ESP-IDF OTA setup; the Speaker Clock (`esp32-P4-Speaker-Clock-POC`) has a working two-slot + rollback setup to copy from (without its signing) | Builds; flashed once over USB; settings, Victron keys and engine hours survive the repartition; a test image that crashes at boot rolls back to the previous slot |
| O3 | Update mode: About → "Firmware update…" (refused while SOG > 1 kn) restarts into update mode (flag in RTC memory or NVS); in update mode only the minimal UI + Wi-Fi run (no N2K, BLE, logging, normal pages); SoftAP `NavDisplay-XXXX` (from the MAC) with a random WPA2 password shown on screen, new each time; HTTP server at 192.168.4.1 with the firmware page; streamed upload into the inactive slot (`esp_ota_*`); checks: ESP image header, chip type, project name `nav_display`, size; progress on screen and in the browser; restart into the new slot; "Cancel" and a 10-minute inactivity timeout return to normal | O2 | Sonnet | Moderate: httpd + OTA + a separate boot mode; needs care with RAM (Wi-Fi only in update mode) | Owner updates from a laptop and from a phone; a wrong file (other project, other chip, truncated) is rejected without touching the running firmware; cancel and timeout work; the display is stable (no drift) during the upload |
| O4 | Log download on the same web page: list of days with files and sizes, download per day as .zip (streamed, no full copy in RAM) and single files, free space on the card | O3 | Haiku | Straightforward listing + streaming over the server from O3 | A day with ~25 MB of CSVs downloads completely; the .zip opens on Windows; the file list matches the card |
| O5 | Board test + docs: normal update, broken firmware → rollback, wrong file rejected, power loss during upload (old firmware still boots), log download; update docs/INSTALL.md and docs/USER_GUIDE.md (update procedure; the one-time USB flash must happen **before** the display goes into its case) | O3, O4 | Sonnet + owner | Needs the board and the owner's laptop/phone | All cases pass on the board; docs updated |

Note for O2: the one-time USB flash with the new partition table must be done before the display is mounted in its case. After that, all updates go over Wi-Fi.

## Wave 6 — Weather forecast from FMI over the boat's 5G router (planned 2026-11-18, not started)

Requirements: [SPEC.md §17](SPEC.md). UI approved in mockup v0.6 (Weather tab, Settings → Wi-Fi & weather, forecasts in the log download).
Decided by the owner: **FMI open data** (not Open-Meteo), **FMI sea/gale warnings shown**, **downloads saved to the SD card and parsed from there**, **30-day forecast history on the card**, **no internet time (NTP)**.
Starts after wave 5 (O2/O3 bring the Wi-Fi stack and the maintenance web page this wave reuses).

| ID | Task | Depends on | Model | Why this model | Acceptance criteria |
|---|---|---|---|---|---|
| W1 | Mockup: Weather tab, Settings → Wi-Fi & weather, forecasts in the log download | — | orchestrator | — | **Done**: mockup v0.6 |
| W2 | FMI research: exact open-data stored queries for (a) HARMONIE point forecast (wind, gust, direction, pressure, rain, air temp) for a lat/lon, (b) sea and gale warnings for the sea area of a position, (c) wave forecast if available as open data; response sizes for 3 days; terms of use and required attribution; rate limits. Record real sample responses as test fixtures | — | Sonnet | Web research + writing fixtures; no firmware | `components/weather/README.md` names every query with an example URL, size and licence note; fixtures saved under `components/weather/test/host/fixtures/` |
| W3 | Wi-Fi station client: router SSID/password in settings (password never shown again), duty-cycled connect → fetch → disconnect, retries with back-off, RSSI/size/time stats; mbedTLS and Wi-Fi buffers in PSRAM where possible; BLE coexistence | wave 5 O3 | Sonnet | Standard ESP-IDF Wi-Fi + HTTPS, but RAM-tight: must measure internal RAM before/after | Connects to a phone hotspot / 5G router; HTTPS GET to FMI works with the IDF certificate bundle; internal RAM never below the 48 KB BLE guard; Victron data keeps arriving during a fetch |
| W4 | FMI download to SD: stream the HTTPS response straight into `/sdcard/weather/YYYY-MM-DD/forecast-HHMM.xml` (and warnings), atomic rename when complete, retention N days (default 30), last good forecast survives restart and coverage gaps | W2, W3 | Haiku | Straightforward file handling once W3's client exists; shares the logger's SD access rules | Interrupted downloads never replace the last good file; retention deletes old days; restart shows the last forecast with its age |
| W5 | FMI XML stream parser (pure C, host-tested): reads the saved file in small chunks and fills a compact forecast struct (hourly, 3 days) and a warnings list; never holds the whole XML in RAM | W2 | Sonnet | Correctness-critical parsing of a verbose format; host tests against the recorded fixtures | Host tests pass on all fixtures incl. missing values and a truncated file; peak RAM of the parser ≤ 8 KB |
| W6a | Data for mockup v0.7: (1) FMI station observations: `fmi::observations::weather::multipointcoverage` with a bbox around BEST position, filtered to the radius setting (default 25 NM), parameters ws_10min, wg_10min, wd_10min, t2m, p_sea; parser extended for several locations (station name, lat/lon, latest valid values, obs time); added to the same Wi-Fi session and saved to SD like the others. (2) Sea warnings: distance from the position to each area polygon; nearest area within 15 km when the position is inside none (F-WX-1a). (3) Settings: interval default 30 min, new station radius (default 25 NM), forecast range "~2.5 days" (66 h cap). (4) Snapshot API extended for W6b | W4, W5, mockup v0.7 | Sonnet | Parser and data-flow changes with host tests | Host tests with a recorded station fixture (several stations, NaN values, truncated) and nearest-area tests (Tammisaari 59.973 N 23.437 E: 5.7 km from B5W -> B5W "nearest"); full CTest + replay pass; firmware builds |
| W6b | Weather page + Settings -> Wi-Fi & weather per mockup v0.7 (8th tab): wind graph (forecast, gust band, measured TWS), direction arrows, 4 tiles, pressure + rain with trend, waves line, warning line with "nearest area", station list (+N more, tap for all), 24/48 h, "beyond forecast", attribution, "Update now"; settings rows incl. router network + password entry (pattern of the Victron key entry), interval, range, radius, history days, last fetch | W6a | Sonnet | Custom drawing like the Wind/Graphs pages; follows the existing UI patterns | Matches mockup v0.7 on the board; offline state shows age; PSRAM and internal RAM after visiting every page stay within the T41 limits |
| W7 | Board test + docs: real 5G router, a fetch every 2 h over a day, fetch during 20x replay load (drift counter stays at 0 shifted frames, no N2K drops), offline/coverage-gap behaviour, restart persistence; forecasts and warnings appear in the log download (wave 5 O4); update USER_GUIDE and INSTALL | W3–W6 | Sonnet + owner | Needs the router and the board | All cases pass; docs updated. **Board part done 2026-11-20 (desk, owner's router); owner checks remain, see "W7 result"** |

**W6a done (2026-11-20):** station observations (`WX_KIND_OBS`, request 2 of the session, `obs-HHMM.xml`, restored on boot, in the log download), nearest-area warnings (`wx_cap_t.near_km`, `wx_warn_select`), settings `wx_int_min` 30 / `wx_radius_nm` 25 / `wx_range_d` 1..3, snapshot `aw_snapshot_t.obs` and per-warning `nearest` / `near_km` / `near_name`. Desk fetch for Tammisaari (test image, `wx pos`): 10 of 10 requests, 216 KB, 20.4 s, lowest internal RAM 52.3 KB, 4 stations with wind, B4E nearest area at 12.5 km. Details: components/weather/README.md sections 1d, 1e, 9.

**W6b done (2026-11-20):** Weather tab (index 6, before Settings) and Settings -> Wi-Fi & weather per mockup v0.7 (`main/ui/ui_page_weather.c`, `ui_page_settings_wifi.c`, section in `ui_page_settings.c`); see ARCHITECTURE section 9 and USER_GUIDE "Weather". Replay-build test aids: `PERF WXDEMO`, `SEC`, `THEME`, `WXVIEW`, `SHOT` (screen dump). Deviations: "Stations within 25 NM" instead of "<=" (the font has no such glyph); times are local time. Exerciser (19 steps incl. Weather with demo data): PSRAM min 263 KB, internal min 60 KB, 0 N2K drops.

**Wave 6 progress (2026-11-20):** W2–W5 committed. On the board (desk, owner's router, BLE running): HTTPS fetch of the FMI capabilities page OK 5× in a row, 9–12 s each, lowest internal RAM 55 KB (floor 48 KB). Two fixes found in the board test: Wi-Fi TX cache buffers must be > 0 (0 broke the WPA2 handshake, reason 15) and `SPIRAM_MALLOC_ALWAYSINTERNAL=0` (small mallocs to PSRAM; without it Wi-Fi + TLS next to BLE fell below 50 KB). Normal boot: internal free 93.6 KB (v0.6.0: 61.5 KB); PSRAM free after boot 510–610 KB (v0.6.0: 880 KB): watch it in W6. Since then W4-W7 were tested on the board (see "W7 result"). W6 needs the owner's answers on the 66 h forecast horizon and on positions outside the FMI sea areas (see components/weather/README.md §7). **Wave 6 status: W1–W7 done in code, docs and desk tests; the owner checks listed under "W7 result" remain before the wave is closed.**

**W7 result (2026-11-20, desk, owner's router, simulated position 60.10 N 24.98 E = sea south of Suomenlinna):**

- **Fetch series** (`sdkconfig.wxdesk`: the normal image's heap plus a fixed test position/UTC, 10 min interval, 73 min): 8 automatic fetches + 1 "Update now" (after 55 min), 9 of 9 OK, 10 of 10 requests each, 226 KB per fetch (204 KB with fewer warnings), 19.2-23.2 s in total (connect 7.5-10.0 s), RSSI -49..-52 dBm, 11 stations within 25 NM (all with wind), 11 warnings in the FMI list, none in force for the position and no area with a warning within 15 km (so the warning line says "No FMI sea warning for this position"; nearest-area matching was seen earlier for Tammisaari: B4E 12.5 km). Lowest internal RAM during a fetch 65.8 KB (floor 48 KB); internal free before 87.9 KB, after 87.5 KB on every fetch (drift 0.1 KB over 9 fetches: no leak). PSRAM free 457.4 KB after the first fetch, 457.1 KB after the 7th, then one step down to 434.7 KB between 55 and 65 min and flat after that (not linked to a fetch; the 9th fetch did not move it; to be watched on a longer run). SD: 5 files and about 65 KB per fetch (the full 226 KB response is parsed while streaming, only the relevant parts are kept), 55 files / 0.7 MB for the day after 11 fetches. `E wifi: timeout when WiFi un-init` appears in about one fetch in three; the RAM is back at the start value, so it is harmless (not fixed).
- **Restart persistence:** after every reset the forecast, waves, 11 stations and the warnings are restored from the SD card in 0.2-0.3 s (log lines `weather: restored ...`), the page shows them with their age ("fetched 14:39 (2 min ago)", stations "observed 14:30 · 11 min ago").
- **Offline** (test only: `wx offline 1` / `PERF WXOFFLINE 1`, credentials untouched): the fetch fails at once with "router not reached", back-off 60 s, the page keeps all data, badge `OFFLINE`, top line `fetched 14:39 (2 min ago) · router not reached (name, passw...`; `wx offline 0` + `wx now` recovered with a normal fetch. Interval was restored to 30 min.
- **Under load (step 5): not done.** The replay image has only 64-68 KB of internal RAM after boot (normal 97 KB, wifitest 82 KB), the fetch needs 72 KB at the start and 22-30 KB while it runs, so the fetch is refused ("low RAM") there. A combined test needs a leaner replay variant (drop `UART_ISR_IN_IRAM`/run-time stats, which cost about 30 KB) and is left open. What was measured instead: the whole 73 min series ran with the normal UI and BLE scanning; the lowest internal RAM stayed 17 KB above the floor. Not measured: N2K drops and display glitch counters during a fetch.
- **Live simulation with real weather (2026-11-20, desk, owner's router): done.** `tools\serial_replay\run_helsinki.ps1` (docs/BUILD.md 3h) streams the new scenario `helsinki_sail` (closed 23 NM loop south of Helsinki, 4.35 h, SW wind 12 kn, 21-55 m depth, ferries, GNSS trusted) at real time with all times rebased to the current UTC (`stream.py --time-now`, `timerebase.py`). The new image `sdkconfig.replaywx` (replay without PERF instrumentation, UART ISR not in IRAM, weather on, 30 min) has 85.4 KB internal free after boot and about 90 KB at idle (replay image: 72.5 KB), so the fetch runs next to the replay without touching the netsta guards: first fetch 30 s after boot with the replayed GNSS time and BEST position (59.9519 N 24.9473 E); the first two attempts found no router ("network not found", back-off 60 s, 300 s), the third was OK: 10 of 10 requests, 200 506 B in 20.6 s, RSSI -51 dBm, internal free start 81.0 KB, lowest during 60.2 KB (min ever 59.3 KB, floor 48 KB), end 80.3 KB, 9 stations within 25 NM (Helsinki Harmaja 9 NM etc.), MEPS run 09 UTC. N2K during the fetch: 0 dropped frames, no queue drops, no CRC errors (about 90 frames/s). Screens (PERF image, same stream, data restored from the SD card): status bar 14:46 UTC / 16:46 EET against the PC clock 14:46, GPS trusted, Nav position 59 57.094 N 024 56.998 E, Dash/AIS (3 targets) live, Weather page with the Helsinki forecast, waves and stations. Not shown by the simulation because the board has no boat draft in NVS: depth below keel on the Dash (`---`) and a "Set boat draft" banner.
- **Update mode** (`sdkconfig.updtest`, wave-6 sdkconfig): `update 2` full upload of the running image PASS (2.2 MB in 11.5 s, internal free during the upload 54.6 KB, marked valid after 60 s on the other slot); `update 5` log-download self-test 20 of 20 PASS, including the new weather checks (weather file 200 and size = card; ZIP of the weather day 713 KB in 2.7 s with the log files and 55 weather files, size = prediction).
- **Bugs found and fixed:** (1) the day ZIP failed for every day with weather files (names with `/` were refused by `zip_store`, and `ZIP_MAX_ENTRIES` was 32 for up to 640 weather files); now folders are allowed in names and 700 entries, host tests added. (2) after a restart the Weather page showed `OFFLINE` while it only waited for the next fetch; now `FORECAST`. (3) the failure reason was cut off by the position text; model run and position are left out while a reason is shown. (4) the log-download self-test listing buffer (16 KB) was too small with weather files (64 KB).
- **Found, not a bug of the normal image:** the wifitest image (console, 15 KB less RAM) refuses the 2nd fetch after boot (73.3 KB < 72 KB start guard after the one-time netif allocation), so series tests use `sdkconfig.wxdesk` (BUILD 3g). The guard margin in the normal image is wide (87.9 KB at start), but the fetch itself needs 22-30 KB, so any new internal-RAM user of more than about 15 KB must be checked against this.
- **Left for the owner:** (a) look at the Weather page and Settings -> Wi-Fi & weather on the display (screens were only checked from the PNG dumps in the replay image, with replay-UTC and no N2K); (b) switch the real router off and on and watch the badge and the recovery; (c) laptop upload over the display's Wi-Fi with the wave-6 image (update mode itself passed on the board with the on-device loopback tests only); (d) a fetch while real N2K traffic runs on the boat (step 5 above); (e) choose the version number and tag (`version.txt` unchanged, 0.6.0); (f) a day outside the Helsinki area with an FMI warning in force to see the warning line (only seen in earlier desk fetches for Tammisaari).

Open points for W2: whether FMI publishes wave forecasts as open data; how a position maps to an FMI sea-warning area; FMI's required attribution text (to be shown on the Weather page).

**Wave 5 result (2026-11-19):** O2–O4 committed; O5 passed by the owner on the board: update over the display's own Wi-Fi (ota_0 → ota_1, marked valid), log download (CSV and per-day .zip), wrong file rejected, Cancel, 10-min idle timeout, and power cut during an upload (old firmware boots). The display can now go into its case; all further updates go over Wi-Fi.

Leftovers from wave 5:
- docs/BUILD.md §3d lists update-test scenarios 1–4; scenario 5 (log download self-test) is missing.
- ~~The `LOG_RAW` setting had no effect~~: removed 2026-11-19 (owner decision), together with the unused `LOG_RAW_MAX_MB`. Raw capture is started only from Settings → NMEA 2000 bus → "Record to SD" (stops at 500 MB).

## Wave 7 — RuuviTags (approved 2026-12-30)

Requirements: [SPEC.md §18](SPEC.md). Mockup v0.12 (approved). The board is not connected at the start: R2, R4, R5 and the build of R3 and R6 are done without it; reception, RAM and screens are checked when it is.

| ID | Task | Depends on | Model | Acceptance criteria |
|---|---|---|---|---|
| R1 | Mockup and spec, iterated with the owner | — | orchestrator | **Done**: approved 2026-12-30 |
| R2 | `components/ruuvi`: parser for format 5, tag table (pure C) | R1 | Haiku | Host tests with Ruuvi's official test vectors (valid, max, min, invalid) and truncated data . **Done 2026-12-30**: 37 tests; tables 1.8 KB in PSRAM |
| R3 | Scanner passes Ruuvi packets to the new component; settings for 8 tags; nearby list with "moved"; new cabin field added at the END of `nd_field_t` (Dash tiles are stored by field number); BLE status counts tags | R2 | Sonnet | The owner's tags are received on the desk next to Victron scanning; internal RAM within 2 KB of today . **Written and built 2026-12-30** (+144 B static RAM), reception not tested yet |
| R4 | 5-min history in PSRAM, `climate.csv`, reload after restart, 3-h pressure trend | R3 | Sonnet | Host tests; history survives a restart; file appears in the log download. **Written and built 2026-12-30**, also records without GPS time; not board-tested |
| R5 | Alarms: per-tag limits, falling pressure, silent tag, low battery | R3 | Haiku | Host tests incl. hysteresis and delays. **Done 2026-12-30** |
| R6 | UI per mockup: Weather → On board, tag graph, measured pressure in Forecast, Settings → RuuviTags, Dash quantities | R4, R5 | Sonnet | Matches the mockup on the board; PSRAM minimum in the exerciser stays above 150 KB . **Written and built 2026-12-30**, screens checked with uisim; not on the board |
| R7 | Tests with the owner's tags (range, a fetch while scanning, a tag removed and returned), docs | R6 | Sonnet + owner | All pass; USER_GUIDE updated |
