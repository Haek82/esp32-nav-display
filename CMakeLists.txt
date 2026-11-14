cmake_minimum_required(VERSION 3.16)

# T40 removes this restriction. Until then only the scaffold and the shared
# component are built, because the other components are still being written.
# bt, fatfs and espcoredump are listed so their Kconfig symbols (NimBLE, FATFS
# LFN, coredump) exist and sdkconfig.defaults is applied rather than ignored.
set(COMPONENTS main common board bt fatfs espcoredump)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(nav_display)
