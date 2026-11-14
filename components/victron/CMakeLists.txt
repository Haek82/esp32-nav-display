# T14 parse sources. T26 will add ble/ sources and an esp_timer/bt REQUIRES.
idf_component_register(
    SRCS "parse/src/aes128.c" "parse/src/vic_parse.c" "parse/src/vic_names.c"
    INCLUDE_DIRS "parse/include"
    REQUIRES common
)
