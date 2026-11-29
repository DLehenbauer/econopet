// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: dskint. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/dskint#L35

/** Cold-initialize `unit` for `model` and `unit_index` (`0..3`) without altering host media bindings. */
void dos_init(dos_unit_t* const unit, const dos_model_t model, const unsigned int unit_index) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/dskint#L40
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/dskint#L35
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin#L2
    //
    // `DSKINT` clears zero-page (`PU10..PU20`) and shared SRAM (`RAMTST`) to zero
    // before entering `DIAGOK` (4040) or `BEGIN` (DOS 2.7).
    vet(unit != NULL, "null dos_unit_t");
    memset(unit, 0, sizeof(*unit));
    unit->model = model;
    // `CTEST2` completes with a healthy controller flag. RAMTST leaves the unused prefix bytes zero.
    if (model == DOS_MODEL_8250) {
        unit->controller_prefix[0] = DOS_CONTROLLER_READY;
    }
    unit->unit_index = (uint8_t)(unit_index & 0x07u);
    dos_init_tables(unit, unit_index);
}
