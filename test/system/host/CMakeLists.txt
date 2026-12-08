# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

# Every target in this directory is a non-Verilated host test or fixture and
# inherits ASan + LSan + UBSan automatically.
include("${ECONOPET_ROOT}/cmake/HostSanitizers.cmake")
econopet_enable_host_sanitizers()

econopet_add_system_support_libraries(_sanitized)
if(NOT BUILD_BOARD_TESTS)
    add_library(econopet_disk_fixtures ALIAS econopet_disk_fixtures_sanitized)
    add_library(econopet_external_io ALIAS econopet_external_io_sanitized)
endif()

if(NOT BUILD_TESTING)
    return()
endif()

set(SYSTEM_HOST_TEST_ENV "${ECONOPET_HOST_SANITIZER_ENV}")
if(ECONOPET_TEST_ENV)
    list(APPEND SYSTEM_HOST_TEST_ENV ${ECONOPET_TEST_ENV})
endif()
string(REPLACE ";" "\\;" SYSTEM_HOST_TEST_ENV_ESCAPED "${SYSTEM_HOST_TEST_ENV}")

# Discover fixture, catalog, value-type and peripheral invariants without a simulated board.
set(SYSTEM_HOST_TEST_SOURCES
    disk_fixture_test.cpp
    io_test.cpp
    types_test.cpp
    registers_test.cpp
    rom_catalog_test.cpp
    trace_core_test.cpp
    layout_test.cpp
    assembly_test.cpp
    execution_core_test.cpp
    phase_core_test.cpp
    ieee/transactions_test.cpp)
list(TRANSFORM SYSTEM_HOST_TEST_SOURCES PREPEND "${SYSTEM_TEST_DIR}/")

add_executable(econopet_system_tests ${SYSTEM_HOST_TEST_SOURCES})
target_compile_features(econopet_system_tests PRIVATE cxx_std_23)
target_link_libraries(econopet_system_tests PRIVATE
    econopet_disk_fixtures_sanitized econopet_external_io_sanitized GTest::gtest_main GTest::gmock)
# Preserve the label list through GoogleTest's generated CTest property list.
gtest_discover_tests(econopet_system_tests
    TEST_PREFIX "system."
    DISCOVERY_TIMEOUT ${SYSTEM_DISCOVERY_TIMEOUT_SECONDS}
    PROPERTIES LABELS "sys\\;system\\;host\\;unit"
        ENVIRONMENT "${SYSTEM_HOST_TEST_ENV_ESCAPED}" TIMEOUT ${SYSTEM_TEST_TIMEOUT_SECONDS})

include("${SYSTEM_TEST_DIR}/hardware_contract.cmake")
