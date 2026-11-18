# Pure C component (no ESP-IDF headers): firmware image pre-check, Wi-Fi name/password
# generator, inactivity countdown. Host-tested; used by main/app_update.c (wave 5, O3).
idf_component_register(
    SRCS "src/fwu.c"
    INCLUDE_DIRS "include"
)
