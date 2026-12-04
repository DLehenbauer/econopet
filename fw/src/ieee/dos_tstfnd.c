// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: tstfnd. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd#L10
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L8

/** 4040 descending track-zone upper boundaries (`DOS_4040/tstfnd:TRKNUM`). */
const uint8_t dos_ntrk_4040[4] = {36, 31, 25, 18};
// Declare local helpers used before their ROM-ordered definitions.
static void fndnxt(dos_ctx_t* const ctx);

/** Allocate next linked data sector starting from active header coordinates (`NXTTS`). */
void dos_nxtts(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L8
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L14
    //
    // `NXTTS` (`JNXTTS` on DOS 2.7) loads `(TRACK, SECTOR)` via `GETHDR` and enters
    // `NXTDS` with `TEMP = 3`.
    dos_gethdr(ctx->unit);
    dos_nxtds(ctx, 3u);
}

/** Allocate next sector from `(TRACK, SECTOR)` with `temp_passes` retries (`NXTDS`). */
void dos_nxtds(dos_ctx_t* const ctx, uint8_t temp_passes) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L12
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd#L14
    //
    // Implements `NXTDS` (including the `4040-revision2` `tstfnd:12-16` `JSR SETBMP`
    // overlay): allocates on `TRACK` via `FNDNXT` if free sectors remain, fails immediately
    // with `72, DISK FULL` when `TRACK == DIRTRK` is full (`NXDRBK`), and otherwise steps
    // outward from `DIRTRK` and bounces across half-disks up to `temp_passes` times.
    dos_unit_t* const unit = ctx->unit;
    for (;;) {
        const uint8_t entry_off = dos_setmap(ctx);
        if (unit->bufs[unit->bmpnt_buf][entry_off] != 0u) {
            fndnxt(ctx);
            return;
        }
        if (unit->track == unit->dirtrk) {
            dos_cmderr(ctx, DOS_ERR_DSKFUL);
        }
        if (unit->track > unit->dirtrk) {
            ++unit->track;
            if (unit->track == unit->maxtrk) {
                unit->track = (uint8_t)(unit->dirtrk - 1u);
                unit->sector = 0u;
                if (--temp_passes == 0u) {
                    dos_cmderr(ctx, DOS_ERR_DSKFUL);
                }
            }
        } else {
            --unit->track;
            if (unit->track == 0u) {
                unit->track = (uint8_t)(unit->dirtrk + 1u);
                unit->sector = 0u;
                if (--temp_passes == 0u) {
                    dos_cmderr(ctx, DOS_ERR_DSKFUL);
                }
            }
        }
    }
}

/** Find optimum sector starting at `sector + secinc` on `unit->track` and mark it used (`FNDNXT`). */
static void fndnxt(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L52
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd#L56
    //
    // `FNDNXT` adds `SECINC`, wraps `SECTOR >= LSTSEC` by subtracting `LSTSEC` and
    // decrementing once more when nonzero (skewing wrap passes), searches upward from
    // `SECTOR` and then from `0`, and unwinds with `71,DIR ERROR` if no free bit exists.
    dos_unit_t* const unit = ctx->unit;
    unit->sector = (uint8_t)(unit->sector + unit->secinc);
    unit->lstsec = dos_maxsec(unit, unit->track);
    unit->cmd = unit->lstsec;
    if (unit->sector >= unit->lstsec) {
        unit->sector = (uint8_t)(unit->sector - unit->lstsec);
        if (unit->sector != 0u) {
            --unit->sector;
        }
    }

    // Search from the interleave target to `LSTSEC - 1`, wrapping once to `0` if needed.
    // On 4040 (`DOS_4040/tstfnd#L52`), `FNDN0` validates the track bitmap via `AVAIL -> AVCK`
    // and decrements `CMD` from `LSTSEC`, so `71,DIR ERROR` reports the wrapped interleave sector.
    if (unit->model == DOS_MODEL_4040) {
        dos_avck(ctx, dos_setmap(ctx));
        for (;;) {
            if (dos_freuse(ctx, NULL, NULL, NULL) != 0u) {
                dos_usedts(ctx);
                return;
            }
            unit->cmd = (uint8_t)(unit->cmd - 1u);
            if ((unit->cmd & 0x80u) != 0u) {
                dos_cmder2(ctx, DOS_ERR_DIRERR);
            }
            if (unit->sector == unit->lstsec) {
                unit->sector = 0u;
                dos_avck(ctx, dos_setmap(ctx));
            } else {
                ++unit->sector;
            }
        }
    }
    if (dos_getsec(ctx)) {
        dos_usedts(ctx);
        return;
    }
    unit->sector = 0u;
    if (dos_getsec(ctx)) {
        dos_usedts(ctx);
        return;
    }
    dos_cmder2(ctx, DOS_ERR_DIRERR);
}

/** Allocate initial file sector nearest `DIRTRK` and mark it used (`INTTS`). */
void dos_intts(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L91
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd#L87
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L16
    //
    // `INTTS` (`JINTTS` on DOS 2.7) alternates outward `(DIRTRK - R0, DIRTRK + R0)` to
    // pick the closest track with free blocks, then allocates from `SECTOR = 0`. Note
    // that an exhausted disk raises `72, DISK FULL` (`CMDERR`) on 4040 (`LOOP`) versus
    // `67,ILLEGAL TRACK OR SECTOR` (`CMDER2`) on DOS 2.7 when `DIRTRK + R0 >= MAXTRK` (`ITS2`).
    dos_unit_t* const unit = ctx->unit;
    if (unit->model == DOS_MODEL_4040) {
        dos_setbmp(unit);
        for (uint8_t trk = 17u; trk > 0u; --trk) {
            if (unit->bufs[unit->bmpnt_buf][trk << 2u] != 0u) {
                unit->track = trk;
                goto found_track;
            }
            const uint8_t high = (uint8_t)(36u - trk);
            if (unit->bufs[unit->bmpnt_buf][high << 2u] != 0u) {
                unit->track = high;
                goto found_track;
            }
        }
        dos_cmderr(ctx, DOS_ERR_DSKFUL);
    } else {
        uint8_t dist = 1u;
        for (;;) {
            if (dist < unit->dirtrk) {
                unit->track = (uint8_t)(unit->dirtrk - dist);
                const uint8_t off = dos_setmap(ctx);
                if (unit->bufs[unit->bmpnt_buf][off] != 0u) {
                    break;
                }
            }
            unit->track = (uint8_t)(unit->dirtrk + dist);
            ++dist;
            if (unit->track >= unit->maxtrk) {
                dos_cmder2(ctx, DOS_ERR_SYSTS);
            }
            const uint8_t off = dos_setmap(ctx);
            if (unit->bufs[unit->bmpnt_buf][off] != 0u) {
                break;
            }
        }
    }

    // Allocate the lowest free sector on the selected track via `GETSEC` + `USEDTS`.
found_track:
    unit->sector = 0u;
    if (!dos_getsec(ctx)) {
        dos_cmder2(ctx, DOS_ERR_DIRERR);
    }
    dos_usedts(ctx);
}

/** Point `BMPNT` to byte `0` of `BAM0` (`bufs[12]`) or `BAM1` (`bufs[13]`) (`SETBMP`). */
void dos_setbmp(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L128
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd#L131
    //
    // `SETBMP` loads `IPBM,X` (`$41` or `$42`) into `BMPNT+1` and `0` into `BMPNT`.
    unit->bmpnt_buf = (uint8_t)(DOS_BAM0_BUF + (unit->drvnum & 1u));
    unit->bmpnt_off = 0u;
}

/** Find first free sector `>= unit->sector` on `unit->track` (`GETSEC` / `AVAIL`). */
bool dos_getsec(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L138
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd#L142
    //
    // `GETSEC` (and 4040's `AVAIL`/`AV2` shift scan) loads the track BAM via `SETMAP`,
    // verifies bitmap integrity via `AVCK`, sets `LSTSEC = MAXSEC(TRACK)`, and advances
    // `SECTOR` upward to the first free sector `< LSTSEC`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t entry_off = dos_setmap(ctx);
    dos_avck(ctx, entry_off);
    unit->lstsec = dos_maxsec(unit, unit->track);
    const uint8_t* const bam = unit->bufs[unit->bmpnt_buf];

    while (unit->sector < unit->lstsec) {
        const uint8_t byte_off = (uint8_t)(entry_off + 1u + (unit->sector >> 3u));
        const uint8_t mask = (uint8_t)(1u << (unit->sector & 7u));
        if ((bam[byte_off] & mask) != 0u) {
            return true;
        }
        ++unit->sector;
    }
    return false;
}

/** Verify that track entry `entry_off` in `BMPNT` has popcount equal to its free-count byte (`AVCK`). */
void dos_avck(dos_ctx_t* const ctx, const uint8_t entry_off) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L163
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd#L167
    //
    // `AVCK` counts set bits across the `BAMSIZ - 1` bitmap bytes (`3` on 4040, `4` on
    // 8050/8250) and unwinds with `71,DIR ERROR` via `CMDER2` if the sum differs from
    // the track's free-sector count byte.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t* const bam = unit->bufs[unit->bmpnt_buf];
    const uint8_t expected = bam[entry_off];
    const uint8_t bitmap_bytes = (uint8_t)(unit->bamsiz - 1u);
    uint8_t count = 0u;

    for (uint8_t b = 1u; b <= bitmap_bytes; ++b) {
        uint8_t bits = bam[(uint8_t)(entry_off + b)];
        while (bits != 0u) {
            count = (uint8_t)(count + (bits & 1u));
            bits >>= 1u;
        }
    }

    if (count != expected) {
        dos_cmder2(ctx, DOS_ERR_DIRERR);
    }
}

/** Return the sector count for `track` from `unit`'s zone boundary tables (`MAXSEC`). */
uint8_t dos_maxsec(const dos_unit_t* const unit, const uint8_t track) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstfnd#L183
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstfnd#L202
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L18
    //
    // 4040 `MAXSEC` scans `TRKNUM[3..0]` downward. DOS 2.7 `JMXSEC` (`romtbl:MAXSEC`)
    // branches to `MAXSE2` (`TRKNUM+4` second-side boundaries `155, 142, 131, 117`)
    // whenever `track >= TRKNUM[0]` (`78`).
    uint8_t x = unit->nzones;
    if (unit->model != DOS_MODEL_4040 && track >= unit->trknum[0]) {
        do {
            --x;
        } while (x > 0u && track >= unit->trknum[x + 4u]);
        return unit->numsec[x];
    }
    do {
        --x;
    } while (x > 0u && track >= unit->trknum[x]);
    return unit->numsec[x];
}
