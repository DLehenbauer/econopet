// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: block. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L5

/** `BLOCK` subcommand table (`block:BCTAB`). */
static const uint8_t bctab[6] = {'A', 'F', 'R', 'W', 'E', 'P'};
// Declare local helpers used before their ROM-ordered definitions.
static void blkpar(dos_ctx_t* const ctx);
static void bp05(dos_ctx_t* const ctx, uint8_t y);
static void aschex(dos_unit_t* const unit, uint8_t* const y_inout);
static void blkrd3(dos_ctx_t* const ctx);
static void buftst(dos_ctx_t* const ctx);
static void blktst(dos_ctx_t* const ctx);

/** Execute `U*` (`USER`) command (`USER` + `UBLOCK`). */
void dos_user(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/vector#L9
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/vector#L8
    //
    // `USER` resets `USRJMP` on `'0'` (returning without `ENDCMD`) or indexes `UBLOCK`
    // by `(CMDBUF[1] - 1) & $0F`: `0` -> `UBLKRD` (`U1`/`UA`), `1` -> `UBLKWT` (`U2`/`UB`),
    // `8` -> `NMI` warm reset (`U9`/`UI`), `9` -> `DSKINT` cold reset (`U:`/`UJ`), and
    // `10` -> `ATNIRQ` (`$3B`/`UK`). Non-native host policy rejects `$1300..$130F` buffer
    // code jumps (`2..7`) and out-of-table vectors (`11..15`) with `30,SYNTAX ERROR`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t sel = unit->bufs[DOS_CMD_BUF][1];
    if (sel == '0') {
        unit->usrjmp = 0xffeau;
        return;
    }

    const uint8_t vec = (uint8_t)((sel - 1u) & 0x0fu);
    switch (vec) {
    case 0u: { // `U1` / `UA`: `UBLKRD`
        blkpar(ctx);
        blkrd3(ctx);
        const uint8_t lx = unit->lindx;
        unit->chndat[lx] = unit->lstchr[lx];
        unit->lstchr[lx] = 0xffu;
        dos_endcmd(ctx);
        return;
    }
    case 1u: // `U2` / `UB`: `UBLKWT`
        blkpar(ctx);
        buftst(ctx);
        blktst(ctx);
        (void)dos_drtwrt(ctx);
        dos_endcmd(ctx);
        return;

    case 8u: // `U9` / `UI`: `NMI` warm reset (`DIAGOK` / `BEGIN`).
        dos_warm_reset(unit);
        return;

    case 9u: // `U:` / `UJ`: `DSKINT` cold reset.
        dos_cold_reset(unit);
        return;

    case 10u: // `$3B` / `UK`: `ATNIRQ` (retains `00, OK` from `PARSXQ` without `CLRCB`).
        dos_atn_begin(unit);
        return;

    default: // Non-native host exclusion: buffer code jumps reject with `30,SYNTAX ERROR`.
        dos_cmderr(ctx, DOS_ERR_BADSYN);
    }
}

/** Open direct-access `#` / `#n` buffer channel (`OPNBLK`). */
void dos_opnblk(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block#L33
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L35
    //
    // `OPNBLK` runs `AUTOI` on `LSTDRV` (preserving `SA`) on DOS 2.7, allocates either any
    // free buffer (`CMDSIZ == 1`) or explicit buffer `FILSEC[0] < 12` (`OB10..OB15`, `70`
    // if busy), marks `LINTAB[SA] |= $40`, primes `CHNDAT` with the buffer index at `BUFTAB = 1`
    // and `LSTCHR = $FF`, sets `FILTYP = DIRTYP << 1`, and completes via `ENDCMD`.
    dos_unit_t* const unit = ctx->unit;
    if (unit->model != DOS_MODEL_4040) {
        unit->drvnum = unit->lstdrv & 1u;
        const uint8_t saved_sa = unit->sa;
        (void)dos_autoi(ctx);
        unit->sa = saved_sa;
    }

    if (unit->cmdsiz == 1u) {
        dos_getrch(ctx, 1u);
    } else {
        bp05(ctx, 1u);
        const uint8_t req_buf = unit->filsec[0];
        if (req_buf >= DOS_BAM0_BUF) {
            dos_cmderr(ctx, DOS_ERR_NOCHNL);
        }
        const uint16_t mask = (uint16_t)(1u << req_buf);
        if ((unit->bufuse & mask) != 0u) {
            dos_cmderr(ctx, DOS_ERR_NOCHNL);
        }
        unit->bufuse |= mask;
        dos_getrch(ctx, 0u);
        unit->buf0[unit->lindx] = req_buf;
        if (unit->model != DOS_MODEL_4040) {
            unit->lstjob[req_buf] = unit->drvnum;
        }
    }

    unit->lintab[unit->sa] |= 0x40u;
    const uint8_t y = unit->lindx;
    unit->lstchr[y] = 0xffu;
    unit->chnrdy[y] = DOS_RNDRDY;
    const uint8_t buf = unit->buf0[y];
    unit->chndat[y] = buf;
    unit->buftab[buf] = 1u;
    unit->filtyp[y] = (uint8_t)(DOS_DIRTYP << 1u);
    dos_endcmd(ctx);
}

/** Execute `B-*` (`BLOCK`) command (`BLOCK`). */
void dos_block(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block#L104
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L109
    //
    // `BLOCK` locates `'-'` (`31` if missing, `30` if preceded by `,`), matches the
    // subcommand letter against `BCTAB` (`A, F, R, W, E, P`), parses numeric arguments
    // via `BLKPAR`, and executes `BLKALC`, `BLKFRE`, `BLKRD`, `BLKWT` (including the
    // `4040-revision2` `block:337` `LDY LINDX / JSR RNGET2` overlay), or `BLKPTR`.
    // Non-native host policy rejects `B-E` (`BLKEXC` 6502 buffer execution) with `30,SYNTAX ERROR`.
    dos_unit_t* const unit = ctx->unit;
    uint8_t x = 0u;
    const uint8_t y = dos_parse(unit, '-', &x, 0u);
    if (y == 0u) {
        dos_cmderr(ctx, DOS_ERR_BADCMD);
    }
    if (x != 0u) {
        dos_cmderr(ctx, DOS_ERR_BADSYN);
    }

    const uint8_t sub = unit->bufs[DOS_CMD_BUF][y];
    int sub_idx = -1;
    for (int i = (int)count_of(bctab) - 1; i >= 0; --i) {
        if (sub == bctab[i]) {
            sub_idx = i;
            break;
        }
    }
    if (sub_idx < 0) {
        dos_cmderr(ctx, DOS_ERR_BADCMD);
    }

    *dos_cmdnum_ptr(unit) = (uint8_t)(0x80u | (uint8_t)sub_idx);
    blkpar(ctx);

    switch (bctab[sub_idx]) {
    case 'F': // `BLKFRE`
        blktst(ctx);
        dos_frets(ctx);
        dos_endcmd(ctx);
        return;

    case 'A': { // `BLKALC`: mark `(track, sector)` used or report next free coordinate with `65,NO BLOCK`.
        blktst(ctx);
        const uint8_t req_sec = unit->sector;
        if (dos_getsec(ctx)) {
            if (unit->sector != req_sec) {
                dos_cmder2(ctx, DOS_ERR_NOBLK);
            }
            dos_usedts(ctx);
            dos_endcmd(ctx);
            return;
        }
        for (;;) {
            unit->sector = 0u;
            ++unit->track;
            if (unit->track >= unit->maxtrk) {
                dos_cmderr(ctx, DOS_ERR_NOBLK);
            }
            if (dos_getsec(ctx)) {
                dos_cmder2(ctx, DOS_ERR_NOBLK);
            }
        }
    }

    case 'R': // `BLKRD`
        blkrd3(ctx);
        dos_rnget1(unit);
        dos_endcmd(ctx);
        return;

    case 'W': { // `BLKWT` (includes `4040-revision2` `LDY LINDX / JSR RNGET2` overlay).
        buftst(ctx);
        blktst(ctx);
        const uint8_t pnt = dos_getpnt(unit);
        const uint8_t count = pnt >= 2u ? (uint8_t)(pnt - 1u) : 1u;
        dos_setpnt(unit, 0u);
        dos_putbyt(ctx, count, NULL);
        (void)dos_drtwrt(ctx);
        dos_rnget2(unit);
        dos_endcmd(ctx);
        return;
    }

    case 'P': { // `BLKPTR`
        buftst(ctx);
        unit->buftab[unit->jobnum] = unit->filsec[1];
        dos_rnget2(unit);
        dos_endcmd(ctx);
        return;
    }

    default: // Non-native host exclusion: `B-E` (`BLKEXC`) rejects 6502 buffer execution with `30,SYNTAX ERROR`.
        dos_cmderr(ctx, DOS_ERR_BADSYN);
    }
}

/** Parse `:` or offset-3 `BLOCK` parameters (`BLKPAR`). */
static void blkpar(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block#L153
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L155
    //
    // `BLKPAR` scans for `':'`, falling back to offset `3` when no colon is present, and enters `BP05`.
    dos_unit_t* const unit = ctx->unit;
    uint8_t x = 0u;
    uint8_t y = dos_parse(unit, ':', &x, 0u);
    if (y == 0u) {
        y = 3u;
    }
    bp05(ctx, y);
}

/** Parse numeric `BLOCK` parameters starting at `y` (`BP05`). */
static void bp05(dos_ctx_t* const ctx, uint8_t y) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block#L160
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L162
    //
    // `BP05` skips spaces, cursor-right (`$1D = 29`), and commas, converting each token
    // via `ASCHEX` (`30,SYNTAX ERROR` if `F1CNT` exceeds `MXFILS - 1`).
    dos_unit_t* const unit = ctx->unit;
    for (;;) {
        const uint8_t ch = unit->bufs[DOS_CMD_BUF][y];
        if (ch != ' ' && ch != 29u && ch != ',') {
            const uint8_t prev_cnt = unit->f1cnt;
            aschex(unit, &y);
            ++unit->f1cnt;
            y = unit->f2ptr;
            if (prev_cnt >= DOS_MXFILS - 1u) {
                dos_cmderr(ctx, DOS_ERR_BADSYN);
            }
        }
        ++y;
        if (y >= unit->cmdsiz) {
            return;
        }
    }
}

/** Convert decimal ASCII parameter at `CMDBUF[*y_inout]` into `FILTRK[f1cnt]:FILSEC[f1cnt]` (`ASCHEX`). */
static void aschex(dos_unit_t* const unit, uint8_t* const y_inout) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block#L187
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L187
    //
    // `ASCHEX` zeroes `TEMP`, `TEMP+1`, and `TEMP+3` without clearing `TEMP+2` (`t2`),
    // shifts decimal digits (`$30..$3F` low nibbles) through `(d0, d1, d2)`, and stores
    // `d0 + 10*d1 + 100*d2` into `FILTRK[F1CNT]:FILSEC[F1CNT]`.
    uint8_t d0 = 0u, d1 = 0u, d2 = unit->t2;
    uint8_t y = *y_inout;
    while (y < unit->cmdsiz) {
        const uint8_t ch = unit->bufs[DOS_CMD_BUF][y];
        if (ch < 0x30u || ch >= 0x40u) {
            break;
        }
        d2 = d1;
        d1 = d0;
        d0 = ch & 0x0fu;
        ++y;
    }
    unit->t2 = d2;
    unit->f2ptr = y;
    *y_inout = y;
    const uint16_t val = (uint16_t)d0 + (uint16_t)d1 * 10u + (uint16_t)d2 * 100u;
    const uint8_t slot = unit->f1cnt;
    unit->filtrk[slot] = (uint8_t)(val >> 8u);
    unit->filsec[slot] = (uint8_t)val;
}

/** Validate channel and block coordinates, then read sector (`BLKRD3`). */
static void blkrd3(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block#L292
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L289
    //
    // `BLKRD3` (`BLKRD2`) runs `BUFTST`, `BLKTST`, and `DRTRD`, zeroes `BUFTAB` via `SETPNT`,
    // latches byte `0` into `LSTCHR[LINDX]`, and sets `CHNRDY = RNDRDY`.
    dos_unit_t* const unit = ctx->unit;
    buftst(ctx);
    blktst(ctx);
    (void)dos_drtrd(ctx);
    dos_setpnt(unit, 0u);
    const uint8_t lx = unit->lindx;
    unit->lstchr[lx] = dos_drdbyt(unit, 0u);
    unit->chnrdy[lx] = DOS_RNDRDY;
}

/** Validate direct buffer channel `FILSEC[f1ptr++]` (`2 <= sa < 14`, readable in `LINTAB`) (`BUFTST`). */
static void buftst(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block#L377
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L379
    //
    // `BUFTST` consumes `FILSEC[F1PTR++]`, checks `(sa - 2) < BAMJOB` (`2..13`) and `FNDRCH`
    // (`70,NO CHANNEL` on failure), and stores `JOBNUM = GETACT`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t sa = unit->filsec[unit->f1ptr++];
    if ((uint8_t)(sa - 2u) >= DOS_BAM0_BUF) {
        dos_cmderr(ctx, DOS_ERR_NOCHNL);
    }
    unit->sa = sa;
    if (!dos_fndrch(unit)) {
        dos_cmderr(ctx, DOS_ERR_NOCHNL);
    }
    unit->jobnum = dos_getact(unit);
}

/** Populate `drvnum`, `track`, and `sector` from `FILSEC[f1ptr..+2]` and run `TSCHK` (`BLKTST`). */
static void blktst(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block#L401
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L407
    //
    // `BLKTST` extracts `DRVNUM = FILSEC[F1PTR] & 1`, `TRACK = FILSEC[F1PTR + 1]`, and
    // `SECTOR = FILSEC[F1PTR + 2]`, validating coordinates via `TSCHK`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t base = unit->f1ptr;
    unit->drvnum = unit->filsec[base] & 1u;
    unit->sector = unit->filsec[base + 2u];
    unit->track = unit->filsec[base + 1u];
    dos_tschk(ctx);
}
