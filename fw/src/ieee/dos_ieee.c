// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: ieee. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee#L6

/** Apply DOS 2.7 `ATNIRQ` `CMDNUM = $FF` reset at an ATN boundary (`ATNIRQ`). */
void dos_atn_begin(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee#L6
    //
    // DOS 2.7 `ATNIRQ` writes `$FF` to `CMDNUM` on every ATN edge so `VALIDATE` error
    // recovery (`CMDNUM == VAL`) cannot trigger outside an active `VALIDATE`.
    if (unit->model != DOS_MODEL_4040) {
        *dos_cmdnum_ptr(unit) = DOS_UNUSED;
    }
}
