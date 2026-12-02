// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: tst4. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L5

/** High-byte SRAM addresses of `BUFIND[0..14]` (`tst4:BUFIND`). */
const uint8_t dos_bufind[DOS_PAGE_COUNT] = {
    0x11u, 0x12u, 0x13u, 0x20u, 0x21u, 0x22u, 0x23u, 0x30u, 0x31u, 0x32u, 0x33u, 0x40u, 0x41u, 0x42u, 0x43u,
};
/** Resolve `FNDRCH`, advance via `GET`, and return updated `CHNDAT[lindx]` (`GBYTE`). */
uint8_t dos_gbyte(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L5
    //
    // `GBYTE` resolves `FNDRCH`, advances one byte via `GET`, and returns `CHNDAT[LINDX]`
    // (skipping the byte that `OPNIRD`/`OPREAD` primed in `CHNDAT`, which is why `OPIRFL`
    // rewinds `BUFTAB` before `GIBYTE` starts).
    dos_unit_t* const unit = ctx->unit;
    (void)dos_fndrch(unit);
    dos_rom_get(ctx);
    return unit->chndat[unit->lindx];
}

/** Advance `LINDX`/`SA` by one byte on talk (`GET`). */
void dos_rom_get(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L14
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L12
    //
    // `GET` dispatches `RELTYP` to `RDREL` and `SA == 15` to `GETERC`. After an EOI byte
    // (`(CHNRDY & EOISND) == 0`), `DIRTYP` re-arms `RNDRDY` and wraps via `RNDGET`, whereas
    // sequential/directory streams transition to `NOTRDY`. Non-EOI reads dispatch `SA == 0`
    // (`GETDIR` when `DIRLST != 0`, else `RDBYT`), `< RELTYP` (`RDBYT`), or `DIRTYP` (`RNDGET`).
    dos_unit_t* const unit = ctx->unit;
    const uint8_t ft = dos_typfil(unit);
    if (ft == DOS_RELTYP) {
        dos_rdrel(ctx);
        return;
    }
    // Channel-15 status reads route directly through `dos_geterc`, so `dos_rom_get`
    // is invoked only on file channels (`0..14`) and `IRSA` (`17`).
    vet(unit->sa != DOS_CMDSA, "dos_rom_get called on CMDSA");

    // Handle post-EOI transition (`GET0` vs. `DIRTYP` wraparound).
    const uint8_t lx = unit->lindx;
    if ((unit->chnrdy[lx] & DOS_EOISND) == 0u) {
        if (ft == DOS_DIRTYP) {
            unit->chnrdy[lx] = DOS_RNDRDY;
            dos_rndget(unit);
            return;
        }
        unit->chnrdy[lx] = DOS_NOTRDY;
        return;
    }

    // Advance directory listing (`GET6`), sequential file (`SEQGET`), or direct buffer (`RNDGET`).
    if (unit->sa == 0u) {
        if (unit->dirlst != 0u) {
            const uint8_t next = dos_getdir(ctx);
            unit->chndat[unit->lindx] = next;
            return;
        }
        const uint8_t next = dos_rdbyt(ctx);
        unit->chndat[unit->lindx] = next;
        return;
    }

    if (ft < DOS_RELTYP) {
        const uint8_t next = dos_rdbyt(ctx);
        unit->chndat[unit->lindx] = next;
        return;
    }
    dos_rndget(unit);
}

/** Prepare next byte on direct (`DIRTYP`) channel `LINDX`, wrapping `LSTCHR -> 0` (`RNDGET`). */
void dos_rndget(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L48
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L40
    //
    // `RNDGET` wraps `BUFTAB` to `0` when at `LSTCHR` so `RNGET1` advances to byte `1`.
    const uint8_t slot = dos_getact(unit);
    const uint8_t lx = unit->lindx;
    if (unit->buftab[slot] == unit->lstchr[lx]) {
        unit->buftab[slot] = 0u;
    }
    dos_rnget1(unit);
}

/** Increment direct-channel pointer and latch `CHNDAT`/`RNDEOI` (`RNGET1`). */
void dos_rnget1(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L55
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L47
    //
    // `RNGET1` increments `BUFTAB[GETACT]` and falls into `RNGET2`.
    const uint8_t slot = dos_getact(unit);
    ++unit->buftab[slot];
    dos_rnget2(unit);
}

/** Latch `CHNDAT[lindx]` from current `BUFTAB` and set `RNDEOI` if at `LSTCHR` (`RNGET2`). */
void dos_rnget2(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L57
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L49
    //
    // `RNGET2` loads `(BUFTAB,X)` into `CHNDAT[LINDX]` and sets `CHNRDY = RNDEOI`
    // (`$81`) when `BUFTAB == LSTCHR` (leaving `CHNRDY` unchanged otherwise).
    const uint8_t slot = dos_getact(unit);
    const uint8_t lx = unit->lindx;
    const uint8_t off = unit->buftab[slot];
    unit->chndat[lx] = unit->bufs[unit->bufpage[slot]][off];
    if (off == unit->lstchr[lx]) {
        unit->chnrdy[lx] = DOS_RNDEOI;
    }
}

/** Advance error-status channel `ERRCHN` by one byte, resetting to `00, OK` after `CR` (`GETERC`). */
void dos_geterc(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L81
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L71
    //
    // `GETERC` reads characters from `CB+2` (`buftab[15]`) via `GETBYT`: when `LSTCHR`
    // wraps `GETBYT` (`GE15`), it parks `CB+2` at `ERRBUF - 1`, and on the next call
    // emits `CR` with `EOIOUT` while re-arming `00, OK` (`ERRTS0` + `DEC CB+2`).
    unit->lindx = DOS_ERRCHN;
    const uint8_t off = dos_getpnt(unit);
    if (unit->dirbuf_buf == DOS_CMD_BUF && off == (uint8_t)(DOS_ERRBUF_OFFSET - 1u)) {
        unit->data = DOS_CR;
        dos_errts0(unit, DOS_ERR_OK);
        --unit->buftab[DOS_ERR_PTR_SLOT];
        unit->chnrdy[DOS_ERRCHN] = DOS_EOIOUT;
        unit->chndat[DOS_ERRCHN] = unit->data;
        return;
    }

    bool at_end = false;
    unit->data = dos_getbyt(unit, &at_end);
    if (at_end) {
        dos_setpnt(unit, (uint8_t)(DOS_ERRBUF_OFFSET - 1u));
        unit->bufpage[DOS_ERR_PTR_SLOT] = DOS_CMD_BUF;
    }
    unit->chnrdy[DOS_ERRCHN] = DOS_RDYTLK;
    unit->chndat[DOS_ERRCHN] = unit->data;
}

/** Advance to the next linked buffer on a sequential/internal reader (`NXTBUF`). */
bool dos_nxtbuf(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L121
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L108
    //
    // `NXTBUF` resets `BUFTAB = 0`, returns `Z = 1` (`false`) if link track byte `0` is `0`,
    // and otherwise sets `BUFTAB = $FF` and tail-calls `RDBYT` to trigger `RD1` buffer swap.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t slot = dos_getact(unit);
    unit->buftab[slot] = 0u;
    if (unit->bufs[unit->bufpage[slot]][0] == 0u) {
        return false;
    }
    unit->buftab[slot] = 0xffu;
    (void)dos_rdbyt(ctx);
    return true;
}

/** Set header on `unit->jobnum` and execute `READ | drvnum` (`DRTRD`). */
uint8_t dos_drtrd(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L135
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L123
    //
    // `DRTRD` (`DRT`) populates `HDRS[JOBNUM]` via `SETH` and runs `READ | DRVNUM` via `DOIT2`.
    dos_seth(ctx->unit, ctx->unit->jobnum);
    return dos_doread(ctx);
}

/** Set header on `unit->jobnum` and execute `WRITE | drvnum` (`DRTWRT`). */
uint8_t dos_drtwrt(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L140
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L129
    //
    // `DRTWRT` (`DRT`) populates `HDRS[JOBNUM]` via `SETH` and runs `WRITE | DRVNUM` via `DOIT2`.
    dos_seth(ctx->unit, ctx->unit->jobnum);
    return dos_dowrit(ctx);
}

/** Open sequential internal read channel `IRSA` (`17`) starting at `(unit->track, unit->sector)` (`OPNIRD`). */
void dos_opnird(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L149
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L141
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/opchnl#L9
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/opchnl#L8
    //
    // `OPNIRD` sets `TYPE = SEQTYP` and `SA = IRSA`, runs `OPNRCH` (`STRDBL` + initial
    // `RDBYT` priming `CHNDAT`), and rewinds `BUFTAB` to offset `2` via `SETPNT`.
    dos_unit_t* const unit = ctx->unit;
    unit->type = DOS_SEQTYP;
    unit->sa = DOS_IRSA;
    dos_getrch(ctx, 2u);
    dos_intpnt(unit);
    const uint8_t lx = unit->lindx;
    unit->filtyp[lx] = (uint8_t)((unit->type << 1u) | (unit->drvnum & 1u));
    dos_strdbl(ctx);
    if (unit->track == 0u) {
        unit->lstchr[lx] = unit->sector;
    }
    unit->chndat[lx] = dos_rdbyt(ctx);
    unit->chnrdy[lx] = DOS_RDYTLK;
    dos_setpnt(unit, 2u);
}

/** Open internal write channel `IWSA` (`18`) via `OPNWCH` (`OPNIWR`). */
void dos_opniwr(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L159
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L153
    //
    // `OPNIWR` sets `SA = IWSA` (`18`) and tail-calls `OPNWCH`.
    ctx->unit->sa = DOS_IWSA;
    dos_opnwch(ctx);
}

/** Allocate and link a new zeroed directory sector on `DIRTRK` (`NXDRBK`). */
void dos_nxdrbk(dos_ctx_t* const ctx) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L166
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L161
    //
    // `NXDRBK` allocates the next sector on `DIRTRK` with temporary `SECINC = 3` (`NXTDS`
    // `TEMP = 1`), links and writes the previous directory sector via `WRTBUF` + `WATJOB`,
    // and zeroes the new buffer in memory with link `(0, $FF)` (updating `HDRS` comes from
    // `ADDFIL` setting `SECTOR = DELSEC` before `DRTWRT`).
    dos_unit_t* const unit = ctx->unit;
    dos_curblk(unit);
    const uint8_t saved_secinc = unit->secinc;
    unit->secinc = 3u;
    dos_nxtds(ctx, 1u);
    unit->secinc = saved_secinc;

    dos_setpnt(unit, 0u);
    dos_putbyt(ctx, unit->track, NULL);
    dos_putbyt(ctx, unit->sector, NULL);
    dos_wrtbuf(ctx);
    (void)dos_watjob(ctx, dos_getact(unit));

    dos_setpnt(unit, 0u);
    bool wrapped = false;
    while (!wrapped) {
        dos_putbyt(ctx, 0u, &wrapped);
    }
    dos_putbyt(ctx, 0u, NULL);
    dos_putbyt(ctx, 0xffu, NULL);
}

/** Set low-byte pointer of `LINDX`'s active buffer and `DIRBUF` to `offset` (`SETPNT`). */
void dos_setpnt(dos_unit_t* const unit, const uint8_t offset) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L195
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L191
    //
    // `SETPNT` updates both `BUFTAB[GETACT]` and `DIRBUF` to point at `offset` in the active page.
    const uint8_t slot = dos_getact(unit);
    vet(slot < DOS_BUFTAB_COUNT, "SETPNT without active buffer");
    unit->buftab[slot] = offset;
    unit->dirbuf_buf = unit->bufpage[slot];
    unit->dirbuf_off = offset;
}

/** Release both internal channels `IRSA` (`17`) and `IWSA` (`18`) (`FREICH`). */
void dos_freich(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L210
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L206
    //
    // `FREICH` invokes `FRECHN` on `SA = IRSA` (`17`) and then `SA = IWSA` (`18`).
    unit->sa = DOS_IRSA;
    dos_frechn(unit);
    unit->sa = DOS_IWSA;
    dos_frechn(unit);
}

/** Return low-byte pointer of `LINDX`'s active buffer and sync `DIRBUF` (`GETPNT`). */
uint8_t dos_getpnt(dos_unit_t* const unit) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L219
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L216
    //
    // `GETPNT` (`GP1`) copies `BUFTAB[GETACT]` and its page into `DIRBUF` and returns the low byte.
    const uint8_t slot = dos_getact(unit);
    vet(slot < DOS_BUFTAB_COUNT, "GETPNT without active buffer");
    unit->dirbuf_buf = unit->bufpage[slot];
    unit->dirbuf_off = unit->buftab[slot];
    return unit->buftab[slot];
}

/** Read byte `offset` directly from `LINDX`'s active buffer (`DRDBYT`). */
uint8_t dos_drdbyt(dos_unit_t* const unit, const uint8_t offset) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/tst4#L231
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/tst4#L230
    //
    // `DRDBYT` stores `offset` in `TEMP+2` (`T2`) and reads `(BUFIND[GETACT] << 8) + offset`
    // without changing `BUFTAB` or `DIRBUF`.
    unit->t2 = offset;
    const uint8_t slot = dos_getact(unit);
    vet(slot < DOS_PAGE_COUNT, "DRDBYT without active page");
    return unit->bufs[slot][offset];
}
