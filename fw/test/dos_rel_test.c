// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "dos_rel_test.h"

#include <stdlib.h>
#include <string.h>

#include "ieee/dos.h"
#include "ieee/dos_internal.h"
#include "ieee/ieee_protocol.h"

typedef struct {
    uint8_t* bytes;
    uint32_t size;
    unsigned int reads;
    unsigned int writes;
    unsigned int flushes;
    unsigned int fail_read;
    unsigned int fail_write;
    bool fail_flush;
} rel_disk_t;

static const dos_model_t models[] = {DOS_MODEL_4040, DOS_MODEL_8050, DOS_MODEL_8250};
static const uint32_t sizes[] = {DISKIMAGE_D64_SIZE, DISKIMAGE_D80_SIZE, DISKIMAGE_D82_SIZE};
static const diskimage_type_t types[] = {diskimage_type_d64, diskimage_type_d80, diskimage_type_d82};

static bool read_disk(void* const context, const uint32_t offset, void* const output, const size_t length) {
    rel_disk_t* const disk = context;
    ck_assert_uint_eq(length, DISKIMAGE_SECTOR_SIZE);
    ++disk->reads;
    if (disk->reads == disk->fail_read) {
        memset(output, 0xee, length / 2u);
        return false;
    }
    if (offset > disk->size || length > disk->size - offset) {
        return false;
    }
    memcpy(output, disk->bytes + offset, length);
    return true;
}

static bool write_disk(void* const context, const uint32_t offset, const void* const input, const size_t length) {
    rel_disk_t* const disk = context;
    ck_assert_uint_eq(length, DISKIMAGE_SECTOR_SIZE);
    ++disk->writes;
    if (offset > disk->size || length > disk->size - offset) {
        return false;
    }
    if (disk->writes == disk->fail_write) {
        return false;
    }
    memcpy(disk->bytes + offset, input, length);
    return true;
}

static bool flush_disk(void* const context) {
    rel_disk_t* const disk = context;
    ++disk->flushes;
    return !disk->fail_flush;
}

static uint8_t* disk_sector(rel_disk_t* const disk, const unsigned int format, const unsigned int track,
                            const unsigned int sector) {
    uint32_t offset = 0u;
    ck_assert(diskimage_sector_offset(types[format], track, sector, &offset));
    return disk->bytes + offset;
}

static void drain_work(dos_unit_t* const unit, dos_media_bank_t* const bank) {
    unsigned int steps = 0u;
    while (dos_work_pending(unit) && !unit->stalled) {
        ck_assert_uint_lt(steps++, 4096u);
        dos_work(unit, bank);
    }
}

static void mount_formatted(dos_media_bank_t* const bank, rel_disk_t* const disk, const unsigned int format,
                            const unsigned int slot) {
    *disk = (rel_disk_t){.size = sizes[format]};
    disk->bytes = calloc(1u, disk->size);
    ck_assert_ptr_nonnull(disk->bytes);

    const unsigned int tracks = format == 0u ? 35u : format == 1u ? 77u : 154u;
    const unsigned int parts = format == 0u ? 1u : format == 1u ? 2u : 4u;
    const unsigned int dir_trk = format == 0u ? 18u : 39u;
    uint8_t* const header = disk_sector(disk, format, dir_trk, 0u);
    header[0] = format == 0u ? 18u : 38u;
    header[1] = format == 0u ? 1u : 0u;
    header[2] = format == 0u ? 'A' : 'C';
    const unsigned int name_off = format == 0u ? 144u : 6u;
    memset(header + name_off, 0xa0, 27u);
    memcpy(header + name_off, "REL FIXTURE", 11u);
    memcpy(header + name_off + 18u, "42", 2u);
    header[name_off + 21u] = '2';
    header[name_off + 22u] = format == 0u ? 'A' : 'C';
    disk_sector(disk, format, dir_trk, 1u)[1] = 0xffu;

    for (unsigned int part = 0u; part < parts; ++part) {
        uint8_t* const bam = disk_sector(disk, format, format == 0u ? 18u : 38u, part * 3u);
        const unsigned int low = part * 50u + 1u;
        const unsigned int high = format == 0u ? 36u : (low + 50u < tracks + 1u ? low + 50u : tracks + 1u);
        if (format != 0u) {
            bam[0] = part + 1u < parts ? 38u : 39u;
            bam[1] = part + 1u < parts ? (uint8_t)((part + 1u) * 3u) : 1u;
            bam[2] = 'C';
            bam[4] = (uint8_t)low;
            bam[5] = (uint8_t)high;
        }
        for (unsigned int trk = low; trk < high; ++trk) {
            uint8_t* const entry = bam + (format == 0u ? trk * 4u : 6u + (trk - low) * 5u);
            unsigned int secs = 0u;
            ck_assert(diskimage_track_sectors(types[format], trk, &secs));
            for (unsigned int sec = 0u; sec < secs; ++sec) {
                const bool reserved =
                    (trk == dir_trk && sec < 2u) || (format != 0u && trk == 38u && sec % 3u == 0u && sec / 3u < parts);
                if (!reserved) {
                    ++entry[0];
                    entry[1u + sec / 8u] |= (uint8_t)(1u << (sec % 8u));
                }
            }
        }
    }

    dos_media_io_t io = {.flush = flush_disk};
    ck_assert(diskimage_open(&io.image, read_disk, disk, disk->size));
    io.image.write = write_disk;
    ck_assert_int_eq(dos_media_set_slot(bank, 0u, slot, &io), DOS_MEDIA_OK);
}

static unsigned int peek_status(const dos_unit_t* const unit, char out[DOS_STATUS_TEXT_MAX + 1u], bool* const eoi_out) {
    bool eoi = false;
    const unsigned int n = dos_status_stage(unit, (uint8_t*)out, DOS_STATUS_TEXT_MAX, &eoi);
    out[n] = '\0';
    if (eoi_out != NULL) {
        *eoi_out = eoi;
    }
    return n;
}

static unsigned int peek_status_code(const dos_unit_t* const unit) {
    char buf[DOS_STATUS_TEXT_MAX + 1u];
    const unsigned int n = peek_status(unit, buf, NULL);
    ck_assert_uint_ge(n, 2u);
    return (unsigned int)(buf[0] - '0') * 10u + (unsigned int)(buf[1] - '0');
}

static void send_cmd_bytes(dos_unit_t* const unit, dos_media_bank_t* const bank, const void* const bytes,
                           const size_t length) {
    const uint8_t* const p = bytes;
    dos_input_address(unit, bank, bank->units[0].model, IEEE_CMD_SECONDARY(IEEE_COMMAND_CHANNEL), true);
    for (size_t i = 0u; i < length; ++i) {
        dos_input_put(unit, p[i], i + 1u == length);
    }
    dos_input_dispatch(unit, bank, 0u);
    drain_work(unit, bank);
}

static void send_cmd_str(dos_unit_t* const unit, dos_media_bank_t* const bank, const char* const text) {
    send_cmd_bytes(unit, bank, text, strlen(text));
}

static void send_position(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t sa, const uint16_t record,
                          const uint8_t offset) {
    const uint8_t cmd[5] = {'P', sa, (uint8_t)record, (uint8_t)(record >> 8u), offset};
    send_cmd_bytes(unit, bank, cmd, sizeof(cmd));
}

static uint8_t open_rel(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t sa, const uint8_t drive,
                        const char* const name, const int record_size) {
    uint8_t spec[32];
    size_t len = (size_t)snprintf((char*)spec, sizeof(spec), "%u:%s,L", drive, name);
    if (record_size >= 0) {
        spec[len++] = ',';
        spec[len++] = (uint8_t)record_size;
    }
    dos_open(unit, bank, 0u, sa, spec, (unsigned int)len);
    drain_work(unit, bank);
    return dos_find_channel(unit, sa);
}

static void write_record_bytes(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t sa,
                               const uint8_t* const data, const size_t length, const bool eoi_last) {
    dos_input_address(unit, bank, bank->units[0].model, IEEE_CMD_SECONDARY(sa), true);
    for (size_t i = 0u; i < length; ++i) {
        dos_listen_put(unit, bank, data[i], eoi_last && (i + 1u == length));
        drain_work(unit, bank);
    }
}

static size_t read_record(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t channel,
                          uint8_t* const out, const size_t max_len) {
    size_t total = 0u;
    while (total < max_len) {
        uint8_t chunk[DOS_STAGE_CAPACITY];
        bool eoi = false;
        const unsigned int cap = (max_len - total) < sizeof(chunk) ? (unsigned int)(max_len - total) : sizeof(chunk);
        const unsigned int got = dos_stage(unit, bank, channel, chunk, cap, &eoi);
        if (got == 0u) {
            break;
        }
        memcpy(out + total, chunk, got);
        total += got;
        dos_get(unit, bank, channel, got);
        if (eoi) {
            break;
        }
    }
    return total;
}

/** Verify production `dos_fndrel` boundaries, including 4040 `DIV120` folding and `RS = 0`. */
START_TEST(test_record_address_boundaries) {
    const dos_model_t model = models[_i];
    static const struct {
        uint16_t record;
        uint8_t size, position, group, side, index, offset;
        bool overflow;
    } cases[] = {
        {0, 127, 0, 0, 0, 16, 2, false},
        {1, 127, 1, 0, 0, 16, 2, false},
        {2, 127, 127, 0, 0, 16, 255, false},
        {3, 127, 0, 0, 0, 18, 2, false},
        {240, 127, 127, 0, 0, 254, 255, false},
        {241, 127, 1, 0, 1, 16, 2, false},
        {1440, 127, 127, 0, 5, 254, 255, false},
        {1441, 127, 1, 1, 0, 16, 2, false},
        {61441, 127, 1, 42, 4, 16, 2, false},
        {65535, 255, 255, 91, 2, 82, 4, false},
        {2, 10, 11, 0, 0, 16, 12, true},
        {1, 0, 0, 0, 0, 16, 2, false},
        {1, 0, 2, 0, 0, 16, 2, true},
    };
    dos_unit_t unit;
    dos_reset(&unit, model);
    for (unsigned int test = 0u; test < count_of(cases); ++test) {
        const uint8_t pos = cases[test].position;
        uint8_t off = pos == 0u ? 0u : (uint8_t)(pos - 1u);
        const bool ovf = off != 0u && off >= cases[test].size;
        if (ovf) {
            off = 0u;
        }
        unit.lindx = 0u;
        unit.nbkl[0] = (uint8_t)cases[test].record;
        unit.nbkh[0] = (uint8_t)(cases[test].record >> 8u);
        unit.rs[0] = cases[test].size;
        unit.recptr = off;
        dos_fndrel(&unit);
        const unsigned int side = cases[test].group * 6u + cases[test].side;
        ck_assert_uint_eq(model == DOS_MODEL_8250 ? unit.grpnum : 0u, model == DOS_MODEL_8250 ? cases[test].group : 0u);
        ck_assert_uint_eq(unit.ssnum, model == DOS_MODEL_8250 ? cases[test].side : (uint8_t)side);
        ck_assert_uint_eq(unit.ssind, cases[test].index);
        ck_assert_uint_eq(unit.relptr, cases[test].offset);
        ck_assert_int_eq(ovf, cases[test].overflow);
    }
    unit.nbkl[0] = (uint8_t)65534u;
    unit.nbkh[0] = (uint8_t)(65534u >> 8u);
    unit.rs[0] = 127u;
    unit.recptr = 0u;
    dos_fndrel(&unit);
    ck_assert_uint_eq(unit.ssnum, model == DOS_MODEL_4040 ? 16u : model == DOS_MODEL_8050 ? 17u : 3u);
    ck_assert_uint_eq(unit.ssind, model == DOS_MODEL_4040 ? 12u : 28u);
    ck_assert_uint_eq(unit.relptr, 129u);
}
END_TEST

/** Verify production `dos_nulbuf` preserves `BIT ER00` exact-wrap `Z` flag and byte-wide `ADC` carry. */
START_TEST(test_fill_native_record_markers) {
    static const struct {
        uint8_t size, seed, next, first;
        unsigned int count;
    } cases[] = {
        {1, 255, 0, 2, 254},   {2, 254, 0, 2, 127},   {10, 246, 252, 2, 26}, {127, 129, 0, 2, 2},
        {128, 128, 130, 2, 2}, {200, 56, 202, 2, 2},  {253, 3, 255, 2, 2},   {254, 2, 0, 2, 1},
        {255, 1, 2, 2, 1},     {255, 254, 0, 255, 1}, {255, 255, 0, 0, 1},   {200, 100, 246, 46, 2},
    };
    dos_unit_t unit;
    dos_reset(&unit, DOS_MODEL_4040);
    for (unsigned int test = 0u; test < count_of(cases); ++test) {
        uint8_t expected[DISKIMAGE_SECTOR_SIZE] = {0x12, 0x34};
        memset(unit.bufs[0], 0x5a, DISKIMAGE_SECTOR_SIZE);
        unit.bufs[0][0] = expected[0];
        unit.bufs[0][1] = expected[1];
        for (unsigned int marker = 0u; marker < cases[test].count; ++marker) {
            expected[cases[test].first + marker * cases[test].size] = UINT8_MAX;
        }
        unit.lindx = 0u;
        unit.buf0[0] = 0u;
        unit.buf1[0] = 0x81u;
        unit.rs[0] = cases[test].size;
        unit.nr[0] = cases[test].seed;
        dos_ctx_t ctx = {.unit = &unit, .trap_armed = true};
        ck_assert_int_eq(setjmp(ctx.cmderr_env), 0);
        dos_nulbuf(&ctx);
        ck_assert_uint_eq(unit.nr[0], cases[test].next);
        ck_assert_mem_eq(unit.bufs[0], expected, sizeof(expected));
    }
}
END_TEST

/** Verify production `dos_sscalc` and `dos_ssscal` block counts. */
START_TEST(test_blocks_and_growth_plan_boundaries) {
    const dos_model_t model = models[_i];
    dos_unit_t unit;
    dos_reset(&unit, model);

    if (model == DOS_MODEL_8250) {
        ck_assert_uint_eq((uint16_t)(dos_ssscal(0u, 0u, 2u) + 2u), 3u);
        ck_assert_uint_eq((uint16_t)(dos_ssscal(0u, 0u, 240u) + 2u), 122u);
        ck_assert_uint_eq((uint16_t)(dos_ssscal(1u, 0u, 2u) + 2u), 729u);
    } else {
        ck_assert_uint_eq(dos_sscalc(&unit, 0u, 2u, 1u), 2u);
        ck_assert_uint_eq(dos_sscalc(&unit, 0u, 240u, 1u), 121u);
        ck_assert_uint_eq(dos_sscalc(&unit, 1u, 2u, 1u), 122u);
    }
}
END_TEST

/** Verify REL creation, short/exact/overflow writes, empty-record `0x00` + EOI, and reopen across record lengths. */
START_TEST(test_rel_create_write_reopen_and_empty_record_eoi) {
    static const uint8_t record_sizes[] = {1u, 2u, 127u, 129u, 254u};
    const unsigned int format = (unsigned int)_i / count_of(record_sizes);
    const uint8_t rs = record_sizes[(unsigned int)_i % count_of(record_sizes)];
    rel_disk_t disk;
    dos_media_bank_t bank = {0};
    mount_formatted(&bank, &disk, format, 0u);
    dos_unit_t unit;
    dos_reset(&unit, models[format]);

    const uint8_t ch = open_rel(&unit, &bank, 2u, 0u, "REL", rs);
    ck_assert_uint_ne(ch, DOS_UNUSED);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_OK);

    // Initial unwritten `NULBUF` record 1 starts with `$FF`: `SETLST`/`FNDLST` emits `0xFF` with EOI.
    uint8_t first_empty[4] = {0xaa, 0xbb};
    bool eoi = false;
    ck_assert_uint_eq(dos_stage(&unit, &bank, ch, first_empty, 1u, &eoi), 1u);
    ck_assert_uint_eq(first_empty[0], 0xffu);
    ck_assert(eoi);

    // Write record 1 with EOI, write an all-zero record 2 (`0x00` + EOI -> `#54`), and write record 3.
    send_position(&unit, &bank, 2u, 1u, 1u);
    const uint8_t rec1[2] = {'A', 'B'};
    write_record_bytes(&unit, &bank, 2u, rec1, rs == 1u ? 1u : 2u, true);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_OK);

    const uint8_t zero_rec = 0u;
    write_record_bytes(&unit, &bank, 2u, &zero_rec, 1u, true);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_OK);

    const uint16_t missing_rec = (uint16_t)(508u / rs + 2u);
    send_position(&unit, &bank, 2u, missing_rec, 1u);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_NO_RECORD);
    send_position(&unit, &bank, 2u, 3u, 1u);
    const uint8_t rec3 = 'Z';
    write_record_bytes(&unit, &bank, 2u, &rec3, 1u, true);

    // Overflow checks: position past `rs` and writing `rs + 1` bytes with EOI both report `51`.
    send_position(&unit, &bank, 2u, 1u, (uint8_t)(rs + 1u));
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_RECORD_OVERFLOW);

    send_position(&unit, &bank, 2u, 3u, 1u);
    uint8_t ovf[256];
    memset(ovf, 'Q', rs + 1u);
    write_record_bytes(&unit, &bank, 2u, ovf, rs + 1u, true);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_RECORD_OVERFLOW);

    ck_assert(dos_close(&unit, &bank, models[format], 2u));
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_OK);

    // Reopen without specifying record size and verify records 1, 2 (empty), and 3.
    const uint8_t rd = open_rel(&unit, &bank, 2u, 0u, "REL", -1);
    ck_assert_uint_ne(rd, DOS_UNUSED);
    uint8_t buf[260];
    const size_t n1 = read_record(&unit, &bank, rd, buf, sizeof(buf));
    ck_assert_uint_eq(n1, rs == 1u ? 1u : 2u);
    ck_assert_uint_eq(buf[0], 'A');
    if (rs > 1u) {
        ck_assert_uint_eq(buf[1], 'B');
    }

    const size_t n2 = read_record(&unit, &bank, rd, buf, sizeof(buf));
    ck_assert_uint_eq(n2, 1u);
    ck_assert_uint_eq(buf[0], 0u);

    const size_t n3 = read_record(&unit, &bank, rd, buf, sizeof(buf));
    ck_assert_uint_eq(n3, rs);
    ck_assert_uint_eq(buf[0], 'Q');

    // Positioning to empty record 2's final byte (`rs > 2`) emits `0x00` with EOI (`SETL10: GETPNT -> LSTCHR`).
    if (rs > 2u) {
        send_position(&unit, &bank, 2u, 2u, rs);
        ck_assert_uint_eq(dos_stage(&unit, &bank, rd, buf, 1u, &eoi), 1u);
        ck_assert_uint_eq(buf[0], 0u);
        ck_assert(eoi);
    }

    ck_assert(dos_close(&unit, &bank, models[format], 2u));
    free(disk.bytes);
}
END_TEST

/** Verify EOI `GET` prepares next record before peer write and `P(1,129)` wrapped read-to-write continuation. */
START_TEST(test_relative_eoi_and_wrapped_read_write_continuation) {
    const unsigned int format = (unsigned int)_i / 2u;
    const uint8_t drv = (unsigned int)_i % 2u;
    rel_disk_t disk;
    dos_media_bank_t bank = {0};
    mount_formatted(&bank, &disk, format, drv);
    dos_unit_t unit;
    dos_reset(&unit, models[format]);

    const uint8_t ch = open_rel(&unit, &bank, 2u, drv, "WRAP", 129u);
    ck_assert_uint_ne(ch, DOS_UNUSED);

    uint8_t r1[129], r2[129];
    memset(r1, 0x11, sizeof(r1));
    memset(r2, 0x22, sizeof(r2));
    r1[128] = 0x19;
    r2[0] = 0x2a;
    r2[1] = 0x2b;
    write_record_bytes(&unit, &bank, 2u, r1, sizeof(r1), true);
    write_record_bytes(&unit, &bank, 2u, r2, 2u, true);
    ck_assert(dos_close(&unit, &bank, models[format], 2u));

    // Reopen `WRAP` on SA 2 and open a peer `SEQ` writer on SA 3.
    const uint8_t rel_ch = open_rel(&unit, &bank, 2u, drv, "WRAP", -1);
    ck_assert_uint_ne(rel_ch, DOS_UNUSED);
    char peer_spec[20];
    snprintf(peer_spec, sizeof(peer_spec), "%u:PEER,S,W", drv);
    dos_open(&unit, &bank, 0u, 3u, (const uint8_t*)peer_spec, (unsigned int)strlen(peer_spec));
    drain_work(&unit, &bank);

    // Position to `(1, 129)` (final byte of record 1): consuming it prepares record 2 in `CHNDAT` before peer write.
    send_position(&unit, &bank, 2u, 1u, 129u);
    uint8_t out = 0u;
    bool eoi = false;
    ck_assert_uint_eq(dos_stage(&unit, &bank, rel_ch, &out, 1u, &eoi), 1u);
    ck_assert_uint_eq(out, 0x19u);
    ck_assert(eoi);
    dos_get(&unit, &bank, rel_ch, 1u);

    const uint8_t peer_byte = 0x77u;
    write_record_bytes(&unit, &bank, 3u, &peer_byte, 1u, true);
    ck_assert_uint_eq(dos_stage(&unit, &bank, rel_ch, &out, 1u, &eoi), 1u);
    ck_assert_uint_eq(out, 0x2au);
    ck_assert(!eoi);

    // Wrapped read-to-write continuation: reposition `(1, 129)`, read 1 byte (advancing to record 2),
    // then write 2 records without repositioning and verify record 1 is untouched while records 2 and 3 update.
    send_position(&unit, &bank, 2u, 1u, 129u);
    ck_assert_uint_eq(dos_stage(&unit, &bank, rel_ch, &out, 1u, &eoi), 1u);
    dos_get(&unit, &bank, rel_ch, 1u);
    const uint8_t w2 = 0x51u, w3 = 0x61u;
    write_record_bytes(&unit, &bank, 2u, &w2, 1u, true);
    write_record_bytes(&unit, &bank, 2u, &w3, 1u, true);
    ck_assert(dos_close(&unit, &bank, models[format], 2u));
    ck_assert(dos_close(&unit, &bank, models[format], 3u));

    const uint8_t check = open_rel(&unit, &bank, 2u, drv, "WRAP", -1);
    uint8_t check_buf[140];
    ck_assert_uint_eq(read_record(&unit, &bank, check, check_buf, sizeof(check_buf)), 129u);
    ck_assert_uint_eq(check_buf[0], 0x11u);
    ck_assert_uint_eq(check_buf[128], 0x19u);
    ck_assert_uint_eq(read_record(&unit, &bank, check, check_buf, sizeof(check_buf)), 1u);
    ck_assert_uint_eq(check_buf[0], 0x51u);
    ck_assert_uint_eq(read_record(&unit, &bank, check, check_buf, sizeof(check_buf)), 1u);
    ck_assert_uint_eq(check_buf[0], 0x61u);
    ck_assert(dos_close(&unit, &bank, models[format], 2u));

    free(disk.bytes);
}
END_TEST

/** Verify deferred `50` on actual `GET`, `52` preflight repositionability, and `66` corrupt link reporting. */
START_TEST(test_rel_missing_record_deferred_50_and_preflight_52) {
    const unsigned int format = (unsigned int)_i;
    rel_disk_t disk;
    dos_media_bank_t bank = {0};
    mount_formatted(&bank, &disk, format, 0u);
    dos_unit_t unit;
    dos_reset(&unit, models[format]);

    // `RS = 200` initial sector holds 1 complete record; record 2 is missing.
    const uint8_t ch = open_rel(&unit, &bank, 2u, 0u, "BOUND", 200u);
    ck_assert_uint_ne(ch, DOS_UNUSED);
    const uint8_t payload[2] = {'H', 'I'};
    write_record_bytes(&unit, &bank, 2u, payload, sizeof(payload), true);
    ck_assert(dos_close(&unit, &bank, models[format], 2u));

    const uint8_t rd = open_rel(&unit, &bank, 2u, 0u, "BOUND", -1);
    uint8_t staged[16];
    bool eoi = false;
    // Staging across record 1 stops at record 1's EOI with status `00, OK` (not `50`!).
    ck_assert_uint_eq(dos_stage(&unit, &bank, rd, staged, sizeof(staged), &eoi), 2u);
    ck_assert(eoi);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_OK);

    // Consuming record 1's EOI transitions into missing record 2's `0x0D` + EOI without reporting `50` yet!
    dos_get(&unit, &bank, rd, 2u);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_OK);
    ck_assert_uint_eq(dos_stage(&unit, &bank, rd, staged, 1u, &eoi), 1u);
    ck_assert_uint_eq(staged[0], 0x0du);
    ck_assert(eoi);

    // Actual `GET` of the missing record's CR/EOI triggers `50, RECORD NOT PRESENT`.
    dos_get(&unit, &bank, rd, 1u);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_NO_RECORD);

    // `52, FILE TOO LARGE` preflight leaves the REL channel repositionable.
    send_position(&unit, &bank, 2u, 60000u, 1u);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_NO_RECORD);
    const uint8_t x = 'X';
    write_record_bytes(&unit, &bank, 2u, &x, 1u, true);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_FILE_TOO_LARGE);
    send_position(&unit, &bank, 2u, 1u, 1u);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_OK);
    ck_assert(dos_close(&unit, &bank, models[format], 2u));

    // Corrupt forward link on a 2-sector REL file reports `66,ILLEGAL TRACK OR SECTOR` at exact `(bad_track, 7)`.
    const uint8_t ch2 = open_rel(&unit, &bank, 2u, 0u, "LINK66", 200u);
    send_position(&unit, &bank, 2u, 2u, 1u);
    write_record_bytes(&unit, &bank, 2u, payload, sizeof(payload), true);
    ck_assert(dos_close(&unit, &bank, models[format], 2u));

    const unsigned int dir_trk = format == 0u ? 18u : 39u;
    const uint8_t* const dir = disk_sector(&disk, format, dir_trk, 1u);
    const uint8_t first_trk = dir[32u + 3u];
    const uint8_t first_sec = dir[32u + 4u];
    const uint8_t bad_trk = format == 0u ? 36u : format == 1u ? 78u : 155u;
    uint8_t* const data0 = disk_sector(&disk, format, first_trk, first_sec);
    data0[0] = bad_trk;
    data0[1] = 7u;

    const uint8_t bad_ch = open_rel(&unit, &bank, 2u, 0u, "LINK66", -1);
    // Open prefetches link (`STRDBL`); if `STRDBL` already failed with `66` or on `NRBUF`, verify exact status.
    if (bad_ch != DOS_UNUSED) {
        (void)read_record(&unit, &bank, bad_ch, staged, sizeof(staged));
        (void)read_record(&unit, &bank, bad_ch, staged, sizeof(staged));
    }
    char status_text[DOS_STATUS_TEXT_MAX + 1u];
    (void)peek_status(&unit, status_text, NULL);
    ck_assert_str_eq(status_text, format == 0u   ? "66,ILLEGAL TRACK OR SECTOR,36,07\r"
                                  : format == 1u ? "66,ILLEGAL TRACK OR SECTOR,78,07,0\r"
                                                 : "66,ILLEGAL TRACK OR SECTOR,155,07,0\r");

    free(disk.bytes);
}
END_TEST

/** Verify snapshot-backed `dos_stage` `forbid_writes` fence on dirty `NRBUF` and partial `dos_get`. */
START_TEST(test_rel_snapshot_stage_forbid_writes_and_partial_get) {
    const unsigned int format = (unsigned int)_i;
    rel_disk_t disk;
    dos_media_bank_t bank = {0};
    mount_formatted(&bank, &disk, format, 0u);
    dos_unit_t unit;
    dos_reset(&unit, models[format]);

    // Create 3 records of `RS = 200` (spanning 3 data sectors so record 2 crosses out of sector 0 into sector 1/2).
    const uint8_t ch = open_rel(&unit, &bank, 2u, 0u, "SNAP", 200u);
    uint8_t full[200];
    for (unsigned int r = 1u; r <= 3u; ++r) {
        send_position(&unit, &bank, 2u, (uint16_t)r, 1u);
        memset(full, (int)('A' + r - 1u), sizeof(full));
        write_record_bytes(&unit, &bank, 2u, full, sizeof(full), true);
    }
    ck_assert(dos_close(&unit, &bank, models[format], 2u));

    const uint8_t rd = open_rel(&unit, &bank, 2u, 0u, "SNAP", -1);
    ck_assert_uint_ne(rd, DOS_UNUSED);

    // Zero-capacity `dos_stage` is a pure side-effect-free no-op.
    bool eoi = true;
    const unsigned int reads0 = disk.reads, writes0 = disk.writes;
    ck_assert_uint_eq(dos_stage(&unit, &bank, rd, NULL, 0u, &eoi), 0u);
    ck_assert(!eoi);
    ck_assert_uint_eq(disk.reads, reads0);
    ck_assert_uint_eq(disk.writes, writes0);

    // Modify byte 1 of record 1 without EOI (leaving sector 0 dirty in RAM!), then position `(2, 54)` near sector 1->2
    // seam.
    const uint8_t dirty_byte = '!';
    write_record_bytes(&unit, &bank, 2u, &dirty_byte, 1u, false);
    const unsigned int writes_before_stage = disk.writes;

    // Position within sector 0 (`(1, 199)`): `dos_stage(..., 64)` stops at EOI or before any dirty writeback!
    send_position(&unit, &bank, 2u, 1u, 199u);
    uint8_t window[DOS_STAGE_CAPACITY];
    const unsigned int staged = dos_stage(&unit, &bank, rd, window, sizeof(window), &eoi);
    ck_assert_uint_ge(staged, 1u);
    ck_assert_uint_eq(disk.writes, writes_before_stage);

    // Partial `dos_get(..., 1)` advances exactly 1 byte (`199` -> `200`) without losing byte `200`.
    dos_get(&unit, &bank, rd, 1u);
    ck_assert_uint_eq(dos_stage(&unit, &bank, rd, window, 1u, &eoi), 1u);
    ck_assert_uint_eq(window[0], 'A');
    ck_assert(eoi);

    // Modify byte 1 of record 2 (`sector 0/1`) so active buffer is dirty, then cross into record 3 via `GET`:
    // `dos_stage` must NOT write to disk, while `dos_get` commits the dirty sector write!
    send_position(&unit, &bank, 2u, 2u, 50u);
    write_record_bytes(&unit, &bank, 2u, &dirty_byte, 1u, false);
    const unsigned int writes_dirty = disk.writes;
    (void)dos_stage(&unit, &bank, rd, window, sizeof(window), &eoi);
    ck_assert_uint_eq(disk.writes, writes_dirty);

    uint8_t tail[256];
    (void)read_record(&unit, &bank, rd, tail, sizeof(tail));
    (void)read_record(&unit, &bank, rd, tail, sizeof(tail));
    ck_assert_uint_gt(disk.writes, writes_dirty);

    ck_assert(dos_close(&unit, &bank, models[format], 2u));
    free(disk.bytes);
}
END_TEST

/** Verify `NEWSS` (>120 records), 8250 `NEWSS4`+`WRTSSS`+`CLSBIG` (>720 records), `RS=0` stall, and `dos_finalize`
 * rollback. */
START_TEST(test_rel_side_and_8250_super_side_growth_and_finalize) {
    const unsigned int format = (unsigned int)_i;
    rel_disk_t disk;
    dos_media_bank_t bank = {0};
    mount_formatted(&bank, &disk, format, 0u);
    dos_unit_t unit;
    dos_reset(&unit, models[format]);

    // `RS = 0` creation stalls in `NULBUF` (`dos_stalled == true`, `dos_work_pending == false`) after clearing
    // payload bytes `2..255`, storing `$FF` at byte `2`, and latching `NR = 2`, then recovers on `dos_reset`.
    const uint8_t zero_ch = open_rel(&unit, &bank, 2u, 0u, "ZERO", 0);
    ck_assert_uint_ne(zero_ch, DOS_UNUSED);
    ck_assert(!dos_work_pending(&unit));
    ck_assert(dos_stalled(&unit));
    const uint8_t zero_act = unit.buf0[zero_ch] & 0x0fu;
    ck_assert_uint_eq(unit.nr[zero_ch], DISKIMAGE_SECTOR_LINK_SIZE);
    ck_assert_uint_eq(unit.bufs[zero_act][DISKIMAGE_SECTOR_LINK_SIZE], 0xffu);
    for (unsigned int off = DISKIMAGE_SECTOR_LINK_SIZE + 1u; off < DISKIMAGE_SECTOR_SIZE; ++off) {
        ck_assert_uint_eq(unit.bufs[zero_act][off], 0u);
    }
    dos_reset(&unit, models[format]);
    ck_assert(!dos_stalled(&unit));

    // Grow across side sector boundary (`record 130` at `RS = 254`), and on 8250 across super-side group 1 (`record
    // 725`).
    const uint16_t target_rec = format == 2u ? 725u : 130u;
    const uint8_t ch = open_rel(&unit, &bank, 2u, 0u, "BIG", 254u);
    ck_assert_uint_ne(ch, DOS_UNUSED);
    send_position(&unit, &bank, 2u, target_rec, 1u);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_NO_RECORD);
    const uint8_t marker[3] = {'S', 'S', '!'};
    write_record_bytes(&unit, &bank, 2u, marker, sizeof(marker), false);

    // `dos_finalize` rolls back atomically on sector write failure AND on flush failure, then succeeds on retry!
    disk.fail_write = disk.writes + 1u;
    ck_assert(!dos_finalize(&unit, &bank));
    ck_assert_uint_ne(dos_find_channel(&unit, 2u), DOS_UNUSED);
    disk.fail_write = 0u;

    disk.fail_flush = true;
    ck_assert(!dos_finalize(&unit, &bank));
    ck_assert_uint_ne(dos_find_channel(&unit, 2u), DOS_UNUSED);
    disk.fail_flush = false;

    ck_assert(dos_finalize(&unit, &bank));
    ck_assert_uint_eq(dos_find_channel(&unit, 2u), DOS_UNUSED);

    // Reopen on a fresh unit and verify `target_rec` persisted cleanly across `NEWSS` / `WRTSSS` / `CLSBIG`.
    dos_reset(&unit, models[format]);
    const uint8_t rd = open_rel(&unit, &bank, 2u, 0u, "BIG", -1);
    ck_assert_uint_ne(rd, DOS_UNUSED);
    send_position(&unit, &bank, 2u, target_rec, 1u);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_OK);
    uint8_t readback[8] = {0};
    ck_assert_uint_eq(read_record(&unit, &bank, rd, readback, sizeof(readback)), 3u);
    ck_assert_mem_eq(readback, marker, sizeof(marker));
    ck_assert(dos_close(&unit, &bank, models[format], 2u));

    free(disk.bytes);
}
END_TEST

/** Bound every public work slice while back-patching SS5 and entering an 8250 super-side group. */
START_TEST(test_rel_growth_slice_budget) {
    const unsigned int format = (unsigned int)_i;
    rel_disk_t disk;
    dos_media_bank_t bank = {0};
    mount_formatted(&bank, &disk, format, 0u);
    dos_unit_t unit;
    dos_reset(&unit, models[format]);

    // A 254-byte record occupies one data sector, so these targets require SS5 or group 1.
    const uint16_t target = format == 2u ? 725u : 605u;
    const uint8_t channel = open_rel(&unit, &bank, 2u, 0u, "BUDGET", 254u);
    ck_assert_uint_ne(channel, DOS_UNUSED);
    send_position(&unit, &bank, 2u, target, 1u);
    dos_input_address(&unit, &bank, models[format], IEEE_CMD_SECONDARY(2u), true);
    ck_assert(dos_listen_put(&unit, &bank, 'B', false));

    // Measure backing-image callbacks, not the internal counter used to enforce the budget.
    unsigned int slices = 0u;
    while (dos_work_pending(&unit)) {
        const unsigned int before = disk.reads + disk.writes;
        dos_work(&unit, &bank);
        ck_assert_uint_le(disk.reads + disk.writes - before, DOS_SLICE_SECTORS);
        ck_assert(!dos_stalled(&unit));
        ck_assert_uint_lt(++slices, 4096u);
    }
    ck_assert_uint_gt(slices, 0u);
    ck_assert(dos_close(&unit, &bank, models[format], 2u));

    // Reopening observes completed side tables, BAM publication, and the deferred byte store.
    dos_reset(&unit, models[format]);
    const uint8_t reopened = open_rel(&unit, &bank, 2u, 0u, "BUDGET", -1);
    ck_assert_uint_ne(reopened, DOS_UNUSED);
    send_position(&unit, &bank, 2u, target, 1u);
    uint8_t output[2] = {0};
    ck_assert_uint_eq(read_record(&unit, &bank, reopened, output, sizeof(output)), 1u);
    ck_assert_uint_eq(output[0], 'B');
    ck_assert(dos_close(&unit, &bank, models[format], 2u));
    free(disk.bytes);
}
END_TEST

/** Exercise multi-slice fragmented D82 REL allocation across distant BAM pages and retain the deferred write. */
START_TEST(test_rel_fragmented_growth_slice_budget) {
    const unsigned int format = 2u;
    const bool side_sector_boundary = _i != 0;
    const unsigned int record = side_sector_boundary ? 125u : 25u;
    rel_disk_t disk;
    dos_media_bank_t bank = {0};
    mount_formatted(&bank, &disk, format, 0u);

    // A low-side extent ends just before allocation crosses to the last BAM page.
    for (unsigned int part = 0u; part < 4u; ++part) {
        uint8_t* const bam = disk_sector(&disk, format, 38u, part * 3u);
        for (unsigned int track = bam[4]; track < bam[5]; ++track) {
            memset(bam + 6u + (track - bam[4]) * 5u, 0, 5u);
        }
    }
    uint8_t* const first_bam = disk_sector(&disk, format, 38u, 0u);
    for (unsigned int track = 1u; track <= (side_sector_boundary ? 5u : 1u); ++track) {
        uint8_t* const entry = first_bam + 6u + (track - 1u) * 5u;
        const unsigned int free_sectors = side_sector_boundary ? (track == 5u ? 4u : 29u) : 1u;
        entry[0] = free_sectors;
        for (unsigned int sector = 0u; sector < free_sectors; ++sector) {
            entry[1u + sector / 8u] |= 1u << (sector % 8u);
        }
    }
    uint8_t* const initial = first_bam + 6u + (38u - 1u) * 5u;
    initial[0] = 3u;
    initial[1] = (1u << 1u) | (1u << 2u) | (1u << 4u);
    for (unsigned int trk = 152u; trk <= 153u; ++trk) {
        uint8_t* const distant = disk_sector(&disk, format, 38u, 9u) + 6u + (trk - 151u) * 5u;
        distant[0] = 16u;
        distant[1] = 0xffu;
        distant[2] = 0xffu;
    }

    dos_unit_t unit;
    dos_reset(&unit, DOS_MODEL_8250);
    ck_assert_uint_ne(open_rel(&unit, &bank, 2u, 0u, "FRAGMENTED", 254u), DOS_UNUSED);
    send_position(&unit, &bank, 2u, record, 1u);
    dos_input_address(&unit, &bank, DOS_MODEL_8250, IEEE_CMD_SECONDARY(2u), true);
    ck_assert(dos_listen_put(&unit, &bank, 'F', false));
    unsigned int slices = 0u;
    unsigned int max_io = 0u;
    while (dos_work_pending(&unit)) {
        const unsigned int before = disk.reads + disk.writes;
        dos_work(&unit, &bank);
        const unsigned int io = disk.reads + disk.writes - before;
        if (io > max_io) {
            max_io = io;
        }
        ck_assert(!dos_stalled(&unit));
        ck_assert_uint_lt(++slices, 4096u);
    }
    ck_assert_uint_gt(slices, 0u);
    ck_assert_uint_le(max_io, DOS_SLICE_SECTORS + DOS_MAX_BAM_HOPS + 2u);
    ck_assert(dos_close(&unit, &bank, DOS_MODEL_8250, 2u));
    dos_reset(&unit, DOS_MODEL_8250);
    const uint8_t channel = open_rel(&unit, &bank, 2u, 0u, "FRAGMENTED", -1);
    ck_assert_uint_ne(channel, DOS_UNUSED);
    send_position(&unit, &bank, 2u, record, 1u);
    uint8_t output[2] = {0};
    ck_assert_uint_eq(read_record(&unit, &bank, channel, output, sizeof(output)), 1u);
    ck_assert_uint_eq(output[0], 'F');
    ck_assert(dos_close(&unit, &bank, DOS_MODEL_8250, 2u));
    free(disk.bytes);
}
END_TEST

/** Bug 1 regression: `B-R`, `B-W`, `U1`, `U2`, `B-P` on open/modified REL channels never corrupt memory; `SA 14` ->
 * `70`. */
START_TEST(test_rel_block_commands_memory_safety_and_sa14_rejection) {
    static const char* const sa2_cmds[] = {"B-R:2,0,1,0", "B-W:2,0,1,1", "U1:2,0,1,0", "U2:2,0,1,1", "B-P:2,2"};
    static const char* const sa14_cmds[] = {"B-R:14,0,1,0", "B-W:14,0,1,1", "U1:14,0,1,0", "U2:14,0,1,1", "B-P:14,2"};
    const unsigned int format = (unsigned int)_i / 10u;
    const bool modified = ((unsigned int)_i / 5u) % 2u != 0u;
    const unsigned int cmd_idx = (unsigned int)_i % 5u;

    rel_disk_t disk;
    dos_media_bank_t bank = {0};
    mount_formatted(&bank, &disk, format, 0u);
    dos_unit_t unit;
    dos_reset(&unit, models[format]);

    const uint8_t ch = open_rel(&unit, &bank, 2u, 0u, "RELBLK", 16u);
    ck_assert_uint_ne(ch, DOS_UNUSED);
    const uint8_t seed = 'M';
    if (modified) {
        write_record_bytes(&unit, &bank, 2u, &seed, 1u, false);
    }

    // Open a second REL file on `SA 14`: `BUFTST` (`sa - 2 >= 12`) must reject `SA 14` with `70, NO CHANNEL`.
    const uint8_t ch14 = open_rel(&unit, &bank, 14u, 0u, "REL14", 16u);
    ck_assert_uint_ne(ch14, DOS_UNUSED);
    const uint16_t bufuse_before = unit.bufuse;

    send_cmd_str(&unit, &bank, sa14_cmds[cmd_idx]);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_NO_CHANNEL);
    ck_assert_uint_eq(unit.bufuse, bufuse_before);

    // Executing the block command on `SA 2` operates on its flat buffer without out-of-bounds access or pool
    // corruption.
    send_cmd_str(&unit, &bank, sa2_cmds[cmd_idx]);
    ck_assert_uint_eq(peek_status_code(&unit), DOS_STATUS_OK);
    ck_assert_uint_eq(unit.bufuse, bufuse_before);
    ck_assert_uint_eq(dos_find_channel(&unit, 14u), ch14);

    ck_assert(dos_close(&unit, &bank, models[format], 2u));
    ck_assert(dos_close(&unit, &bank, models[format], 14u));
    free(disk.bytes);
}
END_TEST

Suite* dos_rel_suite(void) {
    Suite* const suite = suite_create("dos_rel");
    TCase* const core = tcase_create("core");
    tcase_add_loop_test(core, test_record_address_boundaries, 0, 3);
    tcase_add_test(core, test_fill_native_record_markers);
    tcase_add_loop_test(core, test_blocks_and_growth_plan_boundaries, 0, 3);
    tcase_add_loop_test(core, test_rel_create_write_reopen_and_empty_record_eoi, 0, 15);
    tcase_add_loop_test(core, test_relative_eoi_and_wrapped_read_write_continuation, 0, 6);
    tcase_add_loop_test(core, test_rel_missing_record_deferred_50_and_preflight_52, 0, 3);
    tcase_add_loop_test(core, test_rel_snapshot_stage_forbid_writes_and_partial_get, 0, 3);
    tcase_add_loop_test(core, test_rel_side_and_8250_super_side_growth_and_finalize, 0, 3);
    tcase_add_loop_test(core, test_rel_growth_slice_budget, 0, 3);
    tcase_add_loop_test(core, test_rel_fragmented_growth_slice_budget, 0, 2);
    tcase_add_loop_test(core, test_rel_block_commands_memory_safety_and_sa14_rejection, 0, 30);
    suite_add_tcase(suite, core);
    return suite;
}
