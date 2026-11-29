// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: addfil. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addfil#L4

/** Write the populated directory entry for `ADDFIL` after target directory slot is positioned. */
static void addfil_write_entry(dos_ctx_t* const ctx, const uint8_t saved_sa, const uint8_t saved_lx,
                               const uint8_t file_trk, const uint8_t file_sec, const uint8_t file_type,
                               const uint8_t target_drv, const bool allocated_dir_block) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addfil#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addfil#L4
    //
    // Implements `AF20..AF50`: writes the open-or-REL type byte (`RELTYP | $80`),
    // initial `(FILTRK, FILSEC)`, 16-byte `$A0`-padded filename (`TRNAME`), cleared
    // block/replace bytes, optional REL `(TRKSS, SECSS, REC)`, and restores
    // `(LINDX, SA, DSEC, DIND)` using 4040 (`FILDAT`, masked `ENTSEC`/`ENTIND`) or
    // DOS 2.7 (`PATTYP`, `FILDRV`) tables.
    dos_unit_t* const unit = ctx->unit;
    if (allocated_dir_block && file_type == DOS_RELTYP) {
        unit->rel_dir_bam_dirty |= (uint8_t)(1u << target_drv);
    }

    // Position `DIRBUF` at `DELIND` and emit `(TYPE, FILTRK, FILSEC)` plus filename.
    dos_setpnt(unit, unit->delind);
    unit->type = file_type;
    const uint8_t raw_type = file_type == DOS_RELTYP ? (uint8_t)(file_type | 0x80u) : file_type;
    dos_putbyt(ctx, raw_type, NULL);
    unit->filtrk[0] = file_trk;
    dos_putbyt(ctx, file_trk, NULL);
    unit->filsec[0] = file_sec;
    dos_putbyt(ctx, file_sec, NULL);

    const uint8_t act = dos_getact(unit);
    dos_trname(unit, 16u, unit->filtbl[0], act);

    // Clear directory entry tail (`AF30`) and populate REL side-sector metadata when `RELTYP`.
    uint8_t* const page = unit->bufs[unit->dirbuf_buf];
    for (uint8_t y = 16u; y < 27u; ++y) {
        page[(uint8_t)(unit->dirbuf_off + y)] = 0u;
    }
    if (file_type == DOS_RELTYP) {
        page[(uint8_t)(unit->dirbuf_off + 16u)] = unit->trkss;
        page[(uint8_t)(unit->dirbuf_off + 17u)] = unit->secss;
        page[(uint8_t)(unit->dirbuf_off + 18u)] = unit->rec;
    }
    (void)dos_drtwrt(ctx);

    // Restore saved channel registers and record directory entry location (`AF50`).
    unit->lindx = saved_lx;
    unit->sa = saved_sa;
    if (saved_lx < DOS_FILE_CHANNELS) {
        unit->dir_published |= (uint8_t)(1u << saved_lx);
    }
    if (unit->model == DOS_MODEL_4040) {
        unit->entsec[0] = unit->delsec & 0x1fu;
        unit->entind[0] = unit->delind & 0xe0u;
        unit->dsec[saved_lx] = unit->entsec[0];
        unit->dind[saved_lx] = unit->entind[0];
        unit->fildat[0] = (uint8_t)(((file_type << 1u) & 0x1eu) | target_drv);
    } else {
        unit->entsec[0] = unit->delsec;
        unit->entind[0] = unit->delind;
        unit->dsec[saved_lx] = unit->delsec;
        unit->dind[saved_lx] = unit->delind;
        unit->pattyp[0] = file_type;
        unit->fildrv[0] = target_drv;
    }
}

/** Populate or extend directory with a new file entry for `OPNWCH`, yielding `true` if sliced (`addfil:ADDFIL`). */
bool dos_addfil_start(dos_ctx_t* const ctx, const dos_addfil_caller_t caller, const uint8_t saved_cpydtd[8]) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addfil#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addfil#L4
    //
    // Implements `ADDFIL..AF15`, preserving the ROM stack saves (`SA`, `LINDX`,
    // `SECTOR`, `TRACK`, `TYPE`) across `CURBLK` and yielding into
    // `DOS_SCAN_ADDFIL` when `SRCHST` or `SEARCH` reaches `DOS_SLICE_SECTORS`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t saved_sa = unit->sa;
    const uint8_t saved_lx = unit->lindx;
    const uint8_t file_sec = unit->sector;
    const uint8_t file_trk = unit->track;
    const uint8_t file_type = unit->type;

    // Inspect `IRSA`'s last accessed search buffer (`CURBLK`) to decide whether a deleted slot is known.
    unit->sa = DOS_IRSA;
    dos_curblk(unit);
    const uint8_t target_drv = unit->model == DOS_MODEL_4040 ? (unit->fildat[0] & 1u) : (unit->fildrv[0] & 1u);
    unit->drvnum = target_drv;

    bool allocated_dir_block = false;
    bool found_slot = true;
    if (((unit->lstjob[unit->jobnum] ^ target_drv) & 1u) != 0u) {
        unit->delind = 1u;
        if (dos_srchst_sliced(ctx, DOS_SCAN_ADDFIL, &found_slot)) {
            goto park_addfil;
        }
    } else if (unit->delsec == 0u) {
        unit->delind = 1u;
        if (dos_search_sliced(ctx, DOS_SCAN_ADDFIL, &found_slot)) {
            goto park_addfil;
        }
    }

    // Reserve the reread/write pair, or a fresh budget for allocation, BAM replacement, and both writes.
    const unsigned int tail_io = found_slot ? (unit->delsec != unit->sector ? 2u : 1u) : DOS_SLICE_SECTORS;
    if (ctx->sector_io_count + tail_io > DOS_SLICE_SECTORS) {
        unit->bulk.kind = DOS_BULK_GROW_OR_SCAN;
        unit->bulk.phase = found_slot ? DOS_SCAN_ADDFIL_WRITE : DOS_SCAN_ADDFIL_EXTEND;
        goto park_addfil;
    }
    if (!found_slot) {
        dos_nxdrbk(ctx);
        allocated_dir_block = true;
        unit->delsec = unit->sector;
        unit->delind = 2u;
    } else if (unit->delsec != unit->sector) {
        unit->sector = unit->delsec;
        (void)dos_drtrd(ctx);
    }

    addfil_write_entry(ctx, saved_sa, saved_lx, file_trk, file_sec, file_type, target_drv, allocated_dir_block);
    return false;

    // Save the ROM's pushed registers in `bulk.u.scan` until `dos_addfil_after_scan` resumes.
park_addfil:
    unit->bulk.u.scan.addfil_caller = (uint8_t)caller;
    unit->bulk.u.scan.addfil_sa = saved_sa;
    unit->bulk.u.scan.addfil_lx = saved_lx;
    unit->bulk.u.scan.addfil_trk = file_trk;
    unit->bulk.u.scan.addfil_sec = file_sec;
    unit->bulk.u.scan.addfil_type = file_type;
    if (caller == DOS_ADDFIL_CPYDTD && saved_cpydtd != NULL) {
        memcpy(unit->bulk.u.scan.saved_cpydtd, saved_cpydtd, 8u);
    }
    return true;
}

/** Complete `ADDFIL` and its caller tail after a sliced directory scan finishes. */
void dos_addfil_after_scan(dos_ctx_t* const ctx, const bool found_slot) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addfil#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addfil#L4
    //
    // Resumes `AF15..AF50` after `DOS_SCAN_ADDFIL` completes, extending the
    // directory via `NXDRBK` when no deleted slot was found and resuming the
    // interrupted `OPEN`, `COPY`, or `CPYDTD` caller.
    dos_unit_t* const unit = ctx->unit;
    const dos_addfil_caller_t caller = (dos_addfil_caller_t)unit->bulk.u.scan.addfil_caller;
    const uint8_t saved_sa = unit->bulk.u.scan.addfil_sa;
    const uint8_t saved_lx = unit->bulk.u.scan.addfil_lx;
    const uint8_t file_trk = unit->bulk.u.scan.addfil_trk;
    const uint8_t file_sec = unit->bulk.u.scan.addfil_sec;
    const uint8_t file_type = unit->bulk.u.scan.addfil_type;
    uint8_t saved_cpydtd[8];
    memcpy(saved_cpydtd, unit->bulk.u.scan.saved_cpydtd, sizeof(saved_cpydtd));

    const uint8_t target_drv = unit->model == DOS_MODEL_4040 ? (unit->fildat[0] & 1u) : (unit->fildrv[0] & 1u);
    unit->drvnum = target_drv;
    // Keep the scan result and saved caller registers without rescanning or publishing twice.
    const unsigned int tail_io = found_slot ? (unit->delsec != unit->sector ? 2u : 1u) : DOS_SLICE_SECTORS;
    if (ctx->sector_io_count + tail_io > DOS_SLICE_SECTORS) {
        unit->bulk.kind = DOS_BULK_GROW_OR_SCAN;
        unit->bulk.phase = found_slot ? DOS_SCAN_ADDFIL_WRITE : DOS_SCAN_ADDFIL_EXTEND;
        return;
    }
    bool allocated_dir_block = false;
    if (!found_slot) {
        dos_nxdrbk(ctx);
        allocated_dir_block = true;
        unit->delsec = unit->sector;
        unit->delind = 2u;
    } else if (unit->delsec != unit->sector) {
        unit->sector = unit->delsec;
        (void)dos_drtrd(ctx);
    }

    addfil_write_entry(ctx, saved_sa, saved_lx, file_trk, file_sec, file_type, target_drv, allocated_dir_block);
    if (caller == DOS_ADDFIL_OPEN) {
        dos_opfin(ctx);
        return;
    }
    dos_copy_after_addfil(ctx, caller == DOS_ADDFIL_CPYDTD, saved_cpydtd);
}
