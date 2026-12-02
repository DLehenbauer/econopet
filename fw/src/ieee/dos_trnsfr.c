// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: trnsfr. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr#L6

/** Directory listing line length before padding (`DIRLEN = 24`). */
#define DOS_DIRLEN 24u

/** `BLOCKS FREE.` footer text (`trnsfr:FREMSG`). */
static const uint8_t fremsg[12] = {'B', 'L', 'O', 'C', 'K', 'S', ' ', 'F', 'R', 'E', 'E', '.'};
// Declare local helpers used before their ROM-ordered definitions.
static bool gnsub(dos_ctx_t* const ctx);
static void blknb(dos_unit_t* const unit);
static void msgfre(dos_ctx_t* const ctx);

/** Copy filename at `CMDBUF[start]` into `buf` and pad with `$A0` up to `pad_len` (`TRNAME`). */
void dos_trname(dos_unit_t* const unit, const uint8_t pad_len, const uint8_t start, const uint8_t buf) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr#L6
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr#L6
    //
    // `TRNAME` runs `FNDLMT` and `TRCMBF`, then appends `pad_len - STRSIZ` `$A0` bytes
    // starting at the `Y` offset returned by `TRCMBF` whenever `pad_len > STRSIZ`.
    dos_fndlmt(unit, start);
    uint8_t y = dos_trcmbf(unit, start, buf);
    const uint8_t strsiz = dos_strsiz(unit);
    if (pad_len > strsiz) {
        uint8_t pad_count = (uint8_t)(pad_len - strsiz);
        const uint8_t page = unit->dirbuf_buf;
        const uint8_t base_off = unit->dirbuf_off;
        while (pad_count-- > 0u) {
            unit->bufs[page][(uint8_t)(base_off + y)] = DISKIMAGE_FILENAME_PADDING;
            ++y;
        }
    }
}

/** Copy `CMDBUF[start..limit)` (always at least 1 byte) into `buf` at `buftab[buf]` (`TRCMBF`). */
uint8_t dos_trcmbf(dos_unit_t* const unit, const uint8_t start, const uint8_t buf) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr#L29
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr#L29
    //
    // `TRCMBF` points `DIRBUF` at `BUFTAB[buf]` and executes `TR10` as a post-tested loop,
    // copying `CMDBUF[start]` even when `start >= LIMIT` (such as an empty name before `,`).
    const uint8_t page = unit->bufpage[buf];
    const uint8_t base_off = unit->buftab[buf];
    unit->dirbuf_buf = page;
    unit->dirbuf_off = base_off;

    uint8_t x = start;
    uint8_t y = 0u;
    do {
        unit->bufs[page][(uint8_t)(base_off + y)] = unit->bufs[DOS_CMD_BUF][x];
        // `FNDLMT` bounds every caller to `1..16` bytes within the 59-byte `CMDBUF`,
        // so `y` cannot wrap across 256 iterations.
        ++y;
        vet(y != 0u, "TRCMBF overflowed 256-byte buffer");
        ++x;
    } while (x < unit->limit);
    return y;
}

/** Measure filename at `CMDBUF[start]` up to `,`, `=`, 16 chars, or `CMDSIZ` (`FNDLMT`). */
void dos_fndlmt(dos_unit_t* const unit, const uint8_t start) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr#L51
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr#L51
    //
    // `FNDLMT` zeroes `STRSIZ` and scans `CMDBUF` from `start` until `,`, `=`,
    // `STRSIZ > 15` (`16` characters), or `X >= CMDSIZ`, storing the end index in `LIMIT`.
    const uint8_t* const cmdbuf = unit->bufs[DOS_CMD_BUF];
    uint8_t* const strsiz = dos_strsiz_ptr(unit);
    *strsiz = 0u;

    uint8_t x = start;
    for (;;) {
        const uint8_t ch = cmdbuf[x];
        if (ch == ',' || ch == '=') {
            break;
        }
        ++(*strsiz);
        ++x;
        if (*strsiz > 15u || x >= unit->cmdsiz) {
            break;
        }
    }
    unit->limit = x;
}

/** Format next directory entry or `BLOCKS FREE.` into `NAMBUF`, preserving `SA` and `LINDX` (`GETNAM`). */
bool dos_getnam(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr#L76
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr#L76
    //
    // `GETNAM` saves `SA` and `LINDX` around `GNSUB` so `STDIR`/`DIR1` keep `SA = 0` active.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t saved_sa = unit->sa;
    const uint8_t saved_lx = unit->lindx;
    const bool more = gnsub(ctx);
    unit->lindx = saved_lx;
    unit->sa = saved_sa;
    return more;
}

/** Inner body `GNSUB` of `GETNAM` (`trnsfr:GNSUB`). */
static bool gnsub(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr#L87
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr#L87
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/romtbl#L54
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L117
    //
    // `GNSUB` formats either the next matched directory entry (`GN10..GN40`), a cross-drive
    // `BLOCKS FREE.` + second-drive `NEWDIR` pair when `DRVFLG != 0` (`GN050..GN051`), or
    // the final `BLOCKS FREE.` footer (`C = 0` -> `false`). Type letters use 4-bit indexing
    // (`AND #$0F`) across `TYPLST..TP2LST` and adjacent `romtbl` bytes.
    dos_unit_t* const unit = ctx->unit;
    unit->sa = DOS_IRSA;
    (void)dos_fndrch(unit);
    (void)dos_getpnt(unit);

    if ((unit->ent_fnd & 0x80u) != 0u) {
        if (unit->drvflg == 0u) {
            msgfre(ctx);
            return false;
        }
    } else if (unit->drvflg == 0u) {
        // `GN10..GN40`: format matched file entry into `NAMBUF` and advance via `FNDFIL`.
        const uint8_t* const dirent = &unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
        uint8_t x = DOS_DIRLEN;
        const uint8_t hi = dirent[29];
        if (hi != 0u) {
            x = DOS_DIRLEN - 2u;
        }
        const uint8_t lo = dirent[28];
        unit->nbtemp = (uint16_t)lo | ((uint16_t)hi << 8u);
        if (x != DOS_DIRLEN - 2u) {
            if (lo >= 10u) {
                --x;
            }
            if (lo >= 100u) {
                --x;
            }
        }

        blknb(unit);
        uint8_t* const nambuf = dos_nambuf(unit);
        const uint8_t raw_type = dirent[0];
        const bool closed = (raw_type & 0x80u) != 0u;
        const bool locked = (raw_type & 0x40u) != 0u;
        if (locked) {
            nambuf[x + 1u] = '<';
        }
        const uint8_t t_idx = raw_type & 0x0fu;
        const uint8_t* const rom_tbl =
            unit->model == DOS_MODEL_4040 ? dos_getnam_type_rom_4040 : dos_getnam_type_rom_8250;
        nambuf[x--] = rom_tbl[10u + t_idx];
        nambuf[x--] = rom_tbl[5u + t_idx];
        nambuf[x] = rom_tbl[t_idx];
        x = (uint8_t)(x - 2u);
        if (!closed) {
            nambuf[x + 1u] = '*';
        }
        nambuf[x--] = DISKIMAGE_FILENAME_PADDING;
        for (int y = 18; y >= 3; --y) {
            nambuf[x--] = dirent[y];
        }
        nambuf[x] = '"';
        for (;;) {
            ++x;
            // The copied 16-byte name is followed by the padding written above.
            vet(x < DOS_NBSIZ, "directory name terminator missing");
            const uint8_t ch = nambuf[x];
            if (ch == '"' || ch == DISKIMAGE_FILENAME_PADDING) {
                break;
            }
        }
        nambuf[x] = '"';
        for (;;) {
            ++x;
            if (x >= 0x20u) {
                break;
            }
            if (x < DOS_NBSIZ) {
                nambuf[x] &= 0x7fu;
            }
        }
        dos_fndfil(ctx);
        return true;
    }

    // `GN050..GN051`: transition across drives (`BLOCKS FREE.` for first drive, then `NEWDIR` for second).
    --unit->drvflg;
    if (unit->drvflg == 0u) {
        --unit->drvflg;
        dos_togdrv(unit);
        msgfre(ctx);
        dos_togdrv(unit);
        return true;
    }
    unit->nbtemp &= 0x00ffu;
    unit->drvflg = 0u;
    dos_newdir(ctx);
    return true;
}

/** Fill all 27 bytes of `NAMBUF` with ASCII spaces (`BLKNB`). */
static void blknb(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr#L195
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr#L195
    //
    // `BLKNB` fills `NAMBUF[0..NBSIZ-1]` (`27` bytes) with `$20`.
    memset(dos_nambuf(unit), ' ', DOS_NBSIZ);
}

/** Format disk header line into `NAMBUF` (`NEWDIR`). */
void dos_newdir(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr#L203
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr#L203
    //
    // DOS 2.7 `NEWDIR` runs `AUTOI` and `RDDIR` to load `(39, 0)` into `BAM0`/`BAM1`,
    // whereas 4040 reads directly from resident `BAM0`/`BAM1` at `$90`. Both format
    // reverse-video `$12`, quoted 16-byte disk name, ID, and format version into `NAMBUF`.
    dos_unit_t* const unit = ctx->unit;
    if (unit->model != DOS_MODEL_4040) {
        (void)dos_autoi(ctx);
        dos_rddir(ctx);
    }
    blknb(unit);
    const uint8_t drv = unit->drvnum & 1u;
    unit->nbtemp = drv;
    unit->dirbuf_buf = (uint8_t)(DOS_BAM0_BUF + drv);
    unit->dirbuf_off = unit->dsknam;

    const uint8_t* const hdr = &unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
    uint8_t* const nambuf = dos_nambuf(unit);

    // `ND10..ND20`: byte 22 substitutes `'1'` for `$A0` via `.BYTE $2C`, while `21..0` map `$A0 -> ' '`.
    nambuf[24] = hdr[22] == DISKIMAGE_FILENAME_PADDING ? '1' : hdr[22];
    for (int y = 21; y >= 0; --y) {
        const uint8_t ch = hdr[y];
        nambuf[2 + y] = ch == DISKIMAGE_FILENAME_PADDING ? ' ' : ch;
    }
    nambuf[0] = 0x12u;
    nambuf[1] = '"';
    nambuf[18] = '"';
    nambuf[19] = ' ';
}

/** Format `BLOCKS FREE.` and compute `nbtemp` via `NUMFRE` (`MSGFRE`). */
static void msgfre(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/trnsfr#L241
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/trnsfr#L243
    //
    // `MSGFRE` blanks `NAMBUF`, copies `FREMSG` (`"BLOCKS FREE."`), and computes `NBTEMP` via `NUMFRE`.
    dos_unit_t* const unit = ctx->unit;
    blknb(unit);
    memcpy(dos_nambuf(unit), fremsg, sizeof(fremsg));
    dos_numfre(ctx);
}
