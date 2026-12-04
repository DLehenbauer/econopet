// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: jobs. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L6

/** Combine `cmd` with `lstjob[job] & 1` and invoke `SETJOB` (`SETLJB`). */
void dos_setljb(dos_ctx_t* const ctx, const uint8_t cmd, const uint8_t job) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/jobs#L6
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L6
    //
    // `SETLJB` ORs the low drive bit of `LSTJOB,X` into `CMD` and falls into `SETJOB`.
    // Known gap: CLOSE after a failed REL allocation can pass an unassigned
    // buffer as a job index. Native RAM accesses then alias other locations,
    // while this array access is out of bounds before SETJOB can check it.
    dos_setjob(ctx, (uint8_t)(cmd | (ctx->unit->lstjob[job] & 1u)), job);
}

/** Validate track (plus BAM version and sector on `WRITE`) and execute `cmd` on `job` (`SETJOB`). */
void dos_setjob(dos_ctx_t* const ctx, const uint8_t cmd, const uint8_t job) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/jobs#L15
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L15
    //
    // `SETJOB` records `JOBNUM = job`, latches `HDRS+3` into `CMD`, validates `1 <= track < MAXTRK`,
    // and (exclusively for `WRITE` jobs) checks `BAM0+2`/`BAM1+2` against `0` or `VERNUM` (`VNERR` -> `73`)
    // and `sector < MAXSEC(track)` (`TSERR` -> `66`) before storing `CMD`, `LSTJOB[job]`, and `JOBS[job]`.
    // Controller execution runs synchronously here while deferring error unwind until `WATJOB`.
    dos_unit_t* const unit = ctx->unit;
    vet(job < DOS_PAGE_COUNT, "invalid job index %u", job);
    unit->jobnum = job;
    const uint8_t cmd_sec = unit->hdr_ts[job][1];
    unit->cmd = cmd_sec;
    const uint8_t trk = unit->hdr_ts[job][0];

    // Check `1 <= track < MAXTRK` first (`TSERR`).
    if (trk == 0u || trk >= unit->maxtrk) {
        dos_hed2ts(unit);
        dos_cmder2(ctx, DOS_ERR_BADTS);
    }

    // Both `DOS_4040/jobs` and `DOS_8250/jobs` branch to `SJB1` before `VNERR` and
    // `MAXSEC` whenever `(cmd & $F0) != WRITE`, leaving non-write sector checks to
    // the controller (`20,READ ERROR`) and allowing `ITRIAL` `SEEK` to ignore stale `SECTOR`.
    if ((cmd & 0xf0u) == DOS_JOB_WRITE) {
        // Abort speculative `dos_stage` previews before mutating backing disk media.
        if (ctx->forbid_writes) {
            vet(ctx->trap_armed, "forbid_writes requires an armed dos_ctx_t setjmp frame");
            longjmp(ctx->cmderr_env, 2);
        }
        const uint8_t bam_ver = (cmd & 1u) != 0u ? unit->bufs[DOS_BAM1_BUF][2] : unit->bufs[DOS_BAM0_BUF][2];
        if (bam_ver != 0u && bam_ver != unit->vernum) {
            dos_hed2ts(unit);
            dos_cmder2(ctx, DOS_ERR_CBMVER);
        }
        if (cmd_sec >= dos_maxsec(unit, trk)) {
            dos_hed2ts(unit);
            dos_cmder2(ctx, DOS_ERR_BADTS);
        }
    }

    // Record `CMD` and `LSTJOB[job]`, then execute the sector transfer into `JOBS[job]`.
    unit->cmd = cmd;
    unit->lstjob[job] = cmd;
    unit->jobs[job] = dos_execute_controller_io(ctx, cmd, job);
}

/** Copy `HDRS[jobnum]` track and sector into `unit->track` and `unit->sector` (`HED2TS`). */
void dos_hed2ts(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/jobs#L68
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L61
    //
    // `HED2TS` copies `HDRS+2` and `HDRS+3` of `JOBNUM` into `TRACK` and `SECTOR`
    // before `TSERR` or `VNERR` formats an error message.
    unit->track = unit->hdr_ts[unit->jobnum][0];
    unit->sector = unit->hdr_ts[unit->jobnum][1];
}

/** Validate `(unit->track, unit->sector)` against disk bounds, unwinding with `66` on failure (`TSCHK`). */
void dos_tschk(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/jobs#L81
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L72
    //
    // `TSCHK` rejects `TRACK == 0`, `TRACK >= MAXTRK`, or `SECTOR >= MAXSEC(TRACK)`
    // by jumping to `TSER1` (`66,ILLEGAL TRACK OR SECTOR` via `CMDER2`).
    dos_unit_t* const unit = ctx->unit;
    if (unit->track == 0u || unit->track >= unit->maxtrk || unit->sector >= dos_maxsec(unit, unit->track)) {
        dos_cmder2(ctx, DOS_ERR_BADTS);
    }
}

/** Execute `READ | drvnum` on `unit->jobnum` (`DOREAD`). */
uint8_t dos_doread(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L98
    //
    // `DOREAD` loads `#READ` and branches to `DOJOB`.
    return dos_dojob(ctx, DOS_JOB_READ);
}

/** Execute `WRITE | drvnum` on `unit->jobnum` (`DOWRIT`). */
uint8_t dos_dowrit(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L101
    //
    // `DOWRIT` loads `#WRITE` and falls into `DOJOB`.
    return dos_dojob(ctx, DOS_JOB_WRITE);
}

/** Execute `cmd | drvnum` on `unit->jobnum` (`DOJOB`). */
uint8_t dos_dojob(dos_ctx_t* const ctx, const uint8_t cmd) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L103
    //
    // `DOJOB` ORs `DRVNUM` into `.A`, loads `LDX JOBNUM`, and falls into `DOIT`
    // (also expressing 4040's inline `ORA DRVNUM / JSR DOIT` call sites).
    return dos_doit(ctx, (uint8_t)(cmd | (ctx->unit->drvnum & 1u)), ctx->unit->jobnum);
}

/** Queue `cmd` on `job` via `SETJOB` and await completion via `WATJOB` (`DOIT`). */
uint8_t dos_doit(dos_ctx_t* const ctx, const uint8_t cmd, const uint8_t job) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/jobs#L114
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L106
    //
    // `DOIT` (`DOIT2`) stores `CMD`, calls `SETJOB`, and tail-calls `WATJOB`.
    dos_setjob(ctx, cmd, job);
    return dos_watjob(ctx, job);
}

/** Check `JOBS[job]`, returning the controller status (if `jobrtn` bit 7 is set) or unwinding on error (`WATJOB`). */
uint8_t dos_watjob(dos_ctx_t* const ctx, const uint8_t job) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L97
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L129
    //
    // `WATJOB` polls `TSTJOB`/`JTSTJB`, jumping to `ERROR` on completion code `>= 2`
    // unless `JOBRTN` bit 7 is set (`AUTOIT`/`JAUTOI`), and clears `JOBRTN` to `0` on return.
    // On DOS 2.7, non-`WRITE_PROTECT` (`8`) and non-`ID_MISMATCH` (`11`) errors enter `RECOV`,
    // where `REC01` sets `DRVNUM = LSTJOB[job] & 1` before `QUIT2 -> JSR ERROR` unwinds.
    dos_unit_t* const unit = ctx->unit;
    vet(job < DOS_PAGE_COUNT, "invalid WATJOB index %u", job);
    const uint8_t status = unit->jobs[job];
    if (status >= 2u && (unit->jobrtn & 0x80u) == 0u) {
        if (unit->model != DOS_MODEL_4040 && status != DOS_CTL_WRITE_PROTECT && status != DOS_CTL_ID_MISMATCH) {
            unit->drvnum = unit->lstjob[job] & 1u;
        }
        dos_error(ctx, status, job);
    }
    unit->jobrtn = 0u;
    return status;
}

/** Populate `HDRS` of `LINDX`'s active buffer with `dskid[drvnum]`, `track`, and `sector` (`SETHDR`). */
void dos_sethdr(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L168
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L294
    //
    // `SETHDR` resolves `GETACT` for `LINDX` and falls straight into `SETH`/`JSETH`.
    const uint8_t act = dos_getact(unit);
    vet(act < DOS_PAGE_COUNT, "SETHDR without active buffer");
    dos_seth(unit, act);
}

/** Populate `HDRS[buf]` with `dskid[drvnum]`, `unit->track`, and `unit->sector` (`SETH`/`JSETH`). */
void dos_seth(dos_unit_t* const unit, const uint8_t buf) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L169
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/jobs#L296
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L24
    //
    // `SETH` (`JSETH` on DOS 2.7) writes `DSKID[DRVNUM]` and `(TRACK, SECTOR)` into
    // the 8-byte header slot for buffer `buf`.
    const uint8_t drv = unit->drvnum & 1u;
    unit->hdr_id[buf][0] = unit->dskid[drv][0];
    unit->hdr_id[buf][1] = unit->dskid[drv][1];
    unit->hdr_ts[buf][0] = unit->track;
    unit->hdr_ts[buf][1] = unit->sector;
}
