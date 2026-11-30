// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: tsutil. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L13

/** Flush `LINDX`'s active buffer if marked dirty (`SCRUB`). */
void dos_scrub(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L13
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L13
    //
    // `SCRUB` tests `GAFLGS` overflow (`V = 1` when bit 6 is set) and runs `WRTOUT` + `WATJOB`.
    bool dirty = false;
    (void)dos_gaflgs(ctx->unit, NULL, &dirty);
    if (dirty) {
        dos_wrtout(ctx);
        (void)dos_watjob(ctx, dos_getact(ctx->unit));
    }
}

/** Store `(unit->track, unit->sector)` in bytes `0..1` of active buffer and mark dirty (`SETLNK`). */
void dos_setlnk(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L31
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L31
    //
    // `SETLNK` writes `(TRACK, SECTOR)` at `(DIRBUF),0..1` via `SET00` and tail-calls `SDIRTY`.
    dos_set00(unit);
    unit->bufs[unit->dirbuf_buf][0] = unit->track;
    unit->bufs[unit->dirbuf_buf][1] = unit->sector;
    dos_sdirty(unit);
}

/** Load bytes `0..1` of active buffer into `unit->track` and `unit->sector` (`GETLNK`). */
void dos_getlnk(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L52
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L52
    //
    // `GETLNK` reads `(TRACK, SECTOR)` from `(DIRBUF),0..1` via `SET00` without touching `BUFTAB`.
    dos_set00(unit);
    unit->track = unit->bufs[unit->dirbuf_buf][0];
    unit->sector = unit->bufs[unit->dirbuf_buf][1];
}

/** Store `0, NR[lindx] - 1` into bytes `0..1` of active buffer (`NULLNK`). */
void dos_nullnk(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L72
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L72
    //
    // `NULLNK` terminates the final formatted REL data sector with track `0` and
    // `LSTCHR = NR[LINDX] - 1` (wrapping `0 -> $FF` when `NR == 0`).
    dos_set00(unit);
    unit->bufs[unit->dirbuf_buf][0] = 0u;
    unit->bufs[unit->dirbuf_buf][1] = (uint8_t)(unit->nr[unit->lindx] - 1u);
}

/** Point `DIRBUF` to byte `0` of `LINDX`'s active buffer (`SET00`). */
void dos_set00(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L96
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L96
    //
    // `SET00` loads `BUFTAB+1,X` for `GETACT` into `DIRBUF+1` and `0` into `DIRBUF`.
    const uint8_t slot = dos_getact(unit);
    vet(slot < DOS_BUFTAB_COUNT, "SET00 without active buffer");
    unit->dirbuf_buf = unit->bufpage[slot];
    unit->dirbuf_off = 0u;
}

/** Resolve `FNDRCH` for `unit->sa` and read active header coordinates (`CURBLK`). */
void dos_curblk(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L117
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L117
    //
    // `CURBLK` calls `FNDRCH` for `SA` and falls into `GETHDR`.
    (void)dos_fndrch(unit);
    dos_gethdr(unit);
}

/** Read `(track, sector)` from `HDRS` of `LINDX`'s active buffer (`GETHDR`). */
void dos_gethdr(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L118
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L118
    //
    // `GETHDR` records `JOBNUM = GETACT` and copies `HDRS+2..3` into `(TRACK, SECTOR)`.
    const uint8_t act = dos_getact(unit);
    vet(act < DOS_PAGE_COUNT, "GETHDR without active buffer");
    unit->jobnum = act;
    unit->track = unit->hdr_ts[act][0];
    unit->sector = unit->hdr_ts[act][1];
}

/** Queue `WRITE` on active buffer after updating header and `LSTJOB` (`WRTAB`). */
void dos_wrtab(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L140
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L140
    //
    // `WRTAB` (`SJ10`) updates `HDRS` via `SETHDR`, sets `LSTJOB[act] = DRVNUM`,
    // clears the dirty bit via `CDIRTY`, and calls `SETLJB` with `WRITE`.
    dos_unit_t* const unit = ctx->unit;
    dos_sethdr(unit);
    const uint8_t act = dos_getact(unit);
    unit->lstjob[act] = unit->drvnum;
    dos_cdirty(unit);
    dos_setljb(ctx, DOS_JOB_WRITE, dos_getact(unit));
}

/** Queue `READ` on active buffer after updating header and `LSTJOB` (`RDAB`). */
void dos_rdab(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L144
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L144
    //
    // `RDAB` (`SJ10`) updates `HDRS` via `SETHDR`, sets `LSTJOB[act] = DRVNUM`,
    // clears the dirty bit via `CDIRTY`, and calls `SETLJB` with `READ`.
    dos_unit_t* const unit = ctx->unit;
    dos_sethdr(unit);
    const uint8_t act = dos_getact(unit);
    unit->lstjob[act] = unit->drvnum;
    dos_cdirty(unit);
    dos_setljb(ctx, DOS_JOB_READ, dos_getact(unit));
}

/** Clear dirty flag and queue `WRITE` on active buffer using `LSTJOB` drive (`WRTOUT`). */
void dos_wrtout(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L148
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L148
    //
    // `WRTOUT` (`SJ20`) clears `CDIRTY` and submits `WRITE` via `SETLJB` on `GETACT`.
    dos_cdirty(ctx->unit);
    dos_setljb(ctx, DOS_JOB_WRITE, dos_getact(ctx->unit));
}

/** Clear dirty flag and queue `READ` on active buffer using `LSTJOB` drive (`RDIN`). */
void dos_rdin(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L152
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L152
    //
    // `RDIN` (`SJ20`) clears `CDIRTY` and submits `READ` via `SETLJB` on `GETACT`.
    dos_cdirty(ctx->unit);
    dos_setljb(ctx, DOS_JOB_READ, dos_getact(ctx->unit));
}

/** Queue `WRITE` on `SS[lindx]` side-sector buffer (`WRTSS`). */
void dos_wrtss(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L156
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L156
    //
    // `WRTSS` (`RDS5`) checks `SS,X` (`BPL SJ30`) before calling `SETLJB`, falling
    // into `SJ10` on active buffer if `SS,X` were negative (`$FF`).
    const uint8_t ss_buf = ctx->unit->ss[ctx->unit->lindx];
    if ((ss_buf & 0x80u) == 0u) {
        dos_setljb(ctx, DOS_JOB_WRITE, ss_buf);
    }
}

/** Queue `READ` on `SS[lindx]` side-sector buffer (`RDSS`). */
void dos_rdss(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L160
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L160
    //
    // `RDSS` (`RDS5`) submits `READ` on `SS[LINDX]` via `SETLJB` when assigned (`BPL`).
    const uint8_t ss_buf = ctx->unit->ss[ctx->unit->lindx];
    if ((ss_buf & 0x80u) == 0u) {
        dos_setljb(ctx, DOS_JOB_READ, ss_buf);
    }
}

/** Reset active `BUFTAB` pointer to `0` and read link bytes via `GETBYT` (`RDLNK`). */
void dos_rdlnk(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tsutil#L186
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tsutil#L186
    //
    // `RDLNK` sets `BUFTAB = 0` via `SETPNT` and reads `TRACK` and `SECTOR` via `GETBYT`
    // (advancing `BUFTAB` to `2`, or wrapping `LSTCHR == 1` to `0`).
    dos_setpnt(unit, 0u);
    unit->track = dos_getbyt(unit, NULL);
    unit->sector = dos_getbyt(unit, NULL);
}
