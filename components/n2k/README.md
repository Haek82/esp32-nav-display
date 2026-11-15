# n2k

NMEA 2000 support. `codec/` is pure C11 (T13, this file); `bus/` (T21: device registry, address claim, statistics, PGN monitor, mapper, TWAI driver) is described below.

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


## bus (T21)

Pure C in `bus/src/n2k_{encode,registry,node,stats,monitor,mapper,core}.c` (host-tested, listed in `host_sources.cmake`); the platform layer is `bus/src/n2k_twai.c` (target only). All pure modules take `now` as a parameter and never allocate.

| Header | Content |
|---|---|
| `n2k_encode.h` | `n2k_can_frame_t`, fast-packet splitter, encoders for 59904, 59392, 60928, 126464, 126993, 126996 |
| `n2k_registry.h` | Device registry keyed by NAME (64 devices): `n2k_reg_on_message/on_claim/on_product_info`, `n2k_reg_tick`, expected-device list, `n2k_reg_guess_text` |
| `n2k_node.h` | This display as a node: claim state machine, ISO request responses, heartbeat, "ask everyone" |
| `n2k_stats.h` | frames/s, bus load estimate, error / bus-off / dropped counters (F-N2K-1) |
| `n2k_monitor.h` | PGN monitor: last message per (PGN, source), rate, raw payload, text formatter (F-N2K-5) |
| `n2k_mapper.h` | `n2k_decoded_t` to `bd_set()`; AIS callback |
| `n2k_core.h` | Pipeline that ties it together: `n2k_core_on_frame(can_id, data, dlc, now)` and `n2k_core_tick(now)`. About 170 KB: place it in PSRAM |
| `n2k_twai.h` | Target only: `n2k_bus_init()` and friends |

### Registry (F-N2K-2/3/4/7)

- Index = stable handle: use `ND_SRC_N2K(index)` as the boat-data source. A device heard before its address claim gets a provisional entry (by address); the claim promotes the same entry, so the index does not change. If the claim shows that the NAME is already known (the device moved), the provisional entry is dropped and its slot can be reused by another device later.
- Address change by NAME: `ND_EV_N2K_ADDRESS_CHANGED` (a = index, b = old address, c = new address). A device that loses its address to another one has address 254 until it claims again.
- States at `n2k_reg_tick(now)`: online, silent (no message for more than 10 s), gone (more than 60 s). `ND_EV_N2K_DEVICE_GONE` once per transition (a = index, b = expected-list index or -1, c = 1 if critical). `ND_EV_N2K_DEVICE_NEW` when an entry is created.
- Per device: PGN set (sorted, up to 40), per-PGN count/rate/interval, messages/s, last heard, product info, decoded NAME. Rates use a 2 s window.
- Expected devices (F-N2K-7): `n2k_reg_set_expected()` takes entries matched by NAME, manufacturer code and/or model-id prefix (from 126996, case-insensitive). A callback reports `missing = true` when a matched device is gone, or when none was heard 60 s after the list was set (reg index -1), and `missing = false` when it is back. The device list of SPEC 2.4 is not hard-coded because the model strings are not verified: the settings layer supplies them (for example mfr 1151 critical for the Orca, mfr 229 + prefix "GST" for the GST 43).
- `n2k_reg_guess_text()`: "0x05 - sends 127257, 129025... (Orca Core 2?)" from the PGN set (F-N2K-3).

### Own node (SPEC 4.1, F-N2K-3)

- NAME: marine industry group (4), device class 120 (Display), function 130, arbitrary-address capable, preferred address 0x80, unique number from the config. The manufacturer code defaults to 2047, an unregistered placeholder: set a real one in `n2k_node_config_t` if you have one.
- Claim: send 60928, wait 250 ms, then the address is ours. Another claim for our address: the lower NAME wins. We win: claim again (defend). We lose: take the next address in 128..247 not seen in a claim and claim it; no free address, or not arbitrary-capable: "cannot claim" (60928 from address 254), after which only a request for 60928 is answered (again from 254).
- Answers (to requests addressed to us or global): 60928 claim, 126996 product info (fast packet, 134 bytes), 126464 transmit and receive PGN lists, 126993 heartbeat. An addressed request for any other PGN gets a NAK (59392). Heartbeat 126993 every 60 s (priority 7), the first one when the claim completes.
- "Ask everyone": `n2k_node_request_all()` sends 59904 for 60928 and 126996 to 255. It runs automatically once when the address is claimed (`request_all_on_claim`) and from the "Request device info" button (`n2k_core_request_device_info()` / `n2k_bus_request_device_info()`). `n2k_node_request(dest, pgn)` asks one device.
- **NF-8:** all transmissions pass through one function that refuses to call the transmit callback in listen-only mode (it counts `tx_blocked`). Listen-only is the config default. Tests drive every entry point with conflicting claims and requests and check that no frame is produced.
- Nothing but claim, requests, acknowledge, product info, PGN lists and heartbeat is ever sent. No navigation data.

### Statistics (F-N2K-1)

Bits per extended frame = 67 + 8 * dlc + a stuffing estimate (about 1 bit in 15 of the stuffable part): 138 bits at 8 data bytes, so 250 kbit/s is full at about 1800 frames/s (NF-3). `load_pct` and `fps` cover the last full 1 s window, RX and TX together. The platform layer copies cumulative counters with `n2k_stats_set_hw()`: controller state, REC/TEC, bus errors, bus-off events, frames dropped by this display.

### Monitor (F-N2K-5)

192 entries keyed by (PGN, source), with count, rate, last interval, priority, destination, the full raw payload (up to 223 bytes, reassembled for fast packets) and `fast_packet` / `decodable` flags. Undecoded PGNs are listed raw only. `n2k_mon_format()` gives text in display units ("angle 90.0 deg speed 20.0 kn (apparent)"), `n2k_mon_hex()` the payload. Fast-packet reassembly counters are in `core.fp.stats`.

### Mapper

NAN values are never written. Routing:

| Message | Fields |
|---|---|
| 130306 apparent | AWA, AWS |
| 130306 true (boat) / true (water) | TWA_EXT, TWS_EXT |
| 130306 true (ground, north) | TWD_EXT, GWD_EXT, GWS_EXT |
| 130306 magnetic (ground) | GWS_EXT only (a magnetic bearing is not stored as a true one) |
| 127250 magnetic / true | HDG_MAG / HDG_TRUE_SENSOR; DEVIATION_SENSOR and VARIATION_SENSOR if present |
| 127251, 127257, 127258 | ROT; ROLL + PITCH (yaw ignored); VARIATION_SENSOR |
| 128259, 128267, 128275 | STW; DEPTH_TRANSDUCER + DEPTH_OFFSET_SENSOR; LOG_TOTAL + LOG_TRIP |
| 129025, 129026, 129029, 129539, 129540 | GNSS_LAT/LON; SOG and COG (COG only if the reference is true); lat/lon, FIX_TYPE, SATS, HDOP, PDOP, ALT, UTC; HDOP; SATS_VIEW, SNR_MIN/MAX |
| 126992, 129793 | N2K_SYS_UTC; AIS_BASE_UTC |
| 130310, 130311, 130312, 130316, 130314 | temperature source 0 (sea): WATER_TEMP, 1 (outside): AIR_TEMP, others ignored; PRESSURE from 130310, 130311 and atmospheric 130314 |
| 129038, 129039, 129040, 129041, 129793, 129794, 129809, 129810 | not fields: `n2k_ais_fn` callback (`n2k_core_config_t.ais_fn`) with the decoded message and `ND_SRC_N2K(index)` |

### Target layer (`n2k_twai.c`)

Uses the ESP-IDF 5.5 **new TWAI driver** (`esp_driver_twai`: `esp_twai.h`, `esp_twai_onchip.h`, `twai_new_node_onchip()`), the same API family as `components/board/src/brd_can.c`. The legacy `driver/twai.h` is still in IDF 5.5.4, but the two driver families must not be mixed in one image. Integration must call `brd_can_select(true)` and stop the board helper (`brd_can_listen_stop()`) before `n2k_bus_init()`. The bus layer does not assume the helper ran and creates its own node (250 kbit/s, sample point 80 %, GPIO20 TX / GPIO19 RX).

- The ISR callback `on_rx_done` (IRAM) reads the frame with `twai_node_receive_from_isr()` and pushes it to a FreeRTOS queue (default 256 frames, minimum 64, NF-3). A full queue counts `dropped_frames`. The RX task (priority 10, 6 KB stack) drains it into `n2k_core_on_frame()` under the bus mutex and calls `n2k_core_tick()` at least every 50 ms.
- TX: the driver queues pointers, so frames live in a static pool of 32 slots that `on_tx_done` frees. Only the RX task transmits (the core calls the TX callback). Other tasks send commands (`n2k_bus_request_device_info()`, `n2k_bus_set_listen_only()`).
- Bus-off: `on_state_change` counts bus-off events. The task calls `twai_node_recover()` 250 ms after bus-off and every 250 ms until the node is active again.
- A run-time mode switch deletes and re-creates the node (listen-only is a creation-time flag).
- `n2k_bus_set_raw_hook()` gives the candump recorder every received frame (and sent frames with `tx = true`), type `n2k_raw_frame_t` in `n2k_core.h`. The hook runs in the RX task and must not block.
- Other tasks read registry / monitor / statistics between `n2k_bus_lock()` and `n2k_bus_unlock()`.
- Recommended in the root `sdkconfig.defaults` (not owned by T21): `CONFIG_TWAI_ISR_CACHE_SAFE=y` (the callbacks are `IRAM_ATTR`), so reception continues while flash is written (NF-4).
- **`n2k_twai.c` was written without being compiled** (the root build only builds a restricted set of components). The API calls were checked against `C:\esp\v5.5.4\esp-idf\components\esp_driver_twai`. Expect small fixes in the first full build. It is the only file in `bus/` that is not in `host_sources.cmake`.

### Bus tests

`test/host/test_bus_registry.c`, `test_bus_node.c`, `test_bus_stats.c`, `test_bus_monitor.c`, `test_bus_mapper.c`, `test_bus_core.c` (pipeline with real canboat frames, AIS callback path, listen-only silence, address-conflict flow). Shared helpers are in `n2k_bus_test_util.h`.
