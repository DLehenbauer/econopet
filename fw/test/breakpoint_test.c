// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "breakpoint_test.h"

#include "breakpoint.h"
#include "diag/log/log.h"
#include "driver.h"
#include "mock.h"
#include "pet.h"
#include "system/state.h"

static void reset_breakpoint_test(void) {
    // Breakpoint tests share a process, so remove entries left by the prior test
    // before simulating startup with an empty table.
    while (bp_count() > 0) {
        const uint16_t addr = bp_get(0)->addr;
        ck_assert(bp_remove(addr));
    }

    mock_reset();
    log_init();
    bp_init();
}

// Default callback: resume at pc with re-arm.
static bp_result_t default_callback(uint16_t pc, void* context) {
    (void)context;
    return (bp_result_t){ .pc = pc, .rearm = true };
}

static bool unrelated_callback_invoked;

static bp_result_t unrelated_callback(uint16_t pc, void* context) {
    (void)pc;
    (void)context;
    unrelated_callback_invoked = true;
    return (bp_result_t){ .pc = pc, .rearm = true };
}

static uint16_t run_hit_address;
static void hit_during_run(void) {
    mock_breakpoint_set_hit_addr(run_hit_address);
    system_state.bp_halted = true;
}

static void time_out_run(void) {
    mock_clock_advance(1);
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

START_TEST(test_bp_init_clears_fpga_and_mcu_state) {
    // Simulate an FPGA halt that was latched before the MCU restarted.
    mock_reset();
    log_init();
    system_state.bp_halted = true;
    bp_init();

    ck_assert_int_eq(bp_count(), 0);
    ck_assert(mock_breakpoint_halt_was_cleared());
    ck_assert(!system_state.bp_halted);
    ck_assert(get_cpu() == CPU_RESET);
} END_TEST

START_TEST(test_bp_init_accepts_ready_cpu_in_reset) {
    mock_reset();
    log_init();
    set_cpu(CPU_READY | CPU_RESET);

    bp_init();

    ck_assert(mock_breakpoint_halt_was_cleared());
    ck_assert(get_cpu() == (CPU_READY | CPU_RESET));
} END_TEST

START_TEST(test_bp_init_rejects_nonempty_table) {
    reset_breakpoint_test();
    bp_set(0x0400, default_callback, NULL);

    bp_init();
} END_TEST

START_TEST(test_bp_set_patches_sram) {
    reset_breakpoint_test();
    mock_ram[0x0400] = 0xA9;  // LDA #imm

    bp_set(0x0400, default_callback, NULL);
    ck_assert_int_eq(bp_count(), 1);

    // SRAM should now contain STP ($DB).
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);
} END_TEST

START_TEST(test_bp_remove_restores_sram) {
    reset_breakpoint_test();
    mock_ram[0x0400] = 0xA9;

    bp_set(0x0400, default_callback, NULL);
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);

    bool ok = bp_remove(0x0400);
    ck_assert(ok);
    ck_assert_int_eq(bp_count(), 0);

    // Original byte should be restored.
    ck_assert_uint_eq(mock_ram[0x0400], 0xA9);
} END_TEST

START_TEST(test_bp_remove_nonexistent_fails) {
    reset_breakpoint_test();
    ck_assert(!bp_remove(0x0400));
} END_TEST

START_TEST(test_bp_run_to_reached_restores_patch_and_halts_cpu) {
    reset_breakpoint_test();
    const uint16_t addr = 0x0400;
    mock_ram[addr] = 0x4c;
    run_hit_address = addr;
    mock_cpu_set_run_callback(hit_during_run);
    set_cpu(CPU_HALT);

    const bp_run_result_t result = bp_run_to(addr, 10);

    ck_assert_int_eq(result.status, bp_run_reached);
    ck_assert_uint_eq(result.halt_address, addr);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_int_eq(bp_count(), 0);
    ck_assert_uint_eq(mock_ram[addr], 0x4c);
    ck_assert(!system_state.bp_halted);
}
END_TEST

START_TEST(test_bp_run_to_timeout_restores_patch_and_halts_cpu) {
    reset_breakpoint_test();
    mock_clock_set(0);
    const uint16_t addr = 0x0400;
    mock_ram[addr] = 0xa9;
    mock_cpu_set_run_callback(time_out_run);
    set_cpu(CPU_HALT);

    const bp_run_result_t result = bp_run_to(addr, 2);

    ck_assert_int_eq(result.status, bp_run_timeout);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_int_eq(bp_count(), 0);
    ck_assert_uint_eq(mock_ram[addr], 0xa9);
    ck_assert(!system_state.bp_halted);
}
END_TEST

START_TEST(test_bp_run_to_unrelated_halt_preserves_other_breakpoint) {
    reset_breakpoint_test();
    const uint16_t target = 0x0400;
    const uint16_t unrelated = 0x0600;
    mock_ram[target] = 0x4c;
    mock_ram[unrelated] = 0x60;
    unrelated_callback_invoked = false;
    bp_set(unrelated, unrelated_callback, NULL);
    run_hit_address = unrelated;
    mock_cpu_set_run_callback(hit_during_run);
    set_cpu(CPU_HALT);

    const bp_run_result_t result = bp_run_to(target, 10);

    ck_assert_int_eq(result.status, bp_run_stopped_elsewhere);
    ck_assert_uint_eq(result.halt_address, unrelated);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_int_eq(bp_count(), 1);
    ck_assert_uint_eq(bp_get(0)->addr, unrelated);
    ck_assert_uint_eq(mock_ram[target], 0x4c);
    ck_assert_uint_eq(mock_ram[unrelated], 0xdb);
    ck_assert(!system_state.bp_halted);
    ck_assert(!unrelated_callback_invoked);
}
END_TEST

START_TEST(test_bp_remove_compacts_table) {
    reset_breakpoint_test();
    bp_set(0x0100, default_callback, NULL);
    bp_set(0x0200, default_callback, NULL);
    bp_set(0x0300, default_callback, NULL);
    ck_assert_int_eq(bp_count(), 3);

    // Remove the middle entry.
    ck_assert(bp_remove(0x0200));
    ck_assert_int_eq(bp_count(), 2);

    // The remaining entries should still be removable.
    ck_assert(bp_remove(0x0100));
    ck_assert(bp_remove(0x0300));
    ck_assert_int_eq(bp_count(), 0);
} END_TEST

START_TEST(test_bp_task_restores_and_rearms) {
    reset_breakpoint_test();
    mock_ram[0x0400] = 0x4C;  // JMP abs

    bp_set(0x0400, default_callback, NULL);
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);

    // Simulate FPGA halt at $0400.
    system_state.bp_halted = true;
    mock_breakpoint_set_hit_addr(0x0400);

    bp_task();

    // The halt should have been cleared.
    ck_assert(mock_breakpoint_halt_was_cleared());

    // After resume the breakpoint should be re-armed (STP written back).
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);

    // The entry should still be in the table.
    ck_assert_int_eq(bp_count(), 1);
} END_TEST

static void observe_reset_release(cpu_state_t state) {
    if (state == CPU_READY) {
        ck_assert_int_eq(get_cpu(), CPU_RESET);
        ck_assert(mock_breakpoint_halt_was_cleared());
        ck_assert(!system_state.bp_halted);
    }
}

START_TEST(test_reset_clears_halt_but_preserves_breakpoint) {
    reset_breakpoint_test();
    mock_ram[0x0400] = 0x4C;

    bp_set(0x0400, default_callback, NULL);
    system_state.bp_halted = true;
    mock_cpu_set_state_observer(observe_reset_release);

    pet_reset();

    mock_cpu_set_state_observer(NULL);
    ck_assert_int_eq(get_cpu(), CPU_READY);
    ck_assert(mock_breakpoint_halt_was_cleared());
    ck_assert(!system_state.bp_halted);
    ck_assert_int_eq(bp_count(), 1);
    ck_assert_uint_eq(bp_get(0)->addr, 0x0400);
    ck_assert_uint_eq(bp_get(0)->original, 0x4C);
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);
} END_TEST

START_TEST(test_bp_task_unknown_addr) {
    reset_breakpoint_test();

    // No breakpoints set, but FPGA halted (e.g., user program contained STP).
    system_state.bp_halted = true;
    mock_breakpoint_set_hit_addr(0x0800);

    bp_task();

    // Halt should still be cleared.
    ck_assert(mock_breakpoint_halt_was_cleared());

    // Table should remain empty.
    ck_assert_int_eq(bp_count(), 0);
} END_TEST

START_TEST(test_bp_set_saves_original) {
    reset_breakpoint_test();

    // Set different values at two addresses.
    mock_ram[0x0300] = 0x60;  // RTS
    mock_ram[0x0400] = 0xEA;  // NOP

    bp_set(0x0300, default_callback, NULL);
    bp_set(0x0400, default_callback, NULL);

    // Remove them and check originals are restored.
    bp_remove(0x0300);
    ck_assert_uint_eq(mock_ram[0x0300], 0x60);

    bp_remove(0x0400);
    ck_assert_uint_eq(mock_ram[0x0400], 0xEA);
} END_TEST

// Callback state for testing
static bool callback_invoked;
static uint16_t callback_addr;
static void* callback_context;
static uint16_t callback_resume_addr;  // Address to resume at
static bool callback_rearm;            // Whether to re-arm breakpoint

static bp_result_t test_callback(uint16_t pc, void* context) {
    callback_invoked = true;
    callback_addr = pc;
    callback_context = context;
    return (bp_result_t){ .pc = callback_resume_addr, .rearm = callback_rearm };
}

START_TEST(test_bp_callback_auto_resume) {
    reset_breakpoint_test();
    mock_ram[0x0400] = 0x4C;  // JMP abs

    // Reset callback state
    callback_invoked = false;
    callback_addr = 0;
    callback_context = NULL;
    callback_resume_addr = 0x0400;  // Resume at pc (normal)
    callback_rearm = true;

    int test_context = 42;
    bp_set(0x0400, test_callback, &test_context);
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);

    // Simulate FPGA halt at $0400.
    system_state.bp_halted = true;
    mock_breakpoint_set_hit_addr(0x0400);

    // Run bp_task which should invoke the callback and auto-resume.
    bp_task();

    // Verify callback was invoked with the correct address and context.
    ck_assert(callback_invoked);
    ck_assert_uint_eq(callback_addr, 0x0400);
    ck_assert_ptr_eq(callback_context, &test_context);

    // The halt should have been cleared (auto-resume happened).
    ck_assert(mock_breakpoint_halt_was_cleared());

    // Breakpoint should be re-armed.
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);
} END_TEST

START_TEST(test_bp_callback_skip_one_byte) {
    reset_breakpoint_test();
    mock_ram[0x0400] = 0xA9;  // Original: LDA #imm
    mock_ram[0x0401] = 0x12;
    mock_ram[0x0402] = 0x34;

    // Reset callback state
    callback_invoked = false;
    callback_resume_addr = 0x0401;  // Skip 1 byte (NOP)
    callback_rearm = true;

    bp_set(0x0400, test_callback, NULL);
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);

    // Simulate FPGA halt at $0400.
    system_state.bp_halted = true;
    mock_breakpoint_set_hit_addr(0x0400);

    bp_task();

    ck_assert(callback_invoked);
    ck_assert(mock_breakpoint_halt_was_cleared());

    // After re-arm, STP should be back at $0400, original byte restored
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);
} END_TEST

START_TEST(test_bp_callback_skip_two_bytes) {
    reset_breakpoint_test();
    mock_ram[0x0400] = 0xA9;  // Original bytes
    mock_ram[0x0401] = 0x12;
    mock_ram[0x0402] = 0x34;

    // Reset callback state
    callback_invoked = false;
    callback_resume_addr = 0x0402;  // Skip 2 bytes (NOP NOP)
    callback_rearm = true;

    bp_set(0x0400, test_callback, NULL);

    // Simulate FPGA halt at $0400.
    system_state.bp_halted = true;
    mock_breakpoint_set_hit_addr(0x0400);

    bp_task();

    ck_assert(callback_invoked);
    ck_assert(mock_breakpoint_halt_was_cleared());

    // Originals should be restored, STP re-armed
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);
    ck_assert_uint_eq(mock_ram[0x0401], 0x12);
} END_TEST

START_TEST(test_bp_callback_redirect_jmp) {
    reset_breakpoint_test();
    mock_ram[0x0400] = 0xA9;  // Original bytes
    mock_ram[0x0401] = 0x12;
    mock_ram[0x0402] = 0x34;

    // Reset callback state
    callback_invoked = false;
    callback_resume_addr = 0x9000;  // Redirect far away (JMP)
    callback_rearm = true;

    bp_set(0x0400, test_callback, NULL);

    // Simulate FPGA halt at $0400.
    system_state.bp_halted = true;
    mock_breakpoint_set_hit_addr(0x0400);

    bp_task();

    ck_assert(callback_invoked);
    ck_assert(mock_breakpoint_halt_was_cleared());

    // Originals should be restored, STP re-armed
    ck_assert_uint_eq(mock_ram[0x0400], 0xDB);
    ck_assert_uint_eq(mock_ram[0x0401], 0x12);
    ck_assert_uint_eq(mock_ram[0x0402], 0x34);
} END_TEST

START_TEST(test_bp_callback_oneshot) {
    reset_breakpoint_test();
    mock_ram[0x0400] = 0x4C;  // JMP abs

    // Reset callback state
    callback_invoked = false;
    callback_resume_addr = 0x0400;  // Resume at pc
    callback_rearm = false;         // One-shot: remove after resume

    bp_set(0x0400, test_callback, NULL);
    ck_assert_int_eq(bp_count(), 1);

    // Simulate FPGA halt at $0400.
    system_state.bp_halted = true;
    mock_breakpoint_set_hit_addr(0x0400);

    bp_task();

    ck_assert(callback_invoked);
    ck_assert(mock_breakpoint_halt_was_cleared());

    // Original bytes should be restored (no STP).
    ck_assert_uint_eq(mock_ram[0x0400], 0x4C);

    // Breakpoint should have been removed from the table.
    ck_assert_int_eq(bp_count(), 0);
} END_TEST

typedef struct {
    unsigned polls;
    uint16_t target;
} poll_probe_t;

static void count_polls_and_hit(void* const context) {
    poll_probe_t* const probe = context;
    if (++probe->polls == 3u) {
        mock_breakpoint_set_hit_addr(probe->target);
        system_state.bp_halted = true;
    }
}

START_TEST(test_bp_run_to_polling_invokes_service_callback) {
    reset_breakpoint_test();
    mock_clock_set(0u);
    mock_ram[0x0408] = 0x4C;
    poll_probe_t probe = {.polls = 0u, .target = 0x0408u};

    const bp_run_result_t res = bp_run_to_polling(0x0408u, 1000u, count_polls_and_hit, &probe);
    ck_assert_int_eq(res.status, bp_run_reached);
    ck_assert_uint_eq(res.halt_address, 0x0408u);
    ck_assert_uint_eq(probe.polls, 3u);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_int_eq(bp_count(), 0);
    ck_assert_uint_eq(mock_ram[0x0408], 0x4Cu);
    ck_assert(!system_state.bp_halted);
} END_TEST

// ---------------------------------------------------------------------------
// Suite
// ---------------------------------------------------------------------------

Suite *breakpoint_suite(void) {
    Suite *s = suite_create("breakpoint");

    TCase *tc = tcase_create("core");
    tcase_add_test(tc, test_bp_init_clears_fpga_and_mcu_state);
    tcase_add_test(tc, test_bp_init_accepts_ready_cpu_in_reset);
    tcase_add_test(tc, test_bp_set_patches_sram);
    tcase_add_test(tc, test_bp_remove_restores_sram);
    tcase_add_test(tc, test_bp_remove_nonexistent_fails);
    tcase_add_test(tc, test_bp_run_to_reached_restores_patch_and_halts_cpu);
    tcase_add_test(tc, test_bp_run_to_timeout_restores_patch_and_halts_cpu);
    tcase_add_test(tc, test_bp_run_to_unrelated_halt_preserves_other_breakpoint);
    tcase_add_test(tc, test_bp_remove_compacts_table);
    tcase_add_test(tc, test_bp_task_restores_and_rearms);
    tcase_add_test(tc, test_reset_clears_halt_but_preserves_breakpoint);
    tcase_add_test(tc, test_bp_task_unknown_addr);
    tcase_add_test(tc, test_bp_set_saves_original);
    tcase_add_test(tc, test_bp_callback_auto_resume);
    tcase_add_test(tc, test_bp_callback_skip_one_byte);
    tcase_add_test(tc, test_bp_callback_skip_two_bytes);
    tcase_add_test(tc, test_bp_callback_redirect_jmp);
    tcase_add_test(tc, test_bp_callback_oneshot);
    tcase_add_test(tc, test_bp_run_to_polling_invokes_service_callback);
    suite_add_tcase(s, tc);
    return s;
}

Suite *breakpoint_fatal_suite(void) {
    Suite *s = suite_create("breakpoint-fatal");

    TCase *tc = tcase_create("core");
    tcase_add_test_raise_signal(tc, test_bp_init_rejects_nonempty_table, SIGABRT);

    suite_add_tcase(s, tc);
    return s;
}
