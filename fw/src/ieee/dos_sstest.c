// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: sstest. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/sstest#L15

/** Test residence and range of `(GRPNUM, SSNUM, SSIND)` in `SS[lindx]` (`sstest:SSTEST`). */
rel_sstest_t dos_sstest(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/sstest#L13
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/sstest#L15
    //
    // On 8250, `SSTEST` first loads `GRPNUM` via `RDSS1` (`ER3` if absent). It then
    // checks whether `SSSET == SSNUM` and tests either the data pointer at `SSIND`
    // (`ER0`/`ER2`) or the peer side-sector pointer at `4 + 2*SSNUM` (`ER1`/`ER3`).
    dos_unit_t* const unit = ctx->unit;
    if (dos_bigrel(unit) && dos_rdss1(ctx, unit->grpnum) != 0u) {
        return REL_SSTEST_ER3;
    }

    const uint8_t cur_ss = dos_ssset(unit);
    const uint8_t* const ss_page = unit->bufs[unit->dirbuf_buf];
    if (cur_ss == unit->ssnum) {
        return ss_page[unit->ssind] != 0u ? REL_SSTEST_ER0 : REL_SSTEST_ER2;
    }
    if (unit->ssnum >= DOS_REL_SIDE_COUNT) {
        return REL_SSTEST_ER3;
    }
    unit->dirbuf_off = DOS_REL_SIDE_TABLE_OFFSET;
    const uint8_t y = (uint8_t)(unit->ssnum << 1u);
    return ss_page[(uint8_t)(DOS_REL_SIDE_TABLE_OFFSET + y)] != 0u ? REL_SSTEST_ER1 : REL_SSTEST_ER3;
}
