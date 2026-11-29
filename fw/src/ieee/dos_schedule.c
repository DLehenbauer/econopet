// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// Host cooperative scheduling and bounded ROM continuation dispatch.

/** Advance active command bulk continuation (`FORMAT`, `DUPLICATE`, `COPY`, `CHAIN`) by one slice. */
void dos_commands_work(dos_ctx_t* const ctx) {
    // Cooperative command-slice router resumed from `dos_work_slice`.
    dos_unit_t* const unit = ctx->unit;
    switch ((dos_bulk_kind_t)unit->bulk.kind) {
    case DOS_BULK_FORMAT:
        dos_format_work(ctx);
        return;
    case DOS_BULK_DUPLICATE:
        dos_duplicate_work(ctx);
        return;
    case DOS_BULK_COPY:
        dos_copy_work(ctx);
        return;
    case DOS_BULK_CHAIN: {
        const uint8_t phase = unit->bulk.phase;
        const uint8_t base_phase = phase & 0x7fu;
        if (base_phase == CHAIN_SCRATCH_SIDE || base_phase == CHAIN_SCRATCH_DATA) {
            if (dos_delfil_step(ctx)) {
                return;
            }
            unit->bulk.kind = DOS_BULK_NONE;
            dos_scratch_loop(ctx, base_phase == CHAIN_SCRATCH_SIDE, base_phase == CHAIN_SCRATCH_DATA);
            return;
        }
        if (base_phase == CHAIN_VALIDATE_SIDE || base_phase == CHAIN_VALIDATE_DATA ||
            base_phase == CHAIN_VALIDATE_DIR) {
            if ((phase & 0x80u) != 0u) {
                dos_opnird(ctx);
                unit->bulk.visited[0] = 1u;
                unit->bulk.phase = base_phase;
            }
            if (dos_validate_chain_step(ctx)) {
                return;
            }
            unit->bulk.kind = DOS_BULK_NONE;
            if (base_phase == CHAIN_VALIDATE_SIDE) {
                dos_validate_loop(ctx, true, true, false);
            } else if (base_phase == CHAIN_VALIDATE_DATA) {
                dos_validate_loop(ctx, true, false, true);
            } else if (ctx->sector_io_count != 0u) {
                unit->bulk.kind = DOS_BULK_CHAIN;
                unit->bulk.phase = CHAIN_VALIDATE_WRITE_BAM;
            } else {
                if (unit->model == DOS_MODEL_4040) {
                    dos_mo10(ctx, unit->drvnum);
                } else {
                    dos_wtmaps_dos27(ctx);
                }
                dos_endcmd(ctx);
            }
            return;
        }
        if (phase == CHAIN_VALIDATE_WRITE_BAM) {
            unit->bulk.kind = DOS_BULK_NONE;
            if (unit->model == DOS_MODEL_4040) {
                dos_mo10(ctx, unit->drvnum);
            } else {
                dos_wtmaps_dos27(ctx);
            }
            dos_endcmd(ctx);
            return;
        }
        vet(false, "unexpected DOS_BULK_CHAIN phase %u", phase);
        return;
    }
    default:
        vet(false, "unexpected dos_commands_work kind %u", unit->bulk.kind);
    }
}

/** Resume a command tail after its sliced directory scan (`DOS_BULK_GROW_OR_SCAN`) completes. */
void dos_commands_after_scan(dos_ctx_t* const ctx, const dos_scan_phase_t phase, const dos_dir_result_t scan_res) {
    // Dispatches completed sliced directory scans back to `RENAME`, `SCRATCH`, `COPY`, `CPYDTD`, or `VALIDATE`.
    dos_unit_t* const unit = ctx->unit;
    switch (phase) {
    case DOS_SCAN_RENAME_LOOKUP:
        dos_rename_after_lookup(ctx);
        return;
    case DOS_SCAN_SCRATCH_FFST:
    case DOS_SCAN_SCRATCH_FFRE:
        dos_scratch_loop(ctx, false, false);
        return;
    case DOS_SCAN_COPY_LOOKUP:
        if (ctx->sector_io_count != 0u) {
            unit->bulk.kind = DOS_BULK_COPY;
            unit->bulk.phase = 3u;
            return;
        }
        dos_copy_named_after_lookup(ctx);
        return;
    case DOS_SCAN_CPYDTD_FFST:
    case DOS_SCAN_CPYDTD_FFRE:
        dos_cpydtd_prepare_entry(ctx);
        return;
    case DOS_SCAN_CPYDTD_LOOKUP: {
        uint8_t saved_scan[8];
        memcpy(saved_scan, unit->bulk.u.scan.saved_cpydtd, sizeof(saved_scan));
        dos_cpydtd_after_lookup(ctx, saved_scan);
        return;
    }
    case DOS_SCAN_VALIDATE_SRCHST:
    case DOS_SCAN_VALIDATE_SRRE:
        dos_validate_loop(ctx, scan_res == DOS_DIR_FOUND, false, false);
        return;
    default:
        vet(false, "unexpected scan completion phase %u", phase);
    }
}

/** Resume `COPY` / `CPYDTD` byte transfer after a sliced `CYEXT` or `PIBYTE` `ADDREL` finishes. */
void dos_copy_resume_after_rel(dos_ctx_t* const ctx, const bool from_cyext, const bool at_eof) {
    // Restores `DOS_BULK_COPY` state from `bulk.u.scan` after `ADDREL` finishes extending `IWSA`.
    dos_unit_t* const unit = ctx->unit;
    const bool is_cpydtd = unit->bulk.u.scan.is_cpydtd;
    uint8_t saved_scan[8];
    memcpy(saved_scan, unit->bulk.u.scan.saved_cpydtd, sizeof(saved_scan));

    unit->bulk.kind = DOS_BULK_COPY;
    unit->bulk.u.copy.is_cpydtd = is_cpydtd;
    memcpy(unit->bulk.u.copy.saved, saved_scan, sizeof(saved_scan));

    if (from_cyext) {
        unit->eoiflg = DOS_EOISND;
        unit->bulk.visited[0] = 0u;
        unit->bulk.phase = 1u;
    } else {
        unit->bulk.phase = at_eof ? 4u : 1u;
    }
    dos_copy_work(ctx);
}

/** Arm `DOS_BULK_GROW_OR_SCAN` when a sliced directory scan yields. */
static bool arm_scan_yield(dos_unit_t* const unit, const dos_scan_phase_t phase, const dos_dir_result_t res) {
    // Cooperative host continuation helper for multi-sector directory scans.
    if (res != DOS_DIR_YIELD) {
        return false;
    }
    unit->bulk.kind = DOS_BULK_GROW_OR_SCAN;
    unit->bulk.phase = (uint8_t)phase;
    return true;
}

/** Start sliced `SRCHST` scan, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_srchst_sliced(dos_ctx_t* const ctx, const dos_scan_phase_t phase, bool* const found_out) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L267
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L280
    //
    // Runs `SRCHST`, yielding into `DOS_BULK_GROW_OR_SCAN` when `DOS_SLICE_SECTORS` is reached.
    dos_unit_t* const unit = ctx->unit;
    unit->bulk.u.scan.need_srchst = false;
    unit->bulk.u.scan.need_srre = false;
    if (ctx->sector_io_count >= DOS_SLICE_SECTORS) {
        unit->bulk.u.scan.need_srchst = true;
        return arm_scan_yield(unit, phase, DOS_DIR_YIELD);
    }
    const dos_dir_result_t res = dos_srchst_internal(ctx, true);
    if (arm_scan_yield(unit, phase, res)) {
        return true;
    }
    *found_out = res == DOS_DIR_FOUND;
    return false;
}

/** Start sliced `SRRE` scan, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_srre_sliced(dos_ctx_t* const ctx, const dos_scan_phase_t phase, bool* const found_out) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L312
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L327
    //
    // Runs `SRRE`, yielding into `DOS_BULK_GROW_OR_SCAN` when `DOS_SLICE_SECTORS` is reached.
    dos_unit_t* const unit = ctx->unit;
    unit->bulk.u.scan.need_srchst = false;
    unit->bulk.u.scan.need_srre = false;
    if (ctx->sector_io_count > DOS_SLICE_SECTORS - 2u) {
        unit->bulk.u.scan.need_srre = true;
        return arm_scan_yield(unit, phase, DOS_DIR_YIELD);
    }
    const dos_dir_result_t res = dos_srre_internal(ctx, true);
    if (arm_scan_yield(unit, phase, res)) {
        return true;
    }
    *found_out = res == DOS_DIR_FOUND;
    return false;
}

/** Start sliced `SEARCH` scan on open `IRSA`, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_search_sliced(dos_ctx_t* const ctx, const dos_scan_phase_t phase, bool* const found_out) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L320
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L335
    //
    // Runs `SEARCH` on open `IRSA` (`AF10` in `ADDFIL`), yielding into
    // `DOS_BULK_GROW_OR_SCAN` when `NXTBUF` reaches `DOS_SLICE_SECTORS`.
    dos_unit_t* const unit = ctx->unit;
    unit->bulk.u.scan.need_srchst = false;
    unit->bulk.u.scan.need_srre = false;
    const dos_dir_result_t res = dos_search_internal(ctx, true);
    if (arm_scan_yield(unit, phase, res)) {
        return true;
    }
    *found_out = res == DOS_DIR_FOUND;
    return false;
}

/** Start sliced `LOOKUP` across drives, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_lookup_sliced(dos_ctx_t* const ctx, const dos_scan_phase_t phase) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L67
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L78
    //
    // Runs `LOOKUP` (`OPTSCH -> SRCHST -> LK20..LK30`), resetting the slice counter after
    // `OPTSCH` so initial `OPNIRD` double-buffering runs before the first yield check.
    dos_unit_t* const unit = ctx->unit;
    dos_optsch(ctx);
    ctx->sector_io_count = 0u;
    unit->delind = 0u;
    unit->bulk.u.scan.need_srchst = false;
    unit->bulk.u.scan.need_srre = false;
    return arm_scan_yield(unit, phase, dos_lookup_run(ctx, dos_srchst_internal(ctx, true), true));
}

/** Start sliced `FFST` across drives, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_ffst_sliced(dos_ctx_t* const ctx, const dos_scan_phase_t phase) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L109
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L119
    //
    // Runs `FFST`, yielding into `DOS_BULK_GROW_OR_SCAN` when `DOS_SLICE_SECTORS` is reached.
    dos_unit_t* const unit = ctx->unit;
    ctx->sector_io_count = 0u;
    unit->delind = 0u;
    unit->bulk.u.scan.need_srchst = false;
    unit->bulk.u.scan.need_srre = false;
    const dos_dir_result_t cur = dos_srchst_internal(ctx, true);
    if (cur == DOS_DIR_END) {
        unit->found = 0u;
    }
    return arm_scan_yield(unit, phase, dos_fndfil_run(ctx, cur, true));
}

/** Start sliced `FFRE` across drives, yielding `true` into `DOS_BULK_GROW_OR_SCAN` if budget is reached. */
bool dos_ffre_sliced(dos_ctx_t* const ctx, const dos_scan_phase_t phase) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L100
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L110
    //
    // Runs `FFRE`, yielding into `DOS_BULK_GROW_OR_SCAN` when `DOS_SLICE_SECTORS` is reached.
    dos_unit_t* const unit = ctx->unit;
    unit->bulk.u.scan.need_srchst = false;
    unit->bulk.u.scan.need_srre = false;
    // SRRE reopens a double-buffered directory reader before SEARCH checks its budget.
    if (ctx->sector_io_count > DOS_SLICE_SECTORS - 2u) {
        unit->bulk.u.scan.need_srre = true;
        return arm_scan_yield(unit, phase, DOS_DIR_YIELD);
    }
    return arm_scan_yield(unit, phase, dos_fndfil_run(ctx, dos_srre_internal(ctx, true), true));
}

/** Advance an active sliced `LOOKUP` / `FFST` / `FFRE` / `SRCHST` / `SRRE` by up to `DOS_SLICE_SECTORS`. */
dos_dir_result_t dos_scan_step(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/lookup#L67
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/lookup#L78
    //
    // Resumes a yielded directory scan (pending `SRCHST`/`SRRE`, else `SEARCH`
    // on open `IRSA`) and dispatches to raw `SRCHST`/`SEARCH` (`VALIDATE`,
    // `ADDFIL`), `LOOKUP` (`LK05..LK30`), or `FNDFIL` (`FF25..FF40`).
    dos_unit_t* const unit = ctx->unit;
    const dos_scan_phase_t phase = (dos_scan_phase_t)unit->bulk.phase;
    const bool start_fresh = unit->bulk.u.scan.need_srchst;
    const bool reread = unit->bulk.u.scan.need_srre;
    unit->bulk.u.scan.need_srchst = false;
    unit->bulk.u.scan.need_srre = false;

    dos_dir_result_t cur = start_fresh ? dos_srchst_internal(ctx, true)
                           : reread    ? dos_srre_internal(ctx, true)
                                       : dos_search_internal(ctx, true);
    if (phase == DOS_SCAN_VALIDATE_SRCHST || phase == DOS_SCAN_VALIDATE_SRRE || phase == DOS_SCAN_ADDFIL) {
        return cur;
    }
    if (phase == DOS_SCAN_RENAME_LOOKUP || phase == DOS_SCAN_COPY_LOOKUP || phase == DOS_SCAN_CPYDTD_LOOKUP) {
        return dos_lookup_run(ctx, cur, true);
    }
    if (start_fresh && cur == DOS_DIR_END) {
        unit->found = 0u;
    }
    return dos_fndfil_run(ctx, cur, true);
}

/** Resume a sliced `@:` `CLSDIR` `DELFIL` initiated from `CLOSE` or `CLSALL` (`DOS_BULK_CHAIN`). */
void dos_resume_close_delfil(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/close#L180
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/close#L144
    //
    // Continues `DELFIL`, completes `CLSD6 -> MAPOUT -> FRECHN`, and finishes either single-SA
    // `CLOSE` (`phase == 3`) or remaining `CLSALL` secondary addresses (`phase == 4`).
    dos_unit_t* const unit = ctx->unit;
    if (dos_delfil_step(ctx)) {
        return;
    }
    const uint8_t phase = unit->bulk.phase;
    const uint8_t dir_buf = unit->bulk.u.chain.dir_buf;
    const uint8_t saved_sa = unit->bulk.u.chain.saved_sa;
    unit->index = unit->bulk.u.chain.dir_index;
    unit->drvnum = unit->bulk.u.chain.drive;
    const uint8_t outer_sa = unit->bulk.u.chain.outer_sa;
    unit->bulk.kind = DOS_BULK_NONE;

    dos_clsdir_finish(ctx, dir_buf, saved_sa);
    dos_mapout(ctx);
    dos_frechn(unit);

    if (phase == 3u) {
        unit->sa = outer_sa;
        if (outer_sa < 2u) {
            dos_freich(unit);
        } else {
            dos_endcmd(ctx);
        }
    } else if (phase == 4u) {
        for (int sa = (int)outer_sa - 1; sa >= 0; --sa) {
            unit->sa = (uint8_t)sa;
            if (dos_clschn(ctx, 4u)) {
                unit->bulk.u.chain.outer_sa = (uint8_t)sa;
                return;
            }
        }
        dos_endcmd(ctx);
    }
}

/** Return true while a runnable cooperative bulk slice (`bulk.kind != NONE`) is pending. */
bool dos_work_pending(const dos_unit_t* const unit) {
    // Host cooperative scheduling predicate (false when idle or parked in a native stall).
    return unit->bulk.kind != DOS_BULK_NONE;
}

/** Advance one bounded `<= DOS_SLICE_SECTORS` cooperative work slice on `unit`. */
void dos_work_slice(dos_unit_t* const unit, dos_media_bank_t* const media, const unsigned int unit_index) {
    // Cooperative host slice dispatcher arming `cmderr_env` around one bounded sector-I/O
    // budget and running `IDLE` housekeeping once all slices complete.
    if (unit->stalled || unit->bulk.kind == DOS_BULK_NONE) {
        return;
    }

    dos_ctx_t ctx = {.unit = unit, .media = media, .unit_index = unit_index, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) == 0) {
        if (unit->bulk.kind == DOS_BULK_GROW_OR_SCAN) {
            const dos_scan_phase_t phase = (dos_scan_phase_t)unit->bulk.phase;
            if (phase == DOS_SCAN_APPEND_OPEN || phase == DOS_SCAN_APPEND_CONCAT) {
                dos_append_work(&ctx);
            } else if (phase == DOS_SCAN_ADDREL) {
                dos_addrel_work(&ctx);
            } else if (phase == DOS_SCAN_ADDFIL_WRITE || phase == DOS_SCAN_ADDFIL_EXTEND) {
                unit->bulk.kind = DOS_BULK_NONE;
                dos_addfil_after_scan(&ctx, phase == DOS_SCAN_ADDFIL_WRITE);
            } else {
                const dos_dir_result_t res = dos_scan_step(&ctx);
                if (res != DOS_DIR_YIELD) {
                    unit->bulk.kind = DOS_BULK_NONE;
                    if (phase == DOS_SCAN_OPEN_FFST) {
                        dos_open_after_ffst(&ctx);
                    } else if (phase == DOS_SCAN_LOADIR_FFST) {
                        dos_loadir_after_ffst(&ctx);
                    } else if (phase == DOS_SCAN_ADDFIL) {
                        dos_addfil_after_scan(&ctx, res == DOS_DIR_FOUND);
                    } else {
                        dos_commands_after_scan(&ctx, phase, res);
                    }
                }
            }
        } else if (unit->bulk.kind == DOS_BULK_CHAIN &&
                   ((unit->bulk.phase & 0x7fu) == 3u || (unit->bulk.phase & 0x7fu) == 4u)) {
            dos_resume_close_delfil(&ctx);
        } else {
            dos_commands_work(&ctx);
        }
    }
    if (!dos_busy(unit) && unit->lsnact == 0u) {
        dos_idle_housekeeping(unit, media, unit_index);
    }
}

/** Report whether `unit` has entered a modeled native ROM infinite loop (`NULBUF`, `CPYDTD`, `LK25`). */
bool dos_stalled(const dos_unit_t* const unit) {
    // Public `dos.h` query for non-terminating ROM loop preservation.
    return unit->stalled;
}

/** Advance one bounded (`<= 4` sector I/Os) cooperative work slice. */
void dos_work(dos_unit_t* const unit, dos_media_bank_t* const media) {
    // Advance `epoch` to invalidate staged snapshots before stepping `dos_work_slice`.
    ++unit->epoch;
    dos_work_slice(unit, media, unit->unit_index);
}

/** Save active `COPY`/`CPYDTD` state into `bulk.u.scan` when `ADDREL` yields across slices. */
void dos_park_addrel(dos_unit_t* const unit, const dos_rel_caller_t caller, const bool one_more, const bool finish_tail,
                     const uint8_t saved_sa, const uint8_t saved_data, const uint8_t saved_eoiflg) {
    // Cooperative host continuation helper parking `WRTREL` or `CYEXT` across `dos_work_slice`.
    const bool from_copy = unit->bulk.kind == DOS_BULK_COPY;
    const bool is_cpydtd = from_copy && unit->bulk.u.copy.is_cpydtd;
    uint8_t saved_scan[8] = {0};
    if (from_copy) {
        memcpy(saved_scan, unit->bulk.u.copy.saved, sizeof(saved_scan));
    }

    unit->bulk.kind = DOS_BULK_GROW_OR_SCAN;
    unit->bulk.phase = (uint8_t)DOS_SCAN_ADDREL;
    unit->bulk.u.scan.append_sa = saved_sa;
    unit->bulk.u.scan.rel_caller = (uint8_t)caller;
    unit->bulk.u.scan.rel_saved_data = saved_data;
    unit->bulk.u.scan.rel_saved_eoiflg = saved_eoiflg;
    unit->bulk.u.scan.rel_one_more = one_more;
    unit->bulk.u.scan.rel_finish_tail = finish_tail;
    unit->bulk.u.scan.is_cpydtd = is_cpydtd;
    memcpy(unit->bulk.u.scan.saved_cpydtd, saved_scan, sizeof(saved_scan));
}

/** Advance a sliced `ADDREL` / `CYEXT` extension by up to `DOS_SLICE_SECTORS` sector I/Os. */
void dos_addrel_work(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/addrel#L10
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/addrel#L2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/rel2#L54
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rel2#L54
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/rename#L127
    //
    // Cooperative slice continuation resuming `dos_addrel_loop` (`AR45..AR70`) and then
    // completing either `CYEXT` (`dos_copy_resume_after_rel(ctx, true, false)`) or
    // `WRTREL`'s deferred `WR10` byte store (`LISTEN` or `COPY`'s `PIBYTE`).
    dos_unit_t* const unit = ctx->unit;
    unit->sa = unit->bulk.u.scan.append_sa;
    (void)dos_fndwch(unit);

    bool one_more = unit->bulk.u.scan.rel_one_more;
    bool finish_tail = unit->bulk.u.scan.rel_finish_tail;
    if (dos_addrel_loop(ctx, &one_more, &finish_tail)) {
        unit->bulk.u.scan.rel_one_more = one_more;
        unit->bulk.u.scan.rel_finish_tail = finish_tail;
        return;
    }

    const dos_rel_caller_t caller = (dos_rel_caller_t)unit->bulk.u.scan.rel_caller;
    const uint8_t saved_data = unit->bulk.u.scan.rel_saved_data;
    const uint8_t saved_eoiflg = unit->bulk.u.scan.rel_saved_eoiflg;
    const bool copy_at_eof = unit->bulk.u.scan.copy_at_eof;

    if (caller == DOS_REL_CALLER_CYEXT) {
        dos_copy_resume_after_rel(ctx, true, false);
        return;
    }

    unit->bulk.kind = DOS_BULK_NONE;
    unit->data = saved_data;
    unit->eoiflg = saved_eoiflg;
    dos_clrflg(unit, DOS_LRF);
    dos_wrtrel_wr10(ctx);

    if (caller == DOS_REL_CALLER_COPY_PIBYTE) {
        dos_copy_resume_after_rel(ctx, false, copy_at_eof);
    }
}

/** Mark `unit->stalled = true`, clear `unit->bulk`, and unwind to idle without altering `ERRBUF`. */
_Noreturn void dos_stall(dos_ctx_t* const ctx) {
    // Cooperative host mechanism preserving native ROM non-completion (such as `RS == 0`
    // in `NULBUF` or cyclic on-disk sector links) without spinning the RP2040 MCU.
    ctx->unit->stalled = true;
    memset(&ctx->unit->bulk, 0, sizeof(ctx->unit->bulk));
    vet(ctx->trap_armed, "dos_stall invoked without an armed dos_ctx_t setjmp frame");
    longjmp(ctx->cmderr_env, 1);
}
