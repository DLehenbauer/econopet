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
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/dskint#L175-L198
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/defst#L105-L108
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin#L2
    //
    // `DSKINT` clears zero-page (`PU10..PU20`) and shared SRAM (`RAMTST`) to zero
    // before entering `DIAGOK` (4040) or `BEGIN` (DOS 2.7). On MPI 8050/8250,
    // `CTEST1` executes `CNTLRI` (`901887-01` `$C370`), leaving `(TICK, DELAY, CUTMT)`
    // = `($03, $0E, $2D)` at `$1000..$1002`.
    vet(unit != NULL, "null dos_unit_t");
    memset(unit, 0, sizeof(*unit));
    unit->model = model;
    if (model != DOS_MODEL_4040) {
        unit->controller_prefix[0] = DOS_CONTROLLER_TICK;
        unit->controller_prefix[1] = DOS_CONTROLLER_DELAY;
        unit->controller_prefix[2] = DOS_CONTROLLER_CUTMT;
    }
    unit->unit_index = (uint8_t)(unit_index & 0x07u);
    unit->wpsw_gen[0] = UINT64_MAX;
    unit->wpsw_gen[1] = UINT64_MAX;
    dos_init_tables(unit, unit_index);
}
