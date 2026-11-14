# Sources of this component that build on the PC (no ESP-IDF headers).
# Read by test/host/CMakeLists.txt. Paths are relative to this file.
set(HOST_SOURCES
    src/nm_angle.c src/nm_geo.c src/nm_wind.c src/nm_cpa.c
    src/nm_units.c src/nm_wmm.c src/wmm2025_cof.c)
set(HOST_INCLUDES include)
