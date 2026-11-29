// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: new. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/new#L7

// Declare local helpers used before their ROM-ordered definitions.
static void trnhdr(dos_unit_t* const unit);

/** Execute `N` (`NEW`) command (`NEW`). */
void dos_new(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/new#L6
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/new#L7
    //
    // `NEW` requires an explicit drive prefix (`33,SYNTAX ERROR` if defaulted). Without
    // a `,ID` argument (`N108`), it runs `INITDR`, verifies `BAM[2] == VERNUM` (`73` via
    // `VNERR` on mismatch, including `0`), and rewrites BAM/directory metadata (`N110`).
    // With `,ID`, it updates `DSKID` (calling `CLRCHN` on DOS 2.7 so `SA 1..14` buffers
    // are released before `FORMAT` clobbers `VBAMS`) and starts full `FORMAT`.
    dos_unit_t* const unit = ctx->unit;
    dos_onedrv(unit);
    const uint8_t fd = unit->model == DOS_MODEL_4040 ? unit->fildat[0] : unit->fildrv[0];
    if ((fd & 0x80u) != 0u) {
        dos_cmderr(ctx, DOS_ERR_BADFN);
    }
    const uint8_t drv = fd & 1u;
    unit->drvnum = drv;
    dos_setbmp(unit);

    const uint8_t id_pos = unit->filtbl[1];
    if (id_pos == unit->cmdsiz) {
        dos_initdr(ctx);
        if (unit->bufs[unit->bmpnt_buf][2] != unit->vernum) {
            dos_hed2ts(unit);
            dos_cmder2(ctx, DOS_ERR_CBMVER);
        }
        unit->bulk.kind = DOS_BULK_FORMAT;
        unit->bulk.phase = 2u;
        unit->bulk.u.format.drive = drv;
        unit->bulk.u.format.for_duplicate = false;
        dos_new_metadata_work(ctx);
        return;
    }

    unit->dskid[drv][0] = unit->bufs[DOS_CMD_BUF][id_pos];
    unit->dskid[drv][1] = unit->bufs[DOS_CMD_BUF][(uint8_t)(id_pos + 1u)];
    if (unit->model != DOS_MODEL_4040) {
        dos_clrchn(unit);
    }
    unit->track = 1u;
    dos_start_format(ctx, false);
}

/** Advance bounded `NEW` metadata phases (`<= DOS_SLICE_SECTORS` I/Os per slice, `new:N110..N160`). */
void dos_new_metadata_work(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/new#L38
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/new#L40
    //
    // 4040 `N110` writes `(18, 1)` (`0, $FF`), builds `NEWMAP` with `VERNUM`, marks `(18, 1)`
    // and `(18, 0)` used, populates `TRNHDR`, and writes `(18, 0)`. DOS 2.7 `N110..N160`
    // writes `NEWMAP`, `(39, 1)` (`0, $FF`), and `(39, 0)` (`38/0` link + `TRNHDR`), then
    // walks `(39, 0) -> BAM -> (39, 1)` via `OPNIRD` (`N150`) marking all BAM/directory sectors used.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t drv = unit->bulk.u.format.drive & 1u;
    unit->drvnum = drv;

    if (unit->model == DOS_MODEL_4040) {
        if (ctx->sector_io_count > DOS_SLICE_SECTORS - 2u) {
            return;
        }
        unit->bulk.kind = DOS_BULK_NONE;
        dos_setbmp(unit);
        dos_clrbam(unit);
        unit->jobnum = (uint8_t)(DOS_BAM0_BUF + drv);
        unit->buftab[unit->jobnum] = unit->dsknam;
        unit->sector = 1u;
        unit->bufs[unit->bmpnt_buf][1] = 0xffu;
        unit->track = 18u;
        (void)dos_drtwrt(ctx);

        dos_newmap(ctx);
        unit->bufs[unit->bmpnt_buf][2] = unit->vernum;
        dos_usedts(ctx);
        --unit->sector;
        dos_usedts(ctx);
        trnhdr(unit);
        (void)dos_drtwrt(ctx);
        dos_endcmd(ctx);
        return;
    }

    // DOS 2.7 `N110..N160` split across bounded `<= 4`-sector metadata phases `2..7`.
    for (;;) {
        if (unit->bulk.phase == 2u) {
            if (ctx->sector_io_count != 0u) {
                return;
            }
            dos_newmap(ctx);
            unit->bulk.phase = 3u;
        }
        if (unit->bulk.phase == 3u) {
            if (ctx->sector_io_count > DOS_SLICE_SECTORS - 2u) {
                return;
            }
            dos_setbmp(unit);
            dos_setbj(unit);
            dos_clrbam(unit);
            unit->track = unit->dirtrk;
            unit->sector = 1u;
            unit->bufs[unit->bmpnt_buf][1] = 0xffu;
            (void)dos_drtwrt(ctx);

            trnhdr(unit);
            --unit->sector;
            dos_seth(unit, unit->jobnum);
            unit->track = 0u;
            unit->r0 = 0u;
            uint8_t* const hdr_page = unit->bufs[unit->bmpnt_buf];
            hdr_page[0] = unit->bamtrk[0];
            hdr_page[1] = unit->bamsec[0];
            hdr_page[2] = unit->vernum;
            hdr_page[3] = 0u;
            hdr_page[5] = 0u;
            (void)dos_dowrit(ctx);
            unit->bulk.phase = 4u;
        }
        if (unit->bulk.phase == 4u) {
            if (ctx->sector_io_count != 0u) {
                return;
            }
            unit->track = unit->dirtrk;
            unit->sector = 0u;
            dos_setbmp(unit);
            dos_usedts(ctx);
            dos_opnird(ctx);
            unit->bulk.visited[0] = 0u;
            unit->bulk.phase = 5u;
        }
        if (unit->bulk.phase == 5u) {
            unit->sa = DOS_IRSA;
            (void)dos_fndrch(unit);
            while (unit->bulk.visited[0] < 8u) {
                if (ctx->sector_io_count >= DOS_SLICE_SECTORS) {
                    return;
                }
                dos_setpnt(unit, 0u);
                unit->track = dos_getbyt(unit, NULL);
                unit->sector = dos_getbyt(unit, NULL);
                if (unit->track == 0u) {
                    break;
                }
                ++unit->bulk.visited[0];
                dos_usedts(ctx);
                (void)dos_nxtbuf(ctx);
            }
            if (ctx->sector_io_count >= DOS_SLICE_SECTORS) {
                unit->bulk.phase = 6u;
                return;
            }
            dos_scrbam(ctx);
            unit->bulk.phase = 7u;
        }
        if (unit->bulk.phase == 6u) {
            dos_scrbam(ctx);
            unit->bulk.phase = 7u;
        }
        if (unit->bulk.phase == 7u) {
            if (ctx->sector_io_count != 0u) {
                return;
            }
            unit->bulk.kind = DOS_BULK_NONE;
            dos_nf05(ctx);
            dos_endcmd(ctx);
            return;
        }
    }
}

/** Transfer disk label, ID, and `'2A'`/`'2C'` version into `DIRBUF` (`TRNHDR`). */
static void trnhdr(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/new#L38
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/new#L95
    //
    // `TRNHDR` (and 4040's inline `N110` tail) transfers up to 16 filename bytes plus
    // `$A0` padding across 27 bytes starting at `DSKNAM` (`$90` on 4040, `6` on DOS 2.7),
    // then overwrites offsets `+$12..$13` with `DSKID` and `+$15..$16` with `'2'` + `VERNUM`.
    const uint8_t job = unit->jobnum;
    unit->buftab[job] = unit->dsknam;
    dos_trname(unit, 27u, unit->filtbl[0], job);
    uint8_t* const hdr = &unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
    const uint8_t drv = unit->drvnum & 1u;
    hdr[0x12] = unit->dskid[drv][0];
    hdr[0x13] = unit->dskid[drv][1];
    hdr[0x15] = '2';
    hdr[0x16] = unit->vernum;
}
