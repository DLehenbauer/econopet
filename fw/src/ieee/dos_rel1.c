// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: rel1. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1#L11

/** Advance to the next sequential record on `LINDX` (`rel1:NXTREC`). */
void dos_nxtrec(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1#L11
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1#L11
    //
    // 4040 clears `GETFLG | OVRFLO`, whereas DOS 2.7 clears only `OVRFLO` so `DYFILE`
    // (`$40`) remains latched until `CLSREL`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t clr_mask = unit->model == DOS_MODEL_4040 ? (uint8_t)(DOS_GETFLG | DOS_OVRFLO) : DOS_OVRFLO;
    dos_clrflg(unit, clr_mask);

    const uint8_t lx = unit->lindx;
    // Both callers (`OPNRCH`/`OPNWCH` via `RD40` with cleared flags, and `RDREL`/`WRTREL`
    // after gating on `LRF == 0`) guarantee `LRF` is clear on entry to `NXTREC`.
    // Every caller enters `NXTREC` with `LRF` clear (after `RD40` or `CLREC`).
    vet(dos_tstflg(unit, DOS_LRF) == 0u, "NXTREC entered with LRF already set");

    if (++unit->nbkl[lx] == 0u) {
        ++unit->nbkh[lx];
    }

    if (unit->nr[lx] == 0u) {
        dos_setflg(unit, DOS_LRF);
        const uint8_t act = dos_getact(unit);
        unit->lstchr[lx] = unit->buftab[act];
        unit->data = DOS_CR;
        return;
    }

    if (dos_getpnt(unit) >= unit->nr[lx]) {
        dos_nrbuf(ctx);
    }

    dos_setpnt(unit, unit->nr[unit->lindx]);
    const uint8_t act = dos_getact(unit);
    unit->data = unit->bufs[unit->bufpage[act]][unit->buftab[act]];
    dos_clrflg(unit, clr_mask);

    bool carry = false;
    bool z_unused = false;
    const uint8_t next_nr = dos_addnr(unit, &carry, &z_unused);
    dos_nxout(ctx, next_nr, carry);
}

/** Shared record-end handler `NXOUT` (`rel1:NXOUT`) used by both `NXTREC` and `POSITN`. */
void dos_nxout(dos_ctx_t* const ctx, const uint8_t next_nr, const bool crosses) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1#L46
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1#L46
    //
    // `NXOUT` inspects `DRDBYT(0)` when the record end crosses a sector boundary (`C = 1`):
    // on the terminal block (`link == 0`), an exact wrap (`next_nr == 2`, `NXTR50`) runs
    // `SETLST` and parks `NR = 0` so the final complete record still reads normally before
    // the next `NXTREC` hits `LRF`, whereas a partial tail sets `LRF`, `LSTCHR = BUFTAB`, and `DATA = CR`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t lx = unit->lindx;
    if (crosses && dos_drdbyt(unit, 0u) == 0u) {
        if (next_nr == DISKIMAGE_SECTOR_LINK_SIZE) {
            unit->nr[lx] = next_nr;
            dos_setlst(ctx);
            unit->nr[unit->lindx] = 0u;
            return;
        }
        dos_setflg(unit, DOS_LRF);
        const uint8_t act = dos_getact(unit);
        unit->lstchr[lx] = unit->buftab[act];
        unit->data = DOS_CR;
        return;
    }
    unit->nr[lx] = next_nr;
    dos_setlst(ctx);
}

/** Advance active REL data buffer across its forward link, flushing dirty data (`rel1:NRBUF`). */
void dos_nrbuf(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel1#L92
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel1#L92
    //
    // Dirty outgoing buffers call `WRTOUT`, swap via `DBLBUF`, reload if `TSTWRT`,
    // and skip read-ahead. Clean outgoing buffers swap, reload if `TSTWRT`, inspect
    // `RDLNK`, and start a read-ahead job on the alternate buffer when `TRACK != 0`.
    dos_unit_t* const unit = ctx->unit;
    dos_setdrn(unit);
    dos_rdlnk(unit);

    bool dirty = false;
    (void)dos_gaflgs(unit, NULL, &dirty);
    if (dirty) {
        dos_wrtout(ctx);
        dos_dblbuf(ctx);
        dos_setpnt(unit, DISKIMAGE_SECTOR_LINK_SIZE);
        if (dos_tstwrt(unit)) {
            dos_rdab(ctx);
            (void)dos_watjob(ctx, dos_getact(unit));
        }
        return;
    }

    dos_dblbuf(ctx);
    if (dos_tstwrt(unit)) {
        dos_rdab(ctx);
        (void)dos_watjob(ctx, dos_getact(unit));
    }
    dos_rdlnk(unit);
    if (unit->track == 0u) {
        return;
    }
    dos_dblbuf(ctx);
    dos_rdab(ctx);
    dos_dblbuf(ctx);
}
