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

/** Allocate and link a new side sector (`NEWSS`), returning true while budgeted peer updates remain. */
bool dos_newss(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/newss#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/newss#L9
    //
    // Allocates the next side sector via `NXTTS`, borrows and `SCRUB`s the inactive
    // data buffer, formats either the next peer side sector in the group (`NEWSS1`)
    // or a new 8250 group-0 side sector (`NEWSS4` + `WRTSSS`/`RDSS1D`), and back-patches
    // peer side sectors in the group (`NS50..NS40`) before restoring the active buffer.
    dos_unit_t* const unit = ctx->unit;
    dos_rel_bulk_t* const grow = &unit->bulk.rel;
    if (grow->ss_phase == DOS_NEWSS_BEGIN) {
        // Keep allocation, buffer scrubbing, and the first side-sector write in a fresh slice.
        if (ctx->sector_io_count != 0u) {
            return true;
        }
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
        grow->ss_pos = r3_pos;
        grow->ss_next = r4;
        grow->ss_trk = r1_trk;
        grow->ss_sec = r2_sec;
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

        grow->ss_phase = dos_bigrel(unit) && unit->r0 == 255u ? DOS_NEWSS_WRITE_OLD : DOS_NEWSS_PATCH;
    }

    // Preserve each `NS50` write before its `NS40` read, including across a yield.
    while (ctx->sector_io_count < DOS_SLICE_SECTORS) {
        switch ((dos_newss_phase_t)grow->ss_phase) {
        case DOS_NEWSS_PATCH: {
            grow->ss_next = (uint8_t)(grow->ss_next - 2u);
            const uint8_t patch_buf = dos_getact(unit);
            unit->bufs[patch_buf][grow->ss_pos] = grow->ss_trk;
            unit->bufs[patch_buf][(uint8_t)(grow->ss_pos + 1u)] = grow->ss_sec;
            dos_wrtout(ctx);
            (void)dos_watjob(ctx, patch_buf);
            if (grow->ss_next < 3u) {
                dos_dblbuf(ctx);
                grow->ss_phase = DOS_NEWSS_BEGIN;
                return false;
            }
            grow->ss_phase = DOS_NEWSS_READ_PEER;
            break;
        }
        case DOS_NEWSS_READ_PEER:
            dos_ibrd(ctx, dos_getact(unit), grow->ss_next);
            dos_setpnt(unit, 0u);
            grow->ss_phase = DOS_NEWSS_PATCH;
            break;
        case DOS_NEWSS_WRITE_OLD:
            // Publish old SS5's forward link before adding the new group to the super side sector.
            dos_wrtout(ctx);
            (void)dos_watjob(ctx, dos_getact(unit));
            dos_dblbuf(ctx);
            grow->ss_phase = DOS_NEWSS_READ_SUPER;
            break;
        case DOS_NEWSS_READ_SUPER:
            dos_sss_io(ctx, DOS_JOB_READ);
            ++unit->r5;
            dos_setssp(unit, (uint8_t)((uint8_t)(unit->r5 << 1u) + DOS_REL_GROUP_TABLE_OFFSET));
            dos_putss(unit, grow->ss_trk);
            dos_putss(unit, grow->ss_sec);
            grow->ss_phase = DOS_NEWSS_WRITE_SUPER;
            break;
        case DOS_NEWSS_WRITE_SUPER:
            dos_sss_io(ctx, DOS_JOB_WRITE);
            grow->ss_phase = DOS_NEWSS_READ_FIRST;
            break;
        case DOS_NEWSS_READ_FIRST:
            (void)dos_rdss1d(ctx, unit->r5);
            grow->ss_phase = DOS_NEWSS_BEGIN;
            return false;
        default:
            vet(false, "unexpected NEWSS continuation phase %u", grow->ss_phase);
        }
    }
    return true;
}
