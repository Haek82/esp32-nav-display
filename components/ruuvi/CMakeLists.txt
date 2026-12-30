# RuuviTag data format 5 decoder and tag table (wave 7, R2; SPEC 18). Pure C.
# The host build (test/host) uses host_sources.cmake instead.
idf_component_register(
    SRCS "src/ruu_parse.c" "src/ruu_tab.c"
    INCLUDE_DIRS "include"
    REQUIRES common
)
