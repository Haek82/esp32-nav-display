# T42b: on-board scenario replay over the serial console port. Compiles to nothing unless
# CONFIG_ND_REPLAY is set (src/replay.c is wrapped in #if CONFIG_ND_REPLAY).
idf_component_register(
    SRCS "src/replay.c"
    INCLUDE_DIRS "include"
    REQUIRES common esp_common
    PRIV_REQUIRES n2k boatdata esp_driver_uart esp_timer freertos log
)

# Scaled clock for fast-forward: calls to nd_now_ms() go to __wrap_nd_now_ms() in replay.c.
if(CONFIG_ND_REPLAY AND TARGET ${COMPONENT_LIB})
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=nd_now_ms")
endif()
