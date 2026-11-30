// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: map. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map#L5

// Declare local helpers used before their ROM-ordered definitions.
static void bamout_dos27(dos_ctx_t* const ctx);

/** Build a fresh all-free BAM starting from `BAM0`/`BAM1` (`NEWMAP`). */
void dos_newmap(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir#L72
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map#L5
    //
    // `NEWMAP` points `BMPNT` at `BAM0`/`BAM1` (clearing it and selecting `SETBJ` on
    // DOS 2.7 without zeroing `NDBL/NDBH`, which only `VERDIR:VSETB` zeroes) and falls into `NEWMPV`.
    dos_unit_t* const unit = ctx->unit;
    dos_setbmp(unit);
    if (unit->model != DOS_MODEL_4040) {
        dos_clrbam(unit);
        dos_setbj(unit);
    }
    dos_newmpv(ctx);
}

/** Build an all-free BAM starting from current `BMPNT` (`NEWMPV`). */
void dos_newmpv(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir#L70
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map#L12
    //
    // 4040 `NEWMPV` (`NEWMAP`) sets link `18/1` and fills tracks `1..35` in `BAM0`/`BAM1`
    // without touching byte `2` (`VERNUM`) or disk name/ID bytes `$90..$FF`. DOS 2.7
    // `NEWMPV` builds `2` (8050) or `4` (8250) BAM pages across `BAMTRK`/`BAMSEC`,
    // splitting pages via `BAMOUT` whenever `MBAM` overflows `256` bytes (`NM45`).
    dos_unit_t* const unit = ctx->unit;
    if (unit->model == DOS_MODEL_4040) {
        dos_setbmp(unit);
        uint8_t* const bam = unit->bufs[unit->bmpnt_buf];
        bam[0] = 18u;
        bam[1] = 1u;
        for (uint8_t trk = 1u; trk < 36u; ++trk) {
            const uint8_t off = (uint8_t)(trk << 2u);
            const uint8_t secs = dos_maxsec(unit, trk);
            bam[off] = secs;
            const uint32_t mask = (1u << secs) - 1u;
            bam[off + 1u] = (uint8_t)mask;
            bam[off + 2u] = (uint8_t)(mask >> 8u);
            bam[off + 3u] = (uint8_t)(mask >> 16u);
        }
        return;
    }

    // DOS 2.7 `NEWMPV`: initialize header for `BAMTRK[0]/BAMSEC[0]` and iterate `1..MAXTRK-1`.
    dos_seth(unit, unit->jobnum);
    unit->hdr_ts[unit->jobnum][0] = unit->bamtrk[0];
    unit->hdr_ts[unit->jobnum][1] = unit->bamsec[0];
    unit->track = 1u;
    unit->bufs[unit->bmpnt_buf][unit->lotrk] = 1u;
    unit->r0 = 1u;
    const uint8_t drv = unit->drvnum & 1u;

    while (unit->track < unit->maxtrk) {
        bool overflow = false;
        uint8_t off = dos_mbam(ctx, unit->track, &overflow);
        if (overflow || (unsigned int)off + unit->bamsiz > 256u) {
            bamout_dos27(ctx);
            dos_clrbam(unit);
            unit->bufs[unit->bmpnt_buf][unit->lotrk] = unit->track;
            unit->hdr_ts[unit->jobnum][0] = unit->bamtrk[unit->r0];
            unit->hdr_ts[unit->jobnum][1] = unit->bamsec[unit->r0];
            ++unit->r0;
            off = dos_mbam(ctx, unit->track, NULL);
        }

        const uint8_t secs = dos_maxsec(unit, unit->track);
        uint8_t* const bam = unit->bufs[unit->bmpnt_buf];
        bam[off] = secs;
        const uint32_t mask = (1u << secs) - 1u;
        bam[off + 1u] = (uint8_t)mask;
        bam[off + 2u] = (uint8_t)(mask >> 8u);
        bam[off + 3u] = (uint8_t)(mask >> 16u);
        bam[off + 4u] = (uint8_t)(mask >> 24u);
        // `NM60 -> FRETS2` (`DOS_8250/map#L53-L68`, `DOS_8250/frets#L22`) marks `MDIRTY[drv] = 1`
        // before `BAMOUT` writes each page, so `MDIRTY[drv]` stays `1` if `BAMOUT` unwinds.
        unit->mdirty[drv] = 1u;
        if (unit->track != unit->dirtrk) {
            unit->ndb[drv] = (uint16_t)(unit->ndb[drv] + secs);
        }
        ++unit->track;
    }

    // Flush or advance the final BAM page and clear `MDIRTY[drv]` (`NM70`).
    bamout_dos27(ctx);
    unit->mdirty[drv] = 0u;
}

/** Write or advance one DOS 2.7 BAM page during `NEWMAP`/`NEWMPV` (`BAMOUT`/`BAMOU1`). */
static void bamout_dos27(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map#L75
    //
    // `BAMOU1` populates forward link `(BAMTRK[R0], BAMSEC[R0])`, `VERNUM` (`'C'`), `0`,
    // and `HITRK = TRACK` at bytes `0..3, 5`, then either advances `BMPNT+1` into the
    // next `VBAMS` buffer (`bufs[0..3]`) when `CMDNUM == VAL` (`0`) or writes via `DOWRIT`.
    dos_unit_t* const unit = ctx->unit;
    uint8_t* const bam = unit->bufs[unit->bmpnt_buf];
    bam[0] = unit->bamtrk[unit->r0];
    bam[1] = unit->bamsec[unit->r0];
    bam[2] = unit->vernum;
    bam[3] = 0u;
    bam[5] = unit->track;

    if (dos_cmdnum(unit) == 0u) {
        ++unit->bmpnt_buf;
    } else {
        (void)dos_dowrit(ctx);
    }
}

/** Write BAM for the drive of `LINDX`'s active buffer (`MAPOUT`). */
void dos_mapout(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L126
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map#L110
    //
    // `MAPOUT` loads `LSTJOB[GETACT]` and falls into `MO10`.
    const uint8_t act = dos_getact(ctx->unit);
    dos_mo10(ctx, ctx->unit->lstjob[act] & 1u);
}

/** Write BAM for explicit `drive` (`0` or `1`, `MO10`). */
void dos_mo10(dos_ctx_t* const ctx, const uint8_t drive) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L129
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map#L114
    //
    // 4040 `MO10` validates `MAPCHK` and writes `18/0` directly on `BAMJOB + drive`
    // without touching zero-page `DRVNUM` or `SETH`, whereas DOS 2.7 `MO10` selects
    // `DRVNUM` + `SETBJ` and falls into `JSCRBM` (`MDIRTY`-gated).
    dos_unit_t* const unit = ctx->unit;
    const uint8_t d = drive & 1u;
    if (unit->model == DOS_MODEL_4040) {
        unit->sector = 0u;
        unit->bmpnt_buf = (uint8_t)(DOS_BAM0_BUF + d);
        unit->bmpnt_off = 0u;
        unit->rel_dir_bam_dirty &= (uint8_t)~(1u << d);
        unit->mdirty[d] = 0u;
        for (uint8_t trk = 1u; trk < unit->maxtrk; ++trk) {
            unit->track = trk;
            dos_avck(ctx, (uint8_t)(trk << 2u));
        }
        unit->track = 18u;
        unit->jobnum = (uint8_t)(DOS_BAM0_BUF + d);
        (void)dos_doit(ctx, (uint8_t)(DOS_JOB_WRITE | d), unit->jobnum);
        return;
    }

    unit->drvnum = d;
    dos_setbj(unit);
    dos_scrbam(ctx);
}

/** Validate and flush `drvnum`'s cached DOS 2.7 BAM sector if `MDIRTY[drvnum]` is set (`SCRBAM`). */
void dos_scrbam(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map#L122
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L34
    //
    // `JSCRBM` (`romtbl:SCRBAM`) checks `MDIRTY[DRVNUM]`, runs `AVCK` across every track
    // in the resident BAM page (`LOTRK..HITRK-1`), and writes the cached BAM buffer via `DOWRIT`.
    dos_unit_t* const unit = ctx->unit;
    dos_setbmp(unit);
    const uint8_t drv = unit->drvnum & 1u;
    unit->rel_dir_bam_dirty &= (uint8_t)~(1u << drv);
    if (unit->mdirty[drv] == 0u) {
        return;
    }
    unit->mdirty[drv] = 0u;

    const uint8_t low = unit->bufs[unit->bmpnt_buf][unit->lotrk];
    const uint8_t high = unit->bufs[unit->bmpnt_buf][5];
    for (uint8_t trk = low; trk < high; ++trk) {
        const uint8_t off = dos_mbam(ctx, trk, NULL);
        dos_avck(ctx, off);
    }
    (void)dos_dowrit(ctx);
}

/** Store `drvnum`'s free-block count into `unit->nbtemp` (`NUMFRE`). */
void dos_numfre(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lstdir#L119
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/map#L158
    //
    // 4040 `NUMFRE` sums per-track free counts across `BAM0`/`BAM1` offsets `$04..$8C`
    // while skipping `$48` (track 18), whereas DOS 2.7 `NUMFRE` copies the maintained
    // 16-bit `NDBL/NDBH[DRVNUM]` counter into `NBTEMP`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t drv = unit->drvnum & 1u;
    if (unit->model == DOS_MODEL_4040) {
        const uint8_t* const bam = unit->bufs[DOS_BAM0_BUF + drv];
        uint16_t total = 0u;
        for (uint8_t y = 4u; y < 0x90u; y = (uint8_t)(y + 4u)) {
            if (y == 0x48u) {
                continue; // Exclude directory track 18 (`18 * 4 = $48`).
            }
            total = (uint16_t)(total + bam[y]);
        }
        unit->nbtemp = total;
    } else {
        unit->nbtemp = unit->ndb[drv];
    }
}
