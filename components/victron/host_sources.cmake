# Sources of this component that build on the PC (no ESP-IDF headers).
# Read by test/host/CMakeLists.txt. Paths are relative to this file.
# (T26 adds ble/ for the target only; it is not listed here.)
set(HOST_SOURCES parse/src/aes128.c parse/src/vic_parse.c parse/src/vic_names.c)
set(HOST_INCLUDES parse/include)
