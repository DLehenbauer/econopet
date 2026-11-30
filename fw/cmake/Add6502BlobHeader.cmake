# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

# Assemble a standalone 6502 source file with ca65/ld65 and convert the binary
# into a C byte-initializer header using BinToHeader.cmake.
function(add_6502_blob_header TARGET ASM_SOURCE LINKER_CFG OUTPUT_HEADER)
    find_program(CA65_EXECUTABLE ca65 REQUIRED)
    find_program(LD65_EXECUTABLE ld65 REQUIRED)
    get_filename_component(CMAKE_MODULE_DIR "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" DIRECTORY)
    get_filename_component(OUTPUT_DIR "${OUTPUT_HEADER}" DIRECTORY)
    get_filename_component(STEM "${OUTPUT_HEADER}" NAME_WE)

    set(OBJ_FILE "${OUTPUT_DIR}/${STEM}.o")
    set(BIN_FILE "${OUTPUT_DIR}/${STEM}.bin")

    set(BLOB_TARGET "econopet_blob_${STEM}")
    if(NOT TARGET "${BLOB_TARGET}")
        add_custom_command(
            OUTPUT "${OUTPUT_HEADER}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${OUTPUT_DIR}"
            COMMAND "${CA65_EXECUTABLE}" -t none -g -o "${OBJ_FILE}" "${ASM_SOURCE}"
            COMMAND "${LD65_EXECUTABLE}" -C "${LINKER_CFG}" -o "${BIN_FILE}" "${OBJ_FILE}"
            COMMAND "${CMAKE_COMMAND}"
                "-DINPUT=${BIN_FILE}"
                "-DOUTPUT=${OUTPUT_HEADER}"
                -P "${CMAKE_MODULE_DIR}/BinToHeader.cmake"
            DEPENDS "${ASM_SOURCE}" "${LINKER_CFG}" "${CMAKE_MODULE_DIR}/BinToHeader.cmake"
            COMMENT "Assembling 6502 blob header: ${OUTPUT_HEADER}"
            VERBATIM
        )
        add_custom_target("${BLOB_TARGET}" DEPENDS "${OUTPUT_HEADER}")
    endif()

    add_dependencies(${TARGET} "${BLOB_TARGET}")
    target_sources(${TARGET} PRIVATE "${OUTPUT_HEADER}")
endfunction()
