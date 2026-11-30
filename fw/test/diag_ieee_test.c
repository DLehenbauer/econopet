// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#define CHIPS_IMPL
#include "pch.h"
#include "diag_ieee_test.h"

#include "chips/m6502.h"

#include "breakpoint.h"
#include "cpu.h"
#include "diag/diag.h"
#include "diag/ieee.h"
#include "diag/ieee_worker_abi.h"
#include "diag/log/log.h"
#include "driver.h"
#include "ieee/diskimage.h"
#include "ieee/ieee_drive.h"
#include "mock.h"
#include "system/system.h"

#define STEP_SLICE_CYCLES 256u
#define SCRATCH_D64_PATH "/test/tmp/ieee-iso.d64"
#define STP_OPCODE 0xdbu

static m6502_t cpu;
static uint64_t cpu_pins;
static bool cpu_stretched_on_stp;
static bool simulate_physical_6502;
static unsigned rmw_dummy_writes_observed;

/** Reset the cycle-accurate m6502 model whenever firmware asserts CPU_RESET. */
static void observe_cpu_state(const cpu_state_t state) {
    if ((state & CPU_RESET) != 0) {
        cpu_pins = m6502_init(&cpu, &(m6502_desc_t){.bcd_disabled = false});
        cpu_stretched_on_stp = false;
    }
}

/** Read one byte on the simulated 6502 bus, routing $E810-$E84F through mock_cpu_io_read(). */
static uint8_t cpu_bus_read(const uint16_t addr) {
    if (addr >= 0xe810u && addr <= 0xe84fu) {
        return mock_cpu_io_read(addr);
    }
    return mock_ram[addr];
}

/** Write one byte on the simulated 6502 bus, counting back-to-back RMW writes to I/O registers. */
static void cpu_bus_write(const uint16_t addr, const uint8_t value) {
    static uint16_t last_write_addr;
    static uint64_t last_write_clock;
    const uint64_t now = time_us_64();
    if (addr >= 0xe820u && addr <= 0xe842u && addr == last_write_addr && now == last_write_clock + 1u) {
        ++rmw_dummy_writes_observed;
    }
    last_write_addr = addr;
    last_write_clock = now;

    if (addr >= 0xe810u && addr <= 0xe84fu) {
        mock_cpu_io_write(addr, value);
        return;
    }
    mock_ram[addr] = value;
}

/** Tick m6502.h cycle-by-cycle per status poll, stretching RDY before executing fetched STP ($DB). */
static void step_6502_slice(void) {
    if (mock_cpu_type() == CPU_PHYS_6502 && !simulate_physical_6502) {
        mock_clock_advance(1000u);
        return;
    }

    // Re-read the restored opcode byte before resuming a cycle stretched on STP.
    if (cpu_stretched_on_stp) {
        const uint16_t addr = M6502_GET_ADDR(cpu_pins);
        const uint8_t restored = cpu_bus_read(addr);
        M6502_SET_DATA(cpu_pins, restored);
        if (restored == STP_OPCODE) {
            mock_breakpoint_set_hit_addr(addr);
            system_state.bp_halted = true;
            return;
        }
        cpu_stretched_on_stp = false;
    }

    for (unsigned step = 0u; step < STEP_SLICE_CYCLES; ++step) {
        mock_clock_advance(1u);
        cpu_pins = m6502_tick(&cpu, cpu_pins);
        const uint16_t addr = M6502_GET_ADDR(cpu_pins);
        if ((cpu_pins & M6502_RW) != 0u) {
            const uint8_t val = cpu_bus_read(addr);
            M6502_SET_DATA(cpu_pins, val);
            if ((cpu_pins & M6502_SYNC) != 0u && val == STP_OPCODE) {
                cpu_stretched_on_stp = true;
                mock_breakpoint_set_hit_addr(addr);
                system_state.bp_halted = true;
                return;
            }
        } else {
            cpu_bus_write(addr, M6502_GET_DATA(cpu_pins));
        }
    }
}

/** Initialize the host fixture, unformatted zero-filled D64, and one-time CPU detection for a forked test. */
static void init_ieee_diag_fixture(const bool with_physical_cpu) {
    mock_reset();
    log_init();
    bp_init();
    ieee_drive_init();
    mock_clock_set(0u);
    rmw_dummy_writes_observed = 0u;
    simulate_physical_6502 = with_physical_cpu;

    mock_cpu_set_state_observer(observe_cpu_state);
    mock_cpu_set_run_callback(step_6502_slice);
    observe_cpu_state(CPU_RESET);
    cpu_init();
    ck_assert_int_eq(physical_cpu_present(), with_physical_cpu);

    mock_ieee_loopback_enable(true);
    // Match diskimage_create_file(): 174,848 zero bytes (unformatted container).
    uint8_t* const zero_d64 = calloc(1u, DISKIMAGE_D64_SIZE);
    ck_assert_ptr_nonnull(zero_d64);
    test_register_binary_file(SCRATCH_D64_PATH, zero_d64, DISKIMAGE_D64_SIZE, true);
    free(zero_d64);
}

static void cleanup_ieee_diag_fixture(void) {
    ieee_drive_reset();
    (void)ieee_drive_unmount_all();
    test_clear_files();
    mock_reset();
}

typedef struct {
    const diag_suite_t* orig_suite;
    size_t orig_index;
} indexed_case_ctx_t;

static const char* indexed_case_name(const diag_suite_t* const suite, const size_t index, char* const buf,
                                     const size_t size) {
    (void)index;
    const indexed_case_ctx_t* const ctx = suite->context;
    return ctx->orig_suite->case_name(ctx->orig_suite, ctx->orig_index, buf, size);
}

static void indexed_run_case(const diag_suite_t* const suite, const size_t index) {
    (void)index;
    const indexed_case_ctx_t* const ctx = suite->context;
    ctx->orig_suite->run_case(ctx->orig_suite, ctx->orig_index);
}

/** Execute exactly (suite_index, case_index) in isolation and verify it fails with expected_substr. */
static void expect_case_failure(const size_t suite_index, const size_t case_index, const char* const expected_substr) {
    const diag_suite_t* const orig = &diag_plan_ieee.suites[suite_index];
    ck_assert_uint_lt(case_index, orig->case_count);
    const indexed_case_ctx_t ctx = {.orig_suite = orig, .orig_index = case_index};
    const diag_case_t one_case = orig->cases[case_index];
    const diag_suite_t single_suite = {
        .name = orig->name,
        .cases = &one_case,
        .case_count = 1u,
        .context = &ctx,
        .case_name = indexed_case_name,
        .run_case = indexed_run_case,
    };
    const diag_plan_t single_plan = {
        .name = "ieee",
        .description = "Single case check",
        .suites = &single_suite,
        .suite_count = 1u,
    };
    diag_session_t session;
    diag_session_init(&session, &single_plan, 1u);
    ck_assert(!diag_run_iteration(&session));
    ck_assert_uint_eq(session.active_suite_index, 0u);
    ck_assert_uint_eq(session.active_case_index, 0u);
    ck_assert_msg(strstr(session.failure_summary, orig->cases[case_index].name) != NULL,
                  "expected case '%s' in '%s'", orig->cases[case_index].name, session.failure_summary);
    ck_assert_msg(strstr(session.failure_summary, expected_substr) != NULL,
                  "expected '%s' in '%s'", expected_substr, session.failure_summary);
    set_cpu(CPU_RESET);
    set_cpu(CPU_HALT);
    ieee_drive_reset();
    ck_assert(ieee_drive_unmount_all());
}

START_TEST(test_ieee_plan_registered_and_passes_multiple_cycles_soft_and_phys) {
    init_ieee_diag_fixture(_i != 0);
    ck_assert_ptr_eq(diag_find_plan("ieee"), &diag_plan_ieee);
    ck_assert_uint_eq(diag_plan_ieee.suite_count, 2u);

    diag_session_t session;
    diag_session_init(&session, &diag_plan_ieee, 2u);
    ck_assert_msg(diag_run_iteration(&session), "%s", session.failure_summary);
    ck_assert_msg(diag_run_iteration(&session), "%s", session.failure_summary);
    ck_assert_int_eq(mock_cpu_type(), _i != 0 ? CPU_PHYS_6502 : CPU_SOFT_6502);
    ck_assert_uint_gt(rmw_dummy_writes_observed, 0u);
    ck_assert_uint_eq(mock_via_cass2_motor_energized_count(), 0u);
    ck_assert(!ieee_drive_enabled());
    cleanup_ieee_diag_fixture();
}
END_TEST

START_TEST(test_ieee_plan_present_in_registry) {
    init_ieee_diag_fixture(false);
    size_t count = 0u;
    const diag_plan_t* const* const registered = diag_plans(&count);
    bool found = false;
    for (size_t i = 0u; i < count; ++i) {
        if (registered[i] == &diag_plan_ieee) {
            found = true;
        }
    }
    ck_assert(found);
    cleanup_ieee_diag_fixture();
}
END_TEST

START_TEST(test_ieee_port_detects_idle_stuck_low_lines) {
    init_ieee_diag_fixture(false);
    mock_ieee_set_bus_faults(MOCK_IEEE_NET_NDAC, 0u, 0u, 0u);
    expect_case_failure(0u, 0u, "idle NDAC stuck low");

    mock_ieee_set_bus_faults(1u << 2, 0u, 0u, 0u);
    expect_case_failure(0u, 0u, "DIO3 mismatch");
    cleanup_ieee_diag_fixture();
}
END_TEST

START_TEST(test_ieee_port_detects_dio_stuck_high_and_control_faults) {
    init_ieee_diag_fixture(false);
    mock_ieee_set_bus_faults(0u, 1u << 5, 0u, 0u);
    expect_case_failure(0u, 1u, "DIO6 mismatch");

    mock_ieee_set_bus_faults(0u, MOCK_IEEE_NET_ATN, 0u, 0u);
    expect_case_failure(0u, 2u, "ATN falling edge did not set PIA2 IRQA1");

    mock_ieee_set_bus_faults(0u, MOCK_IEEE_NET_NRFD, 0u, 0u);
    expect_case_failure(0u, 2u, "NRFD failed to assert low");

    mock_ieee_set_bus_faults(0u, 0u, 0u, 0u);
    mock_ieee_set_pia2_ca1_both_edges(true);
    expect_case_failure(0u, 2u, "ATN falling edge falsely triggered rising-mode PIA2 IRQA1");
    cleanup_ieee_diag_fixture();
}
END_TEST

START_TEST(test_ieee_worker_asserts_eoi_only_on_final_command_byte) {
    init_ieee_diag_fixture(false);
    mock_ieee_clear_captured_rx_payload();

    // Run Suite 2 case 0 (Slot U8/D0), which sends multi-byte channel-15 commands "I0" and "I1".
    const diag_suite_t* const orig = &diag_plan_ieee.suites[1];
    const indexed_case_ctx_t ctx = {.orig_suite = orig, .orig_index = 0u};
    const diag_case_t one_case = orig->cases[0];
    const diag_suite_t single_suite = {
        .name = orig->name,
        .cases = &one_case,
        .case_count = 1u,
        .context = &ctx,
        .case_name = indexed_case_name,
        .run_case = indexed_run_case,
    };
    const diag_plan_t single_plan = {
        .name = "ieee",
        .description = "Single case check",
        .suites = &single_suite,
        .suite_count = 1u,
    };
    diag_session_t session;
    diag_session_init(&session, &single_plan, 1u);
    ck_assert_msg(diag_run_iteration(&session), "%s", session.failure_summary);

    uint8_t payload[8] = {0};
    bool eoi[8] = {false};
    const size_t count = mock_ieee_captured_rx_payload(payload, eoi, count_of(payload));
    ck_assert_uint_eq(count, 4u);
    ck_assert_uint_eq(payload[0], 'I');
    ck_assert(!eoi[0]);
    ck_assert_uint_eq(payload[1], '0');
    ck_assert(eoi[1]);
    ck_assert_uint_eq(payload[2], 'I');
    ck_assert(!eoi[2]);
    ck_assert_uint_eq(payload[3], '1');
    ck_assert(eoi[3]);

    // Also verify a 3-byte command ("I0:") asserts EOI solely on byte 2 and sticky-retains absent-listener errors.
    ck_assert_int_eq(ieee_drive_mount_scratch(0u, SCRATCH_D64_PATH), DOS_MEDIA_OK);
    set_cpu(CPU_RESET);
    set_cpu(CPU_HALT);
    ck_assert_int_eq(bp_run_to(IEEE_WORKER_PAD0_ADDR, 100000u).status, bp_run_reached);

    mock_ieee_clear_captured_rx_payload();
    spi_write(IEEE_WORKER_PAYLOAD_ADDR, (const uint8_t*)"I0:", 3u);
    const uint8_t send_i0_colon[IEEE_WORKER_CMD_HEADER_BYTES] = {IEEE_WORKER_OP_SEND_CMD, 8u, 3u, 1u, 0u};
    spi_write(IEEE_WORKER_CMD_ADDR, send_i0_colon, sizeof(send_i0_colon));
    ck_assert_int_eq(bp_run_to(IEEE_WORKER_PAD1_ADDR, 100000u).status, bp_run_reached);
    ck_assert_uint_eq(spi_read_at(IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_FLAGS_OFFSET), 0x00u);
    ck_assert_uint_eq(mock_ieee_captured_rx_payload(payload, eoi, count_of(payload)), 3u);
    ck_assert_uint_eq(payload[0], 'I');
    ck_assert(!eoi[0]);
    ck_assert_uint_eq(payload[1], '0');
    ck_assert(!eoi[1]);
    ck_assert_uint_eq(payload[2], ':');
    ck_assert(eoi[2]);

    // Sending to unmounted unit 9 while unit 8 acknowledges ATN/UNLISTEN must retain FLAG_NOT_PRESENT ($80).
    const uint8_t send_absent[IEEE_WORKER_CMD_HEADER_BYTES] = {IEEE_WORKER_OP_SEND_CMD, 9u, 2u, 0u, 0u};
    spi_write(IEEE_WORKER_CMD_ADDR, send_absent, sizeof(send_absent));
    ck_assert_int_eq(bp_run_to(IEEE_WORKER_PAD0_ADDR, 100000u).status, bp_run_reached);
    ck_assert_uint_eq(spi_read_at(IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_FLAGS_OFFSET), IEEE_WORKER_FLAG_NOT_PRESENT);

    // Reading status with no mounted units must abort TALK/TKSA immediately with FLAG_NOT_PRESENT ($80), not hang.
    ieee_drive_reset();
    ck_assert(ieee_drive_unmount_all());
    const uint8_t read_absent[IEEE_WORKER_CMD_HEADER_BYTES] = {IEEE_WORKER_OP_READ_STATUS, 8u, 0u, 1u, 0u};
    spi_write(IEEE_WORKER_CMD_ADDR, read_absent, sizeof(read_absent));
    ck_assert_int_eq(bp_run_to(IEEE_WORKER_PAD1_ADDR, 100000u).status, bp_run_reached);
    ck_assert_uint_eq(spi_read_at(IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_FLAGS_OFFSET), IEEE_WORKER_FLAG_NOT_PRESENT);
    ck_assert_uint_eq(spi_read_at(IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_LEN_OFFSET), 0u);

    cleanup_ieee_diag_fixture();
}
END_TEST

START_TEST(test_ieee_port_short_matrix_detects_self_and_cross_signal_faults) {
    init_ieee_diag_fixture(false);
    mock_ieee_set_bus_faults(0u, MOCK_IEEE_NET_DAV, 0u, 0u);
    expect_case_failure(0u, 3u, "DAV failed to pull low");

    mock_ieee_set_bus_faults(0u, 0u, 1u << 3, MOCK_IEEE_NET_DAV);
    expect_case_failure(0u, 3u, "driving DIO4 low pulled DAV low");

    mock_ieee_set_bus_faults(0u, 0u, MOCK_IEEE_NET_EOI, MOCK_IEEE_NET_ATN);
    expect_case_failure(0u, 3u, "driving ATN low pulled EOI low");

    mock_ieee_set_bus_faults(0u, 0u, MOCK_IEEE_NET_NDAC, MOCK_IEEE_NET_SRQ);
    expect_case_failure(0u, 3u, "driving NDAC low coupled into SRQ");
    cleanup_ieee_diag_fixture();
}
END_TEST

START_TEST(test_ieee_isolation_detects_write_and_read_cs_leaks_per_case) {
    init_ieee_diag_fixture(false);
    // Isolate Slot U8/D0 (1, 0), Write & RMW suppression (1, 8), and Read CS suppression (1, 9).
    mock_ieee_set_isolation_faults(true, false);
    expect_case_failure(1u, 0u, "physical ATN glitched");

    mock_ieee_loopback_enable(true);
    mock_ieee_set_isolation_faults(true, false);
    expect_case_failure(1u, 8u, "physical ATN glitched");

    mock_ieee_loopback_enable(true);
    mock_ieee_set_read_leak_mask(MOCK_IEEE_READ_LEAK_PIA2);
    expect_case_failure(1u, 9u, "leaked physical PIA2 $E820 read chip-select cleared pre-armed IRQA1");

    // Leaked PIA1 /IO_OE returns physical EOI_IN=1 instead of virtual EOI=0 on claimed $E810 reads.
    mock_ieee_loopback_enable(true);
    mock_ieee_set_read_leak_mask(MOCK_IEEE_READ_LEAK_PIA1);
    expect_case_failure(1u, 9u, "claimed PIA1 $E810 read expected EOI=0");

    // Selective VIA /IO_OE leakage causes OP_START_TALK's $E840 NRFD/NDAC check to read physical $FF.
    mock_ieee_loopback_enable(true);
    mock_ieee_set_read_leak_mask(MOCK_IEEE_READ_LEAK_VIA);
    expect_case_failure(1u, 9u, "virtual unit 8 failed OP_START_TALK handshake");

    // Suppressing physical PIA1 or VIA CS on claimed reads leaves Cassette #1/#2 IRQ flags stuck.
    mock_ieee_loopback_enable(true);
    mock_ieee_set_suppress_shared_read_cs_mask(MOCK_IEEE_READ_LEAK_PIA1);
    expect_case_failure(1u, 9u, "claimed $E810 read suppressed physical PIA1 CS and left Port A IRQ flag stuck");

    mock_ieee_loopback_enable(true);
    mock_ieee_set_suppress_shared_read_cs_mask(MOCK_IEEE_READ_LEAK_VIA);
    expect_case_failure(1u, 9u, "claimed $E840 read suppressed physical VIA CS and left Port B IRQ flag stuck");

    // Inverting virtual VIA PB5 (VERT) during claimed $E840 reads fails the shared VIA/PIA1 case.
    mock_ieee_loopback_enable(true);
    mock_ieee_set_invert_virtual_vert(true);
    expect_case_failure(1u, 10u, "isolated $E840 VIA PB5 (VERT) polarity mismatch");
    cleanup_ieee_diag_fixture();
}
END_TEST

START_TEST(test_ieee_isolation_detects_missing_via_ddrb_restoration_on_unmount) {
    init_ieee_diag_fixture(false);
    // Dropping halted MCU VIA DDRB restoration on eject must fail both slot eject (1, 0) and hot-unmount (1, 11)
    // before verify_cpu_physical_loopback() overwrites VIA DDRB from the 6502.
    mock_ieee_set_drop_unmounted_via_ddrb_writes(true);
    expect_case_failure(1u, 0u, "physical VIA DDRB");

    mock_ieee_loopback_enable(true);
    mock_ieee_set_drop_unmounted_via_ddrb_writes(true);
    expect_case_failure(1u, 11u, "physical VIA DDRB");
    cleanup_ieee_diag_fixture();
}
END_TEST

START_TEST(test_system_park_ieee_io_preserves_snooped_via_orb_cassette_bits) {
    init_ieee_diag_fixture(false);
    set_cpu(CPU_HALT);
    // Simulate a guest leaving VIA ORB=$1E (PB4 ~CASS2_MOTOR high = off) and VIA DDRB=$1E before parking without reset.
    mock_cpu_io_write(ECONOPET_VIA_PORTB_ADDR, 0x1eu);
    mock_cpu_io_write(ECONOPET_VIA_DDRB_ADDR, 0x1eu);
    ck_assert_int_eq(ieee_drive_mount_scratch(0u, SCRATCH_D64_PATH), DOS_MEDIA_OK);

    system_park_ieee_io();
    system_sync_parked_via_ddrb();
    ck_assert_uint_eq(mock_via_cass2_motor_energized_count(), 0u);
    ck_assert_uint_eq(pet_io_read(ECONOPET_VIA_DDRB_ADDR), 0x18u);
    ck_assert_uint_eq(pet_io_read(ECONOPET_VIA_PORTB_ADDR) & 0x18u, 0x18u);

    ieee_drive_reset();
    ck_assert(ieee_drive_unmount_all());
    cleanup_ieee_diag_fixture();
}
END_TEST

Suite* diag_ieee_suite(void) {
    Suite* const suite = suite_create("diag_ieee");
    TCase* const tc = tcase_create("ieee");
    tcase_add_loop_test(tc, test_ieee_plan_registered_and_passes_multiple_cycles_soft_and_phys, 0, 2);
    tcase_add_test(tc, test_ieee_plan_present_in_registry);
    tcase_add_test(tc, test_ieee_port_detects_idle_stuck_low_lines);
    tcase_add_test(tc, test_ieee_port_detects_dio_stuck_high_and_control_faults);
    tcase_add_test(tc, test_ieee_worker_asserts_eoi_only_on_final_command_byte);
    tcase_add_test(tc, test_ieee_port_short_matrix_detects_self_and_cross_signal_faults);
    tcase_add_test(tc, test_ieee_isolation_detects_write_and_read_cs_leaks_per_case);
    tcase_add_test(tc, test_ieee_isolation_detects_missing_via_ddrb_restoration_on_unmount);
    tcase_add_test(tc, test_system_park_ieee_io_preserves_snooped_via_orb_cassette_bits);
    suite_add_tcase(suite, tc);
    return suite;
}
