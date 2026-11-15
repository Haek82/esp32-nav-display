"""NMEA 2000 encoder for the nav-display scenario generator (T28).

Field layouts are canboat v9.2.0 (docs/canboat.json at commit
d82b7fbc64cd1ed97ccbc6926ff44bf29e0dbe37), the same reference the T13 codec
uses.  Every encoder returns the raw PGN payload (bytes); `Bus.send()` turns a
payload into CAN frames (single frame or fast packet) and `write_candump()`
writes them as candump text.  Standard library only.

Unused / reserved bits are 1 (as real devices do), "not available" is all ones
for unsigned fields and 0x7FFF... for signed fields.
"""
import math

# ---------------------------------------------------------------------------
# Bit packing
# ---------------------------------------------------------------------------

class Bits:
    """Little-endian bit buffer, pre-filled with 1s (reserved / n.a.)."""

    def __init__(self, nbytes):
        self.b = bytearray(b"\xff" * nbytes)

    def put(self, off, blen, val):
        val &= (1 << blen) - 1
        for i in range(blen):
            pos = off + i
            if (val >> i) & 1:
                self.b[pos >> 3] |= 1 << (pos & 7)
            else:
                self.b[pos >> 3] &= ~(1 << (pos & 7)) & 0xFF

    def put_na_s(self, off, blen):
        self.put(off, blen, (1 << (blen - 1)) - 1)

    def u(self, off, blen, v, res=1.0):
        """Unsigned scaled value; None/NaN -> all ones."""
        if v is None or (isinstance(v, float) and math.isnan(v)):
            self.put(off, blen, (1 << blen) - 1)
            return
        n = int(math.floor(v / res + 0.5))
        mx = (1 << blen) - 2          # all ones = n/a, all ones-1 = error
        self.put(off, blen, max(0, min(n, mx)))

    def s(self, off, blen, v, res=1.0):
        """Signed scaled value; None/NaN -> 0x7FFF..."""
        if v is None or (isinstance(v, float) and math.isnan(v)):
            self.put_na_s(off, blen)
            return
        n = int(math.floor(v / res + 0.5))
        mx = (1 << (blen - 1)) - 2
        self.put(off, blen, max(-mx, min(n, mx)))

    def text(self, byte_off, nbytes, s, pad=0xFF):
        data = s.encode("latin-1", "replace")[:nbytes]
        for i in range(nbytes):
            self.b[byte_off + i] = data[i] if i < len(data) else pad

    def bytes(self):
        return bytes(self.b)


def _ang(v):
    """Normalise an angle to [0, 2*pi)."""
    if v is None:
        return None
    return math.fmod(math.fmod(v, 2 * math.pi) + 2 * math.pi, 2 * math.pi)


def days_secs(utc):
    """UTC epoch seconds (float) -> (days since 1970, seconds of day)."""
    d = int(utc // 86400)
    return d, utc - d * 86400.0


# ---------------------------------------------------------------------------
# PGN encoders (payload only)
# ---------------------------------------------------------------------------

def enc_system_time(sid, source, utc):                       # 126992
    b = Bits(8)
    d, s = days_secs(utc)
    b.put(0, 8, sid); b.put(8, 4, source)
    b.put(16, 16, d); b.put(32, 32, int(round(s * 1e4)))
    return b.bytes()


def enc_heading(sid, heading, deviation, variation, ref):    # 127250
    b = Bits(8)
    b.put(0, 8, sid); b.u(8, 16, _ang(heading), 1e-4)
    b.s(24, 16, deviation, 1e-4); b.s(40, 16, variation, 1e-4)
    b.put(56, 2, ref)
    return b.bytes()


def enc_rot(sid, rate):                                      # 127251
    b = Bits(8)
    b.put(0, 8, sid); b.s(8, 32, rate, 3.125e-8)
    return b.bytes()


def enc_attitude(sid, yaw, pitch, roll):                     # 127257
    b = Bits(8)
    b.put(0, 8, sid); b.s(8, 16, yaw, 1e-4); b.s(24, 16, pitch, 1e-4)
    b.s(40, 16, roll, 1e-4)
    return b.bytes()


def enc_variation(sid, source, age_days, variation):         # 127258
    b = Bits(8)
    b.put(0, 8, sid); b.put(8, 4, source); b.put(16, 16, age_days)
    b.s(32, 16, variation, 1e-4)
    return b.bytes()


def enc_speed(sid, stw, sog, wtype):                         # 128259
    b = Bits(8)
    b.put(0, 8, sid); b.u(8, 16, stw, 0.01); b.u(24, 16, sog, 0.01)
    b.put(40, 8, wtype); b.put(48, 4, 15)
    return b.bytes()


def enc_depth(sid, depth, offset, rng):                      # 128267
    b = Bits(8)
    b.put(0, 8, sid); b.u(8, 32, depth, 0.01); b.s(40, 16, offset, 0.001)
    b.u(56, 8, rng, 10.0)
    return b.bytes()


def enc_dist_log(utc, total_m, trip_m):                      # 128275 (fast, 14)
    b = Bits(14)
    d, s = days_secs(utc)
    b.put(0, 16, d); b.put(16, 32, int(round(s * 1e4)))
    b.u(48, 32, total_m, 1.0); b.u(80, 32, trip_m, 1.0)
    return b.bytes()


def enc_pos_rapid(lat, lon):                                 # 129025
    b = Bits(8)
    b.s(0, 32, lat, 1e-7); b.s(32, 32, lon, 1e-7)
    return b.bytes()


def enc_cog_sog(sid, cog, sog, ref=0):                       # 129026
    b = Bits(8)
    b.put(0, 8, sid); b.put(8, 2, ref); b.u(16, 16, _ang(cog), 1e-4)
    b.u(32, 16, sog, 0.01)
    return b.bytes()


def enc_gnss_pos(sid, utc, lat, lon, alt, gnss_type, method, integrity,
                 nsv, hdop, pdop, geoid, nrefs=0):           # 129029 (fast, 43)
    b = Bits(43)
    b.put(0, 8, sid)
    if utc is not None:
        d, s = days_secs(utc)
        b.put(8, 16, d); b.put(24, 32, int(round(s * 1e4)))
    b.s(56, 64, lat, 1e-16); b.s(120, 64, lon, 1e-16)
    b.s(184, 64, alt, 1e-6)
    b.put(248, 4, gnss_type); b.put(252, 4, method); b.put(256, 2, integrity)
    b.put(264, 8, nsv if nsv is not None else 255)
    b.s(272, 16, hdop, 0.01); b.s(288, 16, pdop, 0.01)
    b.s(304, 32, geoid, 0.01)
    b.put(336, 8, nrefs)
    return b.bytes()


def enc_gnss_dops(sid, desired, actual, hdop, vdop, tdop):   # 129539
    b = Bits(8)
    b.put(0, 8, sid); b.put(8, 3, desired); b.put(11, 3, actual)
    b.s(16, 16, hdop, 0.01); b.s(32, 16, vdop, 0.01); b.s(48, 16, tdop, 0.01)
    return b.bytes()


def enc_gnss_sats(sid, sats):                                # 129540 (fast)
    """sats: list of dicts prn, elev, azim (rad), snr (dB-Hz), status, system."""
    b = Bits(3 + 14 * len(sats))
    b.put(0, 8, sid); b.put(8, 2, 0)            # range residual mode 0
    b.put(16, 8, len(sats))
    for i, s in enumerate(sats):
        o = 24 + 112 * i
        b.put(o, 8, s["prn"]); b.s(o + 8, 16, s["elev"], 1e-4)
        b.u(o + 24, 16, _ang(s["azim"]), 1e-4)
        b.s(o + 40, 16, s["snr"], 0.01)
        b.s(o + 56, 32, None, 1e-5)              # range residuals n/a
        b.put(o + 88, 4, s["status"]); b.put(o + 92, 4, s["system"])
    return b.bytes()


def enc_wind(sid, speed, angle, ref):                        # 130306
    b = Bits(8)
    b.put(0, 8, sid); b.u(8, 16, speed, 0.01); b.u(24, 16, _ang(angle), 1e-4)
    b.put(40, 3, ref)
    return b.bytes()


def enc_temperature(sid, inst, source, temp_k, set_k=None):  # 130312
    b = Bits(8)
    b.put(0, 8, sid); b.put(8, 8, inst); b.put(16, 8, source)
    b.u(24, 16, temp_k, 0.01); b.u(40, 16, set_k, 0.01)
    return b.bytes()


def enc_address_claim(name64):                               # 60928
    return int(name64).to_bytes(8, "little")


def make_name(unique, mfr, dev_inst, func, dev_class, sys_inst=0, industry=4,
              arbitrary=True):
    v = (unique & 0x1FFFFF) | ((mfr & 0x7FF) << 21)
    v |= (dev_inst & 7) << 32 | ((dev_inst >> 3) & 0x1F) << 35
    v |= (func & 0xFF) << 40
    v |= (dev_class & 0x7F) << 49 | (sys_inst & 0xF) << 56
    v |= (industry & 7) << 60 | (1 << 63 if arbitrary else 0)
    return v


def enc_product_info(version, code, model, sw, model_ver, serial,
                     cert=0, load=1):                        # 126996 (fast 134)
    b = Bits(134)
    b.u(0, 16, version, 0.001); b.put(16, 16, code)
    b.text(4, 32, model, 0x00); b.text(36, 32, sw, 0x00)
    b.text(68, 32, model_ver, 0x00); b.text(100, 32, serial, 0x00)
    b.put(1056, 8, cert); b.put(1064, 8, load)
    return b.bytes()


# --- AIS --------------------------------------------------------------------

def _ais_head(b, msg_id, repeat, mmsi, lon, lat, acc, raim, ts):
    b.put(0, 6, msg_id); b.put(6, 2, repeat); b.put(8, 32, mmsi)
    b.s(40, 32, lon, 1e-7); b.s(72, 32, lat, 1e-7)
    b.put(104, 1, acc); b.put(105, 1, raim); b.put(106, 6, ts)


def enc_ais_class_a(msg_id, mmsi, lat, lon, acc, ts, cog, sog, heading, rot,
                    nav_status, seq=0, maneuver=0):          # 129038 (fast 28)
    b = Bits(28)
    _ais_head(b, msg_id, 0, mmsi, lon, lat, acc, 0, ts)
    b.u(112, 16, _ang(cog), 1e-4); b.u(128, 16, sog, 0.01)
    b.put(144, 19, 0x7FFFF)                      # communication state: n/a
    b.put(163, 5, 0)                             # received on channel A
    b.u(168, 16, _ang(heading), 1e-4); b.s(184, 16, rot, 3.125e-5)
    b.put(200, 4, 15 if nav_status is None else nav_status)
    b.put(204, 2, maneuver)
    b.put(216, 8, seq)
    return b.bytes()


def enc_ais_class_b(mmsi, lat, lon, acc, ts, cog, sog, heading, cs_unit=1,
                    seq=0):                                  # 129039 (fast 27)
    b = Bits(27)
    _ais_head(b, 18, 0, mmsi, lon, lat, acc, 0, ts)
    b.u(112, 16, _ang(cog), 1e-4); b.u(128, 16, sog, 0.01)
    b.put(144, 19, 0x7FFFF); b.put(163, 5, 0)
    b.u(168, 16, _ang(heading), 1e-4)
    b.put(194, 1, cs_unit); b.put(195, 1, 0); b.put(196, 1, 0)
    b.put(197, 1, 0); b.put(198, 1, 0); b.put(199, 1, 1); b.put(200, 1, 0)
    b.put(208, 8, seq)
    return b.bytes()


def enc_ais_utc(mmsi, lat, lon, utc, seq=0):                 # 129793 (fast 27)
    b = Bits(27)
    b.put(0, 6, 4); b.put(6, 2, 0); b.put(8, 32, mmsi)
    b.s(40, 32, lon, 1e-7); b.s(72, 32, lat, 1e-7)
    b.put(104, 1, 1); b.put(105, 1, 0)
    d, s = days_secs(utc)
    b.put(112, 32, int(round(s * 1e4)))
    b.put(144, 19, 0x7FFFF); b.put(163, 5, 0)
    b.put(168, 16, d)
    b.put(188, 4, 1)                             # GPS
    b.put(208, 8, seq)
    return b.bytes()


def enc_ais_class_a_static(mmsi, imo, call, name, ship_type, length, beam,
                           ref_stbd, ref_bow, eta_utc, draft, dest,
                           seq=0):                           # 129794 (fast 76)
    b = Bits(76)
    b.put(0, 6, 5); b.put(6, 2, 0); b.put(8, 32, mmsi); b.put(40, 32, imo)
    b.text(9, 7, call, 0x40); b.text(16, 20, name, 0x40)
    b.put(288, 8, ship_type)
    b.u(296, 16, length, 0.1); b.u(312, 16, beam, 0.1)
    b.u(328, 16, ref_stbd, 0.1); b.u(344, 16, ref_bow, 0.1)
    if eta_utc is not None:
        d, s = days_secs(eta_utc)
        b.put(360, 16, d); b.put(376, 32, int(round(s * 1e4)))
    b.u(408, 16, draft, 0.01)
    b.text(53, 20, dest, 0x40)
    b.put(584, 2, 0); b.put(586, 4, 1); b.put(590, 1, 0)
    b.put(592, 5, 0); b.put(600, 8, seq)
    return b.bytes()


def enc_ais_b_static_a(mmsi, name, seq=0):                   # 129809 (fast 27)
    b = Bits(27)
    b.put(0, 6, 24); b.put(6, 2, 0); b.put(8, 32, mmsi)
    b.text(5, 20, name, 0x40)
    b.put(200, 5, 0); b.put(208, 8, seq)
    return b.bytes()


def enc_ais_b_static_b(mmsi, ship_type, vendor, call, length, beam, ref_stbd,
                       ref_bow, mothership=None, seq=0):     # 129810 (fast 35)
    b = Bits(35)
    b.put(0, 6, 24); b.put(6, 2, 0); b.put(8, 32, mmsi)
    b.put(40, 8, ship_type)
    b.text(6, 7, vendor, 0x40); b.text(13, 7, call, 0x40)
    b.u(160, 16, length, 0.1); b.u(176, 16, beam, 0.1)
    b.u(192, 16, ref_stbd, 0.1); b.u(208, 16, ref_bow, 0.1)
    if mothership is not None:
        b.put(224, 32, mothership)
    b.put(260, 4, 1); b.put(264, 5, 0); b.put(272, 8, seq)
    return b.bytes()


# ---------------------------------------------------------------------------
# CAN framing
# ---------------------------------------------------------------------------

FAST_PGNS = {126996, 128275, 129029, 129038, 129039, 129540, 129793, 129794,
             129809, 129810}
DEFAULT_PRIO = {126992: 3, 126996: 6, 127250: 2, 127251: 2, 127257: 3,
                127258: 6, 128259: 2, 128267: 3, 128275: 6, 129025: 2,
                129026: 2, 129029: 3, 129539: 6, 129540: 6, 130306: 2,
                130312: 5, 60928: 6, 129038: 4, 129039: 4, 129793: 4,
                129794: 6, 129809: 6, 129810: 6}
FRAME_GAP_S = 0.0006      # ~ one 8-byte frame at 250 kbit/s


def can_id(prio, pgn, src, dest=0xFF):
    dp = (pgn >> 16) & 1
    pf = (pgn >> 8) & 0xFF
    ps = (pgn & 0xFF) if pf >= 240 else dest
    return (prio << 26) | (dp << 24) | (pf << 16) | (ps << 8) | src


def fast_packet_frames(payload, seq):
    n = len(payload)
    assert 8 <= n <= 223
    out = []
    first = bytes([(seq & 7) << 5, n]) + payload[:6]
    out.append(first + b"\xff" * (8 - len(first)))
    pos, ctr = 6, 1
    while pos < n:
        chunk = payload[pos:pos + 7]
        fr = bytes([((seq & 7) << 5) | (ctr & 31)]) + chunk
        out.append(fr + b"\xff" * (8 - len(fr)))
        pos += 7
        ctr += 1
    return out


class Bus:
    """Collects frames (time, can_id, data) from simulated devices."""

    def __init__(self):
        self.frames = []
        self._seq = {}

    def send(self, t, src, pgn, payload, prio=None, dest=0xFF):
        prio = DEFAULT_PRIO.get(pgn, 6) if prio is None else prio
        cid = can_id(prio, pgn, src, dest)
        if pgn in FAST_PGNS:
            k = (src, pgn)
            seq = self._seq.get(k, 0)
            self._seq[k] = (seq + 1) & 7
            for i, fr in enumerate(fast_packet_frames(payload, seq)):
                self.frames.append((t + i * FRAME_GAP_S, cid, fr))
        else:
            assert len(payload) == 8, (pgn, len(payload))
            self.frames.append((t, cid, payload))

    def sorted_frames(self):
        # stable sort: frames of one fast-packet message keep their order
        return sorted(self.frames, key=lambda f: f[0])


def write_candump(path, frames, t0_epoch, iface="can0"):
    """frames: (t_rel_s, can_id, data8).  Writes (sec.usec) iface ID#DATA."""
    with open(path, "w", newline="\n") as f:
        for t, cid, data in frames:
            us = int(round((t0_epoch + t) * 1e6))
            f.write("(%d.%06d) %s %08X#%s\n" % (us // 1000000, us % 1000000,
                                                iface, cid, data.hex().upper()))


# ---------------------------------------------------------------------------
# Devices on the boat (SPEC 2.4)
# ---------------------------------------------------------------------------
# Manufacturer codes: canboat MANUFACTURER_CODE (Garmin 229, Raymarine 1851,
# Orca Technologies 1151).  Source addresses and serials are made up.

class Device:
    def __init__(self, key, addr, mfr, dev_class, func, unique, model, sw,
                 mver, serial, prod_code, inst=0):
        self.key, self.addr = key, addr
        self.name = make_name(unique, mfr, inst, func, dev_class)
        self.model, self.sw, self.mver, self.serial = model, sw, mver, serial
        self.prod_code = prod_code


DEVICES = {
    "orca":  Device("orca", 21, 1151, 60, 145, 0x0A1B2, "Orca Core 2",
                    "1.4.2", "Rev A", "OC2-0000417", 1001),
    "gnss2": Device("gnss2", 24, 229, 60, 145, 0x0C3D4, "GPS 19x NMEA 2000",
                    "5.30", "1", "3KB000482", 2201),
    "gst":   Device("gst", 35, 229, 60, 155, 0x0D5E6, "GST 43",
                    "2.10", "1", "1AB004417", 2301),
    "gdt":   Device("gdt", 36, 229, 60, 130, 0x0D5E7, "GDT 43",
                    "2.10", "1", "1AB004418", 2302),
    "gnd":   Device("gnd", 40, 229, 25, 150, 0x0E7F8, "GND 10",
                    "3.00", "1", "2CD000931", 2401),
    "ais":   Device("ais", 52, 1851, 60, 195, 0x01234, "AIS350",
                    "1.07", "1", "RM0350-0021", 3501),
}


def announce_devices(bus, t, keys):
    """Address claim (60928) and product information (126996) for devices."""
    for i, k in enumerate(keys):
        d = DEVICES[k]
        bus.send(t + 0.010 * i, d.addr, 60928, enc_address_claim(d.name))
    for i, k in enumerate(keys):
        d = DEVICES[k]
        bus.send(t + 0.5 + 0.05 * i, d.addr, 126996,
                 enc_product_info(1.301, d.prod_code, d.model, d.sw, d.mver,
                                  d.serial))
