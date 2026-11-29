// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: lstdir. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lstdir#L5

// Declare local helpers used before their ROM-ordered definitions.
static uint8_t dir1(dos_ctx_t* const ctx);
static void movbuf(dos_ctx_t* const ctx, bool* const last_wrap);

/** Start BASIC `$` directory stream on `SA 0` (`STDIR`). */
void dos_stdir(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lstdir#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lstdir#L5
    //
    // `STDIR` allocates a 1-buffer read channel on `SA = 0`, writes the `$0401` BASIC load
    // address and disk-header BASIC line (`32` bytes), and fills the rest of the buffer via `DIR1`.
    dos_unit_t* const unit = ctx->unit;
    unit->sa = 0u;
    dos_getrch(ctx, 1u);
    dos_setpnt(unit, 0u);
    const uint8_t lx = unit->lindx;
    unit->lstchr[lx] = 0u;
    const uint8_t act = dos_getact(unit);
    unit->lstjob[act] = unit->drvnum;
    dos_putbyt(ctx, 1u, NULL);
    dos_putbyt(ctx, 4u, NULL);
    dos_putbyt(ctx, 1u, NULL);
    dos_putbyt(ctx, 1u, NULL);
    dos_putbyt(ctx, (uint8_t)unit->nbtemp, NULL);
    dos_putbyt(ctx, 0u, NULL);
    movbuf(ctx, NULL);
    unit->buftab[act] = (uint8_t)(unit->buftab[act] - 2u);
    dos_putbyt(ctx, 0u, NULL);
    (void)dir1(ctx);
}

/** Fill directory listing buffer with BASIC lines until a `PUTBYT` wraps to `0` or listing finishes (`DIR1`). */
static uint8_t dir1(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lstdir#L39
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lstdir#L39
    //
    // `DIR1..DIR10` packs BASIC `$0101`-linked lines (`32` bytes per entry) into the single
    // `SA 0` buffer until either the trailing `$00` line terminator wraps `BUFTAB` to `0`
    // (`256` bytes full) or `GETNAM` emits the final `BLOCKS FREE.` line (`DIR3`, setting `LSTCHR`).
    dos_unit_t* const unit = ctx->unit;
    for (;;) {
        dos_putbyt(ctx, 1u, NULL);
        dos_putbyt(ctx, 1u, NULL);
        if (!dos_getnam(ctx)) {
            // `DIR3`: final `BLOCKS FREE.` row followed by `0, 0, 0` BASIC end-of-program terminator.
            dos_putbyt(ctx, (uint8_t)unit->nbtemp, NULL);
            dos_putbyt(ctx, (uint8_t)(unit->nbtemp >> 8u), NULL);
            movbuf(ctx, NULL);
            const uint8_t act = dos_getact(unit);
            unit->buftab[act] = (uint8_t)(unit->buftab[act] - 2u);
            dos_putbyt(ctx, 0u, NULL);
            dos_putbyt(ctx, 0u, NULL);
            dos_putbyt(ctx, 0u, NULL);
            unit->lstchr[unit->lindx] = (uint8_t)(unit->buftab[act] - 1u);
            break;
        }
        dos_putbyt(ctx, (uint8_t)unit->nbtemp, NULL);
        dos_putbyt(ctx, (uint8_t)(unit->nbtemp >> 8u), NULL);
        movbuf(ctx, NULL);
        bool wrapped = false;
        dos_putbyt(ctx, 0u, &wrapped);
        if (wrapped) {
            break;
        }
    }

    const uint8_t act = dos_getact(unit);
    unit->buftab[act] = 0u;
    unit->dirlst = DOS_RDYTLK;
    unit->chnrdy[unit->lindx] = DOS_RDYTLK;
    return unit->data;
}

/** Copy 27 bytes of `NAMBUF` into `LINDX`'s active listing buffer (`MOVBUF`). */
static void movbuf(dos_ctx_t* const ctx, bool* const last_wrap) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lstdir#L93
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lstdir#L93
    //
    // `MOVBUF` appends all `27` bytes of `NAMBUF` into the active `SA 0` buffer via `PUTBYT`.
    const uint8_t* const nambuf = dos_nambuf(ctx->unit);
    bool wrap = false;
    for (uint8_t y = 0u; y < DOS_NBSIZ; ++y) {
        dos_putbyt(ctx, nambuf[y], &wrap);
    }
    if (last_wrap != NULL) {
        *last_wrap = wrap;
    }
}

/** Advance BASIC `$` directory stream by one byte (`GETDIR`). */
uint8_t dos_getdir(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lstdir#L104
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lstdir#L104
    //
    // `GETDIR` reads one byte via `GETBYT`: on wrap, it sets `CHNRDY = EOIOUT` when `LSTCHR != 0`
    // or refills the buffer via `DIR1` while preserving the wrapped byte (`GD1: PHA / JSR DIR1 / PLA / RTS`
    // in both `4040-revision2` `lstdir:115` and DOS 2.7).
    dos_unit_t* const unit = ctx->unit;
    bool at_end = false;
    const uint8_t ch = dos_getbyt(unit, &at_end);
    if (!at_end) {
        return ch;
    }
    unit->data = ch;
    const uint8_t lx = unit->lindx;
    if (unit->lstchr[lx] != 0u) {
        unit->chnrdy[lx] = DOS_EOIOUT;
        return unit->data;
    }
    const uint8_t saved = ch;
    (void)dir1(ctx);
    return saved;
}
