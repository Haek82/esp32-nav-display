# Pure C component (no ESP-IDF headers); registered only so the target build can link it.
idf_component_register(
    SRCS "src/mon.c"
    INCLUDE_DIRS "include"
    REQUIRES common boatdata alarm
)
