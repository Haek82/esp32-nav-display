idf_component_register(
    SRCS "main.c" "app_events.c" "app_nav.c" "app_cfg.c" "app_monitor.c"
    INCLUDE_DIRS "."
    REQUIRES common board boatdata settings navmath navcore ais alarm engine logger monitor n2k victron
             nvs_flash esp_system esp_psram spi_flash heap esp_timer
)
