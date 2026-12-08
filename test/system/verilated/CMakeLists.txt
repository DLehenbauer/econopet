# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

# Unsanitized Debug scope for Verilated board and host-firmware integration tests.
econopet_add_system_support_libraries("")

if(NOT BUILD_TESTING)
    return()
endif()

include("${SYSTEM_TEST_DIR}/board.cmake")
include("${SYSTEM_TEST_DIR}/firmware.cmake")
