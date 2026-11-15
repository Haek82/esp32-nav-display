# T14 parse + T26 ble sources. vic_ble.c is target-only and uncompiled so far
# (not in host_sources.cmake). Needs the NimBLE host (CONFIG_BT_NIMBLE_ENABLED).
idf_component_register(
    SRCS "parse/src/aes128.c" "parse/src/vic_parse.c" "parse/src/vic_names.c"
         "ble/src/vic_map.c" "ble/src/vic_ble.c"
    INCLUDE_DIRS "parse/include" "ble/include"
    REQUIRES common boatdata settings
    PRIV_REQUIRES bt
)
