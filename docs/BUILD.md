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
