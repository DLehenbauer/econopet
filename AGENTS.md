# EconoPET Agent Instructions

## Project Overview

EconoPET is an open hardware mainboard replacement for Commodore PET/CBM computers with three main components:

| Component | Location | Language | Toolchain |
|-----------|----------|----------|-----------|
| **Firmware** | `/fw` | C (RP2040) | Pico SDK, ARM GCC |
| **Gateware** | `/gw` | SystemVerilog | Efinity (Efinix FPGA), Icarus Verilog |
| **ROMs** | `/rom` | 6502 Assembly | CC65, ACME |

## Architecture

- The RP2040 MCU (firmware) controls the FPGA (gateware) via SPI
- On power-on, the MCU uploads the FPGA bitstream, then uses SPI commands to read/write the PET's address space and control system state
- The FPGA manages the 6502 CPU bus, RAM, video timing, and I/O

Key interfaces:
- [fw/src/driver.h](fw/src/driver.h) - MCU-to-FPGA SPI protocol (firmware side)
- [gw/EconoPET/src/spi.sv](gw/EconoPET/src/spi.sv) - SPI protocol (gateware side)
- [fw/src/hw.h](fw/src/hw.h) - GPIO and hardware pin definitions

## Domain Guidance

Use [IEEE compatibility guidance](.github/instructions/ieee.instructions.md)
for drive, disk, and handshake conclusions. Require the selected ROM and
hardware evidence, not just passing local tests.

Use the [timing-analysis skill](.github/skills/timing-analysis/SKILL.md)
for timing constraints and STA conclusions.

## Code Review

Before starting any code review, you MUST load the
[code-review skill](.github/skills/code-review/SKILL.md) and follow its workflow.
If skill activation is unavailable, read the linked SKILL.md in full and follow
it directly. Do not substitute a generic review or rely on remembered guidance.
If neither method succeeds, report the blocker and stop the review.

## Build

Build production with CMake `RelWithDebInfo`. Build tests, simulator integration, frameworks,
and their dependencies with `Debug`, including production sources compiled for
tests. Use root presets to apply this split. Do not add Release builds or
cross-configuration test matrices.

Build Verilator-generated models and runtime separately in `RelWithDebInfo`
with native CPU tuning and SV assertions preserved. Use Verilator `-O3`, C++
`-O3`, and LTO for the shared system-test FPGA model (`econopet_fpga_model`),
and Verilator defaults (default Verilator optimization, `-Os` fast/runtime,
`-O0` slow, no LTO) for standalone gateware testbench models. Keep linked test,
framework, and firmware code in `Debug`. Do not propagate model optimization
flags or `NDEBUG` to those sources.

```sh
cmake --preset default              # Configure (run first)
cmake --build --preset fw           # Build firmware only
cmake --build --preset fw-test      # Build firmware tests
ctest --preset fw --parallel        # Run firmware tests
ctest --preset fw-soak --parallel   # 4-unit DOS differential soak
ctest --preset gw --parallel        # Run gateware simulations (fast)
cmake --build --preset gw           # Build FPGA bitstream (slow, ~2 min)
cmake --build --preset sys-test     # Build host fixtures and hardware contract tests
ctest --preset sys --parallel       # Run host fixtures and hardware contract tests
```

## Code Conventions

### Plain ASCII Text

- Use ASCII in generated prose: straight quotes (`'`, `"`), hyphens (`-`), and `...` (no smart quotes, em/en dashes, or Unicode decoratives)
- Avoid semi-colons.
- Use parentheses (not dashes) to set off clauses

### File Headers

Include the SPDX license header in all new source files (see `fw/src/main.c` for example).

### Linting

- Fix lint causes. Suppress only demonstrated false positives, at the narrowest
  scope available. Explain each suppression beside it.

### Stubs

- Stubs must assert with a useful message, never return placeholders or succeed.

### Documentation

- Document every function, method, and task concisely: explain its purpose and,
  when not obvious, its callers or users.
- Precede each step of a multi-step procedure with a concise comment explaining
  its intent and any non-obvious rationale. Do not number steps.

### Magic Numbers

- Name states, modes, register addresses, bit masks, and limits instead of using
  numeric literals.
- Reuse existing definitions.

## Python

- Use `uv` for Python dependencies and environments. Locate Python with
  `uv python find`. Run projects with `uv run`; standalone scripts with
  `uv run --no-project python ...`.

## Environment Variables

| Variable | Purpose |
|----------|---------|
| `ECONOPET_ASSETS_DIR` | Path to the developer asset root (`/opt/econopet`) containing `media/` and `drive-roms/`. |
| `ECONOPET_MEDIA_DIR` | Path to the developer media root containing `rom/` and `disk/` for the SD-card package. |
| `PICO_SDK_PATH` | Path to Raspberry Pi Pico SDK (typically `/opt/pico-sdk`). Read files here to understand Pico SDK APIs, even though it is outside the workspace. |
