# NMEA 2000 component. codec/ is pure C (T13); bus/ (TWAI, address claim,
# registry) is added by T21 and appends its sources below.
set(N2K_CODEC_SRCS
    codec/src/n2k_frame.c
    codec/src/n2k_fastpacket.c
    codec/src/n2k_name.c
    codec/src/n2k_pgn.c)

idf_component_register(
    SRCS ${N2K_CODEC_SRCS}
    INCLUDE_DIRS "codec/include"
    REQUIRES common
)
