# NOTE: not compiled yet (root build restricted during wave 2). log_sd.c is unverified.
idf_component_register(
    SRCS "src/log_channels.c" "src/log_rings.c" "src/log_csv.c"
         "src/log_candump.c" "src/log_refill.c" "src/log_sd.c"
    INCLUDE_DIRS "include"
    REQUIRES common boatdata
    PRIV_REQUIRES fatfs vfs esp_timer freertos heap)
