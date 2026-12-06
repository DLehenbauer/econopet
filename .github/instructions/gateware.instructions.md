---
description: 'SystemVerilog coding conventions and patterns for FPGA gateware development'
applyTo: 'gw/**/*.sv, gw/**/*.v, gw/**/*.svh'
---

# Gateware Development Guidelines

Instructions for developing SystemVerilog gateware for the Efinix FPGA.

## Module Organization

| Module | Purpose |
|--------|---------|
| `top.sv` | Normalizes hardware signals (inverts active-low pins) |
| `main.sv` | Contains core logic with active-high internal signals |

## Signal Conventions

- Use active-high signals internally
- The `top` module inverts active-low hardware pins at the boundary
- Use "controller" and "peripheral" instead of deprecated "master" and "slave" terminology for all buses (Wishbone, SPI, I2C, etc.):

| Use | Instead of |
|-----|------------|
| Controller | Master |
| Peripheral | Slave |

### Naming Suffixes

Append suffixes in order from innermost to outermost: `<role>_<stage>_<polarity><direction>` (for example, `cpu_wr_en_pre_o` and `io_oe_n_o`, not `cpu_wr_pre_en_o`).

| Slot | Suffix | Meaning | Example |
|------|--------|---------|---------|
| Role | `_en` | Enable signal | `write_en` |
| Role | `_oe` | Output enable | `data_oe` |
| Role | `_own` | Exclusive bus-pin ownership (including turnaround margins) | `phys_cpu_bus_own_pre`, `wb_io_bus_own` |
| Stage | `_pre` | Pre-registered signal phased 1 `sys_clock_i` cycle ahead of a downstream register stage | `cpu_io_en_pre_o`, `cpu_wr_en_pre_o` |
| Stage | `_d` | Combinational next state (D input) | `state_d` |
| Stage | `_q` | Registered output (Q output) | `state_q` |
| Polarity / Direction | `_n` | Active-low | `reset_n` |
| Polarity / Direction | `_i` | Input port | `clock_i` |
| Polarity / Direction | `_o` | Output port | `data_o` |
| Polarity / Direction | `_ni` | Active-low input | `cs_ni` |
| Polarity / Direction | `_no` | Active-low output | `irq_no` |

### Wishbone Bus Prefixes

| Prefix | Meaning | Example |
|--------|---------|---------|
| `wb_` | Shared Wishbone bus signals | `wb_addr` |
| `wbc_` | Wishbone controller signals | `wbc_addr_o` |
| `wbp_` | Wishbone peripheral signals | `wbp_addr_i` |

### Internal Interconnect Prefixes (`main.sv`)

| Prefix | Meaning | Example |
|--------|---------|---------|
| `timing_` | Raw CPU bus-cycle strobes from `timing.sv` (ungated) | `timing_cpu_be`, `timing_data_strobe` |
| `phys_` | Physical W65C02S socket-only signals | `phys_cpu_be`, `phys_cpu_bus_own_pre` |
| `cpu_` | Unified active-CPU view across physical 6502, soft 6502, and soft 6809 | `cpu_addr`, `cpu_be`, `cpu_rdata_q`, `cpu_bus_data_q` |
| `dec_` | Decoded outputs of `address_decoding.sv` | `dec_ram_en`, `dec_pia1_en`, `dec_a15` |
| `wb_ram_` | Wishbone-to-RAM controller (`ram.sv`) system-bus side | `wb_ram_addr`, `wb_ram_oe`, `wb_ram_we` |
| `wb_io_` | Wishbone-to-I/O controller (`io_controller.sv`) system-bus side | `wb_io_reserve`, `wb_io_bus_own`, `wb_io_oe` |

Signals marked with `(* syn_preserve = "true" *)` or `(* syn_keep = "true" *)` may
be renamed, provided all corresponding references are updated in lockstep
(especially `gw/EconoPET/EconoPET.sdc`, hierarchical testbench references under
`gw/EconoPET/sim/`, and `gw/EconoPET/EconoPET.peri.xml` if a top-level port name
changes).

### SPI Signal Names

For SPI signals specifically, follow the [OSHWA resolution](https://oshwa.org/resources/a-resolution-to-redefine-spi-signal-names/):

| Use | Instead of |
|-----|------------|
| `SDO` / `SDI` | `MOSI` / `MISO` |
| `PICO` / `POCI` | (for bidirectional devices) |
| `CS` | `SS` |

### `always_ff` Read-Before-Write Ordering

When a register is both read and updated with a non-blocking assignment (`<=`) in the same `always_ff` block, place all reads of that register before its assignment so the pre-edge value is obvious without mentally simulating NBA deferral.

```systemverilog
// Good: reads io_oe_q before updating it
if (!io_oe_q) begin
    cpu_we_o <= external_bus_we_d;
end
io_oe_q <= io_oe_d;
```

Default-then-override assignments (e.g., `strobe_q <= 1'b0; if (hit) strobe_q <= 1'b1;`) write without reading and are unaffected by this rule.

## Code Review Checklist

Apply this checklist within the mandatory
[code-review skill](../skills/code-review/SKILL.md) workflow, not as a standalone
review procedure.

- [ ] Trace combinational/sequential behavior cycle by cycle, including
  arbitration, backpressure, reset, and interrupted transactions.
- [ ] Check assignment semantics, widths, signedness, initialization, and
  unknowns against the defined hardware contract.
- [ ] Reconcile polarity, encoding, and timing across RTL, physical boundaries,
  constraints, and testbenches.

## Testbenches

- Name testbenches with `*_tb.sv` suffix
- Place testbenches in `gw/EconoPET/sim/`
- Each testbench is standalone and auto-discovered by CTest
- Use TB_INIT and assertion macros from `gw/EconoPET/sim/tb.svh`:
  - `` `TB_INIT `` - emits an `initial` block that sets up VCD dumping, runs the `run` task, and calls `$finish`
  - `` `assert_equal(actual, expected) `` - compare with detailed error messages
  - `` `assert_exact_equal(actual, expected) `` - strict equality check
  - `` `assert_compare(actual, op, expected) `` - comparison with operator

## Running Testbenches

```sh
./sim.sh                  # Run all tests in parallel
./sim.sh spi_tb           # Run the specified test only
./sim.sh --update-only    # Regenerate simulation file lists and exit
./sim.sh --no-update spi_tb # Run one test with existing file lists
```

## Adding New Files

When adding new `*.sv` or `*.v` files, they must be registered in the project:

- Source files (`src/*.sv`): Add `<efx:design_file name="src/mymodule.sv" .../>` in the `<efx:design_info>` section
- Simulation files (`sim/*.sv`): Add `<efx:sim_file name="sim/mymodule_tb.sv"/>` in the `<efx:sim_info>` section

**Critical:** New sources and testbenches must be added in `EconoPET.xml` or they will be excluded from build and test.

## Verification Checklist

- [ ] If the change is testable, add or update a `*_tb.sv` file in `gw/EconoPET/sim/` to add coverage
- [ ] Update `gw/EconoPET/EconoPET.xml` to register new source and test files or remove deleted files
- [ ] Run `./sim.sh` and verify all tests pass
- [ ] Update timing constraints per [timing-analysis/SKILL.md](/.github/skills/timing-analysis/SKILL.md)
- [ ] Only if tests pass, run `cmake --build --preset gw`

**Critical:** Never start gateware build when simulation tests are failing. The gateware build is slow (~2 min) and simulation catches most issues.

## External Dependencies

The `/gw/EconoPET/external` directory contains git submodules. Do not modify files in this path without explicit confirmation.