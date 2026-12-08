// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`include "./sim/tb.svh"

import common_pkg::*;

module video_crtc_timing_tb;
    localparam time US = 1us;

    typedef struct packed {
        logic [15:0] h_sync_width_us;
        logic [15:0] h_sync_period_us;
        logic [15:0] h_sync_to_de_us;
        logic [15:0] de_width_us;
        logic [15:0] v_sync_width_us;
        logic [15:0] v_sync_period_us;
        logic [15:0] v_sync_to_h_sync_us;
        logic [6:0] v_sync_rise_row;
        logic [4:0] v_sync_rise_line;
        logic [7:0] v_sync_rise_column;
        logic [6:0] v_sync_fall_row;
        logic [4:0] v_sync_fall_line;
        logic [7:0] v_sync_fall_column;
        logic [15:0] video_on_high_us;
        logic [15:0] video_on_low_us;
        logic [15:0] video_on_to_h_sync_us;
        logic [15:0] video_on_to_de_us;
    } expected_timing_t;

    localparam expected_timing_t EXPECTED_9IN = {
        16'd24, 16'd64, 16'd16, 16'd40, 16'd1280, 16'd16640, 16'd48,
        7'd28, 5'd0, 8'd0, 7'd30, 5'd4, 8'd0,
        16'd12800, 16'd3840, 16'd6, 16'd22
    };

    localparam expected_timing_t EXPECTED_12IN_50HZ = {
        16'd15, 16'd50, 16'd9, 16'd40, 16'd800, 16'd20000, 16'd0,
        7'd37, 5'd0, 8'd0, 7'd39, 5'd0, 8'd0,
        16'd10000, 16'd10000, 16'd1, 16'd10
    };

    localparam expected_timing_t EXPECTED_12IN_60HZ = {
        16'd15, 16'd50, 16'd9, 16'd40, 16'd800, 16'd16650, 16'd0,
        7'd33, 5'd0, 8'd0, 7'd35, 5'd0, 8'd0,
        16'd10000, 16'd6650, 16'd1, 16'd10
    };

    logic clock;
    clock_gen #(SYS_CLOCK_MHZ) clock_gen (.clock_o(clock));
    initial clock_gen.start;

    longint unsigned sys_cycle_counter = 0;
    always_ff @(posedge clock) sys_cycle_counter <= sys_cycle_counter + 1;

    logic [WB_ADDR_WIDTH-1:0] wb_addr;
    logic [   DATA_WIDTH-1:0] wb_data_out;
    logic [   DATA_WIDTH-1:0] wb_crtc_dout;
    logic wb_we;
    logic wb_cycle;
    logic wb_strobe;
    logic wb_stall;
    logic wb_ack;

    wb_driver wb (
        .wb_clock_i(clock),
        .wb_addr_o(wb_addr),
        .wb_data_i(wb_crtc_dout),
        .wb_data_o(wb_data_out),
        .wb_we_o(wb_we),
        .wb_cycle_o(wb_cycle),
        .wb_strobe_o(wb_strobe),
        .wb_ack_i(wb_ack),
        .wb_stall_i(wb_stall)
    );

    logic clk16_en;
    logic clk8_en;
    logic crtc_clk_en;
    logic cpu_clock;
    logic load_sr1;
    logic load_sr2;
    logic [0:0] grant;
    logic grant_valid;

    timing timing (
        .sys_clock_i(clock),
        .cpu_soft_i(1'b0),
        .cpu_io_reserve_i(1'b0),
        .clk16_en_o(clk16_en),
        .clk8_en_o(clk8_en),
        .cpu_be_o(),
        .cpu_phys_be_o(),
        .bus_owner_pre_o(),
        .cpu_io_en_pre_o(),
        .cpu_clock_o(cpu_clock),
        .soft_cpu_clock_o(),
        .cpu_addr_strobe_pre_o(),
        .cpu_data_strobe_o(crtc_clk_en),
        .cpu_data_en_pre_o(),
        .cpu_hold_strobe_o(),
        .cpu_wr_en_pre_o(),
        .load_sr1_o(load_sr1),
        .load_sr2_o(load_sr2),
        .grant_o(grant),
        .grant_valid_o(grant_valid)
    );

    logic reset;
    logic h_sync_9in;
    logic v_sync_9in;
    logic de_9in;
    logic video_on_9in;
    logic [WB_ADDR_WIDTH-1:0] video_9in_wbc_addr;
    logic video_9in_wbc_we;
    logic video_9in_wbc_cycle;
    logic video_9in_wbc_strobe;
    wire  video_9in_wbc_stall = !(grant_valid && grant == 1'b0);
    logic video_9in_wbc_ack = 1'b0;
    logic video_h_sync_9in;
    logic video_v_sync_9in;
    logic video_video_on_9in;
    logic h_sync_12in;
    logic v_sync_12in;
    logic de_12in;
    logic video_on_12in;

    // Slot-aware Wishbone responder matching the video arbiter slots (VIDEO_1..VIDEO_4).
    always_ff @(posedge clock) begin
        video_9in_wbc_ack <= video_9in_wbc_cycle && video_9in_wbc_strobe && !video_9in_wbc_stall;
    end

    video video_9in (
        .clk8_en_i(clk8_en),
        .clk16_en_i(clk16_en),
        .wb_clock_i(clock),
        .wbc_addr_o(video_9in_wbc_addr),
        .wbc_data_i(8'h00),
        .wbc_we_o(video_9in_wbc_we),
        .wbc_cycle_o(video_9in_wbc_cycle),
        .wbc_strobe_o(video_9in_wbc_strobe),
        .wbc_stall_i(video_9in_wbc_stall),
        .wbc_ack_i(video_9in_wbc_ack),
        .wbp_addr_i('0),
        .wbp_data_i('0),
        .wbp_data_o(),
        .wbp_we_i(1'b0),
        .wbp_cycle_i(1'b0),
        .wbp_strobe_i(1'b0),
        .wbp_stall_o(),
        .wbp_ack_o(),
        .wbp_sel_i(1'b0),
        .cpu_reset_i(reset),
        .crtc_clk_en_i(crtc_clk_en),
        .crtc_cs_i(1'b0),
        .crtc_we_i(1'b0),
        .crtc_rs_i(1'b0),
        .crtc_data_i('0),
        .crtc_data_o(),
        .crtc_data_oe(),
        .load_sr1_i(load_sr1),
        .load_sr2_i(load_sr2),
        .config_crt_i(1'b1),
        .col_80_mode_i(1'b0),
        .text_mode_i(1'b0),
        .h_sync_o(video_h_sync_9in),
        .v_sync_o(video_v_sync_9in),
        .video_on_o(video_video_on_9in),
        .video_o()
    );

    video_crtc video_crtc_9in (
        .wb_clock_i(clock),
        .wbp_addr_i(),
        .wbp_data_i(),
        .wbp_data_o(),
        .wbp_we_i(),
        .wbp_cycle_i(),
        .wbp_strobe_i(),
        .wbp_stall_o(),
        .wbp_ack_o(),
        .wbp_sel_i(),
        .reset_i(reset),
        .clk_en_i(crtc_clk_en),
        .cs_i(),
        .we_i(),
        .rs_i(),
        .data_i(),
        .data_o(),
        .data_oe(),
        .config_crt_i(1'b1),
        .h_sync_o(h_sync_9in),
        .v_sync_o(v_sync_9in),
        .de_o(de_9in),
        .video_on_o(video_on_9in),
        .ma_o(),
        .ra_o()
    );

    video_crtc video_crtc_12in (
        .wb_clock_i(clock),
        .wbp_addr_i(wb_addr),
        .wbp_data_i(wb_data_out),
        .wbp_data_o(wb_crtc_dout),
        .wbp_we_i(wb_we),
        .wbp_cycle_i(wb_cycle),
        .wbp_strobe_i(wb_strobe),
        .wbp_stall_o(wb_stall),
        .wbp_ack_o(wb_ack),
        .wbp_sel_i(1'b1),
        .reset_i(reset),
        .clk_en_i(crtc_clk_en),
        .cs_i(),
        .we_i(),
        .rs_i(),
        .data_i(),
        .data_o(),
        .data_oe(),
        .config_crt_i(1'b0),
        .h_sync_o(h_sync_12in),
        .v_sync_o(v_sync_12in),
        .de_o(de_12in),
        .video_on_o(video_on_12in),
        .ma_o(),
        .ra_o()
    );

    task automatic measure_h_sync(
        ref logic h_sync,
        input expected_timing_t expected
    );
        time first_rise;

        @(posedge h_sync);
        first_rise = $time;
        @(negedge h_sync);
        `assert_equal($time - first_rise, expected.h_sync_width_us * US);
        @(posedge h_sync);
        `assert_equal($time - first_rise, expected.h_sync_period_us * US);
    endtask

    task automatic measure_video_data_timing(
        ref logic h_sync,
        ref logic de,
        input expected_timing_t expected
    );
        time h_sync_rise;
        time de_rise;

        @(posedge h_sync);
        h_sync_rise = $time;
        @(posedge de);
        de_rise = $time;
        `assert_equal(de_rise - h_sync_rise, expected.h_sync_to_de_us * US);
        @(negedge de);
        `assert_equal($time - de_rise, expected.de_width_us * US);
    endtask

    task automatic measure_v_sync(
        ref logic v_sync,
        input expected_timing_t expected
    );
        time first_rise;

        @(posedge v_sync);
        first_rise = $time;
        @(negedge v_sync);
        `assert_equal($time - first_rise, expected.v_sync_width_us * US);
        @(posedge v_sync);
        `assert_equal($time - first_rise, expected.v_sync_period_us * US);
    endtask

    task automatic measure_v_sync_phase(
        ref logic       h_sync,
        ref logic       v_sync,
        ref logic [6:0] v_total_counter,
        ref logic [4:0] line_counter,
        ref logic [7:0] h_total_counter,
        input expected_timing_t expected
    );
        time v_sync_edge;

        @(posedge v_sync);
        v_sync_edge = $time;
        `assert_equal(v_total_counter, expected.v_sync_rise_row);
        `assert_equal(line_counter, expected.v_sync_rise_line);
        `assert_equal(h_total_counter, expected.v_sync_rise_column);
        if (expected.v_sync_to_h_sync_us != '0) begin
            @(posedge h_sync);
            `assert_equal($time - v_sync_edge, expected.v_sync_to_h_sync_us * US);
        end

        @(negedge v_sync);
        v_sync_edge = $time;
        `assert_equal(v_total_counter, expected.v_sync_fall_row);
        `assert_equal(line_counter, expected.v_sync_fall_line);
        `assert_equal(h_total_counter, expected.v_sync_fall_column);
        if (expected.v_sync_to_h_sync_us != '0) begin
            @(posedge h_sync);
            `assert_equal($time - v_sync_edge, expected.v_sync_to_h_sync_us * US);
        end
    endtask

    task automatic measure_video_on(
        ref logic h_sync,
        ref logic de,
        ref logic video_on,
        input expected_timing_t expected
    );
        time fall_time;
        time rise_time;

        // Measure one full low and high cycle from a steady-state falling edge.
        @(negedge video_on);
        fall_time = $time;
        @(posedge h_sync);
        `assert_equal($time - fall_time, expected.video_on_to_h_sync_us * US);

        @(posedge video_on);
        rise_time = $time;
        `assert_equal(rise_time - fall_time, expected.video_on_low_us * US);
        @(posedge h_sync);
        `assert_equal($time - rise_time, expected.video_on_to_h_sync_us * US);
        @(posedge de);
        `assert_equal($time - rise_time, expected.video_on_to_de_us * US);

        @(negedge video_on);
        `assert_equal($time - rise_time, expected.video_on_high_us * US);
        `assert_equal($time - fall_time, expected.v_sync_period_us * US);
    endtask

    // Lock in the sub-microsecond 2001N phase of video.sv's video_on_o relative to
    // PHI2 (cpu_clock), h_sync_o, and the Row 0 Col 0 VRAM fetch cycle (cycle 3,862).
    task automatic measure_video_on_phi2_phase_9in;
        longint unsigned edge_cycle;
        int phi2_falls;
        logic prev_cpu_clock;
        logic seen_video_on_rise;

        @(negedge video_video_on_9in);
        edge_cycle = sys_cycle_counter;
        // Edge must occur while PHI2 is low so PIA1 CB1 -> /IRQ settles before PHI2 falls.
        `assert_equal(cpu_clock, 1'b0);
        @(posedge cpu_clock);
        `assert_equal(sys_cycle_counter - edge_cycle, 64'd36);
        @(negedge cpu_clock);
        `assert_equal(sys_cycle_counter - edge_cycle, 64'd42);
        @(posedge video_h_sync_9in);
        `assert_equal(sys_cycle_counter - edge_cycle, 64'(5 * SYS_CLOCK_MHZ + 48));

        // Count PHI2 falling edges from the falling edge of video_on_o (including the
        // same-cycle PHI2 fall where the 6502 samples /IRQ) to the accepted Wishbone
        // VRAM read of Row 0, Col 0 ($8000) after VIDEO ON rises.
        @(negedge video_video_on_9in);
        phi2_falls = 0;
        seen_video_on_rise = 1'b0;
        prev_cpu_clock = cpu_clock;
        forever begin
            @(posedge clock);
            if (prev_cpu_clock && !cpu_clock) begin
                phi2_falls++;
            end
            prev_cpu_clock = cpu_clock;
            if (video_video_on_9in) begin
                seen_video_on_rise = 1'b1;
            end
            if (seen_video_on_rise
                && video_9in_wbc_cycle
                && video_9in_wbc_strobe
                && !video_9in_wbc_stall
                && !video_9in_wbc_we
                && video_9in_wbc_addr == common_pkg::wb_vram_addr(11'd0)) begin
                // Confirm the responder acknowledges this accepted fetch on the next clock.
                @(posedge clock);
                `assert_equal(video_9in_wbc_ack, 1'b1);
                break;
            end
        end
        `assert_equal(phi2_falls, 3862);

        @(posedge video_video_on_9in);
        edge_cycle = sys_cycle_counter;
        `assert_equal(cpu_clock, 1'b0);
        @(posedge cpu_clock);
        `assert_equal(sys_cycle_counter - edge_cycle, 64'd36);
        @(negedge cpu_clock);
        `assert_equal(sys_cycle_counter - edge_cycle, 64'd42);
        @(posedge video_h_sync_9in);
        `assert_equal(sys_cycle_counter - edge_cycle, 64'(5 * SYS_CLOCK_MHZ + 48));
    endtask

    task run;
        reset = 1'b1;
        repeat (2) @(posedge crtc_clk_en);
        reset = 1'b0;

        fork
            // Verify the 9-inch CRTC timing against Thomas Skibo's measurements:
            // https://github.com/skibo/attiny2313_petvid
            measure_h_sync(h_sync_9in, EXPECTED_9IN);
            measure_video_data_timing(h_sync_9in, de_9in, EXPECTED_9IN);
            measure_v_sync(v_sync_9in, EXPECTED_9IN);
            measure_v_sync_phase(
                h_sync_9in,
                v_sync_9in,
                video_crtc_9in.v_total_counter,
                video_crtc_9in.line_counter,
                video_crtc_9in.h_total_counter,
                EXPECTED_9IN
            );
            measure_video_on(h_sync_9in, de_9in, video_on_9in, EXPECTED_9IN);
            measure_video_on_phi2_phase_9in();

            // Verify the 12-inch 50 Hz CRTC power-on timing.
            measure_h_sync(h_sync_12in, EXPECTED_12IN_50HZ);
            measure_video_data_timing(h_sync_12in, de_12in, EXPECTED_12IN_50HZ);
            measure_v_sync(v_sync_12in, EXPECTED_12IN_50HZ);
            measure_v_sync_phase(
                h_sync_12in,
                v_sync_12in,
                video_crtc_12in.v_total_counter,
                video_crtc_12in.line_counter,
                video_crtc_12in.h_total_counter,
                EXPECTED_12IN_50HZ
            );
            measure_video_on(h_sync_12in, de_12in, video_on_12in, EXPECTED_12IN_50HZ);
        join

        // Reprogram the 12-inch CRTC to the 60 Hz 40-column register set (edit-4-40-n-60Hz.901499-01).
        wb.reset;
        wb.write(CRTC_R4_V_TOTAL, 8'h28);
        wb.write(CRTC_R5_V_ADJUST, 8'h05);
        wb.write(CRTC_R7_V_SYNC_POS, 8'h21);

        reset = 1'b1;
        repeat (2) @(posedge crtc_clk_en);
        reset = 1'b0;

        fork
            measure_h_sync(h_sync_12in, EXPECTED_12IN_60HZ);
            measure_video_data_timing(h_sync_12in, de_12in, EXPECTED_12IN_60HZ);
            measure_v_sync(v_sync_12in, EXPECTED_12IN_60HZ);
            measure_v_sync_phase(
                h_sync_12in,
                v_sync_12in,
                video_crtc_12in.v_total_counter,
                video_crtc_12in.line_counter,
                video_crtc_12in.h_total_counter,
                EXPECTED_12IN_60HZ
            );
            measure_video_on(h_sync_12in, de_12in, video_on_12in, EXPECTED_12IN_60HZ);
        join

        // Regression: with R1=0 (horizontal blanking) and R5=0 (50 Hz defaults),
        // video_on_edge_col is 0; VIDEO ON must still rise on the final scanline
        // instead of sticking low and stopping JIFFY interrupts.
        wb.reset;
        wb.write(CRTC_R1_H_DISPLAYED, 8'h00);
        wb.write(CRTC_R4_V_TOTAL, 8'h31);
        wb.write(CRTC_R5_V_ADJUST, 8'h00);
        wb.write(CRTC_R7_V_SYNC_POS, 8'h25);

        reset = 1'b1;
        repeat (2) @(posedge crtc_clk_en);
        reset = 1'b0;

        begin
            time fall_time;
            time rise_time;
            @(negedge video_on_12in);
            fall_time = $time;
            @(posedge video_on_12in);
            rise_time = $time;
            `assert_equal(rise_time - fall_time, EXPECTED_12IN_50HZ.video_on_low_us * US);
            @(negedge video_on_12in);
            `assert_equal($time - rise_time, EXPECTED_12IN_50HZ.video_on_high_us * US);
            `assert_equal($time - fall_time, EXPECTED_12IN_50HZ.v_sync_period_us * US);
        end
    endtask

    `TB_INIT
endmodule
