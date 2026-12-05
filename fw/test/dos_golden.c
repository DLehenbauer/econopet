// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "dos_golden.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <check.h>

#include "crc32.h"
#include "fatal.h"
#include "ieee/dos_internal.h"
#include "rom_oracle.h"
#include "test_support.h"

/** Cached read-only seed corpus images indexed by `[model - DOS_MODEL_4040][corpus][drive]`. */
static uint8_t* seed_cache[3][DOS_CORPUS_COUNT][DOS_CORPUS_DRIVES];

/** Per-`(model, corpus)` readiness flags for lazy C DOS construction. */
static bool seed_ready[3][DOS_CORPUS_COUNT];

/** Progressive 6-layer DOS corpus used to verify C DOS, 6502 ROM oracle, and VICE bit-for-bit alignment. */
typedef enum {
    DOS_LAYER_FORMAT = 0,
    DOS_LAYER_FILES,
    DOS_LAYER_REL,
    DOS_LAYER_MUTATE,
    DOS_LAYER_SCRATCH_SPLAT,
    DOS_LAYER_VALIDATE,
    DOS_LAYER_COUNT,
} dos_corpus_layer_t;

/** Abstract drive backend shared by the C DOS engine and the 6502 ROM oracle for corpus construction. */
typedef struct {
    void* ctx;
    void (*mount_and_boot)(void* ctx, dos_model_t model, uint8_t* image0, uint8_t* image1, uint32_t disk_size);
    void (*command)(void* ctx, uint8_t sa, bool is_open, const uint8_t* bytes, size_t len);
    void (*write_stream)(void* ctx, uint8_t sa, const uint8_t* bytes, size_t len);
    void (*close)(void* ctx, uint8_t sa);
} dos_corpus_backend_t;

/** Return the validated `diskimage_type_t` for `model`. */
static diskimage_type_t require_model_image_type(const dos_model_t model) {
    const diskimage_type_t type = dos_model_image_type(model);
    vet(type != diskimage_type_none, "unsupported corpus DOS model %u", model);
    return type;
}

/* -------------------------------------------------------------------------- */
/* Minimal in-memory disk callbacks for C DOS backend                         */
/* -------------------------------------------------------------------------- */

typedef struct {
    uint8_t* bytes;
    uint32_t size;
} corpus_mem_disk_t;

static bool corpus_disk_read(void* const context, const uint32_t offset, void* const output, const size_t length) {
    const corpus_mem_disk_t* const disk = context;
    if (disk->bytes == NULL || offset > disk->size || length > disk->size - offset) {
        return false;
    }
    memcpy(output, disk->bytes + offset, length);
    return true;
}

static bool corpus_disk_write(void* const context, const uint32_t offset, const void* const input,
                              const size_t length) {
    corpus_mem_disk_t* const disk = context;
    if (disk->bytes == NULL || offset > disk->size || length > disk->size - offset) {
        return false;
    }
    memcpy(disk->bytes + offset, input, length);
    return true;
}

static bool corpus_disk_flush(void* const context) {
    (void)context;
    return true;
}

/* -------------------------------------------------------------------------- */
/* C DOS engine backend                                                       */
/* -------------------------------------------------------------------------- */

typedef struct {
    dos_model_t model;
    dos_unit_t unit;
    dos_media_bank_t bank;
    corpus_mem_disk_t disks[DOS_CORPUS_DRIVES];
} c_dos_backend_ctx_t;

static void c_dos_drain_work(c_dos_backend_ctx_t* const c) {
    unsigned int guard = 0u;
    while (dos_work_pending(&c->unit)) {
        ck_assert_uint_lt(++guard, 200000u);
        dos_work(&c->unit, &c->bank);
    }
    ck_assert(!dos_stalled(&c->unit));
}

static void c_dos_mount_and_boot(void* const ctx, const dos_model_t model, uint8_t* const image0,
                                 uint8_t* const image1, const uint32_t disk_size) {
    c_dos_backend_ctx_t* const c = ctx;
    memset(c, 0, sizeof(*c));
    c->model = model;
    dos_media_io_t pair[DOS_MEDIA_SLOTS_PER_UNIT] = {0};
    uint8_t* const imgs[DOS_CORPUS_DRIVES] = {image0, image1};
    for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
        if (imgs[d] != NULL) {
            c->disks[d].bytes = imgs[d];
            c->disks[d].size = disk_size;
            ck_assert(diskimage_open(&pair[d].image, corpus_disk_read, &c->disks[d], disk_size));
            pair[d].image.write = corpus_disk_write;
            pair[d].flush = corpus_disk_flush;
        }
    }
    ck_assert_int_eq(dos_media_set_unit(&c->bank, 0u, pair), DOS_MEDIA_OK);
    dos_init(&c->unit, model, 0u);
}

static void c_dos_command(void* const ctx, const uint8_t sa, const bool is_open, const uint8_t* const bytes,
                          const size_t len) {
    c_dos_backend_ctx_t* const c = ctx;
    const uint8_t sec = (uint8_t)((is_open ? 0xf0u : 0x60u) | (sa & 0x0fu));
    dos_input_address(&c->unit, &c->bank, c->model, sec, true);
    for (size_t i = 0u; i < len; ++i) {
        ck_assert(dos_listen_put(&c->unit, &c->bank, bytes[i], i + 1u == len));
        c_dos_drain_work(c);
    }
    dos_input_dispatch(&c->unit, &c->bank, 0u);
    c_dos_drain_work(c);
}

static void c_dos_write_stream(void* const ctx, const uint8_t sa, const uint8_t* const bytes, const size_t len) {
    c_dos_backend_ctx_t* const c = ctx;
    dos_input_address(&c->unit, &c->bank, c->model, (uint8_t)(0x60u | (sa & 0x0fu)), true);
    for (size_t i = 0u; i < len; ++i) {
        ck_assert(dos_listen_put(&c->unit, &c->bank, bytes[i], i + 1u == len));
        c_dos_drain_work(c);
    }
    dos_input_dispatch(&c->unit, &c->bank, 0u);
    c_dos_drain_work(c);
}

static void c_dos_close(void* const ctx, const uint8_t sa) {
    c_dos_backend_ctx_t* const c = ctx;
    dos_input_address(&c->unit, &c->bank, c->model, (uint8_t)(0xe0u | (sa & 0x0fu)), true);
    c_dos_drain_work(c);
}

static void init_c_dos_backend(dos_corpus_backend_t* const backend, c_dos_backend_ctx_t* const ctx) {
    memset(ctx, 0, sizeof(*ctx));
    backend->ctx = ctx;
    backend->mount_and_boot = c_dos_mount_and_boot;
    backend->command = c_dos_command;
    backend->write_stream = c_dos_write_stream;
    backend->close = c_dos_close;
}

/* -------------------------------------------------------------------------- */
/* 6502 ROM oracle backend                                                    */
/* -------------------------------------------------------------------------- */

typedef struct {
    rom_oracle_t oracle;
    bool loaded;
    dos_model_t model;
} oracle_backend_ctx_t;

static void oracle_mount_and_boot(void* const ctx, const dos_model_t model, uint8_t* const image0,
                                  uint8_t* const image1, const uint32_t disk_size) {
    oracle_backend_ctx_t* const o = ctx;
    if (!o->loaded || o->model != model) {
        rom_oracle_load(&o->oracle, model, 0u);
        o->loaded = true;
        o->model = model;
    }
    rom_oracle_mount(&o->oracle, 0u, image0, image0 != NULL ? disk_size : 0u, false);
    rom_oracle_mount(&o->oracle, 1u, image1, image1 != NULL ? disk_size : 0u, false);
    ck_assert_int_eq(rom_oracle_boot(&o->oracle), ROM_ORACLE_IDLE);
}

static void oracle_command(void* const ctx, const uint8_t sa, const bool is_open, const uint8_t* const bytes,
                           const size_t len) {
    oracle_backend_ctx_t* const o = ctx;
    ck_assert_int_eq(rom_oracle_command(&o->oracle, sa, is_open, bytes, len), ROM_ORACLE_IDLE);
}

static void oracle_write_stream(void* const ctx, const uint8_t sa, const uint8_t* const bytes, const size_t len) {
    oracle_backend_ctx_t* const o = ctx;
    rom_oracle_listen(&o->oracle, (uint8_t)(0x60u | (sa & 0x0fu)));
    for (size_t i = 0u; i < len; ++i) {
        ck_assert(rom_oracle_listen_put(&o->oracle, bytes[i], i + 1u == len));
    }
    ck_assert_int_eq(rom_oracle_unlisten(&o->oracle), ROM_ORACLE_IDLE);
}

static void oracle_close(void* const ctx, const uint8_t sa) {
    oracle_backend_ctx_t* const o = ctx;
    ck_assert_int_eq(rom_oracle_close(&o->oracle, sa), ROM_ORACLE_IDLE);
}

static void init_oracle_backend(dos_corpus_backend_t* const backend, oracle_backend_ctx_t* const ctx) {
    memset(ctx, 0, sizeof(*ctx));
    backend->ctx = ctx;
    backend->mount_and_boot = oracle_mount_and_boot;
    backend->command = oracle_command;
    backend->write_stream = oracle_write_stream;
    backend->close = oracle_close;
}

/* -------------------------------------------------------------------------- */
/* Shared backend-agnostic corpus helpers                                     */
/* -------------------------------------------------------------------------- */

static void backend_cmd_str(const dos_corpus_backend_t* const b, const char* const s) {
    b->command(b->ctx, 15u, false, (const uint8_t*)s, strlen(s));
}

static void backend_write_seq_file(const dos_corpus_backend_t* const b, const uint8_t* const open_spec,
                                   const size_t spec_len, const size_t payload_len, const uint8_t seed_byte) {
    uint8_t buf[1500];
    ck_assert_uint_le(payload_len, sizeof(buf));
    for (size_t i = 0u; i < payload_len; ++i) {
        buf[i] = (uint8_t)(seed_byte + i * 29u);
    }
    b->command(b->ctx, 2u, true, open_spec, spec_len);
    b->write_stream(b->ctx, 2u, buf, payload_len);
    b->close(b->ctx, 2u);
}

static void backend_write_rel_record(const dos_corpus_backend_t* const b, const uint8_t sa, const uint16_t rec_num,
                                     const uint8_t rs, const bool embed_nul) {
    const uint8_t pos_cmd[5] = {'P', sa, (uint8_t)(rec_num & 0xffu), (uint8_t)(rec_num >> 8u), 1u};
    b->command(b->ctx, 15u, false, pos_cmd, sizeof(pos_cmd));
    const uint8_t len = rs > 12u ? 12u : rs;
    uint8_t rec[16];
    for (uint8_t i = 0u; i < len; ++i) {
        uint8_t v = (uint8_t)(0x41u + ((rec_num + i) % 26u));
        if (embed_nul && i == len / 2u) {
            v = 0x00u;
        }
        rec[i] = v;
    }
    b->write_stream(b->ctx, sa, rec, len);
}

/** Find a directory entry by exact padded name on `image` and return a mutable pointer to its 30-byte slot. */
uint8_t* dos_corpus_find_dir_entry(uint8_t* const image, const diskimage_type_t type, const uint8_t dir_trk,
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
    corpus_mem_disk_t disk = {.bytes = image, .size = size};
    dos_media_io_t pair[DOS_MEDIA_SLOTS_PER_UNIT] = {0};
    ck_assert(diskimage_open(&pair[0].image, corpus_disk_read, &disk, size));
    pair[0].image.write = corpus_disk_write;
    pair[0].flush = corpus_disk_flush;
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

/* -------------------------------------------------------------------------- */
/* Seed corpus builders (shared across C DOS and 6502 ROM oracle backends)    */
/* -------------------------------------------------------------------------- */

static void build_seed_clean(const dos_model_t model, const dos_corpus_backend_t* const b, uint8_t* const out[2],
                             const uint32_t disk_size) {
    memset(out[0], 0, disk_size);
    memset(out[1], 0, disk_size);
    b->mount_and_boot(b->ctx, model, out[0], out[1], disk_size);
    backend_cmd_str(b, "N0:BASEZERO,ID");
    backend_cmd_str(b, "N1:BASEONE,XY");
}

static void build_seed_near_full(const dos_model_t model, uint8_t* const clean[2], uint8_t* const out[2],
                                 const uint32_t disk_size) {
    for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
        memcpy(out[d], clean[d], disk_size);
    }
    corpus_mem_disk_t nf_disks[2] = {
        {.bytes = out[0], .size = disk_size},
        {.bytes = out[1], .size = disk_size},
    };
    dos_media_bank_t nf_bank = {0};
    dos_media_io_t nf_pair[2] = {0};
    for (unsigned int d = 0u; d < 2u; ++d) {
        ck_assert(diskimage_open(&nf_pair[d].image, corpus_disk_read, &nf_disks[d], disk_size));
        nf_pair[d].image.write = corpus_disk_write;
        nf_pair[d].flush = corpus_disk_flush;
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
            const bool keep_free =
                (trk == 1u || trk == (uint8_t)(nf_unit.dirtrk + 1u) || trk + 1u == nf_unit.maxtrk);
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

static void build_seed_rich_dir(const dos_model_t model, const dos_corpus_backend_t* const b, uint8_t* const clean[2],
                                uint8_t* const out[2], const uint32_t disk_size) {
    const diskimage_type_t type = require_model_image_type(model);
    for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
        memcpy(out[d], clean[d], disk_size);
    }
    b->mount_and_boot(b->ctx, model, out[0], out[1], disk_size);

    static const char type_chars[3] = {'S', 'P', 'U'};
    for (unsigned int i = 0u; i < 32u; ++i) {
        char spec[32];
        const int n = snprintf(spec, sizeof(spec), "0:F%02u,%c,W", i, type_chars[i % 3u]);
        backend_write_seq_file(b, (const uint8_t*)spec, (size_t)n, 8u + (i % 5u) * 9u, (uint8_t)(0x20u + i));
    }
    backend_write_seq_file(b, (const uint8_t*)"0:MULTI,S,W", 11u, 1400u, 0x33u);
    backend_write_seq_file(b, (const uint8_t*)"0:SIXTEENCHARNAME1,P,W", 22u, 64u, 0x55u);
    backend_write_seq_file(b, (const uint8_t*)"0:LOCKED,P,W", 12u, 32u, 0x66u);
    backend_write_seq_file(b, (const uint8_t*)"0:SPLAT,S,W", 11u, 32u, 0x77u);
    backend_write_seq_file(b, (const uint8_t*)"0:ZERO,S,W", 10u, 16u, 0x88u);
    static const uint8_t raw_a0_spec[] = {'0', ':', 'A', 0xa0u, 'B', ',', 'S', ',', 'W'};
    backend_write_seq_file(b, raw_a0_spec, sizeof(raw_a0_spec), 20u, 0x99u);
    backend_write_seq_file(b, (const uint8_t*)"1:PEER1,S,W", 11u, 40u, 0xaau);
    backend_write_seq_file(b, (const uint8_t*)"1:PEER2,P,W", 11u, 300u, 0xbbu);

    // Scratch two entries across directory sectors 1 and 4 to leave real deleted slots.
    backend_cmd_str(b, "S0:F02,0:F28");

    // Patch `LOCKED` (`| $40`), `SPLAT` (`& $7F`), and `ZERO` (`first_track = 0`) on Drive 0.
    const uint8_t dir_trk = model == DOS_MODEL_4040 ? 18u : 39u;
    uint8_t* const locked_de = dos_corpus_find_dir_entry(out[0], type, dir_trk, "LOCKED");
    locked_de[0] |= 0x40u;
    uint8_t* const splat_de = dos_corpus_find_dir_entry(out[0], type, dir_trk, "SPLAT");
    splat_de[0] &= 0x7fu;
    uint8_t* const zero_de = dos_corpus_find_dir_entry(out[0], type, dir_trk, "ZERO");
    zero_de[1] = 0u;
}

static void build_seed_rel_complex(const dos_model_t model, const dos_corpus_backend_t* const b,
                                   uint8_t* const clean[2], uint8_t* const out[2], const uint32_t disk_size) {
    for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
        memcpy(out[d], clean[d], disk_size);
    }
    b->mount_and_boot(b->ctx, model, out[0], out[1], disk_size);

    static const uint8_t rel1_open[] = {'0', ':', 'R', 'E', 'L', '1', ',', 'L', ',', 1u};
    b->command(b->ctx, 2u, true, rel1_open, sizeof(rel1_open));
    backend_write_rel_record(b, 2u, 1u, 1u, false);
    backend_write_rel_record(b, 2u, 5u, 1u, false);
    backend_write_rel_record(b, 2u, 12u, 1u, false);
    b->close(b->ctx, 2u);

    static const uint8_t rel17_open[] = {'0', ':', 'R', 'E', 'L', '1', '7', ',', 'L', ',', 17u};
    b->command(b->ctx, 2u, true, rel17_open, sizeof(rel17_open));
    backend_write_rel_record(b, 2u, 1u, 17u, false);
    backend_write_rel_record(b, 2u, 2u, 17u, true);
    backend_write_rel_record(b, 2u, 20u, 17u, false);
    b->close(b->ctx, 2u);

    static const uint8_t rel254_open[] = {'0', ':', 'R', 'E', 'L', '2', '5', '4', ',', 'L', ',', 254u};
    b->command(b->ctx, 2u, true, rel254_open, sizeof(rel254_open));
    backend_write_rel_record(b, 2u, 1u, 254u, false);
    backend_write_rel_record(b, 2u, 125u, 254u, true);
    if (model == DOS_MODEL_8250) {
        backend_write_rel_record(b, 2u, 730u, 254u, false);
    }
    b->close(b->ctx, 2u);

    backend_write_seq_file(b, (const uint8_t*)"1:PEERSEQ,S,W", 13u, 80u, 0x42u);
}

static void build_seed_long_dir(const dos_model_t model, uint8_t* const clean[2], uint8_t* const out[2],
                                const uint32_t disk_size) {
    const diskimage_type_t type = require_model_image_type(model);
    for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
        memcpy(out[d], clean[d], disk_size);
        build_long_directory(model, type, out[d], disk_size);
    }
}

static void build_seed_copy_dir(const dos_model_t model, const dos_corpus_backend_t* const b,
                                uint8_t* const long_dir[2], uint8_t* const out[2], const uint32_t disk_size) {
    const diskimage_type_t type = require_model_image_type(model);
    const uint8_t dir_trk = model == DOS_MODEL_4040 ? 18u : 39u;
    const unsigned int copy_sectors = 14u;
    for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
        memcpy(out[d], long_dir[d], disk_size);
        uint32_t offset;
        ck_assert(diskimage_sector_offset(type, dir_trk, copy_sectors, &offset));
        out[d][offset] = 0u;
        out[d][offset + 1u] = 0xffu;
    }
    b->mount_and_boot(b->ctx, model, out[0], out[1], disk_size);
    backend_cmd_str(b, "V0");
    backend_cmd_str(b, "V1");
}

static void build_seed_sparse_dir(const dos_model_t model, const dos_corpus_backend_t* const b,
                                  uint8_t* const long_dir[2], uint8_t* const out[2], const uint32_t disk_size) {
    const diskimage_type_t type = require_model_image_type(model);
    const uint8_t dir_trk = model == DOS_MODEL_4040 ? 18u : 39u;
    const unsigned int sparse_sectors = model == DOS_MODEL_4040 ? 5u : model == DOS_MODEL_8050 ? 3u : 9u;
    for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
        memcpy(out[d], long_dir[d], disk_size);
        for (unsigned int sector = 1u; sector <= sparse_sectors; ++sector) {
            uint32_t offset;
            ck_assert(diskimage_sector_offset(type, dir_trk, sector, &offset));
            uint8_t* const page = out[d] + offset;
            const unsigned int entries_start = sector == 1u ? 34u : 2u;
            memset(page + entries_start, 0, DISKIMAGE_SECTOR_SIZE - entries_start);
            if (sector == sparse_sectors) {
                page[0] = 0u;
                page[1] = 0xffu;
            }
        }
    }
    b->mount_and_boot(b->ctx, model, out[0], out[1], disk_size);
    backend_cmd_str(b, "V0");
    backend_cmd_str(b, "V1");
}

/** Build all `DOS_CORPUS_COUNT` seed corpus image pairs for `model` via `backend`. */
static void dos_corpus_build_seeds(const dos_model_t model, const dos_corpus_backend_t* const backend,
                                   uint8_t* out_images[DOS_CORPUS_COUNT][DOS_CORPUS_DRIVES]) {
    const uint32_t disk_size = diskimage_size(require_model_image_type(model));
    build_seed_clean(model, backend, out_images[DOS_CORPUS_CLEAN], disk_size);
    build_seed_near_full(model, out_images[DOS_CORPUS_CLEAN], out_images[DOS_CORPUS_NEAR_FULL], disk_size);
    build_seed_rich_dir(model, backend, out_images[DOS_CORPUS_CLEAN], out_images[DOS_CORPUS_RICH_DIR], disk_size);
    build_seed_rel_complex(model, backend, out_images[DOS_CORPUS_CLEAN], out_images[DOS_CORPUS_REL_COMPLEX],
                           disk_size);
    build_seed_long_dir(model, out_images[DOS_CORPUS_CLEAN], out_images[DOS_CORPUS_LONG_DIR], disk_size);
    build_seed_copy_dir(model, backend, out_images[DOS_CORPUS_LONG_DIR], out_images[DOS_CORPUS_COPY_DIR], disk_size);
    build_seed_sparse_dir(model, backend, out_images[DOS_CORPUS_LONG_DIR], out_images[DOS_CORPUS_SPARSE_DIR],
                          disk_size);
}

/* -------------------------------------------------------------------------- */
/* Progressive 6-layer VICE-aligned smoke corpus                              */
/* -------------------------------------------------------------------------- */

/** Build the progressive 6-layer smoke chain (`DOS_LAYER_FORMAT..VALIDATE`) using only standard DOS commands. */
static void dos_corpus_build_layers(const dos_model_t model, const dos_corpus_backend_t* const b,
                                    uint8_t* out_layers[DOS_LAYER_COUNT]) {
    const uint32_t disk_size = diskimage_size(require_model_image_type(model));
    const uint8_t dir_trk = model == DOS_MODEL_4040 ? 18u : 39u;

    // L0: Fresh format on drive 0.
    memset(out_layers[DOS_LAYER_FORMAT], 0, disk_size);
    b->mount_and_boot(b->ctx, model, out_layers[DOS_LAYER_FORMAT], NULL, disk_size);
    backend_cmd_str(b, "N0:CORPUS,42");

    // L1: Varied SEQ/PRG/USR files spanning >4 directory sectors, boundary lengths, 16-char and raw $A0 names.
    memcpy(out_layers[DOS_LAYER_FILES], out_layers[DOS_LAYER_FORMAT], disk_size);
    b->mount_and_boot(b->ctx, model, out_layers[DOS_LAYER_FILES], NULL, disk_size);
    backend_write_seq_file(b, (const uint8_t*)"0:ONE,S,W", 9u, 1u, 0x11u);
    backend_write_seq_file(b, (const uint8_t*)"0:EXACT254,P,W", 14u, 254u, 0x22u);
    backend_write_seq_file(b, (const uint8_t*)"0:WRAP255,U,W", 13u, 255u, 0x33u);
    backend_write_seq_file(b, (const uint8_t*)"0:MULTI,S,W", 11u, 1400u, 0x44u);
    backend_write_seq_file(b, (const uint8_t*)"0:SIXTEENCHARNAME1,P,W", 22u, 64u, 0x55u);
    static const uint8_t raw_a0_spec[] = {'0', ':', 'A', 0xa0u, 'B', ',', 'S', ',', 'W'};
    backend_write_seq_file(b, raw_a0_spec, sizeof(raw_a0_spec), 20u, 0x66u);
    static const char type_chars[3] = {'S', 'P', 'U'};
    for (unsigned int i = 0u; i < 30u; ++i) {
        char spec[32];
        const int n = snprintf(spec, sizeof(spec), "0:F%02u,%c,W", i, type_chars[i % 3u]);
        backend_write_seq_file(b, (const uint8_t*)spec, (size_t)n, 8u + (i % 5u) * 9u, (uint8_t)(0x70u + i));
    }

    // L2: REL files (RS=1, RS=17 with sparse positioning + interior NUL + overwrite, RS=254 multi-SS + 8250 group 1).
    memcpy(out_layers[DOS_LAYER_REL], out_layers[DOS_LAYER_FILES], disk_size);
    b->mount_and_boot(b->ctx, model, out_layers[DOS_LAYER_REL], NULL, disk_size);
    static const uint8_t rel1_open[] = {'0', ':', 'R', 'E', 'L', '1', ',', 'L', ',', 1u};
    b->command(b->ctx, 2u, true, rel1_open, sizeof(rel1_open));
    backend_write_rel_record(b, 2u, 1u, 1u, false);
    backend_write_rel_record(b, 2u, 5u, 1u, false);
    backend_write_rel_record(b, 2u, 12u, 1u, false);
    b->close(b->ctx, 2u);

    static const uint8_t rel17_open[] = {'0', ':', 'R', 'E', 'L', '1', '7', ',', 'L', ',', 17u};
    b->command(b->ctx, 2u, true, rel17_open, sizeof(rel17_open));
    backend_write_rel_record(b, 2u, 1u, 17u, false);
    backend_write_rel_record(b, 2u, 2u, 17u, true);
    backend_write_rel_record(b, 2u, 20u, 17u, false);
    backend_write_rel_record(b, 2u, 2u, 17u, false);
    b->close(b->ctx, 2u);

    static const uint8_t rel254_open[] = {'0', ':', 'R', 'E', 'L', '2', '5', '4', ',', 'L', ',', 254u};
    b->command(b->ctx, 2u, true, rel254_open, sizeof(rel254_open));
    backend_write_rel_record(b, 2u, 1u, 254u, false);
    backend_write_rel_record(b, 2u, 125u, 254u, true);
    if (model == DOS_MODEL_8250) {
        backend_write_rel_record(b, 2u, 730u, 254u, false);
    }
    b->close(b->ctx, 2u);

    // L3: Rename, concat copy, REL copy, save-with-replace, append, and direct B-R/B-P/B-W/B-A.
    memcpy(out_layers[DOS_LAYER_MUTATE], out_layers[DOS_LAYER_REL], disk_size);
    b->mount_and_boot(b->ctx, model, out_layers[DOS_LAYER_MUTATE], NULL, disk_size);
    backend_cmd_str(b, "R0:RENAMED=0:ONE");
    backend_cmd_str(b, "C0:JOINED=0:EXACT254,0:WRAP255");
    backend_cmd_str(b, "C0:RELCP=0:REL17");
    backend_write_seq_file(b, (const uint8_t*)"@0:MULTI,S,W", 12u, 400u, 0x91u);
    backend_write_seq_file(b, (const uint8_t*)"0:RENAMED,S,A", 13u, 16u, 0xa2u);
    // Lock directory entry 1 (`EXACT254`, at byte offset 34 in directory sector 1) via raw U1/B-P/U2
    // so sector byte 0 (the directory's next-track link) is preserved intact.
    b->command(b->ctx, 3u, true, (const uint8_t*)"#", 1u);
    char bcmd[32];
    (void)snprintf(bcmd, sizeof(bcmd), "U1:3,0,%u,1", dir_trk);
    backend_cmd_str(b, bcmd);
    backend_cmd_str(b, "B-P:3,34");
    const uint8_t locked_prg = 0xc2u;
    b->write_stream(b->ctx, 3u, &locked_prg, 1u);
    (void)snprintf(bcmd, sizeof(bcmd), "U2:3,0,%u,1", dir_trk);
    backend_cmd_str(b, bcmd);
    b->close(b->ctx, 3u);
    backend_cmd_str(b, "B-A:0,1,0");
    backend_cmd_str(b, "B-A:0,1,5");

    // L4: Scratch across directory sectors, scratch REL254, and leave an authentic unclosed *SPLAT via UJ.
    memcpy(out_layers[DOS_LAYER_SCRATCH_SPLAT], out_layers[DOS_LAYER_MUTATE], disk_size);
    b->mount_and_boot(b->ctx, model, out_layers[DOS_LAYER_SCRATCH_SPLAT], NULL, disk_size);
    backend_cmd_str(b, "S0:F02,0:F28");
    backend_cmd_str(b, "S0:REL254");
    b->command(b->ctx, 2u, true, (const uint8_t*)"0:SPLAT,S,W", 11u);
    const uint8_t splat_data[16] = "UNCLOSED SPLAT!";
    b->write_stream(b->ctx, 2u, splat_data, sizeof(splat_data));
    backend_cmd_str(b, "UJ");

    // L5: Validate (rebuilds BAM and reclaims the unclosed *SPLAT entry).
    memcpy(out_layers[DOS_LAYER_VALIDATE], out_layers[DOS_LAYER_SCRATCH_SPLAT], disk_size);
    b->mount_and_boot(b->ctx, model, out_layers[DOS_LAYER_VALIDATE], NULL, disk_size);
    backend_cmd_str(b, "V0");
}

/* -------------------------------------------------------------------------- */
/* Lazy per-(model, corpus) C DOS cache for downstream tests                  */
/* -------------------------------------------------------------------------- */

static void free_seed_cache(void) {
    for (unsigned int m = 0u; m < 3u; ++m) {
        for (unsigned int c = 0u; c < DOS_CORPUS_COUNT; ++c) {
            for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
                free(seed_cache[m][c][d]);
                seed_cache[m][c][d] = NULL;
            }
            seed_ready[m][c] = false;
        }
    }
}

/**
 * Verified IEEE 802.3 CRC-32 values for the 7 seed corpora (`CLEAN..COPY_DIR`, drives `0..1`)
 * across `4040`, `8050`, and `8250`, cross-checked byte-for-byte against the 6502 ROM oracle.
 * Checked inside `ensure_seed_built()` so standalone differential/soak runs detect any C DOS
 * seed-construction regression immediately without paying the 6502 ROM oracle setup cost.
 */
static const uint32_t SEED_CORPUS_CRC32[3][DOS_CORPUS_COUNT][DOS_CORPUS_DRIVES] = {
    /* DOS_MODEL_4040 (D64) */
    {
        {0x666bceb1u, 0xfdc911eau}, /* CLEAN */
        {0xff9229a6u, 0x6430f6fdu}, /* NEAR_FULL */
        {0xbae4c46du, 0x0f9876f8u}, /* RICH_DIR */
        {0x9cd104beu, 0x500e8eccu}, /* REL_COMPLEX */
        {0xc80c18c2u, 0x53aec799u}, /* LONG_DIR */
        {0x02d4f24fu, 0x99762d14u}, /* SPARSE_DIR */
        {0x5af314fau, 0xc151cba1u}, /* COPY_DIR */
    },
    /* DOS_MODEL_8050 (D80) */
    {
        {0x9b90742eu, 0xdaa44ed8u}, /* CLEAN */
        {0x22f0c1fdu, 0x63c4fb0bu}, /* NEAR_FULL */
        {0x4064d74au, 0x2ff56cfdu}, /* RICH_DIR */
        {0x5256c258u, 0x687b280bu}, /* REL_COMPLEX */
        {0x432f35fcu, 0x021b0f0au}, /* LONG_DIR */
        {0x92614475u, 0xd3557e83u}, /* SPARSE_DIR */
        {0x23faa258u, 0x62ce98aeu}, /* COPY_DIR */
    },
    /* DOS_MODEL_8250 (D82) */
    {
        {0xd576b831u, 0x03453206u}, /* CLEAN */
        {0xa92cc6a0u, 0x7f1f4c97u}, /* NEAR_FULL */
        {0x2b6daaf9u, 0x05822914u}, /* RICH_DIR */
        {0x42efd63du, 0x5a929430u}, /* REL_COMPLEX */
        {0x12738e66u, 0xc4400451u}, /* LONG_DIR */
        {0xa5e69b54u, 0x73d51163u}, /* SPARSE_DIR */
        {0x9296d800u, 0x44a55237u}, /* COPY_DIR */
    },
};

static void ensure_seed_built(const dos_model_t model, const dos_corpus_kind_t corpus) {
    static bool atexit_registered = false;
    if (!atexit_registered) {
        atexit(free_seed_cache);
        atexit_registered = true;
    }

    const unsigned int m = (unsigned int)(model - DOS_MODEL_4040);
    ck_assert_uint_lt(m, 3u);
    ck_assert_uint_lt(corpus, DOS_CORPUS_COUNT);
    if (seed_ready[m][corpus]) {
        return;
    }

    // Build prerequisite parent layer first so each corpus clones its parent cleanly.
    if (corpus != DOS_CORPUS_CLEAN) {
        ensure_seed_built(model, DOS_CORPUS_CLEAN);
    }
    if (corpus == DOS_CORPUS_COPY_DIR || corpus == DOS_CORPUS_SPARSE_DIR) {
        ensure_seed_built(model, DOS_CORPUS_LONG_DIR);
    }

    const uint32_t disk_size = diskimage_size(require_model_image_type(model));
    for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
        seed_cache[m][corpus][d] = calloc(1u, disk_size);
        ck_assert_ptr_nonnull(seed_cache[m][corpus][d]);
    }

    c_dos_backend_ctx_t c_ctx;
    dos_corpus_backend_t backend;
    init_c_dos_backend(&backend, &c_ctx);

    switch (corpus) {
    case DOS_CORPUS_CLEAN:
        build_seed_clean(model, &backend, seed_cache[m][corpus], disk_size);
        break;
    case DOS_CORPUS_NEAR_FULL:
        build_seed_near_full(model, seed_cache[m][DOS_CORPUS_CLEAN], seed_cache[m][corpus], disk_size);
        break;
    case DOS_CORPUS_RICH_DIR:
        build_seed_rich_dir(model, &backend, seed_cache[m][DOS_CORPUS_CLEAN], seed_cache[m][corpus], disk_size);
        break;
    case DOS_CORPUS_REL_COMPLEX:
        build_seed_rel_complex(model, &backend, seed_cache[m][DOS_CORPUS_CLEAN], seed_cache[m][corpus], disk_size);
        break;
    case DOS_CORPUS_LONG_DIR:
        build_seed_long_dir(model, seed_cache[m][DOS_CORPUS_CLEAN], seed_cache[m][corpus], disk_size);
        break;
    case DOS_CORPUS_COPY_DIR:
        build_seed_copy_dir(model, &backend, seed_cache[m][DOS_CORPUS_LONG_DIR], seed_cache[m][corpus], disk_size);
        break;
    case DOS_CORPUS_SPARSE_DIR:
        build_seed_sparse_dir(model, &backend, seed_cache[m][DOS_CORPUS_LONG_DIR], seed_cache[m][corpus], disk_size);
        break;
    default:
        vet(false, "unexpected corpus kind %u", corpus);
    }

    for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
        const uint32_t actual_crc = crc32_compute(seed_cache[m][corpus][d], disk_size);
        const uint32_t expected_crc = SEED_CORPUS_CRC32[m][corpus][d];
        ck_assert_msg(actual_crc == expected_crc,
                      "C DOS seed corpus CRC-32 mismatch model=%u corpus=%u drive=%u (got=%08x expected=%08x)", model,
                      corpus, d, actual_crc, expected_crc);
    }

    seed_ready[m][corpus] = true;
}

const uint8_t* dos_corpus_image(const dos_model_t model, const dos_corpus_kind_t corpus, const unsigned int drive,
                                uint32_t* const size_out) {
    ensure_seed_built(model, corpus);
    const unsigned int m = (unsigned int)(model - DOS_MODEL_4040);
    ck_assert_uint_lt(drive, DOS_CORPUS_DRIVES);
    if (size_out != NULL) {
        *size_out = diskimage_size(require_model_image_type(model));
    }
    return seed_cache[m][corpus][drive];
}

/* -------------------------------------------------------------------------- */
/* Golden disk-image smoke test: C DOS == 6502 ROM oracle == VICE 3.9 CRC-32s */
/* -------------------------------------------------------------------------- */

/**
 * Ground-truth IEEE 802.3 CRC-32 values for `DOS_LAYER_FORMAT..DOS_LAYER_VALIDATE`
 * generated offline by `tools/drive-roms/verify_vice_golden.py` under VICE 3.9
 * (`xpet -console -warp`, true-drive 4040 DOS 2.0r2, 8050/8250 DOS 2.7 MPI).
 */
static const uint32_t VICE_LAYER_CRC32[3][DOS_LAYER_COUNT] = {
    /* DOS_MODEL_4040 (D64, 174848 bytes) */
    {
        0x505a6becu, /* L0: FORMAT */
        0xa776e405u, /* L1: FILES */
        0x051fb033u, /* L2: REL */
        0xf9ba135du, /* L3: MUTATE */
        0x2e329967u, /* L4: SCRATCH_SPLAT */
        0x89fe2e08u, /* L5: VALIDATE */
    },
    /* DOS_MODEL_8050 (D80, 533248 bytes) */
    {
        0xe93a0bbbu, /* L0: FORMAT */
        0xb060ab41u, /* L1: FILES */
        0x12d2ef72u, /* L2: REL */
        0x3e1308c1u, /* L3: MUTATE */
        0xded8a74au, /* L4: SCRATCH_SPLAT */
        0x558af4b2u, /* L5: VALIDATE */
    },
    /* DOS_MODEL_8250 (D82, 1066496 bytes) */
    {
        0x1a8f6bbeu, /* L0: FORMAT */
        0xe64a3ec3u, /* L1: FILES */
        0x050646c1u, /* L2: REL */
        0x8a10708fu, /* L3: MUTATE */
        0xd97df657u, /* L4: SCRATCH_SPLAT */
        0xd9aeeb3au, /* L5: VALIDATE */
    },
};

static void verify_model_corpus(const dos_model_t model) {
    const unsigned int m = (unsigned int)(model - DOS_MODEL_4040);
    ck_assert_uint_lt(m, 3u);
    const uint32_t disk_size = diskimage_size(require_model_image_type(model));

    // Allocate C DOS and 6502 ROM oracle buffers for both seed corpora and progressive layers.
    uint8_t* c_seeds[DOS_CORPUS_COUNT][DOS_CORPUS_DRIVES] = {{0}};
    uint8_t* r_seeds[DOS_CORPUS_COUNT][DOS_CORPUS_DRIVES] = {{0}};
    for (unsigned int c = 0u; c < DOS_CORPUS_COUNT; ++c) {
        for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
            c_seeds[c][d] = calloc(1u, disk_size);
            r_seeds[c][d] = calloc(1u, disk_size);
            ck_assert_ptr_nonnull(c_seeds[c][d]);
            ck_assert_ptr_nonnull(r_seeds[c][d]);
        }
    }

    uint8_t* c_layers[DOS_LAYER_COUNT] = {0};
    uint8_t* r_layers[DOS_LAYER_COUNT] = {0};
    for (unsigned int l = 0u; l < DOS_LAYER_COUNT; ++l) {
        c_layers[l] = calloc(1u, disk_size);
        r_layers[l] = calloc(1u, disk_size);
        ck_assert_ptr_nonnull(c_layers[l]);
        ck_assert_ptr_nonnull(r_layers[l]);
    }

    c_dos_backend_ctx_t c_ctx;
    dos_corpus_backend_t c_backend;
    init_c_dos_backend(&c_backend, &c_ctx);

    oracle_backend_ctx_t r_ctx;
    dos_corpus_backend_t r_backend;
    init_oracle_backend(&r_backend, &r_ctx);

    // 1. Verify all 7 seed corpus pairs match byte-for-byte between C DOS and 6502 ROM oracle.
    // (`NEAR_FULL` and `LONG_DIR` use shared synthetic BAM/directory setup; `CLEAN`, `RICH_DIR`,
    // `REL_COMPLEX`, `COPY_DIR`/`SPARSE_DIR` `V0`/`V1`, and all 6 VICE layers below are independent.)
    dos_corpus_build_seeds(model, &c_backend, c_seeds);
    dos_corpus_build_seeds(model, &r_backend, r_seeds);
    for (unsigned int c = 0u; c < DOS_CORPUS_COUNT; ++c) {
        for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
            const uint32_t c_crc = crc32_compute(c_seeds[c][d], disk_size);
            const uint32_t r_crc = crc32_compute(r_seeds[c][d], disk_size);
            if (memcmp(c_seeds[c][d], r_seeds[c][d], disk_size) != 0) {
                ck_abort_msg("seed corpus mismatch model=%u corpus=%u drive=%u (C CRC=%08x ROM CRC=%08x)", model, c, d,
                             c_crc, r_crc);
            }
            ck_assert_uint_eq(c_crc, r_crc);
            ck_assert_uint_eq(c_crc, SEED_CORPUS_CRC32[m][c][d]);
        }
    }

    // 2. Verify all 6 progressive smoke layers match byte-for-byte between C DOS and 6502 ROM oracle
    // and match the offline VICE 3.9 reference CRC-32 table.
    dos_corpus_build_layers(model, &c_backend, c_layers);
    dos_corpus_build_layers(model, &r_backend, r_layers);
    for (unsigned int l = 0u; l < DOS_LAYER_COUNT; ++l) {
        const uint32_t c_crc = crc32_compute(c_layers[l], disk_size);
        const uint32_t r_crc = crc32_compute(r_layers[l], disk_size);
        const uint32_t vice_crc = VICE_LAYER_CRC32[m][l];
        if (memcmp(c_layers[l], r_layers[l], disk_size) != 0) {
            ck_abort_msg("layer corpus mismatch model=%u layer=%u (C CRC=%08x ROM CRC=%08x)", model, l, c_crc, r_crc);
        }
        ck_assert_msg(c_crc == vice_crc,
                      "VICE CRC-32 mismatch model=%u layer=%u (got=%08x expected=%08x)", model, l, c_crc, vice_crc);
        ck_assert_uint_eq(r_crc, vice_crc);
    }

    // Verify U1/U2 direct directory lock in L3..L5 preserved directory sector 1's next-track link
    // and set the lock bit ($40) on EXACT254 (catching B-W byte-0 clobbering regressions).
    const diskimage_type_t type = require_model_image_type(model);
    const uint8_t dir_trk = model == DOS_MODEL_4040 ? 18u : 39u;
    uint32_t dir1_off = 0u;
    ck_assert(diskimage_sector_offset(type, dir_trk, 1u, &dir1_off));
    for (unsigned int l = DOS_LAYER_MUTATE; l < DOS_LAYER_COUNT; ++l) {
        ck_assert_uint_eq(c_layers[l][dir1_off], dir_trk);
        const uint8_t* const exact_de = dos_corpus_find_dir_entry(c_layers[l], type, dir_trk, "EXACT254");
        ck_assert_uint_eq(exact_de[0] & 0xc7u, 0xc2u);
    }

    for (unsigned int c = 0u; c < DOS_CORPUS_COUNT; ++c) {
        for (unsigned int d = 0u; d < DOS_CORPUS_DRIVES; ++d) {
            free(c_seeds[c][d]);
            free(r_seeds[c][d]);
        }
    }
    for (unsigned int l = 0u; l < DOS_LAYER_COUNT; ++l) {
        free(c_layers[l]);
        free(r_layers[l]);
    }
}

START_TEST(golden_4040) {
    verify_model_corpus(DOS_MODEL_4040);
}
END_TEST

START_TEST(golden_8050) {
    verify_model_corpus(DOS_MODEL_8050);
}
END_TEST

START_TEST(golden_8250) {
    verify_model_corpus(DOS_MODEL_8250);
}
END_TEST

/** Construct the Check golden disk-image smoke suite (`dos_golden`) with one parallelizable TCase per model. */
Suite* dos_golden_suite(void) {
    Suite* const suite = suite_create("dos_golden");
    TCase* const tc4040 = tcase_create("golden_4040");
    tcase_set_timeout(tc4040, 180);
    tcase_add_test(tc4040, golden_4040);
    suite_add_tcase(suite, tc4040);

    TCase* const tc8050 = tcase_create("golden_8050");
    tcase_set_timeout(tc8050, 180);
    tcase_add_test(tc8050, golden_8050);
    suite_add_tcase(suite, tc8050);

    TCase* const tc8250 = tcase_create("golden_8250");
    tcase_set_timeout(tc8250, 180);
    tcase_add_test(tc8250, golden_8250);
    suite_add_tcase(suite, tc8250);
    return suite;
}
