# Pure C component (no ESP-IDF headers): streamed STORED ZIP writer and CRC-32.
# Host-tested; used by main/app_update_logs.c (wave 5, O4).
idf_component_register(
    SRCS "src/zip_store.c"
    INCLUDE_DIRS "include"
)
