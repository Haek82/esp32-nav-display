# ruuvi

RuuviTag support (SPEC section 18, wave 7 R2). Pure C, host-tested; used by `main/app_ruuvi.c` (R3). Not yet tested on the board.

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

Both tables are static with `EXT_RAM_BSS_ATTR` (PSRAM on the target, plain static on the host).
No malloc in this component (the mutex comes from `nd_port`). Every table call takes one mutex.

## Tests

`test/host/test_ruu_parse.c` (the four official vectors, errors, lengths, dew point) and
`test/host/test_ruu_tab.c` (slots, n/a handling, humidity limit, staleness, nearby list, movement).
Run with `.\tools\test.ps1 ruuvi`.
