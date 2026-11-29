// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: ssutil. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L11

/** Copy `count` bytes from `src_buf[0..]` to `dst_buf[0..]`, updating `T1` (`ssutil:B0TOB0`). */
void dos_b0tob0(dos_unit_t* const unit, const uint8_t count, const uint8_t src_buf, const uint8_t dst_buf) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssutil#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L11
    //
    // `B0TOB0` loads `BUFIND,Y` into `TEMP+1` (`T1`) and copies `count` bytes downward.
    unit->t1 = dos_bufind[src_buf];
    memcpy(unit->bufs[dst_buf], unit->bufs[src_buf], count);
}

/** Zero all 256 bytes of `buf`, updating `T1` (`ssutil:CLRBUF`). */
void dos_clrbuf(dos_unit_t* const unit, const uint8_t buf) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssutil#L35
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L36
    //
    // `CLRBUF` stores `BUFIND,Y` in `TEMP+1` (`T1`) and clears all 256 bytes of the page.
    unit->t1 = dos_bufind[buf];
    memset(unit->bufs[buf], 0, DISKIMAGE_SECTOR_SIZE);
}

/** Point `DIRBUF` at `SS[lindx]` byte `0` and return its side-sector number at byte `2` (`SSSET`). */
uint8_t dos_ssset(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssutil#L54
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L54
    //
    // `SSSET` calls `SSDIR(0)` and returns `(DIRBUF),2` (resident side-sector number `0..5`).
    dos_ssdir(unit, 0u);
    return unit->bufs[unit->dirbuf_buf][DOS_REL_SIDE_NUMBER_OFFSET];
}

/** Return the buffer slot (`0..14`) assigned to `SS[lindx]`. */
uint8_t dos_ss_slot(const dos_unit_t* const unit) {
    // Bounds-checked read of `SS[LINDX]` for `SSDIR`, `SETSSP`, `GSSPNT`, and `PUTSS`.
    const uint8_t raw = unit->ss[unit->lindx] & 0x0fu;
    return raw < DOS_PAGE_COUNT ? raw : 0u;
}

/** Point `DIRBUF` at offset `low` in `SS[lindx]` (`SSDIR`). */
void dos_ssdir(dos_unit_t* const unit, const uint8_t low) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssutil#L67
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L67
    //
    // `SSDIR` sets `DIRBUF` to `(BUFIND[SS[LINDX]], low)`.
    const uint8_t ss = dos_ss_slot(unit);
    unit->dirbuf_buf = ss;
    unit->dirbuf_off = low;
}

/** Set both `DIRBUF` and `BUFTAB[SS[lindx]]` to offset `low` (`SETSSP`). */
void dos_setssp(dos_unit_t* const unit, const uint8_t low) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssutil#L82
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L82
    //
    // `SETSSP` updates `DIRBUF` via `SSDIR` and writes the same page/offset into `BUFTAB[SS[LINDX]]`.
    const uint8_t ss = dos_ss_slot(unit);
    unit->dirbuf_buf = ss;
    unit->dirbuf_off = low;
    unit->bufpage[ss] = ss;
    unit->buftab[ss] = low;
}

/** Position `SS[lindx]` to `(GRPNUM, SSNUM, SSIND)` or `SSEND`, returning true (`V = 1`) when out of range
 * (`ssutil:SSPOS`). */
bool dos_sspos(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssutil#L102
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L102
    //
    // `SSPOS` accepts `ER0` immediately, loads the target side sector on `ER1` and
    // re-runs `SSTEST`, or falls back to `SSEND` (`V = 1`) when out of range.
    dos_unit_t* const unit = ctx->unit;
    rel_sstest_t st = dos_sstest(ctx);
    if (st == REL_SSTEST_ER0) {
        dos_setssp(unit, unit->ssind);
        return false;
    }
    if (st == REL_SSTEST_ER1) {
        dos_ibrd(ctx, dos_ss_slot(unit), (uint8_t)(unit->ssnum << 1u));
        st = dos_sstest(ctx);
        if (st == REL_SSTEST_ER0 || st == REL_SSTEST_ER1) {
            dos_setssp(unit, unit->ssind);
            return false;
        }
    }
    dos_ssend(ctx);
    return true;
}

/** Read the block pointed to by `(DIRBUF),Y` into `buf` (`ssutil:IBRD`). */
void dos_ibrd(dos_ctx_t* const ctx, const uint8_t buf, const uint8_t y_off) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssutil#L131
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L130
    //
    // `IBRD` extracts `DRVNUM` from `FILTYP[lindx] & 1`, loads `(TRACK, SECTOR)` from
    // `(DIRBUF),Y`, initializes `HDRS[buf]`, and executes `READ` synchronously via `DOIT2`.
    dos_unit_t* const unit = ctx->unit;
    unit->jobnum = buf;
    unit->drvnum = unit->filtyp[unit->lindx] & 1u;
    const uint8_t base = (uint8_t)(unit->dirbuf_off + y_off);
    unit->track = unit->bufs[unit->dirbuf_buf][base];
    unit->sector = unit->bufs[unit->dirbuf_buf][(uint8_t)(base + 1u)];
    dos_seth(unit, buf);
    (void)dos_doit(ctx, (uint8_t)(DOS_JOB_READ | unit->drvnum), buf);
}

/** Sync `DIRBUF` with `BUFTAB[SS[lindx]]` and return its low-byte pointer (`GSSPNT`). */
uint8_t dos_gsspn(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssutil#L165
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L154
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L219
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L216
    //
    // `GSSPNT` loads `SS[LINDX]` and jumps into `GP1` (`GETPNT`), copying `BUFTAB` into `DIRBUF`.
    const uint8_t ss = dos_ss_slot(unit);
    unit->dirbuf_buf = unit->bufpage[ss];
    unit->dirbuf_off = unit->buftab[ss];
    return unit->buftab[ss];
}

/** Compute small-REL block count (`ssutil:SSCALC`), updating `unit->t1`. */
uint16_t dos_sscalc(dos_unit_t* const unit, uint8_t x_sides, const uint8_t t3, const uint8_t t4) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ssutil#L172
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L164
    //
    // `SSCALC` multiplies `x_sides` complete side sectors by 120 data pointers
    // using a decrement-and-sign loop, then adds `t3 >> 1` and `t4` while
    // retaining the low byte in `T1` (`TEMP+1`).
    uint16_t total = 0u;
    for (;;) {
        x_sides = (uint8_t)(x_sides - 1u);
        if ((x_sides & 0x80u) != 0u) {
            break;
        }
        total = (uint16_t)(total + DOS_REL_POINTER_COUNT);
    }
    total = (uint16_t)(total + (t3 >> 1u));
    total = (uint16_t)(total + t4);
    unit->t1 = (uint8_t)total;
    return total;
}

/** Compute 24-bit 8250 big-REL block count (`DOS_8250/ssutil:SSSCAL`). */
uint32_t dos_ssscal(uint8_t r3_groups, uint8_t t4_sides, const uint8_t t3_indices) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ssutil#L182
    //
    // `SSSCAL` accumulates `726` (`6 * 121`) blocks per full group in `R3`, `121`
    // (`NSSP + 1`) blocks per full side sector in `T4`, and `T3 >> 1` data blocks into
    // 24-bit `RESULT` (`ZERRES` + `ADDLIT`), leaving `T1` untouched.
    uint32_t res = 0u;
    for (;;) {
        r3_groups = (uint8_t)(r3_groups - 1u);
        if ((r3_groups & 0x80u) != 0u) {
            break;
        }
        res = (res + 726u) & 0xffffffu;
    }
    for (;;) {
        t4_sides = (uint8_t)(t4_sides - 1u);
        if ((t4_sides & 0x80u) != 0u) {
            break;
        }
        res = (res + (DOS_REL_POINTER_COUNT + 1u)) & 0xffffffu;
    }
    return (res + (t3_indices >> 1u)) & 0xffffffu;
}
