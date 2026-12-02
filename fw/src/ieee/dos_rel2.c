// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: rel2. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2#L10

// Declare local helpers used before their ROM-ordered definitions.
static void dos_wrtrel_wr40(dos_ctx_t* const ctx);
static void dos_clrec(dos_ctx_t* const ctx);

/** Store `unit->data` into current REL record, setting `OVRFLO` at `NR` (`rel2:RELPUT`). */
static void dos_relput(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2#L10
    //
    // `RELPUT` marks the active buffer dirty via `SDIRTY`, stores `DATA` at `BUFTAB`,
    // checks whether `BUFTAB + 1` (wrapping `0 -> 2` unless `NR == 0`) hits `NR`
    // (setting `OVRFLO` without advancing `BUFTAB`), or increments `BUFTAB` (`NRBUF` on `0`).
    dos_unit_t* const unit = ctx->unit;
    dos_sdirty(unit);
    const uint8_t act = dos_getact(unit);
    const uint8_t lx = unit->lindx;
    const uint8_t cur_off = unit->buftab[act];
    unit->bufs[unit->bufpage[act]][cur_off] = unit->data;

    uint8_t next_off = (uint8_t)(cur_off + 1u);
    if (next_off == 0u) {
        if (unit->nr[lx] == 0u) {
            dos_setflg(unit, DOS_OVRFLO);
            return;
        }
        next_off = DISKIMAGE_SECTOR_LINK_SIZE;
    }
    if (next_off == unit->nr[lx]) {
        dos_setflg(unit, DOS_OVRFLO);
        return;
    }

    unit->buftab[act] = (uint8_t)(cur_off + 1u);
    if (unit->buftab[act] == 0u) {
        dos_nrbuf(ctx);
    }
}

/** Write `unit->data` (and handle `EOI` padding / `ADDREL` extension) on a REL channel (`rel2:WRTREL`). */
void dos_wrtrel(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2#L54
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2#L54
    //
    // `WRTREL` accepts bytes directly via `RELPUT` when neither `LRF` nor `OVRFLO`
    // is set, latches `51` (`RECOVF`) in `ERWORD` when an overflow byte arrives with
    // `EOI`, or extends the file via `ADDREL` when `LRF` is set (`WR60`).
    dos_unit_t* const unit = ctx->unit;
    const uint8_t flags = dos_tstflg(unit, DOS_LRF | DOS_OVRFLO);
    if (flags == 0u) {
        dos_wrtrel_wr10(ctx);
        return;
    }

    if ((flags & DOS_LRF) == 0u) {
        // `OVRFLO` is already set: ignore non-EOI bytes, and on EOI set `ERWORD = 51` and finish the record.
        if (unit->eoiflg == 0u) {
            unit->erword = DOS_ERR_RECOVF;
            dos_wrtrel_wr40(ctx);
        }
        return;
    }

    // `WR60`: save incoming `(data, eoiflg)`, extend REL file via `ADDREL`, clear `LRF`, and `WR10`.
    const uint8_t saved_data = unit->data;
    const uint8_t saved_eoiflg = unit->eoiflg;
    const uint8_t saved_sa = unit->sa;
    const dos_rel_caller_t caller =
        unit->bulk.kind == DOS_BULK_COPY ? DOS_REL_CALLER_COPY_PIBYTE : DOS_REL_CALLER_LISTEN;

    dos_adrels(ctx);
    dos_fndrel(unit);
    bool one_more = false;
    bool finish_tail = false;
    if (dos_addr1_preflight(ctx, &one_more) && dos_addrel_loop(ctx, &one_more, &finish_tail)) {
        dos_park_addrel(unit, caller, one_more, finish_tail, saved_sa, saved_data, saved_eoiflg);
        return;
    }

    // On 8250, `WR60` can enter with `LRF` set when the target block already sits at `SSEND` (0 new blocks).
    unit->data = saved_data;
    unit->eoiflg = saved_eoiflg;
    dos_clrflg(unit, DOS_LRF);
    dos_wrtrel_wr10(ctx);
}

/** Complete `WRTREL` `WR10..WR40` byte store and optional `EOI` completion. */
void dos_wrtrel_wr10(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2#L58
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2#L58
    //
    // `WR10..WR20` stores `DATA` via `RELPUT` and enters `WR40` when `EOIFLG == 0`.
    dos_relput(ctx);
    if (ctx->unit->eoiflg == 0u) {
        dos_wrtrel_wr40(ctx);
    }
}

/** Complete `WRTREL` `WR40..WR45` record padding, `RD40`, and `ERWORD`/`OKERR` publication. */
static void dos_wrtrel_wr40(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2#L71
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2#L71
    //
    // `WR40..WR45` pads the remainder of the record via `CLREC`, advances to the next
    // record via `RD40`, unwinds `ERWORD` if nonzero (`51,OVERFLOW IN RECORD`), and on
    // DOS 2.7 resets `ERRBUF` to `00, OK` via `OKERR` (`WR45`, whereas 4040 returns without `OKERR`).
    dos_unit_t* const unit = ctx->unit;
    dos_clrec(ctx);
    dos_rd40(ctx);
    if (unit->erword != 0u) {
        dos_cmderr(ctx, unit->erword);
    }
    if (unit->model != DOS_MODEL_4040) {
        dos_okerr(unit);
    }
}

/** Zero-pad remaining bytes of current REL record until `OVRFLO` sets (`rel2:CLREC`). */
static void dos_clrec(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2#L105
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2#L107
    //
    // `CLREC` writes `$00` via `RELPUT` until `OVRFLO` marks the last byte of the record.
    dos_unit_t* const unit = ctx->unit;
    while (dos_tstflg(unit, DOS_OVRFLO) == 0u) {
        unit->data = 0u;
        dos_relput(ctx);
    }
}

/** Set dirty bit (`$40`) on `LINDX`'s active buffer slot and (on DOS 2.7) `DYFILE` in `FILTYP` (`SDIRTY`). */
void dos_sdirty(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2#L127
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2#L129
    //
    // `SDIRTY` (also latches `DYFILE` in `FILTYP[LINDX]` on DOS 2.7 so `CLSREL` updates
    // the directory entry) sets bit 6 (`$40`) on `BUF0[LBUSED]` (`BUF0` or `BUF1`).
    if (unit->model != DOS_MODEL_4040) {
        dos_setflg(unit, DOS_DYFILE);
    }
    const uint8_t act = dos_gaflgs(unit, NULL, NULL);
    if (unit->lbused < DOS_MXCHNS) {
        unit->buf0[unit->lbused] = (uint8_t)(act | 0x40u);
    } else {
        unit->buf1[unit->lbused - DOS_MXCHNS] = (uint8_t)(act | 0x40u);
    }
}

/** Clear dirty bit (`$40`) on `LINDX`'s active buffer slot (`CDIRTY`). */
void dos_cdirty(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2#L142
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2#L147
    //
    // `CDIRTY` clears bit 6 (`AND #$BF`) on the active `BUF0`/`BUF1` slot selected by `GAFLGS`.
    // Known gap: for an unassigned slot, ROM stores $1F, but this preserves bit 7.
    // Correcting that byte requires modeling job 31's RAM aliases through SETLJB,
    // SETJOB and WATJOB (a failed REL allocation can reach this during CLOSE).
    bool unassigned = false;
    const uint8_t act = dos_gaflgs(unit, &unassigned, NULL);
    const uint8_t cleared = unassigned ? (uint8_t)((act | 0x80u) & 0xbfu) : (uint8_t)(act & 0xbfu);
    if (unit->lbused < DOS_MXCHNS) {
        unit->buf0[unit->lbused] = cleared;
    } else {
        unit->buf1[unit->lbused - DOS_MXCHNS] = cleared;
    }
}
