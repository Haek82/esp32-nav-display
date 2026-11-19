# Pure C component (no ESP-IDF headers); registered so the target build can link it.
idf_component_register(
    SRCS "src/wx_parse.c"
    INCLUDE_DIRS "include"
)
