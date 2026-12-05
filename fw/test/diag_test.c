// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "diag_test.h"

#include <signal.h>
#include <setjmp.h>
#include <unistd.h>

#include "cpu.h"
#include "diag/diag.h"
#include "diag/drive.h"
#include "diag/log/log.h"
#include "diag/mem.h"
#include "diag/sd.h"
#include "diag/target.h"
#include "display/char_encoding.h"
#include "display/display.h"
#include "display/dvi/crtc.h"
#include "drive-test/drive_test_catalog.h"
#include "fatal_error_test.h"
#include "ieee/ieee_drive.h"
#include "input/input_uart.h"
#include "menu/menu_browser.h"
#include "mock.h"
#include "roms/roms.h"
#include "system/system.h"
#include "ui/cli.h"

static system_state_t saved_state;
static diag_session_t session;
static unsigned calls[4];
static size_t next_call;
static bool inject_failure;
static unsigned scroll_calls;
static FILE* capture;
static int saved_stdout;
static jmp_buf diagnostic_escape;
static bool diagnostic_observed;
static bool swap_prepare_result;
static unsigned swap_prepare_calls;
static bool reset_observed;
static bool complete_observed;
static uint8_t observed_max_cycles;
static unsigned prompt_step;
static unsigned boot_video_calls;
static bool cleanup_should_fail;

#define DRIVE_TEST_MIN_TIMEOUT_ELAPSED_US UINT64_C(300000000)
#define TEST_PROGRESS_BAR_COL 52u
#define TEST_PROGRESS_BAR_WIDTH 20u
#define TEST_PROGRESS_PERCENT_COL 73u
typedef enum {
    PROMPT_ABORT,
    PROMPT_ESCAPE_ABORT,
    PROMPT_LAUNCH,
    PROMPT_COUNTDOWN_ABORT,
    PROMPT_COUNTDOWN_REMOVE,
    PROMPT_BOUNCE,
    PROMPT_INITIAL_ABSENT,
} prompt_script_t;
static prompt_script_t prompt_script;

/** Observe storage takeover without executing the separate SD fixture. */
static bool observe_swap_prepare(void) {
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ++swap_prepare_calls;
    ck_assert(menu_browser_abandon_scan());
    return swap_prepare_result;
}

/** Escape the real system reset boundary rather than resuming the interrupted menu. */
static void observe_reset(void) {
    reset_observed = true;
    longjmp(diagnostic_escape, 1);
}

/** Drive card contacts and UART while the production confirmation loop owns input. */
static void drive_prompt(uint64_t us) {
    (void)us;
    mock_clock_advance(50000);
    ++prompt_step;
    ck_assert_msg(prompt_step < 20, "SD prompt did not terminate");
    if (prompt_script == PROMPT_ABORT) {
        mock_input_uart_bytes((const uint8_t*)" ", 1);
        return;
    }
    if (prompt_script == PROMPT_ESCAPE_ABORT) {
        mock_input_uart_bytes((const uint8_t*)"\x1b", 1);
        return;
    }
    if (prompt_script == PROMPT_BOUNCE) {
        if (prompt_step == 1 || prompt_step == 4 || prompt_step == 7) mock_sd_card_present(false);
        if (prompt_step == 2 || prompt_step == 6) mock_sd_card_present(true);
        if (prompt_step == 9) mock_input_uart_bytes((const uint8_t*)" ", 1);
        return;
    }
    if (prompt_script == PROMPT_INITIAL_ABSENT) {
        if (prompt_step == 2) mock_sd_card_present(true);
        if (prompt_step == 4) mock_input_uart_bytes((const uint8_t*)" ", 1);
        return;
    }
    if (prompt_step == 1) mock_sd_card_present(false);
    if (prompt_step == 3) mock_sd_card_present(true);
    if (prompt_step == 5 && (prompt_script == PROMPT_LAUNCH || prompt_script == PROMPT_COUNTDOWN_REMOVE))
        mock_clock_advance(9000000);
    if (prompt_step == 6 && (prompt_script == PROMPT_LAUNCH || prompt_script == PROMPT_COUNTDOWN_REMOVE))
        mock_clock_advance(850000);
    if (prompt_step == 5 && prompt_script == PROMPT_COUNTDOWN_ABORT) mock_clock_advance(5000000);
    if (prompt_step == 6 && prompt_script == PROMPT_COUNTDOWN_ABORT)
        mock_input_uart_bytes((const uint8_t*)" ", 1);
    if (prompt_step == 5 && prompt_script == PROMPT_COUNTDOWN_REMOVE) mock_sd_card_present(false);
}

/** Escape the wrapped nonreturning diagnostic loop after checking launch state. */
static void observe_sd_launch(diag_session_t* launched) {
    ck_assert_ptr_eq(launched->plan, &diag_plan_sd);
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert_uint_ge(prompt_step, 7);
    diagnostic_observed = true;
    longjmp(diagnostic_escape, 1);
}

/** Record video startup before the automatic diagnostic owns the display. */
static void observe_boot_video(void) { ++boot_video_calls; }

/** Stop at the real bring-up loop boundary without running the destructive cases. */
static void observe_bup_launch(diag_session_t* launched) {
    ck_assert_ptr_eq(launched->plan, &diag_plan_bup);
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_uint_eq(boot_video_calls, 1);
    ck_assert_uint_eq(launched->max_cycles, UINT8_MAX);
    diagnostic_observed = true;
    longjmp(diagnostic_escape, 1);
}

/** Observe CLI launch without executing the destructive plan. */
static void observe_cli_bup_launch(diag_session_t* launched) {
    ck_assert_ptr_eq(launched->plan, &diag_plan_bup);
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    observed_max_cycles = launched->max_cycles;
    diagnostic_observed = true;
    longjmp(diagnostic_escape, 1);
}

/** Escape the finite-pass completion halt endpoint. */
static void observe_complete_halt(void) {
    complete_observed = true;
    longjmp(diagnostic_escape, 1);
}

/** Reset shared diagnostic and hardware fixtures without leaking CK_NOFORK state. */
static void setup(void) {
    saved_state = system_state;
    log_init();
    mock_reset();
    system_state.pet_display_columns = pet_display_columns_80;
    mock_ram[TARGET_DIAG_PET_LINE_LENGTH] = TARGET_DIAG_COLUMNS_80;
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    ieee_drive_init();
    mock_clock_set(0);
    memset(&session, 0, sizeof(session));
    memset(calls, 0, sizeof(calls));
    next_call = 0;
    inject_failure = false;
    scroll_calls = 0;
    diagnostic_observed = false;
    swap_prepare_result = true;
    swap_prepare_calls = 0;
    reset_observed = false;
    complete_observed = false;
    observed_max_cycles = 0;
    cleanup_should_fail = false;
    prompt_step = 0;
    boot_video_calls = 0;
    mock_sd_prepare_set_handler(observe_swap_prepare);
    mock_system_reset_set_handler(observe_reset);
    capture = NULL;
    saved_stdout = -1;
}

/** Restore stdout and shared renderer state, even after a failed expectation. */
static void teardown(void) {
    if (saved_stdout >= 0) {
        fflush(stdout);
        dup2(saved_stdout, fileno(stdout));
        close(saved_stdout);
    }
    if (capture != NULL) fclose(capture);
    mock_diag_loop_set_handler(NULL);
    mock_diag_complete_set_handler(NULL);
    mock_spi_read_set_observer(NULL);
    mock_sd_prepare_set_handler(NULL);
    mock_sleep_set_handler(NULL);
    mock_system_reset_set_handler(NULL);
    mock_video_init_set_handler(NULL);
    mock_spi_clear_fault();
    mock_clock_restore();
    system_state = saved_state;
}

/** The boot check preserves normal startup or launches bup without menu input. */
START_TEST(test_bup_boot_routing) {
    mock_video_init_set_handler(observe_boot_video);
    mock_diag_loop_set_handler(observe_bup_launch);
    mock_pia1_fault(_i != 0, 0);
    if (setjmp(diagnostic_escape) == 0) bup_boot_check();
    ck_assert_int_eq(diagnostic_observed, _i != 0);
    ck_assert_uint_eq(boot_video_calls, _i != 0 ? 1 : 0);
    if (_i == 0) {
        ck_assert_int_eq(system_mode(), system_operation_boot);
        ck_assert_int_eq(get_cpu(), CPU_RESET);
    }
}
END_TEST

/** Capture production UART printf output through the existing host stdio adapter. */
static void capture_begin(void) {
    capture = tmpfile();
    ck_assert_ptr_nonnull(capture);
    fflush(stdout);
    saved_stdout = dup(fileno(stdout));
    ck_assert_int_ge(saved_stdout, 0);
    ck_assert_int_ge(dup2(fileno(capture), fileno(stdout)), 0);
}

/** Read captured output without leaving stdout redirected during assertions. */
static void capture_end(char* out, size_t size) {
    fflush(stdout);
    ck_assert_int_ge(dup2(saved_stdout, fileno(stdout)), 0);
    close(saved_stdout);
    saved_stdout = -1;
    rewind(capture);
    const size_t length = fread(out, 1, size - 1, capture);
    out[length] = '\0';
    fclose(capture);
    capture = NULL;
}

/** Feed a complete command string through the cooperative CLI character path. */
static void feed_cli(const char* text) {
    while (*text != '\0') cli_process_char(*text++);
}

/** The new CLI name starts the bring-up plan without changing memory's command. */
START_TEST(test_cli_bup_launch) {
    cli_init();
    mock_diag_loop_set_handler(observe_cli_bup_launch);
    if (setjmp(diagnostic_escape) == 0) feed_cli("test bup\r");
    ck_assert(diagnostic_observed);
}
END_TEST

/** Assert ASCII text at an exact coordinate after canonical VROM conversion. */
static void check_text(unsigned col, unsigned row, const char* text) {
    for (size_t i = 0; text[i] != '\0'; ++i)
        ck_assert_uint_eq(system_state.video_char_buffer[row * DIAG_COLS + col + i],
                          ascii_to_vrom((uint8_t)text[i]));
}

/** Assert reverse-video text in the diagnostic banner. */
static void check_banner(unsigned col, const char* text) {
    for (size_t i = 0; text[i] != '\0'; ++i)
        ck_assert_uint_eq(system_state.video_char_buffer[col + i],
                          ascii_to_vrom((uint8_t)text[i]) | 0x80);
}

/** Check a status bar, its colors, percentage, and surrounding frame. */
static void check_progress(unsigned row, unsigned filled, display_color_t color, const char* percent) {
    for (unsigned index = 0; index < TEST_PROGRESS_BAR_WIDTH; ++index) {
        const unsigned offset = row * DIAG_COLS + TEST_PROGRESS_BAR_COL + index;
        ck_assert_uint_eq(system_state.video_char_buffer[offset],
                          index < filled ? VROM_PROGRESS_FILLED : VROM_PROGRESS_EMPTY);
        ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET + offset],
                          DISPLAY_ATTR(index < filled ? color : DISPLAY_COLOR_MEDIUM_GRAY, DISPLAY_COLOR_BLACK));
    }
    check_text(TEST_PROGRESS_PERCENT_COL, row, percent);
    for (unsigned col = TEST_PROGRESS_PERCENT_COL; col < TEST_PROGRESS_PERCENT_COL + 5u; ++col) {
        ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET + row * DIAG_COLS + col],
                          DISPLAY_ATTR(DISPLAY_COLOR_LIGHT_GRAY, DISPLAY_COLOR_BLACK));
    }
    ck_assert_uint_eq(system_state.video_char_buffer[row * DIAG_COLS + 51], VROM_SPACE);
    ck_assert_uint_eq(system_state.video_char_buffer[row * DIAG_COLS + 72], VROM_SPACE);
    ck_assert_uint_eq(system_state.video_char_buffer[row * DIAG_COLS + 78], VROM_SPACE);
    ck_assert_uint_eq(system_state.video_char_buffer[row * DIAG_COLS + 79], VROM_VLINE);
}

/** Nested failure helper exercises unwinding out of more than the case callback. */
static void nested_check(void) {
    diag_check(!inject_failure, "expected $%02X, got $%02X", 0x55u, 0x54u);
}

/** Verify suite context and declaration order before recording this case. */
static void ordered_case(const void* context) {
    const unsigned index = *(const unsigned*)context + (unsigned)(next_call % 2);
    ck_assert_uint_eq(index, next_call % 4);
    ++calls[index];
    ++next_call;
    check_text(3, 19, index % 2 ? "Second" : "First");
    check_text(75, 19, "RUN");
    static const unsigned suite_fill[] = {0, 5, 10, 15};
    static const char* const suite_percent[] = {" 0.0%", "25.0%", "50.0%", "75.0%"};
    check_progress(22, suite_fill[index], DISPLAY_COLOR_LIGHT_CYAN, suite_percent[index]);
    check_progress(23, index % 2 ? 10 : 0, DISPLAY_COLOR_YELLOW, index % 2 ? "50.0%" : " 0.0%");
    if (next_call == 5) {
        check_text(1, 14, "Suite B");
        check_text(3, 16, "Second");
        check_text(76, 16, "OK");
        check_text(33, 17, " Begin Cycle #2 ");
        check_text(1, 18, "Suite A");
        char cycle[24];
        snprintf(cycle, sizeof(cycle), "2 of %u", (unsigned)session.max_cycles);
        check_text(9, 21, cycle);
        if (session.max_cycles == 2u) {
            check_progress(21, 10, DISPLAY_COLOR_MAGENTA, "50.0%");
        }
    }
    if (index == 1) nested_check();
}

static const unsigned contexts[] = { 0, 2 };
static const diag_case_t cases[] = {
    { "First", ordered_case }, { "Second", ordered_case },
};
static const diag_suite_t suites[] = {
    DIAG_SUITE("Suite A", cases, &contexts[0]),
    DIAG_SUITE("Suite B", cases, &contexts[1]),
};
static const diag_plan_t plan = {
    .name = "synthetic",
    .description = "Fixture plan",
    .confirm = NULL,
    .suites = suites,
    .suite_count = count_of(suites),
};

/** Two full passes preserve case ordering, cumulative passes, and local RGBI output. */
START_TEST(test_iterations_and_isolated_display) {
    memset(mock_ram + VIDEO_RAM_ADDRESS, 0xa5, DIAG_COLS * DIAG_ROWS);
    uint8_t fpga_font[sizeof(rom_chars_e800)];
    memset(fpga_font, 0x5a, sizeof(fpga_font));
    spi_write(ECONOPET_WB_BRAM_BASE_ADDR, fpga_font, sizeof(fpga_font));
    roms_refresh_char_rom();
    const unsigned accesses = mock_spi_access_count();

    diag_session_init(&session, &plan, 2u);
    check_text(2, 21, "Cycle: 0 of 2");
    check_progress(21, 0, DISPLAY_COLOR_MAGENTA, " 0.0%");
    check_progress(22, 0, DISPLAY_COLOR_LIGHT_CYAN, " 0.0%");
    check_progress(23, 0, DISPLAY_COLOR_YELLOW, " 0.0%");
    ck_assert(diag_run_iteration(&session));
    check_text(2, 21, "Cycle: 1 of 2");
    check_progress(21, 10, DISPLAY_COLOR_MAGENTA, "50.0%");
    check_progress(22, 20, DISPLAY_COLOR_LIGHT_CYAN, " 100%");
    check_progress(23, 20, DISPLAY_COLOR_YELLOW, " 100%");
    mock_clock_advance(UINT64_C(3661000000));
    ck_assert(diag_run_iteration(&session));
    ck_assert_uint_eq(mock_spi_access_count(), accesses);
    ck_assert_uint_eq(mock_display_task_count(), 0);
    for (size_t i = 0; i < count_of(calls); ++i) {
        ck_assert_uint_eq(calls[i], 2);
    }
    ck_assert_uint_eq(session.iteration, 2);
    ck_assert_int_eq(session.active_status, DIAG_STATUS_PASS);
    check_text(33, 6, " Begin Cycle #1 ");
    check_text(1, 7, "Suite A");
    check_text(3, 8, "First");
    check_text(76, 8, "OK");
    check_text(8, 8, "...");
    check_text(33, 13, " Begin Cycle #2 ");
    check_text(1, 14, "Suite A");
    check_text(3, 19, "Second");
    check_text(76, 19, "OK");
    check_banner(0, " EconoPET Synthetic Diagnostic");
    const unsigned timer_col = DIAG_COLS - (sizeof("| Time: 01:01:01 ") - 1);
    for (unsigned col = sizeof(" EconoPET Synthetic Diagnostic") - 1; col < timer_col; ++col) {
        ck_assert_uint_eq(system_state.video_char_buffer[col], VROM_REVERSE_SPACE);
    }
    ck_assert_uint_eq(system_state.video_char_buffer[timer_col], VROM_VLINE | VROM_REVERSE_MASK);
    check_banner(DIAG_COLS - (sizeof("Time: 01:01:01 ") - 1), "Time: 01:01:01 ");
    check_text(2, 21, "Cycle: 2 of 2");
    check_text(2, 22, "Suite:");
    check_text(9, 22, "Suite B");
    check_text(3, 23, "Case:");
    check_text(9, 23, "Second");
    check_progress(21, 20, DISPLAY_COLOR_MAGENTA, " 100%");
    check_progress(22, 20, DISPLAY_COLOR_LIGHT_CYAN, " 100%");
    check_progress(23, 20, DISPLAY_COLOR_YELLOW, " 100%");
    ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET],
                      DISPLAY_ATTR(DISPLAY_COLOR_LIGHT_GRAY, DISPLAY_COLOR_BLACK));
    ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET + 19 * DIAG_COLS + 76],
                      DISPLAY_ATTR(DISPLAY_COLOR_GREEN, DISPLAY_COLOR_BLACK));
    ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET + 13 * DIAG_COLS],
                      DISPLAY_ATTR(DISPLAY_COLOR_DARK_MAGENTA, DISPLAY_COLOR_BLACK));
    ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET + 13 * DIAG_COLS + 33],
                      DISPLAY_ATTR(DISPLAY_COLOR_MAGENTA, DISPLAY_COLOR_BLACK));
    ck_assert_uint_eq(system_state.video_char_buffer[13 * DIAG_COLS],
                      system_state.video_char_buffer[20 * DIAG_COLS + 1]);
    ck_assert_uint_eq(system_state.video_char_buffer[13 * DIAG_COLS + 79],
                      system_state.video_char_buffer[20 * DIAG_COLS + 1]);
    ck_assert_uint_eq(system_state.video_char_buffer[20 * DIAG_COLS], 0x70);
    ck_assert_uint_eq(system_state.video_char_buffer[24 * DIAG_COLS + 79], 0x7d);
    for (size_t i = 0; i < DIAG_COLS * DIAG_ROWS; ++i)
        ck_assert_uint_eq(mock_ram[VIDEO_RAM_ADDRESS + i], 0xa5);
    spi_read(ECONOPET_WB_BRAM_BASE_ADDR, sizeof(fpga_font), fpga_font);
    for (size_t i = 0; i < sizeof(fpga_font); ++i) ck_assert_uint_eq(fpga_font[i], 0x5a);
    ck_assert_mem_eq(roms_get_char_rom(video_text_mode_lower), rom_chars_e800 + 0x400, 0x400);

    // Exercise the actual geometry calculation used by Core 1, not just register values.
    dvi_display_geometry_t geometry;
    crtc_calculate_geometry(system_state.pet_crtc_registers, system_state.pet_display_columns,
                            720, 240, 8, 2, &geometry);
    ck_assert_uint_eq(geometry.chars_per_row, DIAG_COLS);
    ck_assert_uint_eq(geometry.rows, DIAG_ROWS);
    ck_assert_uint_eq(geometry.vram_start, 0);
    ck_assert_uint_eq(geometry.invert_mask, 0);
    ck_assert_uint_eq(geometry.vram_mask, VIDEO_PLANE_CAPACITY - 1);
    diag_session_init(&session, &plan, 1u);
    check_text(1, 9, "       ");
    check_text(3, 19, "      ");
}
END_TEST

/** A raw Escape aborts immediately without waiting for terminal sequence decoding. */
START_TEST(test_cli_sd_escape_aborts) {
    system_reset_guest();
    cli_init();
    prompt_script = PROMPT_ESCAPE_ABORT;
    mock_sleep_set_handler(drive_prompt);
    if (setjmp(diagnostic_escape) == 0) feed_cli("test sd\r");
    ck_assert(reset_observed);
    ck_assert_uint_eq(prompt_step, 1);
    ck_assert(!diagnostic_observed);
}
END_TEST

/** Observe the elapsed banner updating while the same case is still running. */
static void long_running_case(const void* context) {
    (void)context;
    mock_clock_advance(1000000);
    diag_refresh();
    check_banner(DIAG_COLS - (sizeof("Time: 00:00:01 ") - 1), "Time: 00:00:01 ");
    check_text(3, 19, "Long case");
    check_text(75, 19, "RUN");
    check_progress(21, 0, DISPLAY_COLOR_MAGENTA, " 0.0%");
    check_progress(22, 0, DISPLAY_COLOR_LIGHT_CYAN, " 0.0%");
    check_progress(23, 0, DISPLAY_COLOR_YELLOW, " 0.0%");
    ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET + 19 * DIAG_COLS + 75],
                      DISPLAY_ATTR(DISPLAY_COLOR_YELLOW, DISPLAY_COLOR_BLACK));
}

/** Long cases can yield display updates without returning or touching SPI. */
START_TEST(test_live_elapsed_refresh) {
    const diag_case_t tests_arr[] = { { "Long case", long_running_case } };
    const diag_suite_t suite = DIAG_SUITE("Live", tests_arr, NULL);
    const diag_plan_t live_plan = {
        .name = "live", .description = "Fixture", .suites = &suite, .suite_count = 1
    };
    const unsigned accesses = mock_spi_access_count();
    diag_session_init(&session, &live_plan, 1u);
    ck_assert(diag_run_iteration(&session));
    check_progress(21, 20, DISPLAY_COLOR_MAGENTA, " 100%");
    check_progress(22, 20, DISPLAY_COLOR_LIGHT_CYAN, " 100%");
    check_progress(23, 20, DISPLAY_COLOR_YELLOW, " 100%");
    ck_assert_uint_eq(mock_spi_access_count(), accesses);
}
END_TEST

/** Complete one case and refresh before failing the second case. */
static void fail_second_suite_case(const void* context) {
    if (context == NULL) return;
    mock_clock_advance(1000000);
    diag_refresh();
    check_progress(21, 10, DISPLAY_COLOR_MAGENTA, "50.0%");
    check_progress(22, 10, DISPLAY_COLOR_LIGHT_CYAN, "50.0%");
    check_progress(23, 0, DISPLAY_COLOR_YELLOW, " 0.0%");
    diag_fail("second suite failure");
}

/** Mid-run refreshes show completed suites before the failure is retained. */
START_TEST(test_status_progress_on_failure) {
    const diag_case_t first[] = {{"First", fail_second_suite_case}};
    const diag_case_t second[] = {{"Second", fail_second_suite_case}};
    const diag_suite_t cycle_suites[] = {
        DIAG_SUITE("First suite", first, NULL),
        DIAG_SUITE("Second suite", second, &session),
    };
    const diag_plan_t cycle_plan = {
        .name = "cycle", .description = "Fixture", .suites = cycle_suites, .suite_count = count_of(cycle_suites)
    };
    diag_session_init(&session, &cycle_plan, 1u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_ptr_nonnull(strstr(session.failure_summary, "Second suite / Second: second suite failure"));
    check_banner(DIAG_COLS - (sizeof("Time: 00:00:01 ") - 1), "Time: 00:00:01 ");
}
END_TEST

/** Maximum 3-digit cycle budgets render cleanly through the final iteration. */
START_TEST(test_max_cycle_budget) {
    const diag_case_t test_arr[] = {{"Case", fail_second_suite_case}};
    const diag_suite_t suite = DIAG_SUITE("Suite", test_arr, NULL);
    const diag_plan_t cycle_plan = {
        .name = "cycle", .description = "Fixture", .suites = &suite, .suite_count = 1
    };
    diag_session_init(&session, &cycle_plan, UINT8_MAX);
    for (unsigned cycle = 0; cycle < UINT8_MAX; ++cycle) {
        ck_assert(diag_run_iteration(&session));
    }
    check_text(9, 21, "255 of 255");
    check_progress(21, 20, DISPLAY_COLOR_MAGENTA, " 100%");
    check_progress(22, 20, DISPLAY_COLOR_LIGHT_CYAN, " 100%");
    check_progress(23, 20, DISPLAY_COLOR_YELLOW, " 100%");
}
END_TEST

/** Check nested interpolation at case and suite boundaries across multiple cycles. */
static void uneven_case(const void* context) {
    (void)context;
    if (session.active_suite_index == 0) {
        static const unsigned cycle_fill[] = {0, 6, 13};
        static const char* const cycle_percent[] = {" 0.0%", "33.3%", "66.6%"};
        ck_assert_uint_le(session.iteration, count_of(cycle_fill));
        const size_t cycle = (size_t)session.iteration - 1u;
        check_progress(21, cycle_fill[cycle], DISPLAY_COLOR_MAGENTA, cycle_percent[cycle]);
        check_progress(22, 0, DISPLAY_COLOR_LIGHT_CYAN, " 0.0%");
        check_progress(23, 0, DISPLAY_COLOR_YELLOW, " 0.0%");
    } else {
        static const unsigned suite_fill[] = {10, 13, 16};
        static const char* const suite_percent[] = {"50.0%", "66.6%", "83.3%"};
        static const unsigned cycle_fill[][3] = {{3, 4, 5}, {10, 11, 12}, {16, 17, 18}};
        static const char* const cycle_percent[][3] = {
            {"16.6%", "22.2%", "27.7%"},
            {"50.0%", "55.5%", "61.1%"},
            {"83.3%", "88.8%", "94.4%"},
        };
        static const unsigned case_fill[] = {0, 6, 13};
        static const char* const case_percent[] = {" 0.0%", "33.3%", "66.6%"};
        const size_t cycle = (size_t)session.iteration - 1u;
        const size_t index = session.active_case_index;
        ck_assert_uint_lt(cycle, count_of(cycle_fill));
        ck_assert_uint_lt(index, count_of(case_fill));
        check_progress(21, cycle_fill[cycle][index], DISPLAY_COLOR_MAGENTA, cycle_percent[cycle][index]);
        check_progress(22, suite_fill[index], DISPLAY_COLOR_LIGHT_CYAN, suite_percent[index]);
        check_progress(23, case_fill[index], DISPLAY_COLOR_YELLOW, case_percent[index]);
    }
}

/** Suites remain equally weighted while completed cases advance all three bars within each cycle. */
START_TEST(test_uneven_suite_progress) {
    const diag_case_t short_cases[] = {{"One", uneven_case}};
    const diag_case_t long_cases[] = {{"One", uneven_case}, {"Two", uneven_case}, {"Three", uneven_case}};
    const diag_suite_t uneven_suites[] = {
        DIAG_SUITE("Short", short_cases, NULL),
        DIAG_SUITE("Long", long_cases, NULL),
    };
    const diag_plan_t uneven_plan = {
        .name = "uneven", .description = "Fixture", .suites = uneven_suites, .suite_count = count_of(uneven_suites)};
    static const unsigned cycle_fill[] = {6, 13, 20};
    static const char* const cycle_percent[] = {"33.3%", "66.6%", " 100%"};
    diag_session_init(&session, &uneven_plan, 3u);
    for (size_t cycle = 0; cycle < count_of(cycle_fill); ++cycle) {
        ck_assert(diag_run_iteration(&session));
        check_progress(21, cycle_fill[cycle], DISPLAY_COLOR_MAGENTA, cycle_percent[cycle]);
        check_progress(22, 20, DISPLAY_COLOR_LIGHT_CYAN, " 100%");
        check_progress(23, 20, DISPLAY_COLOR_YELLOW, " 100%");
    }
}
END_TEST

/** Name each generated precision fixture case without allocating a case table. */
static const char* precision_case_name(const diag_suite_t* suite, size_t index, char* buf, size_t size) {
    (void)suite;
    (void)index;
    (void)buf;
    (void)size;
    return "Precision";
}

/** Check tenths and the exact 5% bar threshold during a large generated suite. */
static void precision_run_case(const diag_suite_t* suite, size_t index) {
    (void)suite;
    unsigned filled;
    const char* percent;
    switch (index) {
    case 0:
        filled = 0;
        percent = " 0.0%";
        break;
    case 2:
        filled = 0;
        percent = " 0.1%";
        break;
    case 99:
        filled = 0;
        percent = " 4.9%";
        break;
    case 100:
        filled = 1;
        percent = " 5.0%";
        break;
    case 1114:
        filled = 11;
        percent = "55.7%";
        break;
    case 1999:
        filled = 19;
        percent = "99.9%";
        break;
    default:
        return;
    }
    check_progress(21, filled, DISPLAY_COLOR_MAGENTA, percent);
    check_progress(22, filled, DISPLAY_COLOR_LIGHT_CYAN, percent);
    check_progress(23, filled, DISPLAY_COLOR_YELLOW, percent);
}

/** Percentages retain one decimal until the last case actually passes. */
START_TEST(test_progress_precision) {
    const diag_suite_t precision_suite = {
        .name = "Precision",
        .case_count = 2000u,
        .case_name = precision_case_name,
        .run_case = precision_run_case,
    };
    const diag_plan_t precision_plan = {
        .name = "precision", .description = "Fixture", .suites = &precision_suite, .suite_count = 1u};
    diag_session_init(&session, &precision_plan, 1u);
    ck_assert(diag_run_iteration(&session));
    check_progress(23, 20, DISPLAY_COLOR_YELLOW, " 100%");
}
END_TEST

static const char long_status[] = "012345678901234567890123456789012345678901234567890123456789";
static const char long_suite_status[] = "012345678901234567890123456789012345678901234567890123456789"
                                        "012345678901234567890123456789012345678901234567890123456789";
static const char clipped_status[] = "012345678901234567890123456789012345678901";
static char long_failure[DIAG_MESSAGE_MAX];

/** Verify long names leave the progress bars intact before recording a long failure. */
static void long_status_case(const void* context) {
    (void)context;
    check_text(9, 22, clipped_status);
    check_text(9, 23, clipped_status);
    check_progress(22, 0, DISPLAY_COLOR_LIGHT_CYAN, " 0.0%");
    check_progress(23, 0, DISPLAY_COLOR_YELLOW, " 0.0%");
    diag_fail("%s", long_failure);
}

/** Long names preserve the bars and maximum-length failure details are retained. */
START_TEST(test_long_status_values) {
    const diag_case_t long_cases[] = {{long_status, long_status_case}};
    const diag_suite_t long_suite = DIAG_SUITE(long_suite_status, long_cases, NULL);
    const diag_plan_t long_plan = {.name = "long", .description = "Fixture", .suites = &long_suite, .suite_count = 1u};
    for (size_t index = 0; index < count_of(long_failure) - 1u; ++index) {
        long_failure[index] = (char)('0' + index % 10u);
    }
    long_failure[count_of(long_failure) - 1u] = '\0';
    diag_session_init(&session, &long_plan, 1u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_str_eq(session.failure_detail, long_failure);
    ck_assert_ptr_nonnull(strstr(session.failure_summary, long_failure));
}
END_TEST

/** Fail at the configured global call ordinal after scrolling past the viewport. */
static void scroll_case(const void* context) {
    const unsigned fail_at = *(const unsigned*)context;
    ++scroll_calls;
    diag_check(scroll_calls != fail_at, "late failure");
}

/** The full supported case capacity scrolls the failing item into view. */
START_TEST(test_scrolling_failure_visible) {
    const unsigned fail_at = 64u;
    diag_case_t first_cases[32u], second_cases[32u];
    for (size_t index = 0; index < count_of(first_cases); ++index) {
        first_cases[index] = (diag_case_t) { "Earlier", scroll_case };
        second_cases[index] = (diag_case_t) { "Earlier", scroll_case };
    }
    second_cases[count_of(second_cases) - 1].name = "Last visible";
    const diag_suite_t large_suites[] = {
        DIAG_SUITE("First large suite", first_cases, &fail_at),
        DIAG_SUITE("Second large suite", second_cases, &fail_at),
    };
    const diag_plan_t large_plan = {
        .name = "large", .description = "Fixture", .suites = large_suites, .suite_count = count_of(large_suites)
    };
    diag_session_init(&session, &large_plan, 1u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_uint_eq(scroll_calls, count_of(first_cases) + count_of(second_cases));
    check_text(75, 19, "RUN");
    check_text(3, 19, "Last visible");
    ck_assert_ptr_nonnull(strstr(session.failure_summary, "Second large suite / Last visible: late failure"));
}
END_TEST

/** Rate-limit rapid iterations without hiding the first completion or long runtimes. */
START_TEST(test_uart_summaries_and_elapsed) {
    char elapsed[32], output[1024];
    diag_format_elapsed(0, elapsed, sizeof(elapsed));
    ck_assert_str_eq(elapsed, "00:00:00");
    diag_format_elapsed(UINT64_C(3661000000), elapsed, sizeof(elapsed));
    ck_assert_str_eq(elapsed, "01:01:01");
    diag_format_elapsed(UINT64_C(450000000000), elapsed, sizeof(elapsed));
    ck_assert_str_eq(elapsed, "125:00:00");
    diag_session_init(&session, &plan, 3u);
    capture_begin();
    ck_assert(diag_run_iteration(&session));
    mock_clock_advance(100000);
    ck_assert(diag_run_iteration(&session));
    mock_clock_advance(1000000);
    ck_assert(diag_run_iteration(&session));
    capture_end(output, sizeof(output));
    ck_assert_ptr_nonnull(strstr(output, "iter #1 (00:00:00)"));
    ck_assert_ptr_null(strstr(output, "iter #2"));
    ck_assert_ptr_nonnull(strstr(output, "iter #3 (00:00:01)"));
}
END_TEST

/** Failure freezes the case and prevents later suites or repeat iterations from executing. */
START_TEST(test_first_failure_retained) {
    diag_session_init(&session, &plan, 1u);
    inject_failure = true;
    ck_assert(!diag_run_iteration(&session));
    ck_assert_uint_eq(calls[0], 1);
    ck_assert_uint_eq(calls[1], 1);
    ck_assert_uint_eq(calls[2], 0);
    ck_assert_uint_eq(calls[3], 0);
    ck_assert_int_eq(session.active_status, DIAG_STATUS_FAIL);
    ck_assert_uint_eq(session.active_suite_index, 0);
    ck_assert_uint_eq(session.active_case_index, 1);
    ck_assert_str_eq(session.failure_detail, "expected $55, got $54");
    ck_assert_ptr_nonnull(strstr(session.failure_summary, "DIAG FAIL [synthetic] iter 1 (00:00:00) Suite A / Second"));
    ck_assert_ptr_nonnull(strstr(session.failure_summary, session.failure_detail));
    check_text(75, 19, "RUN");
    check_text(3, 19, "Second");
    ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET],
                      DISPLAY_ATTR(DISPLAY_COLOR_LIGHT_GRAY, DISPLAY_COLOR_BLACK));
    uint8_t screen[DIAG_COLS * DIAG_ROWS];
    memcpy(screen, system_state.video_char_buffer, sizeof(screen));
    mock_clock_advance(1000000);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_uint_eq(next_call, 2);
    ck_assert_mem_eq(screen, system_state.video_char_buffer, sizeof(screen));
}
END_TEST

/** Multi-cycle failures retain cycle attribution even after the cycle banner scrolls off. */
START_TEST(test_failure_in_second_cycle) {
    const unsigned fail_at = 128u;
    diag_case_t first_cases[32u], second_cases[32u];
    for (size_t index = 0; index < count_of(first_cases); ++index) {
        first_cases[index] = (diag_case_t){"Earlier", scroll_case};
        second_cases[index] = (diag_case_t){"Earlier", scroll_case};
    }
    second_cases[count_of(second_cases) - 1].name = "Last visible";
    const diag_suite_t large_suites[] = {
        DIAG_SUITE("First large suite", first_cases, &fail_at),
        DIAG_SUITE("Second large suite", second_cases, &fail_at),
    };
    const diag_plan_t large_plan = {
        .name = "large", .description = "Fixture", .suites = large_suites, .suite_count = count_of(large_suites),
    };
    diag_session_init(&session, &large_plan, 2u);
    ck_assert(diag_run_iteration(&session));
    ck_assert(!diag_run_iteration(&session));
    ck_assert_uint_eq(session.iteration, 2u);
    check_text(3, 1, "Earlier");
    check_text(76, 1, "OK");
    check_text(3, 19, "Last visible");
    check_text(75, 19, "RUN");
    ck_assert_ptr_nonnull(strstr(session.failure_summary, "iter 2 (00:00:00) Second large suite / Last visible"));
}
END_TEST

/** Missing, unknown, and invalid count arguments return to the CLI without destructive takeover. */
START_TEST(test_cli_usage_preserves_ownership) {
    char output[4096];
    const char* const commands[] = {
        "test\r", "test   \r", "test bogus\r", "test memory extra\r",
        "test memory 0\r", "test memory -1\r", "test memory -2\r", "test memory 256\r", "test memory 2 extra\r",
    };
    system_reset_guest();
    set_cpu(CPU_HALT);
    ck_assert(system_suspend());
    cli_init();
    const unsigned accesses = mock_spi_access_count();
    capture_begin();
    for (size_t index = 0; index < count_of(commands); ++index) {
        for (const char* ch = commands[index]; *ch != '\0'; ++ch) cli_process_char(*ch);
        ck_assert_int_eq(system_mode(), system_operation_console);
    }
    capture_end(output, sizeof(output));
    ck_assert_uint_eq(mock_spi_access_count(), accesses);
    ck_assert_ptr_nonnull(strstr(output, "Usage: test <plan> [count]"));
    ck_assert_ptr_nonnull(strstr(output, "Invalid cycle count"));
    ck_assert_ptr_nonnull(strstr(output, "memory"));
    ck_assert_ptr_nonnull(strstr(output, "bup"));
    ck_assert_ptr_nonnull(strstr(output, "drive"));
    ck_assert_ptr_nonnull(strstr(output, "ieee"));
    ck_assert_ptr_nonnull(strstr(output, "disconnect IEEE cable"));
    ck_assert_ptr_nonnull(strstr(output, "econopet>"));
    system_restore(false);
}
END_TEST

/** CLI cycle counts default to 1 and accept 1..255. */
START_TEST(test_cli_cycle_counts) {
    static const struct {
        const char* cmd;
        uint8_t expected;
    } cases_table[] = {
        {"test bup\r", 1u},
        {"test bup 7\r", 7u},
        {"test bup 255\r", 255u},
        {"test   bup   7   \r", 7u},
        {"test   bup   \r", 1u},
    };

    // Intercept diag_loop() and verify that CLI parsing populates launched->max_cycles.
    cli_init();
    mock_diag_loop_set_handler(observe_cli_bup_launch);
    if (setjmp(diagnostic_escape) == 0) feed_cli(cases_table[_i].cmd);
    ck_assert(diagnostic_observed);
    ck_assert_uint_eq(observed_max_cycles, cases_table[_i].expected);
}
END_TEST

/** CRLF is not an abort, but a later key resets without resuming the guest. */
START_TEST(test_cli_sd_prompt_cancel) {
    char output[4096];
    system_reset_guest();
    cli_init();
    prompt_script = PROMPT_ABORT;
    mock_sleep_set_handler(drive_prompt);
    capture_begin();
    mock_input_uart_bytes((const uint8_t*)"test sd\r\n", sizeof("test sd\r\n") - 1);
    if (setjmp(diagnostic_escape) == 0) input_uart_task();
    ck_assert_uint_eq(swap_prepare_calls, 1);
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    capture_end(output, sizeof(output));
    ck_assert(reset_observed);
    ck_assert_uint_eq(prompt_step, 1);
    ck_assert(!diagnostic_observed);
    ck_assert_ptr_nonnull(strstr(output, "WARNING: 'test sd' DESTROYS ALL DATA"));
    ck_assert_ptr_nonnull(strstr(output, "Remove the current card"));
    ck_assert_ptr_nonnull(strstr(output, "Aborted. Restarting."));
}
END_TEST

/** Any key during the countdown resets instead of starting destructive work. */
START_TEST(test_cli_sd_countdown_abort) {
    char output[4096];
    system_reset_guest();
    cli_init();
    mock_diag_loop_set_handler(observe_sd_launch);
    prompt_script = PROMPT_COUNTDOWN_ABORT;
    mock_sleep_set_handler(drive_prompt);
    capture_begin();
    if (setjmp(diagnostic_escape) == 0) feed_cli("test sd\r");
    capture_end(output, sizeof(output));
    ck_assert(reset_observed);
    ck_assert(!diagnostic_observed);
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert_ptr_nonnull(strstr(output, "10... 9... 8... 7... 6... 5..."));
    ck_assert_ptr_nonnull(strstr(output, "Aborted."));
}
END_TEST

/** The SD plan starts destructive work only after a stable swap and countdown. */
START_TEST(test_cli_sd_countdown_completes) {
    char output[4096];
    system_reset_guest();
    cli_init();
    mock_diag_loop_set_handler(observe_sd_launch);
    prompt_script = PROMPT_LAUNCH;
    mock_sleep_set_handler(drive_prompt);
    capture_begin();
    if (setjmp(diagnostic_escape) == 0) feed_cli("test sd\r");
    capture_end(output, sizeof(output));
    ck_assert(diagnostic_observed);
    ck_assert(!reset_observed);
    ck_assert_ptr_nonnull(strstr(output, "POWER OFF"));
    ck_assert_ptr_nonnull(strstr(output, " 1... 0"));
}
END_TEST

/** Contact bounce and a card initially present cannot start the countdown. */
START_TEST(test_cli_sd_debounces_swap) {
    char output[4096];
    system_reset_guest();
    cli_init();
    mock_diag_loop_set_handler(observe_sd_launch);
    prompt_script = PROMPT_BOUNCE;
    mock_sleep_set_handler(drive_prompt);
    capture_begin();
    if (setjmp(diagnostic_escape) == 0) feed_cli("test sd\r");
    capture_end(output, sizeof(output));
    ck_assert(reset_observed);
    ck_assert(!diagnostic_observed);
    ck_assert_ptr_null(strstr(output, "Starting 'sd'"));
}
END_TEST

/** A socket already empty at the prompt still requires a stable insertion. */
START_TEST(test_cli_sd_initially_absent) {
    char output[4096];
    system_reset_guest();
    mock_sd_card_present(false);
    cli_init();
    prompt_script = PROMPT_INITIAL_ABSENT;
    mock_sleep_set_handler(drive_prompt);
    capture_begin();
    if (setjmp(diagnostic_escape) == 0) feed_cli("test sd\r");
    capture_end(output, sizeof(output));
    ck_assert(reset_observed);
    ck_assert_ptr_nonnull(strstr(output, "Card removed."));
    ck_assert_ptr_nonnull(strstr(output, "Card inserted."));
    ck_assert(!diagnostic_observed);
}
END_TEST

/** Removing the card during countdown does not abort or shorten the countdown. */
START_TEST(test_cli_sd_removal_during_countdown) {
    char output[4096];
    system_reset_guest();
    cli_init();
    mock_diag_loop_set_handler(observe_sd_launch);
    prompt_script = PROMPT_COUNTDOWN_REMOVE;
    mock_sleep_set_handler(drive_prompt);
    capture_begin();
    if (setjmp(diagnostic_escape) == 0) feed_cli("test sd\r");
    capture_end(output, sizeof(output));
    ck_assert(!reset_observed);
    ck_assert(diagnostic_observed);
    ck_assert_ptr_nonnull(strstr(output, " 1... 0"));
}
END_TEST

/** Verify failed preparation retains terminal ownership without starting a test. */
static void check_sd_prepare_failure(void) {
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert_uint_eq(swap_prepare_calls, 1);
    ck_assert(!diagnostic_observed);
    ck_assert(!reset_observed);
}

/** A failed flush must halt before removal or diagnostic launch. */
START_TEST(test_cli_sd_prepare_failure) {
    system_reset_guest();
    cli_init();
    swap_prepare_result = false;
    test_expect_fatal_message("Could not safely release the SD card.");
    test_expect_fatal_callback(check_sd_prepare_failure);
    feed_cli("test sd\r");
}
END_TEST

/** A menu-originated abort takes over and resets without returning into the menu. */
START_TEST(test_cli_sd_from_menu) {
    char output[4096];
    system_reset_guest();
    ck_assert(system_suspend());
    cli_init();
    prompt_script = PROMPT_ABORT;
    mock_sleep_set_handler(drive_prompt);
    capture_begin();
    if (setjmp(diagnostic_escape) == 0) feed_cli("test sd\r");
    capture_end(output, sizeof(output));
    ck_assert_uint_eq(swap_prepare_calls, 1);
    ck_assert(reset_observed);
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert_ptr_nonnull(strstr(output, "Remove the current card"));
}
END_TEST

/** Both plans run the complete memory test without changing local glyphs. */
START_TEST(test_memory_and_bup_plans_pass) {
    diag_session_init(&session, _i == 0 ? &diag_plan_memory : &diag_plan_bup, 1u);
    ck_assert(diag_run_iteration(&session));
    ck_assert_int_eq(session.active_status, DIAG_STATUS_PASS);
    ck_assert_mem_eq(roms_get_char_rom(video_text_mode_lower), rom_chars_e800 + 0x400, 0x400);
    ck_assert_uint_eq(mock_ram[MOCK_RAM_SIZE - 1], 0);
}
END_TEST

/** Bring-up also reports failures in either of its current memory suites. */
START_TEST(test_bup_plan_detects_memory_faults) {
    const uint32_t address = _i == 0 ? 0x12345u : ECONOPET_WB_BRAM_BASE_ADDR + 0x1abu;
    mock_spi_inject_fault(address, _i == 0 ? 0x08 : 0, _i == 0 ? 0 : 0x80);
    diag_session_init(&session, &diag_plan_bup, 1u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_ptr_nonnull(strstr(session.failure_detail, _i == 0 ? "$12345" : "$681AB"));
}
END_TEST

/** Inject real SRAM and BRAM read faults and require the exact failing location. */
START_TEST(test_memory_plan_detects_faults) {
    const uint32_t address = _i == 0 ? 0x12345u : ECONOPET_WB_BRAM_BASE_ADDR + 0x1abu;
    mock_spi_inject_fault(address, _i == 0 ? 0x08 : 0, _i == 0 ? 0 : 0x80);
    diag_session_init(&session, &diag_plan_memory, 1u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_uint_eq(session.active_suite_index, (unsigned)_i);
    ck_assert_uint_eq(session.active_case_index, 1);
    ck_assert_ptr_nonnull(strstr(session.failure_detail, _i == 0 ? "$12345" : "$681AB"));
}
END_TEST

static unsigned custom_begin_cycles;
static uint8_t last_begin_cycle_arg;
static unsigned custom_cleanup_calls;
static unsigned generated_runs;
static unsigned custom_prepare_calls;

/** Simulate configuration loading that changes display state before the runner initializes its viewport. */
static bool record_prepare(char* error_out, size_t error_size) {
    ++custom_prepare_calls;
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    display_init_local(pet_display_columns_40, DISPLAY_ATTR(DISPLAY_COLOR_BLACK, DISPLAY_COLOR_BLACK));
    if (inject_failure) {
        snprintf(error_out, error_size, "fixture setup failed");
        return false;
    }
    return true;
}

/** Record each 1-based begin_cycle invocation ordinal. */
static void record_begin_cycle(uint8_t cycle) {
    ++custom_begin_cycles;
    last_begin_cycle_arg = cycle;
    check_text(9, 21, cycle == 1u ? "1 of 2" : "2 of 2");
}

/** Count plan cleanup and optionally report a fixture teardown failure. */
static bool record_cleanup(char* const error_out, const size_t error_size) {
    ++custom_cleanup_calls;
    if (cleanup_should_fail) {
        snprintf(error_out, error_size, "fixture cleanup failed");
        return false;
    }
    return true;
}

/** Format a synthetic generated case name into caller scratch storage. */
static const char* generated_case_name(const diag_suite_t* suite, size_t index, char* buf, size_t size) {
    (void)suite;
    snprintf(buf, size, "Gen #%zu", index + 1u);
    return buf;
}

/** Execute one synthetic generated case, failing index 1 when inject_failure is set. */
static void generated_run_case(const diag_suite_t* suite, size_t index) {
    (void)suite;
    ++generated_runs;
    diag_check(!inject_failure || index != 1u, "gen fail %zu", index);
}

/** Finite diag_loop runs begin_cycle per iteration, renders generated cases, cleans up, and halts cleanly. */
START_TEST(test_finite_loop_and_generated_callbacks) {
    // Configure a 3-case generated suite with begin_cycle and cleanup hooks.
    custom_begin_cycles = 0;
    last_begin_cycle_arg = 0;
    custom_cleanup_calls = 0;
    generated_runs = 0;
    custom_prepare_calls = 0;
    const diag_suite_t gen_suite = {
        .name = "Generated Suite",
        .case_count = 3,
        .case_name = generated_case_name,
        .run_case = generated_run_case,
    };
    const diag_plan_t gen_plan = {
        .name = "gen",
        .description = "Generated fixture",
        .prepare = record_prepare,
        .begin_cycle = record_begin_cycle,
        .cleanup = record_cleanup,
        .suites = &gen_suite,
        .suite_count = 1,
    };

    // Run 2 cycles through diag_run_plan() and escape at diag_complete_halt().
    char output[1024];
    mock_diag_complete_set_handler(observe_complete_halt);
    capture_begin();
    if (setjmp(diagnostic_escape) == 0) {
        diag_run_plan(&gen_plan, 2);
    }
    capture_end(output, sizeof(output));

    // Verify lifecycle call counts, UART completion output, and the rendered completion banner.
    ck_assert(complete_observed);
    ck_assert_uint_eq(custom_prepare_calls, 1);
    ck_assert_uint_eq(custom_begin_cycles, 2);
    ck_assert_uint_eq(last_begin_cycle_arg, 2);
    ck_assert_uint_eq(generated_runs, 6);
    ck_assert_uint_eq(custom_cleanup_calls, 1);
    ck_assert_ptr_nonnull(strstr(output, "DIAG COMPLETE [gen] 2 cycle(s) passed"));
    check_text(3, 18, "Gen #3");
    check_text(76, 18, "OK");
    check_text(30, 19, " All Cycles Completed ");
    ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET + 19 * DIAG_COLS],
                      DISPLAY_ATTR(DISPLAY_COLOR_DARK_MAGENTA, DISPLAY_COLOR_BLACK));
    ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET + 19 * DIAG_COLS + 30],
                      DISPLAY_ATTR(DISPLAY_COLOR_MAGENTA, DISPLAY_COLOR_BLACK));
    ck_assert_uint_eq(system_state.video_char_buffer[19 * DIAG_COLS],
                      system_state.video_char_buffer[20 * DIAG_COLS + 1]);
    check_banner(DIAG_COLS - (sizeof("Time: 00:00:00 ") - 1), "Time: 00:00:00 ");
    check_text(9, 21, "2 of 2");
    check_progress(21, 20, DISPLAY_COLOR_MAGENTA, " 100%");
    check_progress(22, 20, DISPLAY_COLOR_LIGHT_CYAN, " 100%");
    check_progress(23, 20, DISPLAY_COLOR_YELLOW, " 100%");
}
END_TEST

/** Verify setup failures stop before cycles or cleanup run. */
static void check_terminal_prepare_failure(void) {
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert(!test_fatal_halt_called());
    ck_assert_uint_eq(custom_prepare_calls, 1);
    ck_assert_uint_eq(custom_cleanup_calls, 0);
    ck_assert_uint_eq(custom_begin_cycles, 0);
    ck_assert_uint_eq(generated_runs, 0);
}

/** A failed prepare result goes directly to fatal reporting. */
START_TEST(test_terminal_prepare_failure) {
    custom_prepare_calls = 0;
    custom_cleanup_calls = 0;
    custom_begin_cycles = 0;
    generated_runs = 0;
    inject_failure = true;
    const diag_suite_t gen_suite = {
        .name = "Generated Suite",
        .case_count = 1,
        .case_name = generated_case_name,
        .run_case = generated_run_case,
    };
    const diag_plan_t gen_plan = {
        .name = "gen",
        .description = "Preparation failure fixture",
        .prepare = record_prepare,
        .begin_cycle = record_begin_cycle,
        .cleanup = record_cleanup,
        .suites = &gen_suite,
        .suite_count = 1,
    };
    test_expect_fatal_message("DIAG FAIL [gen] preparation: fixture setup failed");
    test_expect_fatal_callback(check_terminal_prepare_failure);
    diag_run_plan(&gen_plan, 2);
}
END_TEST

#define TEST_TARGET_PHASE 5u
#define TEST_TARGET_SLOT 2u
#define TEST_DRIVE_POLL_LIMIT 16u

/** Resolve each wire field using the active PET display geometry. */
static uint16_t address(const uint8_t offset) {
    return diag_target_mailbox_address() + offset;
}

/** Encode a little-endian pair without depending on the host structure layout. */
static void mailbox_word(const uint8_t offset, const uint16_t value) {
    mock_ram[address(offset)] = (uint8_t)value;
    mock_ram[address(offset + 1u)] = (uint8_t)(value >> 8);
}

/** Publish one immutable target snapshot after the previous publication was consumed. */
static void publish_target(const uint8_t cycle, const uint16_t completed, const uint8_t state,
                           const uint8_t phase, const uint8_t slot) {
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_PUBLISHED)],
                      mock_ram[address(TARGET_DIAG_OFF_CONSUMED)]);
    mock_ram[address(TARGET_DIAG_OFF_VERSION)] = TARGET_DIAG_VERSION;
    mock_ram[address(TARGET_DIAG_OFF_ACK)] = cycle;
    mock_ram[address(TARGET_DIAG_OFF_STATE)] = state;
    mailbox_word(TARGET_DIAG_OFF_COMPLETED_LO, completed);
    mock_ram[address(TARGET_DIAG_OFF_PHASE)] = phase;
    mock_ram[address(TARGET_DIAG_OFF_SLOT)] = slot;
    ++mock_ram[address(TARGET_DIAG_OFF_PUBLISHED)];
}

static unsigned mailbox_payload_reads;

/** Count payload copies while checking ownership before acknowledgement. */
static void observe_immutable_mailbox(const uint32_t addr) {
    if (addr == diag_target_mailbox_address()) {
        ++mailbox_payload_reads;
        ck_assert_uint_ne(mock_ram[address(TARGET_DIAG_OFF_PUBLISHED)],
                          mock_ram[address(TARGET_DIAG_OFF_CONSUMED)]);
    }
}

/** Poll a target case inside an armed diagnostic session. */
static void run_target_case(const diag_suite_t* suite, size_t index) {
    const diag_target_runner_t* const runner = suite->context;
    diag_target_await_case(runner, index);
}

/** A publication is copied once, acknowledged immediately, and retained until the next publication. */
START_TEST(test_mailbox_immutable_read_ack_and_cache) {
    system_state.pet_display_columns = _i == 0 ? pet_display_columns_40 : pet_display_columns_80;
    mock_ram[TARGET_DIAG_PET_LINE_LENGTH] =
        _i == 0 ? TARGET_DIAG_COLUMNS_40 : TARGET_DIAG_COLUMNS_80;
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    publish_target(1u, 1u, TARGET_DIAG_STATE_PASSED, TEST_TARGET_PHASE, TEST_TARGET_SLOT);
    mailbox_payload_reads = 0u;
    diag_target_snapshot_t snap = {0};
    mock_spi_read_set_observer(observe_immutable_mailbox);
    ck_assert(diag_target_read_mailbox(&snap));
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_CONSUMED)], snap.seq);
    ck_assert_uint_eq(mailbox_payload_reads, 1u);
    ck_assert_uint_eq(snap.completed, 1u);
    ck_assert_uint_eq(snap.command_ack, 1u);

    // A target may prepare its next payload after acknowledgement without invalidating the host cache.
    mock_ram[address(TARGET_DIAG_OFF_PHASE)] = TARGET_DIAG_PHASE_NONE;
    ck_assert(diag_target_read_mailbox(&snap));
    mock_spi_read_set_observer(NULL);
    ck_assert_uint_eq(mailbox_payload_reads, 1u);
    ck_assert_uint_eq(snap.phase, TEST_TARGET_PHASE);
    ck_assert_uint_eq(snap.slot, TEST_TARGET_SLOT);
}
END_TEST

/** The local 80-column diagnostic UI must not move a target still running in 40-column mode. */
START_TEST(test_target_mailbox_survives_local_display_width) {
    system_state.pet_display_columns = pet_display_columns_40;
    mock_ram[TARGET_DIAG_PET_LINE_LENGTH] = TARGET_DIAG_COLUMNS_40;
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    publish_target(1u, 1u, TARGET_DIAG_STATE_PASSED, TEST_TARGET_PHASE, TEST_TARGET_SLOT);
    const diag_target_runner_t runner = {
        .total_cases = 1u,
        .case_timeout_us = 1000u,
    };
    const diag_suite_t target_suite = {
        .name = "Target",
        .case_count = 1u,
        .context = &runner,
        .case_name = generated_case_name,
        .run_case = run_target_case,
    };
    const diag_plan_t target_plan = {
        .name = "target",
        .suites = &target_suite,
        .suite_count = 1u,
    };
    diag_session_init(&session, &target_plan, 1u);
    ck_assert_int_eq(system_state.pet_display_columns, pet_display_columns_80);
    ck_assert_uint_eq(diag_target_mailbox_address(), TARGET_DIAG_MAILBOX_40_ADDR);
    ck_assert(diag_run_iteration(&session));
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_CONSUMED)], 1u);
}
END_TEST

/** Model a corrupt producer changing its publication identity before the payload copy. */
static void corrupt_publication(const uint32_t addr) {
    if (addr == diag_target_mailbox_address()) ++mock_ram[address(TARGET_DIAG_OFF_PUBLISHED)];
}

/** Empty or invalid publications leave output and consumption untouched. */
START_TEST(test_mailbox_empty_or_invalid_preserves_output) {
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    if (_i != 0) {
        publish_target(1u, 1u, TARGET_DIAG_STATE_PASSED, TEST_TARGET_PHASE, TEST_TARGET_SLOT);
        if (_i == 1 || _i == 2)
            mock_ram[address(_i == 1 ? TARGET_DIAG_OFF_VERSION : TARGET_DIAG_OFF_STATE)] = UINT8_MAX;
        if (_i == 3) mock_spi_read_set_observer(corrupt_publication);
    }
    diag_target_snapshot_t snap;
    memset(&snap, 0x5a, sizeof(snap));
    const diag_target_snapshot_t original = snap;
    ck_assert(!diag_target_read_mailbox(&snap));
    mock_spi_read_set_observer(NULL);
    ck_assert_mem_eq(&snap, &original, sizeof(snap));
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_CONSUMED)], 0u);
}
END_TEST

/** Equality-based publication ownership accepts both $FF and wrapped $00 snapshots. */
START_TEST(test_mailbox_publication_wrap) {
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    mock_ram[address(TARGET_DIAG_OFF_PUBLISHED)] = UINT8_MAX - 1u;
    mock_ram[address(TARGET_DIAG_OFF_CONSUMED)] = UINT8_MAX - 1u;
    publish_target(1u, 1u, TARGET_DIAG_STATE_RUNNING, TEST_TARGET_PHASE, TEST_TARGET_SLOT);
    diag_target_snapshot_t snap;
    ck_assert(diag_target_read_mailbox(&snap));
    ck_assert_uint_eq(snap.seq, UINT8_MAX);
    publish_target(1u, 2u, TARGET_DIAG_STATE_PASSED, TEST_TARGET_PHASE, TEST_TARGET_SLOT);
    ck_assert(diag_target_read_mailbox(&snap));
    ck_assert_uint_eq(snap.seq, 0u);
    ck_assert_uint_eq(snap.completed, 2u);
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_CONSUMED)], 0u);
}
END_TEST

/** Advance the polling clock without ever publishing an acceptable snapshot. */
static void stall_mailbox_acquisition(void) {
    mock_clock_advance(1000u);
}

/** Polling times out instead of accepting a PASSED state from an unverified final sample. */
START_TEST(test_target_poll_rejects_unverified_completion) {
    // Seed successful counters but invalidate the version so the runner cannot trust them.
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    publish_target(1u, 1u, TARGET_DIAG_STATE_PASSED, TEST_TARGET_PHASE, TEST_TARGET_SLOT);
    mock_ram[address(TARGET_DIAG_OFF_VERSION)] = UINT8_MAX;
    const diag_target_runner_t runner = {
        .total_cases = 1u,
        .case_timeout_us = 1000u,
        .service = stall_mailbox_acquisition,
    };
    const diag_suite_t target_suite = {
        .name = "Target",
        .case_count = 1u,
        .context = &runner,
        .case_name = generated_case_name,
        .run_case = run_target_case,
    };
    const diag_plan_t target_plan = {
        .name = "target",
        .description = "Unverified completion fixture",
        .suites = &target_suite,
        .suite_count = 1u,
    };

    // Poll through the real runner and require a timeout without trusting any sampled fields.
    diag_session_init(&session, &target_plan, 1u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_str_eq(session.failure_detail, "target timeout waiting for case 1 (no consistent mailbox snapshot)");
}
END_TEST

static unsigned regression_polls;

/** Model a faulty target restarting its completed counter without completing another check. */
static void regress_target_progress(void) {
    ++regression_polls;
    ck_assert_msg(regression_polls < 20u, "regressing target renewed its deadline indefinitely");
    mock_clock_advance(100u);
    const uint16_t completed = regression_polls & 1u;
    publish_target(1u, completed, TARGET_DIAG_STATE_RUNNING,
                   completed == 0u ? TARGET_DIAG_PHASE_NONE : TEST_TARGET_PHASE,
                   completed == 0u ? TARGET_DIAG_SLOT_NONE : TEST_TARGET_SLOT);
}

/** A counter regression must not let a finite run poll indefinitely. */
START_TEST(test_target_poll_rejects_regressing_progress) {
    regression_polls = 0;
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    const diag_target_runner_t runner = {
        .total_cases = 3u,
        .case_timeout_us = 1000u,
        .service = regress_target_progress,
    };
    const diag_suite_t target_suite = {
        .name = "Target",
        .case_count = 2u,
        .context = &runner,
        .case_name = generated_case_name,
        .run_case = run_target_case,
    };
    const diag_plan_t target_plan = {
        .name = "target",
        .description = "Regressing progress fixture",
        .suites = &target_suite,
        .suite_count = 1u,
    };
    diag_session_init(&session, &target_plan, 1u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_str_eq(session.failure_detail, "target check count regressed from 1 to 0");
}
END_TEST

static bool target_restart_between_cases;

/** Publish progress, optionally restarting between await calls before publishing final success. */
static void restart_between_target_cases(void) {
    ++regression_polls;
    ck_assert_uint_le(regression_polls, 3u);
    mock_clock_advance(100u);
    const uint8_t completed = regression_polls == 1u ? 1u :
                              regression_polls == 2u && target_restart_between_cases ? 0u : 2u;
    // Retain the final immutable snapshot across remaining awaits within this cycle.
    if (mock_ram[address(TARGET_DIAG_OFF_STATE)] == TARGET_DIAG_STATE_PASSED &&
        mock_ram[address(TARGET_DIAG_OFF_ACK)] == mock_ram[address(TARGET_DIAG_OFF_REQUEST)]) return;
    publish_target(mock_ram[address(TARGET_DIAG_OFF_REQUEST)], completed,
                   completed == 2u ? TARGET_DIAG_STATE_PASSED : TARGET_DIAG_STATE_RUNNING,
                   completed == 0u ? TARGET_DIAG_PHASE_NONE : TEST_TARGET_PHASE,
                   completed == 0u ? TARGET_DIAG_SLOT_NONE : TEST_TARGET_SLOT);
}

/** Arm a fresh target cycle and restart the fixture's target progress script. */
static void begin_target_progress_cycle(uint8_t cycle) {
    regression_polls = 0u;
    diag_target_begin_cycle(cycle);
}

/** Progress history spans case awaits, rather than accepting a restarted target as a new baseline. */
START_TEST(test_target_poll_retains_progress_between_cases) {
    target_restart_between_cases = _i == 0;
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    const diag_target_runner_t runner = {
        .total_cases = 2u,
        .case_timeout_us = 1000u,
        .service = restart_between_target_cases,
    };
    const diag_suite_t target_suite = {
        .name = "Target",
        .case_count = 2u,
        .context = &runner,
        .case_name = generated_case_name,
        .run_case = run_target_case,
    };
    const diag_plan_t target_plan = {
        .name = "target",
        .description = "Cross-case restart fixture",
        .begin_cycle = begin_target_progress_cycle,
        .suites = &target_suite,
        .suite_count = 1u,
    };
    diag_session_init(&session, &target_plan, 2u);
    if (target_restart_between_cases) {
        ck_assert(!diag_run_iteration(&session));
        ck_assert_str_eq(session.failure_detail, "target check count regressed from 1 to 0");
        ck_assert_uint_eq(session.active_case_index, 1u);
    } else {
        ck_assert(diag_run_iteration(&session));
        ck_assert(diag_run_iteration(&session));
        ck_assert_uint_eq(session.iteration, 2u);
    }
}
END_TEST

static uint16_t target_catalog_ordinal;
static unsigned target_failure_formats;

/** Validate fixed catalog coordinates and record which target check the host validates. */
static bool verify_target_catalog(const diag_target_snapshot_t* snap, uint16_t ordinal,
                                  char* out, size_t out_size) {
    target_catalog_ordinal = ordinal;
    if (snap->phase != TEST_TARGET_PHASE || snap->slot != TEST_TARGET_SLOT) {
        snprintf(out, out_size, "target catalog drift");
        return false;
    }
    return true;
}

/** Exercise the plan-specific failure formatter using independently seeded mismatch bytes. */
static void format_target_fixture_failure(const diag_target_snapshot_t* snap, char* out, size_t out_size) {
    ++target_failure_formats;
    ck_assert_uint_eq(snap->expected, 0x55u);
    ck_assert_uint_eq(snap->actual, 0x54u);
    snprintf(out, out_size, "target fixture mismatch");
}

/** Cycle-local completed counts support the full 255-cycle budget without 16-bit cumulative overflow. */
START_TEST(test_target_max_cycle_255_validation) {
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_plan_drive.begin_cycle(UINT8_MAX);
    publish_target(UINT8_MAX, _i == 0 ? DT_TOTAL_CASES : DT_TOTAL_CASES - 1u,
                   TARGET_DIAG_STATE_PASSED, TEST_TARGET_PHASE, TEST_TARGET_SLOT);
    target_catalog_ordinal = UINT16_MAX;
    const diag_target_runner_t runner = {
        .total_cases = DT_TOTAL_CASES,
        .case_timeout_us = 1000u,
        .verify_snapshot = verify_target_catalog,
    };
    const diag_suite_t target_suite = {
        .name = "Target",
        .case_count = 1u,
        .context = &runner,
        .case_name = generated_case_name,
        .run_case = run_target_case,
    };
    const diag_plan_t target_plan = {
        .name = "target",
        .suites = &target_suite,
        .suite_count = 1u,
    };
    diag_session_init(&session, &target_plan, 1u);
    if (_i == 0) {
        ck_assert(diag_run_iteration(&session));
        diag_target_snapshot_t snap;
        ck_assert(diag_target_read_mailbox(&snap));
        ck_assert_uint_eq(snap.completed, DT_TOTAL_CASES);
        ck_assert_uint_eq(snap.command_ack, UINT8_MAX);
        ck_assert_uint_eq(target_catalog_ordinal, DT_TOTAL_CASES - 1u);
    } else {
        ck_assert(!diag_run_iteration(&session));
        ck_assert_ptr_nonnull(strstr(session.failure_detail, "target check count mismatch"));
        ck_assert_uint_eq(target_catalog_ordinal, UINT16_MAX);
        ck_assert_int_eq(get_cpu(), CPU_HALT);
    }
}
END_TEST

static unsigned command_ack_polls;

/** Leave one stale acknowledged cycle visible, then accept and publish the current request. */
static void accept_current_cycle(void) {
    ++command_ack_polls;
    ck_assert_uint_le(command_ack_polls, 2u);
    mock_clock_advance(100u);
    if (command_ack_polls == 2u) {
        publish_target(2u, 2u, TARGET_DIAG_STATE_PASSED, TEST_TARGET_PHASE, TEST_TARGET_SLOT);
    }
}

/** A previous-cycle snapshot cannot satisfy the first await after a fresh cycle command. */
START_TEST(test_target_waits_for_current_command_ack) {
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    publish_target(1u, 2u, TARGET_DIAG_STATE_PASSED, TEST_TARGET_PHASE, TEST_TARGET_SLOT);
    diag_target_begin_cycle(2u);
    command_ack_polls = 0u;
    const diag_target_runner_t runner = {
        .total_cases = 2u,
        .case_timeout_us = 1000u,
        .service = accept_current_cycle,
    };
    const diag_suite_t target_suite = {
        .name = "Target",
        .case_count = 1u,
        .context = &runner,
        .case_name = generated_case_name,
        .run_case = run_target_case,
    };
    const diag_plan_t target_plan = {
        .name = "target",
        .suites = &target_suite,
        .suite_count = 1u,
    };
    diag_session_init(&session, &target_plan, 1u);
    ck_assert(diag_run_iteration(&session));
    ck_assert_uint_eq(command_ack_polls, 2u);
    diag_target_snapshot_t snap;
    ck_assert(diag_target_read_mailbox(&snap));
    ck_assert_uint_eq(snap.command_ack, 2u);
    ck_assert_uint_eq(snap.completed, 2u);
}
END_TEST

/** Attribute failure to the uncompleted case and reject drift or inconsistent terminal counts. */
START_TEST(test_target_failure_attribution_and_catalog_validation) {
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    target_catalog_ordinal = UINT16_MAX;
    target_failure_formats = 0u;
    const uint8_t state =
        _i == 2 ? TARGET_DIAG_STATE_PASSED :
        _i == 1 || _i == 4 ? TARGET_DIAG_STATE_RUNNING : TARGET_DIAG_STATE_FAILED;
    publish_target(1u, _i == 3 ? 0u : _i == 4 ? 3u : 1u, state,
                   TEST_TARGET_PHASE, _i == 1 ? TEST_TARGET_SLOT + 1u : TEST_TARGET_SLOT);
    mock_ram[address(TARGET_DIAG_OFF_DETAIL_ID)] = 7u;
    mock_ram[address(TARGET_DIAG_OFF_EXPECTED)] = 0x55u;
    mock_ram[address(TARGET_DIAG_OFF_ACTUAL)] = 0x54u;
    mock_ram[address(TARGET_DIAG_OFF_OFFSET_LO)] = 2u;
    const diag_target_runner_t runner = {
        .total_cases = 2u,
        .case_timeout_us = 1000u,
        .verify_snapshot = verify_target_catalog,
        .format_failure = _i == 3 ? NULL : format_target_fixture_failure,
    };
    const diag_suite_t target_suite = {
        .name = "Target",
        .case_count = 2u,
        .context = &runner,
        .case_name = generated_case_name,
        .run_case = run_target_case,
    };
    const diag_plan_t target_plan = {
        .name = "target",
        .description = "Failure attribution and catalog fixture",
        .suites = &target_suite,
        .suite_count = 1u,
    };
    const char* const failures[] = {
        "target fixture mismatch",
        "target catalog drift",
        "target check count mismatch (expected 2, got 1)",
        "detail 7 at +2: expected $55, got $54",
        "target check count mismatch (expected 2, got 3)",
    };
    diag_session_init(&session, &target_plan, 1u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_str_eq(session.failure_detail, failures[_i]);
    ck_assert_uint_eq(session.active_case_index, _i == 0 ? 1u : 0u);
    ck_assert_uint_eq(target_failure_formats, _i == 0 ? 1u : 0u);
    ck_assert_uint_eq(target_catalog_ordinal, _i == 0 ? 1u : _i == 2 || _i == 4 ? UINT16_MAX : 0u);
}
END_TEST

/** Verify command rejection preserves the outstanding request and target-owned acknowledgement. */
static void check_pending_cycle_unchanged(void) {
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_REQUEST)], 1u);
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_ACK)], 0u);
}

/** A second cycle request cannot overwrite the command the target has not acknowledged. */
START_TEST(test_target_rejects_pending_cycle_command) {
    diag_target_begin_cycle(1u);
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_REQUEST)], 1u);
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_ACK)], 0u);
    test_expect_fatal_message("target cycle command still pending");
    test_expect_fatal_callback(check_pending_cycle_unchanged);
    diag_target_begin_cycle(2u);
}
END_TEST

/** Shared drive catalog resolves all 565 cases and polls the screen-tail mailbox cleanly. */
START_TEST(test_drive_catalog_and_target_mailbox) {
    // Walk every suite and case in diag_plan_drive, verifying valid coordinates and bounded labels.
    size_t total = 0;
    char name[DIAG_CASE_NAME_MAX];
    for (size_t s = 0; s < diag_plan_drive.suite_count; ++s) {
        const diag_suite_t* const suite = &diag_plan_drive.suites[s];
        for (size_t c = 0; c < suite->case_count; ++c) {
            diag_drive_case_t desc;
            diag_drive_resolve_case(s, c, &desc);
            ck_assert_uint_lt(desc.phase, DT_PHASE_COUNT);
            ck_assert_uint_lt(desc.slot, DT_SLOT_COUNT);
            const char* const formatted = suite->case_name(suite, c, name, sizeof(name));
            ck_assert_ptr_nonnull(formatted);
            ck_assert_uint_gt(strlen(formatted), 0);
            ck_assert_uint_lt(strlen(formatted), DIAG_COLS - 10u);
            ++total;
        }
    }
    ck_assert_uint_eq(total, DT_TOTAL_CASES);

    // Spot-check representative generated case coordinates across suites.
    diag_drive_case_t desc;
    diag_drive_resolve_case(1, 34, &desc); // Slot 2 (U9/D0), step 0 (Empty Directory)
    ck_assert_uint_eq(desc.phase, DT_PHASE_EMPTY_DIR);
    ck_assert_uint_eq(desc.device, 9);
    ck_assert_uint_eq(desc.drive, 0);

    diag_drive_resolve_case(7, DT_SUITE_MAINT_COUNT - 1u, &desc); // Final D82 zone retention
    ck_assert_uint_eq(desc.phase, DT_PHASE_GEOM_RET);
    ck_assert_uint_eq(desc.device, 10);
    ck_assert_uint_eq(desc.track, 154);
    ck_assert_uint_eq(desc.sector, 22);

    diag_drive_resolve_case(8, DT_REP_SLOT_COUNT * DT_DOS_PRE_STEPS_PER_REP, &desc); // Direct # Modes on U8/D0
    ck_assert_uint_eq(desc.phase, DT_PHASE_DIRECT_MODES);
    ck_assert_uint_eq(desc.device, 8);
    ck_assert_uint_eq(desc.drive, 0);

    diag_drive_resolve_case(8, DT_REP_SLOT_COUNT * DT_DOS_EXT_STEPS_PER_REP, &desc); // 24-channel # pressure on U8/D0
    ck_assert_uint_eq(desc.phase, DT_PHASE_BUS_24CH);
    ck_assert_uint_eq(desc.device, 8);
    ck_assert_uint_eq(desc.drive, 0);

    diag_drive_resolve_case(8, DT_SUITE_DOS_EXT_COUNT - 1u, &desc); // 3-peer destructive isolation on U10/D0
    ck_assert_uint_eq(desc.phase, DT_PHASE_PEER_DESTRUCT);
    ck_assert_uint_eq(desc.device, 10);
    ck_assert_uint_eq(desc.drive, 0);

    diag_drive_resolve_case(9, DT_SUITE_REL_KERNAL_COUNT - 1u, &desc); // ROM 4 KERNAL I/O on U10/D0
    ck_assert_uint_eq(desc.phase, DT_PHASE_KERNAL_IO);
    ck_assert_uint_eq(desc.device, 10);
    ck_assert_uint_eq(desc.drive, 0);

    diag_drive_case_t final_desc;
    diag_drive_resolve_case(10, diag_plan_drive.suites[10].case_count - 1u, &final_desc);
    ck_assert_uint_eq(final_desc.device, 11);
    ck_assert_uint_eq(final_desc.drive, 1);
    diag_drive_case_t fail_desc;
    diag_drive_resolve_case(1, 34, &fail_desc);

    // Exercise a passing 565-case pass using one retained publication.
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    publish_target(1u, DT_TOTAL_CASES, TARGET_DIAG_STATE_PASSED,
                   final_desc.phase, final_desc.slot);

    const diag_plan_t mailbox_plan = {
        .name = "drive",
        .description = diag_plan_drive.description,
        .suites = diag_plan_drive.suites,
        .suite_count = diag_plan_drive.suite_count,
    };
    diag_session_init(&session, &mailbox_plan, 1u);
    ck_assert(diag_run_iteration(&session));
    ck_assert_int_eq(session.active_status, DIAG_STATUS_PASS);

    // A second accepted cycle resets its cycle-local counter cleanly.
    diag_target_begin_cycle(2u);
    publish_target(2u, DT_TOTAL_CASES, TARGET_DIAG_STATE_PASSED,
                   final_desc.phase, final_desc.slot);
    diag_session_init(&session, &mailbox_plan, 1u);
    ck_assert(diag_run_iteration(&session));
    diag_target_snapshot_t second_cycle;
    ck_assert(diag_target_read_mailbox(&second_cycle));
    ck_assert_uint_eq(second_cycle.completed, DT_TOTAL_CASES);
    ck_assert_uint_eq(second_cycle.command_ack, 2u);

    // Simulate Test #43 (ordinal 42: Single-Drive Smoke index 34 = Empty Directory U9/D0) failing.
    diag_target_begin_cycle(1u);
    diag_session_init(&session, &mailbox_plan, 1u);
    publish_target(1u, 42u, TARGET_DIAG_STATE_FAILED, fail_desc.phase, fail_desc.slot);
    mock_ram[address(TARGET_DIAG_OFF_DETAIL_ID)] = DT_ERR_STATUS_BYTE;
    mock_ram[address(TARGET_DIAG_OFF_EXPECTED)] = 0x31u;
    mock_ram[address(TARGET_DIAG_OFF_ACTUAL)] = 0x30u;
    mock_ram[address(TARGET_DIAG_OFF_AUX0)] = 0u;
    mock_ram[address(TARGET_DIAG_OFF_AUX1)] = 0u;
    mailbox_word(TARGET_DIAG_OFF_OFFSET_LO, 13u);

    ck_assert(!diag_run_iteration(&session));
    ck_assert_ptr_nonnull(strstr(session.failure_summary, "Empty Directory (U9/D0 8050)"));
    ck_assert_str_eq(session.failure_detail, "status byte at +13: expected $31, got $30");

    // Detect mailbox (phase, slot) drift and surplus completion counts.
    diag_target_begin_cycle(1u);
    diag_session_init(&session, &mailbox_plan, 1u);
    publish_target(1u, 42u, TARGET_DIAG_STATE_FAILED,
                   fail_desc.phase, (uint8_t)(fail_desc.slot ^ 1u));
    ck_assert(!diag_run_iteration(&session));
    ck_assert_ptr_nonnull(strstr(session.failure_detail, "mailbox drift at check #43"));

    // Preserve actual drive/unit details when dual-drive or 4-unit checks fail off their nominal slot.
    const uint16_t dual_dir_ord = 444u + 14u;
    diag_target_begin_cycle(1u);
    diag_session_init(&session, &mailbox_plan, 1u);
    publish_target(1u, dual_dir_ord, TARGET_DIAG_STATE_FAILED, DT_PHASE_DIR_DUAL, 1u);
    mock_ram[address(TARGET_DIAG_OFF_DETAIL_ID)] = DT_ERR_DIR_BYTE;
    mock_ram[address(TARGET_DIAG_OFF_EXPECTED)] = 0x01u;
    mock_ram[address(TARGET_DIAG_OFF_ACTUAL)] = 0x00u;
    mailbox_word(TARGET_DIAG_OFF_OFFSET_LO, 68u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_str_eq(session.failure_detail, "U8/D1 directory stream byte at +68: expected $01, got $00");

    const uint16_t peer_iso_ord = 444u + DT_SUITE_DOS_EXT_COUNT - 1u;
    diag_target_begin_cycle(1u);
    diag_session_init(&session, &mailbox_plan, 1u);
    publish_target(1u, peer_iso_ord, TARGET_DIAG_STATE_FAILED, DT_PHASE_PEER_DESTRUCT, 0u);
    mock_ram[address(TARGET_DIAG_OFF_DETAIL_ID)] = DT_ERR_ISO_READBACK;
    mock_ram[address(TARGET_DIAG_OFF_EXPECTED)] = 0x18u;
    mock_ram[address(TARGET_DIAG_OFF_ACTUAL)] = 0xffu;
    mailbox_word(TARGET_DIAG_OFF_OFFSET_LO, 253u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_str_eq(session.failure_detail, "U8/D0 isolation readback at +253: expected $18, got $FF");

    diag_target_begin_cycle(1u);
    diag_session_init(&session, &mailbox_plan, 1u);
    publish_target(1u, DT_TOTAL_CASES + 1u, TARGET_DIAG_STATE_PASSED,
                   final_desc.phase, final_desc.slot);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_ptr_nonnull(strstr(session.failure_detail, "target check count mismatch (expected 565, got 566)"));
}
END_TEST

static unsigned slow_duplicate_reads;

/** Cross-copy source errors survive validation, but success and unrelated slots/phases remain strict. */
START_TEST(test_drive_cross_copy_source_failure) {
    const unsigned scenario = (unsigned)_i % 4u;
    const unsigned source = (unsigned)_i / 4u;
    const uint16_t copy_ordinal = DT_SUITE_FORMAT_COUNT + DT_SUITE_SMOKE_COUNT + DT_SUITE_ISOLATION_COUNT + source;
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    const uint16_t completed = copy_ordinal + (scenario == 1 ? 1u : 0u);
    publish_target(1u, completed,
                   scenario == 1 ? TARGET_DIAG_STATE_RUNNING : TARGET_DIAG_STATE_FAILED,
                   scenario == 3 ? DT_PHASE_CROSS_CONCAT : DT_PHASE_CROSS_COPY,
                   scenario == 2 ? 2u : (uint8_t)source);
    mock_ram[address(TARGET_DIAG_OFF_DETAIL_ID)] = DT_ERR_COPY_SOURCE;
    mock_ram[address(TARGET_DIAG_OFF_EXPECTED)] = 0x55u;
    mock_ram[address(TARGET_DIAG_OFF_ACTUAL)] = 0x54u;

    const diag_plan_t copy_plan = {
        .name = "drive",
        .suites = &diag_plan_drive.suites[3],
        .suite_count = 1,
    };
    diag_session_init(&session, &copy_plan, 1u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_ptr_nonnull(
        strstr(session.failure_detail, scenario == 0 ? dt_detail_hdmi_names[DT_ERR_COPY_SOURCE] : "mailbox drift"));
}
END_TEST

/** Independently specified suite boundaries from the target's run_pass() execution order. */
static const struct {
    uint16_t ordinal;
    uint8_t phase;
    uint8_t slot;
} suite_first_cases[] = {
    {0, DT_PHASE_FULL_FORMAT, 0},     {8, DT_PHASE_EMPTY_DIR, 0},      {144, DT_PHASE_UNIT_ISO, 0},
    {164, DT_PHASE_CROSS_COPY, 1},    {208, DT_PHASE_MULTI_SEQ, 0},    {216, DT_PHASE_REL_2B, 0},
    {273, DT_PHASE_RAW_BLOCK, 0},     {281, DT_PHASE_SEQ_BOUNDARY, 0}, {444, DT_PHASE_PARSER_SYNTAX, 0},
    {515, DT_PHASE_REL_STREAM, 0},    {533, DT_PHASE_DUP_SEED, 0},
};

static size_t boundary_suite_index;
static unsigned boundary_reads;

/** Hold the target at a suite boundary for one poll, then complete its first check. */
static void advance_suite_boundary(uint32_t addr) {
    if (addr != address(TARGET_DIAG_OFF_PUBLISHED)) {
        return;
    }
    ++boundary_reads;
    ck_assert_uint_le(boundary_reads, 2u);
    if (boundary_reads == 1u) {
        return;
    }
    const uint16_t completed = suite_first_cases[boundary_suite_index].ordinal + 1u;
    publish_target(1u, completed, TARGET_DIAG_STATE_RUNNING,
                   suite_first_cases[boundary_suite_index].phase,
                   suite_first_cases[boundary_suite_index].slot);
}

/** Derived offsets wait for the exact target check and decode every first/preceding-last boundary. */
START_TEST(test_drive_suite_boundaries) {
    boundary_suite_index = (size_t)_i;
    boundary_reads = 0;
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    const uint16_t completed = suite_first_cases[boundary_suite_index].ordinal;
    // Last case coordinates are independent of the decoder and suite counts under test.
    static const uint8_t preceding_phases[] = {
        TARGET_DIAG_PHASE_NONE, DT_PHASE_FULL_FORMAT,   DT_PHASE_USR_STREAM,    DT_PHASE_DRIVE_ISO,
        DT_PHASE_CONCAT_PEER,   DT_PHASE_MULTI_SEQ,     DT_PHASE_REL_SIDE_NEXT, DT_PHASE_RAW_BLOCK,
        DT_PHASE_GEOM_RET,      DT_PHASE_PEER_DESTRUCT, DT_PHASE_KERNAL_IO,
    };
    static const uint8_t preceding_slots[] = {TARGET_DIAG_SLOT_NONE, 7, 7, 7, 7, 7, 4, 7, 4, 4, 4};
    publish_target(1u, completed, TARGET_DIAG_STATE_RUNNING,
                   preceding_phases[boundary_suite_index], preceding_slots[boundary_suite_index]);
    diag_suite_t boundary_suite = diag_plan_drive.suites[boundary_suite_index];
    boundary_suite.case_count = 1;
    const diag_plan_t boundary_plan = {
        .name = "drive",
        .suites = &boundary_suite,
        .suite_count = 1,
    };
    diag_session_init(&session, &boundary_plan, 1u);
    mock_spi_read_set_observer(advance_suite_boundary);
    ck_assert(diag_run_iteration(&session));
    mock_spi_read_set_observer(NULL);
    ck_assert_uint_eq(boundary_reads, 2u);
}
END_TEST

/** Simulate a 60-second duplicate step completing well past 30s, then stalling past 240s. */
static void advance_slow_d82_duplicate(uint32_t addr) {
    if (addr != address(TARGET_DIAG_OFF_PUBLISHED)) {
        return;
    }
    ++slow_duplicate_reads;
    ck_assert_uint_le(slow_duplicate_reads, TEST_DRIVE_POLL_LIMIT);

    // Advance 20s per publication sample, completing the first duplicate case at 60s.
    mock_clock_advance(UINT64_C(20000000));
    if (slow_duplicate_reads == 3u) {
        const uint16_t dup_first = (uint16_t)(DT_TOTAL_CASES - DT_SUITE_DUPLICATE_COUNT + 1u);
        diag_drive_case_t dup0_desc;
        diag_drive_resolve_case(10, 0, &dup0_desc);
        publish_target(1u, dup_first, TARGET_DIAG_STATE_RUNNING, dup0_desc.phase, dup0_desc.slot);
    }
}

/** Long-running 8250 D82 duplicate cases (>30s) succeed within the 240s backstop, while >240s stalls fail. */
START_TEST(test_drive_d82_duplicate_timeout_budget) {
    // Seed the mailbox at the end of suite 9 so suite 10 begins waiting on the first duplicate step.
    const uint16_t dup_base = (uint16_t)(DT_TOTAL_CASES - DT_SUITE_DUPLICATE_COUNT);
    diag_drive_case_t prev_desc;
    diag_drive_resolve_case(9, DT_SUITE_REL_KERNAL_COUNT - 1u, &prev_desc);
    slow_duplicate_reads = 0;
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    publish_target(1u, dup_base, TARGET_DIAG_STATE_RUNNING, prev_desc.phase, prev_desc.slot);

    // Confirm case 0 passes after 60s and case 1 ("Duplicate Disk") times out only after 240s.
    mock_spi_read_set_observer(advance_slow_d82_duplicate);
    const diag_suite_t* const dup_suite = &diag_plan_drive.suites[10];
    const diag_plan_t dup_only_plan = {
        .name = "drive",
        .description = diag_plan_drive.description,
        .suites = dup_suite,
        .suite_count = 1,
    };
    const uint64_t started = time_us_64();
    diag_session_init(&session, &dup_only_plan, 1u);
    ck_assert(!diag_run_iteration(&session));
    mock_spi_read_set_observer(NULL);
    ck_assert_uint_ge(time_us_64() - started, DRIVE_TEST_MIN_TIMEOUT_ELAPSED_US);
    ck_assert_uint_gt(slow_duplicate_reads, 3u);
    ck_assert_ptr_nonnull(strstr(session.failure_summary, "Duplicate Disk"));
    ck_assert_ptr_nonnull(strstr(session.failure_detail, "target timeout waiting for case"));
}
END_TEST

/** Verify a case failure reaches fatal without running cleanup. */
static void check_terminal_failure(void) {
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert(!test_fatal_halt_called());
    ck_assert_uint_eq(custom_cleanup_calls, 0);
    ck_assert_uint_eq(system_state.video_char_buffer[VIDEO_COLOR_OFFSET],
                      DISPLAY_ATTR(DISPLAY_COLOR_LIGHT_GRAY, DISPLAY_COLOR_BLACK));
    check_text(75, 19, "RUN");
}

/** Verify cleanup failure reaches fatal after the cleanup hook. */
static void check_terminal_cleanup_failure(void) {
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert(!test_fatal_halt_called());
    ck_assert_uint_eq(custom_cleanup_calls, 1);
    check_text(76, 19, "OK");
}

/** The unwrapped loop routes case failures to the shared fatal endpoint. */
START_TEST(test_terminal_loop_halts) {
    custom_cleanup_calls = 0;
    inject_failure = true;
    const diag_plan_t cleanup_plan = {
        .name = "synthetic",
        .description = "Fixture plan",
        .cleanup = record_cleanup,
        .suites = suites,
        .suite_count = count_of(suites),
    };
    test_expect_fatal_message("DIAG FAIL [synthetic] iter 1 (00:00:00) Suite A / Second: expected $55, got $54");
    test_expect_fatal_callback(check_terminal_failure);
    diag_run_plan(&cleanup_plan, 1);
}
END_TEST

/** A passing diagnostic must fail visibly when its resource cleanup fails. */
START_TEST(test_terminal_loop_reports_cleanup_failure) {
    custom_cleanup_calls = 0;
    cleanup_should_fail = true;
    inject_failure = false;
    const diag_plan_t cleanup_plan = {
        .name = "synthetic",
        .description = "Fixture plan",
        .cleanup = record_cleanup,
        .suites = suites,
        .suite_count = count_of(suites),
    };
    test_expect_fatal_message("DIAG FAIL [synthetic] cleanup: fixture cleanup failed");
    test_expect_fatal_callback(check_terminal_cleanup_failure);
    diag_run_plan(&cleanup_plan, 1);
}
END_TEST

/** Handing a failed session to the terminal loop preserves its failure even when its budget is exhausted. */
START_TEST(test_terminal_loop_preserves_prior_failure) {
    custom_cleanup_calls = 0;
    cleanup_should_fail = true;
    inject_failure = true;
    const diag_plan_t cleanup_plan = {
        .name = "synthetic",
        .description = "Fixture plan",
        .cleanup = record_cleanup,
        .suites = suites,
        .suite_count = count_of(suites),
    };
    system_takeover();
    diag_session_init(&session, &cleanup_plan, _i == 0 ? 1u : 2u);
    ck_assert(!diag_run_iteration(&session));
    test_expect_fatal_message("DIAG FAIL [synthetic] iter 1");
    test_expect_fatal_callback(check_terminal_failure);
    mock_diag_complete_set_handler(observe_complete_halt);
    if (setjmp(diagnostic_escape) == 0) diag_loop(&session);
    ck_abort_msg("failed session reached the successful completion halt");
}
END_TEST

/** Reject invalid suite definitions, zero cycle counts, and iterations beyond max_cycles. */
START_TEST(test_invalid_plan_structure) {
    if (_i == 0) {
        const diag_suite_t invalid_suite = {"Empty", NULL, 0, NULL, NULL, NULL};
        const diag_plan_t invalid_plan = {
            .name = "invalid", .description = "Fixture", .suites = &invalid_suite, .suite_count = 1
        };
        test_expect_fatal_message("invalid diagnostic suite");
        diag_session_init(&session, &invalid_plan, 1u);
    } else if (_i == 1) {
        test_expect_fatal_message("diagnostic cycle count must be non-zero");
        diag_session_init(&session, &plan, 0u);
    } else {
        diag_session_init(&session, &plan, 1u);
        ck_assert(diag_run_iteration(&session));
        test_expect_fatal_message("diagnostic cycle budget exceeded");
        (void)diag_run_iteration(&session);
    }
}
END_TEST

/** Helper callback for `diag_target_prepare_pet_prg()` in `diag_test.c` to reach BASIC READY immediately. */
static void reach_ready_for_args_test(void) {
    mock_ram[0x0034u] = 0x00u;
    mock_ram[0x0035u] = 0x80u;
    mock_ram[TARGET_DIAG_PET_LINE_LENGTH] = TARGET_DIAG_COLUMNS_80 - 1u;
    mock_breakpoint_set_hit_addr(0xb3ffu);
    system_state.bp_halted = true;
}

/** Host may write ARG0..ARG3 before cycle 1 (fresh prepare) and after consuming a terminal snapshot. */
START_TEST(test_target_set_args_between_cycles) {
    // Prepare a fresh target through diag_target_prepare_pet_prg() so active_cycle == 0 is exercised
    // even when prior CK_NOFORK mailbox tests left active_cycle != 0.
    static const uint8_t ready_sig[] = {0xa9u, 0x12u, 0xa0u, 0xb3u, 0x20u, 0x1du, 0xbbu, 0x20u};
    memcpy(mock_ram + 0xb3ffu, ready_sig, sizeof(ready_sig));
    system_state.pet_display_columns = pet_display_columns_80;
    static const uint8_t stub_prg[] = {
        0x01u, 0x04u,
        0x0bu, 0x04u, 0x0au, 0x00u, 0x9eu, '1', '0', '3', '8', 0x00u, 0x00u, 0x00u,
        TARGET_DIAG_HOST_STANDALONE, 0x60u,
    };
    mock_cpu_set_run_callback(reach_ready_for_args_test);
    char error[DIAG_MESSAGE_MAX] = {0};
    ck_assert_msg(diag_target_prepare_pet_prg(stub_prg, sizeof(stub_prg), error, sizeof(error)), "%s", error);
    mock_cpu_set_run_callback(NULL);

    // Initial write before cycle 1 (active_cycle == 0).
    diag_target_set_args(0x11u, 0x22u, 0x33u, 0x44u);
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_ARG0)], 0x11u);
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_ARG1)], 0x22u);
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_ARG2)], 0x33u);
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_ARG3)], 0x44u);

    // Run cycle 1 to terminal PASSED, consume it, then update ARG0..ARG3 for cycle 2.
    diag_target_begin_cycle(1u);
    publish_target(1u, 1u, TARGET_DIAG_STATE_PASSED, 0u, 2u);
    diag_target_snapshot_t snap;
    ck_assert(diag_target_read_mailbox(&snap));
    ck_assert_uint_eq(snap.state, TARGET_DIAG_STATE_PASSED);
    diag_target_set_args(0x55u, 0x66u, 0x77u, 0x88u);
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_ARG0)], 0x55u);
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_ARG3)], 0x88u);
}
END_TEST

/** Reject mutating ARG0..ARG3 while a request is pending, post-ACK/pre-RUNNING, RUNNING, or unconsumed terminal. */
START_TEST(test_target_set_args_rejects_active_cycle) {
    memset(mock_ram + diag_target_mailbox_address(), 0, TARGET_DIAG_MAILBOX_SIZE);
    diag_target_begin_cycle(1u);
    if (_i == 0) {
        // Pending request (REQUEST != ACK).
        test_expect_fatal_message("target cycle command still pending");
        diag_target_set_args(1u, 0u, 0u, 0u);
    } else if (_i == 1) {
        // Post-ACK, pre-RUNNING (target acknowledged REQUEST but has not yet published RUNNING).
        mock_ram[address(TARGET_DIAG_OFF_ACK)] = 1u;
        test_expect_fatal_message("cannot mutate cycle arguments while target cycle is active");
        diag_target_set_args(1u, 0u, 0u, 0u);
    } else if (_i == 2) {
        // Active RUNNING cycle (consumed RUNNING snapshot).
        publish_target(1u, 0u, TARGET_DIAG_STATE_RUNNING, 0u, TARGET_DIAG_SLOT_NONE);
        diag_target_snapshot_t snap;
        ck_assert(diag_target_read_mailbox(&snap));
        test_expect_fatal_message("cannot mutate cycle arguments while target cycle is active");
        diag_target_set_args(1u, 0u, 0u, 0u);
    } else {
        // Terminal PASSED published by target but not yet consumed by host.
        publish_target(1u, 1u, TARGET_DIAG_STATE_PASSED, 0u, 2u);
        test_expect_fatal_message("target snapshot still unconsumed");
        diag_target_set_args(1u, 0u, 0u, 0u);
    }
}
END_TEST

/** Register bounded framework and actual March algorithm tests with the shared runner. */
Suite* diag_suite(void) {
    Suite* const suite = suite_create("diag");
    TCase* const tests = tcase_create("framework");
    tcase_add_checked_fixture(tests, setup, teardown);
    tcase_add_test(tests, test_iterations_and_isolated_display);
    tcase_add_test(tests, test_live_elapsed_refresh);
    tcase_add_test(tests, test_status_progress_on_failure);
    tcase_add_test(tests, test_max_cycle_budget);
    tcase_add_test(tests, test_uneven_suite_progress);
    tcase_add_test(tests, test_progress_precision);
    tcase_add_test(tests, test_long_status_values);
    tcase_add_test(tests, test_scrolling_failure_visible);
    tcase_add_test(tests, test_uart_summaries_and_elapsed);
    tcase_add_test(tests, test_first_failure_retained);
    tcase_add_test(tests, test_failure_in_second_cycle);
    tcase_add_loop_test(tests, test_bup_boot_routing, 0, 2);
    tcase_add_test(tests, test_cli_usage_preserves_ownership);
    tcase_add_test(tests, test_cli_bup_launch);
    tcase_add_loop_test(tests, test_cli_cycle_counts, 0, 5);
    tcase_add_test(tests, test_finite_loop_and_generated_callbacks);
    tcase_add_test(tests, test_cli_sd_prompt_cancel);
    tcase_add_test(tests, test_cli_sd_escape_aborts);
    tcase_add_test(tests, test_cli_sd_countdown_abort);
    tcase_add_test(tests, test_cli_sd_countdown_completes);
    tcase_add_test(tests, test_cli_sd_debounces_swap);
    tcase_add_test(tests, test_cli_sd_initially_absent);
    tcase_add_test(tests, test_cli_sd_removal_during_countdown);
    tcase_add_test(tests, test_cli_sd_from_menu);
    tcase_add_loop_test(tests, test_memory_and_bup_plans_pass, 0, 2);
    tcase_add_loop_test(tests, test_memory_plan_detects_faults, 0, 2);
    tcase_add_loop_test(tests, test_bup_plan_detects_memory_faults, 0, 2);
    suite_add_tcase(suite, tests);

    TCase* const mailbox = tcase_create("mailbox");
    tcase_add_checked_fixture(mailbox, setup, teardown);
    tcase_add_loop_test(mailbox, test_mailbox_immutable_read_ack_and_cache, 0, 2);
    tcase_add_test(mailbox, test_target_mailbox_survives_local_display_width);
    tcase_add_loop_test(mailbox, test_mailbox_empty_or_invalid_preserves_output, 0, 4);
    tcase_add_test(mailbox, test_mailbox_publication_wrap);
    tcase_add_test(mailbox, test_target_poll_rejects_unverified_completion);
    tcase_add_test(mailbox, test_drive_catalog_and_target_mailbox);
    tcase_add_loop_test(mailbox, test_drive_cross_copy_source_failure, 0, 8);
    tcase_add_test(mailbox, test_target_poll_rejects_regressing_progress);
    tcase_add_loop_test(mailbox, test_target_max_cycle_255_validation, 0, 2);
    tcase_add_test(mailbox, test_target_waits_for_current_command_ack);
    tcase_add_test(mailbox, test_target_set_args_between_cycles);
    tcase_add_loop_test(mailbox, test_target_poll_retains_progress_between_cases, 0, 2);
    tcase_add_loop_test(mailbox, test_target_failure_attribution_and_catalog_validation, 0, 5);
    suite_add_tcase(suite, mailbox);

    TCase* const scripted = tcase_create("mailbox-scripted");
    tcase_add_checked_fixture(scripted, setup, teardown);
    tcase_add_loop_test(scripted, test_drive_suite_boundaries, 0, count_of(suite_first_cases));
    tcase_add_test(scripted, test_drive_d82_duplicate_timeout_budget);
    suite_add_tcase(suite, scripted);
    return suite;
}

/** Register aborting tests with the process-isolated runner. */
Suite* diag_fatal_suite(void) {
    Suite* const suite = suite_create("diag-fatal");
    TCase* const tests = tcase_create("terminal");
    tcase_add_checked_fixture(tests, setup, teardown);
    tcase_add_test_raise_signal(tests, test_terminal_loop_halts, SIGABRT);
    tcase_add_test_raise_signal(tests, test_terminal_loop_reports_cleanup_failure, SIGABRT);
    tcase_add_test_raise_signal(tests, test_terminal_prepare_failure, SIGABRT);
    tcase_add_loop_test_raise_signal(tests, test_terminal_loop_preserves_prior_failure, SIGABRT, 0, 2);
    tcase_add_test_raise_signal(tests, test_cli_sd_prepare_failure, SIGABRT);
    tcase_add_loop_test_raise_signal(tests, test_invalid_plan_structure, SIGABRT, 0, 3);
    suite_add_tcase(suite, tests);
    TCase* const contracts = tcase_create("mailbox-contract");
    tcase_add_checked_fixture(contracts, setup, teardown);
    tcase_add_test_raise_signal(contracts, test_target_rejects_pending_cycle_command, SIGABRT);
    tcase_add_loop_test_raise_signal(contracts, test_target_set_args_rejects_active_cycle, SIGABRT, 0, 4);
    suite_add_tcase(suite, contracts);
    return suite;
}
