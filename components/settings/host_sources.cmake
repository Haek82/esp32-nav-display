# Sources of this component that build on the PC (no ESP-IDF headers).
# set_nvs.c and set_config_json.c are target-only and deliberately not listed.
# Paths are relative to this file.
set(HOST_SOURCES src/set.c src/set_ruuvi.c src/set_ram.c)
set(HOST_INCLUDES include)
