// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: duplct. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/duplct#L5

// Declare local helpers used before their ROM-ordered definitions.
static _Noreturn void format_error(dos_ctx_t* const ctx, const uint8_t ctl_status);

/** Execute `D` (`DUPLICATE`) command (`DUPLCT`). */
void dos_duplct(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/duplct#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/duplct#L5
    //
    // `DUPLCT` parses `D0=1` via `PRSEQ`, runs `INITDR` on the source drive, checks
    // `BAM[2] == VERNUM` (`VNERR` -> `73`), copies `DSKID` and `VERNUM` to the destination
    // drive, closes destination channels via `CLDCHN`, and starts `FORMAT` into `CPYD1`.
    dos_unit_t* const unit = ctx->unit;
    dos_prseq(ctx);
    const uint8_t src_drv = unit->model == DOS_MODEL_4040 ? (unit->fildat[1] & 1u) : (unit->fildrv[1] & 1u);
    unit->drvnum = src_drv;
    dos_initdr(ctx);
    dos_setbmp(unit);
    if (unit->bufs[unit->bmpnt_buf][2] != unit->vernum) {
        dos_hed2ts(unit);
        dos_cmder2(ctx, DOS_ERR_CBMVER);
    }

    dos_togdrv(unit);
    const uint8_t dst_drv = unit->drvnum & 1u;
    unit->dskid[dst_drv][0] = unit->dskid[src_drv][0];
    unit->dskid[dst_drv][1] = unit->dskid[src_drv][1];
    dos_setbmp(unit);
    unit->bufs[unit->bmpnt_buf][2] = unit->vernum;
    dos_cldchn(unit);
    unit->track = 1u;
    dos_start_format(ctx, true);
}

/** Advance multi-slice 11-buffer `DUPLICATE` copy (`duplct:CPYD1..CPYTRK`). */
void dos_duplicate_work(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/duplct#L41
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/duplct#L40
    //
    // `CPYD1..CPYTRK` copies each track `1..MAXTRK-1` in batches of up to 11 buffers
    // (`SETRH` filling `10` down to `TEMP+2`, `READS` from source drive, `WRITES` to
    // destination drive) before running `INITDR` and `ENDCMD`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t dst_drv = unit->bulk.u.duplicate.dst_drive & 1u;
    const uint8_t src_drv = dst_drv ^ 1u;
    unit->drvnum = dst_drv;

    for (;;) {
        uint8_t trk = unit->bulk.u.duplicate.track;
        if (trk >= unit->maxtrk) {
            if (ctx->sector_io_count != 0u) {
                return;
            }
            unit->bulk.kind = DOS_BULK_NONE;
            dos_initdr(ctx);
            dos_endcmd(ctx);
            return;
        }

        if (unit->bulk.phase == 0u) {
            // `SETRH` + `READS`: assign up to 11 descending sectors into buffers `10..temp2` and read them.
            if (ctx->sector_io_count != 0u && ctx->sector_io_count + 11u > DOS_SLICE_SECTORS) {
                return;
            }
            unit->track = trk;
            int sec = (int)unit->bulk.u.duplicate.next_sector;
            int temp2 = 10;
            for (;;) {
                unit->sector = (uint8_t)sec;
                dos_seth(unit, (uint8_t)temp2);
                --sec;
                if (sec < 0) {
                    break;
                }
                --temp2;
                if (temp2 < 0) {
                    ++temp2;
                    break;
                }
            }
            unit->bulk.u.duplicate.next_sector = sec < 0 ? 0xffu : (uint8_t)sec;
            unit->bulk.u.duplicate.temp2 = (uint8_t)temp2;
            for (uint8_t b = (uint8_t)temp2; b <= 10u; ++b) {
                dos_setjob(ctx, (uint8_t)(DOS_JOB_READ | src_drv), b);
            }
            for (uint8_t b = (uint8_t)temp2; b <= 10u; ++b) {
                (void)dos_watjob(ctx, b);
            }
            unit->bulk.phase = 1u;
        }

        if (unit->bulk.phase == 1u) {
            const unsigned int batch = 11u - unit->bulk.u.duplicate.temp2;
            if (ctx->sector_io_count != 0u && ctx->sector_io_count + batch > DOS_SLICE_SECTORS) {
                return;
            }
            for (uint8_t b = unit->bulk.u.duplicate.temp2; b <= 10u; ++b) {
                dos_setjob(ctx, (uint8_t)(DOS_JOB_WRITE | dst_drv), b);
            }
            for (uint8_t b = unit->bulk.u.duplicate.temp2; b <= 10u; ++b) {
                (void)dos_watjob(ctx, b);
            }
            unit->bulk.phase = 0u;
            if (unit->bulk.u.duplicate.next_sector == 0xffu) {
                ++trk;
                unit->bulk.u.duplicate.track = trk;
                if (trk < unit->maxtrk) {
                    unit->bulk.u.duplicate.next_sector = (uint8_t)(dos_maxsec(unit, trk) - 1u);
                }
            }
        }
    }
}

/** Advance multi-slice `FORMAT` sector zeroing (`DOS_BULK_FORMAT`) and run `NEW`/`DUPLCT` tail. */
void dos_format_work(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/duplct#L122
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/duplct#L135
    //
    // Models the controller `FORMAT` payload (`4040-formatter` and `8050-8250-formatter`
    // in `drive-emulation-roms.json`) by zeroing every sector across `1..MAXTRK-1`,
    // yielding after one sector write per slice so `ieee_drive_task()` stays responsive,
    // then entering either synchronous `N110..N160` (`NEW`) or `CPYD1` (`DUPLCT`).
    dos_unit_t* const unit = ctx->unit;
    const bool for_duplicate = unit->bulk.u.format.for_duplicate;
    const uint8_t drv = unit->bulk.u.format.drive & 1u;
    unit->drvnum = drv;
    uint8_t trk = unit->bulk.u.format.track;
    uint8_t sec = unit->bulk.u.format.sector;
    static const uint8_t zero_sector[DISKIMAGE_SECTOR_SIZE] = {0};

    dos_media_ref_t current_ref;
    if (ctx->media == NULL || dos_media_reference(ctx->media, ctx->unit_index, drv, &current_ref) != DOS_MEDIA_OK ||
        current_ref.identity != unit->slot_ref[drv].identity) {
        if (unit->model == DOS_MODEL_4040) {
            unit->hdr_ts[0][0] = trk;
            unit->hdr_ts[0][1] = 0u;
        } else {
            // `901887-01.bin` `$067A..$0689` + `$0818..$0823`: mid-format sync loss times out
            // in `$0827` (`WAIT_SYNC`) at the start of track verification (`FMTSEC = 1`) and
            // copies `(FMTTRK, FMTSEC)` into `HDRS[0]` with controller code `$03` (`NO_SYNC`).
            unit->hdr_ts[0][0] = trk;
            unit->hdr_ts[0][1] = 1u;
        }
        format_error(ctx, DOS_CTL_NO_SYNC);
    }

    while (trk < unit->maxtrk) {
        if (unit->model == DOS_MODEL_4040) {
            // `901468-14.bin` `SET_HEADER` (`$0765..$077F`) sets `HDRS[0]` to `(trk, 0)` per track.
            unit->hdr_ts[0][0] = trk;
            unit->hdr_ts[0][1] = 0u;
        }
        const uint8_t max_s = dos_maxsec(unit, trk);
        while (sec < max_s) {
            // Yield after each erased sector so full-disk `NEW` keeps `ieee_drive_task()`
            // latency bounded to one sector write.
            if (ctx->sector_io_count >= 1u) {
                unit->bulk.u.format.track = trk;
                unit->bulk.u.format.sector = sec;
                return;
            }
            ++ctx->sector_io_count;
            const dos_media_result_t wr = dos_media_write(ctx->media, current_ref, trk, sec, zero_sector);
            if (wr != DOS_MEDIA_OK) {
                if (wr == DOS_MEDIA_READ_ONLY) {
                    format_error(ctx, DOS_CTL_WRITE_PROTECT);
                }
                // Match real 6504 `FORMAT`: the formatter writes every sector on the track
                // before verifying `0..max_s-1` and failing on the first bad sector.
                if (unit->bulk.u.format.fault_sec == DOS_UNUSED) {
                    unit->bulk.u.format.fault_sec = sec;
                }
            }
            ++sec;
        }
        if (unit->bulk.u.format.fault_sec != DOS_UNUSED) {
            if (unit->model != DOS_MODEL_4040) {
                // `901887-01.bin` `$06D3..$06D7` (`LDA #$05 / JMP $07F8`) and `$0818..$0823`
                // write `(FMTTRK, FMTSEC)` into `HDRS[0]` and exit with `$05` (`23,READ ERROR`).
                unit->hdr_ts[0][0] = trk;
                unit->hdr_ts[0][1] = unit->bulk.u.format.fault_sec;
            }
            format_error(ctx, DOS_CTL_CHECKSUM);
        }
        sec = 0u;
        if (unit->model == DOS_MODEL_8250) {
            // `901887-01.bin` `$0718..$074A`: double-sided 8250 formats Side 0 (`trk`) and
            // Side 1 (`trk + 77`) on each physical cylinder before stepping inward.
            if (trk < 78u) {
                trk = (uint8_t)(trk + 77u);
            } else {
                trk = (uint8_t)(trk - 76u);
                if (trk >= 78u) {
                    trk = unit->maxtrk;
                }
            }
        } else {
            ++trk;
        }
    }

    unit->jobs[0] = DOS_CTL_OK;
    if (!for_duplicate) {
        unit->bulk.kind = DOS_BULK_NONE;
        dos_new_metadata(ctx);
        return;
    }

    // Transition `DUPLCT` into track-by-track 11-buffer `CPYD1..CPYTRK` copy.
    unit->bulk.kind = DOS_BULK_DUPLICATE;
    unit->bulk.phase = 0u;
    unit->bulk.u.duplicate.dst_drive = drv;
    unit->bulk.u.duplicate.track = 1u;
    unit->bulk.u.duplicate.next_sector = (uint8_t)(dos_maxsec(unit, 1u) - 1u);
}

/** Initialize RAM buffers and verify writable target media before starting `FORMAT` (`duplct:FORMAT`). */
void dos_start_format(dos_ctx_t* const ctx, const bool for_duplicate) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/duplct#L122
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/duplct#L135
    //
    // `FORMAT` overwrites `BUFS[0..2]` on 4040 or `VBAMS` `BUFS[0..3]` (plus `FMTTRK = 1`,
    // `FMTDAT = 0`, `MAXGAP = TLGAP`) on DOS 2.7, sets `HDRS[0]` via `SETH`, and runs `EXEC`.
    // Probes `(1, 0)` immediately so missing or read-only media fails before arming slices.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t drv = unit->drvnum & 1u;

    const uint8_t pages = unit->model == DOS_MODEL_4040 ? 3u : 4u;
    for (uint8_t p = 0u; p < pages; ++p) {
        memset(unit->bufs[p], 0, DISKIMAGE_SECTOR_SIZE);
    }
    dos_seth(unit, 0u);
    if (unit->model == DOS_MODEL_4040) {
        // `901468-14.bin` `$052B` runs `SET_HEADER` (`HDRS[0] = (1, 0)`) prior to media/WP checks.
        unit->hdr_ts[0][0] = 1u;
        unit->hdr_ts[0][1] = 0u;
    }

    if (ctx->media == NULL) {
        if (unit->model != DOS_MODEL_4040) {
            // `901887-01.bin` `$0565: LDA $40 / BMI $0565`: with no disk in the drive, the
            // 300-RPM sync check spins forever on the 6504 while main DOS spins in `WATJOB`.
            unit->jobs[0] = (uint8_t)(DOS_JOB_EXEC | drv);
            dos_stall(ctx);
        }
        format_error(ctx, DOS_CTL_NO_SYNC);
    }
    dos_media_ref_t ref;
    const dos_media_result_t ref_res = dos_media_reference(ctx->media, ctx->unit_index, drv, &ref);
    if (ref_res != DOS_MEDIA_OK) {
        if (ref_res == DOS_MEDIA_ABSENT) {
            if (unit->model != DOS_MODEL_4040) {
                unit->jobs[0] = (uint8_t)(DOS_JOB_EXEC | drv);
                dos_stall(ctx);
            }
            format_error(ctx, DOS_CTL_NO_SYNC);
        }
        if (unit->model != DOS_MODEL_4040) {
            unit->hdr_ts[0][0] = 1u;
            unit->hdr_ts[0][1] = 0u;
        }
        format_error(ctx, DOS_CTL_CHECKSUM);
    }

    // Test write permission on `(1, 0)` immediately so write-protected media fails before slicing.
    static const uint8_t zero_sector[DISKIMAGE_SECTOR_SIZE] = {0};
    ++ctx->sector_io_count;
    const dos_media_result_t wr = dos_media_write(ctx->media, ref, 1u, 0u, zero_sector);
    if (wr == DOS_MEDIA_READ_ONLY) {
        format_error(ctx, DOS_CTL_WRITE_PROTECT);
    }

    // `DOS_8250/new#L18-L28` and `DOS_8250/duplct#L135-L170`: full `NEW` (`FORMAT`) does not
    // run `INITDR` or `AUTOI`, so `WPSW` and `NODRV` retain their prior values (latching any
    // pending host media insertion into `wpsw[drv]` before updating `slot_ref[drv]`).
    (void)dos_sync_wpsw(unit, ctx->media, ctx->unit_index, drv);
    unit->slot_ref[drv] = ref;
    if (wr == DOS_MEDIA_OK) {
        dos_set_media_id(unit, drv, ref.identity, unit->dskid[drv][0], unit->dskid[drv][1]);
    }

    unit->bulk.kind = DOS_BULK_FORMAT;
    unit->bulk.phase = 0u;
    unit->bulk.u.format.drive = drv;
    unit->bulk.u.format.track = 1u;
    unit->bulk.u.format.sector = 1u;
    unit->bulk.u.format.fault_sec = wr == DOS_MEDIA_OK ? DOS_UNUSED : 0u;
    unit->bulk.u.format.for_duplicate = for_duplicate;
    dos_format_work(ctx);
}

/** Fail `FORMAT` with the model's exact controller error behavior (`duplct:FMT105`). */
static _Noreturn void format_error(dos_ctx_t* const ctx, const uint8_t ctl_status) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/duplct#L136
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/duplct#L161
    //
    // 4040 `FMT105` overwrites any non-`1` `JOBS[0]` result with `LDA #3 / LDX #0 / JMP ERROR`
    // (`21,READ ERROR`), whereas DOS 2.7 `FMT105` passes the raw controller code (`26` on WP, `75` on speed).
    const uint8_t reported = ctx->unit->model == DOS_MODEL_4040 ? DOS_CTL_NO_SYNC : ctl_status;
    dos_error(ctx, reported, 0u);
}
