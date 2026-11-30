// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: vector. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/vector#L3

/** Warm-reset `unit` (`U9` / `UI`), preserving zero-page `DRVNUM` and SRAM pages. */
void dos_warm_reset(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/vector#L2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/vector#L3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/dskint#L174
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin#L2
    //
    // `U9` / `UI` jumps through `NMI` (`JMP (VNMI)`) to `DIAGOK` / `BEGIN`, skipping
    // `DSKINT`'s zero-page and RAM tests so `DRVNUM` and cached SRAM pages survive.
    const unsigned int unit_index = unit->tlkadr & 0x07u;
    dos_init_tables(unit, unit_index);
}

/** Cold-reset `unit` (`U:` / `UJ`), zeroing zero-page and SRAM state before `DIAGOK`/`BEGIN`. */
void dos_cold_reset(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/vector#L9
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/vector#L8
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/dskint#L174
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/dskint#L201
    //
    // `U:` / `UJ` vectors through the hardware RESET entry (`DSKINT`), clearing all
    // zero-page and buffer RAM while preserving the configured drive model and address.
    const dos_model_t model = unit->model;
    const unsigned int unit_index = unit->tlkadr & 0x07u;
    dos_init(unit, model, unit_index);
}
