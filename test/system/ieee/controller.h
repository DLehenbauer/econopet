// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet
#pragma once

#include "fixture.h"
#include "system.h"
#include "transactions.h"

// RAM mailbox program acts as a PET controller. Every I/O transaction executes
// on the production soft 6502 through top.sv decoding, never RTL backdoors.
// Reserves mailbox, code, stack and vectors. Construct before enabling the drive.
class IeeeController {
public:
    // Installs the mailbox, releases IEEE outputs and configures physical GPIO directions.
    explicit IeeeController(System& system) : system_(system) {
        test_asm::Scenario scenario(system_);
        scenario.reserve("mailbox", test_asm::RegionKind::Mailbox, CommandMailbox, 5);
        scenario.reserve("stack", test_asm::RegionKind::Stack, econopet::CpuAddress{0x0100}, 0x100);
        scenario.reserve("vectors", test_asm::RegionKind::Vectors, econopet::CpuAddress{0xfffa}, 6);
        const auto code = scenario.reserve("controller", test_asm::RegionKind::Code, ieee_test::HarnessStart, 0x100);
        test_asm::mos6502::Program program(scenario, code);
        const auto poll = program.mark("poll");
        const auto do_transfer = program.label("do_transfer");
        const auto do_send = program.label("do_send");
        const auto do_receive = program.label("do_receive");
        const auto done = program.label("done");
        // Dispatch single-register RPCs or full native 6502 IEEE byte handshakes.
        program.emit(test_asm::mos6502::lda_abs(CommandMailbox));
        program.emit(test_asm::mos6502::beq(poll));
        program.emit(test_asm::mos6502::cmp_imm(MailboxTransfer));
        program.emit(test_asm::mos6502::beq(do_transfer));
        program.emit(test_asm::mos6502::cmp_imm(MailboxSend));
        program.emit(test_asm::mos6502::beq(do_send));
        program.emit(test_asm::mos6502::jmp_abs(do_receive));
        // Execute one self-modified LDA/STA instruction for direct read()/write().
        program.bind(do_transfer);
        program.emit(test_asm::mos6502::lda_abs(WriteMailbox));
        const auto transfer = program.mark("transfer");
        program.emit(test_asm::mos6502::sta_abs(pet::Pia1PortA));
        program.emit(test_asm::mos6502::sta_abs(ReadMailbox));
        program.bind(done);
        program.emit(test_asm::mos6502::lda_imm(MailboxIdle));
        program.emit(test_asm::mos6502::sta_abs(CommandMailbox));
        program.emit(test_asm::mos6502::jmp_abs(poll));
        // Execute the complete PET talker 3-wire handshake natively on the soft 6502.
        program.bind(do_send);
        program.emit(test_asm::mos6502::lda_abs(AuxMailbox0));
        program.emit(test_asm::mos6502::sta_abs(pet::ViaPortB));
        program.emit(test_asm::mos6502::lda_abs(AuxMailbox1));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia1ControlA));
        program.emit(test_asm::mos6502::lda_imm(ieee_test::PiaC2High.bits()));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia2ControlA));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia2ControlB));
        program.emit(test_asm::mos6502::lda_abs(WriteMailbox));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia2PortB));
        const auto wait_nrfd = program.mark("wait_nrfd");
        program.emit(test_asm::mos6502::lda_abs(pet::ViaPortB));
        program.emit(test_asm::mos6502::and_imm(pet::NrfdInput | pet::Ndac));
        program.emit(test_asm::mos6502::cmp_imm(pet::NrfdInput));
        program.emit(test_asm::mos6502::bne(wait_nrfd));
        program.emit(test_asm::mos6502::lda_imm(ieee_test::PiaC2Low.bits()));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia2ControlB));
        const auto wait_ndac_hi = program.mark("wait_ndac_hi");
        program.emit(test_asm::mos6502::lda_abs(pet::ViaPortB));
        program.emit(test_asm::mos6502::and_imm(pet::Ndac));
        program.emit(test_asm::mos6502::beq(wait_ndac_hi));
        program.emit(test_asm::mos6502::lda_imm(ieee_test::PiaC2High.bits()));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia2ControlB));
        const auto wait_ndac_lo = program.mark("wait_ndac_lo");
        program.emit(test_asm::mos6502::lda_abs(pet::ViaPortB));
        program.emit(test_asm::mos6502::and_imm(pet::Ndac));
        program.emit(test_asm::mos6502::bne(wait_ndac_lo));
        program.emit(test_asm::mos6502::lda_imm(ieee_test::BusReleased));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia2PortB));
        program.emit(test_asm::mos6502::lda_imm(ieee_test::PiaC2High.bits()));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia1ControlA));
        program.emit(test_asm::mos6502::jmp_abs(done));
        // Execute the complete PET acceptor 3-wire handshake natively on the soft 6502.
        program.bind(do_receive);
        program.emit(test_asm::mos6502::lda_imm(ieee_test::PiaC2Low.bits()));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia2ControlA));
        program.emit(test_asm::mos6502::lda_imm(AcceptorBusy));
        program.emit(test_asm::mos6502::sta_abs(pet::ViaPortB));
        program.emit(test_asm::mos6502::lda_imm(ieee_test::BusReleased));
        program.emit(test_asm::mos6502::sta_abs(pet::ViaPortB));
        const auto wait_dav_lo = program.mark("wait_dav_lo");
        program.emit(test_asm::mos6502::lda_abs(pet::ViaPortB));
        program.emit(test_asm::mos6502::and_imm(pet::Dav));
        program.emit(test_asm::mos6502::bne(wait_dav_lo));
        program.emit(test_asm::mos6502::lda_imm(AcceptorBusy));
        program.emit(test_asm::mos6502::sta_abs(pet::ViaPortB));
        program.emit(test_asm::mos6502::lda_abs(pet::Pia1PortA));
        program.emit(test_asm::mos6502::sta_abs(AuxMailbox0));
        program.emit(test_asm::mos6502::lda_abs(pet::ViaPortB));
        program.emit(test_asm::mos6502::sta_abs(AuxMailbox1));
        program.emit(test_asm::mos6502::lda_abs(pet::Pia2PortA));
        program.emit(test_asm::mos6502::sta_abs(ReadMailbox));
        program.emit(test_asm::mos6502::lda_imm(ieee_test::PiaC2High.bits()));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia2ControlA));
        const auto wait_dav_hi = program.mark("wait_dav_hi");
        program.emit(test_asm::mos6502::lda_abs(pet::ViaPortB));
        program.emit(test_asm::mos6502::and_imm(pet::Dav));
        program.emit(test_asm::mos6502::beq(wait_dav_hi));
        program.emit(test_asm::mos6502::lda_imm(ieee_test::PiaC2Low.bits()));
        program.emit(test_asm::mos6502::sta_abs(pet::Pia2ControlA));
        program.emit(test_asm::mos6502::jmp_abs(done));
        transfer_opcode_ = program.address(transfer);
        program.install();
        system_.poke(econopet::SramAddress{CommandMailbox.value()}, MailboxIdle);
        system_.cpu(CPU_SOFT_6502).start(ieee_test::HarnessStart);
        system_.tick(StartupBudget);
        write(pet::Pia1ControlA, ieee_test::PiaC2High.bits());
        write(pet::Pia2ControlA, ieee_test::PiaC2High.bits());
        // Preload released DIO before enabling all eight PIA2 port-B outputs.
        write(pet::Pia2ControlB, ieee_test::PiaC2High.bits());
        write(pet::Pia2PortB, ieee_test::BusReleased);
        write(pet::Pia2ControlB, econopet::io::PiaDdrAccess.bits());
        write(pet::Pia2PortB, ieee_test::DioOutputs);
        write(pet::Pia2ControlB, ieee_test::PiaC2High.bits());
        // Only ATN/NRFD are VIA GPIO outputs, leaving all handshake inputs enabled.
        write(pet::ViaPortB, ieee_test::BusReleased);
        write(pet::ViaDdrB, pet::Atn | pet::Nrfd);
    }
    IeeeController(const IeeeController&) = delete;
    IeeeController& operator=(const IeeeController&) = delete;
    IeeeController(IeeeController&&) = delete;
    IeeeController& operator=(IeeeController&&) = delete;

    // Interrupted mailbox or handshake work permanently invalidates this controller.
    bool peek_failed() const { return failed_; }
    // Synchronously executes one CPU write while preserving IEEE role state.
    void write(econopet::CpuAddress address, uint8_t value) { transfer(address, value, Access::Write); }
    // Synchronously executes one CPU read, including production I/O injection.
    uint8_t read(econopet::CpuAddress address) { return transfer(address, 0, Access::Read); }
    // Send a checked IEEE command with ATN asserted and EOI released.
    void command(ieee_test::Command value) {
        raw_send(ieee_test::command(value));
        if (value.category() == ieee_test::CommandCategory::Unlisten
            || value.category() == ieee_test::CommandCategory::Untalk) release_atn();
    }
    // End an ATN phase without advertising readiness for another data byte.
    void release_atn() { write(pet::ViaPortB, AcceptorBusy); }
    // Send payload with ATN released and an explicit final-byte EOI policy.
    void data(uint8_t value, ieee_test::Eoi eoi = ieee_test::Eoi::More) {
        raw_send(ieee_test::data(value, eoi));
    }
    // Deliberate wire-level escape for unusual command bytes and flag combinations.
    void raw_send(ieee_test::Record record) {
        record = ieee_test::raw_record(record.data, record.atn, record.eoi);
        if (failed_)
            throw system_.failure<std::logic_error>("IEEE controller", "reuse after interrupted transfer or handshake");
        try {
            if (system_.peek(econopet::SramAddress{CommandMailbox.value()}) != MailboxIdle)
                throw system_.failure<std::logic_error>("IEEE controller", "CPU I/O mailbox is not idle");
            system_.poke(econopet::SramAddress{WriteMailbox.value()}, static_cast<uint8_t>(~record.data));
            system_.poke(econopet::SramAddress{AuxMailbox0.value()},
                         record.atn ? AtnAsserted : ieee_test::BusReleased);
            system_.poke(econopet::SramAddress{AuxMailbox1.value()},
                         (record.eoi == ieee_test::Eoi::Last ? ieee_test::PiaC2Low : ieee_test::PiaC2High).bits());
            system_.poke(econopet::SramAddress{CommandMailbox.value()}, MailboxSend);
            system_.run_until(
                [](const System& observed) {
                    return observed.peek(econopet::SramAddress{CommandMailbox.value()}) == MailboxIdle;
                },
                HandshakeBudget, "IEEE handshake: raw_send");
        } catch (...) {
            failed_ = true;
            throw;
        }
    }
    // Receives one byte and its EOI state using the PET acceptor handshake.
    ieee_test::Record receive() {
        if (failed_)
            throw system_.failure<std::logic_error>("IEEE controller", "reuse after interrupted transfer or handshake");
        try {
            if (system_.peek(econopet::SramAddress{CommandMailbox.value()}) != MailboxIdle)
                throw system_.failure<std::logic_error>("IEEE controller", "CPU I/O mailbox is not idle");
            system_.poke(econopet::SramAddress{CommandMailbox.value()}, MailboxReceive);
            system_.run_until(
                [](const System& observed) {
                    return observed.peek(econopet::SramAddress{CommandMailbox.value()}) == MailboxIdle;
                },
                HandshakeBudget, "IEEE handshake: receive");
            const auto eoi = (system_.peek(econopet::SramAddress{AuxMailbox0.value()}) & ieee_test::EoiInput) == 0
                ? ieee_test::Eoi::Last : ieee_test::Eoi::More;
            const bool atn = (system_.peek(econopet::SramAddress{AuxMailbox1.value()}) & pet::Atn) == 0;
            const uint8_t value = static_cast<uint8_t>(~system_.peek(econopet::SramAddress{ReadMailbox.value()}));
            return ieee_test::raw_record(value, atn, eoi);
        } catch (...) {
            failed_ = true;
            throw;
        }
    }
private:
    enum class Access { Read, Write };
    static constexpr econopet::CpuAddress CommandMailbox{0x0203};
    static constexpr econopet::CpuAddress WriteMailbox{0x0204};
    static constexpr econopet::CpuAddress ReadMailbox{0x0205};
    static constexpr econopet::CpuAddress AuxMailbox0{0x0206};
    static constexpr econopet::CpuAddress AuxMailbox1{0x0207};
    enum MailboxState : uint8_t { MailboxIdle = 0, MailboxTransfer = 1, MailboxSend = 2, MailboxReceive = 3 };
    static constexpr uint8_t AtnAsserted = ieee_test::BusReleased & ~pet::Atn;
    static constexpr uint8_t AcceptorBusy = ieee_test::BusReleased & ~pet::Nrfd;
    static constexpr econopet::Cycles StartupBudget = 2000;
    static constexpr econopet::Cycles TransferBudget = 10000;
    static constexpr econopet::Cycles HandshakeBudget = TransferBudget * 200;
    // Changes the instruction only while the CPU is parked in the mailbox loop.
    uint8_t transfer(econopet::CpuAddress address, uint8_t value, Access access) {
        if (failed_)
            throw system_.failure<std::logic_error>("IEEE controller", "reuse after interrupted transfer or handshake");
        try {
            if (system_.peek(econopet::SramAddress{CommandMailbox.value()}) != MailboxIdle)
                throw system_.failure<std::logic_error>("IEEE controller", "CPU I/O mailbox is not idle");
            // Patch the parked instruction before publishing its mailbox command.
            const auto instruction = access == Access::Write
                ? test_asm::mos6502::sta_abs(address) : test_asm::mos6502::lda_abs(address);
            for (size_t offset = 0; offset < instruction.bytes.size(); ++offset)
                system_.poke(econopet::SramAddress{(transfer_opcode_ + offset).value()}, instruction.bytes[offset]);
            system_.poke(econopet::SramAddress{WriteMailbox.value()}, value);
            system_.poke(econopet::SramAddress{CommandMailbox.value()}, MailboxTransfer);
            // The CPU acknowledgement makes the result safe to read.
            system_.run_until([](const System& observed) { return observed.peek(econopet::SramAddress{CommandMailbox.value()}) == MailboxIdle; },
                            TransferBudget, "CPU I/O mailbox");
            return system_.peek(econopet::SramAddress{ReadMailbox.value()});
        } catch (...) {
            failed_ = true;
            throw;
        }
    }
    System& system_;
    econopet::CpuAddress transfer_opcode_;
    bool failed_ = false;
};
