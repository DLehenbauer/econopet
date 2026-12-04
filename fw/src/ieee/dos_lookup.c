// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: lookup. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L5

/** Optimal drive-search table (`SCHTBL` in `DOS_4040/lookup` and `DOS_8250/lookup`). */
static const uint8_t schtbl[15] = {
    0x00u, 0x80u, 0x41u, 0x01u, 0x01u, 0x01u, 0x01u, 0x81u, 0x81u, 0x81u, 0x81u, 0x42u, 0x42u, 0x42u, 0x42u,
};

/** Maximum directory-sector hops allowed per scan before declaring a corrupt cycle (`> 28 * 8`). */
#define DOS_MAX_DIR_HOPS 600u
// Declare local helpers used before their ROM-ordered definitions.
static dos_dir_result_t search_step(dos_ctx_t* const ctx, bool enter_at_sr10, const bool sliceable);

/** Compute optimal drive search mask (`SCHTBL`) and auto-initialize addressed drives (`OPTSCH`). */
void dos_optsch(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L5
    //
    // `OPTSCH` builds a 4-bit mask across `F2CNT` drive entries (explicit `0`/`1` in bits `0..1`,
    // defaulted `0`/`1` in bits `2..3`), decodes `DRVCNT` and initial `DRVNUM` from `SCHTBL-1,X`,
    // and runs auto-initialization (with the `4040-revision2` `lookup:48-49` `JSR TOGDRV`
    // overlay on 4040 and `74,DRIVE NOT READY` via `CMDERR` when no addressed drive responds on DOS 2.7).
    dos_unit_t* const unit = ctx->unit;
    unit->drvflg = 0u;
    uint8_t mask = 0u;
    uint8_t temp = 0u;

    // Accumulate explicit and defaulted drive bits across `F2CNT - 1..0` (`OS10..OS30`).
    for (int x = (int)unit->f2cnt;; --x) {
        mask |= temp;
        temp = 1u;
        if (x <= 0) {
            break;
        }
        const uint8_t fd = unit->model == DOS_MODEL_4040 ? unit->fildat[x - 1] : unit->fildrv[x - 1];
        if ((fd & 0x80u) != 0u) {
            temp <<= 2u;
        }
        if ((fd & 1u) != 0u) {
            temp <<= 1u;
        }
    }

    // Select `DRVCNT` and starting `DRVNUM` from `SCHTBL` (`OS30..OS40`).
    const uint8_t entry = schtbl[(mask & 0x0fu) == 0u ? 0u : (uint8_t)((mask & 0x0fu) - 1u)];
    unit->drvcnt = entry & 0x03u;
    if ((entry & 0x40u) != 0u) {
        const uint8_t fd0 = unit->model == DOS_MODEL_4040 ? unit->fildat[0] : unit->fildrv[0];
        unit->drvnum = fd0 & 1u;
    } else {
        unit->drvnum = (entry >> 7u) & 1u;
    }

    if (unit->model == DOS_MODEL_4040) {
        if (unit->autofg == 0u) {
            (void)dos_autoi(ctx);
            if (unit->drvcnt != 0u) {
                const uint8_t saved = unit->drvnum;
                dos_togdrv(unit);
                (void)dos_autoi(ctx);
                unit->drvnum = saved;
            }
        }
        return;
    }

    // DOS 2.7 `OS35..OS70`: probe active drives and unwind with `74,DRIVE NOT READY` if none responds.
    if (unit->drvcnt == 0u) {
        if (dos_autoi(ctx) != 0u) {
            dos_cmderr(ctx, DOS_ERR_NODRIV);
        }
        return;
    }
    if (dos_autoi(ctx) == 0u) {
        dos_togdrv(unit);
        const uint8_t peer = dos_autoi(ctx);
        dos_togdrv(unit);
        if (peer != 0u) {
            unit->drvcnt = 0u;
        }
        return;
    }
    dos_togdrv(unit);
    unit->drvcnt = 0u;
    if (dos_autoi(ctx) != 0u) {
        dos_cmderr(ctx, DOS_ERR_NODRIV);
    }
}

/** Shared inner engine for synchronous and sliced `LOOKUP` (`LK05..LK30`). */
dos_dir_result_t dos_lookup_run(dos_ctx_t* const ctx, dos_dir_result_t cur, const bool sliceable) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L67
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L78
    //
    // `LK20..LK30` re-runs `COMPAR` on the same directory entry whenever `ENTFND >= 0`
    // and `FOUND == 0` so identical source names (such as `C:OUT=A,A`) populate multiple
    // `FILTBL` slots. If a wildcard or duplicate causes `COMPAR` to match the highest
    // slot repeatedly without advancing `FOUND`, `LK25..LK26` spins forever on hardware
    // and yields stalled here via `dos_stall`.
    dos_unit_t* const unit = ctx->unit;
    for (;;) {
        if (cur == DOS_DIR_YIELD) {
            return DOS_DIR_YIELD;
        }
        if (cur == DOS_DIR_FOUND) {
            for (;;) {
                uint8_t compar_spins = 0u;
                for (;;) {
                    dos_compar(unit);
                    if (unit->found != 0u) {
                        return DOS_DIR_FOUND;
                    }
                    if ((unit->ent_fnd & 0x80u) != 0u) {
                        break;
                    }
                    if (++compar_spins > DOS_MXFILS) {
                        dos_stall(ctx);
                    }
                }
                cur = dos_search_internal(ctx, sliceable);
                if (cur == DOS_DIR_YIELD) {
                    unit->bulk.u.scan.need_srchst = false;
                    return DOS_DIR_YIELD;
                }
                if (cur == DOS_DIR_END) {
                    // `dos_compar` returns `DOS_DIR_FOUND` immediately whenever `found != 0`, and `dos_search_internal`
                    // never sets `found`.
                    vet(unit->found == 0u, "LOOKUP reached DIR_END with found=%u", unit->found);
                    break;
                }
            }
        }

        // `LK10..LK15`: toggle to the second drive when `DRVCNT > 0`.
        if (unit->drvcnt == 0u || (unit->drvcnt & 0x80u) != 0u) {
            unit->drvcnt = DOS_UNUSED;
            return DOS_DIR_END;
        }
        --unit->drvcnt;
        unit->drvflg = 1u;
        dos_togdrv(unit);
        unit->delind = 0u;
        if (sliceable && ctx->sector_io_count >= DOS_SLICE_SECTORS) {
            // Exact boundary yield when drive 0 ends at `DOS_SLICE_SECTORS` I/Os before toggling to drive 1 (`LOOKUP`).
            unit->bulk.u.scan.need_srchst = true;
            return DOS_DIR_YIELD;
        }
        cur = dos_srchst_internal(ctx, sliceable);
    }
}

/** Look up all filenames in `FILTBL[0..f2cnt)` across configured drives (`LOOKUP`). */
void dos_lookup(dos_ctx_t* const ctx) {
    // The host transaction path uses sliced scans instead. The synchronous
    // LOOKUP, FFST, FFRE, SRCHST, SRRE, and SEARCH entries are exercised by
    // the routine-level ROM differential tests in dos_fuzz_test.c.
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L67
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L78
    //
    // `LOOKUP` runs `OPTSCH`, clears `DELIND = 0`, starts `SRCHST`, and runs `LK05..LK30`.
    dos_unit_t* const unit = ctx->unit;
    dos_optsch(ctx);
    unit->delind = 0u;
    (void)dos_lookup_run(ctx, dos_srchst_internal(ctx, false), false);
}

/** Re-enter synchronous multi-match file scan at saved `(DIRSEC, INDEX)` (`FFRE`). */
void dos_ffre(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L100
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L110
    //
    // `FFRE` re-opens `(DIRTRK, DIRSEC)` via `SRRE` and enters `FF25`/`FF10`.
    (void)dos_fndfil_run(ctx, dos_srre_internal(ctx, false), false);
}

/** Start synchronous multi-match file scan across drives (`FFST`). */
void dos_ffst(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L109
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L119
    //
    // `FFST` clears `DELIND = 0`, runs `SRCHST` (clearing `FOUND = 0` when the directory
    // is completely empty so `FF10` still checks any second drive), and enters `FF25`/`FF10`.
    dos_unit_t* const unit = ctx->unit;
    unit->delind = 0u;
    const dos_dir_result_t cur = dos_srchst_internal(ctx, false);
    if (cur == DOS_DIR_END) {
        unit->found = 0u;
    }
    (void)dos_fndfil_run(ctx, cur, false);
}

/** Shared `FF10..FF40` engine for synchronous and sliced `FFST`, `FFRE`, and `FNDFIL`. */
dos_dir_result_t dos_fndfil_run(dos_ctx_t* const ctx, dos_dir_result_t cur, const bool sliceable) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L114
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L124
    //
    // `FF25..FF40` tests each directory entry with `COMPAR` and optional `TYPFLG` filter,
    // stopping early when `FOUND != 0` or toggling drives at `FF10..FF15` when `DRVCNT > 0`.
    dos_unit_t* const unit = ctx->unit;
    for (;;) {
        if (cur == DOS_DIR_YIELD) {
            return DOS_DIR_YIELD;
        }
        while (cur == DOS_DIR_FOUND) {
            dos_compar(unit);
            if ((unit->ent_fnd & 0x80u) == 0u) {
                const uint8_t m = unit->ent_fnd;
                if (unit->typflg == 0u) {
                    return DOS_DIR_FOUND;
                }
                const uint8_t actual_type =
                    unit->model == DOS_MODEL_4040 ? (unit->fildat[m] & 0x1eu) : (unit->pattyp[m] & 0x07u);
                if (actual_type == unit->typflg) {
                    return DOS_DIR_FOUND;
                }
            } else if (unit->found != 0u) {
                return DOS_DIR_END;
            }
            cur = dos_search_internal(ctx, sliceable);
            if (cur == DOS_DIR_YIELD) {
                unit->bulk.u.scan.need_srchst = false;
                return DOS_DIR_YIELD;
            }
        }

        // `FF10..FF15`: stop if all non-wildcard entries are resolved, else toggle drives if `DRVCNT > 0`.
        if (unit->found != 0u) {
            return DOS_DIR_END;
        }
        if (unit->drvcnt == 0u || (unit->drvcnt & 0x80u) != 0u) {
            unit->drvcnt = DOS_UNUSED;
            return DOS_DIR_END;
        }
        --unit->drvcnt;
        unit->drvflg = 1u;
        dos_togdrv(unit);
        unit->delind = 0u;
        if (sliceable && ctx->sector_io_count >= DOS_SLICE_SECTORS) {
            // Exact boundary yield when drive 0 ends at `DOS_SLICE_SECTORS` I/Os before toggling to drive 1 (`FNDFIL`).
            unit->bulk.u.scan.need_srchst = true;
            return DOS_DIR_YIELD;
        }
        cur = dos_srchst_internal(ctx, sliceable);
        if (cur == DOS_DIR_END) {
            unit->found = 0u;
        }
    }
}

/** Advance synchronous continuous file scan on open `IRSA` channel (`FNDFIL`). */
void dos_fndfil(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L120
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L130
    //
    // `FNDFIL` advances on open `IRSA` via `SEARCH` and enters `FF25`/`FF10`.
    (void)dos_fndfil_run(ctx, dos_search_internal(ctx, false), false);
}

/** Compare current 30-byte directory entry at `DIRBUF` against stream patterns (`COMPAR`). */
void dos_compar(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L141
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L151
    //
    // `COMPAR` checks drive compatibility (`CP10`), matches `*`, `?` (excluding `$A0` padding),
    // and trailing `$A0` padding against `DIRBUF[3..18]` (`CP20..CP34`), populates the matched
    // slot's directory coordinates, type/lock/unclosed flags, first sector, and `REC` (`CP40..CP50`),
    // and falls straight into `CMPCHK` to refresh `FOUND`.
    unit->ent_fnd = DOS_UNUSED;
    unit->patflg = 0u;
    if (!dos_cmpchk(unit)) {
        return;
    }

    const uint8_t* const dirent = &unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
    do {
        const uint8_t slot = unit->f2ptr;
        const uint8_t fd = unit->model == DOS_MODEL_4040 ? unit->fildat[slot] : unit->fildrv[slot];
        const uint8_t diff = unit->drvnum ^ fd;
        if ((diff & 1u) != 0u) {
            if ((diff & 0x80u) == 0u || unit->drvcnt == 2u) {
                continue;
            }
        }

        // Compare `CMDBUF[start..limit)` against `dirent[3..18]` (`CP20..CP34`).
        uint8_t x = unit->filtbl[slot];
        dos_fndlmt(unit, x);
        uint8_t y = 3u;
        bool matched = true;
        while (x < unit->limit) {
            const uint8_t pat = unit->bufs[DOS_CMD_BUF][x];
            if (pat == '*') {
                goto match_found;
            }
            const uint8_t dch = dirent[y];
            if (pat != dch) {
                if (pat != '?' || dch == DISKIMAGE_FILENAME_PADDING) {
                    matched = false;
                    break;
                }
            }
            ++x;
            ++y;
        }
        if (!matched) {
            continue;
        }
        if (y < 19u && dirent[y] != DISKIMAGE_FILENAME_PADDING) {
            continue;
        }

        // Populate `FILENT`/`FILDAT`/`FILTRK` (4040) or `ENTSEC`/`ENTIND`/`PATTYP`/`FILDRV`/`FILTRK` (DOS 2.7).
    match_found:
        unit->ent_fnd = slot;
        const uint8_t raw_type = dirent[0];
        if (unit->model == DOS_MODEL_4040) {
            const uint8_t pat_bit = unit->filtrk[slot] & 0x80u;
            unit->patflg = pat_bit;
            unit->entind[slot] = unit->index & 0xe0u;
            unit->entsec[slot] = unit->sector;
            uint8_t t = (uint8_t)((raw_type << 1u) & 0x1eu);
            if ((raw_type & 0x80u) == 0u) {
                t |= 0x20u;
            }
            t |= raw_type & 0x40u;
            unit->fildat[slot] = (uint8_t)((unit->fildat[slot] & 0x80u) | (unit->drvnum & 1u) | t);
            unit->filtrk[slot] = (uint8_t)(pat_bit | dirent[1]);
        } else {
            const uint8_t pat_bit = unit->pattyp[slot] & 0x80u;
            unit->patflg = pat_bit;
            unit->entind[slot] = unit->index;
            unit->entsec[slot] = unit->sector;
            uint8_t t = raw_type & (uint8_t)~0x20u;
            if ((t & 0x80u) == 0u) {
                t |= 0x20u;
            }
            t = (uint8_t)((t & 0x27u) | (raw_type & 0x40u));
            unit->pattyp[slot] = (uint8_t)(pat_bit | t);
            unit->fildrv[slot] = (uint8_t)((unit->fildrv[slot] & 0x80u) | (unit->drvnum & 1u));
            unit->filtrk[slot] = dirent[1];
        }
        unit->filsec[slot] = dirent[2];
        if (unit->rec == 0u) {
            unit->rec = dirent[21];
        }
        (void)dos_cmpchk(unit);
        return;
    } while (dos_cc10(unit));
}

/** Scan `FILTRK`/`PATTYP` from `F2CNT - 1` down to `0` for unresolved or wildcard entries (`CMPCHK`). */
bool dos_cmpchk(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L242
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L254
    //
    // `CMPCHK` presets `FOUND = $FF` and `F2PTR = F2CNT` before falling into `CC10`.
    unit->found = 0xffu;
    unit->f2ptr = unit->f2cnt;
    return dos_cc10(unit);
}

/** Continue `CMPCHK` downward from current `F2PTR`, returning true when an unfound/wildcard slot exists (`CC10`). */
bool dos_cc10(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L247
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L259
    //
    // `CC10` steps `F2PTR` downward and clears `FOUND = 0` (`Z = 1` in ROM) on the first
    // slot that either carries wildcard bit 7 (`FILTRK,X` on 4040, `PATTYP,X` on DOS 2.7)
    // or still has `FILTRK,X == 0`.
    while (unit->f2ptr > 0u) {
        --unit->f2ptr;
        const uint8_t x = unit->f2ptr;
        if (unit->model == DOS_MODEL_4040) {
            if ((unit->filtrk[x] & 0x80u) != 0u || unit->filtrk[x] == 0u) {
                unit->found = 0u;
                return true;
            }
        } else {
            if ((unit->pattyp[x] & 0x80u) != 0u || unit->filtrk[x] == 0u) {
                unit->found = 0u;
                return true;
            }
        }
    }
    return false;
}

/** Open `(DIRTRK, 1)` on `IRSA` and run `search_step` (`SRCHST`). */
dos_dir_result_t dos_srchst_internal(dos_ctx_t* const ctx, const bool sliceable) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L267
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L280
    //
    // `SRCHST` calls `AUTOI` on DOS 2.7, clears `DELSEC = 0` and `ENTFND = $FF`, opens
    // `(DIRTRK, 1)` on `IRSA` with `LSTBUF = 1`, and enters `SR10`.
    dos_unit_t* const unit = ctx->unit;
    if (unit->model != DOS_MODEL_4040) {
        (void)dos_autoi(ctx);
    }
    unit->dir_hops = 0u;
    unit->delsec = 0u;
    unit->ent_fnd = DOS_UNUSED;
    unit->track = unit->dirtrk;
    unit->sector = 1u;
    unit->lstbuf = 1u;
    dos_opnird(ctx);
    return search_step(ctx, true, sliceable);
}

/** Start synchronous directory scan on `(DIRTRK, 1)` (`SRCHST`). */
bool dos_srchst(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L267
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L280
    //
    // Synchronous `SRCHST` entry returning `Z == 0` (`true`) when an entry is found.
    return dos_srchst_internal(ctx, false) == DOS_DIR_FOUND;
}

/** Shared inner loop `SR10..SR50` for `SRCHST`, `SRRE`, and `SEARCH`. */
static dos_dir_result_t search_step(dos_ctx_t* const ctx, bool enter_at_sr10, const bool sliceable) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L279
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L294
    //
    // `SR10..SR50` walks 8 directory entries per sector (`FILCNT = 7..0`), latching the
    // first deleted slot into `(DELSEC, DELIND)` and returning either valid entries
    // (`DELIND != 1`) or the first deleted slot (`DELIND == 1` at entry). Yields
    // `DOS_DIR_YIELD` at `SR40` before `NXTBUF` when `sliceable` hits `DOS_SLICE_SECTORS`.
    dos_unit_t* const unit = ctx->unit;
    for (;;) {
        if (enter_at_sr10) {
            if (unit->lstbuf == 0u) {
                return DOS_DIR_END;
            }
            if (++unit->dir_hops > DOS_MAX_DIR_HOPS) {
                dos_stall(ctx);
            }
            unit->filcnt = 7u;
            unit->lstbuf = dos_drdbyt(unit, 0u);
        }

        // `SR20`: inspect current 30-byte entry starting at `BUFTAB[active]` (`2, 34, ..., 226`).
        (void)dos_getpnt(unit);
        --unit->filcnt;
        const uint8_t ftype = unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
        if (ftype != 0u) {
            if (unit->delind != 1u) {
                unit->index = unit->dirbuf_off;
                dos_curblk(unit);
                unit->dirsec = unit->sector;
                return DOS_DIR_FOUND;
            }
        } else if (unit->delsec == 0u) {
            dos_curblk(unit);
            unit->delsec = unit->sector;
            const uint8_t want_deleted = unit->delind;
            unit->delind = unit->dirbuf_off;
            if (want_deleted != 0u) {
                return DOS_DIR_FOUND;
            }
        }

        // `SEARCH`: step +32 bytes within the current sector or follow link via `NXTBUF`.
        unit->ent_fnd = DOS_UNUSED;
        if ((unit->filcnt & 0x80u) == 0u) {
            dos_incptr(unit, 32u);
            enter_at_sr10 = false;
        } else {
            if (sliceable && ctx->sector_io_count >= DOS_SLICE_SECTORS) {
                return DOS_DIR_YIELD;
            }
            (void)dos_nxtbuf(ctx);
            enter_at_sr10 = true;
        }
    }
}

/** Re-open `(DIRTRK, DIRSEC)` at `INDEX` and advance (`SRRE`). */
dos_dir_result_t dos_srre_internal(dos_ctx_t* const ctx, const bool sliceable) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L312
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L327
    //
    // `SRRE` re-opens `(DIRTRK, DIRSEC)` via `OPNIRD`, restores `BUFTAB = INDEX` via
    // `SETPNT`, and falls into `SEARCH` (retaining `FILCNT` and `LSTBUF` from the prior hit).
    dos_unit_t* const unit = ctx->unit;
    if (++unit->dir_hops > DOS_MAX_DIR_HOPS) {
        dos_stall(ctx);
    }
    unit->track = unit->dirtrk;
    unit->sector = unit->dirsec;
    dos_opnird(ctx);
    dos_setpnt(unit, unit->index);
    return dos_search_internal(ctx, sliceable);
}

/** Re-enter synchronous directory scan at `(DIRTRK, DIRSEC)` offset `INDEX` (`SRRE`). */
bool dos_srre(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L312
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L327
    //
    // Synchronous `SRRE` entry returning `Z == 0` (`true`) when an entry is found.
    return dos_srre_internal(ctx, false) == DOS_DIR_FOUND;
}

/** Advance from current entry on open `IRSA` (`SEARCH`). */
dos_dir_result_t dos_search_internal(dos_ctx_t* const ctx, const bool sliceable) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L320
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L335
    //
    // `SEARCH` clears `ENTFND = $FF` and advances `+32` bytes (`SR20`) or calls `NXTBUF` (`SR10`).
    dos_unit_t* const unit = ctx->unit;
    unit->sa = DOS_IRSA;
    (void)dos_fndrch(unit);
    unit->ent_fnd = DOS_UNUSED;
    if ((unit->filcnt & 0x80u) == 0u) {
        dos_incptr(unit, 32u);
        return search_step(ctx, false, sliceable);
    }
    if (sliceable && ctx->sector_io_count >= DOS_SLICE_SECTORS) {
        return DOS_DIR_YIELD;
    }
    (void)dos_nxtbuf(ctx);
    return search_step(ctx, true, sliceable);
}

/** Advance synchronous directory scan from current slot on open `IRSA` (`SEARCH`). */
bool dos_search(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L320
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L335
    //
    // Synchronous `SEARCH` entry returning `Z == 0` (`true`) when an entry is found.
    return dos_search_internal(ctx, false) == DOS_DIR_FOUND;
}

/** Run auto-initialization on `unit->drvnum` (`AUTOIT` on 4040, `JAUTOI` on DOS 2.7). */
uint8_t dos_autoi(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/autoit#L14
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L352
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L22
    //
    // 4040 `AUTOIT` (with the `4040-revision2` `autoit:26-28` `JSR TOGDRV` overlay) probes
    // `INITSU` with `JOBRTN = $FF`, switches to the peer drive when `DRVCNT != 0` and the
    // first slot returns `3` (`NO_SYNC`), and re-runs `INITDR` when `DSKID` changed.
    // DOS 2.7 `JAUTOI` (`romtbl:AUTOI`) shifts `WPSW[drv]`: when bit 0 was set, it probes
    // `ITRIAL`, records `NODRV[drv] = $FF` on codes `2`/`3` or runs `INITDR`, and returns `NODRV[drv]`.
    dos_unit_t* const unit = ctx->unit;
    if (unit->autofg != 0u) {
        return unit->model == DOS_MODEL_4040 ? 0u : unit->nodrv[unit->drvnum & 1u];
    }

    if (unit->model == DOS_MODEL_4040) {
        for (;;) {
            const uint8_t drv = unit->drvnum & 1u;
            unit->jobrtn = 0xffu;
            const uint8_t status = dos_seek_dir_header(ctx);
            if (status == DOS_CTL_NO_SYNC) {
                if (unit->drvcnt != 0u) {
                    unit->drvcnt = 0u;
                    dos_togdrv(unit);
                    continue;
                }
                dos_error(ctx, status, unit->jobnum);
            }
            if (status >= 2u) {
                // Non-NO_SYNC controller error (`23,READ ERROR`) during 4040 `AUTOIT` `SEEK`;
                // differential tests inject media read faults on data/BAM jobs rather than `AUTOIT` probe.
                dos_error(ctx, status, unit->jobnum);
            }

            // Re-run `INITDR` if the 2-byte disk ID or host media generation changed.
            bool changed = unit->hdr_id[unit->jobnum][0] != unit->dskid[drv][0] ||
                           unit->hdr_id[unit->jobnum][1] != unit->dskid[drv][1];
            if (!changed && ctx->media != NULL) {
                dos_media_ref_t ref;
                if (dos_media_reference(ctx->media, ctx->unit_index, drv, &ref) == DOS_MEDIA_OK &&
                    unit->slot_ref[drv].identity != ref.identity) {
                    changed = true;
                }
            }
            if (!changed) {
                dos_seth(unit, unit->jobnum);
                return 0u;
            }
            dos_initdr(ctx);
            return 0u;
        }
    }

    // DOS 2.7 `JAUTOI`: latch `WPSW[drv] = 1` on a host media change before shifting `WPSW[drv]`.
    const uint8_t drv = unit->drvnum & 1u;
    dos_sync_wpsw(unit, ctx->media, ctx->unit_index, drv);
    const bool check_switch = (unit->wpsw[drv] & 1u) != 0u;
    unit->wpsw[drv] >>= 1u;
    if (check_switch) {
        unit->jobrtn = 0xffu;
        const uint8_t status = dos_seek_dir_header(ctx);
        if (status == DOS_CTL_NO_HEADER || status == DOS_CTL_NO_SYNC) {
            unit->nodrv[drv] = 0xffu;
        } else {
            unit->nodrv[drv] = 0u;
            dos_initdr(ctx);
        }
    }
    return unit->nodrv[drv];
}
