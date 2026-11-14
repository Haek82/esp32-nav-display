# navmath

Pure C11 navigation maths (T11, T12). No ESP-IDF headers; builds on the PC.

| Header | Contents |
|---|---|
| `nm_angle.h` | `nm_wrap_2pi`, `nm_wrap_pi`, `nm_angle_diff`, circular mean (`nm_circ_*`) |
| `nm_geo.h` | `nm_distance_m`, `nm_bearing_rad`, `nm_dead_reckon`, `nm_ltp_*`, `nm_vec_from_polar`, `nm_vec_to_polar` |
| `nm_wind.h` | `nm_true_wind` (optional heel correction), `nm_wind_direction`, `nm_ground_wind`, `nm_vmg` |
| `nm_cpa.h` | `nm_cpa` |
| `nm_units.h` | unit conversions, `nm_beaufort`, `nm_format_lat/lon` (DDM / DD / DMS) |
| `nm_wmm.h` | `nm_wmm_declination` (WMM2025, valid 2025.0 to 2030.0), `nm_wmm_decimal_year` |

Conventions: SI, radians, lat/lon in degrees, `NAN` for undefined results.

## Notes

- Distance and bearing are spherical (R = 6371008.8 m), up to ~0.5 % off WGS-84.
  The LTP and dead reckoning use WGS-84 radii of curvature.
- `nm_cpa`: diverging returns `tcpa < 0` and `cpa` = current range; identical velocities return `tcpa = NAN`, `cpa` = range.
- `nm_circ_mean` returns `NAN` for an empty set or exactly opposing angles.
- Lat/lon text uses ASCII `'` and `"` and the UTF-8 degree sign `NM_DEG_STR` (override with `-DNM_DEG_STR=...`).
  Values are rounded to the printed resolution first, so minutes never print as 60.
- `src/wmm2025_cof.c` is machine-converted from NOAA `WMM.COF` (source URL in the file header).
  A WMM2026 update means replacing that file and the epoch/validity constants in `nm_wmm.h`.

## Tests

`powershell -File tools/test.ps1 navmath`. Test files are in `test/host/`.
