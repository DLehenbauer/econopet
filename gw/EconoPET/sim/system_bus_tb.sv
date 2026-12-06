// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`include "./sim/tb.svh"

import common_pkg::*;

// Unit tests for system_bus: bus-controller arbitration (wb_io vs CPU vs
// wb_ram), SRAM address translation/masking/write-protect, fabric peripheral
// read muxing, open_bus masking, and external PIA/VIA claim/mute contracts.
module system_bus_tb;
    localparam int unsigned PERIPH_COUNT = 5;

    bit sys_clock;
    clock_gen #(SYS_CLOCK_MHZ) sys_clock_gen (.clock_o(sys_clock));
    initial sys_clock_gen.start;

    logic                      cpu_soft          = 1'b0;
    bus_owner_t                bus_owner         = OWNER_WB_RAM;
    logic                      cpu_be          = 1'b0;
    logic                      cpu_data_strobe = 1'b0;
    logic                      cpu_wr_en       = 1'b0;
    logic [CPU_ADDR_WIDTH-1:0] cpu_addr        = '0;
    logic                      cpu_we          = 1'b0;
    logic [    DATA_WIDTH-1:0] cpu_dout        = '0;
    logic [    DATA_WIDTH-1:0] cpu_bus_data    = '0;
    logic                      timing_data_en  = 1'b0;
    logic                      timing_io_en    = 1'b1;

    logic                      dec_ram_en      = 1'b0;
    logic                      dec_pia1_en     = 1'b0;
    logic                      dec_pia2_en     = 1'b0;
    logic                      dec_via_en      = 1'b0;
    logic                      dec_unmapped    = 1'b0;
    logic                      dec_vram        = 1'b0;
    logic                      dec_readonly    = 1'b0;
    logic                      dec_a12         = 1'b0;
    logic                      dec_a13         = 1'b0;
    logic                      dec_a14         = 1'b0;
    logic                      dec_a15         = 1'b0;
    logic                      dec_a16         = 1'b0;
    logic                      superpet_wp     = 1'b0;
    logic [11:10]              video_ram_mask  = 2'b11;

    logic [RAM_ADDR_WIDTH-1:0] wb_ram_addr     = '0;
    logic                      wb_ram_oe       = 1'b0;
    logic                      wb_ram_we       = 1'b0;
    logic [    DATA_WIDTH-1:0] wb_ram_dout     = '0;
    logic                      wb_ram_doe      = 1'b0;

    logic                      wb_io_bus_own   = 1'b0;
    logic [CPU_ADDR_WIDTH-1:0] wb_io_addr      = '0;
    logic [    DATA_WIDTH-1:0] wb_io_dout      = '0;
    logic                      wb_io_doe       = 1'b0;
    logic                      wb_io_we        = 1'b0;
    logic                      wb_io_oe        = 1'b0;
    logic                      wb_io_pia1_cs   = 1'b0;
    logic                      wb_io_pia2_cs   = 1'b0;
    logic                      wb_io_via_cs    = 1'b0;

    logic [PERIPH_COUNT-1:0][DATA_WIDTH-1:0] periph_dout       = '0;
    logic [PERIPH_COUNT-1:0]                 periph_doe        = '0;
    logic [PERIPH_COUNT-1:0]                 periph_io_oe_mute = '0;
    logic [PERIPH_COUNT-1:0]                 periph_io_cs_mute = '0;

    logic [    DATA_WIDTH-1:0] fpga_data;
    logic                      fpga_data_oe;

    logic [CPU_ADDR_WIDTH-1:0] cpu_addr_o;
    logic                      cpu_addr_oe_o;
    logic [    DATA_WIDTH-1:0] cpu_data_o;
    logic                      cpu_data_oe_o;
    logic                      cpu_we_o;
    logic                      cpu_we_oe_o;
    logic                      ram_addr_a10_o;
    logic                      ram_addr_a11_o;
    logic                      ram_addr_a15_o;
    logic                      ram_addr_a16_o;
    logic                      ram_oe_o;
    logic                      ram_we_o;
    logic                      io_oe_o;
    logic                      pia1_cs_o;
    logic                      pia2_cs_o;
    logic                      via_cs_o;

    system_bus #(
        .PERIPH_COUNT(PERIPH_COUNT)
    ) dut (
        .sys_clock_i(sys_clock),

        .bus_owner_pre_i(bus_owner),
        .timing_data_en_pre_i(timing_data_en),
        .timing_io_en_pre_i(timing_io_en),

        .cpu_soft_i(cpu_soft),
        .cpu_be_i(cpu_be),
        .cpu_data_strobe_i(cpu_data_strobe),
        .cpu_wr_en_pre_i(cpu_wr_en),
        .cpu_addr_i(cpu_addr),
        .cpu_we_i(cpu_we),
        .cpu_dout_i(cpu_dout),
        .cpu_bus_data_i(cpu_bus_data),

        .dec_ram_en_i(dec_ram_en),
        .dec_pia1_en_i(dec_pia1_en),
        .dec_pia2_en_i(dec_pia2_en),
        .dec_via_en_i(dec_via_en),
        .dec_unmapped_i(dec_unmapped),
        .dec_vram_i(dec_vram),
        .dec_readonly_i(dec_readonly),
        .dec_a12_i(dec_a12),
        .dec_a13_i(dec_a13),
        .dec_a14_i(dec_a14),
        .dec_a15_i(dec_a15),
        .dec_a16_i(dec_a16),
        .superpet_wp_i(superpet_wp),
        .video_ram_mask_i(video_ram_mask),

        .wb_ram_addr_i(wb_ram_addr),
        .wb_ram_oe_i(wb_ram_oe),
        .wb_ram_we_i(wb_ram_we),
        .wb_ram_dout_i(wb_ram_dout),
        .wb_ram_doe_i(wb_ram_doe),

        .wb_io_bus_own_i(wb_io_bus_own),
        .wb_io_addr_i(wb_io_addr),
        .wb_io_dout_i(wb_io_dout),
        .wb_io_doe_i(wb_io_doe),
        .wb_io_we_i(wb_io_we),
        .wb_io_oe_i(wb_io_oe),
        .wb_io_pia1_cs_i(wb_io_pia1_cs),
        .wb_io_pia2_cs_i(wb_io_pia2_cs),
        .wb_io_via_cs_i(wb_io_via_cs),

        .periph_dout_i(periph_dout),
        .periph_doe_i(periph_doe),
        .periph_io_oe_mute_i(periph_io_oe_mute),
        .periph_io_cs_mute_i(periph_io_cs_mute),

        .fpga_data_o(fpga_data),
        .fpga_data_oe_o(fpga_data_oe),

        .cpu_addr_o(cpu_addr_o),
        .cpu_addr_oe_o(cpu_addr_oe_o),
        .cpu_data_o(cpu_data_o),
        .cpu_data_oe_o(cpu_data_oe_o),
        .cpu_we_o(cpu_we_o),
        .cpu_we_oe_o(cpu_we_oe_o),
        .ram_addr_a10_o(ram_addr_a10_o),
        .ram_addr_a11_o(ram_addr_a11_o),
        .ram_addr_a15_o(ram_addr_a15_o),
        .ram_addr_a16_o(ram_addr_a16_o),
        .ram_oe_o(ram_oe_o),
        .ram_we_o(ram_we_o),
        .io_oe_o(io_oe_o),
        .pia1_cs_o(pia1_cs_o),
        .pia2_cs_o(pia2_cs_o),
        .via_cs_o(via_cs_o)
    );

    // Clear all stimulus inputs to idle between test cases.
    task automatic clear_inputs;
        cpu_soft          = 1'b0;
        bus_owner         = OWNER_WB_RAM;
        cpu_be          = 1'b0;
        cpu_data_strobe = 1'b0;
        cpu_wr_en       = 1'b0;
        cpu_addr        = '0;
        cpu_we          = 1'b0;
        cpu_dout        = '0;
        cpu_bus_data    = '0;
        timing_data_en  = 1'b0;
        timing_io_en    = 1'b1;

        dec_ram_en      = 1'b0;
        dec_pia1_en     = 1'b0;
        dec_pia2_en     = 1'b0;
        dec_via_en      = 1'b0;
        dec_unmapped    = 1'b0;
        dec_vram        = 1'b0;
        dec_readonly    = 1'b0;
        dec_a12         = 1'b0;
        dec_a13         = 1'b0;
        dec_a14         = 1'b0;
        dec_a15         = 1'b0;
        dec_a16         = 1'b0;
        superpet_wp     = 1'b0;
        video_ram_mask  = 2'b11;

        wb_ram_addr     = '0;
        wb_ram_oe       = 1'b0;
        wb_ram_we       = 1'b0;
        wb_ram_dout     = '0;
        wb_ram_doe      = 1'b0;
        wb_io_bus_own   = 1'b0;
        wb_io_addr      = '0;
        wb_io_dout      = '0;
        wb_io_doe       = 1'b0;
        wb_io_we        = 1'b0;
        wb_io_oe        = 1'b0;
        wb_io_pia1_cs   = 1'b0;
        wb_io_pia2_cs   = 1'b0;
        wb_io_via_cs    = 1'b0;

        periph_dout       = '0;
        periph_doe        = '0;
        periph_io_oe_mute = '0;
        periph_io_cs_mute = '0;
        tick;
    endtask

    task automatic tick;
        @(posedge sys_clock);
        #1;
    endtask

    // Soft-CPU mode drives R/W at OWNER_CPU start ahead of timing_io_en.
    task automatic soft_cpu_rw_drive_test;
        clear_inputs;
        cpu_soft     = 1'b1;
        bus_owner    = OWNER_CPU;
        cpu_be       = 1'b1;
        cpu_we       = 1'b0;
        timing_io_en = 1'b0;
        dec_via_en   = 1'b1;
        tick;
        `assert_equal(cpu_we_oe_o, 1'b1)
        `assert_equal(cpu_we_o, 1'b0)
        `assert_equal(io_oe_o, 1'b0)

        timing_io_en = 1'b1;
        tick;
        `assert_equal(io_oe_o, 1'b1)
        `assert_equal(cpu_we_oe_o, 1'b1)
        `assert_equal(cpu_we_o, 1'b0)
    endtask

    // The bridge establishes R/W on OWNER_WB_IO before timing_io_en asserts,
    // and retains R/W for one cycle after io_oe_o drops.
    task automatic bridge_direction_turnaround_test(input bit write_access);
        clear_inputs;
        bus_owner = OWNER_WB_IO;
        timing_io_en = 1'b0;
        wb_io_bus_own = 1'b1;
        wb_io_we = write_access;
        wb_io_oe = 1'b1;
        wb_io_via_cs = 1'b1;
        wb_io_doe = write_access;
        tick;
        `assert_equal(cpu_we_oe_o, 1'b1)
        `assert_equal(cpu_we_o, write_access)
        `assert_equal(io_oe_o, 1'b0)

        timing_io_en = 1'b1;
        tick;
        `assert_equal(io_oe_o, 1'b1)
        `assert_equal(cpu_we_oe_o, 1'b1)
        `assert_equal(cpu_we_o, write_access)

        bus_owner = OWNER_WB_RAM;
        wb_io_bus_own = 1'b0;
        wb_io_oe = 1'b0;
        wb_io_via_cs = 1'b0;
        wb_io_doe = 1'b0;
        tick;
        `assert_equal(io_oe_o, 1'b0)
        `assert_equal(cpu_we_oe_o, 1'b1)
        `assert_equal(cpu_we_o, write_access)

        tick;
        `assert_equal(cpu_we_oe_o, 1'b0)
    endtask

    // Interception may change after the I/O transceiver starts a read; both handoffs need a gap.
    task automatic intercepted_read_turnaround_test;
        clear_inputs;
        cpu_soft  = 1'b1;
        bus_owner = OWNER_CPU;
        cpu_be = 1'b1;
        dec_via_en = 1'b1;
        tick;
        `assert_equal(io_oe_o, 1'b1)
        `assert_equal(cpu_data_oe_o, 1'b0)

        periph_doe[0] = 1'b1;
        periph_dout[0] = 8'h5a;
        periph_io_oe_mute[0] = 1'b1;
        tick;
        `assert_equal(io_oe_o, 1'b0)
        `assert_equal(cpu_data_oe_o, 1'b0)
        tick;
        `assert_equal(cpu_data_oe_o, 1'b1)

        periph_doe[0] = 1'b0;
        periph_io_oe_mute[0] = 1'b0;
        tick;
        `assert_equal(cpu_data_oe_o, 1'b0)
        `assert_equal(io_oe_o, 1'b0)
        tick;
        `assert_equal(io_oe_o, 1'b1)
    endtask

    task static run;
        soft_cpu_rw_drive_test;
        bridge_direction_turnaround_test(1'b0);
        bridge_direction_turnaround_test(1'b1);
        intercepted_read_turnaround_test;

        // Dropping timing_io_en while cpu_be remains high deasserts registered
        // /IO_OE, chip selects, and /RAM_OE ahead of BE falling.
        clear_inputs;
        bus_owner  = OWNER_CPU;
        cpu_be     = 1'b1;
        dec_via_en = 1'b1;
        tick;
        `assert_equal(io_oe_o, 1'b1);
        `assert_equal(via_cs_o, 1'b1);

        timing_io_en = 1'b0;
        tick;
        `assert_equal(io_oe_o, 1'b0);
        `assert_equal(via_cs_o, 1'b0);

        // Idle Wishbone-RAM read drives wb_ram_addr and ram_oe_o.
        clear_inputs;
        wb_ram_addr = 17'h1ABCD; // bit 11=1, bit 10=0, bit 15=1, bit 16=1
        wb_ram_oe   = 1'b1;
        tick;
        `assert_equal(cpu_addr_o, 16'hABCD);
        `assert_equal(cpu_addr_oe_o, 1'b1);
        `assert_equal(ram_addr_a10_o, 1'b0);
        `assert_equal(ram_addr_a11_o, 1'b1);
        `assert_equal(ram_addr_a15_o, 1'b1);
        `assert_equal(ram_addr_a16_o, 1'b1);
        `assert_equal(ram_oe_o, 1'b1);
        `assert_equal(ram_we_o, 1'b0);
        `assert_equal(io_oe_o, 1'b0);

        // Wishbone-RAM write registers wb_ram_dout onto cpu_data_o.
        clear_inputs;
        wb_ram_addr = 17'h01234;
        wb_ram_we   = 1'b1;
        wb_ram_doe  = 1'b1;
        wb_ram_dout = 8'hA5;
        tick;
        `assert_equal(ram_we_o, 1'b1);
        `assert_equal(cpu_data_oe_o, 1'b1);
        `assert_equal(fpga_data, 8'hA5);
        `assert_equal(cpu_data_o, 8'hA5);

        // Soft CPU VRAM read ($8000-$8FFF) masks A10/A11 via video_ram_mask.
        clear_inputs;
        cpu_soft       = 1'b1;
        bus_owner      = OWNER_CPU;
        cpu_be         = 1'b1;
        cpu_addr       = 16'h8C34; // A11=1, A10=1
        dec_ram_en     = 1'b1;
        dec_vram       = 1'b1;
        video_ram_mask = 2'b01;    // mask A11, keep A10
        dec_a12        = 1'b0;
        dec_a13        = 1'b0;
        dec_a14        = 1'b0;
        dec_a15        = 1'b1;
        dec_a16        = 1'b0;
        tick;
        `assert_equal(cpu_addr_o, 16'h8C34);
        `assert_equal(cpu_addr_oe_o, 1'b1);
        `assert_equal(cpu_we_oe_o, 1'b1);
        `assert_equal(ram_addr_a10_o, 1'b1);
        `assert_equal(ram_addr_a11_o, 1'b0);
        `assert_equal(ram_addr_a15_o, 1'b1);
        `assert_equal(ram_addr_a16_o, 1'b0);
        `assert_equal(ram_oe_o, 1'b1);

        // Soft CPU SuperPET banked RAM read ($9000-$9FFF) splices dec_a12..a16
        // and leaves A10/A11 unmasked.
        clear_inputs;
        cpu_soft       = 1'b1;
        bus_owner      = OWNER_CPU;
        cpu_be         = 1'b1;
        cpu_addr       = 16'h9C34; // A11=1, A10=1
        dec_ram_en     = 1'b1;
        video_ram_mask = 2'b00;    // ignored when dec_vram=0
        dec_a12        = 1'b0;
        dec_a13        = 1'b1;
        dec_a14        = 1'b1;
        dec_a15        = 1'b0;
        dec_a16        = 1'b1;
        tick;
        `assert_equal(cpu_addr_o, 16'hEC34);
        `assert_equal(ram_addr_a10_o, 1'b1);
        `assert_equal(ram_addr_a11_o, 1'b1);
        `assert_equal(ram_addr_a15_o, 1'b0);
        `assert_equal(ram_addr_a16_o, 1'b1);
        `assert_equal(ram_oe_o, 1'b1);

        // Soft CPU RAM write honors timing_data_en, dec_readonly, and superpet_wp.
        // Mirror hardware: assert BE/WE/dout first so cpu_data_o registers
        // before timing_data_en and cpu_wr_en open the write window.
        clear_inputs;
        cpu_soft       = 1'b1;
        bus_owner      = OWNER_CPU;
        cpu_be         = 1'b1;
        cpu_we         = 1'b1;
        cpu_addr       = 16'h9010;
        cpu_dout       = 8'h5A;
        dec_ram_en     = 1'b1;
        tick;
        `assert_equal(cpu_data_o, 8'h5A);
        `assert_equal(cpu_data_oe_o, 1'b0);
        `assert_equal(ram_we_o, 1'b0);

        timing_data_en = 1'b1;
        cpu_wr_en      = 1'b1;
        tick;
        `assert_equal(ram_we_o, 1'b1);
        `assert_equal(cpu_data_oe_o, 1'b1);
        `assert_equal(cpu_data_o, 8'h5A);

        dec_readonly = 1'b1;
        tick;
        `assert_equal(ram_we_o, 1'b0);

        dec_readonly = 1'b0;
        superpet_wp  = 1'b1;
        tick;
        `assert_equal(ram_we_o, 1'b0);

        // Physical CPU paused by READY keeps address bus ownership (cpu_addr_oe_o=0).
        clear_inputs;
        bus_owner = OWNER_CPU;
        tick;
        `assert_equal(cpu_addr_oe_o, 1'b0);
        `assert_equal(cpu_we_oe_o, 1'b0);
        `assert_equal(ram_oe_o, 1'b0);
        `assert_equal(io_oe_o, 1'b0);

        // Open-bus fallback returns last captured bus byte on unmapped reads,
        // and is masked when an $EFxx fabric peripheral (e.g. ACIA/dongle) claims
        // the read without asserting any physical I/O mute signals.
        clear_inputs;
        bus_owner       = OWNER_CPU;
        cpu_bus_data    = 8'hEE;
        cpu_data_strobe = 1'b1;
        tick;
        cpu_data_strobe = 1'b0;
        cpu_be          = 1'b1;
        dec_unmapped    = 1'b1;
        tick;
        `assert_equal(fpga_data_oe, 1'b1);
        `assert_equal(fpga_data, 8'hEE);

        periph_doe[1]  = 1'b1;
        periph_dout[1] = 8'h42;
        tick;
        `assert_equal(fpga_data_oe, 1'b1);
        `assert_equal(fpga_data, 8'h42);
        `assert_equal(cpu_data_o, 8'h42);
        `assert_equal(io_oe_o, 1'b0);
        `assert_equal(pia1_cs_o, 1'b0);

        // Partial-claim peripheral (e.g. IEEE or userport gamepad) mutes /IO_OE
        // while keeping the addressed physical chip's CS enabled.
        clear_inputs;
        bus_owner            = OWNER_CPU;
        cpu_be               = 1'b1;
        dec_via_en           = 1'b1;
        periph_doe[2]        = 1'b1;
        periph_dout[2]       = 8'h77;
        periph_io_oe_mute[2] = 1'b1;
        tick;
        `assert_equal(fpga_data, 8'h77);
        `assert_equal(io_oe_o, 1'b0);
        `assert_equal(via_cs_o, 1'b1);

        // Full-claim peripheral (e.g. keyboard): periph_io_cs_mute alone
        // suppresses both CS and /IO_OE without needing periph_io_oe_mute.
        clear_inputs;
        bus_owner            = OWNER_CPU;
        cpu_be               = 1'b1;
        dec_pia1_en          = 1'b1;
        periph_doe[3]        = 1'b1;
        periph_dout[3]       = 8'h33;
        periph_io_cs_mute[3] = 1'b1;
        tick;
        `assert_equal(fpga_data, 8'h33);
        `assert_equal(io_oe_o, 1'b0);
        `assert_equal(pia1_cs_o, 1'b0);

        // Wishbone-I/O bridge drives external address, WE, data, and CS.
        clear_inputs;
        bus_owner     = OWNER_WB_IO;
        timing_io_en  = 1'b0;
        wb_io_bus_own = 1'b1;
        wb_io_addr    = 16'hE812;
        wb_io_we      = 1'b1;
        wb_io_oe      = 1'b1;
        wb_io_pia1_cs = 1'b1;
        wb_io_doe     = 1'b1;
        wb_io_dout    = 8'h99;
        tick;
        timing_io_en  = 1'b1;
        tick;
        `assert_equal(cpu_addr_o, 16'hE812);
        `assert_equal(cpu_we_o, 1'b1);
        `assert_equal(cpu_we_oe_o, 1'b1);
        `assert_equal(io_oe_o, 1'b1);
        `assert_equal(pia1_cs_o, 1'b1);
        `assert_equal(cpu_data_o, 8'h99);

        clear_inputs;
        tick;
    endtask

    `TB_INIT
endmodule
