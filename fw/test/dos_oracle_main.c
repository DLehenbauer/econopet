// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include <check.h>
#include <stdlib.h>
#include <string.h>

#include "dos_golden.h"
#include "dos_deterministic_test.h"
#include "dos_fuzz_test.h"
#include "dos_soak_test.h"
#include "rom_oracle_test.h"

/** Run the dedicated 6502 ROM oracle qualification, golden, deterministic, and soak suites. */
int main(void) {
    int number_failed = 0;
    const char* const run_suite = getenv("CK_RUN_SUITE");

    // Register `dos_soak` only when explicitly selected via `CK_RUN_SUITE=dos_soak`
    // (`ctest --preset fw-soak`) so unweighted `dos-oracle-test` runs stay fast.
    SRunner* const sr1 = srunner_create(rom_oracle_suite());
    srunner_add_suite(sr1, dos_golden_suite());
    srunner_add_suite(sr1, dos_deterministic_suite());
    srunner_add_suite(sr1, dos_fuzz_suite());
    if (run_suite != NULL && strcmp(run_suite, "dos_soak") == 0) {
        srunner_add_suite(sr1, dos_soak_suite());
    }
    srunner_set_fork_status(sr1, CK_NOFORK);
    srunner_run_all(sr1, CK_VERBOSE);
    number_failed += srunner_ntests_failed(sr1);
    srunner_free(sr1);

    // Run expected-abort invariant tests with process isolation.
    SRunner* const sr2 = srunner_create(rom_oracle_fatal_suite());
    srunner_run_all(sr2, CK_VERBOSE);
    number_failed += srunner_ntests_failed(sr2);
    srunner_free(sr2);

    return number_failed == 0 ? 0 : 1;
}
