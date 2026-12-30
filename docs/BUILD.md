# Build, flash and test

This guide is for building the firmware from source on Windows. Read [INSTALL.md](INSTALL.md) for the boat installation.

## 1. Prerequisites

| Item | Where | Notes |
|---|---|---|
| ESP-IDF v5.5.4 | `C:\esp\v5.5.4\esp-idf` | The only IDF version for this project. |
| Espressif PowerShell profile | `C:\Espressif\tools\Microsoft.v5.5.4.PowerShell_profile.ps1` | `tools\build.ps1` loads it. It sets `IDF_PATH` and `PATH`. |
| xtensa toolchain (esp32s3) | `C:\Espressif\tools\tools\xtensa-esp-elf\esp-14.2.0_...` | `build.ps1` adds it to `PATH` if it is missing. The profile only puts the RISC-V toolchain on `PATH`. |
| Windows PowerShell 5.1 | `powershell.exe` | Run the scripts from here. |
| gcc (scoop) | `%USERPROFILE%\scoop\apps\gcc\current\bin` | Needed only for host tests. Install with `scoop install gcc`. |
| Python 3 (scoop) | `%USERPROFILE%\scoop\apps\python313\current\python.exe` | Needed only for scenario generation. |

CMake 3.30.2 and Ninja 1.12.1 come from `C:\Espressif\tools`. The host test script adds them to `PATH` itself.

> **Warning: do not use ESP-IDF v6.0.** The install at `C:\esp\v6.0` is broken for these projects. If a build log shows `C:/esp/v6.0/...`, the wrong environment is active. Close the shell and open a new one with the v5.5.4 profile.
>
> `tools\build.ps1` refuses to run unless `IDF_PATH` contains `5.5`. The check is only a safety net. Read the paths in the build log too.

### xtensa toolchain

The first build for the S3 needs the xtensa toolchain. `build.ps1` looks for it in `C:\Espressif\tools\tools\xtensa-esp-elf\esp-14*`. If it is missing, the script stops with this message:

```
xtensa-esp-elf 14.2 missing: run idf_tools.py install --targets esp32s3
```

To install it, open a PowerShell window with the v5.5.4 profile loaded and run:

```powershell
python C:\esp\v5.5.4\esp-idf\tools\idf_tools.py install --targets esp32s3
```

## 2. Build

Run these from the project folder in Windows PowerShell 5.1.

| Command | What it does |
|---|---|
| `.\tools\build.ps1` | Build into `build\`. |
| `.\tools\build.ps1 -Clean` | Delete `build\` and `sdkconfig`, then build. |
| `.\tools\build.ps1 -Flash -Port COM5` | Build, flash and open the monitor on `COM5`. |

The build output is `build\nav_display.bin`. The script sets the target to `esp32s3` the first time it runs.

### Editing sdkconfig.defaults

`sdkconfig` overrides `sdkconfig.defaults`. After you change `sdkconfig.defaults` or a Kconfig default, the change does not reach the build while the old `sdkconfig` exists. Run:

```powershell
.\tools\build.ps1 -Clean
```

The script also prints a reminder about this every time it runs.

## 3. Flash and monitor

### Use the CH343 UART port

Flash and monitor through the **CH343 UART port**, not the native USB port. The reasons:

- GPIO19 and GPIO20 are the CAN pins. The firmware selects CAN mode at start-up, and GPIO19 and GPIO20 then leave native USB.
- The console is UART0 at 115200 baud (`sdkconfig.defaults`).
- After CAN mode is selected, the native USB port may not come back until the board is power-cycled.

To find the port:

1. Plug a USB-C cable into the board's USB-C port that Windows lists as a CH343 (USB-SERIAL) device. Do not use the native USB connection for flashing or the console.
2. Open Device Manager, then **Ports (COM & LPT)**.
3. Note the `COMx` number of the CH343 entry.

### Flash

```powershell
.\tools\build.ps1 -Flash -Port COM5
```

The script runs `idf.py -B build -p COM5 build flash monitor`. `-Flash` needs `-Port`. Without it the script stops with `-Flash needs -Port COMx`.

To leave the monitor, press **Ctrl+]**.

### 3a. Partition layout, versioning and rollback (wave 5)

`partitions.csv` (16 MB flash, no factory app):

| Name | Offset | Size | Use |
|---|---|---|---|
| bootloader | 0x0 | | |
| partition table | 0x8000 | | |
| `nvs` | 0x9000 | 0x6000 (24 KB) | Settings, Victron keys, engine hours. **Unchanged from the single-app layout**, so a USB flash keeps them. |
| `otadata` | 0xF000 | 0x2000 | Selects the boot slot and holds the image state for rollback |
| `phy_init` | 0x11000 | 0x1000 | |
| `coredump` | 0x20000 | 64 KB | |
| `ota_0` | 0x30000 | 6 MB | App slot 0 |
| `ota_1` | 0x630000 | 6 MB | App slot 1 |
| `storage` | 0xC30000 | 0x3D0000 (3.8 MB) | Spare FAT partition, unused |

The app is about 2.0 MB (with Wi-Fi), so each slot has a lot of headroom. The replay build (`tools\serial_replay`) shares this table.

**Rollback.** `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`. A newly written slot boots once as "pending verify". `main/app_ota.c` marks it valid after 60 s of healthy running (UI task alive, N2K task alive, nav loop ran at least 55 times). If it is not healthy by 90 s it calls `esp_ota_mark_app_invalid_rollback_and_reboot()`. A crash, panic or watchdog reset before it is marked valid makes the bootloader boot the previous slot. An image flashed over USB (`idf.py flash`) is not pending verify.

**Version.** The app version (About page, `esp_app_desc_t.version`) is `PROJECT_VER`. If `version.txt` exists in the project root its first line is used (set it for a release, e.g. `0.5.0`, and commit it). Without that file ESP-IDF uses `git describe --always --tags --dirty`. A new `version.txt` is picked up automatically once it exists (run `idf.py reconfigure` the first time you create it). A release is: edit `version.txt`, commit, tag `vX.Y.Z`, build, keep `build\nav_display.bin`.

**Changing the partition table** needs a USB flash (never over Wi-Fi) and `tools\build.ps1 -Clean`.

### 3b. Testing rollback without Wi-Fi (otatool)

Run in PowerShell with the v5.5.4 profile loaded. `nav_display.bin` is the normal build; the test image is built into its own folder with `sdkconfig.otacrash` (aborts 5 s after boot):

```powershell
$o = "python $env:IDF_PATH\components\app_update\otatool.py --port COM8 --partition-table-file build\partition_table\partition-table.bin --partition-table-offset 0x8000"
idf.py -B build-otatest -D SDKCONFIG=build-otatest/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.otacrash" build
Invoke-Expression "$o write_ota_partition --name ota_1 --input build-otatest\nav_display.bin"
Invoke-Expression "$o switch_ota_partition --name ota_1"
Invoke-Expression "$o read_otadata"      # shows which slot boots
```

`switch_ota_partition` writes the otadata state "undefined", which the bootloader treats like a USB-flashed image (no rollback). A real OTA writes "new". So after the switch run `python tools\ota\set_pending.py COM8`; it sets "new" and does not reset the board. Then reset the board once (`esptool --port COM8 --after hard_reset chip_id`, or a serial monitor's reset) and read the console. **Do not reset the board a second time while the image is pending**: that counts as a failed boot and rolls back.

- Crash image: `OTA: new firmware ... pending verify`, 5 s later `TEST BUILD: aborting on purpose`, then the bootloader boots the other slot (`Loaded app from partition at offset 0x30000`).
- Good image (write `build\nav_display.bin` the same way): about 60 s after boot `OTA: marked valid after 60 s (ui, n2k ok, nav loop 60 ticks)`; later reboots stay on that slot with no pending message.

otatool writes at 115200 baud and takes about 80 s per 1.4 MB image. If COM8 is busy (a serial monitor is open) the call fails with "Access is denied"; close the monitor and run it again.

Dump NVS (to prove settings survive a re-flash): `python $env:IDF_PATH\components\partition_table\parttool.py --port COM8 read_partition --partition-name nvs --output nvs.bin`.

### 3c. The file to upload over Wi-Fi (firmware update)

The file the update page takes is the plain app image of a normal build:

```powershell
.\tools\build.ps1                 # writes build\nav_display.bin (about 2.0 MB)
```

Checklist for a release:

1. Set the version: first line of `version.txt` (for example `0.6.0`), commit, tag `vX.Y.Z`. The version is shown on the About page, the update screen and the web page.
2. `.\tools\build.ps1` (or `-Clean` after changing `sdkconfig.defaults`). The build must be warning-free.
3. Keep `build\nav_display.bin` under a name that carries the version, for example `nav_display-0.6.0.bin`. The page does not care about the file name. It checks the **content**: the ESP image magic, chip id ESP32-S3, the project name `nav_display` in the app description, and that the file fits a 6 MB slot.
4. Do **not** upload `bootloader.bin`, `partition-table.bin` or `ota_data_initial.bin`: they are rejected, and the partition table can only change over USB (section 3a).
5. Do not upload the replay build (`build-replay`) or the test build (`build-updtest`) to the boat. They are valid images; the page cannot tell them apart.

How update mode works, for developers (code in `main/app_update.c`, `main/ui/ui_update.c`, pure parts in `components/fwupdate`):

- Settings, About, **Firmware update...** saves settings, engine counters and logs, writes a flag to RTC memory (`RTC_NOINIT`, valid only after a software reset) and restarts. `app_main()` reads and clears the flag first. In update mode only the board, settings, the SD card, a minimal LVGL screen, the Wi-Fi SoftAP and the web server run.
- Wi-Fi access point `NavDisplay-XXXX` (last two bytes of the AP MAC), WPA2, channel 6, 2 clients, 192.168.4.1. The 8-character password is drawn from `esp_random()` and shown on the display only (it is never logged).
- `POST /api/firmware` streams the body in 8 KB chunks into the inactive slot (`esp_ota_begin` with sequential erase, `esp_ota_write`, `esp_ota_end`, `esp_ota_set_boot_partition`). The first 288 bytes are checked before anything is written. A failed upload erases the first sector of the target slot and leaves otadata alone, so the running firmware keeps booting.
- Memory in update mode: about 157 KB internal RAM free at the start, about 65 KB after Wi-Fi and the server are up, about 44 KB during an upload. Wi-Fi and LwIP buffers prefer PSRAM (`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`). Linking the Wi-Fi stack costs the **normal** firmware about 13 KB of internal RAM and 0.5 MB of PSRAM (code and rodata run from PSRAM).
- `idf.py size` reports the app at about 2.0 MB. Each slot is 6 MB.

**Extension point for the log download (O4):** define `app_update_register_handlers(httpd_handle_t)` in your own source file (the empty weak default in `app_update.c` is then replaced) and register the log URIs there. The server has room for 24 URI handlers and matches wildcards. Call `app_update_activity()` while streaming so the 10-minute idle timer does not fire. The page has an empty `logs-card` in `main/web/maintenance.html` for O4.

### 3d. Testing update mode without Wi-Fi

`sdkconfig.updtest` builds a test image with a serial console command and a self-test that talks to the web server over 127.0.0.1 (so no radio and no change to the PC's Wi-Fi). It also shortens the idle time-out to 40 s. Never flash it to the boat.

```powershell
idf.py -B build-updtest -D SDKCONFIG=build-updtest/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.updtest" build
python -m esptool --chip esp32s3 -p COM8 write_flash <slot offset> build-updtest\nav_display.bin   # 0x30000 = ota_0, 0x630000 = ota_1: the slot that is running
```

On the console (UART0, 115200 baud) type one of these lines and Enter:

| Command | What it does |
|---|---|
| `update 1` | Restarts into update mode. Checks `GET /`, `/api/status`, the redirect, then uploads: wrong project, wrong chip, a text file, a 100-byte file, a half image, a 7 MB file. Every upload must be rejected (HTTP 400) and the boot slot must stay the same. Then `POST /api/cancel` returns to normal mode. |
| `update 2` | Restarts into update mode and uploads the running image into the other slot. After the restart the board runs from the other slot as "pending verify", and 60 s later `OTA: marked valid`. |
| `update 3` | 150 s of repeated flash-writing uploads. The monitor prints `display drift counter: 0 shifted frames` every 30 s. |
| `update 4` | Does nothing: shows the idle time-out going back to normal mode after 40 s. |
| `update 5` | Restarts into update mode and runs the log-download self-test (O4, `app_update_logs_selftest`): writes a test day (`nav.csv` 20000 B, `wind.csv`, an empty `engine.csv`), reads it back over 127.0.0.1 (listing JSON, single files with CRC, the day's ZIP: size and end record) and checks the newest real day on the card against the card's file sizes. Also tries the rejects (`../`, unknown file, unknown day -> 400/404). The line `O4 SELF-TEST: N of N checks PASS` ends it; the test day is deleted. Weather files (`/sdcard/weather/<day>/`) appear in the same listing as `wx-<name>` and in the ZIP as `weather/<name>`. |

The log lines to look for are `PASS ...` / `FAIL ...` from `upd_test`. The access point and the screen are real in these tests; only the client is on the board itself.

### 3e. Testing the Wi-Fi client (weather, wave 6 W3)

`sdkconfig.wifitest` builds an image with a UART0 console for the router Wi-Fi client. Never flash it to the boat. It cannot be combined with `sdkconfig.updtest` (both read UART0).

```powershell
idf.py -B build-wifitest -D SDKCONFIG=build-wifitest/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.wifitest" build
idf.py -B build-wifitest -D SDKCONFIG=build-wifitest/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.wifitest" -p COM8 flash
```

Enter the router network without touching the code (pick one; the credentials are never printed, logged or committed):

1. **config.json on the SD card** (normal image too): add `"wifi": { "ssid": "<router>", "password": "<password>" }` next to the `victron` entry (see `components/settings/README.md`), boot once, then delete the `wifi` entry. `config.json` is in `.gitignore`.
2. **Console** (test image, UART0 115200): `wifi set "<ssid>" "<password>"` (quote names with spaces; use `""` for an open network). Use a terminal with local echo off. `wifi clear` forgets it.

Console commands: `wifi status` (router "set" / "not set", counters), `wifi test` (fetches the FMI WFS capabilities page, `https://opendata.fmi.fi/wfs?service=WFS&version=2.0.0&request=getCapabilities`), `wifi test <https-url>`. Each fetch logs one `netsta: fetch ...` line: status, bytes, time, RSSI and the internal RAM (start, lowest during, minimum ever, end). The minimum ever must stay at or above 49152 B (48 KB). Watch the Victron values on the display while it runs; they must keep updating.

### 3f. Testing the weather service (wave 6, W4)

Host tests: `.\tools\test.ps1 weather` (parser incl. station observations and nearest-area distances, and `wx_plan`: URLs, windows, bbox, file names, retention, meta, warning selection). The fixtures are in `components/weather/test/host/fixtures/` (list in `components/weather/README.md` section 8); to record new observation fixtures use `curl -A "nav-display-dev/0.6"` with the request of README section 1d. On the board use the wifitest image (3e): store the router, then on the console (UART0): `wx status` (state, ages, warnings, last fetch stats) and `wx now` (one fetch; needs `wx_en` on, SD, GNSS time and position, which `wifi set` turns on except GNSS). Files appear under `/sdcard/weather/<UTC day>/`; reboot and `wx status` must show the restored forecast with its age. A normal fetch logs one `weather: <part>: <bytes> B ok in <ms> ms` line per request and `weather: fetch OK: 10 of 10 requests ok ...` with the number of stations and shown warnings.

Without GNSS (on the desk): the wifitest image has `wx pos <lat> <lon> <unix-utc>` (e.g. `wx pos 59.973 23.437 1795130000`; use the PC's current Unix time) which makes the weather service use that position and a UTC clock that runs on from the given second; `wx pos off` returns to GNSS. Send an empty line first after opening the port, then `wx now`, then `wx status` (lists the stations with distance, bearing and values, and the warnings with the nearest-area distance). Internal RAM minimum must stay at or above 49152 B.

### 3g. Weather board test without GNSS (wave 6, W7)

Which image for what (internal RAM after boot is what decides: a fetch needs 72 KB at the start and takes about 22-30 KB, floor 48 KB):

| Image | Internal free after boot | Use |
|---|---|---|
| normal (`build`) | about 97 KB | the real thing; no test code at all (`TEST: offline`, `weather test position` are not in the binary: check with `findstr` / `grep -c` on `build
av_display.bin`) |
| `sdkconfig.wxdesk` (`build-wxdesk`) | about 97 KB | **repeated fetches**: fixed test position (60.10 N 24.98 E, Helsinki, sea south of Suomenlinna) and UTC from `CONFIG_ND_WX_DESK_UTC`, interval 10 min stored at start-up, one "Update now" after 55 min. No console, so it keeps the normal heap. Log with `serlog`-style script on UART0 |
| `sdkconfig.wifitest` | about 82 KB | console: `wx pos <lat> <lon> <unix>`, `wx now`, `wx status`, `wx int <min>`, `wx offline 0/1`. Enough for one fetch after boot, **not** for a series (the second fetch is refused: `low RAM`, internal free 73.3 KB < 72 KB after the first fetch's one-time netif/event-loop allocation) |
| `sdkconfig.replay` | about 68 KB | screen dumps and replay; `PERF WXPOS/WXNOW/WXOFFLINE/WXVIEW/THEME/SEC/PAGE/SHOT`. A real fetch is refused here (low RAM), `PERF WXOFFLINE 1` + `PERF WXNOW` shows the offline page |

`wx pos` / `PERF WXPOS` / the wxdesk start-up also feed the app's UTC clock (`app_utc_now`) and the BEST position, so the whole UI sees them.

Desk series (W7, 2026-11-20):

```powershell
# set CONFIG_ND_WX_DESK_UTC to the current Unix time (a line in a scratch file, listed last in SDKCONFIG_DEFAULTS), delete build-wxdesk\sdkconfig if it exists
idf.py -B build-wxdesk -D SDKCONFIG=build-wxdesk/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.wxdesk;<scratch>/wxdesk_utc.cfg" -p COM8 flash
python <scratch>\serlog.py COM8 4400 desk.log        # resets the board, logs 73 min (flush every write)
```

Evaluate with `grep "netsta: fetch ok\|weather: fetch"`: bytes, ms, connect ms, RSSI, `lowest during` / `min ever` (must stay at or above 49152), `end` (back to the start value: no leak) and `free now: internal .., PSRAM ..` per fetch. After the series restore the interval: wifitest `wx int 30` (the stored interval is in NVS and survives re-flashing).

Screen dumps (replay image): `python tools\serial_replay\shot.py COM8 <dir> "q:PERF WXPOS 60.10 24.98 <unix>" "q:PERF PAGE 6" "q:PERF WXVIEW 48" "shot:weather_day_48h"` (steps `q:` are quick, `cmd:` waits 0.8 s). The replay image raises `N2K bus silent` about 5 s after boot and the banner covers the top of the page: take the picture within about 5 s (`SHOT_BOOT_WAIT=2.9`), or straight after a replay run with `SHOT_NORESET=1`. `PERF WXVIEW <24|48> [OV]` (range, station list), `PERF THEME <0 Day|1 Dusk|2 Night>`, `PERF SEC 6` (Settings, Wi-Fi & weather). RuuviTags: `PERF RUUDEMO 1` (demo tags; `2` = one goes silent), `PERF RUUVIEW BOARD|TAG|LIST|ADD|EDIT [slot] [7D]`. The data on the screens comes from the SD card (restore at boot), so run a desk series first. About 4 s after boot the replay image runs the status-bar redraw benchmark (`PERF: panel refresh ...`), which writes `00:00`..`00:39 UTC` into the UTC label for about a second; a picture taken then shows e.g. `00:38 UTC  17:57 EET`. Take screen dumps later or ignore it; the normal image no longer runs the benchmark. **The Settings picture shows the router name: blank that area of the PNG before it leaves the PC.**

Update-mode checks with the weather files on the card: `update 2` (full upload of the running image over 127.0.0.1) and `update 5` (log download self-test; since W7 it also fetches one weather file and the ZIP of the newest weather day and compares sizes with the card).

### 3h. Live simulation on the desk display: Helsinki sail with real weather

`tools\serial_replay\run_helsinki.ps1` makes the board sail a closed 23 NM loop in the open Gulf of Finland south of Helsinki (SW wind 12 kn with gusts, depth 21-55 m, GNSS trusted, ferries Helsinki-Tallinn on the AIS page) at real time, with the clock at the actual UTC and with the weather service fetching real FMI data for the simulated position. One pass takes 4.35 h and ends where it began (same heading), so the passes join without a jump; the AIS targets restart with every pass.

```powershell
.\tools\serial_replay\run_helsinki.ps1              # build + flash the replaywx image to COM8, then stream 3 passes (13 h)
.\tools\serial_replay\run_helsinki.ps1 -NoFlash -Loop 6 -Log C:\temp\sim.log
# stop: Ctrl+C (the board returns to the text console after 5 s; the N2K data goes stale); from another window: .\tools\serial_replay\stop_helsinki.ps1
# back to the normal firmware: .\tools\build.ps1 -Flash -Port COM8
```

* **Image** `sdkconfig.replaywx` (`build-replaywx\`, layered on `sdkconfig.defaults` only; `build.ps1 -Wx [-Flash]`): `CONFIG_ND_REPLAY=y`, but no PERF instrumentation (`ND_PERF` off: no run-time stats, trace facility, perf task) and the UART ISR not in IRAM (with it the UART driver puts its ring buffer and event queue into internal RAM, about 13 KB; at real time the stream is 2 KB/s, so the 128-byte FIFO survives a flash-write stall). Internal free after boot 85.4 KB and about 90 KB at idle (the `sdkconfig.replay` image: 72.5 KB at the same point; the normal image about 97 KB), so the fetch start guard (72 KB) and floor (48 KB) in `components/netsta` are met without touching them. `CONFIG_ND_SIM_WX_SETUP=y` switches the weather service on and stores a 30 min interval at start-up; the router credentials stay as they are in NVS and are never printed. Without PERF this image has no `PERF ...` commands, so no screen dumps from it (see the last point).
* **Time = now**: `stream.py --time-now` (`run.ps1 -TimeNow`) rebases every absolute time in the frames when the stream starts, so scenario t=0 is the current UTC: system time 126992, GNSS position 129029, AIS base-station report 129793, log distance 128275, the date in 127258 and the AIS "UTC second" of 129038/129039 (`tools\serial_replay\timerebase.py`; CAN frames carry no checksum, fast-packet messages are reassembled, patched and split again). The clock starts about 3 s ahead of the first frame and needs `-Speed 1` (refused otherwise). With `-Loop` each pass continues the time of the one before. The weather service takes UTC and BEST position from the replayed GNSS data like on the boat (first fetch about 30 s after boot, then every 30 min).
* **Scenario** `helsinki_sail` is not part of the default `gen_scenarios.py` run (72 MB; `check.ps1` and `tools\replay\run_all.ps1` skip it). Generate it with `python tools\scenarios\gen_scenarios.py --only helsinki_sail` (`run_helsinki.ps1` does it when the file is missing). Route: reach east along 59.95 N, run north to 60.01 N, tack back west (277/177 deg), at least 5 NM from Harmaja and Suomenlinna.
* The board has no boat draft in NVS, so the banner "Set boat draft for the shallow alarm" is shown over the top of the pages (normal behaviour, not touched by the simulation). The fetch needs the router saved in the board to be in reach of the display (2.4 GHz); if it is off, the log says `router not reached` and the service retries (60 s, 300 s, ...).
* Screen dumps of the simulation need the PERF image: flash `sdkconfig.replay` (`.\tools\serial_replay\build.ps1 -Flash`), run `run.ps1 helsinki_sail -TimeNow -Duration 120`, and straight afterwards `$env:SHOT_NORESET=1; python tools\serial_replay\shot.py COM8 <dir> "q:PERF PAGE 6" "shot:weather"`. The Weather page shows the data restored from the SD card, so let the replaywx image make one fetch first.

## 4. Host tests

The host tests run the pure C logic on the PC. They do not need the board.

```powershell
.\tools\test.ps1          # all tests
.\tools\test.ps1 n2k      # only tests whose name matches "n2k"
```

The first run configures CMake in `test\host\build`. A passing run ends with `All host tests passed.` Filter names match components such as `n2k`, `alarm`, `engine`, `monitor`, `logger` and `ais`.

## 5. Scenario generation

The scenario generator writes NMEA 2000 candump logs and a truth file for each jamming scenario and for the AIS geometries. The tests and the replay suite use them. The output goes to `tools\scenarios\out\`, and that folder is not committed (about 130 MB).

Run these from the project folder:

```powershell
$py = "$env:USERPROFILE\scoop\apps\python313\current\python.exe"
& $py tools\scenarios\gen_scenarios.py                          # all scenarios
& $py tools\scenarios\gen_scenarios.py --only gnss_frozen       # one scenario
& $py tools\scenarios\gen_scenarios.py --normal-duration 7200   # 2 h normal sail (about 34 MB)
powershell -File tools\scenarios\check.ps1                      # decode and check all of out\
```

The output is deterministic. It uses fixed seeds and starts at 2026-07-18 10:00:00 UTC.

`check.ps1` compiles a decode checker with gcc against the project's N2K codec. It decodes every `*.candump` in `out\`, compares the values with each `*.truth.json`, and prints PASS or FAIL per scenario. A file over 20 MB fails.

## 6. Troubleshooting

| Symptom | Cause | Fix |
|---|---|---|
| Flash fails with a port error (busy or access denied) | A serial monitor has the COM port open. This includes an `idf.py monitor` from an earlier run, a VS Code serial monitor or another terminal. | Press Ctrl+] in the old monitor, or close that window. Then run the command again. If the COM number changed, check Device Manager. |
| The build fails with set-target errors, or `build\` exists but has no `CMakeCache.txt` or `build\config\sdkconfig.h` | `build\` was half deleted (for example, by an interrupted delete or a file lock). Only the `log\` folder may be left. | Run `.\tools\build.ps1 -Clean`. It deletes `build\` and `sdkconfig`, then builds. |
| `Wrong ESP-IDF active` | `IDF_PATH` does not contain 5.5. The shell has the v6.0 profile or no profile. | Open a new PowerShell window and run the build again. The script loads the v5.5.4 profile itself. |
| `xtensa-esp-elf 14.2 missing` | The S3 toolchain is not installed. | Run the `idf_tools.py install --targets esp32s3` command from section 1. |
| `build.ps1` fails or does nothing from Git Bash | The build only works from PowerShell. The script loads the Espressif PowerShell profile, which Git Bash does not run. | Use Windows PowerShell 5.1 (`powershell.exe`). Do not run `build.ps1` from Git Bash. |
| A change to `sdkconfig.defaults` has no effect | The old `sdkconfig` is still there. | Run `.\tools\build.ps1 -Clean`. |
| `build-int\` exists in the project | A leftover build folder from an earlier build. `build.ps1` does not use it. | Ignore it, or delete it when you are sure you do not need it. |
| Host tests fail with `'gcc' not found` | scoop gcc is not installed or not in `%USERPROFILE%\scoop\apps\gcc\current\bin`. | Install it with `scoop install gcc`. |
