# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

# Compile and link a freestanding 6502 CC65 C + assembly helper into a flat
# binary and convert it into a C byte-initializer header via BinToHeader.cmake.
function(add_6502_blob_header TARGET C_SOURCE ENTRY_ASM LINKER_CFG OUTPUT_HEADER)
    find_program(CL65_EXECUTABLE cl65 REQUIRED)
    get_filename_component(CMAKE_MODULE_DIR "${CMAKE_CURRENT_FUNCTION_LIST_FILE}" DIRECTORY)
    get_filename_component(SRC_ROOT_DIR "${CMAKE_MODULE_DIR}/../src" ABSOLUTE)
    get_filename_component(OUTPUT_DIR "${OUTPUT_HEADER}" DIRECTORY)
    get_filename_component(STEM "${OUTPUT_HEADER}" NAME_WE)

    set(BIN_FILE "${OUTPUT_DIR}/${STEM}.bin")
    set(ABI_HEADER "${SRC_ROOT_DIR}/diag/ieee_worker_abi.h")

    set(BLOB_TARGET "econopet_blob_${STEM}")
    if(NOT TARGET "${BLOB_TARGET}")
        add_custom_command(
            OUTPUT "${OUTPUT_HEADER}"
            BYPRODUCTS "${OUTPUT_DIR}/${STEM}_c.s" "${OUTPUT_DIR}/${STEM}_c.o" "${OUTPUT_DIR}/${STEM}_entry.o" "${BIN_FILE}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${OUTPUT_DIR}"
            COMMAND "${CL65_EXECUTABLE}" -t none --cpu 6502 -Os -Cl -W -unknown-pragma
                -I "${SRC_ROOT_DIR}" -S -o "${OUTPUT_DIR}/${STEM}_c.s" "${C_SOURCE}"
            COMMAND "${CL65_EXECUTABLE}" -t none --cpu 6502 -c
                -o "${OUTPUT_DIR}/${STEM}_c.o" "${OUTPUT_DIR}/${STEM}_c.s"
            COMMAND "${CL65_EXECUTABLE}" -t none --cpu 6502 -c
                -o "${OUTPUT_DIR}/${STEM}_entry.o" "${ENTRY_ASM}"
            COMMAND "${CL65_EXECUTABLE}" -t none --cpu 6502
                -C "${LINKER_CFG}" -o "${BIN_FILE}"
                "${OUTPUT_DIR}/${STEM}_entry.o" "${OUTPUT_DIR}/${STEM}_c.o"
            COMMAND "${CMAKE_COMMAND}"
                "-DINPUT=${BIN_FILE}"
                "-DOUTPUT=${OUTPUT_HEADER}"
                -P "${CMAKE_MODULE_DIR}/BinToHeader.cmake"
            DEPENDS "${C_SOURCE}" "${ENTRY_ASM}" "${ABI_HEADER}" "${LINKER_CFG}" "${CMAKE_MODULE_DIR}/BinToHeader.cmake"
            COMMENT "Compiling CC65 6502 blob header: ${OUTPUT_HEADER}"
            VERBATIM
        )
        add_custom_target("${BLOB_TARGET}" DEPENDS "${OUTPUT_HEADER}")
    endif()

    add_dependencies(${TARGET} "${BLOB_TARGET}")
    target_sources(${TARGET} PRIVATE "${OUTPUT_HEADER}")
endfunction()
