// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: rel4. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel4#L13

// Declare local helpers used before their ROM-ordered definitions.
static bool dos_fndlst(dos_unit_t* const unit, uint8_t* const r2_inout, uint8_t* const found_y);

/** Compute `LSTCHR[lindx]` for the current REL record (`rel4:SETLST`). */
void dos_setlst(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel4#L13
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel4#L13
    //
    // `SETLST` scans backward from `NR - 1` (`$FF` when `NR == 2`), checking the
    // prefetched following buffer first via `DBLBUF` when the record spans a block seam.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t lx = unit->lindx;
    const uint8_t nr = unit->nr[lx];
    unit->r1 = nr == DISKIMAGE_SECTOR_LINK_SIZE ? 0xffu : (uint8_t)(nr - 1u);
    uint8_t r2 = unit->rs[lx];

    const uint8_t cur_pnt = dos_getpnt(unit);
    uint8_t found = 0u;
    if (cur_pnt > unit->r1) {
        dos_dblbuf(ctx);
        if (dos_fndlst(unit, &r2, &found)) {
            unit->lstchr[unit->lindx] = found;
            dos_dblbuf(ctx);
            return;
        }
        dos_dblbuf(ctx);
        unit->r1 = 0xffu;
    }

    if (dos_fndlst(unit, &r2, &found)) {
        unit->lstchr[unit->lindx] = found;
    } else {
        unit->lstchr[unit->lindx] = dos_getpnt(unit);
    }
}

/** Scan active buffer backward from `unit->r1` for a nonzero byte (`rel4:FNDLST`). */
static bool dos_fndlst(dos_unit_t* const unit, uint8_t* const r2_inout, uint8_t* const found_y) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel4#L63
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel4#L63
    //
    // `FNDLST` steps `.Y` backward from `R1` down to offset `2` while decrementing `R2`
    // (updating `*r2_inout` for cross-sector `SETLST` continuation), returning `C = 1`
    // (`true`) on the first nonzero byte (`$FF` empty marker or trailing record character).
    dos_set00(unit);
    const uint8_t* const page = unit->bufs[unit->dirbuf_buf];
    uint8_t y = unit->r1;
    for (;;) {
        if (page[y] != 0u) {
            *found_y = y;
            return true;
        }
        --y;
        if (y < DISKIMAGE_SECTOR_LINK_SIZE) {
            *r2_inout = (uint8_t)(*r2_inout - 1u);
            return false;
        }
        *r2_inout = (uint8_t)(*r2_inout - 1u);
        if (*r2_inout == 0u) {
            *r2_inout = (uint8_t)(*r2_inout - 1u);
            return false;
        }
    }
}
