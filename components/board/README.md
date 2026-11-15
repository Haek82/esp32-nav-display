# board (T20)

Board support for the Waveshare ESP32-S3-Touch-LCD-7B. Prefix `brd_`, header `include/brd.h`.
ESP-IDF 5.5 new-style drivers: `i2c_master`, `esp_lcd_rgb_panel`, `twai` (on-chip node), sdspi.
Settings come from SPEC 2.1 / 2.5 (proven in `esp32-s3-touch-poc`, Waveshare pin map).

## API

| Area | Functions |
|---|---|
| Whole board | `brd_init()` (I2C, IO extension, LCD + backlight, touch, buzzer pin) |
| I2C | `brd_i2c_init()`, `brd_i2c_bus()` (shared bus, SDA 8 / SCL 9) |
| IO extension 0x24 | `brd_ioext_init/set/get/adc_read`, `brd_backlight_set(0..100)`, `brd_backlight_get()` |
| LCD | `brd_lcd_init()`, `brd_lcd_panel()`, `brd_lcd_draw(x0,y0,x1,y1,rgb565*)`, `brd_lcd_fill(x,y,w,h,c)`, `BRD_RGB565(r,g,b)` |
| Touch | `brd_touch_init()`, `brd_touch_get(&x,&y)` (polling, true while touched), `brd_touch_i2c_addr()` |
| SD | `brd_sd_mount()` (FAT at `/sdcard`), `brd_sd_unmount()`, `brd_sd_is_mounted()`, `brd_sd_capacity_bytes()` |
| CAN | `brd_can_select(bool)`, `brd_can_listen_start/stop()` (TWAI listen-only 250 kbit/s), `brd_can_get_stats()` |
| Buzzer | `brd_buzzer_init()`, `brd_buzzer_set(bool)` (GPIO6, off by default) |
| Self-test | `brd_selftest_run()` |

Notes:

- Backlight: 0 % switches IO2 off, 1..100 % switches it on and writes PWM register 0x05. Values above 97 % are clamped to 97 % (as in the reference code).
- `brd_lcd_draw` copies into the active framebuffer (`esp_lcd_panel_draw_bitmap`). Two framebuffers live in PSRAM, plus a 10-row bounce buffer in internal SRAM. LVGL (T3x) decides later how to use the second framebuffer.
- Panel byte order is plain RGB565 (R in the top 5 bits). Unlike the P4 panel there is no B-G-R quirk.
- Console must stay UART0. CAN select (IO5 high) takes GPIO19/20 away from native USB.

## Kconfig (`Board (Waveshare ESP32-S3-Touch-LCD-7B)`)

| Symbol | Default | Meaning |
|---|---|---|
| `ND_SELFTEST` | n | `main()` runs `brd_selftest_run()` before the app when enabled. Off since HW-1 passed (2026-11-15). |
| `BRD_LCD_TIMING` | VENDOR | VENDOR = Waveshare set (HPW162 HBP152 HFP48 / VPW45 VBP13 VFP3, PCLK falling). PORSSISAHKO = documented fallback (HPW48 HBP128 HFP40 / VPW3 VBP45 VFP13, active-high syncs, PCLK rising). Pin map stays the Waveshare one. |
| `BRD_LCD_PCLK_MHZ` | 21 (Kconfig) / **24 in sdkconfig.defaults** | Pixel clock. 24 MHz = 26 Hz refresh, needs PSRAM at 120 MHz (SPEC §2.5, measured on the board). Lower values flicker at full backlight; higher ones need more PSRAM bandwidth. |
| `BRD_LCD_BOUNCE_ROWS` | 10 | Bounce buffer rows. Try 20 if the image drifts. |
| `BRD_SD_FREQ_KHZ` | 20000 | SD SPI clock. |

After changing Kconfig defaults delete `sdkconfig` (`tools\build.ps1 -Clean`).

## Pin table

| Function | Pins |
|---|---|
| RGB B0..B4 | 14, 38, 18, 17, 10 |
| RGB G0..G5 | 39, 0, 45, 48, 47, 21 |
| RGB R0..R4 | **1, 2**, 42, 41, 40 |
| VSYNC / HSYNC / DE / PCLK | **3** / 46 / 5 / 7 (DISP not used) |
| I2C | SDA 8, SCL 9 (0x24 IO extension, 0x5D or 0x14 GT911) |
| Touch | INT GPIO4, reset IO1 (expander) |
| IO extension | IO1 touch reset, IO2 backlight enable, IO3 LCD reset, IO4 SD CS, IO5 CAN select (high = CAN), IO6 LCD VDD |
| microSD (SPI2) | MOSI 11, SCK 12, MISO 13, CS = IO4 on the expander |
| CAN (TWAI) | TX 20, RX 19 |
| Buzzer | GPIO6 |
| Console | UART0 GPIO43/44 (CH343 USB port) |

## microSD chip select decision

CS is expander pin IO4, not a GPIO, so sdspi cannot toggle it per transaction (an I2C write inside the SPI driver's CS callback is not possible). The card is the only device on its SPI bus, so `brd_sd_mount()` drives IO4 low once and keeps it low while mounted; sdspi is configured with `SDSPI_SLOT_NO_CS`. `brd_sd_unmount()` releases it high. Side effect: the 80 initial clocks reach the card with CS low. Cards accept this (CMD0 still enters SPI mode). If HW-1 shows `mount failed` with a good FAT card, this is the first suspect (try another card brand or a lower `BRD_SD_FREQ_KHZ`).

## HW-1 checklist (owner)

Flash with `tools\build.ps1 -Flash -Port COMx` (CH343 UART port, monitor on the same port). Insert a FAT32 microSD. CAN step: connect the N2K bus with the board terminator DIP OFF, or leave it unconnected (that step then fails, which is expected).
The UART log shows one `STEP` line per step and a summary at the end. At the end the screen turns green (0 failed steps) or red.

| Step | What you should see | Wrong result means |
|---|---|---|
| Boot log | `PSRAM free ... of 8xxxxxx` (about 8 MB) | About 2 MB: PSRAM not in octal mode. Framebuffer allocation then fails. |
| i2c / ioext | `PASS 0x24 answered`, ADC raw value logged | No ACK: SDA/SCL swapped or wrong board. |
| lcd_init | `PASS panel started` | `esp_lcd_new_rgb_panel` error: PSRAM or pin conflict. |
| Colors (5 x 2 s) | Pure red, green, blue, white, black | Red shows as dark red or blue-ish: R0/R1 (GPIO1/2) not wired as in the Waveshare map. Red and blue exchanged: byte/channel order wrong. White tinted: a data line is stuck. Nothing but backlight: reset/timings (try `BRD_LCD_TIMING_PORSSISAHKO` + 12 MHz). |
| Gradients (8 s) | Four bands, top to bottom: red (32 steps), green (64 steps), blue (32 steps), grey (32 steps). Every step visibly different and monotonic | A step pattern that repeats or skips (e.g. red shows 16 steps) = one data line broken or swapped. Red band missing its finest steps = R0 (GPIO1) or R1 (GPIO2). Green band with 32 instead of 64 steps = G0 (GPIO39). Grey band coloured = channel mismatch. |
| Backlight (about 6 s) | White screen dims smoothly to 10 % and back | No change: IO2/PWM register protocol wrong. Flicker/steps: PWM frequency, note it. |
| touch_init | `GT911 at 0x5D` (or 0x14) | `not found`: reset (IO1) or INT wiring. |
| Touch (20 s) | White 24 px square under the finger, `touch x= y=` logs; corners reach about x 0/1023, y 0/599 | Square mirrored or swapped: set `mirror_x/mirror_y/swap_xy` in `brd_touch.c`. Coordinates like x=12289: a hand-written reader off by one (not applicable to the library). No events at all: INT/IRQ or I2C. |
| SD | `PASS write/read/verify`, card size logged | `mount failed`: no card, not FAT, or the CS-low handling (see above). Verify mismatch: lower `BRD_SD_FREQ_KHZ`. |
| CAN (10 s) | `PASS` with frames/s and the first CAN ids (29-bit ids like 0x09F80xxx / 0x0DF50xxx on a live N2K bus), bus errors 0 or very few | 0 frames on a live bus: terminator DIP/wiring, IO5 not high, or GPIO19/20 swapped. Many bus errors: wrong bit rate or missing termination. |
| Summary | `0 failed step(s)`, heap lines for internal and PSRAM free | |

Also watch for the **drift test** (image shifting sideways) with the self-test running; if it shows, raise `BRD_LCD_BOUNCE_ROWS` to 20 or lower `BRD_LCD_PCLK_MHZ`.
