// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: scrtch. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/scrtch#L3

/** Continue `SCRATCH` loop from `SC17` (`resume_sc17`), `SC20` (`resume_sc20`), or `SC15` (`SCRTCH`). */
void dos_scratch_loop(dos_ctx_t* const ctx, bool resume_sc17, bool resume_sc20) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/scrtch#L3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/scrtch#L3
    //
    // `SC15..SC30` skips open (`TSTCHN`) or locked (`$40`) entries, deletes the directory
    // slot (`DELDIR`), frees any REL side-sector chain (`DELFIL` at `SC15`) and closed
    // data chain (`DELFIL` at `SC17`), increments scratched count `R0` (`SC20`), and
    // finishes via `SCREND` with `01,FILES SCRATCHED` (`TRACK = R0`).
    dos_unit_t* const unit = ctx->unit;
    for (;;) {
        if (!resume_sc17 && !resume_sc20) {
            if ((unit->ent_fnd & 0x80u) != 0u) {
                unit->track = unit->r0;
                dos_scrend(unit, DOS_ERR_SCRATCHED);
                return;
            }
            const uint8_t* const dirent = &unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
            if (!dos_tstchn(unit, NULL) && (dirent[0] & 0x40u) == 0u) {
                const uint8_t ss_trk = dirent[19];
                const uint8_t ss_sec = dirent[20];
                dos_deldir(ctx);
                if (ss_trk != 0u) {
                    unit->track = ss_trk;
                    unit->sector = ss_sec;
                    if (dos_delfil_start(ctx, CHAIN_SCRATCH_SIDE)) {
                        return;
                    }
                }
                resume_sc17 = true;
            } else {
                if (dos_ffre_sliced(ctx, DOS_SCAN_SCRATCH_FFRE)) {
                    return;
                }
                continue;
            }
        }

        if (resume_sc17) {
            resume_sc17 = false;
            const uint8_t ef = unit->ent_fnd;
            const uint8_t unclosed =
                unit->model == DOS_MODEL_4040 ? (unit->fildat[ef] & 0x20u) : (unit->pattyp[ef] & 0x20u);
            if (unclosed == 0u) {
                unit->track = unit->model == DOS_MODEL_4040 ? (unit->filtrk[ef] & 0x7fu) : unit->filtrk[ef];
                unit->sector = unit->filsec[ef];
                if (dos_delfil_start(ctx, CHAIN_SCRATCH_DATA)) {
                    return;
                }
            }
        }

        resume_sc20 = false;
        ++unit->r0;
        if (dos_ffre_sliced(ctx, DOS_SCAN_SCRATCH_FFRE)) {
            return;
        }
    }
}

/** Execute `S` (`SCRATCH`) command (`SCRTCH`). */
void dos_scrtch(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/scrtch#L3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/scrtch#L3
    //
    // `SCRTCH` runs `FS1SET`, `ALLDRS`, `OPTSCH`, zeroes `R0`, and starts `FFST` into `SC15..SC30`.
    dos_unit_t* const unit = ctx->unit;
    dos_fs1set(unit);
    dos_alldrs(unit);
    dos_optsch(ctx);
    unit->r0 = 0u;
    if (dos_ffst_sliced(ctx, DOS_SCAN_SCRATCH_FFST)) {
        return;
    }
    dos_scratch_loop(ctx, false, false);
}

/** Resume a sliced `DELFIL` chain walk, returning `true` if still pending (`DELFIL`). */
bool dos_delfil_step(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/scrtch#L48
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/scrtch#L47
    //
    // `DEL2..DEL1` reads link bytes `(TRACK, SECTOR)` via `RDBYT`, freeing each linked
    // block in BAM via `FRETS` and advancing via `NXTBUF` within `DOS_SLICE_SECTORS`
    // (stalling via `dos_stall` on cyclic chains) before running `MAPOUT` and `FRECHN`.
    dos_unit_t* const unit = ctx->unit;
    if ((unit->bulk.phase & 0x80u) != 0u) {
        unit->bulk.phase &= 0x7fu;
        dos_opnird(ctx);
        unit->bulk.visited[0] = 1u;
    }
    unit->sa = DOS_IRSA;
    (void)dos_fndrch(unit);

    while (ctx->sector_io_count + 1u < DOS_SLICE_SECTORS) {
        dos_setpnt(unit, 0u);
        unit->track = dos_rdbyt(ctx);
        unit->sector = dos_rdbyt(ctx);
        if (unit->track == 0u) {
            dos_mapout(ctx);
            dos_frechn(unit);
            return false;
        }
        if (++unit->bulk.visited[0] > DOS_MAX_CHAIN_HOPS) {
            dos_stall(ctx);
        }
        dos_frets(ctx);
        (void)dos_nxtbuf(ctx);
    }
    return true;
}

/** Free sector chain starting at `(unit->track, unit->sector)`, yielding `true` if sliced (`DELFIL`). */
bool dos_delfil_start(dos_ctx_t* const ctx, const uint8_t resume_phase) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/scrtch#L48
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/scrtch#L47
    //
    // `DELFIL` frees the head `(TRACK, SECTOR)` via `FRETS`, opens `IRSA` via `OPNIRD`
    // (deferring `OPNIRD` into the next slice with bit 7 set on `phase` if `< 2` sector
    // I/Os remain), and walks `DEL2..DEL1` via `dos_delfil_step`.
    dos_unit_t* const unit = ctx->unit;
    dos_frets(ctx);
    if (ctx->sector_io_count > DOS_SLICE_SECTORS - 2u) {
        unit->bulk.kind = DOS_BULK_CHAIN;
        unit->bulk.phase = (uint8_t)(resume_phase | 0x80u);
        return true;
    }
    dos_opnird(ctx);
    unit->bulk.visited[0] = 1u;
    if (!dos_delfil_step(ctx)) {
        return false;
    }
    unit->bulk.kind = DOS_BULK_CHAIN;
    unit->bulk.phase = resume_phase;
    return true;
}

/** Mark directory entry at `DIRBUF` deleted (`0`) and write sector (`DELDIR`). */
void dos_deldir(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/scrtch#L64
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/scrtch#L63
    //
    // `DELDIR` zeroes `(DIRBUF),0` and flushes the active directory buffer via `WRTOUT` + `WATJOB`.
    dos_unit_t* const unit = ctx->unit;
    unit->bufs[unit->dirbuf_buf][unit->dirbuf_off] = 0u;
    dos_wrtout(ctx);
    (void)dos_watjob(ctx, dos_getact(unit));
}
