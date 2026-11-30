// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <check.h>

/** Build the deterministic differential fuzz suite comparing C DOS helpers against the 6502 ROM oracle. */
Suite* dos_fuzz_suite(void);
