# Boat installation

This guide covers the parts, wiring, mounting, winter removal and first-boot setup on the boat. Read [BUILD.md](BUILD.md) first if you need to build or flash the firmware.

Some steps are checks that you do on the boat. They are marked **HW-n**. Their results are listed in section 8. Where a result is not yet recorded, the guide says so.

## 1. Parts

| Part | Purpose | Needed |
|---|---|---|
| Waveshare ESP32-S3-Touch-LCD-7B | The display | Yes |
| N2K drop cable, M12 Micro-C female, with a T-piece | Connects the display to the NMEA 2000 backbone | Yes |
| Isolated DC-DC converter, 12 V to 5 V, at least 2 A output, input 9 to 18 V, about 1.5 kV isolation (automotive or marine grade) | Powers the board from its own circuit on the electrical panel | Yes |
| Breaker or inline fuse, 2 A | Protects the display's own feed from the panel | Yes |
| Cable, 0.75 mm2 tinned copper | Feed from the panel to the DC-DC converter | Yes |
| 2-pin plug on the 12 V feed | Lets you remove the display for winter | Yes, for winter removal |
| USB-C cable from the converter's 5 V output to the board | The board takes 5 V only from USB-C | Yes |
| Quick-release bracket or slide-in frame, with a front gasket | Mounting and splash protection | Yes |
| microSD card, industrial grade, 8 to 32 GB, FAT32 | Logs and the optional `config.json` | Yes |
| 1S Li-ion cell, 1500 to 2000 mAh (PH2.0) | Short power-dip buffer | No (optional) |
| Piezo buzzer, DS3231 RTC module | Audible alarms and a clock | No, planned for v1.x |

The board has no IP rating. The front frame and gasket provide the splash protection.

## 1a. One-time USB flash before the display goes into its case

The firmware has two app slots (`ota_0`, `ota_1`, about 6 MB each) so that later updates can go over Wi-Fi and a bad update rolls back by itself. The partition table that creates these slots can only be written over USB, so do it once **before the display is mounted in its case**. After that, all updates go over Wi-Fi (update mode, see the user guide).

1. Connect the CH343 USB-C port to the PC and close any serial monitor.
2. Run `.	oolsuild.ps1 -Flash -Port COMx` (see [BUILD.md](BUILD.md) section 3). This writes the bootloader, the new partition table, otadata and the app into `ota_0`.
3. The flash does **not** erase the `nvs` partition: it keeps the same offset and size (`0x9000`, 24 KB) in the new table, so settings, Victron keys and engine hours survive. Do not use `erase-flash` or `-e`.
4. Check the log: `OTA: running ota_0 v...`. A USB flash is not "pending verify", so there is no 60 s wait.

The flash map is documented in `partitions.csv` and in [BUILD.md](BUILD.md) section 3a.

## 2. Power

The display gets its own fused feed from the electrical panel. It does not draw power from the N2K bus. The estimated load on this circuit is about 0.25 A at 12.8 V. This value still has to be measured on the boat.

1. Run the 0.75 mm2 cable from the panel to a breaker or inline fuse rated 2 A.
2. Run the cable through the 2-pin plug to the input of the isolated DC-DC converter.
3. Connect the converter's 5 V output to the board's USB-C power input with a USB-C cable.
4. Do not add a second ground link between the house 12 V negative and the N2K network. The board's ground reaches the N2K bus only through pin 3 (NET-C) of the drop cable.

The isolated converter is what keeps the two grounds apart. Do not replace it with a non-isolated converter.

## 3. NMEA 2000 drop cable

Connect the M12 drop cable to the backbone through the T-piece.

| M12 pin | Signal | Connect? |
|---|---|---|
| 1 | Shield | Not covered by the project docs. Follow the cable maker's instructions. |
| 2 | NET-S (bus +12 V) | **No. Leave unconnected.** The display draws no power from the bus. |
| 3 | NET-C (bus ground) | **Yes.** The board's ground reference to the bus. |
| 4 | CAN-H | **Yes** |
| 5 | CAN-L | **Yes** |

### CAN terminator switch: must be OFF

The board has a DIP switch for its 120 ohm CAN terminator. It is **ON** when the board leaves the factory. Set it **OFF**. The backbone already has its own terminators at its ends. A second terminator on the drop is wrong.

Check the switch before you connect the cable.

## 4. Mounting

1. Mount the display vertically or slightly tilted, in landscape orientation, at the chart table.
2. Keep metal away from the end of the board with the PCB antenna. The Victron Bluetooth reception depends on it.
3. Use the front frame with its gasket for splash protection.
4. Route the drop cable and the 2-pin plug so that you can unplug them without tools.

## 5. Removing the display for winter

The display goes home over winter. The board is rated for 0 to 65 °C. The steps below take about two minutes and need no tools.

1. Switch off the breaker for the display circuit.
2. Unplug the 2-pin plug on the 12 V feed.
3. Unplug the N2K drop cable from the M12 T-piece. Put a cap on the T-piece so the backbone stays sealed.
4. Release the quick-release bracket, or slide the frame out.
5. Choose where the isolated DC-DC converter goes. It either stays on the boat or goes home with the display.

At home you can power the display from a USB-C charger to read the logs and graphs. The N2K and Victron data show as stale.

When you refit the display:

- Settings and logs are kept. Settings are stored in NVS, and logs are on the microSD card.
- The clock is set again from AIS or GNSS time after start-up.

## 6. First-boot setup

Do these steps in order on the boat, with the N2K drop connected and the Victron devices powered.

### 6.1 Insert the card and power up

1. Insert the FAT32 microSD card.
2. Switch on the panel breaker. The Dash page appears.
3. Look at the status bar. The three LEDs are **N2K**, **BLE** and **SD**. The SD LED is on when a card is mounted.

### 6.2 Boat settings

Open **Settings** and then **Boat**.

1. Set **Draft**. The shallow-water alarm needs it. Until you set it, a Low-priority *Data missing* alarm shows in the status bar with the text "Set boat draft for the shallow alarm". This happens when transducer depth is received but keel depth is not.
2. Set **Transducer depth** (the depth of the depth sensor below the waterline).
3. Set **Keel offset** only if you have a measured correction.
4. Set the depth reference to **Below keel** or **Below surface**. This setting is not in the Boat section. Find it under **Settings**, **Advanced**. The Advanced section lists its settings in pages of 30.
5. Leave **Heading is GNSS-based** off until the HW-3 test in section 8 is done.
6. Leave the compass deviation table and **Leeway K** off unless you have measured values.

### 6.3 Time zone and units

1. Open **Settings**, then **Display & units**.
2. Set **Time zone**. The default is `Europe/Helsinki`.
3. Set the units you want.

### 6.4 NMEA 2000

1. Open **Settings**, then **NMEA 2000 bus**. Check that **Mode** is **Listen-only**. This is the default and is the safe choice (see section 7).
2. Check the device list (HW-2 in section 8).

### 6.5 Victron devices

The display reads three devices:

| Settings slot | Device | Notes |
|---|---|---|
| House battery: BMV-712 | Battery monitor | Reads the house battery and, through its aux input, the starter battery |
| Alternator: Orion XS | DC-DC charger on the alternator | Used for engine detection |
| Shore charger: Blue Smart IP22 | Shore charger | 1-output model |

#### Get the MAC address and key

1. In **VictronConnect**, select the device. Open **Settings**, then **Product info**.
2. Enable **Instant readout via Bluetooth**.
3. Tap **Show** to display the encryption key. It is 32 hex digits.
4. Write down the key. Do not share it or post a screenshot of it.

The MAC address appears on the display. Open **Settings**, then **Victron devices**. Devices with Instant readout enabled appear in **Seen nearby** within about a minute. Each row shows the MAC address, the model and the record type.

> **Check first:** the IP22 and Orion XS firmware must support Instant readout. Update the firmware in VictronConnect if they do not. This check is listed for M0 in the spec. Its result is not recorded in the project docs.

#### Enter the MAC and key on the display

1. Open **Settings**, then **Victron devices**.
2. Tap the device in **Seen nearby**. Its MAC address goes into the matching slot.
3. Tap **Edit...** and enter the 32-digit **ENCRYPTION KEY**.
4. Tap **Save**.

The display rejects a MAC or key with the wrong format, and it says so on the screen.

To remove a device, open its slot and tap **Remove device**. Tap it again to confirm.

#### Or enter them through config.json

Typing 32 hex digits on the touch screen is slow. You can put the details in a file on the SD card instead. The display reads the file at start-up.

1. Create a file called `config.json` in the root of the microSD card.
2. Put the MAC addresses and keys in it, as shown below. The values here are placeholders. Replace them with your own.
3. Put the card in the display and restart it.

```json
{
  "victron": {
    "bmv":   { "mac": "AA:BB:CC:DD:EE:FF", "key": "0123456789ABCDEF0123456789ABCDEF" },
    "orion": { "mac": "11:22:33:44:55:66", "key": "FEDCBA9876543210FEDCBA9876543210" },
    "ip22":  { "mac": "10:20:30:40:50:60", "key": "ABCDEF0123456789ABCDEF0123456789" }
  }
}
```

Rules for the file:

- The MAC separators `:`, `-` and space are all accepted.
- The key is 32 hex digits.
- If a slot has a bad MAC or key, the whole slot is skipped. Other slots still load.
- Keys are never written to the log.
- The file holds the keys in plain text. Keep the card private.

### 6.6 Victron engine detection

The display knows that the engine is running from the Orion XS charging state. It does not use voltage thresholds. So the Orion XS must charge only while the engine runs.

1. In VictronConnect, set the **Orion XS** alternator voltage threshold so that it charges only when the engine runs.
2. Check the threshold on the boat with the engine off and then on.

The engine status appears on the Energy page and in the status bar. This behaviour is planned for check M5 in the spec. The result is not recorded in the project docs yet.

### 6.7 Data sources

The display chooses a source for each measurement automatically. It uses the first source it hears. **Settings**, **Data sources** only shows the current choice. It is read only.

To pin a source (GNSS position, heading and attitude, speed through water, depth or apparent wind):

1. Open **Settings**, then **NMEA 2000 bus**.
2. Open the device in the device list.
3. Tap **Use as source for...** and choose the measurement.
4. The display confirms with `Pinned. Applies at once.` To go back to automatic selection, use the same steps and choose **Back to automatic selection**.

### 6.8 Router and weather

The Weather tab needs the boat's router (for example a 5G router). The display connects to it only for a short fetch and disconnects again; the rest of the time its Wi-Fi is off. Nothing is sent to the router except the requests for FMI's open weather data.

Requirements for the router:

- A **2.4 GHz** Wi-Fi network. The display's radio does not use 5 GHz. Many routers offer one name for both bands; that works, but a network that is 5 GHz only does not.
- **WPA2** with a password (WPA2/WPA3 mixed mode is accepted, WPA3-only is not tested), or an open network. The network name is at most 32 characters and the password 8 to 63 characters. A network that needs a web page login (a marina portal) does not work.
- Internet access through the router. No NTP or other internet service is used; the clock still comes from GNSS.
- The router should be on whenever you want fresh weather. The display keeps working without it and shows the last data with its age.

To enter the router:

1. Put a microSD card in the display (the weather files are saved there).
2. Open **Settings**, **Wi-Fi & weather**, tap **Change...** on the **Router network** row. Type the name, **Next**, type the password, **Save**. The password is never shown again and never written to the logs.
3. Turn on **Weather from FMI**. The first fetch starts about 30 seconds after GNSS time and position are valid. **Last fetch** shows the result.

Alternative: `"wifi": { "ssid": "...", "password": "..." }` in `config.json` on the SD card, see `components/settings/README.md`. Remove the entry after the first boot.

Data use (measured on the desk, Helsinki, 2026-11-20): one fetch is about 205 to 230 KB (forecast, waves, station observations and the sea warnings; it grows with the number of warnings in force). At the default interval of 30 minutes that is 48 fetches, about 10 to 11 MB per day (about 0.3 GB per month); at 10 minutes three times that. With a prepaid 5G plan, raise the interval in Settings to 60 or 120 minutes: **Update now** is always there for a fresh look.

## 7. Listen-only or address claim

The display has two NMEA 2000 modes. Change them under **Settings**, **NMEA 2000 bus**, **Mode**. A confirmation dialog appears each time.

| | Listen-only (default) | Address claim |
|---|---|---|
| Transmits on the bus | No. The display sends nothing. | Yes. It claims an address (preferred 0x80), answers requests and sends a heartbeat every 60 s. |
| Device names | Shown for devices that start after the display. Other devices show a guess from the PGNs they send. | The display asks all devices for their product info at start-up and when you tap **Request device info**. |
| Use it when | Normal use. | Only when you need the full device list. |

The display's own screen says that a faulty address claim can disturb the bus. Use address claim only when you need it. Listen-only is the safe setting.

## 8. On-board checks

These checks need the boat and the instruments. Record the result in your own notes, and update `docs/TASKS.md` when you have a result. The project docs record the status as of 2026-11-15.

| Check | What to do | Pass | Status (2026-11-15) |
|---|---|---|---|
| HW-1 (rest) | Insert the microSD card and check that the SD LED is on. If the HW-1 self-test is built in, it also writes and reads a test file. Connect the N2K bus with the terminator OFF to check CAN. | SD LED on. The self-test passes. CAN receives frames. | Colours, gradients, backlight and touch passed. **SD and CAN were not tested** at that time. |
| HW-2 | Open **Settings**, **NMEA 2000 bus**. Check the device list and the bus summary. | All 8 devices from the list below appear, with model and software version. Dropped frames: 0. | Not recorded. |
| HW-3 | Run the Orca heading test (section 8.1). | The heading keeps updating and the Orca does not flag it invalid. | **Not done or not recorded.** The result decides *Heading is GNSS-based*. |
| HW-4 | Compare the Energy page with VictronConnect for each device. | The values match. | Not recorded. The Orion XS record layout is built from public references. No real Orion XS advertisement was tested. |

The 8 devices for HW-2 are: Orca Core 2, Garmin GST 43, Garmin GDT 43, Garmin GND 10, Garmin GNX Wind, Garmin GNX 20, Garmin GMI 20 and Raymarine AIS 350. The three display-only Garmin units (GNX Wind, GNX 20 and GMI 20) may not appear if they send nothing the display hears. Note any that are missing.

### 8.1 HW-3: Orca heading test

The test checks whether the Orca's heading still works when its GNSS is blocked. If it does not, the heading depends on GNSS. Then the display's dead reckoning is not independent of GNSS, and the Nav page must show a permanent warning.

1. Make sure the boat is steady at the dock and that nothing moves during the test.
2. Note the heading on the display. Use the HEADING tile on the Dash page.
3. Cover the Orca Core 2's GNSS reception with a metal pot or a foil tray for 10 minutes. Do not touch the unit's magnetometer area.
4. Watch the heading during the cover period and after you remove it. Check that it stays within 2 degrees.
5. Watch the NMEA 2000 bus for invalid-heading flags from the Orca.
6. Note which heading reference the Orca sends (magnetic or true), and which PGNs it sends with and without GNSS.
7. Pass: the heading keeps updating, stays within 2 degrees, and the Orca does not flag the heading invalid.
8. If the test fails, open **Settings**, **Boat**, and set **Heading is GNSS-based** to on. The Nav page then shows a permanent warning.

The default is off. The result of this test has not been recorded in the project docs.

## 9. Sea trial

After the on-board checks, the sea trial (HW-5 in `docs/TASKS.md`) tunes the dead-reckoning parameters. Plan at least one day of sailing with GNSS logging. This is not yet done.
