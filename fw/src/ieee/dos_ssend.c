// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: ssend. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssend#L8

/** Position `SS[lindx]` to the last side sector and final data-block pointer (`ssend:SSEND`). */
void dos_ssend(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssend#L8
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssend#L8
    //
    // `SSEND` selects the last group on 8250 via `RDLG`, scans the 6-entry side-sector
    // table backward from byte `14` (`4 + 10`) for a nonzero track, reads that side
    // sector if not already resident, verifies byte `0 == 0` (`67` on `BREAK`), and
    // sets `SSIND = byte[1] - 1`.
    dos_unit_t* const unit = ctx->unit;
    if (dos_bigrel(unit)) {
        dos_rdlg(ctx);
    }

    unit->ssnum = dos_ssset(unit);
    unit->dirbuf_off = DOS_REL_SIDE_TABLE_OFFSET;
    int y = (int)(DOS_REL_POINTER_OFFSET - 6u);
    while (y >= 0 && unit->bufs[unit->dirbuf_buf][DOS_REL_SIDE_TABLE_OFFSET + (uint8_t)y] == 0u) {
        y -= 2;
    }
    if (y < 0) {
        dos_cmder2(ctx, DOS_ERR_SYSTS);
    }

    const uint8_t last_ss = (uint8_t)y >> 1u;
    if (last_ss != unit->ssnum) {
        unit->ssnum = last_ss;
        dos_ibrd(ctx, dos_ss_slot(unit), (uint8_t)y);
    }

    unit->dirbuf_off = 0u;
    const uint8_t* const ss_page = unit->bufs[unit->dirbuf_buf];
    if (ss_page[0] != 0u) {
        dos_cmder2(ctx, DOS_ERR_SYSTS);
    }
    unit->ssind = (uint8_t)(ss_page[1] - 1u);
    dos_setssp(unit, unit->ssind);
}
