// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: newss. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/newss#L9

/** Allocate and link a new side sector (and update prior SS / 8250 SSS tables) (`newss:NEWSS`). */
void dos_newss(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/newss#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/newss#L9
    //
    // Allocates the next side sector via `NXTTS`, borrows and `SCRUB`s the inactive
    // data buffer, formats either the next peer side sector in the group (`NEWSS1`)
    // or a new 8250 group-0 side sector (`NEWSS4` + `WRTSSS`/`RDSS1D`), and back-patches
    // peer side sectors in the group (`NS50..NS40`) before restoring the active buffer.
    dos_unit_t* const unit = ctx->unit;
    dos_nxtts(ctx);
    dos_dblbuf(ctx);
    dos_scrub(ctx);
    const uint8_t act = dos_getact(unit);
    dos_clrbuf(unit, act);
    const uint8_t old_ss = dos_ss_slot(unit);

    uint8_t y = 0u;
    uint8_t r3_pos = 0u;
    uint8_t r4 = 0u;
    if (dos_bigrel(unit) && unit->r0 >= DOS_REL_SIDE_COUNT - 1u) {
        // `NEWSS4`: start side sector 0 of the next 8250 group (`R0 = 255` increments to `0` at `AR55`).
        unit->r0 = 255u;
        dos_setpnt(unit, 0u);
        unit->bufs[act][2] = 0u;
        unit->bufs[act][3] = unit->rs[unit->lindx];
        y = DOS_REL_SIDE_TABLE_OFFSET;
    } else {
        // `NEWSS1`: copy 16-byte side-sector header and increment side-sector index.
        dos_b0tob0(unit, DOS_REL_POINTER_OFFSET, old_ss, act);
        dos_ssdir(unit, 0u);
        const uint8_t prev_num = unit->bufs[old_ss][2];
        dos_setpnt(unit, 0u);
        const uint8_t next_num = (uint8_t)(prev_num + 1u);
        unit->bufs[act][2] = next_num;
        const uint8_t carry = (next_num >> 7u) & 1u;
        r3_pos = (uint8_t)((uint8_t)(next_num << 1u) + DOS_REL_SIDE_TABLE_OFFSET + carry);
        y = r3_pos;
        r4 = (uint8_t)(r3_pos - 2u);
    }

    // `NEWSS2`: write self-entry `(TRACK, SECTOR)`, null link `(0, 17)`, and flush new SS.
    const uint8_t r1_trk = unit->track;
    const uint8_t r2_sec = unit->sector;
    unit->r1 = r1_trk;
    unit->bufs[act][y] = r1_trk;
    unit->bufs[act][(uint8_t)(y + 1u)] = r2_sec;
    unit->bufs[act][0] = 0u;
    unit->bufs[act][1] = DOS_REL_POINTER_OFFSET + 1u;
    dos_setpnt(unit, DOS_REL_POINTER_OFFSET);
    dos_wrtab(ctx);
    (void)dos_watjob(ctx, dos_getact(unit));

    // `NS20`: swap `SS[lindx]` and active buffer slot (`BUF0`/`BUF1` via `GAFLGS`/`LBUSED`).
    const uint8_t cur_act = dos_gaflgs(unit, NULL, NULL);
    unit->ss[unit->lindx] = cur_act;
    if (unit->lbused < DOS_MXCHNS) {
        unit->buf0[unit->lbused] = old_ss;
    } else {
        unit->buf1[unit->lbused - DOS_MXCHNS] = old_ss;
    }

    dos_setpnt(unit, 0u);
    unit->bufs[old_ss][0] = unit->track;
    unit->bufs[old_ss][1] = unit->sector;

    if (dos_bigrel(unit) && unit->r0 == 255u) {
        // Link old SS5 forward to new SS0, record new group in SSS, and read new SS0 back in.
        const uint8_t new_trk = unit->track;
        const uint8_t new_sec = unit->sector;
        dos_wrtout(ctx);
        (void)dos_watjob(ctx, dos_getact(unit));
        dos_dblbuf(ctx);
        dos_sss_io(ctx, DOS_JOB_READ);
        ++unit->r5;
        dos_setssp(unit, (uint8_t)((uint8_t)(unit->r5 << 1u) + DOS_REL_GROUP_TABLE_OFFSET));
        dos_putss(unit, new_trk);
        dos_putss(unit, new_sec);
        dos_sss_io(ctx, DOS_JOB_WRITE);
        (void)dos_rdss1d(ctx, unit->r5);
        return;
    }

    // `NS50..NS40`: back-patch new side-sector link into all preceding side sectors of this group.
    for (;;) {
        r4 = (uint8_t)(r4 - 2u);
        const uint8_t patch_buf = dos_getact(unit);
        unit->bufs[patch_buf][r3_pos] = r1_trk;
        unit->bufs[patch_buf][(uint8_t)(r3_pos + 1u)] = r2_sec;
        dos_wrtout(ctx);
        (void)dos_watjob(ctx, patch_buf);
        if (r4 < 3u) {
            break;
        }
        dos_ibrd(ctx, patch_buf, r4);
        dos_setpnt(unit, 0u);
    }
    dos_dblbuf(ctx);
}
