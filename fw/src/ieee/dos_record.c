// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: record. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record#L11

// Declare local helpers used before their ROM-ordered definitions.
static bool dos_bhere(dos_unit_t* const unit, const uint8_t r3_buf, const uint8_t r3_off);

/** Execute channel-15 binary `P` (`RECORD`) positioning command (`record:RECORD`). */
void dos_record(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record#L11
    //
    // Decodes binary `P <sa> <recl> <rech> <offset>` from `CMDBUF[1..4]`, checks
    // `FNDRCH` (`70`) and `TYPFIL == RELTYP` (`64`), records `51` in `ERWORD` on
    // excessive `offset`, and runs `FNDREL -> SSPOS -> POSITN` (`50` on `LRF`).
    dos_unit_t* const unit = ctx->unit;
    dos_cmdset(ctx);
    const uint8_t* const cmdbuf = unit->bufs[DOS_CMD_BUF];
    unit->sa = cmdbuf[1];
    if (!dos_fndrch(unit)) {
        dos_cmderr(ctx, DOS_ERR_NOCHNL);
    }

    const uint8_t clr =
        unit->model == DOS_MODEL_4040 ? (uint8_t)(DOS_LRF | DOS_GETFLG | DOS_OVRFLO) : (uint8_t)(DOS_LRF | DOS_OVRFLO);
    dos_clrflg(unit, clr);
    if (dos_typfil(unit) != DOS_RELTYP) {
        dos_cmderr(ctx, DOS_ERR_MISTYP);
    }

    const uint8_t lx = unit->lindx;
    unit->drvnum = unit->filtyp[lx] & 1u;
    unit->nbkl[lx] = cmdbuf[2];
    unit->nbkh[lx] = cmdbuf[3];
    unit->chnrdy[lx] = DOS_RNDRDY;

    uint8_t off = cmdbuf[4];
    if (off != 0u) {
        --off;
        if (off != 0u && off >= unit->rs[lx]) {
            unit->erword = DOS_ERR_RECOVF;
            off = 0u;
        }
    }
    unit->recptr = off;

    dos_fndrel(unit);
    if (dos_sspos(ctx)) {
        dos_setflg(unit, DOS_LRF);
        dos_rd05(ctx);
    }
    dos_positn(ctx);
    if (dos_tstflg(unit, DOS_LRF) != 0u) {
        dos_rd05(ctx);
    }
    dos_endcmd(ctx);
}

/** Position active/alternate data buffers, `BUFTAB`, `NR`, `LSTCHR`, and `CHNDAT` (`record:POSITN`). */
void dos_positn(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record#L76
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record#L71
    //
    // `POSITN` positions the data buffers via `POSBUF`, sets `BUFTAB = RELPTR`,
    // computes `(RS - RECPTR) + RELPTR` (unwinding with `67` on `RS < RECPTR`),
    // updates `NR`/`LSTCHR`/`LRF` via `NXOUT`, and primes `CHNDAT` via `RD15`.
    dos_unit_t* const unit = ctx->unit;
    dos_posbuf(ctx);
    dos_setpnt(unit, unit->relptr);

    // Both callers (`dos_record` clamping `off` and `dos_addrel_loop` setting `recptr = 0`)
    // maintain `recptr <= rs[lx]`.
    const uint8_t lx = unit->lindx;
    vet(unit->rs[lx] >= unit->recptr, "POSITN RECPTR %u exceeds RS %u", unit->recptr, unit->rs[lx]);
    const uint8_t rem = (uint8_t)(unit->rs[lx] - unit->recptr);
    const unsigned int sum = (unsigned int)rem + (unsigned int)unit->relptr;
    const bool crosses = sum >= DISKIMAGE_SECTOR_SIZE;
    const uint8_t next_nr = crosses ? (uint8_t)(sum + DISKIMAGE_SECTOR_LINK_SIZE) : (uint8_t)sum;
    dos_nxout(ctx, next_nr, crosses);
    dos_rd15(unit);
}

/** Ensure the data block referenced by `DIRBUF` is active and its forward link is prefetched (`record:POSBUF`). */
void dos_posbuf(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record#L102
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record#L98
    //
    // Implements `POSBUF` with the 4040r2 overlay (`drive-emulation-roms.json` patches
    // on `record:124-126,135,149`), which makes 4040r2 and DOS 2.7 identical:
    // reuses active if `BHERE`, otherwise `SCRUB`s active, checks `GETLNK` + `DBLBUF`
    // for the alternate buffer (prefetching its successor when non-terminal), or swaps
    // via `DBLBUF` at `P80` before `STRDBL`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t r3_buf = unit->dirbuf_buf;
    const uint8_t r3_off = unit->dirbuf_off;
    if (dos_bhere(unit, r3_buf, r3_off)) {
        return;
    }

    dos_scrub(ctx);
    dos_getlnk(unit);
    if (unit->track != 0u) {
        dos_dblbuf(ctx);
        if (dos_bhere(unit, r3_buf, r3_off)) {
            dos_getlnk(unit);
            if (unit->track == 0u) {
                return;
            }
            dos_dblbuf(ctx);
            dos_rdab(ctx);
            dos_dblbuf(ctx);
            return;
        }
    }

    // `P80`: load target coordinates from saved `R3`, toggle via `DBLBUF`, and `STRDBL`.
    unit->track = unit->bufs[r3_buf][r3_off];
    unit->sector = unit->bufs[r3_buf][(uint8_t)(r3_off + 1u)];
    dos_dblbuf(ctx);
    dos_strdbl(ctx);
}

/** Compare active buffer's `HDRS` against `(r3_buf, r3_off)` (`record:BHERE`). */
static bool dos_bhere(dos_unit_t* const unit, const uint8_t r3_buf, const uint8_t r3_off) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/record#L138
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/record#L132
    //
    // `BHERE` loads `(TRACK, SECTOR)` of `GETACT` via `GETHDR` and compares them against `(R3),0..1`.
    dos_gethdr(unit);
    return unit->bufs[r3_buf][r3_off] == unit->track && unit->bufs[r3_buf][(uint8_t)(r3_off + 1u)] == unit->sector;
}
