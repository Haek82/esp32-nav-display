cmake_minimum_required(VERSION 3.20)
project(uisim C)

# PC renderer of the real UI code (main/ui) with the real LVGL. Entry point: run.ps1.

get_filename_component(ND_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(CMAKE_C_STANDARD 17)          # gnu17, as ESP-IDF
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# ---- sdkconfig.h: generated from the real sdkconfig, so LVGL is configured as on the target ----
set(SDKCONFIG "${ND_ROOT}/sdkconfig")
if(NOT EXISTS "${SDKCONFIG}")
    message(FATAL_ERROR "${SDKCONFIG} not found: build the firmware once (tools/build.ps1)")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SDKCONFIG}" "${ND_ROOT}/version.txt")
file(STRINGS "${SDKCONFIG}" _lines REGEX "^CONFIG_")
set(_h "/* Generated from ../../sdkconfig by tools/uisim/CMakeLists.txt */\n#pragma once\n")
foreach(_l IN LISTS _lines)
    if(_l MATCHES "^(CONFIG_[A-Za-z0-9_]+)=(.*)$")
        set(_v "${CMAKE_MATCH_2}")
        if(_v STREQUAL "y")
            set(_v 1)
        endif()
        string(APPEND _h "#define ${CMAKE_MATCH_1} ${_v}\n")
    endif()
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/gen/sdkconfig.h" CONTENT "${_h}" @ONLY)

file(STRINGS "${ND_ROOT}/version.txt" UISIM_VERSION LIMIT_COUNT 1)

set(LVGL_DIR "${ND_ROOT}/managed_components/lvgl__lvgl")
if(NOT EXISTS "${LVGL_DIR}/lvgl.h")
    message(FATAL_ERROR "LVGL not found in ${LVGL_DIR}: build the firmware once")
endif()
set(LV_DEFS LV_CONF_KCONFIG_EXTERNAL_INCLUDE="sdkconfig.h")

# ---- LVGL (warnings hidden) ----
file(GLOB_RECURSE LVGL_SRCS "${LVGL_DIR}/src/*.c")
add_library(lvgl STATIC ${LVGL_SRCS})
target_include_directories(lvgl PUBLIC "${LVGL_DIR}" "${CMAKE_BINARY_DIR}/gen")
target_compile_definitions(lvgl PUBLIC ${LV_DEFS})
target_compile_options(lvgl PRIVATE -w)

# ---- Pure C components, the same list as the host tests (host_sources.cmake) ----
file(GLOB_RECURSE _hs_files CONFIGURE_DEPENDS "${ND_ROOT}/components/*.cmake")
list(FILTER _hs_files INCLUDE REGEX "/host_sources\\.cmake$")
set(COMP_SRCS "")
set(COMP_INCS "")
foreach(_hs IN LISTS _hs_files)
    get_filename_component(_dir "${_hs}" DIRECTORY)
    unset(HOST_SOURCES)
    unset(HOST_INCLUDES)
    include("${_hs}")
    foreach(_s IN LISTS HOST_SOURCES)
        list(APPEND COMP_SRCS "${_dir}/${_s}")
    endforeach()
    foreach(_i IN LISTS HOST_INCLUDES)
        list(APPEND COMP_INCS "${_dir}/${_i}")
    endforeach()
endforeach()
# Headers of target-only components (implemented by the stubs).
foreach(_c board netsta replay)
    list(APPEND COMP_INCS "${ND_ROOT}/components/${_c}/include")
endforeach()

# ---- The real UI and the pure parts of main/ ----
file(GLOB UI_SRCS CONFIGURE_DEPENDS "${ND_ROOT}/main/ui/*.c")
file(GLOB FONT_SRCS CONFIGURE_DEPENDS "${ND_ROOT}/main/ui/fonts/*.c")
set(APP_SRCS "${ND_ROOT}/main/app_cfg.c" "${ND_ROOT}/main/app_monitor.c" "${ND_ROOT}/main/app_ruuvi.c")
# app_ruuvi.c carries the RUUDEMO tags under CONFIG_ND_PERF; only that file gets it.
set_source_files_properties("${ND_ROOT}/main/app_ruuvi.c" PROPERTIES COMPILE_DEFINITIONS CONFIG_ND_PERF=1)

set(SIM_SRCS sim_main.c sim_platform.c sim_app.c sim_demo.c sim_dump.c)

# MinGW (PE) + optimisation mishandles the weak page placeholders next to their strong overrides (crash in
# ui_pages_tick): no optimisation for the two files that define placeholders.
set_source_files_properties("${ND_ROOT}/main/ui/ui_pages.c" "${ND_ROOT}/main/ui/ui_page_settings.c"
    PROPERTIES COMPILE_OPTIONS -O0)

add_executable(uisim ${SIM_SRCS} ${UI_SRCS} ${FONT_SRCS} ${APP_SRCS} ${COMP_SRCS})
target_include_directories(uisim PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/stubs" "${CMAKE_BINARY_DIR}/gen"
    "${ND_ROOT}/main" "${ND_ROOT}/main/ui" ${COMP_INCS})
target_compile_definitions(uisim PRIVATE __USE_MINGW_ANSI_STDIO=1 UISIM_VERSION="${UISIM_VERSION}")
target_compile_options(uisim PRIVATE -Wall -Wextra -g
    -include "${CMAKE_CURRENT_SOURCE_DIR}/sim_compat.h")
target_link_libraries(uisim PRIVATE lvgl m shell32)
target_link_options(uisim PRIVATE -static)
