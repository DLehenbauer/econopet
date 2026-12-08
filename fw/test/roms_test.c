// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "roms_test.h"

#include <signal.h>

#include "diag/log/log.h"
#include "driver.h"
#include "mock.h"
#include "roms/roms.h"
#include "system/state.h"

static unsigned int rom_wait_services;
static system_state_t saved_state;

static void setup(void) {
    log_init();
    saved_state = system_state;
}

static void teardown(void) {
    system_state = saved_state;
}

/** Assert the ROM reset releases any retained breakpoint before execution. */
static void check_rom_reset_release(cpu_state_t state) {
    if (state == CPU_READY) {
        ck_assert_int_eq(get_cpu(), CPU_RESET);
        ck_assert(mock_breakpoint_halt_was_cleared());
        ck_assert(!system_state.bp_halted);
    }
}

/** Advance the diagnostic ROM stage by one step per service call, simulating 50 Hz CRTC init. */
static void advance_diagnostic_rom(void) {
    ++rom_wait_services;
    const uint8_t next = (uint8_t)(spi_read_once(MENU_ROM_STAGE_ADDRESS) + 1u);
    if (next == MENU_ROM_STAGE_INIT) {
        // Simulate menu.rom's fixed 50 Hz CRTC writes before publishing INIT.
        spi_write_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R4_V_TOTAL, 0x31u);
        spi_write_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R5_V_ADJUST, 0x00u);
        spi_write_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R7_V_SYNC_POS, 0x25u);
    } else if (next == MENU_ROM_STAGE_DONE) {
        // Verify DIP-selected 60 Hz CRTC defaults were restored before waiting for DONE.
        ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R4_V_TOTAL), 0x28u);
        ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R5_V_ADJUST), 0x05u);
        ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R7_V_SYNC_POS), 0x21u);
    }
    spi_write_at(MENU_ROM_STAGE_ADDRESS, next);
}

/** Jump straight to DONE on the first poll to verify monotonic stage handling. */
static void complete_diagnostic_rom_immediately(void) {
    ++rom_wait_services;
    spi_write_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R4_V_TOTAL, 0x31u);
    spi_write_at(MENU_ROM_STAGE_ADDRESS, MENU_ROM_STAGE_DONE);
}

/** Verify diagnostic ROM reset, CRTC restore after INIT, and fixed display policy. */
static void check_rom_boot(menu_rom_boot_reason_t reason) {
    mock_reset();
    mock_clock_set(time_us_64());
    rom_wait_services = 0;
    system_state.pet_video_refresh = pet_video_refresh_60hz;
    system_state.bp_halted = true;
    mock_cpu_set_state_observer(check_rom_reset_release);
    menu_rom_run(reason, advance_diagnostic_rom);
    mock_cpu_set_state_observer(NULL);

    ck_assert_uint_eq(rom_wait_services, 2);
    ck_assert_int_eq(mock_cpu_type(), CPU_SOFT_6502);
    ck_assert_int_eq(system_state.pet_display_columns, pet_display_columns_40);
    ck_assert_uint_eq(system_state.video_ram_mask, pet_video_ram_mask_1kb);
    ck_assert(mock_breakpoint_halt_was_cleared());
    ck_assert(!system_state.bp_halted);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R4_V_TOTAL), 0x28u);
    ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R5_V_ADJUST), 0x05u);
    ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R7_V_SYNC_POS), 0x21u);
}

/** Fatal rendering must not request an SD keymap. */
START_TEST(test_error_rom_reset) {
    check_rom_boot(MENU_ROM_BOOT_ERROR);
}
END_TEST

/** Interactive menus retain USB keymap initialization. */
START_TEST(test_normal_rom_reset) {
    check_rom_boot(MENU_ROM_BOOT_NORMAL);
}
END_TEST

/** Advance beyond the bounded wait without publishing completion. */
static void stall_diagnostic_rom(void) {
    ++rom_wait_services;
    mock_clock_advance(3000000u);
}

/** Preserve timeout diagnostics before the fatal terminal path takes over. */
static void check_rom_timeout_log(void) {
    ck_assert_uint_eq(rom_wait_services, 1);
    log_iterator_t iter;
    log_iter_init(&iter, LOG_LEVEL_WARN);
    const log_entry_t* entry = log_iter_next(&iter, NULL);
    ck_assert_ptr_nonnull(entry);
    ck_assert_str_eq(entry->message, "ROM timeout: stage=00 (expected >=01)");
    entry = log_iter_next(&iter, NULL);
    ck_assert_ptr_nonnull(entry);
    ck_assert_ptr_nonnull(strstr(entry->message, "ROM CPU="));
    ck_assert_ptr_null(strstr(entry->message, "suspend="));
}

/** Simulate a ROM that writes 50 Hz CRTC registers then stalls before publishing INIT. */
static void dirty_crtc_on_ready(cpu_state_t state) {
    if (state == CPU_READY) {
        spi_write_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R4_V_TOTAL, 0x31u);
    }
}

/** Simulate a floating/dead SRAM bus returning 0xFF at MENU_ROM_STAGE_ADDRESS. */
static void corrupt_stage_on_ready(cpu_state_t state) {
    if (state == CPU_READY) {
        spi_write_at(MENU_ROM_STAGE_ADDRESS, 0xffu);
    }
}

/** Reach INIT after 1.5 s, then stall on DONE to verify the shared 2 s deadline. */
static void reach_init_then_stall_done(void) {
    ++rom_wait_services;
    if (rom_wait_services == 1u) {
        mock_clock_advance(1500000u);
        spi_write_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R4_V_TOTAL, 0x31u);
        spi_write_at(MENU_ROM_STAGE_ADDRESS, MENU_ROM_STAGE_INIT);
        return;
    }
    mock_clock_advance(500000u);
}

/** Treat an already-reached DONE stage as satisfying INIT and restore DIP CRTC defaults. */
START_TEST(test_rom_try_run_skips_to_done) {
    mock_reset();
    rom_wait_services = 0;
    system_state.pet_video_refresh = pet_video_refresh_60hz;
    ck_assert(menu_rom_try_run(MENU_ROM_BOOT_NORMAL, complete_diagnostic_rom_immediately));
    ck_assert_uint_eq(rom_wait_services, 1);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R4_V_TOTAL), 0x28u);
}
END_TEST

/** Non-fatal try_run halts the CPU, restores CRTC, and returns false on INIT timeout. */
START_TEST(test_rom_try_run_timeout_returns_false) {
    mock_reset();
    mock_clock_set(0);
    log_init();
    system_state.pet_video_refresh = pet_video_refresh_60hz;
    mock_cpu_set_state_observer(dirty_crtc_on_ready);
    ck_assert(!menu_rom_try_run(MENU_ROM_BOOT_ERROR, NULL));
    mock_cpu_set_state_observer(NULL);
    ck_assert_uint_ge(time_us_64(), 2000000u);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R4_V_TOTAL), 0x28u);
}
END_TEST

/** Reject out-of-range stage bytes (such as 0xFF on a bus fault) instead of succeeding. */
START_TEST(test_rom_try_run_rejects_out_of_range_stage) {
    mock_reset();
    mock_clock_set(0);
    log_init();
    mock_cpu_set_state_observer(corrupt_stage_on_ready);
    ck_assert(!menu_rom_try_run(MENU_ROM_BOOT_ERROR, NULL));
    mock_cpu_set_state_observer(NULL);
    ck_assert_uint_ge(time_us_64(), 2000000u);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
}
END_TEST

/** Enforce a single shared 2 s deadline across both INIT and DONE stages. */
START_TEST(test_rom_try_run_done_timeout_shares_deadline) {
    mock_reset();
    mock_clock_set(0);
    log_init();
    rom_wait_services = 0;
    system_state.pet_video_refresh = pet_video_refresh_60hz;
    ck_assert(!menu_rom_try_run(MENU_ROM_BOOT_NORMAL, reach_init_then_stall_done));
    ck_assert_uint_eq(rom_wait_services, 2u);
    ck_assert_uint_ge(time_us_64(), 2000000u);
    ck_assert_uint_lt(time_us_64(), 2500000u);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + ECONOPET_CRTC_R4_V_TOTAL), 0x28u);
}
END_TEST

/** Record timeout evidence through the real wait algorithm. */
START_TEST(test_rom_wait_timeout_diagnostics) {
    mock_reset();
    mock_clock_set(time_us_64());
    log_init();
    rom_wait_services = 0;
    test_expect_fatal_message("menu_rom_run(): ROM timed out");
    test_expect_fatal_callback(check_rom_timeout_log);
    menu_rom_run(MENU_ROM_BOOT_NORMAL, stall_diagnostic_rom);
}
END_TEST

Suite* roms_suite(void) {
    Suite* const suite = suite_create("roms");
    TCase* const tests = tcase_create("loader");
    tcase_add_checked_fixture(tests, setup, teardown);
    tcase_add_test(tests, test_error_rom_reset);
    tcase_add_test(tests, test_normal_rom_reset);
    tcase_add_test(tests, test_rom_try_run_skips_to_done);
    tcase_add_test(tests, test_rom_try_run_timeout_returns_false);
    tcase_add_test(tests, test_rom_try_run_rejects_out_of_range_stage);
    tcase_add_test(tests, test_rom_try_run_done_timeout_shares_deadline);
    suite_add_tcase(suite, tests);
    return suite;
}

Suite* roms_fatal_suite(void) {
    Suite* const suite = suite_create("roms-fatal");
    TCase* const tests = tcase_create("timeout");
    tcase_add_checked_fixture(tests, setup, teardown);
    tcase_add_test_raise_signal(
        tests, test_rom_wait_timeout_diagnostics, SIGABRT);
    suite_add_tcase(suite, tests);
    return suite;
}
