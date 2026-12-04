// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include "fatal.h"
#include "rom_oracle.h"

/** Shared-SRAM base address of the 15-entry `JOBS` command/status queue. */
#define ORACLE_JOB_BASE 0x1003u

/** Unexecuted RIOT-mirror address pushed as `PC - 1` to catch top-level `RTS`. */
#define ORACLE_RETURN_TRAP 0x0300u

/** Shared-SRAM base address of the 15 eight-byte `HDRS` job headers. */
#define ORACLE_HEADER_BASE 0x1021u

/** Stride in bytes of each `HDRS` entry (`ID1, ID2, TRACK, SECTOR, ...`). */
#define ORACLE_HEADER_SIZE 8u

/** Shared-SRAM base address of the two-byte DOS 2.7 `PHASE` head-offset mailbox (`$10A1..$10A2`). */
#define ORACLE_PHASE_BASE 0x10a1u

/** Shared-SRAM controller handshake/ID byte (`$1000`, `ID` on 4040). */
#define ORACLE_CONTROLLER_FLAG 0x1000u

/** Maximum 6504 controller ticks per job (`~120M` covers a full 154-track D82 `FORMAT`). */
#define ORACLE_FDC_MAX_STEPS 140000000u

/** Controller `READ` job opcode (`$80 | drive`). */
#define ORACLE_READ 0x80u

/** Controller `WRITE` job opcode (`$90 | drive`). */
#define ORACLE_WRITE 0x90u

/** Controller `WVERFY` job opcode (`$A0 | drive`). */
#define ORACLE_VERIFY 0xa0u

/** Controller `SEEK` job opcode (`$B0 | drive`) that populates `HDRS` disk ID bytes. */
#define ORACLE_SEEK 0xb0u

/** Controller `SECSEK` sector-seek job opcode (`$B8 | drive`) used in DOS 2.7 recovery. */
#define ORACLE_SECTOR_SEEK 0xb8u

/** Controller `BUMP` head-restore job opcode (`$C0 | drive`). */
#define ORACLE_BUMP 0xc0u

/** Controller `JUMPC` jump opcode (`$D0`) used by `DSKINT` to park the 6504 during RAM tests. */
#define ORACLE_JUMP 0xd0u

/** Controller `EXEC` buffer-execute opcode (`$E0 | drive`) used by `FORMAT`. */
#define ORACLE_EXEC 0xe0u

/** Controller job completion code `1` (`00, OK`). */
#define ORACLE_OK 1u

/** Controller error `2` (block header not found, mapped to DOS `20` or `74` via `AUTOI`). */
#define ORACLE_NO_HEADER 2u

/** Controller error `3` (no sync character / empty drive slot, mapped to DOS `21` or `AUTOIT`/`JAUTOI` fallback). */
#define ORACLE_NO_SYNC 3u

/** Controller error `5` (data block checksum failure, mapped to DOS `23, READ ERROR`). */
#define ORACLE_CHECKSUM 5u

/** Controller error `7` (verify mismatch, mapped to DOS `25, WRITE ERROR`). */
#define ORACLE_VERIFY_ERROR 7u

/** Controller error `8` (write-protect tab active, mapped to DOS `26, WRITE PROTECT ON`). */
#define ORACLE_WRITE_PROTECT 8u

/** Controller error `11` (disk ID mismatch, mapped to DOS `29, DISK ID MISMATCH`). */
#define ORACLE_ID_MISMATCH 11u

/** Cached ROM bytes, static ACME symbol slice, and pre-resolved core addresses for one ROM family. */
struct rom_oracle_image_s {
    /** Directory path from which the ROM chips were loaded. */
    char directory[4096];
    /** Concatenated main-DOS ROM chip bytes (`$D000..$FFFF` on 4040, `$C000..$FFFF` on 8050/8250). */
    uint8_t rom[ROM_ORACLE_ROM_SIZE];
    /** 1 KiB 6504 controller RRIOT/MIOT ROM (`901466-04.bin` on 4040, `901869-01.bin` on 8050/8250). */
    uint8_t fdc_rom[ROM_ORACLE_FDC_ROM_SIZE];
    /** Lowest CPU address mapped to `rom[0]`. */
    uint16_t rom_start;
    /** Sorted static ACME symbol table from `rom_oracle_symbols.h`. */
    const rom_oracle_symbol_t* symbols;
    /** Number of entries in `symbols`. */
    size_t symbol_count;
    /** Pre-resolved addresses for hot ROM routines and zero-page/RAM variables. */
    rom_oracle_addrs_t addrs;
    /** True once `rom`, `fdc_rom`, `symbols`, and `addrs` have been loaded and validated. */
    bool loaded;
};

/** Map the active `dos_model_t` to its corresponding D64, D80, or D82 geometry type. */
static inline diskimage_type_t rom_oracle_image_type(const rom_oracle_t* const oracle) {
    switch (oracle->model) {
    case DOS_MODEL_4040:
        return diskimage_type_d64;
    case DOS_MODEL_8050:
        return diskimage_type_d80;
    case DOS_MODEL_8250:
        return diskimage_type_d82;
    default:
        vet(false, "unsupported oracle DOS model %u", oracle->model);
    }
    return diskimage_type_none;
}

/** Return a mutable pointer to the physical 1 KiB SRAM byte backing `address` (`$1000..$4FFF`). */
static inline uint8_t* rom_oracle_sram_byte(rom_oracle_t* const oracle, const uint16_t address) {
    return &oracle->sram[(address >> 12) - 1][address & 0x03ff];
}

/** Commit any pending written GCR sector blocks across both drive platters (`0..1`) to backing images. */
void rom_oracle_fdc_commit_flux(rom_oracle_t* oracle);

/** Reset 6504 VIA/RRIOT/stepper/platter state and boot the real controller ROM (`RESET` / `CNTLRI`) to `IDLE`. */
void rom_oracle_fdc_reset(rom_oracle_t* oracle);

/** React to a main-6502 shared-SRAM write (`$1000` reset handshake, `JOBS[]`, or DOS 2.7 `PHASE`). */
void rom_oracle_fdc_on_sram_write(rom_oracle_t* oracle, uint16_t physical, uint8_t value);

/** Flush any deferred DOS 2.7 optical WP-sensor IRQs across drives `0..1`. */
void rom_oracle_fdc_flush_pending_wpsw(rom_oracle_t* oracle);
