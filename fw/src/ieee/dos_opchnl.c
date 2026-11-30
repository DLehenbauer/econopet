// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: opchnl. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl#L8

// Declare local helpers used before their ROM-ordered definitions.
static void dos_orow(dos_ctx_t* const ctx);

/** Open a 2-buffer read channel on `unit->sa` at `(unit->track, unit->sector)` (`OPNRCH`). */
void dos_opnrch(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl#L9
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl#L8
    //
    // `OPNRCH` allocates 2 read buffers (`GETRCH`), initializes `INTPNT` and `FILTYP`,
    // reads the first 1 or 2 blocks via `STRDBL`, latches `LSTCHR = SECTOR` on a 1-block
    // file, and either enters `OR20` (`RELTYP`) or primes `CHNDAT` via `RDBYT` (`OR30`).
    dos_unit_t* const unit = ctx->unit;
    const uint8_t saved_type = unit->type;
    dos_getrch(ctx, 2u);
    dos_intpnt(unit);
    const uint8_t lx = unit->lindx;
    unit->filtyp[lx] = (uint8_t)((saved_type << 1u) | (unit->drvnum & 1u));
    dos_strdbl(ctx);
    if (unit->track == 0u) {
        unit->lstchr[lx] = unit->sector;
    }
    if (saved_type == DOS_RELTYP) {
        dos_opnrch_rel(ctx);
        return;
    }
    unit->chndat[lx] = dos_rdbyt(ctx);
    unit->chnrdy[lx] = DOS_RDYTLK;
}

/** Complete `REL` tail of `OPNRCH` (`opchnl:OR20..OROW`). */
void dos_opnrch_rel(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl#L41
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl#L36
    //
    // Marks `LINTAB[sa]` R+W (`$40`), allocates `SS[lindx]` (`GBERR -> 70` on pool
    // exhaustion), reads initial side sector on 4040/8050 or captures `(SSSTRK, SSSSEC)`
    // with `SSSGRP = 255` on 8250, and prepares record 1 via `OROW`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t lx = unit->lindx;
    unit->lintab[unit->sa] |= 0x40u;
    unit->rs[lx] = unit->rec;

    const uint8_t ss = dos_getbuf(unit);
    if ((ss & 0x80u) != 0u) {
        dos_relbuf(unit);
        dos_cmderr(ctx, DOS_ERR_NOCHNL);
    }
    unit->ss[lx] = ss;

    if (dos_bigrel(unit)) {
        unit->ssstrk[lx] = unit->trkss;
        unit->ssssec[lx] = unit->secss;
        unit->sssgrp[lx] = DOS_REL_GROUP_NONE;
    } else {
        unit->track = unit->trkss;
        unit->sector = unit->secss;
        dos_seth(unit, ss);
        dos_rdss(ctx);
        (void)dos_watjob(ctx, ss);
    }
    dos_orow(ctx);
}

/** Shared `OROW` setup preparing record 1 on an opened or newly created REL channel (`opchnl:OROW`). */
static void dos_orow(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl#L51
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl#L59
    //
    // `OROW` primes `NR[LINDX] = 2`, resets `BUFTAB = 0`, advances into record 1 via
    // `RD40`, and reloads `(TRACK, SECTOR)` via `GETHDR`.
    dos_unit_t* const unit = ctx->unit;
    unit->nr[unit->lindx] = DISKIMAGE_SECTOR_LINK_SIZE;
    dos_setpnt(unit, 0u);
    dos_rd40(ctx);
    dos_gethdr(unit);
}

/** Initialize `LSTJOB`, `JOBS`, `BUFTAB = 2`, `NBKL/NBKH = 0`, and `LSTCHR = 0` on `BUF0`/`BUF1` (`INTPNT`). */
void dos_intpnt(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl#L75
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl#L79
    //
    // `INTPNT` seeds `LSTJOB` on `BUF0`/`BUF1` and `JOBS[BUF1]` with `DRVNUM`, marks
    // `BUF1` inactive (`| $80`), sets both `BUFTAB` low bytes to `2`, and clears `NBKL`, `NBKH`, and `LSTCHR`.
    const uint8_t lx = unit->lindx;
    const uint8_t b0 = unit->buf0[lx] & 0x0fu;
    const uint8_t b1 = unit->buf1[lx] & 0x0fu;
    unit->lstjob[b0] = unit->drvnum;
    unit->lstjob[b1] = unit->drvnum;
    unit->jobs[b1] = unit->drvnum;
    unit->buftab[b0] = 2u;
    unit->buf1[lx] = (uint8_t)(b1 | 0x80u);
    unit->buftab[b1] = 2u;
    unit->nbkl[lx] = 0u;
    unit->nbkh[lx] = 0u;
    unit->lstchr[lx] = 0u;
}

/** Allocate initial sector and open a 2-buffer write channel on `unit->sa` (`OPNWCH`). */
void dos_opnwch(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl#L103
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl#L108
    //
    // `OPNWCH` allocates the first data block via `INTTS`, claims 2 write buffers (`GETWCH`),
    // sets `SETHDR`, `INTPNT`, and `FILTYP`, and either enters `OW10` (`RELTYP`) or sets `CHNRDY = RDYLST`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t saved_type = unit->type;
    dos_intts(ctx);
    dos_getwch(ctx, 2u);
    dos_sethdr(unit);
    dos_intpnt(unit);
    const uint8_t lx = unit->lindx;
    unit->filtyp[lx] = (uint8_t)((saved_type << 1u) | (unit->drvnum & 1u));
    if (saved_type == DOS_RELTYP) {
        dos_opnwch_rel(ctx);
        return;
    }
    unit->chnrdy[lx] = DOS_RDYLST;
}

/** Complete `REL` tail of `OPNWCH` (`opchnl:OW10..OWBREL..OROW`). */
void dos_opnwch_rel(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl#L121
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl#L126
    //
    // Allocates `SS[lindx]`, formats and writes initial side sector 0, allocates and
    // writes super side sector (`$FE`) on 8250 (`OWBREL`), formats the first data
    // block via `NULBUF` + `NULLNK`, writes BAM via `MAPOUT` (including 4040r2's
    // `opchnl:185` `JSR MAPOUT / JMP OROW` overlay), and prepares record 1 at `OROW`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t lx = unit->lindx;
    unit->lintab[unit->sa] = (uint8_t)((unit->lintab[unit->sa] & 0x3fu) | 0x40u);
    unit->rs[lx] = unit->rec;

    const uint8_t ss = dos_getbuf(unit);
    if ((ss & 0x80u) != 0u) {
        dos_relbuf(unit);
        dos_cmderr(ctx, DOS_ERR_NOCHNL);
    }
    unit->ss[lx] = ss;
    dos_clrbuf(unit, ss);

    dos_nxtts(ctx);
    unit->trkss = unit->track;
    unit->secss = unit->sector;
    dos_seth(unit, ss);
    dos_setssp(unit, 0u);
    dos_putss(unit, 0u);
    dos_putss(unit, DOS_REL_POINTER_OFFSET + 1u);
    dos_putss(unit, 0u);
    dos_putss(unit, unit->rec);
    dos_putss(unit, unit->track);
    dos_putss(unit, unit->sector);
    dos_setssp(unit, DOS_REL_POINTER_OFFSET);
    dos_gethdr(unit);
    dos_putss(unit, unit->track);
    dos_putss(unit, unit->sector);
    dos_wrtss(ctx);
    (void)dos_watjob(ctx, ss);

    if (dos_bigrel(unit)) {
        // `OWBREL`: format and allocate super side sector pointing to side sector 0.
        dos_clrbuf(unit, ss);
        dos_setssp(unit, 0u);
        dos_putss(unit, unit->trkss);
        dos_putss(unit, unit->secss);
        dos_putss(unit, DOS_REL_GROUP_SUPER);
        dos_putss(unit, unit->trkss);
        dos_putss(unit, unit->secss);
        dos_nxtts(ctx);
        unit->ssstrk[lx] = unit->track;
        unit->trkss = unit->track;
        unit->ssssec[lx] = unit->sector;
        unit->secss = unit->sector;
        unit->sssgrp[lx] = DOS_REL_GROUP_NONE;
        dos_sss_io(ctx, DOS_JOB_WRITE);
        dos_gethdr(unit);
    }

    dos_setpnt(unit, DISKIMAGE_SECTOR_LINK_SIZE);
    unit->nr[lx] = (uint8_t)(0u - unit->rs[lx]);
    dos_nulbuf(ctx);
    dos_nullnk(unit);
    dos_wrtout(ctx);
    (void)dos_watjob(ctx, dos_getact(unit));
    dos_mapout(ctx);
    dos_orow(ctx);
}

/** Append `byte` to `SS[lindx]` at `BUFTAB[ss]++` (`PUTSS`). */
void dos_putss(dos_unit_t* const unit, const uint8_t byte) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl#L198
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl#L219
    //
    // `PUTSS` loads `SS[LINDX]` and jumps to `PUTB1`, storing `.A` at `(BUFTAB,X)` and incrementing `BUFTAB`.
    const uint8_t ss = dos_ss_slot(unit);
    const uint8_t page = unit->bufpage[ss];
    const uint8_t off = unit->buftab[ss];
    unit->bufs[page][off] = byte;
    unit->buftab[ss] = (uint8_t)(off + 1u);
}
