cmake_minimum_required(VERSION 3.20)
project(nd_host C)

# Host (PC) test harness. Plain CMake, not an ESP-IDF project.
# Entry point: tools/test.ps1

set(UNITY_DIR "C:/esp/v5.5.4/esp-idf/components/unity/unity/src"
    CACHE PATH "Unity sources from ESP-IDF v5.5.4 (not copied into the repo)")
if(NOT EXISTS "${UNITY_DIR}/unity.c")
    message(FATAL_ERROR "Unity not found: ${UNITY_DIR}/unity.c (set UNITY_DIR)")
endif()

get_filename_component(ND_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(ND_COMPONENTS "${ND_ROOT}/components")
set(ND_CFLAGS -std=c11 -Wall -Wextra -Werror)

enable_testing()
add_compile_definitions(UNITY_INCLUDE_DOUBLE)

# ---- Unity (warnings are not errors here) -----------------------------------
add_library(unity STATIC "${UNITY_DIR}/unity.c")
target_include_directories(unity PUBLIC "${UNITY_DIR}")
target_compile_options(unity PRIVATE -std=c11)

# ---- Collect host sources from every components/**/host_sources.cmake -------
file(GLOB_RECURSE ND_HOST_CMAKE_FILES CONFIGURE_DEPENDS "${ND_COMPONENTS}/*.cmake")
list(FILTER ND_HOST_CMAKE_FILES INCLUDE REGEX "/host_sources\\.cmake$")

set(ND_LIB_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/nd_port_host.c")
set(ND_LIB_INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}")

foreach(_hs IN LISTS ND_HOST_CMAKE_FILES)
    get_filename_component(_hs_dir "${_hs}" DIRECTORY)
    unset(HOST_SOURCES)
    unset(HOST_INCLUDES)
    include("${_hs}")
    # A component still being written may list files that don't exist yet.
    # Skip the whole component (with a warning) instead of breaking everyone.
    set(_hs_srcs "")
    set(_hs_ok TRUE)
    foreach(_src IN LISTS HOST_SOURCES)
        cmake_path(ABSOLUTE_PATH _src BASE_DIRECTORY "${_hs_dir}" NORMALIZE OUTPUT_VARIABLE _abs)
        if(NOT EXISTS "${_abs}")
            message(WARNING "nd_host: skipping ${_hs_dir}, missing ${_abs}")
            set(_hs_ok FALSE)
            break()
        endif()
        list(APPEND _hs_srcs "${_abs}")
    endforeach()
    if(NOT _hs_ok)
        list(APPEND ND_SKIPPED_DIRS "${_hs_dir}")
        continue()
    endif()
    list(APPEND ND_LIB_SOURCES ${_hs_srcs})
    foreach(_inc IN LISTS HOST_INCLUDES)
        cmake_path(ABSOLUTE_PATH _inc BASE_DIRECTORY "${_hs_dir}" NORMALIZE OUTPUT_VARIABLE _abs)
        list(APPEND ND_LIB_INCLUDES "${_abs}")
    endforeach()
    message(STATUS "nd_host: using ${_hs}")
endforeach()

list(REMOVE_DUPLICATES ND_LIB_SOURCES)
list(REMOVE_DUPLICATES ND_LIB_INCLUDES)

add_library(nd_host STATIC ${ND_LIB_SOURCES})
target_include_directories(nd_host PUBLIC ${ND_LIB_INCLUDES})
target_compile_options(nd_host PRIVATE ${ND_CFLAGS})

# ---- One executable per components/**/test/host/test_*.c --------------------
file(GLOB_RECURSE ND_ALL_C_FILES CONFIGURE_DEPENDS "${ND_COMPONENTS}/*.c")
list(FILTER ND_ALL_C_FILES INCLUDE REGEX "/test/host/test_[^/]*\\.c$")

foreach(_test_src IN LISTS ND_ALL_C_FILES)
    set(_skip FALSE)
    foreach(_sd IN LISTS ND_SKIPPED_DIRS)
        string(FIND "${_test_src}" "${_sd}/" _pos)
        if(_pos EQUAL 0)
            set(_skip TRUE)
        endif()
    endforeach()
    if(_skip)
        continue()
    endif()
    # components/<comp>/test/host/test_<area>.c -> test target "<comp>_test_<area>"
    string(REGEX REPLACE "^.*/components/([^/]+)/test/host/([^/]+)\\.c$"
           "\\1_\\2" _test_name "${_test_src}")
    add_executable(${_test_name} "${_test_src}")
    target_compile_options(${_test_name} PRIVATE ${ND_CFLAGS})
    target_link_libraries(${_test_name} PRIVATE nd_host unity m)
    add_test(NAME ${_test_name} COMMAND ${_test_name})
endforeach()
