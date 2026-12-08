// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`timescale 1ns / 1ps

import common_pkg::*;

// Passive timing monitor for physical PIA1/PIA2/VIA chip-selects, register
// select (RS), R/W, and I/O transceiver /IO_OE relative to PHI2 (cpu_clock_o).
//
// Enforces the physical hardware setup and hold contracts from common_pkg:
//   - tACR  (IO_tACR  = 10 ns): CS, RS, and R/W stable before rising PHI2
//   - tIOTX (IOTX_t   = 11 ns): /IO_OE asserted before rising PHI2
//   - No late assertion or early deassertion while PHI2 is high
//   - tHOLD (IO_tHOLD = 10 ns): CS, /IO_OE, RS, and R/W held after falling PHI2
//   - I/O transceiver is disabled and released before R/W changes or physical BE falls
//   - A read device has released its data bus before the I/O transceiver drives the I/O side
//
// This necessary pin-level ordering does not include fitted pad or board skew.
module mock_io #(
    parameter int tACR  = IO_tACR,
    parameter int tIOTX = IOTX_t,
    parameter int tHOLD = IO_tHOLD,
    parameter int tPHZ  = IOTX_tPHZ,
    // Assumed chip-deselection-to-high-Z bounds (not WDC datasheet guarantees).
    parameter int PIA_tCSHZ_ASSUMED = 30,
    parameter int VIA_tCSHZ_ASSUMED = 30
) (
    input logic       phi2_i,
    input logic       phys_cpu_be_i,
    input logic       io_oe_ni,
    input logic       pia1_cs_ni,
    input logic       pia2_cs_ni,
    input logic       via_cs_ni,
    input logic [3:0] rs_i,
    input logic       we_ni
);
    wire [2:0] cs_vec       = { !pia1_cs_ni, !pia2_cs_ni, !via_cs_ni };
    wire       cs_active    = |cs_vec;
    wire       io_oe_active = !io_oe_ni;

    realtime cs_change_time    = 0.0;
    realtime io_oe_change_time = 0.0;
    realtime rs_change_time    = 0.0;
    realtime we_change_time    = 0.0;
    realtime phi2_fall_time    = 0.0;
    realtime io_release_time   = 0.0;

    bit phi2_seen           = 1'b0;
    bit active_during_phi2  = 1'b0;
    bit active_at_phi2_fall = 1'b0;
    bit io_enabled_seen     = 1'b0;
    bit phys_cpu_be_seen    = 1'b0;
    bit phi2_fell_in_be     = 1'b0;

    // A selected read device may continue driving until its assumed maximum
    // deselection-to-high-Z time has elapsed, even after the I/O transceiver is disabled.
    bit [2:0] read_selected = '0;
    bit [2:0] read_release_seen = '0;
    realtime read_release_time [0:2];

    for (genvar device = 0; device < 3; device++) begin : read_release
        always @(posedge cs_vec[device] or we_ni) begin
            if (cs_vec[device] === 1'b1 && we_ni !== 1'b0)
                read_selected[device] = 1'b1;
        end

        always @(negedge cs_vec[device]) begin
            if (read_selected[device]) begin
                read_selected[device] = 1'b0;
                read_release_seen[device] = 1'b1;
                read_release_time[device] = $realtime;
            end
        end
    end

    // Return whether any previously selected read device may still drive.
    function automatic bit peripheral_read_release_pending();
        bit pending;
        pending = |read_selected;
        for (int device = 0; device < 3; device++) begin
            int release_ns;
            release_ns = device == 0 ? VIA_tCSHZ_ASSUMED : PIA_tCSHZ_ASSUMED;
            if (read_release_seen[device] &&
                $realtime - read_release_time[device] < real'(release_ns))
                pending = 1'b1;
        end
        return pending;
    endfunction

    // On the socketed W65C02S, R/W is wired directly to the I/O transceiver DIR
    // pin and may change at tAH (10 ns) after falling PHI2 while /IO_OE finishes
    // its post-PHI2 hold cycle; PIA/VIA output buffers are gated by PHI2 and
    // have already begun disabling at falling PHI2.
    function automatic bit is_phys_post_phi2_rwb_window();
        return phys_cpu_be_i === 1'b1 && phi2_fell_in_be && !phi2_i &&
               ($realtime - phi2_fall_time >= real'(tHOLD));
    endfunction

    // Check after same-time select and direction changes have settled.
    always @(cs_vec or io_oe_active or we_ni) begin
        #0.001;
        if (io_oe_active === 1'b1) begin
            assert (we_ni === 1'b0 || we_ni === 1'b1)
                else $fatal(1, "[%0t] mock_io: I/O transceiver enabled with indeterminate R/W", $time);
            if (we_ni === 1'b0 && peripheral_read_release_pending() && !is_phys_post_phi2_rwb_window())
                $fatal(1, "[%0t] mock_io: I/O transceiver drives I/O while a read device may still drive",
                    $time);
        end
    end

    // A direction change can activate the opposite transceiver output immediately.
    task automatic check_turnaround(input realtime change_time, input string event_name);
        if (io_enabled_seen &&
            (io_oe_active !== 1'b0 || change_time - io_release_time < real'(tPHZ))) begin
            $fatal(1, "[%0t] mock_io: %s before I/O transceiver disabled and released for %0dns",
                $time, event_name, tPHZ);
        end
    endtask

    // Check hold-time window after a falling PHI2 edge that completed an I/O cycle.
    task automatic check_post_phi2_hold(input string signal_name);
        if (phi2_seen && !phi2_i && active_at_phi2_fall) begin
            realtime held = $realtime - phi2_fall_time;
            if (held < real'(tHOLD)) begin
                $fatal(1, "[%0t] mock_io: %s changed %.3fns after falling PHI2 (violates tHOLD >= %0dns)",
                    $time, signal_name, held, tHOLD);
            end
        end
    endtask

    always @(cs_vec) begin
        if (phi2_seen && phi2_i) begin
            $fatal(1, "[%0t] mock_io: PIA/VIA CS (%b) changed while PHI2 high", $time, cs_vec);
        end
        check_post_phi2_hold("PIA/VIA CS");
        cs_change_time = $realtime;
    end

    always @(io_oe_active) begin
        if (phi2_seen && phi2_i) begin
            $fatal(1, "[%0t] mock_io: /IO_OE (%b) changed while PHI2 high", $time, io_oe_active);
        end
        check_post_phi2_hold("/IO_OE");
        io_oe_change_time = $realtime;
        if (io_oe_active)
            io_enabled_seen = 1'b1;
        else if (io_enabled_seen)
            io_release_time = $realtime;
    end

    always @(rs_i) begin
        if (phi2_seen && phi2_i && cs_active) begin
            $fatal(1, "[%0t] mock_io: RS (%h) changed while PHI2 high with CS=%b", $time, rs_i, cs_vec);
        end
        check_post_phi2_hold("RS");
        rs_change_time = $realtime;
    end

    always @(we_ni) begin
        realtime change_time;
        change_time = $realtime;
        if (phi2_seen && phi2_i && (cs_active || io_oe_active)) begin
            $fatal(1, "[%0t] mock_io: R/W (%b) changed while PHI2 high with CS=%b /IO_OE=%b",
                $time, we_ni, cs_vec, io_oe_active);
        end
        check_post_phi2_hold("R/W");
        we_change_time = $realtime;
        if (phi2_seen) begin
            #0.001;
            if (!is_phys_post_phi2_rwb_window())
                check_turnaround(change_time, "R/W changed");
        end
    end

    always @(posedge phys_cpu_be_i) begin
        phys_cpu_be_seen = 1'b1;
        phi2_fell_in_be  = 1'b0;
    end

    // BE-to-high-Z is a maximum, so the physical R/W pin may release
    // immediately even if the functional CPU model releases it later.
    always @(negedge phys_cpu_be_i) begin
        realtime change_time;
        change_time = $realtime;
        if (phys_cpu_be_seen) begin
            #0.001;
            check_turnaround(change_time, "physical CPU BE fell");
        end
    end

    always @(posedge phi2_i) begin
        if ($realtime > 0.0) begin
            phi2_seen          = 1'b1;
            active_during_phi2 = cs_active || io_oe_active;
            if (cs_active) begin
                if (($realtime - cs_change_time) < real'(tACR)) begin
                    $fatal(1, "[%0t] mock_io: CS (%b) setup %.3fns before rising PHI2 violates tACR >= %0dns",
                        $time, cs_vec, $realtime - cs_change_time, tACR);
                end
                if (($realtime - rs_change_time) < real'(tACR)) begin
                    $fatal(1, "[%0t] mock_io: RS (%h) setup %.3fns before rising PHI2 violates tACR >= %0dns",
                        $time, rs_i, $realtime - rs_change_time, tACR);
                end
                if (($realtime - we_change_time) < real'(tACR)) begin
                    $fatal(1, "[%0t] mock_io: R/W (%b) setup %.3fns before rising PHI2 violates tACR >= %0dns",
                        $time, we_ni, $realtime - we_change_time, tACR);
                end
            end
            if (io_oe_active) begin
                if (($realtime - io_oe_change_time) < real'(tIOTX)) begin
                    $fatal(1, "[%0t] mock_io: /IO_OE setup %.3fns before rising PHI2 violates tIOTX >= %0dns",
                        $time, $realtime - io_oe_change_time, tIOTX);
                end
            end
        end
    end

    always @(negedge phi2_i) begin
        if (phi2_seen) begin
            if (active_during_phi2) begin
                // Catch 0 ns hold violations even when a signal monitor ran
                // earlier in the same delta cycle as negedge phi2_i.
                if (cs_change_time == $realtime) begin
                    $fatal(1, "[%0t] mock_io: PIA/VIA CS changed on falling PHI2 edge (violates tHOLD >= %0dns)",
                        $time, tHOLD);
                end
                if (io_oe_change_time == $realtime) begin
                    $fatal(1, "[%0t] mock_io: /IO_OE changed on falling PHI2 edge (violates tHOLD >= %0dns)",
                        $time, tHOLD);
                end
                if (rs_change_time == $realtime) begin
                    $fatal(1, "[%0t] mock_io: RS changed on falling PHI2 edge (violates tHOLD >= %0dns)",
                        $time, tHOLD);
                end
                if (we_change_time == $realtime) begin
                    $fatal(1, "[%0t] mock_io: R/W changed on falling PHI2 edge (violates tHOLD >= %0dns)",
                        $time, tHOLD);
                end
            end
            phi2_fall_time      = $realtime;
            if (phys_cpu_be_i === 1'b1)
                phi2_fell_in_be = 1'b1;
            active_at_phi2_fall = active_during_phi2;
            active_during_phi2  = 1'b0;
        end
    end
endmodule
