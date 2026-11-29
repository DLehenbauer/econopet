// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: ramvar. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ramvar#L213

/** Return mutable pointer to the 27-byte `NAMBUF` workspace (`$41B4` on 4040, `$43B8` on DOS 2.7). */
uint8_t* dos_nambuf(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ramvar#L196
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ramvar#L213
    //
    // `NAMBUF` resides inside `BAM0` at `$41B4` on 4040 (unused tail of drive 0 BAM RAM)
    // and at `$43B8` inside page `$4300` (`bufs[14]`) on DOS 2.7.
    if (unit->model == DOS_MODEL_4040) {
        return &unit->bufs[DOS_BAM0_BUF][DOS_NAMBUF_4040_OFFSET];
    }
    return &unit->bufs[DOS_CMD_BUF][DOS_NAMBUF_8250_OFFSET];
}
