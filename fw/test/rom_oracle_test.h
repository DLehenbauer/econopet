// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <check.h>

/** Build the Check self-test suite that qualifies the `m6502.h` ROM oracle across 4040, 8050, and 8250 modes. */
Suite* rom_oracle_suite(void);

/** Build the process-isolated Check suite covering fatal ROM-oracle load and cycle-budget invariants. */
Suite* rom_oracle_fatal_suite(void);
