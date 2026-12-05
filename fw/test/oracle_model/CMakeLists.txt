# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

# Isolate the 6502 reference oracle model in an unsanitized, optimized static
# library (-O2) while preserving all m6502.h/oracle assertions (no NDEBUG).
if(NOT DEFINED ECONOPET_DRIVE_ROMS_DIR OR "${ECONOPET_DRIVE_ROMS_DIR}" STREQUAL "")
    set(ECONOPET_DRIVE_ROMS_DIR "/opt/econopet/drive-roms")
endif()

add_library(rom_oracle_model STATIC
    "${TEST_DIR}/rom_oracle.c"
    "${TEST_DIR}/rom_oracle_fdc.c")
target_include_directories(rom_oracle_model PRIVATE
    "${TEST_DIR}" "${TEST_SUPPORT_DIR}" "${SRC_DIR}"
    "${FW_DIR}/../test/external/chips")
target_compile_options(rom_oracle_model PRIVATE -O2 -fno-omit-frame-pointer)
target_compile_definitions(rom_oracle_model PRIVATE
    ECONOPET_DRIVE_ROMS_DEFAULT_DIR="${ECONOPET_DRIVE_ROMS_DIR}")
