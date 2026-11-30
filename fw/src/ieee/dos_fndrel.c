// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: fndrel. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/fndrel#L25

/** Compute side-sector (`SSNUM`, `SSIND`, `GRPNUM`) and data-byte (`RELPTR`) coordinates (`fndrel:FNDREL`). */
void dos_fndrel(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/fndrel#L29
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/fndrel#L25
    //
    // `MULPLY` computes `(max(REC, 1) - 1) * RS + RECPTR`, `DIV254` splits block quotient
    // and `RELPTR = rem + 2`, `DIV120` splits side-sector quotient and `SSIND = 16 + 2*rem`
    // (preserving 4040's single-subtraction folding), and 8250 `DIV006` splits `GRPNUM`/`SSNUM`.
    const uint8_t lx = unit->lindx;
    const uint16_t rec = (uint16_t)unit->nbkl[lx] | ((uint16_t)unit->nbkh[lx] << 8u);
    const uint32_t adj_rec = rec == 0u ? 0u : (uint32_t)(rec - 1u);
    const uint32_t byte_pos = adj_rec * (uint32_t)unit->rs[lx] + (uint32_t)unit->recptr;
    const uint32_t block = byte_pos / DISKIMAGE_SECTOR_PAYLOAD_SIZE;
    unit->relptr = (uint8_t)(DISKIMAGE_SECTOR_LINK_SIZE + (byte_pos % DISKIMAGE_SECTOR_PAYLOAD_SIZE));

    uint32_t side = block / DOS_REL_POINTER_COUNT;
    uint32_t index = block % DOS_REL_POINTER_COUNT;
    if (unit->model == DOS_MODEL_4040) {
        side = 0u;
        index = block;
        do {
            const uint32_t folded = 2u * (index >> 8u) + ((index >> 7u) & 1u);
            side += folded;
            index = 8u * folded + (index & 0x7fu);
        } while (index > UINT8_MAX);
        if (index >= DOS_REL_POINTER_COUNT) {
            ++side;
            index -= DOS_REL_POINTER_COUNT;
        }
    }

    unit->ssind = (uint8_t)(DOS_REL_POINTER_OFFSET + 2u * (uint8_t)index);
    if (dos_bigrel(unit)) {
        unit->ssnum = (uint8_t)(side % DOS_REL_SIDE_COUNT);
        unit->grpnum = (uint8_t)(side / DOS_REL_SIDE_COUNT);
    } else {
        unit->ssnum = (uint8_t)side;
    }
}
