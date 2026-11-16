# NMEA 2000 component. codec/ and the pure parts of bus/ build on the PC too
# (see host_sources.cmake); bus/src/n2k_twai.c is the TWAI platform layer.
set(N2K_CODEC_SRCS
    codec/src/n2k_frame.c
    codec/src/n2k_fastpacket.c
    codec/src/n2k_name.c
    codec/src/n2k_pgn.c)

set(N2K_BUS_SRCS
    bus/src/n2k_encode.c
    bus/src/n2k_registry.c
    bus/src/n2k_node.c
    bus/src/n2k_stats.c
    bus/src/n2k_monitor.c
    bus/src/n2k_mapper.c
    bus/src/n2k_core.c
    bus/src/n2k_twai.c)

idf_component_register(
    SRCS ${N2K_CODEC_SRCS} ${N2K_BUS_SRCS}
    INCLUDE_DIRS "codec/include" "bus/include"
    REQUIRES common boatdata
    PRIV_REQUIRES esp_driver_twai esp_timer esp_system freertos log
)
