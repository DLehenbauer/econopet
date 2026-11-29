// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: nulbuf. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/nulbuf#L15

/** Zero payload bytes `2..255` and initialize `$FF` empty-record markers (`nulbuf:NULBUF`). */
void dos_nulbuf(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/nulbuf#L15
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/nulbuf#L15
    //
    // `RS == 0` causes `ADDNR` to return `C = 0` indefinitely after byte `2` and yields
    // stalled cooperatively via `dos_stall` rather than hanging the MCU.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t lx = unit->lindx;
    if (unit->rs[lx] == 0u) {
        dos_stall(ctx);
    }

    dos_set00(unit);
    uint8_t* const page = unit->bufs[unit->dirbuf_buf];
    memset(page + DISKIMAGE_SECTOR_LINK_SIZE, 0, DISKIMAGE_SECTOR_PAYLOAD_SIZE);

    bool carry = false;
    bool z_flag = false;
    uint8_t a = dos_addnr(unit, &carry, &z_flag);
    do {
        unit->nr[lx] = a;
        page[a] = 0xffu;
        a = dos_addnr(unit, &carry, &z_flag);
    } while (!carry);

    if (z_flag) {
        unit->nr[lx] = 0u;
    }
}

/** Add `RS[lindx]` to `NR[lindx]`, skipping 2 link bytes on buffer wrap (`nulbuf:ADDNR`). */
uint8_t dos_addnr(const dos_unit_t* const unit, bool* const carry_out, bool* const z_out) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/nulbuf#L42
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/nulbuf#L42
    //
    // `ADDNR` returns `A = 2, C = 1, Z = 0` when `NR == 0`, `A = 2, C = 1, Z = 1`
    // (`BIT ER00`) on an exact 256 wrap, and `A = (uint8_t)(sum + 2), C = 1` when
    // `sum > 256` (`Z = 1` if `sum == 510`).
    const uint8_t lx = unit->lindx;
    const uint8_t nr = unit->nr[lx];
    if (nr == 0u) {
        *carry_out = true;
        *z_out = false;
        return DISKIMAGE_SECTOR_LINK_SIZE;
    }
    const unsigned int sum = (unsigned int)nr + (unsigned int)unit->rs[lx];
    if (sum < DISKIMAGE_SECTOR_SIZE) {
        *carry_out = false;
        *z_out = sum == 0u;
        return (uint8_t)sum;
    }
    *carry_out = true;
    if ((uint8_t)sum == 0u) {
        *z_out = true;
        return DISKIMAGE_SECTOR_LINK_SIZE;
    }
    const uint8_t wrapped = (uint8_t)(sum + DISKIMAGE_SECTOR_LINK_SIZE);
    *z_out = wrapped == 0u;
    return wrapped;
}
