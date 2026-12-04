// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet
#include <type_traits>

#include <gmock/gmock.h>

#include "controller.h"
#include "fifo.h"
#include "framework/system_test.h"
#include "scheduler.h"
#include "trace.h"

namespace {
using namespace ieee_test;
using econopet::Cycles;
using testing::ElementsAre;
using testing::HasSubstr;

static_assert(!std::is_constructible_v<System::IeeeView<System>, System&&>);
static_assert(!std::is_constructible_v<System::IeeeView<const System>, const System&&>);
static_assert(!std::is_copy_constructible_v<IeeeController>);
static_assert(!std::is_move_constructible_v<IeeeController>);

struct InterruptedTransfer {};

enum class AbortPhase { BeforeNrfd, AfterNrfd };

// A literal unit mask is the only enable control, regardless of reserved write bit 0.
TEST_F(SystemTest, IeeeUnitMaskAloneControlsEnabledReadback) {
    EXPECT_FALSE(system.ieee().read_control().contains(fpga::IeeeControlStatusBit::Enabled));
    for (unsigned int mask = 0; mask < 16; ++mask) {
        for (unsigned int reserved = 0; reserved < 2; ++reserved) {
            system.spi().write(fpga::Register::IeeeControl, static_cast<uint8_t>((mask << 4) | reserved));
            EXPECT_EQ(system.ieee().read_control().contains(fpga::IeeeControlStatusBit::Enabled), mask != 0)
                << "mask=" << mask << " reserved=" << reserved;
        }
    }
    system.ieee().write_control({});
    EXPECT_FALSE(system.ieee().read_control().contains(fpga::IeeeControlStatusBit::Enabled));
}

// Separate native NRFD-triggered prefetch from the private CPU read and NDAC handshake.
void check_talk_abort(System& system, AbortPhase phase, bool sample_data, bool status_fifo) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    controller.command(Talk(Device{DeviceAddress}));
    controller.command(Secondary(Channel{status_fifo ? CommandChannel : LoadChannel}));
    system.spi().write(status_fifo ? fpga::Register::IeeeTxStatus : fpga::Register::IeeeTx, 'X');
    system.spi().write(status_fifo ? fpga::Register::IeeeTxStatusLast : fpga::Register::IeeeTxLast, 'Y');
    auto wire = system.trace_ieee();

    // Release ATN while blocked, then present X with NRFD released and NDAC asserted.
    controller.write(pet::Pia2ControlA, PiaC2Low.bits());
    controller.write(pet::ViaPortB, static_cast<uint8_t>(BusReleased & ~pet::Nrfd));
    controller.write(pet::ViaPortB, BusReleased);
    system.run_until([](const System& board) { return !board.snapshot().ieee_bus_dav_no; }, ByteBudget,
                     "in-flight talker byte");
    const uint8_t via_levels =
        phase == AbortPhase::AfterNrfd ? static_cast<uint8_t>(BusReleased & ~pet::Nrfd) : BusReleased;
    if (phase == AbortPhase::AfterNrfd)
        controller.write(pet::ViaPortB, via_levels);
    ASSERT_FALSE(system.ieee().peek_ndac_released());
    if (sample_data)
        ASSERT_EQ(static_cast<uint8_t>(~controller.read(pet::Pia2PortA)), 'X');

    // Hold the chosen readiness state before ATN, without ever releasing NDAC.
    constexpr Cycles AbortDwell{20000};
    system.tick(AbortDwell);
    ASSERT_EQ(system.ieee().peek_nrfd_released(), phase == AbortPhase::BeforeNrfd);
    ASSERT_FALSE(system.ieee().peek_ndac_released());
    controller.write(pet::ViaPortB, static_cast<uint8_t>(via_levels & ~pet::Atn));
    ASSERT_TRUE(system.snapshot().ieee_bus_dav_no);
    std::vector<Record> expected_wire{data('X')};
    if (!status_fifo) {
        controller.command(Untalk);
        controller.command(Talk(Device{DeviceAddress}));
        controller.command(Secondary(Channel{LoadChannel}));
        expected_wire.insert(expected_wire.end(), {command(Untalk), command(Talk(Device{DeviceAddress})),
                                                   command(Secondary(Channel{LoadChannel}))});
    }
    // Release command-free ATN for status: a fresh secondary deliberately flushes TXS.
    std::vector<Record> received;
    for (size_t i = 0; i < 2; ++i) {
        received.push_back(controller.receive());
        if (received.back().eoi == Eoi::Last)
            break;
    }
    // TLK20 enters GET on asserted NRFD. TLK35 waits for NDAC only after that prefetch.
    const std::vector<Record> expected = phase == AbortPhase::BeforeNrfd
                                             ? std::vector<Record>{data('X'), data('Y', Eoi::Last)}
                                             : std::vector<Record>{data('Y', Eoi::Last)};
    require_sequence(received, expected, "resume at native prefetch boundary");
    expected_wire.insert(expected_wire.end(), expected.begin(), expected.end());
    require_sequence(wire.records(), expected_wire, "aborted and resumed wire transfers");
}

// Run each native prefetch boundary against the independent data and status FIFOs.
class IeeeAbortTest : public SystemTest, public testing::WithParamInterface<bool> {};

// With NRFD still released, TLK20 has not called GET when ATN interrupts.
TEST_P(IeeeAbortTest, IeeeAbortBeforeNrfdPreservesUnreadByte) {
    check_talk_abort(system, AbortPhase::BeforeNrfd, false, GetParam());
}

// A private PET read cannot advance the native drive while NRFD remains released.
TEST_P(IeeeAbortTest, IeeeAbortBeforeNrfdPreservesSampledByte) {
    check_talk_abort(system, AbortPhase::BeforeNrfd, true, GetParam());
}

// TLK30 prefetches the next byte on asserted NRFD even without a private PET read.
TEST_P(IeeeAbortTest, IeeeAbortAfterNrfdPrefetchesUnreadByte) {
    check_talk_abort(system, AbortPhase::AfterNrfd, false, GetParam());
}

// After NRFD-triggered prefetch, ATN resumes at Y whether or not the PET sampled X.
TEST_P(IeeeAbortTest, IeeeAbortAfterNrfdPrefetchesSampledByte) {
    check_talk_abort(system, AbortPhase::AfterNrfd, true, GetParam());
}

INSTANTIATE_TEST_SUITE_P(DataAndStatus, IeeeAbortTest, testing::Bool());

// Reproduce Waterloo revision-12 $C14F-$C16D ordering without reading the next byte.
TEST_F(SystemTest, IeeeWaterlooCountedTerminationPreservesUnreadByte) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    controller.command(Talk(Device{DeviceAddress}));
    controller.command(Secondary(Channel{LoadChannel}));
    system.spi().write(fpga::Register::IeeeTx, 'X');
    system.spi().write(fpga::Register::IeeeTx, 'Y');
    system.spi().write(fpga::Register::IeeeTxLast, 'Z');
    auto wire = system.trace_ieee();
    ASSERT_EQ(controller.receive(), data('X'));

    // The fast source presents Y when Waterloo releases NRFD, before NDAC.
    controller.write(pet::ViaPortB, BusReleased);
    system.run_until([](const System& board) { return !board.snapshot().ieee_bus_dav_no; }, ByteBudget,
                     "Waterloo unread next byte");
    ASSERT_FALSE(system.ieee().peek_ndac_released());
    controller.write(pet::Pia2ControlA, PiaC2High.bits());
    system.run_until([](const System& board) { return board.snapshot().ieee_bus_dav_no; }, ByteBudget,
                     "Waterloo DAV release before ATN");
    controller.write(pet::ViaPortB, static_cast<uint8_t>(BusReleased & ~pet::Atn));

    // UNTALK and a fresh TALK must return Y, not skip it or repeat accepted X.
    controller.command(Untalk);
    controller.command(Talk(Device{DeviceAddress}));
    controller.command(Secondary(Channel{LoadChannel}));
    EXPECT_EQ(controller.receive(), data('Y'));
    EXPECT_EQ(controller.receive(), data('Z', Eoi::Last));
    require_sequence(wire.records(),
                     {data('X'), data('Y'), command(Untalk), command(Talk(Device{DeviceAddress})),
                      command(Secondary(Channel{LoadChannel})), data('Y'), data('Z', Eoi::Last)},
                     "Waterloo counted-read continuation");
}

// Signal traces observe physical input drivers even when no IEEE byte is transferred.
TEST_F(SystemTest, IeeeSignalTracesResolvePhysicalLevelsWithoutInitialEdges) {
    using test_observation::Signal;
    IeeeController controller(system);
    const auto start = system.time();
    auto dav = system.trace_signal(Signal::IeeeDav);
    auto atn = system.trace_signal(Signal::IeeeAtn);
    auto eoi = system.trace_signal(Signal::IeeeEoi);
    EXPECT_EQ(system.time(), start);
    EXPECT_TRUE(dav.records().empty());
    EXPECT_TRUE(atn.records().empty());
    EXPECT_TRUE(eoi.records().empty());

    // Independently assert the fitted input pins, not the fabric's CPU output snoops.
    system.io().via().inputs([](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~pet::Dav); });
    system.tick(1);
    system.io().via().inputs([](auto& inputs) { inputs.port_b |= pet::Dav; });
    system.tick(1);
    system.io().pia2().inputs([](auto& inputs) { inputs.ca1 = false; });
    system.tick(1);
    system.io().pia2().inputs([](auto& inputs) { inputs.ca1 = true; });
    system.tick(1);
    system.io().pia1().inputs([](auto& inputs) { inputs.port_a &= static_cast<uint8_t>(~pet::EoiInput); });
    system.tick(1);
    system.io().pia1().inputs([](auto& inputs) { inputs.port_a |= pet::EoiInput; });
    system.tick(1);
    unsigned first_cycle = 1;
    for (const auto* trace : {&dav, &atn, &eoi}) {
        ASSERT_EQ(trace->records().size(), 2u);
        EXPECT_EQ(trace->records()[0].at, start + Cycles{first_cycle});
        EXPECT_TRUE(trace->records()[0].before);
        EXPECT_FALSE(trace->records()[0].after);
        EXPECT_EQ(trace->records()[1].at, start + Cycles{first_cycle + 1});
        EXPECT_FALSE(trace->records()[1].before);
        EXPECT_TRUE(trace->records()[1].after);
        first_cycle += 2;
    }
}

// RX readiness is FIFO evidence, separate from active-low physical wire transitions.
TEST_F(SystemTest, IeeeSignalTraceRxReadyTracksEnqueueAndDrain) {
    using test_observation::Signal;
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    auto ready = system.trace_signal(Signal::IeeeRxReady);
    EXPECT_TRUE(ready.records().empty());
    controller.command(Unlisten);
    ASSERT_EQ(ready.records().size(), 1u);
    EXPECT_FALSE(ready.records().front().before);
    EXPECT_TRUE(ready.records().front().after);
    const auto sequence = drain_rx(system, 1, ByteBudget, "RX-ready transition");
    ASSERT_EQ(sequence.size(), 1u);
    EXPECT_EQ(sequence.front(), command(Unlisten));
    ASSERT_EQ(ready.records().size(), 2u);
    EXPECT_TRUE(ready.records().back().before);
    EXPECT_FALSE(ready.records().back().after);
    EXPECT_LT(ready.records().front().at, ready.records().back().at);
}

// Quiet wire coverage remains source-bound, movable and detached after stopping.
TEST_F(SystemTest, IeeeWireFactoryRetainsQuietCoverageAcrossMoveAndStop) {
    auto wire = system.trace_ieee();
    auto moved = std::move(wire);
    EXPECT_THROW(wire.capture(), std::logic_error);
    const auto first = system.time();
    system.tick(2);
    const auto last = system.time();
    moved.stop();
    system.tick(1);
    const auto capture = moved.capture(system.trace_window(first, last));
    EXPECT_TRUE(capture.records().empty());
    EXPECT_TRUE(capture.complete());
    EXPECT_THROW(moved.capture(system.trace_window(first, system.time())), std::out_of_range);
    EXPECT_EQ(capture.window().completed(), last);
}

// Mailbox startup must release the bus before enabling its physical GPIO outputs.
TEST_F(SystemTest, IeeeControllerInitializesPhysicalDirectionsWithoutBusGlitches) {
    bool drove_low = false;
    auto startup = system.observe([&](const System& observed) {
        const auto& pia = observed.io().pia2().state().pb;
        const auto& via = observed.io().via().state().pb;
        drove_low |= (pia.ddr & ~pia.outr) != 0 || (via.ddr & ~via.outr & (pet::Atn | pet::Nrfd)) != 0 ||
                     !observed.io().pia2().cb2() || !observed.io().pia2().ca2();
    });
    IeeeController controller(system);
    EXPECT_FALSE(drove_low);
    EXPECT_EQ(system.io().pia2().state().pb.ddr, 0xff);
    EXPECT_EQ(system.io().via().state().pb.ddr, 0x06);
    EXPECT_EQ(system.io().pia1().state().pa.ddr, 0);
    EXPECT_EQ(system.io().pia2().state().pa.ddr, 0);
    EXPECT_EQ(system.io().pia2().state().pb.outr, 0xff);
    EXPECT_EQ(system.io().via().state().pb.outr, 0xff);
    EXPECT_TRUE(system.io().pia1().ca2());
    EXPECT_TRUE(system.io().pia2().ca2());
    EXPECT_TRUE(system.io().pia2().cb2());
}

// A completed bus write does not make an interrupted mailbox safe to reuse.
TEST_F(SystemTest, IeeeControllerRejectsReuseAfterInterruptedBusOperation) {
    constexpr econopet::CpuAddress write_address{0x0400};
    constexpr econopet::CpuAddress read_address{0x0401};
    constexpr uint8_t written = 0x11;
    constexpr uint8_t unread = 0x77;
    IeeeController controller(system);
    system.poke(econopet::SramAddress{write_address.value()}, 0);
    system.poke(econopet::SramAddress{read_address.value()}, unread);
    auto interrupt = system.observe([&](const System& observed) {
        if (observed.peek(econopet::SramAddress{write_address.value()}) == written)
            throw InterruptedTransfer{};
    });
    EXPECT_THROW(controller.write(write_address, written), InterruptedTransfer);
    interrupt.reset();
    ASSERT_EQ(system.peek(econopet::SramAddress{write_address.value()}), written);
    EXPECT_TRUE(controller.peek_failed());

    // Every active entry point rejects reuse before patching memory or clocking.
    const auto stopped = system.time();
    EXPECT_THROW(controller.read(read_address), std::logic_error);
    EXPECT_THROW(controller.write(read_address, 0), std::logic_error);
    EXPECT_THROW(controller.command(Unlisten), std::logic_error);
    EXPECT_THROW(controller.data('A'), std::logic_error);
    EXPECT_THROW(controller.receive(), std::logic_error);
    EXPECT_EQ(system.time(), stopped);
    EXPECT_EQ(system.peek(econopet::SramAddress{read_address.value()}), unread);

    // Letting the old CPU command finish is not an explicit controller recovery.
    system.tick(ByteBudget);
    EXPECT_THROW(controller.read(read_address), std::logic_error);
    EXPECT_TRUE(controller.peek_failed());
}

// Independently drive a physical listener that is not ready until a later boundary.
TEST_F(SystemTest, IeeeControllerWaitsForListenerReadinessBeforeDav) {
    IeeeController controller(system);
    system.io().via().inputs(
        [](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~(pet::NrfdInput | pet::Ndac)); });
    const auto start = system.time();
    const auto ready_at = start + Cycles{20000};
    const auto accepted_at = start + Cycles{30000};
    const auto rearmed_at = start + Cycles{40000};
    bool premature_dav = false;
    auto observer = system.observe([&](const System& observed) {
        if (!(observed.time() > ready_at) && !observed.snapshot().ieee_bus_dav_no)
            premature_dav = true;
    });
    Scheduler scheduler(system);
    scheduler.at(ready_at,
                 [](System& board) { board.io().via().inputs([](auto& inputs) { inputs.port_b |= pet::NrfdInput; }); });
    scheduler.at(accepted_at, [](System& board) {
        EXPECT_FALSE(board.snapshot().ieee_bus_dav_no);
        EXPECT_EQ(board.snapshot().ieee_bus_dio_o, static_cast<uint8_t>(~'A'));
        EXPECT_FALSE(board.io().pia2().cb2());
        EXPECT_EQ(M6520_GET_PB(board.io().pia2().state().pins), static_cast<uint8_t>(~'A'));
        EXPECT_NE(board.io().via().state().pins & M6522_PB1, 0);
        board.io().via().inputs([](auto& inputs) { inputs.port_b |= pet::Ndac; });
    });
    scheduler.at(rearmed_at, [](System& board) {
        EXPECT_TRUE(board.snapshot().ieee_bus_dav_no);
        board.io().via().inputs([](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~pet::Ndac); });
    });
    controller.data('A');
    EXPECT_FALSE(premature_dav);
    EXPECT_FALSE(system.time() < rearmed_at);
    EXPECT_FALSE(controller.peek_failed());
}

// A handshake deadline invalidates the controller even between mailbox commands.
TEST_F(SystemTest, IeeeControllerRejectsReuseAfterInterruptedHandshake) {
    IeeeController controller(system);
    system.io().via().inputs(
        [](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~(pet::NrfdInput | pet::Ndac)); });
    EXPECT_THROW(system.service_until([](const System&) { return false; },
                                      [&](System&, Cycles) { controller.data('A'); }, Cycles{20000},
                                      "listener never ready"),
                 std::runtime_error);
    EXPECT_TRUE(controller.peek_failed());
    EXPECT_TRUE(system.snapshot().ieee_bus_dav_no);
    const auto stopped = system.time();
    EXPECT_THROW(controller.read(pet::ViaPortB), std::logic_error);
    EXPECT_EQ(system.time(), stopped);
}

// Captured sequence checks have no board effects and FIFO sampling consumes only on request.
TEST_F(SystemTest, IeeeTransactionsSeparateWireCaptureFromFifoConsumption) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    auto wire = system.trace_ieee();
    controller.command(Listen(Device{8}));
    controller.data('A');
    controller.data('B', Eoi::Last);
    controller.command(Unlisten);
    const std::vector<Record> expected{command(Listen(Device{8})), data('A'), data('B', Eoi::Last), command(Unlisten)};
    const auto before = system.time();
    require_sequence(wire.records(), expected, "wire");
    EXPECT_EQ(system.time(), before);
    EXPECT_TRUE(system.snapshot().ieee_rx_ready_o);
    EXPECT_FALSE(rx_empty_now(system));
    EXPECT_TRUE(system.snapshot().ieee_rx_ready_o);
    const auto head = take_rx(system);
    ASSERT_TRUE(head);
    EXPECT_EQ(*head, command(Listen(Device{8})));
    const auto rest = drain_rx(system, 3, ByteBudget, "remaining");
    EXPECT_THAT(rest, ElementsAre(data('A'), data('B', Eoi::Last), command(Unlisten)));
    EXPECT_FALSE(take_rx(system));
    EXPECT_TRUE(rx_empty_now(system));
    ASSERT_EQ(wire.times().size(), expected.size());
    for (size_t index = 1; index < wire.times().size(); ++index)
        EXPECT_LT(wire.times()[index - 1], wire.times()[index]);
    require_sequence(wire.records(), expected, "survives draining");
}

// Raw malformed-command tests remain possible, but unobserved EOI cannot drive pins.
TEST_F(SystemTest, IeeeTransactionsRawStimulusRejectsUnknownEoiBeforeClocking) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    const auto before = system.time();
    EXPECT_THROW(controller.raw_send(Record{'A', false, Eoi::Unobserved}), std::invalid_argument);
    EXPECT_EQ(system.time(), before);
    auto wire = system.trace_ieee();
    controller.raw_send(raw_record(0x19, true, Eoi::Last));
    EXPECT_THAT(wire.records(), ElementsAre(raw_record(0x19, true, Eoi::Last)));
}

// Device-to-controller EOI comes from the real wire, not FIFO status.
TEST_F(SystemTest, IeeeTransactionsReceivePreservesByteOrderAndFinalWireEoi) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    auto wire = system.trace_ieee();
    controller.command(Talk(Device{8}));
    controller.command(Secondary(Channel{0}));
    EXPECT_TRUE(system.ieee().peek_talking());

    std::vector<bool> attention_edges;
    bool previous_atn = system.snapshot().ieee_bus_atn_no;
    bool sampled_data = false;
    bool sampled_while_ready = false;
    auto handshake = system.observe([&](const System& observed) {
        const auto pins = observed.snapshot();
        if (pins.ieee_bus_atn_no != previous_atn) {
            attention_edges.push_back(pins.ieee_bus_atn_no);
            previous_atn = pins.ieee_bus_atn_no;
        }
        if (pins.cpu_clock_o && pins.cpu_we_n_o && pins.cpu_addr_o == pet::Pia2PortA) {
            sampled_data = true;
            sampled_while_ready |= pins.ieee_cpu_nrfd_no;
        }
    });
    // Queue both bytes while ATN still inhibits the source handshake.
    system.spi().write(fpga::Register::IeeeTx, 'X');
    system.spi().write(fpga::Register::IeeeTxLast, 'Y');
    EXPECT_EQ(controller.receive(), data('X'));
    EXPECT_FALSE(system.ieee().peek_nrfd_released());
    EXPECT_FALSE(system.ieee().peek_ndac_released());
    EXPECT_TRUE(system.io().pia2().ca2());
    // Unrelated SPI clocks must not start another byte while the acceptor is busy.
    EXPECT_TRUE(system.ieee().read_status().contains(fpga::IeeeStatusBit::Talking));
    EXPECT_THAT(wire.records(), ElementsAre(command(Talk(Device{8})), command(Secondary(Channel{0})), data('X')));
    EXPECT_EQ(controller.receive(), data('Y', Eoi::Last));
    EXPECT_FALSE(system.ieee().peek_nrfd_released());
    EXPECT_FALSE(system.ieee().peek_ndac_released());
    EXPECT_TRUE(system.io().pia2().ca2());
    EXPECT_TRUE(sampled_data);
    EXPECT_FALSE(sampled_while_ready);
    EXPECT_THAT(attention_edges, ElementsAre(true));
    controller.command(Untalk);
    EXPECT_FALSE(system.ieee().peek_talking());
    EXPECT_THAT(attention_edges, ElementsAre(true, false, true));

    // Passive wire capture includes received data, while RX stores commands only.
    require_sequence(
        wire.records(),
        {command(Talk(Device{8})), command(Secondary(Channel{0})), data('X'), data('Y', Eoi::Last), command(Untalk)},
        "received wire bytes");
    require_drained_sequence(system, {command(Talk(Device{8})), command(Secondary(Channel{0})), command(Untalk)},
                             ByteBudget, "received commands");
}

// A separately timed physical source checks acceptance without the FPGA talker.
TEST_F(SystemTest, IeeeControllerReceiveRearmsBeforeTheNextPhysicalByte) {
    IeeeController controller(system);
    auto wire = system.trace_ieee();
    Scheduler scheduler(system);
    const auto start = system.time();
    constexpr Cycles source_period{20000};
    scheduler.at(start + source_period, [](System& board) {
        EXPECT_NE(board.io().via().state().pins & M6522_PB1, 0);
        EXPECT_FALSE(board.io().pia2().ca2());
        board.io().pia2().inputs([](auto& inputs) { inputs.port_a = static_cast<uint8_t>(~'X'); });
        board.io().via().inputs([](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~pet::Dav); });
    });
    scheduler.at(start + source_period * 2, [](System& board) {
        EXPECT_EQ(board.io().via().state().pins & M6522_PB1, 0);
        EXPECT_TRUE(board.io().pia2().ca2());
        board.io().via().inputs([](auto& inputs) { inputs.port_b |= pet::Dav; });
    });
    scheduler.at(start + source_period * 3, [](System& board) {
        EXPECT_NE(board.io().via().state().pins & M6522_PB1, 0);
        EXPECT_FALSE(board.io().pia2().ca2());
        board.io().pia2().inputs([](auto& inputs) { inputs.port_a = static_cast<uint8_t>(~'Y'); });
        board.io().pia1().inputs([](auto& inputs) { inputs.port_a &= static_cast<uint8_t>(~EoiInput); });
        board.io().via().inputs([](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~pet::Dav); });
    });
    scheduler.at(start + source_period * 4, [](System& board) {
        EXPECT_EQ(board.io().via().state().pins & M6522_PB1, 0);
        EXPECT_TRUE(board.io().pia2().ca2());
        board.io().via().inputs([](auto& inputs) { inputs.port_b |= pet::Dav; });
    });

    EXPECT_EQ(controller.receive(), data('X'));
    EXPECT_THAT(wire.records(), ElementsAre(data('X')));
    EXPECT_FALSE(system.ieee().peek_nrfd_released());
    EXPECT_FALSE(system.ieee().peek_ndac_released());
    EXPECT_EQ(controller.receive(), data('Y', Eoi::Last));
    EXPECT_THAT(wire.records(), ElementsAre(data('X'), data('Y', Eoi::Last)));
    EXPECT_FALSE(system.ieee().peek_nrfd_released());
    EXPECT_FALSE(system.ieee().peek_ndac_released());
    EXPECT_EQ(system.io().via().state().pins & M6522_PB1, 0);
    EXPECT_FALSE(system.io().pia2().ca2());
    EXPECT_FALSE(controller.peek_failed());
}

// A source that never releases DAV cannot be treated as rearmed or reusable.
TEST_F(SystemTest, IeeeControllerReceiveRetainsFailureWhileWaitingForDavRelease) {
    IeeeController controller(system);
    system.io().pia2().inputs([](auto& inputs) { inputs.port_a = static_cast<uint8_t>(~'X'); });
    system.io().via().inputs([](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~pet::Dav); });
    EXPECT_THROW(system.service_until([](const System&) { return false; },
                                      [&](System&, Cycles) { controller.receive(); }, Cycles{30000},
                                      "source never releases DAV"),
                 std::runtime_error);
    EXPECT_TRUE(controller.peek_failed());
    EXPECT_FALSE(system.ieee().peek_nrfd_released());
    EXPECT_TRUE(system.ieee().peek_ndac_released());
    const auto stopped = system.time();
    EXPECT_THROW(controller.receive(), std::logic_error);
    EXPECT_THROW(controller.command(Untalk), std::logic_error);
    EXPECT_EQ(system.time(), stopped);
}

// Switching through command mode preserves the next unread byte and its EOI.
TEST_F(SystemTest, IeeeControllerReceiveContinuesAcrossUntalkAndTalk) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    auto wire = system.trace_ieee();
    controller.command(Talk(Device{8}));
    controller.command(Secondary(Channel{0}));
    system.spi().write(fpga::Register::IeeeTx, 'X');
    system.spi().write(fpga::Register::IeeeTxLast, 'Y');
    EXPECT_EQ(controller.receive(), data('X'));
    controller.command(Untalk);
    EXPECT_FALSE(system.ieee().peek_talking());
    controller.command(Talk(Device{8}));
    controller.command(Secondary(Channel{0}));
    EXPECT_EQ(controller.receive(), data('Y', Eoi::Last));
    EXPECT_FALSE(system.ieee().peek_nrfd_released());
    EXPECT_FALSE(system.ieee().peek_ndac_released());
    EXPECT_THAT(wire.records(),
                ElementsAre(command(Talk(Device{8})), command(Secondary(Channel{0})), data('X'), command(Untalk),
                            command(Talk(Device{8})), command(Secondary(Channel{0})), data('Y', Eoi::Last)));
    EXPECT_FALSE(controller.peek_failed());
}

// Shared active assertions reject missing and trailing records without hiding flags.
TEST_F(SystemTest, IeeeTransactionsDrainingAssertionsAreExactAndBounded) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    EXPECT_THROW(drain_rx(system, 0, ByteBudget, "bad limit"), std::invalid_argument);
    EXPECT_THROW(require_drained_sequence(system, {command(Unlisten)}, ByteBudget, "missing"), std::runtime_error);
    controller.command(Listen(Device{8}));
    controller.data('A');
    EXPECT_THROW(drain_rx(system, 1, ByteBudget, "bounded"), std::runtime_error);
    EXPECT_EQ(take_rx(system), std::optional<Record>{data('A')});
    controller.command(Unlisten);
    EXPECT_THROW(require_drained_sequence(system, {}, ByteBudget, "trailing"), std::runtime_error);
    EXPECT_FALSE(take_rx(system));
    controller.command(Unlisten);
    controller.command(Untalk);
    try {
        require_drained_sequence(system, {}, ByteBudget, "two trailing");
        FAIL() << "accepted surplus FIFO records";
    } catch (const std::runtime_error& error) {
        EXPECT_THAT(error.what(), HasSubstr("index=0"));
        EXPECT_THAT(error.what(), HasSubstr("byte=0x3f ATN=1 EOI=0"));
    }
    EXPECT_EQ(take_rx(system), std::optional<Record>{command(Untalk)});
}

// A drain's nested status/data/acknowledgment clocks share the entire operation budget.
TEST_F(SystemTest, IeeeTransactionsDrainHonorsDeadline) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    controller.command(Unlisten);
    const auto before = system.time();
    EXPECT_THROW(drain_rx(system, 2, Cycles{1}, "tiny deadline"), std::runtime_error);
    EXPECT_FALSE(system.time() > before + Cycles{1});
    EXPECT_TRUE(system.spi().peek_failed());
}

// Quiet intervals include their endpoints and never consume an existing record.
TEST_F(SystemTest, IeeeTransactionsEmptyNowIsNotAQuietInterval) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    EXPECT_TRUE(rx_empty_now(system));
    const auto before = system.time();
    require_rx_remains_empty(system, Cycles{100}, "quiet");
    EXPECT_EQ(system.time(), before + Cycles{100});
    require_rx_remains_empty(system, Cycles{0}, "empty endpoint");
    controller.command(Unlisten);
    EXPECT_THROW(require_rx_remains_empty(system, Cycles{0}, "nonempty endpoint"), std::runtime_error);
    EXPECT_TRUE(system.snapshot().ieee_rx_ready_o);
    EXPECT_EQ(take_rx(system), std::optional<Record>{command(Unlisten)});
}

// A future CPU DAV edge invalidates a quiet interval even after an empty SPI sample.
TEST_F(SystemTest, IeeeTransactionsQuietIntervalDetectsLaterCpuTransfer) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    system.cpu().assert_reset();
    test_asm::Scenario scenario(system);
    const auto code = scenario.reserve("delayed DAV", test_asm::RegionKind::Code, econopet::CpuAddress{0x0300}, 0x100);
    scenario.reserve("vectors", test_asm::RegionKind::Vectors, econopet::CpuAddress{0xfffa}, 6);
    test_asm::mos6502::Program program(scenario, code);
    program.lda(test_asm::imm(econopet::io::PiaDdrAccess.bits())).sta(pet::Pia2ControlB);
    program.lda(test_asm::imm(DioOutputs)).sta(pet::Pia2PortB);
    program.lda(test_asm::imm(PiaC2High.bits())).sta(pet::Pia2ControlB);
    program.lda(test_asm::imm(pet::Atn | pet::Nrfd)).sta(pet::ViaDdrB);
    program.lda(test_asm::imm(static_cast<uint8_t>(BusReleased & ~pet::Atn))).sta(pet::ViaPortB);
    program.lda(test_asm::imm(static_cast<uint8_t>(~Unlisten.byte()))).sta(pet::Pia2PortB);
    // LDX #255, DEX, BNE -3 is an explicit fixed-length timing delay.
    const uint8_t delay[] = {0xa2, 0xff, 0xca, 0xd0, 0xfd};
    program.raw_bytes(delay);
    program.lda(test_asm::imm(PiaC2Low.bits())).sta(pet::Pia2ControlB);
    program.jmp(program.mark("park"));
    program.install();
    system.cpu(CPU_SOFT_6502).start(code.start());
    system.tick(Cycles{0});
    EXPECT_TRUE(rx_empty_now(system));
    EXPECT_THROW(require_rx_remains_empty(system, Cycles{100000}, "delayed CPU byte"), std::runtime_error);
    EXPECT_TRUE(system.snapshot().ieee_rx_ready_o);
}

// Subscriptions disconnect cleanly and do not invent in-flight transfers at attachment.
TEST_F(SystemTest, IeeeTransactionsWireObserversComposeAndDisconnect) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    auto first = system.trace_ieee();
    {
        auto second = system.trace_ieee();
        controller.command(Unlisten);
        EXPECT_EQ(first.records(), second.records());
    }
    controller.command(Untalk);
    EXPECT_THAT(first.records(), ElementsAre(command(Unlisten), command(Untalk)));
    controller.write(pet::Pia2ControlB, PiaC2Low.bits());
    auto attached = system.trace_ieee();
    system.tick(100);
    EXPECT_TRUE(attached.records().empty());
    controller.write(pet::Pia2ControlB, PiaC2High.bits());
    controller.command(Unlisten);
    EXPECT_THAT(attached.records(), ElementsAre(command(Unlisten)));
}

// Initial attachment and edge detection must use the same resolved physical DAV.
TEST_F(SystemTest, IeeeWireTraceAttachesDuringPhysicalDavWithoutInventingAByte) {
    IeeeController controller(system);
    system.io().pia2().inputs([](auto& inputs) { inputs.port_a = static_cast<uint8_t>(~0xa5); });
    system.io().pia1().inputs([](auto& inputs) { inputs.port_a &= static_cast<uint8_t>(~EoiInput); });
    system.io().via().inputs([](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~pet::Dav); });
    auto wire = system.trace_ieee();
    system.tick(10);
    EXPECT_TRUE(wire.records().empty());

    // A release followed by a new assertion creates exactly one physical byte.
    system.io().via().inputs([](auto& inputs) { inputs.port_b |= pet::Dav; });
    system.tick(1);
    system.io().via().inputs([](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~pet::Dav); });
    system.tick(10);
    EXPECT_THAT(wire.records(), ElementsAre(data(0xa5, Eoi::Last)));
    EXPECT_TRUE(wire.capture().complete());
}

// Any participant may hold a wire low, regardless of another driver's release.
TEST_F(SystemTest, IeeeWireTraceResolvesPhysicalInputsAndOverlappingDavDrivers) {
    IeeeController controller(system);
    controller.write(pet::Pia2ControlB, PiaC2High.bits());
    controller.write(pet::Pia2PortB, 0xf0);
    system.io().pia2().inputs([](auto& inputs) {
        inputs.port_a = 0x0f;
        inputs.ca1 = false;
    });
    system.io().pia1().inputs([](auto& inputs) { inputs.port_a &= static_cast<uint8_t>(~EoiInput); });
    auto wire = system.trace_ieee();
    controller.write(pet::Pia2ControlB, PiaC2Low.bits());
    EXPECT_THAT(wire.records(), ElementsAre(raw_record(0xff, true, Eoi::Last)));

    // Hand off DAV while it remains asserted, without inventing assertion edges.
    system.io().via().inputs([](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~pet::Dav); });
    system.tick(1);
    controller.write(pet::Pia2ControlB, PiaC2High.bits());
    controller.write(pet::Pia2ControlB, PiaC2Low.bits());
    system.io().via().inputs([](auto& inputs) { inputs.port_b |= pet::Dav; });
    system.tick(1);
    EXPECT_THAT(wire.records(), ElementsAre(raw_record(0xff, true, Eoi::Last)));

    // Only a complete bus release permits another byte's DAV assertion.
    controller.write(pet::Pia2ControlB, PiaC2High.bits());
    system.io().via().inputs([](auto& inputs) { inputs.port_b &= static_cast<uint8_t>(~pet::Dav); });
    system.tick(1);
    EXPECT_THAT(wire.records(), ElementsAre(raw_record(0xff, true, Eoi::Last), raw_record(0xff, true, Eoi::Last)));
}

// The fitted PIA can assert DAV in handshake mode without a fabric DAV edge.
TEST_F(SystemTest, IeeeWireTraceObservesFittedPiaHandshakeOutput) {
    IeeeController controller(system);
    controller.write(pet::Pia2ControlB, econopet::io::PiaDdrAccess.bits());
    controller.write(pet::Pia2PortB, BusReleased);
    controller.write(pet::Pia2ControlB, econopet::io::PiaC2Handshake.bits());
    auto wire = system.trace_ieee();
    controller.write(pet::Pia2PortB, static_cast<uint8_t>(~'R'));
    EXPECT_FALSE(system.io().pia2().cb2());
    EXPECT_TRUE(system.snapshot().ieee_bus_dav_no);
    EXPECT_THAT(wire.records(), ElementsAre(data('R')));
}

// Model outputs drive the bus only where DDR selects output, not from idle latches.
TEST_F(SystemTest, IeeeWireTraceResolvesOnlyEnabledFittedGpioOutputs) {
    using econopet::io::PiaRegister;
    using econopet::io::ViaRegister;
    using econopet::io::write;
    IeeeController controller(system);
    auto& pia = system.io().pia2();
    auto& via = system.io().via();
    const auto setup = system.time();

    // Configure fitted outputs independently of the fabric's snooped registers.
    pia.set_control(PiaRegister::ControlB, econopet::io::PiaDdrAccess, setup);
    write(pia, PiaRegister::PortB, BusReleased, setup);
    pia.set_control(PiaRegister::ControlB, PiaC2High, setup);
    write(pia, PiaRegister::PortB, static_cast<uint8_t>(~'R'), setup);
    write(via, ViaRegister::DdrB, pet::Atn, setup);
    write(via, ViaRegister::PortB, static_cast<uint8_t>(BusReleased & ~pet::Atn), setup);
    ASSERT_EQ(system.snapshot().ieee_bus_dio_o, BusReleased);
    ASSERT_TRUE(system.snapshot().ieee_bus_atn_no);
    auto wire = system.trace_ieee();
    pia.set_control(PiaRegister::ControlB, PiaC2Low, system.time());
    system.tick(1);
    EXPECT_THAT(wire.records(), ElementsAre(raw_record('R', true, Eoi::More)));

    // Changing direction releases DIO and ATN while preserving the output latches.
    pia.set_control(PiaRegister::ControlB, PiaC2High, system.time());
    system.tick(1);
    pia.set_control(PiaRegister::ControlB, econopet::io::PiaDdrAccess, system.time());
    write(pia, PiaRegister::PortB, 0, system.time());
    pia.set_control(PiaRegister::ControlB, PiaC2High, system.time());
    write(via, ViaRegister::DdrB, 0, system.time());
    pia.set_control(PiaRegister::ControlB, PiaC2Low, system.time());
    system.tick(1);
    EXPECT_THAT(wire.records(), ElementsAre(raw_record('R', true, Eoi::More), data(0)));
}

// CPU-written latches cannot bypass a subsequent partial/input DDR configuration.
TEST_F(SystemTest, IeeeWireTraceCpuDirectionChangesReleaseAtnAndDio) {
    IeeeController controller(system);
    controller.write(pet::Pia2ControlB, PiaC2High.bits());
    controller.write(pet::Pia2PortB, static_cast<uint8_t>(~'R'));
    controller.write(pet::Pia2ControlB, econopet::io::PiaDdrAccess.bits());
    controller.write(pet::Pia2PortB, BusReleased);
    controller.write(pet::Pia2ControlB, PiaC2High.bits());
    controller.write(pet::ViaDdrB, pet::Atn | pet::Nrfd);
    controller.write(pet::ViaPortB, static_cast<uint8_t>(BusReleased & ~pet::Atn));
    auto wire = system.trace_ieee();
    controller.write(pet::Pia2ControlB, PiaC2Low.bits());
    EXPECT_THAT(wire.records(), ElementsAre(raw_record('R', true, Eoi::More)));

    // Only the high nibble drives DIO, with an independent low bit on the input.
    controller.write(pet::Pia2ControlB, econopet::io::PiaDdrAccess.bits());
    constexpr uint8_t high_nibble_outputs = 0xf0;
    controller.write(pet::Pia2PortB, high_nibble_outputs);
    controller.write(pet::ViaDdrB, 0);
    system.io().pia2().inputs([](auto& inputs) { inputs.port_a = 0xfe; });
    controller.write(pet::Pia2ControlB, PiaC2Low.bits());
    EXPECT_THAT(wire.records(), ElementsAre(raw_record('R', true, Eoi::More), data(0x51)));

    // All-input mode releases both retained latches, while external ATN still works.
    controller.write(pet::Pia2ControlB, econopet::io::PiaDdrAccess.bits());
    controller.write(pet::Pia2PortB, 0);
    system.io().pia2().inputs([](auto& inputs) {
        inputs.port_a = BusReleased;
        inputs.ca1 = false;
    });
    controller.write(pet::Pia2ControlB, PiaC2Low.bits());
    EXPECT_THAT(wire.records(),
                ElementsAre(raw_record('R', true, Eoi::More), data(0x51), raw_record(0, true, Eoi::More)));

    // Reenabling output directions restores the retained byte and controller ATN.
    controller.write(pet::Pia2ControlB, econopet::io::PiaDdrAccess.bits());
    controller.write(pet::Pia2PortB, BusReleased);
    controller.write(pet::ViaDdrB, pet::Atn | pet::Nrfd);
    system.io().pia2().inputs([](auto& inputs) { inputs.ca1 = true; });
    controller.write(pet::Pia2ControlB, PiaC2Low.bits());
    EXPECT_THAT(wire.records(), ElementsAre(raw_record('R', true, Eoi::More), data(0x51),
                                            raw_record(0, true, Eoi::More), raw_record('R', true, Eoi::More)));
}

// A stale controller DAV snoop is not a second bus participant.
TEST_F(SystemTest, IeeeWireTraceIgnoresStaleControllerDavAtAttachmentAndCapture) {
    using econopet::io::PiaRegister;
    IeeeController controller(system);
    controller.write(pet::Pia2ControlB, PiaC2High.bits());
    controller.write(pet::Pia2PortB, static_cast<uint8_t>(~'R'));
    controller.write(pet::Pia2ControlB, econopet::io::PiaDdrAccess.bits());
    controller.write(pet::Pia2PortB, BusReleased);
    controller.write(pet::Pia2ControlB, PiaC2Low.bits());
    auto& pia = system.io().pia2();
    pia.set_control(PiaRegister::ControlB, PiaC2High, system.time());
    system.tick(1);
    ASSERT_FALSE(system.snapshot().ieee_bus_dav_no);
    ASSERT_TRUE(pia.cb2());
    auto wire = system.trace_ieee();
    system.tick(1);
    EXPECT_TRUE(wire.records().empty());
    pia.set_control(PiaRegister::ControlB, PiaC2Low, system.time());
    system.tick(1);
    EXPECT_THAT(wire.records(), ElementsAre(data('R')));
    pia.set_control(PiaRegister::ControlB, PiaC2High, system.time());
    system.tick(1);
    pia.set_control(PiaRegister::ControlB, PiaC2Low, system.time());
    system.tick(1);
    EXPECT_THAT(wire.records(), ElementsAre(data('R'), data('R')));
}

// Preserve device DIO without also including a released controller's raw latch.
TEST_F(SystemTest, IeeeWireTraceDeviceDataIgnoresInputModeControllerLatch) {
    IeeeController controller(system);
    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    controller.command(Talk(Device{8}));
    controller.command(Secondary(Channel{0}));
    controller.write(pet::Pia2ControlB, PiaC2High.bits());
    controller.write(pet::Pia2PortB, static_cast<uint8_t>(~'R'));
    controller.write(pet::Pia2ControlB, econopet::io::PiaDdrAccess.bits());
    controller.write(pet::Pia2PortB, 0);
    controller.write(pet::Pia2ControlB, PiaC2High.bits());
    controller.write(pet::Pia2ControlA, PiaC2Low.bits());
    auto wire = system.trace_ieee();
    system.spi().write(fpga::Register::IeeeTxLast, 'X');
    controller.write(pet::ViaPortB, static_cast<uint8_t>(BusReleased & ~pet::Nrfd));
    controller.write(pet::ViaPortB, BusReleased);
    system.run_until([&](const System&) { return !wire.records().empty(); }, ByteBudget, "device DAV assertion");
    EXPECT_THAT(wire.records(), ElementsAre(data('X', Eoi::Last)));
}

// Physical IEEE outputs stay idle and external IEEE chatter is ignored while virtual drives run,
// without blocking physical cassette or keyboard accesses on shared VIA/PIA1 ports.
TEST_F(SystemTest, PhysicalIeeePortIsolatedWhilePreservingCassetteAndKeyboard) {
    using econopet::io::PiaRegister;
    using econopet::io::ViaRegister;

    // Mirror ieee_io_park_after_reset() before enabling virtual drives, then run CINT-style port init.
    auto& pia1 = system.io().pia1();
    auto& pia2 = system.io().pia2();
    auto& via = system.io().via();
    const auto setup = system.time();
    write(via, ViaRegister::PortB, 0x1e, setup);
    write(via, ViaRegister::DdrB, 0x18, setup);
    pia2.set_control(PiaRegister::ControlA, econopet::io::PiaDdrAccess, setup);
    write(pia2, PiaRegister::PortA, 0x00, setup);
    pia2.set_control(PiaRegister::ControlA, econopet::io::PiaPortAccess, setup);
    pia2.set_control(PiaRegister::ControlB, econopet::io::PiaDdrAccess, setup);
    write(pia2, PiaRegister::PortB, 0x00, setup);
    pia2.set_control(PiaRegister::ControlB, econopet::io::PiaPortAccess, setup);
    pia1.set_control(PiaRegister::ControlA, econopet::io::PiaDdrAccess, setup);
    write(pia1, PiaRegister::PortA, 0x0f, setup);
    pia1.set_control(PiaRegister::ControlA, PiaC2High, setup);

    system.ieee().write_control(fpga::IeeeControlBit::AllEmulatedUnits);
    IeeeController controller(system);

    // Clamp every external physical IEEE input low (simulating a conflicting SD2PET / unpowered drive).
    pia1.inputs([](auto& inputs) { inputs.port_a = static_cast<uint8_t>(0xffu & ~pet::EoiInput & ~0x10u); });
    pia2.inputs([](auto& inputs) {
        inputs.port_a = 0x00;
        inputs.ca1 = false;
        inputs.cb1 = false;
    });
    via.inputs([](auto& inputs) {
        inputs.port_b = static_cast<uint8_t>(0xffu & ~(pet::Dav | pet::NrfdInput | pet::Ndac));
    });

    bool physical_ieee_driven = false;
    // The virtual bus is released, but the physical connector still sees the clamps.
    const auto physical_bus = test_observation::physical_ieee_bus_levels(system);
    const auto virtual_bus = test_observation::ieee_bus_levels(system);
    EXPECT_FALSE(physical_bus.dav_released);
    EXPECT_FALSE(physical_bus.atn_released);
    EXPECT_FALSE(physical_bus.eoi_released);
    EXPECT_EQ(physical_bus.byte, 0xffu);
    EXPECT_TRUE(virtual_bus.dav_released);
    EXPECT_TRUE(virtual_bus.atn_released);
    EXPECT_TRUE(virtual_bus.eoi_released);
    EXPECT_EQ(virtual_bus.byte, 0x00u);
    auto monitor = system.observe([&](const System& board) {
        const auto& io = board.io();
        const auto& p2b = io.pia2().state().pb;
        const auto& vpb = io.via().state().pb;
        const uint8_t phys_dio = static_cast<uint8_t>(p2b.outr | ~p2b.ddr);
        const uint8_t phys_via = static_cast<uint8_t>(vpb.outr | ~vpb.ddr);
        if (phys_dio != 0xffu || !io.pia2().ca2() || !io.pia2().cb2() ||
            (phys_via & (pet::Atn | pet::Nrfd)) != (pet::Atn | pet::Nrfd)) {
            physical_ieee_driven = true;
        }
    });

    // Exercise ATN addressing, payload send, and multi-byte TALK receive (reproducing TEST 11 EOI_IN).
    controller.command(Listen(Device{8}));
    controller.command(Open(Channel{15}));
    controller.data('I');
    controller.data('0', Eoi::Last);
    controller.command(Unlisten);
    require_drained_sequence(
        system,
        {command(Listen(Device{8})), command(Open(Channel{15})), data('I'), data('0', Eoi::Last), command(Unlisten)},
        ByteBudget, "isolated listen");

    controller.write(pet::Pia1PortA, 0x09u);
    controller.command(Talk(Device{8}));
    controller.command(Secondary(Channel{15}));
    const std::string status = "00, OK,00,00\r";
    for (size_t i = 0; i + 1 < status.size(); ++i)
        system.spi().write(fpga::Register::IeeeTxStatus, static_cast<uint8_t>(status[i]));
    system.spi().write(fpga::Register::IeeeTxStatusLast, static_cast<uint8_t>(status.back()));

    for (size_t i = 0; i < status.size(); ++i) {
        const Eoi expected_eoi = (i + 1 == status.size()) ? Eoi::Last : Eoi::More;
        EXPECT_EQ(controller.receive(), data(static_cast<uint8_t>(status[i]), expected_eoi));
        if (i == 0) {
            // Between bytes while talking == true (DAV and EOI both released), $E810 passes through
            // to physical PIA1 so IRQ keyboard/cassette polling observes PA4=0 and keyboard row 9.
            EXPECT_EQ(controller.read(pet::Pia1PortA) & 0x3fu, 0x29u);
        }
    }
    controller.command(Untalk);
    EXPECT_FALSE(physical_ieee_driven);
    // Physical PIA2 stayed completely suppressed (including Port B data latches), while Wishbone
    // shadows captured the guest's CINT/controller writes for glitch-free unmount restoration.
    EXPECT_EQ(pia2.state().pa.ddr, 0x00u);
    EXPECT_EQ(pia2.state().pb.ddr, 0x00u);
    EXPECT_EQ(pia2.state().pb.outr, 0x00u);
    EXPECT_EQ(system.spi().read(fpga::Register::IeeePia2DdrB), 0xffu);
    EXPECT_EQ(system.spi().read(fpga::Register::IeeePia2ControlB) & 0x3cu, PiaC2High.bits());
    EXPECT_EQ(system.spi().read(fpga::Register::IeeeViaDdrB), 0x06u);

    // Shared VIA ORB cassette bits (PB4=~CASS2_MOTOR, PB3=CASS_WRITE) and PIA1 cassette/keyboard still work.
    controller.write(pet::ViaPortB, 0x06);
    EXPECT_EQ(via.state().pb.outr & 0x18u, 0x00u);
    EXPECT_EQ(via.state().pb.ddr & (pet::Atn | pet::Nrfd), 0x00u);
    EXPECT_EQ(system.spi().read(fpga::Register::IeeeViaOrb), 0x06u);
    controller.write(pet::Pia1ControlA, static_cast<uint8_t>(PiaC2High.bits() | 0x01u));
    EXPECT_NE(pia1.state().pa.cr & 0x01u, 0u);
    controller.write(pet::Pia1PortA, 0x05u);
    EXPECT_EQ(pia1.state().pa.outr & 0x0fu, 0x05u);
    // Idle $E810 read hits physical PIA1, observing Cassette #1 switch low on PA4 (~0x10).
    EXPECT_EQ(controller.read(pet::Pia1PortA) & 0x3fu, 0x25u);
}

} // namespace
