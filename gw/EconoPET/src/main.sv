// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`timescale 1ns / 1ps

import common_pkg::*;

module main (
    // FPGA
    input  logic sys_clock_i,       // 64 MHz clock (from PLL)

    // CPU
    input  logic cpu_reset_i,
    output logic cpu_reset_o,
    output logic cpu_be_o,
    output logic cpu_ready_o,
    output logic cpu_clock_o,
    input  logic cpu_irq_i,
    output logic cpu_irq_o,
    input  logic cpu_nmi_i,
    output logic cpu_nmi_o,
    input  logic cpu_sync_i,

    input  logic [CPU_ADDR_WIDTH-1:0] cpu_addr_i,
    output logic [CPU_ADDR_WIDTH-1:0] cpu_addr_o,
    output logic                      cpu_addr_oe,

    input  logic [DATA_WIDTH-1:0] cpu_data_i,
    output logic [DATA_WIDTH-1:0] cpu_data_o,
    output logic                  cpu_data_oe,

    input  logic cpu_we_i,
    output logic cpu_we_o,
    output logic cpu_we_oe,

    // SuperPET RS-232 (soft 6551 ACIA -> PMOD2, wired in top.sv)
    output logic uart_txd_o,
    input  logic uart_rxd_i,
    output logic uart_rts_n_o,
    input  logic uart_cts_n_i,

    // RAM
    output logic ram_addr_a10_o,
    output logic ram_addr_a11_o,
    output logic ram_addr_a15_o,
    output logic ram_addr_a16_o,
    output logic ram_oe_o,
    output logic ram_we_o,

    // IO
    output logic io_oe_o,
    output logic pia1_cs_o,
    output logic pia2_cs_o,
    output logic via_cs_o,
    output logic pia1_clock_o,      // Isolated Phi2 clock for PIA1. Used to read keyboard
                                    // matrix while CPU is halted.  PIA2/VIA share cpu_clock.

    // Config from DIP switch
    input logic config_crt_i,       // Display type (0 = 12"/CRTC/20kHz, 1 = 9"/non-CRTC/15kHz)
    input logic config_hz_i,        // Refresh rate (0 = 60 Hz, 1 = 50 Hz)
    input logic config_keyboard_i,  // Keyboard type (0 = Business, 1 = Graphics)

    // Video
    input  logic text_mode_i,       // VIA CA2 pin 39 -> Character ROM A10 (0 = upper/graphics, 1 = upper/lower)
    output logic horiz_drive_o,     // Horizontal drive for native PET video
    output logic vert_drive_o,      // Vertical drive for native PET video
    output logic jiffy_clock_o,     // Triggers IRQ on falling edge (PIA1 CB1 pin 18 / VIA PB5 pin 15)
    output logic video_o,

    // Audio
    input  logic diag_i,            // PIA1 PA7 pin 9: (0 = diag/sound off, 1 = normal/sound on)
    input  logic via_cb2_i,         // VIA CB2 pin 19: shift register used for 1-bit sound
    output logic audio_l_o,         // Audio left  : VIA CB2 mixed with SID output (1-bit ΔΣ-encoded)
    output logic audio_r_o,         // Audio right : VIA CB2 mixed with SID output (1-bit ΔΣ-encoded)
    input  logic audio_det_i,       // Detects 3.5mm jack insertion (0 = not inserted, 1 = inserted)

    // SPI buses
    input  logic spi0_cs_ni,        // (CS)  Chip Select (active low)
    input  logic spi0_sck_i,        // (SCK) Serial Clock
    input  logic spi0_sd_i,         // (SDI) Serial Data In (MCU -> FPGA)
    output logic spi0_sd_o,         // (SDO) Serial Data Out (FPGA -> MCU)

    output logic spi_stall_o        // Flow control for SPI (0 = Ready, 1 = Busy)
);
    // WB Bus Declarations

    logic [WB_ADDR_WIDTH-1:0] wb_addr;
    logic [   DATA_WIDTH-1:0] wb_din;
    logic [   DATA_WIDTH-1:0] wb_dout;
    logic                     wb_we;
    logic                     wb_cycle;
    logic                     wb_strobe;
    logic                     wb_stall;
    logic                     wb_ack;

    logic ram_wb_sel;
    logic reg_wb_sel;
    logic kbd_wb_sel;
    logic crtc_wb_sel;
    logic io_wb_sel;
    logic bram_wb_sel;
    logic ieee_wb_sel;

    always_comb begin
        ram_wb_sel = 1'b0;
        reg_wb_sel = 1'b0;
        kbd_wb_sel = 1'b0;
        crtc_wb_sel = 1'b0;
        io_wb_sel = 1'b0;
        bram_wb_sel = 1'b0;
        ieee_wb_sel = 1'b0;

        unique casez (wb_addr)
            {WB_RAM_DECODE_PREFIX,  {(WB_ADDR_WIDTH - $bits(WB_RAM_DECODE_PREFIX)){1'b?}}}: ram_wb_sel = 1'b1;
            {WB_REG_DECODE_PREFIX,  {(WB_ADDR_WIDTH - $bits(WB_REG_DECODE_PREFIX)){1'b?}}}: reg_wb_sel = 1'b1;
            {WB_KBD_DECODE_PREFIX,  {(WB_ADDR_WIDTH - $bits(WB_KBD_DECODE_PREFIX)){1'b?}}}: kbd_wb_sel = 1'b1;
            {WB_CRTC_DECODE_PREFIX, {(WB_ADDR_WIDTH - $bits(WB_CRTC_DECODE_PREFIX)){1'b?}}}: crtc_wb_sel = 1'b1;
            {WB_BRAM_DECODE_PREFIX, {(WB_ADDR_WIDTH - $bits(WB_BRAM_DECODE_PREFIX)){1'b?}}}: bram_wb_sel = 1'b1;
            {WB_IEEE_DECODE_PREFIX, {(WB_ADDR_WIDTH - $bits(WB_IEEE_DECODE_PREFIX)){1'b?}}}: ieee_wb_sel = 1'b1;
            {WB_IO_DECODE_PREFIX,   {(WB_ADDR_WIDTH - $bits(WB_IO_DECODE_PREFIX)){1'b?}}}: io_wb_sel = 1'b1;
            default: /* do nothing */ ;
        endcase
    end

    //
    // SPI <-> Wishbone Bridge
    //

    // TODO: At the moment, this is actually connected to the RP2040's SPI0 bus.  Rename or move?
    logic [WB_ADDR_WIDTH-1:0] spi1_addr;
    logic [   DATA_WIDTH-1:0] spi1_din;     // Peripheral -> SPI1 (WE=0)
    logic [   DATA_WIDTH-1:0] spi1_dout;    // SPI1 -> Peripheral (WE=1)
    logic                     spi1_we;
    logic                     spi1_cycle;
    logic                     spi1_strobe;
    logic                     spi1_stall;
    logic                     spi1_ack;

    spi1_controller spi1 (
        .wb_clock_i(sys_clock_i),
        .wbc_addr_o(spi1_addr),
        .wbc_data_i(spi1_din),
        .wbc_data_o(spi1_dout),
        .wbc_we_o(spi1_we),
        .wbc_cycle_o(spi1_cycle),
        .wbc_strobe_o(spi1_strobe),
        .wbc_stall_i(spi1_stall),
        .wbc_ack_i(spi1_ack),

        .spi_cs_ni(spi0_cs_ni),     // SPI CS_N
        .spi_sck_i(spi0_sck_i),     // SPI SCK
        .spi_sd_i (spi0_sd_i),      // SPI MCU TX  -> FPGA RX
        .spi_sd_o (spi0_sd_o),      // SPI FPGA TX -> MCU RX
        .spi_stall_o(spi_stall_o)   // Backpressure to MCU
    );

    // For now, IRQ is never driven by FPGA.
    assign cpu_irq_o   = 0;

    logic clk16_en;             // 16 MHz clock enable
    logic clk8_en;              // 8 MHz clock enable
    logic load_sr1;             // 1 MHz character-load enable for 40-column mode
    logic load_sr2;             // 2 MHz character-load enable for 80-column mode (even and odd)
    logic [0:0] grant;
    logic grant_valid;
    logic wb_io_reserve;
    logic soft_cpu_clock;

    // Raw bus-cycle strobes and enables from timing.sv. These mark the
    // scheduled bus phases (BE, address/data valid, write window, and post-PHI2
    // hold) before gating by CPU selection, READY, or I/O bridge reservation
    // (see also the qualified cpu_* signals below).
    logic timing_cpu_be;        // Scheduled CPU bus-enable window
    logic timing_addr_strobe;   // Pulsed one cycle before cpu_addr_i is valid
    logic timing_data_strobe;   // Pulsed when read/write bus data is valid
    logic timing_data_en;       // Safe external write-data drive window
    logic timing_hold_strobe;   // Pulsed when post-PHI2 bus hold time has been met
    logic timing_wr_en;         // Scheduled SRAM write-pulse window

    // CPU select, driven by the register file below (REG_CPU_SEL).
    // Three options share one bitstream; switching does not reconfigure the
    // FPGA, so the CRT never loses sync. Each unselected core is held in reset.
    //   soft 6809  : SuperPET
    //   soft 6502  : virtual PET CPU (runs the boot menu; also fully simulatable)
    //   phys 6502  : the socketed W65C02S (may be unpopulated)
    logic [1:0] cpu_sel;
    logic       superpet_io;          // machine type (REG_CPU_SEL bit 2)
    wire cpu_is_6809     = (cpu_sel == CPU_SEL_SOFT_6809);
    wire cpu_is_soft6502 = (cpu_sel == CPU_SEL_SOFT_6502);

    // SuperPET expansion hardware on the bus: always with the soft 6809, and
    // for a 6502 when the machine-type bit opts in (as on a real SuperPET).
    wire superpet_mode   = cpu_is_6809 || superpet_io;

    // Both soft cores have no bus pins, so the FPGA drives the shared
    // address / R-W / write-data lines for them. The physical W65C02S drives
    // those itself, so the FPGA releases them when it is selected.
    wire cpu_soft        = cpu_is_6809 || cpu_is_soft6502;

    timing timing (
        .sys_clock_i(sys_clock_i),
        .clk16_en_o(clk16_en),
        .clk8_en_o(clk8_en),
        .cpu_be_o(timing_cpu_be),
        .cpu_clock_o(cpu_clock_o),
        .soft_cpu_clock_o(soft_cpu_clock),
        .cpu_addr_strobe_o(timing_addr_strobe),
        .cpu_data_strobe_o(timing_data_strobe),
        .cpu_data_en_o(timing_data_en),
        .cpu_hold_strobe_o(timing_hold_strobe),
        .cpu_wr_en_o(timing_wr_en),
        .load_sr1_o(load_sr1),
        .load_sr2_o(load_sr2),
        .grant_o(grant),
        .grant_valid_o(grant_valid)
    );
    
    // PIA1 has an isolated PHI2 clock to allow us to read the keyboard matrix
    // without advancing the CPU or the VIA.  For now, we just tie it to the
    // shared CPU clock.
    assign pia1_clock_o = cpu_clock_o;

    // phys_cpu_be describes physical bus ownership, independent of execution.
    // The arbiter grants the socketed CPU an address/data window, but a pending
    // I/O-controller reservation preempts that grant so the FPGA can borrow
    // the slot. READY is intentionally absent: a stopped W65C02S must retain
    // bus-buffer ownership until BE preempts it for an I/O bridge transaction.
    //
    // cpu6502_be instead describes an active 6502 guest access. It combines
    // bus ownership with RDY and is used for all internal decode, strobes, and
    // peripheral side effects. Thus READY stops execution without making the
    // FPGA and physical CPU contend for address/R-W ownership.
    wire phys_cpu_be = timing_cpu_be && !wb_io_reserve;
    wire cpu6502_be  = phys_cpu_be && cpu_ready_o;
    assign cpu_be_o  = cpu_soft ? 1'b0 : phys_cpu_be;

    //
    // SuperPET soft 6809
    //
    // superpet_mc6809 wraps the vendored cavnex/mc6809 core. timing_6809
    // supplies E/Q directly rather than using the vendor wrappers' own
    // MRDY-gated clock-phase generator.
    //

    // Raw bus and status outputs from the soft MC6809 core (held in reset
    // unless cpu_is_6809 is active, muxed into cpu_* below).
    logic [DATA_WIDTH-1:0] mc6809_dout;
    logic [CPU_ADDR_WIDTH-1:0] mc6809_addr;
    logic mc6809_rnw, mc6809_busy, mc6809_lic, mc6809_sync;
    logic [111:0] mc6809_regdata;

    // 6809 clock phases (E/Q) and READY-qualified bus-cycle strobes from
    // timing_6809.sv (gated by wb_io_reserve when muxed into cpu_* below).
    logic cpu6809_be, cpu6809_e, cpu6809_q;
    logic cpu6809_addr_strobe, cpu6809_hold_strobe, cpu6809_wr_en;
    logic cpu6809_halted;

    // cpu_irq_i is asynchronous to sys_clock_i (wire-ORed by the real
    // PIA1/PIA2/VIA chips), so double-flop it before mc6809i's nIRQ.
    logic [1:0] cpu_irq_sync = 2'b00;
    always_ff @(posedge sys_clock_i) begin
        cpu_irq_sync <= { cpu_irq_sync[0], cpu_irq_i };
    end

    // Soft 6551 ACIA (RS-232) interrupt, ORed into the shared IRQ below --
    // on the real board the 6551's open-drain ~IRQ is wire-ORed onto the
    // same line as the motherboard PIA/VIA interrupts.
    logic acia_irq;

    // Super-OS/9 MMU state (driven by address_decoding below).
    logic superpet_flat;
    logic superpet_wp;
    logic superpet_firq_n;

    timing_6809 timing_6809 (
        .sys_clock_i(sys_clock_i),
        .cpu_ready_i(reg_cpu_ready),
        .cpu_reset_i(cpu_reset_i || !cpu_is_6809),
        .cpu_be_i(timing_cpu_be),
        .cpu_clock_i(cpu_clock_o),
        .cpu_addr_strobe_i(timing_addr_strobe),
        .cpu_hold_strobe_i(timing_hold_strobe),
        .cpu_wr_en_i(timing_wr_en),

        .cpu6809_be_o(cpu6809_be),
        .cpu6809_e_o(cpu6809_e),
        .cpu6809_q_o(cpu6809_q),
        .cpu6809_addr_strobe_o(cpu6809_addr_strobe),
        .cpu6809_hold_strobe_o(cpu6809_hold_strobe),
        .cpu6809_wr_en_o(cpu6809_wr_en),
        .cpu6809_halted_o(cpu6809_halted)
    );

    // Capture read data before external PHI2 falls. The soft cores advance
    // later, after a peripheral may have released its read-data output.
    // Delay the consumer strobe so same-edge consumers see the new capture.
    // Both soft cores and the physical CPU share this captured-data boundary.
    // Video/WB keep the raw pins and raw strobe.
    logic [DATA_WIDTH-1:0] cpu_bus_data_q = '0;
    logic                  timing_data_strobe_q = 1'b0;
    logic                  cpu_data_strobe_q = 1'b0;
    // Preserve cell names for EconoPET.sdc's multicycle crossing to soft CPUs.
    (* syn_preserve = "true" *) logic [DATA_WIDTH-1:0] cpu_rdata_q = '0;
    always_ff @(posedge sys_clock_i) begin
        if (timing_data_strobe) begin
            // Soft-core writes must not depend on the one-cycle pad-enable feedback path.
            cpu_bus_data_q <= cpu_write_sel ? cpu_dout : cpu_data_i;
            // Injected read data must not race its own pad round trip
            // (hardware-marginal; sim's ideal feedback hides it).
            if (cpu_be)
                cpu_rdata_q <= cpu_data_mux_oe ? cpu_data_mux_out : cpu_data_i;
        end
        timing_data_strobe_q <= timing_data_strobe;
        // Qualify at capture, giving falling-edge consumers a registered enable.
        cpu_data_strobe_q <= timing_data_strobe && cpu_be;
    end

    superpet_mc6809 mc6809 (
        .data_i(cpu_rdata_q),
        .data_o(mc6809_dout),
        .addr_o(mc6809_addr),
        .rnw_o(mc6809_rnw),
        .e_i(cpu6809_e),
        .q_i(cpu6809_q),
        .irq_ni(!(cpu_irq_sync[1] || acia_irq)),
        // The MMU daughterboard disconnects the motherboard socket's FIRQ pin;
        // its BA/BS decode is the relocated 6809's only FIRQ source.
        .mmu_firq_ni(superpet_firq_n),
        .nmi_ni(1'b1),
        .busy_o(mc6809_busy),
        .lic_o(mc6809_lic),
        .halt_ni(1'b1),
        // Held in reset whenever the physical 6502 owns the bus, so the soft
        // core is quiescent and never drives the shared bus in 6502 mode.
        .reset_ni(!cpu_reset_i && cpu_is_6809),
        .dmabreq_ni(1'b1),
        .regdata_o(mc6809_regdata),
        .sync_o(mc6809_sync)
    );

    // Soft MOS 6502 core (external/m6502), the virtual PET CPU. Its falling
    // clock edge follows external PHI2 by the PIA/VIA hold interval, so the
    // core naturally keeps its bus outputs stable while those devices latch.
    // Raw m6502_* outputs are held in reset unless selected and muxed into
    // cpu_* below.
    logic [CPU_ADDR_WIDTH-1:0] m6502_addr;
    logic [    DATA_WIDTH-1:0] m6502_dout;
    logic                      m6502_rw;    // 1 = read, 0 = write
    logic                      m6502_sync;  // opcode-fetch marker (SYNC)

    cpu_6502 cpu_6502 (
        .i_clk(soft_cpu_clock),
        .o_phi1(),
        .o_phi2(),
        .i_reset_n(!cpu_reset_i && cpu_is_soft6502),
        .i_rdy(cpu_ready_o),
        .i_nmi_n(!cpu_nmi_i && cpu_is_soft6502),
        .i_irq_n(!(cpu_irq_sync[1] || acia_irq)),   // PET IRQ + ACIA (shared bus line)
        .i_so_n(1'b1),
        .o_sync(m6502_sync),
        .i_bus_data(cpu_rdata_q),
        .o_bus_data(m6502_dout),
        .o_bus_addr(m6502_addr),
        .o_rw(m6502_rw),
        .i_debug_sel(3'b0),
        .o_debug_data()
    );

    // Unified active-CPU signals shared by address decoding, peripherals, and
    // the external bus mux, regardless of whether the physical W65C02S, soft
    // 6502, or soft 6809 is selected. Control strobes are qualified by READY
    // (except during 6809 reset, which keeps E/Q clocking so the core can
    // sample nRESET) and !wb_io_reserve. Address and R/W remain live across
    // the full BE window because soft cores advance only after the external
    // PHI2 hold.
    wire [CPU_ADDR_WIDTH-1:0] cpu_addr        = cpu_is_6809     ? mc6809_addr
                                              : cpu_is_soft6502 ? m6502_addr
                                              :                   cpu_addr_i;
    wire                      cpu_we          = cpu_is_6809     ? !mc6809_rnw
                                              : cpu_is_soft6502 ? !m6502_rw
                                              :                   cpu_we_i;
    wire [    DATA_WIDTH-1:0] cpu_dout        = cpu_is_6809 ? mc6809_dout : m6502_dout;
    // Reset keeps E/Q clocking so the 6809 can sample nRESET. Bridge
    // reservations still block its bus access.
    wire                      cpu_be          = cpu_is_6809 ? cpu6809_be && !wb_io_reserve
                                                            : cpu6502_be;
    wire                      cpu_addr_strobe = cpu_is_6809 ? cpu6809_addr_strobe && !wb_io_reserve
                                                            : timing_addr_strobe && cpu6502_be;
    wire                      cpu_data_strobe = cpu_data_strobe_q;
    wire                      cpu_wr_en       = cpu_is_6809 ? cpu6809_wr_en && !wb_io_reserve
                                                            : timing_wr_en && cpu6502_be;

    wire cpu_wr_strobe = cpu_data_strobe && cpu_we;

    //
    // Wishbone <-> RAM Bridge
    //

    logic [DATA_WIDTH-1:0] ram_wb_din;
    logic                  ram_wb_stall;
    logic                  ram_wb_ack;

    // System-bus outputs driven by ram.sv during non-CPU Wishbone slots
    // (video fetches and MCU SPI RAM accesses).
    logic [RAM_ADDR_WIDTH-1:0] wb_ram_addr;     // Captured address for read/write cycle
    logic                      wb_ram_oe;       // OE signal for read cycle
    logic                      wb_ram_we;       // WE signal for write cycle
    logic [    DATA_WIDTH-1:0] wb_ram_dout;     // FPGA -> RAM
    logic                      wb_ram_doe;

    ram ram (
        .wb_clock_i(sys_clock_i),
        .wbp_addr_i(wb_addr),
        .wbp_data_i(wb_dout),
        .wbp_data_o(ram_wb_din),
        .wbp_we_i(wb_we),
        .wbp_cycle_i(wb_cycle),
        .wbp_strobe_i(wb_strobe),
        .wbp_stall_o(ram_wb_stall),
        .wbp_ack_o(ram_wb_ack),
        .wbp_sel_i(ram_wb_sel),

        .ram_oe_o(wb_ram_oe),
        .ram_we_o(wb_ram_we),
        .ram_addr_o(wb_ram_addr),
        .ram_data_i(cpu_data_i),
        .ram_data_o(wb_ram_dout),
        .ram_data_oe(wb_ram_doe)
    );

    //
    // Register File
    //

    logic [DATA_WIDTH-1:0] reg_wb_din;
    logic reg_wb_stall;
    logic reg_wb_ack;
    logic video_col_80_mode;
    logic [11:10] video_ram_mask;
    logic video_jiffy_video_on;

    // Audio control register.
    logic audio_enable;

    logic reg_cpu_ready;    // CPU ready control register from register file
    logic bp_halted;
    logic [CPU_ADDR_WIDTH-1:0] bp_addr;
    logic bp_clear;

    register_file register_file (
        .wb_clock_i(sys_clock_i),
        .wbp_addr_i(wb_addr),
        .wbp_data_i(wb_dout),
        .wbp_data_o(reg_wb_din),
        .wbp_we_i(wb_we),
        .wbp_cycle_i(wb_cycle),
        .wbp_strobe_i(wb_strobe),
        .wbp_ack_o(reg_wb_ack),
        .wbp_stall_o(reg_wb_stall),
        .wbp_sel_i(reg_wb_sel),

        // Status register
        .text_mode_i(text_mode_i),
        .config_crt_i(config_crt_i),
        .config_keyboard_i(config_keyboard_i),
        .config_hz_i(config_hz_i),

        // CPU control register
        .cpu_ready_o(reg_cpu_ready),
        .cpu_reset_o(cpu_reset_o),
        .cpu_nmi_o(cpu_nmi_o),
        .cpu_sel_o(cpu_sel),
        .superpet_io_o(superpet_io),

        // Breakpoint
        .bp_halted_i(bp_halted),
        .bp_addr_i(bp_addr),
        .bp_clear_o(bp_clear),

        // Video control register
        .video_col_80_mode_o(video_col_80_mode),
        .video_ram_mask_o(video_ram_mask),
        .video_jiffy_video_on_o(video_jiffy_video_on),

        // Audio control register
        .audio_enable_o(audio_enable)
    );

    //
    // Breakpoint Detection
    //

    // cpu_sync_i floats with the socket empty, so soft cores use their own
    // fetch marker. The 6809 has none, so breakpoints are 6502-only.
    wire bp_sync = cpu_is_6809     ? 1'b0
                 : cpu_is_soft6502 ? m6502_sync
                 :                   cpu_sync_i;

    breakpoint breakpoint (
        .sys_clock_i(sys_clock_i),
        .cpu_sync_i(bp_sync),
        .cpu_data_i(cpu_bus_data_q),
        .cpu_addr_i(cpu_addr),
        .cpu_data_strobe_i(cpu_data_strobe),
        .cpu_be_i(cpu_be),
        .cpu_ready_i(reg_cpu_ready),
        .clear_i(bp_clear),
        .cpu_ready_o(cpu_ready_o),
        .halted_o(bp_halted),
        .addr_o(bp_addr)
    );

    //
    // Address Decoding
    //

    // Decoded region selects, memory attributes, and translated SRAM
    // address bits from address_decoding.sv for the current cpu_addr.
    logic dec_ram_en;
    logic dec_pia1_en;
    logic dec_pia2_en;
    logic dec_via_en;
    logic dec_sid_en;
    logic dec_io_en;
    logic dec_crtc_en;
    logic dec_unmapped;
    logic dec_vram;
    logic dec_readonly;
    logic dec_a12;
    logic dec_a13;
    logic dec_a14;
    logic dec_a15;
    logic dec_a16;

    address_decoding address_decoding (
        .reset_i(cpu_reset_i),
        .sys_clock_i(sys_clock_i),
        
        .cpu_be_i(cpu_be),
        .cpu_wr_strobe_i(cpu_wr_strobe),
        .cpu_addr_i(cpu_addr),
        .cpu_data_i(cpu_bus_data_q),
        // SuperPET expansion I/O: always with the soft 6809; a real SuperPET
        // keeps it on the bus in 6502 mode as well, opted in via the machine-
        // type bit (a12-a14 bank splice below remains soft-CPU only).
        .superpet_en_i(superpet_mode),

        .ram_en_o(dec_ram_en),
        .pia1_en_o(dec_pia1_en),
        .pia2_en_o(dec_pia2_en),
        .via_en_o(dec_via_en),
        .sid_en_o(dec_sid_en),
        .io_en_o(dec_io_en),
        .crtc_en_o(dec_crtc_en),
        .unmapped_o(dec_unmapped),
        .is_vram_o(dec_vram),

        .is_readonly_o(dec_readonly),
        .decoded_a12_o(dec_a12),
        .decoded_a13_o(dec_a13),
        .decoded_a14_o(dec_a14),
        .decoded_a15_o(dec_a15),
        .decoded_a16_o(dec_a16),

        .sync_i(mc6809_sync),
        .superpet_flat_o(superpet_flat),
        .superpet_wp_o(superpet_wp),
        .superpet_firq_n_o(superpet_firq_n)
    );

    //
    // Video
    //

    logic [WB_ADDR_WIDTH-1:0] video_addr;    // Captured address for read
    logic [   DATA_WIDTH-1:0] video_din;     // Peripheral -> Video (WE=0)
    logic                     video_we;
    logic                     video_cycle;
    logic                     video_strobe;
    logic                     video_stall;
    logic                     video_ack;

    logic [   DATA_WIDTH-1:0] crtc_dout;     // CRTC -> CPU
    logic                     crtc_oe;

    logic [   DATA_WIDTH-1:0] crtc_wb_din;   // CRTC read back via Wishbone
    logic                     crtc_wb_stall;
    logic                     crtc_wb_ack;
    logic                     video_on;

    video video (
        // Wishbone controller used to fetch VRAM/VROM data
        .wb_clock_i(sys_clock_i),
        .wbc_addr_o(video_addr),
        .wbc_data_i(video_din),
        .wbc_we_o(video_we),
        .wbc_cycle_o(video_cycle),
        .wbc_strobe_o(video_strobe),
        .wbc_stall_i(video_stall),
        .wbc_ack_i(video_ack),

        // Wishbone peripheral for reading/writing CRTC registers
        .wbp_addr_i(wb_addr),
        .wbp_data_i(wb_dout),
        .wbp_data_o(crtc_wb_din),
        .wbp_we_i(wb_we),
        .wbp_cycle_i(wb_cycle),
        .wbp_strobe_i(wb_strobe),
        .wbp_stall_o(crtc_wb_stall),
        .wbp_ack_o(crtc_wb_ack),
        .wbp_sel_i(crtc_wb_sel),

        // Video timing
        .clk8_en_i(clk8_en),                // 8 MHz pixel clock for 40 column mode
        .clk16_en_i(clk16_en),              // 16 MHz pixel clock for 80 column mode

        .config_crt_i(config_crt_i),        // Controls polarity of video signals (0 = 12"/CRTC, 1 = 9"/non-CRTC)

        .cpu_reset_i(cpu_reset_i),
        .crtc_clk_en_i(timing_data_strobe), // 1 MHz clock enable for 'sys_clock_i'
        .crtc_cs_i(dec_crtc_en),            // Asserted by address decoding when 'cpu_addr' is in CRTC range
        .crtc_rs_i(cpu_addr[0]),            // Register select (0 = write address/read status, 1 = read addressed register)
        .crtc_we_i(cpu_we),                 // Direction of data transfers (0 = reading from CRTC, 1 = writing to CRTC)
        // Soft-core writes must not depend on the one-cycle pad-enable feedback path.
        .crtc_data_i(cpu_soft ? cpu_dout : cpu_data_i),
        .crtc_data_o(crtc_dout),            // CRTC -> CPU
        .crtc_data_oe(crtc_oe),             // Asserted when CPU is reading from CRTC

        // Dot Gen
        .load_sr1_i(load_sr1),
        .load_sr2_i(load_sr2),
        .col_80_mode_i(video_col_80_mode),  // 0 = 40 column mode, 1 = 80 column mode
        .text_mode_i(text_mode_i),
        .h_sync_o(horiz_drive_o),
        .v_sync_o(vert_drive_o),
        .video_on_o(video_on),
        .video_o(video_o)
    );

    // Select VERT DRIVE (CRTC models) or legacy VIDEO ON / SYNC (2001/2001N ROMs)
    // for both physical PIA1 CB1 / VIA PB5 and virtual VIA PB5 readback.
    wire jiffy_clock = video_jiffy_video_on ? video_on : vert_drive_o;
    assign jiffy_clock_o = jiffy_clock;

    //
    // Audio
    //
    audio audio (
        .reset_i(cpu_reset_i),
        .sys_clock_i(sys_clock_i),
        .clk1_en_i(load_sr1),
        .cpu_wr_strobe_i(cpu_wr_strobe),
        .sid_en_i(dec_sid_en),
        .addr_i(cpu_addr[SID_ADDR_REG_WIDTH-1:0]),
        .data_i(cpu_bus_data_q),
        .data_o(),                 // TODO: Read back from SID?
        .diag_i(diag_i),
        .via_cb2_i(via_cb2_i),
        .audio_enable_i(audio_enable),
        .audio_l_o(audio_l_o),
        .audio_r_o(audio_r_o)
    );

    //
    // BRAM (Character ROM)
    //

    logic [DATA_WIDTH-1:0] bram_wb_din;
    logic                  bram_wb_stall;
    logic                  bram_wb_ack;

    bram #(
        .DATA_DEPTH(4096)   // 4KB for character ROM (2 character sets x 2KB each)
    ) bram (
        .wb_clock_i(sys_clock_i),
        .wbp_addr_i(wb_addr),
        .wbp_data_i(wb_dout),
        .wbp_data_o(bram_wb_din),
        .wbp_we_i(wb_we),
        .wbp_cycle_i(wb_cycle),
        .wbp_strobe_i(wb_strobe),
        .wbp_stall_o(bram_wb_stall),
        .wbp_ack_o(bram_wb_ack),
        .wbp_sel_i(bram_wb_sel)
    );

    //
    // USB Keyboard
    //

    logic [DATA_WIDTH-1:0] kbd_wb_din;
    logic                  kbd_wb_stall;
    logic                  kbd_wb_ack;

    logic [DATA_WIDTH-1:0] kbd_dout;
    logic                  kbd_doe;

    keyboard keyboard (
        .reset_i(cpu_reset_o),
        .wb_clock_i(sys_clock_i),
        .wbp_addr_i(wb_addr),
        .wbp_data_i(wb_dout),
        .wbp_data_o(kbd_wb_din),
        .wbp_we_i(wb_we),
        .wbp_cycle_i(wb_cycle),
        .wbp_strobe_i(wb_strobe),
        .wbp_stall_o(kbd_wb_stall),
        .wbp_ack_o(kbd_wb_ack),
        .wbp_sel_i(kbd_wb_sel),
        
        .cpu_be_i(cpu_be),
        .cpu_data_strobe_i(cpu_data_strobe),
        .cpu_data_i(cpu_bus_data_q),
        .cpu_data_o(kbd_dout),
        .cpu_data_oe(kbd_doe),
        .cpu_we_i(cpu_we),

        .pia1_cs_i(dec_pia1_en),
        .pia1_rs_i(cpu_addr[PIA_RS_WIDTH-1:0])
    );

    //
    // SPI <-> PET I/O Bridge (PIA1, PIA2, VIA)
    //
    // SPI RAM accesses bypass PET CPU address decoding. This bridge provides
    // separate SPI access to physical PIA1, PIA2, and VIA registers via a
    // dedicated Wishbone address.
    //
    // The bridge uses the CPU's bus slot. Firmware must clear the register
    // file's CPU_READY bit (reg_cpu_ready) before requesting I/O access.
    // SPI slots occur with BE and E/Q low, so the preceding READY-clear write
    // pauses the 6809 before a later SPI slot can admit the I/O request.
    //
    logic [    DATA_WIDTH-1:0] io_ctl_wb_din;
    logic                      io_ctl_wb_stall;
    logic                      io_ctl_wb_ack;

    // System-bus outputs driven by io_controller.sv when the MCU borrows a
    // halted CPU bus slot to access physical PIA1, PIA2, or VIA registers.
    logic                      wb_io_bus_own;
    logic [CPU_ADDR_WIDTH-1:0] wb_io_addr;
    logic [    DATA_WIDTH-1:0] wb_io_dout;
    logic                      wb_io_doe;
    logic                      wb_io_we;
    logic                      wb_io_oe;
    logic                      wb_io_pia1_cs;
    logic                      wb_io_pia2_cs;
    logic                      wb_io_via_cs;

    io_controller io_controller (
        .wb_clock_i(sys_clock_i),
        .wbp_addr_i(wb_addr),
        .wbp_data_i(wb_dout),
        .wbp_data_o(io_ctl_wb_din),
        .wbp_we_i(wb_we),
        .wbp_cycle_i(wb_cycle),
        .wbp_strobe_i(wb_strobe),
        .wbp_stall_o(io_ctl_wb_stall),
        .wbp_ack_o(io_ctl_wb_ack),
        .wbp_sel_i(io_wb_sel),

        .cpu_ready_i(reg_cpu_ready),
        .cpu_slot_be_i(timing_cpu_be),
        .cpu_data_strobe_i(timing_data_strobe),
        .cpu_hold_strobe_i(timing_hold_strobe),
        .cpu_data_i(cpu_data_i),

        .bus_reserve_o(wb_io_reserve),
        .bus_own_o(wb_io_bus_own),
        .bus_addr_o(wb_io_addr),
        .bus_data_o(wb_io_dout),
        .bus_data_oe_o(wb_io_doe),
        .bus_we_o(wb_io_we),
        .io_oe_o(wb_io_oe),
        .pia1_cs_o(wb_io_pia1_cs),
        .pia2_cs_o(wb_io_pia2_cs),
        .via_cs_o(wb_io_via_cs)
    );

    //
    // IEEE-488 drive emulation
    //

    logic [DATA_WIDTH-1:0] ieee_wb_din;
    logic                  ieee_wb_stall;
    logic                  ieee_wb_ack;
    logic [DATA_WIDTH-1:0] ieee_dout;
    logic                  ieee_doe;
    // Per-chip external chip-select suppression claims from ieee.sv.
    logic                  ieee_claim_pia1;
    logic                  ieee_claim_pia2;
    logic                  ieee_claim_via_oe;
    logic                  ieee_claim_via_cs;

    ieee ieee (
        .wb_clock_i(sys_clock_i),
        .ifc_i(cpu_reset_i),

        .wbp_addr_i(wb_addr),
        .wbp_data_i(wb_dout),
        .wbp_data_o(ieee_wb_din),
        .wbp_we_i(wb_we),
        .wbp_cycle_i(wb_cycle),
        .wbp_strobe_i(wb_strobe),
        .wbp_stall_o(ieee_wb_stall),
        .wbp_ack_o(ieee_wb_ack),
        .wbp_sel_i(ieee_wb_sel),

        .cpu_be_i(cpu_be),
        .cpu_addr_strobe_i(cpu_addr_strobe),
        .cpu_data_strobe_i(cpu_data_strobe),
        .cpu_data_i(cpu_bus_data_q),
        .cpu_data_o(ieee_dout),
        .cpu_data_oe(ieee_doe),
        .cpu_we_i(cpu_we),

        .pia1_cs_i(dec_pia1_en),
        .pia2_cs_i(dec_pia2_en),
        .via_cs_i(dec_via_en),
        .rs_i(cpu_addr[VIA_RS_WIDTH-1:0]),
        .claim_pia1_o(ieee_claim_pia1),
        .claim_pia2_o(ieee_claim_pia2),
        .claim_via_oe_o(ieee_claim_via_oe),
        .claim_via_cs_o(ieee_claim_via_cs),

        .diag_i(diag_i),
        .vert_i(jiffy_clock)
    );

    //
    // Wishbone
    //

    // Many controllers -> one bus
    wbc_mux #(
        .COUNT(2)
    ) wbc_mux (
        .wb_clock_i(sys_clock_i),

        // Wishbone controllers to mux
        .wbc_cycle_i({ spi1_cycle, video_cycle }),
        .wbc_strobe_i({ spi1_strobe, video_strobe }),
        .wbc_addr_i({ spi1_addr, video_addr }),
        .wbc_din_o({ spi1_din, video_din }),
        .wbc_dout_i({ spi1_dout, 8'hxx }), // Video has no data out
        .wbc_we_i({ spi1_we, video_we }),
        .wbc_stall_o({ spi1_stall, video_stall }),
        .wbc_ack_o({ spi1_ack, video_ack }),

        // Wishbone bus
        .wb_addr_o(wb_addr),
        .wb_din_i(wb_din),
        .wb_dout_o(wb_dout),
        .wb_we_o(wb_we),
        .wb_cycle_o(wb_cycle),
        .wb_strobe_o(wb_strobe),
        .wb_stall_i(wb_stall),
        .wb_ack_i(wb_ack),

        // Control signals
        .wbc_grant_i(grant),
        .wbc_grant_valid_i(grant_valid)
    );

    // One bus -> many peripherals
    wbp_mux #(
        .COUNT(7)
    ) wbp_mux (
        .wbp_sel_i({ ram_wb_sel, reg_wb_sel, kbd_wb_sel, io_wb_sel, crtc_wb_sel, bram_wb_sel, ieee_wb_sel }),

        // Wishbone Bus
        .wb_din_o(wb_din),
        .wb_stall_o(wb_stall),
        .wb_ack_o(wb_ack),

        // Wishbone peripherals to mux
        .wbp_din_i({ ram_wb_din, reg_wb_din, kbd_wb_din, io_ctl_wb_din, crtc_wb_din, bram_wb_din, ieee_wb_din }),
        .wbp_stall_i({ ram_wb_stall, reg_wb_stall, kbd_wb_stall, io_ctl_wb_stall, crtc_wb_stall, bram_wb_stall, ieee_wb_stall }),
        .wbp_ack_i({ ram_wb_ack, reg_wb_ack, kbd_wb_ack, io_ctl_wb_ack, crtc_wb_ack, bram_wb_ack, ieee_wb_ack })
    );

    //
    // System Bus
    //

    logic [DATA_WIDTH-1:0] open_bus_dout;
    logic                  open_bus_oe;

    open_bus open_bus (
        .sys_clock_i(sys_clock_i),
        .cpu_data_strobe_i(cpu_data_strobe),
        .cpu_data_i(cpu_bus_data_q),
        .unmapped_i(dec_unmapped),
        .cpu_be_i(cpu_be),
        .cpu_we_i(cpu_we),
        .data_o(open_bus_dout),
        .data_oe(open_bus_oe)
    );

    // Soft cores have no bus pins, so the FPGA drives their write data. The mux
    // selects it for the whole BE window, which gives the registered pad output
    // time to settle before the enable below opens.
    wire cpu_write_sel = cpu_soft && cpu_be && cpu_we;

    // Mirror a physical CPU's write-data window: high-Z until the data-valid
    // point (tMDS past rising PHI2), then held past WE's rising edge until BE
    // drops, so releasing the driver never races the SRAM latch.
    wire cpu_driving_data_bus = cpu_write_sel && timing_data_en;

    logic [DATA_WIDTH-1:0] cpu_data_mux_out;
    logic                  cpu_data_mux_oe;

    //
    // SuperPET RS-232: soft 6551 ACIA at $EFF0-$EFF3
    //
    logic [DATA_WIDTH-1:0] acia_dout;
    logic                  acia_doe;

    acia6551 acia6551 (
        .sys_clock_i(sys_clock_i),
        .reset_i(cpu_reset_i),

        .cpu_be_i(cpu_be),
        .cpu_data_strobe_i(cpu_data_strobe),
        .cpu_addr_i(cpu_addr),
        .cpu_data_i(cpu_bus_data_q),
        .cpu_data_o(acia_dout),
        .cpu_data_oe(acia_doe),
        .cpu_we_i(cpu_we),
        // SuperPET machines only; flat mode maps $EFF0-$EFF3 as RAM.
        .enable_i(superpet_mode && !superpet_flat),

        .txd_o(uart_txd_o),
        .rxd_i(uart_rxd_i),
        .rts_n_o(uart_rts_n_o),
        .cts_n_i(uart_cts_n_i),
        .dtr_n_o(),                  // no pin budget; HOSTCM doesn't need it
        .dsr_n_i(1'b0),              // strapped asserted (in-band flow control)
        .dcd_n_i(1'b0),

        .irq_o(acia_irq)
    );

    //
    // SuperPET 6702 security dongle at $EFE0 (Waterloo startup checks it)
    //
    logic [DATA_WIDTH-1:0] dongle_dout;
    logic                  dongle_doe;

    dongle6702 dongle6702 (
        .sys_clock_i(sys_clock_i),
        .reset_i(cpu_reset_i),
        .cpu_be_i(cpu_be),
        .cpu_data_strobe_i(cpu_data_strobe),
        .cpu_addr_i(cpu_addr),
        .cpu_data_i(cpu_bus_data_q),
        .cpu_data_o(dongle_dout),
        .cpu_data_oe(dongle_doe),
        .cpu_we_i(cpu_we),
        // SuperPET machines only; flat mode maps $EFE0 as RAM.
        .enable_i(superpet_mode && !superpet_flat)
    );

    // Many controllers -> System data bus
    cpu_data_mux #(
        .COUNT(9)
    ) cpu_data_mux (
        .data_i({ open_bus_dout, wb_ram_dout, crtc_dout, kbd_dout, ieee_dout, acia_dout, dongle_dout, cpu_dout, wb_io_dout }),
        // ieee_doe never overlaps open_bus (it claims mapped PIA/VIA reads), so
        // only the $EFxx peripherals mask it.
        .oe_i({ open_bus_oe & !acia_doe & !dongle_doe, wb_ram_doe, crtc_oe & cpu_be, kbd_doe & cpu_be & !cpu_we, ieee_doe & cpu_be & !cpu_we, acia_doe & cpu_be & !cpu_we, dongle_doe & cpu_be & !cpu_we, cpu_write_sel, wb_io_doe }),
        .data_o(cpu_data_mux_out),
        .oe_o(cpu_data_mux_oe)
    );

    assign cpu_data_oe = cpu_write_sel ? timing_data_en : cpu_data_mux_oe;

    // Register the pad output; the mux select cone can miss timing. Sources
    // are stable for multiple cycles, so the delay is harmless. cpu_data_oe
    // stays combinational (false-pathed in the SDC).
    always_ff @(posedge sys_clock_i) begin
        cpu_data_o <= cpu_data_mux_out;
    end

    wire cpu_rd_en = cpu_be && !cpu_we;
    wire external_bus_we = wb_io_bus_own ? wb_io_we : cpu_we;

    // A fabric peripheral claiming the bus (IEEE/ACIA/dongle) mutes external
    // transceiver U8 (/IO_OE) so the FPGA and a real PIA/VIA never drive CPU/D
    // in the same cycle. External chip-selects stay enabled on PIA1/VIA reads
    // (clearing Cassette #1/#2 IRQ flags behind muted U8) and suppress only
    // PIA2 accesses and VIA $E842 DDRB writes. Pre-combine sys_clock_i-registered
    // terms so late-arriving cpu_be traverses only one LUT to each output pad.
    (* syn_keep = "true" *) wire ext_pia1_cs_sel = dec_pia1_en && !kbd_doe && !acia_doe && !dongle_doe;
    (* syn_keep = "true" *) wire ext_pia1_oe_sel = ext_pia1_cs_sel && !ieee_claim_pia1;
    (* syn_keep = "true" *) wire ext_pia2_sel    = dec_pia2_en && !ieee_claim_pia2 && !acia_doe && !dongle_doe;
    (* syn_keep = "true" *) wire ext_via_cs_sel  = dec_via_en  && !ieee_claim_via_cs && !acia_doe && !dongle_doe;
    (* syn_keep = "true" *) wire ext_via_oe_sel  = dec_via_en  && !ieee_claim_via_oe && !acia_doe && !dongle_doe;
    (* syn_keep = "true" *) wire ext_io_sel      = ext_pia1_oe_sel || ext_pia2_sel || ext_via_oe_sel;

    assign io_oe_o   = (cpu_be && ext_io_sel)      || wb_io_oe;
    assign pia1_cs_o = (cpu_be && ext_pia1_cs_sel) || wb_io_pia1_cs;
    assign pia2_cs_o = (cpu_be && ext_pia2_sel)    || wb_io_pia2_cs;
    assign via_cs_o  = (cpu_be && ext_via_cs_sel)  || wb_io_via_cs;

    assign ram_oe_o  = (cpu_rd_en && dec_ram_en) || wb_ram_oe;
    assign ram_we_o  = (cpu_wr_en && cpu_we && dec_ram_en && !dec_readonly
                        && !superpet_wp) || wb_ram_we;

    // A soft core has no bus pins, so the FPGA always drives its address bus
    // window and every WB<->RAM slot. With the physical 6502 selected, address
    // ownership follows phys_cpu_be, not cpu6502_be: clearing READY pauses the
    // CPU's effects but does not transfer its address-buffer ownership.
    assign cpu_addr_oe = cpu_soft || !phys_cpu_be;

    // SRAM A12-A14 have no dedicated FPGA pins -- they are wired to the shared
    // bus. With the soft 6809 the FPGA drives the bus anyway, so 16-bank
    // $9000-$9FFF switching needs no hardware change: splice the bank-translated
    // a12-a14 (identity outside the window) into the bus address during the CPU
    // window. I/O is unaffected -- its selects come from cpu_addr and A0-A1.
    assign cpu_addr_o = wb_io_bus_own
        ? wb_io_addr
        : cpu_be
            ? { cpu_addr[15], dec_a14, dec_a13, dec_a12, cpu_addr[11:0] }
            : wb_ram_addr[15:0];

    // R/W feeds the U8 level shifter and the PIA/VIA R/W inputs with no
    // pull-up on the net (see MAGIC.kicad_sch), so it must be driven
    // whenever a soft core owns the bus -- and released for the physical
    // CPU, which drives its own R/W pin.
    assign cpu_we_oe = (cpu_soft && cpu_be) || wb_io_bus_own;
    assign cpu_we_o  = external_bus_we;

    wire ram_addr_a10_mask = !dec_vram | video_ram_mask[10];
    wire ram_addr_a11_mask = !dec_vram | video_ram_mask[11];

    // When the CPU is driving the bus, apply masks to RAM A10/A11 to wrap video memory.
    assign ram_addr_a10_o = cpu_be
        ? cpu_addr[10] & ram_addr_a10_mask
        : cpu_addr_o[10];

    assign ram_addr_a11_o = cpu_be
        ? cpu_addr[11] & ram_addr_a11_mask
        : cpu_addr_o[11];

    // When the CPU is driving the bus, the control register at $FFF0 controls
    // the memory mapping for the upper 64k expansion.
    assign ram_addr_a15_o = cpu_be ? dec_a15 : cpu_addr_o[15];
    assign ram_addr_a16_o = cpu_be ? dec_a16 : wb_ram_addr[16];

    // synthesis off

    // At most one source may drive the CPU data bus at a time:
    //   ram_oe_o      - External SRAM (output enabled)
    //   io_oe_o       - External IO chips (PIA1, PIA2, VIA) when selected and CPU is reading
    //   cpu_data_oe   - FPGA (keyboard intercept, CRTC, WB-RAM bridge, and a soft
    //                   core's own write data, which the FPGA must drive since the
    //                   core has no bus pins of its own)
    wire ram_driving_data_bus  = ram_oe_o;
    wire io_driving_data_bus   = io_oe_o && !external_bus_we;
    wire fpga_driving_data_bus = cpu_data_oe;

    // Socketed CPU drives write data externally; cpu_driving_data_bus is soft-core only.
    wire phys_cpu_driving_data_bus = !cpu_soft && cpu_be && cpu_we;

    wire [3:0] dbg_data_bus_drivers = {
        phys_cpu_driving_data_bus, ram_driving_data_bus,
        io_driving_data_bus, fpga_driving_data_bus
    };
    wire [1:0] dbg_ram_oe_we = {ram_oe_o, ram_we_o};
    wire [2:0] dbg_io_selects = {pia1_cs_o, pia2_cs_o, via_cs_o};

    // PIA/VIA latch on PHI2's falling edge, and therefore require ADDR, DATA, and RW
    // to be held stable for a short time after PHI2 drops.
    logic [CPU_ADDR_WIDTH-1:0] dbg_prev_cpu_addr;
    logic                      dbg_prev_cpu_we;
    logic [    DATA_WIDTH-1:0] dbg_prev_cpu_data;
    logic                      dbg_prev_be = 1'b0;
    logic                      dbg_prev_data_oe = 1'b0;
    always_ff @(posedge sys_clock_i) begin
        // The delayed soft-core falling edges keep ADDR and R/W stable for the
        // entire BE window.
        if (cpu_soft && cpu_be && dbg_prev_be) begin
            assert (cpu_addr === dbg_prev_cpu_addr)
                else $fatal(1, "cpu_addr changed %h -> %h while BE asserted", dbg_prev_cpu_addr, cpu_addr);
            assert (cpu_we === dbg_prev_cpu_we)
                else $fatal(1, "cpu_we changed %b -> %b while BE asserted", dbg_prev_cpu_we, cpu_we);
        end

        // We assert that the FPGA's write-data output is stable while the CPU is
        // driving the bus.
        if (cpu_driving_data_bus && dbg_prev_data_oe) begin
            assert (cpu_data_o === dbg_prev_cpu_data)
                else $fatal(1, "cpu_data_o changed %h -> %h while driving write data", dbg_prev_cpu_data, cpu_data_o);
        end

        dbg_prev_be       <= cpu_be;
        dbg_prev_cpu_addr <= cpu_addr;
        dbg_prev_cpu_we   <= cpu_we;
        dbg_prev_data_oe  <= cpu_driving_data_bus;
        dbg_prev_cpu_data <= cpu_data_o;
    end

    always_ff @(posedge sys_clock_i or negedge sys_clock_i) begin
        assert(!cpu_be || !ram_wb_stall) else $fatal(1, "WB<->RAM bridge must be stalled when CPU is driving bus");
        assert(!cpu_be || !wb_ram_oe)    else $fatal(1, "WB<->RAM bridge must not assert OE when CPU is driving bus");
        assert(!cpu_be || !wb_ram_we)    else $fatal(1, "WB<->RAM bridge must not assert WE when CPU is driving bus");
        assert(!cpu_be || !ram_wb_ack)   else $fatal(1, "WB<->RAM bridge must not assert ACK when CPU is driving bus");
        assert(!io_oe_o  ||  cpu_be || wb_io_bus_own) else $fatal(1, "IO must not be active unless CPU or I/O controller is driving bus");
        assert(!io_oe_o  || !ram_we_o)      else $fatal(1, "IO and RAM_WE must not be active at same time");

        assert(!ram_we_o || wb_ram_doe
               || ((cpu_driving_data_bus || phys_cpu_driving_data_bus) && cpu_wr_en))
            else $fatal(1, "RAM_WE asserted but valid data not driven to bus");

        assert(!wb_io_bus_own || (!cpu_be && !cpu_be_o))
            else $fatal(1, "I/O bridge owns the bus while a CPU is enabled");
        assert(!ieee_doe || !cpu_be || cpu_we
               || (dec_pia1_en && ieee_claim_pia1) || (dec_pia2_en && ieee_claim_pia2) || (dec_via_en && ieee_claim_via_oe))
            else $fatal(1, "ieee_doe asserted without matching /IO_OE mute claim");
        assert($onehot0(dbg_io_selects))
            else $fatal(1, "Multiple physical I/O devices selected");
        assert($onehot0(dbg_data_bus_drivers)) else $fatal(1, "Multiple drivers on CPU data bus: {physical CPU, ram, io, fpga}=%b", dbg_data_bus_drivers);
        assert($onehot0(dbg_ram_oe_we)) else $fatal(1, "RAM must be reading or writing, not both: {ram_oe, ram_we}=%b", dbg_ram_oe_we);
    end
    // synthesis on
endmodule
