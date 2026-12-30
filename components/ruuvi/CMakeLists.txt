# RuuviTag decoder, tag table (R2) and service logic (R3); SPEC 18. Pure C.
# The host build (test/host) uses host_sources.cmake instead.
idf_component_register(
    SRCS "src/ruu_parse.c" "src/ruu_tab.c" "src/ruu_svc.c" "src/ruu_hist.c"
    INCLUDE_DIRS "include"
    REQUIRES common boatdata settings
)
