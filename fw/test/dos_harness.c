// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "dos_harness.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <check.h>

#include "fatal.h"
#include "ieee/dos_internal.h"
#include "test_support.h"

/** Cached read-only corpus images indexed by `[model - DOS_MODEL_4040][corpus][drive]`. */
static uint8_t* corpus_cache[3][DOS_CORPUS_COUNT][DOS_CLUSTER_DRIVES];

/** True once all `DOS_CORPUS_COUNT` templates for `model - DOS_MODEL_4040` are built. */
static bool corpus_ready[3];

/** Map `dos_model_t` (`4040`, `8050`, `8250`) to its `diskimage_type_t` geometry. */
static diskimage_type_t model_to_image_type(const dos_model_t model) {
    switch (model) {
    case DOS_MODEL_4040:
        return diskimage_type_d64;
    case DOS_MODEL_8050:
        return diskimage_type_d80;
    case DOS_MODEL_8250:
        return diskimage_type_d82;
    default:
        vet(false, "unsupported harness DOS model %u", model);
    }
    return diskimage_type_none;
}

/** Read callback for `dos_sim_disk_t`, counting faults in 1:1 lockstep with `ORACLE_READ`. */
static bool sim_disk_read(void* const context, const uint32_t offset, void* const output, const size_t length) {
    dos_sim_disk_t* const disk = context;
    if (!disk->mounted || disk->bytes == NULL || offset > disk->size || length > disk->size - offset) {
        return false;
    }

    // Exempt the one-time host `ensure_media_id` header sample (`media_id_gen != slot.identity`)
    // so `fail_read_after` and `fail_read_count` align 1-for-1 with `ORACLE_READ`/`WVERFY`.
    bool is_host_id_probe = false;
    if (disk->owner_unit != NULL && disk->owner_bank != NULL) {
        const uint32_t slot_gen = disk->owner_bank->units[disk->unit_index].slots[disk->drive_index].identity;
        is_host_id_probe = disk->owner_unit->media_id_gen[disk->drive_index] != slot_gen;
    }
    if (!is_host_id_probe && disk->fail_read_count > 0u) {
        if (disk->fail_read_after > 0u) {
            --disk->fail_read_after;
        } else {
            --disk->fail_read_count;
            return false;
        }
    }

    memcpy(output, disk->bytes + offset, length);
    return true;
}

/** Write callback for `dos_sim_disk_t`, injecting `DOS_MEDIA_IO_ERROR` (`25,WRITE ERROR`) when armed. */
static bool sim_disk_write(void* const context, const uint32_t offset, const void* const input, const size_t length) {
    dos_sim_disk_t* const disk = context;
    if (!disk->mounted || disk->bytes == NULL || offset > disk->size || length > disk->size - offset) {
        return false;
    }
    if (disk->fail_write_count > 0u) {
        if (disk->fail_write_after > 0u) {
            --disk->fail_write_after;
        } else {
            --disk->fail_write_count;
            return false;
        }
    }
    memcpy(disk->bytes + offset, input, length);
    if (disk->owner_cluster != NULL && disk->owner_unit != NULL) {
        const dos_bulk_kind_t bkind = disk->owner_unit->bulk.kind;
        if (bkind == DOS_BULK_FORMAT) {
            // Clear stale tail provenance once full `FORMAT` finishes zeroing the final sector of the disk.
            if (offset + length == disk->size) {
                disk->tail_prov = (rom_oracle_tail_prov_t){0};
            }
        } else if (bkind == DOS_BULK_DUPLICATE) {
            // `DUPLICATE` copies raw sectors from `drive_index ^ 1`, replacing destination provenance with source's.
            disk->tail_prov = disk->owner_cluster->c_disks[disk->unit_index][disk->drive_index ^ 1u].tail_prov;
        } else {
            const dos_model_t model = disk->owner_cluster->models[disk->unit_index];
            const diskimage_type_t type = model == DOS_MODEL_4040   ? diskimage_type_d64
                                          : model == DOS_MODEL_8050 ? diskimage_type_d80
                                                                    : diskimage_type_d82;
            uint32_t dir_off = 0u, dir_end = 0u, t38_off = 0u;
            const unsigned int d_trk = model == DOS_MODEL_4040 ? 18u : 39u;
            (void)diskimage_sector_offset(type, d_trk, 0u, &dir_off);
            (void)diskimage_sector_offset(type, d_trk + 1u, 0u, &dir_end);
            if (model != DOS_MODEL_4040) {
                (void)diskimage_sector_offset(type, 38u, 0u, &t38_off);
            }
            const uint32_t sec38 = offset >= t38_off ? (offset - t38_off) / DISKIMAGE_SECTOR_SIZE : 0u;
            const bool is_bam_38 = model != DOS_MODEL_4040 && offset >= t38_off && offset < dir_off &&
                                   (sec38 % 3u) == 0u && sec38 <= (model == DOS_MODEL_8050 ? 3u : 9u);
            if (!(offset >= dir_off && offset < dir_end) && !is_bam_38) {
                const rom_oracle_t* const oracle = &disk->owner_cluster->oracles[disk->unit_index];
                if (oracle->page_is_6504_upload != 0u) {
                    rom_oracle_record_tail_prov(oracle, &disk->tail_prov);
                }
            }
        }
    }
    return true;
}

/** Snapshot of armed read-fault counters across a unit's 2 drive slots for transactional staging. */
typedef struct {
    unsigned int after[DOS_CLUSTER_DRIVES];
    unsigned int count[DOS_CLUSTER_DRIVES];
} read_fault_snap_t;

/** Capture `fail_read_after` and `fail_read_count` on `c_disks[u][0..1]` prior to `dos_stage` / `dos_output_stage`. */
static void save_read_faults(const dos_cluster_t* const cluster, const uint8_t u, read_fault_snap_t* const snap) {
    for (uint8_t d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        snap->after[d] = cluster->c_disks[u][d].fail_read_after;
        snap->count[d] = cluster->c_disks[u][d].fail_read_count;
    }
}

/** Restore `fail_read_after` and `fail_read_count` on `c_disks[u][0..1]` so discarded previews do not consume faults. */
static void restore_read_faults(dos_cluster_t* const cluster, const uint8_t u, const read_fault_snap_t* const snap) {
    for (uint8_t d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        cluster->c_disks[u][d].fail_read_after = snap->after[d];
        cluster->c_disks[u][d].fail_read_count = snap->count[d];
    }
}

/** Flush callback for `dos_sim_disk_t`, failing when `flush_fail` is armed for `dos_finalize` tests. */
static bool sim_disk_flush(void* const context) {
    const dos_sim_disk_t* const disk = context;
    return !disk->flush_fail;
}

/** Register `atexit` cleanup freeing cached seed corpus allocations so LeakSanitizer stays clean. */
static void free_corpus_cache(void) {
    for (unsigned int m = 0u; m < 3u; ++m) {
        for (unsigned int c = 0u; c < DOS_CORPUS_COUNT; ++c) {
            for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
                free(corpus_cache[m][c][d]);
                corpus_cache[m][c][d] = NULL;
            }
        }
        corpus_ready[m] = false;
    }
}

/** Find a directory entry by exact padded name on `image` and return a mutable pointer to its 30-byte slot. */
static uint8_t* find_dir_entry(uint8_t* const image, const diskimage_type_t type, const uint8_t dir_trk,
                               const char* const name) {
    const size_t nlen = strlen(name);
    uint8_t trk = dir_trk;
    uint8_t sec = 1u;
    for (unsigned int hop = 0u; hop < 32u && trk != 0u; ++hop) {
        uint32_t off = 0u;
        ck_assert(diskimage_sector_offset(type, trk, sec, &off));
        uint8_t* const sector = image + off;
        for (unsigned int ent = 0u; ent < 8u; ++ent) {
            uint8_t* const de = sector + ent * 32u + 2u;
            if ((de[0] & 0x07u) == 0u) {
                continue;
            }
            bool match = true;
            for (size_t i = 0u; i < 16u; ++i) {
                const uint8_t want = i < nlen ? (uint8_t)name[i] : DISKIMAGE_FILENAME_PADDING;
                if (de[3u + i] != want) {
                    match = false;
                    break;
                }
            }
            if (match) {
                return de;
            }
        }
        trk = sector[0];
        sec = sector[1];
    }
    ck_abort_msg("missing directory entry '%s' in seed corpus", name);
    return NULL;
}

/** Write an ordinary file onto `oracle` during one-time seed corpus construction. */
static void oracle_write_seq_file(rom_oracle_t* const oracle, const uint8_t* const open_spec, const size_t spec_len,
                                  const size_t payload_len, const uint8_t seed_byte) {
    ck_assert_int_eq(rom_oracle_command(oracle, 2u, true, open_spec, spec_len), ROM_ORACLE_IDLE);
    rom_oracle_listen(oracle, 0x62u);
    for (size_t i = 0u; i < payload_len; ++i) {
        const uint8_t b = (uint8_t)(seed_byte + i * 29u);
        ck_assert(rom_oracle_listen_put(oracle, b, i + 1u == payload_len));
    }
    ck_assert_int_eq(rom_oracle_unlisten(oracle), ROM_ORACLE_IDLE);
    ck_assert_int_eq(rom_oracle_close(oracle, 2u), ROM_ORACLE_IDLE);
}

/** Write one positioned record into an open REL channel `sa` on `oracle` during corpus setup. */
static void oracle_write_rel_record(rom_oracle_t* const oracle, const uint8_t sa, const uint16_t rec_num,
                                    const uint8_t rs, const bool embed_nul) {
    const uint8_t pos_cmd[5] = {'P', sa, (uint8_t)(rec_num & 0xffu), (uint8_t)(rec_num >> 8u), 1u};
    ck_assert_int_eq(rom_oracle_command(oracle, 15u, false, pos_cmd, sizeof(pos_cmd)), ROM_ORACLE_IDLE);
    rom_oracle_listen(oracle, (uint8_t)(0x60u | sa));
    const uint8_t len = rs > 12u ? 12u : rs;
    for (uint8_t i = 0u; i < len; ++i) {
        uint8_t b = (uint8_t)(0x41u + ((rec_num + i) % 26u));
        if (embed_nul && i == len / 2u) {
            b = 0x00u;
        }
        ck_assert(rom_oracle_listen_put(oracle, b, i + 1u == len));
    }
    ck_assert_int_eq(rom_oracle_unlisten(oracle), ROM_ORACLE_IDLE);
}

/** Populate a full directory and mark its directory and data sectors allocated. */
static void build_long_directory(const dos_model_t model, const diskimage_type_t type, uint8_t* const image,
                                 const uint32_t size) {
    enum {
        DIRECTORY_SECTORS = 17,
        ENTRIES_PER_SECTOR = 8,
        DATA_SECTORS_PER_TRACK = 20,
        LONG_FILE_SECTORS = 41,
        LONG_FILE_TRACK = 8,
    };
    dos_sim_disk_t disk = {.bytes = image, .capacity = size, .size = size, .mounted = true};
    dos_media_io_t pair[DOS_MEDIA_SLOTS_PER_UNIT] = {0};
    ck_assert(diskimage_open(&pair[0].image, sim_disk_read, &disk, size));
    pair[0].image.write = sim_disk_write;
    pair[0].flush = sim_disk_flush;
    dos_media_bank_t bank = {0};
    ck_assert_int_eq(dos_media_set_unit(&bank, 0u, pair), DOS_MEDIA_OK);
    dos_unit_t unit;
    dos_init(&unit, model, 0u);
    dos_ctx_t ctx = {.unit = &unit, .media = &bank, .unit_index = 0u, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) != 0) {
        ck_abort_msg("unexpected CMDERR while building long directory");
    }
    dos_initdr(&ctx);

    // Keep the 4040's last directory sector available for NXDRBK.
    const uint8_t dir_track = unit.dirtrk;
    for (unsigned int sector = 1u; sector <= DIRECTORY_SECTORS; ++sector) {
        uint32_t offset;
        ck_assert(diskimage_sector_offset(type, dir_track, sector, &offset));
        uint8_t* const page = image + offset;
        memset(page, 0, DISKIMAGE_SECTOR_SIZE);
        page[0] = sector < DIRECTORY_SECTORS ? dir_track : 0u;
        page[1] = sector < DIRECTORY_SECTORS ? (uint8_t)(sector + 1u) : 0xffu;
        for (unsigned int slot = 0u; slot < ENTRIES_PER_SECTOR; ++slot) {
            const unsigned int file = (sector - 1u) * ENTRIES_PER_SECTOR + slot;
            uint8_t* const entry = page + 2u + slot * 32u;
            entry[0] = 0x81u;
            entry[1] = (uint8_t)(1u + file / DATA_SECTORS_PER_TRACK);
            entry[2] = (uint8_t)(file % DATA_SECTORS_PER_TRACK);
            memset(entry + 3u, DISKIMAGE_FILENAME_PADDING, 16u);
            char name[5];
            ck_assert_int_eq(snprintf(name, sizeof(name), "D%03u", file), 4);
            memcpy(entry + 3u, name, 4u);
            entry[28] = file == DIRECTORY_SECTORS * ENTRIES_PER_SECTOR - 1u ? LONG_FILE_SECTORS : 1u;
            uint32_t data_offset;
            ck_assert(diskimage_sector_offset(type, entry[1], entry[2], &data_offset));
            const bool long_file = file == DIRECTORY_SECTORS * ENTRIES_PER_SECTOR - 1u;
            image[data_offset] = long_file ? LONG_FILE_TRACK : 0u;
            image[data_offset + 1u] = long_file ? 0u : 0xffu;
            unit.track = entry[1];
            unit.sector = entry[2];
            dos_usedts(&ctx);
        }
        unit.track = dir_track;
        unit.sector = (uint8_t)sector;
        dos_usedts(&ctx);
    }

    // D135 spans multiple resumed deletion slices, including during host finalize.
    for (unsigned int index = 0u; index < LONG_FILE_SECTORS - 1u; ++index) {
        const uint8_t track = (uint8_t)(LONG_FILE_TRACK + index / DATA_SECTORS_PER_TRACK);
        const uint8_t sector = (uint8_t)(index % DATA_SECTORS_PER_TRACK);
        uint32_t offset;
        ck_assert(diskimage_sector_offset(type, track, sector, &offset));
        const bool has_next = index + 1u < LONG_FILE_SECTORS - 1u;
        image[offset] = has_next ? (uint8_t)(LONG_FILE_TRACK + (index + 1u) / DATA_SECTORS_PER_TRACK) : 0u;
        image[offset + 1u] = has_next ? (uint8_t)((index + 1u) % DATA_SECTORS_PER_TRACK) : 0xffu;
        unit.track = track;
        unit.sector = sector;
        dos_usedts(&ctx);
    }
    dos_mo10(&ctx, 0u);
}

/** Build and cache all `dos_corpus_kind_t` image pairs for `model` once per process. */
static void ensure_corpus_built(const dos_model_t model) {
    static bool atexit_registered = false;
    if (!atexit_registered) {
        atexit(free_corpus_cache);
        atexit_registered = true;
    }

    const unsigned int m = (unsigned int)(model - DOS_MODEL_4040);
    ck_assert_uint_lt(m, 3u);
    if (corpus_ready[m]) {
        return;
    }

    const diskimage_type_t type = model_to_image_type(model);
    const uint32_t disk_size = diskimage_size(type);
    for (unsigned int c = 0u; c < DOS_CORPUS_COUNT; ++c) {
        for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
            corpus_cache[m][c][d] = calloc(1u, disk_size);
            ck_assert_ptr_nonnull(corpus_cache[m][c][d]);
        }
    }

    // 1. Build `DOS_CORPUS_CLEAN` using the authentic ROM `NEW` formatter on both drives,
    // then reboot `builder` so `$1100..$13FF` carries zero 4040 `FMT102` residue.
    rom_oracle_t builder;
    rom_oracle_load(&builder, model, 0u);
    rom_oracle_mount(&builder, 0u, corpus_cache[m][DOS_CORPUS_CLEAN][0], disk_size, false);
    rom_oracle_mount(&builder, 1u, corpus_cache[m][DOS_CORPUS_CLEAN][1], disk_size, false);
    ck_assert_int_eq(rom_oracle_boot(&builder), ROM_ORACLE_IDLE);
    ck_assert_int_eq(rom_oracle_command(&builder, 15u, false, (const uint8_t*)"N0:BASEZERO,ID", 14u), ROM_ORACLE_IDLE);
    ck_assert_int_eq(rom_oracle_command(&builder, 15u, false, (const uint8_t*)"N1:BASEONE,XY", 13u), ROM_ORACLE_IDLE);

    // 2. Build `DOS_CORPUS_NEAR_FULL` from `CLEAN` leaving ~18 free sectors across outer,
    // directory-adjacent, and upper zones (exercising multi-BAM-sector `SETMAP` and `72,DISK FULL`).
    for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        memcpy(corpus_cache[m][DOS_CORPUS_NEAR_FULL][d], corpus_cache[m][DOS_CORPUS_CLEAN][d], disk_size);
    }
    {
        dos_sim_disk_t nf_disks[2] = {
            {.bytes = corpus_cache[m][DOS_CORPUS_NEAR_FULL][0], .capacity = disk_size, .size = disk_size, .mounted = true},
            {.bytes = corpus_cache[m][DOS_CORPUS_NEAR_FULL][1], .capacity = disk_size, .size = disk_size, .mounted = true},
        };
        dos_media_bank_t nf_bank = {0};
        dos_media_io_t nf_pair[2] = {0};
        for (unsigned int d = 0u; d < 2u; ++d) {
            ck_assert(diskimage_open(&nf_pair[d].image, sim_disk_read, &nf_disks[d], disk_size));
            nf_pair[d].image.write = sim_disk_write;
            nf_pair[d].flush = sim_disk_flush;
        }
        ck_assert_int_eq(dos_media_set_unit(&nf_bank, 0u, nf_pair), DOS_MEDIA_OK);
        dos_unit_t nf_unit;
        dos_init(&nf_unit, model, 0u);
        dos_ctx_t nf_ctx = {.unit = &nf_unit, .media = &nf_bank, .unit_index = 0u, .trap_armed = true};
        if (setjmp(nf_ctx.cmderr_env) != 0) {
            ck_abort_msg("unexpected CMDERR while building DOS_CORPUS_NEAR_FULL");
        }
        for (uint8_t d = 0u; d < 2u; ++d) {
            nf_unit.drvnum = d;
            dos_initdr(&nf_ctx);
            for (uint8_t trk = 1u; trk < nf_unit.maxtrk; ++trk) {
                if (trk == nf_unit.dirtrk) {
                    continue;
                }
                const bool keep_free = (trk == 1u || trk == (uint8_t)(nf_unit.dirtrk + 1u) ||
                                        trk + 1u == nf_unit.maxtrk);
                const uint8_t max_s = dos_maxsec(&nf_unit, trk);
                const uint8_t used_end = keep_free ? (uint8_t)(max_s - 6u) : max_s;
                for (uint8_t sec = 0u; sec < used_end; ++sec) {
                    nf_unit.track = trk;
                    nf_unit.sector = sec;
                    dos_usedts(&nf_ctx);
                }
            }
            dos_mo10(&nf_ctx, d);
        }
    }

    // 3. Build `DOS_CORPUS_RICH_DIR` spanning 5 directory sectors (> `DOS_SLICE_SECTORS = 4`)
    // with deleted holes, 16-char names, `$A0` raw names, multi-slice `MULTI`, locked `<`, splat `*`, and `$00`-track `ZERO`.
    for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        memcpy(corpus_cache[m][DOS_CORPUS_RICH_DIR][d], corpus_cache[m][DOS_CORPUS_CLEAN][d], disk_size);
    }
    rom_oracle_mount(&builder, 0u, corpus_cache[m][DOS_CORPUS_RICH_DIR][0], disk_size, false);
    rom_oracle_mount(&builder, 1u, corpus_cache[m][DOS_CORPUS_RICH_DIR][1], disk_size, false);
    ck_assert_int_eq(rom_oracle_boot(&builder), ROM_ORACLE_IDLE);

    static const char type_chars[3] = {'S', 'P', 'U'};
    for (unsigned int i = 0u; i < 32u; ++i) {
        char spec[32];
        const int n = snprintf(spec, sizeof(spec), "0:F%02u,%c,W", i, type_chars[i % 3u]);
        oracle_write_seq_file(&builder, (const uint8_t*)spec, (size_t)n, 8u + (i % 5u) * 9u, (uint8_t)(0x20u + i));
    }
    oracle_write_seq_file(&builder, (const uint8_t*)"0:MULTI,S,W", 11u, 1400u, 0x33u);
    oracle_write_seq_file(&builder, (const uint8_t*)"0:SIXTEENCHARNAME1,P,W", 22u, 64u, 0x55u);
    oracle_write_seq_file(&builder, (const uint8_t*)"0:LOCKED,P,W", 12u, 32u, 0x66u);
    oracle_write_seq_file(&builder, (const uint8_t*)"0:SPLAT,S,W", 11u, 32u, 0x77u);
    oracle_write_seq_file(&builder, (const uint8_t*)"0:ZERO,S,W", 10u, 16u, 0x88u);
    static const uint8_t raw_a0_spec[] = {'0', ':', 'A', 0xa0u, 'B', ',', 'S', ',', 'W'};
    oracle_write_seq_file(&builder, raw_a0_spec, sizeof(raw_a0_spec), 20u, 0x99u);
    oracle_write_seq_file(&builder, (const uint8_t*)"1:PEER1,S,W", 11u, 40u, 0xaau);
    oracle_write_seq_file(&builder, (const uint8_t*)"1:PEER2,P,W", 11u, 300u, 0xbbu);

    // Scratch two entries across directory sectors 1 and 4 to leave real deleted slots.
    ck_assert_int_eq(rom_oracle_command(&builder, 15u, false, (const uint8_t*)"S0:F02,0:F28", 12u), ROM_ORACLE_IDLE);

    // Patch `LOCKED` (`| $40`), `SPLAT` (`& $7F`), and `ZERO` (`first_track = 0`) on Drive 0.
    const uint8_t dir_trk = model == DOS_MODEL_4040 ? 18u : 39u;
    uint8_t* const locked_de = find_dir_entry(corpus_cache[m][DOS_CORPUS_RICH_DIR][0], type, dir_trk, "LOCKED");
    locked_de[0] |= 0x40u;
    uint8_t* const splat_de = find_dir_entry(corpus_cache[m][DOS_CORPUS_RICH_DIR][0], type, dir_trk, "SPLAT");
    splat_de[0] &= 0x7fu;
    uint8_t* const zero_de = find_dir_entry(corpus_cache[m][DOS_CORPUS_RICH_DIR][0], type, dir_trk, "ZERO");
    zero_de[1] = 0u;

    // 4. Build `DOS_CORPUS_REL_COMPLEX` with `REL1` (`RS=1`), `REL17` (`RS=17` sparse + interior NUL),
    // and `REL254` (`RS=254` multi-side-sector, plus group 1 super-side growth on 8250).
    for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        memcpy(corpus_cache[m][DOS_CORPUS_REL_COMPLEX][d], corpus_cache[m][DOS_CORPUS_CLEAN][d], disk_size);
    }
    rom_oracle_mount(&builder, 0u, corpus_cache[m][DOS_CORPUS_REL_COMPLEX][0], disk_size, false);
    rom_oracle_mount(&builder, 1u, corpus_cache[m][DOS_CORPUS_REL_COMPLEX][1], disk_size, false);
    ck_assert_int_eq(rom_oracle_boot(&builder), ROM_ORACLE_IDLE);

    static const uint8_t rel1_open[] = {'0', ':', 'R', 'E', 'L', '1', ',', 'L', ',', 1u};
    ck_assert_int_eq(rom_oracle_command(&builder, 2u, true, rel1_open, sizeof(rel1_open)), ROM_ORACLE_IDLE);
    oracle_write_rel_record(&builder, 2u, 1u, 1u, false);
    oracle_write_rel_record(&builder, 2u, 5u, 1u, false);
    oracle_write_rel_record(&builder, 2u, 12u, 1u, false);
    ck_assert_int_eq(rom_oracle_close(&builder, 2u), ROM_ORACLE_IDLE);

    static const uint8_t rel17_open[] = {'0', ':', 'R', 'E', 'L', '1', '7', ',', 'L', ',', 17u};
    ck_assert_int_eq(rom_oracle_command(&builder, 2u, true, rel17_open, sizeof(rel17_open)), ROM_ORACLE_IDLE);
    oracle_write_rel_record(&builder, 2u, 1u, 17u, false);
    oracle_write_rel_record(&builder, 2u, 2u, 17u, true);
    oracle_write_rel_record(&builder, 2u, 20u, 17u, false);
    ck_assert_int_eq(rom_oracle_close(&builder, 2u), ROM_ORACLE_IDLE);

    static const uint8_t rel254_open[] = {'0', ':', 'R', 'E', 'L', '2', '5', '4', ',', 'L', ',', 254u};
    ck_assert_int_eq(rom_oracle_command(&builder, 2u, true, rel254_open, sizeof(rel254_open)), ROM_ORACLE_IDLE);
    oracle_write_rel_record(&builder, 2u, 1u, 254u, false);
    oracle_write_rel_record(&builder, 2u, 125u, 254u, true);
    if (model == DOS_MODEL_8250) {
        oracle_write_rel_record(&builder, 2u, 730u, 254u, false);
    }
    ck_assert_int_eq(rom_oracle_close(&builder, 2u), ROM_ORACLE_IDLE);

    oracle_write_seq_file(&builder, (const uint8_t*)"1:PEERSEQ,S,W", 13u, 80u, 0x42u);

    // Build identical long directories for both slots from the ROM-formatted image.
    for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        memcpy(corpus_cache[m][DOS_CORPUS_LONG_DIR][d], corpus_cache[m][DOS_CORPUS_CLEAN][d], disk_size);
        build_long_directory(model, type, corpus_cache[m][DOS_CORPUS_LONG_DIR][d], disk_size);
    }

    // A full directory ending on this boundary yields during COPY lookup.
    const unsigned int copy_sectors = 14u;
    for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        uint8_t* const image = corpus_cache[m][DOS_CORPUS_COPY_DIR][d];
        memcpy(image, corpus_cache[m][DOS_CORPUS_LONG_DIR][d], disk_size);
        uint32_t offset;
        ck_assert(diskimage_sector_offset(type, dir_trk, copy_sectors, &offset));
        image[offset] = 0u;
        image[offset + 1u] = 0xffu;
    }

    // Keep one file in a directory of previously scratched entries. The
    // model-specific lengths put VALIDATE's directory walk on a slice boundary.
    const unsigned int sparse_sectors = model == DOS_MODEL_4040 ? 5u : model == DOS_MODEL_8050 ? 3u : 9u;
    for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        uint8_t* const image = corpus_cache[m][DOS_CORPUS_SPARSE_DIR][d];
        memcpy(image, corpus_cache[m][DOS_CORPUS_LONG_DIR][d], disk_size);
        for (unsigned int sector = 1u; sector <= sparse_sectors; ++sector) {
            uint32_t offset;
            ck_assert(diskimage_sector_offset(type, dir_trk, sector, &offset));
            uint8_t* const page = image + offset;
            const unsigned int entries_start = sector == 1u ? 34u : 2u;
            memset(page + entries_start, 0, DISKIMAGE_SECTOR_SIZE - entries_start);
            if (sector == sparse_sectors) {
                page[0] = 0u;
                page[1] = 0xffu;
            }
        }
    }

    // Rebuild the BAMs with the ROM so both shortened directories have no
    // orphaned allocations from the removed files and directory sectors.
    const dos_corpus_kind_t rebuilt[] = {DOS_CORPUS_COPY_DIR, DOS_CORPUS_SPARSE_DIR};
    for (size_t i = 0u; i < count_of(rebuilt); ++i) {
        rom_oracle_mount(&builder, 0u, corpus_cache[m][rebuilt[i]][0], disk_size, false);
        rom_oracle_mount(&builder, 1u, corpus_cache[m][rebuilt[i]][1], disk_size, false);
        ck_assert_int_eq(rom_oracle_boot(&builder), ROM_ORACLE_IDLE);
        ck_assert_int_eq(rom_oracle_command(&builder, 15u, false, (const uint8_t*)"V0", 2u), ROM_ORACLE_IDLE);
        ck_assert_int_eq(rom_oracle_command(&builder, 15u, false, (const uint8_t*)"V1", 2u), ROM_ORACLE_IDLE);
    }

    corpus_ready[m] = true;
}

/** Build (if not yet cached) and return the read-only raw image template for `(model, corpus, drive)`. */
const uint8_t* dos_corpus_image(const dos_model_t model, const dos_corpus_kind_t corpus, const unsigned int drive,
                                uint32_t* const size_out) {
    ensure_corpus_built(model);
    const unsigned int m = (unsigned int)(model - DOS_MODEL_4040);
    ck_assert_uint_lt(corpus, DOS_CORPUS_COUNT);
    ck_assert_uint_lt(drive, DOS_CLUSTER_DRIVES);
    if (size_out != NULL) {
        *size_out = diskimage_size(model_to_image_type(model));
    }
    return corpus_cache[m][corpus][drive];
}

/** Initialize an empty `dos_cluster_t` before configuring units and mounting media. */
void dos_cluster_init(dos_cluster_t* const cluster) {
    memset(cluster, 0, sizeof(*cluster));
    cluster->active_talker = DOS_UNUSED;
    for (uint8_t u = 0u; u < DOS_CLUSTER_UNITS; ++u) {
        cluster->models[u] = DOS_MODEL_NONE;
        for (uint8_t d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
            cluster->c_disks[u][d].owner_unit = &cluster->units[u];
            cluster->c_disks[u][d].owner_bank = &cluster->bank;
            cluster->c_disks[u][d].owner_cluster = cluster;
            cluster->c_disks[u][d].unit_index = u;
            cluster->c_disks[u][d].drive_index = d;
        }
    }
}

/** Free all heap-allocated C and oracle disk buffers owned by `cluster`. */
void dos_cluster_cleanup(dos_cluster_t* const cluster) {
    for (unsigned int u = 0u; u < DOS_CLUSTER_UNITS; ++u) {
        for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
            free(cluster->c_disks[u][d].bytes);
            cluster->c_disks[u][d].bytes = NULL;
            cluster->c_disks[u][d].capacity = 0u;
            cluster->c_disks[u][d].size = 0u;
            cluster->c_disks[u][d].mounted = false;

            free(cluster->r_disks[u][d]);
            cluster->r_disks[u][d] = NULL;
            cluster->r_disk_cap[u][d] = 0u;
        }
    }
}

/** Ensure `c_disks[u][d]` and `r_disks[u][d]` have at least `disk_size` allocated bytes. */
static void ensure_slot_buffers(dos_cluster_t* const cluster, const unsigned int u, const unsigned int d,
                                const uint32_t disk_size) {
    dos_sim_disk_t* const cd = &cluster->c_disks[u][d];
    if (cd->capacity < disk_size) {
        free(cd->bytes);
        cd->bytes = malloc(disk_size);
        ck_assert_ptr_nonnull(cd->bytes);
        cd->capacity = disk_size;
    }
    if (cluster->r_disk_cap[u][d] < disk_size) {
        free(cluster->r_disks[u][d]);
        cluster->r_disks[u][d] = malloc(disk_size);
        ck_assert_ptr_nonnull(cluster->r_disks[u][d]);
        cluster->r_disk_cap[u][d] = disk_size;
    }
}

/** Assert disk-image sector parity across both drives of unit `u` (even when `units[u]` is stalled). */
static void assert_unit_disks_parity(const dos_cluster_t* const cluster, const unsigned int u,
                                     const char* const context_desc) {
    const dos_model_t model = cluster->models[u];
    const diskimage_type_t type = model_to_image_type(model);
    const unsigned int max_trk = model == DOS_MODEL_4040 ? 35u : model == DOS_MODEL_8050 ? 77u : 154u;
    const unsigned int dir_trk = model == DOS_MODEL_4040 ? 18u : 39u;

    for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        const dos_sim_disk_t* const cd = &cluster->c_disks[u][d];
        const bool r_mounted = cluster->oracles[u].disk[d].bytes != NULL;
        ck_assert_msg(cd->mounted == r_mounted, "unit=%u drv=%u mount mismatch (%s)", u, d, context_desc);
        if (!cd->mounted) {
            continue;
        }
        const bool check_fmt_tail = cd->tail_prov.active;
        for (unsigned int trk = 1u; trk <= max_trk; ++trk) {
            unsigned int secs = 0u;
            ck_assert(diskimage_track_sectors(type, trk, &secs));
            for (unsigned int sec = 0u; sec < secs; ++sec) {
                uint32_t off = 0u;
                ck_assert(diskimage_sector_offset(type, trk, sec, &off));
                const uint8_t* const cs = cd->bytes + off;
                const uint8_t* const rs = cluster->r_disks[u][d] + off;
                const bool is_bam_38 = model != DOS_MODEL_4040 && trk == 38u &&
                                       sec <= (model == DOS_MODEL_8050 ? 3u : 9u) && (sec % 3u) == 0u;
                const bool terminal_data_sec =
                    check_fmt_tail && trk != dir_trk && !is_bam_38 && cs[0] == 0u && rs[0] == 0u &&
                    cs[1] == rs[1] && cs[1] >= 2u;
                if (memcmp(cs, rs, DISKIMAGE_SECTOR_SIZE) != 0) {
                    for (size_t b = 0u; b < DISKIMAGE_SECTOR_SIZE; ++b) {
                        if (cs[b] != rs[b]) {
                            if (terminal_data_sec && b > cs[1] && cs[b] == 0u &&
                                rom_oracle_matches_tail_prov(&cluster->oracles[u], &cd->tail_prov, (uint8_t)b, rs[b])) {
                                continue;
                            }
                            const char* const c_err =
                                (const char*)&cluster->units[u].bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET];
                            const char* const r_err =
                                (const char*)&rom_oracle_buf_ptr(&cluster->oracles[u], DOS_CMD_BUF)[DOS_ERRBUF_OFFSET];
                            const int c_el = (int)strcspn(c_err, "\r");
                            const int r_el = (int)strcspn(r_err, "\r");
                            ck_abort_msg("disk mismatch unit=%u drv=%u (%u,%u)+0x%02zx c=$%02x r=$%02x "
                                         "c_err='%.*s' r_err='%.*s' (%s)",
                                         u, d, trk, sec, b, cs[b], rs[b], c_el < 28 ? c_el : 28, c_err,
                                         r_el < 28 ? r_el : 28, r_err, context_desc);
                        }
                    }
                }
            }
        }
    }
}

/** Assert full RAM, channel-table, buffer-page, status, stall, and 8-disk parity across all quiescent units. */
void dos_cluster_assert_parity(const dos_cluster_t* const cluster, const char* const context_desc) {
    for (unsigned int u = 0u; u < DOS_CLUSTER_UNITS; ++u) {
        if (cluster->models[u] == DOS_MODEL_NONE) {
            continue;
        }
        const dos_unit_t* const unit = &cluster->units[u];
        const rom_oracle_t* const oracle = &cluster->oracles[u];

        // Skip units with in-flight cooperative slices or active partial command collection.
        if (dos_work_pending(unit) || unit->collecting || unit->cmdwat) {
            continue;
        }

        // 1. Stall and disk-image parity hold even when the unit entered a modeled infinite loop.
        const bool r_stalled = oracle->last_result == ROM_ORACLE_BUDGET_EXHAUSTED;
        ck_assert_msg(dos_stalled(unit) == r_stalled, "stall mismatch unit=%u c=%d r=%d (%s)", u, dos_stalled(unit),
                      r_stalled, context_desc);
        assert_unit_disks_parity(cluster, u, context_desc);
        if (unit->stalled) {
            continue;
        }

        // 2. Allocator, IEEE address, and secondary-address table parity.
        const rom_oracle_addrs_t* const a = rom_oracle_addrs(oracle);
        const bool is_4040 = unit->model == DOS_MODEL_4040;
        ck_assert_msg(unit->lsnadr == rom_oracle_read(oracle, a->lsnadr) &&
                          unit->tlkadr == rom_oracle_read(oracle, a->tlkadr),
                      "IEEE addr mismatch unit=%u c=($%02x,$%02x) r=($%02x,$%02x) (%s)", u, unit->lsnadr, unit->tlkadr,
                      rom_oracle_read(oracle, a->lsnadr), rom_oracle_read(oracle, a->tlkadr), context_desc);

        const uint8_t r_linuse = rom_oracle_read(oracle, a->linuse);
        const uint16_t r_bufuse =
            (uint16_t)(rom_oracle_read(oracle, a->bufuse) | ((uint16_t)rom_oracle_read(oracle, a->bufuse + 1u) << 8u));
        const char* const c_err_str = (const char*)&unit->bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET];
        const char* const r_err_str = (const char*)&rom_oracle_buf_ptr(oracle, DOS_CMD_BUF)[DOS_ERRBUF_OFFSET];
        const int c_el = (int)strcspn(c_err_str, "\r");
        const int r_el = (int)strcspn(r_err_str, "\r");
        ck_assert_msg(unit->linuse == r_linuse,
                      "LINUSE mismatch unit=%u c=$%02x r=$%02x c_err='%.*s' r_err='%.*s' (%s)", u, unit->linuse,
                      r_linuse, c_el < 28 ? c_el : 28, c_err_str, r_el < 28 ? r_el : 28, r_err_str, context_desc);
        ck_assert_msg(unit->bufuse == r_bufuse,
                      "BUFUSE mismatch unit=%u c=$%04x r=$%04x c_err='%.*s' r_err='%.*s' (%s)", u, unit->bufuse,
                      r_bufuse, c_el < 28 ? c_el : 28, c_err_str, r_el < 28 ? r_el : 28, r_err_str, context_desc);

        for (uint8_t sa = 0u; sa <= DOS_MAXSA; ++sa) {
            const uint8_t r_lt = rom_oracle_read(oracle, (uint16_t)(a->lintab + sa));
            ck_assert_msg(unit->lintab[sa] == r_lt, "LINTAB[%u] mismatch unit=%u c=$%02x r=$%02x (%s)", sa, u,
                          unit->lintab[sa], r_lt, context_desc);
        }

        // 3. `CMDCHN` (`6`), `ERRCHN` (`7`), and non-destructive `dos_status_stage` / `dos_status_progress`.
        ck_assert_msg(unit->chnrdy[DOS_CMDCHN] == rom_oracle_read(oracle, (uint16_t)(a->chnrdy + DOS_CMDCHN)),
                      "CHNRDY[CMDCHN] mismatch unit=%u (%s)", u, context_desc);
        const uint8_t r_err_rdy = rom_oracle_read(oracle, (uint16_t)(a->chnrdy + DOS_ERRCHN));
        const uint8_t r_err_dat = rom_oracle_read(oracle, (uint16_t)(a->chndat + DOS_ERRCHN));
        const uint8_t r_err_lst = rom_oracle_read(oracle, (uint16_t)(a->lstchr + DOS_ERRCHN));
        const uint8_t r_cb_ptr = rom_oracle_read(oracle, (uint16_t)(a->buftab + 2u * DOS_CMD_BUF));
        const uint8_t r_eb_ptr = rom_oracle_read(oracle, (uint16_t)(a->buftab + 2u * DOS_ERR_PTR_SLOT));
        ck_assert_msg(unit->chnrdy[DOS_ERRCHN] == r_err_rdy && unit->chndat[DOS_ERRCHN] == r_err_dat &&
                          unit->lstchr[DOS_ERRCHN] == r_err_lst && unit->buftab[DOS_CMD_BUF] == r_cb_ptr &&
                          unit->buftab[DOS_ERR_PTR_SLOT] == r_eb_ptr,
                      "ERRCHN/CBPTR mismatch unit=%u c=(rdy=$%02x,dat=$%02x,lst=$%02x,cb=$%02x,eb=$%02x,'%.30s') "
                      "r=(rdy=$%02x,dat=$%02x,lst=$%02x,cb=$%02x,eb=$%02x,'%.30s') (%s)",
                      u, unit->chnrdy[DOS_ERRCHN], unit->chndat[DOS_ERRCHN], unit->lstchr[DOS_ERRCHN],
                      unit->buftab[DOS_CMD_BUF], unit->buftab[DOS_ERR_PTR_SLOT],
                      (const char*)&unit->bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET], r_err_rdy, r_err_dat, r_err_lst,
                      r_cb_ptr, r_eb_ptr, (const char*)&rom_oracle_buf_ptr(oracle, DOS_CMD_BUF)[DOS_ERRBUF_OFFSET],
                      context_desc);

        uint8_t staged_stat[DOS_STAGE_CAPACITY];
        bool stat_eoi = false;
        const unsigned int staged_slen = dos_status_stage(unit, staged_stat, sizeof(staged_stat), &stat_eoi);
        const dos_status_progress_t prog = dos_status_progress(unit);
        ck_assert_msg(stat_eoi && staged_slen >= 1u && prog.length >= staged_slen,
                      "status_stage/progress invalid unit=%u slen=%u eoi=%d len=%u (%s)", u, staged_slen, stat_eoi,
                      prog.length, context_desc);
        ck_assert_msg(staged_stat[0] == r_err_dat, "status_stage[0] mismatch unit=%u c=$%02x r=$%02x (%s)", u,
                      staged_stat[0], r_err_dat, context_desc);

        // 4. File channel (`0..5`) state parity (both closed `$FF` slots and open active channels).
        for (uint8_t lx = 0u; lx < DOS_FILE_CHANNELS; ++lx) {
            const uint8_t r_b0 = rom_oracle_read(oracle, (uint16_t)(a->buf0 + lx));
            const uint8_t r_b1 = rom_oracle_read(oracle, (uint16_t)(a->buf1 + lx));
            const uint8_t r_ss = rom_oracle_read(oracle, (uint16_t)(a->ss + lx));
            if ((unit->linuse & (1u << lx)) != 0u) {
                ck_assert_msg(unit->buf0[lx] == r_b0 && unit->buf1[lx] == r_b1 && unit->ss[lx] == r_ss,
                              "free chan[%u] BUF0/1/SS mismatch unit=%u c=($%02x,$%02x,$%02x) r=($%02x,$%02x,$%02x) (%s)",
                              lx, u, unit->buf0[lx], unit->buf1[lx], unit->ss[lx], r_b0, r_b1, r_ss, context_desc);
                continue;
            }
            const uint8_t r_ft = rom_oracle_read(oracle, (uint16_t)(a->filtyp + lx));
            const uint8_t r_rdy = rom_oracle_read(oracle, (uint16_t)(a->chnrdy + lx));
            const uint8_t r_dat = rom_oracle_read(oracle, (uint16_t)(a->chndat + lx));
            const uint8_t r_lst = rom_oracle_read(oracle, (uint16_t)(a->lstchr + lx));
            ck_assert_msg(unit->buf0[lx] == r_b0 && unit->buf1[lx] == r_b1 && unit->ss[lx] == r_ss &&
                              unit->filtyp[lx] == r_ft && unit->chnrdy[lx] == r_rdy && unit->chndat[lx] == r_dat &&
                              unit->lstchr[lx] == r_lst,
                          "chan[%u] mismatch unit=%u c=(b0=$%02x,b1=$%02x,ss=$%02x,ft=$%02x,rdy=$%02x,dat=$%02x,lst=$%02x) "
                          "r=(b0=$%02x,b1=$%02x,ss=$%02x,ft=$%02x,rdy=$%02x,dat=$%02x,lst=$%02x) (%s)",
                          lx, u, unit->buf0[lx], unit->buf1[lx], unit->ss[lx], unit->filtyp[lx], unit->chnrdy[lx],
                          unit->chndat[lx], unit->lstchr[lx], r_b0, r_b1, r_ss, r_ft, r_rdy, r_dat, r_lst,
                          context_desc);

            const uint8_t ftype_code = (unit->filtyp[lx] >> 1u) & 0x07u;
            if (ftype_code == DOS_RELTYP) {
                const uint8_t r_recl = rom_oracle_read(oracle, (uint16_t)(a->recl + lx));
                const uint8_t r_rech = rom_oracle_read(oracle, (uint16_t)(a->rech + lx));
                const uint8_t r_nr = rom_oracle_read(oracle, (uint16_t)(a->nr + lx));
                const uint8_t r_rs = rom_oracle_read(oracle, (uint16_t)(a->rs + lx));
                ck_assert_msg(unit->nbkl[lx] == r_recl && unit->nbkh[lx] == r_rech && unit->nr[lx] == r_nr &&
                                  unit->rs[lx] == r_rs,
                              "REL chan[%u] mismatch unit=%u c=(rec=$%02x%02x,nr=$%02x,rs=$%02x) "
                              "r=(rec=$%02x%02x,nr=$%02x,rs=$%02x) (%s)",
                              lx, u, unit->nbkh[lx], unit->nbkl[lx], unit->nr[lx], unit->rs[lx], r_rech, r_recl, r_nr,
                              r_rs, context_desc);
                if (unit->model == DOS_MODEL_8250) {
                    const uint8_t r_grp = rom_oracle_read(oracle, (uint16_t)(a->sssgrp + lx));
                    const uint8_t r_trk = rom_oracle_read(oracle, (uint16_t)(a->ssstrk + lx));
                    const uint8_t r_sec = rom_oracle_read(oracle, (uint16_t)(a->ssssec + lx));
                    ck_assert_msg(unit->sssgrp[lx] == r_grp && unit->ssstrk[lx] == r_trk && unit->ssssec[lx] == r_sec,
                                  "8250 SSS chan[%u] mismatch unit=%u c=(%u,%u,%u) r=(%u,%u,%u) (%s)", lx, u,
                                  unit->sssgrp[lx], unit->ssstrk[lx], unit->ssssec[lx], r_grp, r_trk, r_sec,
                                  context_desc);
                }
            } else if ((unit->chnrdy[lx] & 1u) != 0u && ftype_code < DOS_RELTYP) {
                const uint8_t r_nbkl = rom_oracle_read(oracle, (uint16_t)(a->recl + lx));
                const uint8_t r_nbkh = rom_oracle_read(oracle, (uint16_t)(a->rech + lx));
                ck_assert_msg(unit->nbkl[lx] == r_nbkl && unit->nbkh[lx] == r_nbkh,
                              "SEQ writer NBKL/H[%u] mismatch unit=%u c=$%02x%02x r=$%02x%02x (%s)", lx, u,
                              unit->nbkh[lx], unit->nbkl[lx], r_nbkh, r_nbkl, context_desc);
            }

            if ((unit->dir_published & (1u << lx)) != 0u && ftype_code != DOS_DIRTYP) {
                if (is_4040) {
                    const uint8_t c_de = (uint8_t)((unit->dsec[lx] & 0x1fu) | (unit->dind[lx] & 0xe0u));
                    const uint8_t r_de = rom_oracle_read(oracle, (uint16_t)(a->dirent + lx));
                    ck_assert_msg(c_de == r_de, "4040 DIRENT[%u] mismatch unit=%u c=$%02x r=$%02x (%s)", lx, u, c_de,
                                  r_de, context_desc);
                } else {
                    const uint8_t r_dsec = rom_oracle_read(oracle, (uint16_t)(a->dsec + lx));
                    const uint8_t r_dind = rom_oracle_read(oracle, (uint16_t)(a->dind + lx));
                    ck_assert_msg(unit->dsec[lx] == r_dsec && unit->dind[lx] == r_dind,
                                  "DOS 2.7 DSEC/DIND[%u] mismatch unit=%u c=(%u,$%02x) r=(%u,$%02x) (%s)", lx, u,
                                  unit->dsec[lx], unit->dind[lx], r_dsec, r_dind, context_desc);
                }
            }
        }

        // 5. Pool buffer pointers (`BUFTAB` when allocated) and ALL 12 256-byte SRAM pool pages (`bufs[0..11]`).
        for (uint8_t b = 0u; b < DOS_POOL_BUFFER_COUNT; ++b) {
            if ((unit->bufuse & (1u << b)) != 0u) {
                const uint8_t r_ptr = rom_oracle_read(oracle, (uint16_t)(a->buftab + 2u * b));
                ck_assert_msg(unit->buftab[b] == r_ptr, "BUFTAB[%u] mismatch unit=%u c=$%02x r=$%02x (%s)", b, u,
                              unit->buftab[b], r_ptr, context_desc);
            }

            const uint8_t* const r_page = rom_oracle_buf_ptr(oracle, b);
            if (memcmp(unit->bufs[b], r_page, DISKIMAGE_SECTOR_SIZE) != 0) {
                for (size_t off = 0u; off < DISKIMAGE_SECTOR_SIZE; ++off) {
                    if (unit->bufs[b][off] != r_page[off]) {
                        if (unit->bufs[b][off] == 0u &&
                            rom_oracle_is_fmt_residue_byte(oracle, b, (uint8_t)off, r_page[off])) {
                            continue;
                        }
                        ck_abort_msg("bufs[%u]+0x%02zx mismatch unit=%u bufuse=$%04x c=$%02x r=$%02x (%s)", b, off, u,
                                     unit->bufuse, unit->bufs[b][off], r_page[off], context_desc);
                    }
                }
            }
        }

        // 6. Drive metadata, cached BAM pages (`$4100/$4200` across 4040/8050/8250), and `$4300` (`CMDBUF`, `NAMBUF`, `ERRBUF`).
        ck_assert_msg(unit->drvnum == rom_oracle_read(oracle, a->drvnum),
                      "DRVNUM mismatch unit=%u c=%u r=%u c_err='%.*s' r_err='%.*s' (%s)", u, unit->drvnum,
                      rom_oracle_read(oracle, a->drvnum), c_el < 28 ? c_el : 28, c_err_str, r_el < 28 ? r_el : 28,
                      r_err_str, context_desc);
        ck_assert_msg(unit->lstdrv == rom_oracle_read(oracle, a->lstdrv),
                      "LSTDRV mismatch unit=%u c=%u r=%u c_err='%.*s' r_err='%.*s' (%s)", u, unit->lstdrv,
                      rom_oracle_read(oracle, a->lstdrv), c_el < 28 ? c_el : 28, c_err_str, r_el < 28 ? r_el : 28,
                      r_err_str, context_desc);
        for (unsigned int b = DOS_BAM0_BUF; b <= DOS_BAM1_BUF; ++b) {
            const uint8_t* const r_bam = rom_oracle_buf_ptr(oracle, b);
            if (memcmp(unit->bufs[b], r_bam, DISKIMAGE_SECTOR_SIZE) != 0) {
                for (size_t off = 0u; off < DISKIMAGE_SECTOR_SIZE; ++off) {
                    if (unit->bufs[b][off] != r_bam[off]) {
                        ck_abort_msg("BAM%u+0x%02zx mismatch unit=%u model=%u c=$%02x r=$%02x (%s)", b - DOS_BAM0_BUF,
                                     off, u, (unsigned int)cluster->models[u], unit->bufs[b][off], r_bam[off],
                                     context_desc);
                    }
                }
            }
        }
        for (uint8_t d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
            const uint8_t r_id0 = rom_oracle_read(oracle, (uint16_t)(a->dskid + 2u * d));
            const uint8_t r_id1 = rom_oracle_read(oracle, (uint16_t)(a->dskid + 2u * d + 1u));
            ck_assert_msg(unit->dskid[d][0] == r_id0 && unit->dskid[d][1] == r_id1,
                          "DSKID[%u] mismatch unit=%u model=%u c=%02x%02x r=%02x%02x (%s)", d, u,
                          (unsigned int)cluster->models[u], unit->dskid[d][0], unit->dskid[d][1], r_id0, r_id1,
                          context_desc);
        }
        if (is_4040) {
            const uint8_t* const r_p14 = rom_oracle_buf_ptr(oracle, DOS_CMD_BUF);
            ck_assert_msg(memcmp(unit->bufs[DOS_CMD_BUF], r_p14, 0x3cu) == 0,
                          "4040 $4300..$433B (CMDBUF/STRSIZ/TEMPSA) mismatch unit=%u (%s)", u, context_desc);
            const size_t err_span = (size_t)(r_err_lst - DOS_ERRBUF_OFFSET + 1u);
            ck_assert_msg(memcmp(&unit->bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET], &r_p14[DOS_ERRBUF_OFFSET], err_span) == 0,
                          "4040 ERRBUF mismatch unit=%u (%s)", u, context_desc);
        } else {
            for (uint8_t d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
                const uint8_t r_md = rom_oracle_read(oracle, (uint16_t)(a->mdirty + d));
                const uint8_t r_wp = rom_oracle_read(oracle, (uint16_t)(a->wpsw + d));
                const uint8_t r_nd = rom_oracle_read(oracle, (uint16_t)(a->nodrv + d));
                const uint16_t r_ndb = (uint16_t)(rom_oracle_read(oracle, (uint16_t)(a->ndbl + d)) |
                                                  ((uint16_t)rom_oracle_read(oracle, (uint16_t)(a->ndbh + d)) << 8u));
                ck_assert_msg(unit->mdirty[d] == r_md && unit->wpsw[d] == r_wp && unit->nodrv[d] == r_nd &&
                                  unit->ndb[d] == r_ndb,
                              "DOS 2.7 drv[%u] flags/NDB mismatch unit=%u c=(md=%u,wp=%u,nd=$%02x,ndb=%u) "
                              "r=(md=%u,wp=%u,nd=$%02x,ndb=%u) (%s)",
                              d, u, unit->mdirty[d], unit->wpsw[d], unit->nodrv[d], unit->ndb[d], r_md, r_wp, r_nd,
                              r_ndb, context_desc);
            }
            const uint8_t* const r_p14 = rom_oracle_buf_ptr(oracle, DOS_CMD_BUF);
            ck_assert_msg(memcmp(unit->bufs[DOS_CMD_BUF], r_p14, 0x3au + 1u) == 0 &&
                              dos_strsiz(unit) == r_p14[0x3cu] && dos_tempsa(unit) == r_p14[0x3du],
                          "DOS 2.7 $4300..$433D (CMDBUF/STRSIZ/TEMPSA) mismatch unit=%u (%s)", u, context_desc);
            ck_assert_msg(memcmp(&unit->bufs[DOS_CMD_BUF][DOS_NAMBUF_8250_OFFSET], &r_p14[DOS_NAMBUF_8250_OFFSET], 36u) ==
                              0,
                          "DOS 2.7 NAMBUF mismatch unit=%u (%s)", u, context_desc);
            const size_t err_span = (size_t)(r_err_lst - DOS_ERRBUF_OFFSET + 1u);
            ck_assert_msg(memcmp(&unit->bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET], &r_p14[DOS_ERRBUF_OFFSET], err_span) == 0,
                          "DOS 2.7 ERRBUF mismatch unit=%u c='%.*s' r='%.*s' (%s)", u, (int)err_span,
                          (const char*)&unit->bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET], (int)err_span,
                          (const char*)&r_p14[DOS_ERRBUF_OFFSET], context_desc);
        }
    }
}

/** Advance up to `max_slices` (`0` = drain all) round-robin `dos_work()` steps across `units[0..3]`. */
static void step_round_robin_work(dos_cluster_t* const cluster, const unsigned int max_slices) {
    unsigned int executed = 0u;
    unsigned int guard = 0u;
    for (;;) {
        if (max_slices != 0u && executed >= max_slices) {
            break;
        }
        bool any_pending = false;
        for (unsigned int i = 0u; i < DOS_CLUSTER_UNITS; ++i) {
            const uint8_t u = (uint8_t)((cluster->rr_cursor + i) % DOS_CLUSTER_UNITS);
            if (cluster->models[u] != DOS_MODEL_NONE && dos_work_pending(&cluster->units[u]) &&
                !dos_stalled(&cluster->units[u])) {
                cluster->rr_cursor = (uint8_t)((u + 1u) % DOS_CLUSTER_UNITS);
                dos_work(&cluster->units[u], &cluster->bank);
                ++executed;
                any_pending = true;
                break;
            }
        }
        if (!any_pending) {
            break;
        }
        ck_assert_uint_lt(++guard, 80000u);
    }
}

/** Reset C `units[u]` and boot `oracles[u]` cleanly while preserving mounted media slots. */
static void reset_unit_pair(dos_cluster_t* const cluster, const uint8_t u, const dos_model_t model) {
    cluster->models[u] = model;
    cluster->bank.units[u].model = model;
    dos_reset(&cluster->units[u], model);
    cluster->units[u].unit_index = u;
    cluster->units[u].lsnadr = (uint8_t)(0x28u | u);
    cluster->units[u].tlkadr = (uint8_t)(0x48u | u);

    // Re-load `oracles[u]` while retaining any currently mounted `r_disks[u][0..1]`.
    bool was_mounted[2] = {false, false};
    bool was_wp[2] = {false, false};
    size_t prev_size[2] = {0u, 0u};
    for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        if (cluster->c_disks[u][d].mounted && cluster->c_disks[u][d].size == diskimage_size(model_to_image_type(model))) {
            was_mounted[d] = true;
            was_wp[d] = cluster->c_disks[u][d].write_protected;
            prev_size[d] = cluster->c_disks[u][d].size;
        } else {
            cluster->c_disks[u][d].mounted = false;
            cluster->c_disks[u][d].tail_prov = (rom_oracle_tail_prov_t){0};
            cluster->bank.units[u].slots[d] = (dos_media_slot_t){0};
        }
    }
    rom_oracle_load(&cluster->oracles[u], model, u);
    for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        if (was_mounted[d]) {
            rom_oracle_mount(&cluster->oracles[u], d, cluster->r_disks[u][d], prev_size[d], was_wp[d]);
        }
        cluster->c_disks[u][d].fail_read_after = 0u;
        cluster->c_disks[u][d].fail_read_count = 0u;
        cluster->c_disks[u][d].fail_write_after = 0u;
        cluster->c_disks[u][d].fail_write_count = 0u;
        cluster->c_disks[u][d].flush_fail = false;
    }
    ck_assert_int_eq(rom_oracle_boot(&cluster->oracles[u]), ROM_ORACLE_IDLE);

    for (unsigned int d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
        (void)dos_sync_wpsw(&cluster->units[u], &cluster->bank, u, (uint8_t)d);
    }
    cluster->active_listeners &= (uint8_t)~(1u << u);
    if (cluster->active_talker == u) {
        cluster->active_talker = DOS_UNUSED;
    }
}

/**
 * Bind a single simulated drive slot `(u, d)` on `cluster->bank` and synchronize DOS 2.7 `WPSW`.
 *
 * Physical floppy swaps/WP-notch changes on a dual-drive 4040/8050/8250 affect only slot `d`
 * (unlike `dos_media_set_slot`, which invalidates both unit slots for host menu mounts where
 * `ieee_drive.c` invokes `dos_finalize` + `dos_reset`).
 */
static void bind_physical_slot_event(dos_cluster_t* const cluster, const uint8_t u, const uint8_t d,
                                     const uint32_t identity, const bool trigger_wpsw, const bool sleeve_pass) {
    dos_sim_disk_t* const cd = &cluster->c_disks[u][d];
    const dos_model_t model = cluster->models[u];
    cluster->bank.units[u].model = model;
    if (!cd->mounted) {
        cluster->bank.units[u].slots[d] = (dos_media_slot_t){0};
    } else {
        dos_media_io_t io = {0};
        ck_assert(diskimage_open(&io.image, sim_disk_read, cd, cd->size));
        io.image.write = cd->write_protected ? NULL : sim_disk_write;
        io.flush = cd->write_protected ? NULL : sim_disk_flush;
        cluster->bank.units[u].slots[d] = (dos_media_slot_t){.io = io, .identity = identity};
    }

    dos_unit_t* const unit = &cluster->units[u];
    const bool unit_idle_loop = !dos_work_pending(unit) && !dos_stalled(unit) && !unit->cmdwat;
    if (unit->wpsw_gen[d] == UINT64_MAX) {
        if (unit_idle_loop) {
            (void)dos_sync_wpsw(unit, &cluster->bank, u, d);
            if (model != DOS_MODEL_4040) {
                rom_oracle_notify_media_event(&cluster->oracles[u], d, false, true);
            }
        }
        return;
    }
    if (!trigger_wpsw) {
        return;
    }
    if (unit_idle_loop) {
        dos_sync_wpsw_unit(unit, &cluster->bank);
        if (model != DOS_MODEL_4040) {
            rom_oracle_notify_media_event(&cluster->oracles[u], d, sleeve_pass, true);
        }
    } else if (model != DOS_MODEL_4040) {
        rom_oracle_notify_media_event(&cluster->oracles[u], d, sleeve_pass, false);
    }
}

/** Execute one `dos_step_t` against `cluster` and assert quiescent parity on all non-busy units. */
void dos_cluster_step(dos_cluster_t* const cluster, const dos_step_t* const step, const char* const context_desc) {
    if (cluster->models[0] != DOS_MODEL_NONE || cluster->models[1] != DOS_MODEL_NONE ||
        cluster->models[2] != DOS_MODEL_NONE || cluster->models[3] != DOS_MODEL_NONE) {
        const char* const trace = getenv("ECONOPET_SOAK_TRACE");
        if (trace != NULL && trace[0] == '1') {
            fprintf(stderr, "  [STEP] op=%d u=%u mask=$%x drv=%u sa=%u len=%zu '%.*s' (%s)\n", (int)step->op,
                    step->unit, step->unit_mask, step->drive, step->sa, step->len,
                    (int)(step->len > 24u ? 24u : step->len), (const char*)step->bytes, context_desc);
        }
    }

    static int trace_enabled = -1;
    if (trace_enabled < 0) {
        const char* const tv = getenv("ECONOPET_SOAK_TRACE");
        trace_enabled = (tv != NULL && tv[0] != '\0' && tv[0] != '0') ? 1 : 0;
    }
    if (trace_enabled > 0 && context_desc != NULL) {
        const char* const filter = getenv("ECONOPET_SOAK_TRACE");
        if (strcmp(filter, "1") == 0 || strstr(context_desc, filter) != NULL) {
            fprintf(stderr, "[TRACE] op=%u u=%u mask=$%x drv=%u sa=%u len=%zu (%s)\n", (unsigned int)step->op,
                    step->unit, step->unit_mask, step->drive, step->sa, step->len, context_desc);
        }
    }

    switch (step->op) {
    case DOS_STEP_CONFIG_UNIT: {
        ck_assert_uint_lt(step->unit, DOS_CLUSTER_UNITS);
        reset_unit_pair(cluster, step->unit, step->model);
        break;
    }

    case DOS_STEP_MOUNT_CORPUS: {
        const uint8_t u = step->unit;
        const uint8_t d = step->drive & 1u;
        ck_assert_uint_lt(u, DOS_CLUSTER_UNITS);
        const dos_model_t model = cluster->models[u];
        ck_assert_int_ne(model, DOS_MODEL_NONE);

        uint32_t disk_size = 0u;
        const uint8_t* const tpl = dos_corpus_image(model, step->corpus, d, &disk_size);
        ensure_slot_buffers(cluster, u, d, disk_size);
        memcpy(cluster->c_disks[u][d].bytes, tpl, disk_size);
        memcpy(cluster->r_disks[u][d], tpl, disk_size);

        dos_sim_disk_t* const cd = &cluster->c_disks[u][d];
        cd->size = disk_size;
        cd->mounted = true;
        cd->write_protected = step->flag;
        cd->flush_fail = false;
        cd->fail_read_after = 0u;
        cd->fail_read_count = 0u;
        cd->fail_write_after = 0u;
        cd->fail_write_count = 0u;

        const uint32_t new_gen = ++cluster->bank.generation;
        if (cluster->units[u].dskid[d][0] != 0u || cluster->units[u].dskid[d][1] != 0u) {
            // Stamp a distinct 2-byte disk ID on mid-session media replacements so 4040 `AUTOIT`
            // (`HDRS != DSKID`) detects physical disk swaps identically to host `slot_ref` tracking.
            const diskimage_type_t type = model_to_image_type(model);
            const unsigned int dir_trk = model == DOS_MODEL_4040 ? 18u : 39u;
            const unsigned int id_off = model == DOS_MODEL_4040 ? 162u : 24u;
            uint32_t hdr_off = 0u;
            ck_assert(diskimage_sector_offset(type, dir_trk, 0u, &hdr_off));
            uint8_t id0 = (uint8_t)('A' + (new_gen % 26u));
            uint8_t id1 = (uint8_t)('0' + ((new_gen / 26u) % 10u));
            if (id0 == cluster->units[u].dskid[d][0] && id1 == cluster->units[u].dskid[d][1]) {
                id1 = (uint8_t)(id1 == '9' ? '0' : (id1 + 1u));
            }
            cluster->c_disks[u][d].bytes[hdr_off + id_off] = id0;
            cluster->c_disks[u][d].bytes[hdr_off + id_off + 1u] = id1;
            cluster->r_disks[u][d][hdr_off + id_off] = id0;
            cluster->r_disks[u][d][hdr_off + id_off + 1u] = id1;
        }

        cluster->c_disks[u][d].tail_prov = (rom_oracle_tail_prov_t){0};
        rom_oracle_mount(&cluster->oracles[u], d, cluster->r_disks[u][d], disk_size, step->flag);
        bind_physical_slot_event(cluster, u, d, new_gen, true, true);
        break;
    }

    case DOS_STEP_UNMOUNT: {
        const uint8_t u = step->unit;
        const uint8_t d = step->drive & 1u;
        ck_assert_uint_lt(u, DOS_CLUSTER_UNITS);
        const bool was_mounted = cluster->c_disks[u][d].mounted;
        cluster->c_disks[u][d].mounted = false;
        cluster->c_disks[u][d].size = 0u;
        cluster->c_disks[u][d].fail_read_after = 0u;
        cluster->c_disks[u][d].fail_read_count = 0u;
        cluster->c_disks[u][d].fail_write_after = 0u;
        cluster->c_disks[u][d].fail_write_count = 0u;
        cluster->c_disks[u][d].tail_prov = (rom_oracle_tail_prov_t){0};
        rom_oracle_mount(&cluster->oracles[u], d, NULL, 0u, false);
        bind_physical_slot_event(cluster, u, d, 0u, was_mounted, true);
        break;
    }

    case DOS_STEP_SET_WP: {
        const uint8_t u = step->unit;
        const uint8_t d = step->drive & 1u;
        ck_assert_uint_lt(u, DOS_CLUSTER_UNITS);
        if (cluster->c_disks[u][d].mounted) {
            const bool wp_changed = cluster->c_disks[u][d].write_protected != step->flag;
            cluster->c_disks[u][d].write_protected = step->flag;
            cluster->oracles[u].disk[d].write_protected = step->flag;
            bind_physical_slot_event(cluster, u, d, cluster->bank.units[u].slots[d].identity, wp_changed, false);
        }
        break;
    }

    case DOS_STEP_SWAP_DISK_ID: {
        const uint8_t u = step->unit;
        const uint8_t d = step->drive & 1u;
        ck_assert_uint_lt(u, DOS_CLUSTER_UNITS);
        dos_sim_disk_t* const cd = &cluster->c_disks[u][d];
        if (!cd->mounted) {
            break;
        }
        const dos_model_t model = cluster->models[u];
        const diskimage_type_t type = model_to_image_type(model);
        const unsigned int dir_trk = model == DOS_MODEL_4040 ? 18u : 39u;
        const unsigned int id_off = model == DOS_MODEL_4040 ? 162u : 24u;
        uint32_t off = 0u;
        ck_assert(diskimage_sector_offset(type, dir_trk, 0u, &off));
        cd->bytes[off + id_off] = step->disk_id[0];
        cd->bytes[off + id_off + 1u] = step->disk_id[1];
        cluster->r_disks[u][d][off + id_off] = step->disk_id[0];
        cluster->r_disks[u][d][off + id_off + 1u] = step->disk_id[1];
        cd->fail_read_after = 0u;
        cd->fail_read_count = 0u;
        cd->fail_write_after = 0u;
        cd->fail_write_count = 0u;

        const uint32_t new_gen = ++cluster->bank.generation;
        rom_oracle_mount(&cluster->oracles[u], d, cluster->r_disks[u][d], cd->size, cd->write_protected);
        bind_physical_slot_event(cluster, u, d, new_gen, true, true);
        break;
    }

    case DOS_STEP_ARM_FAULT: {
        const uint8_t u = step->unit;
        const uint8_t d = step->drive & 1u;
        ck_assert_uint_lt(u, DOS_CLUSTER_UNITS);
        cluster->c_disks[u][d].fail_read_after = step->fail_read_after;
        cluster->c_disks[u][d].fail_read_count = step->fail_read_count;
        cluster->c_disks[u][d].fail_write_after = step->fail_write_after;
        cluster->c_disks[u][d].fail_write_count = step->fail_write_count;
        cluster->oracles[u].disk[d].fail_read_after = step->fail_read_after;
        cluster->oracles[u].disk[d].fail_read_count = step->fail_read_count;
        cluster->oracles[u].disk[d].fail_write_after = step->fail_write_after;
        cluster->oracles[u].disk[d].fail_write_count = step->fail_write_count;
        break;
    }

    case DOS_STEP_LISTEN_BEGIN: {
        const uint8_t mask = step->unit_mask & 0x0fu;
        const uint8_t cmd = (uint8_t)((step->is_open ? 0xf0u : 0x60u) | (step->sa & 0x0fu));
        cluster->active_talker = DOS_UNUSED;
        cluster->active_listeners = 0u;
        for (uint8_t u = 0u; u < DOS_CLUSTER_UNITS; ++u) {
            if ((mask & (1u << u)) == 0u || cluster->models[u] == DOS_MODEL_NONE) {
                continue;
            }
            if (dos_work_pending(&cluster->units[u]) || dos_stalled(&cluster->units[u])) {
                continue;
            }
            dos_input_address(&cluster->units[u], &cluster->bank, cluster->models[u], cmd, true);
            rom_oracle_listen(&cluster->oracles[u], cmd);
            cluster->active_listeners |= (uint8_t)(1u << u);
        }
        break;
    }

    case DOS_STEP_LISTEN_BYTES: {
        ck_assert_uint_le(step->len, DOS_STEP_MAX_BYTES);
        for (size_t i = 0u; i < step->len; ++i) {
            const bool eoi = step->end_eoi && (i + 1u == step->len);
            const uint8_t b = step->bytes[i];
            for (uint8_t u = 0u; u < DOS_CLUSTER_UNITS; ++u) {
                if ((cluster->active_listeners & (1u << u)) == 0u) {
                    continue;
                }
                const bool ok_c = dos_listen_put(&cluster->units[u], &cluster->bank, b, eoi);
                const bool ok_r = rom_oracle_listen_put(&cluster->oracles[u], b, eoi);
                ck_assert_msg(ok_c == ok_r,
                              "LISTEN_PUT mismatch unit=%u idx=%zu byte=$%02x eoi=%d c=%d r=%d (%s)", u, i, b, eoi,
                              ok_c, ok_r, context_desc);
                if (!ok_c) {
                    cluster->active_listeners &= (uint8_t)~(1u << u);
                } else {
                    // Drain `DOS_SCAN_ADDREL` if `WRTREL` yielded mid-record (`NRFD` holdoff on hardware).
                    unsigned int guard = 0u;
                    while (dos_work_pending(&cluster->units[u]) && !dos_stalled(&cluster->units[u])) {
                        if (step->interleave_slices != 0u) {
                            step_round_robin_work(cluster, step->interleave_slices);
                        } else {
                            dos_work(&cluster->units[u], &cluster->bank);
                        }
                        ck_assert_uint_lt(++guard, 20000u);
                    }
                    if (dos_stalled(&cluster->units[u])) {
                        cluster->active_listeners &= (uint8_t)~(1u << u);
                    }
                }
            }
            if (step->interleave_slices != 0u) {
                step_round_robin_work(cluster, step->interleave_slices);
            }
            if (cluster->active_listeners == 0u) {
                break;
            }
        }
        break;
    }

    case DOS_STEP_UNLISTEN: {
        const uint8_t mask = cluster->active_listeners;
        cluster->active_listeners = 0u;
        for (uint8_t u = 0u; u < DOS_CLUSTER_UNITS; ++u) {
            if ((mask & (1u << u)) == 0u || cluster->models[u] == DOS_MODEL_NONE) {
                continue;
            }
            dos_input_dispatch(&cluster->units[u], &cluster->bank, u);
            (void)rom_oracle_unlisten(&cluster->oracles[u]);
            if (step->drain_immediately) {
                unsigned int guard = 0u;
                while (dos_work_pending(&cluster->units[u]) && !dos_stalled(&cluster->units[u])) {
                    dos_work(&cluster->units[u], &cluster->bank);
                    ck_assert_uint_lt(++guard, 40000u);
                }
            }
        }
        break;
    }

    case DOS_STEP_WORK_SLICES: {
        step_round_robin_work(cluster, step->max_bytes);
        break;
    }

    case DOS_STEP_TALK_BURST: {
        const uint8_t u = step->unit;
        const uint8_t sa = step->sa & 0x0fu;
        ck_assert_uint_lt(u, DOS_CLUSTER_UNITS);
        if (cluster->models[u] == DOS_MODEL_NONE || dos_work_pending(&cluster->units[u]) ||
            dos_stalled(&cluster->units[u])) {
            break;
        }

        cluster->active_listeners = 0u;
        cluster->active_talker = u;
        cluster->talk_sa = sa;
        dos_input_address(&cluster->units[u], &cluster->bank, cluster->models[u], (uint8_t)(0x60u | sa), false);
        rom_oracle_talk(&cluster->oracles[u], sa);

        const unsigned int cap = step->stage_cap > DOS_STAGE_CAPACITY ? DOS_STAGE_CAPACITY : step->stage_cap;
        if (cap == 0u) {
            uint8_t dummy_buf[1];
            bool zero_eoi = true;
            dos_source_t zero_src = {0};
            ck_assert_uint_eq(dos_output_stage(&cluster->units[u], &cluster->bank, sa, dummy_buf, 0u, &zero_eoi,
                                               &zero_src),
                              0u);
            ck_assert(!zero_eoi);
            break;
        }
        if (step->max_bytes == 0u) {
            // Abandoned hardware FIFO preload: stage `cap` bytes without consuming any (`dos_output_get(..., 0)`).
            uint8_t ab_window[DOS_STAGE_CAPACITY];
            bool ab_eoi = false;
            dos_source_t ab_src = {0};
            read_fault_snap_t ab_snap = {0};
            save_read_faults(cluster, u, &ab_snap);
            if (cluster->units[u].tlkact != 0u) {
                (void)dos_output_stage(&cluster->units[u], &cluster->bank, sa, ab_window, cap, &ab_eoi, &ab_src);
                dos_output_get(&cluster->units[u], &cluster->bank, cluster->models[u], ab_src, 0u);
            }
            restore_read_faults(cluster, u, &ab_snap);
            break;
        }

        unsigned int pulled = 0u;
        while (pulled < step->max_bytes) {
            uint8_t window[DOS_STAGE_CAPACITY];
            bool stage_eoi = false;
            dos_source_t source = {0};
            read_fault_snap_t pre_snap = {0};
            read_fault_snap_t post_stage_snap = {0};
            save_read_faults(cluster, u, &pre_snap);
            const unsigned int staged =
                cluster->units[u].tlkact != 0u
                    ? dos_output_stage(&cluster->units[u], &cluster->bank, sa, window, cap, &stage_eoi, &source)
                    : 0u;
            const uint32_t stage_epoch = cluster->units[u].epoch;
            save_read_faults(cluster, u, &post_stage_snap);
            restore_read_faults(cluster, u, &pre_snap);
            bool peer_clobbered_tx_cache = false;

            // Optionally interleave peer status/data staging or cooperative work between stage and get!
            if (step->thrash_peer_unit < DOS_CLUSTER_UNITS && step->thrash_peer_unit != u &&
                cluster->models[step->thrash_peer_unit] != DOS_MODEL_NONE) {
                const uint8_t peer = step->thrash_peer_unit;
                if (dos_work_pending(&cluster->units[peer]) && !dos_stalled(&cluster->units[peer])) {
                    dos_work(&cluster->units[peer], &cluster->bank);
                }
                if (!dos_work_pending(&cluster->units[peer]) && !dos_stalled(&cluster->units[peer])) {
                    uint8_t peer_win[DOS_STAGE_CAPACITY];
                    bool peer_eoi = false;
                    dos_source_t peer_src = {0};
                    (void)dos_output_stage(&cluster->units[peer], &cluster->bank, 15u, peer_win, 16u, &peer_eoi,
                                           &peer_src);
                    const uint8_t peer_ch = dos_find_channel(&cluster->units[peer], 2u);
                    if (peer_ch != DOS_UNUSED) {
                        read_fault_snap_t peer_snap = {0};
                        save_read_faults(cluster, peer, &peer_snap);
                        const unsigned int ps =
                            dos_stage(&cluster->units[peer], &cluster->bank, peer_ch, peer_win, 8u, &peer_eoi);
                        restore_read_faults(cluster, peer, &peer_snap);
                        if (ps > 0u) {
                            peer_clobbered_tx_cache = true;
                        }
                    }
                }
            }

            if (staged == 0u) {
                uint8_t rb = 0u;
                bool re = false;
                const bool ok_r = rom_oracle_talk_get(&cluster->oracles[u], &rb, &re);
                ck_assert_msg(!ok_r, "TALK empty mismatch unit=%u sa=%u pulled=%u (%s)", u, sa, pulled, context_desc);
                break;
            }

            unsigned int want = step->max_bytes - pulled;
            if (want > staged) {
                want = staged;
            }
            if (step->consume_limit != 0u && want > step->consume_limit) {
                want = step->consume_limit;
            }

            unsigned int consumed = 0u;
            bool hit_eoi = false;
            while (consumed < want) {
                uint8_t rb = 0u;
                bool re = false;
                const bool ok_r = rom_oracle_talk_get(&cluster->oracles[u], &rb, &re);
                ck_assert_msg(ok_r, "TALK oracle ended early unit=%u sa=%u pos=%u (%s)", u, sa, pulled + consumed,
                              context_desc);
                const bool ce = stage_eoi && (consumed + 1u == staged);
                ck_assert_msg(window[consumed] == rb && ce == re,
                              "TALK byte/EOI mismatch unit=%u sa=%u pos=%u c=($%02x,%d) r=($%02x,%d) (%s)", u, sa,
                              pulled + consumed, window[consumed], ce, rb, re, context_desc);
                ++consumed;
                if (ce && step->stop_on_eoi) {
                    hit_eoi = true;
                    break;
                }
            }
            const bool uses_tx_cache = !source.status && !peer_clobbered_tx_cache && consumed == staged &&
                                       staged >= 2u && (staged == cap || stage_eoi) &&
                                       cluster->units[u].epoch == stage_epoch;
            if (uses_tx_cache) {
                restore_read_faults(cluster, u, &post_stage_snap);
            }
            dos_output_get(&cluster->units[u], &cluster->bank, cluster->models[u], source, consumed);
            pulled += consumed;
            if (hit_eoi) {
                break;
            }
        }
        break;
    }

    case DOS_STEP_CLOSE: {
        const uint8_t mask = step->unit_mask != 0u ? (step->unit_mask & 0x0fu) : (uint8_t)(1u << step->unit);
        const uint8_t sa = step->sa & 0x0fu;
        for (uint8_t u = 0u; u < DOS_CLUSTER_UNITS; ++u) {
            if ((mask & (1u << u)) == 0u || cluster->models[u] == DOS_MODEL_NONE) {
                continue;
            }
            if (dos_work_pending(&cluster->units[u]) || dos_stalled(&cluster->units[u])) {
                continue;
            }
            cluster->active_listeners &= (uint8_t)~(1u << u);
            if (cluster->active_talker == u) {
                cluster->active_talker = DOS_UNUSED;
            }
            dos_input_address(&cluster->units[u], &cluster->bank, cluster->models[u], (uint8_t)(0xe0u | sa), true);
            (void)rom_oracle_close(&cluster->oracles[u], sa);
            if (step->drain_immediately) {
                unsigned int guard = 0u;
                while (dos_work_pending(&cluster->units[u]) && !dos_stalled(&cluster->units[u])) {
                    dos_work(&cluster->units[u], &cluster->bank);
                    ck_assert_uint_lt(++guard, 20000u);
                }
            }
        }
        break;
    }

    case DOS_STEP_HOST_FINALIZE: {
        const uint8_t u = step->unit;
        ck_assert_uint_lt(u, DOS_CLUSTER_UNITS);
        dos_unit_t* const unit = &cluster->units[u];
        if (cluster->models[u] == DOS_MODEL_NONE || dos_work_pending(unit)) {
            break;
        }

        uint8_t pre_lintab[19];
        memcpy(pre_lintab, unit->lintab, sizeof(pre_lintab));
        uint8_t pre_filtyp[DOS_CHANNEL_COUNT];
        memcpy(pre_filtyp, unit->filtyp, sizeof(pre_filtyp));
        uint8_t pre_buf0[DOS_CHANNEL_COUNT];
        memcpy(pre_buf0, unit->buf0, sizeof(pre_buf0));
        uint8_t pre_buf1[DOS_CHANNEL_COUNT];
        memcpy(pre_buf1, unit->buf1, sizeof(pre_buf1));
        uint8_t pre_lstjob[DOS_PAGE_COUNT];
        memcpy(pre_lstjob, unit->lstjob, sizeof(pre_lstjob));
        uint8_t pre_mdirty[DOS_CLUSTER_DRIVES];
        memcpy(pre_mdirty, unit->mdirty, sizeof(pre_mdirty));
        const uint8_t pre_published = unit->dir_published;
        const uint8_t pre_rel_bam = unit->rel_dir_bam_dirty;

        const bool ok = dos_finalize(unit, &cluster->bank);
        if (step->flag) {
            ck_assert_msg(!ok, "expected dos_finalize failure on unit=%u (%s)", u, context_desc);
            // Do not run full parity while `ERRBUF` holds the host rollback error; caller recovers next.
            return;
        }

        ck_assert_msg(ok, "expected dos_finalize success on unit=%u (%s)", u, context_desc);

        // Mirror `dos_finalize` + host reset (`ieee_drive.c:914`) onto `oracles[u]` so disk sectors match.
        if (cluster->oracles[u].last_result != ROM_ORACLE_BUDGET_EXHAUSTED) {
            uint8_t rem_rel_bam = pre_rel_bam;
            for (int sa = 14; sa >= 0; --sa) {
                const uint8_t entry = pre_lintab[sa];
                if (entry == DOS_UNUSED) {
                    continue;
                }
                const uint8_t lx = entry & 0x0fu;
                const uint8_t ft = (pre_filtyp[lx] >> 1u) & 0x07u;
                const bool is_rel = ft == DOS_RELTYP;
                const bool is_direct = ft == DOS_DIRTYP;
                const bool is_seq_writer = (entry & 0x80u) != 0u && ft < DOS_RELTYP;
                if ((is_rel || is_seq_writer) && (pre_published & (1u << lx)) != 0u) {
                    (void)rom_oracle_close(&cluster->oracles[u], (uint8_t)sa);
                    if (is_seq_writer) {
                        const uint8_t drv = pre_filtyp[lx] & 1u;
                        pre_mdirty[drv] = 0u;
                        rem_rel_bam &= (uint8_t)~(1u << drv);
                    }
                } else if (is_direct) {
                    const uint8_t b0 = pre_buf0[lx];
                    const uint8_t b1 = pre_buf1[lx];
                    const uint8_t act =
                        (b0 != DOS_UNUSED && (b0 & 0x80u) == 0u) ? (b0 & 0x0fu) : (b1 & 0x0fu);
                    const uint8_t drv = act < DOS_PAGE_COUNT ? (pre_lstjob[act] & 1u) : 0u;
                    if (pre_mdirty[drv] != 0u) {
                        (void)rom_oracle_close(&cluster->oracles[u], (uint8_t)sa);
                        pre_mdirty[drv] = 0u;
                        rem_rel_bam &= (uint8_t)~(1u << drv);
                    }
                }
            }
            for (uint8_t drv = 0u; drv < DOS_CLUSTER_DRIVES; ++drv) {
                if ((rem_rel_bam & (1u << drv)) != 0u) {
                    m6502_set_a(&cluster->oracles[u].cpu, drv);
                    (void)rom_oracle_call(&cluster->oracles[u], "MO10");
                }
            }
        }
        reset_unit_pair(cluster, u, cluster->models[u]);
        break;
    }

    case DOS_STEP_RESET_STALLED: {
        const uint8_t mask = step->unit_mask != 0u ? (step->unit_mask & 0x0fu) : (uint8_t)(1u << step->unit);
        for (uint8_t u = 0u; u < DOS_CLUSTER_UNITS; ++u) {
            if ((mask & (1u << u)) == 0u || cluster->models[u] == DOS_MODEL_NONE) {
                continue;
            }
            assert_unit_disks_parity(cluster, u, context_desc);
            reset_unit_pair(cluster, u, cluster->models[u]);
        }
        break;
    }
    }

    dos_cluster_assert_parity(cluster, context_desc);
}

/** Execute an array of `count` declarative steps against `cluster`, asserting parity after each step. */
void dos_cluster_run_steps(dos_cluster_t* const cluster, const dos_step_t* const steps, const size_t count,
                           const char* const suite_label) {
    for (size_t i = 0u; i < count; ++i) {
        char ctx[128];
        snprintf(ctx, sizeof(ctx), "%s[%zu] op=%d unit=%u", suite_label, i, (int)steps[i].op, steps[i].unit);
        dos_cluster_step(cluster, &steps[i], ctx);
    }
}

/** Convenience helper: send raw binary command bytes on channel 15 of `unit`, drain, and assert parity. */
void dos_cluster_cmd_bytes(dos_cluster_t* const cluster, const uint8_t unit, const uint8_t* const bytes,
                           const size_t len) {
    ck_assert_uint_le(len, DOS_STEP_MAX_BYTES);
    char ctx[96];
    snprintf(ctx, sizeof(ctx), "cmd unit=%u len=%zu '%.*s'", unit, len, (int)(len > 32u ? 32u : len),
             (const char*)bytes);

    dos_step_t begin = {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = (uint8_t)(1u << unit), .sa = 15u, .is_open = false};
    dos_cluster_step(cluster, &begin, ctx);

    dos_step_t payload = {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = len};
    if (len != 0u) {
        memcpy(payload.bytes, bytes, len);
    }
    dos_cluster_step(cluster, &payload, ctx);

    dos_step_t unlsn = {.op = DOS_STEP_UNLISTEN, .drain_immediately = true};
    dos_cluster_step(cluster, &unlsn, ctx);
}

/** Convenience helper: send a full ASCII/PETSCII command on channel 15 of `unit`, drain, and assert parity. */
void dos_cluster_cmd(dos_cluster_t* const cluster, const uint8_t unit, const char* const cmd_str) {
    dos_cluster_cmd_bytes(cluster, unit, (const uint8_t*)cmd_str, strlen(cmd_str));
}

/** Verify SSEND rejects a missing side-sector table or a nonterminal last side sector. */
void dos_cluster_bad_rel_side(dos_cluster_t* const cluster, const uint8_t unit, const bool bad_link) {
    const dos_model_t model = cluster->models[unit];
    const diskimage_type_t type = cluster->bank.units[unit].slots[0].io.image.type;
    uint8_t* const image = cluster->c_disks[unit][0].bytes;
    uint8_t* const oracle_image = cluster->r_disks[unit][0];
    const uint8_t* const entry = find_dir_entry(image, type, model == DOS_MODEL_4040 ? 18u : 39u, "REL1");
    uint32_t side_off = 0u;
    ck_assert(diskimage_sector_offset(type, entry[19], entry[20], &side_off));
    if (model == DOS_MODEL_8250) {
        const uint8_t* const super = &image[side_off];
        ck_assert(diskimage_sector_offset(type, super[3], super[4], &side_off));
    }

    uint8_t saved[DISKIMAGE_SECTOR_SIZE];
    memcpy(saved, &image[side_off], sizeof(saved));
    if (bad_link) {
        image[side_off] = 1u;
        oracle_image[side_off] = 1u;
    } else {
        for (unsigned int off = 4u; off < 16u; off += 2u) {
            image[side_off + off] = 0u;
            oracle_image[side_off + off] = 0u;
        }
    }
    dos_cluster_open(cluster, unit, 2u, "0:REL1,L");
    dos_cluster_expect_status_code(cluster, unit, 0u);
    dos_cluster_close(cluster, unit, 2u);
    dos_cluster_expect_status_code(cluster, unit, 67u);

    memcpy(&image[side_off], saved, sizeof(saved));
    memcpy(&oracle_image[side_off], saved, sizeof(saved));
    const dos_step_t reset = {.op = DOS_STEP_CONFIG_UNIT, .unit = unit, .model = model};
    dos_cluster_step(cluster, &reset, "reset_after_bad_rel_side");
}

/** Verify DUPLCT rejects an invalid BAM version before changing the destination. */
void dos_cluster_bad_version_duplicate(dos_cluster_t* const cluster, const uint8_t unit) {
    dos_sim_disk_t* const src = &cluster->c_disks[unit][0];
    dos_sim_disk_t* const dst = &cluster->c_disks[unit][1];
    ck_assert(src->mounted && dst->mounted);
    ck_assert_uint_eq(dst->fail_write_count, 0u);
    ck_assert_uint_eq(cluster->oracles[unit].disk[1].fail_write_count, 0u);
    dst->fail_write_after = 0u;
    dst->fail_write_count = 1u;
    cluster->oracles[unit].disk[1].fail_write_after = 0u;
    cluster->oracles[unit].disk[1].fail_write_count = 1u;

    const diskimage_type_t type = cluster->bank.units[unit].slots[0].io.image.type;
    // INITDR's free-block scan leaves the last BAM page resident on DOS 2.7.
    const unsigned int bam_track = type == diskimage_type_d64 ? 18u : 38u;
    const unsigned int bam_sector = type == diskimage_type_d64 ? 0u : type == diskimage_type_d80 ? 3u : 9u;
    uint32_t offset;
    ck_assert(diskimage_sector_offset(type, bam_track, bam_sector, &offset));
    const uint8_t saved_version = src->bytes[offset + 2u];
    ck_assert_uint_eq(cluster->r_disks[unit][0][offset + 2u], saved_version);
    src->bytes[offset + 2u] = (uint8_t)(saved_version ^ 0x80u);
    cluster->r_disks[unit][0][offset + 2u] = src->bytes[offset + 2u];

    dos_cluster_cmd(cluster, unit, "D1=0");
    dos_cluster_expect_status_code(cluster, unit, 73u);
    ck_assert_uint_eq(dst->fail_write_count, 1u);
    ck_assert_uint_eq(cluster->oracles[unit].disk[1].fail_write_count, 1u);
    dst->fail_write_count = 0u;
    cluster->oracles[unit].disk[1].fail_write_count = 0u;

    src->bytes[offset + 2u] = saved_version;
    cluster->r_disks[unit][0][offset + 2u] = saved_version;
    dos_cluster_cmd(cluster, unit, "I0");
    dos_cluster_expect_status_code(cluster, unit, 0u);
}

/** Convenience helper: execute `OPEN sa` with raw bytes `name[0..len)` on `unit`, drain, and assert parity. */
void dos_cluster_open_bytes(dos_cluster_t* const cluster, const uint8_t unit, const uint8_t sa,
                            const uint8_t* const name, const size_t len) {
    ck_assert_uint_le(len, DOS_STEP_MAX_BYTES);
    char ctx[96];
    snprintf(ctx, sizeof(ctx), "open unit=%u sa=%u len=%zu", unit, sa, len);

    dos_step_t begin = {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = (uint8_t)(1u << unit), .sa = sa, .is_open = true};
    dos_cluster_step(cluster, &begin, ctx);

    dos_step_t payload = {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = len};
    if (len != 0u) {
        memcpy(payload.bytes, name, len);
    }
    dos_cluster_step(cluster, &payload, ctx);

    dos_step_t unlsn = {.op = DOS_STEP_UNLISTEN, .drain_immediately = true};
    dos_cluster_step(cluster, &unlsn, ctx);
}

/** Convenience helper: execute `OPEN sa` with string `name` on `unit`, drain, and assert parity. */
void dos_cluster_open(dos_cluster_t* const cluster, const uint8_t unit, const uint8_t sa, const char* const name) {
    dos_cluster_open_bytes(cluster, unit, sa, (const uint8_t*)name, strlen(name));
}

/** Convenience helper: stream `data[0..len)` with final `end_eoi` to `SECOND sa` on `unit` and `UNLISTEN`. */
void dos_cluster_write(dos_cluster_t* const cluster, const uint8_t unit, const uint8_t sa, const uint8_t* const data,
                       const size_t len, const bool end_eoi) {
    char ctx[64];
    snprintf(ctx, sizeof(ctx), "write unit=%u sa=%u len=%zu", unit, sa, len);

    dos_step_t begin = {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = (uint8_t)(1u << unit), .sa = sa, .is_open = false};
    dos_cluster_step(cluster, &begin, ctx);

    size_t off = 0u;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > DOS_STEP_MAX_BYTES) {
            chunk = DOS_STEP_MAX_BYTES;
        }
        dos_step_t payload = {
            .op = DOS_STEP_LISTEN_BYTES,
            .end_eoi = end_eoi && (off + chunk == len),
            .len = chunk,
        };
        memcpy(payload.bytes, data + off, chunk);
        dos_cluster_step(cluster, &payload, ctx);
        off += chunk;
        if ((cluster->active_listeners & (1u << unit)) == 0u) {
            break;
        }
    }

    dos_step_t unlsn = {.op = DOS_STEP_UNLISTEN, .drain_immediately = true};
    dos_cluster_step(cluster, &unlsn, ctx);
}

/** Convenience helper: pull up to `max_bytes` on `TALK sa` of `unit` (`stage_cap = 1..64`), returning byte count. */
size_t dos_cluster_read(dos_cluster_t* const cluster, const uint8_t unit, const uint8_t sa, uint8_t* const out_opt,
                        const size_t max_bytes, const unsigned int stage_cap, const bool stop_on_eoi) {
    ck_assert_uint_lt(unit, DOS_CLUSTER_UNITS);
    dos_input_address(&cluster->units[unit], &cluster->bank, cluster->models[unit], (uint8_t)(0x60u | sa), false);
    rom_oracle_talk(&cluster->oracles[unit], sa);
    cluster->active_listeners = 0u;
    cluster->active_talker = unit;
    cluster->talk_sa = sa;

    const unsigned int cap = stage_cap == 0u || stage_cap > DOS_STAGE_CAPACITY ? DOS_STAGE_CAPACITY : stage_cap;
    size_t total = 0u;
    while (total < max_bytes) {
        uint8_t window[DOS_STAGE_CAPACITY];
        bool stage_eoi = false;
        dos_source_t source = {0};
        read_fault_snap_t pre_snap = {0};
        read_fault_snap_t post_stage_snap = {0};
        save_read_faults(cluster, unit, &pre_snap);
        const unsigned int staged =
            cluster->units[unit].tlkact != 0u
                ? dos_output_stage(&cluster->units[unit], &cluster->bank, sa, window, cap, &stage_eoi, &source)
                : 0u;
        const uint32_t stage_epoch = cluster->units[unit].epoch;
        save_read_faults(cluster, unit, &post_stage_snap);
        restore_read_faults(cluster, unit, &pre_snap);
        if (staged == 0u) {
            uint8_t rb = 0u;
            bool re = false;
            ck_assert(!rom_oracle_talk_get(&cluster->oracles[unit], &rb, &re));
            break;
        }

        unsigned int want = (unsigned int)((max_bytes - total) > staged ? staged : (max_bytes - total));
        unsigned int consumed = 0u;
        bool hit_eoi = false;
        while (consumed < want) {
            uint8_t rb = 0u;
            bool re = false;
            ck_assert(rom_oracle_talk_get(&cluster->oracles[unit], &rb, &re));
            const bool ce = stage_eoi && (consumed + 1u == staged);
            ck_assert_uint_eq(window[consumed], rb);
            ck_assert_int_eq(ce, re);
            if (out_opt != NULL) {
                out_opt[total + consumed] = window[consumed];
            }
            ++consumed;
            if (ce && stop_on_eoi) {
                hit_eoi = true;
                break;
            }
        }
        const bool uses_tx_cache = !source.status && consumed == staged && staged >= 2u &&
                                   (staged == cap || stage_eoi) && cluster->units[unit].epoch == stage_epoch;
        if (uses_tx_cache) {
            restore_read_faults(cluster, unit, &post_stage_snap);
        }
        dos_output_get(&cluster->units[unit], &cluster->bank, cluster->models[unit], source, consumed);
        total += consumed;
        if (hit_eoi) {
            break;
        }
    }

    dos_cluster_assert_parity(cluster, "dos_cluster_read");
    return total;
}

/** Convenience helper: close `sa` (`0..15`) on `unit`, drain any `@:` `DELFIL` slices, and assert parity. */
void dos_cluster_close(dos_cluster_t* const cluster, const uint8_t unit, const uint8_t sa) {
    char ctx[48];
    snprintf(ctx, sizeof(ctx), "close unit=%u sa=%u", unit, sa);
    const dos_step_t st = {
        .op = DOS_STEP_CLOSE,
        .unit = unit,
        .unit_mask = (uint8_t)(1u << unit),
        .sa = sa,
        .drain_immediately = true,
    };
    dos_cluster_step(cluster, &st, ctx);
}

/** Read `unit`'s current channel-15 status string via `TALK 15` and assert decimal status code with caller location. */
void dos_cluster_expect_status_code_at(dos_cluster_t* const cluster, const uint8_t unit,
                                       const unsigned int expected_code, const char* const file, const int line) {
    uint8_t buf[64] = {0};
    const size_t n = dos_cluster_read(cluster, unit, 15u, buf, sizeof(buf) - 1u, DOS_STAGE_CAPACITY, true);
    ck_assert_uint_ge(n, 3u);
    const unsigned int actual = (unsigned int)(buf[0] - '0') * 10u + (unsigned int)(buf[1] - '0');
    ck_assert_msg(actual == expected_code, "%s:%d: unit=%u expected status %02u, got '%.*s'", file, line, unit,
                  expected_code, (int)n, (const char*)buf);
}
