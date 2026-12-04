// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: rename. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L5

// Declare local helpers used before their ROM-ordered definitions.
static void opirfl(dos_ctx_t* const ctx);
static void chkin(dos_ctx_t* const ctx);

/** Resume named/concat `COPY` after `LOOKUP` completes (`rename:COPY`). */
void dos_copy_named_after_lookup(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L5
    //
    // Detects self-concatenation (`F2CNT >= 3` with slot `0` and slot `1` resolving to
    // the same directory entry, rejecting `REL` and `PRG` with `64, FILE TYPE MISMATCH`
    // before moving `IRSA -> IWSA` and walking `APPEND`), or runs `CY` (`CHKIO -> OPNIWR -> ADDFIL`).
    dos_unit_t* const unit = ctx->unit;
    bool self_concat = false;
    if (unit->f2cnt >= 3u) {
        if (unit->model == DOS_MODEL_4040) {
            self_concat = unit->fildat[0] == unit->fildat[1] && unit->entsec[0] == unit->entsec[1] &&
                          unit->entind[0] == unit->entind[1];
        } else {
            self_concat = unit->fildrv[0] == unit->fildrv[1] && unit->entind[0] == unit->entind[1] &&
                          unit->entsec[0] == unit->entsec[1];
        }
    }

    if (self_concat) {
        chkin(ctx);
        unit->f2ptr = 1u;
        opirfl(ctx);
        const uint8_t ft = dos_typfil(unit);
        if (ft == DOS_RELTYP || ft == DOS_PRGTYP) {
            dos_cmderr(ctx, DOS_ERR_MISTYP);
        }
        unit->sa = DOS_IWSA;
        unit->lintab[DOS_IWSA] = unit->lintab[DOS_IRSA];
        unit->lintab[DOS_IRSA] = DOS_UNUSED;
        if (dos_append_start(ctx, true)) {
            return;
        }
        unit->f2ptr = 2u;
        unit->bulk.kind = DOS_BULK_COPY;
        unit->bulk.phase = 0u;
        unit->bulk.u.copy.is_cpydtd = false;
        dos_copy_work(ctx);
        return;
    }

    dos_chkio(ctx);
    unit->drvnum = unit->model == DOS_MODEL_4040 ? (unit->fildat[0] & 1u) : (unit->fildrv[0] & 1u);
    dos_opniwr(ctx);
    if (dos_addfil_start(ctx, DOS_ADDFIL_COPY, NULL)) {
        return;
    }
    dos_copy_after_addfil(ctx, false, NULL);
}

/** Execute named/concat `COPY` (`rename:COPY`). */
void dos_copy_named(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L4
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L5
    //
    // Starts `LOOKUP` across all destination and source names before entering `COP01..CY`.
    if (dos_lookup_sliced(ctx, DOS_SCAN_COPY_LOOKUP)) {
        return;
    }
    // `dos_lookup_sliced` always reads at least directory sector 1 (`SRCHST`) or unwinds via `CMDERR`.
    vet(ctx->sector_io_count != 0u, "COPY LOOKUP completed without sector I/O");
    ctx->unit->bulk.kind = DOS_BULK_COPY;
    ctx->unit->bulk.phase = 3u;
}

/** Start `COPY` / `CPYDTD` byte transfer after `ADDFIL` completes. */
void dos_copy_after_addfil(dos_ctx_t* const ctx, const bool is_cpydtd, const uint8_t saved_cpydtd[8]) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L46
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L44
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copyall#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall#L5
    //
    // Enters `CY10` (`LDX F1CNT / STX F2PTR`) after `ADDFIL` creates the target
    // directory entry, transferring bytes in bounded `DOS_SLICE_SECTORS` slices.
    dos_unit_t* const unit = ctx->unit;
    unit->f2ptr = unit->f1cnt;
    if (is_cpydtd && saved_cpydtd != NULL) {
        memcpy(unit->bulk.u.copy.saved, saved_cpydtd, 8u);
    }
    unit->bulk.u.copy.is_cpydtd = is_cpydtd;
    unit->bulk.kind = DOS_BULK_COPY;
    unit->bulk.phase = 0u;
    dos_copy_work(ctx);
}

/** Advance active `COPY` or `CPYDTD` byte-transfer loop (`rename:CY10..CY30`, `copyall:EXLP0..EXLP2`). */
void dos_copy_work(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L56
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L52
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/copyall#L23
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/copyall#L23
    //
    // `CY10..CY30` opens each source slot via `OPIRFL`, pre-extends DOS 2.7 `REL`
    // destinations via `CYEXT`, streams bytes via `GIBYTE -> PIBYTE` until `LRF` sets
    // (skipping the final `CR` dummy byte on `REL` files at `CY20..CY30`), closes `IWSA`
    // via `CLSCHN`, and either finishes (`ENDCMD`) or restores `EXLP0` to scan the next `CPYDTD` match.
    dos_unit_t* const unit = ctx->unit;
    if (unit->bulk.phase == 3u) {
        unit->bulk.kind = DOS_BULK_NONE;
        dos_copy_named_after_lookup(ctx);
        return;
    }
    const bool is_cpydtd = unit->bulk.u.copy.is_cpydtd;
    uint8_t sub_phase = unit->bulk.phase;

    for (;;) {
        if (sub_phase == 0u) {
            if (ctx->sector_io_count != 0u) {
                return;
            }
            opirfl(ctx);
            if (unit->model != DOS_MODEL_4040) {
                unit->sa = DOS_IRSA;
                (void)dos_fndrch(unit);
                if (dos_typfil(unit) == DOS_RELTYP && dos_cyext(ctx)) {
                    return;
                }
            }
            unit->eoiflg = DOS_EOISND;
            unit->bulk.visited[0] = 0u;
            sub_phase = 1u;
            unit->bulk.phase = sub_phase;
        }

        if (sub_phase == 1u) {
            while (ctx->sector_io_count < DOS_SLICE_SECTORS) {
                unit->sa = DOS_IRSA;
                (void)dos_fndrch(unit);
                const uint8_t before_act = dos_getact(unit);
                (void)dos_gibyte(ctx);
                if (dos_getact(unit) != before_act && ++unit->bulk.visited[0] > DOS_MAX_CHAIN_HOPS) {
                    // Safety guard for corrupt cyclic REL chains; SEQ/PRG/USR fill D82 (4133 sectors < 4200) with 72
                    // first.
                    dos_stall(ctx);
                }
                if (dos_tstflg(unit, DOS_LRF) != 0u) {
                    if (dos_typfil(unit) != DOS_RELTYP) {
                        dos_pibyte(ctx);
                        if (unit->bulk.kind == DOS_BULK_GROW_OR_SCAN) {
                            unit->bulk.u.scan.copy_at_eof = true;
                            return;
                        }
                    }
                    goto source_done;
                }
                dos_pibyte(ctx);
                if (unit->bulk.kind == DOS_BULK_GROW_OR_SCAN) {
                    unit->bulk.u.scan.copy_at_eof = false;
                    return;
                }
            }
            return;
        }

        if (sub_phase == 4u) {
            sub_phase = 1u;
            unit->bulk.phase = 1u;
            goto source_done;
        }

        vet(sub_phase == 2u, "invalid COPY sub_phase %u", sub_phase);
        goto close_dest;

    source_done:
        ++unit->f2ptr;
        if (unit->f2ptr < unit->f2cnt) {
            sub_phase = 0u;
            unit->bulk.phase = sub_phase;
            if (ctx->sector_io_count >= DOS_SLICE_SECTORS) {
                // Exact boundary yield when a concat source finishes on the `DOS_SLICE_SECTORS`-th I/O.
                return;
            }
            continue;
        }
        if (ctx->sector_io_count != 0u) {
            sub_phase = 2u;
            unit->bulk.phase = sub_phase;
            return;
        }

        // Close `IWSA` output file (`CY30: LDA #IWSA / STA SA / JMP CLSCHN`), honoring
        // sliced `@:` `DELFIL` if a self-concat target entry carried replacement bit `$20`.
        // Fallthrough with `sector_io_count == 0` occurs only when the final slice reads 0 sectors before `LRF`.
    close_dest:
        unit->sa = DOS_IWSA;
        if (dos_clschn(ctx, 8u)) {
            return;
        }

        if (!is_cpydtd) {
            unit->bulk.kind = DOS_BULK_NONE;
            dos_endcmd(ctx);
            return;
        }

        // `EXLP0..EXLP1`: restore saved scan registers and advance `FFRE` to the next source entry.
        unit->drvflg = unit->bulk.u.copy.saved[0];
        unit->delind = unit->bulk.u.copy.saved[1];
        unit->found = unit->bulk.u.copy.saved[2];
        unit->index = unit->bulk.u.copy.saved[3];
        unit->filcnt = unit->bulk.u.copy.saved[4];
        unit->lstbuf = unit->bulk.u.copy.saved[5];
        unit->filtbl[1] = unit->bulk.u.copy.saved[6];
        unit->dirsec = unit->bulk.u.copy.saved[7];
        unit->bulk.kind = DOS_BULK_NONE;
        dos_pups1(unit);
        if (dos_ffre_sliced(ctx, DOS_SCAN_CPYDTD_FFRE)) {
            return;
        }
        dos_cpydtd_prepare_entry(ctx);
        return;
    }
}

/** Open source entry `unit->f2ptr` on `IRSA` for `COPY` (`OPIRFL`). */
static void opirfl(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L82
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L83
    //
    // `OPIRFL` opens the source file's directory sector on `IRSA`, positions `DIRBUF`
    // at `ENTIND`, runs `OPREAD` (which replaces `IRSA` with the file's data channel),
    // and rewinds `BUFTAB` to `1` (`RELTYP`) or `2` (sequential) so the first `GIBYTE`
    // delivers byte `2` (`CHNDAT` already consumed byte `2` during `OPNRCH`/`OROW`).
    dos_unit_t* const unit = ctx->unit;
    const uint8_t x = unit->f2ptr;
    if (unit->model == DOS_MODEL_4040) {
        unit->drvnum = unit->fildat[x] & 1u;
        unit->track = 18u;
        unit->sector = unit->entsec[x] & 0x1fu;
        dos_opnird(ctx);
        dos_setpnt(unit, (uint8_t)((unit->entind[x] & 0xe0u) | 2u));
        unit->type = (unit->fildat[x] & 0x0eu) >> 1u;
    } else {
        unit->drvnum = unit->fildrv[x] & 1u;
        unit->track = unit->dirtrk;
        unit->sector = unit->entsec[x];
        dos_opnird(ctx);
        dos_setpnt(unit, unit->entind[x]);
        unit->type = unit->pattyp[x] & 0x07u;
    }
    unit->rec = 0u;
    dos_opread(ctx);
    const uint8_t rewind_off = dos_typfil(unit) == DOS_RELTYP ? 1u : 2u;
    dos_setpnt(unit, rewind_off);
}

/** Read one byte from `IRSA` (`17`) via `GCBYTE` (`GIBYTE`). */
uint8_t dos_gibyte(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L115
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L110
    //
    // `GIBYTE` sets `SA = IRSA` (`17`) and falls into `GCBYTE`.
    ctx->unit->sa = DOS_IRSA;
    return dos_gcbyte(ctx);
}

/** Read one byte on current `SA` via `GBYTE`, updating `DATA`, `EOIFLG`, and `LRF` (`GCBYTE`). */
uint8_t dos_gcbyte(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L118
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L113
    //
    // `GCBYTE` calls `GBYTE`, stores `DATA` and `EOIFLG = CHNRDY[LINDX] & EOISND`,
    // and latches `LRF` in `FILTYP` on non-REL channels when `EOIFLG == 0`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t val = dos_gbyte(ctx);
    unit->data = val;
    unit->eoiflg = unit->chnrdy[unit->lindx] & DOS_EOISND;
    if (unit->eoiflg == 0u && dos_typfil(unit) != DOS_RELTYP) {
        dos_setflg(unit, DOS_LRF);
    }
    return val;
}

/** Pre-extend destination `IWSA` `REL` file to source `IRSA` `SSEND` during DOS 2.7 `COPY` (`rename:CYEXT`). */
bool dos_cyext(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L127
    //
    // `CYEXT` captures `(GRPNUM, SSNUM, SSIND)` of source `IRSA` via `SSEND`, runs
    // `ADRELS` on destination `IWSA` with `RELPTR = 0`, restores the source endpoint,
    // and enters `ADDR1` directly without `FNDREL`.
    dos_unit_t* const unit = ctx->unit;
    dos_setdrn(unit);
    dos_ssend(ctx);
    const uint8_t src_grp = unit->grpnum;
    const uint8_t src_ssind = unit->ssind;
    const uint8_t src_ssnum = unit->ssnum;

    unit->sa = DOS_IWSA;
    (void)dos_fndwch(unit);
    dos_adrels(ctx);
    unit->relptr = 0u;
    unit->ssnum = src_ssnum;
    unit->ssind = src_ssind;
    if (dos_bigrel(unit)) {
        unit->grpnum = src_grp;
    }

    bool one_more = false;
    bool finish_tail = false;
    if (!dos_addr1_preflight(ctx, &one_more)) {
        return false;
    }
    // `dos_addr1_preflight` returned true, so `dos_addrel_loop` always writes at least one sector and yields.
    vet(dos_addrel_loop(ctx, &one_more, &finish_tail), "CYEXT ADDREL loop completed without sector I/O");

    dos_park_addrel(unit, DOS_REL_CALLER_CYEXT, one_more, finish_tail, DOS_IWSA, 0u, DOS_EOISND);
    return true;
}

/** Complete `RENAME` after `LOOKUP` resolves source and target slots (`RENAME`). */
void dos_rename_after_lookup(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L138
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L158
    //
    // Runs `CHKIO`, reads source directory sector `ENTSEC[1]` into `IRSA`'s active buffer
    // via `RDAB` + `WATJOB`, overwrites the 16-byte filename at `ENTIND[1] + 3` via `TRNAME`,
    // writes the sector back via `WRTOUT` + `WATJOB`, and completes via `ENDCMD`.
    dos_unit_t* const unit = ctx->unit;
    dos_chkio(ctx);
    unit->drvnum = unit->model == DOS_MODEL_4040 ? (unit->fildat[1] & 1u) : (unit->fildrv[1] & 1u);
    unit->track = unit->dirtrk;
    unit->sector = unit->model == DOS_MODEL_4040 ? (unit->entsec[1] & 0x1fu) : unit->entsec[1];
    dos_rdab(ctx);
    (void)dos_watjob(ctx, dos_getact(unit));

    const uint8_t name_off =
        unit->model == DOS_MODEL_4040 ? (uint8_t)((unit->entind[1] & 0xe0u) | 5u) : (uint8_t)(unit->entind[1] + 3u);
    dos_setpnt(unit, name_off);
    dos_trname(unit, 16u, unit->filtbl[0], dos_getact(unit));
    dos_wrtout(ctx);
    (void)dos_watjob(ctx, dos_getact(unit));
    dos_endcmd(ctx);
}

/** Execute `R` (`RENAME`) command (`RENAME`). */
void dos_rename(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L138
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L158
    //
    // `RENAME` resolves `ALLDRS`, forces slot `1` explicit (`& 1`), sets bit 7 on slot `0`
    // if its drive differed (`RN10`, checking both drives for collisions), and runs `LOOKUP`.
    dos_unit_t* const unit = ctx->unit;
    dos_alldrs(unit);
    if (unit->model == DOS_MODEL_4040) {
        const uint8_t d1 = unit->fildat[1] & 1u;
        unit->fildat[1] = d1;
        unit->fildat[0] = d1 == unit->fildat[0] ? d1 : (uint8_t)(d1 | 0x80u);
    } else {
        const uint8_t d1 = unit->fildrv[1] & 1u;
        unit->fildrv[1] = d1;
        unit->fildrv[0] = d1 == unit->fildrv[0] ? d1 : (uint8_t)(d1 | 0x80u);
    }

    if (dos_lookup_sliced(ctx, DOS_SCAN_RENAME_LOOKUP)) {
        return;
    }
    dos_rename_after_lookup(ctx);
}

/** Verify source files `f1cnt..f2cnt-1` exist and record `TYPE` from slot `1` (`CHKIN`). */
static void chkin(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L174
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L192
    //
    // `CHKIN` extracts `TYPE` from slot `1` and checks `FILTRK[F2CNT-1..F1CNT]`,
    // unwinding with `62, FILE NOT FOUND` if any source file was missing.
    dos_unit_t* const unit = ctx->unit;
    unit->type = unit->model == DOS_MODEL_4040 ? ((unit->fildat[1] & 0x0eu) >> 1u) : (unit->pattyp[1] & 0x07u);
    uint8_t x = unit->f2cnt;
    while (x > unit->f1cnt) {
        --x;
        const uint8_t trk = unit->model == DOS_MODEL_4040 ? (unit->filtrk[x] & 0x7fu) : unit->filtrk[x];
        if (trk == 0u) {
            dos_cmderr(ctx, DOS_ERR_FLNTFD);
        }
    }
}

/** Verify source files exist and destination files `0..f1cnt-1` do not exist (`CHKIO`). */
void dos_chkio(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rename#L192
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L207
    //
    // `CHKIO` runs `CHKIN` and then verifies `FILTRK[F1CNT-1..0] == 0`, unwinding
    // with `63, FILE EXISTS` if the destination name already exists.
    dos_unit_t* const unit = ctx->unit;
    chkin(ctx);
    for (int x = (int)unit->f1cnt - 1; x >= 0; --x) {
        const uint8_t trk = unit->model == DOS_MODEL_4040 ? (unit->filtrk[x] & 0x7fu) : unit->filtrk[x];
        if (trk != 0u) {
            dos_cmderr(ctx, DOS_ERR_FLEXST);
        }
    }
}
