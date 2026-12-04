// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: romtbl. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L51
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/romtbl#L12

/** 4040 command initial table (`DOS_4040/romtbl:CMDTBL`, `PCMD = 8`). */
const uint8_t dos_cmdtbl_4040[11] = {'I', 'V', 'D', 'M', 'B', 'U', 'P', 'C', 'R', 'S', 'N'};

/** DOS 2.7 command initial table (`DOS_8250/romtbl:CMDTBL`, `PCMD = 9`). */
const uint8_t dos_cmdtbl_8250[12] = {'V', 'I', 'D', 'M', 'B', 'U', 'P', '&', 'C', 'R', 'S', 'N'};

/** Command structure masks (`STRUCT-1..LDCMD` in `DOS_4040/romtbl` and `DOS_8250/romtbl`). */
const uint8_t dos_struct_masks[5] = {
    0x51u, // DSKCPY (`PCMD - 1`: `%01010001`)
    0xddu, // RENAME (`PCMD + 0`: `%11011101`)
    0x1cu, // SCRATCH (`PCMD + 1`: `%00011100`)
    0x9eu, // NEW (`PCMD + 2`: `%10011110`)
    0x1cu, // LDCMD (`PCMD + 3`: `%00011100`)
};

/** Mode letters recognized by `CKTM` (`MODLST`: `R, W, A, M`). */
const uint8_t dos_modlst[4] = {'R', 'W', 'A', 'M'};

/** File-type letters recognized by `CKTM` (`TPLST`: `D, S, P, U, L`). */
const uint8_t dos_tplst[5] = {'D', 'S', 'P', 'U', 'L'};

/** Contiguous `TYPLST..TP2LST..IPBM` bytes on 4040 (`DOS_4040/romtbl`) for exact 4-bit `GETNAM` lookups. */
const uint8_t dos_getnam_type_rom_4040[26] = {
    'D', 'S', 'P', 'U',   'R',   'E',   'E',   'R',   'S',   'E', 'L', 'Q', 'G',
    'R', 'L', 0u,  0x3fu, 0x7fu, 0xbfu, 0xffu, 0x41u, 0x42u, 17u, 18u, 19u, 21u,
};

/** Contiguous `TYPLST..TP2LST..NTRK40` bytes on DOS 2.7 (`DOS_8250/romtbl`) for exact 4-bit `GETNAM` lookups. */
const uint8_t dos_getnam_type_rom_8250[26] = {
    'D', 'S', 'P', 'U',   'R',   'E',   'E',   'R',   'S',   'E', 'L', 'Q', 'G',
    'R', 'L', 0u,  0x3fu, 0x7fu, 0xbfu, 0xffu, 0x41u, 0x42u, 36u, 31u, 25u, 18u,
};

/** File-type letters recognized by `FS1SET` (`TYPLST`: `D, S, P, U, R`). */
const uint8_t dos_typlst[5] = {'D', 'S', 'P', 'U', 'R'};

/** 8050/8250 two-sided descending track-zone boundaries (`DOS_8250/romtbl:NTRK80`). */
const uint8_t dos_ntrk_8050[8] = {78, 65, 54, 40, 155, 142, 131, 117};

/** 8050/8250 sectors-per-zone table (`DOS_8250/romtbl:NSEC80`). */
const uint8_t dos_nsec_8050[4] = {23, 25, 27, 29};

/** 8050 single-sided BAM and initial directory track table (`DOS_8250/romtbl:BMT80S`). */
const uint8_t dos_bmt_80s[3] = {38, 38, 39};

/** 8050 single-sided BAM and initial directory sector table (`DOS_8250/romtbl:BMS80S`). */
const uint8_t dos_bms_80s[3] = {0, 3, 1};

/** 8250 double-sided BAM and initial directory track table (`DOS_8250/romtbl:BMT80D`). */
const uint8_t dos_bmt_80d[5] = {38, 38, 38, 38, 39};

/** 8250 double-sided BAM and initial directory sector table (`DOS_8250/romtbl:BMS80D`). */
const uint8_t dos_bms_80d[5] = {0, 3, 6, 9, 1};

/** 4040 sectors-per-zone table (`DOS_4040/romtbl:SECTRK`). */
const uint8_t dos_nsec_4040[4] = {17, 18, 19, 21};
