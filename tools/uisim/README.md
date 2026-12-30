# uisim: the UI on the PC

Compiles the real UI (`main/ui`, fonts, theme) with the real LVGL (`managed_components/lvgl__lvgl`) and the real
logic components for Windows, and writes 1024x600 PNG files. No board, no window.

## Run

Needs what the host tests need (gcc from scoop, cmake, ninja), plus `sdkconfig` and `managed_components/`
(one firmware build creates both). `run.ps1` builds incrementally, then runs; files go to the current directory.

```powershell
$sim = 'tools/uisim/run.ps1'
powershell -ExecutionPolicy Bypass -File $sim                         # Dash, day: check + dash.png
powershell -ExecutionPolicy Bypass -File $sim --page weather --theme night tapt "48 h" shot w48.png
powershell -ExecutionPolicy Bypass -File $sim --section "Wi-Fi & weather" check shot wifi.png
powershell -ExecutionPolicy Bypass -File $sim --page dash tapt Weather shot a.png tapt "24 h" wait 2000 shot b.png
powershell -ExecutionPolicy Bypass -File $sim --page dash long 180,130 shot picker.png dump picker.txt
powershell -ExecutionPolicy Bypass -File $sim --page settings drag 600,500:600,100 shot scrolled.png
```

`build\uisim.exe` can also be called directly once built.

| Option | |
|---|---|
| `--page` | `dash nav wind ais energy graphs weather settings` |
| `--section "NAME"` | settings section, as written in the list |
| `--theme` | `day dusk night` |
| `--utc SECONDS` | start time (default 2027-06-08 09:00 UTC); local time is always EET/EEST |
| `--alarms` | dangerous AIS target and falling pressure (banner) |
| `--no-ruuvi`, `--verbose` | no tags; firmware log lines |
| `--no-utc` | no GNSS time (the RuuviTag graphs label their time axis with ages) |
| `--silent S` | the "Outside" RuuviTag stops sending S seconds after start (no-signal marks 3 min later) |

| Action (in order) | |
|---|---|
| `tap X,Y`, `long X,Y` | touch through LVGL's input device |
| `drag X1,Y1:X2,Y2` | scroll |
| `tapt "TEXT"` | scroll to and tap the visible label with exactly this text |
| `wait MS` | fake time: sparklines, Nav track etc. grow (`wait 600000` is quick) |
| `shot FILE.png` | the frame the panel would show |
| `check` | layout problems to the console |
| `dump [FILE.txt]` | object tree with coordinates and label texts, then the problems |

Layout checks: `TEXT-CUT` / `TEXT-DOTS` (text does not fit its label), `NO-GLYPH` (character missing in the font),
`OUT-PARENT` / `OFF-SCREEN` (more than 2 px outside; scrolled content and invisible containers are ignored),
`OVERLAP` (texts of two sibling labels cover each other). Only what is visible at that moment is checked.

## How it works

`ui_core.c`'s own `ui_task` runs unchanged; the fake `vTaskDelay` advances the time, runs the 1 Hz nav loop
(`sim_app.c`, a copy of the logic part of `app_nav.c`) and the script. LVGL's configuration is generated from
`sdkconfig`. `stubs/` holds the ESP-IDF / FreeRTOS headers, `sim_platform.c` their behaviour and the panel.

## Adding data

Everything is in `sim_demo.c`: `demo_values()` (boat values, also used to fill the graph history), `victron()`,
`k_ais[]`, `n2k_devices()`, `app_weather_get()` (copied from `demo_fill()` in `main/app_weather.c`; update it when
`aw_snapshot_t` changes). RuuviTags are the replay build's RUUDEMO from `main/app_ruuvi.c`, through `ruu_svc`.
A new `main/ui/ui_page_*.c` or component with `host_sources.cmake` is picked up by itself; a new call into
`main/app_*` or a driver shows up as a link error and needs a stub in `sim_app.c`.

## Limits

- No PSRAM, memory, timing or performance behaviour: a page that runs out of memory or is too slow on the board
  looks fine here. No tearing, bounce buffers or backlight (night brightness looks brighter on the PC).
- No real touch: exact coordinates, no jitter, no finger size.
- Values, AIS, weather and Victron data are invented; SD card, Wi-Fi, BLE scan, OTA and the firmware update
  screen are stubs.
- Compiled with a PC gcc (64-bit, MinGW), not the Xtensa compiler. `ui_pages.c` and `ui_page_settings.c` are
  built with `-O0` because MinGW mishandles their weak placeholders when optimised.
