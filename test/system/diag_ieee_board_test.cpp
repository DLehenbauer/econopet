// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "framework/firmware_test.h"

#include <cstdlib>
#include <cstring>
#include <vector>

#include "scheduler.h"

extern "C" {
#include "breakpoint.h"
#include "cpu.h"
#include "diag/diag.h"
#include "diag/ieee.h"
#include "driver.h"
#include "hardware_contract.h"
#include "ieee/diskimage.h"
#include "ieee/diskimage_file.h"
#include "ieee/ieee_drive.h"
#include "test_support.h"
}

namespace {
constexpr const char* ScratchD64Path = "/test/tmp/ieee-iso.d64";

// Sample PCB loopback every half PHI2 cycle (32 sys_clock ticks = 2x Nyquist over 1 MHz PHI2).
constexpr econopet::Cycles LoopbackSamplePeriod{32};
constexpr uint32_t LoopbackStepsPerCase = 131072;

constexpr uint8_t Pia1EoiInMask = 0x40u;
constexpr uint8_t ViaCass2MotorMask = 0x10u;
constexpr size_t SuiteIsolationIndex = 1u;
constexpr size_t CaseReadCsTurnaroundIndex = 9u;
constexpr uint16_t NetDioMask = 0x00ffu;
constexpr uint16_t NetDio2 = 1u << 1;
constexpr uint16_t NetAtn = 1u << 8;
constexpr uint16_t NetDav = 1u << 9;
constexpr uint16_t NetNrfd = 1u << 10;
constexpr uint16_t NetNdac = 1u << 11;
constexpr uint16_t NetEoi = 1u << 12;

/** Fail explicitly if any unrelated sibling diagnostic plan is ever invoked. */
[[noreturn]] void unused_plan_case(const void*) {
    ADD_FAILURE() << "unexpected sibling diagnostic plan execution in diag_ieee_board_test";
    std::abort();
}

const diag_case_t stub_cases[] = {{"Stub", unused_plan_case}};
const diag_suite_t stub_suites[] = {
    {.name = "Stub",
     .cases = stub_cases,
     .case_count = 1u,
     .context = nullptr,
     .case_name = diag_table_case_name,
     .run_case = diag_table_run_case},
};
} // namespace

extern "C" {
extern const diag_plan_t diag_plan_memory = {
    .name = "memory", .description = "Stub", .suites = stub_suites, .suite_count = 1u};
extern const diag_plan_t diag_plan_bup = {
    .name = "bup", .description = "Stub", .suites = stub_suites, .suite_count = 1u};
extern const diag_plan_t diag_plan_sd = {
    .name = "sd", .description = "Stub", .suites = stub_suites, .suite_count = 1u};
extern const diag_plan_t diag_plan_drive = {
    .name = "drive", .description = "Stub", .suites = stub_suites, .suite_count = 1u};

bool __wrap_menu_browser_abandon_scan(void) { return true; }
void __wrap_pet_wait_for_storage_idle(void) {}
bool __wrap_diag_scratch_ensure_dirs(char*, size_t) { return true; }

bool __wrap_diag_scratch_purge(char* error_out, size_t error_size) {
    if (ieee_drive_enabled()) {
        std::snprintf(error_out, error_size, "attempted to purge /test/tmp while virtual drive remained mounted");
        return false;
    }
    if (test_file_registered(ScratchD64Path)) {
        test_unregister_file(ScratchD64Path);
    }
    return true;
}

bool __wrap_diskimage_create_file(const char* path, diskimage_type_t type) {
    if (path == nullptr || type != diskimage_type_d64 || test_file_registered(path)) {
        return false;
    }
    const std::vector<uint8_t> zero_d64(DISKIMAGE_D64_SIZE, 0u);
    test_register_binary_file(path, zero_d64.data(), zero_d64.size(), true);
    return true;
}
} // extern "C"

namespace {
/** Ensure one-time cpu_init() runs once in this test process while FirmwareSession owns SPI. */
void ensure_cpu_initialized(System& system) {
    static bool initialized = false;
    if (initialized) {
        return;
    }
    system.cpu(CPU_SOFT_6502).prepare();
    bp_init();
    cpu_init();
    initialized = true;
}

/** Wire physical PCB IEEE-488 buffers (SN74LS07 + 74LS245) across PIA1, PIA2, and VIA with optional faults. */
struct BoardIeeeLoopback {
    uint16_t stuck_low_mask = 0;
    uint16_t bridge_a_mask = 0;
    uint16_t bridge_b_mask = 0;
    bool arm_pia1_ca1_once = false;
    mutable uint8_t pia1_ca1_pulse_stage = 0;
    mutable uint8_t via_cb1_pulse_stage = 0;
    mutable uint32_t cass2_motor_energized_samples = 0;

    void apply(System& board) const {
        const auto& pia1 = board.io().pia1();
        const auto& pia2 = board.io().pia2();
        const auto& via = board.io().via();

        if ((via.state().pb.ddr & ViaCass2MotorMask) != 0u && (via.state().pb.outr & ViaCass2MotorMask) == 0u) {
            ++cass2_motor_energized_samples;
        }

        const uint8_t via_pb_out = static_cast<uint8_t>(via.state().pb.outr | ~via.state().pb.ddr);
        const uint8_t dio_out = static_cast<uint8_t>(pia2.state().pb.outr | ~pia2.state().pb.ddr);
        uint16_t nets = dio_out;
        if ((via_pb_out & ECONOPET_VIA_PORTB_ATN_OUT_MASK) != 0u) nets |= NetAtn;
        if (pia2.cb2()) nets |= NetDav;
        if ((via_pb_out & ECONOPET_VIA_PORTB_NRFD_OUT_MASK) != 0u) nets |= NetNrfd;
        if (pia2.ca2()) nets |= NetNdac;
        if (pia1.ca2()) nets |= NetEoi;
        if (bridge_a_mask != 0u && bridge_b_mask != 0u) {
            if ((nets & bridge_a_mask) != bridge_a_mask || (nets & bridge_b_mask) != bridge_b_mask) {
                nets &= static_cast<uint16_t>(~(bridge_a_mask | bridge_b_mask));
            }
        }
        nets &= static_cast<uint16_t>(~stuck_low_mask);

        const auto p1_cur = pia1.peek_inputs();
        const uint8_t p1_pa = static_cast<uint8_t>(
            (p1_cur.port_a & ~Pia1EoiInMask) | ((nets & NetEoi) != 0u ? Pia1EoiInMask : 0x00u));
        bool p1_ca1 = true;
        if (arm_pia1_ca1_once) {
            if (pia1_ca1_pulse_stage == 0u &&
                (pia1.state().pa.cr & ECONOPET_PIA_CONTROL_DATA_SELECT_MASK) != 0u &&
                !board.snapshot().cpu_reset_active_o) {
                // Hold CA1 low for 4 samples (2 PHI2 cycles) after CRA selects Port A, then release high.
                pia1_ca1_pulse_stage = 1u;
                p1_ca1 = false;
            } else if (pia1_ca1_pulse_stage >= 1u && pia1_ca1_pulse_stage < 4u) {
                ++pia1_ca1_pulse_stage;
                p1_ca1 = false;
            } else if (pia1_ca1_pulse_stage == 4u) {
                pia1_ca1_pulse_stage = 5u;
            }
        }
        if (p1_pa != p1_cur.port_a || p1_ca1 != p1_cur.ca1) {
            board.io().pia1().inputs([p1_pa, p1_ca1](econopet::io::Inputs& in) {
                in.port_a = p1_pa;
                in.ca1 = p1_ca1;
            });
        }

        const auto p2_cur = pia2.peek_inputs();
        const uint8_t p2_pa = static_cast<uint8_t>(nets & NetDioMask);
        const bool p2_ca1 = (nets & NetAtn) != 0u;
        if (p2_pa != p2_cur.port_a || p2_ca1 != p2_cur.ca1 || !p2_cur.cb1) {
            board.io().pia2().inputs([p2_pa, p2_ca1](econopet::io::Inputs& in) {
                in.port_a = p2_pa;
                in.ca1 = p2_ca1;
                in.cb1 = true;
            });
        }

        const auto via_cur = via.peek_inputs();
        uint8_t via_ieee = ECONOPET_VIA_PORTB_IEEE_IN_MASK;
        if ((nets & NetDav) == 0u) via_ieee &= static_cast<uint8_t>(~ECONOPET_VIA_PORTB_DAV_IN_MASK);
        if ((nets & NetNrfd) == 0u) via_ieee &= static_cast<uint8_t>(~ECONOPET_VIA_PORTB_NRFD_IN_MASK);
        if ((nets & NetNdac) == 0u) via_ieee &= static_cast<uint8_t>(~ECONOPET_VIA_PORTB_NDAC_IN_MASK);
        const uint8_t via_pb =
            static_cast<uint8_t>((via_cur.port_b & ~ECONOPET_VIA_PORTB_IEEE_IN_MASK) | via_ieee);
        bool via_cb1 = true;
        if (arm_pia1_ca1_once) {
            const auto& last_via_write = via.writes().last();
            if (via_cb1_pulse_stage == 0u && last_via_write.has_value() &&
                last_via_write->reg == econopet::io::ViaRegister::Pcr && !board.snapshot().cpu_reset_active_o) {
                via_cb1_pulse_stage = 1u;
                via_cb1 = false;
            } else if (via_cb1_pulse_stage >= 1u && via_cb1_pulse_stage < 4u) {
                ++via_cb1_pulse_stage;
                via_cb1 = false;
            } else if (via_cb1_pulse_stage == 4u) {
                via_cb1_pulse_stage = 5u;
            }
        }
        if (via_pb != via_cur.port_b || via_cb1 != via_cur.cb1) {
            board.io().via().inputs([via_pb, via_cb1](econopet::io::Inputs& in) {
                in.port_b = via_pb;
                in.cb1 = via_cb1;
            });
        }
    }
};

/** Execute a single case of diag_plan_ieee on the Verilated board with half-PHI2 PCB loopback. */
bool run_single_board_case(System& system, BoardIeeeLoopback& loopback, size_t suite_index, size_t case_index,
                           diag_session_t* session_out) {
    diag_suite_t suite = diag_plan_ieee.suites[suite_index];
    diag_case_t one_case = suite.cases[case_index];
    struct IndexedContext {
        const diag_suite_t* orig_suite;
        size_t orig_index;
    } ctx{&diag_plan_ieee.suites[suite_index], case_index};

    suite.cases = &one_case;
    suite.case_count = 1u;
    suite.context = &ctx;
    suite.case_name = [](const diag_suite_t* s, size_t, char* buf, size_t size) -> const char* {
        const auto* c = static_cast<const IndexedContext*>(s->context);
        return c->orig_suite->case_name(c->orig_suite, c->orig_index, buf, size);
    };
    suite.run_case = [](const diag_suite_t* s, size_t) {
        const auto* c = static_cast<const IndexedContext*>(s->context);
        c->orig_suite->run_case(c->orig_suite, c->orig_index);
    };
    const diag_plan_t plan = {
        .name = "ieee",
        .description = diag_plan_ieee.description,
        .suites = &suite,
        .suite_count = 1u,
    };

    const bool check_read_cs_pins = (suite_index == SuiteIsolationIndex && case_index == CaseReadCsTurnaroundIndex);
    loopback.arm_pia1_ca1_once = check_read_cs_pins;
    loopback.pia1_ca1_pulse_stage = 0u;
    loopback.via_cb1_pulse_stage = 0u;
    if (check_read_cs_pins) {
        system.io().via().clear_observations();
    }
    diag_session_init(session_out, &plan, 1u);
    loopback.apply(system);

    uint32_t claimed_pia1_reads = 0u;
    uint32_t passthrough_pia1_reads = 0u;
    uint32_t claimed_pia2_via_reads = 0u;
    auto previous = system.snapshot();
    auto read_cs_observer = system.observe([&](const System& board) {
        const auto current = board.snapshot();
        if (check_read_cs_pins && previous.cpu_clock_o && !current.cpu_clock_o &&
            previous.cpu_ready_o && previous.cpu_we_n_o) {
            const uint16_t addr = previous.cpu_addr_o.value();
            if (addr == ECONOPET_PIA1_PORTA_ADDR) {
                if (previous.cpu_data_oe != 0u) {
                    EXPECT_TRUE(previous.pia1_cs_n_o) << "physical PIA1 CS asserted during claimed $E810 read";
                    EXPECT_TRUE(previous.io_oe_n_o) << "physical IO_OE asserted during claimed $E810 read";
                    ++claimed_pia1_reads;
                } else {
                    EXPECT_FALSE(previous.pia1_cs_n_o) << "physical PIA1 CS missing during idle $E810 read";
                    EXPECT_FALSE(previous.io_oe_n_o) << "physical IO_OE missing during idle $E810 read";
                    ++passthrough_pia1_reads;
                }
            } else if ((addr >= ECONOPET_PIA2_PORTA_ADDR && addr <= ECONOPET_PIA2_CRB_ADDR) ||
                       addr == ECONOPET_VIA_PORTB_ADDR || addr == ECONOPET_VIA_DDRB_ADDR) {
                EXPECT_TRUE(previous.pia2_cs_n_o) << "physical PIA2 CS asserted during claimed IEEE read";
                EXPECT_TRUE(previous.via_cs_n_o) << "physical VIA CS asserted during claimed IEEE read";
                EXPECT_TRUE(previous.io_oe_n_o) << "physical IO_OE asserted during claimed IEEE read";
                ++claimed_pia2_via_reads;
            }
        }
        previous = current;
    });

    const auto case_start = system.time();
    const econopet::Cycles horizon = LoopbackSamplePeriod * LoopbackStepsPerCase;
    Scheduler scheduler(system);
    for (uint32_t step = 1; step <= LoopbackStepsPerCase; ++step) {
        scheduler.at(case_start + LoopbackSamplePeriod * step, [&](System& board) { loopback.apply(board); });
    }
    const bool passed = diag_run_iteration(session_out);
    loopback.arm_pia1_ca1_once = false;
    EXPECT_LT(system.time() - case_start, horizon) << "loopback schedule exhausted during case execution";
    if (check_read_cs_pins) {
        EXPECT_EQ(loopback.pia1_ca1_pulse_stage, 5u);
        EXPECT_EQ(loopback.via_cb1_pulse_stage, 5u);
        EXPECT_GE(claimed_pia1_reads, 1u);
        EXPECT_GE(passthrough_pia1_reads, 1u);
        EXPECT_GE(claimed_pia2_via_reads, 7u);
    }
    return passed;
}
} // namespace

/** Execute every Suite 1 and Suite 2 case of diag_plan_ieee against production gateware and fitted 6520/6522 chips. */
TEST_F(FirmwareTest, DiagPlanIeeePassesAgainstProductionGatewareAndFittedChips) {
    ensure_cpu_initialized(system);
    EXPECT_EQ(diag_find_plan("ieee"), &diag_plan_ieee);

    char error[DIAG_MESSAGE_MAX] = "";
    ASSERT_TRUE(diag_plan_ieee.prepare(error, sizeof(error))) << error;
    EXPECT_TRUE(test_file_registered(ScratchD64Path));

    BoardIeeeLoopback loopback;
    for (size_t s = 0; s < diag_plan_ieee.suite_count; ++s) {
        for (size_t c = 0; c < diag_plan_ieee.suites[s].case_count; ++c) {
            char name_buf[DIAG_CASE_NAME_MAX];
            const char* const case_name =
                diag_plan_ieee.suites[s].case_name(&diag_plan_ieee.suites[s], c, name_buf, sizeof(name_buf));
            SCOPED_TRACE(case_name);
            diag_session_t session{};
            EXPECT_TRUE(run_single_board_case(system, loopback, s, c, &session)) << session.failure_summary;
        }
    }
    EXPECT_EQ(loopback.cass2_motor_energized_samples, 0u)
        << "diagnostic transiently asserted active-low ~CASS2_MOTOR on physical VIA PB4";

    // Verify a clamped external IEEE line on the Verilated board fails Suite 1 with the affected signal name.
    loopback.stuck_low_mask = NetDav;
    diag_session_t failed_session{};
    EXPECT_FALSE(run_single_board_case(system, loopback, 0u, 0u, &failed_session));
    EXPECT_NE(std::strstr(failed_session.failure_summary, "idle DAV stuck low"), nullptr)
        << failed_session.failure_summary;

    // Verify both walking-0 (DIO2<->DAV) and walking-1 rising-edge (DIO2<->ATN) bridge detection on real RTL.
    loopback.stuck_low_mask = 0u;
    loopback.bridge_a_mask = NetDio2;
    loopback.bridge_b_mask = NetDav;
    diag_session_t bridged_dav_session{};
    EXPECT_FALSE(run_single_board_case(system, loopback, 0u, 3u, &bridged_dav_session));
    EXPECT_NE(std::strstr(bridged_dav_session.failure_summary, "driving DIO2 low pulled DAV low"), nullptr)
        << bridged_dav_session.failure_summary;

    loopback.bridge_a_mask = NetDio2;
    loopback.bridge_b_mask = NetAtn;
    diag_session_t bridged_atn_session{};
    EXPECT_FALSE(run_single_board_case(system, loopback, 0u, 3u, &bridged_atn_session));
    EXPECT_NE(std::strstr(bridged_atn_session.failure_summary, "ATN"), nullptr)
        << bridged_atn_session.failure_summary;

    loopback.bridge_a_mask = 0u;
    loopback.bridge_b_mask = 0u;
    loopback.apply(system);
    ASSERT_TRUE(diag_plan_ieee.cleanup(error, sizeof(error))) << error;
    EXPECT_FALSE(test_file_registered(ScratchD64Path));
}
