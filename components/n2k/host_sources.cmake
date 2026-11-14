# Sources of this component that build on the PC (no ESP-IDF headers).
# Read by test/host/CMakeLists.txt. Paths are relative to this file.
# codec/ only; T21 adds bus/ entries for its pure parts.
set(HOST_SOURCES
    codec/src/n2k_frame.c
    codec/src/n2k_fastpacket.c
    codec/src/n2k_name.c
    codec/src/n2k_pgn.c)
set(HOST_INCLUDES codec/include)
