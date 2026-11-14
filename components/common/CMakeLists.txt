idf_component_register(
    SRCS "src/nd_fields.c" "src/nd_port_idf.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_timer freertos
)
