// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`timescale 1ns / 1ps

`include "./sim/tb.svh"

import common_pkg::*;

module mock_bus (
    input logic clock_i,
    input logic cpu_clock_i,
    input logic guest_slot_i,

    // Incoming bus signals from FPGA 'top' module
    input logic [CPU_ADDR_WIDTH-1:0] top_addr_i,
    input logic top_addr_oe_i,
    input logic [DATA_WIDTH-1:0] top_data_i,
    input logic top_data_oe_i,
    input logic top_we_n_i,
    input logic top_we_n_oe_i,

    // Incoming bus signals from 'mock_cpu' module
    input logic cpu_be_i,
    input logic [CPU_ADDR_WIDTH-1:0] cpu_addr_i,
    input logic [DATA_WIDTH-1:0] cpu_data_i,
    input logic cpu_data_oe_i,
    input logic cpu_we_n_i,

    // Incoming bus signals from SRAM
    input logic [RAM_ADDR_WIDTH-1:0] ram_addr_i,
    input logic [    DATA_WIDTH-1:0] ram_data_i,
    input logic                      ram_data_oe_i,
    input logic                      ram_oe_ni,
    input logic                      ram_we_ni,

    // Incoming bus signals from IO
    input logic [DATA_WIDTH-1:0] io_data_i,
    input logic io_oe_n_i,

    output logic [CPU_ADDR_WIDTH-1:0] bus_addr_o,
    output logic [DATA_WIDTH-1:0] bus_data_o,
    output logic bus_data_oe_o,
    output logic bus_we_n_o
);
    realtime cpu_release_time = 0.0;
    realtime addr_release_time = 0.0;
    realtime we_release_time = 0.0;
    bit cpu_seen = 1'b0;
    bit addr_driven_seen = 1'b0;
    bit addr_release_seen = 1'b0;
    bit we_driven_seen = 1'b0;
    bit we_release_seen = 1'b0;
    realtime ram_read_release = 0.0;
    realtime fpga_data_release = 0.0;
    realtime io_read_release = 0.0;
    bit ram_read_seen = 1'b0;
    bit ram_read_release_seen = 1'b0;
    bit fpga_data_seen = 1'b0;
    bit fpga_data_release_seen = 1'b0;
    bit io_read_seen = 1'b0;
    bit io_read_release_seen = 1'b0;
    realtime ram_write_start = 0.0;
    realtime ram_write_end = 0.0;
    realtime ram_addr_change = 0.0;
    realtime ram_data_change = 0.0;
    bit ram_guest_write_active = 1'b0;
    bit ram_guest_write_done = 1'b0;
    bit ram_write_end_seen = 1'b0;
    bit ram_write_was_phys = 1'b0;

    // Check assumed CPU release time before an FPGA address or R/W driver starts.
    task automatic check_cpu_release(input realtime change_time, input string signal_name);
        if (cpu_be_i !== 1'b0 || (cpu_seen && change_time - cpu_release_time < real'(CPU_tBHZ_ASSUMED)))
            $fatal(1, "[%0t] FPGA %s enabled before physical CPU BE-to-high-Z interval (%0dns)",
                $time, signal_name, CPU_tBHZ_ASSUMED);
    endtask

    // Require a registered FPGA release edge before the CPU may drive. The
    // required pad/board skew is checked separately on the fitted design.
    task automatic check_fpga_release(
        input bit driven_seen,
        input bit release_seen,
        input logic active,
        input realtime release_time,
        input realtime change_time,
        input string signal_name
    );
        if (active !== 1'b0 || (driven_seen && (!release_seen || change_time - release_time < NS_PER_CYCLE)))
            $fatal(1, "[%0t] Physical CPU BE rose before FPGA %s was released for one cycle",
                $time, signal_name);
    endtask

    // SRAM /OE must have released before the CPU may start driving data.
    task automatic check_sram_release(input realtime change_time, input string event_name);
        if (ram_oe_ni !== 1'b1 ||
            (ram_read_seen && (!ram_read_release_seen || change_time - ram_read_release < real'(SRAM_tOHZ))))
            $fatal(1, "[%0t] SRAM /OE was not released for %0dns before %s",
                $time, SRAM_tOHZ, event_name);
    endtask

    always @(posedge top_addr_oe_i) begin
        realtime change_time;
        change_time = $realtime;
        #0.001;
        check_cpu_release(change_time, "address");
        addr_driven_seen = 1'b1;
        addr_release_seen = 1'b0;
    end

    always @(negedge top_addr_oe_i) begin
        if (addr_driven_seen) begin
            addr_release_time = $realtime;
            addr_release_seen = 1'b1;
        end
    end

    always @(posedge top_we_n_oe_i) begin
        realtime change_time;
        change_time = $realtime;
        #0.001;
        check_cpu_release(change_time, "R/W");
        we_driven_seen = 1'b1;
        we_release_seen = 1'b0;
    end

    always @(negedge top_we_n_oe_i) begin
        if (we_driven_seen) begin
            we_release_time = $realtime;
            we_release_seen = 1'b1;
        end
    end

    always @(posedge cpu_be_i) begin
        realtime change_time;
        change_time = $realtime;
        #0.001;
        check_fpga_release(addr_driven_seen, addr_release_seen, top_addr_oe_i,
            addr_release_time, change_time, "address");
        check_fpga_release(we_driven_seen, we_release_seen, top_we_n_oe_i,
            we_release_time, change_time, "R/W");
        check_sram_release(change_time, "physical CPU BE");
        cpu_seen = 1'b1;
    end

    always @(negedge cpu_be_i)
        if (cpu_seen) cpu_release_time = $realtime;

    always @(negedge ram_oe_ni) begin
        ram_read_seen = 1'b1;
        ram_read_release_seen = 1'b0;
    end

    always @(posedge ram_oe_ni) begin
        if (ram_read_seen) begin
            ram_read_release = $realtime;
            ram_read_release_seen = 1'b1;
        end
    end

    always @(posedge top_data_oe_i) begin
        fpga_data_seen = 1'b1;
        fpga_data_release_seen = 1'b0;
    end

    always @(negedge top_data_oe_i) begin
        if (fpga_data_seen) begin
            fpga_data_release = $realtime;
            fpga_data_release_seen = 1'b1;
        end
    end

    // Under the explicit CPU write-drive assumption, the earliest new
    // physical write may drive at rising PHI2.
    always @(posedge cpu_clock_i) begin
        realtime phi2_rise_time;
        phi2_rise_time = $realtime;
        #0.001;
        if (cpu_be_i && !cpu_we_n_i) begin
            check_sram_release(phi2_rise_time, "physical CPU write");
            check_fpga_release(fpga_data_seen, fpga_data_release_seen, top_data_oe_i,
                fpga_data_release, phi2_rise_time, "data");
        end
    end

    // On physical-CPU writes, the W65C02S guarantees tAH (10 ns) on shared
    // address lines and tDHW (10 ns) on write data after falling PHI2 (while
    // SRAM requires 0 ns hold after WE rises). FPGA-driven signals (soft-CPU
    // address/data and SRAM A10/A11/A15/A16) must hold for a full sys_clock.
    wire [3:0] fpga_ram_addr_bits = {
        ram_addr_i[16:15],
        ram_addr_i[11:10]
    };

    always @(fpga_ram_addr_bits) begin
        if (ram_write_end_seen && $realtime - ram_write_end < NS_PER_CYCLE)
            $fatal(1, "[%0t] FPGA SRAM address bits changed too soon after guest write (%.3fns)",
                $time, $realtime - ram_write_end);
    end

    always @(ram_addr_i) begin
        if (ram_write_end_seen && $realtime - ram_write_end < (ram_write_was_phys ? real'(CPU_tAH) : NS_PER_CYCLE))
            $fatal(1, "[%0t] SRAM address changed too soon after guest write (%.3fns)",
                $time, $realtime - ram_write_end);
        ram_addr_change = $realtime;
    end

    always @(bus_data_o or bus_data_oe_o) begin
        if (ram_write_end_seen && $realtime - ram_write_end < (ram_write_was_phys ? real'(CPU_tDHW) : NS_PER_CYCLE))
            $fatal(1, "[%0t] SRAM data changed too soon after guest write (%.3fns)",
                $time, $realtime - ram_write_end);
        ram_data_change = $realtime;
    end

    always @(posedge guest_slot_i) begin
        #0.001;
        if (!ram_we_ni)
            $fatal(1, "[%0t] SRAM write remained active when the guest slot began", $time);
    end

    // Guest writes occur during PHI2 high. Require a full nominal clock of
    // slack beyond the SRAM pulse/data minima and before falling PHI2. Fitted
    // pad and PCB skew must still be checked against this margin.
    always @(negedge ram_we_ni) begin
        realtime start_time;
        start_time = $realtime;
        #0.001;
        if (guest_slot_i) begin
            if (!cpu_clock_i)
                $fatal(1, "[%0t] Guest SRAM write started while PHI2 was low", $time);
            if (ram_guest_write_done)
                $fatal(1, "[%0t] Multiple SRAM writes in one guest cycle", $time);
            ram_guest_write_active = 1'b1;
            ram_write_start = start_time;
        end
    end

    always @(posedge ram_we_ni) begin
        if (ram_guest_write_active) begin
            ram_write_end = $realtime;
            ram_guest_write_active = 1'b0;
            ram_guest_write_done = 1'b1;
            ram_write_end_seen = 1'b1;
            ram_write_was_phys = (cpu_be_i === 1'b1);
            if (ram_write_end - ram_write_start < real'(SRAM_tWP) + NS_PER_CYCLE)
                $fatal(1, "[%0t] Guest SRAM WE pulse %.3fns lacks a full clock of margin over %0dns",
                    $time, ram_write_end - ram_write_start, SRAM_tWP);
            #0.001;
            if (!bus_data_oe_o)
                $fatal(1, "[%0t] Guest SRAM write data bus is undriven", $time);
            if (ram_write_end - ram_data_change < real'(SRAM_tDW) + NS_PER_CYCLE)
                $fatal(1, "[%0t] Guest SRAM write data setup %.3fns lacks required margin",
                    $time, ram_write_end - ram_data_change);
            if ($isunknown(ram_addr_i) || ram_write_end - ram_addr_change < real'(SRAM_tAW))
                $fatal(1, "[%0t] Guest SRAM write address setup %.3fns violates %0dns",
                    $time, ram_write_end - ram_addr_change, SRAM_tAW);
        end
    end

    always @(negedge cpu_clock_i) begin
        #0.001;
        if (ram_guest_write_active)
            $fatal(1, "[%0t] Guest SRAM write did not finish by falling PHI2", $time);
        ram_guest_write_done = 1'b0;
    end

    // Arbitrate between FPGA and CPU driving address bus.
    wire top_driving_addr = top_addr_oe_i;                  // FPGA drives address bus when OE asserted.
    wire cpu_driving_addr = cpu_be_i;                       // CPU drives address bus when BE asserted.
    wire [1:0] addr_drivers = {cpu_driving_addr, top_driving_addr};

    always_comb begin
        case (addr_drivers)
            2'b01: bus_addr_o = top_addr_i;
            2'b10: bus_addr_o = cpu_addr_i;
`ifdef VERILATOR
            // For two-state simulators, use neutral values and track ownership separately.
            2'b00: bus_addr_o = '0;
            default: bus_addr_o = '0;
`else
            2'b00: bus_addr_o = 'z;
            default: bus_addr_o = 'x;
`endif
        endcase
    end

    always_ff @(posedge clock_i) begin
        if (!$onehot0(addr_drivers)) begin
            $fatal(1, "[%0t] Multiple drivers on address bus. (fpga=%d, cpu=%d)", $time, top_driving_addr, cpu_driving_addr);
        end
    end

    // Arbitrate between FPGA and CPU driving WE signal.
    wire top_driving_we = top_we_n_oe_i;    // FPGA drives WE signal when OE asserted.
    wire cpu_driving_we = cpu_be_i;         // CPU drives WE signal when BE asserted.
    wire [1:0] we_drivers = {cpu_driving_we, top_driving_we};

    always_comb begin
        case (we_drivers)
            // CT  C = CPU driving, T = FPGA driving
            2'b01: bus_we_n_o = top_we_n_i;
            2'b10: bus_we_n_o = cpu_we_n_i;
`ifdef VERILATOR
            // For two-state simulators, use neutral values and track ownership separately.
            2'b00: bus_we_n_o = 1'b1;
            default: bus_we_n_o = 1'b1;
`else
            2'b00: bus_we_n_o = 'z;
            default: bus_we_n_o = 'x;
`endif
        endcase
    end

    // Arbitrate between FPGA, CPU, SRAM, and I/O chips driving data bus.
    wire top_driving_data = top_data_oe_i;                  // FPGA drives data bus when OE asserted.
    wire cpu_driving_data = cpu_data_oe_i;                  // CPU model already qualifies this with BE.
    // Two-state simulators resolve the released ('z) bus_we_n_o to a defined
    // level mid-transition, which can flag false contention at the write-window
    // boundary. Judge I/O drive from whichever WE driver is enabled instead.
    wire eff_we_n = top_we_n_oe_i ? top_we_n_i
                  : cpu_be_i      ? cpu_we_n_i
                  :                 1'b1;    // released: no writer
    wire io_driving_data  = !io_oe_n_i && eff_we_n;         // I/O chips drive data bus when IO asserted and CPU/FPGA are reading.
    wire [3:0] data_drivers = {io_driving_data, ram_data_oe_i, cpu_driving_data, top_driving_data};

    // Track the CPU-side I/O transceiver output even after /IO_OE is deasserted.
    always @(negedge io_oe_n_i or posedge eff_we_n) begin
        realtime start_time;
        start_time = $realtime;
        #0.001;
        if (io_oe_n_i === 1'b0 && eff_we_n !== 1'b0) begin
            if (top_data_oe_i !== 1'b0 ||
                (fpga_data_seen && (!fpga_data_release_seen ||
                 start_time - fpga_data_release < NS_PER_CYCLE)))
                $fatal(1, "[%0t] I/O transceiver read enabled before FPGA data release", $time);
            io_read_seen = 1'b1;
            io_read_release_seen = 1'b0;
        end
    end

    always @(posedge io_oe_n_i) begin
        if (io_read_seen && !io_read_release_seen) begin
            io_read_release = $realtime;
            io_read_release_seen = 1'b1;
        end
    end

    always @(posedge top_data_oe_i) begin
        realtime start_time;
        start_time = $realtime;
        #0.001;
        if (io_read_seen && (!io_read_release_seen ||
            start_time - io_read_release < real'(IOTX_tPHZ)))
            $fatal(1, "[%0t] FPGA data enabled before I/O transceiver read release", $time);
    end

    always @(data_drivers) begin
        #0.001;
        if (!$onehot0(data_drivers))
            $fatal(1, "[%0t] Multiple data bus drivers between clock edges: %b", $time, data_drivers);
    end

    always_comb begin
        bus_data_oe_o = 1'b0;
        bus_data_o    = {DATA_WIDTH{1'bx}};

        case (data_drivers)
            4'b0000: ;  // No driver. Leave bus_data_o as 'x' to catch unintentional reads.
            4'b0001: begin bus_data_o = top_data_i; bus_data_oe_o = 1'b1; end
            4'b0010: begin bus_data_o = cpu_data_i; bus_data_oe_o = 1'b1; end
            4'b0100: begin bus_data_o = ram_data_i; bus_data_oe_o = 1'b1; end
            4'b1000: begin bus_data_o = io_data_i;  bus_data_oe_o = 1'b1; end
            default: begin
                // Do not fail from combinational logic: logically simultaneous
                // enable changes can briefly appear multi-hot across delta cycles.
                // Drive 'x' here; the clocked check below rejects contention that
                // is still present at the bus protocol's sampling edge.
                bus_data_o = {DATA_WIDTH{1'bx}};
                bus_data_oe_o = 1'b1;
            end
        endcase
    end

    always_ff @(posedge clock_i) begin
        if (!$onehot0(data_drivers)) begin
            $fatal(1, "[%0t] Multiple drivers on data bus. (fpga=%d, cpu=%d, ram=%d, io=%d)", $time, top_driving_data, cpu_driving_data, ram_data_oe_i, io_driving_data);
        end
    end

    always_ff @(posedge clock_i) begin
        if (!$onehot0(we_drivers)) begin
            $fatal(1, "[%0t] Multiple drivers on WE signal. (fpga=%d, cpu=%d)", $time, top_driving_we, cpu_driving_we);
        end
    end
endmodule
