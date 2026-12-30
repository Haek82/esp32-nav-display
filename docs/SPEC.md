# Chart-Table Navigation & Energy Display — Specification

Status: **DRAFT v0.4** (2026-11-15). EP sensitivity decided (§6.5). All owner questions answered (§15). Proven board settings from earlier projects added (§2.5). For final review before any firmware is written.
Hardware: Waveshare **ESP32-S3-Touch-LCD-7B** (7", 1024×600, capacitive touch).
Vessel: sailing yacht, Finnish coast / Archipelago Sea / Baltic.

Requirement IDs (`F-…`, `NF-…`) are referenced by the test plan and by later commits.
Words: **shall** = required for v1.0, **should** = wanted for v1.0 if feasible, **may** = later.

---

## 1. Purpose and scope

A fixed display at the chart table that:

1. Shows live navigation data from the boat's **NMEA 2000** network: position, speeds, heading, wind, attitude, depth, temperatures.
2. Keeps an **independent dead-reckoning (DR/EP) solution** and continuously checks the GNSS position against it, because GNSS jamming and spoofing are now common in the Gulf of Finland and the Baltic. When GNSS jumps or dies, the display shall say so loudly and keep giving a usable estimated position.
3. Shows **AIS targets** nearest first, computes CPA/TCPA and raises **collision and proximity alarms**.
4. Monitors the **Victron** system over Bluetooth (Instant Readout): BMV-712, Orion XS 50 A, Blue Smart IP22 12/30.
5. **Logs** all of the above and draws history graphs on screen.

Out of scope for v1.0: chart plotting / electronic charts, autopilot control, transmitting navigation data onto the N2K bus, remote/web access, route & waypoint management. (See §14 for possible later additions.)

The display is an **aid**. It never replaces the chartplotter, paper chart, lookout or a watchkeeper's judgement. This is stated on the About screen.

---

## 2. Hardware

### 2.1 Display board (facts from Waveshare docs)

| Item | Value | Consequence for this design |
|---|---|---|
| Module | ESP32-S3-WROOM-1-N16R8: 2×LX7 240 MHz, 512 KB SRAM, 16 MB flash (QIO 120 MHz), 8 MB octal PSRAM (120 MHz) | Framebuffers, history buffers and AIS table go in PSRAM. |
| LCD | 7" IPS 1024×600, RGB parallel 16-bit (RGB565), 235 cd/m² | Fine for indoor use. Full-screen redraw is ~17 fps (Waveshare LVGL benchmark) → UI must use partial redraws. |
| Touch | GT911, 5-point, I²C (0x5D), IRQ GPIO4, reset via expander EXIO1 | |
| I²C | SDA GPIO8, SCL GPIO9, also on a 4-pin HY2.0 header; 0x24 and 0x5D occupied | External RTC / IMU can share this bus. |
| IO expander (0x24) | Waveshare "IO_EXTENSION" controller (not a plain CH422G). Two-byte writes `[reg, value]`: 0x02 mode, 0x03 output, 0x04 input, **0x05 PWM (backlight, 0–97 %)**, 0x06 ADC (battery). IO1 touch reset, IO2 backlight on/off, IO3 LCD reset, IO4 SD CS, IO5 USB/CAN select, IO6 LCD VDD | Protocol proven in `esp32-s3-touch-poc` (§2.5). Backlight dimming = PWM register, so Night theme at 10 % is possible. |
| CAN | ESP32-S3 TWAI, TX GPIO20 / RX GPIO19, onboard transceiver (probably TJA1051, not isolated), 120 Ω terminator via DIP switch (**default ON**) | NMEA 2000 at 250 kbit/s. **Terminator DIP must be set OFF** (the N2K backbone has its own terminators). GPIO19/20 are shared with native USB → EXIO5 must be driven high for CAN; firmware is flashed and logged over the separate USB-UART (CH343) port. |
| RS485 | GPIO15/16, auto-direction | Not used in v1.0. |
| microSD | GPIO11 MOSI, GPIO12 SCK, GPIO13 MISO, CS on EXIO4 (SPI mode) | Log storage. |
| Power | **5 V over USB-C only**, ~350 mA (plus backlight). Optional 1S Li-ion on PH2.0 (CS8501 charger, ≤2000 mAh recommended) | Needs an external 12 V → 5 V converter. The Li-ion cell can act as a small UPS. |
| Not on board | RTC, IMU, buzzer, barometer | Add externally if wanted (§2.2). |
| Free GPIO | Practically only **GPIO6**: not in the Waveshare pin tables, used as a plain LED output in Waveshare's 01_GPIO demo | Reserved for the alarm buzzer. (`esp32-porssisahko` drives GPIO6 as VSYNC; that is a mapping error there, see §2.5.) |
| Temp range | 0…65 °C | OK below deck in season. **Taken home over winter** (decided, §15.1), so the installation must be removable (§2.3). |
| Known issue | RGB panel "drift" (image shifts) when PSRAM bandwidth is starved, e.g. during Wi-Fi activity or flash writes | Use bounce buffers in internal SRAM, keep Wi-Fi off, and batch NVS writes (§10). |

### 2.2 Additional parts (bill of materials)

| Part | Purpose | Required? |
|---|---|---|
| N2K drop cable (M12 Micro-C, female) + T-piece | Connect to the backbone: CAN-H (pin 4), CAN-L (pin 5), NET-C/ground (pin 3) only. **NET-S (pin 2) left unconnected.** | **Yes** |
| **Isolated** 12 V → 5 V DC-DC, ≥2 A, input 9–18 V (e.g. 1.5 kV isolation, automotive/marine grade) | Powers the board from its **own circuit on the electrical panel** | **Yes** |
| Panel breaker or inline fuse 2 A, 0.75 mm² tinned cable | Own feed from the panel | **Yes** |
| Piezo buzzer, active, 5 V, ≥85 dB, driven by GPIO6 through a small NPN/MOSFET | Audible alarms | **Later (v1.x)** — GPIO6 stays reserved, firmware has the driver behind a setting |
| DS3231 RTC module (I²C 0x68) with coin cell | Correct time at power-up and while GNSS time is being spoofed | **Later (v1.x)** |
| 1S Li-ion 1500–2000 mAh (PH2.0) | Survives a short power dip without rebooting | May |
| Industrial-grade microSD 8–32 GB (FAT32) | Logs | **Yes** |

No external IMU is needed: the Orca Core 2 provides heel and pitch (§2.4).

**Power and grounding (decided):** the display gets its own fused feed from the electrical panel. The board must then not tie house 12 V negative to the N2K ground a second time. An **isolated** DC-DC converter does this: the board's ground is referenced to the N2K bus only through NET-C (pin 3) of the drop cable. The display draws no power from the bus (**LEN 1** for the CAN transceiver load only, nothing to add to the N2K power budget). Estimated load on the panel circuit: ~0.25 A at 12.8 V (to be measured in M1).

Consequence of no buzzer in v1.0: **all alarms are visual only** (§8). The display cannot wake a sleeping crew; the Garmin displays' own alarms remain the audible ones.

### 2.3 Physical installation

- Mounted vertically or slightly tilted at the chart table, landscape orientation.
- Keep metal away from the PCB antenna end (needed for BLE reception of the Victron devices).
- Splash protection: a front frame/gasket. The board itself has no IP rating.
- **Removable for winter:** a quick-release bracket or a slide-in frame, a 2-pin plug on the 12 V feed (the isolated DC-DC stays on the boat or goes with the unit), and the N2K drop unplugged at the M12 T-piece (cap the T-piece). Removing it is a 2-minute job with no tools.
- Winter at home: the unit can run on a USB-C charger to view the logs and graphs. The N2K and Victron data are simply shown as stale.

### 2.4 Onboard NMEA 2000 network (as installed)

| Device | Role | Data it provides to this display (PGNs) |
|---|---|---|
| **Orca Core 2** | GNSS receiver, heading sensor, attitude sensor | Position 129025/129029, COG/SOG 129026, GNSS DOPs/sats 129539/129540, system time 126992, heading 127250, rate of turn 127251, attitude (heel/pitch) 127257, possibly variation 127258 and **true wind 130306** (computed by the Orca) |
| Garmin GST 43 | Speed/temperature transducer (paddlewheel) | STW 128259, distance log 128275, water temperature 130312/130316 |
| Garmin GDT 43 | Depth/temperature transducer | Depth 128267, water temperature 130312/130316 |
| Garmin GND 10 | Bridge Nexus ↔ N2K, with the **gWind** (Nexus) transducer on its Nexus side | Apparent wind 130306 (AWA/AWS). True wind is computed by this display (F-WIND-2). |
| Garmin GNX Wind | Wind display | Display only |
| Garmin GNX 20 | Instrument display | Display only (may also send alarm/config PGNs; ignored) |
| Garmin GMI 20 | Instrument display | Display only |
| Raymarine AIS 350 | **AIS receiver only** (no transmission, no own GNSS) | AIS 129038/129039/129040/129041/129793/129794/129809/129810 |

Consequences for the design:

- **One GNSS source only** (Orca Core 2). Integrity check G9 (multi-source cross-check) is not available and is disabled automatically; it is enabled if a second GNSS appears on the bus later.
- **Heading, attitude and GNSS all come from one box.** The DR backup is only independent of GNSS if the Orca's heading is magnetometer/gyro-based and stays valid when its GNSS is jammed or spoofed. **To verify in M1/M3** (§13.7). The firmware uses the Orca's **magnetic** heading when it is sent and applies its own WMM variation, so a spoofed position cannot shift the heading through the Orca's own variation.
- **STW (GST 43) is the only fully independent sensor** for DR. Paddlewheel fouling directly affects EP accuracy → the "log failed" detection in §6.2 matters.
- **Second time reference:** AIS base stations (129793, via the AIS 350) give UTC that does not come from our own GNSS receiver. Used to cross-check GNSS time (G7) and to set the clock at power-up while there is no RTC.
- Single-point-of-failure handling for the Orca: see §6.9.

### 2.5 Proven settings from earlier projects in this workspace

Two earlier projects drove this exact board successfully:

- `esp32-porssisahko/`: PlatformIO + Arduino_GFX, a full app. Bring-up notes in `esp32-porssisahko/docs/hardware-setup.md`.
- `esp32-s3-touch-poc/`: PlatformIO + Arduino 3.x on IDF 5.x, using ESP-IDF's `esp_lcd_rgb_panel` directly. Pin map, timings and expander driver are vendored from Waveshare's own demo (`holla2040/esp32-s3-touch-lcd-7b`, src/07_lcd).

What we reuse (ported to plain ESP-IDF C):

| Item | Value used here | Source |
|---|---|---|
| RGB data pins (B0–B4, G0–G5, R0–R4, LSB first) | B: 14, 38, 18, 17, 10 · G: 39, 0, 45, 48, 47, 21 · R: **1, 2**, 42, 41, 40 | touch-poc = Waveshare docs |
| Sync / clock pins | **VSYNC 3**, HSYNC 46, DE 5, PCLK 7, DISP −1 | touch-poc = Waveshare docs |
| Timings | HPW 162, HBP 152, HFP 48, VPW 45, VBP 13, VFP 3, PCLK falling edge (`pclk_active_neg = 1`) | touch-poc (Waveshare demo) |
| Pixel clock | **24 MHz → 26 Hz refresh** (measured on the board, 2026-11-15). With PSRAM at 80 MHz, 21–24 MHz made the picture jump and 18 MHz (19 Hz) flickered visibly at full backlight. | board test |
| PSRAM / flash speed | **Both 120 MHz** (`SPIRAM_SPEED_120M`, `ESPTOOLPY_FLASHFREQ_120M`, `IDF_EXPERIMENTAL_FEATURES`, DC-aware bootloader), Waveshare's recommended config. Needed for enough PSRAM bandwidth for the RGB scan-out. Espressif: experimental, temperature-sensitive → watch in a hot cabin (HW-5). | Waveshare wiki + board test |
| Caches | Data cache 64 KB / 64 B lines, instruction cache 32 KB (Espressif RGB-LCD guidance); costs ~54 KB internal RAM | board test |
| Backlight PWM | IO-extension register 0x05 is **inverted**: 0 = full, 128 = half, 255 = off (measured). Driver writes (100 − p) × 2.55, clamped to 3…97 % | board test |
| Bounce buffer | 10 rows (1024 × 10 px, 20 KB internal SRAM); try 20 rows if drift appears | both |
| Framebuffers | 2 in PSRAM (`fb_in_psram`), LVGL in direct/full mode or partial + bounce (decided in M1) | touch-poc |
| PSRAM / flash | OPI PSRAM, QIO flash, 16 MB (`qio_opi`). With the wrong mode PSRAM shows as 2 MB and the framebuffer allocation fails | both |
| Expander init | mode 0xFF (all outputs), then outputs: LCD reset low 20 ms → high, backlight on, wait 100 ms before the RGB clock starts | both |
| Touch | GT911 at 0x5D (0x14 possible, depending on INT level at reset: auto-detect). Use `espressif/esp_lcd_touch_gt911`. Hand-written readers must start the point block at 0x814F, not 0x8150 | Pörssisähkö notes |
| Console | UART0 on GPIO43/44 through the CH343 port. Native USB (USB-Serial-JTAG) **must not** be the console: GPIO19/20 become CAN once IO5 selects CAN | Pörssisähkö + §2.1 |
| Panel init | No ST7701 SPI init needed; the panel runs in RGB mode after the reset pulse | Pörssisähkö notes |

**Differences between the two projects, and the decision:**

- *Pin map:* Pörssisähkö uses VSYNC = GPIO6 and R3/R4 = GPIO2/3. Waveshare's docs and demo use VSYNC = GPIO3 and R3/R4 = GPIO1/2. Pörssisähkö most likely works because the panel syncs on DE alone. The cost is a shifted red channel (red LSB not driven), which nobody notices in that UI. **We use the Waveshare map.** That also leaves GPIO6 free for the buzzer.
- *Timings and polarity* differ completely (Pörssisähkö: HFP 40/HPW 48/HBP 128, VFP 13/VPW 3/VBP 45, active-high syncs, rising PCLK). Both work, which again points to DE-mode syncing. We start with the vendor values. Pörssisähkö's values are the documented fallback if M1 shows problems.
- *GPIO11/12:* Pörssisähkö's notes call them leftover ST7701 SPI lines. The Waveshare docs list GPIO11/12/13 as the microSD SPI bus (MOSI/SCK/MISO). **The SD card is tested early in M1**, because logging depends on it.
- *Flashing:* Pörssisähkö uploads on one COM port and monitors on another. In this project, flash and monitor both go through the **CH343 UART port**. After the firmware has selected CAN mode, the native USB port may not come back until the board is power-cycled.

---

## 3. System architecture

### 3.1 Software stack

- **ESP-IDF v5.5.4** (same toolchain as the other workspace projects), C (C++ only where a library needs it).
- **LVGL 9.x** with `esp_lvgl_port`, RGB panel driver `esp_lcd_panel_rgb` with bounce buffers, GT911 driver `esp_lcd_touch_gt911`.
- **TWAI driver** for CAN. **Own lightweight NMEA 2000 stack** (fast-packet reassembly, ISO address claim, PGN decoders for the ~25 PGNs in §4.1). Rationale: small, C-only, no Arduino dependency, full control of timing. The alternative is the ttlappalainen NMEA2000 library as a C++ component; to be re-evaluated if our own stack grows beyond the decoder set.
- **NimBLE** in passive-scan / observer mode for Victron Instant Readout; `mbedtls` AES-CTR for decryption.
- **FATFS on SD (SPI)** for logs and the optional `config.json`; **NVS** for settings.
- Wi-Fi: **disabled** in v1.0 (saves RAM and PSRAM bandwidth, avoids display drift).

### 3.2 Tasks

| Task | Core | Prio | Period / trigger | Job |
|---|---|---|---|---|
| `n2k_rx` | 0 | high | TWAI RX queue | Frame → fast-packet reassembly → PGN decode → `boat_state` |
| `ble_scan` | 0 | mid | NimBLE callback | Victron advert → decrypt → `victron_state` |
| `nav_core` | 1 | mid-high | 1 Hz (+ event on new fix) | True wind, DR/EP, GNSS integrity, set & drift |
| `ais` | 1 | mid | 1 Hz | Target table maintenance, CPA/TCPA, alarm evaluation |
| `alarm` | 1 | mid | event + 2 Hz | Alarm state machine, buzzer pattern, ack/silence |
| `logger` | 0 | low | 1 Hz sample, 10 s batched SD write | History rings in PSRAM, CSV on SD |
| `ui` (LVGL) | 1 | mid | 30 ms tick, widgets refreshed at 1–5 Hz | Rendering, touch |

### 3.3 Data model

A single `boat_state` struct, guarded by a mutex, holds the latest value of every quantity. Each field has:

- `value` (SI units internally: m, m/s, rad, K, Pa, V, A)
- `timestamp` (monotonic ms) → **staleness**: a value older than its timeout (default 5 s for nav data, 30 s for environment, 60 s for Victron) is displayed as `---` in a dimmed colour, never as a frozen number.
- `source` (N2K source address / Victron MAC / "computed").

The UI only reads snapshots, so a slow redraw never blocks decoding. Units are converted for display only (kn, NM, m/ft, °C, °T/°M).

### 3.4 Source selection

Several devices on the bus may send the same PGN (e.g. GNSS from the chartplotter **and** from the AIS transponder). The first heard source is the default per quantity; the user can pin a preferred source in Settings → NMEA 2000 bus → device card → "Use as source for…" (Settings → Data sources shows the pinned sources, read-only). The GNSS integrity monitor additionally **uses all GNSS sources** to cross-check them (§6.4, check G9).

---

## 4. Data sources

### 4.1 NMEA 2000 PGNs (receive)

| PGN | Name | Used for |
|---|---|---|
| 59904 | ISO Request | Answer requests for address claim / product info |
| 60928 | ISO Address Claim | Own claim + bus device list |
| 126992 | System Time | Clock (with plausibility check) |
| 126993 | Heartbeat | Device online monitoring |
| 126996 | Product Information | Source names in Settings |
| 127250 | Vessel Heading | HDG (magnetic or true + deviation/variation) |
| 127251 | Rate of Turn | ROT display; DR smoothing |
| 127257 | Attitude | Heel (roll), pitch |
| 127258 | Magnetic Variation | Variation (else computed with WMM, §6.1) |
| 128259 | Speed, Water Referenced | STW |
| 128267 | Water Depth | Depth + transducer offset |
| 128275 | Distance Log | Total / trip log |
| 129025 | Position, Rapid Update | Lat/Lon |
| 129026 | COG & SOG, Rapid Update | COG/SOG |
| 129029 | GNSS Position Data | Fix type, sats, HDOP/PDOP, altitude, GNSS time |
| 129539 | GNSS DOPs | Integrity checks |
| 129540 | GNSS Sats in View | SNR pattern (spoofing indicator), sat-count graph |
| 129038 / 129039 | AIS Class A / B Position Report | AIS targets |
| 129040 | AIS Class B Extended Position | AIS targets |
| 129041 | AIS Aids to Navigation | AtoN list (incl. virtual AtoN) |
| 129793 | AIS UTC/Date (base station) | Independent time reference (shore stations) |
| 129794 | AIS Class A Static & Voyage | Name, call sign, type, dimensions, destination |
| 129809 / 129810 | AIS Class B Static A/B | Name, type, dimensions |
| 130306 | Wind Data | AWA/AWS from GND 10 (reference "apparent"); true wind from the Orca Core 2 if sent (reference "true …"). Stored per source + reference (F-WIND-2a) |
| 130310 / 130311 / 130312 / 130316 | Environmental / Temperature | Water temp, air temp, pressure |
| 130314 | Actual Pressure | Barometer + trend (if a sensor exists) |

Bus behaviour:
- **Phase 1: listen-only mode** (TWAI listen-only, sends nothing, cannot disturb the bus).
- **Phase 2 (from M2):** normal mode with an ISO address claim (preferred address 0x80+, NAME: industry 4 marine, device class 120 Display, function 130), answering 59904 requests for 60928/126996/126464, heartbeat 126993 every 60 s. Still no navigation data transmitted. Moved earlier than first planned because the N2K diagnostics view (§11.5) needs to send ISO requests to get a complete device list. Listen-only stays available as a setting (Settings → NMEA 2000 bus → Mode).

### 4.2 Victron Instant Readout (BLE)

All three devices broadcast encrypted BLE advertisements (manufacturer ID `0x02E1`, record type in the payload, AES-128-CTR with a per-device key). Setup per device: VictronConnect → device → ⚙ → Product info → **Instant readout via Bluetooth: Enabled** → *Show* the encryption key. The MAC address + 32-hex-digit key are entered into the display (on-screen keyboard, or `config.json` on the SD card — the easier way).

| Device | Record type | Fields shown |
|---|---|---|
| BMV-712 Smart | 0x02 Battery monitor | House battery (LiFePO4) V, current A, power W (computed), SOC %, consumed Ah, time-to-go, **aux input = starter battery V**, alarm reason |
| Orion XS 12/12-50A (alternator/start battery → house bank) | 0x0F Orion XS | Device state (off/bulk/absorption/float/…/power supply), error code, input V/A, output V/A, off reason, power (computed), efficiency (computed) |
| Blue Smart IP22 12/30 (**1-output**) | 0x08 AC charger | Charger state, error, battery V/A (output 1), temperature, AC current |

- An advertisement arrives about every 1 s per device. Anything older than **60 s** is marked stale; older than **10 min** → "no signal".
- Decryption check: byte 0 of the key must match the key-check byte in the advert, otherwise "wrong key" is shown in Settings.
- **To verify early (M0):** that the installed IP22 and Orion XS firmware support Instant Readout (update via VictronConnect if not).

---

## 5. Functional requirements — instruments

### F-POS Position
- F-POS-1 shall show latitude/longitude in `DD° MM.mmm' N/E` (alternatives selectable: decimal degrees, DD° MM' SS.s").
- F-POS-2 shall show the **position source badge**: `GPS` (green), `GPS?` (amber, suspect), `EP` (red, GNSS rejected — estimated position shown), `---` (no position).
- F-POS-3 shall show fix type, satellites used, HDOP, and the age of the last fix.

### F-SPD Speed and distance
- F-SPD-1 SOG and COG from GNSS; STW from the log.
- F-SPD-2 VMG to wind = STW · cos(TWA). (VMG to waypoint is later; we have no waypoints.)
- F-SPD-3 Trip distance (resettable) and total from 128275, or integrated from STW if the log does not send 128275.
- F-SPD-4 Max SOG/STW since trip reset.
- F-SPD-5 Show **current set & drift** (from §6.3), when valid.

### F-HDG Heading
- F-HDG-1 HDG magnetic and true (true = mag + deviation + variation), COG, rate of turn.
- F-HDG-2 Variation from 127258 if present, else computed by the onboard **WMM2025** model from the best-known position (works without GNSS, valid 2025–2029). Finland ≈ +9…+12° E.
- F-HDG-3 Optional 8-point deviation table (Settings).
- F-HDG-4 **Heading source warning:** if the heading source is GNSS-based or GNSS-aided in a way that fails during jamming, DR is not independent of GNSS. Setting `heading_is_gnss_based` (default no; set from the result of test §13.7 for the Orca Core 2) → shows a permanent warning on the Nav page.
- F-HDG-5 If the heading source sends only **true** heading (no magnetic), the display back-computes magnetic heading using the variation the source sends (127258) when GNSS is trusted. When GNSS is rejected, it uses the last good variation, so a spoofed position cannot change the heading used for DR.

### F-WIND Wind
- F-WIND-1 AWA/AWS from 130306 (apparent).
- F-WIND-2 Computed **true wind** (water-referenced, from STW+HDG): TWS, TWA, TWD. **Ground wind** (from SOG/COG) shown as an alternative on the Wind page.
- F-WIND-2a **Orca Core 2 true wind:** the Orca can also compute true wind and send it as 130306, with wind reference "true (boat/water)", "true (north)" or "true (ground)". The decoder keys on **PGN + source + wind reference field**, so the GND 10's apparent wind and the Orca's true wind never overwrite each other.
  - Setting `true_wind_source`: **own (default)** / Orca. Default is own, because our calculation follows the GNSS integrity state: when GNSS is rejected, own TWD uses the trusted heading and ground wind is marked invalid. The Orca's ground-referenced values would then be built from a spoofed SOG/COG.
  - If our inputs are missing (e.g. STW stale), the display falls back to the Orca's water-referenced true wind automatically, and the source label shows "Orca".
  - Comparison: the Wind page shows the Orca's TWS/TWA next to our own. A difference > 2 kn or > 10° sustained for 5 min gives a hint in Settings → DR calibration ("check log calibration / wind offset"), not an alarm.
  - The Orca's true wind is logged alongside our own (channel `tws_orca`, `twa_orca`).
- F-WIND-3 Optional heel correction of AWA (`tan(AWA_corr) = tan(AWA)/cos(heel)`), default off.
- F-WIND-4 Statistics: 10-min average TWS, gust (max 3-s average over 10 min), TWD 10-min mean, and **wind shift indicator** (TWD now vs 10-min mean, ± degrees, with lift/header colour based on tack).
- F-WIND-5 Beaufort force next to TWS.
- F-WIND-6 Graphs: TWS (with gust envelope) and TWD over 10 min / 1 h / 6 h / 24 h.
- F-WIND-7 Wind dial: boat-relative rose with AWA needle and TWA marker, close-hauled sectors.

### F-ATT Attitude
- F-ATT-1 Heel (± port/stbd) and pitch from 127257; inclinometer graphic.
- F-ATT-2 Max heel port/stbd over last 10 min; heel graph.
- F-ATT-3 Source: Orca Core 2 (127257). If it stops sending, the tile shows "no sensor". (No external IMU in v1.0.)

### F-DEP Depth and environment
- F-DEP-1 Depth below transducer from 128267, displayed **below keel** or **below surface** using the configured offsets (draft, transducer depth).
- F-DEP-2 Shallow-water alarm (default 2.5 m below keel, configurable, with 0.3 m hysteresis), and an optional deep alarm (anchor watch helper).
- F-DEP-3 Depth trend graph (10 min / 1 h) — useful when approaching an anchorage.
- F-DEP-4 Water temperature, air temperature, pressure with 3-h trend (if such sensors are on the bus).

---

## 6. Dead reckoning and GNSS integrity (core feature)

### 6.1 Definitions (as used on the display)

- **DR** — dead reckoning: position from the last trusted fix, using **true heading and STW only**.
- **EP** — estimated position: DR **plus** estimated leeway and current (set & drift).
- **Trusted fix** — the most recent GNSS position that passed all integrity checks, or a manual fix entered by the user.

### 6.2 Integration (nav_core, 1 Hz and on every heading update ≥ 5 Hz averaged)

```
HDG_T   = HDG_M + deviation(HDG_M) + variation(position)
CTW     = HDG_T + leeway                  (leeway = K · heel / STW_kn², default K = 0 = off;
                                           sign: towards leeward)
v_water = STW · [sin CTW, cos CTW]        (east, north)
v_EP    = v_water + v_current             (v_current from §6.3, frozen when GNSS lost)
pos_DR += v_water · dt ;  pos_EP += v_EP · dt   (local tangent plane, re-anchored at each trusted fix)
```

If STW is missing or obviously failing (paddlewheel fouled: STW < 0.3 kn while SOG > 2 kn for > 60 s with trusted GNSS), the display raises "log failed" and EP uses the last valid **SOG/COG-derived water speed** model instead (STW_est = |v_GPS − v_current|) — flagged in the UI.

### 6.3 Current (set & drift) estimate

While GNSS is trusted and STW > 1 kn:
```
v_current_raw = v_GPS(SOG, COG) − v_water
v_current     = EMA(v_current_raw, τ = 10 min)
```
- Shown as set (°T) and drift (kn). Marked "low confidence" during turns (|ROT| > 10°/min) and the first 10 min after start.
- The estimate also absorbs log calibration and compass errors — this is intended, because it makes EP better for the first hour after a GNSS loss.
- Frozen at the last trusted fix. The user can choose in Settings: `EP uses current: on (default) / off`.

### 6.4 GNSS integrity checks

Each 1 Hz cycle evaluates the latest GNSS data against the prediction from the last trusted fix. Thresholds are defaults and configurable.

| # | Check | Suspect when | Reject when |
|---|---|---|---|
| G1 | Data present | no 129025/129029 for 3 s | for 10 s (→ state LOST) |
| G2 | Fix quality | fix type < 2D, sats < 5, HDOP > 4 | sats < 4 or no fix |
| G3 | Position innovation: distance GNSS ↔ EP prediction | > max(50 m, 3·σ_pred) | > max(0.3 NM, 5·σ_pred) or suspect for 15 s |
| G4 | Implied speed between consecutive fixes | > 20 kn | > 40 kn |
| G5 | SOG vs EP speed | \|Δ\| > 2 kn for 30 s | \|Δ\| > 5 kn for 30 s |
| G6 | COG vs CTW+current (STW > 2 kn) | > 30° for 60 s | — (suspect only) |
| G7 | GNSS time vs internal clock (monotonic, later RTC) and vs AIS base-station UTC (129793) | jump > 2 s, or differs from base-station UTC > 2 s | jump > 60 s, or differs from base-station UTC > 60 s |
| G8 | Altitude | \|alt\| > 100 m | \|alt\| > 500 m |
| G9 | Multi-source cross-check (only if ≥ 2 GNSS sources on the bus — **inactive on this boat**, §2.4) | sources differ > 100 m | differ > 0.3 NM (all sources → suspect; the one consistent with EP wins) |
| G10 | Satellite SNR pattern (129540) | all SNR within ±2 dB and > 45 dB-Hz (typical spoofer signature) | — (suspect only) |
| G11 | Position frozen | identical lat/lon for 30 s while STW > 1 kn | 60 s |

`σ_pred` = EP uncertainty from §6.5.

### 6.5 EP uncertainty circle

```
r(t) = r_fix + a · d_run + b · Δt
  r_fix  = 10 m (GNSS fix) or user-entered accuracy (manual fix, default 0.1 NM)
  a      = 0.04    (4 % of distance run: heading + log error)
  b      = 0.25 kn (current uncertainty), → +0.25 NM per hour
```
**Sensitivity (decided 2026-11-15):** a slow drag spoof is only caught when the drag rate exceeds ≈ k·(a·V + b) (k = 3, V = boat speed). 4 % / 0.25 kn is the interim default and catches a 2-kn drag up to ≈ 7 kn. After the sea trial (HW-5) has calibrated log and compass (DR-leg statistics, §6.7), tighten to **3 % / 0.2 kn**, which catches a 2-kn drag at any sailing speed. The long-baseline G3 (trusted-fix anchors over 15 min, current frozen per anchor) is what makes slow drags detectable at all; see components/navcore/README.md.

Shown as a number ("EP ±0.4 NM") and as a circle on the Nav page plot.

### 6.6 State machine

```
            all checks OK                  any reject / LOST
 TRUSTED ───────────────────► TRUSTED ───────────────────────► REJECTED (EP mode)
    ▲   any "suspect"                                             │
    │  ┌──────────────► SUSPECT ── reject / 15 s suspect ─────────┤
    │  │  cleared 10 s     │                                      │
    └──┴───────────────────┘                                      │
    ▲                                                             │
    │  GNSS consistent with EP (inside r(t)) for 60 s, HDOP ≤ 2,   │
    └─ G7/G8/G10 clean  →  auto-recover ◄─────────────────────────┤
    │                                                             │
    └── user "Accept GNSS" / "Manual fix" ◄── GNSS back but outside r(t): REJECTED persists,
                                               UI asks the user (never auto-accept a jump)
```

- **TRUSTED:** best position = GNSS; trusted fix updated each second.
- **SUSPECT:** best position = GNSS but badge amber, trusted fix **not** updated (so a slow spoof cannot drag the anchor along).
- **REJECTED / LOST:** best position = EP. Red banner "GNSS REJECTED — EP since 14:32 (±0.4 NM)". Alarm (§8).
- **Manual fix:** the user enters lat/lon (keypad), or picks "now = the position on my paper chart". Sets the trusted fix and resets r(t) to the entered accuracy.
- The best position is what AIS CPA, logs and WMM variation use. Its source is logged.

### 6.7 Continuous DR-vs-GNSS comparison (while GNSS is good)

To build trust in the DR before it is needed:
- **DR leg:** a "Start DR leg" button starts a parallel DR/EP from the current fix without disturbing the main solution. The Nav page shows its error vs GNSS (distance & bearing, and % of distance run). Auto-restarted every 60 min if not started manually.
- The statistics of past legs (median error % of distance run) are shown in Settings → DR calibration and suggest log calibration / compass deviation corrections (e.g. "STW reads 4 % low").

### 6.8 Other effects of jamming

- **AIS:** other ships' AIS positions are from their own GNSS and can be spoofed too. Targets with implied speed > 50 kn or jumps > 1 NM are flagged `⚠ pos?` and excluded from collision alarms until 3 consistent reports are received (they stay in the list).
- **CPA with own GNSS rejected:** own position = EP, own velocity = v_EP. A note "CPA based on EP" is shown on the AIS page.
- **Time:** when G7 trips, the clock keeps running on monotonic time (later RTC) and ignores GNSS time until recovery. AIS base-station UTC is preferred over GNSS time while GNSS is rejected.
- **Power-up during jamming:** with no RTC, the clock is unknown at power-up. Order of trust: AIS base-station UTC → GNSS time (if 129029 looks plausible) → "time unknown" (logs use uptime only, flagged). The display never starts in TRUSTED state: GNSS must pass all checks for 60 s first, and if there is no previous fix the user is offered "Manual fix".

### 6.9 Orca Core 2 failure (single point of failure)

The Orca provides GNSS, heading and attitude. Cases:

| Orca state | Display behaviour |
|---|---|
| GNSS bad, heading OK | Normal EP mode (§6.6). |
| Heading lost (127250 stale > 5 s) while GNSS is trusted | Position stays on GNSS. Current estimate frozen. Alarm "Heading lost". |
| Heading lost while in EP mode | EP continues on the **last heading** for 2 min (uncertainty grows ×3 faster), then **EP invalid**: the last EP is shown greyed with the time, and the user is asked for a manual fix. Alarm "DR not possible — no heading". |
| Whole Orca silent | As above, plus attitude "no sensor". Banner names the Orca Core 2 as the failed device. |

No fallback heading source exists on this boat in v1.0 (COG is useless when GNSS is bad). A second heading source (e.g. a fluxgate compass) is a possible later upgrade (§14).

---

## 7. AIS

- F-AIS-1 Target table in PSRAM, up to **300 targets**, keyed by MMSI. Merges position and static messages.
- F-AIS-2 Target lost: Class A 3 min / Class B 6 min / AtoN 10 min without a report → greyed; removed after 2× that time.
- F-AIS-3 For each target: range, bearing (true), CPA, TCPA, SOG, COG, name, type, length, nav status, age of last report, class.
- F-AIS-4 CPA/TCPA: relative-motion computation in a local tangent plane centred on own best position, own velocity = SOG/COG (TRUSTED) or v_EP (REJECTED). TCPA < 0 (diverging) → CPA shown as "—".
- F-AIS-5 **List view:** nearest targets first (default), sortable by range / TCPA / risk. Shows 8 rows per screen, scrollable. Dangerous targets on top, red; warning targets amber.
- F-AIS-6 **Plot view:** radar-style plot, north-up or heading-up, ranges 0.5 / 1 / 2 / 4 / 8 / 12 NM, own ship in the centre, target triangles with 6-min COG vectors, CPA point marker for dangerous targets. Tap a target → detail card.
- F-AIS-7 Alarm rules (defaults, configurable):

| Level | Condition |
|---|---|
| **Danger** (alarm + buzzer) | CPA < 0.5 NM **and** 0 < TCPA < 12 min |
| **Warning** (amber, single chime) | CPA < 1.0 NM **and** 0 < TCPA < 20 min |
| **Proximity** (alarm) | range < 0.25 NM, unless target SOG < 0.5 kn and nav status anchored/moored |
| **AIS-SART / MOB / EPIRB** (alarm, cannot be disabled) | MMSI 970xxxxxx, 972xxxxxx, 974xxxxxx |

- F-AIS-8 Suppression: targets with SOG < 0.5 kn and own SOG < 0.5 kn don't raise CPA alarms (both at rest, e.g. in harbour). A **"Harbour mode"** toggle mutes AIS alarms except SART/MOB/EPIRB for a set time, default 1 h (setting `AIS_HARBOUR_S`; **0 = no timer**, on until switched off, added 2026-11-15). The AIS page shows "Harbour · N min" or "Harbour · ON".
- F-AIS-9 Acknowledging an alarm silences it **for that target** until its CPA becomes ≥ 0.2 NM smaller or its TCPA halves.
- F-AIS-10 (decided in T23) Aids to navigation (129041) raise no alarms by default (setting `aton_alarms`). A target flagged `pos?` (§6.8) gets no risk level at all, proximity included, until 3 consistent reports; SART/MOB/EPIRB are always alarmed. Parallel or diverging tracks (TCPA undefined or < 0) carry no CPA risk; only the proximity rule can apply.
- F-AIS-11 (decided after the T42a replay, 2026-11-15):
  - **AIS collision check unreliable** (Medium alarm, AIS page): raised while own position is an EP with uncertainty r(t) > 0.5 NM (clears below 0.4 NM), or while no position exists (EP_INVALID). CPA/TCPA from such a position is not trustworthy in either direction.
  - **AIS-SART / MOB / EPIRB** alarms stay until the target is removed (2 × the class lost time after its last report, e.g. 6 min for Class A), not only until its last report.
  - **pos?** (§6.8): the jump report itself does not count; three consistent reports *after* it clear the flag.
  - **No alarm chatter:** own velocity for CPA is smoothed, thresholds have hysteresis, and a level is only lowered after it has held for a minimum time (components/ais README for the values).

---

## 8. Alarms (general)

| Alarm | Default | Priority |
|---|---|---|
| AIS Danger / Proximity / SART | on | High |
| GNSS rejected / lost | on | High |
| GNSS suspect | on (silent: visual only) | Medium |
| Shallow water | on, 2.5 m below keel | High |
| House battery SOC low (LiFePO4) | on, < 20 % | Medium |
| House battery voltage low / high (LiFePO4) | on, < 12.8 V / > 14.6 V | Medium |
| Victron device error (charger/Orion error code ≠ 0) | on | Medium |
| N2K bus silent (no frames 5 s) | on | Medium |
| Data missing (heading / STW / wind / depth stale while underway) | on (visual) | Low |

- **v1.0 has no buzzer: alarms are visual only.** To be noticeable from across the cabin:
  - High priority: full-width red banner that flashes 1 Hz, plus the backlight goes to 100 % (even in Night theme, for as long as the alarm is unacknowledged). The display switches to the relevant page (AIS / Nav / Dash) unless the user touched the screen in the last 30 s.
  - Medium: amber banner (steady), no page switch. Low: icon in the status bar.
- Acknowledge = tap ACK. **The banner disappears on ACK** (decided 2026-11-15: an acknowledged banner is in the way). The alarm stays listed, and counted in the status bar, until the condition has also cleared. If it returns or escalates, it is un-acknowledged and the banner comes back. Every alarm event (raise, ack, clear) is logged.
- Later (v1.x, with buzzer on GPIO6): high = fast beeps, medium = 3 chimes; "night mute" mutes medium/low only. The alarm module is written so the buzzer is just one more output.
- Added alarms from §6.9: "Heading lost" (High while in EP mode, otherwise Medium) and "DR not possible" (High).

---

## 9. Victron energy monitoring

- F-VIC-1 Energy page with three device cards (BMV, Orion XS, IP22) plus a system summary: battery V, A, W, SOC bar, time-to-go, "charging from: Orion / shore / —".
- F-VIC-2 Derived values: battery power W = V·I, Orion efficiency = P_out/P_in, daily Ah in/out and Wh in/out per source (reset at local midnight), shore charge time today.
- F-VIC-3 Graphs: battery V, battery A, SOC, Orion output A, charger output A over 1 h / 24 h / 7 d.
- F-VIC-4 Device state colours: off grey, bulk amber, absorption amber, float green, error red.
- F-VIC-5 Last-seen time and signal strength (RSSI) per device in Settings → Victron.
- F-VIC-6 Charging sources are labelled by what they are: **"Alternator (Orion XS)"** and **"Shore (IP22)"**. The system summary shows the active ones.
- F-VIC-7 **Engine running detection.** There is no engine gateway on the N2K bus. The Orion XS is configured with an alternator voltage threshold (engine-running detection), so it only charges while the engine runs. Therefore:
  - **Engine on** = Orion XS device state is a charging state (bulk / absorption / float / storage) for ≥ 10 s.
  - **Engine off** = Orion state off/idle for ≥ 30 s. The Orion's *off reason* field ("engine shutdown detection", "input voltage low") is logged with the stop event.
  - No voltage thresholds of our own are used. The house bank is LiFePO4 (rests ~13.2–13.4 V), so a house or starter voltage threshold cannot tell charging from resting reliably.
  - **Known limits:** if the Orion is switched off, in error, or not charging for another reason (e.g. house bank full and the Orion has stopped), engine time is not counted. The display shows "Engine: unknown" while Orion data is stale (> 60 s) and keeps the counters paused.
  - Checked against the real engine during the M5 test.
- F-VIC-9 **Engine hours** (from F-VIC-7):
  - Status bar: ENGINE badge with the current run time ("ENGINE 0:38").
  - Counters: this run, today, this trip, this season, and **total**. Total is saved in NVS once a minute while running. It has a user-set offset so it can match the engine's own hour meter.
  - **Service reminder:** configurable interval in engine hours (default 100 h, e.g. oil and impeller) and/or months. Shows "Service due in 16 h" on the Energy page, and a Low-priority alarm when due. "Service done" resets it (with confirmation) and logs the event.
  - **Sail vs motor:** distance and time per day/trip split into "under sail" and "under engine" (from STW/SOG integration while the engine is on/off).
  - Logged: every engine start/stop to `events.csv`, plus a daily summary line (`engine.csv`: date, runs, hours, NM under engine, NM under sail, Ah from alternator).
  - The motoring state is also written to the nav log, because leeway (§6.2) is near zero under engine with sails down.
  - Selectable Dash tile: "Engine" (run time / total hours).
- F-VIC-8 Starter battery: voltage from the BMV aux input, on the Energy page and in the logs. Alarm "Starter battery low" at < 12.2 V while the engine is not running (Medium priority, configurable).

---

## 10. Logging and graphs

### 10.1 In-memory history (PSRAM)

Each logged channel is stored as int16 (scaled) in three tiered ring buffers:

| Tier | Resolution | Span | Size for 48 channels |
|---|---|---|---|
| T1 | 1 s | 1 h | 3600 × 48 × 2 B ≈ 345 KB |
| T2 | **15 s** (min/avg/max) | 24 h | 5760 × 32 × 6 B ≈ 1.1 MB (2026-12-30, R7: 10 s used 1.66 MB and left too little PSRAM with all pages open; the 24-hour graph shows 6 min per point, the 6-hour graph 90 s) |
| T3 | **5 min** (min/avg/max) | 7 days | 2016 × 32 × 6 B ≈ 387 KB (decided 2026-11-16, T41: 1 min used 1.9 MB and ran PSRAM out; the 7-day graph shows 240 points either way, and the 1 s CSVs on SD keep full detail) |

Budget check (8 MB PSRAM): framebuffers 2 × 1.2 MB = 2.4 MB, LVGL heap/draw ~1 MB, AIS 300 × ~200 B = 60 KB, history ~3.9 MB → **≈ 7.4 MB. Tight**; the final channel count is set in M1 after measuring. Fallback: T3 is read from the SD card on demand instead of kept in RAM.

Graphs use T1 for ≤ 1 h, T2 for ≤ 24 h, T3 for ≤ 7 d, and show min/max as a shaded band.

### 10.2 SD card logs

- Directory per day `/log/2026-11-14/`, files: `nav.csv` (1 s), `wind.csv` (1 s), `energy.csv` (10 s), `ais.csv` (each target update, thinned to 1 per 10 s per MMSI), `events.csv` (alarms, GNSS state changes, manual fixes, settings changes).
- Columns start with `utc_iso, uptime_ms, pos_source`.
- Written in 10-s batches, `fsync` every 60 s → at most ~60 s lost on a power cut. FAT32 with files closed between batches to survive power loss.
- At 1 s for nav+wind ≈ 25 MB/day → a 16 GB card holds years. Oldest days deleted when free space < 10 %.
- Raw N2K capture (`/log/…/n2k.candump`) may be switched on for debugging/replay (~100 MB/day, default off).
- On startup, T2/T3 rings are refilled from the SD card for the last 24 h / 7 d so the graphs survive reboots.

### 10.3 Graph page

Choose 1–2 channels (overlay) and the time span. Pinch zoom / drag pan in time. Cursor readout on touch-and-hold.

---

## 11. User interface

> A **visual mockup of every screen** shall be produced and approved before any UI code is written, and again before any later UI change.

### 11.1 Layout (1024 × 600 landscape)

```
┌─────────────────────────────────────────────────────────────────────────┐
│ STATUS BAR 44 px: UTC/local time · pos badge GPS/GPS?/EP · alarms ·     │
│                   N2K ● BLE ● SD ● · brightness / theme                  │
├─────────────────────────────────────────────────────────────────────────┤
│                                                                         │
│ CONTENT 488 px                                                          │
│                                                                         │
├─────────────────────────────────────────────────────────────────────────┤
│ TAB BAR 68 px:  Dash · Nav · Wind · AIS · Energy · Graphs · Settings    │
└─────────────────────────────────────────────────────────────────────────┘
```
Alarm banners overlay the top of the content area (they never hide the tab bar).

### 11.2 Screens

1. **Dash** — 3×3 configurable tiles (default: SOG, STW, HDG, COG, TWS, AWA, Depth, Heel, Battery SOC/V). Long-press a tile to choose its quantity. Primary values ≥ 64 px font, readable from 2 m.
2. **Nav** — position (large), source badge, GNSS quality, **GNSS vs EP panel** (state, offset distance/bearing, EP uncertainty, current set/drift), mini plot of GNSS track vs EP track with uncertainty circle (last 30 min, auto-scaled), buttons *Start DR leg*, *Manual fix*, *Accept GNSS*.
3. **Wind** — wind dial (AWA/TWA), TWS/AWS/TWD/gust/Beaufort, shift indicator, 1-h TWS & TWD graph.
4. **AIS** — list ↔ plot toggle (§7), alarm summary, range selector, harbour-mode toggle.
5. **Energy** — battery summary + three Victron cards (§9), 24-h SOC/A mini graphs.
6. **Graphs** — free graph viewer (§10.3).
7. **Settings** — Boat (draft, transducer offset, deviation table, leeway K), Alarms, Sources, **NMEA 2000 bus** (device list, PGN monitor, raw recording — §11.5), Victron devices & keys, Display (theme, brightness, units, coordinate format, time zone), DR calibration, Logging, About/version.

### 11.3 Visual rules

- Themes: **Day** (dark grey background, white/cyan values — good for a dim cabin), **Dusk**, **Night** (black + red only, max. backlight 10 %). Switch from the status bar in one tap.
- Colour meaning is fixed: green = OK/trusted, amber = warning/suspect, red = alarm/rejected, grey = stale/no data. Colour is never the only cue (text badge too).
- Touch targets ≥ 64 × 64 px; no actions needing precision taps (the boat moves). Destructive actions (manual fix, accept GNSS, reset trip, delete logs) need a confirmation.
- Stale data → `---` (never a frozen number).
- Language: English in v1.0, strings centralised so Finnish/Swedish can be added.
- Remember the last page and theme across reboots.

### 11.5 NMEA 2000 diagnostics (Settings → NMEA 2000 bus)

For installation, fault-finding and checking what each instrument really sends.

- F-N2K-1 **Bus summary:** bus load %, frames/s, number of devices, TWAI RX error counter, bus-off events, frames dropped by this display, current mode (listen-only / address + own address).
- F-N2K-2 **Device list:** one row per source address. Columns: address; manufacturer + model (from 126996 Product Information and the 60928 NAME manufacturer code); software version; serial number (detail card); device class/function; the PGNs it sends; messages/s; status (online / silent > 10 s / gone > 60 s, with last-heard time). The display lists itself as "THIS". Tap a row → detail card with the full NAME fields, 126996 strings, LEN, and a per-PGN rate list.
- F-N2K-3 **Getting the device info:** devices send address claim and product info only at power-up or when asked.
  - In address mode, the display sends an ISO Request (59904) for 60928 and 126996 to the global address at startup and when "Request device info" is pressed, so the list is complete within a few seconds.
  - In listen-only mode, rows appear for every source address heard. Model names appear only for devices that power up after the display. Until then the row shows a guess from the PGNs it sends (e.g. "0x05 — sends 127257, 129025… (Orca Core 2?)").
- F-N2K-4 **Address change detection:** a device that changes source address (address claim conflict) is tracked by its NAME, not its address. The change is shown in the list and logged. Source selection (§3.4) also follows the NAME, so a renumbered Orca stays the selected heading source.
- F-N2K-5 **PGN monitor:** live table of received PGNs. Columns: PGN, name, source, rate (Hz), last decoded value in plain units. Filter by device or by PGN, pause/resume. Tap a row → decoded fields and the raw payload bytes (hex), including fast-packet reassembly status. Unknown PGNs (not decoded by this firmware) are listed too, raw only.
- F-N2K-6 **Record to SD:** start/stop a raw capture (`candump` text format with timestamps) for later replay (§13) or analysis with canboat on a PC. Shows file size and duration while recording; stops automatically at 500 MB.
- F-N2K-7 **Expected-device check:** the installed device list from §2.4 is stored as the "expected" set. A device that disappears while the display is running raises a Low-priority alarm ("GST 43 not heard for 60 s"). For the Orca Core 2 this is High priority, see §6.9.

### 11.4 Mockup

An interactive HTML mockup of the screens is published with this draft; it is the reference for layout and is updated before UI code changes.

---

## 12. Non-functional requirements

| ID | Requirement |
|---|---|
| NF-1 | Boot to a usable Dash in ≤ 5 s. |
| NF-2 | End-to-end latency N2K frame → displayed value ≤ 500 ms; wind needle refreshed ≥ 4 Hz. |
| NF-3 | No N2K frame loss at 100 % bus load (~1800 fps peak): TWAI RX queue ≥ 64, decode task never blocked by UI or SD. Dropped-frame counter visible in Settings → Diagnostics. |
| NF-4 | No visible display drift/tearing during BLE scanning, SD writes and NVS writes (bounce buffers, `CONFIG_LCD_RGB_ISR_IRAM_SAFE`, NVS writes batched ≤ 1 per minute). |
| NF-5 | Survives power loss at any moment without corrupting settings (NVS) or more than the current SD batch. |
| NF-6 | Task watchdog on all app tasks (nav, events, alarm tick, UI, N2K RX): a task hung for 10 s reboots the board (~0.5 s boot; approved by the owner 2026-11-16 as better than a frozen screen). The event log records the reset reason. |
| NF-7 | Runs 30+ days without a reboot (no heap growth; heap watermarks in Diagnostics). |
| NF-8 | Listen-only (phase 1) mode guarantees zero transmissions on the N2K bus. |
| NF-9 | Victron keys stored in NVS only (never logged, never shown in full after entry). |
| NF-10 | Power ≤ 3 W at full brightness. |

---

## 13. Test and verification

1. **Desktop simulation of the logic** (host build, Unity tests): N2K decoders against recorded frames and canboat reference values; true-wind math; CPA/TCPA against hand-calculated cases; DR integration; integrity state machine.
2. **Jamming scenario replays** (host + on-target via a "replay from SD" mode): (a) GNSS dropout 30 min, (b) sudden 20 NM jump (typical Baltic spoof, e.g. a position at an airport inland), (c) slow drag 2 kn off true track, (d) frozen position, (e) time jump, (f) two GNSS sources disagree. Pass = correct state, alarm, and EP error ≤ predicted r(t).
3. **Bench N2K test:** USB-CAN adapter + a PC simulator (e.g. canboat `n2kd`/replay or Actisense NMEA Reader) on a short backbone with terminators.
4. **AIS test:** replayed real AIS traffic from the Gulf of Finland, plus synthetic collision geometries (head-on, crossing, overtaking, SART).
5. **Victron:** decryption checked against Victron's published test vectors, then the real devices onboard.
6. **Onboard sea trial:** 1 day with GNSS logging; compare DR legs against GNSS; tune `a`, `b`, leeway K.
7. **Orca Core 2 heading independence:** with the boat steady at the dock, record heading, then block the Orca's GNSS reception (e.g. cover it with a metal pot or foil tray for 10 min — it must not touch the unit's magnetometer area; check the heading reading before and after covering, with nothing moved). Pass = heading keeps updating, stays within ±2° and the Orca does not flag heading invalid. Also log which heading reference (magnetic/true) and which PGNs it sends with and without GNSS. The result sets `heading_is_gnss_based` (F-HDG-4).

---

## 14. Milestones

| M | Content | Exit criteria |
|---|---|---|
| **M0** | Spec + **UI mockup approved**; schematic checked (expander chip, buzzer pin, CAN transceiver); Victron firmware verified | User approval |
| M1 | Board bring-up as plain ESP-IDF, starting from the proven settings in §2.5: display + touch + backlight PWM + SD + CAN listen-only; colour test pattern (pure red/green/blue + gradients, to verify the pin map); LVGL skeleton with tab bar; pixel-clock / drift test with BLE scanning; PSRAM budget measured | Correct colours, frames counted from the real bus, drift-free UI |
| M2 | N2K decoders + `boat_state` + address claim (phase 2) + **NMEA 2000 diagnostics view** (§11.5) + Dash/Nav/Wind pages (no DR yet) | All 8 instruments from §2.4 listed with model and SW version; values match the Garmin displays |
| M3 | DR/EP + current + GNSS integrity + Nav page + replay tests | All §13.2 scenarios pass |
| M4 | AIS table, CPA, list + plot, alarms, buzzer | §13.4 pass |
| M5 | Victron BLE + Energy page | Live values match VictronConnect |
| M6 | Logging (SD + PSRAM rings) + Graphs page | 24-h soak test, power-cut test |
| M7 | Settings complete, polish, sea trial | §13.6 |

Possible later additions (not v1.0): buzzer and DS3231 RTC (hardware already reserved), second independent heading sensor, second GNSS receiver (enables G9), anchor watch (position circle alarm), Wi-Fi web page with log download, Finnish UI, polar performance %, barometer storm alarm, NMEA 0183 output over RS485, sending EP onto N2K as a backup position source.

---

## 15. Decisions and open questions

### 15.1 Decided (2026-11-14)

| Topic | Decision |
|---|---|
| Instruments | As listed in §2.4. Orca Core 2 = GNSS + heading + heel/pitch. AIS 350 = receiver only. |
| IP22 | 1-output model. |
| Power | Own fused circuit from the electrical panel, isolated DC-DC (§2.2). Not powered from N2K. |
| Buzzer, RTC | Not in v1.0; planned later. Alarms visual only in v1.0. |
| Language | English. |
| Winter | Display is taken home over winter (board rated 0…65 °C). Mounting must allow removal without tools: a quick-release bracket, a plug-in power connector and an unpluggable N2K drop (M12). Settings and logs survive on NVS/SD; the clock is set again from AIS/GNSS on return. |

| Wind | gWind (Nexus) through the GND 10 → apparent wind on N2K. |
| BMV-712 aux | Starter battery voltage (F-VIC-8). |
| Orion XS | Charges the house bank from the alternator/start battery. Configured with an alternator voltage threshold, so "Orion charging" = engine running (F-VIC-7). |
| House bank | **LiFePO4.** Alarm defaults and graph scales use LiFePO4 voltages (§8). |
| Starter battery | **Lead-acid.** "Starter battery low" alarm at < 12.2 V with the engine off (F-VIC-8) is kept as the default. |
| Orca Core 2 | N2K output of heading, attitude and GNSS enabled in the Orca app. |

### 15.2 Still open

None from the owner. Items to verify on the hardware are listed in M0/M1 (§14) and test §13.7.

---

## 16. Firmware update and log download over Wi-Fi (planned, wave 5)

Decided 2026-11-17. The display will sit in a closed case (SD card and USB port not reachable), so updates and log access go over Wi-Fi. UI: mockup v0.5.

- F-OTA-1 Settings → About shows firmware version, build date, active slot, uptime and memory, and a "Firmware update…" button. It is refused while underway (SOG > 1 kn).
- F-OTA-2 The update runs in a separate **update mode** (restart). Only the minimal UI and Wi-Fi run; navigation, AIS, alarms, N2K, Victron BLE and logging are off, and the status bar says so. This keeps Wi-Fi away from normal operation (RAM and PSRAM bandwidth, display stability).
- F-OTA-3 The display creates its **own Wi-Fi network** `NavDisplay-XXXX` with a **random WPA2 password shown on the screen**, new every time. Only someone at the display can connect. No marina network or hotspot is needed.
- F-OTA-4 A web page at `http://192.168.4.1` uploads a `nav_display.bin`. **No signing** (owner decision). The file is checked before anything is written: ESP image header, chip, project name, size. It is written to the inactive slot, then the display restarts.
- F-OTA-5 **Rollback:** two app slots; the new firmware must run healthy for 60 s (display, nav loop, N2K task, no watchdog) before it is marked valid, otherwise the previous firmware boots again. A power loss during the upload leaves the old firmware running.
- F-OTA-6 Settings, Victron keys and engine hours (NVS) are kept across updates.
- F-OTA-7 "Cancel" on the display and a 10-minute inactivity timeout return to normal operation.
- F-OTA-8 The same web page lists the SD-card logs per day (files, sizes, free space) and downloads a day as .zip or single files, streamed.
- F-OTA-9 The partition table changes once (two ~6 MB slots); that needs one USB flash, done before the display goes into its case.

---

## 17. Weather forecast from FMI (planned, wave 6)

Decided 2026-11-18. The boat has a 5G router; the display fetches forecasts over it. UI: mockup v0.6.

- F-WX-1 Source: **FMI open data** (Finnish Meteorological Institute), CC BY 4.0: HARMONIE (MEPS) point forecast for the current position (the model reaches about 66 h from its run, so about 2.5 days at fetch time), the WAM wave forecast, FMI sea and gale warnings (CAP), and the latest **observations of FMI weather stations within a radius** (default 25 NM; wind, gust, direction, air temperature, pressure). Exact queries: `components/weather/README.md`. The position used is BEST (EP while GNSS is rejected).
- F-WX-1a Sea warnings are matched to FMI's sea areas (polygons inside each warning). If the position is inside no sea area (inner bays, harbours), the warnings of the **nearest sea area within 15 km** are used and marked "nearest area"; beyond 15 km the page says "no FMI sea warning for this position". (Checked 2026-11-20: Tammisaari harbour is 5.7 km outside B5W.) Known limitation, accepted by the owner 2026-11-20: FMI sends an area's polygon only with a warning for that area, so "nearest area" means the nearest area *with a warning in force*; the warning line always names the area and the distance so the skipper can judge it (no built-in sea-area table).
- F-WX-2 Wi-Fi station mode only for a short fetch: connect, download, disconnect. Interval set in Settings (default **30 min**, owner decision 2026-11-20), plus a fetch at start-up and on "Update now". Internal RAM must never drop below the BLE guard (48 KB); Victron data keeps arriving during a fetch (measured 2026-11-20: lowest 55 KB with BLE running).
- F-WX-3 Each download is **streamed to the SD card** (`/sdcard/weather/YYYY-MM-DD/`) and parsed from the file in small chunks; the XML is never held whole in RAM. An incomplete download never replaces the last good one.
- F-WX-4 The last forecast and warnings survive restarts and coverage gaps and are shown with their age. Forecasts and warnings are kept for N days (default 30) and are included in the log download (§16, F-OTA-8).
- F-WX-5 Weather tab (8th tab), mockup v0.7: FMI warning line (with "nearest area" when F-WX-1a applies); wind forecast with gust band and the measured TWS of the past hours, plus "measured vs forecast" difference; direction arrows; tiles for now, +3, +6 and +12 h; pressure with trend and rain; waves on one line; **station list** within the radius, nearest first (name, distance and bearing, wind direction arrow, wind and gust, observation time and age; "+N more · tap for all"); 24/48 h view; hours beyond the model horizon shown as "beyond forecast"; "Update now"; source and attribution as FMI requires ("Source: FMI open data, CC BY 4.0 · guidance only").
- F-WX-6 Settings → Wi-Fi & weather (mockup v0.7): router network and password in one row (password never shown again), weather on/off, fetch interval (default 30 min), forecast range (default and maximum "~2.5 days"), observation station radius (default 25 NM), history days (default 30), last-fetch status with "Update now".
- F-WX-7 No internet time (NTP) is used (owner decision 2026-11-18); the clock stays GNSS / AIS base-station based (§6.8).
- F-WX-8 Forecasts are guidance only; the page says so. Without an SD card the Weather page shows "SD card needed".

## 18. RuuviTags: temperature, humidity and air pressure (wave 7, approved 2026-12-30)

Bluetooth sensors placed around the boat. UI: mockup v0.12.

- F-RUU-1 **Reception:** RuuviTags broadcast openly (manufacturer ID `0x0499`, no key, no pairing). They are received by the passive BLE scan that already runs for Victron (30 % duty), so there is no extra radio time. Data format 5 (RAWv2, current firmware). A tag sends about every 1.3 s; expected to be heard about every 4 s. Not included: old tag firmware (format 3; the owner's tags are up to date), Ruuvi Air (formats 6/E1), pairing, reading the tag's own stored history.
- F-RUU-2 **Up to 8 tags**, each with a name. Settings → RuuviTags lists the added tags and those found nearby; "+ Add tag" in the On board view opens the same list. Adding: tap Add, choose a place from a list (or type another name), optionally choose its use, done; no key, no pairing, no restart. Tags of other boats can appear in the nearby list (strongest first, 5 rows) and are ignored unless added. Removing a tag keeps its rows in climate.csv. A tag whose movement counter just changed is marked "moved just now" (shake it to find it). The owner starts with three: Cabin, Outside, Fridge.
- F-RUU-3 **Uses:** one tag can be "Outside air", one "Cabin", one the barometer (any tag, also one of the other two). Outside air and barometer feed the existing air temperature and pressure values, so Dash, Graphs and nav.csv get them. The barometer has a correction in hPa. **Dash:** Pressure (hPa, with the 3-h change), Outside temp and Cabin temp (with humidity) can be chosen for any tile; the default tiles do not change. Their small graph covers 24 h, not 60 s, because these values change slowly.
- F-RUU-4 **Weather → On board:** barometer with 3-h trend and graph (24 h with FMI's forecast pressure, or 7 d); one card per tag with temperature, humidity, lowest/highest and dew point. Tap a card for its graph. Up to 3 tags: one row of large cards; 4 to 6: two rows; more: scroll. Weather → Forecast also shows the measured pressure.
- F-RUU-5 **History and log:** own 5-min history for 7 days (8 tags x 3 values = about 97 KB PSRAM; the general history rings would cost about 50 KB per value and do not fit). `climate.csv` on the SD card, one row per 5 min; reloaded after a restart; included in the log download.
- F-RUU-6 **Alarms:** per tag low temperature, high temperature (10 min) and high humidity (60 min), all off until switched on; barometer falling (default on, 4 hPa in 3 h, medium). Tag silent for 15 min or battery low: low priority. Limits have hysteresis so an alarm does not chatter.
- F-RUU-7 A value older than 3 min is shown as "---" with the time the tag was last heard.
- F-RUU-8 Internal RAM: the weather fetch still needs its margin (section 17), so tag tables and history live in PSRAM. Target: less than 2 KB more internal RAM.

To check with the owner's tags: reception from the fridge and outside; the battery-low limit (coin cells drop in the cold).
