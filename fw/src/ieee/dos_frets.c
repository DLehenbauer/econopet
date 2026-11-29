// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: frets. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L5

// Declare local helpers used before their ROM-ordered definitions.
static void rdbam(dos_ctx_t* const ctx);
static void rdnbam(dos_ctx_t* const ctx);

/** Mark `(unit->track, unit->sector)` free in BAM if currently used (`FRETS`). */
void dos_frets(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/frets#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L10
    //
    // `FRETS` (`JFRETS` on DOS 2.7) returns immediately if the bit is already free,
    // otherwise sets the bit, increments the per-track free count, marks `MDIRTY[drv]`,
    // and (on DOS 2.7 when `TRACK != DIRTRK`) increments `NDBL/NDBH`.
    dos_unit_t* const unit = ctx->unit;
    uint8_t entry_off = 0u, byte_off = 0u, mask = 0u;
    if (dos_freuse(ctx, &entry_off, &byte_off, &mask) != 0u) {
        return;
    }
    uint8_t* const bam = unit->bufs[unit->bmpnt_buf];
    bam[byte_off] |= mask;
    ++bam[entry_off];
    const uint8_t drv = unit->drvnum & 1u;
    unit->mdirty[drv] = 1u;
    if (unit->model != DOS_MODEL_4040 && unit->track != unit->dirtrk) {
        ++unit->ndb[drv];
    }
}

/** Mark `(unit->track, unit->sector)` used in BAM if currently free (`USEDTS`). */
void dos_usedts(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L6
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L36
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L12
    //
    // `USEDTS` (`JUSED` on DOS 2.7) returns if already allocated, otherwise clears the
    // sector bit, decrements the per-track free count, marks `MDIRTY[drv]`, and on DOS 2.7
    // decrements `NDBL/NDBH` (for `TRACK != DIRTRK`) and formats a non-unwinding
    // `72, DISK FULL` warning via `ERRMSG` whenever fewer than 3 free blocks remain (`USEDT3`).
    dos_unit_t* const unit = ctx->unit;
    uint8_t entry_off = 0u, byte_off = 0u, mask = 0u;
    if (dos_freuse(ctx, &entry_off, &byte_off, &mask) == 0u) {
        return;
    }
    uint8_t* const bam = unit->bufs[unit->bmpnt_buf];
    bam[byte_off] ^= mask;
    --bam[entry_off];
    const uint8_t drv = unit->drvnum & 1u;
    unit->mdirty[drv] = 1u;
    if (unit->model != DOS_MODEL_4040) {
        if (unit->track != unit->dirtrk) {
            --unit->ndb[drv];
        }
        if (unit->ndb[drv] < 3u) {
            dos_errmsg(unit, DOS_ERR_DSKFUL);
        }
    }
}

/** Test `(unit->track, unit->sector)` in BAM, returning nonzero when free (`FREUSE`). */
uint8_t dos_freuse(dos_ctx_t* const ctx, uint8_t* const entry_off_out, uint8_t* const byte_off_out,
                   uint8_t* const bit_mask_out) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L20
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L72
    //
    // `FREUSE` resolves the track's BAM entry (`SETMAP` on DOS 2.7, `TRACK * 4` on 4040),
    // selects byte `entry_off + 1 + (SECTOR >> 3)` and `BMASK[SECTOR & 7]`, and tests
    // whether the sector bit is `1` (free) or `0` (allocated).
    dos_unit_t* const unit = ctx->unit;
    const uint8_t entry_off = dos_setmap(ctx);
    const uint8_t byte_off = (uint8_t)(entry_off + 1u + (unit->sector >> 3u));
    const uint8_t mask = (uint8_t)(1u << (unit->sector & 7u));
    if (entry_off_out != NULL) {
        *entry_off_out = entry_off;
    }
    if (byte_off_out != NULL) {
        *byte_off_out = byte_off;
    }
    if (bit_mask_out != NULL) {
        *bit_mask_out = mask;
    }
    return unit->bufs[unit->bmpnt_buf][byte_off] & mask;
}

/** Traverse SETMAP's cached BAM pages, returning true before a budgeted flush/read would exceed the slice. */
static bool setmap_run(dos_ctx_t* const ctx, const bool sliced, uint8_t* const hops) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L95
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L12
    //
    // On 4040, `BAM0`/`BAM1` holds the single BAM sector and entry `Y` is `track * 4`.
    // On DOS 2.7, `SETMAP` validates `1 <= track < MAXTRK` (`66`), steps off a resident
    // `(39, 0)` directory header via `RDNBAM`, rewinds via `RDBAM` when `track < LOTRK`,
    // walks forward via `RDNBAM` while `track >= HITRK`, re-checks `track >= LOTRK` (`67`),
    // and leaves the selected page ready for `MBAM`.
    dos_unit_t* const unit = ctx->unit;
    if (unit->model == DOS_MODEL_4040) {
        dos_setbmp(unit);
        return false;
    }

    dos_setbj(unit);
    dos_setbmp(unit);
    if (unit->track == 0u || unit->track >= unit->maxtrk) {
        dos_cmder2(ctx, DOS_ERR_BADTS);
    }

    // Step from a resident directory header `(39, 0)` into the first BAM sector, or rewind if below `LOTRK`.
    if (unit->hdr_ts[unit->jobnum][0] == unit->dirtrk && unit->hdr_ts[unit->jobnum][1] == 0u) {
        if (sliced && ctx->sector_io_count + 1u + (unit->mdirty[unit->drvnum & 1u] != 0u) > DOS_SLICE_SECTORS) {
            return true;
        }
        rdnbam(ctx);
    }
    if (unit->track < unit->bufs[unit->bmpnt_buf][unit->lotrk]) {
        if (sliced && ctx->sector_io_count + 1u + (unit->mdirty[unit->drvnum & 1u] != 0u) > DOS_SLICE_SECTORS) {
            return true;
        }
        rdbam(ctx);
    }

    // Follow `RDNBAM` links up to `DOS_MAX_BAM_HOPS` (`4` BAM pages on 8250).
    // Yield stalled if a corrupt BAM sector links in a cycle with `HITRK <= track`.
    while (unit->track >= unit->bufs[unit->bmpnt_buf][5]) {
        if (sliced && ctx->sector_io_count + 1u + (unit->mdirty[unit->drvnum & 1u] != 0u) > DOS_SLICE_SECTORS) {
            return true;
        }
        if (++*hops > DOS_MAX_BAM_HOPS) {
            dos_stall(ctx);
        }
        rdnbam(ctx);
    }
    if (unit->track < unit->bufs[unit->bmpnt_buf][unit->lotrk]) {
        dos_cmder2(ctx, DOS_ERR_SYSTS);
    }
    return false;
}

/** Ensure the BAM sector covering `unit->track` is resident and return its entry offset (`SETMAP`). */
uint8_t dos_setmap(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L95
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L12
    //
    // Bounded native callers run the complete traversal before selecting the track entry.
    uint8_t hops = 0u;
    (void)setmap_run(ctx, false, &hops);
    return dos_mbam(ctx, ctx->unit->track, NULL);
}

/** Select a chain block's BAM within the slice budget, retaining the cyclic-map guard across yields. */
bool dos_setmap_sliced(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L95
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L12
    //
    // DELFIL resets map_hops for each link and calls FRETS only after this traversal completes.
    return setmap_run(ctx, true, &ctx->unit->bulk.map_hops);
}

/** Set `unit->jobnum = DOS_BAM0_BUF + unit->drvnum` (`SETBJ`). */
void dos_setbj(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L152
    //
    // `SETBJ` computes `JOBNUM = DRVNUM + BAMJOB` (`12 + drv`, matching 4040's inline
    // `ADC #BAMJOB` in `tst2:INITSU`, `close:MO10`, and `new:N110`).
    unit->jobnum = (uint8_t)(DOS_BAM0_BUF + (unit->drvnum & 1u));
}

/** Flush dirty BAM and read the first BAM sector (`BAMTRK[0], BAMSEC[0]`) into `jobnum` (`RDBAM`). */
static void rdbam(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L161
    //
    // `RDBAM` flushes any dirty cached BAM page via `SCRBAM`, writes `(BAMTRK[0], BAMSEC[0])`
    // (`38/0`) into `HDRS[JOBNUM]` while preserving its cached disk ID, and calls `DOREAD`.
    dos_unit_t* const unit = ctx->unit;
    dos_scrbam(ctx);
    unit->hdr_ts[unit->jobnum][0] = unit->bamtrk[0];
    unit->hdr_ts[unit->jobnum][1] = unit->bamsec[0];
    (void)dos_doread(ctx);
}

/** Flush dirty BAM and follow `(BMPNT[0], BMPNT[1])` to the next linked BAM sector (`RDNBAM`). */
static void rdnbam(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L172
    //
    // `RDNBAM` flushes any dirty cached BAM page via `SCRBAM`, copies bytes `0..1` of
    // `BMPNT` into `HDRS[JOBNUM]` track/sector, and calls `DOREAD`.
    dos_unit_t* const unit = ctx->unit;
    dos_scrbam(ctx);
    const uint8_t* const bam = unit->bufs[unit->bmpnt_buf];
    unit->hdr_ts[unit->jobnum][0] = bam[0];
    unit->hdr_ts[unit->jobnum][1] = bam[1];
    (void)dos_doread(ctx);
}

/** Compute byte offset `Y` of `track`'s entry within `BMPNT` (`MBAM`). */
uint8_t dos_mbam(dos_ctx_t* const ctx, const uint8_t track, bool* const overflow) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L185
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L20
    //
    // 4040 indexes `4 * track` directly (`FREUSE`), whereas DOS 2.7 `MBAM` (`MBAM2`)
    // multiplies `(track - BMPNT[LOTRK]) * BAMSIZ` by shift-and-add (unwinding with
    // `67,ILLEGAL TRACK OR SECTOR` if an intermediate sum carries) and adds `MAPOFF`,
    // returning carry in `*overflow` for `NEWMPV`'s page-split check (`NM40`).
    dos_unit_t* const unit = ctx->unit;
    if (unit->model == DOS_MODEL_4040) {
        if (overflow != NULL) {
            *overflow = false;
        }
        return (uint8_t)(track << 2u);
    }

    const uint8_t low_trk = unit->bufs[unit->bmpnt_buf][unit->lotrk];
    uint8_t accum = (uint8_t)(track - low_trk);
    uint8_t temp = unit->bamsiz;
    uint8_t prod = 0u;

    // Multiply `(track - low_trk)` by `BAMSIZ` via `MB10..MB30`.
    while (temp != 0u) {
        const bool add = (temp & 1u) != 0u;
        temp >>= 1u;
        if (add) {
            const unsigned int sum = (unsigned int)prod + accum;
            if (sum > 0xffu) {
                dos_cmder2(ctx, DOS_ERR_SYSTS);
            }
            prod = (uint8_t)sum;
            if (temp == 0u) {
                break;
            }
        }
        accum <<= 1u;
    }

    const unsigned int final_off = (unsigned int)prod + unit->mapoff;
    if (overflow != NULL) {
        *overflow = final_off > 0xffu;
    }
    return (uint8_t)final_off;
}

/** Zero all 256 bytes of the page pointed to by `BMPNT` (`CLRBAM`). */
void dos_clrbam(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L214
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/new#L42
    //
    // `CLRBAM` (and 4040's inline `N111` loop) zeroes all 256 bytes at `(BMPNT),Y`.
    memset(unit->bufs[unit->bmpnt_buf], 0, DISKIMAGE_SECTOR_SIZE);
}

/** Flush dirty BAM and read directory header `(DIRTRK, 0)` into `drvnum`'s BAM buffer (`RDDIR`). */
void dos_rddir(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/frets#L222
    //
    // `RDDIR` selects the drive's BAM buffer via `SETBJ`, flushes any dirty BAM sector
    // via `SCRBAM`, and reads `(DIRTRK, 0)` into that buffer for `NEWDIR` header access.
    dos_unit_t* const unit = ctx->unit;
    dos_setbj(unit);
    dos_scrbam(ctx);
    unit->track = unit->dirtrk;
    unit->sector = 0u;
    dos_seth(unit, unit->jobnum);
    (void)dos_doread(ctx);
}
