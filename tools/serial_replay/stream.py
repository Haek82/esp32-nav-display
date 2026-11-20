#!/usr/bin/env python3
"""Stream a candump file over the serial port into the nav display (T42b replay firmware).

    python stream.py <file.candump> <COMx> [--speed 1] [--baud 921600] [--duration S] [--quiet]

Needs pyserial (in the ESP-IDF venv python). The board must run the CONFIG_ND_REPLAY build.
Protocol: see components/replay/include/replay.h. Board log lines are printed with the scenario
time of the frame being sent ("[scn  123.4s]") so events can be compared with the truth file.

--time-now rebases every absolute time in the frames (GNSS/system time, AIS UTC, see timerebase.py) so that
scenario t=0 is the current UTC when the stream starts. Needs --speed 1; with --loop every pass continues
the time of the previous one.
"""
import argparse
import struct
import sys
import threading
import time

import serial

import timerebase

SYNC = 0xA5
T_END = 0x80
T_NOP = 0x81


def crc8(data):
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = ((c << 1) ^ 0x07) & 0xFF if c & 0x80 else (c << 1) & 0xFF
    return c


# Table-driven version (the loop above is only used to build the table).
_TAB = [crc8(bytes([i])) for i in range(256)]


def crc8_fast(data):
    c = 0
    for b in data:
        c = _TAB[c ^ b]
    return c


def pack(can_id, typ, data, dt_ms):
    body = struct.pack("<IB8sI", can_id, typ, data.ljust(8, b"\0"), dt_ms)
    return bytes([SYNC]) + body + bytes([crc8_fast(body)])


def load(path, max_s=None):
    """Return (list of (t_ms, id, data), t0) from a candump -L file; t0 = Unix time of the first frame."""
    out = []
    t0 = None
    with open(path, "r") as f:
        for line in f:
            line = line.strip()
            if not line or line[0] != "(":
                continue
            ts, _, rest = line.partition(")")
            frame = rest.split()[1]
            cid, _, dat = frame.partition("#")
            t = float(ts[1:])
            if t0 is None:
                t0 = t
            t_ms = int(round((t - t0) * 1000.0))
            if max_s is not None and t_ms > max_s * 1000:
                break
            out.append((t_ms, int(cid, 16), bytes.fromhex(dat)))
    return out, t0


class Reader(threading.Thread):
    """Prints the board's log lines, tagged with the scenario time currently being sent."""

    def __init__(self, ser, state, quiet):
        super().__init__(daemon=True)
        self.ser, self.state, self.quiet = ser, state, quiet
        self.stop = False
        self.buf = b""
        self.lines = []          # all lines (for the handshake)
        self.lock = threading.Lock()

    def run(self):
        while not self.stop:
            try:
                d = self.ser.read(self.ser.in_waiting or 1)
            except (serial.SerialException, OSError):
                return
            if not d:
                continue
            self.buf += d
            while b"\n" in self.buf:
                line, _, self.buf = self.buf.partition(b"\n")
                txt = line.decode("utf-8", "replace").rstrip("\r")
                txt = txt.replace("\x1b[0;32m", "").replace("\x1b[0;33m", "").replace("\x1b[0;31m", "").replace("\x1b[0m", "")
                with self.lock:
                    self.lines.append(txt)
                if not self.quiet or "replay" in txt.lower() or "REPLAY" in txt or " E (" in txt or " W (" in txt or "PERF" in txt:
                    print("[scn %7.1fs] board: %s" % (self.state["scn"], txt), flush=True)

    def wait_for(self, token, timeout):
        end = time.time() + timeout
        seen = 0
        while time.time() < end:
            with self.lock:
                new = self.lines[seen:]
                seen = len(self.lines)
            if any(token in l for l in new):
                return True
            time.sleep(0.02)
        return False


def open_port(port, baud):
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.dtr = False          # do not reset the board through the CH343 auto-reset lines
    ser.rts = False
    ser.timeout = 0.05
    ser.write_timeout = 5
    ser.open()
    return ser


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("candump")
    ap.add_argument("port")
    ap.add_argument("--speed", type=float, default=1.0, help="time factor, 1 = real time (default), up to 10+")
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--duration", type=float, default=None, help="stop after this many scenario seconds")
    ap.add_argument("--reset", action="store_true", help="reset the board (RTS pulse) first so every run starts from a clean state")
    ap.add_argument("--quiet", action="store_true", help="only print replay lines, warnings, errors and PERF lines from the board")
    ap.add_argument("--loop", type=int, default=1, help="send the scenario this many times back to back (soak tests)")
    ap.add_argument("--time-now", action="store_true",
                    help="rebase all absolute times (GNSS/system time, AIS UTC) so scenario t=0 is the current UTC; needs --speed 1")
    ap.add_argument("--cmd", action="append", default=[], help='text command sent before the handshake, e.g. "PERF RAW 1" (repeatable)')
    args = ap.parse_args()

    if args.time_now and abs(args.speed - 1.0) > 1e-9:
        print("--time-now needs --speed 1 (real time), refused at speed %g" % args.speed, file=sys.stderr)
        return 2
    print("loading %s ..." % args.candump, flush=True)
    frames, t0_file = load(args.candump, args.duration)
    if not frames:
        print("no frames", file=sys.stderr)
        return 2
    loops = max(1, args.loop)
    period_ms = frames[-1][0] + 1000          # scenario time of one pass (+1 s gap between passes)
    print("%d frames x %d, %.1f s scenario, speed %.1fx -> %.1f s wall" %
          (len(frames), loops, period_ms * loops / 1000.0, args.speed, period_ms * loops / 1000.0 / args.speed), flush=True)

    msgs = timerebase.find_time_messages(frames) if args.time_now else []
    if args.time_now:
        print("time-now: %d messages carry an absolute time" % len(msgs), flush=True)

    state = {"scn": 0.0}
    ser = open_port(args.port, 115200)
    rd = Reader(ser, state, args.quiet)
    rd.start()

    if args.reset:
        print("resetting the board ...", flush=True)
        ser.dtr = False
        ser.rts = True
        time.sleep(0.1)
        ser.rts = False
        if not rd.wait_for("REPLAY-READY", 30.0):
            print("board did not report REPLAY-READY after reset (continuing)", flush=True)
        time.sleep(1.0)

    for c in args.cmd:                        # T41 "PERF ..." commands (text mode)
        ser.write(("\n" + c + "\n").encode())
        time.sleep(0.3)

    # Handshake at 115200. If a previous run left the board in binary mode it reverts after 5 s idle.
    ok = False
    for attempt in range(8):
        ser.write(("\nRPL BAUD %d SPEED %g\n" % (args.baud, args.speed)).encode())
        if rd.wait_for("REPLAY-SWITCH", 1.5):
            ok = True
            break
        print("handshake: no answer (attempt %d)" % (attempt + 1), flush=True)
    if not ok:
        print("board does not answer: is it the CONFIG_ND_REPLAY build and is no monitor open?", file=sys.stderr)
        return 3
    time.sleep(0.15)
    ser.baudrate = args.baud
    ser.reset_input_buffer()
    if not rd.wait_for("REPLAY-BINARY", 3.0):
        print("no REPLAY-BINARY confirmation at %d baud (continuing anyway)" % args.baud, flush=True)

    nf = len(frames)
    n = nf * loops
    cache = {0: frames}                       # pass number -> frames of that pass (times rebased with --time-now)
    lead = 0.0
    start_wall = time.time()
    if args.time_now:
        lead = 3.0                            # time to rebase pass 0 before the first frame goes out
        start_wall = time.time() + lead
        cache[0] = timerebase.rebase(frames, msgs, start_wall - t0_file)
        print("time-now: scenario t=0 is %s UTC (Unix %.3f); the board gets it in %.1f s" %
              (time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime(start_wall)), start_wall, lead), flush=True)
        if time.time() > start_wall - 0.2:
            print("WARNING: rebasing took too long, the first frames are late", flush=True)
    start = time.perf_counter() + (start_wall - time.time())    # perf_counter() value that belongs to start_wall
    base_delta = start_wall - t0_file

    def prefetch(j):                          # pass j rebased in the background
        cache[j] = timerebase.rebase(frames, msgs, base_delta + j * period_ms / 1000.0)

    def ft(j):                                # scenario time of the j-th frame sent
        return frames[j % nf][0] + (j // nf) * period_ms

    i = 0
    prev_ms = 0
    sent_bytes = 0
    last_prog = start
    last_prog_i = 0
    max_lag = 0.0
    last_nop = start
    sp = args.speed
    try:
        while i < n:
            now = time.perf_counter() - start
            horizon = now + 0.002
            batch = bytearray()
            lag_here = 0.0
            while i < n and ft(i) / 1000.0 / sp <= horizon:
                fp = cache.get(i // nf) if args.time_now else frames
                if fp is None:
                    break                     # next pass not rebased yet (it takes about 2 s, started at 25 % of the pass)
                _, cid, data = fp[i % nf]
                t_ms = ft(i)
                batch += pack(cid, len(data), data, t_ms - prev_ms)
                lag_here = max(lag_here, now - t_ms / 1000.0 / sp)
                prev_ms = t_ms
                i += 1
                if len(batch) >= 19 * 64:
                    break
            if batch:
                ser.write(batch)
                sent_bytes += len(batch)
                state["scn"] = prev_ms / 1000.0
                max_lag = max(max_lag, lag_here)
            else:
                nxt = ft(i) / 1000.0 / sp - now
                time.sleep(min(max(nxt - 0.001, 0.0005), 0.05))
            if args.time_now and loops > 1 and (i % nf) > nf // 4:      # rebase the next pass in the background
                j = i // nf
                if j + 1 < loops and (j + 1) not in cache:
                    cache[j + 1] = None
                    threading.Thread(target=prefetch, args=(j + 1,), daemon=True).start()
                cache.pop(j - 1, None)
            t = time.perf_counter()
            if t - last_prog >= 5.0:
                print("[scn %7.1fs] sent %d/%d frames, %.0f frames/s over last %.1fs, lag now %.0f ms (max %.0f ms)" %
                      (prev_ms / 1000.0, i, n, (i - last_prog_i) / (t - last_prog), t - last_prog,
                       max(0.0, (t - start) - prev_ms / 1000.0 / sp) * 1000, max_lag * 1000), flush=True)
                last_prog, last_prog_i = t, i
    except KeyboardInterrupt:
        print("interrupted", flush=True)

    wall = time.perf_counter() - start
    ser.write(pack(0, T_END, b"", 0))
    ser.flush()
    time.sleep(0.15)
    ser.baudrate = 115200
    rd.wait_for("REPLAY-END", 2.0)
    time.sleep(0.3)
    rd.stop = True
    ser.close()
    print("done: %d frames in %.1f s wall = %.1f frames/s (scenario %.1f s, speed %.1fx), %.0f kB sent, max pacing lag %.0f ms" %
          (i, wall, i / wall, prev_ms / 1000.0, sp, sent_bytes / 1000.0, max_lag * 1000))
    return 0


if __name__ == "__main__":
    sys.exit(main())
