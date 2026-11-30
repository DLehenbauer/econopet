// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "dos_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "diskimage_test.h"
#include "ieee/dos.h"
#include "ieee/dos_internal.h"
#include "ieee/ieee_protocol.h"

typedef struct {
    uint8_t* bytes;
    uint32_t size;
    unsigned int reads;
    unsigned int writes;
    unsigned int flushes;
    unsigned int fail_write;
    unsigned int fail_read;
    bool fail_flush;
} image_t;

static bool read_image(void* context, uint32_t offset, void* output, size_t length);

static bool write_image(void* const context, const uint32_t offset, const void* const input, const size_t length) {
    image_t* const image = context;
    if (offset > image->size || length > image->size - offset) {
        return false;
    }
    if (++image->writes == image->fail_write) {
        memcpy(image->bytes + offset, input, length / 2u);
        return false;
    }
    memcpy(image->bytes + offset, input, length);
    return true;
}

static bool flush_image(void* const context) {
    image_t* const image = context;
    ++image->flushes;
    return !image->fail_flush;
}

static bool read_image(void* const context, const uint32_t offset, void* const output, const size_t length) {
    image_t* const image = context;
    ++image->reads;
    if (image->reads == image->fail_read) {
        memset(output, 0xaa, length / 2u);
        return false;
    }
    if (offset > image->size || length > image->size - offset) {
        return false;
    }
    memcpy(output, image->bytes + offset, length);
    return true;
}

static uint8_t* sector_bytes(image_t* const image, const diskimage_type_t type, const unsigned int track,
                             const unsigned int sector) {
    uint32_t offset = 0u;
    ck_assert(diskimage_sector_offset(type, track, sector, &offset));
    return image->bytes + offset;
}

static uint8_t* fixture_bam_entry(image_t* const image, const unsigned int format, const unsigned int track) {
    const diskimage_type_t type = format == 0u   ? diskimage_type_d64
                                  : format == 1u ? diskimage_type_d80
                                                 : diskimage_type_d82;
    if (format == 0u) {
        return sector_bytes(image, type, 18u, 0u) + track * 4u;
    }
    const unsigned int part = (track - 1u) / 50u;
    const unsigned int low = part * 50u + 1u;
    return sector_bytes(image, type, 38u, part * 3u) + 6u + (track - low) * 5u;
}

static void mount_blank(dos_media_bank_t* const bank, image_t* const image, const unsigned int format) {
    const diskimage_type_t type = format == 0u   ? diskimage_type_d64
                                  : format == 1u ? diskimage_type_d80
                                                 : diskimage_type_d82;
    const unsigned int tracks = format == 0u ? 35u : format == 1u ? 77u : 154u;
    const unsigned int parts = format == 0u ? 1u : format == 1u ? 2u : 4u;
    *image = (image_t){.size = format == 0u   ? DISKIMAGE_D64_SIZE
                               : format == 1u ? DISKIMAGE_D80_SIZE
                                              : DISKIMAGE_D82_SIZE};
    image->bytes = calloc(1u, image->size);
    ck_assert_ptr_nonnull(image->bytes);
    const unsigned int directory = format == 0u ? 18u : 39u;
    uint8_t* const header = sector_bytes(image, type, directory, 0u);
    header[0] = format == 0u ? 18u : 38u;
    header[1] = format == 0u ? 1u : 0u;
    header[2] = format == 0u ? 'A' : 'C';
    const unsigned int name = format == 0u ? 144u : 6u;
    memset(header + name, 0xa0, 27u);
    memcpy(header + name, "M4 FIXTURE", 10u);
    memcpy(header + name + 18u, "01", 2u);
    header[name + 21u] = '2';
    header[name + 22u] = format == 0u ? 'A' : 'C';
    sector_bytes(image, type, directory, 1u)[1] = 0xffu;

    for (unsigned int part = 0u; part < parts; ++part) {
        uint8_t* const bam = sector_bytes(image, type, format == 0u ? 18u : 38u, part * 3u);
        const unsigned int low = part * 50u + 1u;
        const unsigned int high = format == 0u ? 36u : (low + 50u < tracks + 1u ? low + 50u : tracks + 1u);
        if (format != 0u) {
            bam[0] = part + 1u < parts ? 38u : 39u;
            bam[1] = part + 1u < parts ? (uint8_t)((part + 1u) * 3u) : 1u;
            bam[2] = 'C';
            bam[4] = (uint8_t)low;
            bam[5] = (uint8_t)high;
        }
        for (unsigned int track = low; track < high; ++track) {
            uint8_t* const entry = bam + (format == 0u ? track * 4u : 6u + (track - low) * 5u);
            unsigned int sectors = 0u;
            ck_assert(diskimage_track_sectors(type, track, &sectors));
            for (unsigned int sector = 0u; sector < sectors; ++sector) {
                const bool reserved = (track == directory && sector < 2u) ||
                                      (format != 0u && track == 38u && sector % 3u == 0u && sector / 3u < parts);
                if (!reserved) {
                    ++entry[0];
                    entry[1u + sector / 8u] |= (uint8_t)(1u << (sector % 8u));
                }
            }
        }
    }

    dos_media_io_t io = {.flush = flush_image};
    ck_assert(diskimage_open(&io.image, read_image, image, image->size));
    io.image.write = write_image;
    ck_assert_int_eq(dos_media_set_slot(bank, 0u, 0u, &io), DOS_MEDIA_OK);
}

static void finish_open(dos_unit_t* const unit, dos_media_bank_t* const bank) {
    unsigned int steps = 0u;
    while (dos_work_pending(unit) && !unit->stalled) {
        ck_assert_uint_lt(steps++, 8192u);
        dos_work(unit, bank);
    }
}

static unsigned int status_string(const dos_unit_t* const unit, char out[DOS_STATUS_TEXT_MAX + 1u]) {
    bool eoi = false;
    const unsigned int n = dos_status_stage(unit, (uint8_t*)out, DOS_STATUS_TEXT_MAX, &eoi);
    out[n] = '\0';
    return n;
}

static unsigned int status_code(const dos_unit_t* const unit) {
    char text[DOS_STATUS_TEXT_MAX + 1u];
    const unsigned int n = status_string(unit, text);
    ck_assert_uint_ge(n, 2u);
    return (unsigned int)(text[0] - '0') * 10u + (unsigned int)(text[1] - '0');
}

static bool channel_talk_ready(const dos_unit_t* const unit, const uint8_t channel) {
    return channel < DOS_FILE_CHANNEL_COUNT && (unit->chnrdy[channel] & DOS_TALKER) != 0u;
}

static uint8_t open_bytes(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t secondary,
                          const uint8_t* const name, const unsigned int length) {
    dos_open(unit, bank, 0u, secondary, name, length);
    finish_open(unit, bank);
    return dos_find_channel(unit, secondary);
}

static uint8_t open_name(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t secondary,
                         const char* const name) {
    return open_bytes(unit, bank, secondary, (const uint8_t*)name, (unsigned int)strlen(name));
}

static uint8_t open_raw_name(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t secondary,
                             const uint8_t* const bytes, const unsigned int length) {
    dos_input_address(unit, bank, bank->units[0].model, IEEE_CMD_OPEN(secondary), true);
    for (unsigned int index = 0u; index < length; ++index) {
        dos_input_put(unit, bytes[index], index + 1u == length);
    }
    dos_input_dispatch(unit, bank, 0u);
    finish_open(unit, bank);
    return dos_find_channel(unit, secondary);
}

static void send_raw_command(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t* const bytes,
                             const unsigned int length) {
    dos_input_address(unit, bank, bank->units[0].model, IEEE_CMD_SECONDARY(IEEE_COMMAND_CHANNEL), true);
    for (unsigned int index = 0u; index < length; ++index) {
        dos_input_put(unit, bytes[index], index + 1u == length);
    }
    dos_input_dispatch(unit, bank, 0u);
}

static void send_command(dos_unit_t* const unit, dos_media_bank_t* const bank, const char* const text,
                         const bool via_open) {
    const uint8_t cmd = via_open ? IEEE_CMD_OPEN(IEEE_COMMAND_CHANNEL) : IEEE_CMD_SECONDARY(IEEE_COMMAND_CHANNEL);
    dos_input_address(unit, bank, bank->units[0].model, cmd, true);
    const size_t len = strlen(text);
    for (size_t i = 0u; i < len; ++i) {
        dos_input_put(unit, (uint8_t)text[i], i + 1u == len);
    }
    dos_input_dispatch(unit, bank, 0u);
}

static void put_bytes(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t secondary,
                      const uint8_t first_byte, const unsigned int count) {
    dos_input_address(unit, bank, bank->units[0].model, IEEE_CMD_SECONDARY(secondary), true);
    for (unsigned int i = 0u; i < count; ++i) {
        dos_listen_put(unit, bank, (uint8_t)(first_byte + i), i + 1u == count);
        finish_open(unit, bank);
    }
}

static void expect_bytes(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t channel,
                         const unsigned int count, const uint8_t first_byte) {
    unsigned int pos = 0u;
    uint8_t window[DOS_STAGE_CAPACITY];
    bool eoi = false;
    while (pos < count) {
        eoi = false;
        const unsigned int got = dos_stage(unit, bank, channel, window, sizeof(window), &eoi);
        ck_assert_uint_gt(got, 0u);
        ck_assert_uint_le(pos + got, count);
        for (unsigned int i = 0u; i < got; ++i) {
            ck_assert_uint_eq(window[i], (uint8_t)(first_byte + pos + i));
        }
        pos += got;
        ck_assert_int_eq(eoi, pos == count);
        dos_get(unit, bank, channel, got);
    }
    eoi = true;
    ck_assert_uint_eq(dos_stage(unit, bank, channel, window, sizeof(window), &eoi), 0u);
}

static unsigned int directory_bytes(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t channel,
                                    uint8_t* const out, const unsigned int capacity) {
    unsigned int total = 0u;
    while (total < capacity) {
        bool eoi = false;
        const unsigned int cap = (capacity - total) < DOS_STAGE_CAPACITY ? (capacity - total) : DOS_STAGE_CAPACITY;
        const unsigned int got = dos_stage(unit, bank, channel, out + total, cap, &eoi);
        if (got == 0u) {
            break;
        }
        total += got;
        dos_get(unit, bank, channel, got);
        if (eoi) {
            break;
        }
    }
    return total;
}

static void fixture_rel_short(image_t* const image, const unsigned int format, const uint8_t record_size) {
    dos_media_bank_t tmp_bank = {0};
    dos_media_io_t io = {.flush = flush_image};
    ck_assert(diskimage_open(&io.image, read_image, image, image->size));
    io.image.write = write_image;
    ck_assert_int_eq(dos_media_set_slot(&tmp_bank, 0u, 0u, &io), DOS_MEDIA_OK);
    dos_unit_t tmp_unit;
    dos_reset(&tmp_unit, tmp_bank.units[0].model);
    const uint8_t open_cmd[] = {'0', ':', 'R', 'E', 'L', ',', 'L', ',', record_size};
    ck_assert_uint_ne(open_raw_name(&tmp_unit, &tmp_bank, 2u, open_cmd, sizeof(open_cmd)), DOS_UNUSED);
    dos_input_address(&tmp_unit, &tmp_bank, tmp_bank.units[0].model, IEEE_CMD_SECONDARY(2u), true);
    dos_listen_put(&tmp_unit, &tmp_bank, 'A', true);
    finish_open(&tmp_unit, &tmp_bank);
    ck_assert(dos_close(&tmp_unit, &tmp_bank, tmp_bank.units[0].model, 2u));
}

static const struct {
    const char* filename;
    size_t filename_length;
    const char* pattern;
    bool matches;
} native_open_wildcard_cases[] = {
    {"BASIC", 5, "?ASIC", true},
    {"BASIC", 5, "BASI?", true},
    {"BASIC", 5, "BA?IC", true},
    {"BASIC", 5, "B?S?C", true},
    {"BASIC", 5, "?????", true},
    {"BASIC", 5, "?*", true},
    {"BASIC", 5, "B?S*", true},
    {"BASIC", 5, "?????*", true},
    {"BASIC", 5, "BASIC*?", true},
    {"BASIC", 5, "BASIC", true},
    {"BASIC", 5, "BAS*", true},
    {"BASIC", 5, "BASIC?", false},
    {"BASIC", 5, "BASI??", false},
    {"BASIC", 5, "BA?IX", false},
    {"BASIC", 5, "B?SI", false},
    {"BASIC", 5, "BASIC?*", false},
    {"ABCDEFGHIJKLMNOP", 16, "ABCDEFGHIJKLMNO?", true},
    {"ABCDEFGHIJKLMNOP", 16, "????????????????", true},
    {"ABCDEFGHIJKLMNOP", 16, "ABCDEFGHIJKLMN?", false},
    {"A\xa4"
     "B",
     3, "A?B", true},
    {"A", 1, "?", true},
    {"A", 1, "??", false},
    {"BASIC", 5, "?", false},
    {"BASIC", 5, "*", true},
    {"BASIC", 5, "B*X", true},
    {"BASIC", 5, "X*", false},
    {"ABCDEFGHIJKLMNOP", 16, "?????????????????", true},
    {"ABCDEFGHIJKLMNOP", 16, "ABCDEFGHIJKLMNOPX", true},
    {"ABCDEFGHIJKLMNOP", 16, "ABCDEFGHIJKLMNO?X", true},
    {"ABCDEFGHIJKLMNOP", 16, "ABCDEFGHIJKLMNOX?", false},
    {"ABCDEFGHIJKLMNO", 15, "?????????????????", false},
    {"ABCDEFGHIJKLMNO\0", 16, "?????????????????", true},
    {"BaSIC", 5, "BAS?C", false},
    {"BaSIC", 5, "BaS?C", true},
    {"BaSIC", 5, "B?SIC", true},
    {"BASIC", 5, "bAS?C", false},
    {"A\0B", 3, "A?B", true},
    {"A\0B", 3, "A", false},
    {"A\0B", 3, "A?", false},
    {"\0AB", 3, "?AB", true},
    {"ABCDEFGHIJKLMNO\0", 16, "????????????????", true},
};

/** Verify native `OPEN` selection, file bytes, EOI, and exact misses for wildcard boundaries. */
START_TEST(test_open_native_wildcard_boundaries) {
    const unsigned int format = (unsigned int)_i / count_of(native_open_wildcard_cases);
    const size_t index = (size_t)_i % count_of(native_open_wildcard_cases);
    const diskimage_type_t type = format == 0u ? diskimage_type_d64 : diskimage_type_d80;
    image_t image;
    dos_media_bank_t bank = {0};
    mount_blank(&bank, &image, format);
    const dos_model_t model = bank.units[0].model;
    dos_unit_t unit;
    dos_reset(&unit, model);
    const uint8_t writer = open_name(&unit, &bank, 2u, "0:FIXTURE,S,W");
    ck_assert_uint_ne(writer, DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 'W', 4u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    const uint8_t directory_track = format == 0u ? 18u : 39u;
    uint8_t* const entry = sector_bytes(&image, type, directory_track, 1u);
    memset(entry + 5u, DISKIMAGE_FILENAME_PADDING, DISKIMAGE_FILENAME_SIZE);
    memcpy(entry + 5u, native_open_wildcard_cases[index].filename, native_open_wildcard_cases[index].filename_length);
    uint8_t name[2u + DISKIMAGE_FILENAME_SIZE + 1u + 4u];
    name[0] = '0';
    name[1] = ':';
    const unsigned int pattern_length = (unsigned int)strlen(native_open_wildcard_cases[index].pattern);
    memcpy(name + 2u, native_open_wildcard_cases[index].pattern, pattern_length);
    name[2u + pattern_length] = ',';
    name[3u + pattern_length] = 'S';
    name[4u + pattern_length] = ',';
    name[5u + pattern_length] = 'R';
    const uint8_t channel = open_bytes(&unit, &bank, IEEE_LOAD_CHANNEL, name, 2u + pattern_length + 4u);
    if (native_open_wildcard_cases[index].matches) {
        ck_assert_msg(channel != DOS_UNUSED, "format %u pattern '%s' status %u", format,
                      native_open_wildcard_cases[index].pattern, status_code(&unit));
        expect_bytes(&unit, &bank, channel, 4u, 'W');
        ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));
    } else {
        ck_assert_uint_eq(channel, DOS_UNUSED);
        ck_assert_uint_eq(status_code(&unit), DOS_STATUS_NOT_FOUND);
    }
    free(image.bytes);
}
END_TEST

/** Verify snapshot-backed `dos_stage`/`dos_get` O(1) commit, repeated preview, partial `GET`, multi-SA, and error 23.
 */
START_TEST(test_snapshot_stage_burst_partial_and_multi_sa) {
    const unsigned int format = (unsigned int)_i;
    image_t image;
    dos_media_bank_t bank = {0};
    mount_blank(&bank, &image, format);
    const dos_model_t model = bank.units[0].model;
    dos_unit_t unit;
    dos_reset(&unit, model);

    // Create a 600-byte 3-sector file `0:STREAM` and a second file `0:PEER`.
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:STREAM,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 0x10u, 600u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:PEER,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 0xa0u, 10u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    const uint8_t ch_stream = open_name(&unit, &bank, 2u, "0:STREAM,S,R");
    const uint8_t ch_peer = open_name(&unit, &bank, 3u, "0:PEER,S,R");
    ck_assert_uint_ne(ch_stream, DOS_UNUSED);
    ck_assert_uint_ne(ch_peer, DOS_UNUSED);

    // Repeated `dos_stage` without `dos_get` leaves `*unit` untouched and returns identical bytes.
    uint8_t win1[DOS_STAGE_CAPACITY], win2[DOS_STAGE_CAPACITY];
    bool eoi1 = true, eoi2 = true;
    ck_assert_uint_eq(dos_stage(&unit, &bank, ch_stream, win1, sizeof(win1), &eoi1), sizeof(win1));
    ck_assert_uint_eq(dos_stage(&unit, &bank, ch_stream, win2, sizeof(win2), &eoi2), sizeof(win2));
    ck_assert(!eoi1 && !eoi2);
    ck_assert_mem_eq(win1, win2, sizeof(win1));

    // Interleaved preview on `ch_peer` invalidates `tx_cache` for `ch_stream`, yet partial `dos_get` on `ch_stream`
    // still steps from `*unit`'s untouched pre-burst state!
    uint8_t peer_win[4];
    ck_assert_uint_eq(dos_stage(&unit, &bank, ch_peer, peer_win, sizeof(peer_win), &eoi1), 4u);
    dos_get(&unit, &bank, ch_stream, 5u);
    ck_assert_uint_eq(dos_stage(&unit, &bank, ch_stream, win1, 1u, &eoi1), 1u);
    ck_assert_uint_eq(win1[0], 0x15u);

    // Advance across sector 0 -> 1 seam (`offset 250`): full 64-byte `dos_stage` + `dos_get` performs only 1 sector
    // read!
    dos_get(&unit, &bank, ch_stream, 240u);
    const unsigned int reads_before = image.reads;
    ck_assert_uint_eq(dos_stage(&unit, &bank, ch_stream, win1, sizeof(win1), &eoi1), sizeof(win1));
    const unsigned int reads_after_stage = image.reads;
    ck_assert_uint_eq(reads_after_stage, reads_before + 1u);
    dos_get(&unit, &bank, ch_stream, sizeof(win1));
    // O(1) snapshot commit does NOT re-read the next sector!
    ck_assert_uint_eq(image.reads, reads_after_stage);

    expect_bytes(&unit, &bank, ch_stream, 600u - 5u - 240u - sizeof(win1), (uint8_t)(0x10u + 5u + 240u + sizeof(win1)));
    expect_bytes(&unit, &bank, ch_peer, 10u, 0xa0u);

    free(image.bytes);
}
END_TEST

/** Verify partial `GETERC` status cursor, CR reset, and `dos_finalize` rollback/retry on ordinary & `#` channels. */
START_TEST(test_geterc_partial_status_and_finalize_rollback) {
    const unsigned int format = (unsigned int)_i;
    image_t image;
    dos_media_bank_t bank = {0};
    mount_blank(&bank, &image, format);
    const dos_model_t model = bank.units[0].model;
    dos_unit_t unit;
    dos_reset(&unit, model);

    // Power-on status `73`: read 5 bytes, verify progress, consume remainder through CR -> resets to `00, OK`.
    char full_73[DOS_STATUS_TEXT_MAX + 1u];
    const unsigned int len73 = status_string(&unit, full_73);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_POWER_ON);
    dos_status_get(&unit, model, 5u);
    const dos_status_progress_t prog = dos_status_progress(&unit);
    ck_assert_uint_eq(prog.position, 5u);
    ck_assert_uint_eq(prog.length, len73);
    char suffix[DOS_STATUS_TEXT_MAX + 1u];
    ck_assert_uint_eq(status_string(&unit, suffix), len73 - 5u);
    ck_assert_mem_eq(suffix, full_73 + 5u, len73 - 5u);
    dos_status_get(&unit, model, len73 - 5u);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);

    // Open an ordinary writer + a clean `#` channel: `dos_finalize` rolls back on write/flush failure, then succeeds.
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:FINAL,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 'F', 12u);
    ck_assert_uint_ne(open_name(&unit, &bank, 3u, "#"), DOS_UNUSED);

    image.fail_write = image.writes + 1u;
    ck_assert(!dos_finalize(&unit, &bank));
    ck_assert_uint_ne(dos_find_channel(&unit, 2u), DOS_UNUSED);
    ck_assert_uint_ne(dos_find_channel(&unit, 3u), DOS_UNUSED);
    image.fail_write = 0u;

    image.fail_flush = true;
    ck_assert(!dos_finalize(&unit, &bank));
    ck_assert_uint_ne(dos_find_channel(&unit, 2u), DOS_UNUSED);
    image.fail_flush = false;

    ck_assert(dos_finalize(&unit, &bank));
    ck_assert_uint_eq(dos_find_channel(&unit, 2u), DOS_UNUSED);
    ck_assert_uint_eq(dos_find_channel(&unit, 3u), DOS_UNUSED);

    dos_reset(&unit, model);
    const uint8_t rd = open_name(&unit, &bank, 2u, "0:FINAL,S,R");
    ck_assert_uint_ne(rd, DOS_UNUSED);
    expect_bytes(&unit, &bank, rd, 12u, 'F');

    free(image.bytes);
}
END_TEST

/** 4040 direct `CLOSE` always runs `MAPOUT`, while explicit `CLOSE 0` enters `FRECHN` directly. */
START_TEST(test_direct_close_4040_clean_mapout_and_explicit_zero_bypass) {
    const unsigned int format = (unsigned int)_i;
    image_t image;
    dos_media_bank_t bank = {0};
    mount_blank(&bank, &image, format);
    const dos_model_t model = bank.units[0].model;
    dos_unit_t unit;
    dos_reset(&unit, model);

    const unsigned int bam_track = format == 0u ? 18u : 38u;
    const unsigned int parts = format == 0u ? 1u : format == 1u ? 2u : 4u;
    for (unsigned int part = 0u; part < parts; ++part) {
        uint8_t* const bam = sector_bytes(&image, bank.units[0].slots[0].io.image.type, bam_track, part * 3u);
        bam[2] = 0xffu;
    }
    send_command(&unit, &bank, "I0", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);
    ck_assert_uint_eq(unit.mdirty[0], 0u);

    const uint8_t direct = open_name(&unit, &bank, 2u, "#");
    ck_assert_uint_ne(direct, DOS_UNUSED);
    char status_buf[DOS_STATUS_TEXT_MAX + 1u];
    if (model == DOS_MODEL_4040) {
        ck_assert(!dos_close(&unit, &bank, model, 2u));
        (void)status_string(&unit, status_buf);
        ck_assert_str_eq(status_buf, "73,CBM DOS V2,18,00\r");
    } else {
        ck_assert(dos_close(&unit, &bank, model, 2u));
        (void)status_string(&unit, status_buf);
        ck_assert_str_eq(status_buf, "00, OK,00,00,0\r");
    }

    send_command(&unit, &bank, "N0:OK,ID", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);

    ck_assert_uint_ne(open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "#"), DOS_UNUSED);
    send_command(&unit, &bank, "B-A:0,1,4", false);
    finish_open(&unit, &bank);
    ck_assert_uint_ne(unit.mdirty[0], 0u);
    const unsigned int writes_before = image.writes;
    ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));
    ck_assert_uint_eq(image.writes, writes_before);
    ck_assert_uint_ne(unit.mdirty[0], 0u);

    free(image.bytes);
}
END_TEST

/** Cover `FNDLMT` `=`, `CKTM` `D`, `CMDER3` owner retirement, 4040 `$0` `INITDR`, `APPEND` `NBKL`, and `UJ` BAM clear.
 */
START_TEST(test_open_overrides_cmder3_append_blocks_and_4040_cold_bam) {
    const unsigned int format = (unsigned int)_i;
    image_t first, second;
    dos_media_bank_t bank = {0}, peer_bank = {0};
    mount_blank(&bank, &first, format);
    mount_blank(&peer_bank, &second, format);
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, &peer_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    const dos_model_t model = bank.units[0].model;
    dos_unit_t unit;
    dos_reset(&unit, model);

    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:EX2,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 0x20u, 254u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:EX2=IG,S,R"), DOS_UNUSED);
    ck_assert(dos_close(&unit, &bank, model, 2u));
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:EX2,P,D"), DOS_UNUSED);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:EX2,S,A"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 0x7eu, 1u);
    ck_assert(dos_close(&unit, &bank, model, 2u));
    const uint8_t* const dir = sector_bytes(&first, bank.units[0].slots[0].io.image.type, format == 0u ? 18u : 39u, 1u);
    ck_assert_uint_eq(dir[30], 3u);

    send_command(&unit, &bank, "I0", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(open_name(&unit, &bank, 2u, "NO,S,W*"), DOS_UNUSED);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_INVALID_NAME);
    if (model != DOS_MODEL_4040) {
        char st[DOS_STATUS_TEXT_MAX + 1u];
        (void)status_string(&unit, st);
        ck_assert_str_eq(st, "33,SYNTAX ERROR,00,00,1\r");
    }

    const uint8_t retained_ex2 = open_name(&unit, &bank, 2u, "0:EX2,S,R");
    ck_assert_uint_ne(retained_ex2, DOS_UNUSED);
    ck_assert_uint_eq(open_name(&unit, &bank, 2u, "0:MISSING,S,R"),
                      model == DOS_MODEL_4040 ? retained_ex2 : DOS_UNUSED);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    ck_assert_uint_ne(open_name(&unit, &bank, 4u, "0:EX2,S,R"), DOS_UNUSED);
    ck_assert_uint_ne(open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0"), DOS_UNUSED);
    ck_assert_int_eq(dos_find_channel(&unit, 4u) == DOS_UNUSED, model == DOS_MODEL_4040);
    ck_assert(dos_close(&unit, &bank, model, IEEE_COMMAND_CHANNEL));

    send_command(&unit, &bank, "UJ", false);
    finish_open(&unit, &bank);
    send_command(&unit, &bank, "B-A:0,1,0", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit),
                      model == DOS_MODEL_4040 ? DOS_STATUS_NO_BLOCK : DOS_STATUS_ILLEGAL_TRACK_SECTOR);

    free(first.bytes);
    free(second.bytes);
}
END_TEST

/** Bug 2: Copy-all and pattern `COPY` of a REL file must not double-free buffer 0 when a peer owns it. */
START_TEST(test_copy_all_rel_preserves_buffer_zero_ownership) {
    const unsigned int format = (unsigned int)_i / 2u;
    const bool pattern = (unsigned int)_i % 2u != 0u;
    dos_media_bank_t bank = {0}, source_bank = {0};
    image_t target, source;
    mount_blank(&bank, &target, format);
    mount_blank(&source_bank, &source, format);
    fixture_rel_short(&source, format, 4u);

    dos_unit_t src_unit;
    dos_reset(&src_unit, source_bank.units[0].model);
    ck_assert_uint_ne(open_name(&src_unit, &source_bank, 2u, "0:TAIL,S,W"), DOS_UNUSED);
    put_bytes(&src_unit, &source_bank, 2u, 0x41u, 5u);
    ck_assert(dos_close(&src_unit, &source_bank, source_bank.units[0].model, 2u));

    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, &source_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    const dos_model_t model = bank.units[0].model;
    dos_unit_t unit;
    dos_reset(&unit, model);

    send_command(&unit, &bank, "I1", false);
    finish_open(&unit, &bank);
    unit.lstdrv = 1u;
    const uint8_t peer = open_name(&unit, &bank, 3u, "#0");
    ck_assert_uint_ne(peer, DOS_UNUSED);
    ck_assert_uint_eq(unit.buf0[peer], 0u);
    send_command(&unit, &bank, "U1:3,1,1,0", false);
    finish_open(&unit, &bank);
    unit.bufs[0][7] = 0x5cu;
    const uint16_t peer_mask = unit.bufuse;

    send_command(&unit, &bank, pattern ? "C0:*=1:*" : "C0=1", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);
    ck_assert_uint_eq(unit.bufuse, peer_mask);
    ck_assert_uint_eq(unit.bufs[0][7], 0x5cu);

    const uint8_t tail_rd = open_name(&unit, &bank, 2u, "0:TAIL,S,R");
    ck_assert_uint_ne(tail_rd, DOS_UNUSED);
    expect_bytes(&unit, &bank, tail_rd, 5u, 0x41u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    const uint8_t rel_reader = open_name(&unit, &bank, 2u, "0:REL,L");
    ck_assert_uint_ne(rel_reader, DOS_UNUSED);
    uint8_t rec_byte = 0u;
    bool eoi = false;
    ck_assert_uint_eq(dos_stage(&unit, &bank, rel_reader, &rec_byte, 1u, &eoi), 1u);
    ck_assert_uint_eq(rec_byte, 'A');
    ck_assert(eoi);

    free(source.bytes);
    free(target.bytes);
}
END_TEST

/** Bugs 3, 5, 6: Secondary reselection clears `collecting`/`cmdwat`, `CLRCB` clears 58 bytes, `SCRATCH` bounds comma.
 */
START_TEST(test_transport_reselection_clrcb_58_and_scratch_comma_bound) {
    const unsigned int format = (unsigned int)_i;
    image_t image;
    dos_media_bank_t bank = {0};
    mount_blank(&bank, &image, format);
    const dos_model_t model = bank.units[0].model;
    dos_unit_t unit;
    dos_reset(&unit, model);

    ck_assert_uint_ne(open_name(&unit, &bank, 4u, "0:KEEP,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 4u, 0x31u, 3u);
    ck_assert(dos_close(&unit, &bank, model, 4u));
    const uint8_t direct = open_name(&unit, &bank, 2u, "#");
    ck_assert_uint_ne(direct, DOS_UNUSED);

    dos_input_address(&unit, &bank, model, IEEE_CMD_OPEN(3u), true);
    dos_listen_put(&unit, &bank, 'I', false);
    dos_input_address(&unit, &bank, model, IEEE_CMD_SECONDARY(2u), true);
    dos_listen_put(&unit, &bank, 0x77u, true);
    ck_assert(!dos_input_ready(&unit));
    ck_assert_uint_eq(unit.bufs[unit.buf0[direct]][1], 0x77u);

    dos_input_address(&unit, &bank, model, IEEE_CMD_SECONDARY(IEEE_COMMAND_CHANNEL), true);
    dos_listen_put(&unit, &bank, 'I', true);
    ck_assert(dos_input_ready(&unit));
    dos_input_address(&unit, &bank, model, IEEE_CMD_SECONDARY(IEEE_COMMAND_CHANNEL), true);
    ck_assert(!dos_input_ready(&unit));
    dos_listen_put(&unit, &bank, 'I', true);
    ck_assert(dos_input_ready(&unit));
    dos_input_address(&unit, &bank, model, IEEE_CMD_SECONDARY(IEEE_COMMAND_CHANNEL), false);
    ck_assert(!dos_input_ready(&unit));
    dos_input_address(&unit, &bank, model, IEEE_CMD_SECONDARY(IEEE_COMMAND_CHANNEL), true);
    dos_listen_put(&unit, &bank, 'I', true);
    ck_assert(dos_input_ready(&unit));
    dos_input_address(&unit, &bank, model, IEEE_CMD_CLOSE(2u), true);
    ck_assert(!dos_input_ready(&unit));

    uint8_t u0_cmd[DOS_COMMAND_RECEIVE_CAPACITY];
    memset(u0_cmd, 'X', sizeof(u0_cmd));
    u0_cmd[0] = 'U';
    u0_cmd[1] = '0';
    u0_cmd[DOS_COMMAND_LIMIT] = ':';
    send_raw_command(&unit, &bank, u0_cmd, sizeof(u0_cmd));
    send_command(&unit, &bank, "I0", false);
    finish_open(&unit, &bank);
    for (unsigned int idx = 0u; idx < DOS_COMMAND_LIMIT; ++idx) {
        ck_assert_uint_eq(unit.bufs[DOS_CMD_BUF][idx], 0u);
    }
    ck_assert_uint_eq(unit.bufs[DOS_CMD_BUF][DOS_COMMAND_LIMIT], ':');

    uint8_t scratch_cmd[DOS_COMMAND_LIMIT];
    memset(scratch_cmd, 'Z', sizeof(scratch_cmd));
    memcpy(scratch_cmd, "S0:KEEP,", 8u);
    scratch_cmd[DOS_COMMAND_LIMIT - 1u] = ',';
    send_raw_command(&unit, &bank, scratch_cmd, sizeof(scratch_cmd));
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_FILES_SCRATCHED);
    ck_assert_uint_eq(open_name(&unit, &bank, 2u, "0:KEEP,S,R"), DOS_UNUSED);

    free(image.bytes);
}
END_TEST

/** Bug 7: Zero-capacity `dos_stage` must not retire ordinary/direct readiness or advance directory rows. */
START_TEST(test_zero_capacity_stage_is_side_effect_free) {
    const unsigned int format = (unsigned int)_i;
    image_t image;
    dos_media_bank_t bank = {0};
    mount_blank(&bank, &image, format);
    const dos_model_t model = bank.units[0].model;
    dos_unit_t unit;
    dos_reset(&unit, model);

    for (unsigned int f = 0u; f < 9u; ++f) {
        char spec[20];
        snprintf(spec, sizeof(spec), "0:F%u,S,W", f);
        ck_assert_uint_ne(open_name(&unit, &bank, 2u, spec), DOS_UNUSED);
        put_bytes(&unit, &bank, 2u, (uint8_t)('A' + f), 2u);
        ck_assert(dos_close(&unit, &bank, model, 2u));
    }

    const uint8_t seq = open_name(&unit, &bank, 2u, "0:F0,S,R");
    const uint8_t dir_raw = open_name(&unit, &bank, 3u, "#");
    const uint8_t listing = open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0:*");
    ck_assert_uint_ne(seq, DOS_UNUSED);
    ck_assert_uint_ne(dir_raw, DOS_UNUSED);
    ck_assert_uint_ne(listing, DOS_UNUSED);

    bool eoi = true;
    unsigned int reads = image.reads;
    ck_assert_uint_eq(dos_stage(&unit, &bank, seq, NULL, 0u, &eoi), 0u);
    ck_assert(!eoi);
    ck_assert(channel_talk_ready(&unit, seq));
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);

    eoi = true;
    ck_assert_uint_eq(dos_stage(&unit, &bank, dir_raw, NULL, 0u, &eoi), 0u);
    ck_assert(!eoi);
    ck_assert(channel_talk_ready(&unit, dir_raw));
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);

    for (unsigned int row_idx = 0u; row_idx < 8u; ++row_idx) {
        uint8_t row[32];
        ck_assert_uint_eq(dos_stage(&unit, &bank, listing, row, sizeof(row), &eoi), sizeof(row));
        dos_get(&unit, &bank, listing, sizeof(row));
    }
    reads = image.reads;
    eoi = true;
    ck_assert_uint_eq(dos_stage(&unit, &bank, listing, NULL, 0u, &eoi), 0u);
    ck_assert(!eoi);
    ck_assert_uint_eq(image.reads, reads);
    ck_assert(channel_talk_ready(&unit, listing));

    uint8_t byte = 0u;
    ck_assert_uint_eq(dos_stage(&unit, &bank, seq, &byte, 1u, &eoi), 1u);
    ck_assert_uint_eq(byte, 'A');

    free(image.bytes);
}
END_TEST

/** Bugs 8 & 9: `SETDRV` tests `X:` before `:` (`::FILE` vs `:::FILE`), and `COMPAR` respects explicit `$A0` lengths. */
START_TEST(test_setdrv_double_colon_and_literal_a0_matching) {
    const unsigned int format = (unsigned int)_i;
    image_t first, second;
    dos_media_bank_t bank = {0}, peer_bank = {0};
    mount_blank(&bank, &first, format);
    mount_blank(&peer_bank, &second, format);
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, &peer_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    const dos_model_t model = bank.units[0].model;
    dos_unit_t unit;
    dos_reset(&unit, model);

    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "1:TARGET,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 'T', 2u);
    ck_assert(dos_close(&unit, &bank, model, 2u));
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0::COLON,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 'C', 2u);
    ck_assert(dos_close(&unit, &bank, model, 2u));
    ck_assert_uint_eq(unit.lstdrv, 0u);

    send_command(&unit, &bank, "C0:OUT=::TARGET", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_NOT_FOUND);

    send_command(&unit, &bank, "R0:OUT=::TARGET", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_NOT_FOUND);

    send_command(&unit, &bank, "S0:NONE,::TARGET", false);
    finish_open(&unit, &bank);
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "1:TARGET,S,R"), DOS_UNUSED);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    send_command(&unit, &bank, "C0:COPIED=:::COLON", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);
    uint8_t dir_buf[160];
    const uint8_t dir_ch = open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0:NONE,:::COLON");
    ck_assert_uint_ne(dir_ch, DOS_UNUSED);
    ck_assert_uint_eq(directory_bytes(&unit, &bank, dir_ch, dir_buf, sizeof(dir_buf)), 96u);
    ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));

    const uint8_t create_ay[] = {'0', ':', 'A', 0xa0u, 'Y', ',', 'S', ',', 'W'};
    const uint8_t create_axyz[] = {'0', ':', 'A', 0xa0u, 'X', 'Y', 'Z', ',', 'S', ',', 'W'};
    ck_assert_uint_ne(open_raw_name(&unit, &bank, 2u, create_ay, sizeof(create_ay)), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, '1', 1u);
    ck_assert(dos_close(&unit, &bank, model, 2u));
    ck_assert_uint_ne(open_raw_name(&unit, &bank, 2u, create_axyz, sizeof(create_axyz)), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, '2', 1u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    const uint8_t open_ax[] = {'0', ':', 'A', 0xa0u, 'X', ',', 'S', ',', 'R'};
    ck_assert_uint_eq(open_raw_name(&unit, &bank, 2u, open_ax, sizeof(open_ax)), DOS_UNUSED);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_NOT_FOUND);

    const uint8_t open_astar[] = {'0', ':', 'A', 0xa0u, '*', ',', 'S', ',', 'R'};
    const uint8_t star_ch = open_raw_name(&unit, &bank, 2u, open_astar, sizeof(open_astar));
    ck_assert_uint_ne(star_ch, DOS_UNUSED);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    const uint8_t scratch_ax[] = {'S', '0', ':', 'A', 0xa0u, 'X'};
    send_raw_command(&unit, &bank, scratch_ax, sizeof(scratch_ax));
    finish_open(&unit, &bank);
    ck_assert_uint_ne(open_raw_name(&unit, &bank, 2u, create_ay, 5u), DOS_UNUSED);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    const uint8_t scratch_astar[] = {'S', '0', ':', 'A', 0xa0u, '*'};
    send_raw_command(&unit, &bank, scratch_astar, sizeof(scratch_astar));
    finish_open(&unit, &bank);
    ck_assert_uint_eq(open_raw_name(&unit, &bank, 2u, create_ay, 5u), DOS_UNUSED);
    ck_assert_uint_eq(open_raw_name(&unit, &bank, 2u, create_axyz, 7u), DOS_UNUSED);

    free(first.bytes);
    free(second.bytes);
}
END_TEST

/** Bug 10: Cover all 8 `OPEN` and directory listing compatibility edge cases. */
START_TEST(test_open_and_directory_compatibility_edges) {
    const unsigned int format = (unsigned int)_i;
    image_t first, second;
    dos_media_bank_t bank = {0}, peer_bank = {0};
    mount_blank(&bank, &first, format);
    mount_blank(&peer_bank, &second, format);
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, &peer_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    const dos_model_t model = bank.units[0].model;
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;
    const uint8_t root = format == 0u ? 18u : 39u;
    dos_unit_t unit;
    dos_reset(&unit, model);

    // 1. 4040 masks `FILTRK` with `$3F` in `OPEN` (`$80` -> track 0 missing, `$80 | trk` -> `trk`).
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:MASKED,P,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 0x33u, 2u);
    ck_assert(dos_close(&unit, &bank, model, 2u));
    uint8_t* const dir0 = sector_bytes(&first, type, root, 1u);
    const uint8_t real_track = dir0[3];
    dir0[3] = 0x80u;
    const uint8_t m40 = open_name(&unit, &bank, 2u, "0:MASKED,P,R");
    if (model == DOS_MODEL_4040) {
        ck_assert_uint_eq(m40, DOS_UNUSED);
        ck_assert_uint_eq(status_code(&unit), DOS_STATUS_NOT_FOUND);
    } else if (m40 != DOS_UNUSED) {
        ck_assert(dos_close(&unit, &bank, model, 2u));
    }
    dir0[3] = (uint8_t)(0x80u | real_track);
    const uint8_t m81 = open_name(&unit, &bank, 2u, "0:MASKED,P,R");
    if (model == DOS_MODEL_4040) {
        ck_assert_uint_ne(m81, DOS_UNUSED);
        expect_bytes(&unit, &bank, m81, 2u, 0x33u);
        ck_assert(dos_close(&unit, &bank, model, 2u));
    } else if (m81 != DOS_UNUSED) {
        ck_assert(dos_close(&unit, &bank, model, 2u));
    }
    dir0[3] = real_track;

    // 2 & 3. Pattern drive inheritance (`$0:NONE,1:NONE,:GAMMA`), `SIMPRS` on `SA != 0`, and absent-partner fallback.
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:1FILE,P,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 'X', 1u);
    ck_assert(dos_close(&unit, &bank, model, 2u));
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "1:GAMMA,P,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 'G', 1u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    uint8_t listing[320];
    uint8_t ch = open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0:NONE,1:NONE,:GAMMA");
    ck_assert_uint_ne(ch, DOS_UNUSED);
    ck_assert_uint_eq(directory_bytes(&unit, &bank, ch, listing, sizeof(listing)), 160u);
    ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));

    unit.lstdrv = 0u;
    ch = open_name(&unit, &bank, 2u, "$FOO1");
    ck_assert_uint_ne(ch, DOS_UNUSED);
    ck_assert_uint_eq(unit.drvnum, 1u);
    ck_assert(dos_close(&unit, &bank, model, 2u));
    unit.lstdrv = 0u;
    ch = open_name(&unit, &bank, 2u, "$1*");
    ck_assert_uint_ne(ch, DOS_UNUSED);
    ck_assert_uint_eq(unit.drvnum, 0u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, NULL), DOS_MEDIA_OK);
    unit.lstdrv = 0u;
    ch = open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$1*");
    ck_assert_uint_ne(ch, DOS_UNUSED);
    ck_assert_uint_eq(directory_bytes(&unit, &bank, ch, listing, sizeof(listing)), 96u);
    ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));

    ch = open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$1:NONE,0:1FILE");
    ck_assert_uint_ne(ch, DOS_UNUSED);
    ck_assert_uint_eq(directory_bytes(&unit, &bank, ch, listing, sizeof(listing)), 96u);
    ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));

    // 4. Exact-pattern completion in listings: duplicate `"DUP"` emits once; `SEQ` before `PRG` under `=P` emits 0.
    memcpy(dir0 + 64u, dir0, 32u);
    memcpy(dir0 + 64u + 5u, "DUP\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0", 16u);
    dir0[64u + 2u] = 0x81u;
    memcpy(dir0 + 96u, dir0, 32u);
    memcpy(dir0 + 96u + 5u, "DUP\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0\xa0", 16u);
    dir0[96u + 2u] = 0x82u;

    ch = open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0:DUP");
    ck_assert_uint_ne(ch, DOS_UNUSED);
    ck_assert_uint_eq(directory_bytes(&unit, &bank, ch, listing, sizeof(listing)), 96u);
    ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));

    ch = open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0:DUP=P");
    ck_assert_uint_ne(ch, DOS_UNUSED);
    ck_assert_uint_eq(directory_bytes(&unit, &bank, ch, listing, sizeof(listing)), 64u);
    ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));

    // 5. `$8D` and 4-comma `MXFILS - 1` boundaries in `LOADIR`.
    ck_assert_uint_eq(open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0:1FILE=P,S"), DOS_UNUSED);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_SYNTAX);
    ck_assert_uint_eq(open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0:1FILE=*"), DOS_UNUSED);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_SYNTAX);
    ch = open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0:1FILE=P\x8d,*");
    ck_assert_uint_ne(ch, DOS_UNUSED);
    ck_assert_uint_eq(directory_bytes(&unit, &bank, ch, listing, sizeof(listing)), 96u);
    ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));
    ch = open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0:DUP,0:N1,0:N2,0:N3,0:N4=P");
    ck_assert_uint_ne(ch, DOS_UNUSED);
    ck_assert_uint_eq(directory_bytes(&unit, &bank, ch, listing, sizeof(listing)), 96u);
    ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));

    // 6. DOS 2.7 `NEWDIR` runs `AUTOI` after warm reset (`U9`), refreshing stale `ndb[0]` free-block counts.
    if (model != DOS_MODEL_4040) {
        const uint16_t true_free = unit.ndb[0];
        unit.ndb[0] = 12u;
        send_command(&unit, &bank, "U9", false);
        finish_open(&unit, &bank);
        ch = open_name(&unit, &bank, IEEE_LOAD_CHANNEL, "$0:NONE");
        ck_assert_uint_ne(ch, DOS_UNUSED);
        ck_assert_uint_eq(directory_bytes(&unit, &bank, ch, listing, sizeof(listing)), 64u);
        const uint16_t listed_free = listing[34] | ((uint16_t)listing[35] << 8u);
        ck_assert_uint_eq(listed_free, true_free);
        ck_assert(dos_close(&unit, &bank, model, IEEE_LOAD_CHANNEL));
    }

    // 7 & 8. Reopening a healthy REL secondary as directory succeeds via `FRECHN`, and failed REL creation
    // before `ADDFIL` does not protect entry 0 (`MASKED`) from `SCRATCH`.
    fixture_rel_short(&second, format, 4u);
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, &peer_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    send_command(&unit, &bank, "I0", false);
    finish_open(&unit, &bank);
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "1:REL,L"), DOS_UNUSED);
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "$0"), DOS_UNUSED);
    ck_assert(!dos_work_pending(&unit));
    ck_assert(dos_close(&unit, &bank, model, 2u));

    first.fail_write = first.writes + 1u;
    static const uint8_t rel_create[] = {'0', ':', 'N', 'R', 'E', 'L', ',', 'L', ',', 4u};
    (void)open_raw_name(&unit, &bank, 3u, rel_create, sizeof(rel_create));
    first.fail_write = 0u;
    send_command(&unit, &bank, "S0:MASKED", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_FILES_SCRATCHED);
    ck_assert_uint_eq(dir0[2], 0u);

    free(first.bytes);
    free(second.bytes);
}
END_TEST

/** Bug 11: Cover `COPY` `=` source list, missing first REL record `50`, private `ERWORD`, seam read, and `LK25` stall.
 */
START_TEST(test_copy_compatibility_edges) {
    const unsigned int format = (unsigned int)_i;
    dos_media_bank_t bank = {0}, source_bank = {0};
    image_t target, source;
    mount_blank(&bank, &target, format);
    mount_blank(&source_bank, &source, format);
    fixture_rel_short(&source, format, 4u);
    const dos_model_t model = bank.units[0].model;
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;
    const uint8_t root = format == 0u ? 18u : 39u;

    dos_unit_t setup_unit;
    dos_reset(&setup_unit, model);
    ck_assert_uint_ne(open_name(&setup_unit, &source_bank, 2u, "0:BIGSEQ,S,W"), DOS_UNUSED);
    put_bytes(&setup_unit, &source_bank, 2u, 'Q', 260u);
    ck_assert(dos_close(&setup_unit, &source_bank, model, 2u));

    // Create `0:REL255,L,255` on `source` whose single-block first record spans past byte 255 (`LRF` set at `OROW`).
    static const uint8_t rel255_open[] = {'0', ':', 'R', 'E', 'L', '2', '5', '5', ',', 'L', ',', 0xffu};
    ck_assert_uint_ne(open_raw_name(&setup_unit, &source_bank, 2u, rel255_open, sizeof(rel255_open)), DOS_UNUSED);
    ck_assert(dos_close(&setup_unit, &source_bank, model, 2u));

    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, &source_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    dos_unit_t unit;
    dos_reset(&unit, model);

    // 1. `=` inside a source filename must not drop trailing comma-separated sources.
    send_command(&unit, &bank, "C0:DST=1:BIGSEQ=IGN,1:MISSING", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_NOT_FOUND);

    // 2. `COPY` of a REL file whose first record has `LRF` set (`RS = 255` unlinked) fails with `50, RECORD NOT
    // PRESENT`.
    send_command(&unit, &bank, "C0:EMPTYREL=1:REL255", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_NO_RECORD);

    // 3. Unrelated `ERRBUF` change mid-slice does not abort a healthy `COPY`, while `51` overflow aborts `COPY`
    // even if channel-15 status is consumed mid-way.
    send_command(&unit, &bank, "C0:OVER=1:BIGSEQ", false);
    if (dos_work_pending(&unit)) {
        dos_status(&unit, model, DOS_STATUS_READ_ERROR, 1u, 0u);
    }
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);

    send_command(&unit, &bank, "C0:OVFREL=1:REL,1:BIGSEQ", false);
    for (unsigned int step = 0u; dos_work_pending(&unit) && step < 128u; ++step) {
        dos_work(&unit, &bank);
        if (!dos_work_pending(&unit) && status_code(&unit) == DOS_STATUS_RECORD_OVERFLOW) {
            dos_status_get(&unit, model, DOS_STATUS_TEXT_MAX);
        }
    }
    const uint8_t* const target_dir = sector_bytes(&target, type, root, 1u);
    for (unsigned int off = 0u; off < DISKIMAGE_SECTOR_SIZE; off += 32u) {
        if (memcmp(target_dir + off + 5u, "OVFREL", 6u) == 0) {
            ck_assert_uint_eq(target_dir[off + 30u], 0u);
        }
    }

    // 4. `LOOKUP` uses `COMPAR` (`$A0` terminator only) and stalls in `LK25`/`LK26` on a zero-track target match.
    uint8_t* const zero_slot = sector_bytes(&target, type, root, 1u) + 192u;
    memset(zero_slot, 0, 32u);
    zero_slot[2] = 0x81u;
    zero_slot[3] = 0u;
    memcpy(zero_slot + 5u, "ZERO\xa0JUNKJUNKJUN", 16u);
    send_command(&unit, &bank, "C0:ZERO=1:REL", false);
    finish_open(&unit, &bank);
    ck_assert(unit.stalled);
    dos_reset(&unit, model);

    free(source.bytes);
    free(target.bytes);
}
END_TEST

/** Bug 12: `VALIDATE` reports `66` without `INITDR` recovery and validates zero-track data chain after side chain
 * (`VD17`). */
START_TEST(test_validate_illegal_geometry_and_zero_data_after_side_chain) {
    const unsigned int format = (unsigned int)_i;
    image_t image;
    dos_media_bank_t bank = {0};
    mount_blank(&bank, &image, format);
    const dos_model_t model = bank.units[0].model;
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;
    const uint8_t root = format == 0u ? 18u : 39u;
    dos_unit_t unit;
    dos_reset(&unit, model);

    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:VD17,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 'V', 4u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    uint8_t* const entry = sector_bytes(&image, type, root, 1u);
    entry[3] = 0u;
    entry[4] = 5u;
    entry[21] = 2u;
    entry[22] = 0u;
    uint8_t* const side = sector_bytes(&image, type, 2u, 0u);
    side[0] = 0u;
    side[1] = 0x11u;

    send_command(&unit, &bank, "V0", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_ILLEGAL_TRACK_SECTOR);
    char st[DOS_STATUS_TEXT_MAX + 1u];
    (void)status_string(&unit, st);
    ck_assert_str_eq(st, model == DOS_MODEL_4040 ? "66,ILLEGAL TRACK OR SECTOR,00,05\r"
                                                 : "66,ILLEGAL TRACK OR SECTOR,00,05,0\r");
    ck_assert_uint_ne(fixture_bam_entry(&image, format, 2u)[1] & 1u, 0u);

    free(image.bytes);
}
END_TEST

/** Bugs 4 & 13: Failed format BAM safety, `INITDR` error unwind, `CLDCHN` `LSTJOB`, `NEW` read counts, empty label,
 * `TAGCMD`. */
START_TEST(test_format_and_initialize_compatibility_edges) {
    const unsigned int format = (unsigned int)_i;
    image_t first, second;
    dos_media_bank_t bank = {0}, peer_bank = {0};
    mount_blank(&bank, &first, format);
    mount_blank(&peer_bank, &second, format);
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, &peer_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    const dos_model_t model = bank.units[0].model;
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;
    dos_unit_t unit;
    dos_reset(&unit, model);

    // 1. Failed `NEW` (`21,READ ERROR` via 4040 `FMT105`, `23,READ ERROR` via DOS 2.7 `901887-01.bin` `$06D3`) never
    // leaves scratch bytes as valid BAM.
    first.fail_write = 2u;
    send_command(&unit, &bank, "N0:FAIL,ID", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), model == DOS_MODEL_4040 ? 21u : DOS_STATUS_READ_ERROR);
    first.fail_write = 0u;
    free(first.bytes);
    mount_blank(&bank, &first, format);
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, &peer_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    dos_reset(&unit, model);
    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:AFTERFAIL,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 'A', 2u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    // 2. Failed `INITDR` unwinds immediately; consuming status never allows quick `NEW` or `VALIDATE` to write.
    first.writes = 0u;
    first.fail_read = first.reads + 1u;
    send_command(&unit, &bank, "N0:QUICK", false);
    dos_status_get(&unit, model, DOS_STATUS_TEXT_MAX);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(first.writes, 0u);

    first.fail_read = first.reads + 1u;
    send_command(&unit, &bank, "V0", false);
    dos_status_get(&unit, model, DOS_STATUS_TEXT_MAX);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(first.writes, 0u);
    first.fail_read = 0u;

    // 3. `CLDCHN` tests active-page `LSTJOB` drive bit: `#` opened on drive 0 then `U1` on drive 1 is freed by `I1`,
    // kept by `I0`.
    send_command(&unit, &bank, "I0", false);
    finish_open(&unit, &bank);
    send_command(&unit, &bank, "I1", false);
    finish_open(&unit, &bank);
    unit.lstdrv = 0u;
    const uint8_t ch = open_name(&unit, &bank, 2u, "#");
    ck_assert_uint_ne(ch, DOS_UNUSED);
    send_command(&unit, &bank, "U1:2,1,1,0", false);
    finish_open(&unit, &bank);
    send_command(&unit, &bank, "I0", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(dos_find_channel(&unit, 2u), ch);
    send_command(&unit, &bank, "I1", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(dos_find_channel(&unit, 2u), DOS_UNUSED);

    // 4. Exact read counts & empty-label `N0:,42` (`TRCMBF` copies `','` at byte 0 + 27 `$A0` padding bytes!).
    first.reads = 0u;
    send_command(&unit, &bank, "N0:,42", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);
    if (model == DOS_MODEL_4040) {
        ck_assert_uint_eq(first.reads, 0u);
    } else {
        ck_assert_uint_gt(first.reads, 1u);
    }
    const uint8_t* const hdr = sector_bytes(&first, type, format == 0u ? 18u : 39u, 0u);
    const unsigned int name_off = format == 0u ? 144u : 6u;
    ck_assert_uint_eq(hdr[name_off], ',');
    ck_assert_uint_eq(hdr[name_off + 1u], 0xa0u);
    ck_assert_uint_eq(hdr[name_off + 18u], '4');
    ck_assert_uint_eq(hdr[name_off + 19u], '2');

    first.reads = 0u;
    send_command(&unit, &bank, "N0:QUICK", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);
    if (model == DOS_MODEL_4040) {
        ck_assert_uint_eq(first.reads, 1u);
    }

    // 5. `TAGCMD`/`PARSE` syntax rules on `NEW`.
    send_command(&unit, &bank, "N*:BAD", false);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_SYNTAX);
    send_command(&unit, &bank, "N=:BAD", false);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_SYNTAX);
    send_command(&unit, &bank, "N=0:OK", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);
    send_command(&unit, &bank, "N0:OK,ID,A,B,*=?", false);
    finish_open(&unit, &bank);
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);

    free(first.bytes);
    free(second.bytes);
}
END_TEST

/** Bug 14: Zero-count `B-R` + `B-P 255` switches via `DBLBUF` to retained alternate RAM buffer, and remounts reject
 * stale generation. */
START_TEST(test_zero_count_block_read_alternate_switch_and_remount_guards) {
    const unsigned int format = (unsigned int)_i;
    dos_media_bank_t bank = {0}, peer_bank = {0}, repl_bank = {0};
    image_t first, second, repl;
    mount_blank(&bank, &first, format);
    mount_blank(&peer_bank, &second, format);
    mount_blank(&repl_bank, &repl, format);
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 1u, &peer_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    const dos_model_t model = bank.units[0].model;
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;
    dos_unit_t unit;
    dos_reset(&unit, model);

    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:ONE,P,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 0x11u, 10u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:READ,P,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 0x21u, 600u);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    send_command(&unit, &bank, "I1", false);
    finish_open(&unit, &bank);

    // Seed buffer 8 in RAM (`OPNRCH` claims buffers 9 and 8 while `IRSA` lookup holds 11 and 10) via `#8`, then close
    // it.
    const uint8_t seed = open_name(&unit, &bank, 3u, "#8");
    ck_assert_uint_ne(seed, DOS_UNUSED);
    memset(unit.bufs[8], 0, DISKIMAGE_SECTOR_SIZE);
    unit.bufs[8][0] = 0u;
    unit.bufs[8][1] = 4u;
    unit.bufs[8][2] = 'X';
    unit.bufs[8][3] = 'Y';
    unit.bufs[8][4] = 'Z';
    ck_assert(dos_close(&unit, &bank, model, 3u));

    uint8_t* const zpage = sector_bytes(&first, type, 1u, 3u);
    memset(zpage, 0x2au, DISKIMAGE_SECTOR_SIZE);
    zpage[0] = 0u;
    const uint8_t reader = open_name(&unit, &bank, 2u, "0:ONE,P,R");
    ck_assert_uint_ne(reader, DOS_UNUSED);
    ck_assert_uint_eq(unit.buf1[reader] & 0x1fu, 8u);
    send_command(&unit, &bank, "B-R:2,0,1,3", false);
    finish_open(&unit, &bank);
    send_command(&unit, &bank, "B-P:2,255", false);
    finish_open(&unit, &bank);
    const unsigned int reads_before = first.reads;
    uint8_t alt_out[8];
    bool eoi = false;
    const unsigned int got_alt = directory_bytes(&unit, &bank, reader, alt_out, sizeof(alt_out));
    const uint8_t expected_alt[] = {0x2au, 0x2au, 'X', 'Y', 'Z'};
    ck_assert_uint_eq(got_alt, sizeof(expected_alt));
    ck_assert_mem_eq(alt_out, expected_alt, sizeof(expected_alt));
    ck_assert_uint_eq(first.reads, reads_before);
    ck_assert(dos_close(&unit, &bank, model, 2u));

    // Remounting slot 0 invalidates both unit slots: crossing a multi-sector file seam fails with `29, DISK ID
    // MISMATCH` without reading from `repl`!
    const uint8_t multi = open_name(&unit, &bank, 2u, "0:READ,P,R");
    ck_assert_uint_ne(multi, DOS_UNUSED);
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 0u, &repl_bank.units[0].slots[0].io), DOS_MEDIA_OK);
    repl.reads = 0u;
    uint8_t drain_buf[640];
    (void)directory_bytes(&unit, &bank, multi, drain_buf, sizeof(drain_buf));
    ck_assert_uint_eq(status_code(&unit), 29u);
    ck_assert_uint_eq(repl.reads, 0u);

    free(first.bytes);
    free(second.bytes);
    free(repl.bytes);
}
END_TEST

/** Bug 15: `CLSDIR` `@:` replacement checks `$20` and nonzero replacement track (`67`) before reclaiming old chain. */
START_TEST(test_replace_close_clsdir_inspects_directory_before_reclaiming) {
    const unsigned int format = (unsigned int)_i;
    image_t image;
    dos_media_bank_t bank = {0};
    mount_blank(&bank, &image, format);
    const dos_model_t model = bank.units[0].model;
    const diskimage_type_t type = bank.units[0].slots[0].io.image.type;
    const uint8_t root = format == 0u ? 18u : 39u;
    dos_unit_t unit;
    dos_reset(&unit, model);

    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "0:ORIG,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 'O', 10u);
    ck_assert(dos_close(&unit, &bank, model, 2u));
    uint8_t* const entry = sector_bytes(&image, type, root, 1u);
    const uint8_t orig_track = entry[3];
    const uint8_t orig_sector = entry[4];

    ck_assert_uint_ne(open_name(&unit, &bank, 2u, "@0:ORIG,S,W"), DOS_UNUSED);
    put_bytes(&unit, &bank, 2u, 'N', 10u);
    const uint8_t saved_repl_track = entry[28];
    entry[28] = 0u;
    entry[29] = 7u;
    ck_assert(!dos_close(&unit, &bank, model, 2u));
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_ILLEGAL_SYSTEM_TRACK_SECTOR);
    char st[DOS_STATUS_TEXT_MAX + 1u];
    (void)status_string(&unit, st);
    ck_assert_str_eq(st, model == DOS_MODEL_4040 ? "67,ILLEGAL TRACK OR SECTOR,00,07\r"
                                                 : "67,ILLEGAL TRACK OR SECTOR,00,07,0\r");
    ck_assert_uint_eq(fixture_bam_entry(&image, format, orig_track)[1u + orig_sector / 8u] & (1u << (orig_sector & 7u)),
                      0u);

    entry[28] = saved_repl_track;
    entry[2] &= (uint8_t)~0x20u;
    ck_assert(dos_close(&unit, &bank, model, 2u));
    ck_assert_uint_eq(status_code(&unit), DOS_STATUS_OK);
    ck_assert_uint_eq(entry[3], orig_track);
    ck_assert_uint_eq(entry[4], orig_sector);
    ck_assert_uint_eq(fixture_bam_entry(&image, format, orig_track)[1u + orig_sector / 8u] & (1u << (orig_sector & 7u)),
                      0u);

    free(image.bytes);
}
END_TEST

Suite* dos_suite(void) {
    Suite* const suite = suite_create("dos");
    TCase* const core = tcase_create("core");
    tcase_add_loop_test(core, test_open_native_wildcard_boundaries, 0, 2 * count_of(native_open_wildcard_cases));
    tcase_add_loop_test(core, test_snapshot_stage_burst_partial_and_multi_sa, 0, 3);
    tcase_add_loop_test(core, test_geterc_partial_status_and_finalize_rollback, 0, 3);
    tcase_add_loop_test(core, test_direct_close_4040_clean_mapout_and_explicit_zero_bypass, 0, 3);
    tcase_add_loop_test(core, test_open_overrides_cmder3_append_blocks_and_4040_cold_bam, 0, 3);
    tcase_add_loop_test(core, test_copy_all_rel_preserves_buffer_zero_ownership, 0, 6);
    tcase_add_loop_test(core, test_transport_reselection_clrcb_58_and_scratch_comma_bound, 0, 3);
    tcase_add_loop_test(core, test_zero_capacity_stage_is_side_effect_free, 0, 3);
    tcase_add_loop_test(core, test_setdrv_double_colon_and_literal_a0_matching, 0, 3);
    tcase_add_loop_test(core, test_open_and_directory_compatibility_edges, 0, 3);
    tcase_add_loop_test(core, test_copy_compatibility_edges, 0, 3);
    tcase_add_loop_test(core, test_validate_illegal_geometry_and_zero_data_after_side_chain, 0, 3);
    tcase_add_loop_test(core, test_format_and_initialize_compatibility_edges, 0, 3);
    tcase_add_loop_test(core, test_zero_count_block_read_alternate_switch_and_remount_guards, 0, 3);
    tcase_add_loop_test(core, test_replace_close_clsdir_inspects_directory_before_reclaiming, 0, 3);
    suite_add_tcase(suite, core);
    return suite;
}
