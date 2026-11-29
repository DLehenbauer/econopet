// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: verdir. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir#L7

// Declare local helpers used before their ROM-ordered definitions.
static bool validate_chain_start(dos_ctx_t* const ctx, const uint8_t phase);
static void vused_dos27(dos_ctx_t* const ctx);

/** Execute `V` (`VALIDATE`) command (`VERDIR`). */
void dos_verdir(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir#L6
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir#L7
    //
    // `VERDIR` parses optional drive via `SIMPRS`, runs `INITDR`, builds an all-free
    // BAM in memory (`BAM0`/`BAM1` on 4040, `VBAMS` `bufs[0..3]` via `VSETB` + `NEWMPV`
    // on DOS 2.7), and starts `SRCHST` into `VD25..VD10`.
    dos_unit_t* const unit = ctx->unit;
    dos_simprs(unit);
    dos_initdr(ctx);
    if (unit->model == DOS_MODEL_4040) {
        dos_newmpv(ctx);
    } else {
        unit->bmpnt_buf = 0u;
        unit->bmpnt_off = 0u;
        dos_clrbam(unit);
        unit->ndb[unit->drvnum & 1u] = 0u;
        dos_newmpv(ctx);
    }
    unit->delind = 0u;
    bool has_entry = false;
    if (dos_srchst_sliced(ctx, DOS_SCAN_VALIDATE_SRCHST, &has_entry)) {
        return;
    }
    dos_validate_loop(ctx, has_entry, false, false);
}

/** Drive `VALIDATE` directory/chain scan (`verdir:VD10..VD25`). */
void dos_validate_loop(dos_ctx_t* const ctx, bool has_entry, bool resume_vd17, bool resume_vd20) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir#L15
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir#L20
    //
    // `VD25..VD10` deletes unclosed entries (`DELDIR`), marks REL side-sector chains
    // (`VD15`) and data chains (`VD17`), advances via `SRRE` (`VD20`), and finally marks
    // the `(DIRTRK, 0)` directory chain and writes out the rebuilt BAM (`MO10` / `WTMAPS`).
    dos_unit_t* const unit = ctx->unit;
    for (;;) {
        if (resume_vd17) {
            resume_vd17 = false;
            unit->track = unit->bulk.u.chain.data_trk;
            unit->sector = unit->bulk.u.chain.data_sec;
            if (validate_chain_start(ctx, CHAIN_VALIDATE_DATA)) {
                return;
            }
            resume_vd20 = true;
        }
        if (resume_vd20) {
            resume_vd20 = false;
            if (dos_srre_sliced(ctx, DOS_SCAN_VALIDATE_SRRE, &has_entry)) {
                return;
            }
        }
        if (!has_entry) {
            unit->track = unit->dirtrk;
            unit->sector = 0u;
            if (validate_chain_start(ctx, CHAIN_VALIDATE_DIR)) {
                return;
            }
            if (ctx->sector_io_count != 0u) {
                unit->bulk.kind = DOS_BULK_CHAIN;
                unit->bulk.phase = CHAIN_VALIDATE_WRITE_BAM;
                return;
            }
            if (unit->model == DOS_MODEL_4040) {
                dos_mo10(ctx, unit->drvnum);
            } else {
                dos_wtmaps_dos27(ctx);
            }
            dos_endcmd(ctx);
            return;
        }

        const uint8_t* const dirent = &unit->bufs[unit->dirbuf_buf][unit->dirbuf_off];
        if ((dirent[0] & 0x80u) == 0u) {
            dos_deldir(ctx);
            resume_vd20 = true;
            continue;
        }

        unit->bulk.u.chain.data_trk = dirent[1];
        unit->bulk.u.chain.data_sec = dirent[2];
        const uint8_t ss_trk = dirent[19];
        const uint8_t ss_sec = dirent[20];
        if (ss_trk != 0u) {
            unit->track = ss_trk;
            unit->sector = ss_sec;
            if (validate_chain_start(ctx, CHAIN_VALIDATE_SIDE)) {
                return;
            }
        }
        resume_vd17 = true;
    }
}

/** Resume a `MRKBAM`/`VMKBAM` chain walk during `VALIDATE`, returning `true` if still pending. */
bool dos_validate_chain_step(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir#L52
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir#L59
    //
    // `MRK2..MRK1` reads `(TRACK, SECTOR)` links via `GETBYT`, marking each sector
    // allocated (`USEDTS` on 4040, `TSCHK` + `VUSED` on DOS 2.7) and stepping via `NXTBUF`
    // up to `DOS_SLICE_SECTORS` before closing `IRSA` via `FRECHN`.
    dos_unit_t* const unit = ctx->unit;
    unit->sa = DOS_IRSA;
    (void)dos_fndrch(unit);

    while (ctx->sector_io_count < DOS_SLICE_SECTORS) {
        dos_setpnt(unit, 0u);
        unit->track = dos_getbyt(unit, NULL);
        unit->sector = dos_getbyt(unit, NULL);
        if (unit->track == 0u) {
            dos_frechn(unit);
            return false;
        }
        if (++unit->bulk.visited[0] > DOS_MAX_CHAIN_HOPS) {
            dos_stall(ctx);
        }
        if (unit->model == DOS_MODEL_4040) {
            dos_setbmp(unit);
            dos_usedts(ctx);
        } else {
            dos_tschk(ctx);
            vused_dos27(ctx);
        }
        (void)dos_nxtbuf(ctx);
    }
    return true;
}

/** Start a `MRKBAM` (4040) or `VMKBAM` (DOS 2.7) chain walk, returning `true` if sliced. */
static bool validate_chain_start(dos_ctx_t* const ctx, const uint8_t phase) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/verdir#L52
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir#L59
    //
    // Marks the initial `(TRACK, SECTOR)` used, opens `IRSA` via `OPNIRD` (deferring
    // `OPNIRD` to the next slice when `< 2` sector I/Os remain), and enters `MRK2..MRK1`.
    dos_unit_t* const unit = ctx->unit;
    if (unit->model == DOS_MODEL_4040) {
        dos_setbmp(unit);
        dos_usedts(ctx);
    } else {
        dos_tschk(ctx);
        vused_dos27(ctx);
    }
    if (ctx->sector_io_count > DOS_SLICE_SECTORS - 2u) {
        unit->bulk.kind = DOS_BULK_CHAIN;
        unit->bulk.phase = (uint8_t)(phase | 0x80u);
        return true;
    }
    dos_opnird(ctx);
    unit->bulk.visited[0] = 1u;
    if (!dos_validate_chain_step(ctx)) {
        return false;
    }
    unit->bulk.kind = DOS_BULK_CHAIN;
    unit->bulk.phase = phase;
    return true;
}

/** Mark `(unit->track, unit->sector)` used in `VBAMS` (`bufs[0..3]`) during DOS 2.7 `VALIDATE` (`VUSED`). */
static void vused_dos27(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir#L80
    //
    // `VUSED` scans `VBAMS` (`$1D00..$20FF`, aliased to `bufs[0..3]`) for the page with
    // `TRACK < HITRK`, checks `MBAM` + `AVCK`, unwinds with `65,NO BLOCK` (`USDERR`) if
    // the sector bit is already `0` (cross-linked chain), and decrements the track count and `NDBL/NDBH`.
    dos_unit_t* const unit = ctx->unit;
    uint8_t buf_idx = 0u;
    while (unit->track >= unit->bufs[buf_idx][5]) {
        ++buf_idx;
        if (buf_idx >= 4u) {
            dos_cmder2(ctx, DOS_ERR_SYSTS);
        }
    }
    unit->bmpnt_buf = buf_idx;
    unit->bmpnt_off = 0u;
    const uint8_t entry_off = dos_mbam(ctx, unit->track, NULL);
    dos_avck(ctx, entry_off);

    uint8_t* const bam = unit->bufs[buf_idx];
    const uint8_t byte_off = (uint8_t)(entry_off + 1u + (unit->sector >> 3u));
    const uint8_t mask = (uint8_t)(1u << (unit->sector & 7u));
    if ((bam[byte_off] & mask) == 0u) {
        dos_cmder2(ctx, DOS_ERR_NOBLK);
    }
    bam[byte_off] ^= mask;
    --bam[entry_off];
    if (unit->track != unit->dirtrk) {
        --unit->ndb[unit->drvnum & 1u];
    }
}

/** Write rebuilt `VBAMS` pages `bufs[0..3]` to disk at the end of DOS 2.7 `VALIDATE` (`WTMAPS`). */
void dos_wtmaps_dos27(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/verdir#L139
    //
    // `WTMAPS` writes `VBMBUF[0..]` (`bufs[0..1]` on 8050, `bufs[0..3]` on 8250, stopping
    // before the trailing directory entry where `BAMTRK[x + 1] == 0`) via `DOWRIT`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t drv = unit->drvnum & 1u;
    for (uint8_t x = 0u; x < 4u && unit->bamtrk[x + 1u] != 0u; ++x) {
        unit->jobnum = x;
        unit->hdr_ts[x][0] = unit->bamtrk[x];
        unit->hdr_ts[x][1] = unit->bamsec[x];
        unit->hdr_id[x][0] = unit->dskid[drv][0];
        unit->hdr_id[x][1] = unit->dskid[drv][1];
        (void)dos_dowrit(ctx);
    }
}
