// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: tst3. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L6

// Declare local helpers used before their ROM-ordered definitions.
static void alloc_channel(dos_ctx_t* const ctx, const uint8_t buf_count, const bool is_write);

/** Allocate a write channel with `buf_count` buffers on `unit->sa` (`GETWCH`). */
void dos_getwch(dos_ctx_t* const ctx, const uint8_t buf_count) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3#L6
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L6
    //
    // `GETWCH` enters `GETR2` with `C = 1` (setting `$80` write bit in `LINTAB`).
    alloc_channel(ctx, buf_count, true);
}

/** Shared implementation of `GETRCH` (`is_write == false`) and `GETWCH` (`is_write == true`). */
static void alloc_channel(dos_ctx_t* const ctx, const uint8_t buf_count, const bool is_write) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3#L9
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L9
    //
    // `GETR2..GETR4` frees any prior channel on `SA`, allocates `LINDX` via `FNDLNX`,
    // writes `LINDX` (`| $80` on write) into `LINTAB[SA]`, resets `BUF0`/`BUF1` (plus
    // `SS` on DOS 2.7), and allocates `0..2` pool buffers (`GBERR -> RELBUF + 70` on failure).
    dos_unit_t* const unit = ctx->unit;
    dos_frechn(unit);
    const uint8_t lx = dos_fndlnx(ctx);
    unit->lindx = lx;
    if (lx < DOS_FILE_CHANNELS) {
        unit->dir_published &= (uint8_t)~(1u << lx);
    }
    unit->lintab[unit->sa] = is_write ? (uint8_t)(lx | 0x80u) : lx;
    unit->buf0[lx] = DOS_UNUSED;
    unit->buf1[lx] = DOS_UNUSED;
    if (unit->model != DOS_MODEL_4040) {
        unit->ss[lx] = DOS_UNUSED;
    }

    if (buf_count >= 1u) {
        const uint8_t b0 = dos_getbuf(unit);
        if ((b0 & 0x80u) != 0u) {
            dos_relbuf(unit);
            dos_cmderr(ctx, DOS_ERR_NOCHNL);
        }
        unit->buf0[lx] = b0;
    }
    if (buf_count >= 2u) {
        const uint8_t b1 = dos_getbuf(unit);
        if ((b1 & 0x80u) != 0u) {
            dos_relbuf(unit);
            dos_cmderr(ctx, DOS_ERR_NOCHNL);
        }
        unit->buf1[lx] = b1;
    }
}

/** Allocate a read channel with `buf_count` buffers on `unit->sa` (`GETRCH`). */
void dos_getrch(dos_ctx_t* const ctx, const uint8_t buf_count) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3#L9
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L9
    //
    // `GETRCH` enters `GETR2` with `C = 0` (read-channel `LINTAB` encoding).
    alloc_channel(ctx, buf_count, false);
}

/** Release channel and buffers bound to `unit->sa` unless `sa == 15` (`FRECHN`). */
void dos_frechn(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3#L46
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L54
    //
    // `FRECHN` ignores `SA == 15`, clears `LINTAB[SA] = $FF` (and `CHNRDY[LINDX] = 0` on
    // DOS 2.7), releases buffers via `RELBUF`, and sets bit `LINDX` free in `LINUSE` (`RELINX`).
    // Every caller guards `SA != CMDSA` and passes a file/internal SA (`0..14`, `17`, `18`).
    if (unit->sa == DOS_CMDSA || unit->sa > DOS_MAXSA) {
        return;
    }
    const uint8_t entry = unit->lintab[unit->sa];
    if (entry == DOS_UNUSED) {
        return;
    }
    const uint8_t lx = entry & 0x3fu;
    unit->lindx = lx;
    if (lx < DOS_FILE_CHANNELS) {
        unit->dir_published &= (uint8_t)~(1u << lx);
    }
    unit->lintab[unit->sa] = DOS_UNUSED;
    if (unit->model != DOS_MODEL_4040) {
        unit->chnrdy[lx] = DOS_NOTRDY;
    }
    dos_relbuf(unit);
    unit->linuse |= (uint8_t)(1u << lx);
}

/** Release `BUF0[lindx]`, `BUF1[lindx]`, and `SS[lindx]` back to `BUFUSE` (`RELBUF`). */
void dos_relbuf(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3#L79
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L94
    //
    // `RELBUF` marks `BUF0,X`, `BUF1,X`, and `SS,X` `$FF` and returns any assigned buffers via `FREBUF`.
    const uint8_t lx = unit->lindx;
    if (unit->buf0[lx] != DOS_UNUSED) {
        const uint8_t b = unit->buf0[lx];
        unit->buf0[lx] = DOS_UNUSED;
        dos_frebuf(unit, b);
    }
    if (unit->buf1[lx] != DOS_UNUSED) {
        const uint8_t b = unit->buf1[lx];
        unit->buf1[lx] = DOS_UNUSED;
        dos_frebuf(unit, b);
    }
    if (unit->ss[lx] != DOS_UNUSED) {
        const uint8_t b = unit->ss[lx];
        unit->ss[lx] = DOS_UNUSED;
        dos_frebuf(unit, b);
    }
}

/** Allocate the highest-numbered free buffer (`11..0` since `15..12` stay marked used in `BUFUSE`) (`GETBUF`). */
uint8_t dos_getbuf(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3#L110
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L129
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L6
    //
    // `GETBUF` (`JGETBF` on DOS 2.7, with the `4040-revision2` `tst3:123` `WAITR2`
    // overlay on 4040) rotates `BUFUSE` from bit `15` down to `0`, claims the highest
    // `0` bit, clears `JOBS[x] = 0`, sets `LSTJOB[x] = DRVNUM`, and stores `x` in `TEMP+1` (`T1`).
    // Known 4040 gap: an exhausted read-channel allocation enters with carry clear,
    // and the native 16 rotations clear BUFUSE bit 15. A subsequent allocation may
    // select 15, whose JOBS and LSTJOB addresses alias other ROM RAM locations.
    // The C tables do not model those aliases, so preserving that bit change alone
    // would cause out-of-bounds access. See the buffer-pressure oracle test.
    unit->t1 = DOS_UNUSED;
    for (int x = 15; x >= 0; --x) {
        const uint16_t mask = (uint16_t)(1u << (unsigned int)x);
        if ((unit->bufuse & mask) == 0u) {
            unit->bufuse |= mask;
            unit->jobs[x] = 0u;
            unit->lstjob[x] = unit->drvnum;
            unit->t1 = (uint8_t)x;
            return (uint8_t)x;
        }
    }
    return DOS_UNUSED;
}

/** Clear bit `buf & 0x0F` in `BUFUSE` (`FREBUF`). */
void dos_frebuf(dos_unit_t* const unit, const uint8_t buf) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3#L137
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L168
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L8
    //
    // `FREBUF` (`JFREBF` on DOS 2.7) masks `.A & $0F` and clears that bit in `BUFUSE`.
    const uint8_t idx = buf & 0x0fu;
    unit->bufuse &= (uint16_t)~(1u << idx);
}

/** Free secondary addresses `14..1` without touching `SA 0` or `SA 15` (`CLRCHN`). */
void dos_clrchn(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3#L151
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L183
    //
    // `CLRCHN` loops `SA` from `14` down to `1` (`BNE CLRC1`), stopping at `SA == 0`.
    for (uint8_t sa = 14u; sa >= 1u; --sa) {
        unit->sa = sa;
        dos_frechn(unit);
    }
}

/** Free secondary addresses `14..0` whose active `LSTJOB` belongs to `unit->drvnum` (`CLDCHN`). */
void dos_cldchn(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3#L158
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L191
    //
    // `CLDCHN` scans `SA = 14..0` (`BPL CLSD`) and frees open channels whose active
    // buffer's `LSTJOB & 1` equals `DRVNUM`.
    for (int sa = 14; sa >= 0; --sa) {
        unit->sa = (uint8_t)sa;
        const uint8_t entry = unit->lintab[sa];
        if (entry == DOS_UNUSED) {
            continue;
        }
        unit->lindx = entry & 0x3fu;
        const uint8_t act = dos_getact(unit);
        if (act < DOS_PAGE_COUNT && (unit->lstjob[act] & 1u) == (unit->drvnum & 1u)) {
            dos_frechn(unit);
        }
    }
}

/** Allocate the lowest free `LINDX` (`0..5`), unwinding with `70,NO CHANNEL` if none is free (`FNDLNX`). */
uint8_t dos_fndlnx(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst3#L180
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst3#L216
    //
    // `FNDLNX` scans `LINUSE` from bit `0` upward (`1 = free, 0 = used`), clearing the
    // claimed bit or unwinding with `70,NO CHANNEL` when all 6 file channels are busy.
    dos_unit_t* const unit = ctx->unit;
    for (uint8_t y = 0u; y < DOS_FILE_CHANNELS; ++y) {
        const uint8_t mask = (uint8_t)(1u << y);
        if ((unit->linuse & mask) != 0u) {
            unit->linuse &= (uint8_t)~mask;
            return y;
        }
    }
    dos_cmderr(ctx, DOS_ERR_NOCHNL);
}
