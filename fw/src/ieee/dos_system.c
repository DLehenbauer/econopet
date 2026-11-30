// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: system. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/system#L17

// Declare local helpers used before their ROM-ordered definitions.
static uint8_t dos_rdss1c(dos_ctx_t* const ctx, const uint8_t grp);

/** Return true when `unit` uses 8250 super-side-sector addressing (`system:BIGREL`). */
bool dos_bigrel(const dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/system#L17
    //
    // `BIGREL` checks `DOS != 0` and `SWITCH == 0`, which holds exclusively on 8250.
    return unit->model == DOS_MODEL_8250;
}

/** Ensure the 8250 super side sector is resident in `SS[lindx]` (`RDSSS`). */
static void dos_rdsss(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/system#L28
    //
    // `RDSSS` skips I/O when `SSSGRP[LINDX] == 254` and calls `RDSSSA` otherwise.
    if (ctx->unit->sssgrp[ctx->unit->lindx] != DOS_REL_GROUP_SUPER) {
        dos_sss_io(ctx, DOS_JOB_READ);
    }
}

/** Read or write the 8250 super side sector in `SS[lindx]` (`system:RDSSSA` / `WRTSSS`). */
void dos_sss_io(dos_ctx_t* const ctx, const uint8_t job_op) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/system#L34
    //
    // `RDSSSA` and `WRTSSS` mark `SSSGRP[lindx] = 255` before running `DOJOB` on
    // `(SSSTRK, SSSSEC)` in `SS[lindx]`, then set `SSSGRP[lindx] = 254` on completion.
    dos_unit_t* const unit = ctx->unit;
    dos_setdrn(unit);
    const uint8_t lx = unit->lindx;
    unit->track = unit->ssstrk[lx];
    unit->sector = unit->ssssec[lx];
    unit->sssgrp[lx] = DOS_REL_GROUP_NONE;
    unit->jobnum = dos_ss_slot(unit);
    dos_seth(unit, unit->jobnum);
    (void)dos_dojob(ctx, job_op);
    unit->sssgrp[unit->lindx] = DOS_REL_GROUP_SUPER;
}

/** Locate and read side sector 0 of the last populated 8250 group (`system:RDLG`). */
void dos_rdlg(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/system#L60
    //
    // `RDLG` probes group `$5A` (`90`) via `RDSS1` and steps downward via `RDSS1C`.
    // If a corrupt super side sector contains all zero entries across all 256 byte
    // values of `GRPNUM`, `RDLG1` loops forever on hardware and yields stalled here.
    dos_unit_t* const unit = ctx->unit;
    unit->grpnum = DOS_REL_END_GROUP_START;
    if (dos_rdss1(ctx, unit->grpnum) == 0u) {
        return;
    }
    for (unsigned int tries = 0u; tries < 256u; ++tries) {
        --unit->grpnum;
        if (dos_rdss1c(ctx, unit->grpnum) == 0u) {
            return;
        }
    }
    dos_stall(ctx);
}

/** Ensure group `grp` is resident in `SS[lindx]` on 8250, returning `0` if present (`RDSS1`). */
uint8_t dos_rdss1(dos_ctx_t* const ctx, const uint8_t grp) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/system#L75
    //
    // `RDSS1` returns `0` immediately when `SSSGRP[LINDX] == grp`, otherwise loads
    // the super side sector via `RDSSS` and reads group `grp` via `RDSS1D`.
    if (ctx->unit->sssgrp[ctx->unit->lindx] == grp) {
        return 0u;
    }
    dos_rdsss(ctx);
    return dos_rdss1d(ctx, grp);
}

/** Point `DIRBUF` at the super-side-sector group table (`offset 3`) and load `grp` (`RDSS1D`). */
uint8_t dos_rdss1d(dos_ctx_t* const ctx, const uint8_t grp) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/system#L83
    //
    // `RDSS1D` runs `SETDRN`, points `SSDIR` at byte `3`, and falls into `RDSS1C`.
    dos_setdrn(ctx->unit);
    dos_ssdir(ctx->unit, DOS_REL_GROUP_TABLE_OFFSET);
    return dos_rdss1c(ctx, grp);
}

/** Read an 8250 group-table byte through SRAM mirrors, including the controller prefix before buffer 0. */
static uint8_t read_group_byte(const dos_unit_t* const unit, const uint16_t offset) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/system#L88
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L240
    //
    // `(DIRBUF),Y` adds the index to the full BUFIND address before SRAM ignores A11:A10.
    // Hardware mapping corroboration:
    // https://github.com/mamedev/mame/blob/da83f4c8f88d992f7194391d6d5e99f87ce0a363/src/devices/bus/ieee488/c8050.cpp#L318-L324
    const uint16_t address = ((uint16_t)dos_bufind[unit->dirbuf_buf] << 8u) + offset;
    const uint16_t physical = address & (uint16_t)~DOS_SRAM_MIRROR_MASK;
    const uint8_t page = (uint8_t)(((physical >> 12u) - 1u) * 4u + ((physical >> 8u) & 3u));
    vet(page <= DOS_PAGE_COUNT, "group lookup outside shared SRAM");
    if (page == 0u) {
        const uint8_t byte = (uint8_t)physical;
        vet(byte < DOS_CONTROLLER_PREFIX_SIZE, "group lookup outside controller prefix");
        return unit->controller_prefix[byte];
    }
    return unit->bufs[page - 1u][(uint8_t)physical];
}

/** Read side sector 0 of `grp` from the resident super side sector at `DIRBUF` (`RDSS1C`). */
static uint8_t dos_rdss1c(dos_ctx_t* const ctx, const uint8_t grp) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/system#L88
    //
    // `RDSS1C` indexes `(DIRBUF),Y` with `Y = (grp << 1)` (preserving 6502 page-crossing
    // through the hardware SRAM mirrors when the effective address crosses a page), returning `$FF` if track is `0`
    // or reading side sector 0 into `SS[LINDX]` and latching `SSSGRP = grp`.
    dos_unit_t* const unit = ctx->unit;
    const uint16_t off0 = (uint16_t)unit->dirbuf_off + (uint16_t)((uint8_t)(grp << 1u));
    const uint8_t trk = read_group_byte(unit, off0);
    if (trk == 0u) {
        return 0xffu;
    }

    const uint16_t off1 = off0 + 1u;
    unit->track = trk;
    unit->sector = read_group_byte(unit, off1);
    const uint8_t lx = unit->lindx;
    unit->sssgrp[lx] = DOS_REL_GROUP_NONE;
    unit->jobnum = dos_ss_slot(unit);
    dos_seth(unit, unit->jobnum);
    (void)dos_dojob(ctx, DOS_JOB_READ);
    unit->sssgrp[unit->lindx] = grp;
    return 0u;
}
