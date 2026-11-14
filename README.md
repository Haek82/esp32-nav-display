# esp32-nav-display

Boat navigation display firmware for the Waveshare ESP32-S3-Touch-LCD-7B. See `docs/SPEC.md` and `docs/ARCHITECTURE.md`.

## Build

ESP-IDF v5.5.4, target esp32s3, Windows PowerShell 5.1. The script loads the IDF profile and adds the xtensa toolchain (install once with `idf_tools.py install --targets esp32s3`).

```powershell
.\tools\build.ps1                      # build into build\
.\tools\build.ps1 -Clean               # delete build\ and sdkconfig, then build
.\tools\build.ps1 -Flash -Port COM5    # build, flash and monitor (CH343 UART port)
```

`sdkconfig` overrides `sdkconfig.defaults`: after editing the defaults, rebuild with `-Clean`. Until task T40 only the `main` and `common` components are built (see the root `CMakeLists.txt`).
