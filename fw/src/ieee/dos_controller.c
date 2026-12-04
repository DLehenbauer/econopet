// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "fatal.h"
#include "ieee/dos_internal.h"

// Host controller-job execution and disk-image header identity adapters.

/** Return the raw `diskimage_type_t` container expected for `model`. */
static diskimage_type_t model_image_type(const dos_model_t model) {
    // Host-side mapping between configured drive profile and raw image geometry.
    switch (model) {
    case DOS_MODEL_4040:
        return diskimage_type_d64;
    case DOS_MODEL_8050:
        return diskimage_type_d80;
    default:
        vet(model == DOS_MODEL_8250, "unsupported DOS model %u", model);
        return diskimage_type_d82;
    }
}

/** Update cached physical header ID for `drive` (`0` or `1`) at `generation` (used on full `NEW`/`FORMAT`). */
void dos_set_media_id(dos_unit_t* const unit, const unsigned int drive, const uint32_t generation, const uint8_t id0,
                      const uint8_t id1) {
    // Raw D64/D80/D82 images omit GCR sector headers. Retain the active disk ID
    // alongside the host mount generation so full `NEW` updates headers in place.
    const unsigned int slot = drive & 1u;
    unit->media_id_gen[slot] = generation;
    unit->media_id[slot][0] = id0;
    unit->media_id[slot][1] = id1;
}

/** Populate `unit->media_id[drive]` once per mounted media generation from the directory header sector. */
static bool ensure_media_id(dos_ctx_t* const ctx, const unsigned int drive, const dos_media_ref_t ref) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/new#L38
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/new#L95
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_8250/romtbl#L47
    //
    // On physical media, `NEW` writes `DSKID` into both GCR sector headers and the
    // directory header (`18/0` offset `$A2` = `$90 + $12` on 4040, `39/0` offset `24` =
    // `DSKNAM + $12` on 8050/8250 via `TRNHDR`). Because raw sector images strip GCR
    // headers, sample that directory-header ID once per host mount generation.
    dos_unit_t* const unit = ctx->unit;
    if (unit->media_id_gen[drive] == ref.identity) {
        return true;
    }

    uint8_t header_sector[DISKIMAGE_SECTOR_SIZE];
    const unsigned int dir_trk = unit->model == DOS_MODEL_4040 ? 18u : 39u;
    ++ctx->sector_io_count;
    // The differential harness excludes this host-only probe from ROM job
    // fault injection. dos_deterministic_test.c tests failure and retry directly.
    if (dos_media_read(ctx->media, ref, dir_trk, 0u, header_sector) != DOS_MEDIA_OK) {
        return false;
    }
    const unsigned int id_off = unit->model == DOS_MODEL_4040 ? 162u : 24u;
    dos_set_media_id(unit, drive, ref.identity, header_sector[id_off], header_sector[id_off + 1u]);
    return true;
}

/** Execute the controller side of one `JOBS[job]` request against backing media, returning a controller status code. */
uint8_t dos_execute_controller_io(dos_ctx_t* const ctx, const uint8_t cmd, const uint8_t job) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/main#L200
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/cmds#L6
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/cmds#L83
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/cmds#L106
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/cmds#L112
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/cmds#L156
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/cmds#L259
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/r_w#L5
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/CONTROLLER_8250/r_w#L36
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/autoit#L14
    //
    // Models the 4040 (`901466-04` controller binary in `drive-emulation-roms.json`) and
    // 8050/8250 (`901869-01` with `8050-8250-mpi-controller` overlays on `cmds:14-16` and
    // `r_w:31,43-46`) controller job queues over `dos_media_bank_t`. Note that 4040 decodes
    // the upper nibble (`$F0`), whereas 8050/8250 `SETJB1` masks `$78` (`$F8` with bit 7)
    // to distinguish `SEEK` (`$B0`) from `SECSEK` (`$B8`).
    // The DOS job callers currently issue READ, WRITE, and SEEK, not BUMP,
    // JUMPC, SECSEK, or WVERFY. Those supported controller operations are
    // compared with the ROM directly in dos_fuzz_test.c.
    dos_unit_t* const unit = ctx->unit;
    const uint8_t op = cmd & (unit->model == DOS_MODEL_4040 ? 0xf0u : 0xf8u);
    const unsigned int drive = cmd & 1u;

    // `BUMP` and `JUMPC` complete on the drive mechanism without reading medium flux.
    if (op == DOS_JOB_BUMP) {
        return DOS_CTL_OK;
    }
    if (op == DOS_JOB_JUMPC) {
        return 0u;
    }
    if (ctx->media == NULL) {
        return DOS_CTL_NO_HEADER;
    }

    // Resolve the current slot reference from the media bank. An unmounted slot has no
    // GCR sync flux (`SYNC` -> `3` in `CONTROLLER_8250/cmds`, checked at `DOS_4040/autoit:16`
    // and `DOS_8250/lookup:JAUTOI`), returning `DOS_CTL_NO_SYNC`.
    dos_media_ref_t current_ref;
    const dos_media_result_t ref_res = dos_media_reference(ctx->media, ctx->unit_index, drive, &current_ref);
    if (ref_res == DOS_MEDIA_ABSENT) {
        return DOS_CTL_NO_SYNC;
    }
    vet(ref_res == DOS_MEDIA_OK, "invalid DOS media reference (%d)", (int)ref_res);

    const uint8_t trk = unit->hdr_ts[job][0];
    const uint8_t sec = unit->hdr_ts[job][1];
    uint32_t dummy_offset;

    // `ESEEK` (`$B0` in `901466-04:LFE82..LFEBE` and `CONTROLLER_8250/cmds:SEEK..ESEEK`)
    // copies the physical track header's ID and coordinates into `HDRS[job]` without
    // comparing against the previous `HDRS` ID.
    if (op == DOS_JOB_SEEK) {
        if (!diskimage_sector_offset(model_image_type(unit->model), trk, 0u, &dummy_offset)) {
            return DOS_CTL_NO_HEADER;
        }
        if (!ensure_media_id(ctx, drive, current_ref)) {
            return DOS_CTL_CHECKSUM;
        }
        unit->hdr_id[job][0] = unit->media_id[drive][0];
        unit->hdr_id[job][1] = unit->media_id[drive][1];
        unit->hdr_ts[job][1] = 0u;
        return DOS_CTL_OK;
    }

    // On real 4040 (`901466-04:LFEAF..LFECF`) and 8050/8250 (`901869-01:LFE86..LFEA5`),
    // the stepper clamps at physical track stops (`1..max_trk`) and `HEADER` verifies
    // `HDRS` disk ID (`11` -> `29,DISK ID MISMATCH`) BEFORE `SRCH` matches `(trk, sec)`
    // (`2` -> `20,READ ERROR`).
    if (unit->slot_ref[drive].identity != 0u && unit->slot_ref[drive].identity != current_ref.identity) {
        return DOS_CTL_ID_MISMATCH;
    }
    if (!ensure_media_id(ctx, drive, current_ref)) {
        return DOS_CTL_CHECKSUM;
    }
    if (unit->hdr_id[job][0] != unit->media_id[drive][0] || unit->hdr_id[job][1] != unit->media_id[drive][1]) {
        return DOS_CTL_ID_MISMATCH;
    }
    if (!diskimage_sector_offset(model_image_type(unit->model), trk, sec, &dummy_offset)) {
        return DOS_CTL_NO_HEADER;
    }
    if (op == DOS_JOB_SECSEK) {
        return DOS_CTL_OK;
    }

    // Execute 256-byte `READ`, `WRITE` (mapping read-only host mounts to `8` -> `26,WRITE PROTECT ON`),
    // or `WVERFY` comparison against the backing slot.
    if (op == DOS_JOB_READ) {
        ++ctx->sector_io_count;
        const dos_media_result_t rd = dos_media_read(ctx->media, current_ref, trk, sec, unit->bufs[job]);
        if (rd == DOS_MEDIA_OK) {
            return DOS_CTL_OK;
        }
        // `current_ref` was resolved in this synchronous call and `diskimage_sector_offset`
        // already validated `(trk, sec)`, so only `IO_ERROR` can remain.
        vet(rd == DOS_MEDIA_IO_ERROR, "unexpected DOS read result (%d)", (int)rd);
        return DOS_CTL_CHECKSUM;
    }

    if (op == DOS_JOB_WRITE) {
        ++ctx->sector_io_count;
        const dos_media_result_t wr = dos_media_write(ctx->media, current_ref, trk, sec, unit->bufs[job]);
        if (wr == DOS_MEDIA_OK) {
            return DOS_CTL_OK;
        }
        if (wr == DOS_MEDIA_READ_ONLY) {
            return DOS_CTL_WRITE_PROTECT;
        }
        // Writes share the same live `current_ref` and pre-checked geometry as reads.
        vet(wr == DOS_MEDIA_IO_ERROR, "unexpected DOS write result (%d)", (int)wr);
        return DOS_CTL_VERIFY;
    }

    vet(op == DOS_JOB_WVERFY, "unsupported job command $%02x", cmd);
    uint8_t verify_buf[DISKIMAGE_SECTOR_SIZE];
    ++ctx->sector_io_count;
    const dos_media_result_t rd = dos_media_read(ctx->media, current_ref, trk, sec, verify_buf);
    if (rd != DOS_MEDIA_OK) {
        return DOS_CTL_CHECKSUM;
    }
    return memcmp(verify_buf, unit->bufs[job], DISKIMAGE_SECTOR_SIZE) == 0 ? DOS_CTL_OK : DOS_CTL_VERIFY;
}
