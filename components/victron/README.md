# victron

`parse/` (T14, pure C): Victron Instant Readout parser. `ble/` is added by T26.

API: `parse/include/vic_parse.h` (`vic_parse_adv`, name tables, `vic_state_is_charging`)
and `parse/include/vic_aes128.h` (AES-128 encrypt + Victron CTR). Tests are in
`test/host/`.

Input is the manufacturer-specific AD data including the company id:
`E1 02 | 10 | (len, ignored) | model(2) | record type | nonce(2) | key[0] | payload`.
The payload is AES-128-CTR with the counter block = nonce (LE) in bytes 0..1, rest
zero, treated as a 128-bit little-endian counter (as the reference library does).

Record types: 0x02 battery monitor, 0x08 AC charger, 0x0F Orion XS.
Values are SI (seconds, volts, amps, kelvin); `consumed_ah` is Ah and zero or
negative, `soc_pct` is 0..100. "Not available" is NAN (state/error: 0xFF).

## Reference sources

- Victron, "Extra manufacturer data" (wiki.victronenergy.com, rend:ble:extra_manufacturer_data),
  PDF snapshot dated 2022-12-14 as stored in keshavdv/victron-ble:
  `extra-manufacturer-data-2022-12-14.pdf`. Battery monitor and AC charger layouts
  (the AC charger layout is marked "TBD, might change" by Victron); record 0x0F is not in it.
- keshavdv/victron-ble, commit `c721522bee77fdf3b2cf304d5b9afc46e39bffe4` (main, fetched 2026-11-15):
  `victron_ble/devices/{base,battery_monitor,ac_charger,orion_xs,dcdc_converter}.py`
  (bit layouts, CTR use, enum tables) and `tests/test_{battery_monitor,ac_charger,dcdc_converter}.py`
  (sample advertisements and keys, used in the host tests).
- Orion XS (0x0F) layout: reverse engineered, undocumented by Victron. Cross-checked
  between keshavdv/victron-ble `orion_xs.py` and Fabian-Schmidt/esphome-victron_ble
  PR #54 (merge commit `3c355c7d872e2b8d90ad00658e79c3d391c45c60`).
- Known test-data gap: neither source has a real Orion XS advertisement. The Orion test
  uses a synthetic record. Verify against the real device at HW-4.

## Notes

- Current NA for the battery monitor is raw 0x3FFFFF (per Victron doc); the reference
  library's check on the signed value can never trigger.
- Orion XS NA is 0xFFFF for all four analogue fields (per esphome PR #54).
- AES is not constant-time; the key is a user-supplied advertisement key, never logged.

## ble/ (T26)

- `ble/include/vic_map.h`, `ble/src/vic_map.c` (pure C, host-tested): `vic_map_record(slot, rec, rssi, now)`
  writes bd fields with `ND_SRC_BLE(slot)`. SOC is converted to 0..1. NAN and 0xFF state/error
  values are not written (the field goes stale). Starter V only when aux mode = starter. A record
  type that does not match the slot (0 BMV 0x02, 1 Orion 0x0F, 2 IP22 0x08) is rejected
  (`VIC_ERR_TYPE`). Per-slot status (last seen, RSSI, adverts/min, last error) and a list of up to
  8 unconfigured Victron devices (MAC, model id, record type; deduped, oldest evicted).
- `ble/include/vic_ble.h`, `ble/src/vic_ble.c` (target only; compiled since T40, not yet verified against the real devices: HW-4): NimBLE passive scan,
  duplicates allowed, interval 320 ms / window 96.25 ms (30 % duty). `vic_ble_start/stop/reconfigure`.
  The MAC in settings is in text order; NimBLE gives it LSB first, so it is reversed when compared.
