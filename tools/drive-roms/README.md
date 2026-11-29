# Drive ROM source reconstruction and verification

These tools reconstruct 6502 assembly source for the approved Commodore
4040 revision-2 and full-size 8050/8250 DOS 2.7 ROMs, using the available
`mist64/cbmsrc` source and original ROM binaries. They assemble that source
and compare the resulting bytes against the original binaries.

Where archived source is available, the tools translate its assembler syntax
and apply explicit, manifest-recorded source adaptations where needed.
Selected controller and embedded payloads are reconstructed by disassembling
the original binaries with declared code/data boundaries and entry labels.

Verification has two scopes: source-based checks compare emitted ROM bytes
except declared checksum placeholders and report uncovered regions. Binary
payload reconstructions must reassemble to exact byte-for-byte equality across
the entire selected payload. Passing the checks does not mean every rebuilt
source image is identical to an entire original ROM.

## Run the complete checks

Install Bash, Git, Python 3, ACME and the CC65 tools (`da65`, `ca65`, `ld65`).
The verifier uses the first configured ROM directory in this order:
`ECONOPET_DRIVE_ROMS_DIR`, `${ECONOPET_ASSETS_DIR}/drive-roms`, then
`/opt/econopet/drive-roms`. Provision the approved chips before running:

```sh
tools/drive-roms/verify.sh
```

Paths are relative to the repository, not the caller's working directory:

| Path | Contents |
| --- | --- |
| `.tmp/ai/cbmsrc/` | Sparse clone at the source commit pinned in the manifest |
| `.tmp/ai/drive-roms/out/` | All generated artifacts (reconstructed source, assembled ROMs, reports, logs and `summary.json`) |

The script checks installed chip sizes and SHA-256 hashes against
[the manifest](drive-emulation-roms.json) without modifying or downloading
ROMs. It accesses GitHub to acquire source if needed and reuses only a clean
checkout at the pinned origin and commit.
The output directory must not exist (move prior results aside to rerun).
All `.tmp/ai/` contents are ignored.

Each check has its own output subdirectory. Assembled images are retained as
`source.prg` (with the CBM load-address header) and `source-fill.prg` for
source comparisons, or `rebuilt.bin` for reconstructed binary payloads.

The Python runner performs eight checks: two original-source comparisons,
two explicit source mappings and four classified payload reconstructions.
The original 4040 source must produce the recorded revision mismatch,
including exact counts. An arbitrary failure is not an accepted negative control.

Require `8/8 checks passed` and exit code 0.

## Individual tools and tests

To reuse the ROM chips provisioned by the devcontainer instead of downloading
another copy, invoke the Python runner directly with a pinned `cbmsrc` checkout:

```sh
python3 tools/drive-roms/verify.py \
  --source-root /path/to/cbmsrc \
  --rom-dir /opt/econopet/drive-roms \
  --output-dir /path/to/new-private-output
```

If the chips are installed elsewhere, pass that directory to `--rom-dir`.

`drive_rom_verify.py` rebuilds unmodified pinned source. `drive_rom_map.py`
applies declared source overlays or reconstructs classified binary payloads.
Both accept explicit external inputs and support `--help`.

The focused tests use synthetic inputs, not proprietary ROMs:

```sh
python3 -m unittest discover -s tools/drive-roms -p 'test_*.py' -v
```

## Host execution oracle

`.devcontainer/download.sh` caches and MD5-verifies the Zimmers 4040r2
(`901468-14/-15/-16`) and 8050/8250 v2.7 (`901887-01/901888-01`) ROM chips under
`${ECONOPET_ASSETS_DIR}/drive-roms` (`/opt/econopet/drive-roms`, outside
`media/rom` so drive ROM binaries are never packaged into the SD-card release
archive). Static ACME symbol tables generated from the pinned `cbmsrc` mapping
live in `fw/test/rom_oracle_symbols.h`.

The oracle and differential fuzz suites build and run automatically as part of
the standard `fw-test` and `fw` / `all` presets (with zero runtime skipping):

```sh
cmake --preset default
cmake --build --preset fw-test
ctest --preset fw --parallel --output-on-failure
```

To regenerate `fw/test/rom_oracle_symbols.h` (or local scratch `.bin`/`.sym`
fixtures) from a pinned `cbmsrc` checkout:

```sh
python3 tools/drive-roms/export_test_oracle.py \
    --emit-symbols-header fw/test/rom_oracle_symbols.h
```

`export_test_oracle.py --verify-roms-dir` (run automatically via the
`rom_oracle_verify` CTest setup fixture) SHA-256-verifies all cached drive ROM
chips against `drive-emulation-roms.json`. `fw/test/rom_oracle.c` compiles in an
isolated `RelWithDebInfo` static library (`rom_oracle_model`, `-O2 -g -DNDEBUG`)
without propagating optimization or `NDEBUG` to `Debug` test or firmware code,
verifies chip sizes and `DSKINT:RM10` checksums on load, and models RIOT
RAM/stack and SRAM mirrors, idle RIOT ports, model configuration, controller
reset rendezvous, synchronous sector jobs, and split IEEE-488
`LISTEN`/`TALK`/`UNLISTEN` bus transactions.

| Setting | Purpose |
| --- | --- |
| `ECONOPET_DRIVE_ROMS_DIR` | Override the cached drive-ROM chip directory (default `/opt/econopet/drive-roms`) |
| `ECONOPET_FUZZ_SEED` | Nonzero decimal or `0x` replay seed |
| `ECONOPET_FUZZ_ITERATIONS` | Positive iteration count (default 10,000 per routine and model) |
| `ECONOPET_FUZZ_SESSIONS` | Stateful Layer 2 session count per model (default 30 x 25 ops) |

Oracle self-tests cover boot/reset, short and chained ordinary streams, append,
replace, complete 96-byte BASIC directory output, non-EOI `LISTEN` chunking,
secondary reselection, unopened `SA 1` `SAVE` sink, block commands, rename,
scratch, copy, validate, duplicate, REL growth/readback, missing media (including
mechanical `BUMP`), write protection, verify/read errors, and fatal abort
invariants for stalled `GET`, missing ROMs, and corrupted `RM10` checksums. Layer 1 differential fuzzing (`dos_fuzz`) compares
`CMDSET`/`PARSE`/`TAGCMD`/`ALLDRS`/`FS1SET`, `SIMPRS`/`SETANY`,
`FNDLMT`/`TRCMBF`/`TRNAME`/`COMPAR`, `ERRMSG`/`BCDDEC`/`HEXDEC`/`GETERC`, `OPTSCH`,
`FNDREL`, `NULBUF`, and `SSCALC`/`SSSCAL` against the 6502 ROM across 4040r2,
8050, and 8250 (240,000 default cases). Layer 2 stateful differential fuzzing
(`session_nonrel_4040`, `session_nonrel_8050`, `session_nonrel_8250`) runs
multi-command non-REL sessions across empty and near-full dual drives, asserting
exact byte/EOI, status, stall, and sector-by-sector disk parity after every
operation (REL session fuzzing and the Milestone 4 production cutover remain
pending).

### Host oracle evidence

All cbmsrc links below pin commit
`01bd60f162ef92212ef0cb67546ae8f42be34168`. The
[manifest](drive-emulation-roms.json) selects 4040r2 and the shared MPI DOS 2.7
main ROM with single-sided 8050 or double-sided 8250 configuration.

| Behavior | Target peripheral/ROM | Primary source and routine | Required observable result | EconoPET code and test | Corroboration |
| --- | --- | --- | --- | --- | --- |
| Boot and buffer layout | 4040r2, 8050/8250 MPI | [4040 DIAGOK](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/dskint), [DOS 2.7 BEGIN/CONFIG](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin), both `ramvar`/`romtbl:BUFIND` | All 15 pages retain physical aliases, NAMBUF is `$41B4` or `$43B8`, device addresses are 8..11 | `rom_oracle.c`, `boot_and_memory_map` | Pinned MAME [c2040_main_mem](https://github.com/mamedev/mame/blob/9d8a6727a206fc822b8b69d67a51e6fd7dbf4d4b/src/devices/bus/ieee488/c2040.cpp), [c8050_main_mem](https://github.com/mamedev/mame/blob/9d8a6727a206fc822b8b69d67a51e6fd7dbf4d4b/src/devices/bus/ieee488/c8050.cpp) |
| Cold reset | All selected models | Both `dskint:RM10/RAMTST`, [MPI RESET1/RESET2](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/main), manifest-pinned 901466-04 `$FC04..$FC53` | Page sums equal chip base pages, controller jobs stay parked during RAM tests, startup status returns after `U:` | `export_test_oracle.py`, `rom_self_checksums`, `warm_and_cold_reset` | Pinned MAME ROM identities and shared controller/main RAM maps |
| Consumed data, `LISTEN` framing, and directory stream | All selected models | Both `ieee:DCDE/LISTEN/LSN25/TALK/TLK30`, `tst2:PUT`, `tst4:GET/GETERC`, [CLSWRT](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close), `lstdir:STDIR/DIR1/DIR3`, `trnsfr:NEWDIR/GETNAM/MSGFRE` | Non-EOI chunks defer `CMDWAT`, secondary reselection updates `ORGSA`, unopened `SA 1` sinks bytes, `GET` advances after latch (stalls abort), zero/one-byte files return `X,0,2,X`, and `$1` emits the exact 96-byte BASIC stream | `rom_oracle_listen`, `rom_oracle_listen_put`, `rom_oracle_unlisten`, `rom_oracle_talk_get`, `listen_chunking_reselection_and_save_sink`, `duplicate_and_directory`, `stalled_get_aborts` | [IEEE source catalog](../../docs/dev/PET/ieee-sources.md), Pagetable IEEE-488/DOS series, MAME RIOT polarity |
| Controller error translation | All selected models | Both `jobs`, `erproc:ERROR`, [DOS 2.7 OPTSCH](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup) | Controller 5 becomes DOS 23, controller 7 becomes DOS 25, controller 8 becomes DOS 26, absent SEEK reaches native model-specific errors | `controller_job`, `controller_failures`, `controller_verify_error`, `absent_media` | [IEEE source catalog](../../docs/dev/PET/ieee-sources.md) controller references |
| ATN `CMDNUM` reset and `SEEK` vs. `SECSEK` | 4040r2, 8050/8250 MPI | [DOS 2.7 ATNIRQ](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee), [DOS 2.7 JERROR](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc), [MPI SETJOB](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/main), [MPI SEEK/SECSEK](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/cmds), 901466-04 `LFDA5`/`LFE82..LFECF` | DOS 2.7 ATN sets `CMDNUM = $FF` so post-`OPEN` read errors preserve peer channels, `SEEK` (`$B0`) ignores stale `HDRS+3` sectors and populates `HDRS[0..4]`, and DOS 2.7 `SECSEK` (`$B8`) reports `29, DISK ID MISMATCH` on ID mismatch without overwriting `HDRS` | `atn_begin`, `controller_job`, `atn_cmdnum_and_sector_seek` | Pinned MAME `c2040.cpp`/`c8050.cpp` and `901466-04` controller disassembly |
| REL arithmetic and marker fill | All selected models | [4040 FNDREL/DIV120](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/fndrel), [DOS 2.7 FNDREL/DIV006](https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/fndrel), both `nulbuf:ADDNR`, `ssutil:SSCALC`, DOS 2.7 `SSSCAL` | Exact group/side/index/offset, all 256 fill bytes and NR, native block count | `dos_fuzz_test.c` | Independent execution through the repository-pinned `m6502.h` NMOS interpreter |
| Parser, `COMPAR`, `OPTSCH`, and `ERRMSG` | All selected models | Both `parsex:CMDSET/PARSE/TAGCMD/SIMPRS`, `setdrv:SETDRV/ALLDRS/FS1SET/SETANY`, `trnsfr:FNDLMT/TRCMBF/TRNAME`, `lookup:OPTSCH/COMPAR`, `erproc:ERRMSG/HEXDEC`, `tst4:GETERC` | Exact `CMDSIZ`/`FILTBL`/`IMAGE`/`TYPFLG` (including `$4301,X` `$4400 -> $4000` mirror on `:FILE` and `STRUCT-1` `DSKCPY` mask), `TRNAME` 1-byte `do...while`, `$A0`-literal `COMPAR`, `SCHTBL`/`NODRV` 74, and 2- vs. 3-digit `HEXDEC` + `ERRTAB` token expansion | `dos_parsex.c`, `dos_setdrv.c`, `dos_trnsfr.c`, `dos_lookup.c`, `dos_erproc.c`, `dos_tst4.c`, `dos_fuzz_test.c`, `dos_core_test.c` | 240,000 differential trials against `m6502.h` + Pagetable DOS reference |

This oracle abstracts the 6504 controller at sector-job boundaries. It does not
qualify electrical IEEE timing, controller flux/format fidelity, host mount
durability, FIFO snapshot semantics, or complete main-ROM compatibility.
