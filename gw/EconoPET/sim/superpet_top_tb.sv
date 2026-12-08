// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`include "./sim/tb.svh"

import common_pkg::*;

// Standalone end-to-end smoke test for the SuperPET 6809 side.
//
// Deliberately does not reuse mock_system.sv/mock_cpu.sv (which drive the
// physical-6502 bus role via the m6502 soft core) -- in 6809 mode, the
// physical CPU is permanently tri-stated and the mc6809 core inside 'top'
// is the only active bus master, so there is nothing for a mock 6502 to
// drive. Instead this wires 'top' directly to mock_sram (a real,
// timing-accurate AS6C1008 model) and the SPI1 driver, mirroring
// mock_system.sv's non-CPU wiring.
module superpet_top_tb;
    // Phase 2 (below) validates full 16-bank $9000 switching. SRAM A12-A14
    // come from the shared bus (no dedicated FPGA pins), which main.sv
    // drives with the bank-translated address during the CPU window; the
    // ram_addr concatenation below mirrors that PCB wiring.

    bit sys_clock;
    clock_gen #(SYS_CLOCK_MHZ) sys_clock_gen (.clock_o(sys_clock));
    initial sys_clock_gen.start;

    logic [CPU_ADDR_WIDTH-1:0] bus_addr;
    wire  [DATA_WIDTH-1:0]     bus_data;
    logic bus_we_n;

    // Model the measured CRTC pad-feedback path exceeding one 15.625 ns cycle.
    localparam time CRTC_FEEDBACK_DELAY = 25;
    wire [DATA_WIDTH-1:0] delayed_crtc_data;
    assign #(CRTC_FEEDBACK_DELAY) delayed_crtc_data = bus_data;
    wire [DATA_WIDTH-1:0] cpu_input_data =
        top.main.dec_crtc_en && top.main.cpu_we ? delayed_crtc_data : bus_data;

    logic [DATA_WIDTH-1:0] bus_data_mux;
    logic                  bus_data_mux_oe;

    assign bus_data = bus_data_mux_oe ? bus_data_mux : {DATA_WIDTH{1'bz}};

    // Reset is a wire-OR net: the FPGA can assert it (top_reset_n/oe), and we
    // provide the external/manual side, exactly like mock_system.sv.
    bit   manual_reset_n = 1'b1;
    logic cpu_reset_n;
    logic top_reset_n;
    logic top_reset_n_oe;
    assign cpu_reset_n = top_reset_n_oe ? top_reset_n : manual_reset_n;

    logic cpu_be;
    logic cpu_clock;

    int e_high_cycles = 0;
    int q_high_cycles = 0;

    // Pausing may skip whole 6809 bus cycles, but an active E/Q pulse must finish at full width.
    always @(negedge sys_clock) begin
        // Capture-time qualification must preserve the original consumer phase.
        `assert_equal(top.main.cpu_data_strobe,
                      (top.main.timing_data_strobe_q && top.main.cpu_be))
        if (top.main.cpu_is_6809 && top.main.wb_io_reserve) begin
            `assert_equal(top.main.cpu_be, 1'b0)
            `assert_equal(top.main.cpu_addr_strobe_pre, 1'b0)
            `assert_equal(top.main.cpu_wr_en_pre, 1'b0)
        end
        if (top.main.cpu6809_e) e_high_cycles++;
        else if (e_high_cycles != 0) begin
            `assert_equal(e_high_cycles, (top.main.timing.CPU_HOLD_STROBE - top.main.timing.CPU_PHI_START))
            e_high_cycles = 0;
        end
        if (top.main.cpu6809_q) q_high_cycles++;
        else if (q_high_cycles != 0) begin
            `assert_equal(q_high_cycles, (top.main.timing.CPU_WR_END + 1 - top.main.timing.CPU_ADDR_STROBE))
            q_high_cycles = 0;
        end
    end

    logic [CPU_ADDR_WIDTH-1:0] top_addr;
    logic [CPU_ADDR_WIDTH-1:0] top_addr_oe;
    logic [DATA_WIDTH-1:0] top_data;
    logic [DATA_WIDTH-1:0] top_data_oe;
    logic top_we_n;
    logic top_we_n_oe;

    logic ram_addr_a10_o, ram_addr_a11_o, ram_addr_a15_o, ram_addr_a16_o;
    logic ram_oe_n_o, ram_we_n_o;
    logic io_oe_n, pia1_cs_n, pia2_cs_n, via_cs_n;

    logic spi_sck, spi_cs_n, spi_pico, spi_poci, spi_stall;
    logic [7:0] spi_rx_data;

    top top (
        .sys_clock_i(sys_clock),

        .cpu_be_o(cpu_be),
        .cpu_ready_i(1'b1),
        .cpu_ready_o(),
        .cpu_ready_oe(),
        .cpu_reset_n_i(cpu_reset_n),
        .cpu_reset_n_o(top_reset_n),
        .cpu_reset_n_oe(top_reset_n_oe),
        .cpu_clock_o(cpu_clock),
        // Tied off, not fed from bus_addr: no physical CPU exists in this
        // bench, and the feedback (cpu_addr_o -> bus -> cpu_addr_i ->
        // active_cpu_addr mux) is a false combinational loop.
        .cpu_addr_i ({CPU_ADDR_WIDTH{1'b0}}),
        .cpu_addr_o (top_addr),
        .cpu_addr_oe(top_addr_oe),
        .cpu_data_i (cpu_input_data),
        .cpu_data_o (top_data),
        .cpu_data_oe(top_data_oe),
        .cpu_we_n_i (1'b1),      // Physical CPU off-bus in 6809 mode
        .cpu_we_n_o (top_we_n),
        .cpu_we_n_oe(top_we_n_oe),

        // No physical CPU: tie the interrupt pads inactive. Left unconnected
        // these read 0 under Verilator, asserting IRQ to the soft core forever.
        .cpu_irq_n_i(1'b1),
        .cpu_nmi_n_i(1'b1),
        .cpu_sync_i(1'b0),

        .ram_addr_a10_o(ram_addr_a10_o),
        .ram_addr_a11_o(ram_addr_a11_o),
        .ram_addr_a15_o(ram_addr_a15_o),
        .ram_addr_a16_o(ram_addr_a16_o),
        .ram_oe_n_o(ram_oe_n_o),
        .ram_we_n_o(ram_we_n_o),

        .io_oe_n_o(io_oe_n),
        .pia1_cs_n_o(pia1_cs_n),
        .pia2_cs_n_o(pia2_cs_n),
        .via_cs_n_o(via_cs_n),

        .spi0_cs_ni (spi_cs_n),
        .spi0_sck_i (spi_sck),
        .spi0_sd_i  (spi_pico),
        .spi0_sd_o  (spi_poci),
        .spi_stall_o(spi_stall),

        .text_mode_i(1'b0),

        .config_crt_i(1'b0),
        .config_keyboard_i(1'b0)
    );

    wire [RAM_ADDR_WIDTH-1:0] ram_addr = {
        ram_addr_a16_o,
        ram_addr_a15_o,
        bus_addr[14],
        bus_addr[13],
        bus_addr[12],
        ram_addr_a11_o,
        ram_addr_a10_o,
        bus_addr[9:0]
    };

    // mock_sram drives its read data through mock_bus's mux via an explicit
    // output enable rather than a tri-stated data_io (see docs/dev/verilator.md).
    logic [DATA_WIDTH-1:0] ram_data;
    logic                  ram_data_oe;

    mock_sram mock_sram (
        .addr_i(ram_addr),
        .data_i(bus_data),
        .data_o(ram_data),
        .data_oe_o(ram_data_oe),
        .ce_ni(1'b0),
        .oe_ni(ram_oe_n_o),
        .we_ni(ram_we_n_o)
    );

    mock_bus mock_bus (
        .clock_i(sys_clock),
        .cpu_clock_i(cpu_clock),
        .guest_slot_i(top.main.timing_cpu_be),

        .top_addr_i(top_addr),
        .top_addr_oe_i(top_addr_oe[0]),
        .top_data_i(top_data),
        .top_data_oe_i(top_data_oe[0]),
        .top_we_n_i(top_we_n),
        .top_we_n_oe_i(top_we_n_oe),

        // No mock_cpu in this testbench -- physical CPU role is inactive.
        .cpu_be_i(1'b0),
        .cpu_addr_i({CPU_ADDR_WIDTH{1'b0}}),
        .cpu_data_i({DATA_WIDTH{1'b0}}),
        .cpu_data_oe_i(1'b0),
        .cpu_we_n_i(1'b1),

        .ram_data_i(ram_data),
        .ram_data_oe_i(ram_data_oe),
        .ram_addr_i(ram_addr),
        .ram_oe_ni(ram_oe_n_o),
        .ram_we_ni(ram_we_n_o),

        .io_data_i(8'h10),
        .io_oe_n_i(io_oe_n),

        .bus_addr_o(bus_addr),
        .bus_data_o(bus_data_mux),
        .bus_data_oe_o(bus_data_mux_oe),
        .bus_we_n_o(bus_we_n)
    );

    mock_io mock_io (
        .phi2_i(cpu_clock),
        .phys_cpu_be_i(cpu_be),
        .io_oe_ni(io_oe_n),
        .pia1_cs_ni(pia1_cs_n),
        .pia2_cs_ni(pia2_cs_n),
        .via_cs_ni(via_cs_n),
        .rs_i(bus_addr[3:0]),
        .we_ni(bus_we_n)
    );

    spi1_driver spi1_driver (
        .clock_i(sys_clock),
        .spi_sck_o(spi_sck),
        .spi_cs_no(spi_cs_n),
        .spi_pico_o(spi_pico),
        .spi_poci_i(spi_poci),
        .spi_stall_i(spi_stall),
        .spi_data_o(spi_rx_data)
    );

    always_ff @(posedge sys_clock) begin
        if (top.main.superpet_flat) begin
            assert(!top.main.acia6551.enable_i)
                else $fatal(1, "ACIA enabled in MMU flat mode");
            assert(!top.main.dongle6702.enable_i)
                else $fatal(1, "6702 enabled in MMU flat mode");
        end
    end

    task static spi_read (output logic [DATA_WIDTH-1:0] data_o);
        spi1_driver.read_next;
        data_o = spi_rx_data;
    endtask

    task static spi_read_at (
        input  logic [WB_ADDR_WIDTH-1:0] addr_i,
        output logic [   DATA_WIDTH-1:0] data_o
    );
        spi1_driver.read_at(addr_i);
        spi_read(data_o);
    endtask

    task static spi_write_at (
        input logic [WB_ADDR_WIDTH-1:0] addr_i,
        input logic [   DATA_WIDTH-1:0] data_i
    );
        spi1_driver.write_at(addr_i, data_i);
    endtask

    // Pause via SPI, preserve all registers, and resume without resetting the core.
    task static halt_resume_test;
        logic [111:0] saved_registers;
        logic [CPU_ADDR_WIDTH-1:0] saved_addr;
        logic [DATA_WIDTH-1:0] saved_data;
        logic [DATA_WIDTH-1:0] result;
        logic [DATA_WIDTH-1:0] saved_counter;
        int wait_cycles;

        // Run INCA / STA $0200 / BRA back, with a nonzero initial accumulator.
        spi_write_at(WB_CPU_ADDR, REG_CPU_RESET_MASK);
        spi_write_at(common_pkg::wb_ram_addr(17'h00300), 8'h86);
        spi_write_at(common_pkg::wb_ram_addr(17'h00301), 8'h42);
        spi_write_at(common_pkg::wb_ram_addr(17'h00302), 8'h4c);
        spi_write_at(common_pkg::wb_ram_addr(17'h00303), 8'hb7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00304), 8'h02);
        spi_write_at(common_pkg::wb_ram_addr(17'h00305), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h00306), 8'h20);
        spi_write_at(common_pkg::wb_ram_addr(17'h00307), 8'hfa);
        spi_write_at(WB_CPU_ADDR, REG_CPU_READY_MASK);
        repeat (32) @(negedge cpu_clock);

        for (int phase = 0; phase < 64; phase++) begin
            // Sweep the READY-clear request through every sys_clock phase.
            repeat (phase) @(negedge sys_clock);
            // Change READY through Wishbone, which admits writes only in SPI slots.
            spi_write_at(WB_CPU_ADDR, 8'h00);
            wait_cycles = 0;
            while (!top.main.cpu6809_halted && wait_cycles < 128) begin
                @(negedge sys_clock);
                wait_cycles++;
            end
            `assert_equal(top.main.cpu6809_halted, 1'b1)
            `assert_equal(cpu_reset_n, 1'b1)
            saved_registers = top.main.mc6809_regdata;
            saved_addr = top.main.mc6809_addr;
            saved_data = top.main.cpu_rdata_q;
            saved_counter = mock_sram.mem[17'h00200];
            repeat (128) begin
                @(negedge sys_clock);
                `assert_equal(top.main.cpu6809_e, 1'b0)
                `assert_equal(top.main.cpu6809_q, 1'b0)
                `assert_equal(top.main.cpu_be, 1'b0)
                `assert_equal(top.main.cpu6809_wr_en_pre, 1'b0)
                `assert_exact_equal(top.main.mc6809_regdata, saved_registers)
                `assert_equal(mock_sram.mem[17'h00200], saved_counter)
            end

            // Memory and physical PIA/VIA access must not alter the paused CPU.
            spi_write_at(common_pkg::wb_ram_addr(17'h00201), 8'(phase));
            spi_write_at(common_pkg::wb_io_addr(7'h10), 8'h09);
            spi_read_at(common_pkg::wb_io_addr(7'h12), result);
            `assert_equal(result, 8'h10)
            `assert_exact_equal(top.main.mc6809_regdata, saved_registers)
            `assert_equal(top.main.mc6809_addr, saved_addr)
            `assert_exact_equal(top.main.cpu_rdata_q, saved_data)
            `assert_equal(mock_sram.mem[17'h00200], saved_counter)

            // READY resumes the loop rather than restarting it at the reset vector.
            spi_write_at(WB_CPU_ADDR, REG_CPU_READY_MASK);
            repeat (32) @(negedge cpu_clock);
            `assert_equal(cpu_reset_n, 1'b1)
            `assert_compare(mock_sram.mem[17'h00200], !=, saved_counter)
        end

        // Halt just after a VIA write so the IEEE snoop retains a write snapshot.
        spi_write_at(WB_CPU_ADDR, REG_CPU_RESET_MASK);
        spi_write_at(common_pkg::wb_ram_addr(17'h00300), 8'h86);
        spi_write_at(common_pkg::wb_ram_addr(17'h00301), 8'h5a);
        spi_write_at(common_pkg::wb_ram_addr(17'h00302), 8'hb7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00303), 8'he8);
        spi_write_at(common_pkg::wb_ram_addr(17'h00304), 8'h40);
        spi_write_at(common_pkg::wb_ram_addr(17'h00305), 8'h20);
        spi_write_at(common_pkg::wb_ram_addr(17'h00306), 8'hfb);
        spi_write_at(WB_CPU_ADDR, REG_CPU_READY_MASK);
        wait_cycles = 0;
        while (!(top.main.cpu_wr_en_pre && top.main.mc6809_addr == 16'he840)
               && wait_cycles < 128 * 64) begin
            @(negedge sys_clock);
            wait_cycles++;
        end
        `assert_equal(top.main.mc6809_addr, 16'he840)
        `assert_equal(top.main.cpu_wr_en_pre, 1'b1)
        spi_write_at(WB_CPU_ADDR, 8'h00);
        repeat (128) @(negedge sys_clock);
        `assert_equal(top.main.cpu6809_halted, 1'b1)
        `assert_equal(top.main.ieee.via_orb, 8'h5a)

        // Raw bus strobes and bridge data must not replay the retained CPU write.
        spi_read_at(common_pkg::wb_io_addr(7'h12), result);
        `assert_equal(result, 8'h10)
        `assert_equal(top.main.ieee.via_orb, 8'h5a)
        saved_registers = top.main.mc6809_regdata;
        repeat (128) @(negedge sys_clock);
        `assert_equal(top.main.ieee.via_orb, 8'h5a)
        `assert_exact_equal(top.main.mc6809_regdata, saved_registers)

        // SYNC and CWAI must pause even though nHALT waits for instruction fetch.
        for (int wait_instruction = 0; wait_instruction < 2; wait_instruction++) begin
            spi_write_at(WB_CPU_ADDR, REG_CPU_RESET_MASK);
            spi_write_at(common_pkg::wb_ram_addr(17'h00300), 8'h10);
            spi_write_at(common_pkg::wb_ram_addr(17'h00301), 8'hce);
            spi_write_at(common_pkg::wb_ram_addr(17'h00302), 8'h08);
            spi_write_at(common_pkg::wb_ram_addr(17'h00303), 8'h00);
            spi_write_at(common_pkg::wb_ram_addr(17'h00304), wait_instruction == 0 ? 8'h13 : 8'h3c);
            spi_write_at(common_pkg::wb_ram_addr(17'h00305), 8'hff);
            spi_write_at(WB_CPU_ADDR, REG_CPU_READY_MASK);
            // Observe the actual wait state, not a fixed instruction budget.
            wait_cycles = 0;
            while (top.main.mc6809.core.CpuState !=
                   (wait_instruction == 0 ? top.main.mc6809.core.CPUSTATE_SYNC :
                                            top.main.mc6809.core.CPUSTATE_CWAI_POST)
                   && wait_cycles < 128 * 64) begin
                @(negedge sys_clock);
                wait_cycles++;
            end
            `assert_equal(top.main.mc6809.core.CpuState,
                (wait_instruction == 0 ? top.main.mc6809.core.CPUSTATE_SYNC :
                                         top.main.mc6809.core.CPUSTATE_CWAI_POST))
            spi_write_at(WB_CPU_ADDR, 8'h00);
            repeat (128) @(negedge sys_clock);
            `assert_equal(top.main.cpu6809_halted, 1'b1)
            saved_registers = top.main.mc6809_regdata;
            spi_write_at(common_pkg::wb_io_addr(7'h40), 8'ha5);
            `assert_exact_equal(top.main.mc6809_regdata, saved_registers)
            spi_write_at(WB_CPU_ADDR, REG_CPU_READY_MASK);
            repeat (16) @(negedge cpu_clock);
            `assert_equal(top.main.cpu6809_halted, 1'b0)
        end
        spi_write_at(WB_CPU_ADDR, REG_CPU_RESET_MASK);
        // Reset requires E/Q edges, but bridge traffic must still own the bus alone.
        spi_write_at(common_pkg::wb_io_addr(7'h10), 8'h09);
        spi_read_at(common_pkg::wb_io_addr(7'h12), result);
        `assert_equal(result, 8'h10)
        `assert_equal(cpu_reset_n, 1'b0)
        `assert_equal(top.main.cpu6809_halted, 1'b0)
    endtask

    // Exercise Waterloo geometry writes through the real core and arbiter with slow pad feedback.
    task static crtc_feedback_test;
        localparam logic [16:0] PROGRAM_ADDR = 17'h00400;
        localparam logic [31:0] REGISTERS = {
            8'(CRTC_R6_V_DISPLAYED), 8'(CRTC_R9_MAX_SCAN_LINE),
            8'(CRTC_R12_START_ADDR_HI), 8'(CRTC_R13_START_ADDR_LO)};
        localparam logic [31:0] VALUES = {8'd25, 8'd7, 8'h10, 8'h00};
        logic [79:0] instruction;
        logic [7:0] register_index, value;
        logic [7:0] observed;

        // Load immediate register-selection and data stores, then stop in a self-loop.
        spi_write_at(WB_CPU_ADDR, REG_CPU_RESET_MASK);
        for (int r = 0; r < 4; r++) begin
            register_index = REGISTERS[(3 - r) * 8 +: 8];
            value = VALUES[(3 - r) * 8 +: 8];
            instruction = {8'h86, register_index, 8'hb7, 8'he8, 8'h80,
                           8'h86, value, 8'hb7, 8'he8, 8'h81};
            for (int b = 0; b < 10; b++)
                spi_write_at(common_pkg::wb_ram_addr(PROGRAM_ADDR + r * 10 + b),
                             instruction[(9 - b) * 8 +: 8]);
        end
        spi_write_at(common_pkg::wb_ram_addr(PROGRAM_ADDR + 40), 8'h20);
        spi_write_at(common_pkg::wb_ram_addr(PROGRAM_ADDR + 41), 8'hfe);
        spi_write_at(common_pkg::wb_ram_addr(17'h0fffe), PROGRAM_ADDR[15:8]);
        spi_write_at(common_pkg::wb_ram_addr(17'h0ffff), PROGRAM_ADDR[7:0]);

        // Poison each register before repeated resets so skipped writes cannot pass.
        repeat (3) begin
            spi_write_at(WB_CPU_ADDR, REG_CPU_RESET_MASK);
            for (int r = 0; r < 4; r++) begin
                register_index = REGISTERS[(3 - r) * 8 +: 8];
                value = VALUES[(3 - r) * 8 +: 8];
                spi_write_at(common_pkg::wb_crtc_addr(register_index), ~value);
            end
            spi_write_at(WB_CPU_ADDR, REG_CPU_READY_MASK);
            #200000;
            for (int r = 0; r < 4; r++) begin
                register_index = REGISTERS[(3 - r) * 8 +: 8];
                value = VALUES[(3 - r) * 8 +: 8];
                spi_read_at(common_pkg::wb_crtc_addr(register_index), observed);
                `assert_equal(observed, value);
            end
        end
    endtask

    task static run;
        logic [DATA_WIDTH-1:0] dout;

        $display("[%t] BEGIN SuperPET 6809 smoke test", $time);
        spi1_driver.reset;

        // Small 6809 test program at $0300:
        //   $0300: 86 42        LDA #$42
        //   $0302: B7 02 00     STA $0200
        //   $0305: 20 FE        BRA $0305 (infinite self-loop)
        $display("[%t]   Loading test program at $0300", $time);
        spi_write_at(common_pkg::wb_ram_addr(17'h00300), 8'h86);
        spi_write_at(common_pkg::wb_ram_addr(17'h00301), 8'h42);
        spi_write_at(common_pkg::wb_ram_addr(17'h00302), 8'hB7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00303), 8'h02);
        spi_write_at(common_pkg::wb_ram_addr(17'h00304), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h00305), 8'h20);
        spi_write_at(common_pkg::wb_ram_addr(17'h00306), 8'hFE);

        // Poison the target location.
        spi_write_at(common_pkg::wb_ram_addr(17'h00200), 8'h00);

        // MC6809 reset vector is at $FFFE/$FFFF (not $FFFC/$FFFD like 6502).
        $display("[%t]   Writing 6809 reset vector -> $0300", $time);
        spi_write_at(common_pkg::wb_ram_addr(17'h0FFFE), 8'h03);
        spi_write_at(common_pkg::wb_ram_addr(17'h0FFFF), 8'h00);

        // Select the soft 6809 (the power-on default is the physical CPU).
        $display("[%t]   Selecting soft 6809 (REG_CPU_SEL=%0d)", $time, CPU_SEL_SOFT_6809);
        spi_write_at(common_pkg::wb_reg_addr(REG_CPU_SEL), 8'(CPU_SEL_SOFT_6809));

        // REG_CPU defaults to reset-asserted at power-on (register_file.sv);
        // the FPGA actively holds cpu_reset_n_i low via cpu_reset_n_oe until
        // this is cleared -- overriding manual_reset_n entirely. Must clear
        // it via SPI, same as top_tb.sv's own cpu reset sequencing.
        $display("[%t]   Releasing reset via REG_CPU", $time);
        spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);

        // Budget generously for reset sync + 3 instructions.
        $display("[%t]   Waiting for program to execute", $time);
        #200000;

        // Peek RAM directly first -- race-free, sidesteps any SPI/CPU-slot
        // boundary timing in the read-back path itself.
        $display("[%t]   RAM[$0200] (direct peek) = $%02x (expect $42)", $time, mock_sram.mem[17'h00200]);
        `assert_equal(mock_sram.mem[17'h00200], 8'h42);

        spi_read_at(common_pkg::wb_ram_addr(17'h00200), dout);
        $display("[%t]   RAM[$0200] (SPI read) = $%02x (expect $42)", $time, dout);
        `assert_equal(dout, 8'h42);
        halt_resume_test;

        // --- Phase 2: SuperPET $9000-$9FFF bank switching ---
        // Reproduces TEST.BANKS' first failing case. The program does not
        // touch $EFF8 because the physical RAM R/W switch is in WRITE.
        //
        //   $0300: 86 0F        LDA #$0F        ; select bank 15
        //   $0302: B7 EF FC     STA $EFFC
        //   $0305: 86 00        LDA #$00
        //   $0307: B7 90 00     STA $9000       ; bank 15 must be writable
        //   $030A: 86 00        LDA #$00        ; select bank 0
        //   $030C: B7 EF FC     STA $EFFC
        //   $030F: 86 55        LDA #$55
        //   $0311: B7 90 00     STA $9000
        //   $0314: 86 0F        LDA #$0F        ; select bank 15 again
        //   $0316: B7 EF FC     STA $EFFC
        //   $0319: B6 90 00     LDA $9000       ; must still contain $00
        //   $031C: B7 02 00     STA $0200
        //   $031F: 20 FE        BRA $031F
        $display("[%t]   Phase 2: TEST.BANKS bank-15 latch sequence", $time);
        spi_write_at(common_pkg::wb_ram_addr(17'h00300), 8'h86);
        spi_write_at(common_pkg::wb_ram_addr(17'h00301), 8'h0F);
        spi_write_at(common_pkg::wb_ram_addr(17'h00302), 8'hB7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00303), 8'hEF);
        spi_write_at(common_pkg::wb_ram_addr(17'h00304), 8'hFC);
        spi_write_at(common_pkg::wb_ram_addr(17'h00305), 8'h86);
        spi_write_at(common_pkg::wb_ram_addr(17'h00306), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h00307), 8'hB7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00308), 8'h90);
        spi_write_at(common_pkg::wb_ram_addr(17'h00309), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h0030A), 8'h86);
        spi_write_at(common_pkg::wb_ram_addr(17'h0030B), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h0030C), 8'hB7);
        spi_write_at(common_pkg::wb_ram_addr(17'h0030D), 8'hEF);
        spi_write_at(common_pkg::wb_ram_addr(17'h0030E), 8'hFC);
        spi_write_at(common_pkg::wb_ram_addr(17'h0030F), 8'h86);
        spi_write_at(common_pkg::wb_ram_addr(17'h00310), 8'h55);
        spi_write_at(common_pkg::wb_ram_addr(17'h00311), 8'hB7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00312), 8'h90);
        spi_write_at(common_pkg::wb_ram_addr(17'h00313), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h00314), 8'h86);
        spi_write_at(common_pkg::wb_ram_addr(17'h00315), 8'h0F);
        spi_write_at(common_pkg::wb_ram_addr(17'h00316), 8'hB7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00317), 8'hEF);
        spi_write_at(common_pkg::wb_ram_addr(17'h00318), 8'hFC);
        spi_write_at(common_pkg::wb_ram_addr(17'h00319), 8'hB6);
        spi_write_at(common_pkg::wb_ram_addr(17'h0031A), 8'h90);
        spi_write_at(common_pkg::wb_ram_addr(17'h0031B), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h0031C), 8'hB7);
        spi_write_at(common_pkg::wb_ram_addr(17'h0031D), 8'h02);
        spi_write_at(common_pkg::wb_ram_addr(17'h0031E), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h0031F), 8'h20);
        spi_write_at(common_pkg::wb_ram_addr(17'h00320), 8'hFE);

        spi_write_at(common_pkg::wb_ram_addr(17'h00200), 8'h00);  // poison
        spi_write_at(common_pkg::wb_ram_addr(17'h1F000), 8'h55);  // failed-write sentinel

        $display("[%t]   Re-asserting and releasing reset for phase 2", $time);
        spi_write_at(common_pkg::wb_reg_addr(REG_CPU), 8'b0000_0010);
        #20000;
        spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);

        #800000;

        $display("[%t]   RAM[$0200] (direct peek) = $%02x (expect $00)", $time, mock_sram.mem[17'h00200]);
        `assert_equal(mock_sram.mem[17'h00200], 8'h00);
        `assert_equal(mock_sram.mem[17'h10000], 8'h55);
        `assert_equal(mock_sram.mem[17'h1F000], 8'h00);

        // --- Phase 3: Super-OS/9 flat-mode SYNC exit ---
        // FIRQ remains masked after reset, so the MMU request wakes SYNC
        // without taking the vector.
        //
        // Main RAM:
        //   $0300: 12 12        NOP / NOP
        //   $0302: C6 40        LDB #$40       ; enter flat mode
        //   $0304: F7 EF FC     STB $EFFC
        //   $030D: C6 40        LDB #$40       ; re-enter flat mode
        //   $030F: F7 EF FC     STB $EFFC
        //   $0316: B7 02 00     STA $0200      ; store flat $EFFC readback
        //   $0319: 20 FE        BRA $0319
        //
        // Expansion RAM:
        //   $0307: C6 AA        LDB #$AA
        //   $0309: F7 EF FC     STB $EFFC       ; must be an expansion-RAM write
        //   $030C: 13           SYNC            ; return to banked mode
        //   $0312: B6 EF FC     LDA $EFFC       ; must still read $AA after re-entry
        //   $0315: 13           SYNC            ; return to banked mode
        //
        // FIRQ vector:
        //   $0400: 86 EE        LDA #$EE        ; unexpected FIRQ handler
        //   $0402: B7 02 00     STA $0200
        //   $0405: 20 FE        BRA $0405
        $display("[%t]   Phase 3: flat-mode SYNC exit", $time);
        spi_write_at(common_pkg::wb_ram_addr(17'h00300), 8'h12);
        spi_write_at(common_pkg::wb_ram_addr(17'h00301), 8'h12);
        spi_write_at(common_pkg::wb_ram_addr(17'h00302), 8'hC6);
        spi_write_at(common_pkg::wb_ram_addr(17'h00303), 8'h40);
        spi_write_at(common_pkg::wb_ram_addr(17'h00304), 8'hF7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00305), 8'hEF);
        spi_write_at(common_pkg::wb_ram_addr(17'h00306), 8'hFC);
        spi_write_at(common_pkg::wb_ram_addr(17'h0030D), 8'hC6);
        spi_write_at(common_pkg::wb_ram_addr(17'h0030E), 8'h40);
        spi_write_at(common_pkg::wb_ram_addr(17'h0030F), 8'hF7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00310), 8'hEF);
        spi_write_at(common_pkg::wb_ram_addr(17'h00311), 8'hFC);
        spi_write_at(common_pkg::wb_ram_addr(17'h00316), 8'hB7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00317), 8'h02);
        spi_write_at(common_pkg::wb_ram_addr(17'h00318), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h00319), 8'h20);
        spi_write_at(common_pkg::wb_ram_addr(17'h0031A), 8'hFE);
        spi_write_at(common_pkg::wb_ram_addr(17'h10307), 8'hC6);
        spi_write_at(common_pkg::wb_ram_addr(17'h10308), 8'hAA);
        spi_write_at(common_pkg::wb_ram_addr(17'h10309), 8'hF7);
        spi_write_at(common_pkg::wb_ram_addr(17'h1030A), 8'hEF);
        spi_write_at(common_pkg::wb_ram_addr(17'h1030B), 8'hFC);
        spi_write_at(common_pkg::wb_ram_addr(17'h1030C), 8'h13);
        spi_write_at(common_pkg::wb_ram_addr(17'h10312), 8'hB6);
        spi_write_at(common_pkg::wb_ram_addr(17'h10313), 8'hEF);
        spi_write_at(common_pkg::wb_ram_addr(17'h10314), 8'hFC);
        spi_write_at(common_pkg::wb_ram_addr(17'h10315), 8'h13);

        spi_write_at(common_pkg::wb_ram_addr(17'h00400), 8'h86);
        spi_write_at(common_pkg::wb_ram_addr(17'h00401), 8'hEE);
        spi_write_at(common_pkg::wb_ram_addr(17'h00402), 8'hB7);
        spi_write_at(common_pkg::wb_ram_addr(17'h00403), 8'h02);
        spi_write_at(common_pkg::wb_ram_addr(17'h00404), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h00405), 8'h20);
        spi_write_at(common_pkg::wb_ram_addr(17'h00406), 8'hFE);

        spi_write_at(common_pkg::wb_ram_addr(17'h0FFF6), 8'h04);
        spi_write_at(common_pkg::wb_ram_addr(17'h0FFF7), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h0FFFE), 8'h03);
        spi_write_at(common_pkg::wb_ram_addr(17'h0FFFF), 8'h00);
        spi_write_at(common_pkg::wb_ram_addr(17'h00200), 8'h00);

        $display("[%t]   Re-asserting and releasing reset for phase 3", $time);
        spi_write_at(common_pkg::wb_reg_addr(REG_CPU), 8'b0000_0010);
        #20000;
        spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);

        #800000;

        $display("[%t]   RAM[$0200] (direct peek) = $%02x (expect $AA)", $time, mock_sram.mem[17'h00200]);
        `assert_equal(mock_sram.mem[17'h00200], 8'hAA);
        $display("[%t]   expansion RAM[$EFFC] = $%02x (expect $AA)", $time, mock_sram.mem[17'h1EFFC]);
        `assert_equal(mock_sram.mem[17'h1EFFC], 8'hAA);

        crtc_feedback_test;
        $display("[%t] END SuperPET 6809 smoke test", $time);
    endtask

    `TB_INIT
endmodule
