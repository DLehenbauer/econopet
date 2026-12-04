// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: copyall. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall#L17

// Declare local helpers used before their ROM-ordered definitions.
static void trfnme(dos_unit_t* const unit);

/** Enter `MOVLP2` of disk-to-disk `COPYALL` (`copyall:MOVLP2`). */
void dos_cpydtd_movlp2(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copyall#L17
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall#L17
    //
    // `MOVLP2` runs `OPTSCH`, initializes `PUPS1`, and starts `FFST` into `FIXIT`/`ENDIT`.
    dos_unit_t* const unit = ctx->unit;
    dos_optsch(ctx);
    dos_pups1(unit);
    if (dos_ffst_sliced(ctx, DOS_SCAN_CPYDTD_FFST)) {
        return;
    }
    dos_cpydtd_prepare_entry(ctx);
}

/** Start copying matched entry in `CPYDTD` (`copyall:FIXIT..EXLP2`). */
void dos_cpydtd_prepare_entry(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copyall#L45
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall#L45
    //
    // `ENDIT` finishes via `ENDCMD` when `ENTFND` is negative. Otherwise `FIXIT..EXLP2`
    // saves the 8 scan registers pushed on the 6502 stack, copies the 16-byte entry name
    // via `TRFNME`, sets `F1CNT = F2CNT = 1`, and looks up the destination via `LOOKUP`.
    dos_unit_t* const unit = ctx->unit;
    if ((unit->ent_fnd & 0x80u) != 0u) {
        unit->bulk.kind = DOS_BULK_NONE;
        dos_endcmd(ctx);
        return;
    }

    const uint8_t saved_scan[8] = {
        unit->drvflg, unit->delind, unit->found, unit->index, unit->filcnt, unit->lstbuf, unit->filtbl[1], unit->dirsec,
    };
    trfnme(unit);
    unit->f1cnt = 1u;
    unit->f2cnt = 1u;
    if (dos_lookup_sliced(ctx, DOS_SCAN_CPYDTD_LOOKUP)) {
        memcpy(unit->bulk.u.scan.saved_cpydtd, saved_scan, sizeof(saved_scan));
        return;
    }
    dos_cpydtd_after_lookup(ctx, saved_scan);
}

/** Complete `CPYDTD` entry setup after target `LOOKUP` finishes (`copyall:EXLP2 -> CY`). */
void dos_cpydtd_after_lookup(dos_ctx_t* const ctx, const uint8_t saved_scan[8]) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copyall#L62
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall#L62
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L46
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L44
    //
    // Restores `F1CNT = 1, F2CNT = 2` (`EXLP2`), verifies destination absence via `CHKIO`,
    // opens `IWSA` via `OPNIWR`, and runs `ADDFIL` (`CY`) into `CY10`.
    dos_unit_t* const unit = ctx->unit;
    unit->f1cnt = 1u;
    unit->f2cnt = 2u;
    dos_chkio(ctx);
    unit->drvnum = unit->model == DOS_MODEL_4040 ? (unit->fildat[0] & 1u) : (unit->fildrv[0] & 1u);
    dos_opniwr(ctx);
    if (dos_addfil_start(ctx, DOS_ADDFIL_CPYDTD, saved_scan)) {
        return;
    }
    dos_copy_after_addfil(ctx, true, saved_scan);
}

/** Copy 16-byte filename from `DIRBUF[3..18]` into `CMDBUF[3..18]` (`TRFNME`). */
static void trfnme(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copyall#L76
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall#L76
    //
    // `TRFNME` sets `FILTBL[0] = 3` and copies `DIRBUF[3..18]` into `CMDBUF[3..18]`
    // (including `$A0` padding, which causes `FNDLMT` to cap `STRSIZ = 16` unless `,`/`=` appears).
    unit->filtbl[0] = 3u;
    const uint8_t* const dirent = &unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
    memcpy(&unit->bufs[DOS_CMD_BUF][3], &dirent[3], 16u);
}

/** Reset per-pass state for `CPYDTD` (`copyall:PUPS1`). */
void dos_pups1(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copyall#L87
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall#L87
    //
    // `PUPS1` (with the `4040-revision2` `copyall:88` `STA REC / STA DRVCNT` overlay)
    // clears `REC`, `DRVCNT`, and `FILTRK[0..1]`, selects source `DRVNUM`, sets `DELSEC != 0`,
    // and aliases `FILTBL[0] = FILTBL[1]`.
    unit->rec = 0u;
    unit->drvcnt = 0u;
    unit->filtrk[0] = 0u;
    unit->filtrk[1] = 0u;
    const uint8_t src_drv = unit->model == DOS_MODEL_4040 ? (unit->fildat[1] & 1u) : (unit->fildrv[1] & 1u);
    unit->drvnum = src_drv;
    unit->delsec = (uint8_t)(src_drv | 1u);
    unit->filtbl[0] = unit->filtbl[1];
}
