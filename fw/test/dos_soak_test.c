// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "dos_soak_test.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dos_harness.h"
#include "fatal.h"
#include "ieee/dos_internal.h"
#include "test_support.h"

/** Default base 64-bit `xorshift64*` seed when `ECONOPET_SOAK_SEED` is unset. */
#define SOAK_DEFAULT_SEED UINT64_C(0x6502404080508250)

/** Default 4-unit sessions per shard (`8 * 9 = 72` multi-unit sessions in ~65s parallel with ASan+UBSan). */
#define SOAK_DEFAULT_SESSIONS 9u

/** Default steps per 4-unit session when `ECONOPET_SOAK_STEPS` is unset. */
#define SOAK_DEFAULT_STEPS 40u

/** Maximum tracked catalog entries per simulated drive in the shadow tracker. */
#define SOAK_MAX_TRACKED_FILES 32u

/** Shadow channel state categories used to steer generated steps toward valid workflows. */
typedef enum {
    SOAK_CH_CLOSED = 0,
    SOAK_CH_SEQ_R,
    SOAK_CH_SEQ_W,
    SOAK_CH_DIR_R,
    SOAK_CH_DIRECT,
    SOAK_CH_REL,
} soak_chan_kind_t;

/** Shadow catalog entry for one known file on a drive slot. */
typedef struct {
    char name[17];
    char type_ch; // 'S', 'P', 'U', or 'L'
    uint8_t rel_rs;
    uint16_t max_rec;
    bool unclosed;
} soak_file_entry_t;

/** Per-drive shadow state steering valid vs. boundary operations on `(unit, drive)`. */
typedef struct {
    bool mounted;
    bool write_protected;
    soak_file_entry_t files[SOAK_MAX_TRACKED_FILES];
    uint8_t file_count;
} soak_drive_tracker_t;

/** Per-unit shadow state for `SA 0..14` open channels and pending writer names. */
typedef struct {
    soak_drive_tracker_t drv[DOS_CLUSTER_DRIVES];
    soak_chan_kind_t ch_kind[15];
    uint8_t ch_drv[15];
    uint8_t ch_rs[15];
    uint16_t ch_max_rec[15];
    char pending_name[15][17];
    char pending_type[15];
} soak_unit_tracker_t;

/** Shared cluster cleaned up automatically by Check's teardown fixture. */
static dos_cluster_t soak_cluster;

/** Release heap buffers owned by `soak_cluster` when a shard finishes or aborts. */
static void soak_teardown(void) { dos_cluster_cleanup(&soak_cluster); }

/** Parse an unsigned integer environment variable in `[min_val, max_val]`, or `fallback` when unset. */
static uint64_t env_u64(const char* const name, const uint64_t fallback, const uint64_t min_val,
                        const uint64_t max_val) {
    const char* const text = getenv(name);
    if (text == NULL || text[0] == '\0') {
        return fallback;
    }
    char* end = NULL;
    errno = 0;
    const uint64_t val = strtoull(text, &end, 0);
    vet(text[0] != '-' && *end == '\0' && errno == 0 && val >= min_val && val <= max_val, "invalid %s='%s'", name,
        text);
    return val;
}

/** Advance `*rng` with `xorshift64*` and return the next 64-bit pseudorandom value. */
static uint64_t soak_rand(uint64_t* const rng) {
    uint64_t x = *rng;
    x ^= x >> 12u;
    x ^= x << 25u;
    x ^= x >> 27u;
    *rng = x;
    return x * UINT64_C(2685821657736338717);
}

/** Add or update a tracked file entry in `dt`. */
static void tracker_record_file(soak_drive_tracker_t* const dt, const char* const name, const char type_ch,
                                const uint8_t rel_rs, const uint16_t max_rec, const bool unclosed) {
    if (name[0] == '\0') {
        return;
    }
    for (uint8_t i = 0u; i < dt->file_count; ++i) {
        if (strcmp(dt->files[i].name, name) == 0) {
            dt->files[i].type_ch = type_ch;
            dt->files[i].rel_rs = rel_rs;
            dt->files[i].max_rec = max_rec;
            dt->files[i].unclosed = unclosed;
            return;
        }
    }
    if (dt->file_count < SOAK_MAX_TRACKED_FILES) {
        soak_file_entry_t* const e = &dt->files[dt->file_count++];
        snprintf(e->name, sizeof(e->name), "%.16s", name);
        e->type_ch = type_ch;
        e->rel_rs = rel_rs;
        e->max_rec = max_rec;
        e->unclosed = unclosed;
    }
}

/** Remove a tracked file entry by exact name from `dt`. */
static void tracker_remove_file(soak_drive_tracker_t* const dt, const char* const name) {
    for (uint8_t i = 0u; i < dt->file_count; ++i) {
        if (strcmp(dt->files[i].name, name) == 0) {
            dt->files[i] = dt->files[--dt->file_count];
            return;
        }
    }
}

/** Seed `dt` with the known catalog of `(corpus, drive)` so step 0 immediately finds real files. */
static void tracker_seed_corpus(soak_drive_tracker_t* const dt, const dos_corpus_kind_t corpus,
                                const unsigned int drive, const bool wp) {
    memset(dt, 0, sizeof(*dt));
    dt->mounted = true;
    dt->write_protected = wp;

    if (corpus == DOS_CORPUS_RICH_DIR) {
        if (drive == 0u) {
            static const char tchars[3] = {'S', 'P', 'U'};
            for (unsigned int i = 0u; i < 12u; ++i) {
                if (i == 2u) {
                    continue;
                }
                char nm[8];
                snprintf(nm, sizeof(nm), "F%02u", i);
                tracker_record_file(dt, nm, tchars[i % 3u], 0u, 0u, false);
            }
            tracker_record_file(dt, "F29", 'U', 0u, 0u, false);
            tracker_record_file(dt, "F30", 'S', 0u, 0u, false);
            tracker_record_file(dt, "MULTI", 'S', 0u, 0u, false);
            tracker_record_file(dt, "SIXTEENCHARNAME1", 'P', 0u, 0u, false);
            tracker_record_file(dt, "LOCKED", 'P', 0u, 0u, false);
            tracker_record_file(dt, "SPLAT", 'S', 0u, 0u, true);
        } else {
            tracker_record_file(dt, "PEER1", 'S', 0u, 0u, false);
            tracker_record_file(dt, "PEER2", 'P', 0u, 0u, false);
        }
    } else if (corpus == DOS_CORPUS_LONG_DIR) {
        tracker_record_file(dt, "D000", 'S', 0u, 0u, false);
        tracker_record_file(dt, "D063", 'S', 0u, 0u, false);
        tracker_record_file(dt, "D135", 'S', 0u, 0u, false);
    } else if (corpus == DOS_CORPUS_SPARSE_DIR) {
        tracker_record_file(dt, "D000", 'S', 0u, 0u, false);
    } else if (corpus == DOS_CORPUS_COPY_DIR) {
        tracker_record_file(dt, "D000", 'S', 0u, 0u, false);
        tracker_record_file(dt, "D063", 'S', 0u, 0u, false);
        tracker_record_file(dt, "D111", 'S', 0u, 0u, false);
    } else if (corpus == DOS_CORPUS_REL_COMPLEX) {
        if (drive == 0u) {
            tracker_record_file(dt, "REL1", 'L', 1u, 12u, false);
            tracker_record_file(dt, "REL17", 'L', 17u, 20u, false);
            tracker_record_file(dt, "REL254", 'L', 254u, 125u, false);
        } else {
            tracker_record_file(dt, "PEERSEQ", 'S', 0u, 0u, false);
        }
    }
}

/** Clear all shadow open-channel tracking on `ut` (after cold/warm reset or `CLOSE 15`). */
static void tracker_clear_channels(soak_unit_tracker_t* const ut) {
    memset(ut->ch_kind, 0, sizeof(ut->ch_kind));
    memset(ut->ch_drv, 0, sizeof(ut->ch_drv));
    memset(ut->ch_rs, 0, sizeof(ut->ch_rs));
    memset(ut->ch_max_rec, 0, sizeof(ut->ch_max_rec));
    memset(ut->pending_name, 0, sizeof(ut->pending_name));
    memset(ut->pending_type, 0, sizeof(ut->pending_type));
}

/** Reconcile shadow channel state on unit `u` with actual `units[u].lintab` after an operation. */
static void tracker_sync_unit(const dos_cluster_t* const cluster, const uint8_t u, soak_unit_tracker_t* const ut) {
    const dos_unit_t* const unit = &cluster->units[u];
    if (dos_work_pending(unit) || dos_stalled(unit)) {
        return;
    }
    for (uint8_t sa = 0u; sa < 15u; ++sa) {
        const uint8_t entry = unit->lintab[sa];
        if (entry == DOS_UNUSED) {
            ut->ch_kind[sa] = SOAK_CH_CLOSED;
            ut->pending_name[sa][0] = '\0';
            continue;
        }
        const uint8_t lx = entry & 0x0fu;
        const uint8_t ft = (unit->filtyp[lx] >> 1u) & 0x07u;
        ut->ch_drv[sa] = unit->filtyp[lx] & 1u;
        if (ft == DOS_RELTYP) {
            ut->ch_kind[sa] = SOAK_CH_REL;
            ut->ch_rs[sa] = unit->rs[lx] == 0u ? 1u : unit->rs[lx];
            if (ut->ch_max_rec[sa] == 0u) {
                ut->ch_max_rec[sa] = 5u;
            }
        } else if (ft == DOS_DIRTYP) {
            ut->ch_kind[sa] = SOAK_CH_DIRECT;
        } else if ((entry & 0x80u) != 0u) {
            ut->ch_kind[sa] = SOAK_CH_SEQ_W;
        } else if (sa == 0u && unit->dirlst != 0u) {
            ut->ch_kind[sa] = SOAK_CH_DIR_R;
        } else {
            ut->ch_kind[sa] = SOAK_CH_SEQ_R;
        }
    }
}

/** Drain unit `u` (and recover if stalled) before performing a host media/fault step on `u`. */
static void quiesce_unit(dos_cluster_t* const cluster, const uint8_t u, soak_unit_tracker_t* const ut,
                         const char* const ctx_msg) {
    while (dos_work_pending(&cluster->units[u]) && !dos_stalled(&cluster->units[u])) {
        const dos_step_t ws = {.op = DOS_STEP_WORK_SLICES, .max_bytes = 2u};
        dos_cluster_step(cluster, &ws, ctx_msg);
    }
    if (dos_stalled(&cluster->units[u])) {
        const dos_step_t rs = {.op = DOS_STEP_RESET_STALLED, .unit = u, .unit_mask = (uint8_t)(1u << u)};
        dos_cluster_step(cluster, &rs, ctx_msg);
        tracker_clear_channels(ut);
    }
    tracker_sync_unit(cluster, u, ut);
}

/** Exercise standalone host-policy exclusions (`'M'`, `'&'`, `B-E`, `U3..U8`) and `dos.h` helpers once per shard. */
static void soak_smoke_host_policy(void) {
    static const char* const cmds[] = {
        "M-R\x00\x10\x01", "M-W\x00\x10\x01\x55", "M-E\x00\x10", "&0:U", "B-E:2,0,1,0", "U3", "UL"};
    for (unsigned int m = 0u; m < 3u; ++m) {
        const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + m);
        dos_unit_t unit;
        memset(&unit, 0, sizeof(unit));
        dos_status(&unit, model, DOS_STATUS_SYNTAX, 0u, 0u);
        dos_input_address(&unit, NULL, model, 0x6fu, true);
        dos_reset(&unit, model);
        ck_assert_uint_eq(dos_find_channel(&unit, 15u), DOS_UNUSED);

        for (size_t i = 0u; i < count_of(cmds); ++i) {
            const size_t len = i == 0u ? 6u : i == 1u ? 7u : i == 2u ? 5u : strlen(cmds[i]);
            dos_input_address(&unit, NULL, model, 0x6fu, true);
            for (size_t b = 0u; b < len; ++b) {
                dos_input_put(&unit, (uint8_t)cmds[i][b], b + 1u == len);
            }
            ck_assert(dos_input_ready(&unit));
            dos_input_dispatch(&unit, NULL, 0u);
            uint8_t st[64];
            bool eoi = false;
            const unsigned int n = dos_status_stage(&unit, st, sizeof(st), &eoi);
            ck_assert_uint_gt(n, 3u);
            dos_status_get(&unit, model, n);
        }
    }
}

/** Execute one shard of the state-aware 4-unit differential fuzz/soak battery. */
START_TEST(dos_soak_run) {
    const unsigned int shard = (unsigned int)env_u64("ECONOPET_SOAK_SHARD", 0u, 0u, 1024u);
    const unsigned int shard_count = (unsigned int)env_u64("ECONOPET_SOAK_SHARD_COUNT", 1u, 1u, 1024u);
    const uint64_t base_seed = env_u64("ECONOPET_SOAK_SEED", SOAK_DEFAULT_SEED, 1u, UINT64_MAX);
    const unsigned int num_sessions =
        (unsigned int)env_u64("ECONOPET_SOAK_SESSIONS", SOAK_DEFAULT_SESSIONS, 1u, 1000000u);
    const unsigned int steps_per_session =
        (unsigned int)env_u64("ECONOPET_SOAK_STEPS", SOAK_DEFAULT_STEPS, 1u, 100000u);
    const char* const trace_sess_env = getenv("ECONOPET_SOAK_TRACE_SESS");
    const int trace_sess = trace_sess_env != NULL ? atoi(trace_sess_env) : -1;

    uint64_t shard_seed = base_seed ^ ((uint64_t)shard * UINT64_C(0x9e3779b97f4a7c15));
    if (shard_seed == 0u) {
        shard_seed = 1u;
    }
    uint64_t rng = shard_seed;

    fprintf(stderr, "DOS soak shard=%u/%u seed=0x%016" PRIx64 " base_seed=0x%016" PRIx64 " sessions=%u steps=%u\n",
            shard, shard_count, shard_seed, base_seed, num_sessions, steps_per_session);

    soak_smoke_host_policy();

    bool did_8250_dup = false;
    dos_cluster_init(&soak_cluster);

    for (unsigned int sess = 0u; sess < num_sessions; ++sess) {
        soak_unit_tracker_t tracker[DOS_CLUSTER_UNITS];
        memset(tracker, 0, sizeof(tracker));

        // Rotate heterogeneous 4-unit (`8..11`) model assignments so every session runs all 3 models concurrently!
        for (uint8_t u = 0u; u < DOS_CLUSTER_UNITS; ++u) {
            const dos_model_t m = (dos_model_t)(DOS_MODEL_4040 + ((sess + u + shard) % 3u));
            char ctx[96];
            snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u init u=%u", shard, shard_seed, sess, u);
            const dos_step_t cfg = {.op = DOS_STEP_CONFIG_UNIT, .unit = u, .model = m};
            dos_cluster_step(&soak_cluster, &cfg, ctx);

            for (uint8_t d = 0u; d < DOS_CLUSTER_DRIVES; ++d) {
                const uint64_t cr = soak_rand(&rng);
                static const dos_corpus_kind_t weighted_corpora[8] = {
                    DOS_CORPUS_CLEAN,       DOS_CORPUS_RICH_DIR,  DOS_CORPUS_COPY_DIR, DOS_CORPUS_REL_COMPLEX,
                    DOS_CORPUS_REL_COMPLEX, DOS_CORPUS_NEAR_FULL, DOS_CORPUS_LONG_DIR, DOS_CORPUS_SPARSE_DIR,
                };
                const dos_corpus_kind_t corp = weighted_corpora[cr & 7u];
                const bool wp = ((cr >> 8u) % 16u) == 0u;
                const dos_step_t mnt = {.op = DOS_STEP_MOUNT_CORPUS, .unit = u, .drive = d, .corpus = corp, .flag = wp};
                dos_cluster_step(&soak_cluster, &mnt, ctx);
                tracker_seed_corpus(&tracker[u].drv[d], corp, d, wp);
            }
        }

        unsigned int fresh_counter = 0u;

        for (unsigned int step_idx = 0u; step_idx < steps_per_session; ++step_idx) {
            const uint64_t r = soak_rand(&rng);
            const uint8_t u = (uint8_t)(r & 3u);
            if (trace_sess == (int)sess) {
                fprintf(stderr, "[SOAK] sess=%u step=%u u=%u model=%u linuse=$%02x dskid=(%02x%02x,%02x%02x)\n", sess,
                        step_idx, u, (unsigned int)soak_cluster.models[u], soak_cluster.units[u].linuse,
                        soak_cluster.units[u].dskid[0][0], soak_cluster.units[u].dskid[0][1],
                        soak_cluster.units[u].dskid[1][0], soak_cluster.units[u].dskid[1][1]);
            }
            soak_unit_tracker_t* const ut = &tracker[u];
            const dos_model_t model = soak_cluster.models[u];
            char ctx[256];

            // If `u` is stalled, recover via cold reset or `HOST_FINALIZE`!
            if (dos_stalled(&soak_cluster.units[u])) {
                snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u u=%u recover_stall", shard,
                         shard_seed, sess, step_idx, u);
                dos_unit_t* const stalled = &soak_cluster.units[u];
                uint8_t open_sa = DOS_UNUSED;
                unsigned int open_count = 0u;
                for (uint8_t sa = 0u; sa < DOS_CMDSA; ++sa) {
                    if (stalled->lintab[sa] != DOS_UNUSED) {
                        open_sa = sa;
                        ++open_count;
                    }
                }
                const uint8_t lx = open_count == 1u ? stalled->lintab[open_sa] & 0x0fu : DOS_UNUSED;
                const uint8_t drv = lx != DOS_UNUSED ? stalled->filtyp[lx] & 1u : 0u;
                const bool fail_unpublished_flush =
                    lx != DOS_UNUSED && ((stalled->filtyp[lx] >> 1u) & 7u) == DOS_RELTYP &&
                    (stalled->dir_published & (1u << lx)) == 0u && soak_cluster.bank.units[u].slots[drv].dirty;
                if (fail_unpublished_flush) {
                    // Fail persistence while releasing the only stalled unpublished REL channel.
                    soak_cluster.c_disks[u][drv].flush_fail = true;
                    const dos_step_t failed = {.op = DOS_STEP_HOST_FINALIZE, .unit = u, .flag = true};
                    dos_cluster_step(&soak_cluster, &failed, ctx);
                    ck_assert(dos_stalled(stalled));
                    ck_assert_uint_eq(dos_find_channel(stalled, open_sa), lx);
                    ck_assert(soak_cluster.bank.units[u].slots[drv].dirty);
                    ck_assert_mem_eq(&stalled->bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET], "25,", 3u);
                    soak_cluster.c_disks[u][drv].flush_fail = false;
                    const dos_step_t retry = {.op = DOS_STEP_HOST_FINALIZE, .unit = u, .flag = false};
                    dos_cluster_step(&soak_cluster, &retry, ctx);
                } else if ((r >> 4u) & 1u) {
                    const dos_step_t fin = {.op = DOS_STEP_HOST_FINALIZE, .unit = u, .flag = false};
                    dos_cluster_step(&soak_cluster, &fin, ctx);
                } else {
                    const dos_step_t rst = {.op = DOS_STEP_RESET_STALLED, .unit = u, .unit_mask = (uint8_t)(1u << u)};
                    dos_cluster_step(&soak_cluster, &rst, ctx);
                }
                tracker_clear_channels(ut);
                continue;
            }

            // If `u` still has cooperative slices in flight, advance 1..3 round-robin slices 60% of the time
            // (or switch to a runnable peer unit 40% of the time so concurrency stays high!).
            if (dos_work_pending(&soak_cluster.units[u])) {
                snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u rr_work", shard, shard_seed,
                         sess, step_idx);
                const dos_step_t ws = {.op = DOS_STEP_WORK_SLICES, .max_bytes = 1u + (unsigned int)((r >> 4u) % 3u)};
                dos_cluster_step(&soak_cluster, &ws, ctx);
                for (uint8_t k = 0u; k < DOS_CLUSTER_UNITS; ++k) {
                    tracker_sync_unit(&soak_cluster, k, &tracker[k]);
                }
                continue;
            }

            tracker_sync_unit(&soak_cluster, u, ut);

            const unsigned int bucket = (unsigned int)((r >> 8u) % 100u);
            const uint8_t drv = (uint8_t)((r >> 16u) & 1u);
            soak_drive_tracker_t* const dt = &ut->drv[drv];

            // On genuine 4040/8050/8250 ROMs, sending a command (`ENDCMD -> FREICH`) while a multi-page
            // `LOAD "$"` stream (`SA 0`) is still open frees `IRSA` without clearing `DIRLST`, causing
            // a later `GETDIR -> GNSUB -> FNDFIL` refill to toggle `BUF1 = $FF` into `$7F` and index
            // `BUFTAB+$7E` in 6532 zero-page. Close `SA 0` before non-`TALK` commands in differential soak
            // (the C engine's safe `61, FILE NOT OPEN` guard is verified directly in `dos_deterministic_test.c`).
            if (soak_cluster.units[u].lintab[0] != DOS_UNUSED && soak_cluster.units[u].dirlst != 0u &&
                !(bucket >= 38u && bucket < 56u)) {
                snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u u=%u close_dir0", shard,
                         shard_seed, sess, step_idx, u);
                const dos_step_t cd0 = {.op = DOS_STEP_CLOSE,
                                        .unit = u,
                                        .unit_mask = (uint8_t)(1u << u),
                                        .sa = 0u,
                                        .drain_immediately = true};
                dos_cluster_step(&soak_cluster, &cd0, ctx);
                tracker_sync_unit(&soak_cluster, u, ut);
            }

            if (bucket < 20u) {
                // === 1. OPEN A CHANNEL (`SA 0..14`) ===
                uint8_t sa = (uint8_t)((r >> 20u) % 15u);
                if (((r >> 25u) % 8u) != 0u) {
                    for (uint8_t probe = 0u; probe < 15u; ++probe) {
                        const uint8_t cand = (uint8_t)((sa + probe) % 15u);
                        if (ut->ch_kind[cand] == SOAK_CH_CLOSED) {
                            sa = cand;
                            break;
                        }
                    }
                }

                uint8_t raw_spec[40];
                size_t spec_len = 0u;
                const unsigned int okind = (unsigned int)((r >> 28u) % 20u);

                if (okind < 10u && dt->file_count > 0u) {
                    // Open an existing file from `dt->files`!
                    const soak_file_entry_t* const fe = &dt->files[(r >> 34u) % dt->file_count];
                    if (fe->type_ch == 'L') {
                        const unsigned int rmode = (unsigned int)((r >> 40u) % 5u);
                        if (rmode == 0u) {
                            spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "%u:%s,L", drv, fe->name);
                        } else if (rmode == 1u) {
                            // Mismatched RS (`50`) or append on REL (`64`).
                            if ((r >> 44u) & 1u) {
                                spec_len =
                                    (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "%u:%s,A", drv, fe->name);
                            } else {
                                spec_len =
                                    (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "%u:%s,L,", drv, fe->name);
                                raw_spec[spec_len++] = (uint8_t)(fe->rel_rs ^ 3u);
                            }
                        } else {
                            spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "%u:%s,L,", drv, fe->name);
                            raw_spec[spec_len++] = fe->rel_rs;
                        }
                    } else {
                        static const char modes[4] = {'R', 'A', 'M', 'W'};
                        const char mch = fe->unclosed ? 'M' : modes[(r >> 40u) % 4u];
                        const bool repl = mch == 'W';
                        if (sa < 2u && ((r >> 43u) & 1u) != 0u) {
                            sa = mch == 'W' ? 1u : 0u;
                            spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "%s%u:%s", repl ? "@" : "",
                                                        drv, fe->name);
                        } else if (((r >> 45u) & 7u) == 0u && mch == 'R') {
                            spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "%u:%s", drv, fe->name);
                        } else {
                            spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "%s%u:%s,%c,%c",
                                                        repl ? "@" : "", drv, fe->name, fe->type_ch, mch);
                        }
                        if (mch == 'W') {
                            snprintf(ut->pending_name[sa], sizeof(ut->pending_name[sa]), "%s", fe->name);
                            ut->pending_type[sa] = fe->type_ch;
                        }
                    }
                } else if (okind < 13u) {
                    // Directory `$` or `LOAD "*"`!
                    const unsigned int dkind = (unsigned int)((r >> 34u) % 6u);
                    if (dkind == 0u) {
                        sa = 0u;
                        raw_spec[0] = '*';
                        spec_len = 1u;
                    } else if (dkind == 1u) {
                        sa = 0u;
                        raw_spec[0] = '$';
                        spec_len = 1u;
                    } else if (dkind == 2u) {
                        sa = 0u;
                        spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "$%u", drv);
                    } else if (dkind == 3u) {
                        sa = 0u;
                        static const char fts[3] = {'S', 'P', 'U'};
                        spec_len =
                            (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "$%u:*=%c", drv, fts[(r >> 40u) % 3u]);
                    } else if (dkind == 4u) {
                        sa = 0u;
                        spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "$%u:F*", drv);
                    } else {
                        if (sa == 0u) {
                            sa = 2u;
                        }
                        spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "$%u", drv);
                    }
                } else if (okind < 17u) {
                    // Create a fresh ordinary or `REL` file!
                    char nm[16];
                    snprintf(nm, sizeof(nm), "S%u_%02u", u, ++fresh_counter);
                    if (((r >> 34u) % 3u) == 0u) {
                        static const uint8_t r_sizes[] = {1u, 2u, 17u, 20u, 64u, 127u, 254u, 255u};
                        const bool stall_rs0 = ((r >> 40u) % 24u) == 0u;
                        const uint8_t rs = stall_rs0 ? 0u : r_sizes[(r >> 42u) % count_of(r_sizes)];
                        if (sa < 2u) {
                            sa = 2u;
                        }
                        spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "%u:%s,L,", drv, nm);
                        raw_spec[spec_len++] = rs;
                        if (!stall_rs0 && dt->mounted && !dt->write_protected) {
                            tracker_record_file(dt, nm, 'L', rs, 1u, false);
                            ut->ch_max_rec[sa] = 1u;
                        }
                    } else {
                        static const char fts[3] = {'S', 'P', 'U'};
                        const char tc = fts[(r >> 40u) % 3u];
                        if (sa == 0u) {
                            sa = 1u;
                        }
                        spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "%u:%s,%c,W", drv, nm, tc);
                        snprintf(ut->pending_name[sa], sizeof(ut->pending_name[sa]), "%s", nm);
                        ut->pending_type[sa] = tc;
                    }
                } else {
                    // Direct `#` or `#0..#12` buffer channel!
                    if (sa < 2u) {
                        sa = 5u;
                    }
                    if ((r >> 34u) & 1u) {
                        raw_spec[0] = '#';
                        spec_len = 1u;
                    } else {
                        spec_len = (size_t)snprintf((char*)raw_spec, sizeof(raw_spec), "#%u",
                                                    (unsigned int)((r >> 36u) % 13u));
                    }
                }

                snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u u=%u OPEN sa=%u '%.*s'", shard,
                         shard_seed, sess, step_idx, u, sa, (int)spec_len, (const char*)raw_spec);
                const bool drain_now = ((r >> 50u) & 1u) != 0u;
                dos_step_t s1 = {
                    .op = DOS_STEP_LISTEN_BEGIN, .unit_mask = (uint8_t)(1u << u), .sa = sa, .is_open = true};
                dos_step_t s2 = {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = spec_len};
                memcpy(s2.bytes, raw_spec, spec_len);
                dos_step_t s3 = {.op = DOS_STEP_UNLISTEN, .drain_immediately = drain_now};
                dos_cluster_step(&soak_cluster, &s1, ctx);
                dos_cluster_step(&soak_cluster, &s2, ctx);
                dos_cluster_step(&soak_cluster, &s3, ctx);
                tracker_sync_unit(&soak_cluster, u, ut);

            } else if (bucket < 38u) {
                // === 2. STREAM `PUT` BYTES ON OPEN WRITABLE / REL / `#` CHANNELS ===
                uint8_t sa = DOS_UNUSED;
                for (uint8_t probe = 0u; probe < 15u; ++probe) {
                    const uint8_t cand = (uint8_t)(((r >> 20u) + probe) % 15u);
                    if (ut->ch_kind[cand] == SOAK_CH_SEQ_W || ut->ch_kind[cand] == SOAK_CH_REL ||
                        ut->ch_kind[cand] == SOAK_CH_DIRECT) {
                        sa = cand;
                        break;
                    }
                }
                if (sa == DOS_UNUSED || ((r >> 26u) % 12u) == 0u) {
                    // Unopened `SA 1` `SAVE` byte-sink or unopened `SA` rejection!
                    sa = ((r >> 28u) & 1u) ? 1u : (uint8_t)(2u + ((r >> 30u) % 13u));
                }

                if (sa < 15u && ut->ch_kind[sa] == SOAK_CH_REL) {
                    const uint8_t rs = ut->ch_rs[sa] == 0u ? 17u : ut->ch_rs[sa];
                    if (((r >> 32u) % 3u) != 0u) {
                        // Precede `PUT` with binary `P` (`RECORD`) positioning!
                        uint16_t rec_num = 1u + (uint16_t)((r >> 36u) % (ut->ch_max_rec[sa] + 4u));
                        const unsigned int jump_kind = (unsigned int)((r >> 44u) % 16u);
                        if (jump_kind == 0u) {
                            rec_num = (uint16_t)(ut->ch_max_rec[sa] + 14u); // > 4-block sliced `ADDREL`!
                        } else if (jump_kind == 1u) {
                            rec_num = 128u; // Side-sector 1 boundary!
                        } else if (jump_kind == 2u && model == DOS_MODEL_8250) {
                            rec_num = 724u; // 8250 super-side-sector group 1!
                        } else if (jump_kind == 3u && rs == 17u) {
                            rec_num = 1793u; // Record spanning a side-sector boundary.
                        } else if (jump_kind == 4u && rs == 17u && model == DOS_MODEL_8250) {
                            rec_num = 10758u; // Record spanning a super-side-group boundary.
                        } else if (jump_kind == 5u && rs == 254u) {
                            rec_num = model == DOS_MODEL_8250 ? 841u : 241u; // Next REL254 side sector.
                        }
                        const uint8_t pos_off =
                            ((r >> 48u) % 10u) == 0u ? (uint8_t)(rs + 2u) : (uint8_t)(1u + ((r >> 50u) % rs));
                        const uint8_t p_sa = ((r >> 52u) % 16u) == 0u   ? 15u
                                             : ((r >> 52u) % 16u) == 1u ? (uint8_t)(sa | 0x20u)
                                                                        : sa;
                        const uint8_t p_cmd[6] = {'P',     p_sa,  (uint8_t)rec_num, (uint8_t)(rec_num >> 8u),
                                                  pos_off, DOS_CR};
                        const size_t p_len =
                            ((r >> 54u) % 8u) == 0u ? (2u + (size_t)((r >> 57u) % 3u)) : (((r >> 57u) & 1u) ? 6u : 5u);
                        snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u u=%u P sa=%u rec=%u",
                                 shard, shard_seed, sess, step_idx, u, sa, rec_num);
                        dos_cluster_cmd_bytes(&soak_cluster, u, p_cmd, p_len);
                        if (rec_num > ut->ch_max_rec[sa] && rec_num < 800u) {
                            ut->ch_max_rec[sa] = rec_num;
                        }
                    }

                    const unsigned int lkind = (unsigned int)((r >> 38u) % 5u);
                    size_t wlen = lkind == 0u   ? 1u
                                  : lkind == 1u ? (size_t)(rs / 2u + 1u)
                                  : lkind == 2u ? (size_t)(rs > 1u ? rs - 1u : 1u)
                                  : lkind == 3u ? (size_t)rs
                                                : (size_t)rs + 1u;
                    if (wlen > DOS_STEP_MAX_BYTES) {
                        wlen = DOS_STEP_MAX_BYTES;
                    }
                    snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u u=%u REL_PUT sa=%u n=%zu",
                             shard, shard_seed, sess, step_idx, u, sa, wlen);
                    dos_step_t b1 = {
                        .op = DOS_STEP_LISTEN_BEGIN, .unit_mask = (uint8_t)(1u << u), .sa = sa, .is_open = false};
                    dos_step_t b2 = {
                        .op = DOS_STEP_LISTEN_BYTES,
                        .end_eoi = ((r >> 42u) & 3u) != 0u,
                        .interleave_slices = (unsigned int)((r >> 44u) & 1u),
                        .len = wlen,
                    };
                    for (size_t i = 0u; i < wlen; ++i) {
                        b2.bytes[i] = (((r >> 46u) & 3u) == 0u && (i & 3u) == 2u)
                                          ? 0x00u
                                          : (uint8_t)(0x41u + ((i + (r >> 12u)) % 26u));
                    }
                    dos_step_t b3 = {.op = DOS_STEP_UNLISTEN, .drain_immediately = true};
                    dos_cluster_step(&soak_cluster, &b1, ctx);
                    dos_cluster_step(&soak_cluster, &b2, ctx);
                    dos_cluster_step(&soak_cluster, &b3, ctx);
                } else {
                    static const size_t seq_lens[] = {1u, 19u, 253u, 254u, 255u, 540u};
                    const size_t wlen = seq_lens[(r >> 32u) % count_of(seq_lens)];
                    snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u u=%u SEQ_PUT sa=%u n=%zu",
                             shard, shard_seed, sess, step_idx, u, sa, wlen);
                    dos_step_t b1 = {
                        .op = DOS_STEP_LISTEN_BEGIN, .unit_mask = (uint8_t)(1u << u), .sa = sa, .is_open = false};
                    dos_step_t b2 = {
                        .op = DOS_STEP_LISTEN_BYTES,
                        .end_eoi = ((r >> 40u) & 1u) != 0u,
                        .interleave_slices = (unsigned int)((r >> 42u) & 1u),
                        .len = wlen,
                    };
                    for (size_t i = 0u; i < wlen; ++i) {
                        b2.bytes[i] = (uint8_t)((r >> 24u) + i * 31u);
                    }
                    dos_step_t b3 = {.op = DOS_STEP_UNLISTEN, .drain_immediately = true};
                    dos_cluster_step(&soak_cluster, &b1, ctx);
                    dos_cluster_step(&soak_cluster, &b2, ctx);
                    dos_cluster_step(&soak_cluster, &b3, ctx);
                }
                tracker_sync_unit(&soak_cluster, u, ut);

            } else if (bucket < 56u) {
                // === 3. PULL `TALK` BURSTS (`dos_output_stage` + `dos_output_get`) ===
                uint8_t sa = 15u;
                if (((r >> 20u) % 5u) != 0u) {
                    for (uint8_t probe = 0u; probe < 15u; ++probe) {
                        const uint8_t cand = (uint8_t)(((r >> 24u) + probe) % 15u);
                        if (ut->ch_kind[cand] == SOAK_CH_SEQ_R || ut->ch_kind[cand] == SOAK_CH_DIR_R ||
                            ut->ch_kind[cand] == SOAK_CH_REL || ut->ch_kind[cand] == SOAK_CH_DIRECT) {
                            sa = cand;
                            break;
                        }
                    }
                }
                if (sa < 15u && ut->ch_kind[sa] == SOAK_CH_REL && ((r >> 29u) & 1u) != 0u) {
                    static const uint16_t probe_recs[4] = {1u, 130u, 260u, 730u};
                    const uint16_t rec_num = probe_recs[(r >> 30u) & 3u];
                    const uint8_t p_cmd[5] = {'P', sa, (uint8_t)rec_num, (uint8_t)(rec_num >> 8u), 1u};
                    dos_cluster_cmd_bytes(&soak_cluster, u, p_cmd, sizeof(p_cmd));
                }
                static const unsigned int caps[] = {0u, 1u, 2u, 7u, 19u, 64u, 64u};
                const unsigned int cap = caps[(r >> 30u) % count_of(caps)];
                const unsigned int clim = ((r >> 35u) & 1u) ? 0u : (1u + (unsigned int)((r >> 37u) % 11u));
                const uint8_t thrash =
                    ((r >> 42u) % 3u) == 0u ? (uint8_t)((u + 1u + ((r >> 45u) % 3u)) & 3u) : DOS_UNUSED;
                const unsigned int max_b = 1u + (unsigned int)((r >> 48u) % 320u);

                snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u u=%u TALK sa=%u cap=%u lim=%u",
                         shard, shard_seed, sess, step_idx, u, sa, cap, clim);
                const dos_step_t tk = {
                    .op = DOS_STEP_TALK_BURST,
                    .unit = u,
                    .sa = sa,
                    .max_bytes = max_b,
                    .stage_cap = cap,
                    .consume_limit = clim,
                    .thrash_peer_unit = thrash,
                    .stop_on_eoi = ((r >> 58u) & 1u) != 0u,
                };
                dos_cluster_step(&soak_cluster, &tk, ctx);
                tracker_sync_unit(&soak_cluster, u, ut);

            } else if (bucket < 66u) {
                // === 4. CLOSE CHANNELS (`SA 0..14` or `SA 15` `CLSALL`) ===
                uint8_t sa = 15u;
                if (((r >> 20u) % 4u) != 0u) {
                    for (uint8_t probe = 0u; probe < 15u; ++probe) {
                        const uint8_t cand = (uint8_t)(((r >> 24u) + probe) % 15u);
                        if (ut->ch_kind[cand] != SOAK_CH_CLOSED) {
                            sa = cand;
                            break;
                        }
                    }
                }
                if (sa == 15u) {
                    for (uint8_t k = 0u; k < 15u; ++k) {
                        if (ut->ch_kind[k] == SOAK_CH_SEQ_W && ut->pending_name[k][0] != '\0') {
                            tracker_record_file(&ut->drv[ut->ch_drv[k]], ut->pending_name[k], ut->pending_type[k], 0u,
                                                0u, false);
                        }
                    }
                    tracker_clear_channels(ut);
                } else if (ut->ch_kind[sa] == SOAK_CH_SEQ_W && ut->pending_name[sa][0] != '\0') {
                    tracker_record_file(&ut->drv[ut->ch_drv[sa]], ut->pending_name[sa], ut->pending_type[sa], 0u, 0u,
                                        false);
                }

                snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u u=%u CLOSE sa=%u", shard,
                         shard_seed, sess, step_idx, u, sa);
                const dos_step_t cl = {
                    .op = DOS_STEP_CLOSE,
                    .unit = u,
                    .unit_mask = (uint8_t)(1u << u),
                    .sa = sa,
                    .drain_immediately = ((r >> 30u) & 1u) != 0u,
                };
                dos_cluster_step(&soak_cluster, &cl, ctx);
                tracker_sync_unit(&soak_cluster, u, ut);

            } else if (bucket < 84u) {
                // === 5. VALID CHANNEL-15 DISK, BLOCK, AND USER COMMANDS ===
                char cmd[96] = {0};
                const unsigned int ckind = (unsigned int)((r >> 20u) % 12u);

                if (ckind <= 1u && dt->file_count > 0u) {
                    // `RENAME` an existing file (occasionally omitting the left drive digit `R:DST=d:SRC`).
                    const soak_file_entry_t* const src = &dt->files[(r >> 26u) % dt->file_count];
                    char dst_nm[16];
                    snprintf(dst_nm, sizeof(dst_nm), "RN%u_%02u", u, ++fresh_counter);
                    if (((r >> 34u) & 7u) == 0u) {
                        snprintf(cmd, sizeof(cmd), "R:%s=%u:%s", dst_nm, drv, src->name);
                    } else {
                        snprintf(cmd, sizeof(cmd), "R%u:%s=%u:%s", drv, dst_nm, drv, src->name);
                    }
                    if (dt->mounted && !dt->write_protected) {
                        const soak_file_entry_t copy_ent = *src;
                        tracker_remove_file(dt, src->name);
                        tracker_record_file(dt, dst_nm, copy_ent.type_ch, copy_ent.rel_rs, copy_ent.max_rec,
                                            copy_ent.unclosed);
                    }
                } else if (ckind <= 4u && dt->file_count > 0u) {
                    // `COPY` (single, multi-concat, self-concat, `C0=1`, or `C0:*=1:*`)!
                    const unsigned int sub = (unsigned int)((r >> 26u) % 6u);
                    const soak_file_entry_t* const f1 = &dt->files[(r >> 30u) % dt->file_count];
                    const soak_file_entry_t* const f2 = &dt->files[(r >> 36u) % dt->file_count];
                    if (sub <= 1u) {
                        char dst_nm[16];
                        snprintf(dst_nm, sizeof(dst_nm), "CP%u_%02u", u, ++fresh_counter);
                        const uint8_t dst_drv = ((r >> 46u) & 1u) != 0u ? drv : (uint8_t)(drv ^ 1u);
                        snprintf(cmd, sizeof(cmd), "C%u:%s=%u:%s", dst_drv, dst_nm, drv, f1->name);
                        if (ut->drv[dst_drv].mounted && !ut->drv[dst_drv].write_protected) {
                            tracker_record_file(&ut->drv[dst_drv], dst_nm, f1->type_ch, f1->rel_rs, f1->max_rec, false);
                        }
                    } else if (sub == 2u) {
                        // Self-concat `C:A=A,B`!
                        snprintf(cmd, sizeof(cmd), "C%u:%s=%u:%s,%u:%s", drv, f1->name, drv, f1->name, drv, f2->name);
                    } else if (sub == 3u && dt->file_count >= 3u) {
                        const soak_file_entry_t* const f3 = &dt->files[(r >> 42u) % dt->file_count];
                        char dst_nm[16];
                        snprintf(dst_nm, sizeof(dst_nm), "CT%u_%02u", u, ++fresh_counter);
                        snprintf(cmd, sizeof(cmd), "C%u:%s=%u:%s,%u:%s,%u:%s", drv, dst_nm, drv, f1->name, drv,
                                 f2->name, drv, f3->name);
                    } else if (sub == 4u) {
                        snprintf(cmd, sizeof(cmd), "C%u=%u", drv ^ 1u, drv);
                    } else {
                        snprintf(cmd, sizeof(cmd), "C%u:*=%u:*", drv ^ 1u, drv);
                    }
                } else if (ckind <= 6u) {
                    // `SCRATCH`!
                    if (dt->file_count > 0u && ((r >> 26u) & 1u) == 0u) {
                        const soak_file_entry_t* const f1 = &dt->files[(r >> 30u) % dt->file_count];
                        snprintf(cmd, sizeof(cmd), "S%u:%s", drv, f1->name);
                        if (strcmp(f1->name, "LOCKED") != 0) {
                            tracker_remove_file(dt, f1->name);
                        }
                    } else {
                        snprintf(cmd, sizeof(cmd), "S%u:S%u_*,%u:CP*", drv, u, drv ^ 1u);
                    }
                } else if (ckind == 7u) {
                    // `VALIDATE` (`V0` / `V1`) or `INITIALIZE` (`I` / `I0` / `I1`)!
                    if ((r >> 26u) & 1u) {
                        // Scratch corrupt zero-track `ZERO` first if present so `V0` walks deep chains too!
                        dos_cluster_cmd(&soak_cluster, u, "S0:ZERO");
                        snprintf(cmd, sizeof(cmd), "V%u", drv);
                    } else if (((r >> 28u) & 3u) == 0u) {
                        strcpy(cmd, "I");
                    } else if (((r >> 28u) & 3u) == 1u) {
                        snprintf(cmd, sizeof(cmd), "I%u:", drv);
                    } else {
                        snprintf(cmd, sizeof(cmd), "I%u", drv);
                    }
                } else if (ckind == 8u) {
                    // `NEW` (quick vs. full) or `DUPLICATE`!
                    const unsigned int nkind = (unsigned int)((r >> 26u) % 10u);
                    if (nkind == 0u && (model != DOS_MODEL_8250 || !did_8250_dup)) {
                        snprintf(cmd, sizeof(cmd), "D%u=%u", drv ^ 1u, drv);
                        if (model == DOS_MODEL_8250) {
                            did_8250_dup = true;
                        }
                        ut->drv[drv ^ 1u] = ut->drv[drv];
                    } else if (nkind <= 2u) {
                        snprintf(cmd, sizeof(cmd), "N%u:FULL%02u,F%u", drv, sess % 100u, u);
                        ut->drv[drv].file_count = 0u;
                    } else {
                        snprintf(cmd, sizeof(cmd), "N%u:QCK%02u", drv, step_idx % 100u);
                        ut->drv[drv].file_count = 0u;
                    }
                } else if (ckind <= 10u) {
                    // `B-R`, `B-W`, `B-P`, `B-A`, `B-F`, `U1`/`UA`, `U2`/`UB`!
                    uint8_t bsa = 5u;
                    for (uint8_t k = 2u; k < 15u; ++k) {
                        if (ut->ch_kind[k] == SOAK_CH_DIRECT || ut->ch_kind[k] == SOAK_CH_REL) {
                            bsa = k;
                            break;
                        }
                    }
                    const unsigned int bsub = (unsigned int)((r >> 26u) % 7u);
                    const unsigned int trk = 1u + (unsigned int)((r >> 32u) % 20u);
                    const unsigned int sec = (unsigned int)((r >> 38u) % 18u);
                    if (bsub == 0u) {
                        snprintf(cmd, sizeof(cmd), "B-R:%u,%u,%u,%u", bsa, drv, trk, sec);
                    } else if (bsub == 1u) {
                        const unsigned int wsec = ((r >> 44u) & 7u) == 0u ? 99u : sec;
                        snprintf(cmd, sizeof(cmd), "B-W:%u,%u,%u,%u", bsa, drv, trk, wsec);
                    } else if (bsub == 2u) {
                        const unsigned int bpos = (unsigned int)((r >> 44u) & 0xffu);
                        if (((r >> 52u) & 3u) == 0u) {
                            snprintf(cmd, sizeof(cmd), "B-P %u %u", bsa, bpos);
                        } else {
                            snprintf(cmd, sizeof(cmd), "B-P:%u,%u", bsa, bpos);
                        }
                    } else if (bsub == 3u) {
                        snprintf(cmd, sizeof(cmd), "B-A:%u,%u,%u", drv, trk, sec);
                    } else if (bsub == 4u) {
                        snprintf(cmd, sizeof(cmd), "B-F:%u,%u,%u", drv, trk, sec);
                    } else if (bsub == 5u) {
                        snprintf(cmd, sizeof(cmd), ((r >> 44u) & 1u) ? "U1:%u,%u,%u,%u" : "UA:%u,%u,%u,%u", bsa, drv,
                                 trk, sec);
                    } else {
                        snprintf(cmd, sizeof(cmd), ((r >> 44u) & 1u) ? "U2:%u,%u,%u,%u" : "UB:%u,%u,%u,%u", bsa, drv,
                                 trk, sec);
                    }
                } else {
                    // `U0`, `U9`/`UI`, `U:`/`UJ`, `U;`/`UK`!
                    static const char* const ucmds[] = {"U0", "U9", "UI", "U:", "UJ", "U;", "UK"};
                    strcpy(cmd, ucmds[(r >> 26u) % count_of(ucmds)]);
                    if (cmd[1] == '9' || cmd[1] == 'I' || cmd[1] == ':' || cmd[1] == 'J') {
                        tracker_clear_channels(ut);
                    }
                }

                if (cmd[0] == '\0') {
                    strcpy(cmd, "I0");
                }
                snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u u=%u CMD '%s'", shard,
                         shard_seed, sess, step_idx, u, cmd);
                const bool drain_now = ((r >> 52u) & 1u) != 0u;
                dos_step_t c1 = {
                    .op = DOS_STEP_LISTEN_BEGIN, .unit_mask = (uint8_t)(1u << u), .sa = 15u, .is_open = false};
                dos_step_t c2 = {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = strlen(cmd)};
                memcpy(c2.bytes, cmd, c2.len);
                dos_step_t c3 = {.op = DOS_STEP_UNLISTEN, .drain_immediately = drain_now};
                dos_cluster_step(&soak_cluster, &c1, ctx);
                dos_cluster_step(&soak_cluster, &c2, ctx);
                dos_cluster_step(&soak_cluster, &c3, ctx);
                tracker_sync_unit(&soak_cluster, u, ut);

            } else {
                // === 6. ADVERSARIAL / MEDIA / FAULT / MULTI-LISTENER / PROTOCOL EDGES (~16%) ===
                const unsigned int ekind = (unsigned int)((r >> 20u) % 10u);
                snprintf(ctx, sizeof(ctx), "shard=%u seed=0x%" PRIx64 " sess=%u step=%u u=%u EDGE %u", shard,
                         shard_seed, sess, step_idx, u, ekind);

                if (ekind <= 1u) {
                    // Arm a transient 1-shot read (`23`) or write (`25`) I/O fault on `(u, drv)`!
                    const bool is_rd = (ekind == 0u);
                    const dos_step_t flt = {
                        .op = DOS_STEP_ARM_FAULT,
                        .unit = u,
                        .drive = drv,
                        .fail_read_after = is_rd ? (unsigned int)((r >> 28u) % 3u) : 0u,
                        .fail_read_count = is_rd ? 1u : 0u,
                        .fail_write_after = !is_rd ? (unsigned int)((r >> 28u) % 2u) : 0u,
                        .fail_write_count = !is_rd ? 1u : 0u,
                    };
                    dos_cluster_step(&soak_cluster, &flt, ctx);
                } else if (ekind == 2u) {
                    // Toggle `write_protected` on `(u, drv)`!
                    const bool new_wp = !dt->write_protected;
                    const dos_step_t wp_st = {.op = DOS_STEP_SET_WP, .unit = u, .drive = drv, .flag = new_wp};
                    dos_cluster_step(&soak_cluster, &wp_st, ctx);
                    dt->write_protected = new_wp;
                    tracker_sync_unit(&soak_cluster, u, ut);
                } else if (ekind == 3u) {
                    // Unmount `(u, drv)` (or remount if already unmounted)!
                    if (dt->mounted) {
                        const dos_step_t um = {.op = DOS_STEP_UNMOUNT, .unit = u, .drive = drv};
                        dos_cluster_step(&soak_cluster, &um, ctx);
                        dt->mounted = false;
                        dt->file_count = 0u;
                    } else {
                        const dos_corpus_kind_t corp = (dos_corpus_kind_t)((r >> 28u) % DOS_CORPUS_COUNT);
                        const dos_step_t mnt = {
                            .op = DOS_STEP_MOUNT_CORPUS, .unit = u, .drive = drv, .corpus = corp, .flag = false};
                        dos_cluster_step(&soak_cluster, &mnt, ctx);
                        tracker_seed_corpus(dt, corp, drv, false);
                    }
                    tracker_sync_unit(&soak_cluster, u, ut);
                } else if (ekind == 4u) {
                    // `SWAP_DISK_ID` (`29,DISK ID MISMATCH` + DOS 2.7 `WPSW` `CLDCHN`)!
                    const dos_step_t sw = {
                        .op = DOS_STEP_SWAP_DISK_ID,
                        .unit = u,
                        .drive = drv,
                        .disk_id = {(uint8_t)('A' + ((r >> 28u) % 26u)), (uint8_t)('0' + ((r >> 34u) % 10u))},
                    };
                    dos_cluster_step(&soak_cluster, &sw, ctx);
                    tracker_sync_unit(&soak_cluster, u, ut);
                } else if (ekind == 5u) {
                    // Multi-listener `unit_mask` broadcast (`2..4` units simultaneously)!
                    const uint8_t mask = (uint8_t)(0x03u | ((r >> 28u) & 0x0fu));
                    for (uint8_t k = 0u; k < DOS_CLUSTER_UNITS; ++k) {
                        if ((mask & (1u << k)) != 0u && !dos_work_pending(&soak_cluster.units[k]) &&
                            !dos_stalled(&soak_cluster.units[k]) &&
                            (soak_cluster.units[k].lintab[0] != DOS_UNUSED && soak_cluster.units[k].dirlst != 0u)) {
                            const dos_step_t cd0 = {.op = DOS_STEP_CLOSE,
                                                    .unit = k,
                                                    .unit_mask = (uint8_t)(1u << k),
                                                    .sa = 0u,
                                                    .drain_immediately = true};
                            dos_cluster_step(&soak_cluster, &cd0, ctx);
                            tracker_sync_unit(&soak_cluster, k, &tracker[k]);
                        }
                    }
                    const dos_step_t ml1 = {
                        .op = DOS_STEP_LISTEN_BEGIN, .unit_mask = mask, .sa = 15u, .is_open = false};
                    const dos_step_t ml2 = {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = 2u, .bytes = "I0"};
                    const dos_step_t ml3 = {.op = DOS_STEP_UNLISTEN, .drain_immediately = false};
                    dos_cluster_step(&soak_cluster, &ml1, ctx);
                    dos_cluster_step(&soak_cluster, &ml2, ctx);
                    dos_cluster_step(&soak_cluster, &ml3, ctx);
                } else if (ekind == 6u) {
                    // Split multi-frame command OR mid-`OPEN` ATN reselection without `UNLISTEN`!
                    if ((r >> 28u) & 1u) {
                        const dos_step_t sp[] = {
                            {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = (uint8_t)(1u << u), .sa = 15u, .is_open = false},
                            {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = false, .len = 2u, .bytes = {'S', '0'}},
                            {.op = DOS_STEP_UNLISTEN, .drain_immediately = true},
                            {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = (uint8_t)(1u << u), .sa = 15u, .is_open = false},
                            {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = 5u, .bytes = ":NONE"},
                            {.op = DOS_STEP_UNLISTEN, .drain_immediately = true},
                        };
                        dos_cluster_run_steps(&soak_cluster, sp, count_of(sp), ctx);
                    } else {
                        const dos_step_t rs[] = {
                            {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = (uint8_t)(1u << u), .sa = 4u, .is_open = true},
                            {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = false, .len = 3u, .bytes = "0:P"},
                            {.op = DOS_STEP_TALK_BURST,
                             .unit = u,
                             .sa = 15u,
                             .max_bytes = 64u,
                             .stage_cap = 64u,
                             .stop_on_eoi = true},
                            {.op = DOS_STEP_CLOSE,
                             .unit = u,
                             .unit_mask = (uint8_t)(1u << u),
                             .sa = 4u,
                             .drain_immediately = true},
                        };
                        dos_cluster_run_steps(&soak_cluster, rs, count_of(rs), ctx);
                    }
                } else if (ekind == 7u) {
                    // Long commands, shifted CR, filename overflow, and invalid COPY or BLOCK commands.
                    const unsigned int psub = (unsigned int)((r >> 28u) % 14u);
                    if (psub <= 1u) {
                        uint8_t long_cmd[60];
                        memset(long_cmd, 'Q', sizeof(long_cmd));
                        memcpy(long_cmd, "S0:", 3u);
                        dos_cluster_cmd_bytes(&soak_cluster, u, long_cmd, psub == 0u ? 58u : 59u);
                    } else if (psub == 2u) {
                        const uint8_t scr[] = {'I', '0', 0x8du, 'J', 'U', 'N', 'K'};
                        dos_cluster_cmd_bytes(&soak_cluster, u, scr, sizeof(scr));
                    } else if (psub == 3u) {
                        dos_cluster_cmd(&soak_cluster, u, "C0:A,B,C,D=E,F\rX");
                    } else if (psub == 9u) {
                        dos_cluster_cmd(&soak_cluster, u, model == DOS_MODEL_4040 ? "C0=0" : "C0:*=0:*");
                    } else if (psub < 9u) {
                        static const char* const invalid_copy_pairs[] = {"C0", "C0=2", "C2=0", "C0=0", "C1=1"};
                        dos_cluster_cmd(&soak_cluster, u, invalid_copy_pairs[psub - 4u]);
                    } else {
                        static const char* const invalid_block[] = {"B", "B,X-R", "B-Q", "B-P:1,2,3,4,5"};
                        dos_cluster_cmd(&soak_cluster, u, invalid_block[psub - 10u]);
                    }
                } else if (ekind == 8u) {
                    // Raw `$A0` / `$00` filename bytes or `::` / `:::` prefixes!
                    if ((r >> 28u) & 1u) {
                        const uint8_t raw_nm[] = {'0', ':', 'R', 0xa0u, 0x00u, 'Z', ',', 'S', ',', 'W'};
                        dos_cluster_open_bytes(&soak_cluster, u, 6u, raw_nm, sizeof(raw_nm));
                        dos_cluster_close(&soak_cluster, u, 6u);
                    } else {
                        dos_cluster_cmd(&soak_cluster, u, "S:::NOPE");
                    }
                } else {
                    // `HOST_FINALIZE` (including transient close or flush failure and retry)!
                    quiesce_unit(&soak_cluster, u, ut, ctx);
                    bool can_finalize_clean = true;
                    for (uint8_t d = 0u; d < 2u; ++d) {
                        soak_cluster.c_disks[u][d].fail_read_count = 0u;
                        soak_cluster.c_disks[u][d].fail_write_count = 0u;
                        soak_cluster.oracles[u].disk[d].fail_read_count = 0u;
                        soak_cluster.oracles[u].disk[d].fail_write_count = 0u;
                        if (soak_cluster.c_disks[u][d].mounted && soak_cluster.c_disks[u][d].write_protected) {
                            const dos_step_t unw = {.op = DOS_STEP_SET_WP, .unit = u, .drive = d, .flag = false};
                            dos_cluster_step(&soak_cluster, &unw, ctx);
                            ut->drv[d].write_protected = false;
                        }
                        if (!soak_cluster.c_disks[u][d].mounted || (soak_cluster.units[u].slot_ref[d].identity != 0u &&
                                                                    soak_cluster.units[u].slot_ref[d].identity !=
                                                                        soak_cluster.bank.units[u].slots[d].identity)) {
                            can_finalize_clean = false;
                        }
                    }
                    if (can_finalize_clean) {
                        bool rel_bam_only = soak_cluster.units[u].rel_dir_bam_dirty == 1u &&
                                            soak_cluster.units[u].mdirty[0] != 0u &&
                                            soak_cluster.bank.units[u].slots[0].dirty;
                        for (uint8_t sa = 0u; sa < 15u; ++sa) {
                            if (dos_find_channel(&soak_cluster.units[u], sa) != DOS_UNUSED) {
                                rel_bam_only = false;
                            }
                        }
                        if (rel_bam_only && ((r >> 31u) & 1u) != 0u) {
                            if (((r >> 32u) & 1u) != 0u) {
                                soak_cluster.c_disks[u][0].fail_write_after = 0u;
                                soak_cluster.c_disks[u][0].fail_write_count = 1u;
                            } else {
                                soak_cluster.c_disks[u][0].flush_fail = true;
                            }
                            const dos_step_t ff = {.op = DOS_STEP_HOST_FINALIZE, .unit = u, .flag = true};
                            dos_cluster_step(&soak_cluster, &ff, ctx);
                            ck_assert_uint_ne(soak_cluster.units[u].rel_dir_bam_dirty & 1u, 0u);
                            soak_cluster.c_disks[u][0].fail_write_count = 0u;
                            soak_cluster.c_disks[u][0].flush_fail = false;
                        } else if ((r >> 28u) & 1u) {
                            // Open a fresh non-`@:` writer (`0:FT<u_step>,S,W`), trigger `flush_fail` rollback,
                            // and verify direct retry against retained sector writes (`ieee_drive.c` contract).
                            char fin_spec[32];
                            snprintf(fin_spec, sizeof(fin_spec), "0:FT%u_%02u,S,W", u, ++fresh_counter);
                            dos_cluster_open(&soak_cluster, u, 2u, fin_spec);
                            const uint8_t writer = dos_find_channel(&soak_cluster.units[u], 2u);
                            if (writer != DOS_UNUSED) {
                                dos_cluster_write(&soak_cluster, u, 2u, (const uint8_t*)"FIN", 3u, true);
                                const bool add_direct = ((r >> 29u) & 1u) != 0u &&
                                                        dos_find_channel(&soak_cluster.units[u], 3u) == DOS_UNUSED &&
                                                        soak_cluster.units[u].mdirty[0] == 0u;
                                if (add_direct) {
                                    dos_cluster_open(&soak_cluster, u, 3u, "#0");
                                }
                                const uint8_t direct = dos_find_channel(&soak_cluster.units[u], 3u);
                                const uint8_t filtyp = soak_cluster.units[u].filtyp[writer];
                                bool fail_close = !add_direct && ((r >> 30u) & 1u) != 0u &&
                                                  (soak_cluster.units[u].lintab[2] & 0x80u) != 0u &&
                                                  (soak_cluster.units[u].dir_published & (1u << writer)) != 0u &&
                                                  (filtyp & 1u) == 0u && ((filtyp >> 1u) & 0x07u) < DOS_RELTYP;
                                for (uint8_t sa = 3u; sa < 15u; ++sa) {
                                    if (dos_find_channel(&soak_cluster.units[u], sa) != DOS_UNUSED) {
                                        fail_close = false;
                                    }
                                }
                                if (fail_close) {
                                    soak_cluster.c_disks[u][0].fail_write_after = 0u;
                                    soak_cluster.c_disks[u][0].fail_write_count = 1u;
                                } else {
                                    soak_cluster.c_disks[u][0].flush_fail = true;
                                }
                                const dos_step_t ff = {.op = DOS_STEP_HOST_FINALIZE, .unit = u, .flag = true};
                                dos_cluster_step(&soak_cluster, &ff, ctx);
                                ck_assert_uint_ne(dos_find_channel(&soak_cluster.units[u], 2u), DOS_UNUSED);
                                if (add_direct && direct != DOS_UNUSED) {
                                    ck_assert_uint_eq(dos_find_channel(&soak_cluster.units[u], 3u), direct);
                                }
                                soak_cluster.c_disks[u][0].fail_write_count = 0u;
                                soak_cluster.c_disks[u][0].flush_fail = false;
                            }
                        }
                        const dos_step_t fok = {.op = DOS_STEP_HOST_FINALIZE, .unit = u, .flag = false};
                        dos_cluster_step(&soak_cluster, &fok, ctx);
                        tracker_clear_channels(ut);
                    }
                }
                tracker_sync_unit(&soak_cluster, u, ut);
            }
        }

        // End of session: drain all pending cooperative slices across all 4 units and assert full 4-unit parity!
        char end_ctx[96];
        snprintf(end_ctx, sizeof(end_ctx), "shard=%u seed=0x%" PRIx64 " sess=%u end_drain", shard, shard_seed, sess);
        const dos_step_t drain_all = {.op = DOS_STEP_WORK_SLICES, .max_bytes = 0u};
        dos_cluster_step(&soak_cluster, &drain_all, end_ctx);
        for (uint8_t u = 0u; u < DOS_CLUSTER_UNITS; ++u) {
            if (dos_stalled(&soak_cluster.units[u])) {
                const dos_step_t rst = {.op = DOS_STEP_RESET_STALLED, .unit = u, .unit_mask = (uint8_t)(1u << u)};
                dos_cluster_step(&soak_cluster, &rst, end_ctx);
            }
        }
        dos_cluster_assert_parity(&soak_cluster, end_ctx);
    }

    dos_cluster_cleanup(&soak_cluster);
}
END_TEST

/** Construct the state-aware 4-unit DOS differential fuzz/soak suite (`dos_soak`). */
Suite* dos_soak_suite(void) {
    Suite* const suite = suite_create("dos_soak");
    TCase* const tc = tcase_create("soak_4unit");
    const unsigned int timeout_s = (unsigned int)env_u64("ECONOPET_SOAK_TIMEOUT", 3600u, 1u, 604800u);
    tcase_set_timeout(tc, timeout_s);
    tcase_add_checked_fixture(tc, NULL, soak_teardown);
    tcase_add_test(tc, dos_soak_run);
    suite_add_tcase(suite, tc);
    return suite;
}
