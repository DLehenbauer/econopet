// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ieee/dos.h"
#include "rom_oracle.h"

/** Number of virtual IEEE-488 disk units (`devices 8..11`) in a differential cluster. */
#define DOS_CLUSTER_UNITS 4u

/** Number of drive slots (`0..1`) per virtual disk unit. */
#define DOS_CLUSTER_DRIVES 2u

/** Maximum payload length carried inline inside a single declarative `dos_step_t`. */
#define DOS_STEP_MAX_BYTES 640u

/** Pre-built disk-image seed templates cached once per drive model for instant cloning. */
typedef enum {
    /** Freshly ROM-formatted dual disks (`N0:BASEZERO,ID`, `N1:BASEONE,XY`). */
    DOS_CORPUS_CLEAN = 0,
    /** Near-full BAM disks with ~18 free sectors across outer, directory-adjacent, and upper zones. */
    DOS_CORPUS_NEAR_FULL,
    /** Multi-sector directory with >18 files, deleted holes, locked `<`, splat `*`, `$00`-track, and `$A0` names. */
    DOS_CORPUS_RICH_DIR,
    /** Pre-built REL files (`RS = 1`, `RS = 17`, `RS = 254` multi-SS, and 8250 multi-group super-side). */
    DOS_CORPUS_REL_COMPLEX,
    /** Full 17-sector directory with distinct closed files and a free extension sector. */
    DOS_CORPUS_LONG_DIR,
    /** Sparse multi-sector directory with one closed file and a validated BAM. */
    DOS_CORPUS_SPARSE_DIR,
    /** Full 14-sector directory with closed files and a validated BAM. */
    DOS_CORPUS_COPY_DIR,
    /** Number of cached seed corpus templates per model. */
    DOS_CORPUS_COUNT,
} dos_corpus_kind_t;

/** Simulated backing disk slot paired with `dos_media_bank_t` callbacks for one C drive slot. */
typedef struct {
    /** Heap-allocated raw D64/D80/D82 sector buffer, or `NULL` when unmounted. */
    uint8_t* bytes;
    /** Capacity of `bytes` in bytes (`0` when unmounted). */
    uint32_t capacity;
    /** Active mounted size in bytes (`0` when unmounted). */
    uint32_t size;
    /** Owning C unit pointer used to distinguish one-time host `ensure_media_id` header probes. */
    const dos_unit_t* owner_unit;
    /** Owning C media bank pointer used to query the slot's active mount generation. */
    const dos_media_bank_t* owner_bank;
    /** Back-pointer to owning cluster used to track per-drive 4040 `FMT102` residue writes. */
    struct dos_cluster_s* owner_cluster;
    /** Unit index (`0..3`) within `owner_bank`. */
    uint8_t unit_index;
    /** Drive index (`0..1`) within `owner_unit`. */
    uint8_t drive_index;
    /** True when media is inserted in this slot. */
    bool mounted;
    /** True when the slot is mounted read-only (`DOS_MEDIA_READ_ONLY` -> `26,WRITE PROTECT ON`). */
    bool write_protected;
    /** True to fail `dos_media_flush_unit` (`DOS_MEDIA_IO_ERROR` rollback check for `dos_finalize`). */
    bool flush_fail;
    /** Number of DOS `READ`/`WVERFY` sector reads to allow before injecting `fail_read_count` errors. */
    unsigned int fail_read_after;
    /** Remaining `DOS_MEDIA_IO_ERROR` read failures to inject (`23,READ ERROR`). */
    unsigned int fail_read_count;
    /** Number of DOS `WRITE` sector writes to allow before injecting `fail_write_count` errors. */
    unsigned int fail_write_after;
    /** Remaining `DOS_MEDIA_IO_ERROR` write failures to inject (`25,WRITE ERROR`). */
    unsigned int fail_write_count;
    /** Per-image formatter/diagnostic tail provenance preserved across unit resets until remount/unmount. */
    rom_oracle_tail_prov_t tail_prov;
} dos_sim_disk_t;

/**
 * Four-unit (`devices 8..11`, 8 drive slots) differential verification cluster.
 *
 * Drives public `dos.h` entry points on `units[0..3]` + `bank` in lockstep with
 * four independent `m6502.h` `oracles[0..3]` instances and compares RAM tables,
 * buffer pages, channel state, status, stall flags, and all 8 disk images.
 */
typedef struct dos_cluster_s {
    /** Configured model (`4040`, `8050`, `8250`, or `NONE`) for each unit `0..3`. */
    dos_model_t models[DOS_CLUSTER_UNITS];
    /** Production C DOS unit instances (`devices 8..11`). */
    dos_unit_t units[DOS_CLUSTER_UNITS];
    /** Shared host media bank managing all 8 drive slots across `units[0..3]`. */
    dos_media_bank_t bank;
    /** C-side backing disk storage and fault state per `(unit, drive)`. */
    dos_sim_disk_t c_disks[DOS_CLUSTER_UNITS][DOS_CLUSTER_DRIVES];
    /** Reference 6502 ROM oracle instances (`devices 8..11`). */
    rom_oracle_t oracles[DOS_CLUSTER_UNITS];
    /** Oracle-side raw D64/D80/D82 sector buffers per `(unit, drive)`. */
    uint8_t* r_disks[DOS_CLUSTER_UNITS][DOS_CLUSTER_DRIVES];
    /** Allocated byte capacity of each `r_disks[u][d]` buffer. */
    uint32_t r_disk_cap[DOS_CLUSTER_UNITS][DOS_CLUSTER_DRIVES];
    /** 4-bit mask of units (`1 << u`) currently addressed as IEEE-488 listeners. */
    uint8_t active_listeners;
    /** Active talker unit (`0..3`), or `DOS_UNUSED` when no unit is talking. */
    uint8_t active_talker;
    /** Secondary address (`0..15`) selected on `active_talker`. */
    uint8_t talk_sa;
    /** Round-robin cursor (`0..3`) for cooperative `dos_work()` interleaving. */
    uint8_t rr_cursor;
} dos_cluster_t;

/** Operation tags for the shared declarative and fuzz-generated `dos_step_t` vocabulary. */
typedef enum {
    /** Configure `unit` (`0..3`) with `model` (`4040`/`8050`/`8250`), cold-resetting C and booting ROM. */
    DOS_STEP_CONFIG_UNIT = 0,
    /** Mount a cached `dos_corpus_kind_t` image onto `(unit, drive)` with `write_protected`. */
    DOS_STEP_MOUNT_CORPUS,
    /** Unmount `(unit, drive)` (`DOS_MEDIA_ABSENT` / `ORACLE_NO_SYNC`). */
    DOS_STEP_UNMOUNT,
    /** Toggle `write_protected` on `(unit, drive)` without altering disk ID. */
    DOS_STEP_SET_WP,
    /** Simulate physical disk swap on `(unit, drive)` with new 2-byte header ID `(id0, id1)`. */
    DOS_STEP_SWAP_DISK_ID,
    /** Arm transient read (`23`) or write (`25`) I/O fault countdowns on `(unit, drive)`. */
    DOS_STEP_ARM_FAULT,
    /** Address `unit_mask` (`1..0xF`) with `OPEN` (`$F0 | sa`) or `SECOND` (`$60 | sa`). */
    DOS_STEP_LISTEN_BEGIN,
    /** Stream `len` raw bytes to `active_listeners`, optionally ending with EOI and interleaving `dos_work`. */
    DOS_STEP_LISTEN_BYTES,
    /** Issue `UNLISTEN` (`dos_input_dispatch` + `rom_oracle_unlisten`), optionally leaving bulk slices in flight. */
    DOS_STEP_UNLISTEN,
    /** Advance up to `slices` round-robin `dos_work()` steps (or drain all runnable units when `slices == 0`). */
    DOS_STEP_WORK_SLICES,
    /** Address `unit` as talker on `sa` and pull up to `max_bytes` via `dos_output_stage`/`dos_output_get`. */
    DOS_STEP_TALK_BURST,
    /** Issue `CLOSE` (`$E0 | sa`) across `unit_mask`, optionally leaving `@:` `DELFIL` slices in flight. */
    DOS_STEP_CLOSE,
    /** Exercise `dos_finalize` on `unit` (checking rollback on `expect_fail` or syncing oracle + resetting). */
    DOS_STEP_HOST_FINALIZE,
    /** Verify pre-stall disk parity on stalled units in `unit_mask`, then recover via cold reset. */
    DOS_STEP_RESET_STALLED,
} dos_step_op_t;

/** Single step in a deterministic or randomly generated 4-unit differential test sequence. */
typedef struct {
    /** Step operation kind. */
    dos_step_op_t op;
    /** Target unit index (`0..3`) for single-unit operations. */
    uint8_t unit;
    /** Target unit bitmask (`0x01..0x0F`) for multi-listener / close / reset operations. */
    uint8_t unit_mask;
    /** Target drive slot (`0..1`) for media and fault operations. */
    uint8_t drive;
    /** Secondary address (`0..15`) for `OPEN`, `SECOND`, `TALK`, and `CLOSE`. */
    uint8_t sa;
    /** True when `DOS_STEP_LISTEN_BEGIN` sends `OPEN` (`$F0 | sa`) instead of `SECOND` (`$60 | sa`). */
    bool is_open;
    /** True when the final byte of `DOS_STEP_LISTEN_BYTES` asserts EOI. */
    bool end_eoi;
    /** True to drain all cooperative `dos_work()` slices immediately on `UNLISTEN` or `CLOSE`. */
    bool drain_immediately;
    /** True to stop `DOS_STEP_TALK_BURST` after receiving the first EOI byte. */
    bool stop_on_eoi;
    /** Write-protect flag for `MOUNT_CORPUS` / `SET_WP`, or expected failure flag for `HOST_FINALIZE`. */
    bool flag;
    /** Model (`4040`/`8050`/`8250`) for `DOS_STEP_CONFIG_UNIT`. */
    dos_model_t model;
    /** Seed image template kind for `DOS_STEP_MOUNT_CORPUS`. */
    dos_corpus_kind_t corpus;
    /** Two-byte replacement disk ID for `DOS_STEP_SWAP_DISK_ID`. */
    uint8_t disk_id[2];
    /** Fault countdown parameters for `DOS_STEP_ARM_FAULT`. */
    unsigned int fail_read_after;
    /** Number of transient read errors to inject (`0` = none). */
    unsigned int fail_read_count;
    /** Number of writes to allow before write fault injection. */
    unsigned int fail_write_after;
    /** Number of transient write errors to inject (`0` = none). */
    unsigned int fail_write_count;
    /** Maximum bytes to pull in `DOS_STEP_TALK_BURST` or slice count in `DOS_STEP_WORK_SLICES`. */
    unsigned int max_bytes;
    /** Staging window capacity (`0..64`) for `DOS_STEP_TALK_BURST`. */
    unsigned int stage_cap;
    /** Maximum bytes consumed per staged window (`0` = consume full staged window). */
    unsigned int consume_limit;
    /** Optional peer unit (`0..3`, or `DOS_UNUSED`) to thrash `tx_cache`/`unit_scratch` mid-burst. */
    uint8_t thrash_peer_unit;
    /** Number of cooperative `dos_work` slices to interleave per byte during `LISTEN_BYTES`. */
    unsigned int interleave_slices;
    /** Byte length of `bytes` for `DOS_STEP_LISTEN_BYTES`. */
    size_t len;
    /** Raw payload bytes for `DOS_STEP_LISTEN_BYTES` (supports interior `$00`, `$A0`, `$8D`). */
    uint8_t bytes[DOS_STEP_MAX_BYTES];
} dos_step_t;

/** Initialize an empty `dos_cluster_t` before configuring units and mounting media. */
void dos_cluster_init(dos_cluster_t* cluster);

/** Free all heap-allocated C and oracle disk buffers owned by `cluster`. */
void dos_cluster_cleanup(dos_cluster_t* cluster);

/** Build (if not yet cached) and return the read-only raw image template for `(model, corpus, drive)`. */
const uint8_t* dos_corpus_image(dos_model_t model, dos_corpus_kind_t corpus, unsigned int drive, uint32_t* size_out);

/** Assert full RAM, channel-table, buffer-page, status, stall, and 8-disk parity across all quiescent units. */
void dos_cluster_assert_parity(const dos_cluster_t* cluster, const char* context_desc);

/** Execute one `dos_step_t` against `cluster` and assert quiescent parity on all non-busy units. */
void dos_cluster_step(dos_cluster_t* cluster, const dos_step_t* step, const char* context_desc);

/** Execute an array of `count` declarative steps against `cluster`, asserting parity after each step. */
void dos_cluster_run_steps(dos_cluster_t* cluster, const dos_step_t* steps, size_t count, const char* suite_label);

/** Convenience helper: send a full ASCII/PETSCII command on channel 15 of `unit`, drain, and assert parity. */
void dos_cluster_cmd(dos_cluster_t* cluster, uint8_t unit, const char* cmd_str);

/** Reject DUPLICATE with an invalid source BAM version, then restore and reinitialize the source. */
void dos_cluster_bad_version_duplicate(dos_cluster_t* cluster, uint8_t unit);

/** Check SSEND on a damaged REL1 side sector, then restore the image and reset the unit. */
void dos_cluster_bad_rel_side(dos_cluster_t* cluster, uint8_t unit, bool bad_link);

/** Convenience helper: send raw binary command bytes on channel 15 of `unit`, drain, and assert parity. */
void dos_cluster_cmd_bytes(dos_cluster_t* cluster, uint8_t unit, const uint8_t* bytes, size_t len);

/** Convenience helper: execute `OPEN sa` with string `name` on `unit`, drain, and assert parity. */
void dos_cluster_open(dos_cluster_t* cluster, uint8_t unit, uint8_t sa, const char* name);

/** Convenience helper: execute `OPEN sa` with raw bytes `name[0..len)` on `unit`, drain, and assert parity. */
void dos_cluster_open_bytes(dos_cluster_t* cluster, uint8_t unit, uint8_t sa, const uint8_t* name, size_t len);

/** Convenience helper: stream `data[0..len)` with final `end_eoi` to `SECOND sa` on `unit` and `UNLISTEN`. */
void dos_cluster_write(dos_cluster_t* cluster, uint8_t unit, uint8_t sa, const uint8_t* data, size_t len, bool end_eoi);

/** Convenience helper: pull up to `max_bytes` on `TALK sa` of `unit` (`stage_cap = 1..64`), returning byte count. */
size_t dos_cluster_read(dos_cluster_t* cluster, uint8_t unit, uint8_t sa, uint8_t* out_opt, size_t max_bytes,
                        unsigned int stage_cap, bool stop_on_eoi);

/** Convenience helper: close `sa` (`0..15`) on `unit`, drain any `@:` `DELFIL` slices, and assert parity. */
void dos_cluster_close(dos_cluster_t* cluster, uint8_t unit, uint8_t sa);

/** Read `unit`'s current channel-15 status string via `TALK 15` and assert decimal status code with caller location. */
void dos_cluster_expect_status_code_at(dos_cluster_t* cluster, uint8_t unit, unsigned int expected_code,
                                       const char* file, int line);

#define dos_cluster_expect_status_code(cluster, unit, code) \
    dos_cluster_expect_status_code_at((cluster), (unit), (code), __FILE__, __LINE__)
