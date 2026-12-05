/* SPDX-License-Identifier: CC0-1.0 */
/* https://github.com/dlehenbauer/econopet */

/*
 * drive-golden.c -- Build the 6 progressive golden DOS disk layers on units 8..10.
 *
 * Issues the exact IEEE-488 command sequence mirrored by fw/test/dos_golden.c
 * (`dos_corpus_build_layers`) over PET BASIC 4 KERNAL IEEE-488 routines across
 * unit 8 (4040 / D64), unit 9 (8050 / D80), and unit 10 (8250 / D82) so
 * headless VICE 3.9 (`tools/drive-roms/verify_vice_golden.py`) and EconoPET
 * diagnostics can generate reference disk images for CRC-32 verification.
 *
 * Uses the standard screen-tail diagnostic mailbox (`prgs/diag/common/target_diag.h`):
 *   - Host-attached (`$040D != 0`): waits for `REQUEST != ACK`, reads the layer
 *     index (`0..5`) from `TARGET_DIAG_OFF_ARG0`, executes that layer on units
 *     8..10, and publishes `TARGET_DIAG_STATE_PASSED` (`PHASE = layer`).
 *   - Standalone (`$040D == 0`): runs all 6 layers (`0..5`) sequentially.
 */

#include <peekpoke.h>
#include <stdint.h>
#include <string.h>

#include "target_diag_mailbox.h"

#define KERNAL_ST   0x0096u
#define KERNAL_FA   0x00D4u
#define ST_ERR_MASK 0x83u /* Device not present ($80) | read/write timeout ($02/$01) */
#define UNIT_FIRST  8u
#define UNIT_COUNT  3u
#define LAYER_COUNT 6u

#define GOLDEN_ERR_NONE       0u
#define GOLDEN_ERR_BAD_LAYER  1u
#define GOLDEN_ERR_IEEE_ST    2u
#define GOLDEN_ERR_DOS_STATUS 3u

#define ALLOW_OK        0x00u /* 00, OK */
#define ALLOW_SCRATCH   0x01u /* 01, FILES SCRATCHED */
#define ALLOW_NO_RECORD 0x02u /* 50, RECORD NOT PRESENT (expected on sparse REL P) */
#define ALLOW_POWER_ON  0x04u /* 73, CBM DOS (expected after UJ reset) */

/* File-scope statics for efficient CC65 6502 code generation. */
static unsigned char g_layer;
static unsigned char g_unit;
static unsigned char g_dir_trk;
static unsigned char g_is_8250;
static unsigned char g_acptr_byte;
static unsigned char g_error_id;
static unsigned char g_error_expected;
static unsigned char g_error_actual;
static unsigned char g_error_slot;
static unsigned char g_raw_buf[32];

static const unsigned char UNIT_DIR_TRK[UNIT_COUNT] = {18u, 39u, 39u};
static const unsigned char UNIT_IS_8250[UNIT_COUNT] = {0u, 0u, 1u};

/* Record the first failure for publication via the diagnostic mailbox. */
static void record_error(unsigned char id, unsigned char expected, unsigned char actual, unsigned char slot) {
    if (g_error_id == GOLDEN_ERR_NONE) {
        g_error_id = id;
        g_error_expected = expected;
        g_error_actual = actual;
        g_error_slot = slot;
    }
}

/* Check PET KERNAL IEEE status ($96) for timeout or device-not-present errors. */
static void check_kernal_st(unsigned char dev) {
    unsigned char st = PEEK(KERNAL_ST) & ST_ERR_MASK;
    if (st != 0u) {
        record_error(GOLDEN_ERR_IEEE_ST, 0u, st, (unsigned char)(dev - UNIT_FIRST));
    }
}

/* Populate target-owned status fields and commit via the shared mailbox runtime. */
static void publish_layer_state(unsigned char state, uint16_t completed, unsigned char phase, unsigned char slot) {
    target_status[TARGET_DIAG_OFF_STATE] = state;
    target_status[TARGET_DIAG_OFF_COMPLETED_LO] = (unsigned char)(completed & 0xFFu);
    target_status[TARGET_DIAG_OFF_COMPLETED_HI] = (unsigned char)(completed >> 8u);
    target_status[TARGET_DIAG_OFF_DETAIL_ID] = g_error_id;
    target_status[TARGET_DIAG_OFF_EXPECTED] = g_error_expected;
    target_status[TARGET_DIAG_OFF_ACTUAL] = g_error_actual;
    target_status[TARGET_DIAG_OFF_PHASE] = phase;
    target_status[TARGET_DIAG_OFF_SLOT] = slot;
    target_diag_commit();
}

/* PET BASIC 4 KERNAL direct IEEE-488 routines (LISTN/TALK read device from FA=$D4). */
static void __fastcall__ ieee_listen(unsigned char dev) {
    POKE(KERNAL_ST, 0u);
    POKE(KERNAL_FA, dev);
    __asm__("jsr $f0d5");
}

static void __fastcall__ ieee_second(unsigned char sa) {
    (void)sa;
    __asm__("jsr $f143");
}

static void __fastcall__ ieee_ciout(unsigned char b) {
    (void)b;
    __asm__("jsr $f19e");
}

/* Flush final buffered CIOUT byte with EOI, send UNLISTEN, and capture any KERNAL ST error. */
static void ieee_unlsn(void) {
    __asm__("jsr $f1b9");
    check_kernal_st(g_unit);
}

static void __fastcall__ ieee_talk(unsigned char dev) {
    POKE(KERNAL_FA, dev);
    __asm__("jsr $f0d2");
}

static void __fastcall__ ieee_tksa(unsigned char sa) {
    (void)sa;
    __asm__("jsr $f193");
}

static unsigned char ieee_acptr(void) {
    __asm__("jsr $f1c0");
    __asm__("sta %v", g_acptr_byte);
    return g_acptr_byte;
}

static void ieee_untlk(void) {
    __asm__("jsr $f1ae");
}

/* Convert CC65 PETSCII uppercase ($C1..$DA) back to raw unshifted PETSCII ($41..$5A). */
static unsigned char raw_byte(unsigned char b) {
    if (b >= 0xC1u && b <= 0xDAu) {
        return (unsigned char)(b - 0x80u);
    }
    return b;
}

/* Drain the drive status channel until CR, checking KERNAL ST and DOS status code. */
static void drain_status(unsigned char dev, unsigned char allow_mask) {
    unsigned char b;
    unsigned char idx = 0u;
    unsigned char code = 0u;
    unsigned char ok;
    POKE(KERNAL_ST, 0u);
    ieee_talk(dev);
    ieee_tksa(0x6Fu);
    check_kernal_st(dev);
    if (g_error_id != GOLDEN_ERR_NONE) {
        ieee_untlk();
        return;
    }
    do {
        b = ieee_acptr();
        check_kernal_st(dev);
        if (g_error_id != GOLDEN_ERR_NONE) {
            break;
        }
        if (idx < 2u && b >= '0' && b <= '9') {
            code = (unsigned char)(code * 10u + (b - '0'));
        }
        if (idx < 64u) {
            ++idx;
        } else {
            record_error(GOLDEN_ERR_DOS_STATUS, 0u, 0xFFu, (unsigned char)(dev - UNIT_FIRST));
            break;
        }
    } while (b != 0x0Du);
    ieee_untlk();
    ok = (code == 0u) ||
         ((allow_mask & ALLOW_SCRATCH) && code == 1u) ||
         ((allow_mask & ALLOW_NO_RECORD) && code == 50u) ||
         ((allow_mask & ALLOW_POWER_ON) && code == 73u);
    if (g_error_id == GOLDEN_ERR_NONE && !ok) {
        record_error(GOLDEN_ERR_DOS_STATUS, 0u, code, (unsigned char)(dev - UNIT_FIRST));
    }
}

/* Send an exact raw command or OPEN record on secondary address `sa` to `g_unit`. */
static void send_cmd_raw(unsigned char sa, unsigned char is_open, const unsigned char* data, uint16_t len) {
    uint16_t i;
    ieee_listen(g_unit);
    ieee_second((unsigned char)((is_open ? 0xF0u : 0x60u) | (sa & 0x0Fu)));
    for (i = 0; i < len; ++i) {
        ieee_ciout(data[i]);
    }
    ieee_unlsn();
}

/* Send an uppercase ASCII command string on channel 15 to `g_unit`. */
static void send_cmd_str(const char* s) {
    uint16_t i;
    uint16_t len = (uint16_t)strlen(s);
    ieee_listen(g_unit);
    ieee_second(0x6Fu);
    for (i = 0; i < len; ++i) {
        ieee_ciout(raw_byte((unsigned char)s[i]));
    }
    ieee_unlsn();
}

/* Close secondary address `sa` on `g_unit`. */
static void send_close(unsigned char sa) {
    ieee_listen(g_unit);
    ieee_second((unsigned char)(0xE0u | (sa & 0x0Fu)));
    ieee_unlsn();
}

/* Write a deterministic sequential/PRG/USR file using a raw OPEN spec. */
static void write_seq_raw(const unsigned char* spec, uint16_t spec_len, uint16_t payload_len, unsigned char seed) {
    uint16_t i;
    send_cmd_raw(2u, 1u, spec, spec_len);
    drain_status(g_unit, ALLOW_OK);
    ieee_listen(g_unit);
    ieee_second(0x62u);
    for (i = 0; i < payload_len; ++i) {
        ieee_ciout((unsigned char)(seed + (unsigned char)(i * 29u)));
    }
    ieee_unlsn();
    send_close(2u);
    drain_status(g_unit, ALLOW_OK);
}

/* Write a deterministic sequential/PRG/USR file using an ASCII OPEN spec. */
static void write_seq_str(const char* spec, uint16_t payload_len, unsigned char seed) {
    uint16_t i;
    uint16_t n = (uint16_t)strlen(spec);
    for (i = 0; i < n; ++i) {
        g_raw_buf[i] = raw_byte((unsigned char)spec[i]);
    }
    write_seq_raw(g_raw_buf, n, payload_len, seed);
}

/* Position and write one deterministic record into an open REL channel. */
static void write_rel_rec(unsigned char sa, uint16_t rec_num, unsigned char rs, unsigned char embed_nul) {
    unsigned char pos[5];
    unsigned char i;
    unsigned char len = rs > 12u ? 12u : rs;
    pos[0] = 0x50u; /* 'P' */
    pos[1] = sa;
    pos[2] = (unsigned char)(rec_num & 0xFFu);
    pos[3] = (unsigned char)(rec_num >> 8u);
    pos[4] = 1u;
    send_cmd_raw(15u, 0u, pos, 5u);
    drain_status(g_unit, ALLOW_OK | ALLOW_NO_RECORD);
    ieee_listen(g_unit);
    ieee_second((unsigned char)(0x60u | sa));
    for (i = 0; i < len; ++i) {
        unsigned char v = (unsigned char)(0x41u + ((rec_num + i) % 26u));
        if (embed_nul && i == (unsigned char)(len / 2u)) {
            v = 0x00u;
        }
        ieee_ciout(v);
    }
    ieee_unlsn();
    drain_status(g_unit, ALLOW_OK);
}

/* Format a 2-digit decimal track number into `dst` (e.g. "18" or "39"). */
static void format_2digits(unsigned char* dst, unsigned char val) {
    dst[0] = (unsigned char)('0' + (val / 10u));
    dst[1] = (unsigned char)('0' + (val % 10u));
}

/* L1: Create varied SEQ/PRG/USR files spanning >4 directory sectors. */
static void run_layer_files(void) {
    static const unsigned char raw_a0[] = {'0', ':', 0x41u, 0xA0u, 0x42u, ',', 0x53u, ',', 0x57u};
    static const unsigned char types[3] = {0x53u, 0x50u, 0x55u}; /* S, P, U */
    static unsigned char spec[9] = {'0', ':', 0x46u, '0', '0', ',', 0x53u, ',', 0x57u};
    unsigned char i;

    write_seq_str("0:ONE,S,W", 1u, 0x11u);
    write_seq_str("0:EXACT254,P,W", 254u, 0x22u);
    write_seq_str("0:WRAP255,U,W", 255u, 0x33u);
    write_seq_str("0:MULTI,S,W", 1400u, 0x44u);
    write_seq_str("0:SIXTEENCHARNAME1,P,W", 64u, 0x55u);
    write_seq_raw(raw_a0, sizeof(raw_a0), 20u, 0x66u);
    for (i = 0; i < 30u; ++i) {
        format_2digits(&spec[3], i);
        spec[6] = types[i % 3u];
        write_seq_raw(spec, sizeof(spec), (uint16_t)(8u + (i % 5u) * 9u), (unsigned char)(0x70u + i));
    }
}

/* L2: Create REL1, REL17 (sparse + interior NUL + overwrite), and REL254 (multi-SS + 8250 group 1). */
static void run_layer_rel(void) {
    static const unsigned char rel1[] = {'0', ':', 0x52u, 0x45u, 0x4Cu, '1', ',', 0x4Cu, ',', 1u};
    static const unsigned char rel17[] = {'0', ':', 0x52u, 0x45u, 0x4Cu, '1', '7', ',', 0x4Cu, ',', 17u};
    static const unsigned char rel254[] = {'0', ':', 0x52u, 0x45u, 0x4Cu, '2', '5', '4', ',', 0x4Cu, ',', 254u};

    send_cmd_raw(2u, 1u, rel1, sizeof(rel1));
    drain_status(g_unit, ALLOW_OK);
    write_rel_rec(2u, 1u, 1u, 0u);
    write_rel_rec(2u, 5u, 1u, 0u);
    write_rel_rec(2u, 12u, 1u, 0u);
    send_close(2u);
    drain_status(g_unit, ALLOW_OK);

    send_cmd_raw(2u, 1u, rel17, sizeof(rel17));
    drain_status(g_unit, ALLOW_OK);
    write_rel_rec(2u, 1u, 17u, 0u);
    write_rel_rec(2u, 2u, 17u, 1u);
    write_rel_rec(2u, 20u, 17u, 0u);
    write_rel_rec(2u, 2u, 17u, 0u);
    send_close(2u);
    drain_status(g_unit, ALLOW_OK);

    send_cmd_raw(2u, 1u, rel254, sizeof(rel254));
    drain_status(g_unit, ALLOW_OK);
    write_rel_rec(2u, 1u, 254u, 0u);
    write_rel_rec(2u, 125u, 254u, 1u);
    if (g_is_8250) {
        write_rel_rec(2u, 730u, 254u, 0u);
    }
    send_close(2u);
    drain_status(g_unit, ALLOW_OK);
}

/* L3: Rename, concat copy, REL copy, save-with-replace, append, and direct U1/B-P/U2/B-A. */
static void run_layer_mutate(void) {
    static const unsigned char hash_spec[1] = {'#'};
    static unsigned char u1_cmd[11] = {0x55u, '1', ':', '3', ',', '0', ',', '1', '8', ',', '1'};
    static unsigned char u2_cmd[11] = {0x55u, '2', ':', '3', ',', '0', ',', '1', '8', ',', '1'};

    send_cmd_str("R0:RENAMED=0:ONE");
    drain_status(g_unit, ALLOW_OK);
    send_cmd_str("C0:JOINED=0:EXACT254,0:WRAP255");
    drain_status(g_unit, ALLOW_OK);
    send_cmd_str("C0:RELCP=0:REL17");
    drain_status(g_unit, ALLOW_OK);
    write_seq_str("@0:MULTI,S,W", 400u, 0x91u);
    write_seq_str("0:RENAMED,S,A", 16u, 0xA2u);

    /* Use raw U1/U2 (not B-R/B-W) so sector byte 0 (the directory next-track link) is preserved. */
    send_cmd_raw(3u, 1u, hash_spec, 1u);
    drain_status(g_unit, ALLOW_OK);
    format_2digits(&u1_cmd[7], g_dir_trk);
    format_2digits(&u2_cmd[7], g_dir_trk);
    send_cmd_raw(15u, 0u, u1_cmd, sizeof(u1_cmd));
    drain_status(g_unit, ALLOW_OK);
    send_cmd_str("B-P:3,34");
    drain_status(g_unit, ALLOW_OK);
    ieee_listen(g_unit);
    ieee_second(0x63u);
    ieee_ciout(0xC2u);
    ieee_unlsn();
    send_cmd_raw(15u, 0u, u2_cmd, sizeof(u2_cmd));
    drain_status(g_unit, ALLOW_OK);
    send_close(3u);
    drain_status(g_unit, ALLOW_OK);

    send_cmd_str("B-A:0,1,0");
    drain_status(g_unit, ALLOW_OK);
    send_cmd_str("B-A:0,1,5");
    drain_status(g_unit, ALLOW_OK);
}

/* L4: Scratch across directory sectors, scratch REL254, and leave an unclosed *SPLAT via UJ. */
static void run_layer_scratch_splat(void) {
    static const unsigned char splat_open[] = {'0', ':', 0x53u, 0x50u, 0x4Cu, 0x41u, 0x54u, ',', 0x53u, ',', 0x57u};
    static const unsigned char splat_data[16] = {
        0x55u, 0x4Eu, 0x43u, 0x4Cu, 0x4Fu, 0x53u, 0x45u, 0x44u,
        0x20u, 0x53u, 0x50u, 0x4Cu, 0x41u, 0x54u, 0x21u, 0x00u,
    };
    unsigned char i;

    send_cmd_str("S0:F02,0:F28");
    drain_status(g_unit, ALLOW_SCRATCH);
    send_cmd_str("S0:REL254");
    drain_status(g_unit, ALLOW_SCRATCH);
    send_cmd_raw(2u, 1u, splat_open, sizeof(splat_open));
    drain_status(g_unit, ALLOW_OK);
    ieee_listen(g_unit);
    ieee_second(0x62u);
    for (i = 0; i < 16u; ++i) {
        ieee_ciout(splat_data[i]);
    }
    ieee_unlsn();
    drain_status(g_unit, ALLOW_OK);
    send_cmd_str("UJ");
    drain_status(g_unit, ALLOW_POWER_ON);
}

static void run_layer(unsigned char layer) {
    unsigned char idx;
    g_layer = layer;

    /* For bulk commands (N0:, V0), dispatch to all 3 units before draining so they overlap. */
    for (idx = 0; idx < UNIT_COUNT; ++idx) {
        g_unit = (unsigned char)(UNIT_FIRST + idx);
        g_dir_trk = UNIT_DIR_TRK[idx];
        g_is_8250 = UNIT_IS_8250[idx];

        switch (g_layer) {
        case 0u:
            send_cmd_str("N0:CORPUS,42");
            break;
        case 1u:
            run_layer_files();
            break;
        case 2u:
            run_layer_rel();
            break;
        case 3u:
            run_layer_mutate();
            break;
        case 4u:
            run_layer_scratch_splat();
            break;
        case 5u:
            send_cmd_str("V0");
            break;
        default:
            break;
        }
    }

    if (g_layer == 0u || g_layer == 5u) {
        for (idx = 0; idx < UNIT_COUNT && g_error_id == GOLDEN_ERR_NONE; ++idx) {
            drain_status((unsigned char)(UNIT_FIRST + idx), ALLOW_OK);
        }
    }
}

int main(void) {
    unsigned char i;

    target_diag_init();

    if (!host_attached) {
        g_error_id = GOLDEN_ERR_NONE;
        publish_layer_state(TARGET_DIAG_STATE_RUNNING, 0u, TARGET_DIAG_PHASE_NONE, TARGET_DIAG_SLOT_NONE);
        for (i = 0u; i < LAYER_COUNT; ++i) {
            run_layer(i);
            if (g_error_id != GOLDEN_ERR_NONE) {
                publish_layer_state(TARGET_DIAG_STATE_FAILED, (uint16_t)i, i, g_error_slot);
                return 1;
            }
            publish_layer_state(i + 1u == LAYER_COUNT ? TARGET_DIAG_STATE_PASSED : TARGET_DIAG_STATE_RUNNING,
                                (uint16_t)(i + 1u), i, (unsigned char)(UNIT_COUNT - 1u));
        }
        return 0;
    }

    for (;;) {
        unsigned char layer;
        target_diag_next_cycle();
        g_error_id = GOLDEN_ERR_NONE;
        g_error_expected = 0u;
        g_error_actual = 0u;
        g_error_slot = TARGET_DIAG_SLOT_NONE;
        layer = PEEK(target_mailbox + TARGET_DIAG_OFF_ARG0);
        if (layer >= LAYER_COUNT) {
            record_error(GOLDEN_ERR_BAD_LAYER, (unsigned char)(LAYER_COUNT - 1u), layer, TARGET_DIAG_SLOT_NONE);
            publish_layer_state(TARGET_DIAG_STATE_FAILED, 0u, layer, TARGET_DIAG_SLOT_NONE);
            continue;
        }
        publish_layer_state(TARGET_DIAG_STATE_RUNNING, 0u, layer, TARGET_DIAG_SLOT_NONE);
        run_layer(layer);
        if (g_error_id != GOLDEN_ERR_NONE) {
            publish_layer_state(TARGET_DIAG_STATE_FAILED, 0u, layer, g_error_slot);
        } else {
            publish_layer_state(TARGET_DIAG_STATE_PASSED, 1u, layer, (unsigned char)(UNIT_COUNT - 1u));
        }
    }
}
