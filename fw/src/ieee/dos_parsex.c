// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: parsex. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L5

/** Parse and execute the command or `OPEN` pending in `CMDBUF` (`PARSXQ`). */
void dos_parsxq(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/romtbl#L12
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/romtbl#L18
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L51
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L57
    //
    // `PARSXQ` presets `00, OK` via `OKERR`, routes `ORGSA` `$F0..$FE` to `OPEN`, runs
    // `CMDSET`, matches `CMDBUF[0]` against `CMDTBL` (`31,SYNTAX ERROR` on mismatch),
    // runs `TAGCMD` for `CMDNUM >= PCMD` (`R, S, N`), and dispatches `CJUMPL/CJUMPH`.
    // Non-native host policy rejects `'M'` (`MEM`) and `'&'` (`UTLODR`) with `30,SYNTAX ERROR`.
    dos_unit_t* const unit = ctx->unit;
    dos_okerr(unit);
    if ((unit->orgsa & 0x80u) != 0u && (unit->orgsa & 0x0fu) != DOS_CMDSA) {
        dos_rom_open(ctx);
        return;
    }

    dos_cmdset(ctx);
    unit->char_reg = unit->bufs[DOS_CMD_BUF][unit->buftab[DOS_CMD_BUF]];

    const uint8_t* const tbl = unit->model == DOS_MODEL_4040 ? dos_cmdtbl_4040 : dos_cmdtbl_8250;
    const int ncmds = unit->model == DOS_MODEL_4040 ? (int)count_of(dos_cmdtbl_4040) : (int)count_of(dos_cmdtbl_8250);
    const uint8_t pcmd = unit->model == DOS_MODEL_4040 ? 8u : 9u;
    int idx = -1;
    for (int x = ncmds - 1; x >= 0; --x) {
        if (unit->char_reg == tbl[x]) {
            idx = x;
            break;
        }
    }
    if (idx < 0) {
        dos_cmderr(ctx, DOS_ERR_BADCMD);
    }

    *dos_cmdnum_ptr(unit) = (uint8_t)idx;
    if ((uint8_t)idx >= pcmd) {
        dos_tagcmd(ctx);
    }

    switch (tbl[idx]) {
    case 'I':
        dos_intdrv(ctx);
        return;
    case 'V':
        dos_verdir(ctx);
        return;
    case 'D':
        dos_duplct(ctx);
        return;
    case 'B':
        dos_block(ctx);
        return;
    case 'U':
        dos_user(ctx);
        return;
    case 'C':
        dos_dskcpy(ctx);
        return;
    case 'R':
        dos_rename(ctx);
        return;
    case 'S':
        dos_scrtch(ctx);
        return;
    case 'N':
        dos_new(ctx);
        return;
    case 'P':
        dos_record(ctx);
        return;
    default: // Non-native host exclusion: `'M'` and `'&'` reject 6502 RAM/code access with `30,SYNTAX ERROR`.
        dos_cmderr(ctx, DOS_ERR_BADSYN);
    }
}

/** Complete a command, reporting `ERWORD` if nonzero or `00, OK` (`ENDCMD`). */
void dos_endcmd(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L36
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L42
    //
    // `ENDCMD` unwinds via `CMDERR` if a deferred `ERWORD` (such as `51,OVERFLOW IN RECORD`
    // in `RECORD`) is set, otherwise zeroes `TRACK` and falls into `SCREND` with `00, OK`.
    dos_unit_t* const unit = ctx->unit;
    if (unit->erword != 0u) {
        dos_cmderr(ctx, unit->erword);
    }
    unit->track = 0u;
    dos_scrend(unit, DOS_ERR_OK);
}

/** Complete `SCRATCH` or `ENDCMD`, formatting `bcd_code` with `sector = 0` (`SCREND`). */
void dos_scrend(dos_unit_t* const unit, const uint8_t bcd_code) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L44
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L51
    //
    // `SCREND` zeroes `SECTOR` and `CB`, formats `bcd_code` via `ERRMSG`, updates
    // `LSTDRV = DRVNUM` (and clears `NODRV[DRVNUM]` on DOS 2.7), clears `CMDBUF`, and frees `IRSA`/`IWSA`.
    unit->sector = 0u;
    unit->buftab[DOS_CMD_BUF] = 0u;
    dos_errmsg(unit, bcd_code);
    unit->lstdrv = unit->drvnum;
    if (unit->model != DOS_MODEL_4040) {
        unit->nodrv[unit->drvnum & 1u] = 0u;
    }
    dos_clrcb(unit);
    dos_freich(unit);
}

/** Clear `CMDBUF[0..57]` (58 bytes), preserving byte 58 (`CLRCB`). */
void dos_clrcb(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L53
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L66
    //
    // `CLRCB` zeroes `CMDBUF[CMDLEN-1..0]` (`58` bytes), leaving any 59th overflow byte intact.
    memset(unit->bufs[DOS_CMD_BUF], 0, DOS_CMDLEN);
}

/** Zero `(track, sector)`, format `bcd_code`, and unwind via `CMDER3` (`CMDERR`). */
_Noreturn void dos_cmderr(dos_ctx_t* const ctx, const uint8_t bcd_code) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L63
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L77
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L36
    //
    // `CMDERR` (`JCMDER` on DOS 2.7) zeroes `TRACK` and `SECTOR` before jumping to `CMDER2`.
    ctx->unit->track = 0u;
    ctx->unit->sector = 0u;
    dos_cmder2(ctx, bcd_code);
}

/** Parse optional `:` and drive number for single-drive commands (`SIMPRS`). */
void dos_simprs(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L68
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L82
    //
    // `SIMPRS` scans from `0` for `':'`, sets `FILTBL[0] = y - 2` if found (else `0`),
    // and resolves `DRVNUM` and `IMAGE` via `SETANY`.
    uint8_t x = 0u;
    unit->filtbl[0] = 0u;
    const uint8_t y = dos_parse(unit, ':', &x, 0u);
    if (y != 0u) {
        unit->filtbl[0] = (uint8_t)(y - 2u);
    }
    dos_setany(unit);
}

/** Scan `CMDBUF` from index `0` for `':'` (`PRSCLN`). */
uint8_t dos_prscln(dos_unit_t* const unit, uint8_t* const x_out) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L78
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L97
    //
    // `PRSCLN` invokes `PARSE` with `Y = 0`, `X = 0`, and `A = ':'`.
    uint8_t x = 0u;
    const uint8_t y = dos_parse(unit, ':', &x, 0u);
    if (x_out != NULL) {
        *x_out = x;
    }
    return y;
}

/** Parse two-stream command syntax, build `IMAGE`, and check against `STRUCT` (`TAGCMD`). */
void dos_tagcmd(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L89
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L107
    //
    // `TAGCMD` requires a `':'` via `PRSCLN` (`34,SYNTAX ERROR` if missing) and falls into `TC30`.
    uint8_t x = 0u;
    const uint8_t y = dos_prscln(ctx->unit, &x);
    if (y == 0u) {
        dos_cmderr(ctx, DOS_ERR_NOFILE);
    }
    dos_tc30(ctx, x, y);
}

/** Back up two bytes before `y_after_colon`, reject commas before `':'`, and enter `TC35` (`TC30`). */
void dos_tc30(dos_ctx_t* const ctx, const uint8_t x, const uint8_t y_after_colon) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L94
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L113
    //
    // `TC30` stores `y_after_colon - 2` (the character before `':'`) in `FILTBL[0]`,
    // rejects any comma before `':'` (`X != 0` -> `34,SYNTAX ERROR`), and enters `TC35`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t y = (uint8_t)(y_after_colon - 2u);
    unit->filtbl[0] = y;
    if (x != 0u) {
        dos_cmderr(ctx, DOS_ERR_NOFILE);
    }
    dos_tc35(ctx, x, y);
}

/** Parse `'='` and `$8D` file streams from `(x, y)` and validate `IMAGE` against `STRUCT` (`TC35`). */
void dos_tc35(dos_ctx_t* const ctx, uint8_t x, uint8_t y) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L99
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L119
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/romtbl#L34
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L96
    //
    // `TC35` parses the first file stream up to `'='`, builds the upper nibble and `^E2`
    // bit of `IMAGE`, parses any second stream up to `$8D` (EORing the low-nibble stream-2
    // bits), and checks `IMAGE & STRUCT[CMDNUM]` (`30,SYNTAX ERROR` if nonzero).
    dos_unit_t* const unit = ctx->unit;
    y = dos_parse(unit, '=', &x, y);
    uint8_t img = (uint8_t)((x != 0u ? 0x40u : 0x00u) | 0x21u);
    ++x;
    unit->f1cnt = x;
    unit->f2cnt = x;
    if (unit->patflg != 0u) {
        img |= 0x80u;
        unit->patflg = 0u;
    }
    unit->image = img;

    // Parse optional second file stream after `'='` up to shifted CR (`$8D`).
    if (y != 0u) {
        unit->filtbl[x] = y;
        unit->f2ptr = unit->f1cnt;
        (void)dos_parse(unit, 0x8du, &x, y);
        ++x;
        unit->f2cnt = x;
        --x;
        uint8_t s2 = unit->patflg != 0u ? 0x08u : 0x00u;
        if (x != unit->f1cnt) {
            s2 |= 0x04u;
        }
        s2 |= 0x03u;
        unit->image ^= s2;
    }

    // Validate `IMAGE` against `STRUCT,X`: in `romtbl`, `DSKCPY` sits at `PCMD - 1`
    // (`7` on 4040, `8` on DOS 2.7), followed by `RENAME`, `SCRATCH`, `NEW`, and `LDCMD`.
    const uint8_t first_struct_cmd = unit->model == DOS_MODEL_4040 ? 7u : 8u;
    const uint8_t mask = dos_struct_masks[dos_cmdnum(unit) - first_struct_cmd];
    const uint8_t bad = unit->image & mask;
    if (bad != 0u) {
        unit->erword = bad;
        dos_cmderr(ctx, DOS_ERR_BADSYN);
    }
}

/** Record `$80` wildcard presence for slot `x` into `FILTRK` (4040) or `PATTYP` (DOS 2.7). */
static void mark_slot_pattern(dos_unit_t* const unit, const uint8_t x) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L156
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L182
    //
    // `PR28` and `PR35` store bit 7 in `FILTRK,X` on 4040 (where track numbers are `< 64`)
    // versus `PATTYP,X` on DOS 2.7 (where 8250 track numbers reach `154`).
    if (unit->model == DOS_MODEL_4040) {
        unit->filtrk[x] = 0x80u;
    } else {
        unit->pattyp[x] = 0x80u;
    }
}

/**
 * Scan `CMDBUF` from `y_start` for `stop_char`, updating `*x_inout`, `FILTBL`, and wildcard flags,
 * and returning the `1`-based offset after `stop_char` (or `0` when absent) (`PARSE`).
 */
uint8_t dos_parse(dos_unit_t* const unit, const uint8_t stop_char, uint8_t* const x_inout, const uint8_t y_start) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L156-L190
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L182-L224
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ramvar#L159-L161
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/ramvar#L179-L180
    //
    // `PARSE` advances `Y` from `y_start` to `CMDSIZ`, counting `*` and `?` in `PATFLG`
    // and splitting `,` separators into `FILTBL+1,X` up to `MXFILS - 1` (`4`) commas.
    const uint8_t* const cmdbuf = unit->bufs[DOS_CMD_BUF];
    const uint8_t base = unit->buftab[DOS_CMD_BUF];
    unit->char_reg = stop_char;
    uint8_t x = *x_inout;
    uint8_t y = y_start;

    while (y < unit->cmdsiz) {
        const uint8_t ch = cmdbuf[(uint8_t)(base + y)];
        ++y;
        if (ch == stop_char) {
            goto finish;
        }
        if (ch == '*' || ch == '?') {
            ++unit->patflg;
        }
        if (ch == ',') {
            unit->filtbl[x + 1u] = y;
            if ((unit->patflg & 0x7fu) != 0u) {
                mark_slot_pattern(unit, x);
                unit->patflg = 0x80u;
            }
            ++x;
            if (x >= DOS_MXFILS - 1u) {
                y = 0u;
                goto finish;
            }
        }
    }
    y = 0u;

    // Terminate `FILTBL+1,X` with `CMDSIZ` and latch any trailing wildcard bit (`PR35..PR40`).
    // When `TC50` enters a second `PARSE` with `X == 4` and encounters a comma, `PR28` exits
    // with `X == 5`, so `STA FILTBL+1,X` writes `FILTBL + 6` (`FILTRK[0]` in `ramvar`).
finish:
    if (x < DOS_FILENAME_COUNT) {
        unit->filtbl[x + 1u] = unit->cmdsiz;
        if ((unit->patflg & 0x7fu) != 0u) {
            mark_slot_pattern(unit, x);
        }
    } else {
        vet(x == DOS_FILENAME_COUNT, "invalid PARSE slot index %u", x);
        unit->filtrk[0] = unit->cmdsiz;
    }
    *x_inout = x;
    return y;
}

/** Measure `CMDSIZ` (trimming `CR` or `CR + X` when `len >= 2`), enforce `<= 58`, and run `CMDRST` (`CMDSET`). */
void dos_cmdset(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L194
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L228
    //
    // `CMDSET` inspects `BUFTAB[CBPTR]`: a 1-byte command never strips `CR` (`CS07`),
    // a `>= 2`-byte command strips a trailing `CR` or `CR + 1` byte, and a resulting
    // `CMDSIZ >= 59` (`CMDLEN + 1`) sets `CMDNUM = $FF` and unwinds with `32,SYNTAX ERROR`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t* const cmdbuf = unit->bufs[DOS_CMD_BUF];
    uint8_t y = unit->buftab[DOS_CMD_BUF];

    if (y != 0u) {
        --y;
        if (y == 0u) {
            ++y; // `CS07`: 1-byte commands preserve a sole `CR`.
        } else if (cmdbuf[y] != DOS_CR) {
            --y;
            if (cmdbuf[y] != DOS_CR) {
                y = (uint8_t)(y + 2u);
            }
        }
    }

    unit->cmdsiz = y;
    if (y >= DOS_CMDLEN + 1u) {
        *dos_cmdnum_ptr(unit) = DOS_UNUSED;
        dos_cmderr(ctx, DOS_ERR_LONGLN);
    }
    dos_cmdrst(unit);
}

/** Clear parser and lookup tables without re-measuring `CMDBUF` (`CMDRST`). */
void dos_cmdrst(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/parsex#L216
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/parsex#L254
    //
    // `CMDRST` resets `BUFTAB[CBPTR]`, scalar parse state, and all `MXFILS` (`5`)
    // entries of `FILTBL`, directory indices, drive flags, pattern types, and track/sector tables.
    unit->buftab[DOS_CMD_BUF] = 0u;
    unit->rec = 0u;
    unit->type = 0u;
    unit->typflg = 0u;
    unit->f1ptr = 0u;
    unit->f2ptr = 0u;
    unit->f1cnt = 0u;
    unit->f2cnt = 0u;
    unit->patflg = 0u;
    unit->erword = 0u;
    for (uint8_t i = 0u; i < DOS_MXFILS; ++i) {
        unit->filtbl[i] = 0u;
        unit->entsec[i] = 0u;
        unit->entind[i] = 0u;
        unit->fildrv[i] = 0u;
        unit->fildat[i] = 0u;
        unit->pattyp[i] = 0u;
        unit->filtrk[i] = 0u;
        unit->filsec[i] = 0u;
    }
}
