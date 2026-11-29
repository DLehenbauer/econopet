---
description: 'ROM-evidenced compatibility requirements for Commodore IEEE-488 disk-drive emulation'
applyTo: 'fw/src/ieee/**/*, fw/test/**/*ieee*, fw/test/**/*disk*, fw/test/dos*_test.c, gw/**/*ieee*, test/system/ieee/**/*, prgs/drive-test/**/*, docs/**/*ieee*'
---

# IEEE Drive Compatibility Instructions

Treat externally observable behavior of the virtual drive as a compatibility
contract with the original Commodore peripheral. Require primary-source
evidence for implementation decisions and code-review conclusions. Do not infer
behavior from the current EconoPET implementation or its tests.

## Compatibility Standard

For native Commodore behavior, require the implementation to match the relevant
4040 ROM or the selected 8050/8250 ROM revision and hardware mode in every
observable respect:

- command and secondary-address decoding
- TALK, LISTEN, UNTALK, UNLISTEN, OPEN, and CLOSE state transitions
- channel allocation, readiness, isolation, reuse, and teardown
- data bytes, byte ordering, EOI placement, EOF behavior, and repeated reads
- command-channel collection, termination, execution, and status clearing
- exact status numbers, text, punctuation, track, sector, and drive fields
- filename parsing, drive prefixes, wildcards, file types, and access modes
- directory byte stream, BASIC line structure, entries, free-block count, and
  final EOI
- D64 and D80 geometry, directory layout, BAM interpretation, sector links, and
  final-sector length
- REL record positioning, record lengths, side-sector behavior, overflow,
  read/write errors, and channel interaction
- reset, initialization, device addressing, dual-drive behavior, and per-unit
  state
- IEEE-488 electrical polarity, open-collector composition, handshake ordering,
  ATN behavior, and EOI timing

Treat a difference as a compatibility defect unless primary evidence proves it
belongs to the selected peripheral or ROM revision.

Label non-native extensions explicitly, and isolate them so native D64/D80 and
IEEE behavior remains unchanged.

## Source Priority

Use evidence in this order:

1. Relevant Commodore drive ROM source or disassembly.
2. Relevant PET KERNAL source for the controller side of the exchange.
3. Original manuals, schematics, datasheets, and captures from real hardware.
4. Established emulators and FPGA implementations as corroboration.
5. Existing EconoPET code and tests only as descriptions of current behavior.

Never use a secondary source to override the relevant Commodore ROM. When
sources disagree, identify the target model and ROM revision, follow the
primary source, and document the discrepancy.

## Reference routing

Read only the reference material relevant to the behavior under change, in
addition to the applicable primary sources:

| Work area | Reference |
|-----------|-----------|
| Commodore 4040, 8050/8250, D64/D80 drive DOS | [IEEE source catalog](../../docs/dev/PET/ieee-sources.md) |
| PET 6502 KERNAL/controller behavior | [PET controller ROM reference](../../docs/dev/PET/ieee-pet-rom.md) |
| SuperPET Waterloo 6809 controller behavior | [Waterloo ROM reference](../../docs/dev/PET/ieee-waterloo-rom.md) |
| Bus signals, register mapping, and virtual-drive behavior | [IEEE overview](../../docs/dev/PET/ieee.md) |

The reference tables identify revisions, entry points, and known caveats. They
aid navigation and do not replace inspecting the relevant ROM bytes, call
sites, hardware evidence, or corroborating sources required by the workflow.

## Required Workflow

1. Define the exact observable behavior being changed and select the target
   peripheral and ROM revision.
2. Trace the complete EconoPET path across gateware, FIFOs/registers, firmware,
   disk-image access, and caller-visible output.
3. Trace the corresponding primary ROM routine from entry through all relevant
   calls, tables, flags, and error exits. Do not rely on routine names or
   comments alone.
4. Record the exact bytes, state transitions, status, EOI behavior, and edge
   cases established by the primary source.
5. Corroborate the conclusion with the required independent sources. Explain
   any disagreement.
6. Implement the change that matches the selected Commodore behavior.
7. Add tests derived from the primary behavior, including negative, boundary,
   state-transition, repeated-operation, and multi-unit/channel cases.
8. Run the set of relevant tests, then the complete affected suite.
9. Include the compatibility evidence in the final implementation summary or
   code-review report.

## Required Evidence

For every changed or reviewed behavior, provide a table with this shape:

| Behavior | Target peripheral/ROM | Primary source and routine | Required observable result | EconoPET code and test | Corroboration |
|----------|-----------------------|----------------------------|----------------------------|------------------------|---------------|

Use exact file links and routine labels. State the ROM-derived rule in concrete
terms, such as command bytes, channel state, returned bytes, error code, EOI
position, track/sector values, or handshake transitions.

Do not claim compatibility based only on:

- passing existing tests
- agreement with VICE, MAME, MiSTer, or pagetable
- comments in EconoPET code
- general Commodore DOS documentation
- behavior observed in one happy-path program

If primary evidence is unavailable or ambiguous, stop and report the gap. Do
not describe the behavior as compatible until it is resolved through another
ROM revision, a real-hardware trace, or equivalent primary evidence.

## Implementation and Review Gates

Report an incomplete implementation when changed behavior lacks a primary ROM
citation, an exact compatibility conclusion, or a ROM-derived test.

Report a compatibility defect when EconoPET bytes, state transitions, status,
EOI, filesystem interpretation, or handshake behavior differs from the
selected Commodore source.

Report insufficient evidence when a conclusion relies only on secondary
sources or existing EconoPET behavior.

Report a model-selection defect when 4040 behavior is applied to an 8050/8250
path, or the reverse, without evidence that the ROMs agree.

Report an extension-boundary defect when EconoPET-specific behavior leaks into
native D64/D80, channel, status, or IEEE semantics.

For code reviews, treat every gate above as actionable. For implementations,
resolve each gate before declaring the task complete.

## Validation

Use the relevant commands:

```sh
cmake --build --preset fw-test
ctest --preset fw --parallel --output-on-failure
ctest --preset gw --parallel -R 'ieee_.*tb' --output-on-failure
```

Run both Icarus and Verilator variants when gateware behavior changes:
`ieee_tb`, `ieee_tb_vl`, `ieee_sys_tb`, and `ieee_sys_tb_vl`.

Tests must assert exact compatibility outputs. Avoid tests that check only that
an operation succeeds.
