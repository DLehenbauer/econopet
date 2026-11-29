// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: tstflg. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstflg#L16

/** Set `mask` bits in `FILTYP[lindx]` (`SETFLG`). */
void dos_setflg(dos_unit_t* const unit, const uint8_t mask) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstflg#L16
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstflg#L16
    //
    // `SETFLG` ORs `mask` into `FILTYP,X` (`X = LINDX`).
    unit->filtyp[unit->lindx] |= mask;
}

/** Clear `mask` bits in `FILTYP[lindx]` (`CLRFLG`). */
void dos_clrflg(dos_unit_t* const unit, const uint8_t mask) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstflg#L20
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstflg#L20
    //
    // `CLRFLG` clears `mask` (`EOR #$FF / AND FILTYP,X`) in `FILTYP,X` (`X = LINDX`).
    unit->filtyp[unit->lindx] &= (uint8_t)~mask;
}

/** Return `FILTYP[lindx] & mask` (`TSTFLG`). */
uint8_t dos_tstflg(const dos_unit_t* const unit, const uint8_t mask) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstflg#L27
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstflg#L27
    //
    // `TSTFLG` returns `FILTYP,X & mask`.
    return unit->filtyp[unit->lindx] & mask;
}

/** Return true when `LSTJOB` of `LINDX`'s active buffer is a `WRITE` job (`TSTWRT`). */
bool dos_tstwrt(const dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstflg#L41
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstflg#L41
    //
    // `TSTWRT` tests `(LSTJOB[GETACT] & $F0) == $90` (`WRITE`).
    const uint8_t act = dos_getact(unit);
    return act < DOS_PAGE_COUNT && (unit->lstjob[act] & 0xf0u) == DOS_JOB_WRITE;
}

/** Return true when directory entry `ent_fnd` matches an open channel (`TSTCHN`). */
bool dos_tstchn(dos_unit_t* const unit, uint8_t* const matched_lindx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tstflg#L58
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tstflg#L58
    //
    // `TSTCHN` scans `LINTAB[0..15]` (`MAXSA - 2 = 16`) for an open channel on the same
    // drive whose directory entry coordinates match `ENTFND` (comparing packed `DIRENT`
    // vs. `FILENT` on 4040, or full `(DSEC, DIND)` vs. `(ENTSEC, ENTIND)` on DOS 2.7).
    const uint8_t ef = unit->ent_fnd;
    if ((ef & 0x80u) != 0u || ef >= DOS_MXFILS) {
        return false;
    }
    const uint8_t target_drv = (unit->model == DOS_MODEL_4040 ? unit->fildat[ef] : unit->fildrv[ef]) & 1u;

    for (uint8_t sa = 0u; sa < DOS_MAXSA - 2u; ++sa) {
        unit->t2 = sa;
        if (unit->lintab[sa] == DOS_UNUSED) {
            continue;
        }
        const uint8_t lx = unit->lintab[sa] & 0x3fu;
        unit->t1 = unit->filtyp[lx] & 1u;
        if (unit->t1 != target_drv) {
            continue;
        }
        if (unit->model == DOS_MODEL_4040) {
            const uint8_t ch_dirent = (uint8_t)((unit->dind[lx] & 0xe0u) | (unit->dsec[lx] & 0x1fu));
            const uint8_t fl_dirent = (uint8_t)((unit->entind[ef] & 0xe0u) | (unit->entsec[ef] & 0x1fu));
            if (ch_dirent != fl_dirent) {
                continue;
            }
        } else if (unit->dsec[lx] != unit->entsec[ef] || unit->dind[lx] != unit->entind[ef]) {
            continue;
        }
        if (matched_lindx != NULL) {
            *matched_lindx = lx;
        }
        return true;
    }
    return false;
}
