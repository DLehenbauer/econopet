---
description: 'ROM-evidenced compatibility requirements for Commodore IEEE-488 disk-drive emulation'
applyTo: 'fw/src/ieee/**/*, fw/test/**/*ieee*, fw/test/**/*disk*, fw/test/dos*_test.c, fw/test/rom_oracle*, fw/test/dos_oracle_main.c, gw/**/*ieee*, test/system/ieee/**/*, prgs/diag/drive-test/**/*, prgs/diag/drive-golden/**/*, docs/**/*ieee*'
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
- D64, D80, and D82 geometry, directory layout, BAM interpretation, sector links, and
  final-sector length
- REL record positioning, record lengths, side-sector behavior, overflow,
  read/write errors, and channel interaction
- reset, initialization, device addressing, dual-drive behavior, and per-unit
  state
- IEEE-488 electrical polarity, open-collector composition, handshake ordering,
  ATN behavior, and EOI timing

Treat a difference as a compatibility defect unless primary evidence proves it
belongs to the selected peripheral or ROM revision.

Label non-native extensions explicitly, and isolate them so native D64/D80/D82 and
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
| Commodore 4040, 8050/8250, D64/D80/D82 drive DOS | [IEEE source catalog](../../docs/dev/PET/ieee-sources.md) |
| PET 6502 KERNAL/controller behavior | [PET controller ROM reference](../../docs/dev/PET/ieee-pet-rom.md) |
| SuperPET Waterloo 6809 controller behavior | [Waterloo ROM reference](../../docs/dev/PET/ieee-waterloo-rom.md) |
| Bus signals, register mapping, and virtual-drive behavior | [IEEE overview](../../docs/dev/PET/ieee.md) |

The reference tables identify revisions, entry points, and known caveats. They
aid navigation and do not replace inspecting the relevant ROM bytes, call
sites, hardware evidence, or corroborating sources required by the workflow.

## DOS Implementation

Use the [drive ROM manifest](../../tools/drive-roms/drive-emulation-roms.json) to
select the ROM revision and hardware mode: `4040-dos20r2` (D64),
`8050-dos27mpi` (D80), or `8250-dos27mpi` (D82). When tracing 4040 source, apply
the manifest's `4040-revision2` overlays rather than treating the unmodified
source as revision 2.

- Translate native routines as shared C routines. Preserve ROM call
  boundaries and flat byte tables, including observable aliases, byte
  wrapping, and buffer residue. Do not duplicate helpers by command or
  introduce channel unions or alternate cursor representations.
- Run bounded operations synchronously. Yield only in bulk sector loops, at
  a defined sector budget. Preserve native non-completion without spinning
  the MCU, and clear the stall only on the applicable recovery path.
- Use ROM-style command-error unwind and cleanup rather than adding
  mid-command host retry states. Preserve host mount and flush durability at
  the media boundary.
- Stage and consume TX data with the same GET logic and snapshot-backed state.
  Do not issue speculative disk writes. After an interrupted burst, commit
  only the effects of the bytes actually consumed.

### Source layout

- Match pinned `cbmsrc` module filenames: port `trnsfr` to `dos_trnsfr.c`,
  `parsex` to `dos_parsex.c`, and so on. Keep translated routines in assembly
  source order so side-by-side comparison exposes omissions and departures.
- Use the manifest's `8250-dos27mpi` source as the ordering reference for shared
  modules. Use the overlaid `4040-dos20r2` source for routines or modules absent
  from that reference. State the reference and any ordering exceptions in the
  C file header.
- Keep shared 4040/8050/8250 implementations together. Document model differences
  rather than duplicating files or helpers by ROM profile.
- Place extracted C helpers beside the ROM routine they support. Do not turn
  every internal assembly label into a separate C function. Keep shared tables
  with their source module and expose cross-module helpers only when needed.
- Keep host-only transport, FIFO snapshots, cooperative scheduling, and media
  lifecycle glue in separate, clearly named files rather than mixing them into
  ROM translations.
- Preserve revision-pinned source links and ROM entry labels. Matching filenames
  and routine order aids comparison but does not establish ROM equivalence.
  Link to the relevant assembly lines, not just the file.
- Reorganize mechanically without changing behavior. Update every build consumer,
  rebuild firmware and host tests, and run the existing suites and ROM oracle
  comparisons after moving routines.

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
6. Implement the change that matches the selected Commodore behavior. For
   DOS changes, preserve the ROM structure as described above.
7. Add tests derived from the primary behavior, including negative, boundary,
   state-transition, repeated-operation, and multi-unit/channel cases.
   For DOS changes, include the applicable ROM oracle comparisons below.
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

## DOS ROM Oracle

Use the host-only 6502 oracle to compare changed DOS behavior against each
applicable manifest profile. Verify the oracle's ROM and controller-job model
before relying on its results.

- At routine boundaries, compare the affected ROM-visible outputs and state
  against the corresponding ROM routine.
- In stateful transaction tests, start from identical media and compare exact
  output bytes, per-byte EOI, status, stall behavior, drive RAM/allocator
  tables, buffer pages, and changes to all mounted disk images. Document any
  excluded disk bytes and why the harness cannot model them. Do not normalize
  away an unexplained difference.
- Make failures reproducible. Report the profile, seed, and failing input or
  operation sequence. Turn confirmed mismatches into focused regressions in
  `fw/test/dos_deterministic_test.c`.
- Run fast deterministic regression tests via `ctest --preset fw --parallel`
  (compiled with `ASan` + `UBSan`). Run the manual 4-unit state-aware soak
  suite via `ctest --preset fw-soak --parallel` (adjustable with
  `ECONOPET_SOAK_SESSIONS`, `ECONOPET_SOAK_STEPS`, `ECONOPET_SOAK_SEED`, and
  `ECONOPET_SOAK_TIMEOUT`),
  and measure independent C line/branch coverage with
  `python3 tools/drive-roms/dos_coverage.py --suite both`.

The oracle executes both main 6502 DOS ROMs and 6504 controller ROMs
(`901466-04` and `901869-01`, including uploaded formatter and initialization
payloads). ROM parity does not establish IEEE-488 electrical behavior,
handshake timing, or host mount and flush durability. Keep the hardware
evidence and system tests required for those boundaries.

## Source Comment Style

Document new and changed IEEE implementation functions for a reviewer who knows
the language but not the code:

- Put a concise `/** ... */` summary immediately above the function. State what
  the function does and include any important limit on its responsibility.
- In a ROM-derived function, start the body with a `// ROM sources:` block.
  Put each direct, revision-pinned ROM source URL on its own `//` line.
  Require a verified GitHub line anchor (`#L172` or `#L172-L190`) pointing to
  the relevant routine entry, table, or instruction sequence. Usually cite the
  function's entry label. Cite additional entries separately when one link
  does not cover the behavior described. Apply this to file-level ROM links
  as well, and use line numbers from the pinned upstream file (not generated
  or overlaid listings). Identify any applicable overlay beside the link.
  After the links, name the relevant routines and explain how their behavior
  maps to the function, including model differences and work left to the caller
  when relevant.
- In DOS translations, identify the ROM entry labels and any applicable profile
  overlay.
  Explain intentional control-flow differences beside the code, such as a
  bulk-loop yield or preserving a native stall without spinning.
- Put `//` comments before the logical steps they explain. Walk through the
  implementation in order, explaining why each step is needed and what
  non-obvious ROM behavior, invariant, or edge case it preserves. Do not
  restate operations that are already clear from the code.

Example:

```c
/** Compute small-REL block count (`ssutil:SSCALC`), updating `unit->t1`. */
uint16_t dos_sscalc(dos_unit_t* const unit, uint8_t x_sides, const uint8_t t3, const uint8_t t4) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssutil#L172
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L164
    //
    // `SSCALC` multiplies `x_sides` complete side sectors by 120 data pointers
    // using a decrement-and-sign loop, then adds `t3 >> 1` and `t4` while
    // retaining the low byte in `T1` (`TEMP+1`).
    uint16_t total = 0u;
    for (;;) {
        x_sides = (uint8_t)(x_sides - 1u);
        if ((x_sides & 0x80u) != 0u) {
            break;
        }
        total = (uint16_t)(total + DOS_REL_POINTER_COUNT);
    }
    total = (uint16_t)(total + (t3 >> 1u));
    total = (uint16_t)(total + t4);
    unit->t1 = (uint8_t)total;
    return total;
}
```

## Implementation and Review Checklist

Check each applicable item before declaring the work complete. In reviews,
report each unmet item as an actionable finding. In implementations, resolve
each unmet item before declaring completion.

- [ ] Select the correct ROM profile and apply its overlays. Show that the
  relevant ROMs agree before sharing behavior across profiles.
- [ ] Trace and cite the primary ROM routines, including relevant edge cases
  and error exits. State the exact compatibility result and cover changed
  behavior with ROM-derived tests. Do not rely on secondary sources or
  existing EconoPET behavior alone.
- [ ] Verify that observable behavior matches the selected source and that
  EconoPET extensions do not alter native behavior. For DOS changes,
  preserve ROM structure and document intentional departures.
- [ ] For DOS changes, run the applicable routine-level and transaction-level
  oracle tests. Resolve mismatches or document why they fall outside the
  oracle's scope.
- [ ] Verify affected hardware and host durability boundaries separately
  from ROM parity.
- [ ] Run the affected suites and report the evidence and any remaining gaps.

## Validation

Use the relevant commands:

```sh
cmake --build --preset fw-test
ctest --preset fw --parallel --output-on-failure
ctest --preset gw --parallel -R 'ieee_.*tb' --output-on-failure
```

For DOS changes, run `ctest --preset fw -R '^dos_oracle_' --output-on-failure`
after building `fw-test`, then run the full affected firmware suite. Do not
skip the oracle when its ROM fixtures are missing or invalid.

Run both Icarus and Verilator variants when gateware behavior changes:
`ieee_tb`, `ieee_tb_vl`, `ieee_sys_tb`, and `ieee_sys_tb_vl`.

Tests must assert exact compatibility outputs. Avoid tests that check only that
an operation succeeds.
