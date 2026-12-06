// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`timescale 1ns / 1ps

`include "./sim/tb.svh"

import common_pkg::*;

module ram_tb;
    logic clock;
    clock_gen #(SYS_CLOCK_MHZ) clock_gen (.clock_o(clock));
    initial clock_gen.start;

    logic [ WB_ADDR_WIDTH-1:0] addr;
    logic [    DATA_WIDTH-1:0] poci;
    logic [    DATA_WIDTH-1:0] pico;
    logic                      we;
    logic                      cycle;
    logic                      strobe;
    logic                      stall;
    logic                      ack;

    logic                      ram_oe_o;
    logic                      ram_we_o;
    logic [RAM_ADDR_WIDTH-1:0] ram_addr_o;
    logic [    DATA_WIDTH-1:0] ram_data_i;
    logic [    DATA_WIDTH-1:0] ram_data_o;
    logic                      ram_data_oe;

    // Model system_bus.sv's 1-cycle external output register stage.
    logic                      sram_oe_q = 1'b0;
    logic                      sram_we_q = 1'b0;
    logic [RAM_ADDR_WIDTH-1:0] sram_addr_q;
    logic [    DATA_WIDTH-1:0] sram_wdata_q;
    logic                      sram_doe_q = 1'b0;
    always_ff @(posedge clock) begin
        sram_oe_q    <= ram_oe_o;
        sram_we_q    <= ram_we_o;
        sram_addr_q  <= ram_addr_o;
        sram_wdata_q <= ram_data_o;
        sram_doe_q   <= ram_data_oe;
    end

    logic [    DATA_WIDTH-1:0] sram_data_o;
    logic                      sram_data_oe;
    logic [    DATA_WIDTH-1:0] ram_data_bus;
    wire [1:0] data_drivers = {sram_data_oe, sram_doe_q};

    always_comb begin
        case (data_drivers)
            2'b01:   ram_data_bus = sram_wdata_q;
            2'b10:   ram_data_bus = sram_data_o;
            default: ram_data_bus = {DATA_WIDTH{1'bx}};  // Undriven or contended
        endcase
    end
    assign ram_data_i   = ram_data_bus;

    always_ff @(posedge clock) begin
        assert($onehot0(data_drivers))
            else $fatal(1, "[%0t] Multiple RAM data bus drivers: {sram, fpga}=%b", $time, data_drivers);
    end

    ram ram (
        .wb_clock_i(clock),
        .wbp_addr_i(common_pkg::wb_ram_addr(addr)),
        .wbp_data_i(pico),
        .wbp_data_o(poci),
        .wbp_we_i(we),
        .wbp_cycle_i(cycle),
        .wbp_strobe_i(strobe),
        .wbp_stall_o(stall),
        .wbp_ack_o(ack),
        .wbp_sel_i(1'b1),
        .ram_oe_o(ram_oe_o),
        .ram_we_o(ram_we_o),
        .ram_addr_o(ram_addr_o),
        .ram_data_i(ram_data_i),
        .ram_data_o(ram_data_o),
        .ram_data_oe(ram_data_oe)
    );

    mock_sram mock_sram (
        .addr_i(sram_addr_q),
        .data_i(ram_data_bus),
        .data_o(sram_data_o),
        .data_oe_o(sram_data_oe),
        .ce_ni(1'b0),
        .oe_ni(!sram_oe_q),
        .we_ni(!sram_we_q)
    );

    wb_driver wb (
        .wb_clock_i(clock),
        .wb_addr_o(addr),
        .wb_data_i(poci),
        .wb_data_o(pico),
        .wb_we_o(we),
        .wb_cycle_o(cycle),
        .wb_strobe_o(strobe),
        .wb_ack_i(ack),
        .wb_stall_i(stall)
    );

    localparam logic [RAM_ADDR_WIDTH-1:0] TIMING_TEST_ADDR = 17'h12345;
    localparam logic [RAM_ADDR_WIDTH-1:0] TIMING_OTHER_ADDR = 17'h12346;
    localparam logic [DATA_WIDTH-1:0] TIMING_READ_DATA = 8'h96;
    localparam logic [DATA_WIDTH-1:0] TIMING_WRITE_DATA = 8'h5a;
    localparam int WB_SLOT_CYCLES = ARBITER_SLOT_CYCLES;
    // Exercise a slower round trip than SRAM_tAA alone, without claiming a
    // fitted-path bound. Four cycles are insufficient, five are sufficient.
    localparam int TIMING_READ_DELAY_NS = 70;

    logic [WB_ADDR_WIDTH-1:0] timing_addr = '0;
    logic [DATA_WIDTH-1:0] timing_wdata = '0;
    logic [DATA_WIDTH-1:0] timing_rdata;
    logic timing_we = 1'b0;
    logic timing_cycle = 1'b0;
    logic timing_strobe = 1'b0;
    logic timing_stall;
    logic timing_ack;
    logic [RAM_ADDR_WIDTH-1:0] timing_ram_addr;
    logic [DATA_WIDTH-1:0] timing_ram_wdata;
    logic timing_ram_oe;
    logic timing_ram_we;
    logic timing_ram_doe;
    logic [RAM_ADDR_WIDTH-1:0] pin_addr;
    logic [DATA_WIDTH-1:0] pin_wdata;
    logic pin_oe = 1'b0;
    logic pin_we = 1'b0;
    logic pin_doe = 1'b0;
    wire [DATA_WIDTH-1:0] delayed_read_data;
    wire [DATA_WIDTH-1:0] pin_rdata = pin_oe ? delayed_read_data : 'x;

    // Model system_bus.sv's pad-facing output register stage.
    always_ff @(posedge clock) begin
        pin_addr  <= timing_ram_addr;
        pin_wdata <= timing_ram_wdata;
        pin_oe    <= timing_ram_oe;
        pin_we    <= timing_ram_we;
        pin_doe   <= timing_ram_doe;
    end

    assign #(TIMING_READ_DELAY_NS) delayed_read_data =
        pin_addr == TIMING_TEST_ADDR ? TIMING_READ_DATA : ~TIMING_READ_DATA;

    ram registered_ram (
        .wb_clock_i(clock),
        .wbp_addr_i(timing_addr),
        .wbp_data_i(timing_wdata),
        .wbp_data_o(timing_rdata),
        .wbp_we_i(timing_we),
        .wbp_cycle_i(timing_cycle),
        .wbp_strobe_i(timing_strobe),
        .wbp_stall_o(timing_stall),
        .wbp_ack_o(timing_ack),
        .wbp_sel_i(1'b1),
        .ram_oe_o(timing_ram_oe),
        .ram_we_o(timing_ram_we),
        .ram_addr_o(timing_ram_addr),
        .ram_data_i(pin_rdata),
        .ram_data_o(timing_ram_wdata),
        .ram_data_oe(timing_ram_doe)
    );

    // The final SPI slot must capture slow read data and release SRAM before
    // the physical CPU can begin driving at the following slot boundary.
    task automatic registered_read_timing_test(
        input logic [RAM_ADDR_WIDTH-1:0] read_addr,
        input logic [DATA_WIDTH-1:0] expected_data
    );
        bit oe_seen;
        bit release_seen;
        bit ack_seen;
        realtime release_time;

        @(negedge clock);
        assert (!timing_stall) else $fatal(1, "Registered RAM was not ready");
        timing_addr = common_pkg::wb_ram_addr(read_addr);
        timing_we = 1'b0;
        timing_cycle = 1'b1;
        timing_strobe = 1'b1;

        @(posedge clock);
        #0.001;
        timing_strobe = 1'b0;
        oe_seen = pin_oe;
        release_seen = 1'b0;
        ack_seen = 1'b0;
        for (int i = 0; i < WB_SLOT_CYCLES - 1; i++) begin
            @(posedge clock);
            #0.001;
            if (pin_oe) oe_seen = 1'b1;
            if (oe_seen && !pin_oe && !release_seen) begin
                release_seen = 1'b1;
                release_time = $realtime;
            end
            if (timing_ack) begin
                ack_seen = 1'b1;
                `assert_exact_equal(timing_rdata, expected_data)
            end
        end
        assert (ack_seen && release_seen)
            else $fatal(1, "Registered RAM read did not complete before the CPU slot");
        assert ($realtime - release_time >= SRAM_tOHZ)
            else $fatal(1, "Registered RAM /OE released %.3fns before CPU BE (needs %0dns before pad skew)",
                $realtime - release_time, SRAM_tOHZ);
        timing_cycle = 1'b0;
    endtask

    // A Wishbone write must keep its data driven after WE rises and release it
    // before the following CPU slot.
    task automatic registered_write_timing_test;
        bit we_seen;
        bit data_seen;
        bit write_end_seen;
        bit data_release_seen;
        bit ack_seen;
        realtime write_start_time;
        realtime data_start_time;
        realtime write_end_time;
        realtime data_release_time;

        @(negedge clock);
        assert (!timing_stall) else $fatal(1, "Registered RAM was not ready");
        timing_addr = common_pkg::wb_ram_addr(TIMING_TEST_ADDR);
        timing_wdata = TIMING_WRITE_DATA;
        timing_we = 1'b1;
        timing_cycle = 1'b1;
        timing_strobe = 1'b1;

        @(posedge clock);
        #0.001;
        timing_strobe = 1'b0;
        assert (!pin_we) else $fatal(1, "Registered RAM WE asserted on request acceptance");
        we_seen = 1'b0;
        data_seen = pin_doe;
        if (data_seen) data_start_time = $realtime;
        write_end_seen = 1'b0;
        data_release_seen = 1'b0;
        ack_seen = 1'b0;
        for (int i = 0; i < WB_SLOT_CYCLES - 1; i++) begin
            @(posedge clock);
            #0.001;
            if (pin_doe && !data_seen) begin
                data_seen = 1'b1;
                data_start_time = $realtime;
            end
            if (pin_we && !we_seen) begin
                we_seen = 1'b1;
                write_start_time = $realtime;
                assert (data_seen && pin_addr == TIMING_TEST_ADDR && pin_wdata == TIMING_WRITE_DATA
                        && write_start_time - data_start_time >= NS_PER_CYCLE)
                    else $fatal(1, "Registered RAM WE asserted before address and data setup");
            end
            if (we_seen && !pin_we && !write_end_seen) begin
                write_end_seen = 1'b1;
                write_end_time = $realtime;
                assert (write_end_time - write_start_time >= SRAM_tWP)
                    else $fatal(1, "Registered RAM write pulse is too short");
                assert (pin_doe && pin_wdata == TIMING_WRITE_DATA)
                    else $fatal(1, "Registered RAM write data released with WE");
            end
            if (write_end_seen && !pin_doe && !data_release_seen) begin
                data_release_seen = 1'b1;
                data_release_time = $realtime;
            end
            if (timing_ack) ack_seen = 1'b1;
        end
        assert (ack_seen && write_end_seen && data_release_seen)
            else $fatal(1, "Registered RAM write did not finish before the CPU slot");
        assert (data_release_time - write_end_time >= NS_PER_CYCLE)
            else $fatal(1, "Registered RAM write data hold is shorter than one cycle");
        assert ($realtime - data_release_time >= NS_PER_CYCLE)
            else $fatal(1, "Registered RAM write data released too close to CPU BE");
        timing_cycle = 1'b0;
    endtask

    // A pipelined request held during recovery must not reach the pins until
    // the preceding write has released its data driver.
    task automatic registered_queued_request_test;
        bit write_ack_seen;
        bit read_ack_seen;

        @(negedge clock);
        assert (!timing_stall) else $fatal(1, "Registered RAM was not ready");
        timing_addr = common_pkg::wb_ram_addr(TIMING_TEST_ADDR);
        timing_wdata = TIMING_WRITE_DATA;
        timing_we = 1'b1;
        timing_cycle = 1'b1;
        timing_strobe = 1'b1;

        @(posedge clock);
        #0.001;
        timing_strobe = 1'b0;
        @(negedge clock);
        timing_addr = common_pkg::wb_ram_addr(TIMING_OTHER_ADDR);
        timing_we = 1'b0;
        timing_strobe = 1'b1;
        write_ack_seen = 1'b0;

        for (int i = 0; i < WB_SLOT_CYCLES - 2; i++) begin
            @(posedge clock);
            #0.001;
            assert (timing_stall && pin_addr == TIMING_TEST_ADDR && !pin_oe)
                else $fatal(1, "Queued RAM read reached the pins during write recovery");
            if (timing_ack) write_ack_seen = 1'b1;
        end
        @(posedge clock);
        #0.001;
        assert (!timing_stall && !pin_doe && pin_addr == TIMING_TEST_ADDR)
            else $fatal(1, "Registered RAM did not finish write recovery");

        @(posedge clock);
        #0.001;
        timing_strobe = 1'b0;
        assert (pin_addr == TIMING_OTHER_ADDR && pin_oe && !pin_doe)
            else $fatal(1, "Queued RAM read did not launch after recovery");
        read_ack_seen = 1'b0;
        for (int i = 0; i < WB_SLOT_CYCLES - 1; i++) begin
            @(posedge clock);
            #0.001;
            if (timing_ack) begin
                read_ack_seen = 1'b1;
                `assert_exact_equal(timing_rdata, ~TIMING_READ_DATA)
            end
        end
        assert (write_ack_seen && read_ack_seen)
            else $fatal(1, "Queued RAM requests did not both complete");
        timing_cycle = 1'b0;
    endtask

    task test_rd(input logic [WB_ADDR_WIDTH-1:0] addr, input logic [DATA_WIDTH-1:0] data);
        logic [DATA_WIDTH-1:0] data_rd;

        wb.read(common_pkg::wb_ram_addr(addr), data_rd);
        `assert_equal(data_rd, data);
    endtask

    task test_wr(input logic [WB_ADDR_WIDTH-1:0] addr, input logic [DATA_WIDTH-1:0] data);
        logic [DATA_WIDTH-1:0] data_rd;

        wb.write(common_pkg::wb_ram_addr(addr), data);
    endtask

    task test_rw(input logic [WB_ADDR_WIDTH-1:0] addr, input logic [DATA_WIDTH-1:0] data);
        test_wr(addr, data);
        test_rd(addr, data);
    endtask

    task run;
        wb.reset;
        registered_read_timing_test(TIMING_TEST_ADDR, TIMING_READ_DATA);
        registered_write_timing_test;
        registered_read_timing_test(TIMING_OTHER_ADDR, ~TIMING_READ_DATA);
        registered_queued_request_test;
        wb.reset;
        test_wr(17'h00000, 8'h55);
        test_wr(17'h1fffe, 8'h33);
        test_wr(17'h1ffff, 8'hcc);

        test_rd(17'h00000, 8'h55);
        test_rd(17'h1fffe, 8'h33);
        test_rd(17'h1ffff, 8'hcc);

        // If PARANOID is defined, exhaustively test all RAM addresses:
`ifdef PARANOID
        for (int i = 0; i < 2**RAM_ADDR_WIDTH; i++) begin
            test_rw(i, i[7:0]);
        end
        for (int i = 0; i < 2**RAM_ADDR_WIDTH; i++) begin
            test_rd(i, i[7:0]);
        end
`endif

    endtask

    `TB_INIT
endmodule
