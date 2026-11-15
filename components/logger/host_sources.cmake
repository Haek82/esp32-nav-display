# Sources of this component that build on the PC (no ESP-IDF headers).
# Read by test/host/CMakeLists.txt. Paths are relative to this file.
# src/log_sd.c is target-only and deliberately not listed.
set(HOST_SOURCES
    src/log_channels.c src/log_rings.c src/log_csv.c
    src/log_candump.c src/log_refill.c)
set(HOST_INCLUDES include)
