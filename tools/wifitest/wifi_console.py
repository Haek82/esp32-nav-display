"""W3 Wi-Fi test helper: sends the test-build console commands over COM8.

Reads the router SSID and password from the project's .env file (git-ignored):
    WIFI_SSID=MyHotspot
    WIFI_PASSWORD=secret
or, if .env is missing, asks for them (password hidden). Sends them to the board,
runs "wifi test" three times and prints the board's log. The password is never printed.
Needs the Wi-Fi TEST firmware (sdkconfig.wifitest, see docs/BUILD.md §3e).
Usage:  python tools/wifitest/wifi_console.py [COM8]
"""
import getpass
import os
import sys
import threading
import time

import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM8"
ENV_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".env")


def read_env(path):
    vals = {}
    try:
        with open(path, encoding="utf-8-sig") as f:
            for raw in f:
                line = raw.strip()
                if not line or line.startswith("#") or "=" not in line:
                    continue
                k, v = line.split("=", 1)
                v = v.strip()
                if len(v) >= 2 and v[0] == v[-1] and v[0] in "\"'":
                    v = v[1:-1]
                vals[k.strip()] = v
    except FileNotFoundError:
        pass
    return vals

ser = serial.Serial()
ser.port = PORT
ser.baudrate = 115200
ser.timeout = 0.2
ser.dtr = False          # don't reset the board when opening the port
ser.rts = False
ser.open()

done = threading.Event()
seen = []


def reader():
    buf = b""
    while not done.is_set():
        buf += ser.read(512)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            text = line.decode("utf-8", "replace").rstrip("\r")
            print(text)
            seen.append(text)


threading.Thread(target=reader, daemon=True).start()


def send(cmd):
    ser.write((cmd + "\r").encode("utf-8"))
    ser.flush()


def wait_for(pattern, timeout):
    start = len(seen)
    t0 = time.time()
    while time.time() - t0 < timeout:
        if any(pattern in s for s in seen[start:]):
            return True
        time.sleep(0.2)
    return False


try:
    # Opening the port can put a stray byte on the line; it would be glued to the front of the first
    # command and make it unrecognised. An empty line first discards it.
    send("")
    time.sleep(0.5)
    env = read_env(ENV_FILE)
    ssid, pw = env.get("WIFI_SSID", ""), env.get("WIFI_PASSWORD", "")
    if ssid and pw:
        print(f"Using WIFI_SSID / WIFI_PASSWORD from {os.path.normpath(ENV_FILE)} (password not shown)")
    else:
        ssid = input("Router / hotspot network name (SSID): ").strip()
        pw = getpass.getpass("Password (not shown): ")
    if '"' in ssid or '"' in pw:
        print("Names or passwords containing \" are not supported by the test console.")
        sys.exit(1)
    send(f'wifi set "{ssid}" "{pw}"')
    pw = None
    if not wait_for("router credentials", 10):
        print("\n*** No answer from the board. Is the Wi-Fi TEST firmware flashed, and the port free?")
        sys.exit(1)
    send("wifi status")
    time.sleep(1)
    for i in range(3):
        print(f"\n===== wifi test {i + 1}/3 =====")
        send("wifi test")
        if not wait_for("test fetch done", 120):
            print("*** no 'test fetch done' within 120 s")
        time.sleep(3)
    send("wifi status")
    time.sleep(1)
    if input("\nClear the stored router credentials now? [y/N]: ").strip().lower() == "y":
        send("wifi clear")
        wait_for("cleared", 10)
finally:
    time.sleep(0.5)
    done.set()
    ser.close()
