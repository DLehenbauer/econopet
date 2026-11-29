// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: addrel. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel#L5

/** Run `ADDR1..AR40` preflight and initial link setup, returning false if 8250 `ADDBIG` needs 0 blocks. */
bool dos_addr1_preflight(dos_ctx_t* const ctx, bool* const one_more_out) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addrel#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel#L5
    //
    // Preserves exact byte-wide span rounding, `BIGFIL` (`52`) checks, `SSCALC`/`SSSCAL`
    // preflight (including 8250's comparison of `NBTEMP` low byte against `T1` when
    // high bytes match), and `AR40`'s conditional `WRTOUT` when adding `> 1` block.
    dos_unit_t* const unit = ctx->unit;
    dos_numfre(ctx);

    const uint8_t lx = unit->lindx;
    const uint8_t rs_m1 = (uint8_t)(unit->rs[lx] - 1u);
    if ((unsigned int)rs_m1 + (unsigned int)unit->relptr >= DISKIMAGE_SECTOR_SIZE) {
        unit->ssind = (uint8_t)(unit->ssind + DISKIMAGE_SECTOR_LINK_SIZE);
        if (unit->ssind == 0u) {
            ++unit->ssnum;
            unit->ssind = DOS_REL_POINTER_OFFSET;
        }
    }

    dos_setssp(unit, (uint8_t)(unit->r1 + DISKIMAGE_SECTOR_LINK_SIZE));
    if (unit->ssnum >= DOS_REL_SIDE_COUNT) {
        if (!dos_bigrel(unit)) {
            dos_cmderr(ctx, DOS_ERR_BIGFIL);
        }
        unit->ssnum = 0u;
        ++unit->grpnum;
    }

    const bool borrow_ind = unit->ssind < unit->r1;
    const uint8_t t3 =
        borrow_ind ? (uint8_t)(unit->ssind - unit->r1 - DOS_REL_POINTER_OFFSET) : (uint8_t)(unit->ssind - unit->r1);
    bool r2_one_block = false;

    if (!dos_bigrel(unit)) {
        const uint8_t t4 = (uint8_t)(unit->ssnum - unit->r0 - (borrow_ind ? 1u : 0u));
        const uint16_t needed = dos_sscalc(unit, t4, t3, t4);
        const uint8_t t2 = (uint8_t)(needed >> 8u);
        const uint8_t t1 = (uint8_t)needed;
        if (t2 == 0u && (uint8_t)(t1 - 1u) == 0u) {
            r2_one_block = true;
        }
        const uint8_t free_hi = (uint8_t)(unit->nbtemp >> 8u);
        const uint8_t free_lo = (uint8_t)unit->nbtemp;
        if (t2 > free_hi || (t2 == free_hi && free_lo < t1)) {
            dos_cmderr(ctx, DOS_ERR_BIGFIL);
        }
    } else {
        const int diff_ss = (int)unit->ssnum - (int)unit->r0 - (borrow_ind ? 1 : 0);
        uint8_t t4 = (uint8_t)diff_ss;
        if (diff_ss < 0) {
            ++unit->r3;
            t4 = (uint8_t)(t4 + DOS_REL_SIDE_COUNT);
        }
        unit->r3 = (uint8_t)(unit->grpnum - unit->r3);
        const uint32_t res = dos_ssscal(unit->r3, t4, t3);
        const uint8_t res_hi = (uint8_t)(res >> 8u);
        const uint8_t res_lo = (uint8_t)res;
        if (res_hi == 0u) {
            if (res_lo == 0u) {
                return false;
            }
            if ((uint8_t)(res_lo - 1u) == 0u) {
                r2_one_block = true;
            }
        }
        const uint8_t free_hi = (uint8_t)(unit->nbtemp >> 8u);
        const uint8_t free_lo = (uint8_t)unit->nbtemp;
        if (res_hi > free_hi || (res_hi == free_hi && free_lo < unit->t1)) {
            dos_cmderr(ctx, DOS_ERR_BIGFIL);
        }
    }

    // `AR40`: advance `NR` from current last block's `LSTCHR`, allocate first new block, and link.
    unit->nr[lx] = (uint8_t)(dos_drdbyt(unit, 1u) + 1u);
    dos_nxtts(ctx);
    dos_setlnk(unit);
    if (!r2_one_block) {
        dos_wrtout(ctx);
    }
    *one_more_out = r2_one_block;
    return true;
}

/** Step `AR45/AR50..AR70` within `DOS_SLICE_SECTORS`, returning true if more slices remain. */
bool dos_addrel_loop(dos_ctx_t* const ctx, bool* const one_more, bool* const finish_tail) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addrel#L99
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel#L110
    //
    // `AR45..AR70` formats each newly allocated data block (`NULBUF` + `SETLNK` or `NULLNK`),
    // allocates new side sectors via `NEWSS` whenever `GSSPNT` wraps to `0`, appends `(hdr_trk, hdr_sec)`
    // via `PUTSS` until `(GRPNUM, SSNUM, SSIND)` is reached, and writes the final side sector
    // and BAM before repositioning via `FNDREL -> DBLBUF -> SSPOS -> POSITN`.
    dos_unit_t* const unit = ctx->unit;
    dos_rel_bulk_t* const grow = &unit->bulk.rel;
    while (!*finish_tail) {
        if (grow->phase == DOS_REL_GROW_BLOCK) {
            // Allocation may flush and replace the cached BAM, so start each block with a full budget.
            if (ctx->sector_io_count != 0u) {
                return true;
            }
            if (*one_more) {
                dos_dblbuf(ctx);
                dos_sethdr(unit);
                dos_nulbuf(ctx);
                dos_nullnk(unit);
            } else {
                dos_dblbuf(ctx);
                dos_sethdr(unit);
                dos_nxtts(ctx);
                dos_setlnk(unit);
                dos_nulbuf(ctx);
            }

            dos_wrtout(ctx);
            dos_getlnk(unit);
            grow->link_trk = unit->track;
            grow->link_sec = unit->sector;
            dos_gethdr(unit);
            grow->hdr_sec = unit->sector;
            grow->hdr_trk = unit->track;
            grow->phase = dos_gsspn(unit) == 0u ? DOS_REL_GROW_SIDE : DOS_REL_GROW_PUTSS;
        }

        if (grow->phase == DOS_REL_GROW_SIDE) {
            if (dos_newss(ctx)) {
                return true;
            }
            dos_setssp(unit, DOS_REL_POINTER_OFFSET);
            ++unit->r0;
            grow->phase = DOS_REL_GROW_PUTSS;
        }

        dos_putss(unit, grow->hdr_trk);
        dos_putss(unit, grow->hdr_sec);
        unit->sector = grow->link_sec;
        unit->track = grow->link_trk;
        grow->phase = DOS_REL_GROW_BLOCK;

        if (grow->link_trk == 0u) {
            *finish_tail = true;
            break;
        }
        if (dos_bigrel(unit) && unit->r5 < unit->grpnum) {
            *one_more = false;
            continue;
        }
        if (unit->r0 != unit->ssnum) {
            *one_more = false;
            continue;
        }
        const uint8_t ptr = dos_gsspn(unit);
        if (ptr < unit->ssind) {
            *one_more = false;
        } else if (ptr == unit->ssind) {
            *one_more = true;
        } else {
            *finish_tail = true;
            break;
        }
    }

    // `AR65..AR70`: write final side sector + BAM and reposition to target record.
    if (grow->phase != DOS_REL_GROW_POSITION) {
        if (ctx->sector_io_count != 0u) {
            return true;
        }
        const uint8_t end_ptr = dos_gsspn(unit);
        dos_ssdir(unit, 0u);
        uint8_t* const ss_page = unit->bufs[unit->dirbuf_buf];
        ss_page[0] = 0u;
        ss_page[1] = (uint8_t)(end_ptr - 1u);
        dos_wrtss(ctx);
        (void)dos_watjob(ctx, dos_ss_slot(unit));
        dos_mapout(ctx);
        dos_fndrel(unit);
        dos_dblbuf(ctx);
        // Repositioning can read both data buffers. Do not combine it with metadata writes.
        grow->phase = DOS_REL_GROW_POSITION;
        return true;
    }
    if (dos_sspos(ctx)) {
        dos_setflg(unit, DOS_LRF);
        dos_cmderr(ctx, DOS_ERR_NOREC);
    }
    dos_positn(ctx);
    return false;
}

/** Prepare `ADRELS` end-of-file state prior to `FNDREL` or `CYEXT` (`addrel:ADRELS`). */
void dos_adrels(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addrel#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel#L190
    //
    // `ADRELS` (and 4040's inline `ADDREL` prologue) runs `SETDRN`, `SSEND`, and `POSBUF`,
    // saves `(GRPNUM, SSNUM, SSIND)` into `(R5/R3, R0, R1)`, and clears `RECPTR = 0`.
    dos_unit_t* const unit = ctx->unit;
    unit->bulk.rel = (dos_rel_bulk_t){0};
    dos_setdrn(unit);
    dos_ssend(ctx);
    dos_posbuf(ctx);
    if (dos_bigrel(unit)) {
        unit->r5 = unit->grpnum;
        unit->r3 = unit->grpnum;
    }
    unit->r1 = unit->ssind;
    unit->r0 = unit->ssnum;
    unit->recptr = 0u;
}
