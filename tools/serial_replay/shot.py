r"""Screen dump from the replay build ("PERF SHOT", docs/BUILD.md 3g): resets the board, runs steps, saves PNG files.

  python tools/serial_replay/shot.py COM8 OUTDIR step [step ...]
  step = 'cmd:<console line>' | 'q:<console line>' (no 0.8 s wait afterwards) | 'wait:<seconds>' | 'shot:<name>'      (needs the replay image, sdkconfig.replay)
  e.g.  cmd:PERF WXPOS 60.10 24.98 <unix>  cmd:PERF PAGE 6  wait:2  shot:weather24

The board sends the frame as base64 RGB565 lines; the console is switched to 921600 baud for the transfer
(about 20 s). Run it with the ESP-IDF Python (pyserial): . C:\Espressif\tools\Microsoft.v5.5.4.PowerShell_profile.ps1
"""
import base64, struct, sys, time, zlib
import serial

port, outdir = sys.argv[1], sys.argv[2]
steps = sys.argv[3:]
ser = serial.Serial()
ser.port = port
ser.baudrate = 115200
ser.dtr = False
ser.rts = False
ser.timeout = 0.05
ser.open()
try:
    ser.set_buffer_size(rx_size=1 << 20, tx_size=4096)
except Exception as e:
    print('buffer size', e)


def png(path, w, h, raw):
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        for x in range(w):
            i = (y * w + x) * 2
            v = raw[i] | (raw[i + 1] << 8)
            r = (v >> 11) & 31
            g = (v >> 5) & 63
            b = v & 31
            rows += bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + \
        chunk(b"IDAT", zlib.compress(bytes(rows), 6)) + chunk(b"IEND", b"")
    open(path, "wb").write(data)


def drain(secs):
    end = time.time() + secs
    out = []
    while time.time() < end:
        d = ser.read(4096)
        if d:
            out.append(d)
    t = b"".join(out).decode("utf-8", "replace")
    for l in t.splitlines():
        if "PERF" in l or " E (" in l or " W (" in l or "weather" in l.lower() or "ui_" in l:
            print("board:", l.strip()[:200])


# reset (SHOT_NORESET=1: keep the running state, e.g. straight after a replay run)
if not __import__('os').environ.get('SHOT_NORESET'):
    ser.rts = True
    time.sleep(0.1)
    ser.rts = False
drain(float(__import__('os').environ.get('SHOT_BOOT_WAIT', '0.3' if __import__('os').environ.get('SHOT_NORESET') else '3.5')))   # the replay build raises 'N2K bus silent' about 5 s after boot
for st in steps:
    kind, _, arg = st.partition(":")
    if kind == "cmd":
        ser.write(("\n" + arg + "\n").encode())
        drain(0.8)
    elif kind == "q":
        ser.write(("\n" + arg + "\n").encode())
        drain(0.15)
    elif kind == "wait":
        drain(float(arg))
    elif kind == "shot":
        ser.write(b"\nPERF SHOT\n")
        lines = {}
        buf = b""
        t0 = time.time()
        w = h = 0
        done = False
        while time.time() - t0 < 60 and not done:
            d = ser.read(1 << 18)
            if not d:
                continue
            buf += d
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                line = line.strip()
                if line and not line.startswith(b"SHOT:"):
                    print("other:", line[:160])
                if line.startswith(b"SHOT:BAUD"):
                    time.sleep(0.05)
                    ser.baudrate = 921600
                    buf = b""
                    break
                elif line.startswith(b"SHOT:BEGIN"):
                    p = line.split()
                    w, h = int(p[1]), int(p[2])
                elif line.startswith(b"SHOT:END"):
                    done = True
                    break
                elif line.startswith(b"SHOT:") and len(line) > 11:
                    try:
                        lines[int(line[5:10])] = line[11:]
                    except ValueError:
                        pass
        time.sleep(0.2)
        ser.baudrate = 115200
        ser.reset_input_buffer()
        n = (w * h * 2 + 71) // 72
        raw = bytearray()
        missing = 0
        for i in range(n):
            if i in lines:
                try:
                    raw += base64.b64decode(lines[i])
                    continue
                except Exception:
                    pass
            raw += bytes(72)
            missing += 1
        raw = bytes(raw[:w * h * 2])
        print("shot %s: %dx%d, %d of %d lines missing, done=%s got=%d first_missing=%s" % (arg, w, h, missing, n, done, len(lines), next((i for i in range(n) if i not in lines), None)))
        if w:
            png("%s/%s.png" % (outdir, arg), w, h, raw)
        time.sleep(1.0)
ser.close()
