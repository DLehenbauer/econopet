// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: copysetup. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copysetup#L6

/** Execute `C` (`DSKCPY` / `COPY` / `CPYDTD`) command (`DSKCPY`). */
void dos_dskcpy(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copysetup#L6
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copysetup#L6
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copyall#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall#L5
    //
    // `DSKCPY` dispatches colon-less `C0=1` (`PRSEQ` + `*` at `CMDBUF[39]` -> `MOVLP2`),
    // pattern disk-to-disk `C0:*=1:PAT` (`(IMAGE & $55) == 0` with `CMDBUF[FILTBL[0]] == '*'`,
    // rejecting same-drive `C0:*=0:*` on DOS 2.7 while 4040 enters `CPYDTD`), or named/concat
    // `COPY` (`(IMAGE & $D9) == 0`, else `30,SYNTAX ERROR`).
    dos_unit_t* const unit = ctx->unit;
    uint8_t x = 0u;
    const uint8_t y = dos_prscln(unit, &x);
    if (y == 0u) {
        dos_prseq(ctx);
        unit->filtbl[1] = 39u;
        unit->bufs[DOS_CMD_BUF][39] = '*';
        unit->cmdsiz = 40u;
        unit->f1cnt = 1u;
        unit->f2cnt = 2u;
        dos_cpydtd_movlp2(ctx);
        return;
    }

    // `DX0000`: shared `TC30` parse + `STRUCT` check followed by `ALLDRS`.
    dos_tc30(ctx, x, y);
    dos_alldrs(unit);
    if ((unit->image & 0x55u) == 0u && unit->bufs[DOS_CMD_BUF][unit->filtbl[0]] == '*') {
        unit->f1cnt = 1u;
        if (unit->model != DOS_MODEL_4040 && unit->fildrv[0] == unit->fildrv[1]) {
            dos_cmderr(ctx, DOS_ERR_BADSYN);
        }
        unit->f2cnt = 2u;

        // `CPYDTD`: shift `FILTBL[1]..CMDSIZ-1` right to end at offset `40`.
        const uint8_t orig_start = unit->filtbl[1];
        uint8_t src_i = unit->cmdsiz;
        uint8_t dst_i = 40u;
        unit->cmdsiz = 40u;
        do {
            --dst_i;
            --src_i;
            unit->bufs[DOS_CMD_BUF][dst_i] = unit->bufs[DOS_CMD_BUF][src_i];
        } while (src_i != orig_start);
        unit->filtbl[1] = dst_i;
        dos_cpydtd_movlp2(ctx);
        return;
    }

    if ((unit->image & 0xd9u) != 0u) {
        dos_cmderr(ctx, DOS_ERR_BADSYN);
    }
    dos_copy_named(ctx);
}

/** Parse `=` drive pair for `C0=1` and `D0=1` (`PRSEQ`). */
void dos_prseq(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copysetup#L45
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copysetup#L48
    //
    // `PRSEQ` finds `'='` via `PARSE`, validates distinct `'0'`/`'1'` drive digits at
    // `CMDBUF[Y]` (source) and `CMDBUF[Y - 2]` (destination) via `TST0V1`, and stores
    // them in `FILDAT[0..1]` (4040) or `FILDRV[0..1]` (DOS 2.7), unwinding with `30,SYNTAX ERROR` otherwise.
    dos_unit_t* const unit = ctx->unit;
    uint8_t x = 0u;
    const uint8_t y = dos_parse(unit, '=', &x, 0u);
    if (y == 0u || y < 2u) {
        dos_cmderr(ctx, DOS_ERR_BADSYN);
    }
    const uint8_t* const cmdbuf = unit->bufs[DOS_CMD_BUF];
    const uint8_t src = dos_tst0v1(cmdbuf[y]);
    if ((src & 0x80u) != 0u) {
        dos_cmderr(ctx, DOS_ERR_BADSYN);
    }
    const uint8_t dst = dos_tst0v1(cmdbuf[(uint8_t)(y - 2u)]);
    if ((dst & 0x80u) != 0u || dst == src) {
        dos_cmderr(ctx, DOS_ERR_BADSYN);
    }
    if (unit->model == DOS_MODEL_4040) {
        unit->fildat[1] = src;
        unit->fildat[0] = dst;
    } else {
        unit->fildrv[1] = src;
        unit->fildrv[0] = dst;
    }
}
