// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: tst2. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L5

// Declare local helpers used before their ROM-ordered definitions.
static void put_data_channel(dos_ctx_t* const ctx);
static void strtit(dos_ctx_t* const ctx, const uint8_t job_cmd);
static void setdrn(dos_unit_t* const unit);

/** Toggle active flags on `BUF0[lindx]`/`BUF1[lindx]` and `WATJOB` the newly active buffer (`DBLBUF`). */
void dos_dblbuf(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L45
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L5
    //
    // `DBLBUF` flips bit 7 (`EOR #$80`) on both `BUF0[LINDX]` and `BUF1[LINDX]`, then
    // awaits completion on the newly active buffer via `WATJOB`.
    // Non-native host memory-safety guard: on real 4040/8050/8250 ROMs, toggling an
    // unassigned `$FF` second slot (`$FF ^ $80 = $7F`, e.g. `GETDIR -> FNDFIL -> RDBYT`
    // after `FREICH` closed `IRSA` mid-`LOAD "$"` or `SEQGET` on `OPEN 0, "#"`) passes
    // `$3F` to `WATJOB` and overruns `BUFTAB+$7E` in 6532 zero-page. Restore the slot
    // flags and unwind cleanly with `61, FILE NOT OPEN` rather than corrupting host RAM.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t lx = unit->lindx;
    unit->buf0[lx] ^= 0x80u;
    unit->buf1[lx] ^= 0x80u;
    const uint8_t act = dos_getact(unit);
    if (act >= DOS_PAGE_COUNT) {
        unit->buf0[lx] ^= 0x80u;
        unit->buf1[lx] ^= 0x80u;
        dos_cmderr(ctx, DOS_ERR_FILNOP);
    }
    (void)dos_watjob(ctx, act);
}

/** Write `unit->data` to `IWSA` (`18`), bypassing `ORGSA` command check (`PIBYTE`). */
void dos_pibyte(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L56
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L16
    //
    // `PIBYTE` (`PBYTE`) selects `SA = IWSA`, resolves `FNDWCH`, and jumps directly to `L40`
    // (avoiding `PUT`'s `ORGSA` test when `COPY` runs under channel-15 `ORGSA = $6F`).
    dos_unit_t* const unit = ctx->unit;
    unit->sa = DOS_IWSA;
    (void)dos_fndwch(unit);
    // FNDWCH only masks a local copy of SA. PIBYTE always selected IWSA,
    // so the ROM's separate PBYTE command-channel entry is not reachable here.
    vet(unit->sa != DOS_CMDSA, "PIBYTE selected command channel");
    put_data_channel(ctx);
}

/** Store `unit->data` into `ORGSA`'s command, sequential, direct, or REL channel (`PUT`). */
void dos_put(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L69
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L29
    //
    // `PUT` routes `(ORGSA & $8F) < 15` (`$60..$6E` data listen) to `L40..L46`, and
    // `$6F` (command) or `$F0..$FF` (`OPEN` name) to `L42..L50`, capping `CMDBUF`
    // writes at `59` bytes (`4040-revision2` `tst2:87` `CMP #59` overlay and DOS 2.7 `CMDLEN + 1`).
    dos_unit_t* const unit = ctx->unit;
    if ((unit->orgsa & 0x8fu) < DOS_CMDSA) {
        put_data_channel(ctx);
        return;
    }

    // `L42..L50`: collect command or `OPEN` name into `CMDBUF` (`< 59` receive limit).
    unit->lindx = DOS_CMDCHN;
    if (dos_getpnt(unit) != DOS_CMD_CAPACITY) {
        dos_putbyt(ctx, unit->data, NULL);
    }
    if (unit->eoiflg == 0u) {
        unit->cmdwat = true;
    }
}

/** Store `unit->data` into active data channel `unit->lindx` (`tst2:L40..L46`). */
static void put_data_channel(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L73
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L33
    //
    // `L40..L46` dispatches sequential channels (`< RELTYP`) to `WRTBYT`, `RELTYP` to
    // `WRTREL`, and direct (`DIRTYP`) channels to `PUTBYT` + `RNGET2`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t ft = dos_typfil(unit);
    if (ft < DOS_RELTYP) {
        dos_wrtbyt(ctx, unit->data);
        return;
    }
    if (ft == DOS_RELTYP) {
        dos_wrtrel(ctx);
        return;
    }
    dos_putbyt(ctx, unit->data, NULL);
    dos_rnget2(unit);
}

/** Store `byte` at `BUFTAB[active]++`, setting `*at_end` when the incremented pointer wraps to `0` (`PUTBYT`). */
void dos_putbyt(dos_ctx_t* const ctx, const uint8_t byte, bool* const at_end) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L189
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L60
    //
    // `PUTBYT` unwinds with `61, FILE NOT OPEN` if `GETACT` is negative, otherwise stores
    // `.A` at `(BUFTAB,X)` and increments `BUFTAB,X` (`Z = 1` on wrap from `$FF` to `$00`).
    (void)ctx;
    dos_unit_t* const unit = ctx->unit;
    const uint8_t slot = dos_getact(unit);
    vet((slot & 0x80u) == 0u, "PUTBYT without active buffer on LINDX %u", unit->lindx);
    const uint8_t page = unit->bufpage[slot];
    const uint8_t off = unit->buftab[slot];
    unit->bufs[page][off] = byte;
    unit->buftab[slot] = (uint8_t)(off + 1u);
    if (at_end != NULL) {
        *at_end = unit->buftab[slot] == 0u;
    }
}

/** Execute `I` (`INITIALIZE`) command (`INTDRV`). */
void dos_intdrv(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L206
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L77
    //
    // `INTDRV` parses optional drive selection via `SIMPRS`, runs `INITDR` on `DRVNUM`,
    // and when `IMAGE` bit 7 is set (bare `I` with no explicit `'0'`/`'1'`) also initializes
    // the partner drive before restoring `DRVNUM` and calling `ENDCMD`.
    dos_unit_t* const unit = ctx->unit;
    dos_simprs(unit);
    dos_initdr(ctx);
    if ((unit->image & 0x80u) != 0u) {
        dos_togdrv(unit);
        dos_initdr(ctx);
        dos_togdrv(unit);
    }
    dos_endcmd(ctx);
}

/** Issue `SEEK` on `(DIRTRK, 0)` for `INITSU` (4040) or `ITRIAL` (DOS 2.7). */
uint8_t dos_seek_dir_header(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L218
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L89
    //
    // 4040 `INITSU` runs `SEEK` on `BAMJOB + DRVNUM` (`12` or `13`) at `(18, 0)`, whereas
    // DOS 2.7 `ITRIAL` runs `SEEK` on `BAMJOB + 2` (`14`, `$4300`) at `DIRTRK` without
    // modifying `SECTOR` so a cached BAM sector in `12..13` is not disturbed on a probe.
    dos_unit_t* const unit = ctx->unit;
    if (unit->model == DOS_MODEL_4040) {
        unit->jobnum = (uint8_t)(DOS_BAM0_BUF + (unit->drvnum & 1u));
        unit->track = 18u;
        unit->sector = 0u;
    } else {
        unit->jobnum = DOS_CMD_BUF; // `BAMJOB + 2 = 14`.
        unit->track = unit->dirtrk;
    }
    dos_seth(unit, unit->jobnum);
    return dos_dojob(ctx, DOS_JOB_SEEK);
}

/** Close drive channels, `SEEK` disk ID, read BAM/header, and count free blocks (`INITDR`). */
void dos_initdr(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L233
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L98
    //
    // `INITDR` closes channels bound to `DRVNUM` via `CLDCHN`, seeks the directory track
    // header to capture `DSKID[DRVNUM]`, reads `(18, 0)` on 4040 or `(DIRTRK, 0)` on DOS 2.7
    // into the drive's BAM buffer, and on DOS 2.7 clears `MDIRTY`, `WPSW`, and `NODRV`
    // before summing free blocks via `NF05`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t drv = unit->drvnum & 1u;
    dos_sync_wpsw(unit, ctx->media, ctx->unit_index, drv);
    dos_cldchn(unit);
    (void)dos_seek_dir_header(ctx);
    const uint8_t hdr_slot = unit->jobnum;

    // Store the disk ID read by `SEEK` and load the initial BAM or directory header sector.
    // `DOS_4040/tst2#L237-L245` reads `(18, 0)` first and only updates `DSKID` once `DOIT`
    // succeeds, whereas `DOS_8250/tst2#L106-L115` updates `DSKID` before `DRTRD` (`SETH`).
    dos_media_ref_t mounted_ref = {0};
    if (ctx->media != NULL) {
        (void)dos_media_reference(ctx->media, ctx->unit_index, drv, &mounted_ref);
    }
    unit->rel_dir_bam_dirty &= (uint8_t)~(1u << drv);
    if (unit->model == DOS_MODEL_4040) {
        unit->slot_ref[drv] = (dos_media_ref_t){0};
        unit->hdr_ts[hdr_slot][1] = 0u;
        (void)dos_doit(ctx, (uint8_t)(DOS_JOB_READ | drv), hdr_slot);
        unit->slot_ref[drv] = mounted_ref;
        unit->dskid[drv][0] = unit->hdr_id[hdr_slot][0];
        unit->dskid[drv][1] = unit->hdr_id[hdr_slot][1];
    } else {
        unit->slot_ref[drv] = mounted_ref;
        unit->mdirty[drv] = 0u;
        unit->dskid[drv][0] = unit->hdr_id[hdr_slot][0];
        unit->dskid[drv][1] = unit->hdr_id[hdr_slot][1];
        unit->track = unit->dirtrk;
        unit->sector = 0u;
        dos_setbj(unit);
        (void)dos_drtrd(ctx);
        unit->wpsw[drv] = 0u;
        unit->nodrv[drv] = 0u;
        dos_nf05(ctx);
    }
}

/** Recompute `ndb[drvnum]` free-block total across all non-directory tracks on DOS 2.7 (`NF05`). */
void dos_nf05(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L123
    //
    // `NF05` zeroes `NDBL/NDBH[DRVNUM]` and sums `BMPNT[SETMAP(track)]` across tracks
    // `1..MAXTRK-1`, skipping `DIRTRK` (`39`) and leaving `TRACK = MAXTRK`.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t drv = unit->drvnum & 1u;
    unit->ndb[drv] = 0u;
    for (uint8_t trk = 1u; trk < unit->maxtrk; ++trk) {
        if (trk == unit->dirtrk) {
            continue;
        }
        unit->track = trk;
        const uint8_t off = dos_setmap(ctx);
        unit->ndb[drv] = (uint16_t)(unit->ndb[drv] + unit->bufs[unit->bmpnt_buf][off]);
    }
    unit->track = unit->maxtrk;
}

/** Read initial data sector into active buffer and prefetch the next linked sector into alternate buffer (`STRDBL`). */
void dos_strdbl(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L253
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L152
    //
    // `STRDBL` reads the first block synchronously (`SETHDR -> RDBUF -> WATJOB`), reads
    // its 2-byte link via `GETBYT`, and when `TRACK != 0` toggles to the alternate buffer
    // to start a prefetch `RDBUF` before toggling back to the first buffer (`STR1`).
    dos_unit_t* const unit = ctx->unit;
    dos_sethdr(unit);
    dos_rdbuf(ctx);
    (void)dos_watjob(ctx, dos_getact(unit));
    unit->track = dos_getbyt(unit, NULL);
    unit->sector = dos_getbyt(unit, NULL);
    if (unit->track == 0u) {
        return;
    }
    dos_dblbuf(ctx);
    dos_sethdr(unit);
    dos_rdbuf(ctx);
    dos_dblbuf(ctx);
}

/** Queue a `READ`, zero `BUFTAB`, and increment `NBKL/NBKH` for sequential files (`RDBUF`). */
void dos_rdbuf(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L271
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L170
    //
    // `RDBUF` loads `#READ` and branches to `STRTIT`.
    strtit(ctx, DOS_JOB_READ);
}

/** Queue a `WRITE`, zero `BUFTAB`, and increment `NBKL/NBKH` for sequential files (`WRTBUF`). */
void dos_wrtbuf(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L276
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L175
    //
    // `WRTBUF` loads `#WRITE` and falls into `STRTIT`.
    strtit(ctx, DOS_JOB_WRITE);
}

/** Shared `STRTIT` body for `RDBUF` and `WRTBUF` (`tst2:STRTIT`). */
static void strtit(dos_ctx_t* const ctx, const uint8_t job_cmd) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L277
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L176
    //
    // `STRTIT` submits `job_cmd` on `GETACT` via `SETLJB`, zeroes `BUFTAB[act]`, and
    // increments 16-bit `NBKL/NBKH[LINDX]` when `TYPFIL < RELTYP` (`SEQ`/`PRG`/`USR`/`DEL`).
    dos_unit_t* const unit = ctx->unit;
    const uint8_t act = dos_getact(unit);
    dos_setljb(ctx, job_cmd, act);
    unit->buftab[act] = 0u;
    if (dos_typfil(unit) < DOS_RELTYP) {
        const uint8_t lx = unit->lindx;
        if (++unit->nbkl[lx] == 0u) {
            ++unit->nbkh[lx];
        }
    }
}

/** Resolve readable `LINDX` for `unit->sa` (`SA 15 -> ERRSA`), returning true on success (`FNDRCH`). */
bool dos_fndrch(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L305
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L204
    //
    // `FNDRCH` masks `SA > MAXSA` with `$0F`, redirects `CMDSA` (`15`) to `ERRSA` (`16`),
    // rejects write-only (`$80`) or closed (`$FF`) `LINTAB` entries (`BMI`), and stores `LINDX`.
    // Note: `dos_record` (`P <sa> ...`) supplies an unmasked user byte in `unit->sa`!
    uint8_t sa = unit->sa;
    if (sa > DOS_MAXSA) {
        sa &= 0x0fu;
    }
    if (sa == DOS_CMDSA) {
        sa = DOS_ERRSA;
    }
    const uint8_t entry = unit->lintab[sa];
    if ((entry & 0x80u) != 0u) {
        return false;
    }
    unit->lindx = entry & 0x0fu;
    return true;
}

/** Resolve writable `LINDX` for `unit->sa`, returning true on success (`FNDWCH`). */
bool dos_fndwch(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L334
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L233
    //
    // `FNDWCH` shifts `LINTAB[SA]` left by 1: `$FF` (`C=1, N=1`) and read-only `00xx_xxxx`
    // (`C=0, N=0`) fail (`SEC`), while write-only `10xx_xxxx` and R+W `01xx_xxxx` (`#`/`REL`) succeed.
    uint8_t sa = unit->sa;
    if (sa > DOS_MAXSA) {
        sa &= 0x0fu;
    }
    const uint8_t entry = unit->lintab[sa];
    const uint8_t top2 = entry & 0xc0u;
    if (top2 == 0x00u || top2 == 0xc0u) {
        return false;
    }
    unit->lindx = entry & 0x0fu;
    return true;
}

/** Return `(FILTYP[lindx] >> 1) & 7` (`TYPFIL`). */
uint8_t dos_typfil(const dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L354
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L253
    //
    // `TYPFIL` extracts bits `3..1` of `FILTYP[LINDX]` (`0..7`).
    return (unit->filtyp[unit->lindx] >> 1u) & 0x07u;
}

/** Read one byte from `BUFTAB[active]++`, wrapping to `0` (`*at_end = true`) on `LSTCHR` match or `255` (`GETBYT`). */
uint8_t dos_getbyt(dos_unit_t* const unit, bool* const at_end) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L371
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L270
    //
    // `GETBYT` reads `(BUFTAB,X)` and, when `LSTCHR[LINDX] != 0` and `BUFTAB == LSTCHR`,
    // writes `$FF` into `BUFTAB` before `INC BUFTAB` wraps it to `$00` (`Z = 1`).
    // This exact wrap produces the native 4-byte `X, 0, 2, X` EOF sequence when a
    // malformed terminal sector has link `0, 1` (`LSTCHR == 1` during `STRDBL`, or `0, 2` at `OPNRCH`).
    const uint8_t slot = dos_getact(unit);
    vet(slot < DOS_BUFTAB_COUNT, "GETBYT without active buffer");
    const uint8_t lx = unit->lindx;
    const uint8_t page = unit->bufpage[slot];
    const uint8_t off = unit->buftab[slot];
    const uint8_t value = unit->bufs[page][off];

    if (unit->lstchr[lx] != 0u && off == unit->lstchr[lx]) {
        unit->buftab[slot] = 0u;
    } else {
        unit->buftab[slot] = (uint8_t)(off + 1u);
    }
    if (at_end != NULL) {
        *at_end = unit->buftab[slot] == 0u;
    }
    return value;
}

/** Read one sequential byte, setting `EOIOUT` at `LSTCHR` or advancing across double-buffered sectors (`RDBYT`). */
uint8_t dos_rdbyt(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L393
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L292
    //
    // `RDBYT` returns immediately when `GETBYT` does not wrap (`Z = 0`). On wrap (`RD0`),
    // it sets `CHNRDY = EOIOUT` if `LSTCHR != 0`, or swaps to the prefetched buffer (`RD1`),
    // latching `LSTCHR` on link track `0` (`RD4`) or starting a prefetch `RDBUF` on the next link.
    dos_unit_t* const unit = ctx->unit;
    bool at_end = false;
    const uint8_t value = dos_getbyt(unit, &at_end);
    if (!at_end) {
        return value;
    }

    unit->data = value;
    const uint8_t lx = unit->lindx;
    if (unit->lstchr[lx] != 0u) {
        unit->chnrdy[lx] = DOS_EOIOUT;
        return unit->data;
    }

    // `RD1`: switch to prefetched buffer, inspect its link, and prefetch the next block if non-terminal.
    dos_dblbuf(ctx);
    dos_setpnt(unit, 0u);
    const uint8_t next_trk = dos_getbyt(unit, NULL);
    if (next_trk == 0u) {
        unit->lstchr[lx] = dos_getbyt(unit, NULL);
        return unit->data;
    }
    unit->track = next_trk;
    unit->sector = dos_getbyt(unit, NULL);
    dos_dblbuf(ctx);
    setdrn(unit);
    dos_sethdr(unit);
    dos_rdbuf(ctx);
    dos_dblbuf(ctx);
    return unit->data;
}

/** Write one sequential byte, allocating and queuing sector writes at buffer wrap (`WRTBYT`). */
void dos_wrtbyt(dos_ctx_t* const ctx, const uint8_t byte) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L429
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L328
    //
    // `WRTBYT` stores `byte` via `PUTBYT` and runs `WRT0` when `BUFTAB` wraps to `0`.
    bool at_end = false;
    dos_putbyt(ctx, byte, &at_end);
    if (at_end) {
        dos_wrt0(ctx);
    }
}

/** Allocate next linked sector, write current active buffer, and switch to alternate at offset `2` (`WRT0`). */
void dos_wrt0(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L433
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L332
    //
    // `WRT0` selects `SETDRN`, allocates `NXTTS`, writes `(TRACK, SECTOR)` at offset `0..1`,
    // queues `WRTBUF`, swaps via `DBLBUF`, and initializes the new buffer's header and pointer `2`.
    dos_unit_t* const unit = ctx->unit;
    setdrn(unit);
    dos_nxtts(ctx);
    dos_setpnt(unit, 0u);
    dos_putbyt(ctx, unit->track, NULL);
    dos_putbyt(ctx, unit->sector, NULL);
    dos_wrtbuf(ctx);
    dos_dblbuf(ctx);
    dos_sethdr(unit);
    dos_setpnt(unit, 2u);
}

/** Advance low-byte pointer of `LINDX`'s active buffer and `DIRBUF` by `delta` (`INCPTR`). */
void dos_incptr(dos_unit_t* const unit, const uint8_t delta) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L451
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L350
    //
    // `INCPTR` (`INCPNT`) adds `delta` modulo 256 to `GETPNT` and writes back `BUFTAB` and `DIRBUF`.
    const uint8_t cur = dos_getpnt(unit);
    const uint8_t slot = dos_getact(unit);
    const uint8_t next = (uint8_t)(cur + delta);
    unit->buftab[slot] = next;
    unit->dirbuf_off = next;
}

/** Set `unit->drvnum` from `LSTJOB` of `LINDX`'s active buffer (`SETDRN`). */
static void setdrn(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L462
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L361
    //
    // `SETDRN` updates `DRVNUM = LSTJOB[GETACT] & 1`.
    const uint8_t act = dos_getact(unit);
    unit->drvnum = unit->lstjob[act] & 1u;
}

/** Update `unit->drvnum` from `LSTJOB` of `LINDX`'s active buffer (`SETDRN`). */
void dos_setdrn(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst2#L462
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst2#L361
    //
    // `SETDRN` updates `DRVNUM` from bit 0 of `LSTJOB[GETACT]`.
    const uint8_t act = dos_getact(unit);
    if (act < DOS_PAGE_COUNT) {
        unit->drvnum = unit->lstjob[act] & 1u;
    }
}
