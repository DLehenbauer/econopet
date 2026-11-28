// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <check.h>
#include <stdbool.h>

// Report whether the display-independent fatal endpoint was used.
bool test_fatal_halt_called(void);
// Check display-independent Morse error reporting and repetition.
Suite* fatal_error_suite(void);
