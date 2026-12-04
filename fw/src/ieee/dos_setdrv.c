// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: setdrv. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv#L3

/** Collapse stream counts to `1` and resolve drive prefix on `FILTBL[0]` (`ONEDRV`). */
void dos_onedrv(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv#L3
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv#L3
    //
    // `ONEDRV` saves `F2CNT` in `F1CNT`, sets `F2CNT = 1` and `F2PTR = 1`, and falls into `ALLDRS`.
    unit->f1cnt = unit->f2cnt;
    unit->f2cnt = 1u;
    unit->f2ptr = 1u;
    dos_alldrs(unit);
}

/** Resolve drive prefixes for `FILTBL[0..f2cnt)` (`ALLDRS`). */
void dos_alldrs(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv#L10
    //
    // `ALLDRS` seeds `.Y = LSTDRV` and runs `SETDRV` across `0..F2CNT-1`, storing each
    // resolved drive/default byte into `FILDAT,X` (4040) or `FILDRV,X` (DOS 2.7).
    uint8_t y = unit->lstdrv;
    for (uint8_t x = 0u; x < unit->f2cnt; ++x) {
        unit->f1ptr = x;
        unit->filtbl[x] = dos_setdrv(unit, unit->filtbl[x], &y);
        if (unit->model == DOS_MODEL_4040) {
            unit->fildat[x] = y;
        } else {
            unit->fildrv[x] = y;
        }
    }
}

/** Parse drive prefix at `CMDBUF[idx]`, returning the advanced index and updated `*drive_inout` (`SETDRV`). */
uint8_t dos_setdrv(dos_unit_t* const unit, const uint8_t idx, uint8_t* const drive_inout) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv#L31
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv#L31
    //
    // `SETDRV` tests `CMDBUF+1,X == ':'` (`SD40`) before `CMDBUF,X == ':'` so `::FILE`
    // consumes both colons and clears bit 7 on the inherited default drive. When no colon
    // is present (`SD50`), bit 7 marks a defaulted drive (`$80 | (Y & 1)`).
    const uint8_t* const cmdbuf = unit->bufs[DOS_CMD_BUF];
    uint8_t x = idx;
    uint8_t y = *drive_inout;

    // On 6502 `CMP CMDBUF+1,X` (`$4301,X`), `X == $FF` (from a leading `':'` at
    // `CMDBUF[0]`) addresses `$4400`, which hardware-mirrors `$4000` (`bufs[11][0]`).
    const uint8_t next_ch = x == 0xffu ? unit->bufs[11][0] : cmdbuf[x + 1u];
    if (next_ch == ':') {
        const uint8_t ch = cmdbuf[x];
        x = (uint8_t)(x + 2u);
        if (ch == '0' || ch == '1') {
            y = ch & 1u;
        } else {
            y &= 1u;
        }
    } else if (cmdbuf[x] == ':') {
        ++x;
        y &= 1u;
    } else {
        y = (uint8_t)((y | 0x80u) & 0x81u);
    }

    *drive_inout = y;
    return x;
}

/** Parse drive `'0'`/`'1'` at `FILTBL[0]` or `CMDSIZ - 1`, setting `IMAGE = $FF` when defaulted (`SETANY`). */
void dos_setany(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv#L59
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv#L59
    //
    // `SETANY` tests `CMDBUF[FILTBL[0]]` and, if non-numeric and `FILTBL[0] + 1 < CMDSIZ`,
    // retries at `CMDSIZ - 1`, falling back to `LSTDRV` with `IMAGE = $FF` when neither is `'0'`/`'1'`.
    const uint8_t* const cmdbuf = unit->bufs[DOS_CMD_BUF];
    const uint8_t base = unit->buftab[DOS_CMD_BUF];
    unit->image = 0u;
    uint8_t y = unit->filtbl[0];

    for (;;) {
        const uint8_t tested = dos_tst0v1(cmdbuf[(uint8_t)(base + y)]);
        if ((tested & 0x80u) == 0u) {
            unit->drvnum = tested & 1u;
            return;
        }
        ++y;
        if (y >= unit->cmdsiz) {
            break;
        }
        y = (uint8_t)(unit->cmdsiz - 1u);
        if (y == 0u) {
            break;
        }
    }

    unit->image = 0xffu;
    unit->drvnum = unit->lstdrv & 1u;
}

/** Toggle `unit->drvnum` between `0` and `1` (`TOGDRV`). */
void dos_togdrv(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv#L77
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv#L77
    //
    // `TOGDRV` flips bit 0 of `DRVNUM` and masks off upper bits (`EOR #1 / AND #1`).
    unit->drvnum = (unit->drvnum ^ 1u) & 1u;
}

/** Extract optional `,D/S/P/U/R` type filter from trailing `FILTBL` slot into `TYPFLG` (`FS1SET`). */
void dos_fs1set(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv#L84
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv#L84
    //
    // When `F1CNT != F2CNT` (`=S/P/U/R` suffix), `FS1SET` pops the trailing `FILTBL`
    // entry and matches its first character against `TYPLST` (`4..1`, else `0`).
    // 4040 stores `Y << 1` in `TYPFLG` (matching `FILDAT & $1E`), whereas DOS 2.7 stores `Y` (`PATTYP & 7`).
    uint8_t y = 0u;
    if (unit->f1cnt != unit->f2cnt) {
        --unit->f2cnt;
        const uint8_t pos = unit->filtbl[unit->f2cnt];
        const uint8_t ch = unit->bufs[DOS_CMD_BUF][(uint8_t)(unit->buftab[DOS_CMD_BUF] + pos)];
        y = (uint8_t)(count_of(dos_typlst) - 1u);
        while (y > 0u && ch != dos_typlst[y]) {
            --y;
        }
    }
    unit->typflg = unit->model == DOS_MODEL_4040 ? (uint8_t)(y << 1u) : y;
}

/** Return `0` for `'0'`, `1` for `'1'`, or `(ch | 0x80) & 0x81` otherwise (`TST0V1`). */
uint8_t dos_tst0v1(const uint8_t ch) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/setdrv#L104
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/setdrv#L103
    //
    // `TST0V1` clears bit 7 on ASCII `'0'`/`'1'` and sets bit 7 (`ORA #$80 / AND #$81`) otherwise.
    if (ch == '0' || ch == '1') {
        return ch & 1u;
    }
    return (uint8_t)((ch | 0x80u) & 0x81u);
}
