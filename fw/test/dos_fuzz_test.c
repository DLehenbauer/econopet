// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "dos_fuzz_test.h"

#include <inttypes.h>

#include "ieee/dos_internal.h"
#include "rom_oracle.h"

/** Default nonzero `xorshift64*` seed when `ECONOPET_FUZZ_SEED` is unset. */
#define FUZZ_DEFAULT_SEED UINT64_C(0x6502404080508250)

/** Default iterations per subroutine and drive model when `ECONOPET_FUZZ_ITERATIONS` is unset. */
#define FUZZ_DEFAULT_ITERATIONS 10000u

/** Shared 6502 ROM oracle instance reused across differential fuzz cases. */
static rom_oracle_t oracle;

/** Initial seed recorded for the active case so failures print an exact replay token. */
static uint64_t seed;

/** Mutable 64-bit `xorshift64*` PRNG state stepped by `random_next`. */
static uint64_t random_state;

/** Number of randomized trials to execute in the active differential case. */
static unsigned int iterations;

/** Parse positive integer environment variable `name` in `[1, limit]`, or return `fallback` when unset. */
static uint64_t environment_number(const char* const name, const uint64_t fallback, const uint64_t limit) {
    const char* const text = getenv(name);
    if (text == NULL) {
        return fallback;
    }
    char* end;
    errno = 0;
    const uint64_t result = strtoull(text, &end, 0);
    ck_assert_msg(text[0] != '-' && text[0] != '\0' && *end == '\0' && errno == 0 && result != 0 && result <= limit,
                  "invalid %s: %s", name, text);
    return result;
}

/** Advance `random_state` with `xorshift64*` and return the next 64-bit pseudorandom value. */
static uint64_t random_next(void) {
    random_state ^= random_state >> 12;
    random_state ^= random_state << 25;
    random_state ^= random_state >> 27;
    return random_state * UINT64_C(2685821657736338717);
}

/** Boot `oracle` for `model` (`0..2`), initialize replay parameters, and log the active seed. */
static void prepare(const unsigned int model, const char* const routine) {
    rom_oracle_load(&oracle, DOS_MODEL_4040 + model, 0);
    ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);

    // Seed the deterministic PRNG and emit a reproduction banner to stderr.
    seed = environment_number("ECONOPET_FUZZ_SEED", FUZZ_DEFAULT_SEED, UINT64_MAX);
    iterations = environment_number("ECONOPET_FUZZ_ITERATIONS", FUZZ_DEFAULT_ITERATIONS, UINT_MAX);
    random_state = seed;
    fprintf(stderr, "ROM differential %s model=%u seed=0x%016" PRIx64 " iterations=%u\n", routine, model, seed,
            iterations);
}

/** Differentially fuzz production `dos_fndrel` against ROM `FNDREL` (`MULPLY`/`DIV254`/`DIV120`/`DIV006`). */
START_TEST(fndrel_differential) {
    prepare(_i, "FNDREL");
    const uint16_t fndrel = rom_oracle_symbol(&oracle, "FNDREL");
    const uint16_t lindx = rom_oracle_symbol(&oracle, "LINDX");
    const uint16_t recl = rom_oracle_symbol(&oracle, "RECL");
    const uint16_t rech = rom_oracle_symbol(&oracle, "RECH");
    const uint16_t rs = rom_oracle_symbol(&oracle, "RS");
    const uint16_t recptr = rom_oracle_symbol(&oracle, "RECPTR");
    const uint16_t ssnum = rom_oracle_symbol(&oracle, "SSNUM");
    const uint16_t ssind = rom_oracle_symbol(&oracle, "SSIND");
    const uint16_t relptr = rom_oracle_symbol(&oracle, "RELPTR");
    const uint16_t grpnum = _i == 2 ? rom_oracle_symbol(&oracle, "GRPNUM") : 0;

    dos_unit_t unit;
    dos_init(&unit, oracle.model, 0u);

    for (unsigned int iteration = 0; iteration < iterations; ++iteration) {
        const uint16_t record = random_next();
        const uint8_t size = 1 + random_next() % UINT8_MAX;
        const uint8_t position = random_next();
        const uint8_t offset = position == 0 || position > size ? 0 : position - 1;

        unit.lindx = 0u;
        unit.nbkl[0] = (uint8_t)record;
        unit.nbkh[0] = (uint8_t)(record >> 8u);
        unit.rs[0] = size;
        unit.recptr = offset;
        dos_fndrel(&unit);

        rom_oracle_write(&oracle, lindx, 0);
        rom_oracle_write(&oracle, recl, record);
        rom_oracle_write(&oracle, rech, record >> 8);
        rom_oracle_write(&oracle, rs, size);
        rom_oracle_write(&oracle, recptr, offset);

        ck_assert_int_eq(rom_oracle_call_addr(&oracle, fndrel), ROM_ORACLE_RETURNED);
        const uint8_t actual_grp = _i == 2 ? unit.grpnum : 0u;
        const uint8_t group = _i == 2 ? rom_oracle_read(&oracle, grpnum) : 0;
        ck_assert_msg(unit.ssnum == rom_oracle_read(&oracle, ssnum) && unit.ssind == rom_oracle_read(&oracle, ssind) &&
                          unit.relptr == rom_oracle_read(&oracle, relptr) && actual_grp == group,
                      "FNDREL model=%d seed=0x%016" PRIx64 " iteration=%u record=%u size=%u position=%u", _i, seed,
                      iteration, record, size, position);
    }
}
END_TEST

/** Differentially fuzz production `dos_nulbuf` against ROM `NULBUF`/`ADDNR` across all 256 buffer bytes and `NR`. */
START_TEST(nulbuf_differential) {
    prepare(_i, "NULBUF");
    const uint16_t nulbuf = rom_oracle_symbol(&oracle, "NULBUF");
    const uint16_t lindx = rom_oracle_symbol(&oracle, "LINDX");
    const uint16_t buf0 = rom_oracle_symbol(&oracle, "BUF0");
    const uint16_t buf1 = rom_oracle_symbol(&oracle, "BUF1");
    const uint16_t rs = rom_oracle_symbol(&oracle, "RS");
    const uint16_t nr = rom_oracle_symbol(&oracle, "NR");

    dos_unit_t unit;
    dos_init(&unit, oracle.model, 0u);

    for (unsigned int iteration = 0; iteration < iterations; ++iteration) {
        const uint8_t size = iteration < 4u ? 0u : (uint8_t)(1u + random_next() % UINT8_MAX);
        const uint8_t next = iteration < 3u ? (uint8_t)iteration : (uint8_t)random_next();
        for (unsigned int byte = 0; byte < DISKIMAGE_SECTOR_SIZE; ++byte) {
            const uint8_t val = random_next();
            unit.bufs[0][byte] = val;
            rom_oracle_write(&oracle, 0x1100 + byte, val);
        }

        unit.stalled = false;
        unit.lindx = 0u;
        unit.buf0[0] = 0u;
        unit.buf1[0] = 0x81u;
        unit.rs[0] = size;
        unit.nr[0] = next;
        dos_ctx_t ctx = {.unit = &unit, .trap_armed = true};
        const int trapped = setjmp(ctx.cmderr_env);
        if (trapped == 0) {
            dos_nulbuf(&ctx);
        }
        ck_assert_int_eq(unit.stalled, size == 0u);

        rom_oracle_write(&oracle, lindx, 0);
        rom_oracle_write(&oracle, buf0, 0);
        rom_oracle_write(&oracle, buf1, 0x81);
        rom_oracle_write(&oracle, rs, size);
        rom_oracle_write(&oracle, nr, next);
        const rom_oracle_result_t ores = rom_oracle_call_addr(&oracle, nulbuf);
        ck_assert_int_eq(ores, size == 0u ? ROM_ORACLE_BUDGET_EXHAUSTED : ROM_ORACLE_RETURNED);
        ck_assert_msg(unit.nr[0] == rom_oracle_read(&oracle, nr) &&
                          memcmp(unit.bufs[0], &oracle.sram[0][256], DISKIMAGE_SECTOR_SIZE) == 0,
                      "NULBUF model=%d seed=0x%016" PRIx64 " iteration=%u size=%u NR=%u", _i, seed, iteration, size,
                      next);
        if (size == 0u) {
            ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);
        }
    }
}
END_TEST

/** Differentially fuzz production `dos_sscalc` and `dos_ssscal` against ROM `SSCALC`/`SSSCAL`. */
START_TEST(side_count_differential) {
    prepare(_i, "SSCALC/SSSCAL");
    const uint16_t routine = rom_oracle_symbol(&oracle, _i == 2 ? "SSSCAL" : "SSCALC");
    const uint16_t t1 = rom_oracle_symbol(&oracle, "T1");
    const uint16_t t2 = rom_oracle_symbol(&oracle, "T2");
    const uint16_t t3 = rom_oracle_symbol(&oracle, "T3");
    const uint16_t t4 = rom_oracle_symbol(&oracle, "T4");
    const uint16_t r3 = _i == 2 ? rom_oracle_symbol(&oracle, "R3") : 0;
    const uint16_t result_addr = _i == 2 ? rom_oracle_symbol(&oracle, "RESULT") : 0;

    dos_unit_t unit;
    dos_init(&unit, oracle.model, 0u);

    for (unsigned int iteration = 0; iteration < iterations; ++iteration) {
        // Sample arbitrary byte-wide `(group, side, index)` inputs (including wrap boundaries)
        // and convert `SSIND` to `T3 = SSIND - (SSIOFF - 2)` as `close:CLSREL`/`CLSBIG` does.
        const uint8_t group = random_next() % (DOS_REL_MAX_GROUP + 1u);
        const uint8_t side = random_next() % DOS_REL_SIDE_COUNT;
        const uint8_t index = DOS_REL_POINTER_OFFSET + 2u * (random_next() % DOS_REL_POINTER_COUNT);
        const uint8_t t3_val = (uint8_t)(index - (DOS_REL_POINTER_OFFSET - 2u));
        const uint16_t actual = _i == 2 ? (uint16_t)(dos_ssscal(group, side, t3_val) + 2u)
                                        : dos_sscalc(&unit, side, t3_val, (uint8_t)(side + 1u));
        rom_oracle_write(&oracle, t3, t3_val);

        // Invoke `SSSCAL` (`RESULT + 2` includes the current side sector and
        // super-side sector on 8250) or `SSCALC` (`T1/T2` on 4040 and 8050).
        uint16_t expected;
        if (_i == 2) {
            rom_oracle_write(&oracle, t4, side);
            rom_oracle_write(&oracle, r3, group);
            ck_assert_int_eq(rom_oracle_call_addr(&oracle, routine), ROM_ORACLE_RETURNED);
            expected =
                (uint16_t)(rom_oracle_read(&oracle, result_addr) | (rom_oracle_read(&oracle, result_addr + 1) << 8)) +
                2;
        } else {
            rom_oracle_write(&oracle, t4, side + 1);
            rom_oracle_write(&oracle, t1, 0);
            rom_oracle_write(&oracle, t2, 0);
            m6502_set_x(&oracle.cpu, side);
            ck_assert_int_eq(rom_oracle_call_addr(&oracle, routine), ROM_ORACLE_RETURNED);
            expected = rom_oracle_read(&oracle, t1) | (rom_oracle_read(&oracle, t2) << 8);
        }
        ck_assert_msg(actual == expected,
                      "SSCALC model=%d seed=0x%016" PRIx64 " iteration=%u group=%u side=%u index=%u", _i, seed,
                      iteration, group, side, index);
    }
}
END_TEST

/** Edge-biased token alphabet for parser and filename differential fuzzing. */
static uint8_t random_token_byte(void) {
    static const uint8_t alphabet[] = {
        ':', ',', '=', '*', '?', '@', '$', '#', '0', '1', '2', '\r', 0x8du, 0xa0u,
        'R', 'W', 'A', 'M', 'D', 'S', 'P', 'U', 'L', 'X', 'Y', ' ',  '/',   '-',
    };
    const uint64_t r = random_next();
    return (r & 7u) == 0u ? (uint8_t)(r >> 8u) : alphabet[(r >> 8u) % count_of(alphabet)];
}

/** Extract the prepared channel-15 status string from a `dos_unit_t` without mutating it. */
static size_t dos_status_slice(const dos_unit_t* const unit, uint8_t out[64]) {
    const uint8_t last = unit->lstchr[DOS_ERRCHN];
    const uint8_t len = (uint8_t)(last - DOS_ERRBUF_OFFSET + 1u);
    memcpy(out, &unit->bufs[DOS_CMD_BUF][DOS_ERRBUF_OFFSET], len);
    return len;
}

/** Differentially fuzz `CMDSET` + `TAGCMD` + `ALLDRS` + `FS1SET` against the 6502 ROM. */
START_TEST(parse_tagcmd_differential) {
    prepare(_i, "CMDSET+TAGCMD+ALLDRS+FS1SET");
    const uint16_t okerr = rom_oracle_symbol(&oracle, "OKERR");
    const uint16_t cmdset = rom_oracle_symbol(&oracle, "CMDSET");
    const uint16_t tagcmd = rom_oracle_symbol(&oracle, "TAGCMD");
    const uint16_t alldrs = rom_oracle_symbol(&oracle, "ALLDRS");
    const uint16_t fs1set = rom_oracle_symbol(&oracle, "FS1SET");
    const uint16_t cmdbuf = rom_oracle_symbol(&oracle, "CMDBUF");
    const uint16_t buftab_cb = rom_oracle_symbol(&oracle, "BUFTAB") + 28u;
    const uint16_t cmdnum_addr = rom_oracle_symbol(&oracle, "CMDNUM");
    const uint16_t cmdsiz_addr = rom_oracle_symbol(&oracle, "CMDSIZ");
    const uint16_t filtbl_addr = rom_oracle_symbol(&oracle, "FILTBL");
    const uint16_t f1cnt_addr = rom_oracle_symbol(&oracle, "F1CNT");
    const uint16_t f2cnt_addr = rom_oracle_symbol(&oracle, "F2CNT");
    const uint16_t f2ptr_addr = rom_oracle_symbol(&oracle, "F2PTR");
    const uint16_t patflg_addr = rom_oracle_symbol(&oracle, "PATFLG");
    const uint16_t image_addr = rom_oracle_symbol(&oracle, "IMAGE");
    const uint16_t filtrk_addr = rom_oracle_symbol(&oracle, "FILTRK");
    const uint16_t fildat_addr = _i == 0 ? rom_oracle_symbol(&oracle, "FILDAT") : rom_oracle_symbol(&oracle, "PATTYP");
    const uint16_t fildrv_addr = _i == 0 ? 0u : rom_oracle_symbol(&oracle, "FILDRV");
    const uint16_t typflg_addr = rom_oracle_symbol(&oracle, "TYPFLG");
    const uint16_t lstdrv_addr = rom_oracle_symbol(&oracle, "LSTDRV");
    const uint16_t errbuf_addr = rom_oracle_symbol(&oracle, "ERRBUF");
    const uint16_t lstchr_err = rom_oracle_symbol(&oracle, "LSTCHR") + DOS_ERRCHN;
    const uint16_t orgsa_addr = rom_oracle_symbol(&oracle, "ORGSA");
    const uint16_t lsnact_addr = rom_oracle_symbol(&oracle, "LSNACT");
    const uint16_t tlkact_addr = rom_oracle_symbol(&oracle, "TLKACT");
    const uint8_t pcmd = _i == 0 ? 8u : 9u;

    dos_unit_t unit;
    dos_init(&unit, oracle.model, 0u);
    dos_ctx_t ctx = {.unit = &unit, .media = NULL, .unit_index = 0u, .trap_armed = true};

    for (unsigned int iteration = 0; iteration < iterations; ++iteration) {
        const uint8_t len = (uint8_t)(random_next() % 63u);
        const uint8_t lstdrv = (uint8_t)(random_next() & 1u);
        const uint8_t cmd_idx = (uint8_t)((pcmd - 1u) + (random_next() % 5u));
        const uint8_t strsiz_seed = (uint8_t)random_next();
        const uint8_t tempsa_seed = (uint8_t)random_next();

        // Seed identical 59-byte `CMDBUF` residue and `$433A..$433D` neighbors on both engines.
        for (uint8_t b = 0u; b < DOS_CMD_CAPACITY; ++b) {
            const uint8_t residue = random_token_byte();
            unit.bufs[DOS_CMD_BUF][b] = residue;
            rom_oracle_write(&oracle, cmdbuf + b, residue);
        }
        *dos_strsiz_ptr(&unit) = strsiz_seed;
        *dos_tempsa_ptr(&unit) = tempsa_seed;
        *dos_cmdnum_ptr(&unit) = cmd_idx;
        unit.lstdrv = lstdrv;
        unit.orgsa = 0x6fu;
        unit.lsnact = 0u;
        unit.tlkact = 0u;

        rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "STRSIZ"), strsiz_seed);
        rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "TEMPSA"), tempsa_seed);
        rom_oracle_write(&oracle, cmdnum_addr, cmd_idx);
        rom_oracle_write(&oracle, lstdrv_addr, lstdrv);
        rom_oracle_write(&oracle, orgsa_addr, 0x6fu);
        rom_oracle_write(&oracle, lsnact_addr, 0u);
        rom_oracle_write(&oracle, tlkact_addr, 0u);

        // Stream `len` bytes through `PUT`-equivalent command collection (`< 59` limit).
        unit.buftab[DOS_CMD_BUF] = 0u;
        rom_oracle_write(&oracle, buftab_cb, 0u);
        for (uint8_t i = 0u; i < len; ++i) {
            const uint8_t ch = random_token_byte();
            if (unit.buftab[DOS_CMD_BUF] < DOS_CMD_CAPACITY) {
                const uint8_t pos = unit.buftab[DOS_CMD_BUF]++;
                unit.bufs[DOS_CMD_BUF][pos] = ch;
                rom_oracle_write(&oracle, cmdbuf + pos, ch);
                rom_oracle_write(&oracle, buftab_cb, unit.buftab[DOS_CMD_BUF]);
            }
        }

        // Run `OKERR -> CMDSET -> TAGCMD -> ALLDRS -> FS1SET` in C and on `m6502.h`.
        bool c_err = false;
        dos_okerr(&unit);
        if (setjmp(ctx.cmderr_env) == 0) {
            dos_cmdset(&ctx);
            *dos_cmdnum_ptr(&unit) = cmd_idx;
            dos_tagcmd(&ctx);
            dos_alldrs(&unit);
            dos_fs1set(&unit);
        } else {
            c_err = true;
        }

        ck_assert_int_eq(rom_oracle_call_addr(&oracle, okerr), ROM_ORACLE_RETURNED);
        bool rom_err = rom_oracle_call_addr(&oracle, cmdset) != ROM_ORACLE_RETURNED;
        if (!rom_err) {
            rom_oracle_write(&oracle, cmdnum_addr, cmd_idx);
            rom_err = rom_oracle_call_addr(&oracle, tagcmd) != ROM_ORACLE_RETURNED;
        }
        if (!rom_err) {
            ck_assert_int_eq(rom_oracle_call_addr(&oracle, alldrs), ROM_ORACLE_RETURNED);
            ck_assert_int_eq(rom_oracle_call_addr(&oracle, fs1set), ROM_ORACLE_RETURNED);
        }

        ck_assert_msg(c_err == rom_err,
                      "TAGCMD err mismatch model=%d seed=0x%016" PRIx64 " iter=%u c_err=%d rom_err=%d", _i, seed,
                      iteration, c_err, rom_err);

        // Verify exact status buffer and `CMDBUF[0..58]` (including preserved byte 58 on `CLRCB`!).
        uint8_t c_stat[64], rom_stat[64];
        const size_t c_slen = dos_status_slice(&unit, c_stat);
        const size_t rom_slen = (size_t)(rom_oracle_read(&oracle, lstchr_err) - DOS_ERRBUF_OFFSET + 1u);
        for (size_t s = 0u; s < rom_slen; ++s) {
            rom_stat[s] = rom_oracle_read(&oracle, (uint16_t)(errbuf_addr + s));
        }
        ck_assert_uint_eq(c_slen, rom_slen);
        ck_assert_mem_eq(c_stat, rom_stat, c_slen);

        for (uint8_t b = 0u; b < DOS_CMD_CAPACITY; ++b) {
            ck_assert_msg(unit.bufs[DOS_CMD_BUF][b] == rom_oracle_read(&oracle, cmdbuf + b),
                          "CMDBUF[%u] mismatch model=%d iter=%u", b, _i, iteration);
        }

        if (!c_err) {
            ck_assert_uint_eq(unit.cmdsiz, rom_oracle_read(&oracle, cmdsiz_addr));
            ck_assert_uint_eq(unit.f1cnt, rom_oracle_read(&oracle, f1cnt_addr));
            ck_assert_uint_eq(unit.f2cnt, rom_oracle_read(&oracle, f2cnt_addr));
            ck_assert_uint_eq(unit.f2ptr, rom_oracle_read(&oracle, f2ptr_addr));
            ck_assert_uint_eq(unit.patflg, rom_oracle_read(&oracle, patflg_addr));
            ck_assert_uint_eq(unit.image, rom_oracle_read(&oracle, image_addr));
            ck_assert_uint_eq(unit.typflg, rom_oracle_read(&oracle, typflg_addr));
            for (uint8_t k = 0u; k < DOS_MXFILS + 1u; ++k) {
                ck_assert_uint_eq(unit.filtbl[k], rom_oracle_read(&oracle, filtbl_addr + k));
            }
            for (uint8_t k = 0u; k < DOS_MXFILS; ++k) {
                ck_assert_uint_eq(unit.filtrk[k], rom_oracle_read(&oracle, filtrk_addr + k));
                const uint8_t actual_ft = _i == 0 ? unit.fildat[k] : unit.pattyp[k];
                ck_assert_uint_eq(actual_ft, rom_oracle_read(&oracle, fildat_addr + k));
                if (_i != 0) {
                    ck_assert_uint_eq(unit.fildrv[k], rom_oracle_read(&oracle, fildrv_addr + k));
                }
            }
        }
    }
}
END_TEST

/** Differentially fuzz `CMDSET` + `SIMPRS` (`PARSE ':'` + `SETANY`) against the 6502 ROM. */
START_TEST(simprs_differential) {
    prepare(_i, "CMDSET+SIMPRS");
    const uint16_t cmdset = rom_oracle_symbol(&oracle, "CMDSET");
    const uint16_t simprs = rom_oracle_symbol(&oracle, "SIMPRS");
    const uint16_t cmdbuf = rom_oracle_symbol(&oracle, "CMDBUF");
    const uint16_t buftab_cb = rom_oracle_symbol(&oracle, "BUFTAB") + 28u;
    const uint16_t cmdsiz_addr = rom_oracle_symbol(&oracle, "CMDSIZ");
    const uint16_t filtbl_addr = rom_oracle_symbol(&oracle, "FILTBL");
    const uint16_t image_addr = rom_oracle_symbol(&oracle, "IMAGE");
    const uint16_t drvnum_addr = rom_oracle_symbol(&oracle, "DRVNUM");
    const uint16_t lstdrv_addr = rom_oracle_symbol(&oracle, "LSTDRV");

    dos_unit_t unit;
    dos_init(&unit, oracle.model, 0u);
    dos_ctx_t ctx = {.unit = &unit, .media = NULL, .unit_index = 0u, .trap_armed = true};

    for (unsigned int iteration = 0; iteration < iterations; ++iteration) {
        const uint8_t len = (uint8_t)(random_next() % 60u);
        const uint8_t lstdrv = (uint8_t)(random_next() & 1u);
        unit.lstdrv = lstdrv;
        unit.orgsa = 0x6fu;
        rom_oracle_write(&oracle, lstdrv_addr, lstdrv);
        rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "ORGSA"), 0x6fu);

        for (uint8_t i = 0u; i < DOS_CMD_CAPACITY; ++i) {
            const uint8_t ch = random_token_byte();
            unit.bufs[DOS_CMD_BUF][i] = ch;
            rom_oracle_write(&oracle, cmdbuf + i, ch);
        }
        unit.buftab[DOS_CMD_BUF] = len;
        rom_oracle_write(&oracle, buftab_cb, len);

        bool c_err = false;
        if (setjmp(ctx.cmderr_env) == 0) {
            dos_cmdset(&ctx);
            dos_simprs(&unit);
        } else {
            c_err = true;
        }

        const bool rom_err = rom_oracle_call_addr(&oracle, cmdset) != ROM_ORACLE_RETURNED;
        if (!rom_err) {
            ck_assert_int_eq(rom_oracle_call_addr(&oracle, simprs), ROM_ORACLE_RETURNED);
        }
        ck_assert_int_eq(c_err, rom_err);
        if (!c_err) {
            ck_assert_uint_eq(unit.cmdsiz, rom_oracle_read(&oracle, cmdsiz_addr));
            ck_assert_uint_eq(unit.filtbl[0], rom_oracle_read(&oracle, filtbl_addr));
            ck_assert_uint_eq(unit.image, rom_oracle_read(&oracle, image_addr));
            ck_assert_uint_eq(unit.drvnum, rom_oracle_read(&oracle, drvnum_addr));
        }
    }
}
END_TEST

/** Differentially fuzz `TRNAME` (`FNDLMT` + `TRCMBF`) and `COMPAR` against the 6502 ROM. */
START_TEST(trname_compar_differential) {
    prepare(_i, "TRNAME+COMPAR");
    const uint16_t trname = rom_oracle_symbol(&oracle, "TRNAME");
    const uint16_t compar = rom_oracle_symbol(&oracle, "COMPAR");
    const uint16_t cmdbuf = rom_oracle_symbol(&oracle, "CMDBUF");
    const uint16_t cmdsiz_addr = rom_oracle_symbol(&oracle, "CMDSIZ");
    const uint16_t strsiz_addr = rom_oracle_symbol(&oracle, "STRSIZ");
    const uint16_t limit_addr = rom_oracle_symbol(&oracle, "LIMIT");
    const uint16_t buftab_0 = rom_oracle_symbol(&oracle, "BUFTAB");
    const uint16_t dirbuf_addr = rom_oracle_symbol(&oracle, "DIRBUF");
    const uint16_t f2cnt_addr = rom_oracle_symbol(&oracle, "F2CNT");
    const uint16_t drvcnt_addr = rom_oracle_symbol(&oracle, "DRVCNT");
    const uint16_t drvnum_addr = rom_oracle_symbol(&oracle, "DRVNUM");
    const uint16_t index_addr = rom_oracle_symbol(&oracle, "INDEX");
    const uint16_t sector_addr = rom_oracle_symbol(&oracle, "SECTOR");
    const uint16_t rec_addr = rom_oracle_symbol(&oracle, "REC");
    const uint16_t entfnd_addr = rom_oracle_symbol(&oracle, "ENTFND");
    const uint16_t found_addr = rom_oracle_symbol(&oracle, "FOUND");
    const uint16_t patflg_addr = rom_oracle_symbol(&oracle, "PATFLG");
    const uint16_t filtbl_addr = rom_oracle_symbol(&oracle, "FILTBL");
    const uint16_t filtrk_addr = rom_oracle_symbol(&oracle, "FILTRK");
    const uint16_t filsec_addr = rom_oracle_symbol(&oracle, "FILSEC");
    const uint16_t fildat_addr = _i == 0 ? rom_oracle_symbol(&oracle, "FILDAT") : rom_oracle_symbol(&oracle, "PATTYP");
    const uint16_t fildrv_addr = _i == 0 ? 0u : rom_oracle_symbol(&oracle, "FILDRV");

    dos_unit_t unit;
    dos_init(&unit, oracle.model, 0u);

    for (unsigned int iteration = 0; iteration < iterations; ++iteration) {
        const uint8_t cmdsiz = (uint8_t)(random_next() % (DOS_CMDLEN + 1u));
        const uint8_t start = (uint8_t)(random_next() % (cmdsiz + 2u));
        const uint8_t pad_len = (random_next() & 1u) != 0u ? 16u : 27u;
        const uint8_t dst_off = (uint8_t)(random_next() % 200u);

        for (uint8_t b = 0u; b < 62u; ++b) {
            const uint8_t ch = random_token_byte();
            unit.bufs[DOS_CMD_BUF][b] = ch;
            rom_oracle_write(&oracle, cmdbuf + b, ch);
        }
        unit.cmdsiz = cmdsiz;
        rom_oracle_write(&oracle, cmdsiz_addr, cmdsiz);

        // Seed buffer 0 (`$1100`) and run `TRNAME` on both engines.
        for (unsigned int b = 0u; b < DISKIMAGE_SECTOR_SIZE; ++b) {
            const uint8_t v = (uint8_t)random_next();
            unit.bufs[0][b] = v;
            rom_oracle_write(&oracle, (uint16_t)(0x1100u + b), v);
        }
        unit.buftab[0] = dst_off;
        rom_oracle_write(&oracle, buftab_0, dst_off);
        rom_oracle_write(&oracle, buftab_0 + 1u, 0x11u);

        dos_trname(&unit, pad_len, start, 0u);
        m6502_set_a(&oracle.cpu, pad_len);
        m6502_set_x(&oracle.cpu, start);
        m6502_set_y(&oracle.cpu, 0u);
        ck_assert_int_eq(rom_oracle_call_addr(&oracle, trname), ROM_ORACLE_RETURNED);

        ck_assert_uint_eq(dos_strsiz(&unit), rom_oracle_read(&oracle, strsiz_addr));
        ck_assert_uint_eq(unit.limit, rom_oracle_read(&oracle, limit_addr));
        ck_assert_mem_eq(unit.bufs[0], &oracle.sram[0][256], DISKIMAGE_SECTOR_SIZE);

        // Set up 1..5 stream entries and a 30-byte directory entry in buffer 1 (`$1200`) for `COMPAR`.
        const uint8_t f2cnt = (uint8_t)(1u + (random_next() % DOS_MXFILS));
        const uint8_t drvcnt = (uint8_t)(random_next() % 3u);
        const uint8_t drvnum = (uint8_t)(random_next() & 1u);
        const uint8_t dir_off = (uint8_t)(2u + 32u * (random_next() % 8u));
        const uint8_t sec = (uint8_t)(random_next() % 19u);
        const uint8_t rec = (random_next() & 3u) == 0u ? 0u : (uint8_t)random_next();

        unit.f2cnt = f2cnt;
        unit.drvcnt = drvcnt;
        unit.drvnum = drvnum;
        unit.index = dir_off;
        unit.sector = sec;
        unit.rec = rec;
        unit.dirbuf_buf = 1u;
        unit.dirbuf_off = dir_off;

        rom_oracle_write(&oracle, f2cnt_addr, f2cnt);
        rom_oracle_write(&oracle, drvcnt_addr, drvcnt);
        rom_oracle_write(&oracle, drvnum_addr, drvnum);
        rom_oracle_write(&oracle, index_addr, dir_off);
        rom_oracle_write(&oracle, sector_addr, sec);
        rom_oracle_write(&oracle, rec_addr, rec);
        rom_oracle_write(&oracle, dirbuf_addr, dir_off);
        rom_oracle_write(&oracle, dirbuf_addr + 1u, 0x12u);

        for (uint8_t k = 0u; k < f2cnt; ++k) {
            const uint8_t ftbl = (uint8_t)(random_next() % (cmdsiz + 1u));
            const uint8_t pat_bit = (random_next() & 3u) == 0u ? 0x80u : 0x00u;
            const uint8_t found_trk = (random_next() & 3u) == 0u ? (uint8_t)(1u + (random_next() % 35u)) : 0u;
            const uint8_t fdrv = (uint8_t)(((random_next() & 1u) != 0u ? 0x80u : 0x00u) | (random_next() & 1u));
            unit.filtbl[k] = ftbl;
            unit.filsec[k] = 0u;
            unit.entsec[k] = 0u;
            unit.entind[k] = 0u;
            rom_oracle_write(&oracle, filtbl_addr + k, ftbl);
            rom_oracle_write(&oracle, filsec_addr + k, 0u);
            if (_i == 0) {
                unit.filtrk[k] = (uint8_t)(pat_bit | found_trk);
                unit.fildat[k] = fdrv;
                rom_oracle_write(&oracle, filtrk_addr + k, unit.filtrk[k]);
                rom_oracle_write(&oracle, fildat_addr + k, unit.fildat[k]);
            } else {
                unit.filtrk[k] = found_trk;
                unit.pattyp[k] = pat_bit;
                unit.fildrv[k] = fdrv;
                rom_oracle_write(&oracle, filtrk_addr + k, unit.filtrk[k]);
                rom_oracle_write(&oracle, fildat_addr + k, unit.pattyp[k]);
                rom_oracle_write(&oracle, fildrv_addr + k, unit.fildrv[k]);
            }
        }

        // Populate a directory entry biased to match `CMDBUF[filtbl[0]]` half the time.
        uint8_t* const de = &unit.bufs[1][dir_off];
        de[0] = (uint8_t)random_next();
        de[1] = (uint8_t)(random_next() % 40u);
        de[2] = (uint8_t)(random_next() % 29u);
        for (uint8_t j = 3u; j < 30u; ++j) {
            de[j] = random_token_byte();
        }
        if ((random_next() & 1u) != 0u) {
            const uint8_t src = unit.filtbl[0];
            const uint8_t copy_n = (uint8_t)(random_next() % 17u);
            for (uint8_t j = 0u; j < 16u; ++j) {
                de[3u + j] = j < copy_n && (uint8_t)(src + j) < cmdsiz ? unit.bufs[DOS_CMD_BUF][src + j] : 0xa0u;
            }
        }
        for (uint8_t j = 0u; j < 30u; ++j) {
            rom_oracle_write(&oracle, (uint16_t)(0x1200u + dir_off + j), de[j]);
        }

        dos_compar(&unit);
        ck_assert_int_eq(rom_oracle_call_addr(&oracle, compar), ROM_ORACLE_RETURNED);

        ck_assert_msg(unit.ent_fnd == rom_oracle_read(&oracle, entfnd_addr) &&
                          unit.found == rom_oracle_read(&oracle, found_addr) &&
                          unit.patflg == rom_oracle_read(&oracle, patflg_addr) &&
                          unit.rec == rom_oracle_read(&oracle, rec_addr),
                      "COMPAR scalar mismatch model=%d seed=0x%016" PRIx64 " iter=%u", _i, seed, iteration);
        for (uint8_t k = 0u; k < f2cnt; ++k) {
            ck_assert_uint_eq(unit.filtrk[k], rom_oracle_read(&oracle, filtrk_addr + k));
            ck_assert_uint_eq(unit.filsec[k], rom_oracle_read(&oracle, filsec_addr + k));
            const uint8_t actual_ft = _i == 0 ? unit.fildat[k] : unit.pattyp[k];
            ck_assert_uint_eq(actual_ft, rom_oracle_read(&oracle, fildat_addr + k));
            if (_i != 0) {
                ck_assert_uint_eq(unit.fildrv[k], rom_oracle_read(&oracle, fildrv_addr + k));
            }
        }
    }
}
END_TEST

/** Differentially fuzz `ERRMSG` (`BCDDEC` + `MOVERR` + `HEXDEC`) and `GETERC` streaming against the 6502 ROM. */
START_TEST(errmsg_geterc_differential) {
    prepare(_i, "ERRMSG+GETERC");
    const uint16_t errmsg = rom_oracle_symbol(&oracle, "ERRMSG");
    const uint16_t geterc = rom_oracle_symbol(&oracle, "GETERC");
    const uint16_t track_addr = rom_oracle_symbol(&oracle, "TRACK");
    const uint16_t sector_addr = rom_oracle_symbol(&oracle, "SECTOR");
    const uint16_t drvnum_addr = rom_oracle_symbol(&oracle, "DRVNUM");
    const uint16_t lindx_addr = rom_oracle_symbol(&oracle, "LINDX");
    const uint16_t chndat_err = rom_oracle_symbol(&oracle, "CHNDAT") + DOS_ERRCHN;
    const uint16_t chnrdy_err = rom_oracle_symbol(&oracle, "CHNRDY") + DOS_ERRCHN;
    const uint16_t errbuf_addr = rom_oracle_symbol(&oracle, "ERRBUF");
    const uint16_t lstchr_err = rom_oracle_symbol(&oracle, "LSTCHR") + DOS_ERRCHN;

    static const uint8_t known_codes[] = {
        0x00u, 0x01u, 0x20u, 0x21u, 0x22u, 0x23u, 0x24u, 0x25u, 0x26u, 0x27u, 0x28u, 0x29u,
        0x30u, 0x31u, 0x32u, 0x33u, 0x34u, 0x39u, 0x50u, 0x51u, 0x52u, 0x60u, 0x61u, 0x62u,
        0x63u, 0x64u, 0x65u, 0x66u, 0x67u, 0x70u, 0x71u, 0x72u, 0x73u, 0x74u, 0x75u,
    };

    dos_unit_t unit;
    dos_init(&unit, oracle.model, 0u);

    for (unsigned int iteration = 0; iteration < iterations; ++iteration) {
        const uint64_t r = random_next();
        const uint8_t random_bcd = (uint8_t)((((r >> 8u) % 8u) << 4u) | ((r >> 12u) % 10u));
        const uint8_t code = (r & 3u) == 0u ? random_bcd : known_codes[(r >> 8u) % count_of(known_codes)];
        const uint8_t trk = (uint8_t)(r >> 16u);
        const uint8_t sec = (uint8_t)(r >> 24u);
        const uint8_t drv = (uint8_t)(r >> 32u);

        unit.track = trk;
        unit.sector = sec;
        unit.drvnum = drv;
        dos_errmsg(&unit, code);

        rom_oracle_write(&oracle, track_addr, trk);
        rom_oracle_write(&oracle, sector_addr, sec);
        rom_oracle_write(&oracle, drvnum_addr, drv);
        m6502_set_a(&oracle.cpu, code);
        ck_assert_int_eq(rom_oracle_call_addr(&oracle, errmsg), ROM_ORACLE_RETURNED);

        // Compare the formatted `ERRBUF` slice, `LSTCHR`, `CHNDAT`, and `CHNRDY` on all 10,000 trials.
        uint8_t c_stat[64], rom_stat[64];
        const size_t c_slen = dos_status_slice(&unit, c_stat);
        const size_t rom_slen = (size_t)(rom_oracle_read(&oracle, lstchr_err) - DOS_ERRBUF_OFFSET + 1u);
        for (size_t s = 0u; s < rom_slen; ++s) {
            rom_stat[s] = rom_oracle_read(&oracle, (uint16_t)(errbuf_addr + s));
        }
        ck_assert_uint_eq(c_slen, rom_slen);
        ck_assert_mem_eq(c_stat, rom_stat, c_slen);
        ck_assert_uint_eq(unit.chndat[DOS_ERRCHN], rom_oracle_read(&oracle, chndat_err));
        ck_assert_uint_eq(unit.chnrdy[DOS_ERRCHN], rom_oracle_read(&oracle, chnrdy_err));

        // Exercise full byte-by-byte `GETERC` streaming + `00, OK` auto-reset on 500 trials per model.
        if (iteration < 500u) {
            bool saw_eoi = false;
            unsigned int post_eoi = 0u;
            for (unsigned int step = 0u; step < 48u; ++step) {
                const uint8_t c_byte = unit.chndat[DOS_ERRCHN];
                const uint8_t c_rdy = unit.chnrdy[DOS_ERRCHN];
                const uint8_t r_byte = rom_oracle_read(&oracle, chndat_err);
                const uint8_t r_rdy = rom_oracle_read(&oracle, chnrdy_err);
                ck_assert_msg(c_byte == r_byte && c_rdy == r_rdy,
                              "GETERC mismatch model=%d code=$%02x trk=%u sec=%u step=%u c=(%02x,%02x) r=(%02x,%02x)",
                              _i, code, trk, sec, step, c_byte, c_rdy, r_byte, r_rdy);
                if ((c_rdy & DOS_EOISND) == 0u) {
                    saw_eoi = true;
                } else if (saw_eoi && ++post_eoi == 2u) {
                    break;
                }
                dos_geterc(&unit);
                rom_oracle_write(&oracle, lindx_addr, DOS_ERRCHN);
                ck_assert_int_eq(rom_oracle_call_addr(&oracle, geterc), ROM_ORACLE_RETURNED);
            }
            ck_assert(saw_eoi);
        }
    }
}
END_TEST

/** Differentially fuzz `OPTSCH` (`SCHTBL` drive mask + DOS 2.7 `NODRV` fallback/74) against the 6502 ROM. */
START_TEST(optsch_differential) {
    prepare(_i, "OPTSCH");
    const uint16_t optsch = rom_oracle_symbol(&oracle, "OPTSCH");
    const uint16_t autofg_addr = rom_oracle_symbol(&oracle, "AUTOFG");
    const uint16_t f2cnt_addr = rom_oracle_symbol(&oracle, "F2CNT");
    const uint16_t fildrv_addr = _i == 0 ? rom_oracle_symbol(&oracle, "FILDAT") : rom_oracle_symbol(&oracle, "FILDRV");
    const uint16_t nodrv_addr = _i == 0 ? 0u : rom_oracle_symbol(&oracle, "NODRV");
    const uint16_t drvcnt_addr = rom_oracle_symbol(&oracle, "DRVCNT");
    const uint16_t drvnum_addr = rom_oracle_symbol(&oracle, "DRVNUM");
    const uint16_t drvflg_addr = rom_oracle_symbol(&oracle, "DRVFLG");

    dos_unit_t unit;
    dos_init(&unit, oracle.model, 0u);
    dos_ctx_t ctx = {.unit = &unit, .media = NULL, .unit_index = 0u, .trap_armed = true};
    unit.autofg = 1u;
    unit.orgsa = 0x6fu;
    rom_oracle_write(&oracle, autofg_addr, 1u);
    rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "ORGSA"), 0x6fu);

    for (unsigned int iteration = 0; iteration < iterations; ++iteration) {
        const uint8_t f2cnt = (uint8_t)(1u + (random_next() % DOS_MXFILS));
        unit.f2cnt = f2cnt;
        rom_oracle_write(&oracle, f2cnt_addr, f2cnt);

        for (uint8_t k = 0u; k < DOS_MXFILS; ++k) {
            const uint8_t fd = (uint8_t)random_next();
            if (_i == 0) {
                unit.fildat[k] = fd;
            } else {
                unit.fildrv[k] = fd;
            }
            rom_oracle_write(&oracle, fildrv_addr + k, fd);
        }
        if (_i != 0) {
            for (uint8_t d = 0u; d < 2u; ++d) {
                const uint8_t nd = (random_next() & 3u) == 0u ? 0xffu : 0x00u;
                unit.nodrv[d] = nd;
                rom_oracle_write(&oracle, nodrv_addr + d, nd);
            }
        }

        bool c_err = false;
        if (setjmp(ctx.cmderr_env) == 0) {
            dos_optsch(&ctx);
        } else {
            c_err = true;
        }
        const bool rom_err = rom_oracle_call_addr(&oracle, optsch) != ROM_ORACLE_RETURNED;
        ck_assert_int_eq(c_err, rom_err);
        if (!c_err) {
            ck_assert_uint_eq(unit.drvcnt, rom_oracle_read(&oracle, drvcnt_addr));
            ck_assert_uint_eq(unit.drvnum, rom_oracle_read(&oracle, drvnum_addr));
            ck_assert_uint_eq(unit.drvflg, rom_oracle_read(&oracle, drvflg_addr));
        }
    }
}
END_TEST

/** Default Layer 2 stateful sessions per model when `ECONOPET_FUZZ_SESSIONS` is unset. */
#define FUZZ_DEFAULT_SESSIONS 30u

/** Operations executed per stateful Layer 2 session. */
#define FUZZ_OPS_PER_SESSION 25u

/** In-memory disk fixture backing a `dos_media_bank_t` slot in Layer 2 differential sessions. */
typedef struct {
    uint8_t* bytes;
    uint32_t size;
    bool write_protected;
} fuzz_disk_t;

static bool fuzz_disk_read(void* const ctx, const uint32_t off, void* const buf, const size_t len) {
    const fuzz_disk_t* const d = ctx;
    if (off > d->size || len > d->size - off) {
        return false;
    }
    memcpy(buf, d->bytes + off, len);
    return true;
}

static bool fuzz_disk_write(void* const ctx, const uint32_t off, const void* const buf, const size_t len) {
    fuzz_disk_t* const d = ctx;
    if (d->write_protected || off > d->size || len > d->size - off) {
        return false;
    }
    memcpy(d->bytes + off, buf, len);
    return true;
}

static bool fuzz_disk_flush(void* const ctx) {
    (void)ctx;
    return true;
}

static void assert_status_parity(const dos_unit_t* unit, unsigned int sess, unsigned int step, const char* desc);

/** Compare corrupt 8250 RDLG table overruns across each mirrored SRAM bank boundary. */
START_TEST(rdlg_mirrors_differential) {
    static const struct {
        uint8_t side, mirror_slot, group;
        uint16_t mirror_address;
        bool expect_controller_error;
    } cases[] = {
        {6u, 3u, 255u, 0x2000u, false},  {6u, 3u, 254u, 0x2000u, false},        {10u, 7u, 255u, 0x3000u, false},
        {10u, 7u, 254u, 0x3000u, false}, {2u, DOS_UNUSED, 255u, 0x1000u, true}, {2u, DOS_UNUSED, 254u, 0x1000u, false},
    };
    for (unsigned int i = 0u; i < count_of(cases); ++i) {
        prepare(2u, "RDLG mirrors");
        fuzz_disk_t disk = {.size = DISKIMAGE_D82_SIZE};
        disk.bytes = calloc(1u, disk.size);
        ck_assert_ptr_nonnull(disk.bytes);
        rom_oracle_mount(&oracle, 0u, disk.bytes, disk.size, false);
        dos_media_bank_t bank = {0};
        dos_media_io_t io = {.flush = fuzz_disk_flush};
        ck_assert(diskimage_open(&io.image, fuzz_disk_read, &disk, disk.size));
        io.image.write = fuzz_disk_write;
        ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 0u, &io), DOS_MEDIA_OK);

        // RDLG reaches $FF only after an all-zero SSS table. Distinguish the true mirror from the next BUFIND slot.
        dos_unit_t unit;
        dos_init(&unit, DOS_MODEL_8250, 0u);
        unit.lindx = 0u;
        unit.ss[0] = cases[i].side;
        unit.sssgrp[0] = DOS_REL_GROUP_SUPER;
        unit.filtyp[0] = DOS_RELTYP << 1u;
        rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "LINDX"), 0u);
        rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "SS"), cases[i].side);
        rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "SSSGRP"), DOS_REL_GROUP_SUPER);
        rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "FILTYP"), DOS_RELTYP << 1u);
        for (unsigned int byte = 0u; byte < DISKIMAGE_SECTOR_SIZE; ++byte) {
            rom_oracle_write(&oracle, ((uint16_t)dos_bufind[cases[i].side] << 8u) + byte, 0u);
        }
        unit.bufs[cases[i].side + 1u][1] = 38u;
        rom_oracle_write(&oracle, ((uint16_t)dos_bufind[cases[i].side + 1u] << 8u) + 1u, 38u);
        const uint8_t y = cases[i].group == 255u ? 1u : 0u;
        if (cases[i].mirror_slot != DOS_UNUSED) {
            unit.bufs[cases[i].mirror_slot][y] = cases[i].group == 255u ? 39u : 1u;
            rom_oracle_write(&oracle, cases[i].mirror_address + y, cases[i].group == 255u ? 39u : 1u);
            if (cases[i].group == 255u) {
                unit.bufs[cases[i].mirror_slot][2] = 1u;
                rom_oracle_write(&oracle, cases[i].mirror_address + 2u, 1u);
            }
        } else if (!cases[i].expect_controller_error) {
            // Clear `$1001` (`DELAY`) so `GRPNUM = 255` skips to `254` and reads `$1000` (`TICK = 3`) as the sector.
            unit.controller_prefix[1] = 0u;
            rom_oracle_write(&oracle, 0x1001u, 0u);
        }
        if (cases[i].group == 254u) {
            unit.bufs[cases[i].side][255] = 39u;
            rom_oracle_write(&oracle, ((uint16_t)dos_bufind[cases[i].side] << 8u) + 255u, 39u);
        }
        rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "DSKID"), 0u);
        rom_oracle_write(&oracle, rom_oracle_symbol(&oracle, "DSKID") + 1u, 0u);

        // Compare both selected coordinates and status after `RDLG`, including cold-boot `$1000..$1002`
        // (`$03,$0E,$2D`).
        dos_ctx_t ctx = {.unit = &unit, .media = &bank, .unit_index = 0u, .trap_armed = true};
        const int trapped = setjmp(ctx.cmderr_env);
        if (trapped == 0) {
            dos_rdlg(&ctx);
        }
        const rom_oracle_result_t ores = rom_oracle_call_addr(&oracle, rom_oracle_symbol(&oracle, "RDLG"));
        const uint16_t header = rom_oracle_symbol(&oracle, "HDRS") + cases[i].side * 8u;
        ck_assert_int_eq(trapped != 0, cases[i].expect_controller_error);
        ck_assert_int_eq(ores, cases[i].expect_controller_error ? ROM_ORACLE_IDLE : ROM_ORACLE_RETURNED);
        ck_assert_uint_eq(unit.grpnum, cases[i].group);
        ck_assert_uint_eq(unit.grpnum, rom_oracle_read(&oracle, rom_oracle_symbol(&oracle, "GRPNUM")));
        ck_assert_uint_eq(unit.hdr_ts[cases[i].side][0], rom_oracle_read(&oracle, header + 2u));
        ck_assert_uint_eq(unit.hdr_ts[cases[i].side][1], rom_oracle_read(&oracle, header + 3u));
        if (cases[i].expect_controller_error) {
            ck_assert_uint_eq(unit.hdr_ts[cases[i].side][0], 14u);
            ck_assert_uint_eq(unit.hdr_ts[cases[i].side][1], 45u);
            assert_status_parity(&unit, 0u, i, "RDLG controller prefix error");
        } else if (cases[i].mirror_slot == DOS_UNUSED) {
            ck_assert_uint_eq(unit.hdr_ts[cases[i].side][0], 39u);
            ck_assert_uint_eq(unit.hdr_ts[cases[i].side][1], 3u);
        }
        free(disk.bytes);
    }
}
END_TEST

/** Drain all pending cooperative `dos_work_slice` slices on `unit`. */
static void fuzz_drain_v2(dos_unit_t* const unit, dos_media_bank_t* const bank) {
    unsigned int guard = 0u;
    while (dos_work_pending(unit) && !unit->stalled) {
        dos_work_slice(unit, bank, 0u);
        ck_assert_uint_lt(++guard, 20000u);
    }
}

/** Assert parity of `ERRBUF`, `LSTCHR[ERRCHN]`, `CHNDAT[ERRCHN]`, and `CHNRDY[ERRCHN]`. */
static void assert_status_parity(const dos_unit_t* const unit, const unsigned int sess, const unsigned int step,
                                 const char* const desc) {
    const uint16_t errbuf_addr = rom_oracle_symbol(&oracle, "ERRBUF");
    const uint16_t lstchr_err = rom_oracle_symbol(&oracle, "LSTCHR") + DOS_ERRCHN;
    const uint16_t chndat_err = rom_oracle_symbol(&oracle, "CHNDAT") + DOS_ERRCHN;
    const uint16_t chnrdy_err = rom_oracle_symbol(&oracle, "CHNRDY") + DOS_ERRCHN;

    uint8_t c_stat[64], r_stat[64];
    const size_t c_len = dos_status_slice(unit, c_stat);
    const size_t r_len = (size_t)(rom_oracle_read(&oracle, lstchr_err) - DOS_ERRBUF_OFFSET + 1u);
    for (size_t i = 0u; i < r_len && i < sizeof(r_stat); ++i) {
        r_stat[i] = rom_oracle_read(&oracle, (uint16_t)(errbuf_addr + i));
    }
    ck_assert_msg(c_len == r_len && memcmp(c_stat, r_stat, c_len) == 0 &&
                      unit->chndat[DOS_ERRCHN] == rom_oracle_read(&oracle, chndat_err) &&
                      unit->chnrdy[DOS_ERRCHN] == rom_oracle_read(&oracle, chnrdy_err),
                  "status mismatch sess=%u step=%u op='%s' c='%.*s' r='%.*s'", sess, step, desc, (int)c_len,
                  (const char*)c_stat, (int)r_len, (const char*)r_stat);
}

/** Assert disk-image parity across both drives (allowing unused `$D2A0..$D2FF` tail residue only after 4040 `FORMAT`).
 */
static void assert_disks_parity(const dos_model_t model, const fuzz_disk_t c_disks[2], uint8_t* const r_disks[2],
                                const bool allow_4040_fmt_tail, const unsigned int sess, const unsigned int step,
                                const char* const desc) {
    const diskimage_type_t type = model == DOS_MODEL_4040   ? diskimage_type_d64
                                  : model == DOS_MODEL_8050 ? diskimage_type_d80
                                                            : diskimage_type_d82;
    const unsigned int max_trk = model == DOS_MODEL_4040 ? 35u : model == DOS_MODEL_8050 ? 77u : 154u;
    const unsigned int sys_trk_a = model == DOS_MODEL_4040 ? 18u : 38u;
    const unsigned int sys_trk_b = model == DOS_MODEL_4040 ? 18u : 39u;

    for (unsigned int drv = 0u; drv < 2u; ++drv) {
        for (unsigned int trk = 1u; trk <= max_trk; ++trk) {
            unsigned int secs = 0u;
            ck_assert(diskimage_track_sectors(type, trk, &secs));
            for (unsigned int sec = 0u; sec < secs; ++sec) {
                uint32_t off = 0u;
                ck_assert(diskimage_sector_offset(type, trk, sec, &off));
                const uint8_t* const cs = c_disks[drv].bytes + off;
                const uint8_t* const rs = r_disks[drv] + off;
                size_t cmp_len = DISKIMAGE_SECTOR_SIZE;
                if (model == DOS_MODEL_4040 && allow_4040_fmt_tail && trk != sys_trk_a && trk != sys_trk_b &&
                    cs[0] == 0u && rs[0] == 0u && cs[1] == rs[1] && cs[1] >= 2u) {
                    // Only `$13A0..$13FF` (`bufs[2][0xA0..0xFF]`, populated from `romtbl` `$D2A0..$D2FF`
                    // during 4040 `FMT102`) can differ in unused bytes past `LSTCHR` after a 4040 `FORMAT`;
                    // bytes `0..0x9F` and all payload bytes `0..LSTCHR` must match identically.
                    const size_t payload_len = (size_t)cs[1] + 1u;
                    cmp_len = payload_len > 0xa0u ? payload_len : 0xa0u;
                }
                ck_assert_msg(memcmp(cs, rs, cmp_len) == 0, "disk[%u] mismatch (%u,%u) sess=%u step=%u op='%s'", drv,
                              trk, sec, sess, step, desc);
            }
        }
    }
}

/**
 * Drive `TALK` on `use_sa` through production `dos_input_address` + `dos_output_stage` + `dos_output_get`,
 * varying burst capacities (`1`, `7`, `64`) and partial consumption (`consumed <= staged`) against `oracle`.
 */
static void fuzz_talk_compare(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t use_sa,
                              const unsigned int max_pull, const bool stop_on_eoi, uint64_t rng,
                              const unsigned int sess, const unsigned int step, const char* const desc) {
    static const unsigned int burst_caps[] = {1u, 7u, DOS_STAGE_CAPACITY};
    dos_input_address(unit, bank, unit->model, (uint8_t)(0x60u | use_sa), false);
    rom_oracle_talk(&oracle, use_sa);

    unsigned int pulled = 0u;
    while (pulled < max_pull) {
        uint8_t window[DOS_STAGE_CAPACITY];
        bool stage_eoi = false;
        dos_source_t source = {0};
        const unsigned int cap = burst_caps[rng % count_of(burst_caps)];
        rng = (rng >> 3u) ^ UINT64_C(0x9e3779b97f4a7c15);

        const unsigned int staged =
            unit->tlkact != 0u ? dos_output_stage(unit, bank, use_sa, window, cap, &stage_eoi, &source) : 0u;
        if (staged == 0u) {
            uint8_t rb = 0u;
            bool re = false;
            const bool ok_r = rom_oracle_talk_get(&oracle, &rb, &re);
            ck_assert_msg(!ok_r, "TALK empty mismatch sess=%u step=%u op='%s' sa=%u pulled=%u", sess, step, desc,
                          use_sa, pulled);
            break;
        }

        unsigned int want = max_pull - pulled;
        if (want > staged) {
            want = staged;
        }
        if (want > 1u && (rng & 3u) == 0u) {
            want = 1u + (unsigned int)((rng >> 2u) % (want - 1u));
        }

        unsigned int consumed = 0u;
        bool hit_stop_eoi = false;
        while (consumed < want) {
            uint8_t rb = 0u;
            bool re = false;
            const bool ok_r = rom_oracle_talk_get(&oracle, &rb, &re);
            ck_assert_msg(ok_r, "TALK oracle stopped early sess=%u step=%u op='%s' sa=%u i=%u", sess, step, desc,
                          use_sa, pulled + consumed);
            const bool ce = stage_eoi && (consumed + 1u == staged);
            ck_assert_msg(window[consumed] == rb && ce == re,
                          "TALK byte/EOI mismatch sess=%u step=%u op='%s' sa=%u i=%u c=(%02x,%d) r=(%02x,%d)", sess,
                          step, desc, use_sa, pulled + consumed, window[consumed], ce, rb, re);
            ++consumed;
            if (ce && stop_on_eoi) {
                hit_stop_eoi = true;
                break;
            }
        }
        dos_output_get(unit, bank, unit->model, source, consumed);
        pulled += consumed;
        if (hit_stop_eoi) {
            break;
        }
    }
}

/** Layer 2 stateful multi-command session differential fuzzer for model `model_idx` (`0..2`). */
static void run_session_nonrel_differential(const unsigned int model_idx) {
    prepare(model_idx, "SESSION_NONREL");
    const unsigned int num_sessions =
        (unsigned int)environment_number("ECONOPET_FUZZ_SESSIONS", FUZZ_DEFAULT_SESSIONS, 100000u);

    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + model_idx);
    const diskimage_type_t type = model_idx == 0   ? diskimage_type_d64
                                  : model_idx == 1 ? diskimage_type_d80
                                                   : diskimage_type_d82;
    const uint32_t disk_size = diskimage_size(type);

    fuzz_disk_t c_disks[2] = {{.bytes = malloc(disk_size), .size = disk_size},
                              {.bytes = malloc(disk_size), .size = disk_size}};
    uint8_t* r_disks[2] = {malloc(disk_size), malloc(disk_size)};
    uint8_t* base_images[2] = {malloc(disk_size), malloc(disk_size)};
    uint8_t* near_full_images[2] = {malloc(disk_size), malloc(disk_size)};
    ck_assert_ptr_nonnull(c_disks[0].bytes);
    ck_assert_ptr_nonnull(c_disks[1].bytes);
    ck_assert_ptr_nonnull(r_disks[0]);
    ck_assert_ptr_nonnull(r_disks[1]);
    ck_assert_ptr_nonnull(base_images[0]);
    ck_assert_ptr_nonnull(base_images[1]);
    ck_assert_ptr_nonnull(near_full_images[0]);
    ck_assert_ptr_nonnull(near_full_images[1]);

    // Format clean baseline images once on `oracle` (`N0:BASEZERO,ID` and `N1:BASEONE,XY`) so each
    // session starts instantaneously from an authentic ROM-formatted pair.
    memset(base_images[0], 0, disk_size);
    memset(base_images[1], 0, disk_size);
    rom_oracle_load(&oracle, model, 0u);
    rom_oracle_mount(&oracle, 0u, base_images[0], disk_size, false);
    rom_oracle_mount(&oracle, 1u, base_images[1], disk_size, false);
    ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);
    ck_assert_int_eq(rom_oracle_command(&oracle, 15u, false, (const uint8_t*)"N0:BASEZERO,ID", 14u), ROM_ORACLE_IDLE);
    ck_assert_int_eq(rom_oracle_command(&oracle, 15u, false, (const uint8_t*)"N1:BASEONE,XY", 13u), ROM_ORACLE_IDLE);

    // Derive near-full BAM variants (`~24` free sectors spanning outer, near-directory, and
    // upper-side tracks across all BAM pages) so `72, DISK FULL`, multi-BAM-page transitions,
    // and unclosed-file `COPY` fills are exercised rapidly on D64, D80, and D82.
    memcpy(near_full_images[0], base_images[0], disk_size);
    memcpy(near_full_images[1], base_images[1], disk_size);
    {
        fuzz_disk_t nf_disks[2] = {{.bytes = near_full_images[0], .size = disk_size},
                                   {.bytes = near_full_images[1], .size = disk_size}};
        dos_media_bank_t nf_bank = {0};
        dos_media_io_t nf_pair[2] = {0};
        for (unsigned int d = 0u; d < 2u; ++d) {
            ck_assert(diskimage_open(&nf_pair[d].image, fuzz_disk_read, &nf_disks[d], disk_size));
            nf_pair[d].image.write = fuzz_disk_write;
            nf_pair[d].flush = fuzz_disk_flush;
        }
        ck_assert_int_eq(dos_media_set_unit(&nf_bank, 0u, nf_pair), DOS_MEDIA_OK);
        dos_unit_t nf_unit;
        dos_init(&nf_unit, model, 0u);
        dos_ctx_t nf_ctx = {.unit = &nf_unit, .media = &nf_bank, .unit_index = 0u, .trap_armed = true};
        if (setjmp(nf_ctx.cmderr_env) != 0) {
            ck_abort_msg("unexpected CMDERR unwind");
        }
        for (uint8_t d = 0u; d < 2u; ++d) {
            nf_unit.drvnum = d;
            dos_initdr(&nf_ctx);
            for (uint8_t trk = 1u; trk < nf_unit.maxtrk; ++trk) {
                if (trk == nf_unit.dirtrk) {
                    continue;
                }
                const bool keep_some = (trk == 1u || trk == (uint8_t)(nf_unit.dirtrk - 1u) ||
                                        trk == (uint8_t)(nf_unit.dirtrk + 1u) || trk + 1u == nf_unit.maxtrk);
                const uint8_t max_s = dos_maxsec(&nf_unit, trk);
                const uint8_t start_s = keep_some ? 6u : 0u;
                for (uint8_t sec = start_s; sec < max_s; ++sec) {
                    nf_unit.track = trk;
                    nf_unit.sector = sec;
                    dos_usedts(&nf_ctx);
                }
            }
            dos_mo10(&nf_ctx, d);
        }
    }

    static const char* const names[] = {"ALPHA", "BETA", "GAMMA", "DELTA", "FILE1", "FILE2"};
    static const char types[] = {'S', 'P', 'U'};

    for (unsigned int sess = 0u; sess < num_sessions; ++sess) {
        const bool near_full = (sess % 3u) != 0u;
        uint8_t* const* const template_imgs = near_full ? near_full_images : base_images;
        memcpy(c_disks[0].bytes, template_imgs[0], disk_size);
        memcpy(c_disks[1].bytes, template_imgs[1], disk_size);
        memcpy(r_disks[0], template_imgs[0], disk_size);
        memcpy(r_disks[1], template_imgs[1], disk_size);
        c_disks[0].write_protected = false;
        c_disks[1].write_protected = false;

        dos_media_bank_t bank = {0};
        dos_media_io_t pair[2] = {0};
        for (unsigned int d = 0u; d < 2u; ++d) {
            ck_assert(diskimage_open(&pair[d].image, fuzz_disk_read, &c_disks[d], disk_size));
            pair[d].image.write = fuzz_disk_write;
            pair[d].flush = fuzz_disk_flush;
        }
        ck_assert_int_eq(dos_media_set_unit(&bank, 0u, pair), DOS_MEDIA_OK);

        dos_unit_t unit;
        dos_init(&unit, model, 0u);
        rom_oracle_load(&oracle, model, 0u);
        rom_oracle_mount(&oracle, 0u, r_disks[0], disk_size, false);
        rom_oracle_mount(&oracle, 1u, r_disks[1], disk_size, false);
        ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);

        bool used_raw_block_write = false;
        bool used_4040_format = false;
        bool full_capacity_bam = !near_full;

        for (unsigned int step = 0u; step < FUZZ_OPS_PER_SESSION; ++step) {
            char desc[96] = {0};
            const uint64_t r = random_next();
            const unsigned int op = (unsigned int)(r % 18u);
            const unsigned int drv = (unsigned int)((r >> 8u) & 1u);
            const char* const fn1 = names[(r >> 10u) % count_of(names)];
            const char* const fn2 = names[(r >> 16u) % count_of(names)];
            const char ftype = types[(r >> 22u) % count_of(types)];
            const uint8_t sa = (uint8_t)(2u + ((r >> 26u) % 6u));

            if (op <= 3u) {
                // `OPEN` ordinary file (`W`, `@:W`, `R`, `A`, `M`) or `LOAD`/`SAVE` on `SA 0..1`.
                static const char modes[] = {'W', 'R', 'A', 'M'};
                const char mode = modes[(r >> 32u) % 4u];
                const bool repl = mode == 'W' && ((r >> 36u) & 1u) != 0u;
                const uint8_t use_sa = (r >> 38u) % 6u == 0u ? (mode == 'W' ? 1u : 0u) : sa;
                if (use_sa < 2u && ((r >> 42u) & 1u) != 0u) {
                    snprintf(desc, sizeof(desc), "%s%u:%s", repl ? "@" : "", drv, fn1);
                } else {
                    snprintf(desc, sizeof(desc), "%s%u:%s,%c,%c", repl ? "@" : "", drv, fn1, ftype, mode);
                }
                dos_input_address(&unit, &bank, model, (uint8_t)(0xf0u | use_sa), true);
                rom_oracle_listen(&oracle, (uint8_t)(0xf0u | use_sa));
                const size_t n = strlen(desc);
                for (size_t i = 0u; i < n; ++i) {
                    ck_assert_int_eq(dos_listen_put(&unit, &bank, (uint8_t)desc[i], i + 1u == n),
                                     rom_oracle_listen_put(&oracle, (uint8_t)desc[i], i + 1u == n));
                }
                dos_input_dispatch(&unit, &bank, 0u);
                fuzz_drain_v2(&unit, &bank);
                const rom_oracle_result_t ores = rom_oracle_unlisten(&oracle);
                ck_assert_int_eq(unit.stalled, ores == ROM_ORACLE_BUDGET_EXHAUSTED);
            } else if (op == 4u) {
                // `OPEN` directory (`$`, `$0`, `$1`, `$0:*=P`, or raw `SA != 0` `$0`) or `LOAD "*"`.
                const uint8_t use_sa = ((r >> 32u) & 3u) == 0u ? sa : 0u;
                const unsigned int kind = (unsigned int)((r >> 35u) % 5u);
                if (use_sa == 0u && kind == 0u) {
                    strcpy(desc, "*");
                } else if (kind == 1u) {
                    strcpy(desc, "$");
                } else if (kind == 2u) {
                    snprintf(desc, sizeof(desc), "$%u", drv);
                } else if (kind == 3u) {
                    snprintf(desc, sizeof(desc), "$%u:*=%c", drv, ftype);
                } else {
                    snprintf(desc, sizeof(desc), "$%u:%c*", drv, fn1[0]);
                }
                dos_input_address(&unit, &bank, model, (uint8_t)(0xf0u | use_sa), true);
                rom_oracle_listen(&oracle, (uint8_t)(0xf0u | use_sa));
                const size_t n = strlen(desc);
                for (size_t i = 0u; i < n; ++i) {
                    ck_assert_int_eq(dos_listen_put(&unit, &bank, (uint8_t)desc[i], i + 1u == n),
                                     rom_oracle_listen_put(&oracle, (uint8_t)desc[i], i + 1u == n));
                }
                dos_input_dispatch(&unit, &bank, 0u);
                fuzz_drain_v2(&unit, &bank);
                const rom_oracle_result_t ores = rom_oracle_unlisten(&oracle);
                ck_assert_int_eq(unit.stalled, ores == ROM_ORACLE_BUDGET_EXHAUSTED);
            } else if (op == 5u) {
                // `OPEN` direct buffer (`#` or `#0..#12`).
                if (((r >> 32u) & 1u) == 0u) {
                    strcpy(desc, "#");
                } else {
                    snprintf(desc, sizeof(desc), "#%u", (unsigned int)((r >> 34u) % 13u));
                }
                dos_input_address(&unit, &bank, model, (uint8_t)(0xf0u | sa), true);
                rom_oracle_listen(&oracle, (uint8_t)(0xf0u | sa));
                const size_t n = strlen(desc);
                for (size_t i = 0u; i < n; ++i) {
                    ck_assert_int_eq(dos_listen_put(&unit, &bank, (uint8_t)desc[i], i + 1u == n),
                                     rom_oracle_listen_put(&oracle, (uint8_t)desc[i], i + 1u == n));
                }
                dos_input_dispatch(&unit, &bank, 0u);
                fuzz_drain_v2(&unit, &bank);
                ck_assert_int_eq(rom_oracle_unlisten(&oracle), ROM_ORACLE_IDLE);
            } else if (op <= 7u) {
                // `LISTEN` + `PUT` data stream (`1`, `17`, `254`, `255`, `300` bytes) on `SA 0..7`.
                static const unsigned int lengths[] = {1u, 17u, 254u, 255u, 300u};
                const uint8_t use_sa = (uint8_t)((r >> 32u) % 8u);
                const unsigned int nbytes = lengths[(r >> 36u) % count_of(lengths)];
                snprintf(desc, sizeof(desc), "PUT sa=%u n=%u", use_sa, nbytes);
                dos_input_address(&unit, &bank, model, (uint8_t)(0x60u | use_sa), true);
                rom_oracle_listen(&oracle, (uint8_t)(0x60u | use_sa));
                for (unsigned int i = 0u; i < nbytes; ++i) {
                    const uint8_t b = (uint8_t)((r >> 16u) + i * 37u);
                    const bool eoi = i + 1u == nbytes;
                    const bool ok_c = dos_listen_put(&unit, &bank, b, eoi);
                    const bool ok_r = rom_oracle_listen_put(&oracle, b, eoi);
                    ck_assert_int_eq(ok_c, ok_r);
                    if (!ok_c) {
                        break;
                    }
                }
                dos_input_dispatch(&unit, &bank, 0u);
                rom_oracle_unlisten(&oracle);
            } else if (op <= 9u) {
                // `TALK` + `GET` data or status (`SA 0..7` or `15`), exercising `tx_cache` bursts & partial `GET`.
                const uint8_t use_sa = ((r >> 32u) & 3u) == 0u ? 15u : (uint8_t)((r >> 34u) % 8u);
                const unsigned int max_pull = ((r >> 40u) & 1u) != 0u ? (unsigned int)(1u + ((r >> 42u) % 40u)) : 2048u;
                const bool stop_on_eoi = ((r >> 48u) & 1u) == 0u;
                snprintf(desc, sizeof(desc), "GET sa=%u max=%u", use_sa, max_pull);
                fuzz_talk_compare(&unit, &bank, use_sa, max_pull, stop_on_eoi, r >> 20u, sess, step, desc);
            } else if (op == 10u) {
                // `CLOSE` on `SA 0..7` or `SA 15` (`CLSALL`).
                const uint8_t use_sa = ((r >> 32u) & 3u) == 0u ? 15u : (uint8_t)((r >> 34u) % 8u);
                snprintf(desc, sizeof(desc), "CLOSE %u", use_sa);
                dos_input_address(&unit, &bank, model, (uint8_t)(0xe0u | use_sa), true);
                fuzz_drain_v2(&unit, &bank);
                const rom_oracle_result_t ores = rom_oracle_close(&oracle, use_sa);
                ck_assert_int_eq(unit.stalled, ores == ROM_ORACLE_BUDGET_EXHAUSTED);
            } else {
                // Channel-15 commands: `I`, `R`, `S`, `C`, `V`, quick `N`, `B-*`, `U*`, and occasional full `N`/`D`.
                switch (op) {
                case 11u:
                    if (((r >> 32u) & 3u) == 0u) {
                        strcpy(desc, "I");
                    } else {
                        snprintf(desc, sizeof(desc), "I%u", drv);
                    }
                    break;
                case 12u:
                    snprintf(desc, sizeof(desc), "R%u:%s=%u:%s", drv, fn1, (unsigned int)((r >> 32u) & 1u), fn2);
                    break;
                case 13u:
                    if (((r >> 32u) & 1u) == 0u) {
                        snprintf(desc, sizeof(desc), "S%u:%s", drv, fn1);
                    } else {
                        snprintf(desc, sizeof(desc), "S%u:%c*,%u:%s", drv, fn1[0], drv ^ 1u, fn2);
                    }
                    break;
                case 14u: {
                    if (full_capacity_bam && !(model_idx == 0 && sess == 1u)) {
                        dos_input_address(&unit, &bank, model, 0xefu, true);
                        fuzz_drain_v2(&unit, &bank);
                        ck_assert_int_ne(rom_oracle_close(&oracle, 15u), ROM_ORACLE_BUDGET_EXHAUSTED);
                    }
                    const unsigned int ckind = (unsigned int)((r >> 32u) % 4u);
                    if (ckind == 0u) {
                        snprintf(desc, sizeof(desc), "C%u:%s=%u:%s", drv, fn1, drv ^ 1u, fn2);
                    } else if (ckind == 1u) {
                        snprintf(desc, sizeof(desc), "C%u:%s=%u:%s,%u:%s", drv, fn1, drv, fn1, drv ^ 1u, fn2);
                    } else if (ckind == 2u) {
                        snprintf(desc, sizeof(desc), "C%u=%u", drv, drv ^ 1u);
                    } else {
                        snprintf(desc, sizeof(desc), "C%u:*=%u:*", drv, drv ^ 1u);
                    }
                    break;
                }
                case 15u:
                    full_capacity_bam = true;
                    if (((r >> 32u) & 1u) == 0u) {
                        snprintf(desc, sizeof(desc), "V%u", drv);
                    } else if (model_idx == 0 && sess < 4u && step == 12u) {
                        snprintf(desc, sizeof(desc), "D%u=%u", drv, drv ^ 1u);
                        used_4040_format = true;
                    } else if (sess < 4u && step == 6u) {
                        snprintf(desc, sizeof(desc), "N%u:FRESH,Z%u", drv, drv);
                        used_raw_block_write = false;
                        if (model == DOS_MODEL_4040) {
                            used_4040_format = true;
                        }
                    } else {
                        snprintf(desc, sizeof(desc), "N%u:QUICK", drv);
                        used_raw_block_write = false;
                    }
                    break;
                case 16u: {
                    const unsigned int bkind = (unsigned int)((r >> 32u) % 5u);
                    const unsigned int trk = 1u + (unsigned int)((r >> 36u) % 16u);
                    const unsigned int sec = (unsigned int)((r >> 42u) % 22u);
                    if (bkind == 0u) {
                        snprintf(desc, sizeof(desc), "B-R:%u,%u,%u,%u", sa, drv, trk, sec);
                    } else if (bkind == 1u) {
                        snprintf(desc, sizeof(desc), "B-W:%u,%u,%u,%u", sa, drv, trk, sec);
                        used_raw_block_write = true;
                    } else if (bkind == 2u) {
                        snprintf(desc, sizeof(desc), "B-P:%u,%u", sa, (unsigned int)((r >> 42u) & 0xffu));
                    } else if (bkind == 3u) {
                        snprintf(desc, sizeof(desc), "B-A:%u,%u,%u", drv, trk, sec);
                    } else {
                        snprintf(desc, sizeof(desc), "B-F:%u,%u,%u", drv, trk, sec);
                    }
                    break;
                }
                default: {
                    static const char* const ucmds[] = {"U0", "U9", "U:", "U;"};
                    const unsigned int ukind = (unsigned int)((r >> 32u) % 6u);
                    if (ukind < 4u) {
                        strcpy(desc, ucmds[ukind]);
                        if (ukind == 2u) {
                            used_4040_format = false;
                        }
                    } else if (ukind == 4u) {
                        snprintf(desc, sizeof(desc), "U1:%u,%u,%u,%u", sa, drv, 1u + (unsigned int)((r >> 36u) % 10u),
                                 (unsigned int)((r >> 42u) % 17u));
                    } else {
                        snprintf(desc, sizeof(desc), "U2:%u,%u,%u,%u", sa, drv, 1u + (unsigned int)((r >> 36u) % 10u),
                                 (unsigned int)((r >> 42u) % 17u));
                        used_raw_block_write = true;
                    }
                    break;
                }
                }

                // Occasionally split channel-15 command across two non-EOI + EOI `LISTEN` frames.
                const size_t n = strlen(desc);
                const bool split = n >= 4u && ((r >> 52u) & 3u) == 0u;
                const size_t cut = split ? n / 2u : n;
                dos_input_address(&unit, &bank, model, 0x6fu, true);
                rom_oracle_listen(&oracle, 0x6fu);
                for (size_t i = 0u; i < cut; ++i) {
                    const bool eoi = !split && (i + 1u == n);
                    ck_assert(dos_listen_put(&unit, &bank, (uint8_t)desc[i], eoi));
                    ck_assert(rom_oracle_listen_put(&oracle, (uint8_t)desc[i], eoi));
                }
                dos_input_dispatch(&unit, &bank, 0u);
                fuzz_drain_v2(&unit, &bank);
                rom_oracle_result_t ores = rom_oracle_unlisten(&oracle);
                if (split) {
                    dos_input_address(&unit, &bank, model, 0x6fu, true);
                    rom_oracle_listen(&oracle, 0x6fu);
                    for (size_t i = cut; i < n; ++i) {
                        const bool eoi = i + 1u == n;
                        ck_assert(dos_listen_put(&unit, &bank, (uint8_t)desc[i], eoi));
                        ck_assert(rom_oracle_listen_put(&oracle, (uint8_t)desc[i], eoi));
                    }
                    dos_input_dispatch(&unit, &bank, 0u);
                    fuzz_drain_v2(&unit, &bank);
                    ores = rom_oracle_unlisten(&oracle);
                }
                ck_assert_msg(unit.stalled == (ores == ROM_ORACLE_BUDGET_EXHAUSTED),
                              "stall mismatch sess=%u step=%u op='%s' c=%d r=%d", sess, step, desc, unit.stalled, ores);
            }

            // Compare disk images BEFORE resetting a stalled unit so pre-stall writes are verified too!
            assert_disks_parity(model, c_disks, r_disks, used_4040_format && !used_raw_block_write, sess, step, desc);
            if (unit.stalled) {
                dos_init(&unit, model, 0u);
                ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);
                used_4040_format = false;
                continue;
            }

            assert_status_parity(&unit, sess, step, desc);
        }
    }

    free(near_full_images[0]);
    free(near_full_images[1]);
    free(base_images[0]);
    free(base_images[1]);
    free(r_disks[0]);
    free(r_disks[1]);
    free(c_disks[0].bytes);
    free(c_disks[1].bytes);
}

START_TEST(session_nonrel_4040) { run_session_nonrel_differential(0u); }
END_TEST

START_TEST(session_nonrel_8050) { run_session_nonrel_differential(1u); }
END_TEST

START_TEST(session_nonrel_8250) { run_session_nonrel_differential(2u); }
END_TEST

/** Send a raw binary command buffer (which may contain embedded NULs, such as `P` or `OPEN ,L,<rs>`) to both engines.
 */
static void fuzz_send_raw(dos_unit_t* const unit, dos_media_bank_t* const bank, const uint8_t secondary_cmd,
                          const uint8_t* const payload, const size_t len, const unsigned int sess,
                          const unsigned int step, const char* const desc) {
    dos_input_address(unit, bank, unit->model, secondary_cmd, true);
    rom_oracle_listen(&oracle, secondary_cmd);
    for (size_t i = 0u; i < len; ++i) {
        const bool eoi = i + 1u == len;
        const bool ok_c = dos_listen_put(unit, bank, payload[i], eoi);
        const bool ok_r = rom_oracle_listen_put(&oracle, payload[i], eoi);
        ck_assert_msg(ok_c == ok_r, "raw listen_put mismatch sess=%u step=%u op='%s' i=%zu", sess, step, desc, i);
    }
    dos_input_dispatch(unit, bank, 0u);
    fuzz_drain_v2(unit, bank);
    const rom_oracle_result_t ores = rom_oracle_unlisten(&oracle);
    ck_assert_msg(unit->stalled == (ores == ROM_ORACLE_BUDGET_EXHAUSTED),
                  "stall mismatch sess=%u step=%u op='%s' c=%d r=%d", sess, step, desc, unit->stalled, ores);
}

/** Layer 2 stateful REL + mixed multi-command session differential fuzzer for model `model_idx` (`0..2`). */
static void run_session_rel_differential(const unsigned int model_idx) {
    prepare(model_idx, "SESSION_REL");
    const unsigned int num_sessions =
        (unsigned int)environment_number("ECONOPET_FUZZ_SESSIONS", FUZZ_DEFAULT_SESSIONS, 100000u);

    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + model_idx);
    const diskimage_type_t type = model_idx == 0   ? diskimage_type_d64
                                  : model_idx == 1 ? diskimage_type_d80
                                                   : diskimage_type_d82;
    const uint32_t disk_size = diskimage_size(type);

    fuzz_disk_t c_disks[2] = {{.bytes = malloc(disk_size), .size = disk_size},
                              {.bytes = malloc(disk_size), .size = disk_size}};
    uint8_t* r_disks[2] = {malloc(disk_size), malloc(disk_size)};
    uint8_t* base_images[2] = {malloc(disk_size), malloc(disk_size)};
    uint8_t* near_full_images[2] = {malloc(disk_size), malloc(disk_size)};
    ck_assert_ptr_nonnull(c_disks[0].bytes);
    ck_assert_ptr_nonnull(c_disks[1].bytes);
    ck_assert_ptr_nonnull(r_disks[0]);
    ck_assert_ptr_nonnull(r_disks[1]);
    ck_assert_ptr_nonnull(base_images[0]);
    ck_assert_ptr_nonnull(base_images[1]);
    ck_assert_ptr_nonnull(near_full_images[0]);
    ck_assert_ptr_nonnull(near_full_images[1]);

    memset(base_images[0], 0, disk_size);
    memset(base_images[1], 0, disk_size);
    rom_oracle_load(&oracle, model, 0u);
    rom_oracle_mount(&oracle, 0u, base_images[0], disk_size, false);
    rom_oracle_mount(&oracle, 1u, base_images[1], disk_size, false);
    ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);
    ck_assert_int_eq(rom_oracle_command(&oracle, 15u, false, (const uint8_t*)"N0:RELZERO,R0", 13u), ROM_ORACLE_IDLE);
    ck_assert_int_eq(rom_oracle_command(&oracle, 15u, false, (const uint8_t*)"N1:RELONE,R1", 12u), ROM_ORACLE_IDLE);

    // Near-full variant (`~20` free sectors) for fast `52, FILE TOO LARGE` / `72, DISK FULL` coverage.
    memcpy(near_full_images[0], base_images[0], disk_size);
    memcpy(near_full_images[1], base_images[1], disk_size);
    {
        fuzz_disk_t nf_disks[2] = {{.bytes = near_full_images[0], .size = disk_size},
                                   {.bytes = near_full_images[1], .size = disk_size}};
        dos_media_bank_t nf_bank = {0};
        dos_media_io_t nf_pair[2] = {0};
        for (unsigned int d = 0u; d < 2u; ++d) {
            ck_assert(diskimage_open(&nf_pair[d].image, fuzz_disk_read, &nf_disks[d], disk_size));
            nf_pair[d].image.write = fuzz_disk_write;
            nf_pair[d].flush = fuzz_disk_flush;
        }
        ck_assert_int_eq(dos_media_set_unit(&nf_bank, 0u, nf_pair), DOS_MEDIA_OK);
        dos_unit_t nf_unit;
        dos_init(&nf_unit, model, 0u);
        dos_ctx_t nf_ctx = {.unit = &nf_unit, .media = &nf_bank, .unit_index = 0u, .trap_armed = true};
        if (setjmp(nf_ctx.cmderr_env) != 0) {
            ck_abort_msg("unexpected CMDERR unwind");
        }
        for (uint8_t d = 0u; d < 2u; ++d) {
            nf_unit.drvnum = d;
            dos_initdr(&nf_ctx);
            for (uint8_t trk = 1u; trk < nf_unit.maxtrk; ++trk) {
                if (trk == nf_unit.dirtrk) {
                    continue;
                }
                const bool keep_some = (trk == (uint8_t)(nf_unit.dirtrk - 1u) || trk == (uint8_t)(nf_unit.dirtrk + 1u));
                const uint8_t max_s = dos_maxsec(&nf_unit, trk);
                const uint8_t start_s = keep_some ? 10u : 0u;
                for (uint8_t sec = start_s; sec < max_s; ++sec) {
                    nf_unit.track = trk;
                    nf_unit.sector = sec;
                    dos_usedts(&nf_ctx);
                }
            }
            dos_mo10(&nf_ctx, d);
        }
    }

    // Session 0 deterministic deep-REL test: multi-side-sector `NEWSS` on all models,
    // plus 8250 multi-group super-side-sector (`NEWSS4` + `WRTSSS`, > 720 data blocks) on 8250!
    {
        memcpy(c_disks[0].bytes, base_images[0], disk_size);
        memcpy(c_disks[1].bytes, base_images[1], disk_size);
        memcpy(r_disks[0], base_images[0], disk_size);
        memcpy(r_disks[1], base_images[1], disk_size);
        dos_media_bank_t bank = {0};
        dos_media_io_t pair[2] = {0};
        for (unsigned int d = 0u; d < 2u; ++d) {
            ck_assert(diskimage_open(&pair[d].image, fuzz_disk_read, &c_disks[d], disk_size));
            pair[d].image.write = fuzz_disk_write;
            pair[d].flush = fuzz_disk_flush;
        }
        ck_assert_int_eq(dos_media_set_unit(&bank, 0u, pair), DOS_MEDIA_OK);

        dos_unit_t unit;
        dos_init(&unit, model, 0u);
        rom_oracle_load(&oracle, model, 0u);
        rom_oracle_mount(&oracle, 0u, r_disks[0], disk_size, false);
        rom_oracle_mount(&oracle, 1u, r_disks[1], disk_size, false);
        ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);

        // Open `"0:BIGREL,L,\xFE"` (`RS = 254`) on `SA 2`.
        const uint8_t open_rel[] = {'0', ':', 'B', 'I', 'G', 'R', 'E', 'L', ',', 'L', ',', 254u};
        fuzz_send_raw(&unit, &bank, 0xf2u, open_rel, sizeof(open_rel), 0u, 0u, "OPEN BIGREL");
        assert_status_parity(&unit, 0u, 0u, "OPEN BIGREL");

        // Position to record `135` (`> 120` blocks -> `NEWSS` side sector 1 on all models;
        // on 8250, position to record `725` -> `NEWSS4` + `WRTSSS` group 1!).
        const uint16_t far_rec = model == DOS_MODEL_8250 ? 725u : 135u;
        const uint8_t pos_far[] = {'P', 2u, (uint8_t)far_rec, (uint8_t)(far_rec >> 8u), 1u};
        fuzz_send_raw(&unit, &bank, 0x6fu, pos_far, sizeof(pos_far), 0u, 1u, "POS FAR");
        assert_status_parity(&unit, 0u, 1u, "POS FAR");

        // Write `"HELLO-FAR"` with EOI, triggering multi-slice `ADDREL` + `NEWSS` (+ `WRTSSS` on 8250).
        const char* const payload = "HELLO-FAR";
        dos_input_address(&unit, &bank, model, 0x62u, true);
        rom_oracle_listen(&oracle, 0x62u);
        for (size_t i = 0u; payload[i] != '\0'; ++i) {
            const bool eoi = payload[i + 1u] == '\0';
            ck_assert_int_eq(dos_listen_put(&unit, &bank, (uint8_t)payload[i], eoi),
                             rom_oracle_listen_put(&oracle, (uint8_t)payload[i], eoi));
            fuzz_drain_v2(&unit, &bank);
        }
        dos_input_dispatch(&unit, &bank, 0u);
        fuzz_drain_v2(&unit, &bank);
        ck_assert_int_eq(rom_oracle_unlisten(&oracle), ROM_ORACLE_IDLE);
        assert_status_parity(&unit, 0u, 2u, "PUT FAR");

        // Position back to record 1 (group 0!) and write `"REC1"`, then position back to `far_rec` and read!
        const uint8_t pos_one[] = {'P', 2u, 1u, 0u, 1u};
        fuzz_send_raw(&unit, &bank, 0x6fu, pos_one, sizeof(pos_one), 0u, 3u, "POS 1");
        assert_status_parity(&unit, 0u, 3u, "POS 1");
        dos_input_address(&unit, &bank, model, 0x62u, true);
        rom_oracle_listen(&oracle, 0x62u);
        for (size_t i = 0u; i < 4u; ++i) {
            ck_assert_int_eq(dos_listen_put(&unit, &bank, (uint8_t)"REC1"[i], i == 3u),
                             rom_oracle_listen_put(&oracle, (uint8_t)"REC1"[i], i == 3u));
        }
        dos_input_dispatch(&unit, &bank, 0u);
        ck_assert_int_eq(rom_oracle_unlisten(&oracle), ROM_ORACLE_IDLE);
        assert_status_parity(&unit, 0u, 4u, "PUT 1");

        fuzz_send_raw(&unit, &bank, 0x6fu, pos_far, sizeof(pos_far), 0u, 5u, "REPOS FAR");
        assert_status_parity(&unit, 0u, 5u, "REPOS FAR");
        fuzz_talk_compare(&unit, &bank, 2u, 32u, true, 0x12345678u, 0u, 5u, "READ FAR");

        // Close `SA 2` (`CLSREL` / `CLSBIG`) and verify byte-exact disk parity across all sectors!
        dos_input_address(&unit, &bank, model, 0xe2u, true);
        fuzz_drain_v2(&unit, &bank);
        ck_assert_int_eq(rom_oracle_close(&oracle, 2u), ROM_ORACLE_RETURNED);
        assert_status_parity(&unit, 0u, 6u, "CLOSE BIGREL");
        assert_disks_parity(model, c_disks, r_disks, false, 0u, 6u, "CLOSE BIGREL");
    }

    static const char* const names[] = {"REL1", "REL2", "REL3", "SEQ1", "DATA"};
    static const uint8_t record_sizes[] = {1u, 2u, 5u, 17u, 64u, 127u, 253u, 254u, 255u};

    for (unsigned int sess = 0u; sess < num_sessions; ++sess) {
        const bool near_full = (sess % 2u) == 1u;
        uint8_t* const* const template_imgs = near_full ? near_full_images : base_images;
        memcpy(c_disks[0].bytes, template_imgs[0], disk_size);
        memcpy(c_disks[1].bytes, template_imgs[1], disk_size);
        memcpy(r_disks[0], template_imgs[0], disk_size);
        memcpy(r_disks[1], template_imgs[1], disk_size);
        c_disks[0].write_protected = false;
        c_disks[1].write_protected = false;

        dos_media_bank_t bank = {0};
        dos_media_io_t pair[2] = {0};
        for (unsigned int d = 0u; d < 2u; ++d) {
            ck_assert(diskimage_open(&pair[d].image, fuzz_disk_read, &c_disks[d], disk_size));
            pair[d].image.write = fuzz_disk_write;
            pair[d].flush = fuzz_disk_flush;
        }
        ck_assert_int_eq(dos_media_set_unit(&bank, 0u, pair), DOS_MEDIA_OK);

        dos_unit_t unit;
        dos_init(&unit, model, 0u);
        rom_oracle_load(&oracle, model, 0u);
        rom_oracle_mount(&oracle, 0u, r_disks[0], disk_size, false);
        rom_oracle_mount(&oracle, 1u, r_disks[1], disk_size, false);
        ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);

        bool used_raw_block_write = false;

        for (unsigned int step = 0u; step < FUZZ_OPS_PER_SESSION; ++step) {
            char desc[96] = {0};
            const uint64_t r = random_next();
            const unsigned int op = (unsigned int)(r % 16u);
            const unsigned int drv = (unsigned int)((r >> 8u) & 1u);
            const char* const fn1 = names[(r >> 10u) % count_of(names)];
            const char* const fn2 = names[(r >> 16u) % count_of(names)];
            const uint8_t sa = (uint8_t)(2u + ((r >> 22u) % 5u));

            if (op <= 3u) {
                // `OPEN` REL (`L,<rs>` or `L` without rs or `RS=0` stall) or occasional `SEQ` / `#`.
                const unsigned int kind = (unsigned int)((r >> 28u) % 8u);
                uint8_t raw[32];
                size_t len = 0u;
                if (kind == 0u && sess == 0u && step == 2u) {
                    // Explicit `RS = 0` `NULBUF` stall parity check!
                    len = (size_t)snprintf((char*)raw, sizeof(raw), "%u:ZERO,L,", drv);
                    raw[len++] = 0u;
                    strcpy(desc, "OPEN REL RS=0");
                } else if (kind <= 5u) {
                    const bool omit_rs = ((r >> 33u) & 3u) == 0u;
                    const uint8_t rs = record_sizes[(r >> 36u) % count_of(record_sizes)];
                    if (omit_rs) {
                        len = (size_t)snprintf((char*)raw, sizeof(raw), "%u:%s,L", drv, fn1);
                        snprintf(desc, sizeof(desc), "OPEN %u:%s,L", drv, fn1);
                    } else {
                        len = (size_t)snprintf((char*)raw, sizeof(raw), "%u:%s,L,", drv, fn1);
                        raw[len++] = rs;
                        snprintf(desc, sizeof(desc), "OPEN %u:%s,L,%u", drv, fn1, rs);
                    }
                } else if (kind == 6u) {
                    const char mode = ((r >> 34u) & 1u) == 0u ? 'W' : 'R';
                    len = (size_t)snprintf((char*)raw, sizeof(raw), "%u:%s,S,%c", drv, fn2, mode);
                    snprintf(desc, sizeof(desc), "OPEN %s", (const char*)raw);
                } else {
                    len = 1u;
                    raw[0] = '#';
                    strcpy(desc, "OPEN #");
                }
                fuzz_send_raw(&unit, &bank, (uint8_t)(0xf0u | sa), raw, len, sess, step, desc);
            } else if (op <= 6u) {
                // Binary `P` (`RECORD`) positioning command (`0..50` records, varied offsets & lengths).
                static const uint16_t rec_nums[] = {0u, 1u, 2u, 3u, 5u, 9u, 18u, 35u};
                const uint8_t target_sa = ((r >> 28u) & 7u) == 0u ? 15u : sa;
                const uint16_t rec_num = rec_nums[(r >> 32u) % count_of(rec_nums)];
                const uint8_t pos_off = (uint8_t)((r >> 36u) % 20u);
                const bool with_cr = ((r >> 42u) & 1u) != 0u;
                uint8_t cmd[6] = {'P', target_sa, (uint8_t)rec_num, (uint8_t)(rec_num >> 8u), pos_off, DOS_CR};
                const size_t cmd_len = ((r >> 44u) & 7u) == 0u ? 2u : (with_cr ? 6u : 5u);
                snprintf(desc, sizeof(desc), "P sa=%u rec=%u off=%u len=%zu", target_sa, rec_num, pos_off, cmd_len);
                fuzz_send_raw(&unit, &bank, 0x6fu, cmd, cmd_len, sess, step, desc);
            } else if (op <= 9u) {
                // `LISTEN` + `PUT` on REL / sequential / direct channel (short, exact, overflow, multi-record).
                static const unsigned int lengths[] = {1u, 2u, 5u, 17u, 65u, 130u, 260u};
                const unsigned int nbytes = lengths[(r >> 28u) % count_of(lengths)];
                const bool send_final_eoi = ((r >> 33u) & 3u) != 0u;
                const bool multi_rec = ((r >> 36u) & 3u) == 0u;
                snprintf(desc, sizeof(desc), "PUT sa=%u n=%u eoi=%d multi=%d", sa, nbytes, send_final_eoi, multi_rec);
                dos_input_address(&unit, &bank, model, (uint8_t)(0x60u | sa), true);
                rom_oracle_listen(&oracle, (uint8_t)(0x60u | sa));
                for (unsigned int i = 0u; i < nbytes; ++i) {
                    uint8_t b = (uint8_t)(0x41u + ((r >> 16u) + i * 13u) % 26u);
                    if (((r >> 40u) & 3u) == 0u && (i & 3u) == 3u) {
                        b = 0u; // Include interior NUL bytes to exercise `SETLST`/`FNDLST`!
                    }
                    const bool eoi = (multi_rec && i == nbytes / 2u) || (send_final_eoi && i + 1u == nbytes);
                    const bool ok_c = dos_listen_put(&unit, &bank, b, eoi);
                    const bool ok_r = rom_oracle_listen_put(&oracle, b, eoi);
                    if (ok_c != ok_r) {
                        uint8_t cs[64], rs[64];
                        const size_t cl = dos_status_slice(&unit, cs);
                        const uint16_t eb = rom_oracle_symbol(&oracle, "ERRBUF");
                        const size_t rl = (size_t)(rom_oracle_read(&oracle, rom_oracle_symbol(&oracle, "LSTCHR") + 7u) -
                                                   DOS_ERRBUF_OFFSET + 1u);
                        for (size_t k = 0u; k < rl && k < sizeof(rs); ++k) {
                            rs[k] = rom_oracle_read(&oracle, (uint16_t)(eb + k));
                        }
                        ck_abort_msg("PUT accept mismatch sess=%u step=%u i=%u op='%s' ok_c=%d ok_r=%d t1=(%u,%u) "
                                     "c_st='%.*s' r_st='%.*s'",
                                     sess, step, i, desc, ok_c, ok_r, unit.t1, rom_oracle_read(&oracle, 5u), (int)cl,
                                     (const char*)cs, (int)rl, (const char*)rs);
                    }
                    fuzz_drain_v2(&unit, &bank);
                    if (!ok_c) {
                        break;
                    }
                }
                dos_input_dispatch(&unit, &bank, 0u);
                fuzz_drain_v2(&unit, &bank);
                const rom_oracle_result_t ores = rom_oracle_unlisten(&oracle);
                ck_assert_int_eq(unit.stalled, ores == ROM_ORACLE_BUDGET_EXHAUSTED);
            } else if (op <= 11u) {
                // `TALK` + `GET` through `dos_output_stage` / `dos_output_get` (exercising `tx_cache` &
                // `forbid_writes`).
                const uint8_t use_sa = ((r >> 28u) & 7u) == 0u ? 15u : sa;
                const unsigned int max_pull = (unsigned int)(1u + ((r >> 32u) % 80u));
                const bool stop_on_eoi = ((r >> 40u) & 1u) != 0u;
                snprintf(desc, sizeof(desc), "GET sa=%u max=%u stop_eoi=%d", use_sa, max_pull, stop_on_eoi);
                fuzz_talk_compare(&unit, &bank, use_sa, max_pull, stop_on_eoi, r >> 20u, sess, step, desc);
            } else if (op == 12u) {
                // `CLOSE` single `SA` or `CLSALL` (`SA 15`).
                const uint8_t use_sa = ((r >> 28u) & 3u) == 0u ? 15u : sa;
                snprintf(desc, sizeof(desc), "CLOSE %u", use_sa);
                dos_input_address(&unit, &bank, model, (uint8_t)(0xe0u | use_sa), true);
                fuzz_drain_v2(&unit, &bank);
                const rom_oracle_result_t ores = rom_oracle_close(&oracle, use_sa);
                ck_assert_int_eq(unit.stalled, ores == ROM_ORACLE_BUDGET_EXHAUSTED);
            } else if (op == 13u) {
                // `COPY` (single REL file `CYEXT` / `ADDREL`, `C0=1`, and `C0:*=1:*` Bug 2!).
                if (!near_full) {
                    dos_input_address(&unit, &bank, model, 0xefu, true);
                    fuzz_drain_v2(&unit, &bank);
                    (void)rom_oracle_close(&oracle, 15u);
                }
                const unsigned int ckind = (unsigned int)((r >> 28u) % 3u);
                if (ckind == 0u) {
                    snprintf(desc, sizeof(desc), "C%u:%s=%u:%s", drv, fn1, drv ^ 1u, fn2);
                } else if (ckind == 1u) {
                    snprintf(desc, sizeof(desc), "C%u=%u", drv, drv ^ 1u);
                } else {
                    snprintf(desc, sizeof(desc), "C%u:*=%u:*", drv, drv ^ 1u);
                }
                fuzz_send_raw(&unit, &bank, 0x6fu, (const uint8_t*)desc, strlen(desc), sess, step, desc);
            } else if (op == 14u) {
                // `B-P`, `B-R`, `U1` on open REL / direct channels (Bug 1!), or `$` directory listing!
                const unsigned int bkind = (unsigned int)((r >> 28u) % 4u);
                if (bkind == 0u) {
                    snprintf(desc, sizeof(desc), "B-P:%u,%u", sa, (unsigned int)(2u + ((r >> 32u) % 250u)));
                    fuzz_send_raw(&unit, &bank, 0x6fu, (const uint8_t*)desc, strlen(desc), sess, step, desc);
                } else if (bkind == 1u) {
                    snprintf(desc, sizeof(desc), "B-R:%u,%u,1,0", sa, drv);
                    fuzz_send_raw(&unit, &bank, 0x6fu, (const uint8_t*)desc, strlen(desc), sess, step, desc);
                } else if (bkind == 2u) {
                    snprintf(desc, sizeof(desc), "U1:%u,%u,1,0", sa, drv);
                    fuzz_send_raw(&unit, &bank, 0x6fu, (const uint8_t*)desc, strlen(desc), sess, step, desc);
                } else {
                    snprintf(desc, sizeof(desc), "$%u", drv);
                    fuzz_send_raw(&unit, &bank, 0xf0u, (const uint8_t*)desc, strlen(desc), sess, step, desc);
                    fuzz_talk_compare(&unit, &bank, 0u, 512u, true, r >> 12u, sess, step, desc);
                    dos_input_address(&unit, &bank, model, 0xe0u, true);
                    (void)rom_oracle_close(&oracle, 0u);
                }
            } else {
                // `VALIDATE` (`V`), `SCRATCH` (`S`), or `INITIALIZE` (`I`).
                const unsigned int mkind = (unsigned int)((r >> 28u) % 3u);
                if (mkind == 0u) {
                    snprintf(desc, sizeof(desc), "V%u", drv);
                } else if (mkind == 1u) {
                    snprintf(desc, sizeof(desc), "S%u:%s", drv, fn1);
                } else {
                    snprintf(desc, sizeof(desc), "I%u", drv);
                }
                fuzz_send_raw(&unit, &bank, 0x6fu, (const uint8_t*)desc, strlen(desc), sess, step, desc);
            }

            // Compare disk images BEFORE resetting a stalled unit (including `RS = 0` `OPNWCH` side-sector writes!).
            assert_disks_parity(model, c_disks, r_disks, false, sess, step, desc);
            if (unit.stalled) {
                dos_init(&unit, model, 0u);
                ck_assert_int_eq(rom_oracle_boot(&oracle), ROM_ORACLE_IDLE);
                continue;
            }

            assert_status_parity(&unit, sess, step, desc);
        }
    }

    free(near_full_images[0]);
    free(near_full_images[1]);
    free(base_images[0]);
    free(base_images[1]);
    free(r_disks[0]);
    free(r_disks[1]);
    free(c_disks[0].bytes);
    free(c_disks[1].bytes);
}

START_TEST(session_rel_4040) { run_session_rel_differential(0u); }
END_TEST

START_TEST(session_rel_8050) { run_session_rel_differential(1u); }
END_TEST

START_TEST(session_rel_8250) { run_session_rel_differential(2u); }
END_TEST

/** Helper to register one loop differential test in its own `TCase` for parallel `CK_RUN_CASE` execution. */
static void add_fuzz_tcase(Suite* const suite, const char* const name, const TTest* const fn) {
    TCase* const tc = tcase_create(name);
    tcase_set_timeout(tc, 180);
    tcase_add_loop_test(tc, fn, 0, 3);
    suite_add_tcase(suite, tc);
}

/** Helper to register a single-model differential test in its own `TCase` for parallel execution. */
static void add_single_fuzz_tcase(Suite* const suite, const char* const name, const TTest* const fn) {
    TCase* const tc = tcase_create(name);
    tcase_set_timeout(tc, 180);
    tcase_add_test(tc, fn);
    suite_add_tcase(suite, tc);
}

/** Construct the Check `dos_fuzz` suite covering Layer 1 subroutine and Layer 2 session differential tests. */
Suite* dos_fuzz_suite(void) {
    Suite* const suite = suite_create("dos_fuzz");
    add_fuzz_tcase(suite, "parse_tagcmd_differential", parse_tagcmd_differential);
    add_fuzz_tcase(suite, "simprs_differential", simprs_differential);
    add_fuzz_tcase(suite, "trname_compar_differential", trname_compar_differential);
    add_fuzz_tcase(suite, "errmsg_geterc_differential", errmsg_geterc_differential);
    add_fuzz_tcase(suite, "optsch_differential", optsch_differential);
    add_fuzz_tcase(suite, "fndrel_differential", fndrel_differential);
    add_fuzz_tcase(suite, "nulbuf_differential", nulbuf_differential);
    add_fuzz_tcase(suite, "side_count_differential", side_count_differential);
    add_single_fuzz_tcase(suite, "rdlg_mirrors_differential", rdlg_mirrors_differential);
    add_single_fuzz_tcase(suite, "session_nonrel_4040", session_nonrel_4040);
    add_single_fuzz_tcase(suite, "session_nonrel_8050", session_nonrel_8050);
    add_single_fuzz_tcase(suite, "session_nonrel_8250", session_nonrel_8250);
    add_single_fuzz_tcase(suite, "session_rel_4040", session_rel_4040);
    add_single_fuzz_tcase(suite, "session_rel_8050", session_rel_8050);
    add_single_fuzz_tcase(suite, "session_rel_8250", session_rel_8250);
    return suite;
}
