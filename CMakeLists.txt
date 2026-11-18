cmake_minimum_required(VERSION 3.16)


include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Firmware version (shown in About, checked by the update page): version.txt wins when
# present (release builds), otherwise ESP-IDF falls back to `git describe --always --tags --dirty`.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/version.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/version.txt")
    file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/version.txt" PROJECT_VER LIMIT_COUNT 1)
endif()
project(nav_display)
