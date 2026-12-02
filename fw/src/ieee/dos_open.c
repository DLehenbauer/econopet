// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: open. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L9

// Declare local helpers used before their ROM-ordered definitions.
static int cktm(dos_unit_t* const unit, const uint8_t x);
static void append_finish(dos_ctx_t* const ctx);

/** Execute IEEE `OPEN` on `unit->sa` using `CMDBUF` (`OPEN`). */
void dos_rom_open(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L9
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L9
    //
    // `OPEN` saves `TEMPSA`, runs `CMDSET`, dispatches `LOAD "*"` (`OP02`/`OP0415`),
    // `"$"` (`LOADIR` on `SA 0`, raw `DIRTRK/0` `SEQ` read on `SA != 0`), and `"#"` (`OPNBLK`),
    // or parses optional `:` + comma parameters and searches the directory via `FFST`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t tempsa = unit->sa;
    *dos_tempsa_ptr(unit) = tempsa;
    dos_cmdset(ctx);
    *dos_cmdnum_ptr(unit) = 0u;
    const uint8_t first_ch = unit->bufs[DOS_CMD_BUF][0];

    // `OP02`: `LOAD "*"` reloads last `PRG` when `PRGTRK != 0` or initializes drive 0 (`OP0415`).
    if (tempsa == 0u && first_ch == '*') {
        if (unit->prgtrk != 0u) {
            if (unit->model == DOS_MODEL_4040) {
                unit->track = unit->prgtrk >> 1u;
                unit->drvnum = unit->prgtrk & 1u;
                unit->fildat[0] = (uint8_t)(unit->drvnum | (DOS_PRGTYP << 1u));
                unit->sector = unit->prgsec;
                dos_opnrch(ctx);
                unit->filtyp[unit->lindx] = unit->fildat[0];
            } else {
                unit->track = unit->prgtrk;
                unit->drvnum = unit->prgdrv & 1u;
                unit->fildrv[0] = unit->drvnum;
                unit->pattyp[0] = DOS_PRGTYP;
                unit->sector = unit->prgsec;
                dos_opnrch(ctx);
                unit->filtyp[unit->lindx] = (uint8_t)((DOS_PRGTYP << 1u) | unit->drvnum);
            }
            dos_endcmd(ctx);
            return;
        }
        unit->typflg = unit->model == DOS_MODEL_4040 ? (uint8_t)(DOS_PRGTYP << 1u) : DOS_PRGTYP;
        unit->drvnum = 0u;
        unit->lstdrv = 0u;
        dos_initdr(ctx);
    } else if (first_ch == '$') {
        if (tempsa == 0u) {
            dos_loadir(ctx);
            return;
        }

        // `OP04`: `OPEN sa, "$"` (`sa != 0`) opens raw directory header chain as `SEQ`.
        dos_simprs(unit);
        unit->track = unit->dirtrk;
        unit->sector = 0u;
        dos_opnrch(ctx);
        unit->filtyp[unit->lindx] = (uint8_t)((unit->drvnum & 1u) | (DOS_SEQTYP << 1u));
        dos_endcmd(ctx);
        return;
    } else if (first_ch == '#') {
        dos_opnblk(ctx);
        return;
    }

    // `OP042..OP20`: locate optional `:` prefix and parse comma-separated parameters up to `$8D`.
    uint8_t x = 0u;
    uint8_t y = dos_prscln(unit, &x);
    if (y == 0u) {
        x = 0u;
    } else {
        if (x != 0u) {
            dos_cmderr(ctx, DOS_ERR_BADSYN);
        }
        --y;
        if (y != 0u) {
            --y;
        }
    }
    unit->filtbl[0] = y;
    (void)dos_parse(unit, 0x8du, &x, y);
    ++x;
    unit->f2cnt = x;
    dos_onedrv(unit);
    dos_optsch(ctx);
    if (dos_ffst_sliced(ctx, DOS_SCAN_OPEN_FFST)) {
        return;
    }
    dos_open_after_ffst(ctx);
}

/** Resume `OPEN` after a sliced `FFST` directory scan finishes (`open:OP40..OP125`). */
void dos_open_after_ffst(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L104
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L104
    //
    // Decodes `,type,mode` (or `,L,<reclen>` auto-creating missing REL files at `OP60`)
    // via `CKTM`, applies `SA < 2` `PRG`/mode defaults (`OP40..OP50`), and executes either
    // write creation / `@:` replacement (`OP75..OP82`) or read / modify / append (`OP90..OP125`).
    dos_unit_t* const unit = ctx->unit;

    // `CKTM` parameter inspection (`OP40..OP60`).
    unit->rec = 0u;
    unit->mode = DOS_RDMODE;
    unit->type = DOS_DELTYP;
    if (1u < unit->f1cnt) {
        const int matched_t = cktm(unit, 1u);
        if (2u < unit->f1cnt) {
            if (matched_t == (int)DOS_RELTYP) {
                unit->rec = unit->bufs[DOS_CMD_BUF][unit->filtbl[2]];
                const uint8_t exist_trk = unit->model == DOS_MODEL_4040 ? (unit->filtrk[0] & 0x3fu) : unit->filtrk[0];
                if (exist_trk == 0u) {
                    unit->mode = DOS_WTMODE;
                }
            } else {
                (void)cktm(unit, 2u);
            }
        }
    }

    const uint8_t sa = dos_tempsa(unit);
    unit->sa = sa;
    if (sa < 2u) {
        unit->mode = sa;
        if (unit->type == 0u) {
            unit->type = DOS_PRGTYP;
        }
    }
    if (unit->type == 0u) {
        unit->type = unit->model == DOS_MODEL_4040 ? ((unit->fildat[0] & 0x0eu) >> 1u) : (unit->pattyp[0] & 0x07u);
        const uint8_t exist_trk = unit->model == DOS_MODEL_4040 ? (unit->filtrk[0] & 0x3fu) : unit->filtrk[0];
        if (exist_trk == 0u) {
            unit->type = DOS_SEQTYP;
        }
    }

    const uint8_t pat_bit = unit->model == DOS_MODEL_4040 ? (unit->filtrk[0] & 0x80u) : (unit->pattyp[0] & 0x80u);
    const uint8_t unclosed_bit = unit->model == DOS_MODEL_4040 ? (unit->fildat[0] & 0x20u) : (unit->pattyp[0] & 0x20u);
    const uint8_t exist_trk = unit->model == DOS_MODEL_4040 ? (unit->filtrk[0] & 0x3fu) : unit->filtrk[0];
    const uint8_t found_type =
        unit->model == DOS_MODEL_4040 ? ((unit->fildat[0] & 0x0eu) >> 1u) : (unit->pattyp[0] & 0x07u);

    if (unit->mode == DOS_WTMODE) {
        // `OP75..OP82`: write creation, unclosed cleanup, or `@:` replacement.
        if (pat_bit == 0u) {
            if (unclosed_bit != 0u) {
                dos_deldir(ctx);
                dos_opwrit(ctx);
                return;
            }
            if (exist_trk == 0u) {
                dos_opwrit(ctx);
                return;
            }
        }
        if (unit->bufs[DOS_CMD_BUF][0] != '@') {
            dos_cmderr(ctx, pat_bit != 0u ? DOS_ERR_BADFN : DOS_ERR_FLEXST);
        }
        if (found_type != unit->type || found_type == DOS_RELTYP) {
            dos_cmderr(ctx, DOS_ERR_MISTYP);
        }

        unit->drvnum = unit->model == DOS_MODEL_4040 ? (unit->fildat[0] & 1u) : (unit->fildrv[0] & 1u);
        dos_opnwch(ctx);
        unit->wlindx = unit->lindx;
        unit->sa = DOS_IRSA;
        (void)dos_fndrch(unit);
        dos_setpnt(unit, unit->index);
        uint8_t* const dirent = &unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
        dirent[0] |= 0x20u;
        dirent[26] = unit->track;
        dirent[27] = unit->sector;
        unit->dsec[unit->wlindx] = unit->entsec[0];
        unit->dind[unit->wlindx] = unit->entind[0];
        if (unit->wlindx < DOS_FILE_CHANNELS) {
            unit->dir_published |= (uint8_t)(1u << unit->wlindx);
        }
        dos_curblk(unit);
        (void)dos_drtwrt(ctx);
        // `DOS_4040/open#L186-L209` and `DOS_8250/open#L186-L209`: `@:` replacement
        // jumps straight to `OPFIN` with `SA = IRSA` (`17 >= 2`), so `OPFIN` skips
        // updating `PRGTRK`/`PRGDRV` even when the caller opened `SA 0` or `SA 1`.
        dos_opfin(ctx);
        return;
    }

    // `OP90..OP125`: read, load, modify, or append.
    if (exist_trk == 0u) {
        dos_cmderr(ctx, DOS_ERR_FLNTFD);
    }
    if (unit->mode != DOS_MDMODE && unclosed_bit != 0u) {
        dos_cmderr(ctx, DOS_ERR_FILOPN);
    }
    const uint8_t cmp_type =
        unit->model == DOS_MODEL_4040 ? ((unit->fildat[0] >> 1u) & 0x0fu) : (unit->pattyp[0] & 0x07u);
    if (cmp_type != unit->type) {
        dos_cmderr(ctx, DOS_ERR_MISTYP);
    }

    unit->f2ptr = 0u;
    if (unit->mode == DOS_APMODE) {
        if (cmp_type == DOS_RELTYP) {
            dos_cmderr(ctx, DOS_ERR_MISTYP);
        }
        uint8_t* const dirent = &unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
        dirent[0] &= 0x4fu;
        const uint8_t saved_sa = unit->sa;
        unit->sa = DOS_IRSA;
        dos_curblk(unit);
        (void)dos_drtwrt(ctx);
        unit->sa = saved_sa;
    }

    dos_opread(ctx);
    if (unit->mode != DOS_APMODE) {
        dos_opfin(ctx);
        return;
    }
    if (!dos_append_start(ctx, false)) {
        dos_endcmd(ctx);
    }
}

/** Open matched directory entry `F2PTR` for reading (`OPREAD`). */
void dos_opread(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L268
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L263
    //
    // `OPREAD` loads `(TRKSS, SECSS, REC)` from `DIRBUF[19..21]`, verifies any caller-requested
    // `REC` (`50, RECORD NOT PRESENT` on mismatch), opens `(FILTRK[X], FILSEC[X])` via `OPNRCH`,
    // and copies `ENTSEC`/`ENTIND` into `DSEC[LINDX]`/`DIND[LINDX]`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t* const dirent = &unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
    unit->trkss = dirent[19];
    unit->secss = dirent[20];
    const uint8_t req_rec = unit->rec;
    unit->rec = dirent[21];
    if (req_rec != 0u && req_rec != unit->rec) {
        dos_cmderr(ctx, DOS_ERR_NOREC);
    }

    const uint8_t x = unit->f2ptr;
    unit->track = unit->model == DOS_MODEL_4040 ? (unit->filtrk[x] & 0x3fu) : unit->filtrk[x];
    unit->sector = unit->filsec[x];
    dos_opnrch(ctx);
    const uint8_t y = unit->lindx;
    unit->dsec[y] = unit->entsec[x];
    unit->dind[y] = unit->entind[x];
    if (y < DOS_FILE_CHANNELS) {
        unit->dir_published |= (uint8_t)(1u << y);
    }
}

/** Open new file for writing and publish its initial directory entry (`OPWRIT`). */
void dos_opwrit(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L300
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L296
    //
    // `OPWRIT` sets `DRVNUM` from slot `0`, allocates the channel via `OPNWCH`, writes
    // the directory entry via `ADDFIL` (yielding if sliced), and completes at `OPFIN`.
    dos_unit_t* const unit = ctx->unit;
    unit->drvnum = unit->model == DOS_MODEL_4040 ? (unit->fildat[0] & 1u) : (unit->fildrv[0] & 1u);
    dos_opnwch(ctx);
    if (dos_addfil_start(ctx, DOS_ADDFIL_OPEN, NULL)) {
        return;
    }
    dos_opfin(ctx);
}

/** Record last program coordinates on `SA < 2` and finish via `ENDCMD` (`OPFIN`). */
void dos_opfin(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L306
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L302
    //
    // `OPFIN` caches `PRGTRK` (`(TRACK << 1) | DRVNUM` on 4040, `TRACK` + `PRGDRV` on
    // DOS 2.7) and `PRGSEC` for `LOAD "*"` whenever `SA < 2`, then tail-calls `ENDCMD`.
    dos_unit_t* const unit = ctx->unit;
    if (unit->sa < 2u) {
        dos_gethdr(unit);
        if (unit->model == DOS_MODEL_4040) {
            unit->prgtrk = (uint8_t)((unit->track << 1u) | (unit->drvnum & 1u));
        } else {
            unit->prgtrk = unit->track;
            unit->prgdrv = unit->drvnum & 1u;
        }
        unit->prgsec = unit->sector;
    }
    dos_endcmd(ctx);
}

/** Inspect `CMDBUF[FILTBL[x]]` for mode (`MODLST`) and type (`TPLST`), returning matched type index (`CKTM`). */
static int cktm(dos_unit_t* const unit, const uint8_t x) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L322
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L319
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/romtbl#L50
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/romtbl#L53
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L111
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L116
    //
    // `CKTM` checks the first byte at `FILTBL[x]` against `MODLST` (`R, W, A, M`) and
    // `TPLST` (`D, S, P, U, L`), returning `.Y` (`-1` when no type matched).
    const uint8_t ch = unit->bufs[DOS_CMD_BUF][unit->filtbl[x]];
    for (int y = (int)count_of(dos_modlst) - 1; y >= 0; --y) {
        if (ch == dos_modlst[y]) {
            unit->mode = (uint8_t)y;
            break;
        }
    }
    for (int y = (int)count_of(dos_tplst) - 1; y >= 0; --y) {
        if (ch == dos_tplst[y]) {
            unit->type = (uint8_t)y;
            return y;
        }
    }
    return -1;
}

/** Start `APPEND` walk on `unit->sa`, returning `true` if sliced across `dos_work_slice` (`APPEND`). */
bool dos_append_start(dos_ctx_t* const ctx, const bool from_concat) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L345
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L342
    //
    // `APPEND` steps `GCBYTE` until `LRF` sets, yielding into `DOS_BULK_GROW_OR_SCAN`
    // whenever `DOS_SLICE_SECTORS` is reached (and stalling on cyclic chains).
    dos_unit_t* const unit = ctx->unit;
    unit->bulk.visited[0] = 0u;
    do {
        if (ctx->sector_io_count >= DOS_SLICE_SECTORS) {
            unit->bulk.kind = DOS_BULK_GROW_OR_SCAN;
            unit->bulk.phase = (uint8_t)(from_concat ? DOS_SCAN_APPEND_CONCAT : DOS_SCAN_APPEND_OPEN);
            unit->bulk.u.scan.append_sa = unit->sa;
            return true;
        }
        const uint8_t before_act = dos_getact(unit);
        (void)dos_gcbyte(ctx);
        // `DOS_MAX_CHAIN_HOPS` (`4200`) exceeds `DOS_SLICE_SECTORS` (`16`), so slice 0 always yields first.
        vet(dos_getact(unit) == before_act || ++unit->bulk.visited[0] <= DOS_MAX_CHAIN_HOPS,
            "APPEND start exceeded chain-hop limit in initial slice");
    } while (dos_tstflg(unit, DOS_LRF) == 0u);

    append_finish(ctx);
    return false;
}

/** Continue a sliced `APPEND` walk in `dos_work_slice` (`APPEND`). */
void dos_append_work(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L345
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L342
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L118
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L113
    //
    // Advances `GCBYTE` up to `DOS_SLICE_SECTORS` per slice, then runs `AP30` (`WRT0`
    // in a fresh slice if needed) and completes either `OPEN` (`ENDCMD`) or self-concat
    // `COPY` (`rename:COP05 -> LDX #2 -> CY10`).
    dos_unit_t* const unit = ctx->unit;
    const bool from_concat = unit->bulk.phase == (uint8_t)DOS_SCAN_APPEND_CONCAT;
    unit->sa = unit->bulk.u.scan.append_sa;
    while (dos_tstflg(unit, DOS_LRF) == 0u) {
        if (ctx->sector_io_count >= DOS_SLICE_SECTORS) {
            return;
        }
        const uint8_t before_act = dos_getact(unit);
        (void)dos_gcbyte(ctx);
        if (dos_getact(unit) != before_act && ++unit->bulk.visited[0] > DOS_MAX_CHAIN_HOPS) {
            dos_stall(ctx);
        }
    }
    if (ctx->sector_io_count != 0u) {
        return;
    }

    unit->bulk.kind = DOS_BULK_NONE;
    append_finish(ctx);
    if (!from_concat) {
        dos_endcmd(ctx);
        return;
    }

    // Resume self-concat `COPY` (`rename:COP05 -> LDX #2 -> CY10`).
    unit->f2ptr = 2u;
    unit->bulk.kind = DOS_BULK_COPY;
    unit->bulk.phase = 0u;
    unit->bulk.u.copy.is_cpydtd = false;
    dos_commands_work(ctx);
}

/** Complete `APPEND` after `LRF` is set, converting `unit->sa` to a write channel (`AP30`). */
static void append_finish(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L358
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L355
    //
    // Reads the final sector's `(0, LSTCHR)` link via `RDLNK`, allocates a fresh block
    // via `WRT0` if `LSTCHR == $FF` (`SECTOR + 1 == 0`), positions `BUFTAB` at `LSTCHR + 1`
    // (or `2`), sets `CHNRDY = RDYLST`, and flips `LINTAB[SA]` to write (`$80 | LINDX`).
    dos_unit_t* const unit = ctx->unit;
    dos_rdlnk(unit);
    const uint8_t next_off = (uint8_t)(unit->sector + 1u);
    if (next_off == 0u) {
        dos_wrt0(ctx);
        dos_setpnt(unit, 2u);
    } else {
        dos_setpnt(unit, next_off);
    }
    const uint8_t lx = unit->lindx;
    unit->chnrdy[lx] = DOS_RDYLST;
    unit->lintab[unit->sa] = (uint8_t)(0x80u | lx);
}

/** Parse and start BASIC `$` directory listing (`LOADIR`). */
void dos_loadir(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L371
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L368
    //
    // `LOADIR` handles `"$"` (both drives from `LSTDRV`), `"$0"`/`"$1"` (single drive,
    // calling `INITDR` eagerly on 4040 at `LD02`), and filtered forms (`$0:PAT=P`, `$PAT`),
    // then runs `OPTSCH`, `NEWDIR`, and `FFST` (yielding if sliced) before `LD20`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t ldcmd = unit->model == DOS_MODEL_4040 ? 11u : 12u;
    *dos_cmdnum_ptr(unit) = ldcmd;

    if (unit->cmdsiz == 1u) {
        // `LOAD "$"` lists both drives starting from `LSTDRV`.
        unit->bufs[DOS_CMD_BUF][0] = '*';
        if (unit->model == DOS_MODEL_4040) {
            unit->filtrk[0] = 0x80u;
            unit->fildat[0] = (uint8_t)(0x80u | (unit->lstdrv & 1u));
        } else {
            unit->pattyp[0] = 0x80u;
            unit->fildrv[0] = (uint8_t)(0x80u | (unit->lstdrv & 1u));
        }
        ++unit->f1cnt;
        ++unit->f2cnt;
    } else if (unit->cmdsiz == 2u && (dos_tst0v1(unit->bufs[DOS_CMD_BUF][1]) & 0x80u) == 0u) {
        // `LOAD "$0"` or `LOAD "$1"` lists only the specified drive (`LD02`).
        const uint8_t drv = dos_tst0v1(unit->bufs[DOS_CMD_BUF][1]) & 1u;
        if (unit->model == DOS_MODEL_4040) {
            unit->fildat[0] = drv;
            unit->drvnum = drv;
            dos_initdr(ctx);
            unit->filtrk[0] = 0x80u;
        } else {
            unit->fildrv[0] = drv;
            unit->pattyp[0] = 0x80u;
        }
        ++unit->f1cnt;
        ++unit->f2cnt;
        ++unit->filtbl[0];
        unit->bufs[DOS_CMD_BUF][1] = '*';
    } else {
        // `LD03`: pattern/drive/type directory filter (`$0:FOO*=P`, `$FOO`, etc.).
        uint8_t x = 0u;
        uint8_t y = dos_prscln(unit, &x);
        if (y == 0u) {
            dos_cmdrst(unit);
            x = 0u;
            y = 3u;
        }
        y = (uint8_t)(y - 2u);
        unit->filtbl[0] = y;
        dos_tc35(ctx, x, y);
        dos_fs1set(unit);
        dos_alldrs(unit);
    }

    dos_optsch(ctx);
    dos_newdir(ctx);
    if (dos_ffst_sliced(ctx, DOS_SCAN_LOADIR_FFST)) {
        return;
    }
    dos_loadir_after_ffst(ctx);
}

/** Resume `LOADIR` after `FFST` completes (`open:LD20..`). */
void dos_loadir_after_ffst(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/open#L423
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/open#L418
    //
    // `LD20` builds the initial BASIC listing page via `STDIR`, primes `CHNDAT[LINDX]`
    // with byte `0` (`$01` load-address low byte), updates `LSTDRV`, sets `FILTYP = DRVNUM | 4`,
    // and zeroes `BUFTAB[CBPTR]`.
    dos_unit_t* const unit = ctx->unit;
    dos_stdir(ctx);
    const uint8_t first = dos_getbyt(unit, NULL);
    const uint8_t lx = unit->lindx;
    unit->chndat[lx] = first;
    unit->lstdrv = unit->drvnum;
    unit->filtyp[lx] = (uint8_t)((unit->drvnum & 1u) | 4u);
    unit->buftab[DOS_CMD_BUF] = 0u;
}
