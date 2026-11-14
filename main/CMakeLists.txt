idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES common board esp_system esp_psram spi_flash heap
)
