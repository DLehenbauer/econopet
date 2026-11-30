// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "rom_oracle_test.h"

#include <unistd.h>

#include "rom_oracle.h"

/** Shared 6502 drive oracle instance reused across `CK_NOFORK` test cases. */
static rom_oracle_t oracle;

/** Heap-allocated raw backing images for drive 0 and drive 1, freed in `teardown`. */
static uint8_t* images[2];

/** Temporary directory path cleaned up by `cleanup_tampered_dir` before expected `SIGABRT`. */
static char tampered_dir[256];

/** Free any per-drive backing images allocated during the active test case. */
static void teardown(void) {
    for (unsigned int drive = 0; drive < count_of(images); ++drive) {
        free(images[drive]);
        images[drive] = NULL;
    }
}

/** Load and cold-boot model index `0..2` (`4040`, `8050`, `8250`) as unit `3` (device `11`). */
static void load_model(const unsigned int model) {
    rom_oracle_load(&oracle, DOS_MODEL_4040 + model, 3);
    ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);
}

/** Read one byte from `oracle` at the address of ACME label `symbol`. */
static uint8_t value(const char* const symbol) { return rom_oracle_read(&oracle, rom_oracle_symbol(&oracle, symbol)); }

/** Consume a complete channel-15 status line up to EOI and assert exact equality with `expected`. */
static void expect_status(const char* const expected) {
    char status[64];
    size_t length = 0;
    bool eoi = false;
    rom_oracle_talk(&oracle, 15);
    do {
        ck_assert_uint_lt(length, sizeof(status) - 1);
        uint8_t byte;
        ck_assert(rom_oracle_talk_get(&oracle, &byte, &eoi));
        status[length++] = byte;
    } while (!eoi);
    status[length] = '\0';
    ck_assert_str_eq(status, expected);
}

/** Send null-terminated command string `text` on channel 15 and require completion to idle. */
static void command(const char* const text) {
    const rom_oracle_result_t result = rom_oracle_command(&oracle, 15, false, (const uint8_t*)text, strlen(text));
    ck_assert_msg(result == ROM_ORACLE_IDLE, "command %s stopped at $%04x (%d), S=$%02x TEMP=$%02x IP=$%02x%02x", text,
                  M6502_GET_ADDR(oracle.pins), result, m6502_s(&oracle.cpu), value("TEMP"),
                  rom_oracle_read(&oracle, rom_oracle_symbol(&oracle, "IP") + 1), value("IP"));
}

/** Execute `OPEN` on `secondary` with raw byte slice `name[0..length)` (including binary REL record sizes). */
static void open_bytes(const uint8_t secondary, const uint8_t* const name, const size_t length) {
    ck_assert_int_eq(rom_oracle_command(&oracle, secondary, true, name, length), ROM_ORACLE_IDLE);
}

/** Execute `OPEN` on `secondary` with null-terminated ASCII/PETSCII string `name`. */
static void open_name(const uint8_t secondary, const char* const name) {
    open_bytes(secondary, (const uint8_t*)name, strlen(name));
}

/** Close `secondary` through the ROM without exhausting the cycle budget. */
static void close_channel(const uint8_t secondary) {
    ck_assert_int_ne(rom_oracle_close(&oracle, secondary), ROM_ORACLE_BUDGET_EXHAUSTED);
}

/** Cached post-`NEW` 6502+6504 oracle and disk templates per model (`0..2`), built once via real 6504 `FORMAT`. */
static rom_oracle_t formatted_oracle_cache[3];
static uint8_t* formatted_image_cache[3][2];
static bool formatted_cache_ready[3];

/** Free cached `format_disks` templates at process exit so LeakSanitizer stays clean. */
static void free_formatted_cache(void) {
    for (unsigned int m = 0; m < 3; ++m) {
        for (unsigned int d = 0; d < 2; ++d) {
            free(formatted_image_cache[m][d]);
            formatted_image_cache[m][d] = NULL;
        }
        formatted_cache_ready[m] = false;
    }
}

/** Allocate blank media for both drives and format them using the ROM's own `N0:` and `N1:` commands. */
static void format_disks(const unsigned int model) {
    static bool atexit_registered = false;
    if (!atexit_registered) {
        atexit(free_formatted_cache);
        atexit_registered = true;
    }

    const size_t size = model == 0 ? DISKIMAGE_D64_SIZE : model == 1 ? DISKIMAGE_D80_SIZE : DISKIMAGE_D82_SIZE;
    for (unsigned int drive = 0; drive < count_of(images); ++drive) {
        images[drive] = malloc(size);
        ck_assert_ptr_nonnull(images[drive]);
    }

    if (!formatted_cache_ready[model]) {
        for (unsigned int drive = 0; drive < count_of(images); ++drive) {
            memset(images[drive], 0, size);
            rom_oracle_mount(&oracle, drive, images[drive], size, false);
        }

        // Format both drives through real 6502 + 6504 `NEW` and verify their `00, OK` completions.
        command("N0:ORACLE,ID");
        expect_status(model == 0 ? "00, OK,00,00\r" : "00, OK,00,00,0\r");
        command("N1:SECOND,XY");
        expect_status(model == 0 ? "00, OK,00,00\r" : "00, OK,00,00,1\r");

        for (unsigned int drive = 0; drive < count_of(images); ++drive) {
            formatted_image_cache[model][drive] = malloc(size);
            ck_assert_ptr_nonnull(formatted_image_cache[model][drive]);
            memcpy(formatted_image_cache[model][drive], images[drive], size);
        }
        formatted_oracle_cache[model] = oracle;
        formatted_cache_ready[model] = true;
        return;
    }

    oracle = formatted_oracle_cache[model];
    for (unsigned int drive = 0; drive < count_of(images); ++drive) {
        memcpy(images[drive], formatted_image_cache[model][drive], size);
        oracle.disk[drive].bytes = images[drive];
    }
}

/** Verify cold-boot state, power-on status auto-clear, RIOT/SRAM hardware mirrors, ROM write ignore, and unit jumpers.
 */
START_TEST(boot_and_memory_map) {
    // Verify initial address jumpers (unit 3 = device 11), `BUFUSE` (`$F000`),
    // power-on `73` banner, automatic reset to `00, OK`, and DOS 2.7 geometry vars.
    load_model(_i);
    ck_assert_uint_eq(value("LSNADR"), 0x2b);
    ck_assert_uint_eq(value("TLKADR"), 0x4b);
    ck_assert_uint_eq(value("BUFUSE"), 0);
    ck_assert_uint_eq(rom_oracle_read(&oracle, rom_oracle_symbol(&oracle, "BUFUSE") + 1), 0xf0);
    expect_status(_i == 0 ? "73,CBM DOS V2,00,00\r" : "73,CBM DOS V2.7,00,00,0\r");
    expect_status(_i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,0\r");
    if (_i != 0) {
        ck_assert_uint_eq(value("NSIDES"), _i);
        ck_assert_uint_eq(value("SWITCH"), _i == 1 ? 0xff : 0);
        ck_assert_uint_eq(value("MAXTRK"), _i == 1 ? 78 : 155);
    }

    // Verify the `$0100 -> $0000` RIOT stack mirror, `$1D00..$1FFF -> $1100..$13FF`
    // `VBAMS` alias, and all four `1 KiB` mirrors of every `BUFIND` page.
    rom_oracle_write(&oracle, 0x01ef, 0x5a);
    ck_assert_uint_eq(rom_oracle_read(&oracle, 0x00ef), 0x5a);
    for (unsigned int page = 0; page < 3; ++page) {
        rom_oracle_write(&oracle, 0x1d35 + page * 256, 0x21 + page);
        ck_assert_uint_eq(rom_oracle_read(&oracle, 0x1135 + page * 256), 0x21 + page);
    }
    for (unsigned int page = 0; page < ROM_ORACLE_JOB_COUNT; ++page) {
        const uint16_t address = rom_oracle_read(&oracle, rom_oracle_symbol(&oracle, "BUFIND") + page) << 8;
        rom_oracle_write(&oracle, address + 0x5a, page + 1);
        ck_assert_uint_eq(oracle.sram[(page + 1) / 4][((page + 1) % 4) * 256 + 0x5a], page + 1);
        for (unsigned int mirror = 0; mirror < 4; ++mirror) {
            ck_assert_uint_eq(rom_oracle_read(&oracle, address + mirror * 1024 + 0x5a), page + 1);
        }
    }

    // Verify `NAMBUF` placement (`$41B4` inside `BAM0` on 4040 vs `$43B8` on DOS 2.7),
    // ignored writes to ROM, and `LSNADR`/`TLKADR` across units `0..3` (devices `8..11`).
    const uint16_t name = rom_oracle_symbol(&oracle, "NAMBUF");
    ck_assert_uint_eq(name, _i == 0 ? 0x41b4 : 0x43b8);
    rom_oracle_write(&oracle, name, 0x42);
    ck_assert_uint_eq(rom_oracle_read(&oracle, name + 0x0c00), 0x42);
    const uint8_t opcode = rom_oracle_read(&oracle, oracle.rom_start);
    rom_oracle_write(&oracle, oracle.rom_start, opcode ^ 0xff);
    ck_assert_uint_eq(rom_oracle_read(&oracle, oracle.rom_start), opcode);
    for (unsigned int unit = 0; unit < 4; ++unit) {
        oracle.unit_id = unit;
        ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);
        ck_assert_uint_eq(value("LSNADR"), 0x28 + unit);
        ck_assert_uint_eq(value("TLKADR"), 0x48 + unit);
    }
}
END_TEST

/** Verify that unmounted slots reach native `20,READ ERROR,18,00` (4040) and `74,DRIVE NOT READY` (DOS 2.7 `OPTSCH`).
 */
START_TEST(absent_media) {
    load_model(_i);

    // Mechanical `BUMP` (`$C0`, including 4040 startup `PONBMP`) succeeds without media.
    const uint16_t jobs_addr = rom_oracle_symbol(&oracle, "JOBS");
    const uint16_t hdrs_addr = rom_oracle_symbol(&oracle, "HDRS");
    if (_i == 0) {
        ck_assert_uint_eq(rom_oracle_read(&oracle, jobs_addr), 1u);
        ck_assert_uint_eq(rom_oracle_read(&oracle, jobs_addr + 1u), 1u);
    }
    rom_oracle_write(&oracle, hdrs_addr + 2u, 1u);
    m6502_set_a(&oracle.cpu, (uint8_t)rom_oracle_symbol(&oracle, "BUMP"));
    m6502_set_x(&oracle.cpu, 0u);
    ck_assert_int_eq(rom_oracle_call(&oracle, "DOIT"), ROM_ORACLE_RETURNED);
    ck_assert_uint_eq(rom_oracle_read(&oracle, jobs_addr), 1u);

    open_name(2, "0:ABSENT,S,R");
    expect_status(_i == 0 ? "21,READ ERROR,18,00\r" : "74,DRIVE NOT READY,00,00,0\r");
}
END_TEST

/** Run the ROM's own `DSKINT:RM10` routine to confirm every patched ROM chip passes self-test. */
START_TEST(rom_self_checksums) {
    load_model(_i);

    // Enter `RM10` with `X = 0` so the first `DEC IP+1` starts at `$FF00` and
    // steps down to `$D0` (4040) or `$C0` (8050/8250) before reaching `RCON1`/`CR20`.
    m6502_set_x(&oracle.cpu, 0);
    const uint16_t exit = rom_oracle_symbol(&oracle, _i == 0 ? "RCON1" : "CR20");
    ck_assert_int_eq(rom_oracle_run(&oracle, rom_oracle_symbol(&oracle, "RM10"), exit, ROM_ORACLE_MAX_CYCLES),
                     ROM_ORACLE_RETURNED);
    ck_assert_uint_eq(m6502_x(&oracle.cpu), _i == 0 ? 0xd0 : 0xc0);
}
END_TEST

/** Exercise multi-sector `SEQ` create, `APPEND`, `READ`, `RENAME`, cross-drive `COPY`, `SCRATCH`, and `VALIDATE`. */
START_TEST(sequential_transactions) {
    // Format both drives, write a 600-byte `SEQ` file, and append one `0x5A` byte.
    load_model(_i);
    format_disks(_i);
    open_name(2, "0:DATA,S,W");
    rom_oracle_listen(&oracle, 0x62);
    for (unsigned int i = 0; i < 600; ++i) {
        ck_assert(rom_oracle_listen_put(&oracle, (uint8_t)i, i == 599));
    }
    close_channel(2);
    open_name(2, "0:DATA,S,A");
    ck_assert(rom_oracle_put(&oracle, 2, 0x5a, true));
    close_channel(2);

    // Read back all 601 bytes, verifying that EOI appears only on the final byte.
    open_name(2, "0:DATA,S,R");
    rom_oracle_talk(&oracle, 2);
    for (unsigned int i = 0; i < 601; ++i) {
        uint8_t byte;
        bool eoi;
        ck_assert_msg(rom_oracle_talk_get(&oracle, &byte, &eoi), "no byte at %u", i);
        ck_assert_uint_eq(byte, i == 600 ? 0x5a : (uint8_t)i);
        ck_assert_int_eq(eoi, i == 600);
    }
    close_channel(2);

    // Rename on drive 0, copy to drive 1, verify the copy's stream, scratch, and validate.
    command("R0:RENAMED=DATA");
    command("C1:COPIED=0:RENAMED");
    open_name(2, "1:COPIED,S,R");
    rom_oracle_talk(&oracle, 2);
    for (unsigned int i = 0; i < 601; ++i) {
        uint8_t byte;
        bool eoi;
        ck_assert(rom_oracle_talk_get(&oracle, &byte, &eoi));
        ck_assert_uint_eq(byte, i == 600 ? 0x5a : (uint8_t)i);
        ck_assert_int_eq(eoi, i == 600);
    }
    close_channel(2);
    command("S0:RENAMED");
    expect_status(_i == 0 ? "01, FILES SCRATCHED,01,00\r" : "01, FILES SCRATCHED,01,00,0\r");
    command("V0");
    expect_status(_i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,0\r");
}
END_TEST

/** Verify 0-byte `CLSWRT` synthetic CR, `@:` replacement, and the 1-byte `X, 0, 2, X` `GETBYT` wrap quirk. */
START_TEST(short_files_and_replace) {
    load_model(_i);
    format_disks(_i);

    // Create an empty file (`CLSWRT` injects `\r` at offset 2 with `LSTCHR = 2`)
    // and then replace it via `@0:` with a single `0x58` byte (`LSTCHR = 2`).
    // During `OPNRCH`, `GETBYT` wraps `BUFTAB` from `2` to `0` while preparing
    // the first byte, so subsequent `RDBYT` calls emit link bytes `0, 2` and
    // repeat byte `2` with EOI (`data, 0, 2, data`).
    for (unsigned int length = 0; length <= 1; ++length) {
        open_name(2, length == 0 ? "0:SHORT,S,W" : "@0:SHORT,S,W");
        if (length != 0) {
            ck_assert(rom_oracle_put(&oracle, 2, 0x58, true));
        }
        close_channel(2);
        open_name(2, "0:SHORT,S,R");
        const uint8_t data = length == 0 ? '\r' : 0x58;
        const uint8_t expected[] = {data, 0, 2, data};
        for (unsigned int i = 0; i < count_of(expected); ++i) {
            uint8_t byte;
            bool eoi;
            ck_assert(rom_oracle_get(&oracle, 2, &byte, &eoi));
            ck_assert_uint_eq(byte, expected[i]);
            ck_assert_int_eq(eoi, i + 1 == count_of(expected));
        }
        close_channel(2);
    }
}
END_TEST

/** Exercise `B-A`, `#` direct buffers, `B-P`, `U1`/`U2` raw sector I/O, `B-R`/`B-W` counted I/O, and `B-F`. */
START_TEST(block_transactions) {
    // Allocate `1/0`, open a direct `#` buffer, and write 256 bytes via `B-P` + `U2`.
    load_model(_i);
    format_disks(_i);
    command("B-A:0,1,0");
    open_name(2, "#");
    command("B-P:2,0");
    uint8_t expected[DISKIMAGE_SECTOR_SIZE];
    rom_oracle_listen(&oracle, 0x62);
    for (unsigned int i = 0; i < count_of(expected); ++i) {
        expected[i] = (uint8_t)i;
        ck_assert(rom_oracle_listen_put(&oracle, expected[i], i + 1 == count_of(expected)));
    }
    command("U2:2,0,1,0");
    ck_assert_mem_eq(images[0], expected, sizeof(expected));

    // Read all 256 bytes back through `U1` and verify EOI on byte 255.
    command("U1:2,0,1,0");
    rom_oracle_talk(&oracle, 2);
    for (unsigned int i = 0; i < count_of(expected); ++i) {
        uint8_t byte;
        bool eoi;
        ck_assert(rom_oracle_talk_get(&oracle, &byte, &eoi));
        ck_assert_uint_eq(byte, expected[i]);
        ck_assert_int_eq(eoi, i + 1 == count_of(expected));
    }

    // Exercise `B-W` (stores last-char offset `1` at byte 0) and `B-R` before freeing `1/0`.
    command("B-P:2,1");
    ck_assert(rom_oracle_put(&oracle, 2, 0x41, true));
    command("B-W:2,0,1,0");
    ck_assert_uint_eq(images[0][0], 1);
    ck_assert_uint_eq(images[0][1], 0x41);
    command("B-R:2,0,1,0");
    uint8_t byte;
    bool eoi;
    ck_assert(rom_oracle_get(&oracle, 2, &byte, &eoi));
    ck_assert_uint_eq(byte, 0x41);
    ck_assert(eoi);

    // Regression: stepping from inner zone 0 (track 35/77) to outer zone 3 (track 1) with high
    // `trk_subticks` must not underflow `spb - trk_subticks` or spike `fdc_cycles`.
    command(_i == 0 ? "U1:2,0,35,0" : "U1:2,0,77,0");
    oracle.trk_subticks[0] = _i == 0 ? 630u : 310u;
    const uint64_t fdc_before = oracle.fdc_cycles;
    command("U1:2,0,1,0");
    ck_assert_uint_lt(oracle.fdc_cycles - fdc_before, 2000000u);

    close_channel(2);
    command("B-F:0,1,0");
    expect_status(_i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,0\r");
}
END_TEST

/** Create a 17-byte-record `REL` file, grow it to 20 records with `P`, close, reopen, and read record 20. */
START_TEST(relative_transactions) {
    // Create `0:REL,L,<17>` and write records `1..20` via binary `P` commands.
    load_model(_i);
    format_disks(_i);
    static const uint8_t name[] = {'0', ':', 'R', 'E', 'L', ',', 'L', ',', 17};
    open_bytes(2, name, sizeof(name));
    for (unsigned int record = 1; record <= 20; ++record) {
        const uint8_t position[] = {'P', 2, record, 0, 1};
        ck_assert_int_eq(rom_oracle_command(&oracle, 15, false, position, sizeof(position)), ROM_ORACLE_IDLE);
        rom_oracle_listen(&oracle, 0x62);
        for (unsigned int i = 0; i < 17; ++i) {
            ck_assert(rom_oracle_listen_put(&oracle, record + i, i == 16));
        }
    }
    close_channel(2);

    // Reopen the committed directory entry, position to record 20, and verify its payload.
    open_bytes(2, name, sizeof(name));
    const uint8_t position[] = {'P', 2, 20, 0, 1};
    ck_assert_int_eq(rom_oracle_command(&oracle, 15, false, position, sizeof(position)), ROM_ORACLE_IDLE);
    rom_oracle_talk(&oracle, 2);
    for (unsigned int i = 0; i < 17; ++i) {
        uint8_t byte;
        bool eoi;
        ck_assert(rom_oracle_talk_get(&oracle, &byte, &eoi));
        ck_assert_uint_eq(byte, 20 + i);
        ck_assert_int_eq(eoi, i == 16);
    }
    close_channel(2);
}
END_TEST

/** Verify persistent `READ` data-checksum (`5 -> 23`) retry exhaustion and write-protect (`8 -> 26`) rejection. */
START_TEST(controller_failures) {
    // Inject controller error 5 on `READ` (`0x80`) and verify recovery retries end at DOS 23.
    load_model(_i);
    format_disks(_i);
    open_name(2, "#");
    oracle.forced_operation = 0x80;
    oracle.forced_result = 5;
    command("U1:2,0,1,0");
    expect_status(_i == 0 ? "23,READ ERROR,01,00\r" : "23,READ ERROR,01,00,0\r");
    oracle.forced_result = 0;
    close_channel(2);

    // Enable write protection on drive 0 and verify `U2` reports DOS 26 without mutating the image.
    open_name(2, "#");
    oracle.disk[0].write_protected = true;
    const unsigned int writes = oracle.write_count;
    command("U2:2,0,1,0");
    expect_status(_i == 0 ? "26, WRITE PROTECT ON,01,00\r" : "26, WRITE PROTECT ON,01,00,0\r");
    ck_assert_uint_eq(oracle.write_count, writes);
    oracle.disk[0].write_protected = false;
    close_channel(2);

    // Forced `ORACLE_WRITE_PROTECT` (`8`) on writable media must reject before mutating the image.
    open_name(2, "#");
    images[0][0] = 0x5au;
    command("B-P:2,0");
    ck_assert(rom_oracle_put(&oracle, 2, 0xc3u, true));
    const unsigned int forced_writes = oracle.write_count;
    oracle.forced_operation = 0x90u;
    oracle.forced_result = 8u;
    command("U2:2,0,1,0");
    expect_status(_i == 0 ? "26, WRITE PROTECT ON,01,00\r" : "26, WRITE PROTECT ON,01,00,0\r");
    ck_assert_uint_eq(images[0][0], 0x5au);
    ck_assert_uint_eq(oracle.write_count, forced_writes);
    ck_assert(!oracle.disk[0].write_protected);
    oracle.forced_result = 0u;
    close_channel(2);
}
END_TEST

/** Verify that `WVERFY` (`$A0`) returns `1` on matching sector data and `7` (`25, WRITE ERROR`) on mismatch. */
START_TEST(controller_verify_error) {
    load_model(_i);
    format_disks(_i);

    // Copy sector `1/0` into buffer 0 (`$1100`) and confirm `WVERFY` (`$A0`) succeeds.
    const uint16_t header = rom_oracle_symbol(&oracle, "HDRS");
    rom_oracle_write(&oracle, header, oracle.disk[0].id[0]);
    rom_oracle_write(&oracle, header + 1, oracle.disk[0].id[1]);
    rom_oracle_write(&oracle, header + 2, 1);
    rom_oracle_write(&oracle, header + 3, 0);
    for (unsigned int i = 0; i < DISKIMAGE_SECTOR_SIZE; ++i) {
        rom_oracle_write(&oracle, 0x1100 + i, images[0][i]);
    }
    const uint16_t jobs = rom_oracle_symbol(&oracle, "JOBS");
    rom_oracle_write(&oracle, jobs, 0xa0);
    ck_assert_uint_eq(rom_oracle_read(&oracle, jobs), 1);

    // Flip byte 0 in buffer 0 and run `DOIT` so controller status 7 maps to `25, WRITE ERROR`.
    rom_oracle_write(&oracle, 0x1100, images[0][0] ^ 0xff);
    m6502_set_a(&oracle.cpu, 0xa0);
    m6502_set_x(&oracle.cpu, 0);
    ck_assert_int_eq(rom_oracle_call(&oracle, "DOIT"), ROM_ORACLE_IDLE);
    expect_status(_i == 0 ? "25, WRITE ERROR,01,00\r" : "25, WRITE ERROR,01,00,0\r");
}
END_TEST

/**
 * Verify DOS 2.7 `ATNIRQ` `CMDNUM = $FF` reset and `SEEK` vs. `SECSEK` header semantics.
 *
 * Ensures post-`OPEN`/`VALIDATE` read errors do not trigger `VALIDATE`-only `INITDR`
 * (`CLDCHN`) teardown of peer channels on 8050/8250, `SEEK` (`$B0`) ignores stale
 * sector numbers in `HDRS+3`, and DOS 2.7 `SECSEK` (`$B8`) checks disk ID mismatches.
 */
START_TEST(atn_cmdnum_and_sector_seek) {
    load_model(_i);
    format_disks(_i);

    // Create a 2-byte peer file and a 3-sector (600-byte) chained file on drive 0.
    open_name(2, "0:KEEP,S,W");
    ck_assert(rom_oracle_put(&oracle, 2, 0x41, false));
    ck_assert(rom_oracle_put(&oracle, 2, 0x42, true));
    close_channel(2);
    open_name(2, "0:CHAIN,S,W");
    rom_oracle_listen(&oracle, 0x62);
    for (unsigned int i = 0; i < 600; ++i) {
        ck_assert(rom_oracle_listen_put(&oracle, (uint8_t)i, i == 599));
    }
    close_channel(2);

    // Open both readers (`OPEN` sets `CMDNUM = 0`, which equals `VAL` on DOS 2.7),
    // then inject a `READ` error before `i == 252` queues `RDBUF` for sector 3 and
    // hold it through `i == 506` where `DBLBUF -> WATJOB` awaits sector 3 and enters
    // `JERROR`. `TLKERR` must close only SA 2 while leaving peer SA 3 readable.
    open_name(3, "0:KEEP,S,R");
    open_name(2, "0:CHAIN,S,R");
    uint8_t byte;
    bool eoi;
    rom_oracle_talk(&oracle, 2);
    for (unsigned int i = 0; i < 252; ++i) {
        ck_assert(rom_oracle_talk_get(&oracle, &byte, &eoi));
    }
    oracle.forced_operation = 0x80;
    oracle.forced_result = 5;
    for (unsigned int i = 252; i < 507; ++i) {
        ck_assert(rom_oracle_talk_get(&oracle, &byte, &eoi));
    }
    oracle.forced_result = 0;
    ck_assert(!rom_oracle_get(&oracle, 2, &byte, &eoi));
    expect_status(_i == 0 ? "23,READ ERROR,17,02\r" : "23,READ ERROR,38,12,0\r");
    ck_assert(rom_oracle_get(&oracle, 3, &byte, &eoi));
    ck_assert_uint_eq(byte, 0x41);
    ck_assert(!eoi);
    ck_assert(rom_oracle_get(&oracle, 3, &byte, &eoi));
    ck_assert_uint_eq(byte, 0x42);
    ck_assert(eoi);
    close_channel(3);

    // Verify `SEEK` (`$B0`) succeeds and populates `HDRS` IDs even when `HDRS+3`
    // holds a stale sector number (`28`) larger than the directory track's limit.
    const uint16_t header = rom_oracle_symbol(&oracle, "HDRS");
    const uint16_t jobs = rom_oracle_symbol(&oracle, "JOBS");
    const uint8_t dir_track = _i == 0 ? 18 : 39;
    rom_oracle_write(&oracle, header, 0);
    rom_oracle_write(&oracle, header + 1, 0);
    rom_oracle_write(&oracle, header + 2, dir_track);
    rom_oracle_write(&oracle, header + 3, 28);
    rom_oracle_write(&oracle, jobs, 0xb0);
    ck_assert_uint_eq(rom_oracle_read(&oracle, jobs), 1);
    ck_assert_uint_eq(rom_oracle_read(&oracle, header), oracle.disk[0].id[0]);
    ck_assert_uint_eq(rom_oracle_read(&oracle, header + 1), oracle.disk[0].id[1]);

    // On DOS 2.7 (`8050`/`8250`), verify `SECSEK` (`$B8`) checks `HDRS` IDs
    // against the medium and reports `29, DISK ID MISMATCH` without overwriting `HDRS`.
    if (_i != 0) {
        const uint8_t expected_id = oracle.disk[0].id[0];
        oracle.disk[0].id[0] ^= 0xff;
        rom_oracle_write(&oracle, header + 2, 1);
        rom_oracle_write(&oracle, header + 3, 0);
        m6502_set_a(&oracle.cpu, 0xb8);
        m6502_set_x(&oracle.cpu, 0);
        ck_assert_int_eq(rom_oracle_call(&oracle, "DOIT"), ROM_ORACLE_IDLE);
        ck_assert_uint_eq(rom_oracle_read(&oracle, header), expected_id);
        expect_status("29, DISK ID MISMATCH,01,00,0\r");
    }
}
END_TEST

/** Verify whole-disk `DUPLICATE` (`D1=0`) byte parity and the complete 96-byte BASIC `$1` directory stream. */
START_TEST(duplicate_and_directory) {
    // Write a 2-byte `ENTRY` file on drive 0 (`ORACLE,ID`), duplicate drive 0
    // onto drive 1 (`SECOND,XY`), and assert raw disk equality.
    load_model(_i);
    format_disks(_i);
    open_name(2, "0:ENTRY,S,W");
    ck_assert(rom_oracle_put(&oracle, 2, 0x41, false));
    ck_assert(rom_oracle_put(&oracle, 2, 0x42, true));
    close_channel(2);
    command("D1=0");
    ck_assert_mem_eq(images[0], images[1], oracle.disk[0].size);

    // Consume `$1` on SA 0 and verify every byte of the BASIC header, entry row,
    // free-block row (`663` on 4040, `2051` on 8050, `4132` on 8250), and `{0, 0, 0}` EOF.
    open_name(0, "$1");
    uint8_t listing[128];
    size_t count = 0;
    bool eoi = false;
    rom_oracle_talk(&oracle, 0);
    while (!eoi) {
        ck_assert_uint_lt(count, sizeof(listing));
        ck_assert(rom_oracle_talk_get(&oracle, &listing[count++], &eoi));
    }
    const uint16_t free_blocks = _i == 0 ? 663u : _i == 1 ? 2051u : 4132u;
    const uint8_t version = _i == 0 ? 'A' : 'C';
    const uint8_t expected[] = {
        0x01,
        0x04,
        0x01,
        0x01,
        0x01,
        0x00,
        0x12,
        '"',
        'O',
        'R',
        'A',
        'C',
        'L',
        'E',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        '"',
        ' ',
        'I',
        'D',
        ' ',
        '2',
        version,
        0x00,
        0x01,
        0x01,
        0x01,
        0x00,
        ' ',
        ' ',
        ' ',
        '"',
        'E',
        'N',
        'T',
        'R',
        'Y',
        '"',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        'S',
        'E',
        'Q',
        ' ',
        ' ',
        0x00,
        0x01,
        0x01,
        (uint8_t)free_blocks,
        (uint8_t)(free_blocks >> 8),
        'B',
        'L',
        'O',
        'C',
        'K',
        'S',
        ' ',
        'F',
        'R',
        'E',
        'E',
        '.',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        ' ',
        0x00,
        0x00,
        0x00,
    };
    ck_assert_uint_eq(count, sizeof(expected));
    ck_assert_mem_eq(listing, expected, sizeof(expected));
    close_channel(0);
}
END_TEST

/** Verify non-EOI `LISTEN` chunking, mid-stream secondary reselection, and unopened `SA 1` `LSN25` sink. */
START_TEST(listen_chunking_reselection_and_save_sink) {
    load_model(_i);
    format_disks(_i);

    // Split `"R0:NEW=OLD"` across two separate `SECOND 15` `LISTEN` frames where
    // only the second frame asserts EOI, confirming `UNLISTEN` waits for `CMDWAT`.
    open_name(2, "0:OLD,S,W");
    ck_assert(rom_oracle_put(&oracle, 2, 0x33, true));
    close_channel(2);
    rom_oracle_listen(&oracle, 0x6f);
    for (const char* p = "R0:NEW"; *p != '\0'; ++p) {
        ck_assert(rom_oracle_listen_put(&oracle, (uint8_t)*p, false));
    }
    ck_assert_int_eq(rom_oracle_unlisten(&oracle), ROM_ORACLE_IDLE);
    ck_assert_uint_eq(value("CMDWAT"), 0);
    rom_oracle_listen(&oracle, 0x6f);
    for (const char* p = "=OLD"; *p != '\0'; ++p) {
        ck_assert(rom_oracle_listen_put(&oracle, (uint8_t)*p, p[1] == '\0'));
    }
    ck_assert_int_eq(rom_oracle_unlisten(&oracle), ROM_ORACLE_IDLE);
    expect_status(_i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,0\r");

    // Start `OPEN 3` without EOI and reselect `SECOND 2` on an open writer:
    // bytes with EOI must route to SA 2 data rather than dispatching `OPEN 3`.
    open_name(2, "0:DATA,S,W");
    rom_oracle_listen(&oracle, 0xf3);
    ck_assert(rom_oracle_listen_put(&oracle, '0', false));
    ck_assert(rom_oracle_listen_put(&oracle, ':', false));
    rom_oracle_listen(&oracle, 0x62);
    ck_assert(rom_oracle_listen_put(&oracle, 0x77, true));
    ck_assert_int_eq(rom_oracle_unlisten(&oracle), ROM_ORACLE_IDLE);
    ck_assert_uint_eq(rom_oracle_read(&oracle, rom_oracle_symbol(&oracle, "LINTAB") + 3), 0xff);
    close_channel(2);
    open_name(2, "0:DATA,S,R");
    uint8_t byte;
    bool eoi;
    ck_assert(rom_oracle_get(&oracle, 2, &byte, &eoi));
    ck_assert_uint_eq(byte, 0x77);
    close_channel(2);

    // Unopened `SA 1` (`SAVE`) accepts and discards `LISTEN` bytes (`LSN25`), whereas `SA 4` rejects them.
    ck_assert(rom_oracle_put(&oracle, 1, 0xaa, false));
    ck_assert(rom_oracle_put(&oracle, 1, 0xbb, true));
    ck_assert(!rom_oracle_put(&oracle, 4, 0xaa, true));
}
END_TEST

/** Confirm that `RS = 0` in `NULBUF` hits `ROM_ORACLE_BUDGET_EXHAUSTED` and recovers cleanly via `rom_oracle_boot`. */
START_TEST(zero_record_stalls) {
    load_model(_i);
    rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "LINDX"), 0);
    rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "BUF0"), 0);
    rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "BUF1"), 0x81);
    rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "NR"), 2);
    rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "RS"), 0);
    ck_assert_int_eq(rom_oracle_call(&oracle, "NULBUF"), ROM_ORACLE_BUDGET_EXHAUSTED);
    ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);
}
END_TEST

/** Exercise warm reset (`U9`) and full main-CPU diagnostic cold reset (`U:` -> `DSKINT`) followed by `I0`. */
START_TEST(warm_and_cold_reset) {
    load_model(_i);
    format_disks(_i);

    // `format_disks` leaves `DRVNUM = 1` from `N1:SECOND,XY`. Warm reset (`U9`)
    // jumps to `DIAGOK`/`BEGIN` without clearing zero-page `DRVNUM` (so DOS 2.7
    // formats `,1`), whereas cold reset (`U:`) runs `DSKINT` zero-page/ROM/RAM
    // diagnostics, clears `DRVNUM` to `0`, and completes the `$1000` controller rendezvous.
    command("U9");
    expect_status(_i == 0 ? "73,CBM DOS V2,00,00\r" : "73,CBM DOS V2.7,00,00,1\r");
    command("U:");
    expect_status(_i == 0 ? "73,CBM DOS V2,00,00\r" : "73,CBM DOS V2.7,00,00,0\r");
    ck_assert_uint_eq(value("LSNADR"), 0x2b);
    ck_assert_uint_eq(M6502_GET_ADDR(oracle.fdc_pins) & 0x1fffu, (_i == 0 ? 0xfc54u : 0xfc17u) & 0x1fffu);
    command("I0");
    expect_status(_i == 0 ? "00, OK,00,00\r" : "00, OK,00,00,0\r");
}
END_TEST

/** Verify 8250 `V0` (`VALIDATE`) over a 4,100-block SEQ file completes without falsely stalling. */
START_TEST(validate_near_full_d82) {
    load_model(2);
    format_disks(2);

    // Chain 4,100 distinct sectors across non-system D82 tracks (`1..37`, `40..154`) and publish
    // a single closed `SEQ` entry (`BIGSEQ`) on `(39, 1)`.
    const unsigned int target_blocks = 4100u;
    uint8_t chain_trk[4100];
    uint8_t chain_sec[4100];
    unsigned int count = 0u;
    for (unsigned int trk = 1u; trk <= 154u && count < target_blocks; ++trk) {
        if (trk == 38u || trk == 39u) {
            continue;
        }
        unsigned int secs = 0u;
        ck_assert(diskimage_track_sectors(diskimage_type_d82, trk, &secs));
        for (unsigned int sec = 0u; sec < secs && count < target_blocks; ++sec) {
            chain_trk[count] = (uint8_t)trk;
            chain_sec[count] = (uint8_t)sec;
            ++count;
        }
    }
    ck_assert_uint_eq(count, target_blocks);

    for (unsigned int i = 0u; i < target_blocks; ++i) {
        uint32_t off = 0u;
        ck_assert(diskimage_sector_offset(diskimage_type_d82, chain_trk[i], chain_sec[i], &off));
        uint8_t* const sector = images[0] + off;
        memset(sector, 0, DISKIMAGE_SECTOR_SIZE);
        if (i + 1u < target_blocks) {
            sector[0] = chain_trk[i + 1u];
            sector[1] = chain_sec[i + 1u];
        } else {
            sector[0] = 0u;
            sector[1] = 2u;
        }
    }

    uint32_t dir1_off = 0u;
    ck_assert(diskimage_sector_offset(diskimage_type_d82, 39u, 1u, &dir1_off));
    uint8_t* const dir1 = images[0] + dir1_off;
    memset(dir1, 0, DISKIMAGE_SECTOR_SIZE);
    dir1[0] = 0u;
    dir1[1] = 0xffu;
    dir1[2] = 0x81u;
    dir1[3] = chain_trk[0];
    dir1[4] = chain_sec[0];
    memset(dir1 + 5, 0xa0, 16);
    memcpy(dir1 + 5, "BIGSEQ", 6);
    dir1[30] = (uint8_t)(target_blocks & 0xffu);
    dir1[31] = (uint8_t)(target_blocks >> 8u);

    command("V0");
    ck_assert_int_eq(oracle.last_result, ROM_ORACLE_IDLE);
    expect_status("00, OK,00,00,0\r");
}
END_TEST

/** Verify that a cycle-budget stall inside `GET` aborts `rom_oracle_get` instead of passing silently. */
START_TEST(stalled_get_aborts) {
    load_model(0);
    format_disks(0);

    // Populate `18/1` with 8 closed entries (`GETNAM` prefetches slot 7 while
    // formatting slot 6 so `OPEN "$0"` fills buffer 0 and returns `RDYTLK`
    // without reading `18/2`) and point `18/2` back to `18/2` with 0 entries so
    // `GETDIR` loops forever inside `GET` on byte 255.
    uint32_t dir1_off, dir2_off;
    ck_assert(diskimage_sector_offset(diskimage_type_d64, 18, 1, &dir1_off));
    ck_assert(diskimage_sector_offset(diskimage_type_d64, 18, 2, &dir2_off));
    uint8_t* const dir1 = images[0] + dir1_off;
    uint8_t* const dir2 = images[0] + dir2_off;
    memset(dir1, 0, DISKIMAGE_SECTOR_SIZE);
    dir1[0] = 18;
    dir1[1] = 2;
    for (unsigned int slot = 0; slot < 8; ++slot) {
        uint8_t* const entry = dir1 + 32u * slot;
        entry[2] = 0x81;
        entry[3] = 1;
        entry[4] = 0;
        memset(entry + 5, 0xa0, 16);
        entry[5] = 'F';
        entry[6] = (uint8_t)('0' + slot);
        entry[30] = 1;
    }
    memset(dir2, 0, DISKIMAGE_SECTOR_SIZE);
    dir2[0] = 18;
    dir2[1] = 2;

    open_name(0, "$0");
    test_expect_fatal_message("GET exhausted cycle budget on SA 0");
    uint8_t byte;
    bool eoi = false;
    rom_oracle_talk(&oracle, 0);
    for (unsigned int i = 0; i < 300; ++i) {
        ck_assert(rom_oracle_talk_get(&oracle, &byte, &eoi));
    }
}
END_TEST

/** Verify that a missing drive-ROM directory aborts `rom_oracle_load` instead of skipping. */
START_TEST(missing_oracle_aborts) {
    ck_assert_int_eq(setenv("ECONOPET_DRIVE_ROMS_DIR", "/opt/econopet/drive-roms-nonexistent", 1), 0);
    test_expect_fatal_message("missing drive ROM binary");
    rom_oracle_load(&oracle, DOS_MODEL_4040, 0);
}
END_TEST

/** Remove temporary tampered ROM chip before `fatal()` terminates the forked test child. */
static void cleanup_tampered_dir(void) {
    char path[512];
    snprintf(path, sizeof(path), "%s/901468-14.bin", tampered_dir);
    unlink(path);
    rmdir(tampered_dir);
}

/** Verify that a corrupted ROM chip fails `RM10` checksum verification on load. */
START_TEST(corrupt_oracle_rom_aborts) {
    strcpy(tampered_dir, "/tmp/econopet-oracle-tamper-XXXXXX");
    ck_assert_ptr_nonnull(mkdtemp(tampered_dir));
    char chip_path[512];
    snprintf(chip_path, sizeof(chip_path), "%s/901468-14.bin", tampered_dir);
    FILE* const out = fopen(chip_path, "wb");
    ck_assert_ptr_nonnull(out);
    uint8_t bad_chip[4096] = {1u};
    ck_assert_uint_eq(fwrite(bad_chip, 1, sizeof(bad_chip), out), sizeof(bad_chip));
    fclose(out);
    ck_assert_int_eq(setenv("ECONOPET_DRIVE_ROMS_DIR", tampered_dir, 1), 0);
    test_expect_fatal_callback(cleanup_tampered_dir);
    test_expect_fatal_message("RM10 checksum mismatch");
    rom_oracle_load(&oracle, DOS_MODEL_4040, 0);
}
END_TEST

/** Construct the Check `rom_oracle` test suite across all three drive models (`4040`, `8050`, `8250`). */
Suite* rom_oracle_suite(void) {
    Suite* const suite = suite_create("rom_oracle");
    TCase* const cases = tcase_create("reference");
    tcase_add_checked_fixture(cases, NULL, teardown);
    tcase_add_loop_test(cases, boot_and_memory_map, 0, 3);
    tcase_add_loop_test(cases, rom_self_checksums, 0, 3);
    tcase_add_loop_test(cases, sequential_transactions, 0, 3);
    tcase_add_loop_test(cases, short_files_and_replace, 0, 3);
    tcase_add_loop_test(cases, block_transactions, 0, 3);
    tcase_add_loop_test(cases, relative_transactions, 0, 3);
    tcase_add_loop_test(cases, controller_failures, 0, 3);
    tcase_add_loop_test(cases, controller_verify_error, 0, 3);
    tcase_add_loop_test(cases, atn_cmdnum_and_sector_seek, 0, 3);
    tcase_add_loop_test(cases, duplicate_and_directory, 0, 3);
    tcase_add_loop_test(cases, listen_chunking_reselection_and_save_sink, 0, 3);
    tcase_add_loop_test(cases, zero_record_stalls, 0, 3);
    tcase_add_loop_test(cases, warm_and_cold_reset, 0, 3);
    tcase_add_loop_test(cases, absent_media, 0, 3);
    tcase_add_test(cases, validate_near_full_d82);
    suite_add_tcase(suite, cases);
    return suite;
}

/** Construct the process-isolated Check suite for fatal ROM-oracle errors. */
Suite* rom_oracle_fatal_suite(void) {
    Suite* const suite = suite_create("rom_oracle_fatal");
    TCase* const cases = tcase_create("invariants");
    tcase_set_timeout(cases, 90);
    tcase_add_checked_fixture(cases, NULL, teardown);
    tcase_add_test_raise_signal(cases, stalled_get_aborts, SIGABRT);
    tcase_add_test_raise_signal(cases, missing_oracle_aborts, SIGABRT);
    tcase_add_test_raise_signal(cases, corrupt_oracle_rom_aborts, SIGABRT);
    suite_add_tcase(suite, cases);
    return suite;
}
