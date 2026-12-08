// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "framework/firmware_test.h"
#include "ieee/fixture.h"
#include "ieee/trace.h"
#include "target_diag.h"

namespace {
using econopet::CpuAddress;
using econopet::SramAddress;
using econopet::WishboneAddress;
using test_asm::imm;
using test_asm::zp;
using namespace ieee_test;

constexpr uint16_t SoftwareStackSize = 0x01f0;

/** Apply production video register encodings so CPU screen addresses match physical SPI addresses. */
void configure_screen(System& system, uint8_t columns) {
    const auto mask = columns == TARGET_DIAG_COLUMNS_80 ? pet_video_ram_mask_2kb : pet_video_ram_mask_1kb;
    const auto value = static_cast<uint8_t>((mask << ECONOPET_REG_VIDEO_RAM_MASK_LO_BIT) |
        (columns == TARGET_DIAG_COLUMNS_80 ? ECONOPET_REG_VIDEO_COL_80_MASK : 0));
    system.spi().write(fpga::Register::Video, value);
    system.poke(SramAddress{TARGET_DIAG_PET_LINE_LENGTH}, columns);
}

/** Select the same unused screen tail as CC65 conio after the installed editor's CINT. */
uint16_t mailbox_address(const System& system) {
    return system.peek(SramAddress{TARGET_DIAG_PET_LINE_LENGTH}) <= TARGET_DIAG_COLUMNS_40
               ? TARGET_DIAG_MAILBOX_40_ADDR
               : TARGET_DIAG_MAILBOX_80_ADDR;
}

/** Read a target-owned snapshot without advancing the simulated CPU. */
std::array<uint8_t, TARGET_DIAG_MAILBOX_SIZE> peek_mailbox(const System& system, uint16_t address) {
    std::array<uint8_t, TARGET_DIAG_MAILBOX_SIZE> result{};
    for (size_t i = 0; i < result.size(); ++i) {
        result[i] = system.peek(SramAddress{address + i});
    }
    return result;
}

/** Resolve a linked symbol after reading the CC65 label table once. */
CpuAddress linked_symbol(const std::string& name) {
    static const auto symbols = [] {
        std::ifstream file(ECONOPET_DRIVE_TEST_LABELS);
        if (!file) {
            throw std::runtime_error("cannot open Drive Test linker labels");
        }
        std::map<std::string, CpuAddress> result;
        std::string line;
        while (std::getline(file, line)) {
            std::istringstream fields(line);
            std::string kind, symbol;
            uint32_t address;
            if (fields >> kind >> std::hex >> address >> symbol && kind == "al") {
                result.emplace(symbol, CpuAddress{address});
            }
        }
        return result;
    }();
    const auto entry = symbols.find("." + name);
    if (entry == symbols.end()) {
        throw std::runtime_error("missing Drive Test entry " + name);
    }
    return entry->second;
}

/** Resolve a C entry using CC65's leading underscore convention. */
CpuAddress linked_entry(const std::string& name) { return linked_symbol("_" + name); }

/** Validated load address and contents shared by the two installation adapters. */
struct PrgImage {
    CpuAddress start;
    std::vector<uint8_t> contents;
};

/** Read and validate the compiled base-RAM PRG once for this test process. */
const PrgImage& read_prg() {
    static const auto image = [] {
        std::ifstream file(ECONOPET_DRIVE_TEST_PRG, std::ios::binary);
        if (!file) {
            throw std::runtime_error("cannot open Drive Test PRG");
        }
        const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
        if (bytes.size() < 3) {
            throw std::runtime_error("empty Drive Test PRG");
        }
        const uint16_t start = uint16_t{bytes[0]} | (uint16_t{bytes[1]} << 8);
        if (start != 0x0401 || bytes.size() - 2 > TARGET_DIAG_RAM_END - SoftwareStackSize - start) {
            throw std::runtime_error("Drive Test payload is outside base RAM");
        }
        const auto host_flags_index = 2 + TARGET_DIAG_HOST_FLAGS_ADDR - start;
        if (bytes.size() <= host_flags_index || bytes[host_flags_index] != TARGET_DIAG_HOST_STANDALONE) {
            throw std::runtime_error("Drive Test must load initialized standalone host flags");
        }
        return PrgImage{CpuAddress{start}, {bytes.begin() + 2, bytes.end()}};
    }();
    return image;
}

/** Register the compiled PRG in a ProgramBuilder-owned memory image. */
void install_prg(test_asm::ProgramBuilder<test_asm::Mos6502>& test) {
    const auto& image = read_prg();
    const auto payload = test.data("compiled Drive Test", image.start, image.contents.size());
    test.lower_bank("compiled Drive Test").initialize(payload, image.contents);
}

/** Install the compiled PRG directly and initialize BSS when bypassing CC65 startup. */
void install_prg(System& system) {
    const auto& image = read_prg();
    for (size_t i = 0; i < image.contents.size(); ++i) {
        system.poke(SramAddress{image.start.value() + i}, image.contents[i]);
    }

    // Zero BSS below the actual stack ceiling when bypassing CC65 startup.
    constexpr uint16_t StackBase = TARGET_DIAG_RAM_END - SoftwareStackSize;
    const auto bss = linked_entry("_BSS_RUN__").value();
    const auto bss_size = linked_entry("_BSS_SIZE__").value();
    if (bss < image.start.value() || bss + bss_size > StackBase) {
        throw std::runtime_error("Drive Test BSS is outside resident RAM");
    }
    for (size_t i = 0; i < bss_size; ++i) {
        system.poke(SramAddress{bss + i}, 0);
    }
}

    /** Seed the exported transport frame while retaining independent host and target byte images. */
    uint16_t prepare_mailbox_helper(System& system, uint8_t columns,
        const std::array<uint8_t, TARGET_DIAG_MAILBOX_SIZE>& published,
        const std::array<uint8_t, TARGET_DIAG_MAILBOX_SIZE>& pending) {
        system.cpu().assert_reset();
        install_prg(system);
        configure_screen(system, columns);
        const auto address = mailbox_address(system);
        const auto pointer = linked_entry("target_mailbox").value();
        system.poke(SramAddress{pointer}, static_cast<uint8_t>(address));
        system.poke(SramAddress{pointer + 1}, static_cast<uint8_t>(address >> 8));
        system.poke(SramAddress{linked_entry("host_attached").value()}, TARGET_DIAG_HOST_ATTACHED);
        system.poke(SramAddress{linked_entry("mailbox_seq").value()}, published[TARGET_DIAG_OFF_PUBLISHED]);
        const auto frame = linked_entry("target_status").value();
        for (size_t i = 0; i < published.size(); ++i) {
            system.poke(SramAddress{address + i}, published[i]);
            system.poke(SramAddress{frame + i}, pending[i]);
        }
        return address;
    }

    /** Call an actual linked transport helper, then remain in an interrupt-disabled caller loop. */
    void start_mailbox_helper(System& system, const std::string& name) {
        const auto entry = linked_entry(name).value();
        constexpr uint16_t Caller = 0x0300;
        const std::array<uint8_t, 7> code{0x78, 0x20, static_cast<uint8_t>(entry),
            static_cast<uint8_t>(entry >> 8), 0x4c, 0x04, 0x03};
        for (size_t i = 0; i < code.size(); ++i) {
            system.poke(SramAddress{Caller + i}, code[i]);
        }
        system.cpu(CPU_SOFT_6502).start(CpuAddress{Caller});
    }

/** Initialize the selected editor, then enter real CC65 startup with optional firmware attachment. */
uint16_t start_prg(System& system, const std::array<uint8_t, TARGET_DIAG_MAILBOX_SIZE>& mailbox,
                   bool attached = false) {
    system.cpu().assert_reset();
    system.load_rom_set(test_rom::Set::Rom4);
    install_prg(system);
    system.poke(SramAddress{0x34}, 0x00);
    system.poke(SramAddress{0x35}, 0x80);

    // CINT must run before mailbox arming because the native editor also clears the screen tail.
    constexpr uint16_t EditorReady = 0x0320;
    constexpr uint16_t EditorRelease = 0x0321;
    constexpr std::array<uint8_t, 16> startup{0x20, 0x00, 0xe0, 0xa9, 0x01, 0x8d, 0x20, 0x03,
                                            0xad, 0x21, 0x03, 0xf0, 0xfb, 0x4c,
                                            static_cast<uint8_t>(TARGET_DIAG_STARTUP_ADDR),
                                            static_cast<uint8_t>(TARGET_DIAG_STARTUP_ADDR >> 8)};
    system.poke(SramAddress{EditorReady}, 0);
    system.poke(SramAddress{EditorRelease}, 0);
    for (size_t i = 0; i < startup.size(); ++i) {
        system.poke(SramAddress{0x0300 + i}, startup[i]);
    }
    system.cpu(CPU_SOFT_6502).start(CpuAddress{0x0300});
    system.execution()
        .within(5'000'000)
        .until([](const System& board) { return board.peek(SramAddress{EditorReady}) == 1; })
        .run("Drive Test editor initialization");
    const auto address = mailbox_address(system);
    configure_screen(system, address == TARGET_DIAG_MAILBOX_80_ADDR ? TARGET_DIAG_COLUMNS_80
                                                                   : TARGET_DIAG_COLUMNS_40);
    for (size_t i = 0; i < mailbox.size(); ++i) {
        system.poke(SramAddress{address + i}, mailbox[i]);
    }
    if (attached) {
        system.spi().write(WishboneAddress{TARGET_DIAG_HOST_FLAGS_ADDR}, TARGET_DIAG_HOST_ATTACHED);
    }
    // Release the launcher without another reset, preserving CINT's initialized PIA/VIA directions.
    system.spi().write(WishboneAddress{EditorRelease}, 1);
    return address;
}

/** Host flag and stale mailbox controls supplied independently before C runtime initialization. */
struct StartupMailboxCase {
    const char* name;
    uint8_t dirt;
    uint8_t state;
    bool attached;
};

/** Observe mailbox classification before the destructive drive checks begin. */
class DrivePrgStartupTest : public FirmwareTest, public ::testing::WithParamInterface<StartupMailboxCase> {};

/** Exercise failure rendering at both supported visible screen widths. */
class DrivePrgFailureTest : public FirmwareTest, public ::testing::WithParamInterface<uint8_t> {};

/** Validate linked byte-sequence helpers against both actual video RAM address masks. */
class DrivePrgMailboxTest : public FirmwareTest, public ::testing::WithParamInterface<uint8_t> {};
} // namespace

/** Only the loaded/patched host flag selects attachment, never stale mailbox payload or controls. */
TEST_P(DrivePrgStartupTest, IdentifiesFreshHostLaunch) {
    const auto& input = GetParam();
    std::array<uint8_t, TARGET_DIAG_MAILBOX_SIZE> mailbox{};
    mailbox.fill(input.dirt);
    mailbox[TARGET_DIAG_OFF_REQUEST] = 1;
    mailbox[TARGET_DIAG_OFF_STATE] = input.state;
    mailbox[TARGET_DIAG_OFF_PHASE] = TARGET_DIAG_PHASE_NONE;
    mailbox[TARGET_DIAG_OFF_SLOT] = TARGET_DIAG_SLOT_NONE;
    if (input.attached) {
        mailbox[TARGET_DIAG_OFF_ACK] = 0;
        mailbox[TARGET_DIAG_OFF_PUBLISHED] = 0;
        mailbox[TARGET_DIAG_OFF_CONSUMED] = 0;
    }
    const auto address = start_prg(system, mailbox, input.attached);

    // Stop when main has published its initialized mailbox, before any drive service is required.
    system.execution()
        .within(5'000'000)
        .until([=](const System& board) {
            return board.peek(SramAddress{address + TARGET_DIAG_OFF_STATE}) == TARGET_DIAG_STATE_RUNNING &&
                   board.peek(SramAddress{address + TARGET_DIAG_OFF_PUBLISHED}) == 1;
        })
        .run("Drive Test startup mailbox classification");
    const auto initialized = peek_mailbox(system, address);
    EXPECT_EQ(system.peek(SramAddress{TARGET_DIAG_HOST_FLAGS_ADDR}),
              input.attached ? TARGET_DIAG_HOST_ATTACHED : TARGET_DIAG_HOST_STANDALONE);
    EXPECT_EQ(system.peek(SramAddress{linked_entry("host_attached").value()}), input.attached);
    const auto selected_mailbox = linked_entry("target_mailbox").value();
    EXPECT_EQ(system.peek(SramAddress{selected_mailbox}), static_cast<uint8_t>(address));
    EXPECT_EQ(system.peek(SramAddress{selected_mailbox + 1}), static_cast<uint8_t>(address >> 8));
    EXPECT_EQ(initialized[TARGET_DIAG_OFF_REQUEST], input.attached ? 1 : 0);
    EXPECT_EQ(initialized[TARGET_DIAG_OFF_ACK], input.attached ? 1 : 0);
    EXPECT_EQ(initialized[TARGET_DIAG_OFF_VERSION], TARGET_DIAG_VERSION);
    EXPECT_EQ(initialized[TARGET_DIAG_OFF_COMPLETED_LO], 0);
    EXPECT_EQ(initialized[TARGET_DIAG_OFF_COMPLETED_HI], 0);
    EXPECT_EQ(initialized[TARGET_DIAG_OFF_PHASE], TARGET_DIAG_PHASE_NONE);
    EXPECT_EQ(initialized[TARGET_DIAG_OFF_SLOT], TARGET_DIAG_SLOT_NONE);
}

INSTANTIATE_TEST_SUITE_P(
    Mailboxes, DrivePrgStartupTest,
    ::testing::Values(
        StartupMailboxCase{"DirtyRam", 0xa5, 0xa5, false},
        StartupMailboxCase{"PreviousPass", 1, TARGET_DIAG_STATE_PASSED, false},
        StartupMailboxCase{"PreviousFailure", 1, TARGET_DIAG_STATE_FAILED, false},
        StartupMailboxCase{"FreshHost", 0, TARGET_DIAG_STATE_IDLE, true}),
    [](const ::testing::TestParamInfo<StartupMailboxCase>& info) { return info.param.name; });

/** Exercise the linked PET-side transport and stream helpers against production firmware and FPGA I/O. */
TEST_F(FirmwareTest, DrivePrgTransportStreamsSequentialFileWithExactEoi) {
    // Mount a 4-byte sequential file on device 8 and install the compiled PRG into the 6502 test harness.
    const std::vector<uint8_t> expected{0x00, 0x42, 0xff, 0x7e};
    firmware.mount(disk_fixture::D64{}.seq("BASIC", expected));
    system.cpu().assert_reset();
    KernalFixture rom(system, test_rom::Set::Rom4);
    auto wire = system.trace_ieee();
    auto test = system.program6502();
    install_prg(test);

    const auto match = test.byte("match");
    const auto init = linked_entry("drive_bus_init");
    const auto listen = linked_entry("drive_listen");
    const auto secondary = linked_entry("drive_secondary");
    const auto send_bytes = linked_entry("drive_send_bytes");
    const auto unlisten = linked_entry("drive_unlisten");
    const auto talk = linked_entry("drive_talk");
    const auto talk_secondary = linked_entry("drive_talk_secondary");
    const auto recv_check = linked_entry("drive_recv_check");
    const auto untalk = linked_entry("drive_untalk");
    const auto payload_buf = linked_entry("payload");
    const auto bad_offset = linked_entry("drive_bad_offset");
    const std::string filename{"0:BASIC,S,R"};

    // Call the linked assembly OPEN, stream send, TALK, and stream receive/EOI verifier routines.
    const auto result =
        test.within(15'000'000).every(1000, ServiceTiming::AfterSlice, firmware.service_adapter()).run([&](auto& p) {
            rom.init_ieee(p);
            for (size_t i = 0; i < filename.size(); ++i) {
                p.lda(imm(static_cast<uint8_t>(filename[i]))).sta(payload_buf + i);
            }
            p.jsr(init)
                .lda(imm(8))
                .sta(zp(KernalWorkspace::Device))
                .jsr(listen)
                .lda(imm(0xf2))
                .jsr(secondary)
                .lda(imm(static_cast<uint8_t>(filename.size())))
                .ldx(imm(0))
                .jsr(send_bytes)
                .jsr(unlisten);
            for (size_t i = 0; i < expected.size(); ++i) {
                p.lda(imm(expected[i])).sta(payload_buf + i);
            }
            p.jsr(talk)
                .lda(imm(0x62))
                .jsr(talk_secondary)
                .lda(imm(static_cast<uint8_t>(expected.size())))
                .sta(bad_offset)
                .lda(imm(0))
                .sta(bad_offset + 1)
                .lda(imm(static_cast<uint8_t>(expected.size())))
                .ldx(imm(0))
                .jsr(recv_check)
                .sta(match)
                .jsr(untalk);
        });

    EXPECT_EQ(result[match], 1);

    // Verify the observed IEEE-488 bus trace matches exact command and final-byte EOI placement.
    std::vector<Record> records{command(Listen(Device{8})), command(Open(Channel{2}))};
    for (size_t i = 0; i < filename.size(); ++i) {
        records.push_back(data(static_cast<uint8_t>(filename[i]), i + 1 == filename.size() ? Eoi::Last : Eoi::More));
    }
    records.push_back(command(Unlisten));
    records.push_back(command(Talk(Device{8})));
    records.push_back(command(Secondary(Channel{2})));
    for (size_t i = 0; i < expected.size(); ++i) {
        records.push_back(ieee_test::data(expected[i], i + 1 == expected.size() ? Eoi::Last : Eoi::More));
    }
    records.push_back(command(Untalk));
    require_sequence(wire.records(), records, "compiled Drive Test transport");
}

/** The linked multi-sector verifier must accept distinct regions and reject a replayed first region. */
TEST_F(FirmwareTest, DrivePrgDetectsReplayedPayloadRegion) {
    constexpr uint8_t Seed = 0x42;
    constexpr uint8_t ByteStep = 17;
    constexpr uint8_t RegionStep = 31;
    constexpr size_t RegionSize = 256;
    constexpr size_t Length = 2 * RegionSize;
    std::vector<uint8_t> expected(Length);
    std::vector<uint8_t> replayed(Length);
    for (size_t i = 0; i < RegionSize; ++i) {
        const auto byte = static_cast<uint8_t>(Seed + ByteStep * i);
        expected[i] = replayed[i] = replayed[i + RegionSize] = byte;
        expected[i + RegionSize] = static_cast<uint8_t>(byte + RegionStep);
    }
    firmware.mount(disk_fixture::D64{}.seq("GOOD", expected).seq("REPLAY", replayed));
    system.cpu().assert_reset();
    KernalFixture rom(system, test_rom::Set::Rom4);
    // Put the larger caller in the unused stack reservation, with this test's software stack just below it.
    auto test = system.program6502(test_asm::Layout::Pet, {.code = test_asm::MemoryRegion{
        CpuAddress{TARGET_DIAG_RAM_END - SoftwareStackSize}, SoftwareStackSize}});
    install_prg(test);
    const auto good = test.byte("distinct regions accepted");
    const auto replay = test.byte("replayed region accepted");
    const auto payload_buf = linked_entry("payload");
    const auto bad_offset = linked_entry("drive_bad_offset");
    const auto stack = linked_symbol("sp");
    const auto pushax = linked_symbol("pushax");
    const auto pusha = linked_symbol("pusha");

    const auto result =
        test.within(30'000'000).every(1000, ServiceTiming::AfterSlice, firmware.service_adapter()).run([&](auto& p) {
            rom.init_ieee(p);
            p.jsr(linked_entry("drive_bus_init")).lda(imm(8)).sta(zp(KernalWorkspace::Device));

            for (const bool replay_file : {false, true}) {
                // OPEN through the linked transport, then construct its expected stream using the real C generator.
                p.jsr(linked_entry("drive_listen")).lda(imm(0xf2)).jsr(linked_entry("drive_secondary"));
                for (const uint8_t byte : std::string{replay_file ? "0:REPLAY,S,R" : "0:GOOD,S,R"}) {
                    p.lda(imm(byte)).jsr(linked_entry("drive_ciout"));
                }
                p.jsr(linked_entry("drive_unlisten"));

                // Initialize CC65's software stack and push destination, seed, and length (the final flag uses A).
                p.lda(imm(0)).sta(zp(stack)).lda(imm(0x7e)).sta(zp(stack + 1));
                p.lda(imm(static_cast<uint8_t>(payload_buf.value())))
                    .ldx(imm(static_cast<uint8_t>(payload_buf.value() >> 8)))
                    .jsr(pushax)
                    .lda(imm(Seed))
                    .jsr(pusha)
                    .lda(imm(0))
                    .ldx(imm(Length >> 8))
                    .jsr(pushax)
                    .lda(imm(0))
                    .jsr(linked_entry("drive_fill_payload"));

                // Compare the complete stream and EOI using the same linked verifier as the qualification runner.
                p.jsr(linked_entry("drive_talk"))
                    .lda(imm(0x62))
                    .jsr(linked_entry("drive_talk_secondary"))
                    .lda(imm(0))
                    .sta(bad_offset)
                    .lda(imm(Length >> 8))
                    .sta(bad_offset + 1)
                    .lda(imm(0))
                    .ldx(imm(Length >> 8))
                    .jsr(linked_entry("drive_recv_check"))
                    .sta(replay_file ? replay : good)
                    .jsr(linked_entry("drive_untalk"));
            }
        });

    EXPECT_EQ(result[good], 1);
    EXPECT_EQ(result[replay], 0);
    EXPECT_EQ(system.peek(SramAddress{bad_offset.value()}), 0);
    EXPECT_EQ(system.peek(SramAddress{bad_offset.value() + 1}), 1);
    EXPECT_EQ(system.peek(SramAddress{linked_entry("drive_bad_expected").value()}), Seed + RegionStep);
    EXPECT_EQ(system.peek(SramAddress{linked_entry("drive_bad_actual").value()}), Seed);
    EXPECT_EQ(system.peek(SramAddress{linked_entry("drive_bad_eoi").value()}), 0);
}

/** ROM 4 UNTALK must interrupt a talker that has already asserted DAV. */
TEST_F(FirmwareTest, DrivePrgUntalkInterruptsPendingTalkerByte) {
    // Open a 4-byte file, read the first byte, then let the talker assert DAV for byte 2 before UNTALK.
    firmware.mount(disk_fixture::D64{}.seq("BASIC", {0x41, 0x42, 0x43, 0x44}));
    system.cpu().assert_reset();
    KernalFixture rom(system, test_rom::Set::Rom4);
    auto wire = system.trace_ieee();
    auto test = system.program6502();
    install_prg(test);
    const auto received = test.byte("first byte");
    const auto completed = test.byte("untalk completed");
    const auto init = linked_entry("drive_bus_init");
    const auto listen = linked_entry("drive_listen");
    const auto secondary = linked_entry("drive_secondary");
    const auto ciout = linked_entry("drive_ciout");
    const auto unlisten = linked_entry("drive_unlisten");
    const auto talk = linked_entry("drive_talk");
    const auto talk_secondary = linked_entry("drive_talk_secondary");
    const auto acptr = linked_entry("drive_acptr");
    const auto untalk = linked_entry("drive_untalk");
    constexpr CpuAddress ViaPortB{0xe840};
    constexpr uint8_t Nrfd = 0x02;
    constexpr std::array<uint8_t, 2> ReleaseNrfd{0x09, Nrfd};
    constexpr std::array<uint8_t, 5> WaitForDav{0x2c, 0x40, 0xe8, 0x30, 0xfb};

    const auto result =
        test.within(12'000'000).every(1000, ServiceTiming::AfterSlice, firmware.service_adapter()).run([&](auto& p) {
            rom.init_ieee(p);
            p.jsr(init).lda(imm(8)).sta(zp(KernalWorkspace::Device)).jsr(listen).lda(imm(0xf2)).jsr(secondary);
            for (const uint8_t byte : std::string{"0:BASIC,S,R"}) {
                p.lda(imm(byte)).jsr(ciout);
            }
            p.jsr(unlisten).jsr(talk).lda(imm(0x62)).jsr(talk_secondary).jsr(acptr).sta(received);

            // Release NRFD and wait for DAV low while NDAC remains asserted, then invoke drive_untalk.
            p.lda(ViaPortB).raw_bytes(ReleaseNrfd).sta(ViaPortB).raw_bytes(WaitForDav);
            p.jsr(untalk).lda(imm(1)).sta(completed);
        });

    EXPECT_EQ(result[received], 0x41);
    EXPECT_EQ(result[completed], 1);
    EXPECT_NE(std::find(wire.records().begin(), wire.records().end(), command(Untalk)), wire.records().end());
}

/** A missing talker must terminate with a diagnostic and leave the bus released. */
TEST_P(DrivePrgFailureTest, TransportTimesOutWithoutTalkerPreservingScreen) {
    // Install the linked PRG with no virtual drives mounted so drive_acptr stalls waiting for DAV low.
    const auto columns = GetParam();
    const uint16_t Mailbox = columns == TARGET_DIAG_COLUMNS_40 ? TARGET_DIAG_MAILBOX_40_ADDR
                                                             : TARGET_DIAG_MAILBOX_80_ADDR;
    system.cpu().assert_reset();
    system.load_rom_set(test_rom::Set::Rom4);
    install_prg(system);
    // ROM4's editor is 40-column, so the 80-column case explicitly pairs conio geometry with 2KiB FPGA decoding.
    configure_screen(system, columns);
    const auto target_mailbox = linked_entry("target_mailbox");
    system.poke(SramAddress{target_mailbox.value()}, static_cast<uint8_t>(Mailbox));
    system.poke(SramAddress{target_mailbox.value() + 1}, static_cast<uint8_t>(Mailbox >> 8));
    system.poke(SramAddress{linked_entry("host_attached").value()}, TARGET_DIAG_HOST_STANDALONE);
    for (unsigned i = 0; i < TARGET_DIAG_MAILBOX_SIZE; ++i) {
        system.poke(SramAddress{Mailbox + i}, 0);
    }

    // Shorten the X/Y inner loop immediates in wait_via so simulation reaches the timeout path quickly.
    const auto wait = linked_entry("drive_test_wait_via");
    ASSERT_EQ(system.peek(SramAddress{wait.value() + 6}), 0xa2);
    ASSERT_EQ(system.peek(SramAddress{wait.value() + 8}), 0xa0);
    system.poke(SramAddress{wait.value() + 7}, 2);
    system.poke(SramAddress{wait.value() + 9}, 2);
    test_asm::Scenario scenario(system);
    const auto code = scenario.reserve("timeout caller", test_asm::RegionKind::Code, CpuAddress{0x0300}, 0x40);
    test_asm::mos6502::Program caller(scenario, code);
    caller.sei()
        .jsr(linked_entry("drive_bus_init"))
        .lda(imm(columns))
        .sta(zp(CpuAddress{TARGET_DIAG_PET_LINE_LENGTH}))
        .lda(imm(1))
        .sta(linked_entry("drive_test_wait_budget"))
        .lda(imm(static_cast<uint8_t>(TARGET_DIAG_RAM_END)))
        .sta(zp(CpuAddress{0x55}))
        .lda(imm(static_cast<uint8_t>(TARGET_DIAG_RAM_END >> 8)))
        .sta(zp(CpuAddress{0x56}))
        .jsr(linked_entry("drive_acptr"));
    caller.install();
    system.cpu(CPU_SOFT_6502).start(code.start());
    system.execution()
        .within(3'000'000)
        .until([&](const System& board) {
            return board.peek(SramAddress{Mailbox + TARGET_DIAG_OFF_STATE}) == TARGET_DIAG_STATE_FAILED &&
                   board.peek(SramAddress{Mailbox + TARGET_DIAG_OFF_PUBLISHED}) == 1;
        })
        .run("Drive Test missing talker timeout");

    // Verify the committed timeout detail and confirm all IEEE lines returned high.
    EXPECT_EQ(system.peek(SramAddress{Mailbox + TARGET_DIAG_OFF_DETAIL_ID}), 1);
    EXPECT_EQ(system.peek(SramAddress{Mailbox + TARGET_DIAG_OFF_ACTUAL}), 4);
    EXPECT_NE(system.peek(SramAddress{linked_entry("drive_timeout_bus").value()}) & 0x80, 0);
    const auto pins = system.snapshot();
    EXPECT_TRUE(pins.ieee_bus_atn_no);
    EXPECT_TRUE(pins.ieee_bus_dav_no);
    EXPECT_TRUE(pins.ieee_cpu_nrfd_no);
    EXPECT_TRUE(pins.ieee_cpu_ndac_no);
    EXPECT_TRUE(pins.ieee_bus_eoi_no);

    // Publication must leave the rendered failure banner in visible screen memory.
    const std::string banner{"DRIVE TEST FAILED"};
    for (size_t i = 0; i < banner.size(); ++i) {
        EXPECT_EQ(system.peek(SramAddress{0x8000 + i}), static_cast<uint8_t>(banner[i]));
    }
    EXPECT_EQ(system.peek(SramAddress{Mailbox - 1}), static_cast<uint8_t>(' '));
    const auto failure = peek_mailbox(system, Mailbox);
    for (size_t i = 0; i < failure.size(); ++i) {
        EXPECT_EQ(system.spi().read(WishboneAddress{Mailbox + i}), failure[i]);
    }
    system.execution().within(100'000).run("Drive Test sticky failure halt");
    EXPECT_EQ(peek_mailbox(system, Mailbox), failure);
}

INSTANTIATE_TEST_SUITE_P(ScreenWidths, DrivePrgFailureTest,
                        ::testing::Values(TARGET_DIAG_COLUMNS_40, TARGET_DIAG_COLUMNS_80));

/** Byte publication wrap is committed only after consumption, without overwriting host controls. */
TEST_P(DrivePrgMailboxTest, PublicationWrapWaitsForConsumptionAndCommitsPayloadLast) {
    std::array<uint8_t, TARGET_DIAG_MAILBOX_SIZE> old{};
    std::array<uint8_t, TARGET_DIAG_MAILBOX_SIZE> pending{};
    for (size_t i = 0; i < old.size(); ++i) {
        old[i] = static_cast<uint8_t>(0x30 + i);
        pending[i] = static_cast<uint8_t>(0x90 + i);
    }
    old[TARGET_DIAG_OFF_REQUEST] = 0x73;
    old[TARGET_DIAG_OFF_ACK] = 0x72;
    old[TARGET_DIAG_OFF_PUBLISHED] = 0xff;
    old[TARGET_DIAG_OFF_CONSUMED] = 0xfe;
    const auto address = prepare_mailbox_helper(system, GetParam(), old, pending);
    start_mailbox_helper(system, "target_diag_commit");

    // The outstanding publication freezes every mailbox byte, even as the compiled helper runs.
    system.execution().within(100'000).run("Drive Test held wrapped publication");
    EXPECT_EQ(peek_mailbox(system, address), old);
    for (size_t i = 0; i < old.size(); ++i) {
        EXPECT_EQ(system.spi().read(WishboneAddress{address + i}), old[i]);
    }

    // Acknowledge through physical SPI and observe the exact final publication store one cycle at a time.
    system.spi().write(WishboneAddress{address + TARGET_DIAG_OFF_CONSUMED}, 0xff);
    system.execution()
        .within(100'000)
        .service([](System& board, econopet::Cycles) { board.tick(1); })
        .until([=](const System& board) {
            return board.peek(SramAddress{address + TARGET_DIAG_OFF_PUBLISHED}) == 0;
        })
        .run("Drive Test wrapped publication commit");
    auto expected = pending;
    expected[TARGET_DIAG_OFF_REQUEST] = old[TARGET_DIAG_OFF_REQUEST];
    expected[TARGET_DIAG_OFF_ACK] = old[TARGET_DIAG_OFF_ACK];
    expected[TARGET_DIAG_OFF_PUBLISHED] = 0;
    expected[TARGET_DIAG_OFF_CONSUMED] = 0xff;
    // Reserved bytes and host-owned ARG0..ARG3 must remain untouched by target publication.
    for (size_t i = TARGET_DIAG_PAYLOAD_LAST + 1; i < expected.size(); ++i) {
        expected[i] = old[i];
    }
    EXPECT_EQ(peek_mailbox(system, address), expected);
    for (size_t i = 0; i < expected.size(); ++i) {
        EXPECT_EQ(system.spi().read(WishboneAddress{address + i}), expected[i]);
    }
}

/** A wrapped command waits for prior publication consumption before changing ACK from $FF to $00. */
TEST_P(DrivePrgMailboxTest, CommandWrapWaitsForPriorPublicationConsumption) {
    std::array<uint8_t, TARGET_DIAG_MAILBOX_SIZE> old{};
    old.fill(0x5a);
    old[TARGET_DIAG_OFF_REQUEST] = 0;
    old[TARGET_DIAG_OFF_ACK] = 0xff;
    old[TARGET_DIAG_OFF_PUBLISHED] = 0xff;
    old[TARGET_DIAG_OFF_CONSUMED] = 0xfe;
    const auto address = prepare_mailbox_helper(system, GetParam(), old, {});
    start_mailbox_helper(system, "target_diag_next_cycle");

    // A numerically smaller request is new, but must not supersede the unconsumed snapshot.
    system.execution().within(100'000).run("Drive Test held wrapped command");
    EXPECT_EQ(peek_mailbox(system, address), old);
    EXPECT_EQ(system.spi().read(WishboneAddress{address + TARGET_DIAG_OFF_ACK}), 0xff);

    // Host consumption unlocks command acceptance without changing any published payload byte.
    system.spi().write(WishboneAddress{address + TARGET_DIAG_OFF_CONSUMED}, 0xff);
    system.execution()
        .within(100'000)
        .until([=](const System& board) { return board.peek(SramAddress{address + TARGET_DIAG_OFF_ACK}) == 0; })
        .run("Drive Test wrapped command acceptance");
    auto expected = old;
    expected[TARGET_DIAG_OFF_ACK] = 0;
    expected[TARGET_DIAG_OFF_CONSUMED] = 0xff;
    EXPECT_EQ(peek_mailbox(system, address), expected);
    EXPECT_EQ(system.spi().read(WishboneAddress{address + TARGET_DIAG_OFF_ACK}), 0);
}

INSTANTIATE_TEST_SUITE_P(ScreenWidths, DrivePrgMailboxTest,
                        ::testing::Values(TARGET_DIAG_COLUMNS_40, TARGET_DIAG_COLUMNS_80));

/** Hold immutable linked-target publications until SPI consumption permits the next progress snapshot. */
TEST_F(FirmwareTest, DrivePrgHoldsPublicationUntilConsumed) {
    // Mount eight blank D64/D80/D82 containers matching the qualification slot layout.
    constexpr uint8_t FullFormatPhase = 0;
    constexpr std::array<size_t, 8> sizes{174848, 174848, 533248, 533248, 1066496, 1066496, 174848, 174848};
    constexpr std::array<const char*, 8> names{"u8d0.d64",  "u8d1.d64",  "u9d0.d80",  "u9d1.d80",
                                               "u10d0.d82", "u10d1.d82", "u11d0.d64", "u11d1.d64"};
    for (size_t i = 0; i < sizes.size(); ++i) {
        firmware.mount(std::vector<uint8_t>(sizes[i], static_cast<uint8_t>(0x31 + i)), names[i],
                       static_cast<unsigned>(i));
    }

    // Patch firmware attachment after editor initialization and request the first cycle.
    auto wire = system.trace_ieee();
    std::array<uint8_t, TARGET_DIAG_MAILBOX_SIZE> launch{};
    launch[TARGET_DIAG_OFF_REQUEST] = 1;
    const auto address = start_prg(system, launch, true);

    // Observe the committed running snapshot before permitting progress publication.
    system.execution()
        .within(5'000'000)
        .every(1000, ServiceTiming::AfterSlice, firmware.service_adapter())
        .until([=](const System& board) {
            return board.peek(SramAddress{address + TARGET_DIAG_OFF_PUBLISHED}) == 1;
        })
        .run("Drive Test initial running publication");
    const auto initial = peek_mailbox(system, address);
    ASSERT_EQ(initial[TARGET_DIAG_OFF_STATE], TARGET_DIAG_STATE_RUNNING);
    ASSERT_EQ(initial[TARGET_DIAG_OFF_ACK], 1);
    ASSERT_EQ(initial[TARGET_DIAG_OFF_CONSUMED], 0);

    // Let the first format finish internally, while the published payload remains frozen.
    system.execution()
        .within(30'000'000)
        .every(1000, ServiceTiming::AfterSlice, firmware.service_adapter())
        .until([](const System& board) {
            return board.peek(SramAddress{linked_entry("target_status").value() + TARGET_DIAG_OFF_COMPLETED_LO}) == 1;
        })
        .run("Drive Test first format awaiting consumption");
    EXPECT_EQ(peek_mailbox(system, address), initial);

    // Read the frozen bytes through physical SPI/Wishbone addressing, then acknowledge that publication.
    for (size_t i = 0; i < initial.size(); ++i) {
        EXPECT_EQ(system.spi().read(WishboneAddress{address + i}), initial[i]);
    }
    EXPECT_EQ(peek_mailbox(system, address), initial);
    system.spi().write(WishboneAddress{address + TARGET_DIAG_OFF_CONSUMED}, initial[TARGET_DIAG_OFF_PUBLISHED]);
    system.execution()
        .within(100'000)
        .until([=](const System& board) {
            return board.peek(SramAddress{address + TARGET_DIAG_OFF_PUBLISHED}) == 2;
        })
        .run("Drive Test first format snapshot");
    const auto first = peek_mailbox(system, address);
    ASSERT_EQ(first[TARGET_DIAG_OFF_STATE], TARGET_DIAG_STATE_RUNNING);
    EXPECT_EQ(first[TARGET_DIAG_OFF_COMPLETED_LO], 1);
    EXPECT_EQ(first[TARGET_DIAG_OFF_COMPLETED_HI], 0);
    EXPECT_EQ(first[TARGET_DIAG_OFF_PHASE], FullFormatPhase);
    EXPECT_EQ(first[TARGET_DIAG_OFF_SLOT], 0);

    // Hold the completed-format snapshot while the target reaches the next completed case.
    system.execution()
        .within(5'000'000)
        .every(1000, ServiceTiming::AfterSlice, firmware.service_adapter())
        .until([](const System& board) {
            return board.peek(SramAddress{linked_entry("target_status").value() + TARGET_DIAG_OFF_COMPLETED_LO}) == 2;
        })
        .run("Drive Test next progress awaiting consumption");
    EXPECT_EQ(peek_mailbox(system, address), first);
    system.spi().write(WishboneAddress{address + TARGET_DIAG_OFF_CONSUMED}, first[TARGET_DIAG_OFF_PUBLISHED]);
    system.execution()
        .within(100'000)
        .until([=](const System& board) {
            return board.peek(SramAddress{address + TARGET_DIAG_OFF_PUBLISHED}) == 3;
        })
        .run("Drive Test next progress snapshot");
    const auto next = peek_mailbox(system, address);
    EXPECT_EQ(next[TARGET_DIAG_OFF_COMPLETED_LO], 2);
    EXPECT_EQ(next[TARGET_DIAG_OFF_COMPLETED_HI], 0);
    EXPECT_EQ(next[TARGET_DIAG_OFF_PHASE], FullFormatPhase);
    EXPECT_EQ(next[TARGET_DIAG_OFF_SLOT], 1);
    EXPECT_EQ(system.peek(SramAddress{0x34}), 0);
    EXPECT_EQ(system.peek(SramAddress{0x35}), 0x80);
    EXPECT_EQ(system.peek(SramAddress{TARGET_DIAG_HOST_FLAGS_ADDR}), TARGET_DIAG_HOST_ATTACHED);

    std::vector<Record> format{command(Listen(Device{8})), command(Open(Channel{15})), command(Unlisten),
                               command(Listen(Device{8})), command(Secondary(Channel{15}))};
    const std::string command_bytes = "N0:U8D0,80";
    for (size_t i = 0; i < command_bytes.size(); ++i) {
        format.push_back(
            data(static_cast<uint8_t>(command_bytes[i]), i + 1 == command_bytes.size() ? Eoi::Last : Eoi::More));
    }
    format.push_back(command(Unlisten));
    ASSERT_GE(wire.records().size(), format.size());
    EXPECT_TRUE(std::equal(format.begin(), format.end(), wire.records().begin()));
}
