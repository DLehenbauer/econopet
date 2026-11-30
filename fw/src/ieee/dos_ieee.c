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

/** Decode one IEEE-488 ATN command byte (`ATNIRQ:DCDE20..DCDE80`), returning false on `CLOSE` error unwind. */
bool dos_ieee_atn_byte(dos_unit_t* const unit, dos_media_bank_t* const media, const uint8_t atn_cmd) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L32-L95
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ieee#L33-L96
    //
    // Unified translation of `ATNIRQ` command decoding (`UNLSN = $3F`, `UNTLK = $5F`,
    // primary `LISTEN` `$20..$3E` at `DCDE30..DCDE40`, primary `TALK` `$40..$5E` at
    // `DCDE50..DCDE60`, and secondary/`OPEN`/`CLOSE` `$60..$7F`/`$E0..$FF` at `DCDE70..DCDE80`).
    ++unit->epoch;
    if (dos_busy(unit)) {
        return false;
    }
    dos_idle_step(unit, media, false);
    dos_atn_begin(unit);

    // `DCDE20`: `UNLISTEN` (`$3F`) clears `LSNACT` and `ADRSED` while preserving `TLKACT`.
    if (atn_cmd == 0x3fu) {
        unit->lsnact = 0u;
        unit->adrsed = 0u;
        unit->collecting = false;
        return true;
    }

    // `DCDE60`: `UNTALK` (`$5F`) clears `TLKACT` and `ADRSED` while preserving `LSNACT`.
    if (atn_cmd == 0x5fu) {
        unit->tlkact = 0u;
        unit->adrsed = 0u;
        return true;
    }

    // Primary `LISTEN` (`$20..$3E`): own `LSNADR` enters `DCDE40`, foreign enters `DCDE30`.
    if ((atn_cmd & 0xe0u) == 0x20u) {
        if (atn_cmd == unit->lsnadr) {
            unit->lsnact = unit->lsnadr;
            unit->tlkact = 0u;
            unit->adrsed = 0x20u;
            unit->orgsa = 0x60u;
            unit->sa = 0u;
            unit->collecting = false;
        } else {
            unit->adrsed = 0u;
        }
        return true;
    }

    // Primary `TALK` (`$40..$5E`): own `TLKADR` enters `DCDE50`, foreign enters `DCDE60`.
    if ((atn_cmd & 0xe0u) == 0x40u) {
        if (atn_cmd == unit->tlkadr) {
            unit->tlkact = unit->tlkadr;
            unit->lsnact = 0u;
            unit->adrsed = 0x20u;
            unit->orgsa = 0x60u;
            unit->sa = 0u;
            unit->collecting = false;
        } else {
            unit->tlkact = 0u;
            unit->adrsed = 0u;
        }
        return true;
    }

    // `DCDE70..DCDE80`: secondary address (`$60..$7F`), `CLOSE` (`$E0..$EF`), or `OPEN` (`$F0..$FF`).
    if ((atn_cmd & 0x60u) == 0x60u && (unit->adrsed & 0x20u) != 0u) {
        if (unit->cmdwat) {
            unit->cmdwat = false;
            unit->buftab[DOS_CMD_BUF] = 0u;
        }
        unit->collecting = false;
        unit->orgsa = atn_cmd;
        unit->sa = atn_cmd & 0x0fu;

        if ((atn_cmd & 0xf0u) == 0xe0u) {
            // `DCDE70` executes `JSR CLOSE` while `LSNACT == LSNADR` prior to `UNLISTEN`.
            dos_ctx_t ctx = {.unit = unit, .media = media, .unit_index = unit->unit_index, .trap_armed = true};
            if (setjmp(ctx.cmderr_env) != 0) {
                unit->adrsed = 0u;
                dos_idle_housekeeping(unit, media, unit->unit_index);
                return false;
            }
            dos_rom_close(&ctx);
            return true;
        }

        if (unit->lsnact != 0u && ((atn_cmd & 0xf0u) == 0xf0u || unit->sa == DOS_CMDSA)) {
            unit->collecting = true;
        }
        return true;
    }

    return true;
}
