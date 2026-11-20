"""Boat simulator for the scenario generator (T28).

A ~35 ft sloop sails a route in the Archipelago Sea (Finland), starting near
60.07 N 22.20 E.  The state is integrated at 10 Hz and stored in arrays, so the
message generators can sample the truth at their nominal times.

Model (all angles radians, speeds m/s internally, true references):
  * true wind (TWD/TWS, relative to the water) = base + slow Ornstein-
    Uhlenbeck gusts/shifts;
  * helmsman steers the bearing to the next waypoint, with a first-order yaw
    response and a wandering helm error (OU, ~1.5 deg);
  * STW = polar(TWA, TWS) with a first-order inertia;
  * apparent wind from the vector triangle (true wind, boat velocity through
    the water), heel from apparent wind, leeway = K * heel / STW_kn^2 towards
    leeward (SPEC 6.2);
  * ground velocity = STW * [sin CTW, cos CTW] + current (constant set/drift).

Standard library only.
"""
import math
import random

KN = 1852.0 / 3600.0
NM = 1852.0


def wrap_pi(a):
    a = math.fmod(a, 2 * math.pi)
    if a > math.pi:
        a -= 2 * math.pi
    elif a <= -math.pi:
        a += 2 * math.pi
    return a


def wrap_2pi(a):
    a = math.fmod(a, 2 * math.pi)
    return a + 2 * math.pi if a < 0 else a


# ---------------------------------------------------------------------------
# Local geodesy (WGS-84 metres per degree; exact enough for 100 NM legs)
# ---------------------------------------------------------------------------

def m_per_deg(lat_deg):
    p = math.radians(lat_deg)
    mlat = 111132.954 - 559.822 * math.cos(2 * p) + 1.175 * math.cos(4 * p)
    mlon = (111412.84 * math.cos(p) - 93.5 * math.cos(3 * p)
            + 0.118 * math.cos(5 * p))
    return mlat, mlon


def offset(lat, lon, e, n):
    """Move (lat, lon) by e metres east and n metres north."""
    mlat, _ = m_per_deg(lat)
    lat2 = lat + n / mlat
    mlat, mlon = m_per_deg(0.5 * (lat + lat2))
    return lat + n / mlat, lon + e / mlon


def delta(lat1, lon1, lat2, lon2):
    """(east, north) metres from point 1 to point 2."""
    mlat, mlon = m_per_deg(0.5 * (lat1 + lat2))
    return (lon2 - lon1) * mlon, (lat2 - lat1) * mlat


def dist_m(lat1, lon1, lat2, lon2):
    e, n = delta(lat1, lon1, lat2, lon2)
    return math.hypot(e, n)


def bearing(lat1, lon1, lat2, lon2):
    e, n = delta(lat1, lon1, lat2, lon2)
    return wrap_2pi(math.atan2(e, n))


def vec(speed, brg):
    return speed * math.sin(brg), speed * math.cos(brg)


def variation_rad(lat, lon):
    """Magnetic variation (east positive).  A smooth approximation for the
    Archipelago Sea (about +9 deg in 2026), NOT the WMM."""
    return math.radians(8.9 + 0.15 * (lon - 22.0) + 0.05 * (lat - 60.0))


# ---------------------------------------------------------------------------
# Polar
# ---------------------------------------------------------------------------

_POLAR = [(0, 0.0), (30, 0.0), (45, 0.38), (52, 0.47), (60, 0.50), (75, 0.52),
          (90, 0.50), (110, 0.50), (135, 0.46), (150, 0.40), (165, 0.34),
          (180, 0.30)]


def polar_stw_kn(twa_abs_rad, tws_kn):
    a = math.degrees(abs(twa_abs_rad))
    f = 0.0
    for (a0, f0), (a1, f1) in zip(_POLAR, _POLAR[1:]):
        if a0 <= a <= a1:
            f = f0 + (f1 - f0) * (a - a0) / (a1 - a0)
            break
    return min(f * tws_kn, 7.2)          # hull speed limit


# ---------------------------------------------------------------------------
# Simulation
# ---------------------------------------------------------------------------

DEFAULT_ROUTE = [(60.07, 22.20), (59.98, 21.95), (59.90, 21.90),
                 (59.84, 21.70), (59.78, 21.55)]


class SimConfig:
    def __init__(self, **kw):
        self.seed = 28
        self.route = list(DEFAULT_ROUTE)
        self.twd0_deg = 330.0          # wind from NNW
        self.tws0_kn = 12.0
        self.current_set_deg = 210.0   # current flows towards 210
        self.current_kn = 0.4
        self.leeway_k = 10.0           # degrees = K * heel_deg / stw_kn^2
        self.compass_dev_deg = 0.8     # hidden: Orca heading error (not sent as deviation)
        self.log_factor = 0.99         # hidden: paddlewheel reads 1 % low
        self.gnss_sigma_m = 1.5        # correlated GNSS error per axis
        self.depth_mean = 18.0         # depth = mean + a1*sin(900 s) + a2*sin(230 s), at least 4 m
        self.depth_a1 = 8.0
        self.depth_a2 = 4.0
        self.dt = 0.1
        self.__dict__.update(kw)


class Sim:
    """Arrays indexed by step i (t = i * dt)."""

    FIELDS = ("lat lon hdg stw ctw ve vn sog cog tws twd twa aws awa roll "
              "pitch rot depth ge gn").split()

    def __init__(self, duration, cfg=None):
        self.cfg = cfg or SimConfig()
        self.dt = self.cfg.dt
        self.n = int(round(duration / self.dt)) + 1
        for f in self.FIELDS:
            setattr(self, f, [0.0] * self.n)
        self._run()

    def idx(self, t):
        return max(0, min(self.n - 1, int(round(t / self.dt))))

    def _run(self):
        c, dt = self.cfg, self.dt
        rng = random.Random(c.seed)
        cur_e, cur_n = vec(c.current_kn * KN, math.radians(c.current_set_deg))
        lat, lon = c.route[0]
        wp = 1
        bear0 = bearing(lat, lon, *c.route[1])
        hdg = bear0
        stw = polar_stw_kn(wrap_pi(math.radians(c.twd0_deg) - bear0), c.tws0_kn) * KN
        tws = c.tws0_kn
        twd = math.radians(c.twd0_deg)
        wander = 0.0
        ge = gn = 0.0
        ve = vn = 0.0                 # velocity through water for apparent wind
        sig = c.gnss_sigma_m
        for i in range(self.n):
            t = i * dt
            # --- wind (true wind over the water) -----------------------------
            tws += (c.tws0_kn - tws) * dt / 90.0 + 1.1 * math.sqrt(2 * dt / 90.0) * rng.gauss(0, 1)
            tws = max(4.0, tws)
            twd += wrap_pi(math.radians(c.twd0_deg) - twd) * dt / 240.0 \
                + math.radians(4.0) * math.sqrt(2 * dt / 240.0) * rng.gauss(0, 1)
            # --- helm ---------------------------------------------------------
            wander += -wander * dt / 5.0 + math.radians(1.5) * math.sqrt(2 * dt / 5.0) * rng.gauss(0, 1)
            while True:
                d_wp = dist_m(lat, lon, *c.route[wp])
                if d_wp < 0.12 * NM and wp < len(c.route) - 1:
                    wp += 1
                    continue
                break
            cmd = bearing(lat, lon, *c.route[wp]) + wander
            rot = max(-math.radians(8), min(math.radians(8), wrap_pi(cmd - hdg) / 3.0))
            hdg = wrap_2pi(hdg + rot * dt)
            # --- speed ----------------------------------------------------------
            twa = wrap_pi(twd - hdg)               # wind from starboard: > 0
            target = polar_stw_kn(twa, tws) * KN
            stw += (target - stw) * dt / 10.0
            # --- apparent wind ---------------------------------------------------
            wv_e, wv_n = vec(tws * KN, twd + math.pi)       # air velocity (blows towards)
            rel_e, rel_n = wv_e - ve, wv_n - vn
            aws = math.hypot(rel_e, rel_n)
            app_from = math.atan2(-rel_e, -rel_n)
            awa = wrap_pi(app_from - hdg)
            aws_kn = aws / KN
            heel = min(math.radians(28), math.radians(0.055) * aws_kn ** 2 * abs(math.sin(awa)))
            side = 1.0 if awa > 0 else -1.0
            roll_mean = -side * heel              # starboard-down positive
            lee = math.radians(c.leeway_k * math.degrees(heel) / max(stw / KN, 1.0) ** 2)
            lee = min(lee, math.radians(10))
            ctw = wrap_2pi(hdg - side * lee)      # leeward = opposite of wind side
            # --- velocities --------------------------------------------------------
            ve, vn = vec(stw, ctw)
            gve, gvn = ve + cur_e, vn + cur_n
            sog = math.hypot(gve, gvn)
            cog = wrap_2pi(math.atan2(gve, gvn))
            # --- store -----------------------------------------------------------------
            self.lat[i], self.lon[i] = lat, lon
            self.hdg[i], self.stw[i], self.ctw[i] = hdg, stw, ctw
            self.ve[i], self.vn[i], self.sog[i], self.cog[i] = gve, gvn, sog, cog
            self.tws[i], self.twd[i], self.twa[i] = tws * KN, wrap_2pi(twd), twa
            self.aws[i], self.awa[i] = aws, awa
            self.roll[i] = roll_mean
            self.pitch[i] = math.radians(1.5)
            self.rot[i] = rot
            self.depth[i] = max(4.0, c.depth_mean + c.depth_a1 * math.sin(2 * math.pi * t / 900 + 1)
                                + c.depth_a2 * math.sin(2 * math.pi * t / 230))
            ge += -ge * dt / 30.0 + sig * math.sqrt(2 * dt / 30.0) * rng.gauss(0, 1)
            gn += -gn * dt / 30.0 + sig * math.sqrt(2 * dt / 30.0) * rng.gauss(0, 1)
            self.ge[i], self.gn[i] = ge, gn
            # --- advance position ---------------------------------------------------------
            lat, lon = offset(lat, lon, gve * dt, gvn * dt)

    # convenience --------------------------------------------------------------
    def at(self, field, t):
        return getattr(self, field)[self.idx(t)]

    def pos(self, t):
        """True position at t (linear extrapolation outside the run)."""
        if 0 <= t <= (self.n - 1) * self.dt:
            i = self.idx(t)
            return self.lat[i], self.lon[i]
        i = 0 if t < 0 else self.n - 1
        tt = t - i * self.dt
        return offset(self.lat[i], self.lon[i], self.ve[i] * tt, self.vn[i] * tt)
