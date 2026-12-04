// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "dos_core_test.h"

#include "ieee/dos_internal.h"

/** In-memory backing image context for `dos_media_bank_t` tests. */
typedef struct {
    uint8_t* bytes;
    uint32_t size;
    uint32_t reads;
    uint32_t writes;
    uint32_t fail_read_offset;
    bool fail_read_enabled;
    bool read_only;
} dos_mem_image_t;

/** Read callback for `dos_mem_image_t`. */
static bool dos_read_cb(void* const context, const uint32_t offset, void* const buf, const size_t len) {
    dos_mem_image_t* const img = context;
    if (offset > img->size || len > img->size - offset) {
        return false;
    }
    ++img->reads;
    if (img->fail_read_enabled && offset == img->fail_read_offset) {
        return false;
    }
    memcpy(buf, img->bytes + offset, len);
    return true;
}

/** Write callback for `dos_mem_image_t`. */
static bool dos_write_cb(void* const context, const uint32_t offset, const void* const buf, const size_t len) {
    dos_mem_image_t* const img = context;
    if (img->read_only || offset > img->size || len > img->size - offset) {
        return false;
    }
    ++img->writes;
    memcpy(img->bytes + offset, buf, len);
    return true;
}

/** Flush callback for `dos_mem_image_t`. */
static bool dos_flush_cb(void* const context) {
    (void)context;
    return true;
}

/** Mount a fresh native BAM/header-initialized D64/D80/D82 fixture into slot 0 of `bank`. */
static void mount_formatted_slot(dos_media_bank_t* const bank, dos_mem_image_t* const img,
                                 const unsigned int model_idx) {
    const diskimage_type_t type = model_idx == 0   ? diskimage_type_d64
                                  : model_idx == 1 ? diskimage_type_d80
                                                   : diskimage_type_d82;
    const uint32_t size = diskimage_size(type);
    img->bytes = calloc(1, size);
    ck_assert_ptr_nonnull(img->bytes);
    img->size = size;
    img->fail_read_enabled = false;
    img->read_only = false;

    dos_media_io_t io = {0};
    ck_assert(diskimage_open(&io.image, dos_read_cb, img, size));
    io.image.write = dos_write_cb;
    io.flush = dos_flush_cb;
    ck_assert_int_eq(dos_media_set_slot(bank, 0u, 0u, &io), DOS_MEDIA_OK);

    // Seed Disk ID `"ID"` and format version in the directory header so `INITDR` succeeds,
    // then build the native BAM through `dos_newmap` itself.
    uint32_t hdr_off, dir1_off;
    const unsigned int dir_trk = model_idx == 0 ? 18u : 39u;
    ck_assert(diskimage_sector_offset(type, dir_trk, 0u, &hdr_off));
    ck_assert(diskimage_sector_offset(type, dir_trk, 1u, &dir1_off));
    img->bytes[dir1_off + 1u] = 0xffu;
    if (model_idx == 0) {
        img->bytes[hdr_off + 162u] = 'I';
        img->bytes[hdr_off + 163u] = 'D';
        img->bytes[hdr_off + 165u] = '2';
        img->bytes[hdr_off + 166u] = 'A';
    } else {
        img->bytes[hdr_off] = 38u;
        img->bytes[hdr_off + 1u] = 0u;
        img->bytes[hdr_off + 2u] = 'C';
        img->bytes[hdr_off + 24u] = 'I';
        img->bytes[hdr_off + 25u] = 'D';
        img->bytes[hdr_off + 27u] = '2';
        img->bytes[hdr_off + 28u] = 'C';
    }

    dos_unit_t tmp;
    dos_init(&tmp, (dos_model_t)(DOS_MODEL_4040 + model_idx), 0u);
    tmp.dskid[0][0] = 'I';
    tmp.dskid[0][1] = 'D';
    *dos_cmdnum_ptr(&tmp) = DOS_UNUSED;
    dos_ctx_t ctx = {.unit = &tmp, .media = bank, .unit_index = 0u, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) != 0) {
        ck_abort_msg("unexpected CMDERR unwind");
    }
    ck_assert_int_eq(dos_media_reference(bank, 0u, 0u, &tmp.slot_ref[0]), DOS_MEDIA_OK);
    dos_newmap(&ctx);
    if (model_idx == 0) {
        tmp.track = 18u;
        tmp.sector = 1u;
        dos_usedts(&ctx);
        tmp.sector = 0u;
        dos_usedts(&ctx);
        tmp.bufs[DOS_BAM0_BUF][2] = 'A';
        tmp.bufs[DOS_BAM0_BUF][162] = 'I';
        tmp.bufs[DOS_BAM0_BUF][163] = 'D';
        tmp.bufs[DOS_BAM0_BUF][165] = '2';
        tmp.bufs[DOS_BAM0_BUF][166] = 'A';
        tmp.track = 18u;
        tmp.sector = 0u;
        dos_seth(&tmp, DOS_BAM0_BUF);
        dos_mo10(&ctx, 0u);
    } else {
        // Mirror `DOS_8250/new:NEW3..N160`: mark `39/0` and every `38/{0,3,6,9}` BAM sector used!
        tmp.track = 39u;
        tmp.sector = 0u;
        dos_usedts(&ctx);
        const unsigned int bam_parts = model_idx == 1 ? 2u : 4u;
        for (unsigned int part = 0u; part < bam_parts; ++part) {
            tmp.track = 38u;
            tmp.sector = (uint8_t)(3u * part);
            dos_usedts(&ctx);
        }
        tmp.track = 39u;
        tmp.sector = 1u;
        dos_usedts(&ctx);
        dos_scrbam(&ctx);
    }
}

/** Drain status channel `ERRCHN` through `GETERC` into a null-terminated string. */
static void drain_status(dos_unit_t* const unit, char out[64]) {
    size_t n = 0u;
    for (;;) {
        ck_assert_uint_lt(n, 63u);
        const bool eoi = (unit->chnrdy[DOS_ERRCHN] & DOS_EOISND) == 0u;
        out[n++] = (char)unit->chndat[DOS_ERRCHN];
        dos_geterc(unit);
        if (eoi) {
            break;
        }
    }
    out[n] = '\0';
}

/** Verify power-on status auto-clear, BAM free counts, `INTTS`/`NXTTS`/`FRETS`, and BAM version guard. */
START_TEST(bam_and_version_contracts) {
    dos_media_bank_t bank = {0};
    dos_mem_image_t img = {0};
    mount_formatted_slot(&bank, &img, _i);

    dos_unit_t unit;
    dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + _i), 0u);
    char status[64];
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "73,CBM DOS V2,00,00\r" : "73,CBM DOS V2.7,00,00,0\r");
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,0\r");

    dos_ctx_t ctx = {.unit = &unit, .media = &bank, .unit_index = 0u, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) != 0) {
        ck_abort_msg("unexpected CMDERR unwind");
    }
    dos_initdr(&ctx);
    dos_numfre(&ctx);
    const uint16_t expected_free = _i == 0 ? 664u : _i == 1 ? 2052u : 4133u;
    ck_assert_uint_eq(unit.nbtemp, expected_free);

    // Allocate initial sector (`17,0` on 4040, `38,1` on 8050/8250 because `38,0` is BAM!) and free it back.
    dos_intts(&ctx);
    ck_assert_uint_eq(unit.track, _i == 0 ? 17u : 38u);
    ck_assert_uint_eq(unit.sector, _i == 0 ? 0u : 1u);
    dos_numfre(&ctx);
    ck_assert_uint_eq(unit.nbtemp, expected_free - 1u);
    dos_frets(&ctx);
    dos_numfre(&ctx);
    ck_assert_uint_eq(unit.nbtemp, expected_free);

    // Corrupt byte 2 of cached `BAM0` to `'Z'` and verify `SETJOB` `WRITE` unwinds with `73`.
    unit.bufs[DOS_BAM0_BUF][2] = 'Z';
    unit.track = 1u;
    unit.sector = 0u;
    dos_seth(&unit, 0u);
    if (setjmp(ctx.cmderr_env) == 0) {
        dos_setjob(&ctx, DOS_JOB_WRITE, 0u);
        ck_abort_msg("expected version mismatch unwind");
    }
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "73,CBM DOS V2,01,00\r" : "73,CBM DOS V2.7,01,00,0\r");

    free(img.bytes);
}
END_TEST

/** Verify 1-byte `X, 0, 2, X` `GETBYT` wrap, deferred `STRDBL` prefetch failure, and `LOOKUP` zero-track stall. */
START_TEST(streams_prefetch_and_lookup_stall) {
    dos_media_bank_t bank = {0};
    dos_mem_image_t img = {0};
    mount_formatted_slot(&bank, &img, _i);
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;

    // Write a 1-byte file at `1/0` (`0, 2, 0x5A`) and a 2-sector file at `1/1 -> 1/2`.
    uint32_t s10, s11, s12, dir_off;
    ck_assert(diskimage_sector_offset(type, 1u, 0u, &s10));
    ck_assert(diskimage_sector_offset(type, 1u, 1u, &s11));
    ck_assert(diskimage_sector_offset(type, 1u, 2u, &s12));
    ck_assert(diskimage_sector_offset(type, _i == 0 ? 18u : 39u, 1u, &dir_off));
    img.bytes[s10 + 0u] = 0u;
    img.bytes[s10 + 1u] = 2u;
    img.bytes[s10 + 2u] = 0x5au;
    img.bytes[s11 + 0u] = 1u;
    img.bytes[s11 + 1u] = 2u;
    memset(&img.bytes[s11 + 2u], 0x33, 254u);
    img.bytes[s12 + 0u] = 0u;
    img.bytes[s12 + 1u] = 2u;
    img.bytes[s12 + 2u] = 0x77u;

    dos_unit_t unit;
    dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + _i), 0u);
    dos_ctx_t ctx = {.unit = &unit, .media = &bank, .unit_index = 0u, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) != 0) {
        ck_abort_msg("unexpected CMDERR unwind");
    }
    dos_initdr(&ctx);

    // Open `1/0` through `OPNIRD` (`OPNRCH` setup) and verify `0x5A, 0, 2, 0x5A` with EOI on the 4th byte.
    unit.track = 1u;
    unit.sector = 0u;
    dos_opnird(&ctx);
    unit.buftab[dos_getact(&unit)] = 0u; // Match `OPNRCH` post-`RDBYT` wrapped pointer (`0`).
    const uint8_t lx = unit.lindx;
    const uint8_t expected_one[4] = {0x5au, 0u, 2u, 0x5au};
    for (unsigned int i = 0u; i < 4u; ++i) {
        const bool eoi = (unit.chnrdy[lx] & DOS_EOISND) == 0u;
        ck_assert_uint_eq(unit.chndat[lx], expected_one[i]);
        ck_assert_int_eq(eoi, i == 3u);
        if (!eoi) {
            unit.chndat[lx] = dos_rdbyt(&ctx);
        }
    }
    dos_freich(&unit);

    // Inject a read failure on `1/2`: `STRDBL` must succeed on `1/1` while deferring `23,READ ERROR` to `DBLBUF`.
    img.fail_read_enabled = true;
    img.fail_read_offset = s12;
    unit.track = 1u;
    unit.sector = 1u;
    dos_opnird(&ctx);
    unit.buftab[dos_getact(&unit)] = 3u;
    for (unsigned int i = 0u; i < 252u; ++i) {
        ck_assert_uint_eq(dos_rdbyt(&ctx), 0x33u);
    }
    if (setjmp(ctx.cmderr_env) == 0) {
        (void)dos_rdbyt(&ctx);
        ck_abort_msg("expected deferred prefetch read error at sector seam");
    }
    img.fail_read_enabled = false;
    char status[64];
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "23,READ ERROR,01,02\r" : "23,READ ERROR,01,02,0\r");

    // Populate a directory entry with `FILTRK == 0` (`"ZERO"`) and verify `LOOKUP` sets `unit.stalled` instead of
    // hanging.
    uint8_t* const entry = &img.bytes[dir_off + 2u];
    entry[0] = 0x82u;
    entry[1] = 0u;
    entry[2] = 0u;
    memset(&entry[3], 0xa0u, 16u);
    memcpy(&entry[3], "ZERO", 4u);
    memcpy(unit.bufs[DOS_CMD_BUF], "0:ZERO", 6u);
    unit.buftab[DOS_CMD_BUF] = 6u;
    if (setjmp(ctx.cmderr_env) != 0) {
        ck_abort_msg("unexpected CMDERR unwind");
    }
    dos_cmdset(&ctx);
    unit.f2cnt = 1u;
    dos_alldrs(&unit);
    if (setjmp(ctx.cmderr_env) == 0) {
        dos_lookup(&ctx);
        ck_abort_msg("expected zero-track LOOKUP stall to unwind");
    }
    ck_assert(unit.stalled);

    free(img.bytes);
}
END_TEST

/** Verify `SETJOB` `WRITE`-only `MAXSEC` check (`SEEK`/`READ` vs `WRITE`) and `RDBUF` `STRTIT` block counting. */
START_TEST(setjob_sector_bounds_and_rdbuf_counts) {
    dos_media_bank_t bank = {0};
    dos_mem_image_t img = {0};
    mount_formatted_slot(&bank, &img, _i);

    dos_unit_t unit;
    dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + _i), 0u);
    dos_ctx_t ctx = {.unit = &unit, .media = &bank, .unit_index = 0u, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) != 0) {
        ck_abort_msg("unexpected CMDERR unwind");
    }

    // `INITDR` (`ITRIAL` `SEEK` on track 39 where `MAXSEC == 27`) must succeed even when `SECTOR == 28`.
    unit.sector = 28u;
    dos_initdr(&ctx);

    // Out-of-range `READ` (`sector = 29`) skips `SETJOB` `MAXSEC` and fails at the controller with `20,READ ERROR`,
    // whereas out-of-range `WRITE` (`sector = 29`) fails inside `SETJOB` with `66,ILLEGAL TRACK OR SECTOR`.
    unit.track = 1u;
    unit.sector = 29u;
    dos_seth(&unit, 0u);
    if (setjmp(ctx.cmderr_env) == 0) {
        (void)dos_doit(&ctx, DOS_JOB_READ, 0u);
        ck_abort_msg("expected controller 20,READ ERROR on out-of-range READ");
    }
    char status[64];
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "20,READ ERROR,01,29\r" : "20,READ ERROR,01,29,0\r");

    unit.track = 1u;
    unit.sector = 29u;
    dos_seth(&unit, 0u);
    if (setjmp(ctx.cmderr_env) == 0) {
        dos_setjob(&ctx, DOS_JOB_WRITE, 0u);
        ck_abort_msg("expected 66,ILLEGAL TRACK OR SECTOR on out-of-range WRITE");
    }
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "66,ILLEGAL TRACK OR SECTOR,01,29\r" : "66,ILLEGAL TRACK OR SECTOR,01,29,0\r");

    // `RDBUF` shares `STRTIT` with `WRTBUF`, incrementing `NBKL/NBKH` for sequential types (`< RELTYP`)
    // across `256` reads (for `APPEND`) while leaving `RELTYP` (`RECL/RECH`) untouched.
    if (setjmp(ctx.cmderr_env) != 0) {
        ck_abort_msg("unexpected CMDERR unwind");
    }
    unit.sa = 2u;
    dos_getrch(&ctx, 1u);
    const uint8_t lx = unit.lindx;
    unit.filtyp[lx] = (uint8_t)(DOS_SEQTYP << 1u);
    unit.track = 1u;
    unit.sector = 0u;
    dos_sethdr(&unit);
    for (unsigned int n = 0u; n < 257u; ++n) {
        dos_rdbuf(&ctx);
    }
    ck_assert_uint_eq(unit.nbkl[lx], 1u);
    ck_assert_uint_eq(unit.nbkh[lx], 1u);
    unit.filtyp[lx] = (uint8_t)(DOS_RELTYP << 1u);
    dos_rdbuf(&ctx);
    ck_assert_uint_eq(unit.nbkl[lx], 1u);
    ck_assert_uint_eq(unit.nbkh[lx], 1u);
    dos_frechn(&unit);

    free(img.bytes);
}
END_TEST

/** Verify physical `media_id` caching, `sector_io_count`, zero replacement I/O, and cyclic D80/D82 BAM stall guard. */
START_TEST(cached_media_id_and_cyclic_bam_stall) {
    dos_media_bank_t bank = {0};
    dos_mem_image_t img = {0};
    mount_formatted_slot(&bank, &img, _i);
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;

    dos_unit_t unit;
    dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + _i), 0u);
    dos_ctx_t ctx = {.unit = &unit, .media = &bank, .unit_index = 0u, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) != 0) {
        ck_abort_msg("unexpected CMDERR unwind");
    }
    dos_initdr(&ctx);

    // Overwrite directory-header ID bytes on disk and arm a read error on `(DIRTRK, 0)`:
    // reading `(1, 0)` must still succeed in exactly 1 media read because physical GCR
    // header IDs are cached per mount generation rather than re-read from `(DIRTRK, 0)`.
    uint32_t hdr_off;
    const unsigned int dir_trk = _i == 0 ? 18u : 39u;
    ck_assert(diskimage_sector_offset(type, dir_trk, 0u, &hdr_off));
    memset(&img.bytes[hdr_off], 0xee, DISKIMAGE_SECTOR_SIZE);
    img.fail_read_enabled = true;
    img.fail_read_offset = hdr_off;
    img.reads = 0u;
    ctx.sector_io_count = 0u;
    unit.track = 1u;
    unit.sector = 0u;
    dos_seth(&unit, 0u);
    ck_assert_uint_eq(dos_doit(&ctx, DOS_JOB_READ, 0u), DOS_CTL_OK);
    ck_assert_uint_eq(img.reads, 1u);
    ck_assert_uint_eq(ctx.sector_io_count, 1u);
    img.fail_read_enabled = false;

    // Replacing slot 0 with a new disk must fail an old job (including during `VALIDATE`,
    // where `CMDNUM == VAL`) with `29, DISK ID MISMATCH` before performing any reads or
    // writes on the replacement medium.
    dos_media_bank_t repl_bank = {0};
    dos_mem_image_t repl_img = {0};
    mount_formatted_slot(&repl_bank, &repl_img, _i);
    repl_img.reads = 0u;
    repl_img.writes = 0u;
    *dos_cmdnum_ptr(&unit) = _i == 0 ? 1u : 0u; // Arm `VAL` to cover `JERROR` recovery guard too.
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 0u, &repl_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    if (setjmp(ctx.cmderr_env) == 0) {
        (void)dos_doit(&ctx, DOS_JOB_READ, 0u);
        ck_abort_msg("expected 29, DISK ID MISMATCH on stale mount generation");
    }
    ck_assert_uint_eq(repl_img.reads + repl_img.writes, 0u);
    ck_assert_uint_eq(dos_cmdnum(&unit), DOS_UNUSED);
    char status[64];
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "29, DISK ID MISMATCH,01,00\r" : "29, DISK ID MISMATCH,01,00,0\r");

    // On DOS 2.7 (`8050`/`8250`), a corrupt self-linked BAM (`38/0 -> 38/0` with `bam[5] = 40`)
    // must set `unit.stalled` and unwind instead of spinning infinitely in `SETMAP`/`NF05`.
    if (_i != 0) {
        uint32_t bam0_off;
        ck_assert(diskimage_sector_offset(type, 38u, 0u, &bam0_off));
        repl_img.bytes[bam0_off + 0u] = 38u;
        repl_img.bytes[bam0_off + 1u] = 0u;
        repl_img.bytes[bam0_off + 4u] = 1u;
        repl_img.bytes[bam0_off + 5u] = 40u;
        dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + _i), 0u);
        if (setjmp(ctx.cmderr_env) == 0) {
            dos_initdr(&ctx);
            ck_abort_msg("expected cyclic BAM chain to stall and unwind");
        }
        ck_assert(unit.stalled);
    }

    free(repl_img.bytes);
    free(img.bytes);
}
END_TEST

/** Send a complete channel-15 command or `OPEN` through public `dos_input_*`/`dos_listen_put` and measure all slices.
 */
static unsigned int run_dos_cmd(dos_unit_t* const unit, dos_media_bank_t* const bank, dos_mem_image_t* const img0,
                                dos_mem_image_t* const img1, const uint8_t sec_cmd, const char* const text,
                                uint32_t* const dispatch_io_out, uint32_t* const max_work_io_out) {
    dos_input_address(unit, bank, unit->model, sec_cmd, true);
    const size_t len = strlen(text);
    for (size_t i = 0u; i < len; ++i) {
        ck_assert(dos_listen_put(unit, bank, (uint8_t)text[i], i + 1u == len));
    }
    const uint32_t dispatch_before =
        (img0 ? img0->reads + img0->writes : 0u) + (img1 ? img1->reads + img1->writes : 0u);
    dos_input_dispatch(unit, bank, 0u);
    const uint32_t dispatch_after = (img0 ? img0->reads + img0->writes : 0u) + (img1 ? img1->reads + img1->writes : 0u);

    unsigned int slices = 0u;
    uint32_t max_work_io = 0u;
    while (dos_work_pending(unit) && !unit->stalled) {
        const uint32_t before = (img0 ? img0->reads + img0->writes : 0u) + (img1 ? img1->reads + img1->writes : 0u);
        dos_work_slice(unit, bank, 0u);
        const uint32_t after = (img0 ? img0->reads + img0->writes : 0u) + (img1 ? img1->reads + img1->writes : 0u);
        if (after - before > max_work_io) {
            max_work_io = after - before;
        }
        ++slices;
        ck_assert_uint_lt(slices, 10000u);
    }
    if (dispatch_io_out != NULL) {
        *dispatch_io_out = dispatch_after - dispatch_before;
    }
    if (max_work_io_out != NULL) {
        *max_work_io_out = max_work_io;
    }
    return slices;
}

/** Verify bounded cooperative slicing across `NEW`, `APPEND`, `COPY`, `@:` `CLOSE`, `VALIDATE`, `SCRATCH`, `DUPLICATE`,
 * and policy rejections. */
START_TEST(commands_slicing_replace_and_policy_contracts) {
    dos_media_bank_t bank = {0};
    dos_mem_image_t img0 = {0}, img1 = {0};
    mount_formatted_slot(&bank, &img0, _i);

    // Mount a second formatted disk in slot 1 of `bank`.
    dos_media_bank_t tmp_bank = {0};
    mount_formatted_slot(&tmp_bank, &img1, _i);
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, &tmp_bank.units[0].slots[0].io), DOS_MEDIA_OK);

    dos_unit_t unit;
    dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + _i), 0u);
    char status[64];

    // Verify host code/memory policy rejections (`30`) vs unknown commands (`31`).
    static const char* const rejected_30[] = {"M-R", "M-W", "M-E", "B-E", "U3", "UC", "U8", "UH", "U?"};
    for (size_t i = 0u; i < count_of(rejected_30); ++i) {
        (void)run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, rejected_30[i], NULL, NULL);
        drain_status(&unit, status);
        ck_assert_str_eq(status, _i == 0 ? "30,SYNTAX ERROR,00,00\r" : "30,SYNTAX ERROR,00,00,0\r");
    }
    (void)run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, "&UTIL", NULL, NULL);
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "31,SYNTAX ERROR,00,00\r" : "30,SYNTAX ERROR,00,00,0\r");
    (void)run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, "?", NULL, NULL);
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "31,SYNTAX ERROR,00,00\r" : "31,SYNTAX ERROR,00,00,0\r");

    // Full `NEW` (`N0:PRIMARY,ID`) must yield across bounded `<= DOS_SLICE_SECTORS` passes (including initial
    // dispatch and final metadata slices) and reject interleaved `"I1"` commands mid-format without touching drive 1.
    img1.writes = 0u;
    dos_input_address(&unit, &bank, unit.model, 0x6fu, true);
    for (const char* p = "N0:PRIMARY,ID"; *p != '\0'; ++p) {
        ck_assert(dos_listen_put(&unit, &bank, (uint8_t)*p, p[1] == '\0'));
    }
    uint32_t before_io = img0.reads + img0.writes + img1.reads + img1.writes;
    dos_input_dispatch(&unit, &bank, 0u);
    uint32_t dispatch_io = 0u;
    uint32_t max_io = (img0.reads + img0.writes + img1.reads + img1.writes) - before_io;
    ck_assert(dos_work_pending(&unit));

    // Attempt an interleaved `"I1"` while `N0` is mid-format: listener entry must refuse it and leave drive 1
    // untouched.
    dos_input_address(&unit, &bank, unit.model, 0x6fu, true);
    ck_assert(!dos_listen_put(&unit, &bank, 'I', false));
    ck_assert(!dos_listen_put(&unit, &bank, '1', true));
    dos_input_dispatch(&unit, &bank, 0u);

    const unsigned int soft_slice_max = DOS_SLICE_SECTORS + 8u;
    unsigned int fmt_slices = 0u;
    while (dos_work_pending(&unit)) {
        before_io = img0.reads + img0.writes + img1.reads + img1.writes;
        dos_work_slice(&unit, &bank, 0u);
        const uint32_t step_io = (img0.reads + img0.writes + img1.reads + img1.writes) - before_io;
        if (step_io > max_io) {
            max_io = step_io;
        }
        ++fmt_slices;
    }
    ck_assert_uint_gt(fmt_slices, 50u);
    ck_assert_uint_le(max_io, soft_slice_max);
    ck_assert_uint_eq(img1.writes, 0u);
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,0\r");
    // Short `NEW` without `,ID` runs bounded `N110..N160` metadata initialization synchronously (`0` pending slices).
    ck_assert_uint_eq(run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, "N0:PRIMARY", NULL, NULL), 0u);
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,0\r");
    (void)run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, "I1", NULL, NULL);
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,1\r");

    // Write a 20-sector file `0:BIG` (`> DOS_SLICE_SECTORS`), append to it (slicing `APPEND`), copy it (slicing
    // `COPY`), and validate/scratch across outer-loop yields.
    const unsigned int big_sectors = 20u;
    (void)run_dos_cmd(&unit, &bank, &img0, &img1, 0xf2u, "0:BIG,S,W", NULL, NULL);
    dos_input_address(&unit, &bank, unit.model, 0x62u, true);
    for (unsigned int i = 0u; i < big_sectors * 254u; ++i) {
        ck_assert(dos_listen_put(&unit, &bank, (uint8_t)(i & 0xffu), i + 1u == big_sectors * 254u));
    }
    dos_input_dispatch(&unit, &bank, 0u);
    dos_input_address(&unit, &bank, unit.model, 0xe2u, true);
    dos_input_dispatch(&unit, &bank, 0u);

    const unsigned int app_slices = run_dos_cmd(&unit, &bank, &img0, &img1, 0xf2u, "0:BIG,S,A", &dispatch_io, &max_io);
    ck_assert_uint_gt(app_slices, 0u);
    ck_assert_uint_le(dispatch_io, soft_slice_max);
    ck_assert_uint_le(max_io, soft_slice_max);
    dos_input_address(&unit, &bank, unit.model, 0x62u, true);
    ck_assert(dos_listen_put(&unit, &bank, 0xa5u, true));
    dos_input_dispatch(&unit, &bank, 0u);
    dos_input_address(&unit, &bank, unit.model, 0xe2u, true);
    dos_input_dispatch(&unit, &bank, 0u);

    const unsigned int cpy_slices =
        run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, "C1:COPY=0:BIG", &dispatch_io, &max_io);
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,1\r");
    ck_assert_uint_gt(cpy_slices, 0u);
    ck_assert_uint_le(dispatch_io, soft_slice_max);
    ck_assert_uint_le(max_io, soft_slice_max);

    // Bug 15 regression: `@0:BIG,S,W` with corrupted zero replacement track in directory reports `67` before `DELFIL`.
    (void)run_dos_cmd(&unit, &bank, &img0, &img1, 0xf2u, "@0:BIG,S,W", NULL, NULL);
    dos_input_address(&unit, &bank, unit.model, 0x62u, true);
    ck_assert(dos_listen_put(&unit, &bank, 0x11u, true));
    dos_input_dispatch(&unit, &bank, 0u);
    uint32_t dir1_off;
    ck_assert(diskimage_sector_offset(bank.units[0].slots[0].io.image.type, _i == 0 ? 18u : 39u, 1u, &dir1_off));
    const uint8_t saved_repl_trk = img0.bytes[dir1_off + 2u + 26u];
    const uint8_t saved_repl_sec = img0.bytes[dir1_off + 2u + 27u];
    img0.bytes[dir1_off + 2u + 26u] = 0u;
    dos_input_address(&unit, &bank, unit.model, 0xe2u, true);
    dos_input_dispatch(&unit, &bank, 0u);
    drain_status(&unit, status);
    char expected_67[64];
    snprintf(expected_67, sizeof(expected_67),
             _i == 0 ? "67,ILLEGAL TRACK OR SECTOR,00,%02u\r" : "67,ILLEGAL TRACK OR SECTOR,00,%02u,0\r",
             saved_repl_sec);
    ck_assert_str_eq(status, expected_67);

    // Restore directory entry to normal closed state, validate (`V0`), and scratch (`S0:BIG`).
    img0.bytes[dir1_off + 2u + 0u] = 0x81u;
    img0.bytes[dir1_off + 2u + 26u] = 0u;
    img0.bytes[dir1_off + 2u + 27u] = 0u;
    (void)saved_repl_trk;
    const unsigned int val_slices = run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, "V0", &dispatch_io, &max_io);
    ck_assert_uint_gt(val_slices, 0u);
    ck_assert_uint_le(dispatch_io, soft_slice_max);
    ck_assert_uint_le(max_io, soft_slice_max);
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,0\r");

    // Verify DOS 2.7 `C0:*=1:*` target-collision stall vs 4040 `63,FILE EXISTS`.
    (void)run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, "C0:COPY=1:COPY", NULL, NULL);
    (void)run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, "C0:*=1:*", NULL, NULL);
    if (_i == 0) {
        ck_assert(!unit.stalled);
        drain_status(&unit, status);
        ck_assert_str_eq(status, "63, FILE EXISTS,00,00\r");
    } else {
        ck_assert(unit.stalled);
        dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + _i), 0u);
    }

    const unsigned int scr_slices = run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, "S0:BIG", &dispatch_io, &max_io);
    ck_assert_uint_gt(scr_slices, 0u);
    ck_assert_uint_le(dispatch_io, soft_slice_max);
    ck_assert_uint_le(max_io, soft_slice_max);
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "01, FILES SCRATCHED,01,00\r" : "01, FILES SCRATCHED,01,00,0\r");

    // Build an 18-sector linked directory (`dir_trk/1 -> 2 -> ... -> 18`, `> DOS_SLICE_SECTORS`) and verify
    // non-matching `OPEN` slices cooperatively within `DOS_SLICE_SECTORS` on every slice.
    const unsigned int dir_trk = _i == 0 ? 18u : 39u;
    const unsigned int scan_dir_sectors = 18u;
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;
    for (unsigned int s = 1u; s <= scan_dir_sectors; ++s) {
        uint32_t off;
        ck_assert(diskimage_sector_offset(type, dir_trk, s, &off));
        memset(&img0.bytes[off], 0, DISKIMAGE_SECTOR_SIZE);
        img0.bytes[off + 0u] = s < scan_dir_sectors ? (uint8_t)dir_trk : 0u;
        img0.bytes[off + 1u] = s < scan_dir_sectors ? (uint8_t)(s + 1u) : 0xffu;
        img0.bytes[off + 2u] = 0xc1u; // Closed, locked `SEQ` entry `"OTHER"`.
        img0.bytes[off + 3u] = 1u;
        img0.bytes[off + 4u] = 0u;
        memset(&img0.bytes[off + 5u], 0xa0u, 16u);
        memcpy(&img0.bytes[off + 5u], "OTHER", 5u);
    }
    const unsigned int open_scan_slices =
        run_dos_cmd(&unit, &bank, &img0, &img1, 0xf2u, "0:MISSING,S,R", &dispatch_io, &max_io);
    ck_assert_uint_ge(open_scan_slices, 1u);
    ck_assert_uint_le(dispatch_io, DOS_SLICE_SECTORS);
    ck_assert_uint_le(max_io, DOS_SLICE_SECTORS);
    drain_status(&unit, status);
    ck_assert_str_eq(status, _i == 0 ? "62, FILE NOT FOUND,00,00\r" : "62, FILE NOT FOUND,00,00,0\r");

    // Link `dir_trk/2 -> dir_trk/2` with a populated non-matching locked entry `"OTHER"` and verify
    // both `OPEN` (`FFST`) and `SCRATCH` (`FFRE`) set `unit.stalled` instead of hanging!
    uint32_t dir2_off;
    ck_assert(diskimage_sector_offset(type, dir_trk, 2u, &dir2_off));
    img0.bytes[dir2_off + 0u] = (uint8_t)dir_trk;
    img0.bytes[dir2_off + 1u] = 2u;
    (void)run_dos_cmd(&unit, &bank, &img0, &img1, 0xf2u, "0:MISSING,S,R", NULL, NULL);
    ck_assert(unit.stalled);
    dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + _i), 0u);
    (void)run_dos_cmd(&unit, &bank, &img0, &img1, 0x6fu, "S0:OT*", NULL, NULL);
    ck_assert(unit.stalled);

    free(img1.bytes);
    free(img0.bytes);
}
END_TEST

/** Exercise multi-slice write-OPEN directory scan, busy `dos_status` isolation, reread, and `NXDRBK` extension. */
START_TEST(write_open_directory_slice_budget) {
    const unsigned int model = (unsigned int)_i / 2u;
    const bool deleted_slot = (unsigned int)_i % 2u == 0u;
    dos_media_bank_t bank = {0};
    dos_mem_image_t img = {0};
    mount_formatted_slot(&bank, &img, model);
    dos_unit_t unit;
    dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + model), 0u);
    (void)run_dos_cmd(&unit, &bank, &img, NULL, 0x6fu, "I0", NULL, NULL);
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;
    const uint8_t directory_track = model == 0u ? 18u : 39u;
    const unsigned int directory_sectors = 17u;
    dos_ctx_t ctx = {.unit = &unit, .media = &bank, .unit_index = 0u, .trap_armed = true};
    ck_assert_int_eq(setjmp(ctx.cmderr_env), 0);

    // Fill 17 directory sectors (`> DOS_SLICE_SECTORS`, leaving sector 18 free on D64 for `NXDRBK`)
    // so write-OPEN slices across `FFST` and exercises either `DELSEC` reread or a second scan + extension.
    for (unsigned int sector = 1u; sector <= directory_sectors; ++sector) {
        uint32_t offset;
        ck_assert(diskimage_sector_offset(type, directory_track, sector, &offset));
        uint8_t* const page = img.bytes + offset;
        memset(page, 0, DISKIMAGE_SECTOR_SIZE);
        page[0] = sector < directory_sectors ? directory_track : 0u;
        page[1] = sector < directory_sectors ? (uint8_t)(sector + 1u) : 0xffu;
        for (unsigned int slot = 0u; slot < 8u; ++slot) {
            uint8_t* const entry = page + 2u + slot * 32u;
            entry[0] = 0xc1u;
            entry[1] = 1u;
            memset(entry + 3u, 0xa0u, 16u);
            memcpy(entry + 3u, "OTHER", 5u);
        }
        if (deleted_slot && sector == 1u) {
            page[2] = 0u;
        }
        unit.track = directory_track;
        unit.sector = (uint8_t)sector;
        dos_usedts(&ctx);
    }
    dos_mapout(&ctx);

    dos_input_address(&unit, &bank, unit.model, 0xf2u, true);
    for (const char* p = "0:BUDGET,S,W"; *p != '\0'; ++p) {
        ck_assert(dos_listen_put(&unit, &bank, (uint8_t)*p, p[1] == '\0'));
    }
    const uint32_t dispatch_before = img.reads + img.writes;
    dos_input_dispatch(&unit, &bank, 0u);
    ck_assert_uint_le(img.reads + img.writes - dispatch_before, DOS_SLICE_SECTORS);
    ck_assert(dos_work_pending(&unit));

    // Formatting a host status while cooperative scan/ADDFIL work is pending must not clobber `track`/`sector`.
    dos_status(&unit, unit.model, DOS_STATUS_READ_ERROR, 0u, 0u);

    unsigned int slices = 0u;
    uint32_t max_io = 0u;
    while (dos_work_pending(&unit)) {
        const uint32_t before = img.reads + img.writes;
        dos_work(&unit, &bank);
        const uint32_t step = img.reads + img.writes - before;
        if (step > max_io) {
            max_io = step;
        }
        ++slices;
    }
    ck_assert_uint_gt(slices, 0u);
    ck_assert_uint_le(max_io, DOS_SLICE_SECTORS + 8u);
    ck_assert(!dos_stalled(&unit));
    const uint8_t channel = dos_find_channel(&unit, 2u);
    ck_assert_uint_ne(channel, DOS_UNUSED);
    uint32_t directory_offset;
    ck_assert(diskimage_sector_offset(type, directory_track, unit.dsec[channel], &directory_offset));
    const uint8_t* const entry = img.bytes + directory_offset + unit.dind[channel] + (model == 0u ? 2u : 0u);

    // Closing must publish a closed SEQ entry and its byte, regardless of the yields.
    dos_input_address(&unit, &bank, unit.model, 0x62u, true);
    ck_assert(dos_listen_put(&unit, &bank, 'B', true));
    ck_assert(dos_close(&unit, &bank, unit.model, 2u));
    ck_assert_uint_eq(entry[0], 0x81u);
    ck_assert_int_eq(memcmp(entry + 3u, "BUDGET", 6u), 0);
    uint32_t data_offset;
    ck_assert(diskimage_sector_offset(type, entry[1], entry[2], &data_offset));
    ck_assert_uint_eq(img.bytes[data_offset], 0u);
    ck_assert_uint_eq(img.bytes[data_offset + 1u], 2u);
    ck_assert_uint_eq(img.bytes[data_offset + 2u], 'B');
    free(img.bytes);
}
END_TEST

/** Exercise multi-slice scratch BAM transitions, including a long 8250 map jump, without losing freed blocks. */
START_TEST(scratch_map_transition_slice_budget) {
    const unsigned int model = _i == 2 ? 2u : 1u;
    dos_media_bank_t bank = {0};
    dos_mem_image_t img = {0};
    mount_formatted_slot(&bank, &img, model);
    dos_unit_t unit;
    dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + model), 0u);
    (void)run_dos_cmd(&unit, &bank, &img, NULL, 0x6fu, "I0", NULL, NULL);
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;
    uint8_t tracks[20];
    for (unsigned int i = 0u; i < count_of(tracks); ++i) {
        const unsigned int trk = 35u + i;
        tracks[i] = (uint8_t)(trk >= 38u ? trk + 2u : trk);
    }
    if (_i == 1) {
        const uint8_t tmp = tracks[0];
        tracks[0] = tracks[16];
        tracks[16] = tmp;
    } else if (_i == 2) {
        tracks[14] = 2u;
        tracks[15] = 152u;
        tracks[16] = 3u;
        tracks[17] = 153u;
    }
    dos_ctx_t ctx = {.unit = &unit, .media = &bank, .unit_index = 0u, .trap_armed = true};
    ck_assert_int_eq(setjmp(ctx.cmderr_env), 0);

    // Seed an allocated 20-block closed chain (`> DOS_SLICE_SECTORS`) crossing native BAM page boundaries.
    for (unsigned int i = 0u; i < count_of(tracks); ++i) {
        uint32_t offset;
        ck_assert(diskimage_sector_offset(type, tracks[i], 0u, &offset));
        img.bytes[offset] = i + 1u < count_of(tracks) ? tracks[i + 1u] : 0u;
        img.bytes[offset + 1u] = i + 1u < count_of(tracks) ? 0u : 0xffu;
        unit.track = tracks[i];
        unit.sector = 0u;
        dos_usedts(&ctx);
    }
    dos_mapout(&ctx);
    uint32_t directory_offset;
    ck_assert(diskimage_sector_offset(type, 39u, 1u, &directory_offset));
    uint8_t* const entry = img.bytes + directory_offset + 2u;
    entry[0] = 0x81u;
    entry[1] = tracks[0];
    memset(entry + 3u, 0xa0u, 16u);
    memcpy(entry + 3u, "CHAIN", 5u);

    uint32_t dispatch_io = 0u;
    uint32_t max_io = 0u;
    ck_assert_uint_gt(run_dos_cmd(&unit, &bank, &img, NULL, 0x6fu, "S0:CHAIN", &dispatch_io, &max_io), 0u);
    ck_assert_uint_le(dispatch_io, DOS_SLICE_SECTORS + DOS_MAX_BAM_HOPS + 2u);
    ck_assert_uint_le(max_io, DOS_SLICE_SECTORS + DOS_MAX_BAM_HOPS + 2u);
    ck_assert(!dos_stalled(&unit));
    char status[64];
    drain_status(&unit, status);
    ck_assert_str_eq(status, "01, FILES SCRATCHED,01,00,0\r");
    ck_assert_uint_eq(entry[0], 0u);

    // Reload each native BAM entry after completion to observe durable freeing, not just cached counters.
    dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + model), 0u);
    dos_initdr(&ctx);
    for (unsigned int i = 0u; i < count_of(tracks); ++i) {
        unit.track = tracks[i];
        unit.sector = 0u;
        ck_assert_uint_ne(dos_freuse(&ctx, NULL, NULL, NULL), 0u);
    }
    free(img.bytes);
}
END_TEST

/** Exercise multi-slice VALIDATE directory rereads while preserving its rebuilt BAM and unclosed-entry cleanup. */
START_TEST(validate_directory_reread_slice_budget) {
    const unsigned int model = 2u;
    dos_media_bank_t bank = {0};
    dos_mem_image_t img = {0};
    mount_formatted_slot(&bank, &img, model);
    dos_unit_t unit;
    dos_init(&unit, (dos_model_t)(DOS_MODEL_4040 + model), 0u);
    (void)run_dos_cmd(&unit, &bank, &img, NULL, 0x6fu, "I0", NULL, NULL);
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;
    const uint8_t directory_track = model == 0u ? 18u : 39u;
    const unsigned int directory_sectors = 18u;
    dos_ctx_t ctx = {.unit = &unit, .media = &bank, .unit_index = 0u, .trap_armed = true};
    ck_assert_int_eq(setjmp(ctx.cmderr_env), 0);
    uint8_t* target = NULL;

    // Give every closed entry across 18 directory sectors (`> DOS_SLICE_SECTORS`) a distinct block.
    for (unsigned int sector = 1u; sector <= directory_sectors; ++sector) {
        uint32_t offset;
        ck_assert(diskimage_sector_offset(type, directory_track, sector, &offset));
        uint8_t* const page = img.bytes + offset;
        memset(page, 0, DISKIMAGE_SECTOR_SIZE);
        page[0] = sector < directory_sectors ? directory_track : 0u;
        page[1] = sector < directory_sectors ? (uint8_t)(sector + 1u) : 0xffu;
        for (unsigned int slot = 0u; slot < 8u; ++slot) {
            const unsigned int block = (sector - 1u) * 8u + slot;
            uint8_t* const entry = page + 2u + slot * 32u;
            entry[0] = 0xc1u;
            entry[1] = (uint8_t)(1u + block / 20u);
            entry[2] = (uint8_t)(block % 20u);
            memset(entry + 3u, 0xa0u, 16u);
            memcpy(entry + 3u, "OTHER", 5u);
            uint32_t data_offset;
            ck_assert(diskimage_sector_offset(type, entry[1], entry[2], &data_offset));
            img.bytes[data_offset + 1u] = 0xffu;
            unit.track = entry[1];
            unit.sector = entry[2];
            dos_usedts(&ctx);
            target = entry;
        }
        unit.track = directory_track;
        unit.sector = (uint8_t)sector;
        dos_usedts(&ctx);
    }
    dos_mapout(&ctx);
    target[0] = 0x01u;
    memcpy(target + 3u, "BUDGET", 6u);

    uint32_t dispatch_io = 0u;
    uint32_t max_io = 0u;
    ck_assert_uint_gt(run_dos_cmd(&unit, &bank, &img, NULL, 0x6fu, "V0", &dispatch_io, &max_io), 0u);
    ck_assert_uint_le(dispatch_io, DOS_SLICE_SECTORS + 8u);
    ck_assert_uint_le(max_io, DOS_SLICE_SECTORS + 8u);
    ck_assert(!dos_stalled(&unit));
    ck_assert_uint_eq(target[0], 0u);
    char status[64];
    drain_status(&unit, status);
    ck_assert_str_eq(status, "00, OK,00,00,0\r");
    dos_init(&unit, DOS_MODEL_8250, 0u);
    dos_initdr(&ctx);
    unit.track = target[1];
    unit.sector = target[2];
    ck_assert_uint_ne(dos_freuse(&ctx, NULL, NULL, NULL), 0u);
    unit.track = 1u;
    unit.sector = 0u;
    ck_assert_uint_eq(dos_freuse(&ctx, NULL, NULL, NULL), 0u);
    free(img.bytes);
}
END_TEST

/** Construct the `dos_core` Check suite. */
Suite* dos_core_suite(void) {
    Suite* const suite = suite_create("dos_core");
    TCase* const cases = tcase_create("core");
    tcase_add_loop_test(cases, bam_and_version_contracts, 0, 3);
    tcase_add_loop_test(cases, streams_prefetch_and_lookup_stall, 0, 3);
    tcase_add_loop_test(cases, setjob_sector_bounds_and_rdbuf_counts, 0, 3);
    tcase_add_loop_test(cases, cached_media_id_and_cyclic_bam_stall, 0, 3);
    tcase_add_loop_test(cases, commands_slicing_replace_and_policy_contracts, 0, 3);
    tcase_add_loop_test(cases, write_open_directory_slice_budget, 0, 6);
    tcase_add_loop_test(cases, scratch_map_transition_slice_budget, 0, 3);
    tcase_add_test(cases, validate_directory_reread_slice_budget);
    suite_add_tcase(suite, cases);
    return suite;
}
