// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include <check.h>

#include "dos_fuzz_test.h"
#include "rom_oracle_test.h"

/** Run the dedicated 6502 ROM oracle qualification and differential fuzz suites. */
int main(void) {
    int number_failed = 0;

    // Run deterministic oracle and fuzz suites in-process for fast debugging.
    SRunner* const sr1 = srunner_create(rom_oracle_suite());
    srunner_add_suite(sr1, dos_fuzz_suite());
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
