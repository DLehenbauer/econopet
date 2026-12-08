// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

`include "./sim/tb.svh"

import common_pkg::*;

module top_tb;
    logic cpu_clock;
    logic cpu_reset_n;
    logic cpu_ready;
    logic fixture_audio_det = 1'b0;

    system audio_fixture (
        .sys_clock_i(1'b0),
        .audio_det_i(fixture_audio_det)
    );

    mock_system mock_system (
        .cpu_clock_o(cpu_clock),
        .cpu_reset_n_o(cpu_reset_n),
        .cpu_ready_o(cpu_ready)
    );

    task static future_gpio_test;
        `assert_equal(mock_system.top.spi1_sdo_o, 1'b0);
        `assert_equal(mock_system.top.spi1_sdo_oe, 1'b0);
        `assert_equal(mock_system.top.i2c0_scl_oe, 1'b0);
        `assert_equal(mock_system.top.i2c0_sda_oe, 1'b0);
        `assert_equal(mock_system.top.i2c1_scl_oe, 1'b0);
        `assert_equal(mock_system.top.i2c1_sda_oe, 1'b0);
        `assert_equal(mock_system.top.mcu_cec_oe, 1'b0);
    endtask

    // Normalize both physical jack-detect levels at the production boundary.
    task static audio_detect_test;
        mock_system.audio_det_n = 1'b1;
        #1;
        `assert_equal(mock_system.top.main.audio_det_i, 1'b0);
        mock_system.audio_det_n = 1'b0;
        #1;
        `assert_equal(mock_system.top.main.audio_det_i, 1'b1);
        mock_system.audio_det_n = 1'b1;
        // Check the simulator's active-high fixture input through both boundaries.
        fixture_audio_det = 1'b0;
        #1;
        `assert_equal(audio_fixture.top.audio_det_n_i, 1'b1);
        `assert_equal(audio_fixture.top.main.audio_det_i, 1'b0);
        fixture_audio_det = 1'b1;
        #1;
        `assert_equal(audio_fixture.top.audio_det_n_i, 1'b0);
        `assert_equal(audio_fixture.top.main.audio_det_i, 1'b1);
        fixture_audio_det = 1'b0;
    endtask

    task static test_rw(
        input logic [RAM_ADDR_WIDTH-1:0] addr_i,
        input logic [    DATA_WIDTH-1:0] data_i
    );
        logic [DATA_WIDTH-1:0] dout;
        mock_system.spi_write_at(addr_i, data_i);
        mock_system.spi_read_at(addr_i, dout);
        `assert_equal(dout, data_i);
    endtask

    task static spi_ram_test;
        integer i;
        bit   [WB_ADDR_WIDTH-2:0] addr;        // Constrain to RAM address space $0000-$7FFF
        logic [   DATA_WIDTH-1:0] dout;
        bit   [   DATA_WIDTH-1:0] value;

        $display("[%t] Begin SPI/RAM Test", $time);

        mock_system.spi_read_at(common_pkg::wb_ram_addr(17'h1ffff), dout);

        for (i = 0; i < 10; i = i + 1) begin
            addr = $urandom();
            value = $urandom();
            mock_system.spi_write_at(common_pkg::wb_ram_addr(addr), value);
            mock_system.spi_read_at(common_pkg::wb_ram_addr(addr), dout);
            `assert_equal(dout, value);
        end

        $display("[%t] End SPI/RAM Test", $time);
    endtask

    task static cpu_ram_test;
        integer i;
        bit   [CPU_ADDR_WIDTH-2:0] addr;        // Constrain to RAM address space $0000-$7FFF
        logic [    DATA_WIDTH-1:0] dout;
        bit   [    DATA_WIDTH-1:0] value;

        $display("[%t] Begin CPU/RAM Test", $time);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);

        for (i = 0; i < 10; i = i + 1) begin
            addr = $urandom();
            value = $urandom();
            mock_system.cpu_write({ 1'b0, addr }, value);
            mock_system.cpu_read({ 1'b0, addr }, dout);
            `assert_equal(dout, value);
        end

        $display("[%t] End CPU/RAM Test", $time);
    endtask

    task static usb_keyboard_test;
        integer col;
        logic [DATA_WIDTH-1:0] dout;
        bit   [DATA_WIDTH-1:0] value;

        $display("[%t] Begin USB Keyboard Test", $time);

        // Release physical CPU reset.
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);

        for (col = 0; col < KBD_COL_COUNT; col = col + 1) begin
            value = { 4'b1011, col[3:0] };
            
            $display("[%t]   Keyboard[%0d] <- %02x (WB)", $time, col, value);
            mock_system.spi_write_at(common_pkg::wb_kbd_addr(col), value);

            // Read from CPU
            mock_system.cpu_write(16'hE810 + PIA_PORTA, value);
            mock_system.cpu_read(16'hE810 + PIA_PORTB, dout);
            $display("[%t]   Keyboard[%0d] -> %02x (CPU)", $time, col, dout);
            `assert_equal(dout, value);

            // Value read by CPU should be available via WB
            mock_system.spi_read_at(common_pkg::wb_kbd_addr(col), dout);
            $display("[%t]   Keyboard[%0d] -> %02x (WB)", $time, col, dout);
            `assert_equal(dout, value);

            if (col == 0) begin
                // Reset invalidates the retained observation before a later scan.
                mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), 8'h02);
                mock_system.spi_read_at(common_pkg::wb_kbd_addr(col), dout);
                `assert_equal(dout, 8'hff);
                mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);
                mock_system.cpu_write(16'hE810 + PIA_PORTA, value);
            end

            // Keyboard interception should not interfere with RAM access.
            test_rw(common_pkg::wb_ram_addr(17'h0E810 + PIA_PORTA), ~value);
            test_rw(common_pkg::wb_ram_addr(17'h0E810 + PIA_PORTB), ~value);
            
            // Writing to RAM should not interfere with keyboard interception.
            mock_system.cpu_read(16'hE810 + PIA_PORTB, dout);
            `assert_equal(dout, value);
        end
        $display("[%t] End USB Keyboard Test", $time);
    endtask

    task static crtc_write_test;
        integer r;
        logic [     DATA_WIDTH-1:0] dout;
        logic [     DATA_WIDTH-1:0] value;

        $display("[%t] Begin CRTC Write Test", $time);

        // Test 1: Write CRTC registers via CPU, verify via SPI wishbone
        $display("[%t]   Test 1: CPU writes, SPI reads", $time);
        for (r = 0; r < CRTC_REG_COUNT; r = r + 1) begin
            mock_system.cpu_write(16'hE880, r);
            value = { 3'b101, r[4:0] };
            mock_system.cpu_write(16'hE881, value);
            $display("[%t]     CRTC[%0d] <- %02x (CPU)", $time, r, value);

            mock_system.spi_read_at(common_pkg::wb_crtc_addr(r), dout);
            `assert_equal(dout, value);
        end

        // Test 2: Write CRTC registers via SPI wishbone, verify via SPI readback
        $display("[%t]   Test 2: SPI writes, SPI reads", $time);
        for (r = 0; r < CRTC_REG_COUNT; r = r + 1) begin
            // Use different value pattern to distinguish from Test 1
            value = { 3'b110, r[4:0] };
            mock_system.spi_write_at(common_pkg::wb_crtc_addr(r), value);
            $display("[%t]     CRTC[%0d] <- %02x (SPI)", $time, r, value);

            mock_system.spi_read_at(common_pkg::wb_crtc_addr(r), dout);
            `assert_equal(dout, value);
        end

        $display("[%t] End CRTC Write Test", $time);
    endtask

    task static spi_io_test;
        logic [DATA_WIDTH-1:0] dout;

        $display("[%t] Begin SPI/Physical I/O Test", $time);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), 8'h00);

        // mock_system's physical I/O model returns $10. This crosses a CPU
        // slot before the SPI controller regains its grant to receive ACK.
        mock_system.spi_read_at(common_pkg::wb_io_addr(7'h10), dout);
        `assert_equal(dout, 8'h10)

        // A physical key transition after the CPU is halted must be visible
        // through the same path used by the firmware's PIA1 matrix scan.
        mock_system.set_io_data(8'ha5);
        mock_system.spi_write_at(common_pkg::wb_io_addr(7'h10), 8'h09);
        mock_system.spi_read_at(common_pkg::wb_io_addr(7'h12), dout);
        `assert_equal(dout, 8'ha5)
        mock_system.set_io_data(8'h10);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);

        $display("[%t] End SPI/Physical I/O Test", $time);
    endtask

    task static crtc_read_test;
        integer r;
        logic [DATA_WIDTH-1:0] dout;
        logic [DATA_WIDTH-1:0] masked;

        $display("[%t] Begin CRTC Read Test", $time);

        // Test 1: CPU reads from CRTC status register ($E880, RS=0).
        // Status register format:
        //   Bit 7:   Not used
        //   Bit 6:   LPEN Register Full (always 0, no light pen support)
        //   Bit 5:   Vertical Blanking (1 = in vblank, tested in video_crtc_tb.sv)
        //   Bit 4-0: Not used
        $display("[%t]   Test 1: Status register read", $time);
        mock_system.cpu_read(16'hE880, dout);
        $display("[%t]   CRTC Status -> %02x (CPU)", $time, dout);
        // VBlank (bit 5) is tested in `video_crtc_tb.sv`.  Here we just sanity
        // check that the unused bits return zero.
        masked = dout & 8'b1001_1111;
        `assert_equal(masked, 8'h00);

        // Test 2: CPU reads from CRTC data register ($E881, RS=1) should return 0.
        // Real MOS6545 CRTC only supports reading R14-R17 (cursor/light pen).  Our
        // implementation returns 0 for all registers.
        $display("[%t]   Test 2: Data register reads", $time);
        for (r = 0; r < CRTC_REG_COUNT; r = r + 1) begin
            mock_system.cpu_write(16'hE880, r);         // Select register r
            mock_system.cpu_read(16'hE881, dout);       // Read from CRTC data register
            $display("[%t]     CRTC[%0d] -> %02x (CPU)", $time, r, dout);
            `assert_equal(dout, 8'h00);                 // Expect 0 for all reads
        end

        // Test 3: Verify CRTC read does not interfere with IO reads.
        // After CRTC read, keyboard should still work correctly.
        $display("[%t]   Test 3: CRTC/IO mutual exclusion", $time);
        mock_system.spi_write_at(common_pkg::wb_kbd_addr(0), 8'hA5);
        mock_system.cpu_write(16'hE810 + PIA_PORTA, 8'h00);  // Select column 0
        mock_system.cpu_read(16'hE810 + PIA_PORTB, dout);
        `assert_equal(dout, 8'hA5);

        $display("[%t] End CRTC Read Test", $time);
    endtask

    task static sid_write_test;
        integer r;
        logic [     DATA_WIDTH-1:0] dout;
        logic [     DATA_WIDTH-1:0] value;

        $display("[%t] Begin SID Write Test", $time);

        for (r = 0; r < SID_REG_COUNT; r = r + 1) begin
            value = { 3'b101, r };
            mock_system.cpu_write(16'h8F00 + r, value);
            $display("[%t]   SID[%0d] -> %02x", $time, r, value);

            // TODO: Implement read-back from SID registers.
            // mock_system.spi_read_at(common_pkg::wb_SID_addr(r), dout);
            // `assert_equal(dout, value);
        end

        $display("[%t] End SID Write Test", $time);
    endtask

    task static bram_test;
        integer i;
        bit   [BRAM_ADDR_WIDTH-1:0] addr;
        logic [     DATA_WIDTH-1:0] dout;
        bit   [     DATA_WIDTH-1:0] value;

        // Calculate last valid BRAM address
        localparam bit [BRAM_ADDR_WIDTH-1:0] BRAM_LAST_ADDR = (1 << BRAM_ADDR_WIDTH) - 1;

        // Boundary test addresses: 0, 1, 2, n-2, n-1, n
        localparam int NUM_BOUNDARY_TESTS = 6;
        bit [BRAM_ADDR_WIDTH-1:0] test_addrs[NUM_BOUNDARY_TESTS];
        bit [DATA_WIDTH-1:0] test_values[NUM_BOUNDARY_TESTS];

        $display("[%t] Begin BRAM Test", $time);

        test_addrs[0] = BRAM_ADDR_WIDTH'(0);
        test_addrs[1] = BRAM_ADDR_WIDTH'(1);
        test_addrs[2] = BRAM_ADDR_WIDTH'(2);
        test_addrs[3] = BRAM_LAST_ADDR - 2;
        test_addrs[4] = BRAM_LAST_ADDR - 1;
        test_addrs[5] = BRAM_LAST_ADDR;

        test_values[0] = $urandom();
        test_values[1] = $urandom();
        test_values[2] = $urandom();
        test_values[3] = $urandom();
        test_values[4] = $urandom();
        test_values[5] = $urandom();

        // Write addresses at/near boundaries
        for (i = 0; i < NUM_BOUNDARY_TESTS; i = i + 1) begin
            $display("[%t]   Writing BRAM[0x%03x] <- 0x%02x", $time, test_addrs[i], test_values[i]);
            mock_system.spi_write_at(common_pkg::wb_bram_addr(test_addrs[i]), test_values[i]);
        end

        // Verify previous writes
        for (i = 0; i < NUM_BOUNDARY_TESTS; i = i + 1) begin
            mock_system.spi_read_at(common_pkg::wb_bram_addr(test_addrs[i]), dout);
            $display("[%t]   Verifying BRAM[0x%03x] == 0x%02x", $time, test_addrs[i], test_values[i]);
            `assert_equal(dout, test_values[i]);
        end

        // Test random addresses
        for (i = 0; i < 10; i = i + 1) begin
            addr = $urandom();
            value = $urandom();
            $display("[%t]   BRAM[0x%03x] <- 0x%02x", $time, addr, value);
            mock_system.spi_write_at(common_pkg::wb_bram_addr(addr), value);
            mock_system.spi_read_at(common_pkg::wb_bram_addr(addr), dout);
            `assert_equal(dout, value);
        end

        $display("[%t] End BRAM Test", $time);
    endtask

    task static register_file_test;
        logic [     DATA_WIDTH-1:0] dout;

        $display("[%t] Begin RegisterFile Test", $time);

        mock_system.set_config(/* crt */ 0, /* keyboard */ 0, /* hz */ CONFIG_HZ_50);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), dout);
        `assert_equal(dout[REG_STATUS_CRT_BIT], 1'b0);
        `assert_equal(dout[REG_STATUS_KEYBOARD_BIT], 1'b0);
        `assert_equal(dout[REG_STATUS_HZ_BIT], CONFIG_HZ_50);

        mock_system.set_config(/* crt */ 1, /* keyboard */ 0, /* hz */ CONFIG_HZ_60);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), dout);
        `assert_equal(dout[REG_STATUS_CRT_BIT], 1'b1);
        `assert_equal(dout[REG_STATUS_KEYBOARD_BIT], 1'b0);
        `assert_equal(dout[REG_STATUS_HZ_BIT], CONFIG_HZ_60);

        mock_system.set_config(/* crt */ 0, /* keyboard */ 1, /* hz */ CONFIG_HZ_60);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), dout);
        `assert_equal(dout[REG_STATUS_CRT_BIT], 1'b0);
        `assert_equal(dout[REG_STATUS_KEYBOARD_BIT], 1'b1);
        `assert_equal(dout[REG_STATUS_HZ_BIT], CONFIG_HZ_60);

        mock_system.set_config(/* crt */ 1, /* keyboard */ 1, /* hz */ CONFIG_HZ_50);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), dout);
        `assert_equal(dout[REG_STATUS_CRT_BIT], 1'b1);
        `assert_equal(dout[REG_STATUS_KEYBOARD_BIT], 1'b1);
        `assert_equal(dout[REG_STATUS_HZ_BIT], CONFIG_HZ_50);

        $display("[%t] End RegisterFile Test", $time);
    endtask

    task static breakpoint_test;
        logic [DATA_WIDTH-1:0] dout;
        logic [DATA_WIDTH-1:0] addr_lo;
        logic [DATA_WIDTH-1:0] addr_hi;
        realtime bp_rdy_fall_time;
        integer i;

        $display("[%t] Begin Breakpoint Test", $time);

        // Use the tape buffer ($027A) so the test does not disturb other memory.
        // Write STP ($DB) at $027A and fill $027B-$0289 with NOP ($EA).
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0027A), 8'hDB);
        for (i = 1; i < 16; i = i + 1)
            mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0027A + i), 8'hEA);

        // Write reset vector ($FFFC/$FFFD) to point to $027A.
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0FFFC), 8'h7A);
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0FFFD), 8'h02);

        // Exit manual mode so the 6502 core drives the bus.
        mock_system.cpu_start;

        // Release reset (bit 1) but keep CPU halted (ready = 0).
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), 8'b0000_0010);

        // The m6502 core requires two clock cycles while RESB is low.
        @(posedge cpu_clock);
        @(posedge cpu_clock);

        // Start CPU: assert ready (bit 0), deassert reset (bit 1 still set).
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), 8'b0000_0001);
        `assert_equal(cpu_ready, 1'b1);

        // Wait for the breakpoint to pull RDY low and verify RDY setup time
        // before falling PHI2 meets tPCS + board trace delay.
        @(negedge cpu_ready);
        bp_rdy_fall_time = $realtime;
        @(negedge cpu_clock);
        assert ($realtime - bp_rdy_fall_time >= real'(CPU_tPCS + 2 * MAX_TRACE_DELAY_NS))
            else $fatal(1, "Breakpoint RDY setup %.3fns violates tPCS + 2*trace >= %0dns",
                $realtime - bp_rdy_fall_time, CPU_tPCS + 2 * MAX_TRACE_DELAY_NS);

        // Wait a few cycles to ensure the CPU stays halted.
        repeat (5) @(posedge cpu_clock);

        // ---- Verify initial halt ----
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), dout);
        $display("[%t]   STATUS after STP = %02x", $time, dout);
        `assert_equal(dout[REG_STATUS_BP_HALT_BIT], 1'b1);

        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_BP_ADDR_LO), addr_lo);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_BP_ADDR_HI), addr_hi);
        $display("[%t]   Captured address = $%02x%02x", $time, addr_hi, addr_lo);
        `assert_equal(addr_lo, 8'h7A);
        `assert_equal(addr_hi, 8'h02);

        // RDY stops guest accesses, but BE remains with the physical CPU until
        // an I/O-controller reservation preempts the next raw bus slot.
        @(posedge mock_system.top.main.timing_cpu_own);
        #1;
        `assert_equal(mock_system.top.main.timing_cpu_own, 1'b1);
        `assert_equal(mock_system.top.main.cpu6502_be, 1'b0);
        `assert_equal(mock_system.top.main.cpu_be, 1'b0);
        `assert_equal(mock_system.cpu_be, 1'b1);
        `assert_equal(mock_system.top_addr_oe, 1'b0);

        // ---- Patch sequence: INC $DB / STP / DEC $DB / STP ----
        //
        //   $027A: E6 DB     INC $DB       (if CPU resumes here)
        //   $027C: DB        STP           (halt, verify INC effect)
        //   $027D: C6 DB     DEC $DB       (after patching $027C to NOP)
        //   $027F: DB        STP           (halt, verify DEC restored)
        //
        // If the CPU wrongly resumes at $027B instead of $027A, it will
        // execute $DB (STP) immediately and halt at $027B, not $027C.
        //
        // Pre-fill the target zero-page location with a known value.
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h000DB), 8'h41);
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0027A), 8'hE6);  // INC zp
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0027B), 8'hDB);  // operand $DB (also STP)
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0027C), 8'hDB);  // STP
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0027D), 8'hC6);  // DEC zp
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0027E), 8'hDB);  // operand $DB
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0027F), 8'hDB);  // STP

        // ---- Clear breakpoint (CPU resumes INC $DB, then halts at $027C) ----
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_BP_CTL), 8'h01);
        repeat (20) @(posedge cpu_clock);

        // ---- Verify halt at $027C (proves CPU resumed at $027A) ----
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), dout);
        $display("[%t]   STATUS after INC+STP = %02x", $time, dout);
        `assert_equal(dout[REG_STATUS_BP_HALT_BIT], 1'b1);

        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_BP_ADDR_LO), addr_lo);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_BP_ADDR_HI), addr_hi);
        $display("[%t]   Halt address = $%02x%02x (expect $027C)", $time, addr_hi, addr_lo);
        `assert_equal(addr_lo, 8'h7C);
        `assert_equal(addr_hi, 8'h02);

        // ---- Verify INC $DB took effect ----
        mock_system.spi_read_at(common_pkg::wb_ram_addr(17'h000DB), dout);
        $display("[%t]   RAM[$00DB] = %02x (expect $42)", $time, dout);
        `assert_equal(dout, 8'h42);

        // ---- Patch STP at $027C to NOP so CPU continues to DEC $DB ----
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0027C), 8'hEA);  // NOP

        // ---- Clear breakpoint (CPU resumes NOP, DEC $DB, halts at $027F) ----
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_BP_CTL), 8'h01);
        repeat (20) @(posedge cpu_clock);

        // ---- Verify halt at $027F ----
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), dout);
        $display("[%t]   STATUS after DEC+STP = %02x", $time, dout);
        `assert_equal(dout[REG_STATUS_BP_HALT_BIT], 1'b1);

        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_BP_ADDR_LO), addr_lo);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_BP_ADDR_HI), addr_hi);
        $display("[%t]   Halt address = $%02x%02x (expect $027F)", $time, addr_hi, addr_lo);
        `assert_equal(addr_lo, 8'h7F);
        `assert_equal(addr_hi, 8'h02);

        // ---- Verify DEC $DB restored the original value ----
        mock_system.spi_read_at(common_pkg::wb_ram_addr(17'h000DB), dout);
        $display("[%t]   RAM[$00DB] = %02x (expect $41)", $time, dout);
        `assert_equal(dout, 8'h41);

        // ---- Final cleanup: clear last halt ----
        mock_system.spi_write_at(common_pkg::wb_ram_addr(17'h0027F), 8'hEA);  // NOP
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_BP_CTL), 8'h01);
        repeat (10) @(posedge cpu_clock);

        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), dout);
        $display("[%t]   STATUS after final clear = %02x", $time, dout);
        `assert_equal(dout[REG_STATUS_BP_HALT_BIT], 1'b0);

        // ---- Stop CPU and restore initial state (ready=0, reset asserted) ----
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), 8'b0000_0010);
        mock_system.cpu_stop;

        $display("[%t] End Breakpoint Test", $time);
    endtask

    // Detect socket-side execution of the startup probe, independent of menu ROMs.
    task static cpu_probe_test;
        localparam logic [CPU_ADDR_WIDTH-1:0] RESET_VECTOR = 16'hFFFC;
        localparam logic [CPU_ADDR_WIDTH-1:0] PROBE_START = 16'h0400;
        localparam logic [CPU_ADDR_WIDTH-1:0] PROBE_ROUTINE = 16'h0405;
        localparam logic [CPU_ADDR_WIDTH-1:0] PROBE_LOOP = 16'h040A;
        localparam logic [CPU_ADDR_WIDTH-1:0] PROBE_RESULT = 16'h0410;
        localparam logic [DATA_WIDTH-1:0] PROBE_MARKER = 8'hA5;
        localparam logic [DATA_WIDTH-1:0] PROBE_SENTINEL = 8'h00;
        localparam logic [DATA_WIDTH-1:0] STP_OPCODE = 8'hDB;
        localparam logic [DATA_WIDTH-1:0] JMP_OPCODE = 8'h4C;
        localparam logic [DATA_WIDTH-1:0] SEI_OPCODE = 8'h78;
        localparam logic [DATA_WIDTH-1:0] CLD_OPCODE = 8'hD8;
        localparam logic [DATA_WIDTH-1:0] LDA_IMMEDIATE_OPCODE = 8'hA9;
        localparam logic [DATA_WIDTH-1:0] STA_ABSOLUTE_OPCODE = 8'h8D;
        localparam int PROBE_SIZE = 13;
        localparam int PROBE_RUN_CYCLES = 100;
        logic [DATA_WIDTH-1:0] program_bytes [PROBE_SIZE];
        logic [DATA_WIDTH-1:0] status;
        logic [DATA_WIDTH-1:0] addr_lo;
        logic [DATA_WIDTH-1:0] addr_hi;
        logic [DATA_WIDTH-1:0] marker;

        // Install the same stack-independent JMP/store/loop flow as cpu_init().
        program_bytes[0] = SEI_OPCODE;
        program_bytes[1] = CLD_OPCODE;
        program_bytes[2] = JMP_OPCODE;
        program_bytes[3] = PROBE_ROUTINE[7:0];
        program_bytes[4] = PROBE_ROUTINE[15:8];
        program_bytes[5] = LDA_IMMEDIATE_OPCODE;
        program_bytes[6] = PROBE_MARKER;
        program_bytes[7] = STA_ABSOLUTE_OPCODE;
        program_bytes[8] = PROBE_RESULT[7:0];
        program_bytes[9] = PROBE_RESULT[15:8];
        program_bytes[10] = JMP_OPCODE;
        program_bytes[11] = PROBE_LOOP[7:0];
        program_bytes[12] = PROBE_LOOP[15:8];

        // Select the socket, keeping both soft cores reset throughout detection.
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_RESET_MASK);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU_SEL), {6'b0, CPU_SEL_PHYS_6502});
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_BP_CTL), REG_BP_CTL_CLEAR_MASK);
        for (int i = 0; i < PROBE_SIZE; ++i) begin
            mock_system.spi_write_at(common_pkg::wb_ram_addr({1'b0, PROBE_START} + 17'(i)), program_bytes[i]);
        end
        mock_system.spi_write_at(common_pkg::wb_ram_addr({1'b0, PROBE_RESULT}), PROBE_SENTINEL);
        mock_system.spi_write_at(common_pkg::wb_ram_addr({1'b0, PROBE_LOOP}), STP_OPCODE);
        mock_system.spi_write_at(common_pkg::wb_ram_addr({1'b0, RESET_VECTOR}), PROBE_START[7:0]);
        mock_system.spi_write_at(common_pkg::wb_ram_addr({1'b0, RESET_VECTOR + 16'd1}), PROBE_START[15:8]);

        // A static address without opcode fetches must not count as a CPU.
        mock_system.cpu_stop;
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);
        mock_system.cpu_read(PROBE_LOOP, status);
        repeat (PROBE_RUN_CYCLES) @(posedge cpu_clock);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), status);
        `assert_equal(status[REG_STATUS_BP_HALT_BIT], 1'b0);
        mock_system.spi_read_at(common_pkg::wb_ram_addr({1'b0, PROBE_RESULT}), marker);
        `assert_equal(marker, PROBE_SENTINEL);

        // Actual socket-side execution must store the marker before the loop trap.
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_RESET_MASK);
        mock_system.cpu_start;
        repeat (4) @(posedge cpu_clock);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);
        repeat (PROBE_RUN_CYCLES) @(posedge cpu_clock);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), status);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_BP_ADDR_LO), addr_lo);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_BP_ADDR_HI), addr_hi);
        `assert_equal(status[REG_STATUS_BP_HALT_BIT], 1'b1);
        `assert_equal({addr_hi, addr_lo}, PROBE_LOOP);
        `assert_equal(cpu_ready, 1'b0);
        mock_system.spi_read_at(common_pkg::wb_ram_addr({1'b0, PROBE_RESULT}), marker);
        `assert_equal(marker, PROBE_MARKER);

        // Restore JMP-self while halted, then verify clean reset without a new hit.
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_RESET_MASK);
        mock_system.spi_write_at(common_pkg::wb_ram_addr({1'b0, PROBE_LOOP}), JMP_OPCODE);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_BP_CTL), REG_BP_CTL_CLEAR_MASK);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);
        repeat (PROBE_RUN_CYCLES) @(posedge cpu_clock);
        mock_system.spi_read_at(common_pkg::wb_reg_addr(REG_STATUS), status);
        `assert_equal(status[REG_STATUS_BP_HALT_BIT], 1'b0);
        `assert_equal(cpu_ready, 1'b1);

        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_RESET_MASK);
        mock_system.cpu_stop;
    endtask

    task static open_bus_test;
        logic [DATA_WIDTH-1:0] dout;

        $display("[%t] Begin Open Bus Test", $time);

        // Seed the bus by writing a known value to mapped RAM.
        mock_system.cpu_write(16'h0400, 8'hA5);

        // Reading an unmapped address ($E800-$E80F) should return the last
        // byte that was on the CPU data bus.
        mock_system.cpu_read(16'hE800, dout);
        $display("[%t]   Open bus after $A5 write -> %02x", $time, dout);
        `assert_equal(dout, 8'hA5);

        // A different value should track.
        mock_system.cpu_write(16'h0401, 8'h42);
        mock_system.cpu_read(16'hE801, dout);
        $display("[%t]   Open bus after $42 write -> %02x", $time, dout);
        `assert_equal(dout, 8'h42);

        // Reading from a mapped address should return normally, not open bus.
        mock_system.cpu_read(16'h0400, dout);
        `assert_equal(dout, 8'hA5);

        // After reading mapped RAM ($A5), open bus should now reflect that.
        mock_system.cpu_read(16'hE80F, dout);
        $display("[%t]   Open bus after RAM read  -> %02x", $time, dout);
        `assert_equal(dout, 8'hA5);

        $display("[%t] End Open Bus Test", $time);
    endtask

    // Verify open-drain RDY, physical/soft CPU switching, late-direction SRAM
    // write, and registered /IO_OE release when physical R/W flips after falling PHI2.
    task static bus_turnaround_test;
        logic [DATA_WIDTH-1:0] data;

        // Open-drain RDY: FPGA only pulls low when halted; when released, external
        // pull-up or W65C02S WAI determines the net level.
        `assert_equal(mock_system.top.cpu_ready_o, 1'b0)
        `assert_equal(mock_system.top.cpu_ready_oe, 1'b1)
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), REG_CPU_READY_MASK);
        `assert_equal(mock_system.top.cpu_ready_oe, 1'b0)
        `assert_equal(cpu_ready, 1'b1)

        // Late-direction physical SRAM write: start with stale read R/W during
        // tBVD; /RAM_OE must stay inactive until tBVD expires, and the write
        // must complete cleanly even when the physical W65C02S changes address
        // at tAH and releases write data at tDHW after falling PHI2.
        @(negedge cpu_clock);
        mock_system.mock_cpu.set_addr = 16'h0400;
        mock_system.mock_cpu.set_data = 8'h5a;
        mock_system.mock_cpu.set_we   = 1'b1;
        force mock_system.cpu_we_n    = 1'b1;
        force mock_system.cpu_data_oe = 1'b0;
        @(posedge mock_system.cpu_be);
        #(CPU_tBVD + MAX_TRACE_DELAY_NS);
        `assert_equal(mock_system.ram_oe_n_o, 1'b1)
        force mock_system.cpu_we_n = 1'b0;
        @(posedge cpu_clock);
        force mock_system.cpu_data_oe = 1'b1;
        @(negedge cpu_clock);
        // Physical W65C02S is only required to hold address for tAH (10 ns)
        // and write data for tDHW (10 ns) after falling PHI2 (SRAM tWR=tDH=0).
        #(CPU_tAH);
        force mock_system.cpu_addr    = 16'h0401;
        force mock_system.cpu_data_oe = 1'b0;
        @(negedge mock_system.cpu_be);
        mock_system.mock_cpu.set_we = 1'b0;
        release mock_system.cpu_addr;
        release mock_system.cpu_data_oe;
        release mock_system.cpu_we_n;
        mock_system.cpu_read(16'h0400, data);
        `assert_equal(data, 8'h5a)

        // Pre-tBVD R/W skew on physical VIA read: start with stale write R/W
        // during tBVD, then settle to read before tBVD expires. /IO_OE must
        // stay inactive before tBVD, then assert cleanly for PHI2.
        @(negedge cpu_clock);
        mock_system.mock_cpu.set_addr = 16'hE844;
        mock_system.mock_cpu.set_we   = 1'b0;
        force mock_system.cpu_we_n    = 1'b0;
        @(posedge mock_system.cpu_be);
        #(CPU_tBVD - 5);
        `assert_equal(mock_system.io_oe_n, 1'b1)
        force mock_system.cpu_we_n = 1'b1;
        @(posedge cpu_clock);
        `assert_equal(mock_system.io_oe_n, 1'b0)
        @(negedge cpu_clock);
        `assert_equal(mock_system.bus_data, 8'h10)
        // Hold R/W low from tAH through the end of BE to exercise mock_io's
        // post-PHI2 physical-CPU window and confirm registered /IO_OE releases
        // on the following sys_clock_i edge (before BE falls).
        #(CPU_tAH);
        force mock_system.cpu_we_n = 1'b0;
        @(posedge mock_system.sys_clock);
        #1;
        `assert_equal(mock_system.io_oe_n, 1'b1)
        @(negedge mock_system.cpu_be);
        release mock_system.cpu_we_n;

        // Switching to soft 6502 / soft 6809 and back must honor physical release.
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), 8'h00);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU_SEL), DATA_WIDTH'(CPU_SEL_SOFT_6502));
        repeat (3) @(posedge cpu_clock);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU_SEL), DATA_WIDTH'(CPU_SEL_SOFT_6809));
        repeat (3) @(posedge cpu_clock);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU_SEL), DATA_WIDTH'(CPU_SEL_PHYS_6502));
        repeat (3) @(negedge mock_system.cpu_be);
    endtask

    task static run;
        logic [DATA_WIDTH-1:0] cpu_dout;
        int count;


        mock_system.init;
        future_gpio_test;
        audio_detect_test;
        bus_turnaround_test;
        // mock_system.ram_fill(17'h08000, 17'h087ff, 8'd66);      // Fill VRAM with fine checkerboard pattern

        spi_ram_test;
        cpu_ram_test;
        usb_keyboard_test;
        spi_io_test;
        crtc_write_test;
        crtc_read_test;
        sid_write_test;
        register_file_test;
        bram_test;
        open_bus_test;
        breakpoint_test;
        cpu_probe_test;

        mock_system.rom_init;
        mock_system.cpu_start;

        $display("[%t]   CPU must be in RESET / not READY state", $time);
        `assert_equal(cpu_ready, 1'b0);
        `assert_equal(cpu_reset_n, 1'b0);

        $display("[%t]   Perform CPU reset", $time);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), 8'b0000_0010);
        `assert_equal(cpu_ready, 1'b0);
        `assert_equal(cpu_reset_n, 1'b0);
        
        // Like the W65C02S, the m6502 core requires that RESB be held low for two
        // clock cycles after power on.
        @(cpu_clock);
        @(cpu_clock);

        $display("[%t]   Start CPU", $time);
        mock_system.spi_write_at(common_pkg::wb_reg_addr(REG_CPU), 8'b0000_0001);
        `assert_equal(cpu_ready, 1'b1);
        `assert_equal(cpu_reset_n, 1'b1);

        mock_system.spi_read_at(16'h8000, cpu_dout);
        for (count = 0; count <= 25; count = count + 1) begin
            mock_system.spi_read(cpu_dout);
        end

    endtask

    `TB_INIT
endmodule
