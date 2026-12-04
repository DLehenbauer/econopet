// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: close. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close#L5

/** Execute `CLOSE` for `unit->sa` (`CLOSE`). */
void dos_rom_close(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close#L5
    //
    // `CLOSE` clears `DIRLST` + `FRECHN` + `FREICH` on `SA == 0`, runs `CLSALL` on `SA == 15`,
    // and otherwise runs `CLSCHN` followed by `FREICH` (on `SA == 1`, preserving `ERRBUF`)
    // or `ENDCMD` (on `SA >= 2`).
    dos_unit_t* const unit = ctx->unit;
    if (unit->sa == 0u) {
        unit->dirlst = 0u;
        dos_frechn(unit);
        dos_freich(unit);
        return;
    }
    if (unit->sa == DOS_CMDSA) {
        dos_clsall(ctx);
        return;
    }
    const uint8_t target_sa = unit->sa;
    if (dos_clschn(ctx, 3u)) {
        unit->bulk.u.chain.outer_sa = target_sa;
        return;
    }
    unit->sa = target_sa;
    if (target_sa < 2u) {
        dos_freich(unit);
        return;
    }
    dos_endcmd(ctx);
}

/** Close all secondary addresses `14..0` (`CLSALL`). */
void dos_clsall(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L21
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close#L23
    //
    // `CLSALL` runs `CLSCHN` for `SA = 14..0` (yielding across slices if an `@:` `DELFIL`
    // occurs) and finishes via `ENDCMD`.
    dos_unit_t* const unit = ctx->unit;
    for (int sa = 14; sa >= 0; --sa) {
        unit->sa = (uint8_t)sa;
        if (dos_clschn(ctx, 4u)) {
            unit->bulk.u.chain.outer_sa = (uint8_t)sa;
            return;
        }
    }
    dos_endcmd(ctx);
}

/** Close secondary address `unit->sa` if open, returning `true` if `@:` `DELFIL` sliced (`CLSCHN`). */
bool dos_clschn(dos_ctx_t* const ctx, const uint8_t resume_phase) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L30
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close#L34
    //
    // `CLSCHN` flushes BAM + `FRECHN` on `DIRTYP`, delegates `RELTYP` to `CLSREL`, frees
    // read-only channels via `FRECHN`, and finalizes sequential writers via `CLSWRT -> CLSDIR -> MAPOUT -> FRECHN`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t entry = unit->lintab[unit->sa];
    if (entry == DOS_UNUSED) {
        return false;
    }
    unit->t2 = entry;
    unit->lindx = entry & 0x0fu;
    const uint8_t ft = dos_typfil(unit);
    if (ft == DOS_DIRTYP) {
        dos_mapout(ctx);
        dos_frechn(unit);
        return false;
    }
    if (ft == DOS_RELTYP) {
        dos_clsrel(ctx);
        return false;
    }
    if (!dos_fndwch(unit)) {
        dos_frechn(unit);
        return false;
    }

    dos_clswrt(ctx);
    if (dos_clsdir(ctx, resume_phase)) {
        return true;
    }
    dos_mapout(ctx);
    dos_frechn(unit);
    return false;
}

/** Close open `REL` channel `unit->lindx` on `unit->sa` (`close:CLSREL` / `CLSBIG`). */
void dos_clsrel(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L56
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close#L56
    //
    // `CLSREL` flushes any dirty active data buffer via `SCRUB`, swaps via `DBLBUF`,
    // locates the last side-sector entry via `SSEND`, computes the 16-bit block count
    // (`SSCALC` on 4040/8050, `SSSCAL + 2` on 8250), updates the directory entry
    // unconditionally on 4040 or when `DYFILE` (`$40`) is set on DOS 2.7, and frees `SA`.
    dos_unit_t* const unit = ctx->unit;
    dos_scrub(ctx);
    dos_dblbuf(ctx);
    dos_ssend(ctx);

    const uint8_t lx = unit->lindx;
    const uint8_t t3 = (uint8_t)(unit->ssind - (DOS_REL_POINTER_OFFSET - DISKIMAGE_SECTOR_LINK_SIZE));
    if (dos_bigrel(unit)) {
        unit->r3 = unit->grpnum;
        const uint32_t res = (dos_ssscal(unit->r3, unit->ssnum, t3) + 2u) & 0xffffffu;
        unit->nbkl[lx] = (uint8_t)res;
        unit->nbkh[lx] = (uint8_t)(res >> 8u);
    } else {
        const uint8_t t4 = (uint8_t)(unit->ssnum + 1u);
        const uint16_t blocks = dos_sscalc(unit, unit->ssnum, t3, t4);
        unit->nbkl[lx] = (uint8_t)blocks;
        unit->nbkh[lx] = (uint8_t)(blocks >> 8u);
    }

    if (unit->model == DOS_MODEL_4040 || dos_tstflg(unit, DOS_DYFILE) != 0u) {
        (void)dos_clsdir(ctx, 0u);
    }
    dos_frechn(unit);
}

/** Flush final block(s) of sequential write channel `unit->lindx` (`CLSWRT`). */
void dos_clswrt(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L81
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close#L105
    //
    // `CLSWRT` appends a single `CR` when 0 bytes were written, backs up via `DBLBUF`
    // if `BUFTAB == 2` after an exact sector-wrap allocation (freeing that extra block
    // via `GETLNK` + `FRETS` on DOS 2.7 while leaving it allocated on 4040), writes
    // terminal link `(0, pnt - 1)`, and flushes via `WRTBUF` + `WATJOB` + `DBLBUF`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t lx = unit->lindx;
    if ((unit->nbkl[lx] | unit->nbkh[lx]) == 0u && dos_getpnt(unit) == 2u) {
        dos_putbyt(ctx, DOS_CR, NULL);
    }

    uint8_t pnt = dos_getpnt(unit);
    if (pnt == 2u) {
        dos_dblbuf(ctx);
        if (unit->nbkl[lx] == 0u) {
            --unit->nbkh[lx];
        }
        --unit->nbkl[lx];
        if (unit->model != DOS_MODEL_4040) {
            dos_getlnk(unit);
            dos_frets(ctx);
        }
        pnt = 0u;
    }

    const uint8_t lstchr = (uint8_t)(pnt - 1u);
    dos_setpnt(unit, 0u);
    dos_putbyt(ctx, 0u, NULL);
    dos_putbyt(ctx, lstchr, NULL);
    dos_wrtbuf(ctx);
    (void)dos_watjob(ctx, dos_getact(unit));
    dos_dblbuf(ctx);
}

/** Finalize directory entry of `unit->lindx` on `CLOSE`, returning `true` if `@:` `DELFIL` sliced (`CLSDIR`). */
bool dos_clsdir(dos_ctx_t* const ctx, const uint8_t resume_phase) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L180
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close#L144
    //
    // `CLSDIR` reads the channel's directory sector into `GETACT`, swaps `@:` replacement
    // links `(26, 27) -> (1, 2)` (`67,ILLEGAL TRACK OR SECTOR` if byte `26 == 0`) and frees
    // the superseded chain via `DELFIL` (yielding across slices if needed), or sets closed
    // bit 7 (`CLSD5`) before writing `NBKL/NBKH` at `CLSD6`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t lx = unit->lindx;
    unit->wlindx = lx;
    const uint8_t saved_sa = unit->sa;

    if (unit->model == DOS_MODEL_4040) {
        unit->sector = unit->dsec[lx] & 0x1fu;
        unit->index = (uint8_t)((unit->dind[lx] & 0xe0u) | 2u);
    } else {
        unit->sector = unit->dsec[lx];
        unit->index = unit->dind[lx];
    }
    unit->drvnum = unit->filtyp[lx] & 1u;
    unit->track = unit->dirtrk;
    const uint8_t dir_buf = dos_getact(unit);
    unit->jobnum = dir_buf;
    (void)dos_drtrd(ctx);

    uint8_t* const dirent = &unit->bufs[dir_buf][unit->index];
    if ((dirent[0] & 0x20u) != 0u) {
        if (dos_typfil(unit) != DOS_RELTYP) {
            dirent[0] &= 0x8fu;
            const uint8_t old_trk = dirent[1];
            const uint8_t old_sec = dirent[2];
            const uint8_t new_sec = dirent[27];
            const uint8_t new_trk = dirent[26];
            if (new_trk == 0u) {
                unit->track = 0u;
                unit->sector = new_sec;
                dos_cmder2(ctx, DOS_ERR_SYSTS);
            }
            dirent[26] = 0u;
            dirent[27] = 0u;
            dirent[1] = new_trk;
            dirent[2] = new_sec;
            unit->track = old_trk;
            unit->sector = old_sec;
            if (dos_delfil_start(ctx, resume_phase)) {
                unit->bulk.u.chain.dir_buf = dir_buf;
                unit->bulk.u.chain.saved_sa = saved_sa;
                unit->bulk.u.chain.dir_index = unit->index;
                unit->bulk.u.chain.drive = unit->drvnum;
                return true;
            }
            unit->drvnum = unit->filtyp[unit->wlindx] & 1u;
        }
    } else {
        dirent[0] = (uint8_t)((dirent[0] & 0x0fu) | 0x80u);
    }

    dos_clsdir_finish(ctx, dir_buf, saved_sa);
    return false;
}

/** Complete the post-`DELFIL` directory update tail of `CLSDIR` (`close:CLSD6`). */
void dos_clsdir_finish(dos_ctx_t* const ctx, const uint8_t dir_buf, const uint8_t saved_sa) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L251
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close#L212
    //
    // `CLSD6` writes `NBKL/NBKH[WLINDX]` into directory bytes `28..29`, writes the
    // directory sector via `DOIT`, and restores `SA`/`LINDX` via `FNDWCH`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t lx = unit->wlindx;
    uint8_t* const dirent = &unit->bufs[dir_buf][unit->index];
    dirent[28] = unit->nbkl[lx];
    dirent[29] = unit->nbkh[lx];
    (void)dos_doit(ctx, (uint8_t)(DOS_JOB_WRITE | (unit->drvnum & 1u)), dir_buf);
    unit->sa = saved_sa;
    (void)dos_fndwch(unit);
}
