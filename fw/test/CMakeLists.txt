project("firmware-test"
    VERSION 0.1.0
    LANGUAGES C)

# Load version generation, DOS source list, and external dependencies for the host target.
include(${FW_DIR}/cmake/AddVersionHeader.cmake)
include(${FW_DIR}/cmake/DosSources.cmake)
include(${FW_DIR}/../cmake/HostSanitizers.cmake)

option(ECONOPET_DOS_COVERAGE "Instrument DOS engine sources with gcov" OFF)

# Shared path variables needed by both the isolated oracle model and host tests.
set(EXTERNAL_DIR ${FW_DIR}/external)
set(SRC_DIR ${FW_DIR}/src)
set(TEST_DIR ${FW_DIR}/test)
get_filename_component(TEST_SUPPORT_DIR "${FW_DIR}/../test/support" ABSOLUTE)
get_filename_component(PRGS_DIR "${FW_DIR}/../prgs" ABSOLUTE)
econopet_get_dos_sources(DOS_ENGINE_SOURCES "${SRC_DIR}/ieee")

# Resolve cached drive ROM chips once for both rom_oracle_model and dos_oracle_verify.
set(_ECONOPET_EXPLICIT_DRIVE_ROMS_DIR "")
if(DEFINED ECONOPET_DRIVE_ROMS_DIR AND NOT "${ECONOPET_DRIVE_ROMS_DIR}" STREQUAL "")
    set(_ECONOPET_EXPLICIT_DRIVE_ROMS_DIR "${ECONOPET_DRIVE_ROMS_DIR}")
elseif(DEFINED ENV{ECONOPET_DRIVE_ROMS_DIR} AND NOT "$ENV{ECONOPET_DRIVE_ROMS_DIR}" STREQUAL "")
    set(ECONOPET_DRIVE_ROMS_DIR "$ENV{ECONOPET_DRIVE_ROMS_DIR}")
elseif(DEFINED ENV{ECONOPET_ASSETS_DIR} AND NOT "$ENV{ECONOPET_ASSETS_DIR}" STREQUAL "")
    set(ECONOPET_DRIVE_ROMS_DIR "$ENV{ECONOPET_ASSETS_DIR}/drive-roms")
else()
    set(ECONOPET_DRIVE_ROMS_DIR "/opt/econopet/drive-roms")
endif()

# Build the 6502 reference oracle model in its own unsanitized directory scope
# before enabling directory-wide host sanitizers below.
add_subdirectory(oracle_model)

# Enable ASan + LSan + UBSan by default for all host firmware test targets
# unless collecting gcov coverage (sanitizer trap arcs distort branch graphs).
if(NOT ECONOPET_DOS_COVERAGE)
    econopet_enable_host_sanitizers()
endif()

# Temporarily disable BUILD_TESTING for libyaml
set(BUILD_TESTING OFF CACHE BOOL "Disable testing for libyaml" FORCE)
add_subdirectory(
    ${EXTERNAL_DIR}/libyaml
    ${CMAKE_BINARY_DIR}/libyaml)
# Restore BUILD_TESTING to its original value
set(BUILD_TESTING ON CACHE BOOL "Enable testing for the rest of the project" FORCE)

FIND_PATH(CHECK_INCLUDE_DIR check.h)
FIND_LIBRARY(CHECK_LIBRARIES NAMES check)

add_executable(${PROJECT_NAME}
    ${SRC_DIR}/config/config.c
    ${SRC_DIR}/cbm/filename.c
    ${SRC_DIR}/cbm/petscii.c
    ${SRC_DIR}/cpu.c
    ${SRC_DIR}/diag/log/log.c
    ${SRC_DIR}/diag/diag.c
    ${SRC_DIR}/diag/drive.c
    ${SRC_DIR}/diag/ieee.c
    ${SRC_DIR}/diag/mem.c
    ${SRC_DIR}/diag/scratch.c
    ${SRC_DIR}/diag/sd_confirm.c
    ${SRC_DIR}/diag/runner.c
    ${SRC_DIR}/diag/target.c
    ${SRC_DIR}/display/char_encoding.c
    ${SRC_DIR}/display/display.c
    ${SRC_DIR}/display/window.c
    ${SRC_DIR}/driver_sync.c
    ${SRC_DIR}/fatal.c
    ${SRC_DIR}/fpga_image.c
    ${SRC_DIR}/roms/roms.c
    ${SRC_DIR}/roms/checksum.c
    ${SRC_DIR}/sd/path.c
    ${SRC_DIR}/sd/activity.c
    ${SRC_DIR}/input/input_controls.c
    ${SRC_DIR}/input/input.c
    ${SRC_DIR}/input/input_actions.c
    ${SRC_DIR}/input/input_routing.c
    ${SRC_DIR}/input/input_uart.c
    ${SRC_DIR}/input/pet_keyboard.c
    ${SRC_DIR}/input/keyboard_core.c
    ${SRC_DIR}/input/term_inject.c
    ${SRC_DIR}/pet.c
    ${SRC_DIR}/global.c
    ${SRC_DIR}/menu/menu_config.c
    ${SRC_DIR}/menu/menu.c
    ${SRC_DIR}/menu/menu_browser.c
    ${SRC_DIR}/menu/menu_ui.c
    ${SRC_DIR}/system/state.c
    ${SRC_DIR}/system/system.c
    ${SRC_DIR}/ui/tui.c
    ${SRC_DIR}/ui/cli.c
    ${SRC_DIR}/ui/console.c
    ${SRC_DIR}/breakpoint.c
    ${SRC_DIR}/tape_dir.c
    ${SRC_DIR}/ieee/diskimage.c
    ${SRC_DIR}/ieee/diskimage_file.c
    ${SRC_DIR}/ieee/dos_media.c
    ${DOS_ENGINE_SOURCES}
    ${SRC_DIR}/ieee/ieee_drive.c
    ${SRC_DIR}/ieee/ieee_io.c
    ${SRC_DIR}/usb/keyscan.c
    ${SRC_DIR}/usb/keyboard.c
    ${SRC_DIR}/usb/keymap.c
    ${SRC_DIR}/usb/keystate.c
    ${TEST_DIR}/breakpoint_test.c
    ${TEST_DIR}/char_encoding_test.c
    ${TEST_DIR}/config_parser_test.c
    ${TEST_DIR}/cpu_test.c
    ${TEST_DIR}/crtc_test.c
    ${TEST_DIR}/display_test.c
    ${TEST_DIR}/diag_ieee_test.c
    ${TEST_DIR}/diag_test.c
    ${TEST_DIR}/diag_sd_stub.c
    ${TEST_DIR}/fatal_error_test.c
    ${TEST_DIR}/diskimage_test.c
    ${TEST_DIR}/dos_media_test.c
    ${TEST_DIR}/dos_rel_test.c
    ${TEST_DIR}/dos_test.c
    ${TEST_DIR}/dos_core_test.c
    ${TEST_DIR}/global_test.c
    ${TEST_DIR}/fpga_image_test.c
    ${TEST_DIR}/ieee_drive_test.c
    ${TEST_DIR}/input_test.c
    ${TEST_DIR}/keyscan_test.c
    ${TEST_DIR}/keyboard_test.c
    ${TEST_DIR}/keystate_test.c
    ${TEST_DIR}/log_test.c
    ${TEST_DIR}/main.c
    ${TEST_DIR}/menu_browser_test.c
    ${TEST_DIR}/menu_ui_test.c
    ${TEST_DIR}/menu_session_test.c
    ${TEST_SUPPORT_DIR}/test_support.c
    ${TEST_SUPPORT_DIR}/test_files.c
    ${TEST_SUPPORT_DIR}/test_fatal.c
    ${TEST_SUPPORT_DIR}/d64_fixture.c
    ${TEST_DIR}/mock.c
    ${TEST_DIR}/petscii_test.c
    ${TEST_DIR}/roms_test.c
    ${TEST_DIR}/system_state_test.c
    ${TEST_DIR}/system_session_test.c
    ${TEST_DIR}/sd_activity_test.c
    ${TEST_DIR}/tape_dir_test.c
    ${TEST_DIR}/test_support_test.c
    ${TEST_DIR}/tui_test.c
    ${TEST_DIR}/window_test.c
)

# ROM boot-routing tests do not execute CPU instructions or inspect glyph content.
foreach(header 901447_10 menu_rom)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/roms/${header}.h"
        CONTENT "// SPDX-License-Identifier: CC0-1.0\n0x00,\n")
endforeach()

include(${FW_DIR}/cmake/AddRomHeader.cmake)
include(${FW_DIR}/cmake/Add6502BlobHeader.cmake)
add_subdirectory("${PRGS_DIR}/diag/drive-test"
    "${CMAKE_CURRENT_BINARY_DIR}/drive-test-prg" EXCLUDE_FROM_ALL)
add_rom_header(${PROJECT_NAME}
    ${SRC_DIR}/usb/us.ukm
    ${CMAKE_CURRENT_BINARY_DIR}/usb/us_keymap.h
)
add_rom_header(${PROJECT_NAME}
    "${CMAKE_CURRENT_BINARY_DIR}/drive-test-prg/bin/drive-test.prg"
    "${CMAKE_CURRENT_BINARY_DIR}/diag/drive_test_prg.h"
    drive-test-prg
)
add_6502_blob_header(${PROJECT_NAME}
    ${SRC_DIR}/diag/ieee_worker.c
    ${SRC_DIR}/diag/ieee_worker_entry.s
    ${SRC_DIR}/diag/ieee_worker.cfg
    ${CMAKE_CURRENT_BINARY_DIR}/diag/ieee_worker_blob.h
)

# Link the host test dependencies before enabling fixture-backed stdio.
target_link_libraries(${PROJECT_NAME}
    ${CHECK_LIBRARIES}
    subunit
    m
    yaml)

# Route firmware fopen() calls through test_files.c so registered disk fixtures use
# in-memory cookie-backed FILE handles, while other paths use the real fopen().
target_link_options(${PROJECT_NAME} PRIVATE
    -Wl,--wrap=fopen -Wl,--wrap=time_us_64 -Wl,--wrap=term_inject_char
    -Wl,--wrap=ieee_drive_task -Wl,--wrap=menu_enter)
target_link_options(${PROJECT_NAME} PRIVATE -Wl,--wrap=gpio_put -Wl,--wrap=sleep_us)
target_link_options(${PROJECT_NAME} PRIVATE -Wl,--wrap=gpio_init -Wl,--wrap=gpio_set_dir)
target_link_options(${PROJECT_NAME} PRIVATE -Wl,--wrap=fatal_halt)
target_link_options(${PROJECT_NAME} PRIVATE -Wl,--wrap=diag_loop -Wl,--wrap=diag_complete_halt)
target_link_options(${PROJECT_NAME} PRIVATE
    -Wl,--wrap=display_task -Wl,--wrap=display_term_begin -Wl,--wrap=display_term_end
    -Wl,--wrap=display_term_refresh)
target_link_options(${PROJECT_NAME} PRIVATE
    -Wl,--wrap=opendir -Wl,--wrap=lstat -Wl,--wrap=readdir)
# Preserve useful stack frames in Debug tests.
target_compile_options(${PROJECT_NAME} PRIVATE -fno-omit-frame-pointer)
target_include_directories(${PROJECT_NAME} PRIVATE
    "${TEST_DIR}" "${TEST_SUPPORT_DIR}" "${PRGS_DIR}/diag" "${PRGS_DIR}/diag/common"
    "${FW_DIR}/../test/external/chips")
target_include_directories(${PROJECT_NAME} PRIVATE "${EXTERNAL_DIR}/pico-vfs/include")

# Exercise report handling with TinyUSB's real HID definitions, without its hardware runtime.
target_include_directories(${PROJECT_NAME} PRIVATE "${PICO_SDK_PATH}/lib/tinyusb/src")
target_compile_definitions(${PROJECT_NAME} PRIVATE ECONOPET_TEST_TINYUSB CFG_TUSB_MCU=OPT_MCU_NONE)

# Exercise the physical fatal renderer with the linked ROM, display and SPI fixtures.
target_compile_definitions(${PROJECT_NAME} PRIVATE ECONOPET_TEST_FATAL_DISPLAY)

# Generate version header in build directory
add_version_header(${PROJECT_NAME})

# Include directories
include_directories(
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${EXTERNAL_DIR}/libyaml/include"
    "${SRC_DIR}")

# Enable testing
enable_testing()

# Add the test executable as a CTest test
add_test(
    NAME firmware_tests
    COMMAND ${PROJECT_NAME}
)

# Exercise filesystem identity with real FatFs, not the stdio fixture's alias table.
set(FATFS_DIR "${EXTERNAL_DIR}/pico-vfs/vendor/ff15/source")
add_executable(sd-path-test
    sd_path_test.c
    "${SRC_DIR}/sd/resolve.c"
    "${FATFS_DIR}/ff.c"
    "${FATFS_DIR}/ffsystem.c"
    "${FATFS_DIR}/ffunicode.c")
target_include_directories(sd-path-test PRIVATE
    "${TEST_SUPPORT_DIR}" "${SRC_DIR}" "${FATFS_DIR}"
    "${EXTERNAL_DIR}/pico-vfs/include/filesystem/ChaN")
target_link_libraries(sd-path-test PRIVATE ${CHECK_LIBRARIES} subunit m)
add_test(NAME sd_path_tests COMMAND sd-path-test)

add_executable(sd-diag-test
    sd_diag_test.c
    sd_diag_mock.c
    "${SRC_DIR}/diag/diag.c"
    "${SRC_DIR}/diag/sd.c"
    "${SRC_DIR}/sd/sd.c"
    "${SRC_DIR}/sd/path.c"
    "${SRC_DIR}/sd/resolve.c"
    "${SRC_DIR}/display/char_encoding.c"
    "${SRC_DIR}/display/display.c"
    "${SRC_DIR}/display/window.c"
    "${SRC_DIR}/system/state.c"
    "${SRC_DIR}/global.c"
    "${TEST_SUPPORT_DIR}/test_support.c"
    "${TEST_SUPPORT_DIR}/test_fatal.c"
    "${EXTERNAL_DIR}/pico-vfs/src/blockdevice/heap.c"
    "${EXTERNAL_DIR}/pico-vfs/src/filesystem/fat.c"
    "${FATFS_DIR}/ff.c"
    "${FATFS_DIR}/ffsystem.c"
    "${FATFS_DIR}/ffunicode.c")
# Keep fake SDK declarations and storage interposition exclusive to the host fixture.
target_include_directories(sd-diag-test PRIVATE
    "${TEST_DIR}/sd_diag_mocks"
    "${TEST_SUPPORT_DIR}" "${TEST_DIR}" "${SRC_DIR}"
    "${FATFS_DIR}"
    "${EXTERNAL_DIR}/pico-vfs/include"
    "${EXTERNAL_DIR}/pico-vfs/include/filesystem/ChaN")
target_compile_options(sd-diag-test PRIVATE -fno-omit-frame-pointer)
target_link_options(sd-diag-test PRIVATE
    -Wl,--wrap=calloc
    -Wl,--wrap=sd_blockdevice -Wl,--wrap=sd_fat_filesystem
    -Wl,--wrap=sd_mount_root -Wl,--wrap=sd_unmount_root
    -Wl,--wrap=open -Wl,--wrap=close -Wl,--wrap=read -Wl,--wrap=write
    -Wl,--wrap=lseek -Wl,--wrap=fstat -Wl,--wrap=stat
    -Wl,--wrap=mkdir -Wl,--wrap=rename -Wl,--wrap=unlink -Wl,--wrap=rmdir
    -Wl,--wrap=remove -Wl,--wrap=fopen)
target_link_libraries(sd-diag-test PRIVATE ${CHECK_LIBRARIES} subunit m)
add_test(NAME sd_diag_tests COMMAND sd-diag-test)

# Exercise production initialization without interposing its root-state helpers.
add_executable(sd-init-test
    sd_init_test.c
    "${SRC_DIR}/sd/sd.c"
    "${SRC_DIR}/sd/path.c"
    "${SRC_DIR}/sd/activity.c"
    "${SRC_DIR}/global.c"
    "${TEST_SUPPORT_DIR}/test_support.c"
    "${TEST_SUPPORT_DIR}/test_fatal.c"
    "${EXTERNAL_DIR}/pico-vfs/src/blockdevice/heap.c"
    "${EXTERNAL_DIR}/pico-vfs/src/filesystem/fat.c"
    "${FATFS_DIR}/ff.c"
    "${FATFS_DIR}/ffsystem.c"
    "${FATFS_DIR}/ffunicode.c")
target_include_directories(sd-init-test PRIVATE
    "${TEST_SUPPORT_DIR}" "${SRC_DIR}"
    "${FATFS_DIR}"
    "${EXTERNAL_DIR}/pico-vfs/include"
    "${EXTERNAL_DIR}/pico-vfs/include/filesystem/ChaN")
target_link_options(sd-init-test PRIVATE -Wl,--wrap=filesystem_fat_create)
target_link_libraries(sd-init-test PRIVATE ${CHECK_LIBRARIES} subunit m)
add_test(NAME sd_init_tests COMMAND sd-init-test)

# Exercise drive diagnostic scratch-tree and media setup against real FatFs.
add_executable(diag-drive-test
    diag_drive_test.c
    sd_diag_mock.c
    "${SRC_DIR}/diag/drive.c"
    "${SRC_DIR}/diag/scratch.c"
    "${SRC_DIR}/ieee/diskimage.c"
    "${SRC_DIR}/ieee/diskimage_file.c"
    "${SRC_DIR}/global.c"
    "${TEST_SUPPORT_DIR}/test_support.c"
    "${TEST_SUPPORT_DIR}/test_fatal.c"
    "${EXTERNAL_DIR}/pico-vfs/src/blockdevice/heap.c"
    "${EXTERNAL_DIR}/pico-vfs/src/filesystem/fat.c"
    "${FATFS_DIR}/ff.c"
    "${FATFS_DIR}/ffsystem.c"
    "${FATFS_DIR}/ffunicode.c")
add_rom_header(diag-drive-test
    "${CMAKE_CURRENT_BINARY_DIR}/drive-test-prg/bin/drive-test.prg"
    "${CMAKE_CURRENT_BINARY_DIR}/diag/drive_test_prg.h"
    drive-test-prg
)
target_include_directories(diag-drive-test PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${TEST_DIR}/sd_diag_mocks"
    "${TEST_SUPPORT_DIR}" "${TEST_DIR}" "${SRC_DIR}"
    "${PRGS_DIR}/diag" "${PRGS_DIR}/diag/common"
    "${FATFS_DIR}"
    "${EXTERNAL_DIR}/pico-vfs/include"
    "${EXTERNAL_DIR}/pico-vfs/include/filesystem/ChaN")
target_compile_options(diag-drive-test PRIVATE -fno-omit-frame-pointer)
target_link_options(diag-drive-test PRIVATE
    -Wl,--wrap=calloc
    -Wl,--wrap=diskimage_create_file
    -Wl,--wrap=sd_blockdevice -Wl,--wrap=sd_fat_filesystem
    -Wl,--wrap=sd_mount_root -Wl,--wrap=sd_unmount_root
    -Wl,--wrap=stat -Wl,--wrap=mkdir -Wl,--wrap=rmdir
    -Wl,--wrap=remove -Wl,--wrap=fopen)
target_link_libraries(diag-drive-test PRIVATE ${CHECK_LIBRARIES} subunit m)
add_test(NAME diag_drive_tests COMMAND diag-drive-test)

# Exercise IEEE diagnostic scratch-tree and media setup/cleanup against real FatFs.
add_executable(diag-ieee-fs-test
    diag_ieee_fs_test.c
    sd_diag_mock.c
    "${SRC_DIR}/diag/ieee.c"
    "${SRC_DIR}/diag/scratch.c"
    "${SRC_DIR}/ieee/diskimage.c"
    "${SRC_DIR}/ieee/diskimage_file.c"
    "${SRC_DIR}/global.c"
    "${TEST_SUPPORT_DIR}/test_support.c"
    "${TEST_SUPPORT_DIR}/test_fatal.c"
    "${EXTERNAL_DIR}/pico-vfs/src/blockdevice/heap.c"
    "${EXTERNAL_DIR}/pico-vfs/src/filesystem/fat.c"
    "${FATFS_DIR}/ff.c"
    "${FATFS_DIR}/ffsystem.c"
    "${FATFS_DIR}/ffunicode.c")
add_6502_blob_header(diag-ieee-fs-test
    "${SRC_DIR}/diag/ieee_worker.c"
    "${SRC_DIR}/diag/ieee_worker_entry.s"
    "${SRC_DIR}/diag/ieee_worker.cfg"
    "${CMAKE_CURRENT_BINARY_DIR}/diag/ieee_worker_blob.h")
target_include_directories(diag-ieee-fs-test PRIVATE
    "${TEST_DIR}/sd_diag_mocks"
    "${TEST_SUPPORT_DIR}" "${TEST_DIR}" "${SRC_DIR}"
    "${FATFS_DIR}"
    "${EXTERNAL_DIR}/pico-vfs/include"
    "${EXTERNAL_DIR}/pico-vfs/include/filesystem/ChaN")
target_compile_options(diag-ieee-fs-test PRIVATE -fno-omit-frame-pointer)
target_link_options(diag-ieee-fs-test PRIVATE
    -Wl,--wrap=calloc -Wl,--wrap=sleep_us
    -Wl,--wrap=diskimage_create_file
    -Wl,--wrap=sd_blockdevice -Wl,--wrap=sd_fat_filesystem
    -Wl,--wrap=sd_mount_root -Wl,--wrap=sd_unmount_root
    -Wl,--wrap=stat -Wl,--wrap=mkdir -Wl,--wrap=rmdir
    -Wl,--wrap=remove -Wl,--wrap=fopen)
target_link_libraries(diag-ieee-fs-test PRIVATE ${CHECK_LIBRARIES} subunit m)
add_test(NAME diag_ieee_fs_tests COMMAND diag-ieee-fs-test)

# Build 6502 ROM oracle and differential fuzz tests as part of fw-test (no skipping).
add_executable(dos-oracle-test
    dos_oracle_main.c
    rom_oracle_test.c
    dos_golden.c
    dos_harness.c
    dos_deterministic_test.c
    dos_soak_test.c
    dos_fuzz_test.c
    "${SRC_DIR}/ieee/diskimage.c"
    "${SRC_DIR}/ieee/dos_media.c"
    ${DOS_ENGINE_SOURCES}
    "${TEST_SUPPORT_DIR}/test_support.c"
    "${TEST_SUPPORT_DIR}/test_fatal.c")
target_include_directories(dos-oracle-test PRIVATE
    "${TEST_DIR}" "${TEST_SUPPORT_DIR}" "${SRC_DIR}"
    "${EXTERNAL_DIR}/pico-vfs/include"
    "${FW_DIR}/../test/external/chips")
target_compile_options(dos-oracle-test PRIVATE -fno-omit-frame-pointer)
if(ECONOPET_DOS_COVERAGE)
    # Instrument DOS engine C units with gcov without sanitizer trap arcs so
    # branch graphs reflect source-level branches identically across targets.
    set_source_files_properties(${DOS_ENGINE_SOURCES} "${SRC_DIR}/ieee/dos_media.c" PROPERTIES
        COMPILE_OPTIONS "-O0;-g;--coverage")
    target_link_options(${PROJECT_NAME} PRIVATE --coverage)
    target_link_options(dos-oracle-test PRIVATE --coverage)
endif()
target_link_libraries(dos-oracle-test PRIVATE rom_oracle_model ${CHECK_LIBRARIES} subunit m)

# Single source of truth for all firmware host CTest registrations, imported by
# the root super-project via cmake/FirmwareTests.cmake.in.
get_filename_component(ECONOPET_ROOT "${FW_DIR}/.." ABSOLUTE)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(ECONOPET_TEST_ENV "")
foreach(_var IN ITEMS ECONOPET_TEST_SEED_FILE ECONOPET_MEDIA_DIR)
    if(DEFINED ${_var} AND NOT "${${_var}}" STREQUAL "")
        list(APPEND ECONOPET_TEST_ENV "${_var}=${${_var}}")
    endif()
endforeach()
if(NOT "${_ECONOPET_EXPLICIT_DRIVE_ROMS_DIR}" STREQUAL "")
    list(APPEND ECONOPET_TEST_ENV "ECONOPET_DRIVE_ROMS_DIR=${_ECONOPET_EXPLICIT_DRIVE_ROMS_DIR}")
endif()
set(ECONOPET_TEST_ENV_SUFFIX "")
if(ECONOPET_TEST_ENV)
    set(ECONOPET_TEST_ENV_SUFFIX ";${ECONOPET_TEST_ENV}")
endif()

if(ECONOPET_DOS_COVERAGE)
    set(DOS_ORACLE_SAN_ENV "")
    set(FW_SAN_ENV_SUFFIX "")
    set(FW_FATAL_SAN_ENV_SUFFIX "")
else()
    set(DOS_ORACLE_SAN_ENV "${ECONOPET_HOST_SANITIZER_ENV}")
    set(FW_SAN_ENV_SUFFIX ";${ECONOPET_HOST_SANITIZER_ENV}")
    set(FW_FATAL_SAN_ENV_SUFFIX ";${ECONOPET_HOST_SANITIZER_FATAL_ENV}")
endif()

add_test(
    NAME drive_rom_oracle_tools
    COMMAND ${Python3_EXECUTABLE} -m unittest discover
        -s "${ECONOPET_ROOT}/tools/drive-roms" -p test_export_test_oracle.py
)
set_tests_properties(drive_rom_oracle_tools PROPERTIES LABELS "fw;unit")

add_test(
    NAME dos_coverage_tools
    COMMAND ${Python3_EXECUTABLE} -m unittest discover
        -s "${ECONOPET_ROOT}/tools/drive-roms" -p test_dos_coverage.py
)
set_tests_properties(dos_coverage_tools PROPERTIES LABELS "fw;unit")

set_tests_properties(
    firmware_tests sd_path_tests sd_diag_tests sd_init_tests diag_drive_tests diag_ieee_fs_tests PROPERTIES
    LABELS "fw;unit"
    ENVIRONMENT "ECONOPET_TEST_SDCARD_ROOT=${ECONOPET_ROOT}/sdcard${FW_SAN_ENV_SUFFIX}${ECONOPET_TEST_ENV_SUFFIX}"
)

add_test(
    NAME dos_oracle_verify
    COMMAND ${Python3_EXECUTABLE} "${ECONOPET_ROOT}/tools/drive-roms/export_test_oracle.py"
        --verify-roms-dir "${ECONOPET_DRIVE_ROMS_DIR}"
)
set_tests_properties(dos_oracle_verify PROPERTIES
    LABELS "fw;unit;soak"
    FIXTURES_SETUP dos_oracle_fixture
    ENVIRONMENT "${ECONOPET_TEST_ENV}"
)

add_test(NAME dos_oracle_tests COMMAND dos-oracle-test)
set_tests_properties(dos_oracle_tests PROPERTIES
    LABELS "fw;unit"
    FIXTURES_REQUIRED dos_oracle_fixture
    ENVIRONMENT "CK_RUN_SUITE=rom_oracle${FW_SAN_ENV_SUFFIX}${ECONOPET_TEST_ENV_SUFFIX}"
)

add_test(NAME dos_oracle_fatal_tests COMMAND dos-oracle-test)
set_tests_properties(dos_oracle_fatal_tests PROPERTIES
    LABELS "fw;unit"
    FIXTURES_REQUIRED dos_oracle_fixture
    ENVIRONMENT "CK_RUN_SUITE=rom_oracle_fatal${FW_FATAL_SAN_ENV_SUFFIX}${ECONOPET_TEST_ENV_SUFFIX}"
)

foreach(golden_case IN ITEMS
    golden_4040
    golden_8050
    golden_8250)
    add_test(NAME "dos_oracle_${golden_case}" COMMAND dos-oracle-test)
    set_tests_properties("dos_oracle_${golden_case}" PROPERTIES
        LABELS "fw;unit"
        FIXTURES_REQUIRED dos_oracle_fixture
        ENVIRONMENT "CK_RUN_SUITE=dos_golden;CK_RUN_CASE=${golden_case}${FW_SAN_ENV_SUFFIX}${ECONOPET_TEST_ENV_SUFFIX}"
    )
endforeach()

foreach(det_case IN ITEMS
    det_parser_and_policy
    det_channels_and_blocks
    det_files_and_dirs
    det_bulk_commands
    det_rel_matrix
    det_edge_and_recovery_paths
    det_sliced_scans
    det_corrupt_media_and_edges
    det_media_faults_and_4unit)
    add_test(NAME "dos_oracle_${det_case}" COMMAND dos-oracle-test)
    set_tests_properties("dos_oracle_${det_case}" PROPERTIES
        LABELS "fw;unit"
        FIXTURES_REQUIRED dos_oracle_fixture
        ENVIRONMENT "CK_RUN_SUITE=dos_deterministic;CK_RUN_CASE=${det_case}${FW_SAN_ENV_SUFFIX}${ECONOPET_TEST_ENV_SUFFIX}"
    )
endforeach()

foreach(fuzz_case IN ITEMS
    parse_tagcmd_differential
    simprs_differential
    trname_compar_differential
    errmsg_geterc_differential
    optsch_differential
    fndrel_differential
    nulbuf_differential
    side_count_differential
    rdlg_mirrors_differential
    sync_rom_labels_differential)
    add_test(NAME "dos_oracle_fuzz_${fuzz_case}" COMMAND dos-oracle-test)
    set_tests_properties("dos_oracle_fuzz_${fuzz_case}" PROPERTIES
        LABELS "fw;unit"
        FIXTURES_REQUIRED dos_oracle_fixture
        ENVIRONMENT "CK_RUN_SUITE=dos_fuzz;CK_RUN_CASE=${fuzz_case}${FW_SAN_ENV_SUFFIX}${ECONOPET_TEST_ENV_SUFFIX}"
    )
endforeach()

# Manual-only 8-shard multi-unit DOS differential fuzz/soak (`ctest --preset fw-soak --parallel`).
# Loaded via TEST_INCLUDE_FILES so runtime `ECONOPET_SOAK_TIMEOUT=<seconds>` updates CTest's deadline.
if(NOT DEFINED ECONOPET_SOAK_TIMEOUT OR "${ECONOPET_SOAK_TIMEOUT}" STREQUAL "")
    set(ECONOPET_SOAK_TIMEOUT "3600")
endif()
set(DOS_SOAK_SHARD_COUNT 8)
math(EXPR DOS_SOAK_LAST_SHARD "${DOS_SOAK_SHARD_COUNT} - 1")
set(DOS_ORACLE_TEST_EXECUTABLE "${CMAKE_CURRENT_BINARY_DIR}/dos-oracle-test")
configure_file(
    "${ECONOPET_ROOT}/cmake/DosSoakTests.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/DosSoakTests.cmake"
    @ONLY
)
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES
    "${CMAKE_CURRENT_BINARY_DIR}/DosSoakTests.cmake")
