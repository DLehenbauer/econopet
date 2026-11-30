# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

if(NOT EXISTS "${ECONOPET_ROOT}/fw/external/libyaml/include/yaml.h")
    message(FATAL_ERROR
        "Missing firmware headers. Run: git submodule update --init fw/external/libyaml")
endif()

# Build the bundled YAML parser without enabling its upstream tests.
function(add_system_test_yaml)
    set(BUILD_TESTING OFF)
    add_subdirectory(
        "${ECONOPET_ROOT}/fw/external/libyaml"
        "${CMAKE_CURRENT_BINARY_DIR}/libyaml"
        EXCLUDE_FROM_ALL)
endfunction()

add_system_test_yaml()
include("${ECONOPET_ROOT}/fw/cmake/Add6502BlobHeader.cmake")

# Compile real firmware logic in Debug with host platform adapters and fixtures.
add_library(econopet_host_firmware STATIC
    firmware.cpp
    "${ECONOPET_ROOT}/fw/src/config/config.c"
    "${ECONOPET_ROOT}/fw/src/driver_io.c"
    "${ECONOPET_ROOT}/fw/src/system/state.c"
    ieee/ieee_drive_spi_adapter.cpp
    ieee/ieee_drive_log_stub.c
    "${ECONOPET_ROOT}/fw/src/ieee/ieee_drive.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_media.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_addfil.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_addrel.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_begin.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_block.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_close.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_controller.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_copyall.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_copysetup.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_dskint.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_duplct.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_erproc.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_fndrel.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_frets.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_getact.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_host.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_idle.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_ieee.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_jobs.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_lookup.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_lstdir.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_map.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_new.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_newss.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_nulbuf.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_opchnl.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_open.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_parsex.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_ramvar.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_record.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_rel1.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_rel2.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_rel3.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_rel4.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_rename.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_romtbl.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_schedule.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_scrtch.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_setdrv.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_ssend.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_sstest.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_ssutil.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_system.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_trnsfr.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_tst2.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_tst3.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_tst4.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_tstflg.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_tstfnd.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_tsutil.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_vector.c"
    "${ECONOPET_ROOT}/fw/src/ieee/dos_verdir.c"
    "${ECONOPET_ROOT}/fw/src/cbm/filename.c"
    "${ECONOPET_ROOT}/fw/src/fatal.c"
    "${ECONOPET_ROOT}/fw/src/sd/path.c"
    "${ECONOPET_ROOT}/test/support/test_support.c"
    "${ECONOPET_ROOT}/test/support/test_files.c")
target_compile_features(econopet_host_firmware PUBLIC cxx_std_23 PRIVATE c_std_11)
target_include_directories(econopet_host_firmware PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_include_directories(econopet_host_firmware PRIVATE "${ECONOPET_ROOT}/fw/external/pico-vfs/include")
# C frames must unwind when a C++ simulator callback or deadline throws.
target_compile_options(econopet_host_firmware PRIVATE $<$<COMPILE_LANGUAGE:C>:-fexceptions>)
target_link_libraries(econopet_host_firmware PUBLIC
    econopet_disk_fixtures econopet_fpga_model econopet_external_io PRIVATE yaml)
# Firmware fopen reaches owned cookie-backed fixtures, not SPI mocks.
target_link_options(econopet_host_firmware INTERFACE -Wl,--wrap=fopen)

# Session tests need ROM-shaped arrays for host firmware, not private glyphs or menu code.
string(REPEAT "0x00,\n" 2048 MENU_TEST_FONT_HEADER)
string(REPEAT "0xea,\n" 256 MENU_TEST_ROM_HEADER)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/roms/901447_10.h" CONTENT "${MENU_TEST_FONT_HEADER}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/roms/menu_rom.h" CONTENT "${MENU_TEST_ROM_HEADER}")
add_library(econopet_menu_firmware STATIC
    "${ECONOPET_ROOT}/fw/src/display/char_encoding.c"
    "${ECONOPET_ROOT}/fw/src/display/display.c"
    "${ECONOPET_ROOT}/fw/src/display/window.c"
    "${ECONOPET_ROOT}/fw/src/input/pet_keyboard.c"
    "${ECONOPET_ROOT}/fw/src/driver_sync.c"
    "${ECONOPET_ROOT}/fw/src/system/system.c"
    "${ECONOPET_ROOT}/fw/src/roms/roms.c")
target_compile_options(econopet_menu_firmware PRIVATE -fexceptions -ffunction-sections -fdata-sections)
target_link_libraries(econopet_menu_firmware PUBLIC econopet_host_firmware PRIVATE yaml)
target_include_directories(econopet_menu_firmware PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_executable(econopet_menu_tests menu_session_test.cpp menu_platform.cpp framework/scheduler.cpp)
# Execute the production diagnostic ROM rather than the session-only placeholder.
find_program(CA65_EXECUTABLE ca65 REQUIRED)
find_program(LD65_EXECUTABLE ld65 REQUIRED)
set(MENU_BOOT_ROM "${CMAKE_CURRENT_BINARY_DIR}/roms/menu.rom")
add_custom_command(OUTPUT "${MENU_BOOT_ROM}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/roms"
    COMMAND "${CA65_EXECUTABLE}" -t pet -g
        -o "${CMAKE_CURRENT_BINARY_DIR}/roms/menu.o" "${ECONOPET_ROOT}/rom/src/main.s"
    COMMAND "${LD65_EXECUTABLE}" -C "${ECONOPET_ROOT}/rom/src/pet.cfg"
        -o "${MENU_BOOT_ROM}" "${CMAKE_CURRENT_BINARY_DIR}/roms/menu.o"
    DEPENDS "${ECONOPET_ROOT}/rom/src/main.s" "${ECONOPET_ROOT}/rom/src/pet.cfg"
    VERBATIM)
add_custom_target(econopet_menu_boot_rom DEPENDS "${MENU_BOOT_ROM}")
add_dependencies(econopet_menu_tests econopet_menu_boot_rom)
target_compile_definitions(econopet_menu_tests PRIVATE ECONOPET_MENU_BOOT_ROM="${MENU_BOOT_ROM}")
target_compile_features(econopet_menu_tests PRIVATE cxx_std_23)
target_link_libraries(econopet_menu_tests PRIVATE econopet_menu_firmware GTest::gtest_main)
# Unused boot/storage entry points are not host platform APIs.
target_link_options(econopet_menu_tests PRIVATE -Wl,--gc-sections -Wl,--wrap=time_us_64 -Wl,--wrap=sleep_us)
set_target_properties(econopet_menu_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${BOARD_RUNTIME_DIR}")
gtest_discover_tests(econopet_menu_tests TEST_PREFIX "menu."
    WORKING_DIRECTORY "${BOARD_RUNTIME_DIR}" DISCOVERY_TIMEOUT ${SYSTEM_DISCOVERY_TIMEOUT_SECONDS}
    PROPERTIES LABELS "sys\\;system\\;board\\;firmware"
        ${SYSTEM_TEST_ENV_PROPERTIES} TIMEOUT ${SYSTEM_TEST_TIMEOUT_SECONDS})

# Execute 'test ieee' against production gateware and fitted 6520/6522 chips in its own isolated binary.
add_executable(econopet_diag_ieee_tests
    diag_ieee_board_test.cpp menu_platform.cpp framework/scheduler.cpp
    "${ECONOPET_ROOT}/fw/src/breakpoint.c"
    "${ECONOPET_ROOT}/fw/src/cpu.c"
    "${ECONOPET_ROOT}/fw/src/diag/diag.c"
    "${ECONOPET_ROOT}/fw/src/diag/ieee.c")
add_6502_blob_header(econopet_diag_ieee_tests
    "${ECONOPET_ROOT}/fw/src/diag/ieee_worker.c"
    "${ECONOPET_ROOT}/fw/src/diag/ieee_worker_entry.s"
    "${ECONOPET_ROOT}/fw/src/diag/ieee_worker.cfg"
    "${CMAKE_CURRENT_BINARY_DIR}/diag/ieee_worker_blob.h")
target_compile_options(econopet_diag_ieee_tests PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-fexceptions> -ffunction-sections -fdata-sections)
target_compile_features(econopet_diag_ieee_tests PRIVATE cxx_std_23 c_std_11)
target_include_directories(econopet_diag_ieee_tests PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}" "${ECONOPET_ROOT}/prgs" "${ECONOPET_ROOT}/prgs/include")
target_link_libraries(econopet_diag_ieee_tests PRIVATE econopet_menu_firmware yaml GTest::gtest_main)
target_link_options(econopet_diag_ieee_tests PRIVATE
    -Wl,--gc-sections -Wl,--wrap=time_us_64 -Wl,--wrap=sleep_us
    -Wl,--wrap=menu_browser_abandon_scan -Wl,--wrap=pet_wait_for_storage_idle
    -Wl,--wrap=diag_scratch_purge -Wl,--wrap=diag_scratch_ensure_dirs
    -Wl,--wrap=diskimage_create_file)
set_target_properties(econopet_diag_ieee_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${BOARD_RUNTIME_DIR}")
gtest_discover_tests(econopet_diag_ieee_tests TEST_PREFIX "diag_ieee."
    WORKING_DIRECTORY "${BOARD_RUNTIME_DIR}" DISCOVERY_TIMEOUT ${SYSTEM_DISCOVERY_TIMEOUT_SECONDS}
    PROPERTIES LABELS "sys\\;system\\;board\\;firmware"
        ${SYSTEM_TEST_ENV_PROPERTIES} TIMEOUT ${SYSTEM_TEST_TIMEOUT_SECONDS})

# Replay external reference transactions without making private ROMs CTest inputs.
add_executable(econopet_drive_reference ieee/reference_replay.cpp framework/scheduler.cpp)
target_compile_features(econopet_drive_reference PRIVATE cxx_std_23)
target_link_libraries(econopet_drive_reference PRIVATE econopet_host_firmware)
set_target_properties(econopet_drive_reference PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${BOARD_RUNTIME_DIR}")

# Build the same PRG used for SD-card packaging for transport and tape-loader tests.
add_subdirectory("${ECONOPET_ROOT}/prgs/drive-test"
    "${CMAKE_CURRENT_BINARY_DIR}/drive-test-prg" EXCLUDE_FROM_ALL)

# Isolate firmware globals and fopen wrapping from board-only and host-only tests.
add_executable(econopet_firmware_tests
    econopet_top_smoke.cpp firmware_test.cpp waterloo_keyboard_test.cpp os9_keyboard_test.cpp ieee/drive_test.cpp
    ieee/commodore_rom_test.cpp ieee/waterloo_rom_test.cpp ieee/drive_prg_transport_test.cpp
    ieee/tape_callback_test.cpp framework/scheduler.cpp
    "${ECONOPET_ROOT}/fw/src/global.c" "${ECONOPET_ROOT}/fw/src/tape.c"
    "${ECONOPET_ROOT}/fw/src/tape_dir.c" "${ECONOPET_ROOT}/fw/src/cbm/petscii.c")
add_dependencies(econopet_firmware_tests drive-test-prg)
target_compile_features(econopet_firmware_tests PRIVATE cxx_std_23)
target_include_directories(econopet_firmware_tests PRIVATE "${ECONOPET_ROOT}/prgs/include")
target_compile_definitions(econopet_firmware_tests PRIVATE
    ECONOPET_SDCARD_CONFIG="${ECONOPET_ROOT}/sdcard/config.yaml"
    ECONOPET_DRIVE_TEST_PRG="${CMAKE_CURRENT_BINARY_DIR}/drive-test-prg/bin/drive-test.prg"
    ECONOPET_DRIVE_TEST_LABELS="${CMAKE_CURRENT_BINARY_DIR}/drive-test-prg/bin/drive-test.lbl")
target_link_libraries(econopet_firmware_tests PRIVATE
    econopet_host_firmware GTest::gtest_main GTest::gmock yaml)
target_link_options(econopet_firmware_tests PRIVATE
    -Wl,--wrap=opendir -Wl,--wrap=readdir -Wl,--wrap=closedir)
set_target_properties(econopet_firmware_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${BOARD_RUNTIME_DIR}")
gtest_discover_tests(econopet_firmware_tests
    TEST_PREFIX "firmware."
    WORKING_DIRECTORY "${BOARD_RUNTIME_DIR}"
    DISCOVERY_TIMEOUT ${SYSTEM_DISCOVERY_TIMEOUT_SECONDS}
    PROPERTIES LABELS "sys\\;system\\;board\\;firmware"
        ${SYSTEM_TEST_ENV_PROPERTIES} TIMEOUT ${SYSTEM_TEST_TIMEOUT_SECONDS})
