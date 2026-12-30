# esp32-nav-display

A chart-table display for a sailing yacht. It runs on a Waveshare ESP32-S3-Touch-LCD-7B (7 inch, 1024 x 600, touch) and shows data from the boat's NMEA 2000 network and from the Victron batteries and chargers.

![Dash page: nine tiles with SOG, STW, heading, COG, true wind speed, apparent wind angle, depth, heel and battery, each with a trend line](docs/images/dash.png)

*The Dash page at the panel's native 1024 x 600, rendered from the approved UI mockup ([docs/mockup/ui-mockup.html](docs/mockup/ui-mockup.html)) with demo data.*

The display is an aid. It never replaces the chartplotter, the paper chart, the lookout or the watchkeeper's judgement.

## What it does

- Shows position, speed, heading, wind, heel and depth from the NMEA 2000 bus.
- Keeps a dead-reckoning estimate (EP). When GNSS fails or looks wrong, the display says so and keeps showing an estimated position.
- Runs 11 GNSS integrity checks for jamming and spoofing signs.
- Lists AIS targets nearest first, with CPA and TCPA, and raises collision and proximity alarms.
- Reads the Victron BMV-712, Orion XS and Blue Smart IP22 over Bluetooth (Instant Readout). It counts engine run time and reminds you of engine service.
- Receives up to 8 RuuviTags: temperature, humidity and a barometer with its 3-hour change, with 7 days of graphs and alarms.
- Logs the data to a microSD card and draws history graphs on screen.
- Listens to the N2K bus only by default. It transmits nothing in listen-only mode.
- Has three themes: Day, Dusk and Night.

In v1.0 all alarms are visual only. There is no buzzer.

## Hardware

- Waveshare ESP32-S3-Touch-LCD-7B (ESP32-S3, 8 MB PSRAM, 16 MB flash).
- CAN connection to the NMEA 2000 backbone through an M12 drop cable (CAN-H, CAN-L and NET-C only).
- Isolated 12 V to 5 V DC-DC converter on its own fused feed from the electrical panel.
- microSD card for logs and the optional `config.json`.
- Bluetooth for the Victron devices. No antenna cable is needed.

The full parts list is in [docs/INSTALL.md](docs/INSTALL.md).

## Quick start

1. Install ESP-IDF v5.5.4 at `C:\esp\v5.5.4`, with the Espressif PowerShell profile. Read [docs/BUILD.md](docs/BUILD.md) first. Do not use the v6.0 install.
2. Build. In Windows PowerShell 5.1, in the project folder:
   ```powershell
   .\tools\build.ps1
   ```
3. Flash and monitor through the CH343 UART port (replace `COM5` with your port):
   ```powershell
   .\tools\build.ps1 -Flash -Port COM5
   ```
4. First boot. Insert a FAT32 microSD card, set the draft, and enter the Victron MAC addresses and keys. Follow [docs/INSTALL.md](docs/INSTALL.md).

## Documentation

| Document | For |
|---|---|
| [docs/BUILD.md](docs/BUILD.md) | Building, flashing, host tests, scenario files |
| [docs/INSTALL.md](docs/INSTALL.md) | Parts, wiring, mounting, first-boot setup, on-board checks |
| [docs/USER_GUIDE.md](docs/USER_GUIDE.md) | What each page shows and what you can do on it |
| [docs/SPEC.md](docs/SPEC.md) | Full requirements, with decisions and open items |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Software layout (for developers) |
| [docs/TASKS.md](docs/TASKS.md) | Task list and hardware test (HW-n) status |
