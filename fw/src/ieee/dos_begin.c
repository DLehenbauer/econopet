// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// ROM module: begin. Routine order follows 8250-dos27mpi.
// C helpers and continuations stay beside their supporting entry labels.
// Tables precede routines for C declarations. Entries absent on DOS 2.7
// follow in overlaid 4040-dos20r2 source order.
// https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin#L2

/** Initialize channel tables, geometry variables, and power-on status without clearing zero-page or SRAM. */
void dos_init_tables(dos_unit_t* const unit, const unsigned int unit_index) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/dskint#L174
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/begin#L2
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L155
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/block#L9
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/block#L9
    //
    // Translates 4040 `DIAGOK..PONBMP` (including the `4040-revision2` `dskint:319-325`
    // `PONBMP` overlay) and 8050/8250 `BEGIN..MESAGE` (`INTTAB`, `USRINT`, `CONFIG`,
    // `CONFI1`/`CONFI2`, and `MSCCOM`). Preserves existing zero-page (`DRVNUM`) and
    // buffer SRAM contents when called from a warm reset (`U9` / `UI`).
    unit->tlkadr = (uint8_t)(0x48u | (unit_index & 0x07u));
    unit->lsnadr = (uint8_t)(0x28u | (unit_index & 0x07u));

    // Initialize `BUFTAB` low bytes and backing page numbers (`INTTAB`).
    for (uint8_t i = 0; i < DOS_PAGE_COUNT; ++i) {
        unit->buftab[i] = 0u;
        unit->bufpage[i] = i;
    }
    unit->buftab[DOS_ERR_PTR_SLOT] = DOS_ERRBUF_OFFSET;
    unit->bufpage[DOS_ERR_PTR_SLOT] = DOS_CMD_BUF;

    // Mark all secondary addresses closed (`$FF`) and all channel buffer slots unassigned (`$FF`).
    memset(unit->lintab, DOS_UNUSED, sizeof(unit->lintab));
    memset(unit->buf0, DOS_UNUSED, sizeof(unit->buf0));
    memset(unit->buf1, DOS_UNUSED, sizeof(unit->buf1));
    memset(unit->ss, DOS_UNUSED, sizeof(unit->ss));

    // Bind `CMDCHN` (`SA 15` write) and `ERRCHN` (`SA 16` read) to `$4300` slots, and reset `USRJMP`.
    unit->buf0[DOS_CMDCHN] = DOS_CMD_BUF;
    unit->buf0[DOS_ERRCHN] = DOS_ERR_PTR_SLOT;
    unit->lintab[DOS_ERRSA] = DOS_ERRCHN;
    unit->lintab[DOS_CMDSA] = (uint8_t)(DOS_CMDCHN | 0x80u);
    unit->linuse = DOS_LINUSE_INIT;
    unit->chnrdy[DOS_CMDCHN] = DOS_RDYLST;
    unit->chnrdy[DOS_ERRCHN] = DOS_RDYTLK;
    unit->bufuse = DOS_BUFUSE_INIT;
    unit->usrjmp = 0xffeau;

    // Configure model-specific geometry tables (`SETSEC` on 4040, `CONFIG` on DOS 2.7).
    if (unit->model == DOS_MODEL_4040) {
        unit->dos_mode = 0u;
        unit->nsides = 1u;
        unit->switch_flag = 0xffu;
        unit->secinc = 10u;
        unit->revcnt = 10u;
        unit->nzones = 4u;
        unit->bamsiz = 4u;
        unit->mapoff = 4u;
        unit->lotrk = 1u;
        unit->dsknam = 0x90u;
        unit->dirtrk = 18u;
        unit->vernum = 'A';
        unit->maxtrk = 36u;
        unit->mtrack = 0u;
        unit->bamtrk[0] = 18u;
        unit->bamsec[0] = 0u;
        memcpy(unit->numsec, dos_nsec_4040, sizeof(dos_nsec_4040));
        memcpy(unit->trknum, dos_ntrk_4040, sizeof(dos_ntrk_4040));
    } else {
        unit->dos_mode = 1u;
        unit->nsides = unit->model == DOS_MODEL_8050 ? 1u : 2u;
        unit->switch_flag = unit->model == DOS_MODEL_8050 ? 0xffu : 0x00u;
        unit->secinc = 5u;
        unit->revcnt = 5u;
        unit->nzones = 4u;
        unit->bamsiz = 5u;
        unit->mapoff = 6u;
        unit->lotrk = 4u;
        unit->dsknam = 6u;
        unit->dirtrk = 39u;
        unit->vernum = 'C';
        unit->maxtrk = unit->model == DOS_MODEL_8050 ? 78u : 155u;
        unit->mtrack = unit->model == DOS_MODEL_8050 ? 0u : 77u;
        if (unit->model == DOS_MODEL_8050) {
            memcpy(unit->bamtrk, dos_bmt_80s, sizeof(dos_bmt_80s));
            memcpy(unit->bamsec, dos_bms_80s, sizeof(dos_bms_80s));
        } else {
            memcpy(unit->bamtrk, dos_bmt_80d, sizeof(dos_bmt_80d));
            memcpy(unit->bamsec, dos_bms_80d, sizeof(dos_bms_80d));
        }
        memcpy(unit->numsec, dos_nsec_8050, sizeof(dos_nsec_8050));
        memcpy(unit->trknum, dos_ntrk_8050, sizeof(dos_ntrk_8050));
        unit->wpsw[0] = 1u;
        unit->wpsw[1] = 1u;
    }

    // Publish power-on `73,CBM DOS V2...` banner (`SETERR` / `MESAGE`).
    dos_errts0(unit, DOS_ERR_CBMVER);

    // Record completed startup `BUMP` state on buffers `0..1` (`PONBMP` on 4040).
    if (unit->model == DOS_MODEL_4040) {
        unit->hdr_ts[0][0] = 1u;
        unit->hdr_ts[1][0] = 1u;
        unit->jobs[0] = DOS_CTL_OK;
        unit->jobs[1] = DOS_CTL_OK;
    }

    // Clear host command-collection, cooperative-slice, and stall tracking.
    unit->collecting = false;
    unit->cmdwat = false;
    unit->stalled = false;
    memset(&unit->bulk, 0, sizeof(unit->bulk));
}
