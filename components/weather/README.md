# weather component: FMI open-data reference (task W2)

Research result for SPEC §17 (F-WX-1..8). Everything below was fetched live on 2026-11-19 (about 19:40 to 19:50 UTC) with
`curl -A "nav-display-dev/0.6"`. No firmware code exists yet; W3 (Wi-Fi/HTTPS), W4 (download to SD), W5 (stream parser)
and W6 (UI) are built from this file. Fixtures: `test/host/fixtures/` (list at the end).

## 1. Chosen requests

Four request kinds per fetch (forecast, waves, station observations, warnings; W6a added the observations). No API key. Host names: `opendata.fmi.fi` (forecast, waves) and `alerts.fmi.fi` (warnings).

| # | Purpose | Method | Size per fetch |
|---|---|---|---|
| 1 | Wind/pressure/rain/temperature forecast | WFS stored query `fmi::forecast::meps::surface::point::multipointcoverage` | 14 KB for 72 h |
| 2 | Wave forecast | WFS stored query `fmi::forecast::wam::point::multipointcoverage` | 12 KB for 72 h |
| 3 | Station observations (W6a) | WFS stored query `fmi::observations::weather::multipointcoverage` with a bbox, see 1d | 13-16 KB |
| 4 | Sea warnings | RSS list + one CAP file per sea warning | 6.6 KB + about 40 KB per sea warning |

### 1a. Point forecast (HARMONIE / MEPS)

Stored-query names are still valid in 2026 (checked with `request=describeStoredQueries`, 439 KB, not saved). Both
`fmi::forecast::harmonie::surface::point::*` and `fmi::forecast::meps::surface::point::*` exist and return byte-identical data
(verified by diff, only `timeStamp` differs), model process id in the answer is `harmonie_scandinavia_surface`. Use the `meps` name
(FMI's current name, "Harmonie (MEPS)"); `harmonie` is the older alias and could vanish first.

Example (position 59.95N 24.6E, 72 h, hourly, the six needed parameters; `starttime` = next full UTC hour):

```
https://opendata.fmi.fi/wfs?service=WFS&version=2.0.0&request=getFeature
  &storedquery_id=fmi::forecast::meps::surface::point::multipointcoverage
  &latlon=59.95,24.6&timestep=60
  &starttime=2026-11-19T20:00:00Z&endtime=2026-11-22T20:00:00Z
  &parameters=WindSpeedMS,WindGust,WindDirection,Pressure,Precipitation1h,Temperature
```
(one line in reality, no spaces; `::` and `,` need no escaping.)

Parameters (exact names; unknown name gives HTTP 400, see `error_bad_parameter.xml`):

| Need | Parameter | Unit | Notes |
|---|---|---|---|
| wind speed | `WindSpeedMS` | m/s | 10 m, mean |
| gust | `WindGust` | m/s | |
| direction | `WindDirection` | deg (from), integer-valued ("182.0") | |
| pressure MSL | `Pressure` | hPa | mean sea level |
| 1 h precipitation | `Precipitation1h` | mm | **Not** `PrecipitationAmount`: that one is a slowly varying cumulative-looking value (1.02, 1.11, 1.18, 1.18 ...), not an hourly amount. Verified. |
| air temperature | `Temperature` | deg C | 2 m |

Other available names (default set of the query): `DewPoint GeopHeight HighCloudCover Humidity LowCloudCover MediumCloudCover
PrecipitationAmount Radiation* TotalCloudCover Visibility WindUMS WindVMS`. Without `parameters=` the answer is 21 parameters (about 2.4x larger).

Options:
- `timestep` in minutes (60 is hourly; 180 works, values are then those at the step times). Timesteps count from the start of the ongoing hour.
- `starttime` / `endtime`: ISO-8601 UTC, `YYYY-MM-DDTHH:MM:SSZ`, both inclusive (24 h = 25 hourly rows). Default window: next full hour for 50 h.
- Position: `latlon=lat,lon` (decimal degrees, lat first). Also `place=`, `geoid=`, `fmisid=`, `wmo=`. The nearest model grid point is used; the position echoed in the answer is the requested one. Works at sea.
- **Forecast horizon is only about 66 h from the model run, not 72 h.** Runs are every 6 h (analysis 00/06/12/18Z), published about 3 h later. The run seen at 19:40Z had analysis 15:00Z and valid data to 2026-11-22T09:00Z (+66 h); asking for more returns `NaN` for every parameter after that (11 trailing NaN hours in the 72 h fixture; a 10-day request returns 1074 NaN values). Practical valid range at fetch time is 54..63 h. So "3 days" shows data for about 2.3 to 2.6 days; the UI must handle the NaN tail (mark as "beyond model range"). A longer outlook would need `ecmwf::forecast::surface::point::*` (10 days, not evaluated here).
- Times before the model run start inside the requested window return `NaN` (request from 2026-11-01 gave 7 NaN rows). Times between analysis time and now return the forecast values (hindcast part of the run), so the device may start at `now - 3 h` to get the "model view" of the recent past, which is useful for "measured vs forecast".
- Out-of-area position (for example 45N 30W): HTTP 400 plus an `ExceptionReport` ("No data available", `error_no_data_outside_area.xml`). Same format for bad parameters.

Response sizes in bytes (6 parameters, hourly, 59.95N 24.6E, plain, no compression):

| Format | 24 h (25 rows) | 48 h | 72 h (73 rows) | per row |
|---|---|---|---|---|
| `simple` | 93,470 | 182,736 | 271,936 | 3.7 KB (6 elements of 624 B) |
| `timevaluepair` | 71,845 | 118,775 | 165,639 | 2.3 KB |
| `multipointcoverage` | 9,675 | 11,893 | 14,045 | 0.1 KB (about 60 B of text per row, plus 7 KB fixed header/footer) |
| `simple`, gzip | | | 7,316 (`Accept-Encoding: gzip` is honoured) | |

All 21 default parameters in `simple` for 50 h: 656,523 B. Server sends `cache-control: public, max-age=21600`, so identical requests inside 6 h may be served from cache.

Format comparison for the streaming parser:
- `simple`: one `wfs:member` per (time, parameter): 6 x 73 = 438 members for 72 h, 4 elements of text each. Trivial state machine (`BsWfs:Time`, `BsWfs:ParameterName`, `BsWfs:ParameterValue`), self-describing. 272 KB for 72 h, 20x larger than needed and 3.5 s at 640 kbit/s in the worst case; on 5G it is fine but costs flash wear on SD and parse time.
- `timevaluepair`: one `wml2:MeasurementTimeseries` per parameter, each point `wml2:time` + `wml2:value`. Medium size, ISO times, parameter id only in `gml:id="mts-1-1-WindSpeedMS"` and `om:observedProperty xlink:href=...param=WindSpeedMS`. Not simpler than the other two.
- `multipointcoverage`: **recommended.** 14 KB for 72 h. Layout:
  - `gml:beginPosition` / `gml:endPosition` (inside `om:phenomenonTime`) = requested window, ISO Z.
  - `om:resultTime/gml:TimeInstant/gml:timePosition` = when FMI produced the answer (ISO Z, e.g. `2026-11-19T18:03:54Z`).
  - `om:parameter/om:NamedValue/om:value/gml:TimeInstant/gml:timePosition` (gml:id `analysis-time-1-1`) = **model analysis time** (e.g. `2026-11-19T15:00:00Z`), the forecast's real age. Not available in `simple`.
  - `gmlcov:positions` text: one line per row `lat lon unixtime`, e.g. `59.95000 24.60000  1795118400` (UTC seconds, no ISO parsing needed; 1795118400 = 2026-11-19T20:00:00Z).
  - `gml:doubleOrNilReasonTupleList` text: one line per row, N space-separated numbers in **the order of the `parameters=` list of the request** (6 values: `8.87 12.2 182.0 984.8 0.0 6.9`). Missing = `NaN` (a whole row of `NaN` after the model horizon).
  - `swe:field name="WindSpeedMS"` elements in `gmlcov:rangeType` list the column names, but they come **after** the data (end of file). The parser must rely on the requested order and may verify the names at the end (recommended: reject the file if they differ from the expected list).
  - Parser must tolerate: numbers split across read chunks, leading/trailing whitespace and newlines, the same text node being delivered in several pieces, XML namespaces prefixes as shown (`gmlcov:`, `gml:`, `om:`), CRLF is not used.
  - Row count = number of lines in `gmlcov:positions`; both lists must have the same count (use as consistency check).
  - Peak RAM: the parser keeps one line (< 64 B) plus a 73 x 6 float table (1.8 KB) or writes rows straight to the compact struct.

### 1b. Wave forecast: available (WAM)

`fmi::forecast::wam::point::{simple,timevaluepair,multipointcoverage}` (title "WAM Wave Model Point"). The Baltic WAM, hourly. Parameters (the default set, so
`parameters=` can be omitted but should be given to fix the column order):

| Parameter | Meaning | Unit |
|---|---|---|
| `SigWaveHeight` | significant wave height | m (3 decimals, e.g. 1.209) |
| `WaveDirection` | mean wave direction (from) | deg, integer |
| `WavePeriod` | mean wave period | s, integer |

```
https://opendata.fmi.fi/wfs?service=WFS&version=2.0.0&request=getFeature
  &storedquery_id=fmi::forecast::wam::point::multipointcoverage
  &latlon=60.2,19.3&timestep=60&starttime=2026-11-19T20:00:00Z&endtime=2026-11-21T20:00:00Z
  &parameters=SigWaveHeight,WaveDirection,WavePeriod
```
Sizes: `simple` 72 h = 136,306 B, 48 h = 91,674 B; `multipointcoverage` 72 h = 12,190 B, 48 h = 10,403 B (same structure as 1a; analysis time there was 12:00Z).
Horizon is 66 h from the analysis time (analysis 12:00Z, last valid 2026-11-22T06:00Z; the 72 h fixtures end 14 hours of NaN rows: 14 lines in `multipointcoverage`, 42 values in `simple`). Run interval was not determined (only one run seen, analysis 12Z at 19:45Z). Open sea points work (Gulf of Finland, Åland Sea). A point in Helsinki harbour (60.17N 24.95E) also returned values, so there is
nearest-grid-point behaviour and no land/NaN problem was seen near the coast; an inland point was not tested. Ice cover is not flagged. The query has no max-wave-height parameter in its default set.
Use the same `starttime`/`endtime`/`timestep` rules as 1a. Unit/valid-range checks: the parser should treat a value as missing when it is `NaN`.

### 1c. Sea and gale warnings (CAP, not in WFS)

WFS has no warning query (the stored-query list contains none). FMI publishes warnings as CAP 1.2 (Common Alerting Protocol), host `alerts.fmi.fi`:

| Resource | URL | Size |
|---|---|---|
| RSS list, English | `https://alerts.fmi.fi/cap/feed/rss_en-GB.rss` (also `rss_fi-FI.rss`, `rss_sv-FI.rss`) | 6.6 KB |
| Atom feed with the full CAP inline, English | `https://alerts.fmi.fi/cap/feed/atom_en-GB.xml` (also `_fi-FI`, `_sv-FI`) | 2.73 MB plain, 936 KB with gzip |
| One alert (CAP file) | the `<link>` of an RSS item, e.g. `https://alerts.fmi.fi/cap/2026/11-19/18-18-43Z/2.49.0.1.246.0.0.2026.27886723.<id>.xml` | sea wind 41 KB, sea wave 38 KB, land traffic 143-280 KB |
| History | `https://alerts.fmi.fi/cap/feed/2026/11-19/` (directory listing with timestamped feeds) | |

The feed contains all warnings in effect for the next 0 to 5 days (on 2026-11-19: 8 alerts = 2 yellow sea wind + 1 orange sea wave height + 5 land traffic warnings). A new snapshot appears whenever warnings change (the archive directory shows several per day; last-modified 18:18:45Z; `etag` and `last-modified` are sent, `cache-control: no-cache`, so conditional GET with `If-None-Match` can save the download).

**Recommended procedure (small, no title-language dependence for the decision):**
1. GET the RSS (6.6 KB). English titles of sea items read `Yellow wind warning for sea area: Locally on all sea areas, Sat 2.00 - Sun 0.00` and `Orange wave height warning: Locally on all sea areas, Sat 21.00 - Sun 22.00`. Keep items whose title contains `sea area` or `wave height` (case-insensitive; also accept `sea` as a word to catch other sea types). Land items (`traffic weather warning`, others) are skipped; they are big (143-280 KB) and have no sea polygon.
2. GET each kept `<link>` (about 40 KB each) to the SD card, parse in chunks.
3. Fallback if the RSS title filter ever misses a sea warning: fetch the 2.7 MB Atom feed and treat `<entry>/<content>/<alert>` the same way (same CAP content). Costs about 33 MB/day at a 2 h interval, so only as fallback.

CAP file structure (see `warnings_cap_sea_*.xml`): `<alert>` has `<identifier> <sent> <status>Actual <msgType>Update|Alert|Cancel` and **three `<info>` blocks in the order `fi-FI`, `sv-FI`, `en-GB`, in every file regardless of the feed language**. So English is always available; the parser must skip to `<info>` whose `<language>` is `en-GB`.
Fields to take from the en-GB `<info>`:
- `<event>`: en-GB texts `Wind warning for sea areas` and `Wave height warning`; the language-independent type code is `<eventCode><valueName>profile:cap:https://alerts.fmi.fi/cap/profile/v1.1.0</valueName><value>seaWind</value>`. Seen in the last 2 weeks of archived feeds: `seaWind` (72 alerts), `seaWaveHeight` (6), `trafficWeather` (81). Treat any code starting with `sea` as sea.
- `<severity>` (Moderate / Severe ...), `<urgency>`, `<certainty>`, `<onset>`, `<expires>`: **local time with offset**, e.g. `2026-11-21T02:00:00+02:00` (not Z). Parser must handle `+02:00`/`+03:00` (convert to UTC). `<sent>` is also with offset.
- `<headline>` (shown text), `<description>` (long sentence incl. probability).
- `<parameter>` pairs `valueName`/`value`: `color` (yellow/orange/red), `windIntensity` (m/s, 17 = gale force; "Uom" in the next pair), `waveHeight` (m), `probability` (%), `typicalImpacts` (text).
- `<area>`: `<areaDesc>` (English sea-area name), one or more `<polygon>` lines, `<geocode><valueName>METAREA</valueName><value>B5W</value>`.

**Position to sea area:** use the polygons inside the same alert. Each `<polygon>` is one text line `lat,lon lat,lon ...` (latitude first, comma, WGS-84 degrees; the ring is closed or can be treated as closed). 57 to 146 vertices per area, up to 2.2 KB per line. The point-in-polygon test is a ray cast that runs while the line streams past: no polygon needs to be stored (keep previous vertex and a toggle bit). An area with several polygons (`B3S`, `B4W` have two) is hit if any ring contains the point. If the BEST position lies in no polygon of any sea alert, display "no FMI sea warning for this area". Checked against the archived polygons: 59.95N 24.6E in `B5W`, 60.2N 19.3E in `B4W`, 59.8N 22.5E in `B7E`, 60.0N 21.0E in `B4E`, 63.5N 21.0E in `B2`; 58.0N 20.0E (open Baltic Proper) is in none (FMI warns only its own sea areas); the harbour at Helsinki is probably outside any polygon (not tested).

FMI sea areas (METAREA code, English `areaDesc`), all 11 seen in the archive of 2026-11-05..19; coordinates of the polygons are in the alerts only while a warning is active:

| Code | English | Code | English |
|---|---|---|---|
| B1N | Northern Bay of Bothnia | B4E | Sea of Archipelago |
| B1S | Southern Bay of Bothnia | B4W | Sea of Åland |
| B2 | The Quark (Kvarken) | B5E | Eastern Gulf of Finland |
| B3N | Northern Sea of Bothnia | B5W | Western Gulf of Finland |
| B3S | Southern Sea of Bothnia | B7E | Eastern part of Northern Baltic |
| | | B7W | Western part of Northern Baltic |

An optional shipped table (code, name, vertices; about 1,100 vertices, 9 KB as int32 microdegrees) could name the sea area even when no warning is active ("Gulf of Finland, west: no warnings"); the polygons can be harvested from the archive directory above. Not needed for warnings themselves. Language: English is in every file (`en-GB` info), so the UI can show English headlines, with fi/sv alternatives selectable the same way.

### 1d. Station observations (W6a)

Request (one line, all values verified 2026-11-20; `starttime` / `endtime` are the UTC time floored to 10 minutes, 40 minutes apart, so 5 time steps):

```
https://opendata.fmi.fi/wfs?service=WFS&version=2.0.0&request=getFeature
  &storedquery_id=fmi::observations::weather::multipointcoverage
  &bbox=<minlon>,<minlat>,<maxlon>,<maxlat>&starttime=<now-40min>&endtime=<now>&timestep=10
  &parameters=ws_10min,wg_10min,wd_10min,t2m,p_sea
```

- **bbox** is the square around the BEST position that covers the radius setting (`wx_radius_nm`, default 25 NM): half-height `radius/60` degrees, half-width the same divided by cos(latitude); order is `lon,lat,lon,lat`. Built by `wx_build_obs_url` (`wx_plan.c`). Around Tammisaari (59.973 N 23.437 E, 25 NM): `22.604,59.556,24.270,60.390`.
- **Columns** (request order, names repeated in `swe:field` after the data, validated): `ws_10min` 10 min mean wind m/s, `wg_10min` gust m/s, `wd_10min` direction degrees (from), `t2m` air temperature, `p_sea` sea level pressure hPa. Missing = `NaN`; a station often has NaN wind in some or all steps (pressure only at a few stations).
- **Response size:** 13.6-15.7 KB for 6-7 stations, 1.7 KB when the box holds no station (valid empty `wfs:FeatureCollection numberReturned="0"`). Server answers within a second; HTTP 400 `ExceptionReport` for bad parameters, as for the forecast.
- **How a station is identified.** The data section is a flat list and carries no names. The stations come first, in `om:featureOfInterest/.../gml:MultiPoint`, one `gml:pointMember` each:

  ```
  <gml:Point gml:id="point-100932" ...><gml:name>Hanko Russarö</gml:name><gml:pos>59.77363 22.94868 </gml:pos></gml:Point>
  ```
  The `gml:id` is `point-<fmisid>` (FMI station number), `gml:name` the display name (UTF-8, plain station name without "weather station"), `gml:pos` is `lat lon`. The same names, plus the `geoid`, WMO number and region, are in `target:LocationCollection`; the parser ignores that copy.
- **How positions are joined to names.** The rows of `gmlcov:positions` are `lat lon unixtime`, `ntimes` consecutive rows per station (all times of station 1, then station 2, ...), `lat lon` printed with the same 5 decimals as `gml:pos`. The parser matches a row group to a station by that position (rounded to 1e-5 degrees), not by order; the rows of one station must be contiguous (else `WX_ERR_FORMAT`). The tuple list has the same row order and count; tuple row `i` belongs to position row `i`.
- **Which value is shown.** Per station and per field the LATEST time step that has a valid value, with its time (a station may have NaN wind in the last step but a value 10 minutes earlier; the fields are independent). A station without any valid wind value (`ws`, `wg` and `wd` all NaN in all steps) is not listed (it still takes one of the 12 slots while selecting the nearest, see Parser API). Observation age on the page = now - `obs_utc`; FMI delivers 10 minute values about 10 minutes late, so 10-30 min is normal.
- **Fixtures:** see section 8. At Tammisaari the 25 NM circle holds 6 stations, 4 of them with wind; Hanko Tvärminne, Lohja Porla and Salo Kärkkä report only temperature/pressure.

### 1e. Nearest area when no warning area contains the position (F-WX-1a)

FMI warns only its 11 open-sea areas (1c); the Tammisaari area is outside every polygon (5.7 km from B5W, Western Gulf of Finland, in the archived warning `warnings_cap_sea_wind_b5w_b7e.xml`). While a polygon line streams past, the parser also keeps the minimum distance from the position to the polygon edges (flat local projection around the position, 111.195 km per degree of latitude, longitude scaled by cos(latitude); the error at 15 km is far below 1 %). Per area the minimum over its rings (0 when inside), per warning the minimum over its areas: `wx_cap_t.near_km`, `near_metarea`, `near_name` (-1 / empty when the file has no sea polygon).

Rule (`wx_warn_select`, used by the service and by `app_weather_get`):
1. If the position is inside an area of at least one warning, only those warnings are shown (`relevant`, `near_km == 0`); nearest areas are ignored.
2. Otherwise the area closest to the position over all warnings is the nearest area. If it is within `WX_NEAR_KM` = 15 km, the warnings that contain that area (same METAREA, distance <= 15 km) are shown with `nearest = true` and the distance. Otherwise nothing is shown ("no FMI sea warning for this position").
The service saves every sea warning file that is a hit or has an area within 15 km as `warn-HHMM-N.xml`; the choice is made again when the snapshot is copied (after dropping expired warnings), so a hit that expires lets the nearest-area rule apply.

## 2. Licence and attribution

- Licence: **Creative Commons Attribution 4.0 International (CC BY 4.0)** for FMI open data (https://en.ilmatieteenlaitos.fi/open-data-licence, https://creativecommons.org/licenses/by/4.0/). The warning feeds state it too: "Copyright Finnish Meteorological Institute. Licensed under Creative Commons BY 4.0". The older WFS capabilities text (licence of 1.7.2014) still says: name the producer and the retrieval date, and note if the data were adapted.
- Required: name the source (producer), give the retrieval date, state if the data were modified, link to the licence. Exact FMI wording is not prescribed; text for the Weather page (also in the forecast log download README):

  `Weather data: Finnish Meteorological Institute (FMI) open data, CC BY 4.0 (creativecommons.org/licenses/by/4.0), retrieved <YYYY-MM-DD HH:MM UTC>. Values reformatted for display.`

  Short form for the footer line: `Source: Finnish Meteorological Institute, CC BY 4.0, <date>`. Do not suggest FMI endorses the product. Forecasts are guidance only (F-WX-8); FMI warnings are shown as FMI texts.
- Services: the licence also forbids "malicious use" of the download service.

## 3. Rate limits, key, headers

- **No API key**, no registration for opendata.fmi.fi or alerts.fmi.fi (FMI dropped the key requirement; verified by successful anonymous requests). A `fmi-apikey` header is listed in the `Vary` header but is not needed.
- Limits shown in response headers on 2026-11-19: `x-5min-ratelimit-limit: 1000`, `x-day-ratelimit-limit: 50000`. The FMI manual page states 20,000 requests/day for the download service and a combined 600 requests per 5 minutes. The nav display needs 3 + N requests per fetch every 2 h, far below both. Rate-limited answers presumably return HTTP 429 (not provoked); treat 429/5xx with back-off (W3).
- User-Agent: none required; a generic one is polite: `nav-display-dev/0.6` (no personal data, no email). Contact for problems: avoin-data@fmi.fi.
- Responses are `Content-Type: text/xml; charset=UTF-8`; HTTP/1.1; `Accept-Encoding: gzip` honoured (forecast) and chunked transfer for the feed. Without the header the server sends plain text. Chunked encoding means `Content-Length` is not always known on the alerts host: do not rely on it for progress.

## 4. Time handling for the parser

- Forecast/wave `simple` and `timevaluepair` times: `YYYY-MM-DDTHH:MM:SSZ` always 20 characters, UTC, whole hours with `timestep=60`. `multipointcoverage` uses Unix seconds (UTC) in `gmlcov:positions` and ISO Z in the header fields.
- Warning times (`sent`, `onset`, `expires`, RSS pubDate in RFC-822 GMT, feed `<updated>` in Z): CAP times carry an offset (`+02:00` winter, `+03:00` summer). Convert with the offset, not an assumed zone.
- Missing values: the literal `NaN` (also in `simple`, `timevaluepair`, `multipointcoverage`). Never an empty element. Check `isnan` or compare the token before `strtof`. A whole row of NaN appears after the model horizon (see 1a).
- starttime: the device knows UTC only from GNSS. It computes `floor_to_hour(gnss_utc) - k hours` (k = 0 for forecast only, 3 for "model view of the past") and `endtime = start + range` (range up to 66 h is useful), formats `%04d-%02d-%02dT%02d:00:00Z` and sends both explicitly. No dependence on the device clock being right to the minute; if GNSS time is not valid yet, do not fetch (or omit `starttime`/`endtime`; the server then returns about 50 h from its own current hour, and the real times are in the answer anyway). The answer's own `timeStamp="2026-11-19T19:39:49Z"` attribute on `wfs:FeatureCollection` and the HTTP `Date` header give server UTC; they may be used to detect a grossly wrong GNSS-derived clock, but this is not required (owner decision: no NTP).
- Store times as UTC seconds. The Weather page converts for display only.

## 5. TLS

- `opendata.fmi.fi`: leaf `CN=opendata.fmi.fi` (O=Ilmatieteen Laitos), issuer `GEANT TLS ECC 1`, then `HARICA TLS ECC Root CA 2021` (cross-signed by `Hellenic Academic and Research Institutions ECC RootCA 2015`). TLS 1.3, `TLS_AES_256_GCM_SHA384`.
- `alerts.fmi.fi`: leaf `CN=*.fmi.fi`, issuer `GEANT TLS RSA 1`, root `HARICA TLS RSA Root CA 2021` (cross-signed by `Hellenic Academic and Research Institutions RootCA 2015`). TLS 1.3, `TLS_AES_128_GCM_SHA256`.
- Both roots (`HARICA TLS RSA/ECC Root CA 2021`) and both 2015 roots are in ESP-IDF v5.5.4's `components/mbedtls/esp_crt_bundle/cacrt_all.pem`, so the standard bundle (`esp_crt_bundle_attach`) works. The ECC chain needs mbedTLS ECC curves enabled (P-256/P-384, normally on). Note the ECC certificate on opendata and RSA on alerts: the bundle must keep both.
- Plain HTTP: `http://opendata.fmi.fi/wfs` answers HTTP 400 (not redirected), `http://alerts.fmi.fi/...` redirects (302) to https. Use HTTPS only.

## 6. Parser design notes (for W5)

- Forecast: read `multipointcoverage`, keep per-row `unixtime` (positions lines, 3 numbers each) and the 6 values (tuple lines); join by row index. Output struct: analysis time (ISO to epoch), N rows, 6 floats (or int16 tenths) per row, NaN flags.
- Waves: same, 3 columns.
- Warnings: SAX-style, skip until `<language>en-GB</language>`, collect `severity`, `onset`, `expires`, `headline`, `parameter` pairs (`color`, `windIntensity`, `waveHeight`), `eventCode` value, and per `<area>` the `areaDesc`, `METAREA` and the ray-cast result for the BEST position.
- Truncated input (connection cut): the parser must report error and the caller keeps the last good file (F-WX-3). Truncation fixtures exist for `simple` and `multipointcoverage`.
- `simple` fixtures are included for tests and as the fallback format (self-describing, handy for debugging with `curl`); the production request is `multipointcoverage`.

## 7. Open points

1. The model horizon is about 66 h (54..63 h at fetch time), not 72 h. SPEC §17 "forecast range (default 3 days)" and Settings should say "up to about 2.5 days"; consider `ecmwf::forecast::surface::point::multipointcoverage` for days 3 to 10 (separate task, not evaluated, parameter names differ).
2. `Precipitation1h` for 1 h rain; do not use `PrecipitationAmount`.
3. `multipointcoverage` columns follow the request order; the column names arrive after the data. Validate at the end.
4. Which other sea warning types FMI issues in winter (icing, water level) was not observable on 2026-11-19; only `seaWind` and `seaWaveHeight` were seen. The RSS title filter `sea area`/`wave height` might miss new types: the Atom feed fallback or a broader filter (`sea`, `water`, `ice`) is cheap insurance. The parser should accept any `<info>` whose `eventCode` begins with `sea`.
5. The feed contains only open-sea areas (11). Inshore, archipelago and harbour positions can fall outside every polygon. Decided (owner, mockup v0.7): use the nearest area within 15 km, marked "nearest area" (section 1e); beyond 15 km show "no sea warning".
6. gzip (936 KB vs 2.7 MB for the Atom feed; 7 KB vs 272 KB for `simple`) needs inflate on the device; unnecessary with the chosen small requests.
7. Rate-limit response code and exact behaviour of the licence's "retrieval date" requirement: attribution above includes the date; FMI does not publish an exact wording.
8. WAM horizon, run times and behaviour at inland points were observed only once (one run); re-check when W4 has real logs.
9. `fmi::forecast::meps::*` could be renamed again (FMI changed names before: `harmonie` to `meps`). Keep the query name in one constant and log HTTP 400 `ExceptionReport` text on failure; re-run `describeStoredQueries` if it ever occurs.

## 8. Fixtures (`test/host/fixtures/`, all fetched unmodified except `derived_*`)

| File | What |
|---|---|
| `forecast_simple_gulf_of_finland_24h.xml` | 93,470 B, 59.95N 24.6E, `simple`, 6 params, 25 h |
| `forecast_simple_gulf_of_finland_72h.xml` | 271,936 B, same, 73 h, 66 NaN values (trailing hours beyond the model) |
| `forecast_simple_aland_48h.xml` | 182,735 B, 60.2N 19.3E, 49 h, no NaN |
| `forecast_timevaluepair_gulf_of_finland_24h.xml` | 71,845 B |
| `forecast_mpc_gulf_of_finland_72h.xml` | 14,045 B, recommended format, 11 all-NaN rows at the end |
| `forecast_mpc_aland_48h.xml` | 11,897 B |
| `waves_simple_gulf_of_finland_72h.xml`, `waves_simple_aland_48h.xml`, `waves_simple_helsinki_harbour_6h.xml` | 136,306 / 91,674 / 11,717 B, WAM `simple` |
| `waves_mpc_gulf_of_finland_72h.xml`, `waves_mpc_aland_48h.xml` | 12,190 / 10,403 B, WAM `multipointcoverage` |
| `warnings_feed_rss_en-GB.rss`, `warnings_feed_rss_sv-FI.rss` | 6,616 / 6,475 B, feed at 2026-11-19T18:18Z with 2 sea warnings in it |
| `warnings_cap_sea_wind_yellow.xml` | 41,013 B, yellow sea wind warning, 6 areas (B4W, B1S, B3S, B2, B3N, B7W), fi/sv/en infos |
| `warnings_cap_sea_wave_orange.xml` | 38,305 B, orange wave height warning, 5 areas (B4W, B3S, B3N, B7E, B7W) |
| `warnings_cap_land_traffic.xml` | 143,031 B, land warning (negative case, no METAREA) |
| `warnings_cap_sea_wind_b5w_b7e.xml` | 18,077 B, W6a: ONE archived alert (https://alerts.fmi.fi/cap/2026/11-18/03-05-18Z/..., yellow wind warning for the Western Gulf of Finland and the Eastern part of Northern Baltic, areas B5W and B7E). Tammisaari 59.973 N 23.437 E is 5.7 km outside B5W, 59.95 N 24.6 E is inside it |
| `obs_tammisaari_25nm.xml` | 15,529 B, W6a, fetched 2026-11-19 22:55 UTC, bbox 22.602,59.556,24.272,60.390 (the 25 NM box; 7 stations of which 6 within 25 NM of 59.973 N 23.437 E, 4 with wind; several stations have NaN in some or all steps) |
| `obs_gulf_of_finland_25nm.xml` | 12,753 B, W6a, bbox 23.2,59.183,25.8,60.017 around 59.6 N 24.5 E (5 stations, 2 of them within 25 NM; sea position with few stations; Mäkiluoto, Bågaskär, Porvoo Kalbådagrund are lighthouse/rock stations) |
| `obs_open_sea_empty.xml` | 1,736 B, W6a, bbox over the open Baltic around 59 N 21 E: valid empty FeatureCollection (`numberReturned="0"`) |
| `derived_obs_truncated.xml` | DERIVED: `obs_tammisaari_25nm.xml` cut 200 bytes into the tuple list |
| `derived_obs_last_row_nan.xml` | DERIVED: last time step of the first station (Hanko Russarö) set to `NaN 7.3 NaN 6.0 NaN`, to test "latest valid value per field" |
| `error_bad_parameter.xml`, `error_no_data_outside_area.xml` | 692 / 757 B, HTTP 400 `ExceptionReport` |
| `derived_forecast_simple_nan_6h.xml` | DERIVED from the 24 h simple fixture: first 36 members, every 5th member's value replaced by NaN (7 NaN) |
| `derived_forecast_simple_truncated.xml` | DERIVED: 24 h simple file cut inside the 40th `ParameterValue` (just after the opening tag) |
| `derived_forecast_mpc_truncated.xml` | DERIVED: Åland 48 h `multipointcoverage` cut inside the tuple list |

Not saved because too large: the full Atom feed (2.7 MB; reproduce with the URL in 1c) and the 439 KB `describeStoredQueries`.
The 72 h `simple` fixture (272 KB) is under the 500 KB limit; no reduced copy was needed (the 24 h file serves as the small one).

## 9. Parser API (task W5: `wx_parse.h`, `src/wx_parse.c`)

Pure C11, no malloc, no recursion, no ESP-IDF. Streaming: the caller reads the saved file in chunks of any size
(1 byte to the whole file; the tests use 1, 7, 64, 512 and whole) and feeds them; the XML is never held in RAM.
Handles tokens and text nodes split at any byte, CRLF, whitespace, comments, processing instructions, CDATA,
entities (`&amp; &lt; &gt; &quot; &apos; &#N; &#xH;`, decoded to UTF-8) and namespace prefixes (matched on the local name).
Only the `multipointcoverage` format is supported; the `simple` and `timevaluepair` fixtures fail cleanly (not OK).

```c
wx_parser_t p;                                   /* 2984 bytes, put it in a static or a task stack */
wx_parser_init(&p, WX_KIND_FORECAST, 0, 0);      /* WX_KIND_FORECAST | WAVES | CAP | RSS | OBS; lat/lon for CAP and OBS */
wx_parser_set_radius_nm(&p, 25.0f);              /* OBS only (default 25), before the first feed */
while ((n = read(f, buf, 512)) > 0) if (wx_parser_feed(&p, buf, n) != WX_OK) break;   /* first error is sticky */
wx_status_t st = wx_parser_finish(&p);           /* WX_OK only for a complete, consistent file */
const wx_series_t *s = wx_parser_series(&p);     /* or wx_parser_cap / wx_parser_rss / wx_parser_obs; NULL unless st == WX_OK */
```

Results live inside the parser (a union, valid until the next `wx_parser_init`); copy what you need to keep
(`wx_series_t` is plain data, 1484 bytes).

| Kind | Result | Content |
|---|---|---|
| `WX_KIND_FORECAST` | `wx_series_t` | `analysis_utc`, `n` rows (<= 73), per row `t` (UTC s), `v[6]` as int16 x `scale[col]` (wind, gust, pressure, rain, temp x10; direction x1), `missing` bitmap (NaN or int16 overflow). Index constants `WX_FC_*`; `wx_series_value(s,row,col)` gives a float or NAN. |
| `WX_KIND_WAVES` | `wx_series_t` | 3 columns `WX_WV_*`: height x100 (m), direction x1, period x10 (s). |
| `WX_KIND_CAP` | `wx_cap_t` | en-GB info only: `near_km` / `near_metarea` / `near_name` (nearest area, 0 when inside, -1 without sea polygons, see 1e; `nearest` is set by the service, not the parser), `relevant` (sea warning and the position lies in >= 1 area polygon), `sea`, `event_code`, `severity`, `color`, `wind_ms` / `wave_dm` (-1 if absent), `onset_utc`, `expires_utc` (offsets converted), `headline` (128 bytes, cut on a UTF-8 boundary), `n_areas`, hit areas `hit[]` (METAREA + English name, up to 4, `n_hit_total` counts all). Non-sea event codes and areas without METAREA never make a warning relevant. |
| `WX_KIND_OBS` | `wx_obs_t` | Station observations (1d), at most `WX_OBS_MAX` = 12 stations nearest first within `radius_nm` of the position given at init: per station `name` (31 bytes, UTF-8 safe cut), `fmisid`, `lat`, `lon`, `dist_nm`, `bearing` (deg true, position to station), `v[5]` (ws, wg x10 m/s; wd deg; temp, pressure x10) with `t[5]` (UTC s of the step the value comes from) and `missing` bitmap, accessors `wx_obs_has` / `wx_obs_value` (float, NAN when missing). `n` = listed, `n_total` = stations inside the radius with wind (the parser follows the first 64 stations inside the radius; more are ignored), `obs_utc` = newest value time, `radius_nm`. Stations without any wind value are dropped. An empty `FeatureCollection` is OK with `n == 0`. Per station at most `WX_OBS_ROWS` = 8 time steps (else `WX_ERR_TOO_MANY`), rows of a station contiguous (else `WX_ERR_FORMAT`), `swe:field` names must be the five columns (else `WX_ERR_FORMAT`). |
| `WX_KIND_RSS` | `wx_rss_t` | `link[]` (<= 6, 168 bytes each) of items whose title contains the word "sea" (case-insensitive; this includes "sea area") or "wave height"; `n_total` counts all matches, links longer than the buffer are skipped (`n_skipped_long`), never truncated. |

Errors (`wx_status_t`): `WX_ERR_TRUNCATED` (file ended before the root element closed: keep the last good file, F-WX-3),
`WX_ERR_EXCEPTION` (HTTP 400 ExceptionReport, any kind; first `ExceptionText` in `wx_parser_error_text()`, 96 bytes),
`WX_ERR_XML`, `WX_ERR_FORMAT` (missing analysis time or positions, `swe:field` names not the expected columns),
`WX_ERR_ROWS` (positions and tuple row counts differ, or ragged rows), `WX_ERR_TOO_MANY` (> 73 rows), `WX_ERR_VALUE`
(bad number or time), `WX_ERR_NO_EN` (CAP without en-GB info). `wx_status_str()` gives a log text. Nothing is
reported as OK while any check fails, so a partial file never produces a result.

Notes for callers:
- Pass the BEST position in decimal degrees, latitude first. The ray cast runs over the `lat,lon lat,lon ...` text while it streams past; no polygon is stored.
- Row `t` is taken from `gmlcov:positions` (3rd number), values by index from the tuple list; the column order is the request order (parameters list in 1a/1b). The column names after the data must match exactly.
- The 11 trailing all-NaN rows of the 72 h forecast arrive as rows with `missing == 0x3F` (waves: `0x07`); the UI decides how to show "beyond model range".
- Memory: `sizeof(wx_parser_t)` = 2984 bytes (limit 8192; W6a: observation result and working tables, `wx_obs_t` 1020 bytes, `wx_cap_t` 436, `wx_series_t` 1484). Heap use: none.
- Helper `wx_geo_dist_bearing(lat1, lon1, lat2, lon2, &nm, &deg)`: haversine distance (NM) and initial bearing; `wx_plan.h`: `wx_obs_window`, `wx_obs_bbox`, `wx_build_obs_url`, `wx_warn_select`.
- The CAP `<info>` language is read first in every FMI file; fields before `<language>` in an info would be missed (not the case in FMI files).
- DOCTYPE internal subsets are not parsed (skipped to the first `>`); FMI files have none.
- Host tests: `test/host/test_wx_parse.c` (all fixtures at 5 chunk sizes with identical results, truncations at many cut points, synthetic edge cases; W6a: observation fixtures, radius filter, sorting, NaN in the last row, empty and truncated files, 20 and 70 synthetic stations, UTF-8 names, nearest-area distances incl. the Tammisaari/B5W case and edge geometry) and `test_wx_plan.c` (observation window, bbox, URL, file name, meta keys, `wx_warn_select`).
