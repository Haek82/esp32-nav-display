# T41 progress notes (performance / load / soak)

Resume point for T41 if the work is cut off. Newest state at the top of each section.

## Status (2026-11-16 23:45) - DONE

- All fixes in the working tree (not committed). Normal firmware (build-int, root sdkconfig with
  RESTART_IN_VSYNC off) flashed on COM8 and boots cleanly with the SD card: boot 492 ms, PSRAM free
  1.51 MB, internal free 60 KB, scan-out monitor on, panel ISRs on core 1, no errors.
- 15.5-min soak at 20x with the UI exerciser: 8 scan-out glitches, 0 frames with flipped parity
  (the picture never stayed shifted), 0 N2K drops, no reboot, PSRAM min flat (1,437,432 -> 1,436,028 B).
- Replay build: `tools\serial_replay\build.ps1 -Flash -Port COM8`, then run.ps1 as below.

## Findings and fixes

1. **Display drift (NF-4), root cause found.** IDF 5.5.4 RGB driver with bounce buffers: the GDMA EOF
   ISR picks the bounce buffer to refill as `bb_eof_count % 2`; one frame = 60 refills. With
   `CONFIG_LCD_RGB_RESTART_IN_VSYNC=y` the VSYNC ISR restarts the DMA at bounce buffer 0 every frame but
   never resets `bb_eof_count`. One late ISR (59 or 61 EOFs in a frame) flips the parity and every
   refill then goes into the buffer being sent: picture shifted by 10 rows (top rows at the bottom)
   until the next late ISR flips it back. Measured with the new monitor: 6-7 glitches per 3 min at 20x
   with the ISRs on core 0; "odd-parity" frames counted for minutes at a time, matching the owner's
   on/off reports.
   - Fix A: `sdkconfig.defaults` RESTART_IN_VSYNC off. The driver then resets the count every VSYNC and
     restarts the DMA itself when refills were missed: a glitch lasts 1-2 frames. Plus
     `esp_lcd_rgb_panel_restart()` every 5 s from the UI task (`main/ui/ui_core.c`).
   - Fix B: RGB panel created on core 1 (`CONFIG_BRD_LCD_ISR_CORE=1`, `components/board/src/brd_lcd.c`),
     so its ISRs no longer compete with BLE/SD/UART/CAN interrupts on core 0: glitches 6 -> 1 per 3 min.
   - Monitor: `ui_core.c` reads the driver's EOF counter (located by its neighbouring callback pointers)
     in `on_vsync`; `lcd glitch N` in the PERF line; normal build logs a warning at most once a minute.
2. **PSRAM exhaustion crash.** With SD logging only ~33 KB PSRAM stayed free; opening every page
   (exerciser) ran LVGL out of memory on the Graphs page, LVGL fell back to internal RAM, then `fopen`
   in the SD writer aborted (newlib lock alloc) -> reboot. Fix: T3 ring in 5-min buckets
   (`main/main.c`, new `t3_slot_s` in `log_rings_cfg_t`): PSRAM free 1.6 MB, min 1.43 MB with the exerciser.
3. **Logger stack**: 648 B left of 4096. `hdr[800]` made static in `log_sd.c` -> ~1500 B left.
4. **NF-6**: no app task was on the task watchdog. Added `esp_task_wdt_add` to app_nav, app_ev
   (queue wait now 2 s), app_alm, ui, n2k_rx.
5. Raw N2K capture at a full bus (1800 fps): 1.6 % of candump lines dropped (32 KB batches, ~80 KB/s
   ceiling); at 3600 fps 50 %. N2K frames never dropped. Raw batch raised to 128 KB in `main/main.c`
   (built, NOT measured on the board).

## Measurements so far (replay build, SD logging on)

See the final report. 1x/20x/40x normal_sail and ais_geometries: 0 N2K drops, RX queue high-water 1-2,
nav period 1000 +- 17 ms, UI 4.8-4.9 ticks/s, frame->screen (AWA) max 230 ms, no heap growth.

## Not done / skipped (owner's usage limit)

- 30+ min soak (cut to ~15 min), 7-day boot-refill timing, AIS page copy / settings N2K section tuning.
- Raw-capture 128 KB batch not measured on the board.
