# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

cmake_minimum_required(VERSION 3.13)
project(drive-golden LANGUAGES NONE)

set(SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(BIN_DIR ${CMAKE_CURRENT_BINARY_DIR}/bin)
set(SHARED_INC_DIR "${SRC_DIR}/../common")
set(LINKER_CFG "${SHARED_INC_DIR}/target_diag.cfg")
set(DIAG_HDR_ASM "${SHARED_INC_DIR}/target_diag_hdr.s")

find_program(CL65_EXECUTABLE cl65 REQUIRED)

set(PRG_NAME drive-golden.prg)

add_custom_command(
    OUTPUT ${BIN_DIR}/${PRG_NAME}
    BYPRODUCTS ${BIN_DIR}/drive-golden.o ${BIN_DIR}/target_diag_mailbox.o ${BIN_DIR}/target_diag_hdr.o
    COMMAND ${CMAKE_COMMAND} -E make_directory ${BIN_DIR}
    COMMAND ${CL65_EXECUTABLE} -t pet --cpu 6502 -O -W -unknown-pragma
        -I ${SHARED_INC_DIR} -c -o ${BIN_DIR}/drive-golden.o ${SRC_DIR}/drive-golden.c
    COMMAND ${CL65_EXECUTABLE} -t pet --cpu 6502 -O -W -unknown-pragma
        -I ${SHARED_INC_DIR} -c -o ${BIN_DIR}/target_diag_mailbox.o ${SHARED_INC_DIR}/target_diag_mailbox.c
    COMMAND ${CL65_EXECUTABLE} -t pet --cpu 6502 -c
        -o ${BIN_DIR}/target_diag_hdr.o ${DIAG_HDR_ASM}
    COMMAND ${CL65_EXECUTABLE} -t pet --cpu 6502 -C ${LINKER_CFG}
        -o ${BIN_DIR}/${PRG_NAME} ${BIN_DIR}/drive-golden.o
        ${BIN_DIR}/target_diag_mailbox.o ${BIN_DIR}/target_diag_hdr.o
    DEPENDS
        ${SRC_DIR}/drive-golden.c
        ${DIAG_HDR_ASM}
        ${SHARED_INC_DIR}/target_diag.h
        ${SHARED_INC_DIR}/target_diag_mailbox.h
        ${SHARED_INC_DIR}/target_diag_mailbox.c
        ${LINKER_CFG}
    COMMENT "Building ${PRG_NAME}"
    VERBATIM
)

add_custom_target(drive-golden ALL
    DEPENDS ${BIN_DIR}/${PRG_NAME}
)
