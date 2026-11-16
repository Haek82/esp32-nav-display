/**
 * @file replay.h
 * @brief T42b: serial scenario replay. Only does anything with CONFIG_ND_REPLAY.
 *
 * Protocol (PC -> board, UART0, little endian), after the text handshake
 * "RPL BAUD <n>\n" (board answers "REPLAY-SWITCH <n>", switches the baud rate, then prints
 * "REPLAY-BINARY"):
 *
 *   byte 0      0xA5 sync
 *   byte 1..4   CAN id (29 bit)
 *   byte 5      dlc 0..8 = data frame, 0x80 = END (back to 115200 text), 0x81 = keep-alive
 *   byte 6..13  data (always 8 bytes, unused ones 0)
 *   byte 14..17 scenario time delta to the previous frame, ms
 *   byte 18     CRC-8 (poly 0x07, init 0) over bytes 1..17
 *
 * The PC paces the frames; the board injects each one at arrival.
 */
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** What the application tells the replay status task (filled under the app's own locks). */
typedef struct {
    int         integrity;        /**< nd_integrity_t value */
    const char *integrity_name;
    char        banner[48];       /**< top alarm banner text, "" if none */
} replay_probe_t;

typedef void (*replay_probe_fn)(replay_probe_t *out);

/** Start the UART receiver task. Call after n2k_bus_init(). probe may be NULL. */
esp_err_t replay_start(replay_probe_fn probe);

/** Speed factor of the application clock nd_now_ms() (1.0 outside a fast-forward replay). */
double replay_clock_scale(void);

/** Text-mode lines other than the handshake (e.g. T41 "PERF ..." commands), called from the
 *  replay RX task. Weak default does nothing; the application overrides it. */
void replay_text_cmd(const char *line);

#ifdef __cplusplus
}
#endif
