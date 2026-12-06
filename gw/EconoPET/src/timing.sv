// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`timescale 1ns / 1ps

import common_pkg::*;

// 64-cycle bus-arbiter and clock-enable generator (64 MHz -> 1 MHz CPU).
// Divides each 1 us frame into eight 8-cycle slots (4 video, 2 SPI, 2 CPU) and
// schedules physical/soft CPU clocks, bus ownership, and strobes.
module timing (
    input  logic       sys_clock_i,           // 64 MHz system clock
    input  logic       cpu_soft_i,            // 1 when a soft core is selected (suppresses external physical BE pad)
    input  logic       cpu_io_reserve_i,      // Preempts the next CPU slot for the Wishbone I/O bridge
    output logic       clk16_en_o,            // 16 MHz single-cycle clock enable (80-column pixel clock)
    output logic       clk8_en_o,             // 8 MHz single-cycle clock enable (40-column pixel clock, slot advance)
    output logic       cpu_be_o,              // Raw scheduled CPU slot BE window (used by soft CPUs and I/O bridge)
    output logic       cpu_phys_be_o,         // Registered physical-CPU BE pad output (0 LUTs after FF, glitch-free)
    output bus_owner_t bus_owner_pre_o,       // Exclusive bus-pin owner (1 cycle ahead of system_bus.sv output FFs)
    output logic       cpu_io_en_pre_o,       // CPU-slot I/O and read window (1 cycle ahead of registered /IO_OE, CS, /RAM_OE)
    output logic       cpu_clock_o,           // 1 MHz external PHI2 clock for physical CPU and PIA/VIA chips
    output logic       soft_cpu_clock_o,      // 1 MHz soft-6502 clock (falls with BE after external PHI2 hold)
    output logic       cpu_addr_strobe_pre_o, // Pulsed one cycle before cpu_addr_i is valid
    output logic       cpu_data_strobe_o,     // Pulsed when cpu_data_i is valid (reads and writes)
    output logic       cpu_data_en_pre_o,     // Soft-CPU write-data drive window (1 cycle ahead of registered cpu_data_oe_o)
    output logic       cpu_hold_strobe_o,     // Pulsed on the final cycle of the post-PHI2 hold interval
    output logic       cpu_wr_en_pre_o,       // Scheduled SRAM write-enable window (1 cycle ahead of registered /RAM_WE)
    output logic       load_sr1_o,            // 1 MHz video shift-register load strobe (40-column / CRTC clk1)
    output logic       load_sr2_o,            // 2 MHz video shift-register load strobe (80-column even/odd)
    output logic [0:0] grant_o,               // Wishbone controller grant (0 = video, 1 = SPI)
    output logic       grant_valid_o          // Pulsed at the start of each non-CPU Wishbone slot
);
    initial begin
        clk16_en_o            = 1'b0;
        clk8_en_o             = 1'b0;
        cpu_be_o              = 1'b0;
        cpu_phys_be_o         = 1'b0;
        bus_owner_pre_o       = OWNER_WB_RAM;
        cpu_io_en_pre_o       = 1'b0;
        cpu_clock_o           = 1'b0;
        soft_cpu_clock_o      = 1'b0;
        cpu_addr_strobe_pre_o = 1'b0;
        cpu_data_strobe_o     = 1'b0;
        cpu_data_en_pre_o     = 1'b0;
        cpu_hold_strobe_o     = 1'b0;
        cpu_wr_en_pre_o       = 1'b0;
    end

    localparam COUNTER_WIDTH = $clog2(ARBITER_FRAME_CYCLES);

    logic [COUNTER_WIDTH-1:0] cycle_count = 6'b111111;

    always_ff @(posedge sys_clock_i) begin
        cycle_count <= cycle_count + 1'b1;
    end

    typedef enum logic [2:0] {
        VIDEO_1 = 3'd0,
        VIDEO_2 = 3'd1,
        SPI_1   = 3'd2,
        VIDEO_3 = 3'd3,
        VIDEO_4 = 3'd4,
        SPI_2   = 3'd5,
        CPU_1   = 3'd6,
        CPU_2   = 3'd7
    } grant_t;

    grant_t grant = CPU_2;
    logic [0:0] grant_q = 1'b0;
    logic grant_valid_q = 1'b0;

    always_ff @(posedge sys_clock_i) begin
        clk8_en_o     <= 1'b0;
        grant_valid_q <= 1'b0;

        if (cycle_count[2:0] == 3'b000) begin
            grant_t next_grant;
            next_grant    = grant_t'(grant + 3'd1);
            clk8_en_o     <= 1'b1;
            grant         <= next_grant;
            grant_q       <= (next_grant == SPI_1 || next_grant == SPI_2) ? 1'b1 : 1'b0;
            grant_valid_q <= (next_grant != CPU_1 && next_grant != CPU_2);
        end
            
        clk16_en_o <= cycle_count[1:0] == 2'b00;
    end

    assign grant_valid_o = grant_valid_q;
    assign grant_o       = grant_q;
    
    assign load_sr1_o = grant == CPU_1 && clk8_en_o;
    assign load_sr2_o = (grant == CPU_1 || grant == SPI_1) && clk8_en_o;

    localparam int CYCLES_BVD     = common_pkg::ns_to_cycles_with_trace_delay(CPU_tBVD),
                   CYCLES_BHZ     = common_pkg::ns_to_cycles_with_trace_delay(CPU_tBHZ_ASSUMED),
                   CYCLES_IOTX    = common_pkg::ns_to_cycles_with_trace_delay(IO_tSETUP),
                   CYCLES_IOTX_HZ = common_pkg::ns_to_cycles_with_trace_delay(IOTX_tPHZ),
                   CYCLES_AA      = common_pkg::ns_to_cycles_with_trace_delay(SRAM_tAA),
                   CYCLES_MDS     = common_pkg::ns_to_cycles_with_trace_delay(CPU_tMDS),
                   CYCLES_CDR     = common_pkg::ns_to_cycles_with_trace_delay(IO_tCDR + IOTX_tPD),
                   CYCLES_PWH     = common_pkg::ns_to_cycles_with_trace_delay(CPU_tPWH),
                   CYCLES_HOLD    = common_pkg::ns_to_cycles_with_trace_delay(BUS_tHOLD);

    localparam int CPU_START = CPU_1 * ARBITER_SLOT_CYCLES,
                   CPU_END   = CPU_START + 2 * ARBITER_SLOT_CYCLES;

    localparam int CPU_BE_START     = CPU_START,
                   CPU_ADDR_STROBE  = CPU_START + CYCLES_BVD - 1,   // Asserts 1 cycle before cpu_addr_i is valid
                   CPU_BE_END       = CPU_END - CYCLES_BVD,         // Allow tBVD for bus to return to High-Z
                   CPU_PHI_START    = CPU_BE_START + CYCLES_BVD + CYCLES_IOTX + BUS_OUT_REG_CYCLES,
                   // End PHI2 early enough for post-PHI2 hold plus I/O transceiver /OE disable before BE falls.
                   CPU_PHI_END      = CPU_BE_END - CYCLES_HOLD - CYCLES_IOTX_HZ;

    // Wait for physical address and R/W to settle (tBVD) before opening
    // registered /IO_OE, chip selects, and /RAM_OE, and hold them for
    // CYCLES_HOLD past falling PHI2 (accounting for BUS_OUT_REG_CYCLES).
    localparam int CPU_IO_EN_START = CPU_BE_START + CYCLES_BVD,
                   CPU_IO_EN_END   = CPU_PHI_END + CYCLES_HOLD - BUS_OUT_REG_CYCLES;

    // Account for registered cpu_addr_oe_o: release FPGA address OE one cycle
    // before BE rises and hold it off for the assumed CPU BE-to-high-Z interval.
    localparam int CPU_BUS_OWN_START = CPU_BE_START - 1 - BUS_OUT_REG_CYCLES,
                   CPU_BUS_OWN_END   = CPU_BE_END + CYCLES_BHZ - BUS_OUT_REG_CYCLES;

    // Data strobe fires at the earliest cycle when data from all bus drivers
    // is guaranteed to be valid:
    //
    //   RAM read:  address propagation (tBVD) + access time (tAA), each with trace delay
    //   CPU write: write data delay (tMDS) from rising PHI2, with trace delay
    //   IO read:   PIA/VIA data delay (tCDR) + transceiver propagation (tPD) from rising PHI2
    localparam int CPU_DATA_STROBE_RAM = CPU_BE_START + CYCLES_BVD + CYCLES_AA,
                   CPU_DATA_STROBE_CPU = CPU_PHI_START + CYCLES_MDS,
                   CPU_DATA_STROBE_IO  = CPU_PHI_START + CYCLES_CDR,
                   CPU_DATA_STROBE     = common_pkg::max3(CPU_DATA_STROBE_RAM, CPU_DATA_STROBE_CPU, CPU_DATA_STROBE_IO);

    // The SRAM only requires data setup before WE releases, not before WE
    // asserts. Start the pulse early and account for the registered output
    // so WE rises at falling PHI2 (CPU holds address and data tAH/tDHW past PHI2).
    localparam int CPU_WR_START = CPU_PHI_START + 1,
                   CPU_WR_END   = CPU_PHI_END - BUS_OUT_REG_CYCLES;

    // Fires on the last cycle where the CPU is still required to hold the bus.
    // When the hold budget is only one sys_clock_i cycle, this can coincide
    // with the falling PHI2 edge.
    localparam int CPU_HOLD_STROBE = CPU_BE_END - 1;

    // Truncate to COUNTER_WIDTH bits
    localparam bit [COUNTER_WIDTH-1:0] CPU_ADDR_STROBE_W   = COUNTER_WIDTH'(CPU_ADDR_STROBE),
                                       CPU_BUS_OWN_START_W = COUNTER_WIDTH'(CPU_BUS_OWN_START),
                                       CPU_BUS_OWN_END_W   = COUNTER_WIDTH'(CPU_BUS_OWN_END),
                                       CPU_IO_EN_START_W   = COUNTER_WIDTH'(CPU_IO_EN_START),
                                       CPU_IO_EN_END_W     = COUNTER_WIDTH'(CPU_IO_EN_END),
                                       CPU_BE_START_W      = COUNTER_WIDTH'(CPU_BE_START),
                                       CPU_PHI_START_W     = COUNTER_WIDTH'(CPU_PHI_START),
                                       CPU_WR_START_W      = COUNTER_WIDTH'(CPU_WR_START),
                                       CPU_DATA_STROBE_W   = COUNTER_WIDTH'(CPU_DATA_STROBE),
                                       CPU_HOLD_STROBE_W   = COUNTER_WIDTH'(CPU_HOLD_STROBE),
                                       CPU_WR_END_W        = COUNTER_WIDTH'(CPU_WR_END),
                                       CPU_PHI_END_W       = COUNTER_WIDTH'(CPU_PHI_END),
                                       CPU_BE_END_W        = COUNTER_WIDTH'(CPU_BE_END);

    always_ff @(posedge sys_clock_i) begin
        cpu_addr_strobe_pre_o <= '0;
        cpu_data_strobe_o     <= '0;
        cpu_hold_strobe_o     <= cycle_count == CPU_HOLD_STROBE_W;

        // Kept outside the unique case because CPU_IO_EN_END (and CPU_HOLD_STROBE)
        // can coincide with CPU_PHI_END or another scheduled cycle.
        if (cycle_count == CPU_IO_EN_START_W)
            cpu_io_en_pre_o <= 1'b1;
        else if (cycle_count == CPU_IO_EN_END_W)
            cpu_io_en_pre_o <= 1'b0;

        unique case (cycle_count)
            CPU_BUS_OWN_START_W: begin
                // Enter turnaround dead-time before every unreserved CPU slot
                // (both physical and soft CPUs share the same ownership schedule).
                if (!cpu_io_reserve_i)
                    bus_owner_pre_o <= OWNER_TURNAROUND;
            end
            CPU_BE_START_W: begin
                cpu_be_o <= 1'b1;
                if (bus_owner_pre_o == OWNER_TURNAROUND) begin
                    bus_owner_pre_o <= OWNER_CPU;
                    cpu_phys_be_o   <= !cpu_soft_i;
                end else if (cpu_io_reserve_i) begin
                    bus_owner_pre_o <= OWNER_WB_IO;
                end
            end
            CPU_ADDR_STROBE_W: begin
                cpu_addr_strobe_pre_o <= 1'b1;
            end
            CPU_PHI_START_W: begin
                cpu_clock_o      <= 1'b1;
                soft_cpu_clock_o <= 1'b1;
            end
            CPU_WR_START_W: begin
                cpu_data_en_pre_o <= 1'b1;
                cpu_wr_en_pre_o   <= 1'b1;
            end
            CPU_DATA_STROBE_W: begin
                cpu_data_strobe_o <= 1'b1;
            end
            CPU_WR_END_W: begin
                cpu_wr_en_pre_o <= 1'b0;
            end
            CPU_PHI_END_W: begin
                cpu_clock_o <= 1'b0;
            end
            CPU_BE_END_W: begin
                soft_cpu_clock_o  <= 1'b0;
                cpu_data_en_pre_o <= 1'b0;
                cpu_be_o          <= 1'b0;
                cpu_phys_be_o     <= 1'b0;
                bus_owner_pre_o   <= (bus_owner_pre_o == OWNER_WB_IO)
                                     ? OWNER_WB_RAM
                                     : OWNER_TURNAROUND;
            end
            CPU_BUS_OWN_END_W: begin
                if (bus_owner_pre_o == OWNER_TURNAROUND)
                    bus_owner_pre_o <= OWNER_WB_RAM;
            end
            default: /* do nothing */;
        endcase
    end

    // synthesis off
    initial begin
        // Verify all cycle_count constants fit in COUNTER_WIDTH bits
        if (CPU_ADDR_STROBE != int'(CPU_ADDR_STROBE_W))
            $fatal(1, "CPU_ADDR_STROBE (%0d) does not fit in %0d bits", CPU_ADDR_STROBE, COUNTER_WIDTH);
        if (CPU_BE_START    != int'(CPU_BE_START_W))
            $fatal(1, "CPU_BE_START (%0d) does not fit in %0d bits", CPU_BE_START, COUNTER_WIDTH);
        if (CPU_PHI_START   != int'(CPU_PHI_START_W))
            $fatal(1, "CPU_PHI_START (%0d) does not fit in %0d bits", CPU_PHI_START, COUNTER_WIDTH);
        if (CPU_WR_START    != int'(CPU_WR_START_W))
            $fatal(1, "CPU_WR_START (%0d) does not fit in %0d bits", CPU_WR_START, COUNTER_WIDTH);
        if (CPU_DATA_STROBE != int'(CPU_DATA_STROBE_W))
            $fatal(1, "CPU_DATA_STROBE (%0d) does not fit in %0d bits", CPU_DATA_STROBE, COUNTER_WIDTH);
        if (CPU_PHI_END     != int'(CPU_PHI_END_W))
            $fatal(1, "CPU_PHI_END (%0d) does not fit in %0d bits", CPU_PHI_END, COUNTER_WIDTH);
        if (CPU_WR_END      != int'(CPU_WR_END_W))
            $fatal(1, "CPU_WR_END (%0d) does not fit in %0d bits", CPU_WR_END, COUNTER_WIDTH);
        if (CPU_HOLD_STROBE != int'(CPU_HOLD_STROBE_W))
            $fatal(1, "CPU_HOLD_STROBE (%0d) does not fit in %0d bits", CPU_HOLD_STROBE, COUNTER_WIDTH);
        if (CPU_BE_END      != int'(CPU_BE_END_W))
            $fatal(1, "CPU_BE_END (%0d) does not fit in %0d bits", CPU_BE_END, COUNTER_WIDTH);
        if (CPU_BUS_OWN_START != int'(CPU_BUS_OWN_START_W))
            $fatal(1, "CPU_BUS_OWN_START (%0d) does not fit in %0d bits", CPU_BUS_OWN_START, COUNTER_WIDTH);
        if (CPU_BUS_OWN_END != int'(CPU_BUS_OWN_END_W))
            $fatal(1, "CPU_BUS_OWN_END (%0d) does not fit in %0d bits", CPU_BUS_OWN_END, COUNTER_WIDTH);
        if (CPU_IO_EN_START != int'(CPU_IO_EN_START_W))
            $fatal(1, "CPU_IO_EN_START (%0d) does not fit in %0d bits", CPU_IO_EN_START, COUNTER_WIDTH);
        if (CPU_IO_EN_END   != int'(CPU_IO_EN_END_W))
            $fatal(1, "CPU_IO_EN_END (%0d) does not fit in %0d bits", CPU_IO_EN_END, COUNTER_WIDTH);
        if (CPU_BUS_OWN_START < SPI_2 * ARBITER_SLOT_CYCLES + WB_RAM_ACTIVE_MAX_CYCLES)
            $fatal(1, "CPU_BUS_OWN_START (%0d) encroaches on SPI_2 active budget (%0d)",
                CPU_BUS_OWN_START, SPI_2 * ARBITER_SLOT_CYCLES + WB_RAM_ACTIVE_MAX_CYCLES);
        if (!(CPU_BUS_OWN_START < CPU_BE_START && CPU_BE_END < CPU_BUS_OWN_END && CPU_BUS_OWN_END < CPU_END))
            $fatal(1, "CPU bus-ownership turnaround out of range: BUS_OWN_START=%0d BE_START=%0d BE_END=%0d BUS_OWN_END=%0d CPU_END=%0d",
                CPU_BUS_OWN_START, CPU_BE_START, CPU_BE_END, CPU_BUS_OWN_END, CPU_END);
        if (!(CPU_IO_EN_START < CPU_IO_EN_END))
            $fatal(1, "CPU_IO_EN window out of order: START=%0d END=%0d", CPU_IO_EN_START, CPU_IO_EN_END);
        if (CPU_IO_EN_START + BUS_OUT_REG_CYCLES + CYCLES_IOTX > CPU_PHI_START)
            $fatal(1, "Registered I/O enable start (%0d) violates IO_tSETUP before PHI2 (%0d)",
                CPU_IO_EN_START + BUS_OUT_REG_CYCLES, CPU_PHI_START);
        if (CPU_IO_EN_END + BUS_OUT_REG_CYCLES > CPU_BE_END - CYCLES_IOTX_HZ)
            $fatal(1, "Registered I/O enable end (%0d) violates IOTX_tPHZ before BE end (%0d)",
                CPU_IO_EN_END + BUS_OUT_REG_CYCLES, CPU_BE_END);

        // PHI2 pulse width high must meet minimum (tPWH)
        if ((CPU_PHI_END - CPU_PHI_START) * NS_PER_CYCLE < CPU_tPWH)
            $fatal(1, "PHI2 high time %.1fns violates tPWH >= %0dns",
                (CPU_PHI_END - CPU_PHI_START) * NS_PER_CYCLE, CPU_tPWH);

        // BE must be asserted long enough before PHI2 rises for bus to stabilize (tBVD + IO transceiver)
        if ((CPU_PHI_START - CPU_BE_START) * NS_PER_CYCLE < CPU_tBVD + IOTX_t)
            $fatal(1, "BE setup time %.1fns violates tBVD + tIOTX >= %0dns",
                (CPU_PHI_START - CPU_BE_START) * NS_PER_CYCLE, CPU_tBVD + IOTX_t);

        // Address strobe fires one cycle before cpu_addr_i is valid, so require
        // BE to have been asserted long enough that the address will be valid on
        // the next cycle.
        if ((CPU_ADDR_STROBE - CPU_BE_START + 1) * NS_PER_CYCLE < CPU_tBVD + 2 * MAX_TRACE_DELAY_NS)
            $fatal(1, "Address strobe setup %.1fns violates tBVD + trace >= %0dns",
                (CPU_ADDR_STROBE - CPU_BE_START + 1) * NS_PER_CYCLE,
                CPU_tBVD + 2 * MAX_TRACE_DELAY_NS);

        // The physical CPU and IO devices require the bus to remain stable
        // after external PHI2 falls.
        if ((CPU_BE_END - CPU_PHI_END) * NS_PER_CYCLE < BUS_tHOLD)
            $fatal(1, "Bus hold time %.1fns violates tHOLD >= %0dns",
                (CPU_BE_END - CPU_PHI_END) * NS_PER_CYCLE, BUS_tHOLD);

        // Soft cores advance on their falling clock edge, so that edge must
        // follow the external PHI2 hold interval.
        if ((CPU_BE_END - CPU_PHI_END) * NS_PER_CYCLE < IO_tHOLD)
            $fatal(1, "Soft CPU clock delay %.1fns violates IO hold >= %0dns",
                (CPU_BE_END - CPU_PHI_END) * NS_PER_CYCLE, IO_tHOLD);

        // Hold strobe must not fire until the CPU hold requirement has been met.
        if ((CPU_HOLD_STROBE - CPU_PHI_END + 1) * NS_PER_CYCLE < CPU_tDHx)
            $fatal(1, "Hold strobe %.1fns violates tDHx >= %0dns",
                (CPU_HOLD_STROBE - CPU_PHI_END + 1) * NS_PER_CYCLE, CPU_tDHx);

        // Bus must return to high-Z before next arbiter slot (tBVD)
        if ((CPU_END - CPU_BE_END) * NS_PER_CYCLE < CPU_tBVD)
            $fatal(1, "High-Z settling time %.1fns violates tBVD >= %0dns",
                (CPU_END - CPU_BE_END) * NS_PER_CYCLE, CPU_tBVD);

        // Data strobe must occur while PHI2 is high
        if (CPU_DATA_STROBE < CPU_PHI_START || CPU_DATA_STROBE >= CPU_PHI_END)
            $fatal(1, "CPU_DATA_STROBE (%0d) must be in [CPU_PHI_START (%0d), CPU_PHI_END (%0d))",
                CPU_DATA_STROBE, CPU_PHI_START, CPU_PHI_END);

        // Breakpoint detection registers RDY deassertion on the sys_clock_i edge
        // after CPU_DATA_STROBE; it must settle CPU_tPCS + trace before falling PHI2.
        if ((CPU_PHI_END - (CPU_DATA_STROBE + 1)) * NS_PER_CYCLE < CPU_tPCS + 2 * MAX_TRACE_DELAY_NS)
            $fatal(1, "Breakpoint RDY setup %.1fns violates tPCS + 2*trace >= %0dns",
                (CPU_PHI_END - (CPU_DATA_STROBE + 1)) * NS_PER_CYCLE,
                CPU_tPCS + 2 * MAX_TRACE_DELAY_NS);

        // RAM read setup: address out (tBVD + trace) then access time (tAA + trace)
        if ((CPU_DATA_STROBE - CPU_BE_START) * NS_PER_CYCLE < CPU_tBVD + SRAM_tAA + 2 * MAX_TRACE_DELAY_NS)
            $fatal(1, "RAM read setup %.1fns violates tBVD + tAA + 2*trace >= %0dns",
                (CPU_DATA_STROBE - CPU_BE_START) * NS_PER_CYCLE,
                CPU_tBVD + SRAM_tAA + 2 * MAX_TRACE_DELAY_NS);

        // CPU write setup: PHI2 to CPU (trace) + write data delay (tMDS) + data back (trace)
        if ((CPU_DATA_STROBE - CPU_PHI_START) * NS_PER_CYCLE < CPU_tMDS + 2 * MAX_TRACE_DELAY_NS)
            $fatal(1, "CPU write setup %.1fns violates tMDS + 2*trace >= %0dns",
                (CPU_DATA_STROBE - CPU_PHI_START) * NS_PER_CYCLE,
                CPU_tMDS + 2 * MAX_TRACE_DELAY_NS);

        // IO read setup: PHI2 to PIA (trace) + data delay (tCDR) + transceiver prop (tPD) + data back (trace)
        if ((CPU_DATA_STROBE - CPU_PHI_START) * NS_PER_CYCLE < IO_tCDR + IOTX_tPD + 2 * MAX_TRACE_DELAY_NS)
            $fatal(1, "IO read setup %.1fns violates tCDR + tPD + 2*trace >= %0dns",
                (CPU_DATA_STROBE - CPU_PHI_START) * NS_PER_CYCLE,
                IO_tCDR + IOTX_tPD + 2 * MAX_TRACE_DELAY_NS);

        // Nominal pin timing must leave one cycle beyond the SRAM minimums.
        // The fitted paths must prove that pad and board skew fit this margin.
        if ((CPU_WR_END - CPU_WR_START) * NS_PER_CYCLE < SRAM_tWP + NS_PER_CYCLE)
            $fatal(1, "Write pulse %.1fns lacks a cycle of margin over tWP >= %0dns",
                (CPU_WR_END - CPU_WR_START) * NS_PER_CYCLE, SRAM_tWP);

        // Include the output register between the scheduled WE end and pin.
        if ((CPU_WR_END + BUS_OUT_REG_CYCLES - CPU_DATA_STROBE) * NS_PER_CYCLE
            < SRAM_tDW + NS_PER_CYCLE)
            $fatal(1, "Write data setup %.1fns lacks a cycle of margin over tDW >= %0dns",
                (CPU_WR_END + BUS_OUT_REG_CYCLES - CPU_DATA_STROBE) * NS_PER_CYCLE, SRAM_tDW);

        // Address must be valid tAW before end of write (address valid from BE start + tBVD)
        if ((CPU_WR_END - CPU_BE_START) * NS_PER_CYCLE < SRAM_tAW + CPU_tBVD)
            $fatal(1, "Write address setup %.1fns violates tAW + tBVD >= %0dns",
                (CPU_WR_END - CPU_BE_START) * NS_PER_CYCLE, SRAM_tAW + CPU_tBVD);

        // The registered WE pin must release at or before falling PHI2.
        if (CPU_WR_END + BUS_OUT_REG_CYCLES > CPU_PHI_END)
            $fatal(1, "Registered CPU_WR_END (%0d) must be at or before CPU_PHI_END (%0d)",
                CPU_WR_END, CPU_PHI_END);

        // Sequential ordering of bus events
        if (!(CPU_BE_START < CPU_ADDR_STROBE
           && CPU_ADDR_STROBE < CPU_PHI_START
           && CPU_PHI_START < CPU_WR_START
           && CPU_WR_START < CPU_DATA_STROBE
           && CPU_DATA_STROBE < CPU_WR_END
           && CPU_WR_END < CPU_PHI_END
           && CPU_PHI_END <= CPU_HOLD_STROBE
           && CPU_HOLD_STROBE < CPU_BE_END
           && CPU_BE_END < CPU_END))
            $fatal(1, "CPU timing events out of order: BE_START=%0d ADDR_STROBE=%0d PHI_START=%0d DATA_STROBE=%0d WR_END=%0d PHI_END=%0d HOLD_STROBE=%0d BE_END=%0d CPU_END=%0d",
                CPU_BE_START, CPU_ADDR_STROBE, CPU_PHI_START, CPU_DATA_STROBE, CPU_WR_END, CPU_PHI_END, CPU_HOLD_STROBE, CPU_BE_END, CPU_END);

        // EconoPET.sdc derives exact '-edges' waveforms from these arbiter
        // cycle labels. STA cannot read these localparams, so a datasheet
        // constant change would silently invalidate the clock model. The SDC
        // helper separately accounts for cycle_count's initial phase.
        // timing_6809 registers E off cpu_clock_o / cpu_hold_strobe_o and Q
        // off cpu_addr_strobe_pre_o / falling cpu_clock_o, so both lag their
        // source by one cycle.
        if (CPU_PHI_START != 53 || CPU_BE_END != 61)
            $fatal(1, "EconoPET.sdc cpu_phi arbiter cycles {53 61} are stale: PHI_START=%0d BE_END=%0d",
                CPU_PHI_START, CPU_BE_END);
        if (CPU_PHI_START + 1 != 54 || CPU_HOLD_STROBE + 1 != 61)
            $fatal(1, "EconoPET.sdc e6809 arbiter cycles {54 61} are stale: PHI_START+1=%0d HOLD_STROBE+1=%0d",
                CPU_PHI_START + 1, CPU_HOLD_STROBE + 1);
        if (CPU_ADDR_STROBE + 1 != 51 || CPU_PHI_END + 1 != 60)
            $fatal(1, "EconoPET.sdc q6809 arbiter cycles {51 60} are stale: ADDR_STROBE+1=%0d PHI_END+1=%0d",
                CPU_ADDR_STROBE + 1, CPU_PHI_END + 1);
        if (CPU_DATA_STROBE + 1 != 57)
            $fatal(1, "EconoPET.sdc cpu_rdata_q arbiter cycle 57 is stale: DATA_STROBE+1=%0d",
                CPU_DATA_STROBE + 1);
    end

    // Physical BE must only assert when bus ownership belongs to the CPU.
    always_ff @(posedge sys_clock_i) begin
        if (cpu_phys_be_o && bus_owner_pre_o != OWNER_CPU)
            $fatal(1, "Physical BE asserted outside OWNER_CPU");
    end
    // synthesis on
endmodule
