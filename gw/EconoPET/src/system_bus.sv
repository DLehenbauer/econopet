// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`timescale 1ns / 1ps

import common_pkg::*;

// System bus output multiplexer and external-pin arbiter.
//
// Combines the three system-bus controllers (active CPU, Wishbone-to-RAM
// bridge, and Wishbone-to-I/O bridge) plus fabric peripherals (a uniform
// PERIPH_COUNT peripheral interface and the open_bus fallback) onto the
// external PET/SRAM/IO pins, while enforcing single-driver and hold-stability
// invariants in simulation.
module system_bus #(
    parameter int unsigned PERIPH_COUNT = 5 // Fabric peripherals (CRTC, keyboard, IEEE, ACIA, dongle)
) (
    input  logic sys_clock_i,

    // Active CPU view (physical 6502, soft 6502, or soft 6809)
    input  logic                      cpu_soft_i,
    input  logic                      phys_cpu_be_i,
    input  logic                      cpu_be_i,
    input  logic                      cpu_data_strobe_i,
    input  logic                      cpu_wr_en_i,
    input  logic [CPU_ADDR_WIDTH-1:0] cpu_addr_i,
    input  logic                      cpu_we_i,
    input  logic [    DATA_WIDTH-1:0] cpu_dout_i,
    input  logic [    DATA_WIDTH-1:0] cpu_bus_data_i,     // Captured bus byte (for open-bus fallback)
    input  logic                      timing_data_en_i,

    // Decoded address-map attributes
    input  logic                      dec_ram_en_i,
    input  logic                      dec_pia1_en_i,
    input  logic                      dec_pia2_en_i,
    input  logic                      dec_via_en_i,
    input  logic                      dec_unmapped_i,
    input  logic                      dec_vram_i,
    input  logic                      dec_readonly_i,
    input  logic                      dec_a12_i,
    input  logic                      dec_a13_i,
    input  logic                      dec_a14_i,
    input  logic                      dec_a15_i,
    input  logic                      dec_a16_i,
    input  logic                      superpet_wp_i,
    input  logic [11:10]              video_ram_mask_i,

    // Wishbone-to-RAM bridge (ram.sv)
    input  logic [RAM_ADDR_WIDTH-1:0] wb_ram_addr_i,
    input  logic                      wb_ram_oe_i,
    input  logic                      wb_ram_we_i,
    input  logic [    DATA_WIDTH-1:0] wb_ram_dout_i,
    input  logic                      wb_ram_doe_i,

    // Wishbone-to-I/O bridge (io_controller.sv)
    input  logic                      wb_io_bus_own_i,
    input  logic [CPU_ADDR_WIDTH-1:0] wb_io_addr_i,
    input  logic [    DATA_WIDTH-1:0] wb_io_dout_i,
    input  logic                      wb_io_doe_i,
    input  logic                      wb_io_we_i,
    input  logic                      wb_io_oe_i,
    input  logic                      wb_io_pia1_cs_i,
    input  logic                      wb_io_pia2_cs_i,
    input  logic                      wb_io_via_cs_i,

    // Uniform fabric peripheral interface:
    //   periph_dout_i        - read data byte driven onto cpu_data
    //   periph_doe_i         - drive cpu_data on a CPU read (also masks open_bus)
    //   periph_io_oe_mute_i  - mute external transceiver U8 (/IO_OE)
    //   periph_io_cs_mute_i  - suppress addressed physical I/O CS (implies /IO_OE mute)
    input  logic [PERIPH_COUNT-1:0][DATA_WIDTH-1:0] periph_dout_i,
    input  logic [PERIPH_COUNT-1:0]                 periph_doe_i,
    input  logic [PERIPH_COUNT-1:0]                 periph_io_oe_mute_i,
    input  logic [PERIPH_COUNT-1:0]                 periph_io_cs_mute_i,

    // Internal FPGA data-mux tap (used by main.sv to capture cpu_rdata_q)
    output logic [    DATA_WIDTH-1:0] fpga_data_o,
    output logic                      fpga_data_oe_o,

    // External bus outputs (active-high; inverted at boundary in top.sv)
    output logic [CPU_ADDR_WIDTH-1:0] cpu_addr_o,
    output logic                      cpu_addr_oe_o,
    output logic [    DATA_WIDTH-1:0] cpu_data_o,
    output logic                      cpu_data_oe_o,
    output logic                      cpu_we_o,
    output logic                      cpu_we_oe_o,
    output logic                      ram_addr_a10_o,
    output logic                      ram_addr_a11_o,
    output logic                      ram_addr_a15_o,
    output logic                      ram_addr_a16_o,
    output logic                      ram_oe_o,
    output logic                      ram_we_o,
    output logic                      io_oe_o,
    output logic                      pia1_cs_o,
    output logic                      pia2_cs_o,
    output logic                      via_cs_o
);
    wire cpu_rd_en = cpu_be_i && !cpu_we_i;

    // Soft cores have no bus pins, so the FPGA drives their write data. The mux
    // selects it for the whole BE window, which gives the registered pad output
    // time to settle before the enable below opens.
    wire cpu_write_sel = cpu_soft_i && cpu_be_i && cpu_we_i;

    // Mirror a physical CPU's write-data window: high-Z until the data-valid
    // point (tMDS past rising PHI2), then held past WE's rising edge until BE
    // drops, so releasing the driver never races the SRAM latch.
    wire cpu_driving_data_bus = cpu_write_sel && timing_data_en_i;

    // Open-bus fallback: returns the last captured bus byte on unmapped CPU reads
    // unless a fabric peripheral claims the cycle.
    logic [DATA_WIDTH-1:0] open_bus_dout;
    logic                  open_bus_oe;

    open_bus open_bus (
        .sys_clock_i(sys_clock_i),
        .cpu_data_strobe_i(cpu_data_strobe_i),
        .cpu_data_i(cpu_bus_data_i),
        .unmapped_i(dec_unmapped_i),
        .cpu_be_i(cpu_be_i),
        .cpu_we_i(cpu_we_i),
        .data_o(open_bus_dout),
        .data_oe(open_bus_oe)
    );

    wire periph_any_doe   = |periph_doe_i;
    wire periph_any_io_cs = |periph_io_cs_mute_i;
    wire periph_any_io_oe = |(periph_io_oe_mute_i | periph_io_cs_mute_i);
    wire [PERIPH_COUNT-1:0] periph_rd_oe = periph_doe_i & {PERIPH_COUNT{cpu_rd_en}};

    // Many fabric/bridge controllers -> System data bus
    cpu_data_mux #(
        .COUNT(4 + PERIPH_COUNT)
    ) cpu_data_mux (
        .data_i({ open_bus_dout, wb_ram_dout_i, periph_dout_i, cpu_dout_i, wb_io_dout_i }),
        .oe_i({ open_bus_oe & !periph_any_doe, wb_ram_doe_i, periph_rd_oe, cpu_write_sel, wb_io_doe_i }),
        .data_o(fpga_data_o),
        .oe_o(fpga_data_oe_o)
    );

    assign cpu_data_oe_o = cpu_write_sel ? timing_data_en_i : fpga_data_oe_o;

    // Register the pad output; the mux select cone can miss timing. Sources
    // are stable for multiple cycles, so the delay is harmless. cpu_data_oe_o
    // stays combinational (false-pathed in the SDC).
    always_ff @(posedge sys_clock_i) begin
        cpu_data_o <= fpga_data_o;
    end

    wire external_bus_we_d = wb_io_bus_own_i ? wb_io_we_i : cpu_we_i;

    // Decoded physical I/O regions are mutually exclusive on any CPU cycle.
    // A fabric peripheral asserting periph_io_oe_mute_i mutes transceiver U8
    // (/IO_OE) while optionally leaving the addressed chip's CS enabled (e.g.
    // so physical PIA/VIA IRQ flags still clear on reads). Asserting
    // periph_io_cs_mute_i suppresses both CS and /IO_OE.
    wire dec_io_any = dec_pia1_en_i || dec_pia2_en_i || dec_via_en_i;
    (* syn_keep = "true" *) wire ext_pia1_cs_sel = dec_pia1_en_i && !periph_any_io_cs;
    (* syn_keep = "true" *) wire ext_pia2_cs_sel = dec_pia2_en_i && !periph_any_io_cs;
    (* syn_keep = "true" *) wire ext_via_cs_sel  = dec_via_en_i  && !periph_any_io_cs;
    (* syn_keep = "true" *) wire ext_io_oe_sel   = dec_io_any    && !periph_any_io_oe;

    wire io_oe_d   = (cpu_be_i && ext_io_oe_sel)   || wb_io_oe_i;
    wire pia1_cs_d = (cpu_be_i && ext_pia1_cs_sel) || wb_io_pia1_cs_i;
    wire pia2_cs_d = (cpu_be_i && ext_pia2_cs_sel) || wb_io_pia2_cs_i;
    wire via_cs_d  = (cpu_be_i && ext_via_cs_sel)  || wb_io_via_cs_i;

    wire ram_oe_d  = (cpu_rd_en && dec_ram_en_i) || wb_ram_oe_i;
    wire ram_we_d  = (cpu_wr_en_i && cpu_we_i && dec_ram_en_i && !dec_readonly_i
                      && !superpet_wp_i) || wb_ram_we_i;

    // A soft core has no bus pins, so the FPGA always drives its address bus
    // window and every WB<->RAM slot. With the physical 6502 selected, address
    // ownership follows phys_cpu_be_i, not cpu_be_i: clearing READY pauses the
    // CPU's effects but does not transfer its address-buffer ownership.
    assign cpu_addr_oe_o = cpu_soft_i || !phys_cpu_be_i;

    // SRAM A12-A14 have no dedicated FPGA pins (they are wired to the shared
    // bus). With a soft core the FPGA drives the bus anyway, so 16-bank
    // $9000-$9FFF switching needs no hardware change: splice the bank-translated
    // a12-a14 (identity outside the window) into the bus address during the CPU
    // window. I/O is unaffected (its selects come from cpu_addr_i and A0-A1).
    wire [CPU_ADDR_WIDTH-1:0] cpu_addr_d = wb_io_bus_own_i
        ? wb_io_addr_i
        : cpu_be_i
            ? { cpu_addr_i[15], dec_a14_i, dec_a13_i, dec_a12_i, cpu_addr_i[11:0] }
            : wb_ram_addr_i[15:0];

    // R/W feeds the U8 level shifter and the PIA/VIA R/W inputs with no
    // pull-up on the net (see MAGIC.kicad_sch), so it must be driven
    // whenever a soft core owns the bus and released for the physical CPU,
    // which drives its own R/W pin.
    assign cpu_we_oe_o = (cpu_soft_i && cpu_be_i) || wb_io_bus_own_i;

    wire ram_addr_a10_mask = !dec_vram_i | video_ram_mask_i[10];
    wire ram_addr_a11_mask = !dec_vram_i | video_ram_mask_i[11];

    // When the CPU is driving the bus, apply masks to RAM A10/A11 to wrap video memory.
    wire ram_addr_a10_d = cpu_be_i ? (cpu_addr_i[10] & ram_addr_a10_mask) : cpu_addr_d[10];
    wire ram_addr_a11_d = cpu_be_i ? (cpu_addr_i[11] & ram_addr_a11_mask) : cpu_addr_d[11];

    // When the CPU is driving the bus, the control register at $FFF0 controls
    // the memory mapping for the upper 64k expansion.
    wire ram_addr_a15_d = cpu_be_i ? dec_a15_i : cpu_addr_d[15];
    wire ram_addr_a16_d = cpu_be_i ? dec_a16_i : wb_ram_addr_i[16];

    assign io_oe_o        = io_oe_d;
    assign pia1_cs_o      = pia1_cs_d;
    assign pia2_cs_o      = pia2_cs_d;
    assign via_cs_o       = via_cs_d;
    assign ram_oe_o       = ram_oe_d;
    assign ram_we_o       = ram_we_d;
    assign cpu_addr_o     = cpu_addr_d;
    assign cpu_we_o       = external_bus_we_d;
    assign ram_addr_a10_o = ram_addr_a10_d;
    assign ram_addr_a11_o = ram_addr_a11_d;
    assign ram_addr_a15_o = ram_addr_a15_d;
    assign ram_addr_a16_o = ram_addr_a16_d;

    // synthesis off

    // At most one source may drive the CPU data bus at a time:
    //   ram_oe_o      - External SRAM (output enabled)
    //   io_oe_o       - External IO chips (PIA1, PIA2, VIA) when selected and CPU is reading
    //   cpu_data_oe_o - FPGA (keyboard intercept, CRTC, WB-RAM bridge, and a soft
    //                   core's own write data, which the FPGA must drive since the
    //                   core has no bus pins of its own)
    wire ram_driving_data_bus  = ram_oe_o;
    wire io_driving_data_bus   = io_oe_o && !external_bus_we_d;
    wire fpga_driving_data_bus = cpu_data_oe_o;

    // Socketed CPU drives write data externally; cpu_driving_data_bus is soft-core only.
    wire phys_cpu_driving_data_bus = !cpu_soft_i && cpu_be_i && cpu_we_i;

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
        if (cpu_soft_i && cpu_be_i && dbg_prev_be) begin
            assert (cpu_addr_i === dbg_prev_cpu_addr)
                else $fatal(1, "cpu_addr changed %h -> %h while BE asserted", dbg_prev_cpu_addr, cpu_addr_i);
            assert (cpu_we_i === dbg_prev_cpu_we)
                else $fatal(1, "cpu_we changed %b -> %b while BE asserted", dbg_prev_cpu_we, cpu_we_i);
        end

        // We assert that the FPGA's write-data output is stable while the CPU is
        // driving the bus.
        if (cpu_driving_data_bus && dbg_prev_data_oe) begin
            assert (cpu_data_o === dbg_prev_cpu_data)
                else $fatal(1, "cpu_data_o changed %h -> %h while driving write data", dbg_prev_cpu_data, cpu_data_o);
        end

        dbg_prev_be       <= cpu_be_i;
        dbg_prev_cpu_addr <= cpu_addr_i;
        dbg_prev_cpu_we   <= cpu_we_i;
        dbg_prev_data_oe  <= cpu_driving_data_bus;
        dbg_prev_cpu_data <= cpu_data_o;
    end

    always_ff @(posedge sys_clock_i or negedge sys_clock_i) begin
        assert(!cpu_be_i || !wb_ram_oe_i) else $fatal(1, "WB<->RAM bridge must not assert OE when CPU is driving bus");
        assert(!cpu_be_i || !wb_ram_we_i) else $fatal(1, "WB<->RAM bridge must not assert WE when CPU is driving bus");
        assert(!io_oe_o  ||  cpu_be_i || wb_io_bus_own_i) else $fatal(1, "IO must not be active unless CPU or I/O controller is driving bus");
        assert(!io_oe_o  || !ram_we_o)    else $fatal(1, "IO and RAM_WE must not be active at same time");

        assert(!ram_we_o || wb_ram_doe_i
               || ((cpu_driving_data_bus || phys_cpu_driving_data_bus) && cpu_wr_en_i))
            else $fatal(1, "RAM_WE asserted but valid data not driven to bus");

        assert(!wb_io_bus_own_i || !cpu_be_i)
            else $fatal(1, "I/O bridge owns the bus while a CPU is enabled");
        assert(!periph_any_doe || !cpu_rd_en || !dec_io_any || periph_any_io_oe)
            else $fatal(1, "Fabric peripheral drove cpu_data during physical I/O read without muting /IO_OE");
        assert($onehot0(dbg_io_selects))
            else $fatal(1, "Multiple physical I/O devices selected");
        assert($onehot0(dbg_data_bus_drivers)) else $fatal(1, "Multiple drivers on CPU data bus: {physical CPU, ram, io, fpga}=%b", dbg_data_bus_drivers);
        assert($onehot0(dbg_ram_oe_we)) else $fatal(1, "RAM must be reading or writing, not both: {ram_oe, ram_we}=%b", dbg_ram_oe_we);
    end
    // synthesis on
endmodule
