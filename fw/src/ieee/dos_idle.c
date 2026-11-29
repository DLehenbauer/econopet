// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: idle. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/idle#L13

/** Run `IDLE2..FILO4` (4040) / `IDL1..IDL9` (DOS 2.7) open-channel scan and `WPSW` cleanup (`IDLE`). */
void dos_idle_housekeeping(dos_unit_t* const unit, const dos_media_bank_t* const media, const unsigned int unit_index) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/idle#L11
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/idle#L13
    //
    // `FILO1..FILO4` / `IDL2..IDL9` counts open `LINTAB[14..0]` channels per drive into
    // `TEMP` and `TEMP+1` (`t1`), and on DOS 2.7 runs `CLDCHN` on any drive that has both
    // an open channel and a latched write-protect / disk-change transition (`WPSW != 0`).
    uint8_t open_on_drv[2] = {0u, 0u};
    for (int sa = 14; sa >= 0; --sa) {
        const uint8_t entry = unit->lintab[sa];
        if (entry == DOS_UNUSED) {
            continue;
        }
        unit->lindx = entry & 0x3fu;
        const uint8_t act = dos_getact(unit);
        if (act < DOS_PAGE_COUNT) {
            ++open_on_drv[unit->lstjob[act] & 1u];
        }
    }
    unit->t1 = open_on_drv[1];
    if (unit->model == DOS_MODEL_4040) {
        return;
    }
    const uint8_t saved_drv = unit->drvnum;
    for (uint8_t drv = 0u; drv < 2u; ++drv) {
        if (media != NULL) {
            dos_media_ref_t ref;
            const dos_media_result_t res = dos_media_reference(media, unit_index, drv, &ref);
            if ((res == DOS_MEDIA_OK && unit->slot_ref[drv].identity != ref.identity) ||
                (res == DOS_MEDIA_ABSENT && unit->slot_ref[drv].identity != 0u)) {
                unit->slot_ref[drv] = (dos_media_ref_t){0};
                unit->wpsw[drv] = 1u;
            }
        }
        if (open_on_drv[drv] != 0u && unit->wpsw[drv] != 0u) {
            unit->drvnum = drv;
            dos_cldchn(unit);
        }
    }
    unit->drvnum = saved_drv;
}
