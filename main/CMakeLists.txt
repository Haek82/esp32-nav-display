# UI sources (main/ui): core, frame, page registry, one file per page (globbed below) and the generated fonts.
# WHOLE_ARCHIVE: the weak hooks (app_ui_start/...) in main.c and the weak page placeholders in
# ui_pages.c are overridden by strong definitions in other objects of this component; without it
# the linker would not pull those objects out of the archive.
set(UI_SRCS
    "ui/ui_core.c"
    "ui/ui_theme.c"
    "ui/ui_fmt.c"
    "ui/ui_frame.c"
    "ui/ui_pages.c"
    "ui/ui_update.c"
    "ui/ui_lvmem.c"
    "ui/ui_ruuvi.c"
    "ui/fonts/nd_num_24.c"
    "ui/fonts/nd_num_34.c"
    "ui/fonts/nd_num_42.c"
    "ui/fonts/nd_num_52.c"
    "ui/fonts/nd_num_62.c"
    "ui/fonts/nd_num_76.c"
    "ui/fonts/nd_ui_12.c"
    "ui/fonts/nd_ui_14.c"
    "ui/fonts/nd_ui_15.c"
    "ui/fonts/nd_ui_18.c"
)
# One file per page (T31..T37): ui/ui_page_<name>.c, picked up automatically,
# so parallel page tasks never edit this file. (No CONFIGURE_DEPENDS: ESP-IDF runs this
# file in script mode during its requirements scan. A new page needs a reconfigure.)
file(GLOB UI_PAGE_SRCS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} "ui/ui_page_*.c")

idf_component_register(
    SRCS "main.c" "app_events.c" "app_nav.c" "app_cfg.c" "app_monitor.c" "app_perf.c" "app_ota.c" "app_update.c" "app_update_test.c" "app_update_logs.c" "app_wifi.c" "app_weather.c" "app_ruuvi.c" ${UI_SRCS} ${UI_PAGE_SRCS}
    INCLUDE_DIRS "." "ui"
    REQUIRES common board boatdata settings navmath navcore ais alarm engine logger monitor n2k victron replay
             nvs_flash esp_system esp_psram spi_flash heap esp_timer esp_lcd lvgl__lvgl esp_app_format app_update
             fwupdate logzip netsta weather ruuvi esp_driver_uart fatfs esp_wifi esp_netif esp_event esp_http_server
    EMBED_TXTFILES "web/maintenance.html"
    WHOLE_ARCHIVE
)
