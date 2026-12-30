# ruuvi

RuuviTag support (SPEC section 18, waves 7 R2-R4). Pure C, host-tested; used by `main/app_ruuvi.c`. Not yet tested on the board.

## Format

Data format 5 (RAWv2), https://docs.ruuvi.com/communication/bluetooth-advertisements/data-format-5-rawv2

Input is the BLE manufacturer-specific data including the company id `99 04` (0x0499, little endian),
then 24 bytes big endian. Temperature, humidity, pressure, battery voltage, TX power, movement
counter, sequence and MAC are decoded; acceleration is skipped. Not supported: format 3, Ruuvi Air
(formats 6 and E1), pairing, tag history.

## API

`include/ruu_parse.h`
- `ruu_parse_adv(mfg, len, &data)`: ND_ERR_ARG for NULL, ND_ERR_FORMAT for a wrong company, a format
  byte other than 5 or fewer than 26 bytes. Extra bytes are accepted.
- `ruu_dew_point_k(temp_k, rh)`: Magnus formula, NAN for bad input.

`include/ruu_tab.h`
- 8 configured tags (slots) and 16 nearby tags heard but not configured.
- `ruu_tab_set_slot(slot, mac)` (NULL empties the slot), `ruu_tab_feed(mac, rssi, &data, now)`,
  `ruu_tab_get(slot, &tag)`, `ruu_tab_nearby(list, max, now)`, `ruu_fresh(t, now)`.

## Service (`include/ruu_svc.h`, R3)

`ruu_svc_init/step/adv/add/update/remove/info/count`: applies the saved tags (`set_ruuvi`) to the table and
writes boat data. Outside air tag: `ND_F_AIR_TEMP` + `ND_F_AIR_RH`; cabin tag: `ND_F_CABIN_TEMP` +
`ND_F_CABIN_RH`; barometer: `ND_F_PRESSURE` with its correction. Tests: `test/host/test_ruu_svc.c`.

## History and pressure trend (`include/ruu_hist.h`, R4)

- 7 days of 5-minute averages per slot: temperature, humidity and RAW pressure, int16 (0.01 degC, 0.01 %,
  0.02 hPa). 8 x 3 x 2016 x 2 B = 96768 B static in PSRAM. Every received value goes into the open bucket,
  so stale values are never counted.
- Time base: provisional (uptime) until UTC is known, so graphs and the 3-h change work without GNSS from
  power-on (`app_ruuvi_time_is_utc()` false: show ages, not clock times). The first UTC turns the rings to
  the right buckets (one bucket of rounding); then as the logger rings. Time without data is a gap; a sample
  older than the newest bucket (clock stepped back) is dropped. A slot's history is cleared when the slot
  gets another MAC or is emptied (re-adding a tag starts empty until the next restart reloads the card).
- Read: `ruu_svc_series` / `ruu_svc_range` (pressure with the slot's correction). Points are groups of equal
  length aligned to the clock; the newest one holds the open bucket. Lowest/highest are of 5-min averages.
- 3-h change (`ruu_hist_trend3h`): mean of the newest 3 buckets (15 min) minus the mean of the 3 buckets 3 h
  earlier, from the barometer tag's raw history. Needs data in the open or previous bucket and in at least
  one of the earlier three. `ruu_svc_step` writes `ND_F_PRESSURE_3H` once a minute, else invalidates it.
- `ruu_hist_put` restores old values (SD reload, demo): empty cells only, live data wins.

## Units and limits

- Temperature in kelvin, pressure in pascal, battery in volts, humidity as a fraction 0..1
  (the table limits it to 1.0; the parser returns it as sent).
- "Not available" is NAN, or a cleared `has_*` flag. An n/a field does not overwrite the last good value;
  temperature, humidity, pressure and battery each keep their own time.
- A value older than `RUU_STALE_MS` (3 min) is not fresh (`ruu_fresh`).
- Nearby tags expire after `RUU_NEAR_KEEP_MS` (60 s). When the list is full, an expired entry is
  replaced first, else the weakest one, and only by a stronger tag.
- Movement: the first valid counter is a baseline; any later change (wrap 254 to 0 included) sets
  `moved_at`. "Moved" means a change within `RUU_MOVED_MS` (10 s).
- Time 0 means "never": call with `now > 0`.
- A MAC configured in two slots is updated in both; `feed` returns the lowest slot.

## Storage and threads

Tables and history are static with `EXT_RAM_BSS_ATTR` (PSRAM on the target, plain static on the host).
No malloc in this component (the mutexes come from `nd_port`). The tag table and the history each have one
leaf mutex; every call is short.

## Tests

`test/host/test_ruu_parse.c` (the four official vectors, errors, lengths, dew point) and
`test/host/test_ruu_tab.c` (slots, n/a handling, humidity limit, staleness, nearby list, movement).
`test_ruu_hist.c` covers the history and the trend. Run with `.\tools\test.ps1 -Filter ruuvi`.
