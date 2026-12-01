# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

# Provides add_rom_header() function for converting binary ROM files to C headers.
#
# Usage:
#   add_rom_header(<target> <input_bin> <output_header> [extra_depends...])
#
# Example:
#   add_rom_header(firmware.elf
#       ${ROMS_DIR}/901447-10.bin
#       ${CMAKE_CURRENT_BINARY_DIR}/roms/901447_10.h
#   )
#
# The generated header can be included in C source as an array initializer:
#   const uint8_t rom_data[] = {
#       #include "901447_10.h"
#   };

function(add_rom_header TARGET INPUT_BIN OUTPUT_HEADER)
    # Get the directory containing this file (where BinToHeader.cmake lives)
    get_filename_component(CMAKE_MODULE_DIR "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" DIRECTORY)

    # Ensure output directory exists and reuse one custom command per header stem in a directory.
    get_filename_component(OUTPUT_DIR "${OUTPUT_HEADER}" DIRECTORY)
    get_filename_component(STEM "${OUTPUT_HEADER}" NAME_WE)
    set(ROM_TARGET "econopet_rom_${STEM}")

    if(NOT TARGET "${ROM_TARGET}")
        add_custom_command(
            OUTPUT "${OUTPUT_HEADER}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${OUTPUT_DIR}"
            COMMAND ${CMAKE_COMMAND}
                "-DINPUT=${INPUT_BIN}"
                "-DOUTPUT=${OUTPUT_HEADER}"
                -P "${CMAKE_MODULE_DIR}/BinToHeader.cmake"
            DEPENDS "${INPUT_BIN}" "${CMAKE_MODULE_DIR}/BinToHeader.cmake" ${ARGN}
            COMMENT "Generating ROM header: ${OUTPUT_HEADER}"
            VERBATIM
        )
        add_custom_target("${ROM_TARGET}" DEPENDS "${OUTPUT_HEADER}")
    endif()

    # Order generation before compilation and add the generated header as a source dependency.
    add_dependencies(${TARGET} "${ROM_TARGET}")
    target_sources(${TARGET} PRIVATE "${OUTPUT_HEADER}")
endfunction()
