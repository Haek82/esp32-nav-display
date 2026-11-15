# UI sources (main/ui): core, frame, page registry, one file per page task (T31..T37: add yours
# to UI_PAGE_SRCS) and the generated fonts.
# WHOLE_ARCHIVE: the weak hooks (app_ui_start/...) in main.c and the weak page placeholders in
# ui_pages.c are overridden by strong definitions in other objects of this component; without it
# the linker would not pull those objects out of the archive.
set(UI_SRCS
    "ui/ui_core.c"
    "ui/ui_theme.c"
    "ui/ui_fmt.c"
    "ui/ui_frame.c"
    "ui/ui_pages.c"
    "ui/fonts/nd_num_24.c"
    "ui/fonts/nd_num_34.c"
    "ui/fonts/nd_num_42.c"
    "ui/fonts/nd_num_52.c"
    "ui/fonts/nd_num_76.c"
    "ui/fonts/nd_ui_12.c"
    "ui/fonts/nd_ui_14.c"
    "ui/fonts/nd_ui_15.c"
    "ui/fonts/nd_ui_18.c"
)
set(UI_PAGE_SRCS
    # "ui/ui_page_dash.c"      T31
    # "ui/ui_page_nav.c"       T32
    # "ui/ui_page_wind.c"      T33
    # "ui/ui_page_ais.c"       T34
    # "ui/ui_page_energy.c"    T35
    # "ui/ui_page_graphs.c"    T36
    # "ui/ui_page_settings.c"  T37
)

idf_component_register(
    SRCS "main.c" "app_events.c" "app_nav.c" "app_cfg.c" "app_monitor.c" ${UI_SRCS} ${UI_PAGE_SRCS}
    INCLUDE_DIRS "." "ui"
    REQUIRES common board boatdata settings navmath navcore ais alarm engine logger monitor n2k victron
             nvs_flash esp_system esp_psram spi_flash heap esp_timer esp_lcd lvgl__lvgl
    WHOLE_ARCHIVE
)
