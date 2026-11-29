// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: rel3. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel3#L12

// Declare local helpers used before their ROM-ordered definitions.
static void dos_rd25(dos_unit_t* const unit, const uint8_t byte);

/** Advance REL talker by one byte or across record/buffer boundaries (`rel3:RDREL`). */
void dos_rdrel(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel3#L12
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel3#L12
    //
    // `RDREL` reports `50, RECORD NOT PRESENT` at `RD05` if `LRF` is already set,
    // advances via `RD40` when `BUFTAB == LSTCHR`, or increments `BUFTAB` (crossing
    // `NRBUF` on wrap to `0`) and prepares the next byte at `RD15`.
    dos_unit_t* const unit = ctx->unit;
    if (dos_tstflg(unit, DOS_LRF) != 0u) {
        dos_rd05(ctx);
    }
    if (unit->model == DOS_MODEL_4040) {
        dos_setflg(unit, DOS_GETFLG);
    }

    const uint8_t act = dos_getact(unit);
    const uint8_t lx = unit->lindx;
    if (unit->buftab[act] == unit->lstchr[lx]) {
        dos_rd40(ctx);
        return;
    }

    unit->buftab[act] = (uint8_t)(unit->buftab[act] + 1u);
    if (unit->buftab[act] == 0u) {
        dos_nrbuf(ctx);
    }
    dos_rd15(unit);
}

/** Latch byte at `BUFTAB[active]` into `CHNDAT`/`CHNRDY` (`rel3:RD15..RD30`). */
void dos_rd15(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel3#L29
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel3#L27
    //
    // `RD15..RD20` reads `(BUFTAB,X)` and falls into `RD25`.
    const uint8_t act = dos_getact(unit);
    const uint8_t byte = unit->bufs[unit->bufpage[act]][unit->buftab[act]];
    dos_rd25(unit, byte);
}

/** Latch `byte` into `CHNDAT[lindx]` with `RNDRDY` or `RNDEOI` (`rel3:RD25..RD30`). */
static void dos_rd25(dos_unit_t* const unit, const uint8_t byte) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel3#L33
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel3#L31
    //
    // `RD25..RD30` stores `.A` into `CHNDAT[LINDX]` and sets `CHNRDY` to `RNDEOI` (`$81`)
    // when `BUFTAB == LSTCHR` or `RNDRDY` (`$89`) otherwise.
    const uint8_t act = dos_getact(unit);
    const uint8_t lx = unit->lindx;
    unit->chndat[lx] = byte;
    unit->chnrdy[lx] = unit->buftab[act] == unit->lstchr[lx] ? DOS_RNDEOI : DOS_RNDRDY;
}

/** Advance to next record via `NXTREC` and latch `CHNDAT`/`CHNRDY` (`rel3:RD40`). */
void dos_rd40(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel3#L45
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel3#L43
    //
    // `RD40` runs `NXTREC` and latches `DATA` (`CR` on `LRF` or the first record byte,
    // including `$FF` on an unwritten record) via `RD25`.
    dos_nxtrec(ctx);
    dos_rd25(ctx->unit, ctx->unit->data);
}

/** Latch `CR` with `RNDEOI` and unwind with `50, RECORD NOT PRESENT` (`rel3:RD05`). */
_Noreturn void dos_rd05(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel3#L51
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel3#L49
    //
    // `RD05` primes `CHNDAT = CR` with `CHNRDY = RNDEOI` (preserving the REL channel in
    // `CMDER3` because `TYPFIL == RELTYP`) and unwinds with `50, RECORD NOT PRESENT`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t lx = unit->lindx;
    unit->chndat[lx] = DOS_CR;
    unit->chnrdy[lx] = DOS_RNDEOI;
    dos_cmderr(ctx, DOS_ERR_NOREC);
}
