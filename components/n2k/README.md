# n2k

NMEA 2000 support. `codec/` is pure C11 (T13, this file); `bus/` (TWAI, address claim, device registry) is added by T21.

## codec (T13)

Pure C, no ESP-IDF headers, no `malloc`. Builds on the PC with `-std=c11 -Wall -Wextra -Werror`.

| Header | Content |
|---|---|
| `n2k_frame.h` | `n2k_id_t`, `n2k_id_decode()` / `n2k_id_encode()` (PDU1/PDU2), `n2k_msg_t` (payload <= 223 bytes) |
| `n2k_fastpacket.h` | `n2k_fp_t` assembler (24 sessions keyed by source + PGN), `n2k_fp_add()`, `n2k_pgn_is_fast_packet()` |
| `n2k_pgn.h` | `n2k_decode()` into the tagged union `n2k_decoded_t`, one struct per PGN, SI units |
| `n2k_name.h` | NAME decode/encode, manufacturer code table |

Typical use (bus layer):

```c
n2k_id_t id = n2k_id_decode(can_id);
n2k_msg_t msg; n2k_decoded_t d;
if (n2k_fp_add(&fp, &id, data, dlc, now_ms, &msg) == ND_OK && n2k_decode(&msg, &d) == ND_OK) {
    switch (d.kind) { case N2K_K_HEADING: ... }
}
```

`n2k_fp_add()` also accepts single-frame PGNs and returns them immediately, so every frame can go through it.

### Decoded PGNs

59904, 60928, 126992, 126993, 126996, 127250, 127251, 127257, 127258, 128259, 128267, 128275, 129025, 129026, 129029, 129038, 129039, 129040, 129041, 129539, 129540, 129793, 129794, 129809, 129810, 130306, 130310, 130311, 130312, 130314, 130316. That is every PGN in SPEC 4.1.

### Conventions

- Not available (all ones, all ones - 1 = "error", and 0x7FFF... / 0x7FFE... for signed fields) becomes `NAN`, or `*_valid == false` for integer fields. A signed field filled with 0xFF is -1, not "n/a".
- Bearings are normalised to [0, 2 pi). Wind angles for the relative references (apparent, true boat, true water) are normalised to (-pi, pi], starboard positive. Ground/magnetic references stay bearings. `n2k_wind_t.angle_relative` says which.
- AIS: length/beam 0 and ship type 0 are "n/a" (AIS convention). An unusable MMSI (0 or 0xFFFFFFFD..FF) gives `ND_ERR_RANGE` with the rest of the struct filled.
- Strings: stop at NUL / 0xFF / `@`, trailing spaces removed, bytes >= 0x80 become `?`. Real devices were seen padding with NUL (Garmin), spaces (Airmar) and 0xFF.
- 129540: up to 20 satellites are stored, plus count, number used, SNR min/max/mean (for check G10).
- 129029: the reference-station list is not decoded (count only).
- Payloads shorter than the canboat length are accepted where trailing fields are optional (missing bytes read as "n/a"); otherwise `ND_ERR_FORMAT`.

### Wind reference (130306, F-WIND-2a)

canboat WIND_REFERENCE: 0 True (ground referenced to North), 1 Magnetic (ground referenced to magnetic north), 2 Apparent, 3 True (boat referenced), 4 True (water referenced). There is no separate "true north" and "true ground", so `N2K_WIND_TRUE_NORTH` (0) covers both. Values 5..7 give `N2K_WIND_REF_NA`.

### Fast packet

Rules: frame 0 always (re)starts the session for its (source, PGN) key; a continuation frame needs the same 3-bit sequence id and the next frame counter, otherwise the session is dropped (`ND_ERR_FORMAT`); a session is dropped when more than 750 ms pass between two frames (checked on every frame passed in); a full table evicts the least recently updated session. `n2k_fp_t.stats` has counters for each case. The fast-packet PGN list is every PGN canboat marks "Fast" (181 PGNs, generated into `src/n2k_fast_pgns.inc`).

### Manufacturer codes (canboat MANUFACTURER_CODE)

| Manufacturer | Code | canboat name |
|---|---|---|
| Garmin | 229 | Garmin |
| Raymarine | 1851 | Raymarine |
| Navico | 275 | Navico |
| Victron | 358 | Victron Energy |
| Actisense | 273 | Actisense |
| Orca | 1151 | Orca Technologies |

Orca is listed in canboat (1151, "Orca Technologies"). Also defined as constants: Airmar 135, Lowrance 140, Furuno 1855, Simrad 1857. The full canboat table (283 entries) is in `src/n2k_mfr_table.inc`. The Orca Core 2 is assumed to send 1151; confirm in M1 with a real address claim.

### canboat reference

Field layouts, resolutions, lookups, fast-packet flags and manufacturer codes come from **canboat v9.2.0**, `docs/canboat.json` at commit `d82b7fbc64cd1ed97ccbc6926ff44bf29e0dbe37` (master, 2026-11-13). `src/n2k_mfr_table.inc` and `src/n2k_fast_pgns.inc` were generated from that file; regenerate them when canboat changes.

Test data: real frames from canboat `samples/candumpSample1.txt` (Garmin GPS 17x, Airmar DST: 126996), `candumpSample2.txt` (B&G ZG100: 126992, 127250, 127251, 127257, 127258, 129025, 129026, 129029, 129539, 129540, 130306) and `candumpSample3.txt` (AIS 129038/129039/129793/129794, 128259, 128267, 128275, 130306, 130311, 59904, 60928), same commit. The expected values were computed by an independent decoder driven by canboat.json. All other PGNs (126993, 129040, 129041, 129809, 129810, 130310, 130312, 130314, 130316 and the NA/negative cases) are built bit by bit from the canboat layouts in the tests. `test/host/n2k_codec_samples.h` is generated; do not edit.

### Tests

`powershell -File tools/test.ps1 n2k` (or compile `test/host/test_codec_*.c` against `codec/src/*.c` as in docs/ARCHITECTURE.md section 3; define `UNITY_INCLUDE_DOUBLE`). Files: `test_codec_frame.c` (id decode, tables), `test_codec_fastpacket.c`, `test_codec_name.c` (NAME, manufacturers, 60928/59904/126996), `test_codec_pgn.c` (navigation and environment PGNs), `test_codec_ais.c`.
