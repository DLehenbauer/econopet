// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: erproc. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L162
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L186

/** Exact 4040 `ERRTAB..ERREND` token-compressed status table (`DOS_4040/erproc`). */
static const uint8_t errtab_4040[] = {
    0x00u,
    0xa0u,
    'O',
    0xcbu,
    0x20u,
    0x21u,
    0x22u,
    0x23u,
    0x24u,
    0x27u,
    0xd2u,
    'E',
    'A',
    'D',
    0x89u,
    0x52u,
    0x83u,
    ' ',
    'T',
    'O',
    'O',
    ' ',
    'L',
    'A',
    'R',
    'G',
    0xc5u,
    0x50u,
    0x8bu,
    0x06u,
    ' ',
    'P',
    'R',
    'E',
    'S',
    'E',
    'N',
    0xd4u,
    0x51u,
    0xcfu,
    'V',
    'E',
    'R',
    'F',
    'L',
    'O',
    'W',
    ' ',
    'I',
    'N',
    0x8bu,
    0x25u,
    0x28u,
    0x8au,
    0x89u,
    0x26u,
    0x8au,
    ' ',
    'P',
    'R',
    'O',
    'T',
    'E',
    'C',
    'T',
    ' ',
    'O',
    0xceu,
    0x29u,
    0x88u,
    ' ',
    'I',
    'D',
    0x85u,
    0x30u,
    0x31u,
    0x32u,
    0x33u,
    0x34u,
    0xd3u,
    'Y',
    'N',
    'T',
    'A',
    'X',
    0x89u,
    0x60u,
    0x8au,
    0x03u,
    0x84u,
    0x63u,
    0x83u,
    ' ',
    'E',
    'X',
    'I',
    'S',
    'T',
    0xd3u,
    0x64u,
    0x83u,
    ' ',
    'T',
    'Y',
    'P',
    'E',
    0x85u,
    0x65u,
    0xceu,
    'O',
    ' ',
    'B',
    'L',
    'O',
    'C',
    0xcbu,
    0x66u,
    0x67u,
    0xc9u,
    'L',
    'L',
    'E',
    'G',
    'A',
    'L',
    ' ',
    'T',
    'R',
    'A',
    'C',
    'K',
    ' ',
    'O',
    'R',
    ' ',
    'S',
    'E',
    'C',
    'T',
    'O',
    0xd2u,
    0x61u,
    0x83u,
    0x06u,
    0x84u,
    0x62u,
    0x83u,
    0x06u,
    0x87u,
    0x01u,
    0x83u,
    'S',
    ' ',
    'S',
    'C',
    'R',
    'A',
    'T',
    'C',
    'H',
    'E',
    0xc4u,
    0x70u,
    0xceu,
    'O',
    ' ',
    'C',
    'H',
    'A',
    'N',
    'N',
    'E',
    0xccu,
    0x71u,
    0xc4u,
    'I',
    'R',
    0x89u,
    0x72u,
    0x88u,
    ' ',
    'F',
    'U',
    'L',
    0xccu,
    0x73u,
    0xc3u,
    'B',
    'M',
    ' ',
    'D',
    'O',
    'S',
    ' ',
    'V',
    0xb2u,
    /* ERRTOK (offset 196): */
    0x09u,
    0xc5u,
    'R',
    'R',
    'O',
    0xd2u,
    0x0au,
    0xd7u,
    'R',
    'I',
    'T',
    0xc5u,
    0x03u,
    0xc6u,
    'I',
    'L',
    0xc5u,
    0x04u,
    0xcfu,
    'P',
    'E',
    0xceu,
    0x05u,
    0xcdu,
    'I',
    'S',
    'M',
    'A',
    'T',
    'C',
    0xc8u,
    0x06u,
    0xceu,
    'O',
    0xd4u,
    0x07u,
    0xc6u,
    'O',
    'U',
    'N',
    0xc4u,
    0x08u,
    0xc4u,
    'I',
    'S',
    0xcbu,
    0x0bu,
    0xd2u,
    'E',
    'C',
    'O',
    'R',
    0xc4u,
};

/** Exact DOS 2.7 `ERRTAB..ETEND` token-compressed status table (`DOS_8250/erproc`). */
static const uint8_t errtab_8250[] = {
    0x00u,
    0xa0u,
    'O',
    0xcbu,
    0x20u,
    0x21u,
    0x22u,
    0x23u,
    0x24u,
    0x27u,
    0xd2u,
    'E',
    'A',
    'D',
    0x89u,
    0x52u,
    0x83u,
    ' ',
    'T',
    'O',
    'O',
    ' ',
    'L',
    'A',
    'R',
    'G',
    0xc5u,
    0x50u,
    0x8bu,
    0x06u,
    ' ',
    'P',
    'R',
    'E',
    'S',
    'E',
    'N',
    0xd4u,
    0x51u,
    0xcfu,
    'V',
    'E',
    'R',
    'F',
    'L',
    'O',
    'W',
    ' ',
    'I',
    'N',
    0x8bu,
    0x25u,
    0x28u,
    0x8au,
    0x89u,
    0x26u,
    0x8au,
    ' ',
    'P',
    'R',
    'O',
    'T',
    'E',
    'C',
    'T',
    ' ',
    'O',
    0xceu,
    0x29u,
    0x88u,
    ' ',
    'I',
    'D',
    0x85u,
    0x30u,
    0x31u,
    0x32u,
    0x33u,
    0x34u,
    0xd3u,
    'Y',
    'N',
    'T',
    'A',
    'X',
    0x89u,
    0x60u,
    0x8au,
    0x03u,
    0x84u,
    0x63u,
    0x83u,
    ' ',
    'E',
    'X',
    'I',
    'S',
    'T',
    0xd3u,
    0x64u,
    0x83u,
    ' ',
    'T',
    'Y',
    'P',
    'E',
    0x85u,
    0x65u,
    0xceu,
    'O',
    ' ',
    'B',
    'L',
    'O',
    'C',
    0xcbu,
    0x66u,
    0x67u,
    0xc9u,
    'L',
    'L',
    'E',
    'G',
    'A',
    'L',
    ' ',
    'T',
    'R',
    'A',
    'C',
    'K',
    ' ',
    'O',
    'R',
    ' ',
    'S',
    'E',
    'C',
    'T',
    'O',
    0xd2u,
    0x61u,
    0x83u,
    0x06u,
    0x84u,
    0x39u,
    0x62u,
    0x83u,
    0x06u,
    0x87u,
    0x01u,
    0x83u,
    'S',
    ' ',
    'S',
    'C',
    'R',
    'A',
    'T',
    'C',
    'H',
    'E',
    0xc4u,
    0x70u,
    0xceu,
    'O',
    ' ',
    'C',
    'H',
    'A',
    'N',
    'N',
    'E',
    0xccu,
    0x71u,
    0xc4u,
    'I',
    'R',
    0x89u,
    0x72u,
    0x88u,
    ' ',
    'F',
    'U',
    'L',
    0xccu,
    0x73u,
    0xc3u,
    'B',
    'M',
    ' ',
    'D',
    'O',
    'S',
    ' ',
    'V',
    '2',
    '.',
    0xb7u,
    0x74u,
    0xc4u,
    'R',
    'I',
    'V',
    'E',
    0x06u,
    ' ',
    'R',
    'E',
    'A',
    'D',
    0xd9u,
    0x75u,
    0xc6u,
    'O',
    'R',
    'M',
    'A',
    'T',
    ' ',
    'S',
    'P',
    'E',
    'E',
    'D',
    0x89u,
    /* ERRTOK: */
    0x09u,
    0xc5u,
    'R',
    'R',
    'O',
    0xd2u,
    0x0au,
    0xd7u,
    'R',
    'I',
    'T',
    0xc5u,
    0x03u,
    0xc6u,
    'I',
    'L',
    0xc5u,
    0x04u,
    0xcfu,
    'P',
    'E',
    0xceu,
    0x05u,
    0xcdu,
    'I',
    'S',
    'M',
    'A',
    'T',
    'C',
    0xc8u,
    0x06u,
    0xceu,
    'O',
    0xd4u,
    0x07u,
    0xc6u,
    'O',
    'U',
    'N',
    0xc4u,
    0x08u,
    0xc4u,
    'I',
    'S',
    0xcbu,
    0x0bu,
    0xd2u,
    'E',
    'C',
    'O',
    'R',
    0xc4u,
    /* ETEND sentinel (`ERMOVE`: `TAX / LDA R0` = `$AA, $A5`) for exact boundary check: */
    0xaau,
    0xa5u,
};

/** Byte offset of the shared `ERRTOK` keyword table inside `errtab_4040` (`DOS_4040/erproc:ERRTOK`). */
#define ERRTOK_4040_OFFSET (count_of(errtab_4040) - 53u)

/** Inclusive end offset `ETEND` compared by `ERMOVE` (`DOS_8250/erproc:ETEND`). */
#define ETEND_8250_OFFSET (count_of(errtab_8250) - 2u)
// Declare local helpers used before their ROM-ordered definitions.
static _Noreturn void cmder3_unwind(dos_ctx_t* const ctx);
static void moverr_4040(const uint8_t code, size_t x, uint8_t* const errbuf, uint8_t* const y);

/** Expand DOS 2.7 `ERMOVE` message or token `code` into `errbuf[*y]` (`erproc:ERMOVE`). */
static void ermove_8250(const uint8_t code, uint8_t* const errbuf, uint8_t* const y) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L162
    //
    // `ERMOVE` resets `R0` to `ERRTAB` on every call (including recursive `< $20` token
    // lookups at `E60`), steps past non-matching entries via `EADV2` (`E20`), and checks
    // `R0 <= ETEND` (`E30`), where `ETEND` physically aliases `ERMOVE`'s first two opcode
    // bytes (`TAX / LDA R0` = `$AA, $A5`).
    size_t r0 = 0u;
    while (r0 <= ETEND_8250_OFFSET) {
        if (errtab_8250[r0] == code) {
            do {
                ++r0;
            } while ((errtab_8250[r0] & 0x80u) == 0u);
            for (;;) {
                const uint8_t c = errtab_8250[r0] & 0x7fu;
                if (c < 0x20u) {
                    errbuf[(*y)++] = ' ';
                    ermove_8250(c, errbuf, y);
                } else {
                    errbuf[(*y)++] = c;
                }
                ++r0;
                const uint8_t next = errtab_8250[r0];
                if ((next & 0x80u) != 0u) {
                    const uint8_t last = next & 0x7fu;
                    if (last < 0x20u) {
                        errbuf[(*y)++] = ' ';
                        ermove_8250(last, errbuf, y);
                    } else {
                        errbuf[(*y)++] = last;
                    }
                    return;
                }
            }
        }
        const bool first_high = (errtab_8250[r0++] & 0x80u) != 0u;
        if (first_high) {
            while ((errtab_8250[r0++] & 0x80u) == 0u) {
            }
        }
    }
}

/** Translate controller error `ctl_err` on `job`, run `VALIDATE` `INITDR` if active, and unwind (`ERROR`/`JERROR`). */
_Noreturn void dos_error(dos_ctx_t* const ctx, const uint8_t ctl_err, const uint8_t job) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L186
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L248
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/romtbl#L29
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L89
    //
    // `ERROR` (`JERROR` on DOS 2.7) maps DOS 2.7 controller code `12` directly to `$75`
    // (`FORMAT SPEED ERROR`), recalls `(TRACK, SECTOR)` from `HDRS[job]`, translates
    // controller codes `2..11` and `16` into BCD `$20..$29`, and runs `INITDR` recovery
    // when `CMDNUM == VAL` before entering `CMDER3`.
    dos_unit_t* const unit = ctx->unit;
    if (unit->model != DOS_MODEL_4040 && ctl_err == DOS_CTL_FORMAT_SPEED) {
        // Pragmatically unreachable on sector-level disk images: `dos_controller.c` does not model
        // analog spindle-speed faults (`12`), kept for ROM `erproc:ERROR` table fidelity.
        dos_cmder2(ctx, DOS_ERR_FMTERR);
    }

    // Recall `(TRACK, SECTOR)` from `HDRS[job]` and map controller code into BCD `$20..$29`.
    unit->jobnum = job;
    unit->track = unit->hdr_ts[job][0];
    unit->sector = unit->hdr_ts[job][1];
    uint8_t low = ctl_err & 0x0fu;
    if (low == 0u) {
        // Pragmatically unreachable on sector-level disk images: `dos_controller.c` does not model
        // GCR data-block sync loss (`16`), which maps to `$26 - 2 = $24` (`READ ERROR`) on hardware.
        low = 6u;
    }
    const uint8_t bcd_code = (uint8_t)((low | 0x20u) - 2u);

    // If `CMDNUM == VAL` (`1` on 4040, `0` on DOS 2.7), clear `CMDNUM = $FF`, format the
    // error first, and recover the BAM via `INITDR` before `CMDER3` (skipping `INITDR` if
    // a host unmount/remount caused the failure so recovery never touches replacement media).
    const uint8_t val_cmd = unit->model == DOS_MODEL_4040 ? 1u : 0u;
    if (dos_cmdnum(unit) == val_cmd) {
        *dos_cmdnum_ptr(unit) = DOS_UNUSED;
        dos_errmsg(unit, bcd_code);
        const uint8_t drv = unit->drvnum & 1u;
        dos_media_ref_t current_ref;
        const bool same_mount =
            ctx->media != NULL && dos_media_reference(ctx->media, ctx->unit_index, drv, &current_ref) == DOS_MEDIA_OK &&
            (unit->slot_ref[drv].identity == 0u || unit->slot_ref[drv].identity == current_ref.identity);
        if (same_mount) {
            dos_initdr(ctx);
        } else {
            unit->slot_ref[drv] = (dos_media_ref_t){0};
            dos_sync_wpsw(unit, ctx->media, ctx->unit_index, drv);
        }
        cmder3_unwind(ctx);
    }

    dos_cmder2(ctx, bcd_code);
}

/** Format `bcd_code` at current `(track, sector)` and unwind via `CMDER3` (`CMDER2`). */
_Noreturn void dos_cmder2(dos_ctx_t* const ctx, const uint8_t bcd_code) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L219
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L287
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L38
    //
    // `CMDER2` (`JCDER2` on DOS 2.7) formats `bcd_code` via `ERRMSG` and falls into `CMDER3`.
    dos_errmsg(ctx->unit, bcd_code);
    cmder3_unwind(ctx);
}

/** Execute `CMDER3` channel/buffer teardown and `longjmp` out to the armed top-level caller. */
static _Noreturn void cmder3_unwind(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L221
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L289
    //
    // `CMDER3` clears `CMDBUF`, `ERWORD`, `FREICH`, and `BUFTAB[CBPTR]`, resets the 6502
    // stack (`LDX #$FF / TXS`), tears down non-REL `ORGSA` channels (`LSNERR`/`TLKERR`/`TLERR`),
    // and jumps to `IDLE` (modeled here by clearing `bulk` and `longjmp`ing to `cmderr_env`).
    dos_unit_t* const unit = ctx->unit;
    dos_clrcb(unit);
    unit->erword = 0u;
    dos_freich(unit);
    unit->buftab[DOS_CMD_BUF] = 0u;

    // 4040 masks `ORGSA & $1F` and frees non-REL `SA` only when `LSNACT` or `TLKACT` is set,
    // whereas DOS 2.7 masks `ORGSA & $0F` and also frees an unaddressed open non-REL `LINTAB[SA]`.
    if (unit->model == DOS_MODEL_4040) {
        unit->sa = unit->orgsa & 0x1fu;
        if (unit->sa != DOS_CMDSA) {
            if (unit->lsnact != 0u) {
                (void)dos_fndwch(unit);
                if (dos_typfil(unit) < DOS_RELTYP) {
                    dos_frechn(unit);
                }
            } else if (unit->tlkact != 0u) {
                (void)dos_fndrch(unit);
                if (dos_typfil(unit) < DOS_RELTYP) {
                    dos_frechn(unit);
                }
            }
        }
    } else {
        unit->sa = unit->orgsa & 0x0fu;
        if (unit->sa != DOS_CMDSA) {
            bool check_tlerr = false;
            if (unit->lsnact != 0u) {
                (void)dos_fndwch(unit);
                check_tlerr = true;
            } else if (unit->tlkact != 0u) {
                (void)dos_fndrch(unit);
                check_tlerr = true;
            } else if (unit->lintab[unit->sa] != DOS_UNUSED) {
                unit->lindx = unit->lintab[unit->sa] & 0x0fu;
                check_tlerr = true;
            }
            if (check_tlerr && dos_typfil(unit) < DOS_RELTYP) {
                dos_frechn(unit);
            }
        }
    }

    // Clear active bus listener/talker latches and abort any multi-slice continuation.
    unit->lsnact = 0u;
    unit->tlkact = 0u;
    memset(&unit->bulk, 0, sizeof(unit->bulk));
    vet(ctx->trap_armed, "CMDERR invoked without an armed dos_ctx_t setjmp frame");
    longjmp(ctx->cmderr_env, 1);
}

/** Convert binary byte `value` (`0..255`) into 2 or 3 ASCII decimal digits (`HEXDEC`). */
uint8_t dos_hexdec(const dos_unit_t* const unit, const uint8_t value, uint8_t out[3]) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L273
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L352
    //
    // 4040 `HEXDEC` increments a single `SED` accumulator byte and wraps modulo 100
    // (always emitting 2 digits), whereas DOS 2.7 `HEXDEC` propagates carry into a
    // stacked hundreds nibble so `100..255` (such as 8250 second-side tracks) emit 3 digits.
    if (unit->model == DOS_MODEL_4040) {
        const unsigned int mod = value % 100u;
        out[0] = (uint8_t)('0' + (mod / 10u));
        out[1] = (uint8_t)('0' + (mod % 10u));
        return 2u;
    }
    if (value >= 100u) {
        out[0] = (uint8_t)('0' + (value / 100u));
        out[1] = (uint8_t)('0' + ((value / 10u) % 10u));
        out[2] = (uint8_t)('0' + (value % 10u));
        return 3u;
    }
    out[0] = (uint8_t)('0' + (value / 10u));
    out[1] = (uint8_t)('0' + (value % 10u));
    return 2u;
}

/** Convert packed BCD byte `bcd` into two ASCII characters (`BCDDEC`). */
void dos_bcddec(const uint8_t bcd, uint8_t out[2]) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L287
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L385
    //
    // `BCDDEC` (`BCD2`) masks each nibble with `$0F` and ORs `$30`, preserving raw
    // `$3A..$3F` output if non-BCD nibbles are ever supplied.
    out[0] = (uint8_t)(0x30u | ((bcd >> 4u) & 0x0fu));
    out[1] = (uint8_t)(0x30u | (bcd & 0x0fu));
}

/** Format `00, OK,00,00` (with `,drive` on DOS 2.7) into `ERRBUF` (`OKERR`). */
void dos_okerr(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L303
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L402
    //
    // `OKERR` clears the error LED (`ERROFF`), loads `A = 0`, and falls into `ERRTS0`.
    dos_errts0(unit, DOS_ERR_OK);
}

/** Zero `track` and `sector`, then format `bcd_code` into `ERRBUF` (`ERRTS0`). */
void dos_errts0(dos_unit_t* const unit, const uint8_t bcd_code) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L307
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L405
    //
    // `ERRTS0` clears `TRACK` and `SECTOR` to `0` and falls into `ERRMSG`/`JERRMS`.
    unit->track = 0u;
    unit->sector = 0u;
    dos_errmsg(unit, bcd_code);
}

/** Format `bcd_code` with `unit->track`, `unit->sector`, and (on DOS 2.7) `unit->drvnum` into `ERRBUF` (`ERRMSG`). */
void dos_errmsg(dos_unit_t* const unit, const uint8_t bcd_code) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L312
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/erproc#L409
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L26
    //
    // `ERRMSG` (`JERRMS` on DOS 2.7) writes `<code>,<text>,<track>,<sector>` (plus
    // `,<drive>` on DOS 2.7) into `ERRBUF` (`$43DC`), primes `CHNDAT[ERRCHN]` with
    // the leading digit, sets `LSTCHR[ERRCHN]` to the final character's `$4300` offset,
    // and leaves `CB+2` (`buftab[15]`) at `ERRBUF + 1` with `CHNRDY[ERRCHN] = RDYTLK`.
    uint8_t* const errbuf = &unit->bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET];
    uint8_t y = 0u;

    // Write the 2-digit BCD status prefix and prime `CHNDAT[ERRCHN]` with its first digit.
    dos_bcddec(bcd_code, &errbuf[y]);
    y += 2u;
    errbuf[y++] = ',';
    unit->chndat[DOS_ERRCHN] = errbuf[0];

    // Append the expanded `ERRTAB` message text followed by `,track,sector` (and `,drive` on DOS 2.7).
    if (unit->model == DOS_MODEL_4040) {
        moverr_4040(bcd_code, 0u, errbuf, &y);
    } else {
        ermove_8250(bcd_code, errbuf, &y);
    }

    errbuf[y++] = ',';
    y = (uint8_t)(y + dos_hexdec(unit, unit->track, &errbuf[y]));
    errbuf[y++] = ',';
    y = (uint8_t)(y + dos_hexdec(unit, unit->sector, &errbuf[y]));

    if (unit->model == DOS_MODEL_4040) {
        // 4040 `HEXDEC` leaves `Y` one past the last sector digit, then `DEY` backs up onto it.
        --y;
    } else {
        errbuf[y++] = ',';
        errbuf[y] = (uint8_t)(0x30u | (unit->drvnum & 1u));
    }

    // Set `LSTCHR[ERRCHN]` to the `$4300` offset of the last formatted character and
    // advance `CB+2` (`buftab[15]`) to `ERRBUF + 1` because `ERRBUF[0]` is already in `CHNDAT`.
    unit->lstchr[DOS_ERRCHN] = (uint8_t)(DOS_ERRBUF_OFFSET + y);
    unit->status_len = (uint8_t)(y + 2u);
    unit->bufpage[DOS_ERR_PTR_SLOT] = DOS_CMD_BUF;
    unit->buftab[DOS_ERR_PTR_SLOT] = DOS_ERRBUF_OFFSET + 1u;
    unit->chnrdy[DOS_ERRCHN] = DOS_RDYTLK;
}

/** Expand 4040 `MOVERR` message or token `code` starting at `x` into `errbuf[*y]` (`erproc:MOVERR`). */
static void moverr_4040(const uint8_t code, size_t x, uint8_t* const errbuf, uint8_t* const y) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L142
    //
    // `MOVERR` scans `ERRTAB` from `x` for `code`, skips additional shared error numbers
    // until bit 7 marks the first character (`MER5`), and emits characters until bit 7
    // marks the last byte (`MER65`), recursively expanding `< $10` keyword tokens from
    // `ERRTOK` preceded by an implied ASCII space (`MER70`/`MER7`).
    while (x < count_of(errtab_4040) && errtab_4040[x] != code) {
        ++x;
    }
    if (x >= count_of(errtab_4040)) {
        return;
    }
    do {
        ++x;
    } while (x < count_of(errtab_4040) && (errtab_4040[x] & 0x80u) == 0u);
    vet(x < count_of(errtab_4040), "unterminated ERRTAB header at %zu", x);

    // Emit message body and recursively expand `< $10` keyword tokens.
    uint8_t ch = errtab_4040[x] & 0x7fu;
    for (;;) {
        if (ch < 0x10u) {
            errbuf[(*y)++] = ' ';
            moverr_4040(ch, ERRTOK_4040_OFFSET, errbuf, y);
        } else {
            errbuf[(*y)++] = ch;
        }
        ++x;
        vet(x < count_of(errtab_4040), "unterminated ERRTAB body at %zu", x);
        const uint8_t raw = errtab_4040[x];
        ch = raw & 0x7fu;
        if ((raw & 0x80u) != 0u) {
            if (ch < 0x10u) {
                errbuf[(*y)++] = ' ';
                moverr_4040(ch, ERRTOK_4040_OFFSET, errbuf, y);
            } else {
                errbuf[(*y)++] = ch;
            }
            return;
        }
    }
}
