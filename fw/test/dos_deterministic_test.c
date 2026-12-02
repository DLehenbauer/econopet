// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "dos_deterministic_test.h"

#include <stdio.h>
#include <string.h>

#include "dos_harness.h"
#include "ieee/dos_internal.h"
#include "test_support.h"

/** Shared cluster cleaned up automatically by Check's teardown fixture after every test. */
static dos_cluster_t c;

/** Free any mounted disk buffers in `c` at the end of each test case. */
static void det_teardown(void) { dos_cluster_cleanup(&c); }

/** Configure unit `0` for `model` and mount `corpus` read-write on both drives. */
static void setup_single_unit(dos_cluster_t* const cluster, const dos_model_t model, const dos_corpus_kind_t corpus) {
    dos_cluster_init(cluster);
    const dos_step_t steps[] = {
        {.op = DOS_STEP_CONFIG_UNIT, .unit = 0u, .model = model},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 0u, .corpus = corpus, .flag = false},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 1u, .corpus = corpus, .flag = false},
    };
    dos_cluster_run_steps(cluster, steps, count_of(steps), "setup_single_unit");
}

/** Host-only backing store for testing the synthetic physical-ID probe. */
typedef struct {
    bool fail;
    unsigned int reads;
} host_probe_storage_t;

/** Return a blank sector or inject a host read error before populating it. */
static bool host_probe_read(void* const context, const uint32_t offset, void* const output, const size_t length) {
    host_probe_storage_t* const storage = context;
    (void)offset;
    ++storage->reads;
    if (storage->fail) {
        return false;
    }
    memset(output, 0, length);
    return true;
}

/** Verify failed host ID probes do not poison the cache and successful retries resume the job. */
static void verify_host_probe_failure(const dos_model_t model, const diskimage_type_t type) {
    host_probe_storage_t storage = {0};
    dos_media_io_t io = {0};
    ck_assert(diskimage_open(&io.image, host_probe_read, &storage, diskimage_size(type)));
    dos_media_bank_t bank = {0};
    ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 0u, &io), DOS_MEDIA_OK);
    dos_media_ref_t ref;
    ck_assert_int_eq(dos_media_reference(&bank, 0u, 0u, &ref), DOS_MEDIA_OK);

    const uint8_t jobs[] = {DOS_JOB_SEEK, DOS_JOB_READ};
    for (size_t i = 0u; i < count_of(jobs); ++i) {
        dos_unit_t unit;
        dos_init(&unit, model, 0u);
        unit.hdr_ts[0][0] = 1u;
        dos_ctx_t ctx = {.unit = &unit, .media = &bank, .unit_index = 0u};
        storage.reads = 0u;
        storage.fail = true;
        ck_assert_uint_eq(dos_execute_controller_io(&ctx, jobs[i], 0u), DOS_CTL_CHECKSUM);
        ck_assert_uint_eq(ctx.sector_io_count, 1u);
        ck_assert_uint_eq(storage.reads, 1u);
        ck_assert_uint_eq(unit.media_id_gen[0], 0u);

        storage.fail = false;
        ck_assert_uint_eq(dos_execute_controller_io(&ctx, jobs[i], 0u), DOS_CTL_OK);
        ck_assert_uint_eq(unit.media_id_gen[0], ref.identity);
        ck_assert_uint_eq(storage.reads, jobs[i] == DOS_JOB_SEEK ? 2u : 3u);
    }
}

/** Verify standalone EconoPET host-policy exclusions (`'M'`, `'&'`, `B-E`, `U3..U8`/`UC..UH`) and `dos.h` helpers. */
static void verify_host_policy_exclusions(const dos_model_t model) {
    // EconoPET rejects 6502 RAM/code execution commands (`M-R`, `M-W`, `M-E`, `&`, `B-E`,
    // `U3..U8`, `UC..UH`) with `30,SYNTAX ERROR`. Test directly on `dos_unit_t` without `oracle`.
    static const char* const excluded_cmds[] = {
        "M-R\x00\x10\x01", "M-W\x00\x10\x01\xaa", "M-E\x00\x10", "&0:UTIL", "B-E:2,0,1,0", "U3", "U8", "UC", "UH", "UL",
    };

    dos_unit_t unit;
    memset(&unit, 0, sizeof(unit));
    dos_reset(&unit, model);

    // Exercise `dos_status` and `dos_find_channel` boundary checks on `dos_unit_t`.
    ck_assert_uint_eq(dos_find_channel(&unit, 15u), DOS_UNUSED);
    dos_status(&unit, model, DOS_STATUS_SYNTAX, 1u, 2u);
    uint8_t stat[64];
    bool eoi = false;
    const unsigned int slen = dos_status_stage(&unit, stat, sizeof(stat), &eoi);
    ck_assert_uint_gt(slen, 3u);
    ck_assert(eoi);
    ck_assert_mem_eq(stat, "30,", 3u);
    dos_status_get(&unit, model, slen);

    for (size_t i = 0u; i < count_of(excluded_cmds); ++i) {
        const size_t len = i == 0u ? 6u : i == 1u ? 7u : i == 2u ? 5u : strlen(excluded_cmds[i]);
        dos_input_address(&unit, NULL, model, 0x6fu, true);
        for (size_t b = 0u; b < len; ++b) {
            dos_input_put(&unit, (uint8_t)excluded_cmds[i][b], b + 1u == len);
        }
        ck_assert(dos_input_ready(&unit));
        dos_input_dispatch(&unit, NULL, 0u);
        const unsigned int n = dos_status_stage(&unit, stat, sizeof(stat), &eoi);
        ck_assert_uint_gt(n, 3u);
        // `&` is not in 4040 `CMDTBL` (`31,SYNTAX ERROR`), whereas DOS 2.7 rejects `&` with `30`.
        const char* const want_prefix = (i == 3u && model == DOS_MODEL_4040) ? "31," : "30,";
        ck_assert_mem_eq(stat, want_prefix, 3u);
        dos_status_get(&unit, model, n);
    }
}

/** Deterministic parser, command framing, split frames, ATN reselection, and host-policy tests. */
START_TEST(det_parser_and_policy) {
    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + _i);
    verify_host_policy_exclusions(model);

    setup_single_unit(&c, model, DOS_CORPUS_CLEAN);

    // 1. Power-on `73` banner read + auto-clear to `00, OK`.
    dos_cluster_expect_status_code(&c, 0u, 73u);
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // 2. Single-byte commands (`"I"`, `"\r"`), `CR` and `CR + X` stripping (`CMDSET`), and invalid verb (`31`).
    dos_cluster_cmd(&c, 0u, "I");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "\r");
    dos_cluster_expect_status_code(&c, 0u, 31u);
    dos_cluster_cmd(&c, 0u, "I0\r");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "I1\rQ");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "X0:INVALID");
    dos_cluster_expect_status_code(&c, 0u, 31u);

    // 3. Exact 58-byte command vs. 59-byte `32, SYNTAX ERROR` (`LONGLN`) and `$8D` shifted CR.
    char cmd58[60];
    memset(cmd58, 'A', sizeof(cmd58));
    memcpy(cmd58, "S0:", 3u);
    dos_cluster_cmd_bytes(&c, 0u, (const uint8_t*)cmd58, 58u);
    dos_cluster_expect_status_code(&c, 0u, 1u);
    dos_cluster_cmd_bytes(&c, 0u, (const uint8_t*)cmd58, 59u);
    dos_cluster_expect_status_code(&c, 0u, 32u);

    const uint8_t shifted_cr_cmd[] = {'I', '0', 0x8du, 'I', 'G', 'N', 'O', 'R', 'E'};
    dos_cluster_cmd_bytes(&c, 0u, shifted_cr_cmd, sizeof(shifted_cr_cmd));
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // 4. Structure-mask rejections (`30..34`), `::` / `:::` prefixes, and `> 5` filenames (`FILTBL+6 == FILTRK[0]`).
    dos_cluster_cmd(&c, 0u, "R0:NEW*=0:OLD");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    dos_cluster_cmd(&c, 0u, "R0:A,0:B=0:C");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    dos_cluster_cmd(&c, 0u, "R0:ONLYONE");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    dos_cluster_cmd(&c, 0u, "R0,A=B");
    dos_cluster_expect_status_code(&c, 0u, 34u);
    dos_cluster_cmd(&c, 0u, "RNO_COLON");
    dos_cluster_expect_status_code(&c, 0u, 34u);
    dos_cluster_cmd(&c, 0u, "S0:A=0:B");
    dos_cluster_expect_status_code(&c, 0u, 1u);
    dos_cluster_cmd(&c, 0u, "N0:A=0:B");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    dos_cluster_cmd(&c, 0u, "N0:WILD*");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    dos_cluster_cmd(&c, 0u, "C0:WILD*=0:SRC");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    dos_cluster_cmd(&c, 0u, "C0:DST=0:WILD*");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    dos_cluster_cmd(&c, 0u, "C0:A,0:B,0:C,0:D=0:E,0:F");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    // BLOCK rejects a missing dash, a comma before it, and an unknown subcommand.
    dos_cluster_cmd(&c, 0u, "B");
    dos_cluster_expect_status_code(&c, 0u, 31u);
    dos_cluster_cmd(&c, 0u, "B,X-R");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    dos_cluster_cmd(&c, 0u, "B-Q");
    dos_cluster_expect_status_code(&c, 0u, 31u);
    dos_cluster_cmd(&c, 0u, "B-P:1,2,3,4,5");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    // PRSEQ rejects a missing '=', invalid source or destination, and equal drives.
    static const char* const invalid_copy_pairs[] = {"C0", "C0=2", "C2=0", "C0=0"};
    for (size_t i = 0u; i < count_of(invalid_copy_pairs); ++i) {
        dos_cluster_cmd(&c, 0u, invalid_copy_pairs[i]);
        dos_cluster_expect_status_code(&c, 0u, 30u);
    }
    if (model != DOS_MODEL_4040) {
        dos_cluster_cmd(&c, 0u, "C0:*=0:*");
        dos_cluster_expect_status_code(&c, 0u, 30u);
    }
    dos_cluster_cmd(&c, 0u, "S::FOO");
    dos_cluster_cmd(&c, 0u, "S:::FOO");

    // 5. 16/17-char truncation, raw `$A0` and `$00` bytes in `OPEN`, and comma before colon (`30`).
    dos_cluster_open(&c, 0u, 2u, "0,BAD:NAME,S,W");
    dos_cluster_expect_status_code(&c, 0u, 30u);

    dos_cluster_open(&c, 0u, 2u, "0:ABCDEFGHIJKLMNOPQ,S,W");
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"17CHAR", 6u, true);
    dos_cluster_close(&c, 0u, 2u);
    dos_cluster_open(&c, 0u, 2u, "0:ABCDEFGHIJKLMNOP,S,R");
    uint8_t rbuf[16];
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 2u, rbuf, sizeof(rbuf), 64u, true), 6u);
    ck_assert_mem_eq(rbuf, "17CHAR", 6u);
    dos_cluster_close(&c, 0u, 2u);

    const uint8_t nul_open[] = {'0', ':', 'N', 0x00u, 'X', ',', 'S', ',', 'W'};
    dos_cluster_open_bytes(&c, 0u, 2u, nul_open, sizeof(nul_open));
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"OK", 2u, true);
    dos_cluster_close(&c, 0u, 2u);

    // 6. Split multi-frame command (non-EOI + `UNLISTEN` + EOI) and mid-`OPEN` ATN reselection without `UNLISTEN`.
    const dos_step_t split_and_reselect[] = {
        {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 1u, .sa = 15u, .is_open = false},
        {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = false, .len = 1u, .bytes = {'I'}},
        {.op = DOS_STEP_UNLISTEN, .drain_immediately = true},
        {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 1u, .sa = 15u, .is_open = false},
        {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = 1u, .bytes = {'0'}},
        {.op = DOS_STEP_UNLISTEN, .drain_immediately = true},
        // Begin `OPEN 3` without EOI, then immediately reselect `TALK 15` without `UNLISTEN`.
        {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 1u, .sa = 3u, .is_open = true},
        {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = false, .len = 3u, .bytes = {'0', ':', 'Z'}},
        {.op = DOS_STEP_TALK_BURST, .unit = 0u, .sa = 15u, .max_bytes = 64u, .stage_cap = 64u, .stop_on_eoi = true},
        // Reset partial `CBPTR` cleanly via `CLOSE 3`.
        {.op = DOS_STEP_CLOSE, .unit = 0u, .unit_mask = 1u, .sa = 3u, .drain_immediately = true},
    };
    dos_cluster_run_steps(&c, split_and_reselect, count_of(split_and_reselect), "split_and_reselect");

    dos_cluster_cleanup(&c);
}
END_TEST

/** Deterministic `SA 0..14` channel exhaustion, `LOAD "*"`, `#` direct buffers, `B-*`, and `U*` tests. */
START_TEST(det_channels_and_blocks) {
    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + _i);
    setup_single_unit(&c, model, DOS_CORPUS_RICH_DIR);

    // 1. Unopened `SA 0` `LOAD` (empty), unopened `SA 1` `SAVE` byte-sink (`LSN25`), and `LOAD "*"` before/after `PRG`.
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 0u, NULL, 16u, 8u, true), 0u);
    dos_cluster_write(&c, 0u, 1u, (const uint8_t*)"DISCARDED", 9u, true);

    // `LOAD "*"` before any `PRG` was accessed (`PRGTRK == 0` -> `OP0415` loads first `PRG` on drive 0).
    dos_cluster_open(&c, 0u, 0u, "*");
    uint8_t buf[512];
    ck_assert_uint_gt(dos_cluster_read(&c, 0u, 0u, buf, sizeof(buf), 16u, true), 0u);
    dos_cluster_close(&c, 0u, 0u);

    // Open a specific `PRG` (`0:LOCKED,P,R`) to latch `PRGTRK`/`PRGSEC`(/`PRGDRV`), close, then `LOAD "*"`!
    dos_cluster_open(&c, 0u, 0u, "0:LOCKED,P,R");
    // Host finalization discards a staged snapshot without consuming the reader.
    uint8_t staged[16];
    bool staged_eoi = false;
    dos_source_t staged_source = {0};
    ck_assert_uint_eq(dos_output_stage(&c.units[0], &c.bank, 0u, staged, sizeof(staged), &staged_eoi, &staged_source),
                      sizeof(staged));
    ck_assert(!staged_eoi);
    ck_assert(dos_finalize(&c.units[0], &c.bank));
    const size_t locked_len = dos_cluster_read(&c, 0u, 0u, buf, sizeof(buf), 64u, true);
    ck_assert_uint_eq(locked_len, 32u);
    ck_assert_mem_eq(buf, staged, sizeof(staged));
    dos_cluster_close(&c, 0u, 0u);

    dos_cluster_open(&c, 0u, 0u, "*");
    uint8_t reload_buf[64];
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 0u, reload_buf, sizeof(reload_buf), 7u, true), 32u);
    ck_assert_mem_eq(buf, reload_buf, 32u);
    dos_cluster_close(&c, 0u, 0u);

    // 2. Open across high `SA 8..14`: 5 double-buffered readers use 10 buffers, so a 6th 2-buffer reader
    // exhausts `BUFUSE` during `OPNRCH` (`70,NO CHANNEL`); opening `#` on `SA 13` takes the 6th `LINUSE` slot (`00`),
    // and `#` on `SA 14` then exhausts `LINUSE == 0` (`70,NO CHANNEL`)!
    static const uint8_t high_sas[7] = {8u, 9u, 10u, 11u, 12u, 13u, 14u};
    for (unsigned int i = 0u; i < 5u; ++i) {
        char spec[24];
        snprintf(spec, sizeof(spec), "0:F%02u,S,R", i * 3u);
        dos_cluster_open(&c, 0u, high_sas[i], spec);
        dos_cluster_expect_status_code(&c, 0u, 0u);
    }
    dos_cluster_open(&c, 0u, high_sas[5], "0:MULTI,S,R");
    dos_cluster_expect_status_code(&c, 0u, 70u);
    dos_cluster_open(&c, 0u, high_sas[5], "#");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_open(&c, 0u, high_sas[6], "#");
    dos_cluster_expect_status_code(&c, 0u, 70u);
    dos_cluster_close(&c, 0u, 15u);

    // Open `#0` (`00`), `#4` (`00`), duplicate `#04` (`70` already busy!), `#11` (`00`), and `#12` (`70`).
    dos_cluster_open(&c, 0u, 2u, "#0");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_open(&c, 0u, 3u, "#4");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_open(&c, 0u, 5u, "#04");
    dos_cluster_expect_status_code(&c, 0u, 70u);
    dos_cluster_open(&c, 0u, 4u, "#11");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_open(&c, 0u, 6u, "#12");
    dos_cluster_expect_status_code(&c, 0u, 70u);
    dos_cluster_close(&c, 0u, 15u);

    // 3. Direct `#`, `B-A`, `B-F`, `B-P`, `B-W`/`B-R` (including 1-byte `0` wrap & `66`), `U1`/`U2`/`UA`/`UB`.
    dos_cluster_cmd(&c, 0u, "B-P:5,10");
    dos_cluster_expect_status_code(&c, 0u, 70u);

    dos_cluster_open(&c, 0u, 5u, "#");
    dos_cluster_cmd(&c, 0u, "B-A:0,1,0");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "B-A:0,1,0");
    // Second `B-A:0,1,0` sees `(1, 0)` already allocated -> `65,NO BLOCK` reporting next free `(trk, sec)`!
    dos_cluster_expect_status_code(&c, 0u, 65u);
    dos_cluster_cmd(&c, 0u, "B-A:0,2,15");
    dos_cluster_cmd(&c, 0u, "B-F:0,2,15");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "B-A:0,2,15");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // Illegal track/sector (`66`) on `B-A`, `B-R`, and `U1` (note `B-P:5,250` leaves `t2 = 2` in `ASCHEX`
    // because `250` is the final token, so 1-digit `U1:5,...` reads `SA = 205 -> 70`, while `U1:005,...` shifts `t2`
    // out -> `66`!).
    dos_cluster_cmd(&c, 0u, "B-A:0,0,0");
    dos_cluster_expect_status_code(&c, 0u, 66u);
    dos_cluster_cmd(&c, 0u, "B-R:5,0,250,0");
    dos_cluster_expect_status_code(&c, 0u, 66u);
    dos_cluster_cmd(&c, 0u, "B-P:5,250");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "U1:,0,1,0");
    dos_cluster_expect_status_code(&c, 0u, 70u);
    dos_cluster_cmd(&c, 0u, "U1:5,0,1,99");
    dos_cluster_expect_status_code(&c, 0u, 66u);

    // `B-P` + 1-byte `B-W` (`LSTCHR = 1`) + `B-R` + `UA`/`UB` aliases.
    dos_cluster_cmd(&c, 0u, "B-P:5,1");
    dos_cluster_write(&c, 0u, 5u, (const uint8_t*)"Z", 1u, true);
    dos_cluster_cmd(&c, 0u, "B-W:5,0,2,15");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "B-R:5,0,2,15");
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 5u, buf, 16u, 1u, true), 1u);
    ck_assert_uint_eq(buf[0], 'Z');

    // `B-R` when byte 0 on disk is `0` (`LSTCHR = 0` wrap quirk!).
    uint8_t zero_hdr_sec[256];
    for (unsigned int i = 0u; i < 256u; ++i) {
        zero_hdr_sec[i] = (uint8_t)i;
    }
    dos_cluster_cmd(&c, 0u, "B-P:5,0");
    dos_cluster_write(&c, 0u, 5u, zero_hdr_sec, 256u, true);
    dos_cluster_cmd(&c, 0u, "UB:5,0,2,15");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "UA:5,0,2,15");
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 5u, buf, 300u, 64u, true), 256u);
    ck_assert_mem_eq(buf, zero_hdr_sec, 256u);
    dos_cluster_cmd(&c, 0u, "B-R:5,0,2,15");
    ck_assert_uint_gt(dos_cluster_read(&c, 0u, 5u, buf, 300u, 32u, true), 0u);
    dos_cluster_close(&c, 0u, 5u);

    // 4. `U0`, `U9`/`UI` warm reset, `U:`/`UJ` cold reset, `U;`/`UK`, and `stage_cap = 0` probe.
    dos_cluster_cmd(&c, 0u, "U0");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "UI");
    dos_cluster_expect_status_code(&c, 0u, 73u);
    dos_cluster_cmd(&c, 0u, "U9");
    dos_cluster_expect_status_code(&c, 0u, 73u);
    dos_cluster_cmd(&c, 0u, "UJ");
    dos_cluster_expect_status_code(&c, 0u, 73u);
    dos_cluster_cmd(&c, 0u, "U:");
    dos_cluster_expect_status_code(&c, 0u, 73u);
    dos_cluster_cmd(&c, 0u, "U;");
    dos_cluster_cmd(&c, 0u, "UK");

    const dos_step_t zero_stage = {.op = DOS_STEP_TALK_BURST, .unit = 0u, .sa = 15u, .max_bytes = 8u, .stage_cap = 0u};
    dos_cluster_step(&c, &zero_stage, "zero_stage_cap");

    dos_cluster_cleanup(&c);

    // The 4040 GETBUF exhaustion path changes BUFUSE differently and can allocate
    // reserved buffer 15. The C job tables cannot yet represent its ROM aliases.
    if (model == DOS_MODEL_4040) {
        return;
    }

    // Exhaust the buffer pool at each allocation stage while logical channels remain.
    setup_single_unit(&c, model, DOS_CORPUS_REL_COMPLEX);
    dos_cluster_open(&c, 0u, 2u, "0:REL1,L");
    dos_cluster_open(&c, 0u, 3u, "0:REL17,L");
    dos_cluster_open(&c, 0u, 4u, "1:PEERSEQ,S,R");
    dos_cluster_open(&c, 0u, 5u, "1:PEERSEQ,S,R");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_open(&c, 0u, 6u, "1:PEERSEQ,S,R");
    dos_cluster_expect_status_code(&c, 0u, 70u);
    dos_cluster_close(&c, 0u, 5u);
    dos_cluster_open(&c, 0u, 6u, "0:REL254,L");
    dos_cluster_expect_status_code(&c, 0u, 70u);
    dos_cluster_close(&c, 0u, 4u);
    dos_cluster_open(&c, 0u, 6u, "0:REL254,L");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_open(&c, 0u, 7u, "1:PEERSEQ,S,R");
    dos_cluster_expect_status_code(&c, 0u, 70u);
    // Closing a failed REL allocation also reaches unmodeled job-table aliases.
    const dos_step_t pressure_reset = {.op = DOS_STEP_CONFIG_UNIT, .unit = 0u, .model = model};
    dos_cluster_step(&c, &pressure_reset, "reset_after_buffer_exhaustion");
    dos_cluster_cleanup(&c);
}
END_TEST

/** Deterministic ordinary file modes (`R/W/A/M`), `@:` replace, `$` directories, `ADDFIL`, and `72,DISK FULL`. */
START_TEST(det_files_and_dirs) {
    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + _i);
    setup_single_unit(&c, model, DOS_CORPUS_RICH_DIR);

    // 1. Read `$`, `$0`, `$1`, `$0:F*=S`, `$1:*=P`, and raw `SA != 0` `"$0"` across 5 directory sectors.
    uint8_t dir_out[4096];
    dos_cluster_open(&c, 0u, 0u, "$0");
    ck_assert_uint_gt(dos_cluster_read(&c, 0u, 0u, dir_out, sizeof(dir_out), 64u, true), 512u);
    dos_cluster_close(&c, 0u, 0u);

    dos_cluster_open(&c, 0u, 0u, "$0:F2*=P");
    ck_assert_uint_gt(dos_cluster_read(&c, 0u, 0u, dir_out, sizeof(dir_out), 19u, true), 32u);
    dos_cluster_close(&c, 0u, 0u);

    dos_cluster_open(&c, 0u, 0u, "$");
    ck_assert_uint_gt(dos_cluster_read(&c, 0u, 0u, dir_out, sizeof(dir_out), 64u, true), 512u);
    dos_cluster_close(&c, 0u, 0u);

    dos_cluster_open(&c, 0u, 4u, "$1");
    ck_assert_uint_gt(dos_cluster_read(&c, 0u, 4u, dir_out, sizeof(dir_out), 64u, true), 200u);
    dos_cluster_close(&c, 0u, 4u);

    // 2. Unclosed `SPLAT` (`*SEQ`): `OPEN ,R` -> `60,WRITE FILE OPEN`, `OPEN ,M` succeeds,
    // and `@0:SPLAT,S,W` cleans the splat entry via `DELDIR` and opens a fresh writer (`00, OK`)!
    dos_cluster_open(&c, 0u, 2u, "0:SPLAT,S,R");
    dos_cluster_expect_status_code(&c, 0u, 60u);

    dos_cluster_open(&c, 0u, 2u, "0:SPLAT,S,M");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 2u, dir_out, 64u, 8u, true), 32u);
    dos_cluster_close(&c, 0u, 2u);

    // Re-create an unclosed writer via `OPEN` + `U9` warm reset, then replace it via `@:` (`DELDIR` path)!
    dos_cluster_open(&c, 0u, 2u, "0:NEWSPLAT,S,W");
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"PART", 4u, true);
    dos_cluster_cmd(&c, 0u, "U9");
    dos_cluster_open(&c, 0u, 2u, "@0:NEWSPLAT,S,W");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"CLEAN", 5u, true);
    dos_cluster_close(&c, 0u, 2u);

    // 3. `APPEND` (`A`): 1-sector (`F00`), exact 254-byte full-sector (`LSTCHR = $FF` -> `dos_wrt0`), and `>4`-sector
    // `MULTI`!
    dos_cluster_open(&c, 0u, 2u, "0:F00,S,A");
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"TAIL", 4u, true);
    dos_cluster_close(&c, 0u, 2u);

    // Write exact 254 bytes (`BUFTAB` wraps to `2`, exercising `CLSWRT` `pnt == 2` backup + `APPEND` `next_off == 0`!).
    uint8_t exact254[254];
    memset(exact254, 'E', sizeof(exact254));
    dos_cluster_open(&c, 0u, 2u, "0:EX254,S,W");
    dos_cluster_write(&c, 0u, 2u, exact254, sizeof(exact254), true);
    dos_cluster_close(&c, 0u, 2u);
    dos_cluster_open(&c, 0u, 2u, "0:EX254,S,A");
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"+MORE", 5u, true);
    dos_cluster_close(&c, 0u, 2u);

    // Sliced `APPEND` across > 4 sectors (`MULTI` is 1,400 bytes = 6 sectors).
    dos_cluster_open(&c, 0u, 2u, "0:MULTI,S,A");
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"APPENDED!", 9u, true);
    dos_cluster_close(&c, 0u, 2u);

    // 4. `@:` replace: type mismatch (`64`), non-existent (`@0:BRANDNEW`), `>4`-sector single-SA `CLOSE 3` (`phase ==
    // 3`), and `>4`-sector `CLSALL` `CLOSE 15` (`phase == 4` with lower `SA 2` also open!).
    dos_cluster_open(&c, 0u, 2u, "@0:LOCKED,S,W");
    dos_cluster_expect_status_code(&c, 0u, 64u);

    dos_cluster_open(&c, 0u, 2u, "@0:BRANDNEW,U,W");
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"USRDATA", 7u, true);
    dos_cluster_close(&c, 0u, 2u);

    uint8_t big_rep[1500];
    memset(big_rep, 'R', sizeof(big_rep));
    dos_cluster_open(&c, 0u, 3u, "@0:MULTI,S,W");
    dos_cluster_write(&c, 0u, 3u, big_rep, sizeof(big_rep), true);
    dos_cluster_close(&c, 0u, 3u);
    dos_cluster_expect_status_code(&c, 0u, 0u);

    dos_cluster_open(&c, 0u, 2u, "0:F00,S,R");
    dos_cluster_open(&c, 0u, 6u, "@0:MULTI,S,W");
    dos_cluster_write(&c, 0u, 6u, (const uint8_t*)"REPLACED_BY_CLSALL", 18u, true);
    dos_cluster_close(&c, 0u, 15u);
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // `@:` on corrupt zero-track `ZERO` (`old_trk == 0`).
    dos_cluster_open(&c, 0u, 2u, "@0:ZERO,S,W");
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"FIXED", 5u, true);
    dos_cluster_close(&c, 0u, 2u);

    // 5. `ADDFIL` filling remaining deleted slot in sector 4 (`F28`) and then extending a 6th directory sector
    // (`NXDRBK`)!
    dos_cluster_open(&c, 0u, 2u, "0:FILLHOLE,S,W");
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"H", 1u, true);
    dos_cluster_close(&c, 0u, 2u);

    for (unsigned int k = 0u; k < 4u; ++k) {
        char extra[24];
        snprintf(extra, sizeof(extra), "0:EXTDIR%u,S,W", k);
        dos_cluster_open(&c, 0u, 2u, extra);
        dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"X", 1u, true);
        dos_cluster_close(&c, 0u, 2u);
        dos_cluster_expect_status_code(&c, 0u, 0u);
    }

    dos_cluster_cleanup(&c);

    // 6. `DOS_CORPUS_NEAR_FULL`: fill remaining ~18 blocks to hit `72,DISK FULL` + `B-A` full-disk `(0, 0)`.
    setup_single_unit(&c, model, DOS_CORPUS_NEAR_FULL);
    dos_cluster_open(&c, 0u, 2u, "0:EXHAUST,S,W");
    uint8_t chunk[640];
    memset(chunk, 0x5au, sizeof(chunk));
    for (unsigned int round = 0u; round < 12u; ++round) {
        dos_cluster_write(&c, 0u, 2u, chunk, sizeof(chunk), false);
    }
    dos_cluster_expect_status_code(&c, 0u, 72u);
    dos_cluster_cmd(&c, 0u, "B-A:0,1,0");
    dos_cluster_expect_status_code(&c, 0u, 65u);
    dos_cluster_cleanup(&c);
}
END_TEST

/** Deterministic `RENAME`, `SCRATCH`, `COPY`/`COPYALL`, `VALIDATE`, `NEW`, and `DUPLICATE` tests. */
START_TEST(det_bulk_commands) {
    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + _i);
    setup_single_unit(&c, model, DOS_CORPUS_RICH_DIR);

    // 1. `RENAME`: 5-sector sliced `LOOKUP`, cross-drive `RN10` collision check, missing `62`, existing `63`,
    // and `COPY` from unclosed `SPLAT` -> `60,WRITE FILE OPEN`.
    dos_cluster_cmd(&c, 0u, "R0:F31_REN=0:F31");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "R1:CROSS_DRV=0:F30");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "R0:NOPE=0:MISSING");
    dos_cluster_expect_status_code(&c, 0u, 62u);
    dos_cluster_cmd(&c, 0u, "R0:F00=0:F01");
    dos_cluster_expect_status_code(&c, 0u, 63u);

    dos_cluster_open(&c, 0u, 2u, "0:OPENWR,S,W");
    dos_cluster_open(&c, 0u, 3u, "0:OPENWR,S,R");
    dos_cluster_expect_status_code(&c, 0u, 60u);
    dos_cluster_close(&c, 0u, 2u);

    // 2. `COPY`: 4-source concat, self-concat (`DOS_SCAN_APPEND_CONCAT` on `MULTI`), `PRG` self-concat `64`,
    // `C1:*=0:F2*` sliced `CPYDTD`, and `C1=1` target-collision stall recovery!
    dos_cluster_cmd(&c, 0u, "C1:CAT4=0:F00,0:F03,0:F06,0:F09");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    dos_cluster_cmd(&c, 0u, "C0:LOCKED=0:LOCKED,0:F00");
    dos_cluster_expect_status_code(&c, 0u, 64u);

    dos_cluster_cmd(&c, 0u, "C0:MULTI=0:MULTI,0:F00");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    dos_cluster_cmd(&c, 0u, "C1:*=0:F2*");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // `C1=1` rejects same-drive `CPYDTD` with `30`.
    dos_cluster_cmd(&c, 0u, "C1=1");
    dos_cluster_expect_status_code(&c, 0u, 30u);

    // 3. `SCRATCH` across 5 directory sectors (`LOCKED` preserved) and `VALIDATE` (`SPLAT` cleaned).
    dos_cluster_cmd(&c, 0u, "S0:LOCKED,0:F1*,1:PEER1");
    dos_cluster_expect_status_code(&c, 0u, 1u);

    // Zero out `ZERO` deleted before `VALIDATE` so `V0` walks valid 5-sector chains cleanly.
    dos_cluster_cmd(&c, 0u, "S0:ZERO");
    dos_cluster_cmd(&c, 0u, "V0");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // 4. `NEW` (quick `N1:QUICK`, full `N1:FRESH,NW`), `DUPLICATE`, and `C1:*=0:*` target-collision stall!
    dos_cluster_cmd(&c, 0u, "N1:QUICK");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "N1:FRESH,NW");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    dos_cluster_cmd(&c, 0u, "D0=0");
    dos_cluster_expect_status_code(&c, 0u, 30u);
    if (model != DOS_MODEL_8250) {
        // Run full `D1=0` disk-to-disk `DUPLICATE` on 4040 (D64) and 8050 (D80, exercising DOS 2.7 `DUPLCT`).
        dos_cluster_cmd(&c, 0u, "D1=0");
        dos_cluster_expect_status_code(&c, 0u, 0u);
    }

    // Now that `SPLAT` and `ZERO` are gone, `C1:F00=0:F00` (if 8250) + `C1:*=0:*` hits `63` on 4040 and stalls on
    // DOS 2.7!
    if (model == DOS_MODEL_8250) {
        dos_cluster_cmd(&c, 0u, "C1:F00=0:F00");
        dos_cluster_expect_status_code(&c, 0u, 0u);
    }
    dos_cluster_cmd(&c, 0u, "C1:*=0:*");
    if (model == DOS_MODEL_4040) {
        dos_cluster_expect_status_code(&c, 0u, 63u);
    } else {
        ck_assert(dos_stalled(&c.units[0]));
        const dos_step_t recover = {.op = DOS_STEP_RESET_STALLED, .unit = 0u, .unit_mask = 1u};
        dos_cluster_step(&c, &recover, "recover_cpydtd_stall");
    }

    dos_cluster_cleanup(&c);

    // A full 17-sector directory forces LOOKUP and ADDFIL past the slice
    // boundary before the ROM's NXDRBK directory extension.
    setup_single_unit(&c, model, DOS_CORPUS_LONG_DIR);
    dos_cluster_bad_version_duplicate(&c, 0u);

    // A nonmatching directory filter must resume before emitting the listing.
    dos_cluster_open(&c, 0u, 0u, "$0:NO-MATCH*");
    uint8_t listing[128];
    ck_assert_uint_gt(dos_cluster_read(&c, 0u, 0u, listing, sizeof(listing), 64u, true), 0u);
    dos_cluster_close(&c, 0u, 0u);

    dos_cluster_open(&c, 0u, 2u, "0:NEW,S,W");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"YIELD", 5u, true);
    dos_cluster_close(&c, 0u, 2u);
    dos_cluster_open(&c, 0u, 2u, "0:NEW,S,R");
    uint8_t readback[8];
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 2u, readback, sizeof(readback), 8u, true), 5u);
    ck_assert_mem_eq(readback, "YIELD", 5u);
    dos_cluster_close(&c, 0u, 2u);

    // Finalize a replacement whose old chain needs multiple deletion slices.
    dos_cluster_open(&c, 0u, 2u, "@0:D135,S,W");
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"NEW", 3u, true);
    const uint8_t writer = dos_find_channel(&c.units[0], 2u);
    ck_assert_uint_ne(writer, DOS_UNUSED);
    const dos_step_t close_fault = {
        .op = DOS_STEP_ARM_FAULT, .unit = 0u, .drive = 0u, .fail_write_after = 0u, .fail_write_count = 1u};
    dos_cluster_step(&c, &close_fault, "arm_finalize_close_fault");
    const dos_step_t failed_finalize = {.op = DOS_STEP_HOST_FINALIZE, .unit = 0u, .flag = true};
    dos_cluster_step(&c, &failed_finalize, "finalize_close_fault");
    ck_assert_uint_eq(dos_find_channel(&c.units[0], 2u), writer);
    c.c_disks[0][0].fail_write_count = 0u;
    c.oracles[0].disk[0].fail_write_count = 0u;
    // Fail after the initial close slice has started deleting the old chain.
    c.c_disks[0][0].fail_read_after = DOS_SLICE_SECTORS;
    c.c_disks[0][0].fail_read_count = 1u;
    dos_cluster_step(&c, &failed_finalize, "finalize_close_resume_fault");
    ck_assert_uint_eq(c.c_disks[0][0].fail_read_count, 0u);
    ck_assert_uint_eq(dos_find_channel(&c.units[0], 2u), writer);
    const dos_step_t finalize_long = {.op = DOS_STEP_HOST_FINALIZE, .unit = 0u, .flag = false};
    dos_cluster_step(&c, &finalize_long, "finalize_long_replacement");

    // Exercise late-entry lookup and deleted-entry continuation on both drives.
    dos_cluster_cmd(&c, 0u, "R0:LATE=0:D135");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "C1:COPY=0:D063");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "C1:*=0:LATE");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "S0:LATE");
    dos_cluster_expect_status_code(&c, 0u, 1u);
    dos_cluster_cmd(&c, 0u, "V0");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cleanup(&c);

    // A REL directory extension leaves its BAM update for host finalization.
    setup_single_unit(&c, model, DOS_CORPUS_LONG_DIR);
    const uint8_t rel_extension[] = {'0', ':', 'E', 'X', 'T', 'R', 'E', 'L', ',', 'L', ',', 17u};
    dos_cluster_open_bytes(&c, 0u, 2u, rel_extension, sizeof(rel_extension));
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_close(&c, 0u, 2u);
    ck_assert_uint_ne(c.units[0].rel_dir_bam_dirty & 1u, 0u);
    c.c_disks[0][0].fail_write_after = 0u;
    c.c_disks[0][0].fail_write_count = 1u;
    dos_cluster_step(&c, &failed_finalize, "finalize_rel_bam_write_fault");
    ck_assert_uint_ne(c.units[0].rel_dir_bam_dirty & 1u, 0u);
    c.c_disks[0][0].fail_write_count = 0u;
    c.c_disks[0][0].flush_fail = true;
    dos_cluster_step(&c, &failed_finalize, "finalize_rel_bam_flush_fault");
    ck_assert_uint_ne(c.units[0].rel_dir_bam_dirty & 1u, 0u);
    c.c_disks[0][0].flush_fail = false;
    dos_cluster_step(&c, &finalize_long, "finalize_rel_bam_retry");
    dos_cluster_cleanup(&c);

    // CLSALL must resume both long replacement chains before returning.
    setup_single_unit(&c, model, DOS_CORPUS_LONG_DIR);
    dos_cluster_open(&c, 0u, 2u, "@0:D135,S,W");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"A", 1u, true);
    dos_cluster_open(&c, 0u, 3u, "@1:D135,S,W");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_write(&c, 0u, 3u, (const uint8_t*)"B", 1u, true);
    dos_cluster_close(&c, 0u, 15u);
    dos_cluster_expect_status_code(&c, 0u, 0u);
    for (unsigned int drive = 0u; drive < 2u; ++drive) {
        dos_cluster_open(&c, 0u, 2u, drive == 0u ? "0:D135,S,R" : "1:D135,S,R");
        // All three ROM profiles return these four bytes for this fixture.
        const uint8_t value = drive == 0u ? 'A' : 'B';
        const uint8_t expected[] = {value, 0u, 2u, value};
        ck_assert_uint_eq(dos_cluster_read(&c, 0u, 2u, readback, sizeof(readback), 8u, true), sizeof(expected));
        ck_assert_mem_eq(readback, expected, sizeof(expected));
        dos_cluster_close(&c, 0u, 2u);
    }
    dos_cluster_cleanup(&c);

    // A sliced replacement closed on SA 1 finishes through FREICH, not ENDCMD.
    setup_single_unit(&c, model, DOS_CORPUS_LONG_DIR);
    dos_cluster_open(&c, 0u, 1u, "@0:D135,S,W");
    dos_cluster_write(&c, 0u, 1u, (const uint8_t*)"C", 1u, true);
    dos_cluster_close(&c, 0u, 1u);
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_open(&c, 0u, 2u, "0:D135,S,R");
    const uint8_t expected_sa1[] = {'C', 0u, 2u, 'C'};
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 2u, readback, sizeof(readback), 8u, true), sizeof(expected_sa1));
    ck_assert_mem_eq(readback, expected_sa1, sizeof(expected_sa1));
    dos_cluster_close(&c, 0u, 2u);
    dos_cluster_cleanup(&c);

    // Validate a sparse directory whose final prefetched sector ends a slice.
    setup_single_unit(&c, model, DOS_CORPUS_SPARSE_DIR);
    dos_cluster_cmd(&c, 0u, "V0");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "V0");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cleanup(&c);

    // COPY resumes a directory lookup after the final sector was prefetched.
    setup_single_unit(&c, model, DOS_CORPUS_COPY_DIR);
    dos_cluster_cmd(&c, 0u, "C0:NEW=0:D000");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cleanup(&c);
}
END_TEST

/** Deterministic `REL` matrix (`RS = 0/1/17/254/255`, `RECORD`, `WRTREL`/`RDREL`, `NEWSS`, 8250 `SSS`, `CYEXT`,
 * `VALIDATE`). */
START_TEST(det_rel_matrix) {
    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + _i);
    setup_single_unit(&c, model, DOS_CORPUS_REL_COMPLEX);

    // The directory includes a 125-record REL file and, on 8250, a 730-record
    // super-side file, exercising both decimal-width cases in GETNAM.
    uint8_t listing[512];
    dos_cluster_open(&c, 0u, 0u, "$0");
    const size_t listing_len = dos_cluster_read(&c, 0u, 0u, listing, sizeof(listing), 64u, true);
    ck_assert_uint_gt(listing_len, 100u);
    dos_cluster_close(&c, 0u, 0u);

    // 1. `RS = 0` `NULBUF` stall parity + pre-stall disk parity + cold recovery.
    const uint8_t rs0_open[] = {'0', ':', 'Z', 'R', 'S', ',', 'L', ',', 0u};
    dos_cluster_open_bytes(&c, 0u, 2u, rs0_open, sizeof(rs0_open));
    ck_assert(dos_stalled(&c.units[0]));
    const dos_step_t reset_st = {.op = DOS_STEP_RESET_STALLED, .unit = 0u, .unit_mask = 1u};
    dos_cluster_step(&c, &reset_st, "recover_rs0_stall");

    // 2. Reopen existing `REL17` with omitted `RS`, matching `RS = 17`, wrong `RS = 9` (`50`), and non-REL as `,L`
    // (`64`).
    dos_cluster_open(&c, 0u, 2u, "1:PEERSEQ,L");
    dos_cluster_expect_status_code(&c, 0u, 64u);

    const uint8_t wrong_rs[] = {'0', ':', 'R', 'E', 'L', '1', '7', ',', 'L', ',', 9u};
    dos_cluster_open_bytes(&c, 0u, 2u, wrong_rs, sizeof(wrong_rs));
    dos_cluster_expect_status_code(&c, 0u, 50u);
    dos_cluster_close(&c, 0u, 2u);

    dos_cluster_open(&c, 0u, 2u, "0:REL17,L");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // 3. `RECORD` (`P`) arity & boundary cases: unopened SA (`70`), 2-byte, 3-byte, 4-byte, 5-byte, 6-byte+CR,
    // `pos > RS` (`51`), past-EOF (`50` on read, sliced `ADDREL` > 4 blocks on write!).
    const uint8_t p_unopen[] = {'P', 9u, 1u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_unopen, sizeof(p_unopen));
    dos_cluster_expect_status_code(&c, 0u, 70u);

    const uint8_t p_short2[] = {'P', 2u};
    dos_cluster_cmd_bytes(&c, 0u, p_short2, sizeof(p_short2));
    const uint8_t p_short3[] = {'P', 2u, 2u};
    dos_cluster_cmd_bytes(&c, 0u, p_short3, sizeof(p_short3));
    const uint8_t p_with_cr[] = {'P', 2u, 2u, 0u, 1u, 0x0du};
    dos_cluster_cmd_bytes(&c, 0u, p_with_cr, sizeof(p_with_cr));
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // Read record 2 (contains interior `$00` byte from corpus setup!).
    uint8_t rec_buf[300];
    ck_assert_uint_gt(dos_cluster_read(&c, 0u, 2u, rec_buf, 32u, 8u, true), 0u);

    const uint8_t p_ovf[] = {'P', 2u, 1u, 0u, 18u};
    dos_cluster_cmd_bytes(&c, 0u, p_ovf, sizeof(p_ovf));
    dos_cluster_expect_status_code(&c, 0u, 51u);

    // Position far past EOF (`record 95` -> `> 6` data blocks) -> `50,RECORD NOT PRESENT`, then write to trigger sliced
    // `ADDREL`!
    const uint8_t p_far[] = {'P', 2u, 95u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_far, sizeof(p_far));
    dos_cluster_expect_status_code(&c, 0u, 50u);
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"GROWN95", 7u, true);
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // Overflow write (`18` bytes into `RS = 17` -> `51,OVERFLOW IN RECORD`) and multi-record stream without
    // intermediate `P`!
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"0123456789ABCDEFGH", 18u, true);
    dos_cluster_expect_status_code(&c, 0u, 51u);
    const uint8_t p_r3[] = {'P', 2u, 3u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_r3, sizeof(p_r3));
    const uint8_t two_recs[] = {'A', 'B', 0x00u, 'C', 'D'};
    const dos_step_t multi_rec_steps[] = {
        {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 1u, .sa = 2u, .is_open = false},
        {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = 2u, .bytes = {'R', '3'}},
        {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = sizeof(two_recs), .bytes = {'A', 'B', 0x00u, 'C', 'D'}},
        {.op = DOS_STEP_UNLISTEN, .drain_immediately = true},
    };
    dos_cluster_run_steps(&c, multi_rec_steps, count_of(multi_rec_steps), "rel_multi_rec");
    dos_cluster_close(&c, 0u, 2u);

    // 4. `REL1`: read unwritten interior record `2` (`$FF` + EOI), then step off final record `254` into `RD05` (`50`).
    dos_cluster_open(&c, 0u, 3u, "0:REL1,L");
    const uint8_t p_rel1_r2[] = {'P', 3u, 2u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_rel1_r2, sizeof(p_rel1_r2));
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 3u, rec_buf, 8u, 1u, true), 1u);
    ck_assert_uint_eq(rec_buf[0], 0xffu);
    const uint8_t p_rel1_end[] = {'P', 3u, 254u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_rel1_end, sizeof(p_rel1_end));
    (void)dos_cluster_read(&c, 0u, 3u, rec_buf, 3u, 1u, false);
    dos_cluster_expect_status_code(&c, 0u, 50u);
    dos_cluster_close(&c, 0u, 3u);

    // 5. `REL254` (`RS = 254`, multi-side-sector, plus group 1 on 8250):
    // Write records `1`, `2`, `3` sequentially (`NR == 0` wrap in `NXTREC`), then step `P` `1 -> 2`
    // (`POSBUF` `BHERE` alternate-buffer hit with non-terminal prefetch!), switch to record `125`
    // (and `730` on 8250), then `P` back to record `1` and `CLOSE` (`last_ss != ssnum` in `dos_ssend`!).
    dos_cluster_open(&c, 0u, 4u, "0:REL254,L");
    uint8_t full254[254];
    memset(full254, 'M', sizeof(full254));
    for (uint8_t r = 1u; r <= 3u; ++r) {
        const uint8_t pr[] = {'P', 4u, r, 0u, 1u};
        dos_cluster_cmd_bytes(&c, 0u, pr, sizeof(pr));
        dos_cluster_write(&c, 0u, 4u, full254, sizeof(full254), true);
    }
    const uint8_t pr1[] = {'P', 4u, 1u, 0u, 1u};
    const uint8_t pr2[] = {'P', 4u, 2u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, pr1, sizeof(pr1));
    dos_cluster_cmd_bytes(&c, 0u, pr2, sizeof(pr2));
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 4u, rec_buf, sizeof(rec_buf), 64u, true), 254u);

    if (model == DOS_MODEL_8250) {
        const uint8_t pr730[] = {'P', 4u, (uint8_t)(730u & 0xffu), (uint8_t)(730u >> 8u), 1u};
        dos_cluster_cmd_bytes(&c, 0u, pr730, sizeof(pr730));
        ck_assert_uint_gt(dos_cluster_read(&c, 0u, 4u, rec_buf, sizeof(rec_buf), 64u, true), 0u);
    }
    // Position back to record 1 (`ssnum == 0`) while `last_ss >= 1` (`REL254` has >= 125 records) and close!
    dos_cluster_cmd_bytes(&c, 0u, pr1, sizeof(pr1));
    dos_cluster_write(&c, 0u, 4u, (const uint8_t*)"DIRTY_REC1", 10u, true);
    dos_cluster_close(&c, 0u, 4u);

    // Grow beyond the next side-sector boundary using the already populated REL file.
    dos_cluster_open(&c, 0u, 4u, "0:REL254,L");
    const uint16_t next_side_record = model == DOS_MODEL_8250 ? 841u : 241u;
    const uint8_t next_side[] = {'P', 4u, (uint8_t)next_side_record, (uint8_t)(next_side_record >> 8u), 1u};
    dos_cluster_cmd_bytes(&c, 0u, next_side, sizeof(next_side));
    dos_cluster_expect_status_code(&c, 0u, 50u);
    dos_cluster_write(&c, 0u, 4u, (const uint8_t*)"G", 1u, true);
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_close(&c, 0u, 4u);

    // 6. `RS = 255` wrap creation, `COPY` of `REL17` (`CYEXT` on DOS 2.7), and `VALIDATE` of `DOS_CORPUS_REL_COMPLEX`!
    const uint8_t rs255_open[] = {'1', ':', 'R', '2', '5', '5', ',', 'L', ',', 255u};
    dos_cluster_open_bytes(&c, 0u, 2u, rs255_open, sizeof(rs255_open));
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"WRAP255", 7u, true);
    dos_cluster_close(&c, 0u, 2u);

    dos_cluster_cmd(&c, 0u, "C1:REL17CPY=0:REL17");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "V0");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    dos_cluster_cleanup(&c);

    // 7. `52,FILE TOO LARGE` on `DOS_CORPUS_CLEAN` (`ADDREL` preflight exceeds 720 side-sector limit on 4040
    // or exceeds total free disk blocks on 8050/8250).
    setup_single_unit(&c, model, DOS_CORPUS_CLEAN);

    // Record 15 at RS 17 starts at byte 240 and spans two data sectors.
    const uint8_t span_rel[] = {'0', ':', 'S', 'P', 'A', 'N', ',', 'L', ',', 17u};
    const uint8_t span_pos[] = {'P', 2u, 15u, 0u, 1u};
    const uint8_t span_data[] = "ABCDEFGHIJKLMNOPQ";
    dos_cluster_open_bytes(&c, 0u, 2u, span_rel, sizeof(span_rel));
    dos_cluster_cmd_bytes(&c, 0u, span_pos, sizeof(span_pos));
    dos_cluster_expect_status_code(&c, 0u, 50u);
    dos_cluster_write(&c, 0u, 2u, span_data, sizeof(span_data) - 1u, true);
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd_bytes(&c, 0u, span_pos, sizeof(span_pos));
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 2u, rec_buf, sizeof(rec_buf), 64u, true), sizeof(span_data) - 1u);
    ck_assert_mem_eq(rec_buf, span_data, sizeof(span_data) - 1u);

    // Extend by one more data sector for another straddling record.
    const uint8_t next_span_pos[] = {'P', 2u, 30u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, next_span_pos, sizeof(next_span_pos));
    dos_cluster_expect_status_code(&c, 0u, 50u);
    dos_cluster_write(&c, 0u, 2u, span_data, sizeof(span_data) - 1u, true);
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd_bytes(&c, 0u, next_span_pos, sizeof(next_span_pos));
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 2u, rec_buf, sizeof(rec_buf), 64u, true), sizeof(span_data) - 1u);
    ck_assert_mem_eq(rec_buf, span_data, sizeof(span_data) - 1u);

    // Record 1793 spans the last data block indexed by side sector 0.
    enum { SPAN_SIDE_RECORD = 1793 };
    const uint8_t side_pos[] = {'P', 2u, (uint8_t)SPAN_SIDE_RECORD, (uint8_t)(SPAN_SIDE_RECORD >> 8u), 1u};
    dos_cluster_cmd_bytes(&c, 0u, side_pos, sizeof(side_pos));
    dos_cluster_expect_status_code(&c, 0u, 50u);
    dos_cluster_write(&c, 0u, 2u, span_data, sizeof(span_data) - 1u, true);
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd_bytes(&c, 0u, side_pos, sizeof(side_pos));
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 2u, rec_buf, sizeof(rec_buf), 64u, true), sizeof(span_data) - 1u);
    ck_assert_mem_eq(rec_buf, span_data, sizeof(span_data) - 1u);

    if (model == DOS_MODEL_8250) {
        // Record 10758 spans the last data block indexed by super-side group 0.
        enum { SPAN_GROUP_RECORD = 10758 };
        const uint8_t group_pos[] = {'P', 2u, (uint8_t)SPAN_GROUP_RECORD, (uint8_t)(SPAN_GROUP_RECORD >> 8u), 1u};
        dos_cluster_cmd_bytes(&c, 0u, group_pos, sizeof(group_pos));
        dos_cluster_expect_status_code(&c, 0u, 50u);
        dos_cluster_write(&c, 0u, 2u, span_data, sizeof(span_data) - 1u, true);
        dos_cluster_expect_status_code(&c, 0u, 0u);
        dos_cluster_cmd_bytes(&c, 0u, group_pos, sizeof(group_pos));
        ck_assert_uint_eq(dos_cluster_read(&c, 0u, 2u, rec_buf, sizeof(rec_buf), 64u, true), sizeof(span_data) - 1u);
        ck_assert_mem_eq(rec_buf, span_data, sizeof(span_data) - 1u);
    }
    dos_cluster_close(&c, 0u, 2u);

    const uint8_t nf_rel[] = {'0', ':', 'T', 'O', 'O', 'B', 'I', 'G', ',', 'L', ',', 254u};
    dos_cluster_open_bytes(&c, 0u, 2u, nf_rel, sizeof(nf_rel));
    const uint16_t huge_rec = model == DOS_MODEL_4040 ? 800u : 5000u;
    const uint8_t p_huge[] = {'P', 2u, (uint8_t)(huge_rec & 0xffu), (uint8_t)(huge_rec >> 8u), 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_huge, sizeof(p_huge));
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"FAIL52", 6u, true);
    dos_cluster_expect_status_code(&c, 0u, 52u);
    dos_cluster_close(&c, 0u, 2u);
    dos_cluster_cleanup(&c);

    for (unsigned int damage = 0u; damage < 2u; ++damage) {
        // A damaged side-sector table or last-sector link fails SSEND.
        setup_single_unit(&c, model, DOS_CORPUS_REL_COMPLEX);
        dos_cluster_bad_rel_side(&c, 0u, damage != 0u);
        dos_cluster_cleanup(&c);
    }
}
END_TEST

/** Deterministic media states (`74`/`21`/`26`/`29`/`WPSW`), I/O faults (`23`/`25`), 4-unit concurrency, and
 * `dos_finalize`. */
START_TEST(det_media_faults_and_4unit) {
    // Raw image ID probing is host-only, so it has no corresponding ROM job fault.
    verify_host_probe_failure(DOS_MODEL_4040, diskimage_type_d64);
    verify_host_probe_failure(DOS_MODEL_8050, diskimage_type_d80);
    verify_host_probe_failure(DOS_MODEL_8250, diskimage_type_d82);
    dos_cluster_init(&c);

    // Configure heterogeneous 4-unit cluster: unit 0 = 4040, unit 1 = 8050, unit 2 = 8250, unit 3 = 8250.
    const dos_step_t init_steps[] = {
        {.op = DOS_STEP_CONFIG_UNIT, .unit = 0u, .model = DOS_MODEL_4040},
        {.op = DOS_STEP_CONFIG_UNIT, .unit = 1u, .model = DOS_MODEL_8050},
        {.op = DOS_STEP_CONFIG_UNIT, .unit = 2u, .model = DOS_MODEL_8250},
        {.op = DOS_STEP_CONFIG_UNIT, .unit = 3u, .model = DOS_MODEL_8250},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 0u, .corpus = DOS_CORPUS_RICH_DIR, .flag = false},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 1u, .corpus = DOS_CORPUS_RICH_DIR, .flag = false},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 1u, .drive = 0u, .corpus = DOS_CORPUS_RICH_DIR, .flag = false},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 1u, .drive = 1u, .corpus = DOS_CORPUS_RICH_DIR, .flag = false},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 2u, .drive = 0u, .corpus = DOS_CORPUS_REL_COMPLEX, .flag = false},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 2u, .drive = 1u, .corpus = DOS_CORPUS_CLEAN, .flag = false},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 3u, .drive = 0u, .corpus = DOS_CORPUS_RICH_DIR, .flag = false},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 3u, .drive = 1u, .corpus = DOS_CORPUS_CLEAN, .flag = false},
    };
    dos_cluster_run_steps(&c, init_steps, count_of(init_steps), "4unit_init");

    // 1. Unmounted drive (`21` on 4040 + `TOGDRV` default-drive fallback, `74` on DOS 2.7!).
    const dos_step_t unmount_steps[] = {
        {.op = DOS_STEP_UNMOUNT, .unit = 0u, .drive = 0u},
        {.op = DOS_STEP_UNMOUNT, .unit = 1u, .drive = 0u},
    };
    dos_cluster_run_steps(&c, unmount_steps, count_of(unmount_steps), "unmount_d0");

    // On 4040, `I0` hits `21,READ ERROR`, while default-drive `OPEN 2,"PEER1,S,R"` falls back to drive 1 (`TOGDRV`)!
    dos_cluster_cmd(&c, 0u, "I0");
    dos_cluster_expect_status_code(&c, 0u, 21u);
    dos_cluster_open(&c, 0u, 2u, "PEER1,S,R");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_close(&c, 0u, 2u);

    // On DOS 2.7 (`8050`), `I0` hits `21,READ ERROR`, explicit `0:` open hits `74,DRIVE NOT READY` (`OPTSCH`),
    // while default-drive `OPEN 2,"PEER1,S,R"` finds drive 1!
    dos_cluster_cmd(&c, 1u, "I0");
    dos_cluster_expect_status_code(&c, 1u, 21u);
    dos_cluster_open(&c, 1u, 2u, "0:F00,S,R");
    dos_cluster_expect_status_code(&c, 1u, 74u);
    dos_cluster_open(&c, 1u, 2u, "PEER1,S,R");
    dos_cluster_expect_status_code(&c, 1u, 0u);
    dos_cluster_close(&c, 1u, 2u);

    // Remount drive 0 on units 0 and 1.
    const dos_step_t remount_steps[] = {
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 0u, .corpus = DOS_CORPUS_RICH_DIR, .flag = false},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 1u, .drive = 0u, .corpus = DOS_CORPUS_RICH_DIR, .flag = false},
    };
    dos_cluster_run_steps(&c, remount_steps, count_of(remount_steps), "remount_d0");

    // 2. Write-protect (`26,WRITE PROTECT ON`) on `OPEN ,W`, `SCRATCH`, `NEW`, and `VALIDATE`.
    const dos_step_t wp_on[] = {
        {.op = DOS_STEP_SET_WP, .unit = 0u, .drive = 0u, .flag = true},
        {.op = DOS_STEP_SET_WP, .unit = 1u, .drive = 0u, .flag = true},
    };
    dos_cluster_run_steps(&c, wp_on, count_of(wp_on), "wp_on");
    dos_cluster_open(&c, 0u, 2u, "0:WPFAIL,S,W");
    dos_cluster_expect_status_code(&c, 0u, 26u);
    dos_cluster_cmd(&c, 1u, "S0:F00");
    dos_cluster_expect_status_code(&c, 1u, 26u);
    dos_cluster_cmd(&c, 1u, "N0:WPNEW,WW");
    dos_cluster_expect_status_code(&c, 1u, 26u);
    dos_cluster_cmd(&c, 1u, "V0");
    dos_cluster_expect_status_code(&c, 1u, 26u);

    const dos_step_t wp_off[] = {
        {.op = DOS_STEP_SET_WP, .unit = 0u, .drive = 0u, .flag = false},
        {.op = DOS_STEP_SET_WP, .unit = 1u, .drive = 0u, .flag = false},
    };
    dos_cluster_run_steps(&c, wp_off, count_of(wp_off), "wp_off");

    // 3. `SWAP_DISK_ID`: open readers on drive 0 and drive 1, swap drive 0's disk ID:
    // - On 4040 (unit 0): reading further sectors on open `MULTI` hits `29,DISK ID MISMATCH`!
    // - On 8050 (unit 1): next `IDLE` (`I1`) sees `WPSW[0] == 1` and closes drive 0's `SA 2` while keeping drive 1's
    // `SA 3` open!
    dos_cluster_open(&c, 0u, 2u, "0:MULTI,S,R");
    dos_cluster_open(&c, 1u, 2u, "0:MULTI,S,R");
    dos_cluster_open(&c, 1u, 3u, "1:PEER2,P,R");

    const dos_step_t swap_steps[] = {
        {.op = DOS_STEP_SWAP_DISK_ID, .unit = 0u, .drive = 0u, .disk_id = {'S', 'W'}},
        {.op = DOS_STEP_SWAP_DISK_ID, .unit = 1u, .drive = 0u, .disk_id = {'S', '2'}},
    };
    dos_cluster_run_steps(&c, swap_steps, count_of(swap_steps), "swap_id");

    uint8_t tmp[1600];
    (void)dos_cluster_read(&c, 0u, 2u, tmp, sizeof(tmp), 64u, true);
    dos_cluster_expect_status_code(&c, 0u, 29u);
    dos_cluster_close(&c, 0u, 2u);

    // DOS 2.7 idle `VIDLE` (`IDL1..IDL9`) already closed drive 0's `SA 2` immediately on swap without needing `"U0"`!
    ck_assert_uint_eq(dos_find_channel(&c.units[1], 2u), DOS_UNUSED);
    ck_assert_uint_ne(dos_find_channel(&c.units[1], 3u), DOS_UNUSED);
    // Toggling `SET_WP` on drive 1 also triggers `LWPT -> WPSW[1] = 1` + idle `CLDCHN` on `SA 3`!
    const dos_step_t wp_d1_cldchn = {.op = DOS_STEP_SET_WP, .unit = 1u, .drive = 1u, .flag = true};
    dos_cluster_step(&c, &wp_d1_cldchn, "wp_toggle_idle_cldchn");
    ck_assert_uint_eq(dos_find_channel(&c.units[1], 3u), DOS_UNUSED);
    const dos_step_t unwp_d1_cldchn = {.op = DOS_STEP_SET_WP, .unit = 1u, .drive = 1u, .flag = false};
    dos_cluster_step(&c, &unwp_d1_cldchn, "unwp_after_cldchn");

    // Verify commit-time media synchronization (`dos_output_get`) when the backing slot changes WITHOUT eager
    // synchronization:
    // - 4040 (unit 0): `dos_output_get` invalidates `tx_cache` while preserving `slot_ref[0]` (so even a same-ID
    //   replacement is caught), replays `GET` 200..263 into sector 3 with `ID_MISMATCH`, and unwinds with `29` +
    //   frees `SA 2` upon entering sector 3 while partner drive 1's `SA 3` retains all 290 unread bytes!
    // - 8050 (unit 1): `dos_output_get` (both on slot identity replacement and on a write-protect toggle) runs
    //   `CLDCHN` on drive 0, freeing `SA 2` and discarding `tx_cache` while partner drive 1's `SA 3` stays intact!
    for (uint8_t u_idx = 0u; u_idx < 2u; ++u_idx) {
        dos_cluster_open(&c, u_idx, 2u, "0:MULTI,S,R");
        dos_cluster_open(&c, u_idx, 3u, "1:PEER2,P,R");
        ck_assert_uint_eq(dos_cluster_read(&c, u_idx, 2u, tmp, 200u, 64u, false), 200u);
        uint8_t peer_head[10];
        ck_assert_uint_eq(dos_cluster_read(&c, u_idx, 3u, peer_head, sizeof(peer_head), 10u, false), 10u);

        uint8_t stg[64];
        bool seoi = false;
        dos_source_t ssrc = {0};
        // Stage bytes 200..263 (crossing sector 1->2 and prefetching sector 3 into `tx_cache.post_state`).
        ck_assert_uint_eq(dos_output_stage(&c.units[u_idx], &c.bank, 2u, stg, sizeof(stg), &seoi, &ssrc), 64u);
        const uint32_t pre_ep = c.units[u_idx].epoch;

        // Replace slot 0's `identity` directly WITHOUT changing the 2-byte disk ID and WITHOUT eager sync!
        // On 4040, preserving `slot_ref[0]` in `dos_sync_wpsw` ensures even a same-ID mount replacement fails with
        // `29`.
        c.bank.units[u_idx].slots[0].identity = ++c.bank.generation;
        ck_assert_uint_eq(c.units[u_idx].epoch, pre_ep);

        dos_output_get(&c.units[u_idx], &c.bank, c.models[u_idx], ssrc, 64u);
        ck_assert_uint_gt(c.units[u_idx].epoch, pre_ep);
        if (u_idx == 0u) {
            // On 4040, `dos_output_get` discarded `tx_cache.post_state` (which had prefetched sector 3 with `OK`
            // from the old disk) and replayed `GET` 200..263 against the new mount, latching `ID_MISMATCH` (`$0B`)
            // on sector 3's buffer. Advancing across byte 507->508 into sector 3 hits `WATJOB` -> `29` and frees `SA
            // 2`!
            size_t adv = 0u;
            while (adv < 256u && dos_find_channel(&c.units[0], 2u) != DOS_UNUSED) {
                const unsigned int n = dos_output_stage(&c.units[0], &c.bank, 2u, stg, sizeof(stg), &seoi, &ssrc);
                if (n == 0u) {
                    break;
                }
                dos_output_get(&c.units[0], &c.bank, c.models[0], ssrc, n);
                adv += n;
            }
            ck_assert_uint_eq(dos_find_channel(&c.units[0], 2u), DOS_UNUSED);
            uint8_t st29[64] = {0};
            bool eoi29 = false;
            (void)dos_status_stage(&c.units[0], st29, sizeof(st29) - 1u, &eoi29);
            ck_assert_ptr_nonnull(strstr((const char*)st29, "29, DISK ID MISMATCH"));
        } else {
            ck_assert_uint_eq(dos_find_channel(&c.units[u_idx], 2u), DOS_UNUSED);
            ck_assert_uint_eq(dos_output_stage(&c.units[u_idx], &c.bank, 2u, stg, sizeof(stg), &seoi, &ssrc), 0u);
        }

        // Partner drive 1's `SA 3` must remain open and retain all 290 remaining `0xBB + (10 + i) * 29` bytes!
        ck_assert_uint_ne(dos_find_channel(&c.units[u_idx], 3u), DOS_UNUSED);
        uint8_t peer_rest[320];
        bool peer_eoi = false;
        size_t peer_got = 0u;
        while (!peer_eoi) {
            dos_source_t psrc = {0};
            const unsigned int n =
                dos_output_stage(&c.units[u_idx], &c.bank, 3u, peer_rest + peer_got, 64u, &peer_eoi, &psrc);
            ck_assert_uint_gt(n, 0u);
            dos_output_get(&c.units[u_idx], &c.bank, c.models[u_idx], psrc, n);
            peer_got += n;
        }
        ck_assert_uint_eq(peer_got, 290u);
        for (size_t i = 0u; i < peer_got; ++i) {
            ck_assert_uint_eq(peer_rest[i], (uint8_t)(0xbbu + (10u + i) * 29u));
        }

        const dos_step_t re_u = {.op = DOS_STEP_CONFIG_UNIT, .unit = u_idx, .model = c.models[u_idx]};
        dos_cluster_step(&c, &re_u, "resync_after_mid_stage");
    }

    // Also verify `dos_output_get` commit-time sync on DOS 2.7 across an un-synced write-protect toggle!
    {
        dos_cluster_open(&c, 1u, 2u, "0:MULTI,S,R");
        dos_cluster_open(&c, 1u, 3u, "1:PEER2,P,R");
        const uint8_t ch1 = dos_find_channel(&c.units[1], 3u);
        ck_assert_uint_ne(ch1, DOS_UNUSED);
        uint8_t stg[64];
        bool seoi = false;
        dos_source_t ssrc = {0};
        ck_assert_uint_eq(dos_output_stage(&c.units[1], &c.bank, 2u, stg, sizeof(stg), &seoi, &ssrc), 64u);
        const uint32_t pre_ep = c.units[1].epoch;
        const diskimage_write_fn saved_wr = c.bank.units[1].slots[0].io.image.write;
        // Toggle write-protect directly on slot 0 without eager sync (`epoch` stays `pre_ep`).
        c.bank.units[1].slots[0].io.image.write = NULL;
        ck_assert_uint_eq(c.units[1].epoch, pre_ep);
        dos_output_get(&c.units[1], &c.bank, DOS_MODEL_8050, ssrc, 64u);
        ck_assert_uint_eq(dos_find_channel(&c.units[1], 2u), DOS_UNUSED);
        ck_assert_uint_eq(dos_find_channel(&c.units[1], 3u), ch1);
        ck_assert_uint_eq(dos_output_stage(&c.units[1], &c.bank, 3u, stg, 16u, &seoi, &ssrc), 16u);
        for (size_t i = 0u; i < 16u; ++i) {
            ck_assert_uint_eq(stg[i], (uint8_t)(0xbbu + i * 29u));
        }
        c.bank.units[1].slots[0].io.image.write = saved_wr;
        const dos_step_t re_u1 = {.op = DOS_STEP_CONFIG_UNIT, .unit = 1u, .model = DOS_MODEL_8050};
        dos_cluster_step(&c, &re_u1, "resync_after_wp_commit_sync");
    }

    // 4. Transient read (`23,READ ERROR`) and write (`25,WRITE ERROR`) faults across `OPEN`, `TALK` prefetch, `PUT`,
    // and `VALIDATE`!
    dos_cluster_cmd(&c, 0u, "I0");
    dos_cluster_cmd(&c, 1u, "I0");
    const dos_step_t rd_fault = {
        .op = DOS_STEP_ARM_FAULT, .unit = 1u, .drive = 0u, .fail_read_after = 1u, .fail_read_count = 1u};
    dos_cluster_step(&c, &rd_fault, "arm_read_fault_open");
    dos_cluster_open(&c, 1u, 2u, "0:MULTI,S,R");
    dos_cluster_expect_status_code(&c, 1u, 23u);

    // Deferred read fault during `TALK` double-buffer sector advance (`NXTBUF` / `STRDBL`), including abandoned
    // (`max_bytes = 0` after `dos_output_stage`) and partial (`stage_cap = 64, consume_limit = 7`) staged bursts!
    dos_cluster_open(&c, 1u, 2u, "0:MULTI,S,R");
    ck_assert_uint_eq(dos_cluster_read(&c, 1u, 2u, tmp, 200u, 64u, false), 200u);
    const dos_step_t rd_mid = {
        .op = DOS_STEP_ARM_FAULT, .unit = 1u, .drive = 0u, .fail_read_after = 0u, .fail_read_count = 1u};
    dos_cluster_step(&c, &rd_mid, "arm_read_fault_talk_transactional");
    // Abandoned speculative stage (`max_bytes = 0, stage_cap = 64` crosses byte 253->254 into sector 3, then abandons):
    const dos_step_t abandoned_talk_flt = {
        .op = DOS_STEP_TALK_BURST,
        .unit = 1u,
        .sa = 2u,
        .max_bytes = 0u,
        .stage_cap = 64u,
        .thrash_peer_unit = DOS_UNUSED,
        .stop_on_eoi = true,
    };
    dos_cluster_step(&c, &abandoned_talk_flt, "abandoned_talk_burst_preserves_fault");
    ck_assert_uint_eq(c.c_disks[1][0].fail_read_count, 1u);
    // Partial burst (`stage_cap = 64, consume_limit = 7` -> preview queues sector 3 fault, 7-byte get discards preview
    // and rolls fault back so subsequent `dos_cluster_read` hits `23,READ ERROR` in lockstep with the ROM oracle!):
    const dos_step_t partial_talk_flt = {
        .op = DOS_STEP_TALK_BURST,
        .unit = 1u,
        .sa = 2u,
        .max_bytes = 7u,
        .stage_cap = 64u,
        .consume_limit = 7u,
        .thrash_peer_unit = DOS_UNUSED,
        .stop_on_eoi = true,
    };
    dos_cluster_step(&c, &partial_talk_flt, "partial_talk_burst_preserves_fault");
    ck_assert_uint_eq(c.c_disks[1][0].fail_read_count, 1u);
    (void)dos_cluster_read(&c, 1u, 2u, tmp, sizeof(tmp), 64u, true);
    dos_cluster_expect_status_code(&c, 1u, 23u);
    dos_cluster_close(&c, 1u, 2u);

    // Read fault during `VALIDATE` (`erproc` `val_cmd` `INITDR` BAM recovery!).
    const dos_step_t rd_val = {
        .op = DOS_STEP_ARM_FAULT, .unit = 1u, .drive = 0u, .fail_read_after = 2u, .fail_read_count = 1u};
    dos_cluster_step(&c, &rd_val, "arm_read_fault_validate");
    dos_cluster_cmd(&c, 1u, "V0");
    dos_cluster_expect_status_code(&c, 1u, 23u);

    // Write fault (`25,WRITE ERROR`) during `CLOSE` (`CLSWRT`) on BOTH 4040 (`LSNACT -> LSNERR -> FRECHN`) and 8050!
    for (uint8_t u_idx = 0u; u_idx < 2u; ++u_idx) {
        dos_cluster_open(&c, u_idx, 2u, "0:WRERR,S,W");
        dos_cluster_write(&c, u_idx, 2u, (const uint8_t*)"DATA", 4u, true);
        const dos_step_t wr_fault = {
            .op = DOS_STEP_ARM_FAULT, .unit = u_idx, .drive = 0u, .fail_write_after = 0u, .fail_write_count = 1u};
        dos_cluster_step(&c, &wr_fault, "arm_write_fault_close");
        dos_cluster_close(&c, u_idx, 2u);
        dos_cluster_expect_status_code(&c, u_idx, 25u);
        ck_assert_uint_eq(c.units[u_idx].linuse, DOS_LINUSE_INIT);
        ck_assert_uint_eq(c.units[u_idx].bufuse, DOS_BUFUSE_INIT);
    }

    // 5. Four-unit (`8..11`) concurrent interleave + multi-listener fan-out + `tx_cache` hit & thrash + stalled peer!
    // Multi-listener broadcast `I1` to all 4 units (`unit_mask = 0x0F`) at once!
    const dos_step_t fanout[] = {
        {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 0x0fu, .sa = 15u, .is_open = false},
        {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = 2u, .bytes = {'I', '1'}},
        {.op = DOS_STEP_UNLISTEN, .drain_immediately = true},
    };
    dos_cluster_run_steps(&c, fanout, count_of(fanout), "multi_listener_fanout");

    // Open `MULTI` on unit 3 (`SA 2`) for interleaved partial + full `TALK` bursts while units 0, 1, 2 run bulk slices!
    dos_cluster_open(&c, 3u, 2u, "0:MULTI,S,R");

    const dos_step_t concurrent_launch[] = {
        // Launch `NEW` on unit 0 (`4040`) without draining!
        {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 1u << 0u, .sa = 15u, .is_open = false},
        {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = 11u, .bytes = "N1:CONC0,C0"},
        {.op = DOS_STEP_UNLISTEN, .drain_immediately = false},
        // Launch `VALIDATE` on unit 1 (`8050`) without draining!
        {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 1u << 1u, .sa = 15u, .is_open = false},
        {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = 2u, .bytes = "V1"},
        {.op = DOS_STEP_UNLISTEN, .drain_immediately = false},
        // Launch `COPY` of `REL254` on unit 2 (`8250`, `CYEXT` multi-slice!) without draining!
        {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 1u << 2u, .sa = 15u, .is_open = false},
        {.op = DOS_STEP_LISTEN_BYTES,
         .end_eoi = true,
         .len = sizeof("C1:BIGCPY=0:REL254") - 1u,
         .bytes = "C1:BIGCPY=0:REL254"},
        {.op = DOS_STEP_UNLISTEN, .drain_immediately = false},
        // Pull partial bursts (`stage_cap = 64, consume_limit = 7`, thrashing `unit_scratch`/`tx_cache` with peer unit
        // 2!)
        {.op = DOS_STEP_TALK_BURST,
         .unit = 3u,
         .sa = 2u,
         .max_bytes = 70u,
         .stage_cap = 64u,
         .consume_limit = 7u,
         .thrash_peer_unit = 2u,
         .stop_on_eoi = true},
        // Advance 6 round-robin `dos_work` slices across units 0..2!
        {.op = DOS_STEP_WORK_SLICES, .max_bytes = 6u},
        // Pull full O(1) `tx_cache` bursts (`stage_cap = 64, consume_limit = 0`, no peer thrash) on unit 3!
        {.op = DOS_STEP_TALK_BURST,
         .unit = 3u,
         .sa = 2u,
         .max_bytes = 2000u,
         .stage_cap = 64u,
         .consume_limit = 0u,
         .thrash_peer_unit = DOS_UNUSED,
         .stop_on_eoi = true},
    };
    dos_cluster_run_steps(&c, concurrent_launch, count_of(concurrent_launch), "concurrent_4unit_launch");
    // Unit 2 (`8250` `CYEXT` copying 725+ records of `REL254`) must still have cooperative slices pending!
    ck_assert(dos_work_pending(&c.units[2]));
    const dos_step_t drain_conc = {.op = DOS_STEP_WORK_SLICES, .max_bytes = 0u};
    dos_cluster_step(&c, &drain_conc, "concurrent_4unit_drain");
    dos_cluster_close(&c, 3u, 2u);
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_expect_status_code(&c, 1u, 0u);
    dos_cluster_expect_status_code(&c, 2u, 0u);

    // Read back super-side record 725 (`0x02D5`) of copied `1:BIGCPY,L` on unit 2 against the 8250 ROM oracle!
    dos_cluster_open(&c, 2u, 2u, "1:BIGCPY,L");
    dos_cluster_expect_status_code(&c, 2u, 0u);
    const uint8_t pos_725[] = {'P', 2u, 0xd5u, 0x02u, 1u};
    dos_cluster_cmd_bytes(&c, 2u, pos_725, sizeof(pos_725));
    dos_cluster_expect_status_code(&c, 2u, 0u);
    ck_assert_uint_gt(dos_cluster_read(&c, 2u, 2u, tmp, sizeof(tmp), 64u, true), 0u);
    dos_cluster_close(&c, 2u, 2u);

    // Stall unit 0 (`RS = 0`) and prove runnable peer units 1..3 execute bulk slices without starvation!
    const uint8_t stall_u0[] = {'1', ':', 'H', 'A', 'N', 'G', ',', 'L', ',', 0u};
    dos_cluster_open_bytes(&c, 0u, 2u, stall_u0, sizeof(stall_u0));
    ck_assert(dos_stalled(&c.units[0]));
    dos_cluster_cmd(&c, 2u, "V1");
    dos_cluster_expect_status_code(&c, 2u, 0u);

    // 6. A failed flush must retain a stalled unpublished channel for retry.
    ck_assert(c.bank.units[0].slots[1].dirty);
    const uint8_t stalled_channel = dos_find_channel(&c.units[0], 2u);
    ck_assert_uint_ne(stalled_channel, DOS_UNUSED);
    ck_assert_uint_eq((c.units[0].filtyp[stalled_channel] >> 1u) & 7u, DOS_RELTYP);
    ck_assert_uint_eq(c.units[0].dir_published & (1u << stalled_channel), 0u);
    c.c_disks[0][1].flush_fail = true;
    const dos_step_t fin_u0_fail = {.op = DOS_STEP_HOST_FINALIZE, .unit = 0u, .flag = true};
    dos_cluster_step(&c, &fin_u0_fail, "finalize_stalled_flush_failure");
    ck_assert(dos_stalled(&c.units[0]));
    ck_assert_uint_eq(dos_find_channel(&c.units[0], 2u), stalled_channel);
    ck_assert(c.bank.units[0].slots[1].dirty);
    ck_assert_mem_eq(&c.units[0].bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET], "25,", 3u);
    c.c_disks[0][1].flush_fail = false;
    const dos_step_t fin_u0 = {.op = DOS_STEP_HOST_FINALIZE, .unit = 0u, .flag = false};
    dos_cluster_step(&c, &fin_u0, "finalize_stalled_u0");

    // Fail and retry host flush after a published writer and direct channel.
    dos_cluster_open(&c, 3u, 2u, "1:FINSEQ,S,W");
    dos_cluster_write(&c, 3u, 2u, (const uint8_t*)"PERSISTED", 9u, true);
    dos_cluster_open(&c, 3u, 3u, "#");
    c.c_disks[3][1].flush_fail = true;
    const dos_step_t fin_fail = {.op = DOS_STEP_HOST_FINALIZE, .unit = 3u, .flag = true};
    dos_cluster_step(&c, &fin_fail, "finalize_rollback_u3");
    c.c_disks[3][1].flush_fail = false;
    const dos_step_t fin_ok = {.op = DOS_STEP_HOST_FINALIZE, .unit = 3u, .flag = false};
    dos_cluster_step(&c, &fin_ok, "finalize_commit_u3");

    dos_cluster_open(&c, 3u, 2u, "1:FINSEQ,S,R");
    ck_assert_uint_eq(dos_cluster_read(&c, 3u, 2u, tmp, 32u, 64u, true), 9u);
    ck_assert_mem_eq(tmp, "PERSISTED", 9u);
    dos_cluster_close(&c, 3u, 2u);

    // A clean direct channel still has to flush earlier writes before release.
    dos_cluster_open(&c, 3u, 2u, "1:FLUSHDIR,S,W");
    dos_cluster_write(&c, 3u, 2u, (const uint8_t*)"D", 1u, true);
    dos_cluster_close(&c, 3u, 2u);
    dos_cluster_open(&c, 3u, 3u, "#1");
    ck_assert_uint_eq(c.units[3].mdirty[1], 0u);
    ck_assert(c.bank.units[3].slots[1].dirty);
    const uint8_t direct_channel = dos_find_channel(&c.units[3], 3u);
    ck_assert_uint_ne(direct_channel, DOS_UNUSED);
    c.c_disks[3][1].flush_fail = true;
    dos_cluster_step(&c, &fin_fail, "finalize_direct_flush_fail");
    ck_assert_uint_eq(dos_find_channel(&c.units[3], 3u), direct_channel);
    ck_assert(c.bank.units[3].slots[1].dirty);
    uint8_t error_status[64];
    bool error_eoi = false;
    ck_assert_uint_gt(dos_status_stage(&c.units[3], error_status, sizeof(error_status), &error_eoi), 3u);
    ck_assert_mem_eq(error_status, "25,", 3u);
    c.c_disks[3][1].flush_fail = false;
    dos_cluster_step(&c, &fin_ok, "finalize_direct_flush_retry");

    dos_cluster_cleanup(&c);
}
END_TEST

/**
 * Deterministic edge and recovery battery closing remaining ROM-module and host-adapter branches:
 * - `SCRATCH` of multi-SS `REL` file (`CHAIN_SCRATCH_SIDE`) & `TSTCHN` open-channel skip across drives
 * - 4040 `COPY` of multi-block `REL` (`PIBYTE` -> `WRTREL` -> sliced `ADDREL` -> `dos_copy_resume_after_rel`)
 * - 1-sector synchronous self-concat `COPY` (`dos_rename.c:54-59`)
 * - Full-directory cross-drive `COPY` + `C0=1` sliced `CPYDTD` + full-directory `REL` `NXDRBK` (`rel_dir_bam_dirty`)
 * - `dos_host.c` lifecycle edges (`tx_cache` reset, `MODEL_NONE` lazy init, `dos_open`, `@:` `dos_finalize` loop &
 * rollback)
 * - Cross-linked sector `VALIDATE` (`65,NO BLOCK` on DOS 2.7 `VUSED`)
 */
START_TEST(det_edge_and_recovery_paths) {
    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + _i);

    // 1. `REL` `SCRATCH` (`CHAIN_SCRATCH_SIDE`), `P` on non-REL (`64`), `P` straddling terminal block (`POSITN` `LRF`
    // -> `50`), `APPEND` on `REL` (`64`), `forbid_writes` dirty `NRBUF` staging, and `WRTREL` > 4-block
    // `dos_park_addrel`!
    setup_single_unit(&c, model, DOS_CORPUS_REL_COMPLEX);
    dos_cluster_open(&c, 0u, 3u, "1:PEERSEQ,S,R");
    const uint8_t p_nonrel[] = {'P', 3u, 1u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_nonrel, sizeof(p_nonrel));
    dos_cluster_expect_status_code(&c, 0u, 64u);
    dos_cluster_close(&c, 0u, 3u);

    dos_cluster_open(&c, 0u, 2u, "0:REL17,A");
    dos_cluster_expect_status_code(&c, 0u, 64u);

    // Dirty `NRBUF` preview during `dos_output_stage` (`forbid_writes` `longjmp` in `dos_jobs.c` + `clean_post_state =
    // false`)!
    dos_cluster_open(&c, 0u, 2u, "0:REL17,L");
    const uint8_t p_r1[] = {'P', 2u, 1u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_r1, sizeof(p_r1));
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"DIRTYREC1", 9u, true);
    const uint8_t p_r15[] = {'P', 2u, 15u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_r15, sizeof(p_r15));
    uint8_t stage_tmp[64];
    (void)dos_cluster_read(&c, 0u, 2u, stage_tmp, 40u, 64u, false);
    dos_cluster_close(&c, 0u, 2u);

    // Create a fresh `RS = 254` REL file, position to record `15` (`50`), and write (`WRTREL` -> `dos_park_addrel` > 4
    // blocks!).
    const uint8_t fresh_rel254[] = {'1', ':', 'G', 'R', 'O', 'W', ',', 'L', ',', 254u};
    dos_cluster_open_bytes(&c, 0u, 2u, fresh_rel254, sizeof(fresh_rel254));
    const uint8_t p_grow15[] = {'P', 2u, 15u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_grow15, sizeof(p_grow15));
    dos_cluster_expect_status_code(&c, 0u, 50u);
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"JUMPED15", 8u, true);
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_close(&c, 0u, 2u);

    // Create a 1-block `RS = 20` REL file and position to record `13` (starts at offset `242` in block 0, straddles
    // unallocated block 1 -> `POSITN` `LRF` `50`!).
    const uint8_t straddle_rel[] = {'1', ':', 'S', 'T', 'R', 'D', ',', 'L', ',', 20u};
    dos_cluster_open_bytes(&c, 0u, 2u, straddle_rel, sizeof(straddle_rel));
    const uint8_t p_strd13[] = {'P', 2u, 13u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_strd13, sizeof(p_strd13));
    dos_cluster_expect_status_code(&c, 0u, 50u);
    dos_cluster_close(&c, 0u, 2u);

    dos_cluster_cmd(&c, 0u, "C1:REL254C=0:REL254");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cmd(&c, 0u, "S0:REL254");
    dos_cluster_expect_status_code(&c, 0u, 1u);
    dos_cluster_cleanup(&c);

    // 2. `TSTCHN` open-channel skip during `SCRATCH`, 1-sector self-concat `COPY`, cross-drive full-dir `ADDFIL`,
    // full-dir `REL` `NXDRBK` (`rel_dir_bam_dirty`) + `dos_finalize` `finalize_mo10_guarded`, and 5-sector `C1=0`
    // `CPYDTD`!
    setup_single_unit(&c, model, DOS_CORPUS_RICH_DIR);

    // Open `0:F00`, `1:PEER1` (different drive!), and `0:F03` while scratching `S0:F01` (`TSTCHN`),
    // plus default-type `SA 1` `SAVE`, omitted-type `SA 2` `OPEN`, wildcard write `33`, and `OPEN` type mismatch `64`!
    dos_cluster_open(&c, 0u, 1u, "1:SAVDEF");
    dos_cluster_write(&c, 0u, 1u, (const uint8_t*)"PRG", 3u, true);
    dos_cluster_close(&c, 0u, 1u);
    dos_cluster_open(&c, 0u, 2u, "0:F00");
    dos_cluster_close(&c, 0u, 2u);
    dos_cluster_open(&c, 0u, 2u, "1:OMITTYPE,W");
    dos_cluster_close(&c, 0u, 2u);
    dos_cluster_open(&c, 0u, 2u, "0:WILD*,S,W");
    dos_cluster_expect_status_code(&c, 0u, 33u);
    dos_cluster_open(&c, 0u, 2u, "0:F00,P,R");
    dos_cluster_expect_status_code(&c, 0u, 64u);

    dos_cluster_open(&c, 0u, 2u, "0:F00,S,R");
    dos_cluster_open(&c, 0u, 3u, "1:PEER1,S,R");
    dos_cluster_open(&c, 0u, 4u, "0:F03,S,R");
    dos_cluster_cmd(&c, 0u, "S0:F01");
    dos_cluster_expect_status_code(&c, 0u, 1u);
    dos_cluster_close(&c, 0u, 15u);

    // 1-sector synchronous self-concat `COPY` (`F00` + `F03` fits in 1 sector -> `dos_append_start` returns `false`!).
    dos_cluster_cmd(&c, 0u, "C0:F00=0:F00,0:F03");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // Clean `SPLAT` and `ZERO`, format `1:` clean, and run full 5-sector `C1=0` `CPYDTD`!
    dos_cluster_cmd(&c, 0u, "S0:ZERO");
    dos_cluster_cmd(&c, 0u, "V0");
    dos_cluster_cmd(&c, 0u, "N1:EMPTY1,E1");
    dos_cluster_cmd(&c, 0u, "C1=0");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // Fill all deleted holes in `0:`'s 5 directory sectors (`F01`, `F02`, `F28`, `SPLAT`, `ZERO` = 5 holes + 2 slots =
    // 7 files), then run cross-drive `C0:CROSSNEW=1:F00` (`((lstjob ^ target_drv) & 1) != 0` sliced `ADDFIL` +
    // `NXDRBK`!) and create a `REL` file when the 6th directory sector fills (`allocated_dir_block && RELTYP` ->
    // `rel_dir_bam_dirty`)!
    for (unsigned int k = 0u; k < 7u; ++k) {
        char fill_spec[24];
        snprintf(fill_spec, sizeof(fill_spec), "0:HOLE%u,S,W", k);
        dos_cluster_open(&c, 0u, 2u, fill_spec);
        dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"Q", 1u, true);
        dos_cluster_close(&c, 0u, 2u);
    }
    dos_cluster_cmd(&c, 0u, "C0:CROSSNEW=1:F00");
    dos_cluster_expect_status_code(&c, 0u, 0u);

    // Fill the remaining 7 entries of the 6th directory sector, then open `0:DIRREL,L,12` so `ADDFIL` allocates a 7th
    // directory sector for a `REL` file (`unit->rel_dir_bam_dirty |= 1`)!
    for (unsigned int k = 0u; k < 7u; ++k) {
        char fill6[24];
        snprintf(fill6, sizeof(fill6), "0:SIX%u,S,W", k);
        dos_cluster_open(&c, 0u, 2u, fill6);
        dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"S", 1u, true);
        dos_cluster_close(&c, 0u, 2u);
    }
    const uint8_t dir_rel[] = {'0', ':', 'D', 'I', 'R', 'R', 'E', 'L', ',', 'L', ',', 12u};
    dos_cluster_open_bytes(&c, 0u, 2u, dir_rel, sizeof(dir_rel));
    dos_cluster_close(&c, 0u, 2u);
    ck_assert_uint_ne(c.units[0].rel_dir_bam_dirty, 0u);

    // Test `dos_finalize` rollback when `finalize_mo10_guarded` hits a write fault, then clean `dos_finalize` commit!
    const dos_step_t arm_mo10_fail = {
        .op = DOS_STEP_ARM_FAULT, .unit = 0u, .drive = 0u, .fail_write_after = 0u, .fail_write_count = 1u};
    dos_cluster_step(&c, &arm_mo10_fail, "arm_mo10_fail");
    const dos_step_t fin_rel_fail = {.op = DOS_STEP_HOST_FINALIZE, .unit = 0u, .flag = true};
    dos_cluster_step(&c, &fin_rel_fail, "finalize_mo10_fail");
    c.c_disks[0][0].fail_write_count = 0u;
    c.oracles[0].disk[0].fail_write_count = 0u;
    const dos_step_t fin_rel_ok = {.op = DOS_STEP_HOST_FINALIZE, .unit = 0u, .flag = false};
    dos_cluster_step(&c, &fin_rel_ok, "finalize_mo10_ok");

    // 3. `dos_host.c` lifecycle edges:
    // - `tx_cache` active when `dos_reset` is called
    // - `dos_open` public helper
    // - `dos_input_address` when `cmdwat == true` (EOI sent, then ATN reselection without `UNLISTEN`) and when
    // `dos_busy`
    // - `dos_finalize` while `dos_work_pending` (`returns false`) and on multi-slice `@:` `DELFIL`
    // (`finalize_close_sa_guarded`)!
    dos_open(&c.units[0], &c.bank, 0u, 2u, (const uint8_t*)"0:MULTI,S,R", 11u);
    while (dos_work_pending(&c.units[0])) {
        dos_work(&c.units[0], &c.bank);
    }
    uint8_t preview[16];
    bool peoi = false;
    dos_source_t psrc = {0};
    ck_assert_uint_eq(dos_output_stage(&c.units[0], &c.bank, 2u, preview, 16u, &peoi, &psrc), 16u);
    dos_reset(&c.units[0], model);
    c.units[0].unit_index = 0u;
    c.units[0].lsnadr = 0x28u;
    c.units[0].tlkadr = 0x48u;
    ck_assert_int_eq(rom_oracle_boot(&c.oracles[0]), ROM_ORACLE_IDLE);
    dos_cluster_assert_parity(&c, "after_tx_cache_reset");

    // Send EOI on `OPEN 2`, then reselect `SECOND 15` without `UNLISTEN` on C `dos_unit_t` (`cmdwat == true` clear
    // path).
    dos_input_address(&c.units[0], &c.bank, model, 0xf2u, true);
    dos_input_put(&c.units[0], 'X', true);
    ck_assert(c.units[0].cmdwat);
    dos_input_address(&c.units[0], &c.bank, model, 0x6fu, true);
    ck_assert(!c.units[0].cmdwat);
    dos_input_dispatch(&c.units[0], &c.bank, 0u);

    // Launch full `N1:BUSYFULL,BF` (`FORMAT`) without draining (`dos_work_pending == true`), verify `dos_finalize`
    // returns `false` while busy, and
    // `dos_input_address`/`dos_input_put`/`dos_listen_put`/`dos_input_dispatch`/`dos_close` ignore busy unit!
    const dos_step_t launch_fmt1[] = {
        {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 1u, .sa = 15u, .is_open = false},
        {.op = DOS_STEP_LISTEN_BYTES, .end_eoi = true, .len = 14u, .bytes = "N1:BUSYFULL,BF"},
        {.op = DOS_STEP_UNLISTEN, .drain_immediately = false},
    };
    dos_cluster_run_steps(&c, launch_fmt1, count_of(launch_fmt1), "launch_busy_fmt1");
    ck_assert(dos_work_pending(&c.units[0]));
    ck_assert(!dos_finalize(&c.units[0], &c.bank));
    dos_input_address(&c.units[0], &c.bank, model, 0x6fu, true);
    dos_input_put(&c.units[0], 'I', true);
    ck_assert(!dos_listen_put(&c.units[0], &c.bank, 'I', true));
    dos_input_dispatch(&c.units[0], &c.bank, 0u);
    ck_assert(!dos_close(&c.units[0], &c.bank, model, 2u));
    const dos_step_t drain_fmt1 = {.op = DOS_STEP_WORK_SLICES, .max_bytes = 0u};
    dos_cluster_step(&c, &drain_fmt1, "drain_busy_fmt1");

    // Open `@0:MULTI,S,W` (replaces 6-sector `MULTI`!), write 10 bytes, and finalize via `DOS_STEP_HOST_FINALIZE`
    // so `finalize_close_sa_guarded` runs its internal multi-slice `dos_resume_close_delfil` loop!
    dos_cluster_open(&c, 0u, 2u, "@0:MULTI,S,W");
    dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"FINAL_REPL", 10u, true);
    const dos_step_t fin_delfil = {.op = DOS_STEP_HOST_FINALIZE, .unit = 0u, .flag = false};
    dos_cluster_step(&c, &fin_delfil, "finalize_multi_slice_delfil");

    // Cross-linked sector chain on DOS 2.7 `VALIDATE` (`65,NO BLOCK` in `vused_dos27`!):
    // Create a 2-sector file `0:XLINK,S,W` on clean `1:`, then point `1:F00`'s data link to `XLINK`'s 2nd sector via
    // `U1`/`U2`? Even simpler: read `1:` directory `(dir_trk, 1)` via `U1`, copy `F00`'s `(trk, sec)` into `F03`'s
    // `(trk, sec)` via `B-P`+`U2`, and run `V1`!
    if (model != DOS_MODEL_4040) {
        dos_cluster_open(&c, 0u, 2u, "1:XL1,S,W");
        dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"ONE", 3u, true);
        dos_cluster_close(&c, 0u, 2u);
        dos_cluster_open(&c, 0u, 2u, "1:XL2,S,W");
        dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"TWO", 3u, true);
        dos_cluster_close(&c, 0u, 2u);
        dos_cluster_cmd(&c, 0u, "I1");
        dos_cluster_open(&c, 0u, 5u, "#");
        dos_cluster_cmd(&c, 0u, "U1:5,1,39,1");
        uint8_t dir_sec[256];
        ck_assert_uint_eq(dos_cluster_read(&c, 0u, 5u, dir_sec, 256u, 64u, true), 256u);
        // Copy entry 0's `(trk, sec)` (`offset 3..4`) into entry 1's `(trk, sec)` (`offset 35..36`).
        dir_sec[35] = dir_sec[3];
        dir_sec[36] = dir_sec[4];
        dos_cluster_cmd(&c, 0u, "B-P:5,0");
        dos_cluster_write(&c, 0u, 5u, dir_sec, 256u, true);
        dos_cluster_cmd(&c, 0u, "U2:5,1,39,1");
        dos_cluster_close(&c, 0u, 5u);
        dos_cluster_cmd(&c, 0u, "V1");
        dos_cluster_expect_status_code(&c, 0u, 65u);
    }

    // Corrupt `BAM[2]` (`VERNUM` byte on `(18, 0)` for 4040, `(38, 3)` for 8050, `(38, 9)` for 8250,
    // which `NF05` leaves resident in `BAM1`!) via `U1`+`U2` -> `73` version mismatch on quick `NEW` and `WRITE`!
    const unsigned int bam_trk = model == DOS_MODEL_4040 ? 18u : 38u;
    const unsigned int bam_sec = model == DOS_MODEL_4040 ? 0u : model == DOS_MODEL_8050 ? 3u : 9u;
    char u1_hdr[32], u2_hdr[32];
    snprintf(u1_hdr, sizeof(u1_hdr), "U1:5,1,%u,%u", bam_trk, bam_sec);
    snprintf(u2_hdr, sizeof(u2_hdr), "U2:5,1,%u,%u", bam_trk, bam_sec);
    dos_cluster_cmd(&c, 0u, "I1");
    dos_cluster_open(&c, 0u, 5u, "#");
    dos_cluster_cmd(&c, 0u, u1_hdr);
    uint8_t hdr_sec[256];
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 5u, hdr_sec, 256u, 64u, true), 256u);
    hdr_sec[2] = 'Z';
    dos_cluster_cmd(&c, 0u, "B-P:5,0");
    dos_cluster_write(&c, 0u, 5u, hdr_sec, 256u, true);
    dos_cluster_cmd(&c, 0u, u2_hdr);
    dos_cluster_cmd(&c, 0u, "N1:BADVER");
    dos_cluster_expect_status_code(&c, 0u, 73u);
    if (model == DOS_MODEL_4040) {
        dos_cluster_open(&c, 0u, 2u, "1:VERWRT,S,W");
        dos_cluster_expect_status_code(&c, 0u, 73u);
    }
    dos_cluster_close(&c, 0u, 5u);
    dos_cluster_cleanup(&c);

    // 4. Regressions uncovered by 4-unit soak differential testing:
    // (a) Cold-boot `OPEN "#"` + `CLOSE` before `INITDR`: 4040 `MO10` omits `SETH` so `HDRS[12]` stays `(0, 0)` ->
    // `66`! (b) DOS 2.7 quick `NEW` on write-protected media leaves `MDIRTY[0] = 1` (`NM60 -> FRETS2`) when `BAMOUT`
    // unwinds (`26`). (c) DOS 2.7 full `NEW` (`FORMAT`) preserves `WPSW[0] = 1` until `AUTOI`/`INITDR` runs.
    setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
    dos_cluster_open(&c, 0u, 9u, "#");
    dos_cluster_close(&c, 0u, 15u);
    dos_cluster_expect_status_code(&c, 0u, model == DOS_MODEL_4040 ? 66u : 0u);

    const dos_step_t wp_d0 = {.op = DOS_STEP_SET_WP, .unit = 0u, .drive = 0u, .flag = true};
    dos_cluster_step(&c, &wp_d0, "wp_for_newmpv_mdirty");
    const uint16_t pre_ndb0 = c.units[0].ndb[0];
    dos_cluster_cmd(&c, 0u, "N0:WPQUICK");
    dos_cluster_expect_status_code(&c, 0u, 26u);
    if (model != DOS_MODEL_4040) {
        ck_assert_uint_eq(c.units[0].mdirty[0], 1u);
        ck_assert_uint_gt(c.units[0].ndb[0], pre_ndb0);
    }

    const dos_step_t unwp_d0 = {.op = DOS_STEP_SET_WP, .unit = 0u, .drive = 0u, .flag = false};
    dos_cluster_step(&c, &unwp_d0, "unwp_for_full_new_wpsw");
    const dos_step_t swap_d0 = {.op = DOS_STEP_SWAP_DISK_ID, .unit = 0u, .drive = 0u, .disk_id = {'W', 'P'}};
    dos_cluster_step(&c, &swap_d0, "swap_for_full_new_wpsw");
    dos_cluster_cmd(&c, 0u, "N0:FULLWPSW,FW");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    if (model != DOS_MODEL_4040) {
        ck_assert_uint_eq(c.units[0].wpsw[0], 1u);
    }

    // (d) `@:` replacement on `SA 1` (`SAVE "@0:..."`) leaves `SA == IRSA` at `OPFIN`, preserving `PRGTRK == 0`
    // so a subsequent `OPEN 0, "*"` takes the `PRGTRK == 0 -> OP0415` first-file directory path!
    dos_cluster_open(&c, 0u, 1u, "0:SEEDPRG");
    dos_cluster_write(&c, 0u, 1u, (const uint8_t*)"FIRST", 5u, true);
    dos_cluster_close(&c, 0u, 1u);
    // Reboot unit 0 so `PRGTRK` starts at `0`, then `@0:SEEDPRG` on `SA 1`, then `OPEN 0, "*"`!
    const dos_step_t reboot_u0 = {.op = DOS_STEP_CONFIG_UNIT, .unit = 0u, .model = model};
    dos_cluster_step(&c, &reboot_u0, "reboot_for_at_save_prgtrk");
    dos_cluster_open(&c, 0u, 1u, "@0:SEEDPRG");
    dos_cluster_write(&c, 0u, 1u, (const uint8_t*)"REPLACED", 8u, true);
    dos_cluster_close(&c, 0u, 1u);
    ck_assert_uint_eq(c.units[0].prgtrk, 0u);
    dos_cluster_open(&c, 0u, 0u, "*");
    uint8_t star_buf[16];
    ck_assert_uint_eq(dos_cluster_read(&c, 0u, 0u, star_buf, sizeof(star_buf), 16u, true), 8u);
    ck_assert_mem_eq(star_buf, "REPLACED", 8u);
    dos_cluster_close(&c, 0u, 0u);

    // (e) Cross-drive `C1:DST=0:SEEDPRG` write error on drive 1: DOS 2.7 `JTSTJB -> RECOV:REC01` sets `DRVNUM = 1`
    // before `QUIT2 -> ERROR` (`ERRBUF` ends with `,1`), whereas 4040 `TSTJOB` preserves `DRVNUM` from `GIBYTE` (`,0`)!
    dos_cluster_open(&c, 0u, 2u, "0:BIGSRC,S,W");
    uint8_t big_payload[300];
    memset(big_payload, 'Q', sizeof(big_payload));
    dos_cluster_write(&c, 0u, 2u, big_payload, sizeof(big_payload), true);
    dos_cluster_close(&c, 0u, 2u);
    const dos_step_t arm_d1_wr = {
        .op = DOS_STEP_ARM_FAULT, .unit = 0u, .drive = 1u, .fail_write_after = 0u, .fail_write_count = 1u};
    dos_cluster_step(&c, &arm_d1_wr, "arm_d1_copy_write_fault");
    dos_cluster_cmd(&c, 0u, "C1:CPYERR=0:BIGSRC");
    dos_cluster_expect_status_code(&c, 0u, 25u);

    // (f) Transient read fault during DOS 2.7 `JAUTOI` (`INITDR`) clears `WPSW` once without re-latching on unmoved
    // media (on 4040, `OPEN "$1"` skips `AUTOIT` and hits `29, DISK ID MISMATCH` before `READ`).
    const dos_step_t swap_d1 = {.op = DOS_STEP_SWAP_DISK_ID, .unit = 0u, .drive = 1u, .disk_id = {'R', 'F'}};
    dos_cluster_step(&c, &swap_d1, "swap_d1_for_jautoi_read_fault");
    const dos_step_t arm_d1_rd = {
        .op = DOS_STEP_ARM_FAULT, .unit = 0u, .drive = 1u, .fail_read_after = 0u, .fail_read_count = 1u};
    dos_cluster_step(&c, &arm_d1_rd, "arm_d1_jautoi_read_fault");
    dos_cluster_open(&c, 0u, 3u, "$1");
    dos_cluster_expect_status_code(&c, 0u, model == DOS_MODEL_4040 ? 29u : 23u);
    const dos_step_t disarm_d1_rd = {.op = DOS_STEP_ARM_FAULT, .unit = 0u, .drive = 1u};
    dos_cluster_step(&c, &disarm_d1_rd, "disarm_d1_jautoi_read_fault");
    dos_cluster_open(&c, 0u, 3u, "$0");
    dos_cluster_close(&c, 0u, 3u);

    // (g) Double-buffered REL `NRBUF` asynchronous `WRTOUT` fault (`JOBS[BUF0] == 7`) deferred until `POSBUF` `DBLBUF`!
    const uint8_t rel_open[] = {'0', ':', 'D', 'B', 'L', 'F', 'L', 'T', ',', 'L', ',', 200u};
    dos_cluster_open_bytes(&c, 0u, 4u, rel_open, sizeof(rel_open));
    const uint8_t pos_rec2[] = {'P', 4u, 2u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, pos_rec2, sizeof(pos_rec2));
    dos_cluster_write(&c, 0u, 4u, big_payload, 200u, true);
    const uint8_t pos_rec1[] = {'P', 4u, 1u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, pos_rec1, sizeof(pos_rec1));
    const dos_step_t arm_d0_wr = {
        .op = DOS_STEP_ARM_FAULT, .unit = 0u, .drive = 0u, .fail_write_after = 0u, .fail_write_count = 1u};
    dos_cluster_step(&c, &arm_d0_wr, "arm_d0_nrbuf_async_write_fault");
    // Record 2 spans `BUF0` and `BUF1`; `NRBUF` queues `WRTOUT` on `BUF0` without `WATJOB`, then `P 4, 1` `POSBUF` hits
    // it!
    dos_cluster_cmd_bytes(&c, 0u, pos_rec2, sizeof(pos_rec2));
    dos_cluster_write(&c, 0u, 4u, big_payload, 200u, true);
    dos_cluster_cmd_bytes(&c, 0u, pos_rec1, sizeof(pos_rec1));
    dos_cluster_expect_status_code(&c, 0u, 25u);
    dos_cluster_close(&c, 0u, 4u);

    // (h) 4040 `MAPOUT`/`MO10` (`CLOSE` of `#` or write channel on drive 1 while `DRVNUM == 0`) leaves `DRVNUM == 0`
    // (`LSTDRV == 0` after `ENDCMD`), whereas DOS 2.7 `MO10` sets `DRVNUM = 1` (`LSTDRV == 1`)!
    dos_cluster_cmd(&c, 0u, "I1");
    dos_cluster_open(&c, 0u, 8u, "#");
    dos_cluster_cmd(&c, 0u, "B-A:1,2,0");
    dos_cluster_cmd(&c, 0u, "I0");
    dos_cluster_close(&c, 0u, 8u);
    ck_assert_uint_eq(c.units[0].lstdrv, model == DOS_MODEL_4040 ? 0u : 1u);

    // (i) Self-concat `COPY` (`C0:BIG20=0:BIG20,0:TAIL1`) on a >16-sector chain (`5,100` bytes = 21 sectors) while
    // an `@:` replacement channel is open (`dirent[0] & $20 != 0`) yields into `DOS_BULK_CHAIN` (`phase == 8`) at
    // `CY30` (`CLSDIR -> DELFIL`), both on clean completion and on an injected write fault inside `phase == 8`!
    {
        uint8_t chain21[5100];
        memset(chain21, 0x5au, sizeof(chain21));
        dos_cluster_open(&c, 0u, 2u, "0:TAIL1,S,W");
        dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"TAIL", 4u, true);
        dos_cluster_close(&c, 0u, 2u);

        dos_cluster_open(&c, 0u, 2u, "0:BIG20,S,W");
        dos_cluster_write(&c, 0u, 2u, chain21, sizeof(chain21), true);
        dos_cluster_close(&c, 0u, 2u);

        dos_cluster_open(&c, 0u, 6u, "@0:BIG20,S,W");
        dos_cluster_write(&c, 0u, 6u, (const uint8_t*)"REPL", 4u, true);
        const unsigned int pre_writes = c.oracles[0].write_count;
        const dos_step_t launch_self_cpy[] = {
            {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 1u << 0u, .sa = 15u, .is_open = false},
            {.op = DOS_STEP_LISTEN_BYTES,
             .end_eoi = true,
             .len = sizeof("C0:BIG20=0:BIG20,0:TAIL1") - 1u,
             .bytes = "C0:BIG20=0:BIG20,0:TAIL1"},
            {.op = DOS_STEP_UNLISTEN, .drain_immediately = false},
        };
        dos_cluster_run_steps(&c, launch_self_cpy, count_of(launch_self_cpy), "launch_self_cpy_phase8");
        const unsigned int copy_total_writes = c.oracles[0].write_count - pre_writes;
        ck_assert_uint_gt(copy_total_writes, 1u);

        bool saw_copy = false;
        bool saw_phase8 = false;
        while (dos_work_pending(&c.units[0])) {
            if (c.units[0].bulk.kind == DOS_BULK_COPY) {
                saw_copy = true;
            } else if (c.units[0].bulk.kind == DOS_BULK_CHAIN && c.units[0].bulk.phase == 8u) {
                saw_phase8 = true;
            }
            const dos_step_t one_slice = {.op = DOS_STEP_WORK_SLICES, .max_bytes = 1u};
            dos_cluster_step(&c, &one_slice, "step_self_cpy_phase8");
        }
        ck_assert(saw_copy);
        ck_assert(saw_phase8);
        dos_cluster_expect_status_code(&c, 0u, 0u);
        dos_cluster_close(&c, 0u, 6u);
        dos_cluster_cmd(&c, 0u, "S0:BIG20");
        dos_cluster_expect_status_code(&c, 0u, 1u);

        // Now repeat on `BIG20F` with a write fault armed on the final post-`DELFIL` `CLSDIR`/`MAPOUT` write inside
        // `dos_resume_close_delfil` (`phase == 8`), proving `phase == 8` is entered and `CMDER3` (`FREICH`) cleans up!
        dos_cluster_open(&c, 0u, 2u, "0:BIG20F,S,W");
        dos_cluster_write(&c, 0u, 2u, chain21, sizeof(chain21), true);
        dos_cluster_close(&c, 0u, 2u);

        dos_cluster_open(&c, 0u, 6u, "@0:BIG20F,S,W");
        dos_cluster_write(&c, 0u, 6u, (const uint8_t*)"REPL", 4u, true);
        const dos_step_t arm_phase8_wr = {.op = DOS_STEP_ARM_FAULT,
                                          .unit = 0u,
                                          .drive = 0u,
                                          .fail_write_after = copy_total_writes - 1u,
                                          .fail_write_count = 1u};
        dos_cluster_step(&c, &arm_phase8_wr, "arm_phase8_write_fault");
        const dos_step_t launch_self_flt[] = {
            {.op = DOS_STEP_LISTEN_BEGIN, .unit_mask = 1u << 0u, .sa = 15u, .is_open = false},
            {.op = DOS_STEP_LISTEN_BYTES,
             .end_eoi = true,
             .len = sizeof("C0:BIG20F=0:BIG20F,0:TAIL1") - 1u,
             .bytes = "C0:BIG20F=0:BIG20F,0:TAIL1"},
            {.op = DOS_STEP_UNLISTEN, .drain_immediately = false},
        };
        dos_cluster_run_steps(&c, launch_self_flt, count_of(launch_self_flt), "launch_self_cpy_phase8_fault");
        bool saw_phase8_flt = false;
        while (dos_work_pending(&c.units[0])) {
            if (c.units[0].bulk.kind == DOS_BULK_CHAIN && c.units[0].bulk.phase == 8u) {
                saw_phase8_flt = true;
            }
            const dos_step_t one_slice = {.op = DOS_STEP_WORK_SLICES, .max_bytes = 1u};
            dos_cluster_step(&c, &one_slice, "step_self_cpy_phase8_fault");
        }
        ck_assert(saw_phase8_flt);
        ck_assert_uint_eq(c.units[0].lintab[DOS_IRSA], DOS_UNUSED);
        ck_assert_uint_eq(c.units[0].lintab[DOS_IWSA], DOS_UNUSED);
        dos_cluster_expect_status_code(&c, 0u, 25u);
        dos_cluster_close(&c, 0u, 6u);
        dos_cluster_cmd(&c, 0u, "V0");
        dos_cluster_expect_status_code(&c, 0u, 0u);
    }

    // (j) `FORMAT` (`N1:UNMNT,UM` and `D1=0`) on an unmounted target drive:
    // 4040 `FMT102` (`$073E..$0757` + `FMT105`) times out to `21, READ ERROR` (`NO_SYNC`), whereas
    // DOS 2.7 `901887-01.bin` `$0565: LDA $40 / BMI $0565` spins forever waiting for sync on empty air!
    const dos_step_t unm_d1 = {.op = DOS_STEP_UNMOUNT, .unit = 0u, .drive = 1u};
    dos_cluster_step(&c, &unm_d1, "unmount_d1_for_format_nosync");
    dos_cluster_cmd(&c, 0u, "N1:UNMNT,UM");
    if (model == DOS_MODEL_4040) {
        dos_cluster_expect_status_code(&c, 0u, 21u);
        dos_cluster_cmd(&c, 0u, "D1=0");
        dos_cluster_expect_status_code(&c, 0u, 21u);
    } else {
        ck_assert(dos_stalled(&c.units[0]));
        const dos_step_t rst_fmt1 = {.op = DOS_STEP_RESET_STALLED, .unit = 0u, .unit_mask = 1u};
        dos_cluster_step(&c, &rst_fmt1, "reset_stalled_empty_n1");
        dos_cluster_cmd(&c, 0u, "D1=0");
        ck_assert(dos_stalled(&c.units[0]));
        dos_cluster_step(&c, &rst_fmt1, "reset_stalled_empty_d1");
    }
    // Subsequent `LOAD "$1"` (`SA 0`, `LOADIR -> OPTSCH -> JAUTOI`) on still-unmounted drive 1 verifies `WPSW` stays
    // `0` after `JAUTOI` sets `NODRV = $FF` (`74` on DOS 2.7, `21` on 4040)!
    dos_cluster_open(&c, 0u, 0u, "$1");
    dos_cluster_expect_status_code(&c, 0u, model == DOS_MODEL_4040 ? 21u : 74u);
    dos_cluster_open(&c, 0u, 0u, "$1");
    dos_cluster_expect_status_code(&c, 0u, model == DOS_MODEL_4040 ? 21u : 74u);

    // (k) 4040 `INITDR`: transient `(18, 0)` read failure after `INITSU` `SEEK` succeeds must NOT update `DSKID`,
    // so the next command re-runs `INITDR` and loads `BAM1` instead of skipping `INITDR` with a zeroed `BAM1`!
    const dos_step_t remnt_d1 = {.op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 1u, .corpus = DOS_CORPUS_CLEAN};
    dos_cluster_step(&c, &remnt_d1, "remount_d1_for_4040_initdr_dskid");
    const dos_step_t reboot_k = {.op = DOS_STEP_CONFIG_UNIT, .unit = 0u, .model = model};
    dos_cluster_step(&c, &reboot_k, "reboot_for_4040_initdr_dskid");
    const dos_step_t arm_initdr_rd = {
        .op = DOS_STEP_ARM_FAULT, .unit = 0u, .drive = 1u, .fail_read_after = 0u, .fail_read_count = 1u};
    dos_cluster_step(&c, &arm_initdr_rd, "arm_4040_initdr_read_fault");
    dos_cluster_cmd(&c, 0u, "R1:NEWNM=1:NOEXIST");
    dos_cluster_expect_status_code(&c, 0u, 23u);
    dos_cluster_cmd(&c, 0u, "R1:NEWNM=1:NOEXIST");
    dos_cluster_expect_status_code(&c, 0u, 62u);

    // (l) `FORMAT` write fault on 2nd formatted track (`fail_write_after` past track 1's 21/29 sectors,
    // `fail_write_count = 1`): 4040 `901468-14.bin` + `FMT105` reports `21,READ ERROR,02,00`, 8050 reports `23,READ
    // ERROR,02,02,1`, and double-sided 8250 (`901887-01.bin` `$0718..$072F` cylinder-interleaved Side 1) reports
    // `23,READ ERROR,78,02,1` while leaving Track 2 untouched!
    {
        const diskimage_type_t d1_type = c.bank.units[0].slots[1].io.image.type;
        uint32_t t1s0 = 0u, t2s0 = 0u, t2s2 = 0u, t2s3 = 0u, t78s0 = 0u, t78s2 = 0u, t78s3 = 0u;
        ck_assert(diskimage_sector_offset(d1_type, 1u, 0u, &t1s0));
        ck_assert(diskimage_sector_offset(d1_type, 2u, 0u, &t2s0));
        ck_assert(diskimage_sector_offset(d1_type, 2u, 2u, &t2s2));
        ck_assert(diskimage_sector_offset(d1_type, 2u, 3u, &t2s3));
        c.c_disks[0][1].bytes[t1s0] = 0xa5u;
        c.r_disks[0][1][t1s0] = 0xa5u;
        c.c_disks[0][1].bytes[t2s0] = 0xa5u;
        c.r_disks[0][1][t2s0] = 0xa5u;
        c.c_disks[0][1].bytes[t2s2] = 0xa5u;
        c.r_disks[0][1][t2s2] = 0xa5u;
        c.c_disks[0][1].bytes[t2s3] = 0xa5u;
        c.r_disks[0][1][t2s3] = 0xa5u;
        if (model == DOS_MODEL_8250) {
            ck_assert(diskimage_sector_offset(d1_type, 78u, 0u, &t78s0));
            ck_assert(diskimage_sector_offset(d1_type, 78u, 2u, &t78s2));
            ck_assert(diskimage_sector_offset(d1_type, 78u, 3u, &t78s3));
            c.c_disks[0][1].bytes[t78s0] = 0xa5u;
            c.r_disks[0][1][t78s0] = 0xa5u;
            c.c_disks[0][1].bytes[t78s2] = 0xa5u;
            c.r_disks[0][1][t78s2] = 0xa5u;
            c.c_disks[0][1].bytes[t78s3] = 0xa5u;
            c.r_disks[0][1][t78s3] = 0xa5u;
        }
        const unsigned int trk1_secs = model == DOS_MODEL_4040 ? 21u : 29u;
        const dos_step_t arm_fmt_wr = {.op = DOS_STEP_ARM_FAULT,
                                       .unit = 0u,
                                       .drive = 1u,
                                       .fail_write_after = trk1_secs + 2u,
                                       .fail_write_count = 2u};
        dos_cluster_step(&c, &arm_fmt_wr, "arm_format_track2_multi_write_fault");
        dos_cluster_cmd(&c, 0u, "N1:FMTFLT,FF");
        uint8_t st_buf[64] = {0};
        bool st_eoi = false;
        const size_t st_n = dos_status_stage(&c.units[0], st_buf, sizeof(st_buf) - 1u, &st_eoi);
        ck_assert_uint_gt(st_n, 16u);
        ck_assert_uint_eq(c.c_disks[0][1].bytes[t1s0], 0x00u);
        ck_assert_uint_eq(c.c_disks[0][1].fail_write_count, 0u);
        ck_assert_uint_eq(c.oracles[0].disk[1].fail_write_count, 0u);
        if (model == DOS_MODEL_4040) {
            ck_assert_ptr_nonnull(strstr((const char*)st_buf, "21,READ ERROR,02,00\r"));
            ck_assert_uint_eq(c.c_disks[0][1].bytes[t2s0], 0x00u);
            ck_assert_uint_eq(c.c_disks[0][1].bytes[t2s2], 0xa5u);
            ck_assert_uint_eq(c.c_disks[0][1].bytes[t2s3], 0xa5u);
        } else if (model == DOS_MODEL_8050) {
            ck_assert_ptr_nonnull(strstr((const char*)st_buf, "23,READ ERROR,02,02,1\r"));
            ck_assert_uint_eq(c.c_disks[0][1].bytes[t2s0], 0x00u);
            ck_assert_uint_eq(c.c_disks[0][1].bytes[t2s2], 0xa5u);
            ck_assert_uint_eq(c.c_disks[0][1].bytes[t2s3], 0xa5u);
        } else {
            ck_assert_ptr_nonnull(strstr((const char*)st_buf, "23,READ ERROR,78,02,1\r"));
            ck_assert_uint_eq(c.c_disks[0][1].bytes[t78s0], 0x00u);
            ck_assert_uint_eq(c.c_disks[0][1].bytes[t78s2], 0xa5u);
            ck_assert_uint_eq(c.c_disks[0][1].bytes[t78s3], 0xa5u);
            ck_assert_uint_eq(c.c_disks[0][1].bytes[t2s0], 0xa5u);
        }
        dos_cluster_expect_status_code(&c, 0u, model == DOS_MODEL_4040 ? 21u : 23u);
    }

    // (p) Format-residue disk tail provenance across `HOST_FINALIZE`, `CONFIG_UNIT`, and `RESET_STALLED` (plus DOS 2.7
    // `MAXGAP = TLGAP` at `$2075` = `bufs[3]+0x75`):
    // After `(l)`'s failed `FORMAT` on drive 1 left formatter code + `TLGAP` (`$4C`) in `bufs[0..2]` (4040) /
    // `bufs[0..3]` (DOS 2.7), claim pool buffers `11..4` (DOS 2.7) or `11..3` (4040) with `#` channels so an ordinary
    // short file write on drive 0 uses `bufs[3]`/`bufs[2]`, embedding the formatter tail (including `0x75 = TLGAP`)
    // onto disk, then verify disk parity survives `HOST_FINALIZE`, `CONFIG_UNIT`, and `RESET_STALLED`!
    {
        // Hold `11..6` (plus `5` via `#` on 4040) so `FFST` (`IRSA`) takes the next 2 buffers and `OPNWCH` (`SA 7`)
        // gets `BUF0 = 3` (`$2000`, holding `$2075 = TLGAP` on DOS 2.7) or `BUF0 = 2` (`$1300` on 4040)!
        dos_cluster_open(&c, 0u, 2u, "0:TAIL1,S,R");
        dos_cluster_open(&c, 0u, 3u, "0:TAIL1,S,R");
        dos_cluster_open(&c, 0u, 4u, "0:TAIL1,S,R");
        if (model == DOS_MODEL_4040) {
            dos_cluster_open(&c, 0u, 5u, "#");
        }
        dos_cluster_open(&c, 0u, 7u, "0:RESIDUE,S,W");
        dos_cluster_write(&c, 0u, 7u, (const uint8_t*)"SHORT", 5u, true);
        dos_cluster_close(&c, 0u, 7u);
        if (model == DOS_MODEL_4040) {
            dos_cluster_close(&c, 0u, 5u);
        }
        for (uint8_t sa = 2u; sa <= 4u; ++sa) {
            dos_cluster_close(&c, 0u, sa);
        }
        ck_assert(c.c_disks[0][0].tail_prov.active);

        const dos_step_t fin_prov = {.op = DOS_STEP_HOST_FINALIZE, .unit = 0u, .flag = false};
        dos_cluster_step(&c, &fin_prov, "host_finalize_preserves_tail_prov");
        const dos_step_t cfg_prov = {.op = DOS_STEP_CONFIG_UNIT, .unit = 0u, .model = model};
        dos_cluster_step(&c, &cfg_prov, "config_unit_preserves_tail_prov");
        const uint8_t stall_rs0[] = {'0', ':', 'R', 'S', 'Z', 'E', 'R', 'O', ',', 'L', ',', 0u};
        dos_cluster_open_bytes(&c, 0u, 2u, stall_rs0, sizeof(stall_rs0));
        ck_assert(dos_stalled(&c.units[0]));
        const dos_step_t rst_prov = {.op = DOS_STEP_RESET_STALLED, .unit = 0u, .unit_mask = 1u};
        dos_cluster_step(&c, &rst_prov, "reset_stalled_preserves_tail_prov");

        // Full `FORMAT` (`N0:CLEANED,CL`) erases the entire image and clears stale `tail_prov`!
        dos_cluster_cmd(&c, 0u, "N0:CLEANED,CL");
        dos_cluster_expect_status_code(&c, 0u, 0u);
        static const rom_oracle_tail_prov_t zero_prov = {0};
        ck_assert_mem_eq(&c.c_disks[0][0].tail_prov, &zero_prov, sizeof(zero_prov));
    }

    // (o) 4040 `MO10` (`DOS_4040/close#L133-L143`): `STY SECTOR` (`0`) precedes `JSR AVCK`, so `71,DIR ERROR`
    // during `MAPOUT` reports `01,00` (not `01,05`) when `SECTOR` was previously nonzero (`B-A:9,0,2,5`)!
    if (model == DOS_MODEL_4040) {
        uint32_t bam18_off = 0u;
        ck_assert(diskimage_sector_offset(c.bank.units[0].slots[0].io.image.type, 18u, 0u, &bam18_off));
        const uint8_t saved_t1_free = c.c_disks[0][0].bytes[bam18_off + 4u];
        c.c_disks[0][0].bytes[bam18_off + 4u] = 99u;
        c.r_disks[0][0][bam18_off + 4u] = 99u;
        dos_cluster_cmd(&c, 0u, "I0");
        dos_cluster_open(&c, 0u, 9u, "#");
        dos_cluster_cmd(&c, 0u, "B-A:9,0,2,5");
        dos_cluster_close(&c, 0u, 9u);
        uint8_t st71[64] = {0};
        bool eoi71 = false;
        (void)dos_status_stage(&c.units[0], st71, sizeof(st71) - 1u, &eoi71);
        ck_assert_ptr_nonnull(strstr((const char*)st71, "71,DIR ERROR,01,00\r"));
        dos_cluster_expect_status_code(&c, 0u, 71u);
        c.c_disks[0][0].bytes[bam18_off + 4u] = saved_t1_free;
        c.r_disks[0][0][bam18_off + 4u] = saved_t1_free;
        dos_cluster_cmd(&c, 0u, "I0");
    }

    // (q) 6504 `HEADER` precedes `SRCH`: when a chained sector links to an out-of-range sector `(1, 99)`,
    // matching disk IDs report `20,READ ERROR` (`NO_HEADER`), whereas a mid-open disk-ID swap reports
    // `29, DISK ID MISMATCH` (`ID_MISMATCH` checked before `SRCH`) across 4040, 8050, and 8250!
    {
        uint8_t chain_payload[600];
        memset(chain_payload, 0x5au, sizeof(chain_payload));
        dos_cluster_open(&c, 0u, 2u, "0:BADLNK,S,W");
        dos_cluster_write(&c, 0u, 2u, chain_payload, sizeof(chain_payload), true);
        dos_cluster_close(&c, 0u, 2u);

        const diskimage_type_t img_t = c.bank.units[0].slots[0].io.image.type;
        const uint8_t d_trk = model == DOS_MODEL_4040 ? 18u : 39u;
        uint32_t d1_off = 0u;
        ck_assert(diskimage_sector_offset(img_t, d_trk, 1u, &d1_off));
        uint8_t s1_trk = 0u, s1_sec = 0u;
        for (unsigned int ent = 0u; ent < 8u; ++ent) {
            const uint8_t* const de = c.c_disks[0][0].bytes + d1_off + ent * 32u + 2u;
            if ((de[0] & 0x07u) != 0u && memcmp(de + 3u, "BADLNK", 6u) == 0) {
                s1_trk = de[1];
                s1_sec = de[2];
                break;
            }
        }
        ck_assert_uint_ne(s1_trk, 0u);
        uint32_t s1_off = 0u, s2_off = 0u;
        ck_assert(diskimage_sector_offset(img_t, s1_trk, s1_sec, &s1_off));
        const uint8_t s2_trk = c.c_disks[0][0].bytes[s1_off];
        const uint8_t s2_sec = c.c_disks[0][0].bytes[s1_off + 1u];
        ck_assert(diskimage_sector_offset(img_t, s2_trk, s2_sec, &s2_off));
        const uint8_t orig_s3_trk = c.c_disks[0][0].bytes[s2_off];
        const uint8_t orig_s3_sec = c.c_disks[0][0].bytes[s2_off + 1u];

        const uint8_t bad_trk = 1u;
        const uint8_t bad_sec = 99u;
        c.c_disks[0][0].bytes[s2_off] = bad_trk;
        c.c_disks[0][0].bytes[s2_off + 1u] = bad_sec;
        c.r_disks[0][0][s2_off] = bad_trk;
        c.r_disks[0][0][s2_off + 1u] = bad_sec;

        uint8_t sink[600];
        dos_cluster_open(&c, 0u, 2u, "0:BADLNK,S,R");
        (void)dos_cluster_read(&c, 0u, 2u, sink, sizeof(sink), 64u, true);
        dos_cluster_expect_status_code(&c, 0u, 20u);

        // Re-open `0:BADLNK,S,R`, consume 200 bytes while keep-alive `TLKACT` prevents DOS 2.7 `CLDCHN`
        // (by swapping ID mid-burst before reading across the sector-2 boundary!), and verify `29`!
        dos_cluster_open(&c, 0u, 2u, "0:BADLNK,S,R");
        (void)dos_cluster_read(&c, 0u, 2u, sink, 200u, 64u, false);
        const uint8_t id_off = model == DOS_MODEL_4040 ? 162u : 24u;
        uint32_t hdr0_off = 0u;
        ck_assert(diskimage_sector_offset(img_t, d_trk, 0u, &hdr0_off));
        const uint8_t prev_id0 = c.c_disks[0][0].bytes[hdr0_off + id_off];
        const uint8_t prev_id1 = c.c_disks[0][0].bytes[hdr0_off + id_off + 1u];
        // Mutate the disk header ID directly without running `IDL1` `CLDCHN` (modeling a hot disk swap while `TLKACT !=
        // 0`).
        c.c_disks[0][0].bytes[hdr0_off + id_off] = (uint8_t)(prev_id0 ^ 0x01u);
        c.r_disks[0][0][hdr0_off + id_off] = (uint8_t)(prev_id0 ^ 0x01u);
        c.oracles[0].disk[0].id[0] = (uint8_t)(prev_id0 ^ 0x01u);
        c.units[0].media_id[0][0] = (uint8_t)(prev_id0 ^ 0x01u);
        (void)dos_cluster_read(&c, 0u, 2u, sink, 400u, 64u, true);
        dos_cluster_expect_status_code(&c, 0u, 29u);

        c.c_disks[0][0].bytes[hdr0_off + id_off] = prev_id0;
        c.r_disks[0][0][hdr0_off + id_off] = prev_id0;
        c.oracles[0].disk[0].id[0] = prev_id0;
        c.units[0].media_id[0][0] = prev_id0;
        c.c_disks[0][0].bytes[hdr0_off + id_off + 1u] = prev_id1;
        c.r_disks[0][0][hdr0_off + id_off + 1u] = prev_id1;
        c.c_disks[0][0].bytes[s2_off] = orig_s3_trk;
        c.c_disks[0][0].bytes[s2_off + 1u] = orig_s3_sec;
        c.r_disks[0][0][s2_off] = orig_s3_trk;
        c.r_disks[0][0][s2_off + 1u] = orig_s3_sec;

        // Also verify `dos_execute_controller_io` directly on `track = 0`: mismatched `HDRS` ID returns `11`
        // (`ID_MISMATCH`), whereas matching `HDRS` ID (populated by `SEEK` on track 1) returns `2` (`NO_HEADER`)!
        dos_ctx_t ctl_ctx = {.unit = &c.units[0], .media = &c.bank, .unit_index = 0u, .trap_armed = true};
        c.units[0].hdr_id[0][0] = 0u;
        c.units[0].hdr_id[0][1] = 0u;
        c.units[0].hdr_ts[0][0] = 0u;
        c.units[0].hdr_ts[0][1] = 0u;
        rom_oracle_write(&c.oracles[0], 0x1021u, 0u);
        rom_oracle_write(&c.oracles[0], 0x1022u, 0u);
        rom_oracle_write(&c.oracles[0], 0x1023u, 0u);
        rom_oracle_write(&c.oracles[0], 0x1024u, 0u);
        rom_oracle_write(&c.oracles[0], 0x1003u, DOS_JOB_READ);
        ck_assert_uint_eq(rom_oracle_read(&c.oracles[0], 0x1003u), DOS_CTL_ID_MISMATCH);
        ck_assert_uint_eq(dos_execute_controller_io(&ctl_ctx, DOS_JOB_READ, 0u), DOS_CTL_ID_MISMATCH);

        c.units[0].hdr_ts[0][0] = 1u;
        rom_oracle_write(&c.oracles[0], 0x1023u, 1u);
        rom_oracle_write(&c.oracles[0], 0x1003u, DOS_JOB_SEEK);
        ck_assert_uint_eq(dos_execute_controller_io(&ctl_ctx, DOS_JOB_SEEK, 0u), DOS_CTL_OK);

        c.units[0].hdr_ts[0][0] = 0u;
        rom_oracle_write(&c.oracles[0], 0x1023u, 0u);
        rom_oracle_write(&c.oracles[0], 0x1003u, DOS_JOB_READ);
        ck_assert_uint_eq(rom_oracle_read(&c.oracles[0], 0x1003u), DOS_CTL_NO_HEADER);
        ck_assert_uint_eq(dos_execute_controller_io(&ctl_ctx, DOS_JOB_READ, 0u), DOS_CTL_NO_HEADER);
    }

    // (r) Unified `dos_host.c` bus/idle regressions:
    // 1. Custom `LSNADR`/`TLKADR` on `dos_unit_t` is preserved across `dos_open` and `dos_input_dispatch`.
    // 2. `dos_output_stage` followed by a DOS 2.7 media-swap `CLDCHN` before `dos_output_get` retires cleanly without
    //    tripping `vet(sa != DOS_UNUSED)`!
    // 3. Mid-`FORMAT` unmount between cooperative slices reports `21,READ ERROR` (`01,01,1` on DOS 2.7, `01,00` on
    // 4040).
    {
        const uint16_t lsn_addr = rom_oracle_addrs(&c.oracles[0])->lsnadr;
        const uint16_t tlk_addr = rom_oracle_addrs(&c.oracles[0])->tlkadr;
        c.units[0].lsnadr = 0x2cu;
        c.units[0].tlkadr = 0x4cu;
        rom_oracle_write(&c.oracles[0], lsn_addr, 0x2cu);
        rom_oracle_write(&c.oracles[0], tlk_addr, 0x4cu);
        dos_open(&c.units[0], &c.bank, 0u, 2u, (const uint8_t*)"#", 1u);
        ck_assert_int_eq(rom_oracle_command(&c.oracles[0], 2u, true, (const uint8_t*)"#", 1u), ROM_ORACLE_IDLE);
        ck_assert_uint_eq(c.units[0].lsnadr, 0x2cu);
        ck_assert_uint_eq(c.units[0].tlkadr, 0x4cu);
        dos_cluster_assert_parity(&c, "custom_lsnadr_preserved");
        (void)dos_close(&c.units[0], &c.bank, model, 2u);
        ck_assert_int_eq(rom_oracle_close(&c.oracles[0], 2u), ROM_ORACLE_IDLE);
        c.units[0].lsnadr = 0x28u;
        c.units[0].tlkadr = 0x48u;
        rom_oracle_write(&c.oracles[0], lsn_addr, 0x28u);
        rom_oracle_write(&c.oracles[0], tlk_addr, 0x48u);

        // Stage a byte on an open reader, trigger DOS 2.7 `WPSW -> CLDCHN` via disk swap, then call `dos_output_get`!
        dos_cluster_open(&c, 0u, 2u, "0:BADLNK,S,R");
        uint8_t stg_buf[8];
        bool stg_eoi = false;
        dos_source_t stg_src = {0};
        const unsigned int stg_n =
            dos_output_stage(&c.units[0], &c.bank, 2u, stg_buf, sizeof(stg_buf), &stg_eoi, &stg_src);
        ck_assert_uint_gt(stg_n, 0u);
        const dos_step_t swap_close = {.op = DOS_STEP_SWAP_DISK_ID, .unit = 0u, .drive = 0u, .disk_id = {'S', 'W'}};
        dos_cluster_step(&c, &swap_close, "swap_closes_staged_channel_on_dos27");
        if (model != DOS_MODEL_4040) {
            ck_assert_uint_eq(c.units[0].lintab[2], DOS_UNUSED);
            dos_output_get(&c.units[0], &c.bank, model, stg_src, stg_n);
        } else {
            dos_cluster_close(&c, 0u, 2u);
        }
        dos_cluster_assert_parity(&c, "after_staged_channel_cldchn_commit");

        // Regression: partial non-EOI command bytes left in `CMDBUF` must not be prepended to `dos_open()`.
        dos_open(&c.units[0], &c.bank, 0u, 15u, (const uint8_t*)"I0", 2u);
        dos_input_address(&c.units[0], &c.bank, model, 0x6fu, true);
        dos_input_put(&c.units[0], (uint8_t)'B', false);
        dos_input_put(&c.units[0], (uint8_t)'A', false);
        dos_input_put(&c.units[0], (uint8_t)'D', false);
        dos_open(&c.units[0], &c.bank, 0u, 4u, (const uint8_t*)"#", 1u);
        ck_assert_uint_ne(c.units[0].lintab[4], DOS_UNUSED);
        ck_assert(dos_close(&c.units[0], &c.bank, model, 4u));

        // Regression: synchronous `CLOSE` after a `WPSW` swap latched while `cmdwat` was active must run
        // `IDLE`/`VIDLE` housekeeping (`CLDCHN`) on DOS 2.7, closing sibling open channels on that drive.
        dos_open(&c.units[0], &c.bank, 0u, 2u, (const uint8_t*)"0:BADLNK,S,R", 12u);
        dos_open(&c.units[0], &c.bank, 0u, 3u, (const uint8_t*)"0:BADLNK,S,R", 12u);
        ck_assert_uint_ne(c.units[0].lintab[2], DOS_UNUSED);
        ck_assert_uint_ne(c.units[0].lintab[3], DOS_UNUSED);
        dos_input_address(&c.units[0], &c.bank, model, 0x6fu, true);
        dos_input_put(&c.units[0], (uint8_t)'I', false);
        dos_input_put(&c.units[0], (uint8_t)'0', true);
        ck_assert(c.units[0].cmdwat);
        ++c.bank.units[0].slots[0].identity;
        ck_assert(dos_close(&c.units[0], &c.bank, model, 2u));
        ck_assert_uint_eq(c.units[0].lintab[2], DOS_UNUSED);
        if (model != DOS_MODEL_4040) {
            ck_assert_uint_eq(c.units[0].lintab[3], DOS_UNUSED);
        } else {
            ck_assert(dos_close(&c.units[0], &c.bank, model, 3u));
        }

        // Mid-`FORMAT` unmount on C (`dos_format_work` slice boundary) reports `21,READ ERROR,01,01,1` (DOS 2.7) /
        // `01,00` (4040)!
        dos_input_address(&c.units[0], &c.bank, model, 0x6fu, true);
        const char* const mfmt = "N1:MIDUNM,MU";
        for (size_t i = 0u; mfmt[i] != '\0'; ++i) {
            dos_input_put(&c.units[0], (uint8_t)mfmt[i], mfmt[i + 1u] == '\0');
        }
        dos_input_dispatch(&c.units[0], &c.bank, 0u);
        ck_assert(dos_work_pending(&c.units[0]));
        dos_work(&c.units[0], &c.bank);
        c.c_disks[0][1].mounted = false;
        c.bank.units[0].slots[1] = (dos_media_slot_t){0};
        while (dos_work_pending(&c.units[0])) {
            dos_work(&c.units[0], &c.bank);
        }
        uint8_t mf_st[64] = {0};
        bool mf_eoi = false;
        (void)dos_status_stage(&c.units[0], mf_st, sizeof(mf_st) - 1u, &mf_eoi);
        ck_assert_ptr_nonnull(
            strstr((const char*)mf_st, model == DOS_MODEL_4040 ? "21,READ ERROR,01,00\r" : "21,READ ERROR,01,01,1\r"));
    }

    dos_cluster_cleanup(&c);

    // (m) Host safety regression (`invalid WATJOB index 63`): issuing a channel-15 command (`FREICH`) while a
    // multi-page `LOAD "$"` stream is open on `SA 0` (or reading `> 256` bytes from `OPEN 0, "#"`) must unwind
    // cleanly with `61, FILE NOT OPEN` in `dos_dblbuf` without crashing or corrupting memory under ASan/UBSan!
    setup_single_unit(&c, model, DOS_CORPUS_RICH_DIR);
    dos_open(&c.units[0], &c.bank, 0u, 0u, (const uint8_t*)"$0", 2u);
    // `CLOSE 1` calls `FREICH` (`LINTAB[IRSA] = $FF`) without touching `SA 0`, `DRVNUM`, or `CMDBUF[1] = '*'`,
    // so refilling `SA 0` at `GETDIR -> DIR1 -> FNDFIL -> NXTBUF -> RDBYT` hits `dos_dblbuf` with `BUF1 == $FF`!
    (void)dos_close(&c.units[0], &c.bank, model, 1u);
    unsigned int total_dn = 0u;
    for (unsigned int burst = 0u; burst < 128u; ++burst) {
        uint8_t dbuf[7];
        bool deoi = false;
        dos_source_t dsrc = {0};
        const unsigned int dn = dos_output_stage(&c.units[0], &c.bank, 0u, dbuf, sizeof(dbuf), &deoi, &dsrc);
        if (dn == 0u) {
            break;
        }
        total_dn += dn;
        dos_output_get(&c.units[0], &c.bank, model, dsrc, dn);
    }
    uint8_t sbuf[64];
    bool seoi = false;
    const unsigned int sn = dos_status_stage(&c.units[0], sbuf, sizeof(sbuf), &seoi);
    ck_assert_msg(sn > 3u && memcmp(sbuf, "61,", 3u) == 0, "total_dn=%u sn=%u sbuf='%.*s'", total_dn, sn, (int)sn,
                  (const char*)sbuf);
    ck_assert_uint_eq(c.units[0].linuse, DOS_LINUSE_INIT);
    ck_assert_uint_eq(c.units[0].bufuse, DOS_BUFUSE_INIT);
    dos_status_get(&c.units[0], model, sn);

    dos_open(&c.units[0], &c.bank, 0u, 0u, (const uint8_t*)"#", 1u);
    for (unsigned int burst = 0u; burst < 8u; ++burst) {
        uint8_t dbuf[64];
        bool deoi = false;
        dos_source_t dsrc = {0};
        const unsigned int dn = dos_output_stage(&c.units[0], &c.bank, 0u, dbuf, sizeof(dbuf), &deoi, &dsrc);
        if (dn == 0u) {
            break;
        }
        dos_output_get(&c.units[0], &c.bank, model, dsrc, dn);
    }
    const unsigned int sn2 = dos_status_stage(&c.units[0], sbuf, sizeof(sbuf), &seoi);
    ck_assert_uint_gt(sn2, 3u);
    ck_assert_mem_eq(sbuf, "00,", 3u);
    ck_assert(dos_close(&c.units[0], &c.bank, model, 0u));
    ck_assert_uint_eq(c.units[0].linuse, DOS_LINUSE_INIT);
    ck_assert_uint_eq(c.units[0].bufuse, DOS_BUFUSE_INIT);
    dos_cluster_cleanup(&c);

    // (n) Additional reachable branches surfaced by independent `fw` vs. `fw-soak` comparison:
    // - `SCRATCH` skipping an open file via `TSTCHN` (`dos_tstflg.c:90-93`)
    // - `CPYDTD` (`C0=1`) appending into a `> 4`-sector destination directory (`dos_copyall.c:80`)
    // - Synchronous 1-block `WR60` `ADDREL` (`dos_rel2.c:95-98`)
    // - DOS 2.7 `INTTS` exhausted-disk `67,ILLEGAL TRACK OR SECTOR` (`dos_tstfnd.c:148`)
    setup_single_unit(&c, model, DOS_CORPUS_RICH_DIR);
    dos_cluster_open(&c, 0u, 2u, "0:F00,S,R");
    dos_cluster_cmd(&c, 0u, "S0:F00");
    dos_cluster_expect_status_code(&c, 0u, 1u);
    dos_cluster_close(&c, 0u, 2u);
    dos_cluster_cmd(&c, 0u, "C0=1");
    dos_cluster_expect_status_code(&c, 0u, 0u);
    const uint8_t sync_rel[] = {'1', ':', 'S', 'Y', 'N', 'R', 'E', 'L', ',', 'L', ',', 200u};
    dos_cluster_open_bytes(&c, 0u, 4u, sync_rel, sizeof(sync_rel));
    const uint8_t p_rec2[] = {'P', 4u, 2u, 0u, 1u};
    dos_cluster_cmd_bytes(&c, 0u, p_rec2, sizeof(p_rec2));
    dos_cluster_write(&c, 0u, 4u, (const uint8_t*)"Z", 1u, true);
    dos_cluster_close(&c, 0u, 4u);
    dos_cluster_cleanup(&c);

    setup_single_unit(&c, model, DOS_CORPUS_NEAR_FULL);
    uint8_t fill_buf[254 * 19];
    memset(fill_buf, 'E', sizeof(fill_buf));
    dos_cluster_open(&c, 0u, 2u, "0:EXHAUST,S,W");
    dos_cluster_write(&c, 0u, 2u, fill_buf, sizeof(fill_buf), true);
    dos_cluster_expect_status_code(&c, 0u, 72u);
    dos_cluster_open(&c, 0u, 3u, "0:AFTERFULL,S,W");
    dos_cluster_expect_status_code(&c, 0u, model == DOS_MODEL_4040 ? 72u : 67u);
    dos_cluster_cleanup(&c);

    // Closing on a sector boundary borrows from the high block-count byte.
    setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
    static const uint8_t exact_256_blocks[254u * 256u] = {0};
    dos_cluster_open(&c, 0u, 2u, "0:LARGE,S,W");
    dos_cluster_write(&c, 0u, 2u, exact_256_blocks, sizeof(exact_256_blocks), true);
    dos_cluster_expect_status_code(&c, 0u, 0u);
    const uint8_t large_channel = dos_find_channel(&c.units[0], 2u);
    ck_assert_uint_ne(large_channel, DOS_UNUSED);
    ck_assert_uint_eq(c.units[0].nbkl[large_channel], 0u);
    ck_assert_uint_ne(c.units[0].nbkh[large_channel], 0u);
    dos_cluster_close(&c, 0u, 2u);
    dos_cluster_expect_status_code(&c, 0u, 0u);
    dos_cluster_cleanup(&c);

    if (model != DOS_MODEL_4040) {
        // A corrupt BAM can claim an oversized track range and overflow MBAM.
        setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
        uint32_t bam_off = 0u;
        ck_assert(diskimage_sector_offset(c.bank.units[0].slots[0].io.image.type, 38u, 0u, &bam_off));
        c.c_disks[0][0].bytes[bam_off + 4u] = 0u;
        c.r_disks[0][0][bam_off + 4u] = 0u;
        c.c_disks[0][0].bytes[bam_off + 5u] = 77u;
        c.r_disks[0][0][bam_off + 5u] = 77u;
        dos_cluster_cmd(&c, 0u, "I0");
        dos_cluster_cmd(&c, 0u, "B-A:0,55,0");
        dos_cluster_expect_status_code(&c, 0u, 67u);
        dos_cluster_cleanup(&c);

        // A gap between linked BAM ranges rejects a track after reading the next page.
        setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
        ck_assert(diskimage_sector_offset(c.bank.units[0].slots[0].io.image.type, 38u, 3u, &bam_off));
        c.c_disks[0][0].bytes[bam_off + 4u] = 60u;
        c.r_disks[0][0][bam_off + 4u] = 60u;
        dos_cluster_cmd(&c, 0u, "I0");
        dos_cluster_cmd(&c, 0u, "B-A:0,55,0");
        dos_cluster_expect_status_code(&c, 0u, 67u);
        dos_cluster_cleanup(&c);
    }

    // (s) Cold read-only mount on an empty unit and protected-to-protected disk swap:
    // 1. Cold read-only mount after `DOS_STEP_CONFIG_UNIT` must match `WPSW` on both C and oracle.
    // 2. Replacing an initialized write-protected disk with another write-protected disk must still
    //    generate a 6504 `IRQ2` optical edge and close open channels via `CLDCHN` on DOS 2.7.
    dos_cluster_init(&c);
    const dos_step_t cfg_empty = {.op = DOS_STEP_CONFIG_UNIT, .unit = 0u, .model = model};
    dos_cluster_step(&c, &cfg_empty, "cold_empty_unit");
    const dos_step_t mount_ro = {
        .op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 0u, .corpus = DOS_CORPUS_RICH_DIR, .flag = true};
    dos_cluster_step(&c, &mount_ro, "cold_readonly_mount");
    dos_cluster_cmd(&c, 0u, "I0");
    dos_cluster_open(&c, 0u, 2u, "0:F00,S,R");
    const dos_step_t wp_swap = {.op = DOS_STEP_SWAP_DISK_ID, .unit = 0u, .drive = 0u, .disk_id = {'P', '2'}};
    dos_cluster_step(&c, &wp_swap, "protected_to_protected_swap");
    if (model != DOS_MODEL_4040) {
        ck_assert_uint_eq(c.units[0].lintab[2], DOS_UNUSED);
    } else {
        dos_cluster_close(&c, 0u, 2u);
    }
    dos_cluster_cleanup(&c);
}
END_TEST

/** Deterministic ROM-differential scenarios for sliced bulk scans, REL edges, and directory boundaries. */
START_TEST(det_sliced_scans) {
    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + _i);
    {
        setup_single_unit(&c, model, DOS_CORPUS_REL_COMPLEX);
        const diskimage_type_t img_type = c.bank.units[0].slots[0].io.image.type;

        // 1. `dos_tst2`: `P` command with `SA = 15` (`CMDSA -> ERRSA -> 64,FILE TYPE MISMATCH`)
        //    and `SA = 0x22 > MAXSA` (`sa &= 0x0f -> SA 2`).
        const uint8_t p_cmdsa[] = {'P', 15u, 1u, 0u, 1u};
        dos_cluster_cmd_bytes(&c, 0u, p_cmdsa, sizeof(p_cmdsa));
        dos_cluster_expect_status_code(&c, 0u, 64u);
        dos_cluster_open(&c, 0u, 2u, "0:REL17,L");
        const uint8_t p_high_sa[] = {'P', 0x22u, 2u, 0u, 1u};
        dos_cluster_cmd_bytes(&c, 0u, p_high_sa, sizeof(p_high_sa));
        dos_cluster_expect_status_code(&c, 0u, 0u);
        // Untyped `APPEND` (`",A"`) on an existing `REL` file hits `dos_open.c:204` (`64,FILE TYPE MISMATCH`).
        dos_cluster_open(&c, 0u, 3u, "0:REL17,A");
        dos_cluster_expect_status_code(&c, 0u, 64u);
        dos_cluster_close(&c, 0u, 2u);

        // 2. `dos_rel1` (`nrbuf` dirty swap) and `dos_rel4` (`fndlst` all-zero record):
        //    Write across two data sectors on `REL254` so both `buf0` and `buf1` carry `WRITE` `LSTJOB`,
        //    then position back so `dos_nrbuf` flushes the dirty inactive buffer (`dos_rel1.c:119-120`).
        dos_cluster_open(&c, 0u, 2u, "0:REL254,L");
        uint8_t r254_payload[250];
        memset(r254_payload, 'W', sizeof(r254_payload));
        const uint8_t p_r1[] = {'P', 2u, 1u, 0u, 1u};
        const uint8_t p_r2[] = {'P', 2u, 2u, 0u, 1u};
        const uint8_t p_r3[] = {'P', 2u, 3u, 0u, 1u};
        dos_cluster_cmd_bytes(&c, 0u, p_r1, sizeof(p_r1));
        dos_cluster_write(&c, 0u, 2u, r254_payload, sizeof(r254_payload), true);
        dos_cluster_cmd_bytes(&c, 0u, p_r2, sizeof(p_r2));
        dos_cluster_write(&c, 0u, 2u, r254_payload, sizeof(r254_payload), true);
        dos_cluster_cmd_bytes(&c, 0u, p_r3, sizeof(p_r3));
        dos_cluster_write(&c, 0u, 2u, r254_payload, sizeof(r254_payload), true);
        dos_cluster_cmd_bytes(&c, 0u, p_r1, sizeof(p_r1));
        uint8_t r254_rd[16];
        (void)dos_cluster_read(&c, 0u, 2u, r254_rd, sizeof(r254_rd), 16u, false);
        dos_cluster_close(&c, 0u, 2u);

        // Zero-fill record 2 of `REL17` on disk (replacing its `$FF` marker with `$00`) so `P`
        // to record 2 drives `FNDLST` all the way to `*r2_inout == 0` (`dos_rel4.c:76-77`).
        {
            const uint8_t dir_trk = c.units[0].dirtrk;
            uint32_t dir_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, dir_trk, 1u, &dir_off));
            // `REL1` (`entry 0`) has `RS = 1`; `REL17` (`entry 1`) is at `dir_off + 34`.
            const uint8_t r17_trk = c.c_disks[0][0].bytes[dir_off + 34u + 1u];
            const uint8_t r17_sec = c.c_disks[0][0].bytes[dir_off + 34u + 2u];
            uint32_t d_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, r17_trk, r17_sec, &d_off));
            memset(&c.c_disks[0][0].bytes[d_off + 2u + 17u], 0x00, 17u);
            memset(&c.r_disks[0][0][d_off + 2u + 17u], 0x00, 17u);
            dos_cluster_cmd(&c, 0u, "I0");
            dos_cluster_open(&c, 0u, 2u, "0:REL17,L");
            dos_cluster_cmd_bytes(&c, 0u, p_r2, sizeof(p_r2));
            (void)dos_cluster_read(&c, 0u, 2u, r254_rd, 4u, 4u, true);
            dos_cluster_expect_status_code(&c, 0u, 0u);
            dos_cluster_close(&c, 0u, 2u);
        }

        // `SCRATCH` on a `REL` file with `>= 17` side sectors (`CHAIN_SCRATCH_SIDE` yield, `dos_scrtch.c:42`):
        {
            const uint8_t dir_trk = c.units[0].dirtrk;
            uint32_t dir_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, dir_trk, 1u, &dir_off));
            uint8_t* const c_ent = &c.c_disks[0][0].bytes[dir_off + 2u];
            uint8_t* const r_ent = &c.r_disks[0][0][dir_off + 2u];
            const uint8_t ss0_trk = c_ent[19];
            const uint8_t ss0_sec = c_ent[20];
            uint32_t prev_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, ss0_trk, ss0_sec, &prev_off));
            for (uint8_t s = 0u; s < 17u; ++s) {
                const uint8_t nt = 2u;
                const uint8_t ns = s;
                c.c_disks[0][0].bytes[prev_off] = nt;
                c.c_disks[0][0].bytes[prev_off + 1u] = ns;
                c.r_disks[0][0][prev_off] = nt;
                c.r_disks[0][0][prev_off + 1u] = ns;
                ck_assert(diskimage_sector_offset(img_type, nt, ns, &prev_off));
                c.c_disks[0][0].bytes[prev_off] = 0u;
                c.c_disks[0][0].bytes[prev_off + 1u] = 0x10u;
                c.r_disks[0][0][prev_off] = 0u;
                c.r_disks[0][0][prev_off + 1u] = 0x10u;
            }
            (void)r_ent;
            dos_cluster_cmd(&c, 0u, "I0");
            dos_cluster_cmd(&c, 0u, "S0:REL1");
            dos_cluster_expect_status_code(&c, 0u, 1u);
        }
        dos_cluster_cleanup(&c);

        // 3. `dos_opchnl` (`OPNWCH` side-sector buffer exhaustion `157-158`):
        //    4 `SEQ` readers (`8` buffers) + `IRSA` (`2` buffers during `OPEN`) leave `2` free buffers;
        //    creating a `REL` file acquires both in `GETWCH` and fails `GETBUF` for `SS` -> `70,NO CHANNEL`!
        setup_single_unit(&c, model, DOS_CORPUS_RICH_DIR);
        dos_cluster_open(&c, 0u, 2u, "0:F00,S,R");
        dos_cluster_open(&c, 0u, 3u, "0:F03,S,R");
        dos_cluster_open(&c, 0u, 4u, "0:F06,S,R");
        dos_cluster_open(&c, 0u, 5u, "0:F09,S,R");
        const uint8_t rel_no_ss[] = {'0', ':', 'N', 'O', 'S', 'S', ',', 'L', ',', 10u};
        dos_cluster_open_bytes(&c, 0u, 6u, rel_no_ss, sizeof(rel_no_ss));
        dos_cluster_expect_status_code(&c, 0u, 70u);

        // Reset channel tables cleanly via `UJ` (`GBERR -> RELBUF` leaves `LINTAB[6]` with unassigned
        // buffers, so `CLOSE` or `CLDCHN` on `SA 6` would alias `LSTJOB+$FF` on ROM).
        dos_cluster_cmd(&c, 0u, "UJ");
        dos_cluster_open(&c, 0u, 0u, "0:F00,S,R");
        uint8_t sa0_seq[32];
        (void)dos_cluster_read(&c, 0u, 0u, sa0_seq, sizeof(sa0_seq), 16u, true);
        dos_cluster_close(&c, 0u, 0u);

        // Filtered `$` directory without colon (`$F0*`, `dos_open.c:477-479`), and `OPWRIT` on `SA 1`
        // (`dos_open.c:282`):
        dos_cluster_open(&c, 0u, 0u, "$F0*");
        uint8_t dir_bytes[256];
        (void)dos_cluster_read(&c, 0u, 0u, dir_bytes, sizeof(dir_bytes), 32u, true);
        dos_cluster_close(&c, 0u, 0u);
        dos_cluster_open(&c, 0u, 1u, "0:SAVPRG");
        dos_cluster_write(&c, 0u, 1u, (const uint8_t*)"\x01\x04XYZ", 5u, true);
        dos_cluster_close(&c, 0u, 1u);
        dos_cluster_expect_status_code(&c, 0u, 0u);

        // `dos_parsex` (`PRSCLN` comma before colon `R0,X:A=B` -> `34` and `SIMPRS` with colon `V0:` / `I0:` -> `00`):
        dos_cluster_cmd(&c, 0u, "R0,X:A=B");
        dos_cluster_expect_status_code(&c, 0u, 34u);
        dos_cluster_cmd(&c, 0u, "I0:");
        dos_cluster_expect_status_code(&c, 0u, 0u);
        // `dos_setdrv`: `R:NEW=0:SAVPRG` (`cmdbuf[x] == ':'` in `dos_onedrv` `73-74`):
        dos_cluster_cmd(&c, 0u, "R:RENPRG=0:SAVPRG");
        dos_cluster_expect_status_code(&c, 0u, 0u);

        // `dos_block`: `B-A` next-track wrap (`188`) and `B-P` without colon (`B-P 5 10`, `239`):
        dos_cluster_open(&c, 0u, 5u, "#");
        dos_cluster_cmd(&c, 0u, "B-P 5 10");
        dos_cluster_expect_status_code(&c, 0u, 0u);
        dos_cluster_close(&c, 0u, 5u);
        // Allocate every sector on track 1 (`21` on 4040, `29` on 8050/8250), then request `B-A:0,1,0`
        // so `B-A` wraps to track 2 (`65,NO BLOCK,02,00`):
        const uint8_t trk1_secs = dos_maxsec(&c.units[0], 1u);
        for (uint8_t s = 0u; s < trk1_secs; ++s) {
            char ba_cmd[24];
            snprintf(ba_cmd, sizeof(ba_cmd), "B-A:0,1,%u", s);
            dos_cluster_cmd(&c, 0u, ba_cmd);
        }
        dos_cluster_cmd(&c, 0u, "B-A:0,1,0");
        {
            uint8_t ba_st[64] = {0};
            bool ba_eoi = false;
            (void)dos_status_stage(&c.units[0], ba_st, sizeof(ba_st) - 1u, &ba_eoi);
            ck_assert_ptr_nonnull(strstr((const char*)ba_st, ",02,"));
        }
        dos_cluster_expect_status_code(&c, 0u, 65u);

        // `dos_jobs`: `VNERR` (`73,CBM DOS`) and `MAXSEC` (`66,ILLEGAL TRACK AND SECTOR`) on `WRITE`:
        dos_cluster_open(&c, 0u, 5u, "#");
        dos_cluster_cmd(&c, 0u, "B-W:5,0,1,99");
        dos_cluster_expect_status_code(&c, 0u, 66u);
        {
            const uint8_t bam_trk = model == DOS_MODEL_4040 ? 18u : 38u;
            uint32_t boff = 0u;
            ck_assert(diskimage_sector_offset(img_type, bam_trk, 0u, &boff));
            const uint8_t saved_ver = c.c_disks[0][0].bytes[boff + 2u];
            c.c_disks[0][0].bytes[boff + 2u] = 0x55u;
            c.r_disks[0][0][boff + 2u] = 0x55u;
            dos_cluster_cmd(&c, 0u, "I0");
            if (model != DOS_MODEL_4040) {
                // On DOS 2.7, `INITDR` checks `(39, 0)` and loads BAM lazily on `SETMAP`; open a `W` file or `B-A`
                // first so `(38, 0)` is cached!
                dos_cluster_cmd(&c, 0u, "B-A:0,1,0");
            }
            dos_cluster_open(&c, 0u, 5u, "#");
            dos_cluster_cmd(&c, 0u, "B-W:5,0,2,0");
            dos_cluster_expect_status_code(&c, 0u, 73u);
            c.c_disks[0][0].bytes[boff + 2u] = saved_ver;
            c.r_disks[0][0][boff + 2u] = saved_ver;
            dos_cluster_cmd(&c, 0u, "I0");
        }
        dos_cluster_cleanup(&c);

        // 4. `dos_open` (`APPEND` exact-254 `WRT0`, 2-slice `APPEND` completion, and 1-block + 20-block cyclic stalls),
        //    `dos_verdir` (short `V0` and 4040 cyclic stall), `dos_scrtch` (cyclic stall), `dos_rename` (cyclic `COPY`
        //    stall), and `dos_close` (`@:` replacement entry with corrupt `new_trk == 0` -> `67,ILLEGAL TRACK OR
        //    SECTOR`):
        setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
        // Short `V0` (`dos_verdir.c:43`) and `C1:*=0:*` (`dos_copyall.c:80`):
        dos_cluster_open(&c, 0u, 2u, "0:EX254,S,W");
        uint8_t payload_254[254];
        memset(payload_254, 'A', sizeof(payload_254));
        dos_cluster_write(&c, 0u, 2u, payload_254, sizeof(payload_254), true);
        dos_cluster_close(&c, 0u, 2u);
        dos_cluster_cmd(&c, 0u, "V0");
        dos_cluster_expect_status_code(&c, 0u, 0u);
        dos_cluster_cmd(&c, 0u, "C1:*=0:*");
        dos_cluster_expect_status_code(&c, 0u, 0u);

        // `APPEND` on exact 254-byte sector (`LSTCHR == 0xFF`) triggers `dos_wrt0` (`dos_open.c:396-397`):
        dos_cluster_open(&c, 0u, 2u, "0:EX254,S,A");
        dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"B", 1u, true);
        dos_cluster_close(&c, 0u, 2u);
        dos_cluster_expect_status_code(&c, 0u, 0u);

        // 20-sector `SEQ` file (`20 * 254 - 10` bytes): `APPEND` yields in `dos_append_start`, finishes reading
        // in slice 2 (`ctx->sector_io_count != 0` at `dos_open.c:386`), and runs `append_finish` in slice 3!
        dos_cluster_open(&c, 0u, 2u, "0:LONGAP,S,W");
        uint8_t payload_20s[19u * 254u + 100u];
        memset(payload_20s, 'L', sizeof(payload_20s));
        dos_cluster_write(&c, 0u, 2u, payload_20s, sizeof(payload_20s), true);
        dos_cluster_close(&c, 0u, 2u);
        dos_cluster_open(&c, 0u, 2u, "0:LONGAP,S,A");
        dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"+", 1u, true);
        dos_cluster_close(&c, 0u, 2u);
        dos_cluster_expect_status_code(&c, 0u, 0u);

        // Corrupt `@:` replacement directory entry with `dirent[26] = 0` (`new_trk == 0`, `dos_close.c:217-219`):
        dos_cluster_open(&c, 0u, 2u, "@0:EX254,S,W");
        dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"R", 1u, true);
        {
            uint32_t d_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, c.units[0].dirtrk, 1u, &d_off));
            c.c_disks[0][0].bytes[d_off + 2u + 26u] = 0u;
            c.r_disks[0][0][d_off + 2u + 26u] = 0u;
        }
        dos_cluster_close(&c, 0u, 2u);
        dos_cluster_expect_status_code(&c, 0u, 67u);

        // Cyclic 1-sector `EX254` (tail links back to itself) hits `dos_open.c:381` (`dos_append_work` stall),
        // `dos_rename.c:157` (`COPY` stall), `dos_scrtch.c:118` (`SCRATCH` stall), and 4040 `dos_verdir.c:133`
        // (`VALIDATE` stall)!
        {
            uint32_t d_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, c.units[0].dirtrk, 1u, &d_off));
            // Entry 0 (`EX254`) at `d_off + 2`: restore `$81` (`SEQ` closed) and point block 0 at itself!
            c.c_disks[0][0].bytes[d_off + 2u] = 0x81u;
            c.r_disks[0][0][d_off + 2u] = 0x81u;
            const uint8_t t0 = c.c_disks[0][0].bytes[d_off + 2u + 1u];
            const uint8_t s0 = c.c_disks[0][0].bytes[d_off + 2u + 2u];
            uint32_t loop0_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, t0, s0, &loop0_off));
            c.c_disks[0][0].bytes[loop0_off] = t0;
            c.c_disks[0][0].bytes[loop0_off + 1u] = s0;
            c.r_disks[0][0][loop0_off] = t0;
            c.r_disks[0][0][loop0_off + 1u] = s0;

            dos_cluster_cmd(&c, 0u, "I0");
            const dos_step_t rst_u0 = {.op = DOS_STEP_RESET_STALLED, .unit = 0u, .unit_mask = 1u};
            dos_cluster_open(&c, 0u, 2u, "0:EX254,S,A");
            ck_assert(dos_stalled(&c.units[0]));
            dos_cluster_step(&c, &rst_u0, "reset_after_ex254_append_stall");

            // `APPEND` cleared bit 7 (`$80`) on disk before stalling; restore `$81` so `V0` and `S0` walk the cyclic
            // chain.
            c.c_disks[0][0].bytes[d_off + 2u] = 0x81u;
            c.r_disks[0][0][d_off + 2u] = 0x81u;
            if (model == DOS_MODEL_4040) {
                dos_cluster_cmd(&c, 0u, "V0");
                ck_assert(dos_stalled(&c.units[0]));
                dos_cluster_step(&c, &rst_u0, "reset_after_4040_val_stall");
            }

            dos_cluster_cmd(&c, 0u, "S0:EX254");
            ck_assert(dos_stalled(&c.units[0]));
            dos_cluster_step(&c, &rst_u0, "reset_after_scratch_stall");
        }
        dos_cluster_cleanup(&c);

        // 5. `dos_tstfnd` (`NXTDS` upper/lower bounce exhaustion `52, 60` and corrupt BAM `FNDNXT`/`INTTS` `106, 161`):
        for (unsigned int upper = 0u; upper < 2u; ++upper) {
            setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
            // Allocate every non-directory block except 2 blocks on `dirtrk + 1` (`upper = 1`) or `dirtrk - 1` (`upper
            // = 0`), then `OPEN W` (consumes block 1) and write 300 bytes (consumes block 2 at `254`, then bounces to
            // exhaustion at `508`)!
            const uint8_t keep_trk =
                upper != 0u ? (uint8_t)(c.units[0].dirtrk + 1u) : (uint8_t)(c.units[0].dirtrk - 1u);
            dos_ctx_t bctx = {.unit = &c.units[0], .media = &c.bank, .unit_index = 0u, .trap_armed = true};
            if (setjmp(bctx.cmderr_env) != 0) {
                ck_abort_msg("unexpected CMDERR priming BAM (upper=%u): %.32s", upper,
                             (const char*)&c.units[0].bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET]);
            }
            c.units[0].drvnum = 0u;
            dos_initdr(&bctx);
            for (uint8_t t = 1u; t < c.units[0].maxtrk; ++t) {
                if (t == c.units[0].dirtrk) {
                    continue;
                }
                const uint8_t ms = dos_maxsec(&c.units[0], t);
                for (uint8_t s = 0u; s < ms; ++s) {
                    if (t == keep_trk && s < 2u) {
                        continue;
                    }
                    c.units[0].track = t;
                    c.units[0].sector = s;
                    dos_usedts(&bctx);
                }
            }
            dos_mo10(&bctx, 0u);
            memcpy(c.r_disks[0][0], c.c_disks[0][0].bytes, c.c_disks[0][0].size);
            dos_cluster_cmd(&c, 0u, "I0");

            dos_cluster_open(&c, 0u, 2u, "0:BOUNCE,S,W");
            uint8_t b520[520];
            memset(b520, 'X', sizeof(b520));
            dos_cluster_write(&c, 0u, 2u, b520, sizeof(b520), true);
            dos_cluster_expect_status_code(&c, 0u, 72u);

            // Corrupt BAM on `keep_trk`: set `free_count = 2` with only bit `0` set
            // so `INTTS` takes `(keep_trk, 0)` and `NXTTS -> FNDNXT` hits `71,DIR ERROR`,
            // then on DOS 2.7 `OPEN W` again with `free_count = 1` and zero bits hits `INTTS -> getsec -> 71`!
            c.units[0].drvnum = 0u;
            dos_initdr(&bctx);
            c.units[0].track = keep_trk;
            uint8_t* const bentry = model == DOS_MODEL_4040 ? &c.units[0].bufs[DOS_BAM0_BUF][keep_trk * 4u]
                                                            : &c.units[0].bufs[c.units[0].bmpnt_buf][dos_setmap(&bctx)];
            bentry[0] = 2u;
            bentry[1] = 0x01u;
            bentry[2] = 0x00u;
            bentry[3] = model == DOS_MODEL_4040 ? 0x80u : 0x00u;
            if (model != DOS_MODEL_4040) {
                bentry[4] = 0x80u;
            }
            c.units[0].mdirty[0] = 1u;
            dos_mo10(&bctx, 0u);
            memcpy(c.r_disks[0][0], c.c_disks[0][0].bytes, c.c_disks[0][0].size);
            dos_cluster_cmd(&c, 0u, "I0");

            dos_cluster_open(&c, 0u, 2u, "0:PHANTOM1,S,W");
            dos_cluster_write(&c, 0u, 2u, b520, 260u, true);
            dos_cluster_expect_status_code(&c, 0u, 71u);

            if (model != DOS_MODEL_4040) {
                dos_cluster_open(&c, 0u, 3u, "0:PHANTOM2,S,W");
                dos_cluster_expect_status_code(&c, 0u, 71u);
            } else if (upper == 0u) {
                // On 4040, keep `keep_trk` (`17`) valid (`1` free sector) so `OPEN` succeeds (`00, OK`),
                // and put a mismatched BAM (`count = 2`, `3` free bits `0x07`) on track `16` so `WRITE`
                // steps `NXTTS -> FNDNXT -> AVAIL -> AVCK` and rejects with `71,DIR ERROR` instead of allocating.
                uint32_t bam_off = 0u;
                ck_assert(diskimage_sector_offset(img_type, 18u, 0u, &bam_off));
                c.c_disks[0][0].bytes[bam_off + keep_trk * 4u] = 1u;
                c.c_disks[0][0].bytes[bam_off + keep_trk * 4u + 1u] = 0x01u;
                c.c_disks[0][0].bytes[bam_off + keep_trk * 4u + 2u] = 0x00u;
                c.c_disks[0][0].bytes[bam_off + keep_trk * 4u + 3u] = 0x00u;
                const uint8_t bad_trk = (uint8_t)(keep_trk - 1u);
                c.c_disks[0][0].bytes[bam_off + bad_trk * 4u] = 2u;
                c.c_disks[0][0].bytes[bam_off + bad_trk * 4u + 1u] = 0x07u;
                c.c_disks[0][0].bytes[bam_off + bad_trk * 4u + 2u] = 0x00u;
                c.c_disks[0][0].bytes[bam_off + bad_trk * 4u + 3u] = 0x00u;
                memcpy(c.r_disks[0][0], c.c_disks[0][0].bytes, c.c_disks[0][0].size);
                dos_cluster_cmd(&c, 0u, "I0");
                dos_cluster_open(&c, 0u, 3u, "0:MISMATCH,S,W");
                dos_cluster_expect_status_code(&c, 0u, 0u);
                dos_cluster_write(&c, 0u, 3u, b520, 260u, true);
                dos_cluster_expect_status_code(&c, 0u, 71u);
            }
            dos_cluster_cleanup(&c);
        }

        // 6. Long-directory sliced `ADDFIL`, `SCRATCH`, `COPY`, `LOOKUP` drive-toggle, `NXDRBK` `72`, and `V0`
        // empty-dir yield:
        setup_single_unit(&c, model, DOS_CORPUS_LONG_DIR);
        // `OPEN W` without drive prefix with `LONG_DIR` on drive 0 and `CLEAN` on drive 1:
        // `LOOKUP` finishes on drive 1, so `ADDFIL` runs `dos_srchst_sliced` on drive 0 (`17` full sectors)
        // and yields (`dos_open.c:282`, `dos_addfil.c:180-181`)!
        // Also run same-drive `C0:SAME=0:D000` on `LONG_DIR` (`D000` in sector 1 -> `dos_search_sliced` yields
        // in `dos_addfil.c:112` / `dos_schedule.c:198`, and scratch `D000` first to hit `delsec != sector` at
        // `173-175`)!
        {
            const dos_step_t clean_d1_add = {
                .op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 1u, .corpus = DOS_CORPUS_CLEAN};
            dos_cluster_step(&c, &clean_d1_add, "mount_clean_d1_for_addfil");
            // Full 17-sector `LONG_DIR` on drive 0 + `CLEAN` on drive 1: `OPEN W` without drive prefix
            // ends `LOOKUP` on drive 1 and yields `ADDFIL` on drive 0 (`dos_open.c:282`, `dos_addfil.c:180-181`).
            dos_cluster_open(&c, 0u, 2u, "EXTNEW,S,W");
            dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"EXT", 3u, true);
            dos_cluster_close(&c, 0u, 2u);
            dos_cluster_expect_status_code(&c, 0u, 0u);
            // Sliced `@:` `DELFIL` through `dos_close` returning `false` (`dos_host.c:260`):
            dos_cluster_open(&c, 0u, 2u, "@0:D135,S,W");
            dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"NEW", 3u, true);
            ck_assert(!dos_close(&c.units[0], &c.bank, model, 2u));
            while (dos_work_pending(&c.units[0])) {
                dos_work(&c.units[0], &c.bank);
            }
            ck_assert_int_eq(rom_oracle_close(&c.oracles[0], 2u), ROM_ORACLE_IDLE);
            dos_cluster_assert_parity(&c, "dos_close_sliced_replace_parity");
        }

        // Exact 8-sector multi-source concat (`8` reads + `8` writes = `16` sector I/Os -> `dos_rename.c:194`)
        // plus DOS 2.7 `V0` with a block on track `55 >= 51` (`dos_verdir.c:184-185`):
        {
            const dos_step_t clean_d0 = {
                .op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 0u, .corpus = DOS_CORPUS_CLEAN};
            const dos_step_t long_d1 = {
                .op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 1u, .corpus = DOS_CORPUS_LONG_DIR};
            dos_cluster_step(&c, &clean_d0, "mount_clean_d0_for_cross_copy");
            dos_cluster_step(&c, &long_d1, "mount_long_d1_for_cross_copy");
            dos_cluster_open(&c, 0u, 2u, "0:XSRC,S,W");
            dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"CROSS", 5u, true);
            dos_cluster_close(&c, 0u, 2u);
            dos_cluster_open(&c, 0u, 2u, "0:S8,S,W");
            uint8_t s8_buf[8u * 254u];
            memset(s8_buf, '8', sizeof(s8_buf));
            dos_cluster_write(&c, 0u, 2u, s8_buf, sizeof(s8_buf), true);
            dos_cluster_close(&c, 0u, 2u);
            dos_cluster_cmd(&c, 0u, "C0:CAT8=0:S8,0:XSRC");
            dos_cluster_expect_status_code(&c, 0u, 0u);
            if (model != DOS_MODEL_4040) {
                // Point `XSRC` block 0 to `(55, 0)` (track `55 >= 51` -> `buf_idx` steps `0 -> 1` in `vused_dos27`!).
                uint32_t d1_off = 0u;
                ck_assert(diskimage_sector_offset(img_type, c.units[0].dirtrk, 1u, &d1_off));
                c.c_disks[0][0].bytes[d1_off + 2u + 1u] = 55u;
                c.c_disks[0][0].bytes[d1_off + 2u + 2u] = 0u;
                c.r_disks[0][0][d1_off + 2u + 1u] = 55u;
                c.r_disks[0][0][d1_off + 2u + 2u] = 0u;
                uint32_t t55_off = 0u;
                ck_assert(diskimage_sector_offset(img_type, 55u, 0u, &t55_off));
                c.c_disks[0][0].bytes[t55_off] = 0u;
                c.c_disks[0][0].bytes[t55_off + 1u] = 7u;
                c.r_disks[0][0][t55_off] = 0u;
                c.r_disks[0][0][t55_off + 1u] = 7u;
                dos_cluster_cmd(&c, 0u, "V0");
                dos_cluster_expect_status_code(&c, 0u, 0u);
            }
            dos_cluster_cmd(&c, 0u, "C1:XDST=0:XSRC");
            dos_cluster_expect_status_code(&c, 0u, 0u);
            dos_cluster_cmd(&c, 0u, "C1=0");
            dos_cluster_expect_status_code(&c, 0u, 0u);
        }

        // Restore `LONG_DIR` on drive 0 for drive-toggle yield (`16` sectors -> `dos_lookup.c:157-158, 255-256`),
        // full-`DIRTRK` `NXDRBK` `72,DISK FULL` (`dos_tstfnd.c:52`), and 17-deleted-sector `V0`/`LOOKUP` yields
        // (`dos_verdir.c:43`, `dos_lookup.c:116`):
        {
            const dos_step_t long_d0 = {
                .op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 0u, .corpus = DOS_CORPUS_LONG_DIR};
            dos_cluster_step(&c, &long_d0, "remount_long_d0");
            // Allocate every remaining sector on `dirtrk` in BAM so `ADDFIL -> NXDRBK` hits `dos_tstfnd.c:52` (`72,DISK
            // FULL`):
            dos_ctx_t dctx = {.unit = &c.units[0], .media = &c.bank, .unit_index = 0u, .trap_armed = true};
            if (setjmp(dctx.cmderr_env) != 0) {
                ck_abort_msg("unexpected CMDERR filling dirtrk");
            }
            c.units[0].drvnum = 0u;
            dos_initdr(&dctx);
            const uint8_t dms = dos_maxsec(&c.units[0], c.units[0].dirtrk);
            for (uint8_t s = 0u; s < dms; ++s) {
                c.units[0].track = c.units[0].dirtrk;
                c.units[0].sector = s;
                dos_usedts(&dctx);
            }
            c.units[0].mdirty[0] = 1u;
            dos_mo10(&dctx, 0u);
            memcpy(c.r_disks[0][0], c.c_disks[0][0].bytes, c.c_disks[0][0].size);
            dos_cluster_cmd(&c, 0u, "I0");
            dos_cluster_open(&c, 0u, 2u, "0:DIRFULL,S,W");
            dos_cluster_expect_status_code(&c, 0u, 72u);

            // Remount clean `LONG_DIR` on drive 0 + `CLEAN` on drive 1, truncate at sector 16 AND zero sector 16's
            // 8 entries so `search_step` returns `DOS_DIR_END` with `sector_io_count == 16` at drive toggle
            // (`dos_lookup.c:158-159, 256-257`):
            const dos_step_t clean_d1_tog = {
                .op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 1u, .corpus = DOS_CORPUS_CLEAN};
            dos_cluster_step(&c, &long_d0, "remount_long_d0_toggle");
            dos_cluster_step(&c, &clean_d1_tog, "mount_clean_d1_toggle");
            uint32_t d16_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, c.units[0].dirtrk, 16u, &d16_off));
            memset(&c.c_disks[0][0].bytes[d16_off], 0, DISKIMAGE_SECTOR_SIZE);
            memset(&c.r_disks[0][0][d16_off], 0, DISKIMAGE_SECTOR_SIZE);
            dos_cluster_cmd(&c, 0u, "I");
            dos_cluster_cmd(&c, 0u, "R:NOPE=NOTHERE");
            dos_cluster_expect_status_code(&c, 0u, 62u);
            dos_cluster_cmd(&c, 0u, "S:NOTHERE*");
            dos_cluster_expect_status_code(&c, 0u, 1u);

            // Cyclic directory `(dirtrk, 1) -> (dirtrk, 1)` with locked entry 0 hits `dos_lookup.c:509` (`dir_hops`
            // stall in `SRRE`):
            {
                uint32_t d1_off = 0u;
                ck_assert(diskimage_sector_offset(img_type, c.units[0].dirtrk, 1u, &d1_off));
                c.c_disks[0][0].bytes[d1_off] = c.units[0].dirtrk;
                c.c_disks[0][0].bytes[d1_off + 1u] = 1u;
                c.r_disks[0][0][d1_off] = c.units[0].dirtrk;
                c.r_disks[0][0][d1_off + 1u] = 1u;
                for (uint8_t sl = 0u; sl < 8u; ++sl) {
                    c.c_disks[0][0].bytes[d1_off + 2u + sl * 32u] |= 0x40u;
                    c.r_disks[0][0][d1_off + 2u + sl * 32u] |= 0x40u;
                }
                dos_cluster_cmd(&c, 0u, "I0");
                dos_cluster_cmd(&c, 0u, "S0:*");
                ck_assert(dos_stalled(&c.units[0]));
                const dos_step_t rst_u0 = {.op = DOS_STEP_RESET_STALLED, .unit = 0u, .unit_mask = 1u};
                dos_cluster_step(&c, &rst_u0, "reset_after_cyclic_srre_stall");
            }

            // Remount `LONG_DIR` and zero all entries in sectors `1..17` so `SRCHST` yields on `V0` (`dos_verdir.c:43`)
            // and `LOOKUP` (`dos_lookup.c:116`):
            dos_cluster_step(&c, &long_d0, "remount_long_d0_empty");
            for (uint8_t sec = 1u; sec <= 17u; ++sec) {
                uint32_t off = 0u;
                ck_assert(diskimage_sector_offset(img_type, c.units[0].dirtrk, sec, &off));
                for (uint8_t sl = 0u; sl < 8u; ++sl) {
                    c.c_disks[0][0].bytes[off + 2u + sl * 32u] = 0u;
                    c.r_disks[0][0][off + 2u + sl * 32u] = 0u;
                }
            }
            dos_cluster_cmd(&c, 0u, "I0");
            dos_cluster_cmd(&c, 0u, "R0:NONE1=0:NONE2");
            dos_cluster_expect_status_code(&c, 0u, 62u);
            dos_cluster_cmd(&c, 0u, "V0");
            dos_cluster_expect_status_code(&c, 0u, 0u);
        }
        dos_cluster_cleanup(&c);

        // 7. Sliced `CPYDTD` `FFRE` (`dos_rename.c:230`) on `LONG_DIR` (`> 16` directory sectors with first match in
        // sector 1):
        setup_single_unit(&c, model, DOS_CORPUS_LONG_DIR);
        const dos_step_t clean_d1 = {.op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 1u, .corpus = DOS_CORPUS_CLEAN};
        dos_cluster_step(&c, &clean_d1, "mount_clean_d1_for_cpydtd");
        // Truncate directory after sector 17 but scratch entries in sectors `2..17` except `D134` so `FFRE` after
        // `D000` walks `16` empty directory sectors and yields `DOS_SCAN_CPYDTD_FFRE`!
        for (uint8_t sec = 2u; sec <= 17u; ++sec) {
            uint32_t off = 0u;
            ck_assert(diskimage_sector_offset(img_type, c.units[0].dirtrk, sec, &off));
            for (uint8_t sl = 0u; sl < 8u; ++sl) {
                if (!(sec == 17u && sl == 6u)) {
                    c.c_disks[0][0].bytes[off + 2u + sl * 32u] = 0u;
                    c.r_disks[0][0][off + 2u + sl * 32u] = 0u;
                }
            }
        }
        for (uint8_t sl = 1u; sl < 8u; ++sl) {
            uint32_t off = 0u;
            ck_assert(diskimage_sector_offset(img_type, c.units[0].dirtrk, 1u, &off));
            c.c_disks[0][0].bytes[off + 2u + sl * 32u] = 0u;
            c.r_disks[0][0][off + 2u + sl * 32u] = 0u;
        }
        dos_cluster_cmd(&c, 0u, "C1=0");
        dos_cluster_expect_status_code(&c, 0u, 0u);
        dos_cluster_cleanup(&c);
    }
}
END_TEST

/** Deterministic ROM-differential scenarios for corrupt media/BAM/SSS, mixed COPY, and ATN/media edge paths. */
START_TEST(det_corrupt_media_and_edges) {
    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + _i);
    {
        // 8. `COPY` of multi-block `REL`, mixed-type `COPY` (`C1:MIXREL=0:BIGCP,0:TAILSEQ`), corrupt REL side-sector
        //    `(0, 0)` hole (`50,RECORD NOT PRESENT` after `ADDREL`), and `LOOKUP` zero-track spin stall:
        setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
        const diskimage_type_t img_type = c.bank.units[0].slots[0].io.image.type;
        const uint8_t big_rel_open[] = {'0', ':', 'B', 'I', 'G', 'C', 'P', ',', 'L', ',', 254u};
        dos_cluster_open_bytes(&c, 0u, 2u, big_rel_open, sizeof(big_rel_open));
        const uint8_t p_rec25[] = {'P', 2u, 25u, 0u, 1u};
        dos_cluster_cmd_bytes(&c, 0u, p_rec25, sizeof(p_rec25));
        dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"END", 3u, true);
        dos_cluster_close(&c, 0u, 2u);
        dos_cluster_cmd(&c, 0u, "C1:BIGCP2=0:BIGCP");
        dos_cluster_expect_status_code(&c, 0u, 0u);

        // Mixed-type `COPY` concatenation (`REL` + `SEQ` into a `REL` destination):
        dos_cluster_open(&c, 0u, 2u, "0:TAILSEQ,S,W");
        uint8_t seq_tail[300];
        memset(seq_tail, 'T', sizeof(seq_tail));
        dos_cluster_write(&c, 0u, 2u, seq_tail, sizeof(seq_tail), true);
        dos_cluster_close(&c, 0u, 2u);
        dos_cluster_cmd(&c, 0u, "C1:MIXREL=0:BIGCP,0:TAILSEQ");

        // Corrupt REL side-sector `(0, 0)` hole before recorded end pointer: `P` to block 1 sets `LRF` (`50`),
        // and writing enters `ADDREL` -> `AR70` -> `dos_sspos` out-of-range (`50,RECORD NOT PRESENT`, not fatal!).
        {
            uint32_t d_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, c.units[0].dirtrk, 1u, &d_off));
            uint8_t ss_t = c.c_disks[0][0].bytes[d_off + 2u + 19u];
            uint8_t ss_s = c.c_disks[0][0].bytes[d_off + 2u + 20u];
            if (model == DOS_MODEL_8250) {
                uint32_t sss_off = 0u;
                ck_assert(diskimage_sector_offset(img_type, ss_t, ss_s, &sss_off));
                ss_t = c.c_disks[0][0].bytes[sss_off + 3u];
                ss_s = c.c_disks[0][0].bytes[sss_off + 4u];
            }
            uint32_t ss_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, ss_t, ss_s, &ss_off));
            const uint8_t saved_t = c.c_disks[0][0].bytes[ss_off + 18u];
            const uint8_t saved_s = c.c_disks[0][0].bytes[ss_off + 19u];
            c.c_disks[0][0].bytes[ss_off + 18u] = 0u;
            c.c_disks[0][0].bytes[ss_off + 19u] = 0u;
            c.r_disks[0][0][ss_off + 18u] = 0u;
            c.r_disks[0][0][ss_off + 19u] = 0u;
            dos_cluster_cmd(&c, 0u, "I0");
            dos_cluster_open(&c, 0u, 2u, "0:BIGCP,L");
            const uint8_t p_hole[] = {'P', 2u, 2u, 0u, 1u};
            dos_cluster_cmd_bytes(&c, 0u, p_hole, sizeof(p_hole));
            dos_cluster_expect_status_code(&c, 0u, 50u);
            dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"H", 1u, true);
            dos_cluster_expect_status_code(&c, 0u, 50u);
            dos_cluster_close(&c, 0u, 2u);
            c.c_disks[0][0].bytes[ss_off + 18u] = saved_t;
            c.c_disks[0][0].bytes[ss_off + 19u] = saved_s;
            c.r_disks[0][0][ss_off + 18u] = saved_t;
            c.r_disks[0][0][ss_off + 19u] = saved_s;
        }

        // `LOOKUP` zero-track entry spin stall (`dos_lookup.c:116`): when a matching directory entry
        // has `dirent[1] == 0`, `COMPAR` leaves `FILTRK[slot] == 0` so `LK25..LK26` loops forever!
        {
            uint32_t d_off = 0u;
            ck_assert(diskimage_sector_offset(img_type, c.units[0].dirtrk, 1u, &d_off));
            c.c_disks[0][0].bytes[d_off + 2u + 1u] = 0u;
            c.r_disks[0][0][d_off + 2u + 1u] = 0u;
            dos_cluster_cmd(&c, 0u, "I0");
            dos_cluster_cmd(&c, 0u, "R0:NEW=0:BIGCP");
            ck_assert(dos_stalled(&c.units[0]));
            const dos_step_t rst_u0 = {.op = DOS_STEP_RESET_STALLED, .unit = 0u, .unit_mask = 1u};
            dos_cluster_step(&c, &rst_u0, "reset_after_lookup_zero_trk_stall");
        }
        dos_cluster_cleanup(&c);

        // 9. `dos_duplct`: `NEW` on write-protected disk (`26,WRITE PROTECT ON`) and unmounted drive (`21` on 4040,
        // stall on DOS 2.7),
        //    plus mid-`FORMAT` toggle to `write_protected` (`dos_duplct.c:183`), and mid-`VALIDATE` unmount
        //    (`dos_erproc.c:653-654`):
        setup_single_unit(&c, model, DOS_CORPUS_RICH_DIR);
        const dos_step_t set_wp1 = {.op = DOS_STEP_SET_WP, .unit = 0u, .drive = 1u, .flag = true};
        dos_cluster_step(&c, &set_wp1, "wp_drive1_before_new");
        dos_cluster_cmd(&c, 0u, "N1:WPDISK,WP");
        // On 4040 `FMT102` checks write-protect after erasing/verifying track 1 -> `21,READ ERROR`; DOS 2.7 reports
        // `26`.
        dos_cluster_expect_status_code(&c, 0u, model == DOS_MODEL_4040 ? 21u : 26u);
        const dos_step_t clr_wp1 = {.op = DOS_STEP_SET_WP, .unit = 0u, .drive = 1u, .flag = false};
        dos_cluster_step(&c, &clr_wp1, "unwp_drive1");

        // Unmount drive 0 on 4040 (after `I0` sets `drvnum = 0`) so `AUTOIT` gets `NO_SYNC` on drive 0
        // and falls back to drive 1 (`dos_lookup.c:588, 591`), then unmount drive 1 for unmounted `NEW`:
        {
            if (model == DOS_MODEL_4040) {
                dos_cluster_cmd(&c, 0u, "I0");
                const dos_step_t um0 = {.op = DOS_STEP_UNMOUNT, .unit = 0u, .drive = 0u};
                dos_cluster_step(&c, &um0, "unmount_drive0_for_4040_autoit");
                // `LOAD` on `SA 0` without drive digit sets `drvcnt = 1`, probes unmounted drive 0, and falls back to
                // drive 1!
                dos_cluster_open(&c, 0u, 0u, "PEER2");
                uint8_t p2[64];
                (void)dos_cluster_read(&c, 0u, 0u, p2, sizeof(p2), 32u, true);
                dos_cluster_close(&c, 0u, 0u);
            }
            const dos_step_t um1 = {.op = DOS_STEP_UNMOUNT, .unit = 0u, .drive = 1u};
            dos_cluster_step(&c, &um1, "unmount_drive1_for_format");
            dos_cluster_cmd(&c, 0u, "N1:NOINS,NI");
            if (model == DOS_MODEL_4040) {
                dos_cluster_expect_status_code(&c, 0u, 21u);
            } else {
                ck_assert(dos_stalled(&c.units[0]));
                const dos_step_t rst_u0 = {.op = DOS_STEP_RESET_STALLED, .unit = 0u, .unit_mask = 1u};
                dos_cluster_step(&c, &rst_u0, "reset_after_unmounted_format_stall");
            }
        }
        dos_cluster_cleanup(&c);

        // 10. `dos_ieee`: direct `ATN` command byte coverage (`UNTALK $5F`, foreign `LISTEN $29`,
        //     foreign `TALK $49`, unaddressed `$62`, `ATN` while `dos_busy`, and `CLOSE` error unwind):
        setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
        ck_assert(dos_ieee_atn_byte(&c.units[0], &c.bank, 0x28u));
        ck_assert(dos_ieee_atn_byte(&c.units[0], &c.bank, 0x29u));
        ck_assert_uint_eq(c.units[0].adrsed, 0u);
        ck_assert(dos_ieee_atn_byte(&c.units[0], &c.bank, 0x62u));
        ck_assert(dos_ieee_atn_byte(&c.units[0], &c.bank, 0x48u));
        ck_assert(dos_ieee_atn_byte(&c.units[0], &c.bank, 0x49u));
        ck_assert_uint_eq(c.units[0].tlkact, 0u);
        ck_assert(dos_ieee_atn_byte(&c.units[0], &c.bank, 0x48u));
        ck_assert(dos_ieee_atn_byte(&c.units[0], &c.bank, 0x5fu));
        ck_assert_uint_eq(c.units[0].tlkact, 0u);
        // `CLOSE` error unwind inside `dos_ieee_atn_byte` (`$E2` when write fails with `25,WRITE ERROR`):
        dos_open(&c.units[0], &c.bank, 0u, 2u, (const uint8_t*)"0:CLSERR,S,W", 12u);
        dos_input_address(&c.units[0], &c.bank, model, 0x62u, true);
        (void)dos_listen_put(&c.units[0], &c.bank, (uint8_t)'X', true);
        ck_assert(dos_ieee_atn_byte(&c.units[0], &c.bank, 0x28u));
        c.c_disks[0][0].fail_write_after = 0u;
        c.c_disks[0][0].fail_write_count = 1u;
        ck_assert(!dos_ieee_atn_byte(&c.units[0], &c.bank, 0xe2u));
        {
            uint8_t cs[64] = {0};
            bool ceoi = false;
            (void)dos_status_stage(&c.units[0], cs, sizeof(cs) - 1u, &ceoi);
            ck_assert_mem_eq(cs, "25,", 3u);
        }
        c.c_disks[0][0].fail_write_count = 0u;
        // `ATN`, `dos_poll_wpsw`, `dos_idle_step`, `dos_input_address`, `dos_close` while `dos_busy`,
        // plus `dos_work` on an idle unit:
        dos_work(&c.units[0], &c.bank);
        dos_input_address(&c.units[0], &c.bank, model, 0x6fu, true);
        const char* const busy_cmd = "N1:BUSY,BS";
        for (size_t i = 0u; busy_cmd[i] != '\0'; ++i) {
            dos_input_put(&c.units[0], (uint8_t)busy_cmd[i], busy_cmd[i + 1u] == '\0');
        }
        dos_input_dispatch(&c.units[0], &c.bank, 0u);
        ck_assert(dos_busy(&c.units[0]));
        ck_assert(!dos_ieee_atn_byte(&c.units[0], &c.bank, 0x28u));
        dos_poll_wpsw(&c.units[0], &c.bank);
        dos_idle_step(&c.units[0], &c.bank);
        dos_input_address(&c.units[0], &c.bank, model, 0x6fu, true);
        dos_input_dispatch(&c.units[0], &c.bank, 0u);
        ck_assert(!dos_close(&c.units[0], &c.bank, model, 2u));
        while (dos_work_pending(&c.units[0])) {
            dos_work(&c.units[0], &c.bank);
        }
        dos_cluster_cleanup(&c);

        // 11. 8250-specific `dos_system`, `dos_addrel` (`ADDBIG` `52,FILE TOO LARGE`), and `dos_frets` (BAM cycle
        // stall):
        if (model == DOS_MODEL_8250) {
            setup_single_unit(&c, model, DOS_CORPUS_NEAR_FULL);
            const uint8_t b82_open[] = {'0', ':', 'H', 'U', 'G', 'E', ',', 'L', ',', 254u};
            dos_cluster_open_bytes(&c, 0u, 2u, b82_open, sizeof(b82_open));
            const uint8_t p_huge[] = {'P', 2u, 0xe8u, 0x03u, 1u};
            dos_cluster_cmd_bytes(&c, 0u, p_huge, sizeof(p_huge));
            dos_cluster_expect_status_code(&c, 0u, 50u);
            // Writing to record 1000 on near-full 8250 triggers `ADDBIG` -> `52,FILE TOO LARGE` (`dos_addrel.c:77`)!
            dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"X", 1u, true);
            dos_cluster_expect_status_code(&c, 0u, 52u);
            dos_cluster_close(&c, 0u, 2u);
            dos_cluster_cleanup(&c);

            // 8250 cross-drive buffer pressure during `V0`: 4 raw `$1` readers on drive 1 hold `bufs[11..4]`,
            // forcing `V0`'s directory read into `bufs[3]` and overwriting `VBAMS[3][5]` (`HITRK`) with `'A'` (`65`).
            // On hardware (`901888-01.bin` `$F51F..$F52A`), `VUSED` increments `BMPNT+1` past `$2000` into `$2100`
            // (`bufs[4]`); C bounds `VBAMS` to `bufs[0..3]` and must return recoverable `67` rather than halting.
            setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
            {
                dos_cluster_open(&c, 0u, 2u, "0:A,S,W");
                dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"X", 1u, true);
                dos_cluster_close(&c, 0u, 2u);
                uint32_t d1_off = 0u;
                ck_assert(diskimage_sector_offset(img_type, 39u, 1u, &d1_off));
                c.c_disks[0][0].bytes[d1_off + 2u + 1u] = 154u;
                c.c_disks[0][0].bytes[d1_off + 2u + 2u] = 0u;
                uint32_t t154_off = 0u;
                ck_assert(diskimage_sector_offset(img_type, 154u, 0u, &t154_off));
                c.c_disks[0][0].bytes[t154_off] = 0u;
                c.c_disks[0][0].bytes[t154_off + 1u] = 3u;
                dos_open(&c.units[0], &c.bank, 0u, 15u, (const uint8_t*)"I", 1u);
                dos_open(&c.units[0], &c.bank, 0u, 2u, (const uint8_t*)"$1", 2u);
                dos_open(&c.units[0], &c.bank, 0u, 3u, (const uint8_t*)"$1", 2u);
                dos_open(&c.units[0], &c.bank, 0u, 4u, (const uint8_t*)"$1", 2u);
                dos_open(&c.units[0], &c.bank, 0u, 5u, (const uint8_t*)"$1", 2u);
                dos_open(&c.units[0], &c.bank, 0u, 15u, (const uint8_t*)"V0", 2u);
                while (dos_work_pending(&c.units[0])) {
                    dos_work(&c.units[0], &c.bank);
                }
                uint8_t v_st[64] = {0};
                bool v_eoi = false;
                (void)dos_status_stage(&c.units[0], v_st, sizeof(v_st) - 1u, &v_eoi);
                ck_assert_mem_eq(v_st, "67,", 3u);
            }
            dos_cluster_cleanup(&c);

            // 8250 1-block `REL` `COPY` (`C1:REL1CP=0:REL1`): `dos_cyext` enters `dos_addr1_preflight` with
            // `src == dst == (0, 0, 16)` (`res_lo == 0`, `dos_addrel.c:62`)!
            setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
            {
                const uint8_t r1_new[] = {'0', ':', 'O', 'N', 'E', 'B', 'L', 'K', ',', 'L', ',', 17u};
                dos_cluster_open_bytes(&c, 0u, 2u, r1_new, sizeof(r1_new));
                dos_cluster_write(&c, 0u, 2u, (const uint8_t*)"ONE", 3u, true);
                dos_cluster_close(&c, 0u, 2u);
                dos_cluster_cmd(&c, 0u, "C1:ONEBLK2=0:ONEBLK");
                dos_cluster_expect_status_code(&c, 0u, 0u);
            }
            dos_cluster_cleanup(&c);

            // `dos_frets.c:137`: cyclic BAM link `(38, 0) -> (38, 3) -> (38, 3)` with `HITRK <= track` yields stalled!
            setup_single_unit(&c, model, DOS_CORPUS_CLEAN);
            {
                // Initialize drive 0 and prime `BAM0` with `(38, 0)` so `B-A:0,60,0` reads patched `(38, 3)` via
                // `RDNBAM`.
                dos_cluster_cmd(&c, 0u, "I0");
                dos_cluster_cmd(&c, 0u, "B-A:0,1,0");
                uint32_t b3_off = 0u;
                ck_assert(diskimage_sector_offset(img_type, 38u, 3u, &b3_off));
                c.c_disks[0][0].bytes[b3_off] = 38u;
                c.c_disks[0][0].bytes[b3_off + 1u] = 3u;
                c.c_disks[0][0].bytes[b3_off + 5u] = 55u;
                c.r_disks[0][0][b3_off] = 38u;
                c.r_disks[0][0][b3_off + 1u] = 3u;
                c.r_disks[0][0][b3_off + 5u] = 55u;
                dos_cluster_cmd(&c, 0u, "B-A:0,60,0");
                ck_assert(dos_stalled(&c.units[0]));
                const dos_step_t rst_u0 = {.op = DOS_STEP_RESET_STALLED, .unit = 0u, .unit_mask = 1u};
                dos_cluster_step(&c, &rst_u0, "reset_after_bam_cycle_stall");
            }
            dos_cluster_cleanup(&c);

            // `dos_system.c`:
            // (a) SSS with group `$5A` populated (`68`: `grpnum = DOS_REL_END_GROUP_START`)
            // (b) All-zero SSS with `SS` buffer in `bufs[6]` (`76`: `dos_stall`)
            // (c) All-zero SSS with `SS` buffer in `bufs[0]` (`118-120`: wraps into `controller_prefix` `$13FE -> (45,
            // 0) -> 66`!)
            setup_single_unit(&c, model, DOS_CORPUS_REL_COMPLEX);
            {
                uint32_t dir_off = 0u;
                ck_assert(diskimage_sector_offset(img_type, 39u, 1u, &dir_off));
                // Entry 2 (`REL254`) has a super-side sector at `dirent[19..20]`:
                const uint8_t sss_t = c.c_disks[0][0].bytes[dir_off + 2u + 2u * 32u + 19u];
                const uint8_t sss_s = c.c_disks[0][0].bytes[dir_off + 2u + 2u * 32u + 20u];
                uint32_t sss_off = 0u;
                ck_assert(diskimage_sector_offset(img_type, sss_t, sss_s, &sss_off));
                const uint8_t g0_t = c.c_disks[0][0].bytes[sss_off + 3u];
                const uint8_t g0_s = c.c_disks[0][0].bytes[sss_off + 4u];

                // Fill all `$5B` group pointers with `(g0_t, g0_s)` so `SSEND` picks group `$5A` (`dos_system.c:68`)!
                for (unsigned int g = 0u; g < DOS_REL_MAX_GROUP; ++g) {
                    c.c_disks[0][0].bytes[sss_off + 3u + g * 2u] = g0_t;
                    c.c_disks[0][0].bytes[sss_off + 4u + g * 2u] = g0_s;
                    c.r_disks[0][0][sss_off + 3u + g * 2u] = g0_t;
                    c.r_disks[0][0][sss_off + 4u + g * 2u] = g0_s;
                }
                dos_cluster_cmd(&c, 0u, "I0");
                dos_cluster_open(&c, 0u, 2u, "0:REL254,L");
                const uint8_t p_far[] = {'P', 2u, 0xffu, 0xffu, 1u};
                dos_cluster_cmd_bytes(&c, 0u, p_far, sizeof(p_far));
                dos_cluster_expect_status_code(&c, 0u, 67u);
                dos_cluster_close(&c, 0u, 2u);

                // Now zero all group pointers in `SSS`:
                memset(&c.c_disks[0][0].bytes[sss_off + 3u], 0, DOS_REL_MAX_GROUP * 2u);
                memset(&c.r_disks[0][0][sss_off + 3u], 0, DOS_REL_MAX_GROUP * 2u);
                dos_cluster_cmd(&c, 0u, "I0");

                // Open 1 `#` channel so `REL254` gets `SS = 6` (`$2300 + $101 -> $2001 = bufs[3][1] == 0` -> stall
                // `76`!):
                dos_cluster_open(&c, 0u, 3u, "#");
                dos_cluster_open(&c, 0u, 4u, "0:REL254,L");
                dos_cluster_cmd_bytes(&c, 0u, (const uint8_t[]){'P', 4u, 200u, 10u, 1u}, 5u);
                ck_assert(dos_stalled(&c.units[0]));
                const dos_step_t rst_u0 = {.op = DOS_STEP_RESET_STALLED, .unit = 0u, .unit_mask = 1u};
                dos_cluster_step(&c, &rst_u0, "reset_after_sss_zero_stall");

                // Open 1 `REL1` + 2 `#` channels so `REL254` gets `SS = 2` (`$1300 + $101 -> $1001 =
                // controller_prefix[1]`):
                dos_cluster_open(&c, 0u, 3u, "0:REL1,L");
                dos_cluster_open(&c, 0u, 4u, "#");
                dos_cluster_open(&c, 0u, 5u, "#");
                dos_cluster_open(&c, 0u, 6u, "0:REL254,L");
                dos_cluster_cmd_bytes(&c, 0u, (const uint8_t[]){'P', 6u, 200u, 10u, 1u}, 5u);
                dos_cluster_expect_status_code(&c, 0u, 20u);
            }
            dos_cluster_cleanup(&c);
        }
    }
}
END_TEST

/** Register a loop `TCase` (`_i = 0..3` for `4040`, `8050`, `8250`) on `suite`. */
static void add_det_loop_tcase(Suite* const suite, const char* const name, const TTest* const fn) {
    TCase* const tc = tcase_create(name);
    tcase_set_timeout(tc, 180);
    tcase_add_checked_fixture(tc, NULL, det_teardown);
    tcase_add_loop_test(tc, fn, 0, 3);
    suite_add_tcase(suite, tc);
}

/** Register a single multi-unit `TCase` on `suite`. */
static void add_det_single_tcase(Suite* const suite, const char* const name, const TTest* const fn) {
    TCase* const tc = tcase_create(name);
    tcase_set_timeout(tc, 180);
    tcase_add_checked_fixture(tc, NULL, det_teardown);
    tcase_add_test(tc, fn);
    suite_add_tcase(suite, tc);
}

/** Construct the deterministic zero-randomness DOS differential regression suite (`dos_deterministic`). */
Suite* dos_deterministic_suite(void) {
    Suite* const suite = suite_create("dos_deterministic");
    add_det_loop_tcase(suite, "det_parser_and_policy", det_parser_and_policy);
    add_det_loop_tcase(suite, "det_channels_and_blocks", det_channels_and_blocks);
    add_det_loop_tcase(suite, "det_files_and_dirs", det_files_and_dirs);
    add_det_loop_tcase(suite, "det_bulk_commands", det_bulk_commands);
    add_det_loop_tcase(suite, "det_rel_matrix", det_rel_matrix);
    add_det_loop_tcase(suite, "det_edge_and_recovery_paths", det_edge_and_recovery_paths);
    add_det_loop_tcase(suite, "det_sliced_scans", det_sliced_scans);
    add_det_loop_tcase(suite, "det_corrupt_media_and_edges", det_corrupt_media_and_edges);
    add_det_single_tcase(suite, "det_media_faults_and_4unit", det_media_faults_and_4unit);
    return suite;
}
