// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "dos_fuzz_test.h"

#include <inttypes.h>

#include "dos_harness.h"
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
        ck_assert_msg(unit.ssnum == rom_oracle_read(&oracle, ssnum) &&
                          unit.ssind == rom_oracle_read(&oracle, ssind) &&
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
        const uint8_t size = 1 + random_next() % UINT8_MAX;
        const uint8_t next = random_next();
        for (unsigned int byte = 0; byte < DISKIMAGE_SECTOR_SIZE; ++byte) {
            const uint8_t val = random_next();
            unit.bufs[0][byte] = val;
            rom_oracle_write(&oracle, 0x1100 + byte, val);
        }

        unit.lindx = 0u;
        unit.buf0[0] = 0u;
        unit.buf1[0] = 0x81u;
        unit.rs[0] = size;
        unit.nr[0] = next;
        dos_ctx_t ctx = {.unit = &unit, .trap_armed = true};
        ck_assert_int_eq(setjmp(ctx.cmderr_env), 0);
        dos_nulbuf(&ctx);

        rom_oracle_write(&oracle, lindx, 0);
        rom_oracle_write(&oracle, buf0, 0);
        rom_oracle_write(&oracle, buf1, 0x81);
        rom_oracle_write(&oracle, rs, size);
        rom_oracle_write(&oracle, nr, next);
        ck_assert_int_eq(rom_oracle_call_addr(&oracle, nulbuf), ROM_ORACLE_RETURNED);
        ck_assert_msg(unit.nr[0] == rom_oracle_read(&oracle, nr) &&
                          memcmp(unit.bufs[0], &oracle.sram[0][256], DISKIMAGE_SECTOR_SIZE) == 0,
                      "NULBUF model=%d seed=0x%016" PRIx64 " iteration=%u size=%u NR=%u", _i, seed, iteration, size,
                      next);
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

/**
 * Differentially verify synchronous 1:1 ROM-label entry points (`tsutil:RDIN` and
 * `lookup:SRCHST`, `SEARCH`, `SRRE`, `LOOKUP`, `FFST`, `FFRE`) against `rom_oracle_call`.
 *
 * `tsutil:RDIN` has zero callers in Commodore's own 4040/8250 ROMs, while synchronous
 * `dos_lookup` / `dos_ffst` / `dos_ffre` / `dos_srchst` / `dos_srre` / `dos_search`
 * mirror the ROM subroutine entry labels superseded on `dos.h` paths by `dos_*_sliced`.
 */
START_TEST(sync_rom_labels_differential) {
    const dos_model_t model = (dos_model_t)(DOS_MODEL_4040 + _i);
    dos_cluster_t cluster;
    dos_cluster_init(&cluster);

    const dos_step_t setup[] = {
        {.op = DOS_STEP_CONFIG_UNIT, .unit = 0u, .model = model},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 0u, .corpus = DOS_CORPUS_RICH_DIR, .flag = false},
        {.op = DOS_STEP_MOUNT_CORPUS, .unit = 0u, .drive = 1u, .corpus = DOS_CORPUS_RICH_DIR, .flag = false},
    };
    dos_cluster_run_steps(&cluster, setup, count_of(setup), "sync_labels_setup");
    dos_cluster_cmd(&cluster, 0u, "I0");

    dos_unit_t* const unit = &cluster.units[0];
    rom_oracle_t* const rom = &cluster.oracles[0];
    dos_ctx_t ctx = {.unit = unit, .media = &cluster.bank, .unit_index = 0u, .trap_armed = true};
    if (setjmp(ctx.cmderr_env) != 0) {
        ck_abort_msg("unexpected CMDERR unwind in sync_rom_labels_differential");
    }

    // 1. Exercise `SRCHST`, `SEARCH`, and `SRRE` across `DOS_CORPUS_RICH_DIR`.
    unit->drvnum = 0u;
    unit->delind = 0u;
    rom_oracle_write(rom, rom_oracle_symbol(rom, "DRVNUM"), 0u);
    rom_oracle_write(rom, rom_oracle_symbol(rom, "DELIND"), 0u);

    const bool c_srchst = dos_srchst(&ctx);
    ck_assert_int_eq(rom_oracle_call(rom, "SRCHST"), ROM_ORACLE_RETURNED);
    const bool r_srchst = (m6502_p(&rom->cpu) & M6502_ZF) == 0u;
    ck_assert_int_eq(c_srchst, r_srchst);
    ck_assert(c_srchst);

    // Step 10 entries via synchronous `SEARCH` (crossing directory sector 1 -> sector 2).
    for (unsigned int step = 0u; step < 10u; ++step) {
        const bool c_sr = dos_search(&ctx);
        ck_assert_int_eq(rom_oracle_call(rom, "SEARCH"), ROM_ORACLE_RETURNED);
        const bool r_sr = (m6502_p(&rom->cpu) & M6502_ZF) == 0u;
        ck_assert_int_eq(c_sr, r_sr);
    }

    // Save `(DIRSEC, INDEX)` and verify synchronous `SRRE` re-entry matches `rom_oracle_call`.
    const bool c_srre = dos_srre(&ctx);
    ck_assert_int_eq(rom_oracle_call(rom, "SRRE"), ROM_ORACLE_RETURNED);
    const bool r_srre = (m6502_p(&rom->cpu) & M6502_ZF) == 0u;
    ck_assert_int_eq(c_srre, r_srre);

    // 2. Exercise `tsutil:RDIN` on the active `IRSA` buffer (`dos_cdirty` + `READ` on `GETACT`).
    unit->sa = DOS_IRSA;
    (void)dos_fndrch(unit);
    const uint8_t act = dos_getact(unit);
    unit->buf0[unit->lindx] |= 0x40u;
    unit->track = unit->dirtrk;
    unit->sector = 1u;
    dos_seth(unit, act);

    const uint16_t buf0_addr = (uint16_t)(rom_oracle_symbol(rom, "BUF0") + unit->lindx);
    rom_oracle_write(rom, rom_oracle_symbol(rom, "LINDX"), unit->lindx);
    rom_oracle_write(rom, buf0_addr, rom_oracle_read(rom, buf0_addr) | 0x40u);
    rom_oracle_write(rom, rom_oracle_symbol(rom, "TRACK"), unit->dirtrk);
    rom_oracle_write(rom, rom_oracle_symbol(rom, "SECTOR"), 1u);
    m6502_set_a(&rom->cpu, act);
    ck_assert_int_eq(rom_oracle_call(rom, "SETH"), ROM_ORACLE_RETURNED);

    dos_rdin(&ctx);
    (void)dos_watjob(&ctx, act);
    ck_assert_int_eq(rom_oracle_call(rom, "RDIN"), ROM_ORACLE_RETURNED);
    m6502_set_y(&rom->cpu, act);
    ck_assert_int_eq(rom_oracle_call(rom, "WATJOB"), ROM_ORACLE_RETURNED);
    ck_assert_uint_eq(unit->buf0[unit->lindx], rom_oracle_read(rom, buf0_addr));
    ck_assert_mem_eq(unit->bufs[act], rom_oracle_buf_ptr(rom, act), DISKIMAGE_SECTOR_SIZE);

    // 3. Exercise synchronous `LOOKUP`, `FFST`, and `FFRE` against `0:F1*` wildcard pattern.
    const char* const pat = "0:F1*";
    const size_t plen = strlen(pat);
    memcpy(unit->bufs[DOS_CMD_BUF], pat, plen);
    unit->buftab[DOS_CMD_BUF] = (uint8_t)plen;
    for (size_t i = 0u; i < plen; ++i) {
        rom_oracle_write(rom, (uint16_t)(rom_oracle_symbol(rom, "CMDBUF") + i), (uint8_t)pat[i]);
    }
    rom_oracle_write(rom, (uint16_t)(rom_oracle_symbol(rom, "BUFTAB") + 2u * DOS_CMD_BUF), (uint8_t)plen);

    dos_cmdset(&ctx);
    uint8_t x = 0u;
    uint8_t y = dos_prscln(unit, &x);
    unit->filtbl[0] = (uint8_t)(y - 2u);
    (void)dos_parse(unit, 0x8du, &x, (uint8_t)(y - 2u));
    unit->f2cnt = 1u;
    dos_onedrv(unit);
    dos_optsch(&ctx);

    ck_assert_int_eq(rom_oracle_call(rom, "CMDSET"), ROM_ORACLE_RETURNED);
    rom_oracle_write(rom, rom_oracle_symbol(rom, "FILTBL"), unit->filtbl[0]);
    rom_oracle_write(rom, (uint16_t)(rom_oracle_symbol(rom, "FILTBL") + 1u), unit->filtbl[1]);
    rom_oracle_write(rom, rom_oracle_symbol(rom, "F2CNT"), 1u);
    if (model == DOS_MODEL_4040) {
        rom_oracle_write(rom, rom_oracle_symbol(rom, "FILTRK"), unit->filtrk[0]);
        rom_oracle_write(rom, rom_oracle_symbol(rom, "FILDAT"), unit->fildat[0]);
    } else {
        rom_oracle_write(rom, rom_oracle_symbol(rom, "PATTYP"), unit->pattyp[0]);
        rom_oracle_write(rom, rom_oracle_symbol(rom, "FILDRV"), unit->fildrv[0]);
    }
    ck_assert_int_eq(rom_oracle_call(rom, "OPTSCH"), ROM_ORACLE_RETURNED);

    dos_ffst(&ctx);
    ck_assert_int_eq(rom_oracle_call(rom, "FFST"), ROM_ORACLE_RETURNED);
    ck_assert_uint_eq(unit->ent_fnd, rom_oracle_read(rom, rom_oracle_symbol(rom, "ENTFND")));
    ck_assert_uint_eq(unit->filtrk[0], rom_oracle_read(rom, rom_oracle_symbol(rom, "FILTRK")));

    dos_ffre(&ctx);
    ck_assert_int_eq(rom_oracle_call(rom, "FFRE"), ROM_ORACLE_RETURNED);
    ck_assert_uint_eq(unit->ent_fnd, rom_oracle_read(rom, rom_oracle_symbol(rom, "ENTFND")));
    ck_assert_uint_eq(unit->filtrk[0], rom_oracle_read(rom, rom_oracle_symbol(rom, "FILTRK")));

    // Look up an exact filename (`0:MULTI`) via synchronous `dos_lookup`.
    const char* const exact = "0:MULTI";
    const size_t elen = strlen(exact);
    memcpy(unit->bufs[DOS_CMD_BUF], exact, elen);
    unit->buftab[DOS_CMD_BUF] = (uint8_t)elen;
    for (size_t i = 0u; i < elen; ++i) {
        rom_oracle_write(rom, (uint16_t)(rom_oracle_symbol(rom, "CMDBUF") + i), (uint8_t)exact[i]);
    }
    rom_oracle_write(rom, (uint16_t)(rom_oracle_symbol(rom, "BUFTAB") + 2u * DOS_CMD_BUF), (uint8_t)elen);
    dos_cmdset(&ctx);
    unit->filtbl[0] = 0u;
    unit->filtbl[1] = (uint8_t)elen;
    unit->f2cnt = 1u;
    dos_onedrv(unit);

    ck_assert_int_eq(rom_oracle_call(rom, "CMDSET"), ROM_ORACLE_RETURNED);
    rom_oracle_write(rom, rom_oracle_symbol(rom, "FILTBL"), 0u);
    rom_oracle_write(rom, (uint16_t)(rom_oracle_symbol(rom, "FILTBL") + 1u), (uint8_t)elen);
    rom_oracle_write(rom, rom_oracle_symbol(rom, "F2CNT"), 1u);
    ck_assert_int_eq(rom_oracle_call(rom, "ONEDRV"), ROM_ORACLE_RETURNED);

    dos_lookup(&ctx);
    ck_assert_int_eq(rom_oracle_call(rom, "LOOKUP"), ROM_ORACLE_RETURNED);
    ck_assert_uint_eq(unit->filtrk[0], rom_oracle_read(rom, rom_oracle_symbol(rom, "FILTRK")));
    ck_assert_uint_eq(unit->filsec[0], rom_oracle_read(rom, rom_oracle_symbol(rom, "FILSEC")));

    // 4. Exercise `dos_execute_controller_io` (`BUMP`, `JUMPC`, `SEEK`, `SECSEK`, `READ`, `WRITE`, `WVERFY`,
    // `NULL` media, and out-of-range coordinates) against `rom_oracle_write(JOBS[0], ...)`.
    dos_ctx_t null_ctx = {.unit = unit, .media = NULL, .unit_index = 0u, .trap_armed = true};
    ck_assert_uint_eq(dos_execute_controller_io(&null_ctx, DOS_JOB_BUMP, 0u), DOS_CTL_OK);
    ck_assert_uint_eq(dos_execute_controller_io(&null_ctx, DOS_JOB_JUMPC, 0u), 0u);
    ck_assert_uint_eq(dos_execute_controller_io(&null_ctx, DOS_JOB_READ, 0u), DOS_CTL_NO_HEADER);

    // Out-of-bounds track (`0`) and out-of-bounds sector (`99`) return `DOS_CTL_NO_HEADER` (`2`).
    unit->hdr_ts[0][0] = 0u;
    unit->hdr_ts[0][1] = 0u;
    rom_oracle_write(rom, 0x1021u + 2u, 0u);
    rom_oracle_write(rom, 0x1021u + 3u, 0u);
    rom_oracle_write(rom, 0x1003u, DOS_JOB_READ);
    ck_assert_uint_eq(dos_execute_controller_io(&ctx, DOS_JOB_READ, 0u), rom_oracle_read(rom, 0x1003u));

    unit->hdr_ts[0][0] = 1u;
    unit->hdr_ts[0][1] = 0u;
    rom_oracle_write(rom, 0x1021u + 2u, 1u);
    rom_oracle_write(rom, 0x1021u + 3u, 0u);
    rom_oracle_write(rom, 0x1003u, DOS_JOB_SEEK);
    ck_assert_uint_eq(dos_execute_controller_io(&ctx, DOS_JOB_SEEK, 0u), rom_oracle_read(rom, 0x1003u));

    if (model != DOS_MODEL_4040) {
        rom_oracle_write(rom, 0x1003u, DOS_JOB_SECSEK);
        ck_assert_uint_eq(dos_execute_controller_io(&ctx, DOS_JOB_SECSEK, 0u), rom_oracle_read(rom, 0x1003u));
    }

    unit->hdr_ts[0][1] = 99u;
    rom_oracle_write(rom, 0x1021u + 3u, 99u);
    rom_oracle_write(rom, 0x1003u, DOS_JOB_READ);
    ck_assert_uint_eq(dos_execute_controller_io(&ctx, DOS_JOB_READ, 0u), rom_oracle_read(rom, 0x1003u));

    // Read `(1, 0)` into buffer 0, verify `WVERFY` (`$A0`) returns `OK` (`1`), flip 1 byte and verify `VERIFY` (`7`).
    unit->hdr_ts[0][1] = 0u;
    rom_oracle_write(rom, 0x1021u + 3u, 0u);
    rom_oracle_write(rom, 0x1003u, DOS_JOB_READ);
    ck_assert_uint_eq(dos_execute_controller_io(&ctx, DOS_JOB_READ, 0u), DOS_CTL_OK);

    rom_oracle_write(rom, 0x1003u, DOS_JOB_WVERFY);
    ck_assert_uint_eq(dos_execute_controller_io(&ctx, DOS_JOB_WVERFY, 0u), rom_oracle_read(rom, 0x1003u));
    ck_assert_uint_eq(rom_oracle_read(rom, 0x1003u), DOS_CTL_OK);

    unit->bufs[0][42] ^= 0xffu;
    rom_oracle_write(rom, 0x1100u + 42u, unit->bufs[0][42]);
    rom_oracle_write(rom, 0x1003u, DOS_JOB_WVERFY);
    ck_assert_uint_eq(dos_execute_controller_io(&ctx, DOS_JOB_WVERFY, 0u), rom_oracle_read(rom, 0x1003u));
    ck_assert_uint_eq(rom_oracle_read(rom, 0x1003u), DOS_CTL_VERIFY);

    dos_cluster_cleanup(&cluster);
}
END_TEST

/** Minimal in-memory disk fixture for `rdlg_mirrors_differential`. */
typedef struct {
    uint8_t* bytes;
    uint32_t size;
} rdlg_disk_t;

static bool rdlg_disk_read(void* const ctx, const uint32_t off, void* const buf, const size_t len) {
    const rdlg_disk_t* const d = ctx;
    if (off > d->size || len > d->size - off) {
        return false;
    }
    memcpy(buf, d->bytes + off, len);
    return true;
}

static bool rdlg_disk_write(void* const ctx, const uint32_t off, const void* const buf, const size_t len) {
    rdlg_disk_t* const d = ctx;
    if (off > d->size || len > d->size - off) {
        return false;
    }
    memcpy(d->bytes + off, buf, len);
    return true;
}

static bool rdlg_disk_flush(void* const ctx) {
    (void)ctx;
    return true;
}

/** Compare corrupt 8250 `RDLG` table overruns across each mirrored SRAM bank boundary. */
START_TEST(rdlg_mirrors_differential) {
    static const struct {
        uint8_t side, mirror_slot, group;
        uint16_t mirror_address;
        bool expect_controller_error;
    } cases[] = {
        {6u, 3u, 255u, 0x2000u, false},         {6u, 3u, 254u, 0x2000u, false},
        {10u, 7u, 255u, 0x3000u, false},        {10u, 7u, 254u, 0x3000u, false},
        {2u, DOS_UNUSED, 255u, 0x1000u, true},  {2u, DOS_UNUSED, 254u, 0x1000u, false},
    };
    for (unsigned int i = 0u; i < count_of(cases); ++i) {
        prepare(2u, "RDLG mirrors");
        rdlg_disk_t disk = {.size = DISKIMAGE_D82_SIZE};
        disk.bytes = calloc(1u, disk.size);
        ck_assert_ptr_nonnull(disk.bytes);
        rom_oracle_mount(&oracle, 0u, disk.bytes, disk.size, false);
        dos_media_bank_t bank = {0};
        dos_media_io_t io = {.flush = rdlg_disk_flush};
        ck_assert(diskimage_open(&io.image, rdlg_disk_read, &disk, disk.size));
        io.image.write = rdlg_disk_write;
        ck_assert_int_eq(dos_media_set_slot(&bank, 0u, 0u, &io), DOS_MEDIA_OK);

        // `RDLG` reaches `$FF` only after an all-zero SSS table. Distinguish the true mirror from the next `BUFIND` slot.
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

        // Compare both selected coordinates and status after `RDLG`, including cold-boot `$1000..$1002` (`$03,$0E,$2D`).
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
            uint8_t c_stat[64], r_stat[64];
            const size_t c_len = dos_status_slice(&unit, c_stat);
            const uint16_t errbuf_addr = rom_oracle_symbol(&oracle, "ERRBUF");
            const uint16_t lstchr_err = rom_oracle_symbol(&oracle, "LSTCHR") + DOS_ERRCHN;
            const size_t r_len = (size_t)(rom_oracle_read(&oracle, lstchr_err) - DOS_ERRBUF_OFFSET + 1u);
            for (size_t s = 0u; s < r_len && s < sizeof(r_stat); ++s) {
                r_stat[s] = rom_oracle_read(&oracle, (uint16_t)(errbuf_addr + s));
            }
            ck_assert_uint_eq(c_len, r_len);
            ck_assert_mem_eq(c_stat, r_stat, c_len);
        } else if (cases[i].mirror_slot == DOS_UNUSED) {
            ck_assert_uint_eq(unit.hdr_ts[cases[i].side][0], 39u);
            ck_assert_uint_eq(unit.hdr_ts[cases[i].side][1], 3u);
        }
        free(disk.bytes);
    }
}
END_TEST

/** Helper to register one loop differential test in its own `TCase` for parallel `CK_RUN_CASE` execution. */
static void add_fuzz_tcase(Suite* const suite, const char* const name, const TTest* const fn) {
    TCase* const tc = tcase_create(name);
    tcase_set_timeout(tc, 180);
    tcase_add_loop_test(tc, fn, 0, 3);
    suite_add_tcase(suite, tc);
}

/** Helper to register a single non-loop differential test in its own `TCase`. */
static void add_single_fuzz_tcase(Suite* const suite, const char* const name, const TTest* const fn) {
    TCase* const tc = tcase_create(name);
    tcase_set_timeout(tc, 180);
    tcase_add_test(tc, fn);
    suite_add_tcase(suite, tc);
}

/** Construct the Check `dos_fuzz` suite covering Layer 1 subroutine differential tests. */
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
    add_fuzz_tcase(suite, "sync_rom_labels_differential", sync_rom_labels_differential);
    return suite;
}
