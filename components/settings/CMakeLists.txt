# Target build. set.c and set_ram.c are pure C (host-tested); set_nvs.c and
# set_config_json.c need ESP-IDF (nvs_flash, json) and are not host sources.
idf_component_register(
    SRCS "src/set.c" "src/set_ruuvi.c" "src/set_ram.c" "src/set_nvs.c" "src/set_config_json.c"
    INCLUDE_DIRS "include"
    REQUIRES common
    PRIV_REQUIRES nvs_flash json
)
