# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

cmake_minimum_required(VERSION 3.20...3.31)
project(econopet-system-tests LANGUAGES C CXX)
# Frameworks and fixtures always retain their Debug-only paranoid checks.
if("${CMAKE_BUILD_TYPE}" STREQUAL "")
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build configuration" FORCE)
endif()
if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    message(FATAL_ERROR "Host system tests require CMAKE_BUILD_TYPE=Debug")
endif()
include(CTest)

# GoogleTest discovers individual cases after the test executable is built.
# Before that discovery exists, CMake registers a NOT_BUILT placeholders to
# force a failure indicating that the tests need to be built first. Include that
# placeholder in the root system-test selection.
set_property(DIRECTORY APPEND PROPERTY LABELS sys)
option(BUILD_BOARD_TESTS "Build production-top board and host firmware tests with Verilator" OFF)

# Compile transport-independent fixtures without a board or firmware runtime.
set(SYSTEM_TEST_DIR "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(ECONOPET_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
# Forward superbuild settings while preserving inherited standalone environments.
set(ECONOPET_TEST_ENV "")
foreach(variable IN ITEMS ECONOPET_TEST_SEED_FILE ECONOPET_MEDIA_DIR)
    if(DEFINED ${variable})
        list(APPEND ECONOPET_TEST_ENV "${variable}=${${variable}}")
    endif()
endforeach()
# Preserve the environment through list expansion and GoogleTest's generated list.
set(SYSTEM_TEST_ENV_PROPERTIES "")
if(ECONOPET_TEST_ENV)
    string(REPLACE ";" "\\\\;" SYSTEM_TEST_ENV "${ECONOPET_TEST_ENV}")
    set(SYSTEM_TEST_ENV_PROPERTIES ENVIRONMENT "${SYSTEM_TEST_ENV}")
endif()

set(CHIPS_INCLUDE_DIR "${ECONOPET_ROOT}/test/external/chips/chips")
if(NOT EXISTS "${CHIPS_INCLUDE_DIR}/m6520.h" OR NOT EXISTS "${CHIPS_INCLUDE_DIR}/m6522.h")
    message(FATAL_ERROR
        "Missing chips models. Run: git submodule update --init test/external/chips")
endif()

# Create disk-fixture and external-IO libraries in the calling directory's
# compile-option scope so host/ gets sanitized variants and verilated/ does not.
function(econopet_add_system_support_libraries SUFFIX)
    add_library(econopet_disk_fixtures${SUFFIX} STATIC
        "${ECONOPET_ROOT}/test/support/test_fatal.c"
        "${ECONOPET_ROOT}/test/support/d64_fixture.c"
        "${ECONOPET_ROOT}/fw/src/ieee/diskimage.c"
        "${ECONOPET_ROOT}/fw/src/cbm/petscii.c")
    target_include_directories(econopet_disk_fixtures${SUFFIX} PUBLIC
        "${ECONOPET_ROOT}/test/support" "${ECONOPET_ROOT}/fw/src")
    set_target_properties(econopet_disk_fixtures${SUFFIX} PROPERTIES C_STANDARD 11)

    add_library(econopet_external_io${SUFFIX} STATIC "${SYSTEM_TEST_DIR}/io.cpp")
    target_compile_features(econopet_external_io${SUFFIX} PUBLIC cxx_std_23)
    target_include_directories(econopet_external_io${SUFFIX} SYSTEM PUBLIC "${CHIPS_INCLUDE_DIR}")
    target_include_directories(econopet_external_io${SUFFIX} PUBLIC
        "${SYSTEM_TEST_DIR}" "${ECONOPET_ROOT}/fw/src")
    if(SUFFIX STREQUAL "_sanitized")
        target_link_options(econopet_disk_fixtures${SUFFIX} INTERFACE
            ${ECONOPET_HOST_SANITIZER_LINK_OPTIONS})
        target_link_options(econopet_external_io${SUFFIX} INTERFACE
            ${ECONOPET_HOST_SANITIZER_LINK_OPTIONS})
    endif()
endfunction()

if(BUILD_TESTING)
    # Keep the test framework out of the reusable fixture libraries.
    include(FetchContent)
    FetchContent_Declare(googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
    include(GoogleTest)
endif()

set(SYSTEM_DISCOVERY_TIMEOUT_SECONDS 60)
set(SYSTEM_TEST_TIMEOUT_SECONDS 300)

# Partition sanitized non-Verilated host tests from unsanitized Verilated tests
# by directory scope so targets inherit the right flags automatically.
add_subdirectory(host)
if(BUILD_BOARD_TESTS)
    add_subdirectory(verilated)
endif()
