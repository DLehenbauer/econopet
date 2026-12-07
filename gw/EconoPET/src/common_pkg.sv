// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`timescale 1ns / 1ps

package common_pkg;
    // ========================================================================
    // BEGIN SHARED HARDWARE CONTRACT
    //
    // EconoPET hardware contract used for communication between the MCU and FPGA.
    // *_BIT is an index, *_MASK a mask, and *_ADDR a byte address.
    //
    // IMPORTANT: Keep exported C/C++ definitions in `fw/src/hardware_contract.h`
    //            in sync with their counterparts here. RTL-only definitions
    //            and derivations are retained alongside them.
    //            The generated `system.HardwareContract.MatchesCommonPackage`
    //            test enforces consistency.
    // ========================================================================

    // CPU and Wishbone buses are byte-addressed.
    localparam int unsigned DATA_WIDTH      = 8;                    // 6502 and Wishbone data buses are 1 byte wide.
    localparam int unsigned CPU_ADDR_WIDTH  = 16;
    localparam int unsigned RAM_ADDR_WIDTH  = 17;
    localparam int unsigned BRAM_ADDR_WIDTH = 12;
    localparam int unsigned WB_ADDR_WIDTH   = 20;

    // Note: WB_RAM_DECODE_PREFIX reserves an extra bit for the RAM address.  This double
    //       maps the RAM address space as follows:
    //
    //         $00000-$1ffff -> $00000-$1ffff
    //         $20000-$3ffff -> $00000-$1ffff
    //
    //       This allows SPI / wishbone reads and writes to "wrap-around".  This
    //       is particularly useful for 'read_next' at 0x1ffff, which otherwise
    //       would stall indefinitely because attempting to read $20000 would
    //       deselect the wishbone RAM peripheral.
    localparam WB_RAM_DECODE_PREFIX  = 2'b00;
    localparam WB_REG_DECODE_PREFIX  = 4'b0100;
    localparam WB_CRTC_DECODE_PREFIX = 4'b0101;
    localparam WB_KBD_DECODE_PREFIX  = 5'b01100;
    localparam WB_BRAM_DECODE_PREFIX = 5'b01101;
    localparam WB_IEEE_DECODE_PREFIX = 5'b01110;
    localparam WB_IO_DECODE_PREFIX   = 13'b0111_1000_0000_0;
    localparam logic [WB_ADDR_WIDTH-1:0] WB_RAM_BASE_ADDR = {WB_RAM_DECODE_PREFIX, 18'b0};
    localparam logic [WB_ADDR_WIDTH-1:0] WB_REG_BASE_ADDR = {WB_REG_DECODE_PREFIX, 16'b0};
    localparam logic [WB_ADDR_WIDTH-1:0] WB_CRTC_BASE_ADDR = {WB_CRTC_DECODE_PREFIX, 16'b0};
    localparam logic [WB_ADDR_WIDTH-1:0] WB_KBD_BASE_ADDR = {WB_KBD_DECODE_PREFIX, 15'b0};
    localparam logic [WB_ADDR_WIDTH-1:0] WB_BRAM_BASE_ADDR = {WB_BRAM_DECODE_PREFIX, 15'b0};
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_BASE_ADDR = {WB_IEEE_DECODE_PREFIX, 15'b0};
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IO_BASE_ADDR = {WB_IO_DECODE_PREFIX, 7'b0};

    //
    // Register file
    //

    // Register 0: Status (Read-only)
    localparam int unsigned REG_STATUS                   = 0;
    localparam int unsigned REG_STATUS_TEXT_MODE_BIT     = 0;   // VIA CA2 (0 = upper/graphics, 1 = lower/upper)
    localparam int unsigned REG_STATUS_CRT_BIT           = 1;   // Diagonal CRT size (0 = 12", 1 = 9")
    localparam int unsigned REG_STATUS_KEYBOARD_BIT      = 2;   // Keyboard Type (0 = Business, 1 = Graphics)
    localparam int unsigned REG_STATUS_BP_HALT_BIT       = 3;   // Breakpoint halt (1 = CPU halted on STP fetch)
    localparam int unsigned REG_STATUS_HZ_BIT            = 4;   // Refresh rate (0 = 60 Hz, 1 = 50 Hz)

    // Register 1: CPU control
    localparam int unsigned REG_CPU                 = 1;
    localparam int unsigned REG_CPU_READY_BIT       = 0;
    localparam int unsigned REG_CPU_RESET_BIT       = 1;
    localparam int unsigned REG_CPU_NMI_BIT         = 2;

    // Register 2: Video Control
    localparam int unsigned REG_VIDEO                   = 2;
    localparam int unsigned REG_VIDEO_COL_80_BIT        = 0;
    localparam int unsigned REG_VIDEO_RAM_MASK_LO_BIT   = 1;    // video_ram_mask[10]
    localparam int unsigned REG_VIDEO_RAM_MASK_HI_BIT   = 2;    // video_ram_mask[11]
    localparam int unsigned REG_VIDEO_JIFFY_VIDEO_ON_BIT = 3;   // JIFFY source (0 = VERT DRIVE, 1 = VIDEO ON / SYNC)

    // Register 3: Breakpoint Control (Write) / Breakpoint Address Low (Read)
    //   Write: bit 0 clears the breakpoint halt
    //   Read:  low byte of the CPU address where the breakpoint was hit
    localparam int unsigned REG_BP_CTL                  = 3;
    localparam int unsigned REG_BP_CTL_CLEAR_BIT        = 0;
    localparam int unsigned REG_BP_ADDR_LO              = 3;    // Shares address with REG_BP_CTL

    // Register 4: Breakpoint Address High (Read-only)
    localparam int unsigned REG_BP_ADDR_HI              = 4;

    // Register 5: CPU select. Separate from REG_CPU so the
    // firmware's reset/ready writes can't clobber it.
    localparam int unsigned REG_CPU_SEL                 = 5;
    localparam logic [1:0]  CPU_SEL_PHYS_6502           = 2'd0,  // physical W65C02S
                            CPU_SEL_SOFT_6809           = 2'd1,  // soft MC6809 (SuperPET)
                            CPU_SEL_SOFT_6502           = 2'd2;  // soft MOS 6502 (virtual)

    // REG_CPU_SEL bit 2, machine type: expose the SuperPET expansion I/O to a
    // 6502 too, as on real hardware. A 6809 enables it regardless.
    localparam int unsigned CPU_SEL_SUPERPET_IO_BIT     = 2;

    // Register 6: Audio Control
    localparam int unsigned REG_AUDIO = 6;
    localparam int unsigned REG_AUDIO_ENABLE_BIT = 0;
    localparam logic [DATA_WIDTH-1:0] REG_AUDIO_ENABLE_MASK = 1 << REG_AUDIO_ENABLE_BIT;

    localparam int unsigned REG_COUNT                   = REG_AUDIO + 1'b1;

    localparam logic [DATA_WIDTH-1:0] REG_STATUS_TEXT_MODE_MASK = 1 << REG_STATUS_TEXT_MODE_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_STATUS_CRT_MASK = 1 << REG_STATUS_CRT_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_STATUS_KEYBOARD_MASK = 1 << REG_STATUS_KEYBOARD_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_STATUS_BP_HALT_MASK = 1 << REG_STATUS_BP_HALT_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_STATUS_HZ_MASK = 1 << REG_STATUS_HZ_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_CPU_READY_MASK = 1 << REG_CPU_READY_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_CPU_RESET_MASK = 1 << REG_CPU_RESET_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_CPU_NMI_MASK = 1 << REG_CPU_NMI_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_CPU_MASK = REG_CPU_READY_MASK | REG_CPU_RESET_MASK | REG_CPU_NMI_MASK;
    localparam logic [DATA_WIDTH-1:0] CPU_SEL_SUPERPET_IO_MASK = 1 << CPU_SEL_SUPERPET_IO_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_VIDEO_COL_80_MASK = 1 << REG_VIDEO_COL_80_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_VIDEO_RAM_MASK_LO_MASK = 1 << REG_VIDEO_RAM_MASK_LO_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_VIDEO_RAM_MASK_HI_MASK = 1 << REG_VIDEO_RAM_MASK_HI_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_VIDEO_RAM_MASK =
        ((1 << (REG_VIDEO_RAM_MASK_HI_BIT - REG_VIDEO_RAM_MASK_LO_BIT + 1)) - 1) << REG_VIDEO_RAM_MASK_LO_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_VIDEO_JIFFY_VIDEO_ON_MASK = 1 << REG_VIDEO_JIFFY_VIDEO_ON_BIT;
    localparam logic [DATA_WIDTH-1:0] REG_BP_CTL_CLEAR_MASK = 1 << REG_BP_CTL_CLEAR_BIT;

    // Active-low DIP configuration levels.
    localparam bit CONFIG_CRT_CRTC = 1'b0;
    localparam bit CONFIG_CRT_FIXED = 1'b1;
    localparam bit CONFIG_KEYBOARD_BUSINESS = 1'b0;
    localparam bit CONFIG_KEYBOARD_GRAPHICS = 1'b1;
    localparam bit CONFIG_HZ_60 = 1'b0;
    localparam bit CONFIG_HZ_50 = 1'b1;

    // SPI command byte: direction, address mode, reserved bit, address high nibble.
    localparam int unsigned SPI_CMD_WRITE_BIT = 7;
    localparam int unsigned SPI_CMD_STEP_BIT = 5;
    localparam int unsigned SPI_CMD_DECREMENT_BIT = 6;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_MODE_MASK = (1 << SPI_CMD_STEP_BIT) | (1 << SPI_CMD_DECREMENT_BIT);
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_ABSOLUTE_MODE = 1 << SPI_CMD_DECREMENT_BIT;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_OPCODE_MASK = (1 << SPI_CMD_WRITE_BIT) | SPI_CMD_MODE_MASK;
    localparam int unsigned SPI_CMD_POP_BIT = 4;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_POP_MASK = 1 << SPI_CMD_POP_BIT;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_ADDRESS_HIGH_MASK = 8'h0f;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_READ_AT = SPI_CMD_ABSOLUTE_MODE;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_READ_NEXT = 1 << SPI_CMD_STEP_BIT;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_READ_PREV = SPI_CMD_MODE_MASK;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_READ_SAME = 8'h00;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_READ_POP = SPI_CMD_POP_MASK;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_WRITE_AT = (1 << SPI_CMD_WRITE_BIT) | SPI_CMD_READ_AT;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_WRITE_NEXT = (1 << SPI_CMD_WRITE_BIT) | SPI_CMD_READ_NEXT;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_WRITE_PREV = (1 << SPI_CMD_WRITE_BIT) | SPI_CMD_READ_PREV;
    localparam logic [DATA_WIDTH-1:0] SPI_CMD_WRITE_SAME = (1 << SPI_CMD_WRITE_BIT) | SPI_CMD_READ_SAME;

    // RTL-only width and mapping helper for the shared register addresses.
    localparam int unsigned REG_ADDR_WIDTH  = $clog2(REG_COUNT);

    // Map a register-file index into the Wishbone byte address space.
    function logic[WB_ADDR_WIDTH-1:0] wb_reg_addr(input logic[REG_ADDR_WIDTH-1:0] register);
        return { WB_REG_DECODE_PREFIX, (WB_ADDR_WIDTH - REG_ADDR_WIDTH - $bits(WB_REG_DECODE_PREFIX))'('0), register };
    endfunction

    localparam logic [WB_ADDR_WIDTH-1:0] WB_STATUS_ADDR = wb_reg_addr(REG_ADDR_WIDTH'(REG_STATUS));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_CPU_ADDR = wb_reg_addr(REG_ADDR_WIDTH'(REG_CPU));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_VIDEO_ADDR = wb_reg_addr(REG_ADDR_WIDTH'(REG_VIDEO));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_BP_CTL_ADDR = wb_reg_addr(REG_ADDR_WIDTH'(REG_BP_CTL));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_BP_LO_ADDR = wb_reg_addr(REG_ADDR_WIDTH'(REG_BP_ADDR_LO));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_BP_HI_ADDR = wb_reg_addr(REG_ADDR_WIDTH'(REG_BP_ADDR_HI));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_CPU_SEL_ADDR = wb_reg_addr(REG_ADDR_WIDTH'(REG_CPU_SEL));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_AUDIO_ADDR = wb_reg_addr(REG_ADDR_WIDTH'(REG_AUDIO));

    // IEEE register indices and count.
    // Reads have no side effects because SPI pipelining can prefetch adjacent registers.
    // STATUS and guest I/O shadow registers (8-15) ignore writes.
    // TX/TXS read their modulo-256 GET prefetch counts.
    // SA writes bind either source to {valid, pause, unit[1:0], channel[3:0]}.
    // TX_LAST/TXS_LAST read as zero. FIFO writes are ignored when full.
    // RX pops and TX/TXS pushes are suppressed during IFC.
    localparam int unsigned IEEE_REG_ADDR_WIDTH = 4;
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_CTRL = 0;       // Asymmetric control writes and read-back flags below.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_STATUS = 1;     // Read-only FIFO and bus status.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_RX = 2;         // Read peeks at the head byte, any write pops if nonempty.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_TX = 3;         // Read prefetch count, write data byte.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_TX_LAST = 4;    // Write enqueues a data-channel byte with EOI.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_SA = 5;         // Read secondary, write TX source owner.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_TXS = 6;        // Read prefetch count, write status-channel (15) byte.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_TXS_LAST = 7;   // Write enqueues a status-channel byte with EOI.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_PIA2_ORA = 8;   // Read-only snooped guest PIA2 ORA.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_PIA2_DDRA = 9;  // Read-only snooped guest PIA2 DDRA.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_PIA2_CRA = 10;  // Read-only snooped guest PIA2 CRA[5:0].
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_PIA2_ORB = 11;  // Read-only snooped guest PIA2 ORB.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_PIA2_DDRB = 12; // Read-only snooped guest PIA2 DDRB.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_PIA2_CRB = 13;  // Read-only snooped guest PIA2 CRB[5:0].
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_VIA_ORB = 14;   // Read-only snooped guest VIA ORB.
    localparam logic [IEEE_REG_ADDR_WIDTH-1:0] IEEE_REG_VIA_DDRB = 15;  // Read-only snooped guest VIA DDRB.
    localparam int unsigned IEEE_REG_COUNT = 32'(IEEE_REG_VIA_DDRB) + 1;

    // Map an IEEE register index into the Wishbone byte address space.
    function logic[WB_ADDR_WIDTH-1:0] wb_ieee_addr(input logic[IEEE_REG_ADDR_WIDTH-1:0] register);
        return { WB_IEEE_DECODE_PREFIX, (WB_ADDR_WIDTH - IEEE_REG_ADDR_WIDTH - $bits(WB_IEEE_DECODE_PREFIX))'('0), register };
    endfunction

    // IEEE Wishbone byte addresses.
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_CTRL_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_CTRL));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_STATUS_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_STATUS));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_RX_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_RX));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_TX_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_TX));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_TX_LAST_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_TX_LAST));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_SA_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_SA));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_TXS_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_TXS));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_TXS_LAST_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_TXS_LAST));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_PIA2_ORA_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_PIA2_ORA));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_PIA2_DDRA_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_PIA2_DDRA));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_PIA2_CRA_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_PIA2_CRA));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_PIA2_ORB_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_PIA2_ORB));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_PIA2_DDRB_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_PIA2_DDRB));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_PIA2_CRB_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_PIA2_CRB));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_VIA_ORB_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_VIA_ORB));
    localparam logic [WB_ADDR_WIDTH-1:0] WB_IEEE_VIA_DDRB_ADDR = wb_ieee_addr(IEEE_REG_ADDR_WIDTH'(IEEE_REG_VIA_DDRB));

    // IEEE control-write bit indices and masks.
    // Bit 0 is reserved and ignored. FIFO flushes are one-shot requests,
    // not read-back flags.
    localparam int unsigned IEEE_CTRL_FLUSH_BIT = 1;      // Flush FIFOs and protocol state.
    localparam int unsigned IEEE_CTRL_DATA_FLUSH_BIT = 2; // Flush only the data TX FIFO.
    localparam int unsigned IEEE_CTRL_STATUS_FLUSH_BIT = 3; // Replace status storage without acknowledging GET.
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_FLUSH_MASK = (1 << IEEE_CTRL_FLUSH_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_DATA_FLUSH_MASK = (1 << IEEE_CTRL_DATA_FLUSH_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_STATUS_FLUSH_MASK = (1 << IEEE_CTRL_STATUS_FLUSH_BIT);
    // Bits 4-7 select emulated devices 8-11: 1 = emulate, 0 = do not emulate.
    // Every CTRL write replaces this mask, including writes requesting a flush.
    // Zero disables emulation and leaves physical IEEE I/O untouched. Any set bit
    // enables bus interception, masking physical devices at ALL addresses.
    // This is not a per-address switch between emulated and physical devices.
    localparam int unsigned IEEE_CTRL_UNIT_MASK_SHIFT = 4;
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_UNIT_MASK = 8'hF0;

    // IEEE control-read bit indices and masks (asymmetric with writes).
    localparam int unsigned IEEE_CTRL_RD_ENABLE_BIT = 0;  // At least one emulated device is selected.
    localparam int unsigned IEEE_CTRL_RD_TX_ROOM_BIT = 1; // Data TX FIFO has room for IEEE_TX_BURST_CHUNK bytes.
    localparam int unsigned IEEE_CTRL_RD_DATA_ACTIVE_BIT = 2; // Data DAV remains asserted until listener acknowledgement.
    localparam int unsigned IEEE_CTRL_RD_RX_EOI_BIT = 3; // DAV-sampled EOI of the RX head, valid while RX_AVAIL is set.
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_RD_ENABLE_MASK = (1 << IEEE_CTRL_RD_ENABLE_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_RD_TX_ROOM_MASK = (1 << IEEE_CTRL_RD_TX_ROOM_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_RD_DATA_ACTIVE_MASK = (1 << IEEE_CTRL_RD_DATA_ACTIVE_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_RD_RX_EOI_MASK = (1 << IEEE_CTRL_RD_RX_EOI_BIT);
    localparam int unsigned IEEE_CTRL_RD_RX_ATN_END_BIT = 4;
    localparam int unsigned IEEE_CTRL_RD_STATUS_ACTIVE_BIT = 5;
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_RD_RX_ATN_END_MASK = (1 << IEEE_CTRL_RD_RX_ATN_END_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_RD_STATUS_ACTIVE_MASK = (1 << IEEE_CTRL_RD_STATUS_ACTIVE_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_CTRL_RD_RX_TALK_EVENT_MASK = 8'h40;
    localparam logic [DATA_WIDTH-1:0] IEEE_RX_TALK_EOI_GET_MASK = 8'h80;
    localparam logic [DATA_WIDTH-1:0] IEEE_RX_TALK_RECHECK_MASK = 8'h40;
    // ATN_END payload: zero is ATN release, otherwise a first-data DAV-release unit mask.
    localparam logic [DATA_WIDTH-1:0] IEEE_RX_LISTEN_UNITS_MASK = 8'h0F;

    // IEEE status bits (bit 7 is talk starvation, not RX EOI).
    localparam int unsigned IEEE_ST_RX_AVAIL_BIT = 0; // RX FIFO has a byte available to peek or pop.
    localparam int unsigned IEEE_ST_RX_ATN_BIT = 1;   // ATN tag of the RX head (valid when RX_AVAIL is set).
    localparam int unsigned IEEE_ST_TX_FULL_BIT = 2;  // Data TX FIFO is full.
    localparam int unsigned IEEE_ST_TX_EMPTY_BIT = 3; // Data TX FIFO is empty.
    localparam int unsigned IEEE_ST_ATN_BIT = 4;          // Bus ATN is asserted (active low on the wire).
    localparam int unsigned IEEE_ST_LISTENING_BIT = 5;    // Drive is addressed as a listener.
    localparam int unsigned IEEE_ST_TALKING_BIT = 6;      // Drive is addressed as a talker.
    localparam int unsigned IEEE_ST_TALK_STARVED_BIT = 7; // Active talk FIFO is empty while the controller waits.
    localparam logic [DATA_WIDTH-1:0] IEEE_ST_RX_AVAIL_MASK = (1 << IEEE_ST_RX_AVAIL_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_ST_RX_ATN_MASK = (1 << IEEE_ST_RX_ATN_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_ST_TX_FULL_MASK = (1 << IEEE_ST_TX_FULL_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_ST_TX_EMPTY_MASK = (1 << IEEE_ST_TX_EMPTY_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_ST_ATN_MASK = (1 << IEEE_ST_ATN_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_ST_LISTENING_MASK = (1 << IEEE_ST_LISTENING_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_ST_TALKING_MASK = (1 << IEEE_ST_TALKING_BIT);
    localparam logic [DATA_WIDTH-1:0] IEEE_ST_TALK_STARVED_MASK = (1 << IEEE_ST_TALK_STARVED_BIT);

    // IEEE data FIFO capacity guaranteed by TX room.
    // A burst of at most this many bytes cannot overflow after observing TX_ROOM.
    // This guarantee and TX_FULL/TX_EMPTY concern data TX, not the status FIFO.
    // TALK_STARVED instead follows the active FIFO (status TX when SA selects 15).
    localparam int unsigned IEEE_TX_BURST_CHUNK = 64;
    localparam logic [DATA_WIDTH-1:0] IEEE_TX_OWNER_VALID_MASK = 8'h80;
    localparam logic [DATA_WIDTH-1:0] IEEE_TX_OWNER_PAUSE_MASK = 8'h40;
    localparam int unsigned IEEE_TX_OWNER_UNIT_SHIFT = 4;

    // END SHARED HARDWARE CONTRACT
    // ========================================================================

    //
    // Timing
    //

    // There are three places clock frequencies are defined, which must be kept in sync:
    //
    //   1.  Here
    //   2.  In the *.sdc
    //   3.  In the interface designer (*.peri.xml)
    //
    localparam real SYS_CLOCK_MHZ = 64;
    localparam real SPI_SCK_MHZ = 24;

    function real mhz_to_ns(input real freq_mhz);
        return 1000.0 / freq_mhz;
    endfunction

    localparam real NS_PER_CYCLE = mhz_to_ns(SYS_CLOCK_MHZ);

    function int ns_to_cycles(input int time_ns);
        return int'($ceil(time_ns / NS_PER_CYCLE));
    endfunction

    // PCB trace propagation delay budget.
    localparam real PCB_DIELECTRIC_CONSTANT  = 4.5;     // See: https://jlcpcb.com/capabilities/pcb-capabilities

    // Signal velocity = c / sqrt(Dk), where c = 299.79 mm/ns.
    localparam real SPEED_OF_LIGHT_MM_PER_NS = 299.79;
    localparam real TRACE_VELOCITY_MM_PER_NS = SPEED_OF_LIGHT_MM_PER_NS / $sqrt(PCB_DIELECTRIC_CONSTANT);
    localparam real MAX_TRACE_LENGTH_MM      = 250.0;
    localparam int  MAX_TRACE_DELAY_NS       = int'($ceil(MAX_TRACE_LENGTH_MM / TRACE_VELOCITY_MM_PER_NS));

    // Adds the trace delay budget to the given time to ensure timing constraints are met
    // after accounting for trace delays on the PCB.
    function int ns_to_cycles_with_trace_delay(input int time_ns);
        return int'($ceil((time_ns + MAX_TRACE_DELAY_NS) / NS_PER_CYCLE));
    endfunction

    // Icarus Verilog cannot evaluate dynamic-array functions in constant
    // expressions, so we provide fixed-arity max helpers for use in
    // localparam initializers.

    function int max2(input int a, input int b);
        return a > b ? a : b;
    endfunction

    function int max3(input int a, input int b, input int c);
        return max2(max2(a, b), c);
    endfunction

    function int max4(input int a, input int b, input int c, input int d);
        return max2(max2(a, b), max2(c, d));
    endfunction

    localparam int unsigned BIT_INDEX_WIDTH = $clog2(DATA_WIDTH);   // Bits required to index into a byte (0-7).

    //
    // AS6C1008-55PCN SRAM Timing (ns)
    // See docs/dev/timing.md for details.
    //

    // Read cycle
    localparam int SRAM_tRC  = 55;  // Read Cycle Time (min)
    localparam int SRAM_tAA  = 55;  // Address Access Time (max)
    localparam int SRAM_tACE = 55;  // Chip Enable Access Time (max)
    localparam int SRAM_tOE  = 30;  // Output Enable Access Time (max)
    localparam int SRAM_tCLZ = 10;  // CE to Output Low-Z (max)
    localparam int SRAM_tOLZ =  5;  // OE to Output Low-Z (max)
    localparam int SRAM_tCHZ = 20;  // CE Disable to Output High-Z (max)
    localparam int SRAM_tOHZ = 20;  // OE Disable to Output High-Z (max)
    localparam int SRAM_tOH  = 10;  // Output Hold from Address Change (min)

    // Write cycle
    localparam int SRAM_tWC  = 55;  // Write Cycle Time (min)
    localparam int SRAM_tAW  = 50;  // Address Valid to End of Write (min)
    localparam int SRAM_tAS  =  0;  // Address Setup Time (min)
    localparam int SRAM_tWP  = 45;  // Write Pulse Width (min)
    localparam int SRAM_tWR  =  0;  // Write Recovery Time (min)
    localparam int SRAM_tDW  = 25;  // Data to Write Time Overlap (min)
    localparam int SRAM_tDH  =  0;  // Data Hold from End of Write (min)
    localparam int SRAM_tOW  =  5;  // Output Active from End of Write (min)
    localparam int SRAM_tWHZ = 20;  // Write to Output High-Z (max)

    //
    // W65C02S CPU Timing (ns)
    // See docs/dev/timing.md for details.
    //

    localparam int CPU_tACC = 70;   // Access Time (min)
    localparam int CPU_tAH  = 10;   // Address Hold Time (min)
    localparam int CPU_tADS = 40;   // Address Setup Time (max)
    localparam int CPU_tBVD = 30;   // BE to Valid Data (max)
    // WDC states BE-to-high-Z is not testable and should match tBVD. The
    // project explicitly assumes that estimate for turnaround calculations.
    localparam int CPU_tBHZ_ASSUMED = CPU_tBVD;
    localparam int CPU_tPWH = 62;   // Clock Pulse Width High (min)
    localparam int CPU_tPWL = 63;   // Clock Pulse Width Low (min)
    localparam int CPU_tCYC = 125;  // Cycle Time (min)
    localparam int CPU_tF   =  5;   // Fall Time (max)
    localparam int CPU_tR   =  5;   // Rise Time (max)
    localparam int CPU_tPCH = 10;   // Processor Control Hold Time (min)
    localparam int CPU_tPCS = 15;   // Processor Control Setup Time (min)
    localparam int CPU_tDHR = 10;   // Read Data Hold Time (min)
    localparam int CPU_tDSR = 15;   // Read Data Setup Time (min)
    localparam int CPU_tMDS = 40;   // Write Data Delay Time (max)
    localparam int CPU_tDHW = 10;   // Write Data Hold Time (min)

    //
    // MC6809E CPU Timing (ns) -- standard grade (1 MHz)
    // Source: https://www.bitsavers.org/components/motorola/_dataSheets/6809E.pdf
    //
    // tCYC is checked by timing_6809.sv; the rest are recorded for reference.
    //

    localparam int CPU6809_tCYC = 1000;  // Cycle Time (min)
    localparam int CPU6809_PWEL = 450;   // Pulse Width, E Low (min)
    localparam int CPU6809_PWEH = 450;   // Pulse Width, E High (min)
    localparam int CPU6809_tEQ1 = 200;   // Delay Time, E to Q Rise (min)
    localparam int CPU6809_tAD  = 200;   // Address Delay Time from E Low (max)
    localparam int CPU6809_tDSR = 80;    // Read Data Setup Time (min)
    localparam int CPU6809_tDHR = 10;    // Read Data Hold Time (min)
    localparam int CPU6809_tDDQ = 200;   // Write Data Delay Time from Q (max)
    localparam int CPU6809_tDHW = 30;    // Write Data Hold Time (min)

    //
    // W65C21N/W65C22N PIA/VIA Timing (ns)
    // See docs/dev/timing.md for details.
    //

    localparam int IO_tACR  = 10;   // Worst-case address, R/W, and chip-select setup before rising PHI2 (min: PIA 8ns, VIA 10ns)
    localparam int IO_tCDR  = 20;   // Data Bus Delay Time (max)
    localparam int IO_tHOLD = 10;   // Worst-case address, R/W, and write-data hold after falling PHI2 (min)

    //
    // SN74LVC4245A Level Shifter Timing (ns)
    // See docs/dev/timing.md for details.
    //

    // Propagation delay (max, ceiling)
    localparam int IOTX_tPHL_AB =  7;   // A to B High-to-Low (max 6.3ns)
    localparam int IOTX_tPLH_AB =  7;   // A to B Low-to-High (max 6.7ns)
    localparam int IOTX_tPHL_BA =  7;   // B to A High-to-Low (max 6.1ns)
    localparam int IOTX_tPLH_BA =  5;   // B to A Low-to-High (max 5.0ns)

    // Enable delay: /OE assert to output valid (max, ceiling)
    localparam int IOTX_tPZL_A  =  9;   // /OE to A Low (max 9.0ns)
    localparam int IOTX_tPZH_A  = 10;   // /OE to A High (max 10.0ns)
    localparam int IOTX_tPZL_B  = 11;   // /OE to B Low (max 10.3ns)
    localparam int IOTX_tPZH_B  = 10;   // /OE to B High (max 9.8ns)

    // Disable delay: /OE deassert to output high-Z (max, ceiling)
    localparam int IOTX_tPHZ_A  =  7;   // /OE to A high-Z (max 7.0ns)
    localparam int IOTX_tPHZ_B  =  8;   // /OE to B high-Z (max 7.8ns)

    // Derived worst-case bus timing aggregates (ns) shared across RTL and monitors.
    localparam int CPU_tDHx  = max2(CPU_tDHR, CPU_tDHW);
    localparam int BUS_tHOLD = max2(CPU_tDHx, IO_tHOLD);
    localparam int IOTX_t    = max4(IOTX_tPZL_A, IOTX_tPZH_A, IOTX_tPZL_B, IOTX_tPZH_B);
    localparam int IOTX_tPD  = max4(IOTX_tPLH_AB, IOTX_tPHL_AB, IOTX_tPLH_BA, IOTX_tPHL_BA);
    localparam int IOTX_tPHZ = max2(IOTX_tPHZ_A, IOTX_tPHZ_B);
    localparam int IO_tSETUP = max2(IOTX_t, IO_tACR);

    // System bus arbiter geometry and registered-output pipeline depth.
    localparam int ARBITER_SLOT_CYCLES  = 8;
    localparam int ARBITER_FRAME_CYCLES = 64;
    localparam int BUS_OUT_REG_CYCLES   = 1;
    // Maximum active pin-driving cycles for a Wishbone RAM transaction in SPI_2:
    // 1 cycle for arbiter grant launch + BUS_OUT_REG_CYCLES for pre-BE turnaround.
    localparam int WB_RAM_ACTIVE_MAX_CYCLES = ARBITER_SLOT_CYCLES - 1 - BUS_OUT_REG_CYCLES;

    // Exclusive external-bus ownership (1 cycle ahead of system_bus.sv's output
    // registers). Gray-coded so every legal state transition flips a single bit:
    //   WB_RAM (00) <-> TURNAROUND (01) <-> CPU (11)
    //   WB_RAM (00) <-> WB_IO (10)
    typedef enum logic [1:0] {
        OWNER_WB_RAM     = 2'b00, // Wishbone-to-RAM bridge (video / SPI)
        OWNER_TURNAROUND = 2'b01, // Pre-BE / post-BE bus release dead-time
        OWNER_WB_IO      = 2'b10, // Wishbone-to-I/O bridge
        OWNER_CPU        = 2'b11  // Active CPU (physical 6502, soft 6502, or soft 6809)
    } bus_owner_t;

    //
    // PET
    //

    // The CBM/PET keyboard has 10 columns, but KEY[A:D] (exposed by the KeyEx
    // header) are capable of addressing 16 columns.
    localparam int unsigned KBD_ROW_COUNT = 8;      // 0-7  (A-F,H,J)
    localparam int unsigned KBD_COL_COUNT = 16;     // 0-15 (1-16)
    localparam int unsigned KBD_COL_WIDTH = $clog2(KBD_COL_COUNT);
    
    // PIA: Peripheral Interface Adapter
    // https://www.westerndesigncenter.com/wdc/documentation/w65c21.pdf
    // http://archive.6502.org/datasheets/rockwell_r6520_pia.pdf

    localparam int unsigned PIA_RS_WIDTH = 2;

    // PIA register addresses.
    localparam bit [   PIA_RS_WIDTH-1:0] PIA_PORTA = 0,     // DDRA/PIBA: Data Direction / Peripheral Interface Buffer for Port A
                                         PIA_CRA   = 1,     // CRA: Control Register A.  (Bit 2 selects 0=DDRA or 1=PIBA.)
                                         PIA_PORTB = 2,     // DDRB/PIBB: Data Direction / Peripheral Interface Buffer for Port B
                                         PIA_CRB   = 3;     // CRB: Control Register B.  (Bit 2 selects 0=DDRB or 1=PIBB.)

    // Physical PET CPU addresses, not the MCU's IEEE snoop registers.
    localparam logic [CPU_ADDR_WIDTH-1:0] PIA1_BASE_ADDR = 16'he810;
    localparam logic [CPU_ADDR_WIDTH-1:0] PIA2_BASE_ADDR = 16'he820;
    localparam logic [CPU_ADDR_WIDTH-1:0] PIA1_PORTA_ADDR = PIA1_BASE_ADDR + CPU_ADDR_WIDTH'(PIA_PORTA);
    localparam logic [CPU_ADDR_WIDTH-1:0] PIA1_CRA_ADDR = PIA1_BASE_ADDR + CPU_ADDR_WIDTH'(PIA_CRA);
    localparam logic [CPU_ADDR_WIDTH-1:0] PIA1_PORTB_ADDR = PIA1_BASE_ADDR + CPU_ADDR_WIDTH'(PIA_PORTB);
    localparam logic [CPU_ADDR_WIDTH-1:0] PIA1_CRB_ADDR = PIA1_BASE_ADDR + CPU_ADDR_WIDTH'(PIA_CRB);
    localparam logic [CPU_ADDR_WIDTH-1:0] PIA2_PORTA_ADDR = PIA2_BASE_ADDR + CPU_ADDR_WIDTH'(PIA_PORTA);
    localparam logic [CPU_ADDR_WIDTH-1:0] PIA2_CRA_ADDR = PIA2_BASE_ADDR + CPU_ADDR_WIDTH'(PIA_CRA);
    localparam logic [CPU_ADDR_WIDTH-1:0] PIA2_PORTB_ADDR = PIA2_BASE_ADDR + CPU_ADDR_WIDTH'(PIA_PORTB);
    localparam logic [CPU_ADDR_WIDTH-1:0] PIA2_CRB_ADDR = PIA2_BASE_ADDR + CPU_ADDR_WIDTH'(PIA_CRB);

    localparam logic [DATA_WIDTH-1:0] PIA_CONTROL_WRITABLE_MASK = 8'h3f;
    localparam logic [DATA_WIDTH-1:0] PIA_CONTROL_DATA_SELECT_MASK = 8'h04;
    // Complete control bytes selecting port data and manual C2 output low/high.
    localparam logic [DATA_WIDTH-1:0] PIA_CONTROL_C2_LOW = 8'h30 | PIA_CONTROL_DATA_SELECT_MASK;
    localparam logic [DATA_WIDTH-1:0] PIA_CONTROL_C2_HIGH = PIA_CONTROL_C2_LOW | 8'h08;

    // PIA1 Port A bit assignments
    localparam bit [BIT_INDEX_WIDTH-1:0] PIA1_PORTA_KEY_A_OUT       = 0, // Key A..D selects column (0-9) for keyboard scan
                                         PIA1_PORTA_KEY_D_OUT       = 3,
                                         PIA1_PORTA_CASS1_SWITCH_IN = 4, // Cassette #1 switch (0 = Closed, 1 = Open)
                                         PIA1_PORTA_CASS2_SWITCH_IN = 5, // Cassette #2 switch (0 = Closed, 1 = Open)
                                         PIA1_PORTA_EOI_IN          = 6, // IEEE-488: (0 = last byte from device, 1 = device has more data)
                                         PIA1_PORTA_DIAG_OUT        = 7; // Diagnostic sense (0 = TIM, 1 = BASIC)

    localparam logic [DATA_WIDTH-1:0] PIA1_PORTA_KEY_MASK =
        ((1 << (PIA1_PORTA_KEY_D_OUT + 1)) - 1) & ~((1 << PIA1_PORTA_KEY_A_OUT) - 1);

    localparam bit [BIT_INDEX_WIDTH-1:0] PIA1_CRA_EOI_OUT           = 3; // IEEE-488: (0 = last byte from PET, 1 = PET has more data)

    // PIA2 Port A is DIO1-8 (In)

    localparam bit [BIT_INDEX_WIDTH-1:0] PIA2_CRA_NDAC_OUT          = 3, // IEEE-488: (0 = PET has not accepted data, 1 = PET has accepted data)
                                         PIA2_CRA_ATN_IN            = 7; // IEEE-488: (0 = Device wants to send command, 1 = Idle)

    // PIA2 Port B is DIO1-8 (Out)

    localparam bit [BIT_INDEX_WIDTH-1:0] PIA2_CRB_DAV_OUT           = 3, // IEEE-488: (0 = DIO1-8 is valid, 1 = DIO1-8 is not valid)
                                         PIA2_CRB_SRQ_IN            = 7; // IEEE-488: (0 = Device requesting service, 1 = No service requested)

    // VIA: Versatile Interface Adapter
    // https://www.westerndesigncenter.com/wdc/documentation/w65c22.pdf

    localparam int unsigned VIA_RS_WIDTH = 4;

    localparam VIA_PORTB = 4'h0,    // IRB/ORB: Input/Output Register for Port B
               VIA_PORTA = 4'h1,    // IRA/ORA: Input/Output Register for Port A
               VIA_DDRB  = 4'h2,    // DDRB: Data Direction Register for Port B
               VIA_DDRA  = 4'h3,    // DDRA: Data Direction Register for Port A
               VIA_T1CL  = 4'h4,    // T1C-L: T1 Low-Order Latches / Counter
               VIA_T1CH  = 4'h5,    // T1C-H: T1 High-Order Counter 
               VIA_T1LL  = 4'h6,    // T1L-L: T1 Low-Order Latches 
               VIA_T1LH  = 4'h7,    // T1L-H: T1 High-Order Latches 
               VIA_T2CL  = 4'h8,    // T2C-L: T2 Low-Order Latches / Counter
               VIA_T2CH  = 4'h9,    // T2C-H: T2 High-Order Counter 
               VIA_SR    = 4'hA,    // SR: Shift Register 
               VIA_ACR   = 4'hB,    // ACR: Auxiliary Control Register 
               VIA_PCR   = 4'hC,    // PCR: Peripheral Control Register 
               VIA_IFR   = 4'hD,    // IFR: Interrupt Flag Register 
               VIA_IER   = 4'hE,    // IER: Interrupt Enable Register 
               VIA_ORA   = 4'hF;    // IRA/ORA: Same as Reg 1 except no "Handshake"

    localparam logic [CPU_ADDR_WIDTH-1:0] VIA_BASE_ADDR = 16'he840;
    localparam logic [CPU_ADDR_WIDTH-1:0] VIA_PORTB_ADDR = VIA_BASE_ADDR + CPU_ADDR_WIDTH'(VIA_PORTB);
    localparam logic [CPU_ADDR_WIDTH-1:0] VIA_DDRB_ADDR = VIA_BASE_ADDR + CPU_ADDR_WIDTH'(VIA_DDRB);
    localparam logic [CPU_ADDR_WIDTH-1:0] VIA_PCR_ADDR = VIA_BASE_ADDR + CPU_ADDR_WIDTH'(VIA_PCR);
    localparam logic [DATA_WIDTH-1:0] VIA_PCR_CA2_MASK = 8'h0e;
    localparam logic [DATA_WIDTH-1:0] VIA_PCR_CA2_HIGH = 8'h0e; // Manual CA2 output high.

    // VIA Port B bit assignments
    localparam bit [BIT_INDEX_WIDTH-1:0] VIA_PORTB_NDAC_IN         = 0,    // IEEE-488: (0 = Device has not accepted data, 1 = Device has accepted data)
                                         VIA_PORTB_NRFD_OUT        = 1,    // IEEE-488: (0 = PET not ready for data, 1 = PET ready for data)
                                         VIA_PORTB_ATN_OUT         = 2,    // IEEE-488: (0 = PET wants to send command, 1 = Idle)
                                         VIA_PORTB_CASS_WRITE_OUT  = 3,    // Cassette Write Signal
                                         VIA_PORTB_CASS2_MOTOR_OUT = 4,    // Cassette #2 Motor On (0 = On, 1 = Off)
                                         VIA_PORTB_VERT_RETRACE_IN = 5,    // Vertical Retrace Detect
                                         VIA_PORTB_NRFD_IN         = 6,    // IEEE-488: (0 = Device not ready for data, 1 = Device ready for data)
                                         VIA_PORTB_DAV_IN          = 7;    // IEEE-488: (0 = DIO1-8 is valid, 1 = DIO1-8 is not valid)

    localparam logic [DATA_WIDTH-1:0] VIA_PORTB_ATN_OUT_MASK = 1 << VIA_PORTB_ATN_OUT;
    localparam logic [DATA_WIDTH-1:0] VIA_PORTB_NRFD_OUT_MASK = 1 << VIA_PORTB_NRFD_OUT;
    localparam logic [DATA_WIDTH-1:0] VIA_PORTB_NDAC_IN_MASK = 1 << VIA_PORTB_NDAC_IN;
    localparam logic [DATA_WIDTH-1:0] VIA_PORTB_NRFD_IN_MASK = 1 << VIA_PORTB_NRFD_IN;
    localparam logic [DATA_WIDTH-1:0] VIA_PORTB_DAV_IN_MASK = 1 << VIA_PORTB_DAV_IN;
    localparam logic [DATA_WIDTH-1:0] VIA_PORTB_CASS_OUT_MASK =
        (1 << VIA_PORTB_CASS2_MOTOR_OUT) | (1 << VIA_PORTB_CASS_WRITE_OUT);
    localparam logic [DATA_WIDTH-1:0] VIA_PORTB_IEEE_OUT_MASK =
        VIA_PORTB_ATN_OUT_MASK | VIA_PORTB_NRFD_OUT_MASK;
    localparam logic [DATA_WIDTH-1:0] VIA_PORTB_IEEE_IN_MASK =
        VIA_PORTB_DAV_IN_MASK | VIA_PORTB_NRFD_IN_MASK | VIA_PORTB_NDAC_IN_MASK;

    // CRTC (MOS6545) registers
    // https://ia600203.us.archive.org/5/items/crtc6545/crtc6545.pdf
    // http://archive.6502.org/datasheets/rockwell_r6545-1_crtc.pdf

    localparam CRTC_R0_H_TOTAL            = 0,  // [7:0] Total displayed and non-displayed characters, minus one, per horizontal line.
                                                //       The frequency of HSYNC is thus determined by this register.
                
               CRTC_R1_H_DISPLAYED        = 1,  // [7:0] Number of displayed characters per horizontal line.
                
               CRTC_R2_H_SYNC_POS         = 2,  // [7:0] Position of the HSYNC on the horizontal line, in terms of the character location number on the line.
                                                //       The position of the HSYNC determines the left-to-right location of the displayed text on the video screen.
                                                //       In this way, the side margins are adjusted.

               CRTC_R3_SYNC_WIDTH         = 3,  // [3:0] Width of HSYNC in character clock times (0 = HSYNC off)
                                                // [7:4] Width of VSYNC in scan lines (0 = 16 scanlines)

               CRTC_R4_V_TOTAL            = 4,  // [6:0] Total number of character rows in a frame, minus one. This register, along with R5,
                                                //       determines the overall frame rate, which should be close to the line frequency to
                                                //       ensure flicker-free appearance. If the frame time is adjusted to be longer than the
                                                //       period of the line frequency, then /RES may be used to provide absolute synchronism.

               CRTC_R5_V_ADJUST           = 5,  // [4:0] Number of additional scan lines needed to complete an entire frame scan and is intended
                                                //       as a fine adjustment for the video frame time.

               CRTC_R6_V_DISPLAYED        = 6,  // [6:0] Number of displayed character rows in each frame. In this way, the vertical size of the
                                                //       displayed text is determined.
            
               CRTC_R7_V_SYNC_POS         = 7,  // [6:0] Selects the character row time at which the VSYNC pulse is desired to occur and, thus,
                                                //       is used to position the displayed text in the vertical direction.

               CRTC_R8_MODE_CONTROL       = 8,  // [7:0] Selects operating mode [Not implemented]
                                                //
                                                //       [0] Must be 0
                                                //       [1] Not used
                                                //       [2] RAD: Refresh RAM addressing Mode (0 = straight binary, 1 = row/col)
                                                //       [3] Must be 0
                                                //       [4] DES: Display Enable Skew (0 = no delay, 1 = delay Display Enable one char at a time)
                                                //       [5] CSK: Cursor Skew (0 = no delay, 1 = delay Cursor one char at a time)
                                                //       [6] Not used
                                                //       [7] Not used

               CRTC_R9_MAX_SCAN_LINE      = 9,  // [4:0] Number of scan lines per character row, minus one, including spacing.
                                                //
                                                //       Graphics Mode: 7 → 8 scan lines/row (full character)
                                                //           Text Mode: 9 → 10 scan lines/row (full character + 2 blank lines)

               CRTC_R10_CURSOR_START_LINE = 10, // [6:0] Cursor blink mode and starting scan line [Not implemented]
                                                //
                                                //       [6:5] Cursor blink mode with respect to field rate.
                                                //             (00 = on, 01 = off, 10 = 1/16 rate, 11 = 1/32 rate)
                                                //
                                                //       [4:0] Starting scan line

               CRTC_R11_CURSOR_END_LINE   = 11, // [4:0] Ending scan line of cursor [Not implemented]

               CRTC_R12_START_ADDR_HI     = 12, // [5:0] High 6 bits of 14 bit display address (starting address of screen_addr_o[13:8]).
               CRTC_R13_START_ADDR_LO     = 13, // [7:0] Low 8 bits of 14 bit display address (starting address of screen_addr_o[7:0]).
                                                //
                                                //       Note that on the PET, bits MA[13:12] do not address video RAM and instead are
                                                //       used for special functions:
                                                //
                                                //         [5] TA13 selects an alternative character rom (0 = normal, 1 = international)
                                                //         [4] TA12 inverts the video signal (0 = inverted, 1 = normal)
                                                //
                                                //       [Motorola CRTC only] Allows readback of R12-13 [Not implemented]

               
               CRTC_R14_CURSOR_POS_HIGH   = 14, // [5:0] 14-bit memory address (MA) of current cursor position [Not implemented]
               CRTC_R15_CURSOR_POS_LOW    = 15, // [7:0] (All variants can read R14-R15 - [Not implemented])
               
               CRTC_R16_LIGHT_PEN_HIGH    = 16, // [5:0] 14-bit video display address at which lightpen strobe occured [Not implemented]
               CRTC_R17_LIGHT_PEN_LOW     = 17, // [7:0] (All variants can read R16-R17 - [Not implemented])

               CRTC_R31_DUMMY_REG         = 31, // [Rockwell R6545 only] Used with UR (Update Ready) status bit [Not implemented]

               CRTC_REG_COUNT             = CRTC_R31_DUMMY_REG + 1'b1;

    // Number of CRTC registers (R0-R13) synchronized between the FPGA and firmware.
    localparam int unsigned CRTC_SYNC_REG_COUNT = CRTC_R13_START_ADDR_LO + 1;

    // CRTC R12[5] (MA13) selects the upper 2KB character ROM option.
    localparam int unsigned CRTC_R12_CHR_OPTION_BIT = 5;
    localparam logic [DATA_WIDTH-1:0] CRTC_R12_CHR_OPTION_MASK = (1 << CRTC_R12_CHR_OPTION_BIT);

    // Bit width of the CRTC's internal address register.
    localparam int unsigned CRTC_ADDR_REG_WIDTH = $clog2(CRTC_REG_COUNT);

    // CRTC Status Register Bits (read from address $E880 when RS=0)
    localparam CRTC_STATUS_UPDATE_READY_BIT = 7,  // [Rockwell R6545 only] Update Ready (0 = R31 read/written, 1 = update strobe occurred) [Not implemented]
               CRTC_STATUS_LPEN_BIT         = 6,  // LPEN Register Full (0 = R16/R17 read, 1 = LPEN strobe occurred) [Not implemented]
               CRTC_STATUS_VBLANK_BIT       = 5;  // Vertical Blanking  (0 = not in vblank, 1 = in vblank)

    // SID: Sound Interface Device
    // https://archive.org/details/mos-6581-sid-data-sheet/page/n3/mode/2up
    // http://www.cbmhardware.de/show.php?r=14&id=71/PETSID
    
    localparam SID_R0_VOICE1_FREQ_LO            = 0,
               SID_R1_VOICE1_FREQ_HI            = 1,
               SID_R2_VOICE1_PW_LO              = 2,
               SID_R3_VOICE1_PW_HI              = 3,
               SID_R4_VOICE1_CONTROL            = 4,
               SID_R5_VOICE1_ATTACK_DECAY       = 5,
               SID_R6_VOICE1_SUSTAIN_RELEASE    = 6,
               SID_R7_VOICE2_FREQ_LO            = 7,
               SID_R8_VOICE2_FREQ_HI            = 8,
               SID_R9_VOICE2_PW_LO              = 9,
               SID_R10_VOICE2_PW_HI             = 10,
               SID_R11_VOICE2_CONTROL           = 11,
               SID_R12_VOICE2_ATTACK_DECAY      = 12,
               SID_R13_VOICE2_SUSTAIN_RELEASE   = 13,
               SID_R14_VOICE3_FREQ_LO           = 14,
               SID_R15_VOICE3_FREQ_HI           = 15,
               SID_R16_VOICE3_PW_LO             = 16,
               SID_R17_VOICE3_PW_HI             = 17,
               SID_R18_VOICE3_CONTROL           = 18,
               SID_R19_VOICE3_ATTACK_DECAY      = 19,
               SID_R20_VOICE3_SUSTAIN_RELEASE   = 20,
               SID_R21_FC_LO                    = 21,
               SID_R22_FC_HI                    = 22,
               SID_R23_RES_FILT                 = 23,
               SID_R24_MODE_VOL                 = 24,
               SID_R25_POTX                     = 25,
               SID_R26_POTY                     = 26,
               SID_R27_OSC3                     = 27,
               SID_R28_ENV3                     = 28,
               SID_REG_COUNT                    = SID_R28_ENV3 + 1'b1;
    
    localparam int unsigned SID_ADDR_REG_WIDTH = $clog2(SID_REG_COUNT);

    // 64K RAM Expansion

    // Memory control register at $FFF0.
    // (See http://6502.org/users/andre/petindex/8x96.html)
    localparam bit [BIT_INDEX_WIDTH-1:0] MEM_CTL_ENABLE           = 7,    // Enable expansion memory (1 = enabled, 0 = disabled)
                                         MEM_CTL_IO_PEEK          = 6,    // I/O peek-through at $E800-$EFFF (1 = enabled, 0 = disabled)
                                         MEM_CTL_SCREEN_PEEK      = 5,    // Screen peek-through at $8000-$8FFF (1 = enabled, 0 = disabled)
                                         MEM_CTL_RESERVED         = 4,    // Reserved
                                         MEM_CTL_SELECT_HI        = 3,    // Selects 16KB page at $C000-$FFFF (1 = block3, 0 = block2)
                                         MEM_CTL_SELECT_LO        = 2,    // Selects 16KB page at $8000-$BFFF (1 = block1, 0 = block0)
                                         MEM_CTL_WRITE_PROTECT_HI = 1,    // Write protects $C000-$FFFF excluding peek-through (1 = read only, 0 = read/write)
                                         MEM_CTL_WRITE_PROTECT_LO = 0;    // Write protects $8000-$BFFF excluding peek-through (1 = read only, 0 = read/write)

    //
    // Registers
    //

    localparam REG_IO_VIA  = 2'b00;
    localparam REG_IO_PIA1 = 4'b0100;
    localparam REG_IO_PIA2 = 4'b1001;

    localparam bit [5:0] REG_IO_VIA_PORTB        = {REG_IO_VIA, VIA_PORTB},
                         REG_IO_VIA_PORTA        = {REG_IO_VIA, VIA_PORTA},
                         REG_IO_VIA_DDRB         = {REG_IO_VIA, VIA_DDRB},
                         REG_IO_VIA_DDRA         = {REG_IO_VIA, VIA_DDRA},
                         REG_IO_VIA_T1CL         = {REG_IO_VIA, VIA_T1CL},
                         REG_IO_VIA_T1CH         = {REG_IO_VIA, VIA_T1CH},
                         REG_IO_VIA_T1LL         = {REG_IO_VIA, VIA_T1LL},
                         REG_IO_VIA_T1LH         = {REG_IO_VIA, VIA_T1LH},
                         REG_IO_VIA_T2CL         = {REG_IO_VIA, VIA_T2CL},
                         REG_IO_VIA_T2CH         = {REG_IO_VIA, VIA_T2CH},
                         REG_IO_VIA_SR           = {REG_IO_VIA, VIA_SR},
                         REG_IO_VIA_ACR          = {REG_IO_VIA, VIA_ACR},
                         REG_IO_VIA_PCR          = {REG_IO_VIA, VIA_PCR},
                         REG_IO_VIA_IFR          = {REG_IO_VIA, VIA_IFR},
                         REG_IO_VIA_IER          = {REG_IO_VIA, VIA_IER},
                         REG_IO_VIA_ORA          = {REG_IO_VIA, VIA_ORA},
                         REG_IO_PIA1_PORTA       = {REG_IO_PIA1, PIA_PORTA},
                         REG_IO_PIA1_CRA         = {REG_IO_PIA1, PIA_CRA},
                         REG_IO_PIA1_PORTB       = {REG_IO_PIA1, PIA_PORTB},
                         REG_IO_PIA1_CRB         = {REG_IO_PIA1, PIA_CRB},
                         REG_IO_PIA2_PORTA       = {REG_IO_PIA2, PIA_PORTA},
                         REG_IO_PIA2_CRA         = {REG_IO_PIA2, PIA_CRA},
                         REG_IO_PIA2_PORTB       = {REG_IO_PIA2, PIA_PORTB},
                         REG_IO_PIA2_CRB         = {REG_IO_PIA2, PIA_CRB},
                         IO_REG_COUNT            = REG_IO_PIA2_CRB + 1'b1;

    localparam int unsigned IO_REG_ADDR_WIDTH = $clog2(IO_REG_COUNT);

    //
    // Bus
    //

    localparam int unsigned VRAM_ADDR_WIDTH = 11;
    localparam int unsigned VROM_ADDR_WIDTH = 12;

    // TODO: Consider arranging our address space such that the MCU can read VRAM,
    //       keyboard status, and the status register in a single SPI transaction.

    localparam WB_VRAM_DECODE_PREFIX = { WB_RAM_DECODE_PREFIX, 7'b0010000 };   // SRAM: $8000-87FF
    localparam WB_VROM_DECODE_PREFIX = { WB_RAM_DECODE_PREFIX, 7'b0011101 };   // SRAM: $E800-EFFF

    // TODO: Move some of these address helpers to ../sim?
    function logic[WB_ADDR_WIDTH-1:0] wb_ram_addr(input logic[RAM_ADDR_WIDTH-1:0] address);
        return { WB_RAM_DECODE_PREFIX, 1'b0, address };
    endfunction

    function logic[WB_ADDR_WIDTH-1:0] wb_crtc_addr(input logic[CRTC_ADDR_REG_WIDTH-1:0] register);
        return { WB_CRTC_DECODE_PREFIX, (WB_ADDR_WIDTH - CRTC_ADDR_REG_WIDTH - $bits(WB_CRTC_DECODE_PREFIX))'('0), register };
    endfunction

    // Maps a physical PIA/VIA offset into the MCU's halted-CPU I/O window.
    function logic[WB_ADDR_WIDTH-1:0] wb_io_addr(input logic[6:0] address);
        return {WB_IO_DECODE_PREFIX, address};
    endfunction

    function logic[WB_ADDR_WIDTH-1:0] wb_kbd_addr(input logic[KBD_COL_WIDTH-1:0] register);
        return { WB_KBD_DECODE_PREFIX, (WB_ADDR_WIDTH - KBD_COL_WIDTH - $bits(WB_KBD_DECODE_PREFIX))'('0), register };
    endfunction

    function logic[WB_ADDR_WIDTH-1:0] wb_bram_addr(input logic[BRAM_ADDR_WIDTH-1:0] address);
        return { WB_BRAM_DECODE_PREFIX, (WB_ADDR_WIDTH - BRAM_ADDR_WIDTH - $bits(WB_BRAM_DECODE_PREFIX))'('0), address };
    endfunction

    function logic[WB_ADDR_WIDTH-1:0] wb_vram_addr(input logic[VRAM_ADDR_WIDTH-1:0] address);
        return { WB_VRAM_DECODE_PREFIX, address };
    endfunction

    function logic[WB_ADDR_WIDTH-1:0] wb_vrom_addr(input logic[VROM_ADDR_WIDTH-1:0] address);
        // Character ROM is now stored in BRAM at $68000-$68FFF (4KB).
        // The full 12-bit address is used, supporting both character sets.
        // (See 'CHR_OPTION' signal on sheets 8 and 10 of Universal Dynamic PET.)
        return wb_bram_addr(address);
    endfunction
endpackage
