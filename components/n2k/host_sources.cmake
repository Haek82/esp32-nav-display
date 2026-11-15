# Sources of this component that build on the PC (no ESP-IDF headers).
# Read by test/host/CMakeLists.txt. Paths are relative to this file.
# codec/ (T13) and the pure parts of bus/ (T21). bus/src/n2k_twai.c is target only.
set(HOST_SOURCES
    codec/src/n2k_frame.c
    codec/src/n2k_fastpacket.c
    codec/src/n2k_name.c
    codec/src/n2k_pgn.c
    bus/src/n2k_encode.c
    bus/src/n2k_registry.c
    bus/src/n2k_node.c
    bus/src/n2k_stats.c
    bus/src/n2k_monitor.c
    bus/src/n2k_mapper.c
    bus/src/n2k_core.c)
set(HOST_INCLUDES codec/include bus/include)
