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

/** Synchronize slot `drv` mount/WP state (`++epoch` on change; latch `WPSW` on DOS 2.7), returning true on change. */
bool dos_sync_wpsw(dos_unit_t* const unit, const dos_media_bank_t* const media, const unsigned int unit_index,
                   const uint8_t drv) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/irq#L19-L27
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/idle#L56
    //
    // Models the 8050/8250 controller `LWPT -> WPSW` optical-switch edge detector across
    // mount, unmount, disk swap, and write-protect tab transitions, while bumping `epoch`
    // on all models (`4040`/`8050`/`8250`) so `tx_cache` never commits across a slot change.
    const uint8_t d = drv & 1u;
    if (media == NULL || unit_index >= DOS_MEDIA_UNIT_COUNT) {
        return false;
    }
    dos_media_ref_t ref;
    const dos_media_result_t res = dos_media_reference(media, unit_index, d, &ref);
    const bool read_only = res == DOS_MEDIA_OK && media->units[unit_index].slots[d].io.image.write == NULL;
    const uint64_t cur_state = res == DOS_MEDIA_OK ? (((uint64_t)ref.identity << 1u) | (read_only ? 1u : 0u)) : 0u;
    if (unit->wpsw_gen[d] == UINT64_MAX) {
        unit->wpsw_gen[d] = cur_state;
        return false;
    }
    if (unit->wpsw_gen[d] == cur_state) {
        return false;
    }
    const uint64_t prev_id = unit->wpsw_gen[d] >> 1u;
    const uint64_t cur_id = cur_state >> 1u;
    unit->wpsw_gen[d] = cur_state;
    ++unit->epoch;
    if (unit->model != DOS_MODEL_4040) {
        if (prev_id != cur_id) {
            unit->slot_ref[d] = (dos_media_ref_t){0};
        }
        unit->wpsw[d] = 1u;
    }
    return true;
}

/** Synchronize `WPSW` across both slots of `unit` and run idle `CLDCHN` when in the foreground idle loop. */
void dos_sync_wpsw_unit(dos_unit_t* const unit, const dos_media_bank_t* const media) {
    const bool c0 = dos_sync_wpsw(unit, media, unit->unit_index, 0u);
    const bool c1 = dos_sync_wpsw(unit, media, unit->unit_index, 1u);
    if ((c0 || c1) && unit->model != DOS_MODEL_4040 && !dos_busy(unit) && !unit->cmdwat) {
        dos_idle_housekeeping(unit, media, unit->unit_index);
    }
}

/** Synchronize host media `WPSW` latches and run DOS 2.7 `CLDCHN` on a new media transition. */
void dos_poll_wpsw(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // Polls host slot generation changes at ATN/talker boundaries without executing `CMDWAT`.
    if (dos_busy(unit)) {
        return;
    }
    dos_sync_wpsw_unit(unit, media);
}

/** Execute foreground `IDLE`/`VIDLE` step (`CMDWAT` -> `PARSXQ`, then `IDLE2`/`IDL1` housekeeping). */
void dos_idle_step(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/idle#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/idle#L5
    //
    // Single foreground `IDLE`/`VIDLE` step shared across post-`UNLISTEN` and post-`CLOSE`
    // boundaries: synchronizes slot `WPSW` latches, dispatches any completed `CMDWAT` frame
    // via `PARSXQ`, and unconditionally runs `IDLE2`/`IDL1` open-channel accounting and
    // DOS 2.7 `CLDCHN` whenever no bulk slice is pending.
    if (dos_busy(unit)) {
        return;
    }
    (void)dos_sync_wpsw(unit, media, unit->unit_index, 0u);
    (void)dos_sync_wpsw(unit, media, unit->unit_index, 1u);
    if (unit->cmdwat) {
        unit->cmdwat = false;
        dos_ctx_t ctx = {.unit = unit, .media = media, .unit_index = unit->unit_index, .trap_armed = true};
        if (setjmp(ctx.cmderr_env) == 0) {
            dos_parsxq(&ctx);
        }
    }
    if (!dos_busy(unit)) {
        dos_idle_housekeeping(unit, media, unit->unit_index);
    }
}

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
        dos_sync_wpsw(unit, media, unit_index, drv);
        if (open_on_drv[drv] != 0u && unit->wpsw[drv] != 0u) {
            unit->drvnum = drv;
            dos_cldchn(unit);
        }
    }
    unit->drvnum = saved_drv;
}
