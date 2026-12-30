# User guide

This guide describes what you see on each page and what you can do on it. It is for the boat owner. Button names and labels are the ones on the screen.

## Read this first

The display is an aid. It never replaces the chartplotter, the paper chart, the lookout or the watchkeeper's judgement. The About screen says the same.

- In v1.0 the display has **no buzzer**. Every alarm is visual. The display cannot wake a sleeping crew. The Garmin displays keep their own audible alarms. Keep them on.
- The display can be wrong. GNSS can be jammed or spoofed. Dead-reckoning error grows with time and distance. AIS positions of other ships can be spoofed too.
- Victron values can be stale. A stale value shows as `---`, not as an old number.
- Check the position against the chart and the lookout. Do not use the display alone for collision avoidance, anchoring or fixing your position.

## Status bar and tab bar

The status bar is always at the top. The tab bar is always at the bottom.

### Status bar

| Item | What it shows |
|---|---|
| Clock | Time in UTC and local time. |
| Position badge and detail | The GNSS state. See the Nav section. |
| Alarm count | `NO ALARMS`, `N ALARM` or `N ALARMS`, `N NOTICE` or `N NOTICES`, or `N ACKED`. See Alarms. |
| `AIS MUTED` | Harbour mode is on. Shown on every page. See the AIS section. |
| `ENGINE h:mm` | The engine is running, with the run time so far. See Engine hours and service. |
| N2K, BLE, SD | Small LEDs. N2K is on when fresh data arrives from the NMEA 2000 bus. BLE shows how many of the set-up Victron devices and RuuviTags are heard, as `BLE n/m`. SD is on when the microSD card is mounted. If the driver for a link has failed, its LED shows an error colour. |
| Theme button | Shows the current theme. Tap it to change the theme. See Themes. |

### Tab bar

Eight tabs: **Dash**, **Nav**, **Wind**, **AIS**, **Energy**, **Graphs**, **Weather** and **Settings**. A dot on a tab icon means that an alarm belongs to that page.

The display remembers the last page you used, and opens it after a restart.

## Dash

The Dash page shows nine tiles in a 3 by 3 grid. Each tile shows one value, its unit and the source it comes from, for example `Orca` or `GST 43`.

The default tiles are: SOG, STW, HEADING (magnetic), COG, TWS, AWA, DEPTH, HEEL and BATTERY (house state of charge, with the voltage).

### Change a tile

1. Press and hold a tile for about 0.6 seconds.
2. The title reads `Dash tile N: choose quantity`.
3. Tap the quantity you want. The picker also has extra quantities, such as WATER TEMP, VMG and TWD.
4. Tap **Cancel** to keep the tile as it was.

A tile shows `---` when its value is stale or missing. Stale numbers are never shown as if they were current.

Three quantities come from RuuviTags (or from NMEA 2000 instruments):

- **PRESSURE** (hPa), with the change over the last 3 hours at the top right. It turns amber when the pressure is falling.
- **OUTSIDE TEMP** and **CABIN TEMP**, with humidity.

With `Ruuvi · 24 h` as the source, the small graph covers the last 24 hours, not the last minute. With `N2K` it is the usual one-minute graph.

## Nav

The Nav page shows the position, the GNSS state and the EP (estimated position).

- The position is shown in large numbers, in the format you set under **Settings**, **Display & units**, **Coordinates**. Choices are DD MM.mmm, DD.ddddd and DD MM SS.s.
- The **GNSS vs EP** panel shows the state, the distance and bearing from the GNSS fix to the EP, the EP uncertainty as `EP UNCERTAINTY ±`, and the current set and drift.
- A small plot shows the GNSS track and the EP track for the last 30 minutes, with the EP uncertainty circle.
- The panel names the GNSS integrity checks that have fired, for example `G3 jump`. The checks run from G1 (data present) to G11 (position frozen).
- Buttons: **Start DR leg**, **Manual fix** and **Accept GNSS**.

### GNSS states

The badge in the status bar and on the Nav page shows the GNSS state.

| Badge | Detail line | Meaning | What to do |
|---|---|---|---|
| `GPS` (green) | `n SATS · HDOP x.x` | GNSS passes all checks. It is trusted. | Nothing. |
| `GPS?` (amber) | `CHECKING GNSS` at start-up, or `GNSS SUSPECT` | One or more checks are suspect. The trusted fix stops updating, so a slow spoof cannot move it. | Compare the position with the chart, the depth and the lookout. If the suspicion stays, check the GNSS receiver. |
| `EP ±x.x NM` (red) | `GNSS REJECTED` or `GNSS LOST` | GNSS failed or is inconsistent. The display uses the EP. The number is the EP uncertainty. | See the steps below. |
| `---` (red) | `POSITION UNKNOWN` | The EP is no longer valid. The usual cause is that the heading has been lost for more than 2 minutes. | Use **Manual fix**. |
| `---` (grey) | `NO POSITION DATA` | No integrity state yet. Usual cause: start-up, or no NMEA 2000 data. | Check the N2K LED on the status bar. Wait a few seconds. |

Start-up always begins with `GPS?` and `CHECKING GNSS`. The display only shows `GPS` after GNSS has passed all checks for 60 seconds.

### When GNSS is rejected

The Nav page then says `EP mode: position is dead reckoning. Accept GNSS only if you trust it.`

1. Compare the EP with your paper chart, the depth and the lookout.
2. If you know where you are, use **Manual fix** (steps below). This is the safe choice when you do not trust GNSS.
3. If GNSS has come back and you trust it, use **Accept GNSS** (steps below).
4. If GNSS agrees with the EP again by itself, the display shows `GNSS recovered: no need to accept`. You do not need to do anything.

The display never accepts a jump on its own. A GNSS fix that is far from the EP stays rejected until you act.

### Manual fix

Use this when you know your position, for example from the chart.

1. Tap **Manual fix**.
2. Enter the latitude as `DD MM.mmm` and the longitude as `DDD MM.mmm`. Use **Del** to correct a digit and **Clr** to clear the field.
3. Enter the accuracy in NM. The EP uncertainty restarts at this value.
4. Tap **Confirm fix**. Tap **Cancel** to leave without a change.

The display refuses a position with minutes of 60 or more, or with a latitude above 90 degrees. The EP restarts from the position you entered.

### Accept GNSS

Use this when you trust the GNSS position again.

1. Tap **Accept GNSS**. This only works when GNSS has a fresh fix and start-up is finished. Otherwise the display says `Cannot accept: no fresh GNSS fix or start-up not finished`.
2. Read the dialog. It says: `Accepting trusts this GNSS fix and re-anchors the EP on it. If GNSS is being jammed or spoofed your position will be wrong.`
3. Confirm the dialog, or tap **Cancel**.

### DR leg

A DR leg is a test. It runs a second dead-reckoning estimate beside the main one, and shows how far it drifts from GNSS.

- Tap **Start DR leg**. It only starts when GNSS is trusted and the heading is valid.
- The display restarts a DR leg by itself every 60 minutes.
- The results are on the Nav page and in **Settings**, **DR calibration**.

### Heading warning

If **Settings**, **Boat**, **Heading is GNSS-based** is on, a permanent warning shows on the Nav page. It means the heading depends on GNSS, so dead reckoning is not independent of GNSS. Keep it off unless the HW-3 test says otherwise. See [INSTALL.md](INSTALL.md).

## Wind

- A wind dial shows the apparent wind angle (AWA) and the true wind angle (TWA), relative to the boat.
- Values: TWS (true wind speed), AWS (apparent wind speed), TWD (true wind direction), VMG, and the gust over 10 minutes. The Beaufort force is shown next to TWS.
- A ground wind (from SOG and COG) is shown as an alternative. The ground wind is only shown while GNSS is trusted.
- The shift indicator shows `LIFT`, `HEADER` or `STEADY`, with the change in TWD against the 10-minute mean.
- A graph shows TWS with its gust band, and TWD over the last hour.

### Own wind and Orca wind

The display calculates its own true wind from apparent wind and speed through water. The Orca Core 2 can also send a true wind. You choose which one is the main source under **Settings**, **True wind source**: **Own** (default) or **Orca**.

If the display's own inputs are missing, it uses the Orca's true wind and says `Orca` as the source. If the two differ by more than 2 kn or 10 degrees for 5 minutes, a hint appears under **Settings**, **DR calibration**. The hint asks you to check the log calibration or the wind offset. It is not an alarm.

## AIS

The AIS page shows the other ships and the collision risk to them.

### List and plot

- Tap **List** for the target list. It shows the nearest targets first. Targets in danger are red and at the top. Warning targets are amber and raise an amber (Medium) alarm banner.
- Tap **Plot** for a radar-style plot with your boat in the centre.
- Tap **N-up** or **H-up** to choose north up or heading up.
- Choose the range (0.5 to 12 NM) with the range buttons.
- Tap a target to open its detail card. It shows the name, type, navigation status, speed, course, CPA, TCPA and the age of the last report.

Each row shows the target's range, bearing, CPA and TCPA. The tags are `DANGER`, `WARN`, `PROX` (proximity), `AIS-SART` and `POS?`.

- `POS?` means the target's position looks wrong, for example a jump of more than 1 NM or an implied speed above 50 kn. Such a target gets no risk level until three consistent reports arrive. It stays in the list.
- Lost targets are greyed out, then removed.

### Messages on the page

| Text | Meaning |
|---|---|
| `No AIS targets` | No targets in the table. |
| `Own position invalid: ranges and CPA are not updated` | Your position is invalid, so the ranges and CPA are frozen. |
| `CPA based on EP` | GNSS is rejected, so the CPA uses the EP for your boat. |

### Harbour mode

Harbour mode mutes the AIS alarms when you are in a marina or at anchor. It does not mute SART, MOB or EPIRB alarms, which are always on.

1. Tap **Harbour mode** on the AIS page.
2. The button then shows `Harbour · N min` (time left) or `Harbour · ON`. The status bar shows `AIS MUTED` on every page.
3. Tap **Harbour mode** again to turn it off.

The default is 1 hour. You can change it under **Settings**, **Alarms**, **Harbour mode time**. The value **No timer** keeps harbour mode on until you turn it off yourself. The button then reads `Harbour · ON`.

Targets that are at rest do not raise CPA alarms when both your boat and the target are moving slower than 0.5 kn.

### Acknowledging a target

When a target's alarm is acknowledged, the target stays silenced for that target. The silence ends if its CPA becomes at least 0.2 NM smaller, or if its TCPA halves. The target card shows `Silenced (ACK)`.

## Energy

The Energy page shows the Victron system.

### Summary

- House battery voltage, current, power, state of charge (SOC) with a bar, and time to go.
- `Charging from`: the alternator through the Orion XS, the shore charger through the IP22, or none.
- Starter battery voltage. It comes from the BMV-712's aux input, when that input is set to starter battery mode.

### Device cards

| Card | Shows |
|---|---|
| House LiFePO4 (BMV-712) | Voltage, current, power, SOC, consumed Ah, time to go, starter battery voltage. |
| Orion XS, alternator | State (for example Off, Bulk, Absorption, Float), input and output V and A, efficiency, error. |
| IP22, shore | State, output V and A, temperature, AC current, error. |

Each card shows `seen n s ago`. A card with no configured device says `not configured` and tells you to add the MAC address and key under **Settings**, **Victron devices**.

Device states are coloured: off is grey, bulk and absorption are amber, float is green, and an error is red.

The Orion XS record layout was built from public references. It has not yet been checked against a real Orion XS on the boat. Compare its values with VictronConnect (HW-4 in [INSTALL.md](INSTALL.md)).

## Engine hours and service

The display knows that the engine is running from the Orion XS. The Orion XS only charges while the engine runs (see [INSTALL.md](INSTALL.md), section 6.6). So:

- **Engine on** means the Orion XS has been charging for at least 10 seconds.
- **Engine off** means it has not been charging for at least 30 seconds.
- **Engine unknown** means the Orion XS data is older than 60 seconds. The counters pause.

The display does not use voltage thresholds for this.

### What you see

- The status bar shows `ENGINE h:mm` while the engine runs.
- The Energy page shows the Engine state (Running, Off or Unknown).
- Counters: this run, today, this trip, this season, and total.
- Today's sail and motor split.

### Limits

- If the Orion XS is switched off, in error, or not charging for another reason (for example, the house bank is full), the engine time is not counted.
- The total is saved about once a minute while the engine runs.
- The engine detection is checked against the real engine in the spec's M5 test. That result is not recorded in the project docs yet.

### Hour-meter offset

The display counts its own hours. To make the total match the engine's hour meter, set **Hour-meter offset** under **Settings**, **Boat**, in the **Engine** group. The display adds the offset to its own total.

### Service reminder

The reminder works on engine hours, months, or both. The default is 100 hours. You can set the interval in hours (**Service interval, hours**) and in months (**Service interval, months**). Both are under **Settings**, **Boat**, in the **Engine** group. Zero turns the reminder off.

- The Energy page shows `Service due in N h` while the service is coming up.
- When the service is due, the card shows `due now`. This raises a Low-priority alarm, which counts as a notice in the status bar.
- To reset the reminder, tap **Service done** on the Energy page. The display asks `Service done?`. Confirm to reset the counter from the current engine hours. The total is kept. The event is logged.

## Graphs

The Graphs page draws history graphs for up to two channels.

1. Tap the channel selector. The title reads `Channels (max 2)`.
2. Choose one or two channels, for example Batt V, SOC, Orion A, STW, TWS or Depth.
3. Choose the time span.
4. Touch and hold on the graph to read the value at the cursor.

The graph shows the minimum and maximum of each period as a shaded band.

The display keeps the last hour at 1-second resolution, the last 24 hours at 15-second resolution, and the last 7 days at 5-minute resolution. After a restart it reloads the history from the SD card, so the graphs survive a reboot. If there is no history yet, the page says `No history yet`.

## Weather

The Weather tab has two views, chosen at the top left: **Forecast** and **On board** (the RuuviTags, see below). The display keeps your choice until it restarts. When the tab has a red dot for a tag or pressure alarm, tapping it opens On board.

The Forecast view shows FMI (Finnish Meteorological Institute) weather for the boat's position. It is guidance only. The display fetches the data over the boat's router every 30 minutes, saves it to the SD card and shows the last good data with its age if the router is not there. Without an SD card the page says `SD card needed`.

- **Top line.** Model run time and when the data was fetched (local time, with its age). `EP` means the forecast is for the estimated position because GNSS is rejected. The **24 h / 48 h** buttons change the time range of both charts. An amber `OFFLINE` line with the reason means the last fetch failed or cannot run; the old data is still shown.
- **FMI warning line.** The sea or gale warning for the position. `nearest area` means the position is in an inner bay or harbour outside FMI's sea areas, and the warning is the one for the nearest area within 15 km. When there is none it says `No FMI sea warning for this position`.
- **Wind chart.** Forecast wind (blue line), gusts (dashed, shaded band) and your own measured true wind for the last hours (white line, from the display's own history), with `now` marked. The small arrows show where the wind blows to, every 3 hours. The shaded area on the right is `beyond forecast`: FMI's model reaches about 2.5 days ahead. The text above the chart compares measured wind with the forecast.
- **Tiles.** Now, +3 h, +6 h and +12 h: wind, gust, direction and wave height.
- **Pressure and rain.** Forecast pressure (blue line) and rain (bars), with the strongest 3-hour change ahead. With a RuuviTag barometer, the white `measured` line shows your own pressure for the last hours.
- **Waves.** Wave height, period and direction now, and the highest wave in the chart range.
- **Stations.** Observations from FMI coastal and lighthouse stations within the radius, nearest first: distance and bearing, where the wind blows from (arrow) and wind with gust, in your wind unit. The header shows when they were observed. Tap the box for all stations, with temperature and pressure.
- **Update now** fetches at once. It says `Update requested` and the page changes when the data arrives (about 20 to 25 seconds).

Times on the page are local time (the time zone of **Display & units**). Wind, temperature and wave height follow the units set there.

If there is no forecast yet the page shows what it is waiting for: `Weather is off`, `No router network set`, `SD card needed`, `Waiting for GNSS time` (the clock comes from GNSS, there is no internet time), `Waiting for the first fetch`, `Fetching`, or `Fetch failed` with the reason.

**When the router is not there.** The page keeps the last good data and shows it with its age. The top line turns amber, reads `OFFLINE` and gives the reason (for example `router not reached`). The display then tries again after 1 minute, then after longer and longer pauses up to 30 minutes, and goes back to the normal interval when a fetch works. Forecast, waves, stations and warnings are saved on the SD card, so they are still there after a restart, with their age. Old data is not hidden: look at the age before you rely on it. Warnings whose end time has passed disappear by themselves.

**Beyond forecast.** FMI's model reaches about 2.5 days (66 hours) ahead of its run. On the 48 h view the part of the chart after that is shaded and marked `beyond forecast`.

**Nearest area.** FMI warns for sea areas. In an inner bay or a harbour (for example Tammisaari) the position can be outside every area. The page then shows the warning of the nearest sea area that has a warning in force, if it is within 15 km, marked `nearest area` with the area name and the distance. If no area with a warning is that close, it says `No FMI sea warning for this position`. This is not a statement that the warning does not apply, so judge the distance yourself.

**Source.** The page carries the line `Source: FMI open data, CC BY 4.0 · guidance only`. The data is from the Finnish Meteorological Institute (open data licence CC BY 4.0, https://creativecommons.org/licenses/by/4.0/); the display only reformats it for the screen. FMI does not endorse this product. The retrieval time is on the top line and in the files on the SD card. Forecasts are guidance only and never a replacement for the skipper's own judgement or for FMI's official warnings and marine forecasts.

## RuuviTags

RuuviTags are small Bluetooth sensors for temperature, humidity and air pressure. The display hears them without pairing or keys, up to 8 of them. They need the current tag firmware (data format 5).

### Add a tag

1. Put the tag (with its battery in) near the display.
2. Open **Weather**, **On board**, and tap **+ Add tag** (or **Settings**, **RuuviTags**).
3. Under `Found nearby, not added`, find your tag. Shake it: it is marked `MOVED JUST NOW`. Other boats' tags can show up too; they are ignored unless you add them.
4. Tap **Add**, choose where the tag is (or **Other name…** and type it), optionally choose its use, and tap **Add tag**.

### Uses

| Use | What it does |
|---|---|
| **Outside air** | The Dash tile OUTSIDE TEMP; also the air temperature in Graphs and nav.csv. |
| **Cabin** | The Dash tile CABIN TEMP. |
| **Barometer** | The boat's air pressure: barometer panel, Dash tile PRESSURE, Graphs, nav.csv and the falling-pressure alarm. The first tag you add becomes the barometer. |

One tag for each. Change the use, the barometer and its correction with **Edit…** on the tag's row. Choosing a use that another tag has moves it here. Set the correction (steps of 0.1 hPa) against a barometer you trust. **Rename…** changes the name; **Remove this tag** (it asks first) forgets the tag, its alarms and its graphs.

### On board

- **Barometer:** the pressure, the change over 3 hours in words (`steady`, `falling slowly`, `falling`, `falling quickly`, `falling very quickly`; amber from `falling` on), a graph of the last 24 h with FMI's forecast pressure for the next 24 h (dashed), or of the last 7 d, and the nearest FMI station's pressure for comparison. The 3-hour change needs 3 hours of history.
- **One card per tag:** temperature, humidity, a small graph, lowest … highest of the shown span, and the dew point. Marks: `HIGH`, `LOW`, `HUMID` (beyond an alarm limit that is switched on), `BATTERY` (weak battery) and `NO SIGNAL`. A value older than 3 minutes is shown as `---` with the time the tag was last heard.
- **Graph:** tap a card. Temperature (left axis) and humidity (right axis) for 24 h or 7 d, with the alarm limits as dashed lines. A gap means nothing was received. **Settings…** opens that tag's edit page.

The history is kept for 7 days and saved to the SD card (`climate.csv`), so it is still there after a restart.

**Without GNSS time** (for example at a desk, or in winter in a shed) the tags and graphs still work, but the time axes show ages (`-12 h`, `now`) instead of clock times, nothing is written to the SD card, and no forecast is drawn in the barometer graph.

## Alarms

### Priorities

| Priority | How it looks | Alarms |
|---|---|---|
| **High** | Full-width red banner that flashes once a second. An **ACK** button. The backlight goes up while the alarm is unacknowledged. The display jumps to the page of the alarm, unless you touched the screen in the last 30 seconds. | AIS DANGER, AIS PROXIMITY, AIS SART / MOB (cannot be turned off), GNSS REJECTED, GNSS LOST, SHALLOW WATER, DR NOT POSSIBLE, HEADING LOST while in EP mode |
| **Medium** | Steady amber `WARNING` banner. No page jump. | GNSS SUSPECT, BATTERY SOC LOW, BATTERY VOLTAGE LOW, BATTERY VOLTAGE HIGH, STARTER BATTERY LOW, PRESSURE FALLING, RuuviTag TEMPERATURE LOW / HIGH and HUMIDITY HIGH, VICTRON ERROR, N2K BUS SILENT, HEADING LOST when not in EP mode, DEEP WATER (off by default) |
| **Low** | Status bar only. | RuuviTag silent or battery low, SERVICE DUE, DATA MISSING, N2K DEVICE MISSING (High for the Orca) |

The backlight boost and the page jump are the designed behaviour. They are not yet confirmed on the board. The priorities are the defaults. You can switch individual alarms on or off under **Settings**, **Alarms**.

### Acknowledging

1. When a High or Medium alarm appears, read the banner.
2. Tap **ACK**. The banner disappears.
3. The alarm stays counted in the status bar as `N ACKED` until its condition clears.
4. If the condition comes back, or gets worse, the alarm is unacknowledged again and the banner comes back.

Low alarms never show a banner. They show only in the status bar.

### Status bar count

| Text | Meaning |
|---|---|
| `NO ALARMS` | No alarm is active or waiting. |
| `N ALARM` / `N ALARMS` (red) | Unacknowledged High alarms. |
| `N ALARM` / `N ALARMS` (amber) | Unacknowledged Medium alarms only. |
| `N NOTICE` / `N NOTICES` | Unacknowledged Low alarms only. |
| `N ACKED` | Every listed alarm is acknowledged. The alarms are still active. |

The banner shows `+N MORE` when more alarms are waiting.

### Turning alarms on and off

Open **Settings**, then **Alarms**. The section groups the alarms into AIS, Depth, House batteries and starter, air pressure and RuuviTags, and the rest. SART, MOB and EPIRB cannot be turned off.

**RuuviTag alarms.** Pressure falling (on by default, 4.0 hPa in 3 hours, adjustable) and tag silent for 15 minutes or battery low (on) are under **Settings**, **Alarms**. The temperature and humidity limits are per tag, under **Settings**, **RuuviTags**, **Edit…**, and are off until you switch them on: below the low or above the high temperature limit for 10 minutes, or above the humidity limit for 60 minutes.

## Themes

Tap the theme button in the status bar to cycle through the three themes: **Day**, **Dusk** and **Night**.

| Theme | Look | Use |
|---|---|---|
| Day | Dark grey background with white and cyan values. The default. | Good for a dim cabin. |
| Dusk | The middle theme. Its backlight defaults to 50 %. | In between. |
| Night | Black background, red only. The backlight is at most 10 %. | Night watch. |

Colours always mean the same thing: green is OK or trusted, amber is a warning or a suspect state, red is an alarm or a rejected state, and grey is stale or no data. Colour is never the only cue. Each state also has a text label.

Set the backlight for each theme under **Settings**, **Display & units**, **Backlight, Day / Dusk / Night**.

## Settings

Settings are in twelve sections, shown in a list on the left of the page.

| Section | What it holds |
|---|---|
| Boat | Draft, transducer depth, keel offset, compass deviation table, heading and wind options (leeway K, heading is GNSS-based, true wind source, EP uses current, heel correction of AWA), and the Engine group (service interval and hour-meter offset). |
| Alarms | Alarm switches and limits, grouped as AIS, Depth, House batteries and starter, and the rest. Includes the AIS CPA and TCPA limits, the proximity range and the harbour mode time. |
| Data sources | Shows the source chosen for GNSS, heading, speed through water, depth and apparent wind. Read only. To pin a source, use **NMEA 2000 bus**. |
| NMEA 2000 bus | Mode (listen-only or address claim), bus summary, device list, PGN monitor, raw recording to the SD card, and Request device info. |
| Victron devices | Slots for BMV-712, Orion XS and IP22. Seen nearby devices. MAC address and key entry. |
| RuuviTags | The added tags and those found nearby, adding, and each tag's name, use, barometer correction and alarms. See RuuviTags. |
| Wi-Fi & weather | The router network and password, weather on or off, fetch interval (10 to 360 min, default 30), forecast range (about 2.5 days), the radius for observation stations (5 to 50 NM, default 25), how many days of weather are kept on the SD card (default 30), and the result of the last fetch with **Update now**. |
| Display & units | Theme, backlight per theme, units (speed, distance, depth, temperature, wind speed), coordinates, heading shown (magnetic or true), time zone. |
| DR calibration | Current DR leg, the error of past legs, and the median error. |
| Logging | Raw N2K capture (off by default), write batch interval, flush to the card, and the free space to keep. |
| Advanced | Every setting that no other section shows, in pages of 30 (for example Depth shown). Also Reset all settings, uptime, and memory. |
| About | Firmware version, build date, the running and the other firmware slot, ESP-IDF version, uptime and free memory, and the **Firmware update...** button (see Firmware update). It also shows the safety statement. |

### Wi-Fi & weather

The display uses the boat's router (for example a 5G router) only for a few seconds per fetch. To set it up:

1. Open **Settings**, **Wi-Fi & weather**. Tap **Change...** on the **Router network** row.
2. Type the network name, tap **Next** (or the password box) and type the password. Tap **Save**. The password is never shown again; to change it, enter the name and password again. **Forget network** removes both.
3. Turn on **Weather from FMI**.

An SD card must be in the display, and the first fetch starts about 30 seconds after GNSS time and position are valid. The **Last fetch** row shows the time, the signal strength, the size and how long it took. The Weather tab has a button for the same **Update now**.

### Reset all settings

**Reset all settings** is under **Advanced**. The display asks you to confirm. The reset puts every setting back to its default. It also clears the Victron MAC addresses and keys, and the pinned NMEA 2000 sources. It cannot be undone. You will have to enter the Victron details again.

## Firmware update

The display is updated over its own Wi-Fi network. You need a laptop or a phone and the file `nav_display.bin` for this display. No internet, marina Wi-Fi or SD card is needed. Nothing is signed: anyone who is at the display, can read its password and has a matching `nav_display.bin` can update it. That is the same protection as the screen itself.

> **Do this at the quay.** Update mode switches navigation, AIS, alarms, NMEA 2000, Victron and logging **off**. It is refused while the boat is moving faster than 1 kn.

### Start

1. Open **Settings**, then **About**.
2. Check **Firmware version**, **Running from** (slot A or B) and **Other slot**.
3. Tap **Firmware update...**. The display refuses with a message in two cases: the boat is underway (SOG over 1 kn), or the running firmware is still being checked after its own update (about 60 s after start).
4. Read the warning and tap **Restart for update**. The display saves your settings, the engine hours and the logs, then restarts.

### Upload

1. The screen now says **UPDATE MODE** in the status bar. It shows a Wi-Fi name `NavDisplay-XXXX`, a password like `K7Q3-MX9P` and the address `http://192.168.4.1`. The password is new every time and appears only on the screen.
2. On the laptop or phone, join that Wi-Fi network with the password (at most 2 devices at once). The device may warn "no internet". Stay connected. A phone may open the page by itself; if not, open `http://192.168.4.1` in a browser.
3. Under **Firmware**, tap the file field and choose `nav_display.bin`. The page shows the size, the version and the build date. If the file is for another project or another chip, the page says so at once and nothing is sent.
4. Tap **Install and restart**. The progress bar moves on the page and on the display. **Do not switch off** while it runs. **Cancel** on the display is disabled during the upload.
5. When it is done, the page says "Update installed" and the display restarts after 3 seconds.

### After the update

The new firmware runs for 60 seconds in a trial. If the display, the navigation loop and the NMEA 2000 task are healthy, it is kept. If the new firmware crashes or is not healthy, the display restarts on its own and the old firmware comes back. **About** then shows the old version. **Settings, Victron keys and engine hours are kept** across updates and rollbacks. Wait about a minute before you start a second update (the display refuses until the trial has ended).

### If something goes wrong

| What you see | What it means |
|---|---|
| "This firmware is for another project / another chip", "This is not an ESP32 firmware file" | You chose the wrong file. Nothing was written. Choose `nav_display.bin` from the nav_display build. |
| "The firmware file is damaged or incomplete" | The upload was cut or the file is broken. The running firmware is untouched. Try again. |
| "The connection was lost" | The Wi-Fi dropped. Move closer, try again. The running firmware is untouched. |
| Power cut during the upload | The old firmware starts again. Nothing is lost. Start the update again. |
| The Wi-Fi name does not appear | Wait 15 seconds after the screen shows UPDATE MODE. Phones may hide networks; refresh the list. |

### Cancel and time-out

Tap **Cancel, back to normal** on the display, or **Finish, back to normal** on the page, to leave update mode without changing anything. If nobody uses the page for **10 minutes**, the display goes back to normal by itself. An upload that is running is never interrupted by the time-out.

### Logs

The update page lists the days on the SD card, newest first. Each file can be downloaded on its own, or the whole day as one ZIP file. The weather files of a day (forecast, waves, station observations, warnings; see Weather) are in the same list as `wx-...` files and in the ZIP in a folder `weather`.

## Logs

The display writes logs to the microSD card in a folder for each day, `log/YYYY-MM-DD/`. The files are:

| File | Content |
|---|---|
| `nav.csv` | Navigation data, once a second. |
| `wind.csv` | Wind data, once a second. |
| `energy.csv` | Victron data, every 10 seconds. |
| `ais.csv` | AIS target updates. |
| `events.csv` | Alarms, GNSS state changes, manual fixes and settings changes. |
| `engine.csv` | Daily engine summary. |
| `climate.csv` | RuuviTags: temperature, humidity, pressure, battery and signal, one line per tag every 5 minutes. |
| `n2k.candump` | Raw NMEA 2000 frames. Only when **Raw N2K capture** is on. |

Each file has a `utc_iso` and an `uptime_ms` column. The logs are written in batches of about 10 seconds. A power cut loses at most about one minute of data. Old days are deleted when the card has less than 10 % free space. Raw capture stops by itself at 500 MB.
