# Pure C component (no ESP-IDF headers); registered so the target build can link it.
idf_component_register(
    SRCS "src/ais.c"
    INCLUDE_DIRS "include"
    REQUIRES common navmath n2k boatdata
)
