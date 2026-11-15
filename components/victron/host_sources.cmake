# Sources of this component that build on the PC (no ESP-IDF headers).
# Read by test/host/CMakeLists.txt. Paths are relative to this file.
# ble/src/vic_ble.c (NimBLE) is target-only and is not listed.
set(HOST_SOURCES parse/src/aes128.c parse/src/vic_parse.c parse/src/vic_names.c ble/src/vic_map.c)
set(HOST_INCLUDES parse/include ble/include)
