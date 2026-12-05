# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

find_package(verilator REQUIRED HINTS $ENV{VERILATOR_ROOT})

# Consume exactly the production design sources registered with Efinity.
set(GATEWARE_DIR "${ECONOPET_ROOT}/gw/EconoPET")
set(GATEWARE_PROJECT "${GATEWARE_DIR}/EconoPET.xml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${GATEWARE_PROJECT}")
file(STRINGS "${GATEWARE_PROJECT}" GATEWARE_ENTRIES REGEX "<efx:design_file[^>]*name=\"[^\"]+\"")
set(GATEWARE_SOURCES)
foreach(ENTRY IN LISTS GATEWARE_ENTRIES)
    string(REGEX REPLACE ".*name=\"([^\"]+)\".*" "\\1" SOURCE_PATH "${ENTRY}")
    list(APPEND GATEWARE_SOURCES "${GATEWARE_DIR}/${SOURCE_PATH}")
endforeach()

# Isolate generated models and runtime optimization from Debug framework sources.
set(VERILATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/verilated")
add_library(econopet_fpga_model STATIC)
target_compile_features(econopet_fpga_model PRIVATE cxx_std_23)
target_compile_options(econopet_fpga_model PRIVATE -O3 -march=native)
target_compile_definitions(econopet_fpga_model PRIVATE NDEBUG)
set_target_properties(econopet_fpga_model PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE)
verilate(econopet_fpga_model
    PREFIX Vsystem
    TOP_MODULE system
    DIRECTORY "${VERILATED_DIR}"
    SOURCES ${GATEWARE_SOURCES} "${GATEWARE_DIR}/sim/system.sv" "${GATEWARE_DIR}/verilator.vlt"
    # Refresh dependencies on regeneration and keep the simulator warning policy.
    VERILATOR_ARGS --make cmake --assert -O3 --timescale 1ns/1ps -Wno-fatal
        "-I${GATEWARE_DIR}/external/m6502/rtl")
target_include_directories(econopet_fpga_model SYSTEM PUBLIC
    "${VERILATED_DIR}" "${VERILATOR_ROOT}/include")

# Keep board tests independent of firmware transport. ROM fixtures require local media at runtime.
set(BOARD_TEST_SOURCES
    board_test.cpp observation_test.cpp spi_cpu_test.cpp rom_test.cpp trace_board_test.cpp
    scheduling_test.cpp configured_run_test.cpp layout_board_test.cpp assembly_board_test.cpp
    program_test.cpp memory_test.cpp program_run_test.cpp phase_test.cpp phase_integration_test.cpp
    ieee/controller_test.cpp ieee/fixture_test.cpp framework/scheduler.cpp)
list(TRANSFORM BOARD_TEST_SOURCES PREPEND "${CMAKE_CURRENT_LIST_DIR}/")
add_executable(econopet_board_tests ${BOARD_TEST_SOURCES})
target_compile_features(econopet_board_tests PRIVATE cxx_std_23)
target_link_libraries(econopet_board_tests PRIVATE econopet_fpga_model econopet_external_io GTest::gtest_main GTest::gmock)
set(BOARD_RUNTIME_DIR "${CMAKE_BINARY_DIR}/board")
set_target_properties(econopet_board_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${BOARD_RUNTIME_DIR}")

# Resolve the SID model's relative lookup-table path beside the test executable.
file(MAKE_DIRECTORY "${BOARD_RUNTIME_DIR}/external/icesid/icesid")
configure_file("${GATEWARE_DIR}/external/icesid/icesid/curve_6581.hex"
    "${BOARD_RUNTIME_DIR}/external/icesid/icesid/curve_6581.hex" COPYONLY)
gtest_discover_tests(econopet_board_tests
    TEST_PREFIX "board."
    WORKING_DIRECTORY "${BOARD_RUNTIME_DIR}"
    DISCOVERY_TIMEOUT ${SYSTEM_DISCOVERY_TIMEOUT_SECONDS}
    PROPERTIES LABELS "sys\\;system\\;board"
        ${SYSTEM_TEST_ENV_PROPERTIES} TIMEOUT ${SYSTEM_TEST_TIMEOUT_SECONDS})
