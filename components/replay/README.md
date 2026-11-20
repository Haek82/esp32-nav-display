# replay (T42b)

On-board scenario replay: the PC streams a recorded candump (`tools/scenarios/out/*.candump`) over UART0 (the CH343 port, also the log console) and the board feeds the frames into the normal N2K path. For showing a GNSS jump or an AIS collision on the real screen and for realistic bus load (T41). Off by default (`CONFIG_ND_REPLAY=n`); the component compiles to a stub then.

## Run a scenario (owner)

```powershell
# 1. one-time: build + flash the replay firmware (separate build dir build-replay\, root sdkconfig untouched)
.\tools\serial_replay\build.ps1 -Flash -Port COM8
# 2. stream a scenario (resets the board first, close any serial monitor on COM8)
.\tools\serial_replay\run.ps1 normal_sail
.\tools\serial_replay\run.ps1 gnss_jump_20nm -Speed 10      # fast-forward (clock is scaled, see below)
.\tools\serial_replay\run.ps1 ais_geometries -Duration 600 -Quiet
```

`run.ps1` options: `-Port COM8`, `-Speed 1..` (default 1), `-Duration <scenario s>`, `-Baud 921600`, `-Quiet` (only replay lines, warnings, errors from the board), `-NoReset`. `-TimeNow` (with `-Speed 1`) rebases all absolute times in the frames to the current UTC (`tools/serial_replay/timerebase.py`); `-Loop N` then continues the time from pass to pass. The live simulation with real weather (`run_helsinki.ps1`, image `sdkconfig.replaywx` without the PERF instrumentation, so the weather fetch has the RAM it needs) is described in docs/BUILD.md 3h. To return to the normal firmware: `.\tools\build.ps1 -Flash -Port COM8`.

## Performance instrumentation (T41)

`CONFIG_ND_PERF` (default on in the replay build, `main/app_perf.c`) prints a `PERF` block every 30 s
(`CONFIG_ND_PERF_PERIOD_S`): N2K fps / drops / RX-queue high-water, event-queue drops / high-water, nav-loop
period, lateness and execution time, UI ticks/s, frames/s, render ms per frame, longest `lv_timer_handler`,
page-update time, longest UI loop gap, tick->screen and AWA-frame->screen latency (NF-2), RGB scan-out glitch
counter and VSYNC period (NF-4), internal / DMA / PSRAM free, minimum and largest block, SD logger drops,
errors, raw-capture bytes and the longest batch write; then `PERF-CPU` (per-task % of one core over the
window) and `PERF-STK` (stack bytes never used). `sdkconfig.replay` enables FreeRTOS run-time stats for it.

Text commands, sent before the handshake with `run.ps1 -Cmd "..."`: `PERF PAGE <n>` (show page n, not
persisted), `PERF EXER 1|0` (UI exerciser: next page every 3 s, every Settings section in turn;
`CONFIG_ND_UI_EXERCISE` starts it at boot), `PERF RAW 1|0` (raw N2K capture to `n2k.candump` without the
Settings page), `PERF STAT` (status block now). `run.ps1 -Loop N` sends the scenario N times back to back
(soak tests). In this build the UI schedules its ticks and page updates on real time, not on the
fast-forward clock, so its load is the same as on the boat.

## Design

* `n2k_bus_config_t.virtual_bus = true` starts the n2k RX task and core **without the TWAI driver** (forced listen-only, no TX). `n2k_bus_inject_frame()` puts a frame into the same RX queue the TWAI ISR uses, so the lock, batching, `n2k_core_on_frame`, mapper, AIS callback and bus statistics are exactly the production path. A full queue counts as a dropped frame (`hw.dropped_frames`). The status-bar/LED "N2K alive" comes from fresh N2K-sourced boatdata and works unchanged.
* `main.c init_n2k()` has a small `#if CONFIG_ND_REPLAY` block (virtual bus, `replay_start()`, a probe that reports navcore integrity and the alarm banner).
* UART0 after boot: text at 115200. The PC sends `RPL BAUD 921600 SPEED 10`; the board answers `REPLAY-SWITCH`, switches the baud rate (`uart_set_baudrate`), waits 300 ms and prints `REPLAY-BINARY`. Logs stay readable on the same port (the binary direction is PC to board only). The PC sends `END` (or 5 s without a valid frame) and the board returns to 115200 and prints a `REPLAY-END` summary.
* Frame (19 bytes): `0xA5`, id (u32 LE), dlc (0..8 data, `0x80` END, `0x81` keep-alive), 8 data bytes, scenario time delta in ms (u32 LE), CRC-8 (poly 0x07) over bytes 1..17. The receiver resyncs on `0xA5` after garbage or a CRC error and counts `crc_err`, `junk` bytes and UART FIFO overflows.
* Pacing is done by the PC from the candump timestamps; the board injects on arrival. `--speed N` also scales the application clock: `nd_now_ms()` is wrapped (`-Wl,--wrap=nd_now_ms`, only in the replay build) to run N times faster, so navcore, alarms and registry see scenario time. Caveat: the 1 Hz tasks still run on real time, so at 10x each navcore tick covers 10 s of scenario time and state changes show up up to 10 scenario seconds late.
* The board logs every `CONFIG_ND_REPLAY_STATUS_S` (10) s: scenario time, frames, fps, injected, `q_drop`, `crc_err`, junk, `uart_ovf`, n2k core counters, SOG/HDG/TWS/STW/latitude, integrity state and the top alarm banner; and immediately on every integrity or banner change.

## Files

`include/replay.h` (protocol + API), `src/replay.c`, `Kconfig` (`ND_REPLAY`, `ND_REPLAY_BAUD`, `ND_REPLAY_STATUS_S`), `../../sdkconfig.replay` (overlay with `CONFIG_ND_REPLAY=y`, `CONFIG_UART_ISR_IN_IRAM=y`), `../../tools/serial_replay/` (`stream.py`, `run.ps1`, `build.ps1`).
