// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: getact. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/getact#L10

/** Return active buffer slot (`0..15`) for `unit->lindx`, or `>= 0x80` if unassigned (`GETACT`). */
uint8_t dos_getact(const dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/getact#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/getact#L10
    //
    // `GETACT` inspects `BUF0,X` (using `BUF1,X` if bit 7 marks `BUF0` inactive) and
    // strips dirty bit 6 (`AND #$BF`), leaving bit 7 set (`$BF`) if neither slot is active.
    const uint8_t lx = unit->lindx;
    vet(lx < DOS_MXCHNS, "invalid LINDX %u in GETACT", lx);
    const uint8_t b0 = unit->buf0[lx];
    const uint8_t raw = (b0 & 0x80u) == 0u ? b0 : unit->buf1[lx];
    return raw & 0xbfu;
}

/** Return active buffer (`0..15`), update `lbused`, and report unassigned/dirty flags (`GAFLGS`). */
uint8_t dos_gaflgs(dos_unit_t* const unit, bool* const unassigned, bool* const dirty) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/getact#L28
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/getact#L28
    //
    // `GAFLGS` records `LBUSED = LINDX` (for `BUF0`) or `LINDX + MXCHNS` (for `BUF1`
    // contiguous after `BUF0` in RAM), saves the raw byte in `T1` (`BIT T1` -> `N` and `V`),
    // and returns `raw & $1F`.
    const uint8_t lx = unit->lindx;
    vet(lx < DOS_MXCHNS, "invalid LINDX %u in GAFLGS", lx);
    uint8_t raw = unit->buf0[lx];
    unit->lbused = lx;
    if ((raw & 0x80u) != 0u) {
        unit->lbused = (uint8_t)(lx + DOS_MXCHNS);
        raw = unit->buf1[lx];
    }
    unit->t1 = raw;
    if (unassigned != NULL) {
        *unassigned = (raw & 0x80u) != 0u;
    }
    if (dirty != NULL) {
        *dirty = (raw & 0x40u) != 0u;
    }
    return raw & 0x1fu;
}
