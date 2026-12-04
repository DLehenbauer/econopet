/* SPDX-License-Identifier: CC0-1.0 */
/* https://github.com/dlehenbauer/econopet */

/*
 * drive-test.c -- Destructive table-driven qualification suite for all eight virtual drive slots.
 *
 * Formats every mounted image, runs per-slot directory, BAM, sequential/typed
 * file, command, counted-block, and relative-file smoke tests, then exercises
 * unit/drive isolation, cross-drive copy and concatenation, multi-sector and
 * boundary transfers, wildcard scratch, block allocation, initialize/validate,
 * quick format, geometry boundaries, and disk duplicate.
 */

#include <conio.h>
#include <peekpoke.h>
#include <stdbool.h>
#include <stdint.h>

#include "drive_test_catalog.h"
#include "target_diag.h"

#define COMMAND_SECONDARY 0x6fu
#define COMMAND_CHANNEL_NUM 15u
#define SECONDARY_DATA_MASK 0x60u
#define SECONDARY_CLOSE_MASK 0xe0u
#define SECONDARY_OPEN_MASK 0xf0u
#define SECONDARY_CLSALL 0xefu
#define SECONDARY_CMD_OPEN 0xffu
#define FILE_CHANNEL 2u
#define DIRECTORY_CHANNEL 0u
#define MAX_STATUS_LENGTH 40u
#define CMD_BUF_SIZE 48u
#define DIR_NAME_BUF_SIZE 18u
#define DIRECTORY_ENTRY_SIZE 32u
#define RAW_SECTOR_SIZE 256u
#define DISK_LABEL_LENGTH 16u
#define DIR_CLOSED_SEQ 0x81u
#define DIR_CLOSED_REL 0x84u
#define DIR_LOCKED_MASK 0x40u

#define DOS4040_BAM_TRACK 18u
#define DOS4040_FIRST_FILE_TRACK 17u
#define DOS4040_BAM_NAME_OFFSET 0x90u
#define DOS4040_BAM_NAME_SIZE 27u
#define DOS4040_BAM_NAMBUF_OFFSET 180u

#define DOS8050_BAM_TRACK 38u
#define DOS8050_FIRST_FILE_SECTOR 1u
#define DOS8050_BAM_TRACKS_PER_SECTOR 50u
#define DOS8050_BAM_ENTRY_OFFSET 6u
#define DOS8050_DIRECTORY_TRACK 39u
#define DOS8250_LAST_TRACK (DT_DOS8250_TRACK_LIMIT - 1u)
#define DOS8250_LAST_SECTOR 22u
#define DOS8050_TRACKS_PER_SIDE 77u
#define DOS8050_BAM_INTERLEAVE 3u

#define SMOKE_PAYLOAD_SIZE 16u
#define LONG_PAYLOAD_SIZE 512u
#define KERNAL_PRG_SIZE 509u
#define BLOCK_SMOKE_SIZE 4u
#define REL_MIN_TEST_SIZE 2u
#define REL_RECORD_SIZE 127u
#define REL_ODD_BOUNDARY_SIZE 129u
#define REL_SECTOR_DATA_SIZE 254u
#define REL_WRAP_BOUNDARY_SIZE 255u
#define REL_CROSS_FIRST_BYTES 3u
#define REL_CROSS_OFFSET (REL_SECTOR_DATA_SIZE - REL_ODD_BOUNDARY_SIZE - REL_CROSS_FIRST_BYTES + 1u)
#define REL_SIDE_DATA_SECTORS 120u

#define PAYLOAD_STEP 17u
#define PAGE_STEP 31u
#define REPLACE_STEP 17u
#define TRACK_WEIGHT 29u
#define SECTOR_WEIGHT 53u

#define STATUS_EOI 0x40u
#define STATUS_VERIFY_ERR 0x10u
#define KERNAL_OP_LOAD 0u
#define KERNAL_OP_VERIFY 1u
#define KERNAL_OP_SAVE 2u
#define ROM4_LD15_ADDR 0xf356u
#define ROM4_SV5_ADDR 0xf6e3u
#define PET_DEVICE 0x00d4u
#define PET_STATUS 0x0096u
#define PETSCII_UPPER_FIRST 0xc1u
#define PETSCII_UPPER_LAST 0xdau
#define PETSCII_CR 0x0du
#define PETSCII_REVERSE_ON 0x12u
#define PETSCII_SHIFT_SPACE 0xa0u
#define DOS_CH(c) ((unsigned char)((c) & 0x7fu))
#define PET_PNT_LO 0x00c4u
#define PET_PNT_HI 0x00c5u
#define PET_PNTR 0x00c6u
#define PROGRESS_ROW 5u
#define PROGRESS_CLEAR_WIDTH 40u

#define BAM_RW_BAD_VER 0u
#define BAM_RW_ZERO_PAD 1u
#define BAM_RW_FULL_ZERO 2u
#define BAM_RW_LEAVE_ONE 3u

/** Descriptor for one relative-file record-length check in run_rel_case(). */
typedef struct {
    /** Phase ordinal published at the start of the record-length check. */
    unsigned char phase;
    /** Leading filename character distinguishing this REL file on the slot. */
    char prefix;
    /** Binary record length byte passed in OPEN "<drive>:<name>,L,<record_size>". */
    unsigned char record_size;
    /** Bitmask of REL_FLAG_* modifiers controlling overflow or boundary sub-checks. */
    unsigned char flags;
} rel_case_t;

#define REL_FLAG_OVERFLOW_WRITE 0x01u
#define REL_FLAG_BOUNDARY_EXTRAS 0x02u

/** Initialize the PET PIA/VIA IEEE-488 controller ports via ROM 4 CINT ($E000). */
void drive_bus_init(void);
/** Release all PET IEEE-488 controller output lines to idle without sending UNLISTEN or UNTALK. */
void drive_bus_release(void);
/** Address PET_DEVICE ($D4) as an IEEE-488 listener under ATN. */
void drive_listen(void);
/** Address PET_DEVICE ($D4) as an IEEE-488 talker under ATN. */
void drive_talk(void);
/** Send a listener secondary address byte under ATN and release ATN. */
void drive_secondary(unsigned char secondary);
/** Send a talker secondary address byte under ATN, arm NRFD/NDAC low, and release ATN. */
void drive_talk_secondary(unsigned char secondary);
/** Buffer one output byte so the final byte before UNLISTEN or role change carries EOI. */
void drive_ciout(unsigned char value);
/** Receive one byte from an active talker, setting STATUS_EOI ($40) in PET_STATUS ($96) on EOI. */
unsigned char drive_acptr(void);
/** Probe for one talker byte within ~73 ms, storing it at *out_byte and returning 1, or 0 on not-ready. */
unsigned char drive_try_acptr(unsigned char* out_byte);
/** Flush any buffered byte with EOI and transmit UNLISTEN ($3F) under ATN. */
void drive_unlisten(void);
/** Preempt any pending talker byte with ATN and transmit UNTALK ($5F). */
void drive_untalk(void);
/** Select the extended format/duplicate handshake timeout when enabled != 0, or restore default. */
void drive_long_timeout(unsigned char enabled);
/** Stream length bytes from payload[] through drive_ciout(). */
void drive_send_bytes(unsigned int length);
/**
 * Receive drive_bad_offset bytes from an active talker, comparing the first
 * compare_length bytes against payload[] and requiring EOI only on the last byte.
 */
unsigned char drive_recv_check(unsigned int compare_length);
/** Receive 256 bytes from an active talker into saved_sec[], requiring EOI only on byte 255. */
unsigned char drive_recv_256(void);
/** Invoke native PET ROM 4 LD15 ($F356, op 0/1) or SV5 ($F6E3, op 2) and return KERNAL STATUS ($96). */
unsigned char drive_kernal_io(unsigned char op);
/** Clear visible screen RAM ($8000..end_addr-1) with spaces without touching the screen-tail mailbox. */
void drive_clear_screen(unsigned int end_addr);
/** Spin forever after failure output so hardware or VICE breakpoints stop cleanly. */
void drive_fail_halt(void);

/** Starting byte offset within payload[] for the next drive_send_bytes() or drive_recv_check() call. */
extern unsigned int payload_offset;
/** Total receive byte count on entry to drive_recv_check(), or failing 0-based byte offset on return. */
extern unsigned int drive_bad_offset;
/** Expected payload byte or EOI flag recorded by drive_recv_check() on mismatch. */
extern unsigned char drive_bad_expected;
/** Actual received byte or EOI flag recorded by drive_recv_check() on mismatch. */
extern unsigned char drive_bad_actual;
/** Non-zero when drive_recv_check() failed on EOI placement rather than payload data. */
extern unsigned char drive_bad_eoi;
/** Raw VIA Port B byte captured when wait_via exhausted its handshake timeout budget. */
extern unsigned char drive_timeout_bus;

/** Representative relative-file record sizes exercising min, odd, full-sector, and wrap overflow. */
static const rel_case_t rel_length_cases[] = {
    {DT_PHASE_REL_2B, 'B', REL_MIN_TEST_SIZE, 0u},
    {DT_PHASE_REL_129B, 'M', REL_ODD_BOUNDARY_SIZE, 0u},
    {DT_PHASE_REL_254B, 'T', REL_SECTOR_DATA_SIZE, REL_FLAG_BOUNDARY_EXTRAS},
    {DT_PHASE_REL_255_OVF, 'W', REL_WRAP_BOUNDARY_SIZE, REL_FLAG_OVERFLOW_WRITE},
};

/** Shared transmit and expected-readback buffer read directly by drive_vectors.s. */
unsigned char payload[LONG_PAYLOAD_SIZE];
/** Dedicated 256-byte sector scratch buffer populated directly by drive_recv_256(). */
unsigned char saved_sec[RAW_SECTOR_SIZE];
/** Expanded DOS command and KERNAL filename buffer referenced by drive_kernal_io(). */
char cmd_buf[CMD_BUF_SIZE];
/** Active 0-based byte offset reported on status, sector, or payload failure. */
unsigned int byte_index;

/** Expected DOS status or 32-byte BASIC directory line buffer. */
static unsigned char expected_status[MAX_STATUS_LENGTH];
/** Expanded ordinary or directory filename scratch buffer. */
static char dir_name_buf[DIR_NAME_BUF_SIZE];
/** Latest PET KERNAL status byte ($96) sampled after drive_acptr(). */
static unsigned char status;
/** Non-zero wait_via stage ID when a handshake timed out. */
static unsigned char timeout_stage;
/** Count of checks completed in the current pass. */
static unsigned int success_count;
/** 1-based ordinal of the check currently in progress. */
static unsigned int test_number;
/** Active dt_phase_t ordinal for screen and mailbox reporting. */
static unsigned char current_phase;
/** Nominal 0..7 slot index started by begin_phase() (or TARGET_DIAG_SLOT_NONE before pass start). */
static unsigned char current_slot_idx;
/** Base drive-0 slot index (0, 2, 4, or 6) of the active dual-drive unit. */
static unsigned char pair_idx;
/** Cached fields of the currently targeted slot so 6502 helpers need no pointer stack args. */
static const drive_geom_t* cur_geom_ptr;
static char cur_name[6];
static char cur_id0;
static unsigned char cur_idx;
static unsigned char cur_dev;
static unsigned char cur_drv;
static unsigned char cur_geom;
static unsigned char cur_d80;
static unsigned char cur_sig;
static unsigned char cur_bam_trk;
static unsigned char cur_dir_trk;
static unsigned char cur_sa;
/** Active byte-length or step parameter displayed on failure when non-zero. */
static unsigned int current_length;
/** Active 1-based physical track reported on failure when non-zero. */
static unsigned char current_track;
/** Active 0-based physical sector reported on failure when current_track != 0. */
static unsigned char current_sector;
/** Pending expected status track/sector override cleared automatically after each status check. */
static unsigned char st_trk;
static unsigned char st_sec;
/** Last IEEE device whose command channel 15 was opened during the format sweep. */
static unsigned char previous_device;
/** Per-unit tracked DOS LSTDRV (0 or 1) used when commands omit an explicit drive number. */
static unsigned char last_drive_by_unit[DT_UNIT_COUNT];
/** Selected screen-tail mailbox address, also used by linked transport tests. */
unsigned int target_mailbox;
/** Launch mode cached before any test runs. */
unsigned char host_attached;
/** Last committed snapshot sequence, advanced only after the payload is complete. */
unsigned char mailbox_seq;
/** Local wire image, separate from the immutable SRAM publication. */
unsigned char target_status[TARGET_DIAG_MAILBOX_SIZE];
/** Single-character substitution parameter expanded by '%k' in format_command(). */
static char fmt_char;

#define TARGET_STATUS(offset) target_status[(offset)]

/** Clear only displayed characters, preserving the mailbox that CC65 clrscr() would erase. */
static void clear_screen(void) {
    drive_clear_screen(target_mailbox);
    gotoxy(0, 0);
}

/** Await consumer ownership transfer, preparing the pointer for compact indexed 6502 stores. */
void await_consumption(void) {
    __asm__("lda %v", target_mailbox);
    __asm__("sta ptr1");
    __asm__("lda %v+1", target_mailbox);
    __asm__("sta ptr1+1");
    __asm__("lda %v", host_attached);
    __asm__("beq @ready");
    __asm__("ldy #%b", TARGET_DIAG_OFF_CONSUMED);
    __asm__("@wait:");
    __asm__("lda (ptr1),y");
    __asm__("cmp %v", mailbox_seq);
    __asm__("bne @wait");
    __asm__("@ready:");
}

/** Copy target-owned bytes and publish last, using the shared header's actual offsets. */
void target_diag_commit(void) {
    __asm__("jsr %v", await_consumption);
    __asm__("ldy #%b", TARGET_DIAG_MAILBOX_SIZE - 1u);
    __asm__("@copy:");
    __asm__("lda %v,y", target_status);
    __asm__("sta (ptr1),y");
    __asm__("dey");
    __asm__("cpy #%b", TARGET_DIAG_OFF_STATE - 1u);
    __asm__("bne @copy");
    __asm__("inc %v", mailbox_seq);
    __asm__("lda %v", mailbox_seq);
    __asm__("ldy #%b", TARGET_DIAG_OFF_PUBLISHED);
    __asm__("sta (ptr1),y");
}

/** Accept one host cycle command without changing the previous unconsumed publication. */
void target_diag_next_cycle(void) {
    __asm__("jsr %v", await_consumption);
    __asm__("@wait:");
    __asm__("ldy #%b", TARGET_DIAG_OFF_REQUEST);
    __asm__("lda (ptr1),y");
    __asm__("ldy #%b", TARGET_DIAG_OFF_ACK);
    __asm__("cmp (ptr1),y");
    __asm__("beq @wait");
    __asm__("sta (ptr1),y");
}

/** Write cycle-local progress and coordinates, then transfer snapshot ownership to the host. */
static void publish_snapshot(const unsigned char state) {
    TARGET_STATUS(TARGET_DIAG_OFF_STATE) = state;
    TARGET_STATUS(TARGET_DIAG_OFF_COMPLETED_LO) = (unsigned char)success_count;
    TARGET_STATUS(TARGET_DIAG_OFF_COMPLETED_HI) = (unsigned char)(success_count >> 8);
    TARGET_STATUS(TARGET_DIAG_OFF_PHASE) = current_phase;
    TARGET_STATUS(TARGET_DIAG_OFF_SLOT) = current_slot_idx;
    target_diag_commit();
}

/** Emit an unsigned 16-bit integer in decimal without pulling in cprintf/ultoa. */
static void put_u16(unsigned int value) {
    /* Subtract powers of ten from 10000 down to 10, suppressing leading zeros. */
    static const unsigned int tens[] = {10000u, 1000u, 100u, 10u};
    unsigned char idx;
    unsigned char digit;
    bool started = false;

    for (idx = 0; idx < count_of(tens); ++idx) {
        const unsigned int place = tens[idx];
        digit = 0;
        while (value >= place) {
            value -= place;
            ++digit;
        }
        if (digit != 0 || started) {
            cputc((char)('0' + digit));
            started = true;
        }
    }

    /* Emit the ones digit unconditionally so zero prints as '0'. */
    cputc((char)('0' + (unsigned char)value));
}

/** Emit an unsigned byte as two uppercase hexadecimal digits. */
static void put_hex8(const unsigned char value) {
    /* Print high nibble followed by low nibble using a static hex lookup table. */
    static const char hex[] = "0123456789ABCDEF";
    cputc(hex[value >> 4]);
    cputc(hex[value & 0x0fu]);
}

/** Overwrite row tail with spaces directly in video RAM to erase stale characters cleanly. */
static void clear_line_tail(void) {
    /* Fill from the current cursor column PNTR ($C6) to PROGRESS_CLEAR_WIDTH with screen spaces. */
    const unsigned int line = (unsigned int)PEEK(PET_PNT_LO) | ((unsigned int)PEEK(PET_PNT_HI) << 8);
    unsigned char col = PEEK(PET_PNTR);
    while (col < PROGRESS_CLEAR_WIDTH) {
        POKE(line + col, ' ');
        ++col;
    }
}

/** Clear PROGRESS_CLEAR_WIDTH columns starting at column 0 of screen row. */
static void clear_row(const unsigned char row) {
    gotoxy(0, row);
    clear_line_tail();
}

/** Look up &dt_geoms[g] via a pointer table to avoid CC65 struct multiplies. */
static const drive_geom_t* const dt_geom_ptrs[count_of(dt_geoms)] = {
    &dt_geoms[0], &dt_geoms[1], &dt_geoms[2],
};

/** Commit a successful case and publish its cycle-local snapshot. */
static void complete_test(void) {
    ++success_count;
    publish_snapshot(TARGET_DIAG_STATE_RUNNING);
}

/** Print a label followed by an unsigned 16-bit decimal integer. */
static void put_lbl_u16(const char* const label, const unsigned int value) {
    cputs(label);
    put_u16(value);
}

/** Stop on the first mismatch, rendering the PET screen before publishing FAILED. */
static void fail(const unsigned char detail_id, const unsigned char expected, const unsigned char actual) {
    /* Release IEEE outputs without sending cleanup commands so the failing drive state stays intact. */
    drive_bus_release();

    /* Render a standalone failure summary naming the actively targeted unit, drive, and codes. */
    clear_screen();
    cputs("DRIVE TEST FAILED\r\n");
    put_hex8(current_phase);
    cputc('/');
    put_hex8(detail_id);
    if (current_slot_idx < DT_SLOT_COUNT) {
        put_lbl_u16("\r\nUNIT ", cur_dev);
        cputs(" DRV ");
        cputc((char)('0' + cur_drv));
    }
    put_lbl_u16("\r\nTEST ", test_number);
    put_lbl_u16(" OFF ", byte_index);
    if (current_length != 0) {
        put_lbl_u16("\r\nLEN ", current_length);
    }
    if (current_track != 0) {
        put_lbl_u16("\r\nTRK ", current_track);
        put_lbl_u16(" SEC ", current_sector);
    }
    cputs("\r\nEXP ");
    put_hex8(expected);
    cputs(" GOT ");
    put_hex8(actual);
    if (timeout_stage != 0) {
        cputs("\r\nVIA ");
        put_hex8(drive_timeout_bus);
    }
    cputs("\r\nHALTED\r\n");

    /* Stage details locally, preserving the prior SRAM publication until the host consumes it. */
    TARGET_STATUS(TARGET_DIAG_OFF_DETAIL_ID) = detail_id;
    TARGET_STATUS(TARGET_DIAG_OFF_EXPECTED) = expected;
    TARGET_STATUS(TARGET_DIAG_OFF_ACTUAL) = actual;
    TARGET_STATUS(TARGET_DIAG_OFF_AUX0) = timeout_stage != 0 ? timeout_stage : current_track;
    TARGET_STATUS(TARGET_DIAG_OFF_AUX1) = timeout_stage != 0 ? drive_timeout_bus : current_sector;
    TARGET_STATUS(TARGET_DIAG_OFF_OFFSET_LO) = (unsigned char)byte_index;
    TARGET_STATUS(TARGET_DIAG_OFF_OFFSET_HI) = (unsigned char)(byte_index >> 8);
    current_slot_idx = current_slot_idx < DT_SLOT_COUNT ? cur_idx : TARGET_DIAG_SLOT_NONE;
    publish_snapshot(TARGET_DIAG_STATE_FAILED);
    drive_fail_halt();
}

/** Report missing EOI against the latest sampled PET_STATUS ($96) byte. */
static void fail_eoi(const unsigned char err) { fail(err, STATUS_EOI, status); }

/** Report a raw sector byte mismatch using DT_ERR_SEC_BYTE. */
static void fail_sec(const unsigned char exp, const unsigned char got) { fail(DT_ERR_SEC_BYTE, exp, got); }

/** Report a stalled handshake from assembly wait_via after controller outputs were released. */
void drive_timeout(unsigned char stage) {
    /* Latch the handshake stage and delegate to fail() with DT_ERR_TIMEOUT. */
    timeout_stage = stage;
    fail(DT_ERR_TIMEOUT, 0, stage);
}

static char* out_buf;
static unsigned char out_pos;

/** Append a single byte to out_buf[] and advance out_pos (register-A fastcall avoids inline pointer code). */
static void put_out(const unsigned char ch) { out_buf[out_pos++] = (char)ch; }

/** Emit a slot's derived "<prefix|U><dev>D<drv>" name into out_buf[out_pos..]. */
static void put_slot_name(const unsigned char slot_idx, const char prefix) {
    const unsigned char dev = (unsigned char)(DT_DEVICE_FIRST + (slot_idx >> 1));
    put_out(prefix != 0 ? prefix : 'U');
    if (dev >= 10u) {
        put_out('1');
        put_out((unsigned char)('0' + dev - 10u));
    } else {
        put_out((unsigned char)('0' + dev));
    }
    put_out('D');
    put_out((unsigned char)('0' + (slot_idx & 1u)));
}

/** Cache slot idx's frequently accessed attributes in file-scope BSS and select its device. */
static void use_idx(unsigned char slot_idx) {
    cur_idx = slot_idx;
    cur_dev = (unsigned char)(DT_DEVICE_FIRST + (slot_idx >> 1));
    cur_drv = (unsigned char)(slot_idx & 1u);
    cur_geom = dt_slot_geoms[slot_idx];
    cur_geom_ptr = dt_geom_ptrs[cur_geom];
    cur_d80 = cur_geom_ptr->d80_status;
    cur_sig = dt_slot_sigs[slot_idx];
    cur_id0 = (char)(cur_dev < 10u ? ('0' + cur_dev) : ('A' + cur_dev - 10u));
    out_buf = cur_name;
    out_pos = 0u;
    put_slot_name(slot_idx, 0);
    put_out(0u);
    cur_bam_trk = cur_d80 ? DOS8050_BAM_TRACK : DOS4040_BAM_TRACK;
    cur_dir_trk = cur_d80 ? DOS8050_DIRECTORY_TRACK : DOS4040_BAM_TRACK;
    cur_sa = FILE_CHANNEL;
    POKE(PET_DEVICE, cur_dev);
}

/** Update the in-place progress row and reset diagnostic coordinates for cur_slot. */
static void begin_phase(unsigned char phase) {
    /* Advance the 1-based check counter and clear per-check diagnostic coordinates. */
    ++test_number;
    byte_index = 0;
    current_phase = phase;
    current_slot_idx = cur_idx;
    current_length = 0;
    current_track = 0;
    current_sector = 0;
    POKE(PET_DEVICE, cur_dev);

    /* Overwrite the fixed progress row in place to avoid costly screen scrolling. */
    gotoxy(0, PROGRESS_ROW);
    put_u16(test_number);
    cputs(": PH ");
    put_hex8(phase);
    cputc(' ');
    put_u16(cur_dev);
    cputc('/');
    cputc((char)('0' + cur_drv));
    clear_line_tail();
}

/** Select slot_idx and start phase in one step when switching slots at check boundaries. */
static void begin_idx(unsigned char phase, unsigned char slot_idx) {
    use_idx(slot_idx);
    begin_phase(phase);
}

/** Convert CC65 shifted-PETSCII uppercase literals ($C1..$DA) into unshifted DOS ASCII ($41..$5A). */
static unsigned char dos_text(const unsigned char value) {
    if (value >= PETSCII_UPPER_FIRST && value <= PETSCII_UPPER_LAST) {
        return value & 0x7fu;
    }
    return value;
}

/** Append an unsigned byte (0..255) to out_buf[out_pos..] as 1..3 or 2..3 decimal digits. */
static void put_dec8(unsigned char value, const unsigned char mode) {
    /* mode 0: minimal width (1..3 digits), mode 1: 4040 2-digit (mod 100), mode 2: DOS 2.7 2/3-digit. */
    unsigned char hundreds = 0;
    unsigned char tens = 0;
    while (value >= 100u) {
        value -= 100u;
        ++hundreds;
    }
    while (value >= 10u) {
        value -= 10u;
        ++tens;
    }
    if (hundreds != 0 && mode != 1u) {
        put_out((unsigned char)('0' + hundreds));
    }
    if (mode != 0u || hundreds != 0 || tens != 0) {
        put_out((unsigned char)('0' + tens));
    }
    put_out((unsigned char)('0' + value));
}

/** Append name (stopping at '\0' or '\n') to out_buf[out_pos..]. */
static void put_str_name(const char* const name) {
    unsigned char i = 0;
    while (name[i] != '\0' && name[i] != '\n') {
        put_out((unsigned char)name[i++]);
    }
}

/** Append expanded DOS command template fmt (stopping at '\0' or '\n') into out_buf[out_pos..]. */
static void format_append(const char* const fmt) {
    unsigned char i = 0;
    char token;

    while ((token = fmt[i]) != '\0' && token != '\n') {
        const char* src_name = 0;
        ++i;
        if (token != '%') {
            put_out((unsigned char)token);
            continue;
        }
        token = fmt[i++];
        switch (token) {
        case 'd':
            put_out((unsigned char)('0' + cur_drv));
            break;
        case 'n':
            put_slot_name(cur_idx, 0);
            break;
        case 'r':
        case 'c':
        case 'l':
            put_slot_name(cur_idx, token == 'r' ? 'R' : (token == 'c' ? 'C' : 'L'));
            break;
        case 'i':
            put_out((unsigned char)cur_id0);
            put_out((unsigned char)('0' + cur_drv));
            break;
        case '0':
        case '1':
            put_slot_name((unsigned char)(pair_idx + (unsigned char)(token - '0')), 'R');
            break;
        case 'p':
            put_slot_name((unsigned char)(pair_idx + 1u), 'P');
            break;
        case 't':
        case 's':
            put_dec8(token == 't' ? current_track : current_sector, 0u);
            break;
        case 'k':
            put_out((unsigned char)fmt_char);
            break;
        case 'q':
            src_name = ",S,R";
            break;
        case 'w':
            src_name = ",S,W";
            break;
        case 'a':
            src_name = "0,1,";
            break;
        case 'm':
            src_name = "B-P:";
            break;
        case 'e':
            put_out('0');
            put_out(':');
            put_slot_name(cur_idx, 'L');
            break;
        case 'v':
            put_out('1');
            put_out(':');
            put_slot_name((unsigned char)(pair_idx + 1u), 'L');
            break;
        case 'y':
            src_name = "DIR00";
            break;
        default:
            put_out((unsigned char)token);
            break;
        }
        if (src_name != 0) {
            put_str_name(src_name);
        }
    }
    put_out(0u);
}

/** Expand a compact DOS command template into cmd_buf[]. */
static void format_command(const char* const fmt) {
    out_buf = cmd_buf;
    out_pos = 0u;
    format_append(fmt);
}

/** Expand a compact filename template into dir_name_buf[]. */
static void format_name(const char* const fmt) {
    out_buf = dir_name_buf;
    out_pos = 0u;
    format_append(fmt);
}

/** Issue LISTEN + secondary on cur_dev, stream optional DOS-ASCII text, and UNLISTEN. */
static void listen_text(const unsigned char secondary, const char* const text) {
    POKE(PET_DEVICE, cur_dev);
    drive_listen();
    drive_secondary(secondary);
    if (text != 0) {
        unsigned char i = 0;
        while (text[i] != '\0') {
            drive_ciout(dos_text((unsigned char)text[i++]));
        }
    }
    drive_unlisten();
}

/** Issue LISTEN + ($60 | channel) on cur_dev, stream payload[0..length-1], and UNLISTEN. */
static void listen_payload(const unsigned char channel, const unsigned int length) {
    POKE(PET_DEVICE, cur_dev);
    drive_listen();
    drive_secondary((unsigned char)(SECONDARY_DATA_MASK | channel));
    drive_send_bytes(length);
    drive_unlisten();
}

/** Stream payload[0..length-1] on FILE_CHANNEL (SA 2) of cur_dev. */
static void send_ch2(const unsigned int length) { listen_payload(FILE_CHANNEL, length); }

/** Send an arbitrary byte slice on cur_dev's secondary 15 ($6F) without null-terminator constraints. */
static void send_raw_command(const unsigned char length) {
    /* Stream payload[0..length-1] on channel 15 and assert EOI on the final byte via UNLISTEN. */
    listen_payload(COMMAND_CHANNEL_NUM, length);
}

/** Resolve the expanded ERRTAB message string for a numeric DOS status code and drive family. */
static const char* status_message(const unsigned char code) {
    static const unsigned char max_codes[] = {0u, 1u, 34u, 50u, 51u, 52u, 62u, 63u, 64u, 65u, 67u, 70u, 71u, 72u, 73u};
    static const char msg_blob[] =
        " OK\0 FILES SCRATCHED\0SYNTAX ERROR\0 RECORD NOT PRESENT\0OVERFLOW IN RECORD\0 FILE TOO LARGE\0"
        " FILE NOT FOUND\0 FILE EXISTS\0 FILE TYPE MISMATCH\0NO BLOCK\0ILLEGAL TRACK OR SECTOR\0"
        "NO CHANNEL\0DIR ERROR\0 DISK FULL\0CBM DOS V2\0CBM DOS V2.7";
    const char* p = msg_blob;
    unsigned char i = 0;

    /* Select the matching ERRTAB message index and advance past i null-delimited entries. */
    while (i < count_of(max_codes) - 1u && code > max_codes[i]) {
        ++i;
    }
    if (i == count_of(max_codes) - 1u && cur_d80) {
        ++i;
    }
    while (i != 0u) {
        while (*p != '\0') {
            ++p;
        }
        ++p;
        --i;
    }
    return p;
}

/** Build the complete expected DOS status record in expected_status[] using st_trk/st_sec and return its length. */
static unsigned char build_expected_status(const unsigned char code, const unsigned char expected_drive) {
    const unsigned char fmode = cur_d80 ? 2u : 1u;
    const char* const msg = status_message(code);
    unsigned char i = 0;

    out_buf = (char*)expected_status;
    out_pos = 0u;
    put_dec8(code, 1u);
    put_out(',');
    while (msg[i] != '\0') {
        put_out(dos_text((unsigned char)msg[i++]));
    }
    put_out(',');
    put_dec8(st_trk, fmode);
    put_out(',');
    put_dec8(st_sec, fmode);
    if (cur_d80) {
        put_out(',');
        put_out((unsigned char)('0' + expected_drive));
    }
    put_out(PETSCII_CR);
    st_trk = 0u;
    st_sec = 0u;
    return out_pos;
}

/** Stream expected_status[start..limit-1] from cur_dev SA 15, verifying each byte and EOI flag. */
static void verify_status_slice(const unsigned char start, const unsigned char limit, const bool require_final_eoi) {
    unsigned char idx;

    /* Address channel 15 as talker and compare incoming bytes in place without a second buffer. */
    POKE(PET_DEVICE, cur_dev);
    drive_talk();
    drive_talk_secondary(COMMAND_SECONDARY);
    for (idx = start; idx < limit; ++idx) {
        const bool want_eoi = require_final_eoi && (idx + 1u == limit);
        unsigned char got;

        POKE(PET_STATUS, 0);
        got = drive_acptr();
        status = PEEK(PET_STATUS);
        byte_index = idx;
        if (got != expected_status[idx]) {
            fail(DT_ERR_STATUS_BYTE, expected_status[idx], got);
        }
        if (((status & STATUS_EOI) != 0) != want_eoi) {
            fail(DT_ERR_STATUS_LEN, limit, want_eoi ? 0u : (unsigned char)(idx + 1u));
        }
    }
    drive_untalk();
    byte_index = 0;
}

/** Compare an entire status record on cur_dev against (code, st_trk, st_sec, expected_drive). */
static void check_status_drv(const unsigned char code, const unsigned char expected_drive) {
    verify_status_slice(0u, build_expected_status(code, expected_drive), true);
}

/** Verify status (code, st_trk, st_sec) on cur_slot and update tracked LSTDRV on 00/01 success. */
static void st_code(const unsigned char code) {
    check_status_drv(code, cur_drv);
    if (code <= 1u) {
        last_drive_by_unit[cur_dev - DT_DEVICE_FIRST] = cur_drv;
    }
}

/** Verify status (code, current_track, current_sector) on cur_slot. */
static void st_ts(const unsigned char code) {
    st_trk = current_track;
    st_sec = current_sector;
    check_status_drv(code, cur_drv);
}

/** Verify status 00, OK,00,00 on cur_slot and update tracked LSTDRV. */
static void st_ok(void) { st_code(0u); }

/** Verify status 00, OK,00,00 attributed to cur_dev's tracked LSTDRV. */
static void st_lstdrv_ok(void) { check_status_drv(0u, last_drive_by_unit[cur_dev - DT_DEVICE_FIRST]); }

/** Send a literal command string on cur_dev's command channel 15. */
static void cmd_send(const char* const text) { listen_text(COMMAND_SECONDARY, text); }

/** Format fmt into cmd_buf[] and send it on cur_dev's command channel 15. */
static void cmd_fmt(const char* const fmt) {
    format_command(fmt);
    cmd_send(cmd_buf);
}

/** Format and send fmt on channel 15, requiring 00, OK on cur_slot. */
static void cmd_ok(const char* const fmt) {
    cmd_fmt(fmt);
    st_ok();
}

/** Send OPEN ($F0 | cur_sa) with spec on cur_dev. */
static void open_sa(const char* const spec) { listen_text((unsigned char)(SECONDARY_OPEN_MASK | cur_sa), spec); }

/** Send CLOSE ($E0 | sa) on cur_dev without reading channel 15. */
static void close_sa(const unsigned char sa) { listen_text((unsigned char)(SECONDARY_CLOSE_MASK | sa), 0); }

/** Close secondary address sa on cur_dev and require 00, OK. */
static void close_sa_ok(const unsigned char sa) {
    close_sa(sa);
    st_ok();
}

/** Close FILE_CHANNEL (SA 2) on cur_dev and require 00, OK. */
static void close_ch2_ok(void) { close_sa_ok(FILE_CHANNEL); }

/** Open bare '#' on channel 2 and verify OPNBLK's LSTDRV-attributed status. */
static void open_direct_checked(void) {
    cur_sa = FILE_CHANNEL;
    open_sa("#");
    st_lstdrv_ok();
}

/** Require that talking on channel times out cleanly in drive_try_acptr() (channel not ready). */
static void expect_not_ready(const unsigned char channel) {
    unsigned char unexpected = 0;
    POKE(PET_DEVICE, cur_dev);
    drive_talk();
    drive_talk_secondary((unsigned char)(SECONDARY_DATA_MASK | channel));
    if (drive_try_acptr(&unexpected) != 0) {
        fail(DT_ERR_READBACK, 0, unexpected);
    }
    drive_untalk();
}

/** Read a single byte from channel on cur_dev, latching PET_STATUS ($96) into status. */
static unsigned char read_ch_byte(const unsigned char channel) {
    unsigned char val;
    POKE(PET_DEVICE, cur_dev);
    drive_talk();
    drive_talk_secondary((unsigned char)(SECONDARY_DATA_MASK | channel));
    POKE(PET_STATUS, 0);
    val = drive_acptr();
    status = PEEK(PET_STATUS);
    drive_untalk();
    return val;
}

/** Read one byte from channel on cur_dev and require it to equal expected. */
static void expect_ch_byte(const unsigned char channel, const unsigned char expected) {
    const unsigned char got = read_ch_byte(channel);
    if (got != expected) {
        fail(DT_ERR_READBACK, expected, got);
    }
}

/** Read one byte from FILE_CHANNEL (SA 2) on cur_dev and require it to equal expected. */
static void expect_ch2_byte(const unsigned char expected) { expect_ch_byte(FILE_CHANNEL, expected); }

/** Fill a stream segment with a page-mixed progression and optional leading binary bytes. */
void drive_fill_payload(unsigned char* const dest, const unsigned char seed, const unsigned int length,
                        const bool binary_header) {
    /* Step by 17 per byte and add 31 at each 256-byte page boundary so pages never alias. */
    unsigned char value = seed;
    for (byte_index = 0; byte_index < length; ++byte_index) {
        if (byte_index != 0 && (unsigned char)byte_index == 0u) {
            value = (unsigned char)(value + PAGE_STEP);
        }
        dest[byte_index] = value;
        value = (unsigned char)(value + PAYLOAD_STEP);
    }

    /* Inject NUL, CR, and $FF in the leading bytes when testing binary transparency. */
    if (binary_header && length != 0) {
        dest[0] = 0;
        if (length >= 3u) {
            dest[1] = PETSCII_CR;
            dest[2] = 0xffu;
        } else if (length == 2u) {
            dest[1] = (unsigned char)(seed ^ PETSCII_CR);
        }
    }
    byte_index = 0;
}

/** Fill payload[0..length-1] from cur_sig without leading binary override bytes. */
static void fill_cur(const unsigned int length) { drive_fill_payload(payload, cur_sig, length, false); }

/** Fill payload[0..length-1] from cur_sig with leading NUL, CR, and $FF bytes. */
static void fill_cur_bin(const unsigned int length) { drive_fill_payload(payload, cur_sig, length, true); }

static void exec_dsl(const char* const script);

/** Compare compare_length of total_length bytes on an active talker against payload[] and exact final EOI. */
static void recv_body_check(const unsigned int total_length, const unsigned int compare_length,
                            const unsigned char byte_err) {
    drive_bad_offset = total_length;
    if (!drive_recv_check(compare_length)) {
        byte_index = drive_bad_offset;
        fail(drive_bad_eoi
                 ? ((byte_err >= DT_ERR_BP_BYTE && byte_err <= DT_ERR_RAW_BYTE) ? (unsigned char)(byte_err + 1u)
                                                                                : DT_ERR_READ_EOI)
                 : byte_err,
             drive_bad_expected, drive_bad_actual);
    }
}

/** Receive length bytes on channel, verifying every byte against payload[] and exact final-byte EOI. */
static void recv_and_verify(const unsigned char channel, const unsigned int length, const unsigned char byte_err) {
    POKE(PET_DEVICE, cur_dev);
    drive_talk();
    drive_talk_secondary((unsigned char)(SECONDARY_DATA_MASK | channel));
    recv_body_check(length, length, byte_err);
    drive_untalk();
}

/** Receive and verify length bytes on FILE_CHANNEL (SA 2) of cur_dev. */
static void recv_ch2(const unsigned int length, const unsigned char byte_err) {
    recv_and_verify(FILE_CHANNEL, length, byte_err);
}

/** Build "[@]<cur_drv>:<name>,<type>,<mode>" in cmd_buf and send OPEN on channel 2. */
static void open_typed_file(const char* const name, const char type, const char mode, const bool replace) {
    out_buf = cmd_buf;
    out_pos = 0u;
    if (replace) {
        put_out('@');
    }
    put_out((unsigned char)('0' + cur_drv));
    put_out(':');
    if (name == 0) {
        put_slot_name(cur_idx, fmt_char);
    } else {
        put_str_name(name);
    }
    put_out(',');
    put_out((unsigned char)type);
    put_out(',');
    put_out((unsigned char)mode);
    put_out(0u);
    cur_sa = FILE_CHANNEL;
    open_sa(cmd_buf);
    st_ok();
}

/** Open a typed ordinary file on cur_slot, stream payload[0..length-1], and verify close status. */
static void write_typed_cur(const char* const name, const char type, const char mode, const unsigned int length,
                            const bool replace) {
    open_typed_file(name, type, mode, replace);
    listen_payload(FILE_CHANNEL, length);
    close_ch2_ok();
}

/** Write a new SEQ file on cur_slot from payload[0..length-1]. */
static void write_seq_cur(const char* const name, const unsigned int length) {
    write_typed_cur(name, 'S', 'W', length, false);
}

/** Read a typed ordinary file on cur_slot, verifying length bytes against payload[] and EOI. */
static void read_typed_cur(const char* const name, const char type, const unsigned int length,
                           const unsigned char byte_err) {
    open_typed_file(name, type, 'R', false);
    recv_ch2(length, byte_err);
    close_ch2_ok();
}

/** Read and verify a SEQ file of length bytes on cur_slot. */
static void read_seq_cur(const char* const name, const unsigned int length, const unsigned char byte_err) {
    read_typed_cur(name, 'S', length, byte_err);
}

/** Read and verify a 16-byte SEQ smoke file on cur_slot. */
static void read_seq_16(const char* const name, const unsigned char byte_err) {
    read_seq_cur(name, SMOKE_PAYLOAD_SIZE, byte_err);
}

/** Verify cur_slot's 16-byte SEQ or binary-header smoke file from its deterministic signature. */
static void verify_cur_smoke_file(const char prefix, const char type, const unsigned char byte_err) {
    fmt_char = prefix;
    drive_fill_payload(payload, cur_sig, SMOKE_PAYLOAD_SIZE, type != 'S');
    read_typed_cur(0, type, SMOKE_PAYLOAD_SIZE, byte_err);
}

/** Read slot_idx's retained 'R...' smoke file and verify its unique signature. */
static void check_isolation_idx(const unsigned char slot_idx, const unsigned char phase) {
    begin_idx(phase, slot_idx);
    verify_cur_smoke_file('R', 'S', DT_ERR_ISO_READBACK);
    complete_test();
}

/** Compare 2..3 concatenated SEQ or mixed PRG/SEQ segments on pair_idx + 1 (mode 0=SEQ, 1=MIX, 2=PMIX). */
static void check_concat(const char* const name, const unsigned char segments, const unsigned char mode) {
    unsigned char seg;

    use_idx((unsigned char)(pair_idx + 1u));
    for (seg = 0; seg < segments; ++seg) {
        const bool prog = mode != 0u && ((seg == 0u ? 1u : 0u) == (mode == 2u ? 1u : 0u));
        const unsigned char src = mode == 0u ? (seg & 1u) : (prog ? 1u : 0u);
        drive_fill_payload(&payload[(unsigned char)(seg * SMOKE_PAYLOAD_SIZE)],
                           dt_slot_sigs[(unsigned char)(pair_idx + src)], SMOKE_PAYLOAD_SIZE, prog);
    }
    read_typed_cur(name, mode == 2u ? 'P' : 'S', (unsigned int)segments * SMOKE_PAYLOAD_SIZE,
                   mode == 0u ? DT_ERR_CONCAT_READBACK : DT_ERR_MIXED_READBACK);
}

/** Write a 16-byte binary-header PRG or USR smoke file on cur_slot. */
static void write_smoke_cur(const char type) {
    fmt_char = type;
    fill_cur_bin(SMOKE_PAYLOAD_SIZE);
    write_typed_cur(0, type, 'W', SMOKE_PAYLOAD_SIZE, false);
}

/** Check PRG and USR file streams on cur_slot without invoking the PET's LOAD parser. */
static void test_file_types(void) {
    unsigned char idx;

    for (idx = 0; idx < 2u; ++idx) {
        const char type = idx == 0u ? 'P' : 'U';
        begin_phase(idx == 0u ? DT_PHASE_PRG_STREAM : DT_PHASE_USR_STREAM);
        write_smoke_cur(type);
        verify_cur_smoke_file(type, type, DT_ERR_FILE_READBACK);
        complete_test();
    }
}

/** Write and read a counted direct block and exercise B-P cursor repositioning on cur_slot. */
static void smoke_block(void) {
    begin_phase(DT_PHASE_DIRECT_BLOCK);
    payload[0] = 0x00;
    payload[1] = PETSCII_CR;
    payload[2] = 0xffu;
    payload[3] = cur_sig;
    exec_dsl("D\nL4\n=B-W:2,%d,1,0\n=B-R:2,%d,1,0\n=%m2,2\n");

    payload_offset = 1u;
    recv_ch2(BLOCK_SMOKE_SIZE - 1u, DT_ERR_BP_BYTE);

    cmd_ok("B-R:2,%d,1,0");
    recv_ch2(BLOCK_SMOKE_SIZE, DT_ERR_BLK_BYTE);
    close_ch2_ok();
    complete_test();
}

/** Open named REL file on cur_slot channel 2 with optional raw binary record_size (0 = omit ',L,<size>'). */
static void open_rel_raw(const char* const name, const unsigned char record_size) {
    unsigned char i = 0;
    POKE(PET_DEVICE, cur_dev);
    drive_listen();
    drive_secondary((unsigned char)(SECONDARY_OPEN_MASK | FILE_CHANNEL));
    drive_ciout((unsigned char)('0' + cur_drv));
    drive_ciout(':');
    while (name[i] != '\0') {
        drive_ciout(dos_text((unsigned char)name[i++]));
    }
    if (record_size != 0u) {
        drive_ciout(',');
        drive_ciout(DOS_CH('L'));
        drive_ciout(',');
        drive_ciout(record_size);
    }
    drive_unlisten();
}

/** Open a named REL file on cur_slot channel 2 and verify 00, OK. */
static void open_rel_named(const char* const name, const unsigned char record_size) {
    open_rel_raw(name, record_size);
    st_ok();
}

/** Open cur_slot's named relative file, optionally specifying its binary record size on creation. */
static void open_rel(const char prefix, const unsigned char record_size, const bool create) {
    out_buf = cmd_buf;
    out_pos = 0u;
    put_slot_name(cur_idx, prefix);
    put_out(0u);
    open_rel_named(cmd_buf, create ? record_size : 0u);
}

#define close_rel() close_ch2_ok()

/** Send a 2..5 byte binary RECORD ('P') packet on cur_dev's SA 15 without disturbing payload[]. */
static void send_p_pkt(const unsigned char ch, const unsigned int rec, const unsigned char off,
                       const unsigned char len) {
    unsigned char i;
    cmd_buf[0] = DOS_CH('P');
    cmd_buf[1] = (char)ch;
    cmd_buf[2] = (char)rec;
    cmd_buf[3] = (char)(rec >> 8);
    cmd_buf[4] = (char)off;
    POKE(PET_DEVICE, cur_dev);
    drive_listen();
    drive_secondary(COMMAND_SECONDARY);
    for (i = 0; i < len; ++i) {
        drive_ciout((unsigned char)cmd_buf[i]);
    }
    drive_unlisten();
}

/** Position cur_slot's relative channel with the 5-byte binary RECORD ('P') command. */
static void position_rel(const unsigned int record_number, const unsigned char offset) {
    send_p_pkt(FILE_CHANNEL, record_number, offset, 5u);
}

/** Position cur_slot's relative channel 2 to byte offset 1 of record_number. */
static void pos_rel1(const unsigned int record_number) { position_rel(record_number, 1u); }

/** Position to record_number offset 1 on cur_slot and compare length bytes against payload[]. */
static void compare_rel(const unsigned int record_number, const unsigned char length) {
    pos_rel1(record_number);
    st_ok();
    recv_ch2(length, DT_ERR_REL_READBACK);
    st_ok();
}

/** Verify native missing-record status 50 at both POSITION and actual GET on cur_slot. */
static void check_rel_missing_record(const unsigned char phase, const unsigned int record_number) {
    begin_phase(phase);
    pos_rel1(record_number);
    st_code(50u);
    payload[0] = PETSCII_CR;
    recv_ch2(1u, DT_ERR_REL_MISS_BYTE);
    st_code(50u);
    complete_test();
}

/** Position and compare a single byte and its EOI state on an open REL file. */
static void check_rel_byte_at(const unsigned int record_number, const unsigned char offset,
                              const unsigned char expected, const bool expect_eoi) {
    unsigned char actual;

    position_rel(record_number, offset);
    st_ok();
    byte_index = 0;
    actual = read_ch_byte(FILE_CHANNEL);
    if (actual != expected) {
        fail(DT_ERR_REL_POS_BYTE, expected, actual);
    }
    if (((status & STATUS_EOI) != 0 ? 1u : 0u) != (expect_eoi ? 1u : 0u)) {
        fail(DT_ERR_REL_POS_EOI, expect_eoi ? 1u : 0u, (status & STATUS_EOI) != 0 ? 1u : 0u);
    }
}

/** Execute one relative record creation/readback descriptor and optional boundary sub-checks on cur_slot. */
static void run_rel_case(const rel_case_t* const spec) {
    const unsigned char rs = spec->record_size;
    const unsigned char flags = spec->flags;
    const char pfx = spec->prefix;

    begin_phase(spec->phase);
    current_length = rs;
    open_rel(pfx, rs, true);
    fill_cur_bin(rs);
    send_ch2(rs);

    if ((flags & REL_FLAG_OVERFLOW_WRITE) != 0) {
        st_code(51u);
        close_rel();
        complete_test();
        return;
    }

    st_ok();
    close_rel();
    open_rel(pfx, rs, false);
    compare_rel(1u, rs);
    if ((flags & REL_FLAG_BOUNDARY_EXTRAS) == 0) {
        close_rel();
        complete_test();
        return;
    }
    complete_test();

    begin_phase(DT_PHASE_REL_LAST_OFF);
    check_rel_byte_at(1u, rs, payload[rs - 1u], true);
    complete_test();

    begin_phase(DT_PHASE_REL_ZERO_ALIAS);
    check_rel_byte_at(0u, 1u, payload[0], false);
    check_rel_byte_at(1u, 0u, payload[0], false);
    complete_test();

    check_rel_missing_record(DT_PHASE_REL_MISSING, 2u);
    check_rel_missing_record(DT_PHASE_REL_HIGH_BYTE, 257u);

    begin_phase(DT_PHASE_REL_POS_OVF);
    position_rel(1u, (unsigned char)(rs + 1u));
    st_code(51u);
    close_rel();
    complete_test();
}

/** Copy saved_sec[0..255] into payload[0..255]. */
static void copy_saved_to_payload(void) {
    unsigned char i = 0;
    do {
        payload[i] = saved_sec[i];
    } while (++i != 0u);
}

/** Fill payload[0..255] with val using an 8-bit page loop. */
static void fill_payload_sec(const unsigned char val) {
    unsigned char i = 0;
    do {
        payload[i] = val;
    } while (++i != 0u);
}

/** Clear payload[0..255] to zeros before constructing synthetic BAM or directory pages. */
static void zero_payload_sec(void) { fill_payload_sec(0u); }

/** Copy count bytes from src[] into payload[dst_off..]. */
static void copy_to_payload(const unsigned char dst_off, const unsigned char* const src, const unsigned char count) {
    unsigned char i;
    for (i = 0; i < count; ++i) {
        payload[(unsigned char)(dst_off + i)] = src[i];
    }
}

/** Grow a short record across sectors, then verify padding, empty records, and persistence on cur_slot. */
static void test_rel_growth(void) {
    static const unsigned char leading[] = {0, 0, PETSCII_CR, 0xffu, 0x55u, 0x7eu};
    static const unsigned char tail[] = {0, PETSCII_CR, 0xffu, 0x55u, 0xaau, 0x5au, 0x7eu};

    begin_phase(DT_PHASE_REL_GROW_SETUP);
    open_rel('G', REL_ODD_BOUNDARY_SIZE, true);
    payload[0] = cur_sig;
    payload[1] = 0;
    payload[2] = PETSCII_CR;
    exec_dsl("L3\n=\n");
    complete_test();

    check_rel_missing_record(DT_PHASE_REL_GROW_MISS, 2u);

    begin_phase(DT_PHASE_REL_OFF_GROW);
    position_rel(2u, REL_CROSS_OFFSET);
    st_code(50u);
    copy_to_payload(0u, leading, sizeof(leading));
    payload[0] = cur_sig;
    exec_dsl("L6\n=\np2?6\n+\n");

    position_rel(2u, REL_CROSS_OFFSET);
    st_ok();
    copy_to_payload(0u, tail, sizeof(tail));
    exec_dsl("L7\n=\nC=\n");
    open_rel('G', REL_ODD_BOUNDARY_SIZE, false);
    zero_payload_sec();
    copy_to_payload(0u, leading, sizeof(leading));
    payload[0] = cur_sig;
    copy_to_payload(REL_CROSS_OFFSET - 1u, tail, sizeof(tail));
    exec_dsl("p2?129\n");
    payload[0] = cur_sig;
    payload[1] = 0;
    payload[2] = PETSCII_CR;
    exec_dsl("p1?3\n");
    payload[0] = 0xffu;
    exec_dsl("p3?1\n");
    complete_test();

    check_rel_missing_record(DT_PHASE_REL_NEXT_MISS, 4u);
    close_rel();
}

/** Extend the 254-byte 'T...' REL file past the first side-sector pointer table (120 sectors). */
static void test_rel_side_boundary(void) {
    begin_phase(DT_PHASE_REL_SIDE_OPEN);
    open_rel('T', REL_SECTOR_DATA_SIZE, false);
    complete_test();

    check_rel_missing_record(DT_PHASE_REL_SIDE_MISS, REL_SIDE_DATA_SECTORS + 1u);

    begin_phase(DT_PHASE_REL_SIDE_GROW);
    payload[0] = cur_sig;
    payload[1] = 0x7eu;
    exec_dsl("p121!50\nT1\nL2\n=\nC=\nT0\n+\n");

    open_rel('T', REL_SECTOR_DATA_SIZE, false);
    exec_dsl("p121?2\n");
    payload[0] = 0xffu;
    exec_dsl("p120?1\n");
    fill_cur_bin(REL_SECTOR_DATA_SIZE);
    exec_dsl("p1?254\n");
    complete_test();

    check_rel_missing_record(DT_PHASE_REL_SIDE_NEXT, REL_SIDE_DATA_SECTORS + 2u);
    close_rel();
}

static void verify_dir_req(const char* const req);
static const char* dir_single_name;
static bool dir_dual;
static unsigned char dir_start_drv;
static unsigned char dir_first_item;
static unsigned char dir_step;
static unsigned char dir_entries;
static unsigned char dir_total_files;
static unsigned char dir_rel_extra;

/** Check the complete BASIC directory stream before or after creating one smoke file on cur_slot. */
static void check_smoke_directory(bool populated) {
    begin_phase(populated ? DT_PHASE_POP_DIR : DT_PHASE_EMPTY_DIR);
    pair_idx = (unsigned char)(cur_idx & 0xfeu);
    dir_dual = false;
    dir_start_drv = cur_drv;
    dir_first_item = 0u;
    dir_step = 1u;
    dir_entries = populated ? 1u : 0u;
    dir_total_files = dir_entries;
    dir_rel_extra = 0u;
    dir_single_name = populated ? cur_name : 0;
    verify_dir_req(cur_drv ? "$1" : "$0");
    dir_single_name = 0;
    complete_test();
}

/** Read a 256-byte raw sector on cur_slot via U1 and verify expected_length prefix bytes against payload[]. */
static void check_raw_sector(const unsigned char track, const unsigned char sector,
                             const unsigned int expected_length) {
    current_track = track;
    current_sector = sector;
    open_direct_checked();
    cmd_ok("U1:2,%d,%t,%s");
    drive_talk();
    drive_talk_secondary(SECONDARY_DATA_MASK | FILE_CHANNEL);
    recv_body_check(RAW_SECTOR_SIZE, expected_length, DT_ERR_SEC_BYTE);
    drive_untalk();
    close_ch2_ok();
}

/** Read and verify all 256 bytes of (track, sector) on cur_slot against payload[0..255]. */
static void check_raw_256(const unsigned char track, const unsigned char sector) {
    check_raw_sector(track, sector, RAW_SECTOR_SIZE);
}

/** Compare the 4040 BAM at 18/0 on cur_slot after format or after closing the first smoke file. */
static void check_4040_bam(const bool populated) {
    static const unsigned char z40_end[] = {17u, 24u, 30u, 35u};
    static const unsigned char z40_sec[] = {21u, 19u, 18u, 17u};
    static const unsigned char z40_hi[] = {0x1fu, 0x07u, 0x03u, 0x01u};
    unsigned char offset = 4u;
    unsigned char track;
    unsigned char i;

    begin_phase(populated ? DT_PHASE_FILE_BAM : DT_PHASE_FORMAT_BAM);
    zero_payload_sec();
    payload[0] = DOS4040_BAM_TRACK;
    payload[1] = 1u;
    payload[2] = DOS_CH('A');
    for (track = 1u; track <= DT_DOS4040_TRACKS; ++track) {
        unsigned char z = 0;
        while (track > z40_end[z]) {
            ++z;
        }
        payload[offset] = z40_sec[z];
        payload[(unsigned char)(offset + 1u)] = 0xffu;
        payload[(unsigned char)(offset + 2u)] = 0xffu;
        payload[(unsigned char)(offset + 3u)] = z40_hi[z];
        offset = (unsigned char)(offset + 4u);
    }

    payload[DOS4040_BAM_TRACK * 4u] -= 2u;
    payload[DOS4040_BAM_TRACK * 4u + 1u] = 0xfcu;
    if (populated) {
        --payload[DOS4040_FIRST_FILE_TRACK * 4u];
        payload[DOS4040_FIRST_FILE_TRACK * 4u + 1u] = 0xfeu;
    }

    for (i = 0; i < DOS4040_BAM_NAME_SIZE; ++i) {
        payload[(unsigned char)(DOS4040_BAM_NAME_OFFSET + i)] = PETSCII_SHIFT_SPACE;
    }
    for (i = 0; cur_name[i] != '\0'; ++i) {
        payload[(unsigned char)(DOS4040_BAM_NAME_OFFSET + i)] = dos_text((unsigned char)cur_name[i]);
    }
    payload[DOS4040_BAM_NAME_OFFSET + 18u] = dos_text((unsigned char)cur_id0);
    payload[DOS4040_BAM_NAME_OFFSET + 19u] = (unsigned char)('0' + cur_drv);
    payload[DOS4040_BAM_NAME_OFFSET + 21u] = '2';
    payload[DOS4040_BAM_NAME_OFFSET + 22u] = DOS_CH('A');

    check_raw_sector(DOS4040_BAM_TRACK, 0u,
                     (populated && cur_drv == 0u) ? DOS4040_BAM_NAMBUF_OFFSET : RAW_SECTOR_SIZE);
    complete_test();
}

/** Check formatted 8050/8250 BAM parts or the affected BAM part on cur_slot after the first file. */
static void check_8050_bam(const bool populated) {
    static const unsigned char z_end[] = {39u, 53u, 64u, 77u};
    static const unsigned char z_sec[] = {29u, 27u, 25u, 23u};
    static const unsigned char z_hi[] = {0x1fu, 0x07u, 0x01u, 0x00u};
    const unsigned char parts = cur_geom_ptr->bam_parts;
    const unsigned char pages = populated ? 1u : parts;
    unsigned char first = 1u;
    unsigned char bam_sec = 0u;
    unsigned char page;

    begin_phase(populated ? DT_PHASE_FILE_BAM : DT_PHASE_FORMAT_BAM);
    for (page = 0; page < pages; ++page) {
        unsigned char limit = (unsigned char)(first + DOS8050_BAM_TRACKS_PER_SECTOR);
        unsigned char offset = DOS8050_BAM_ENTRY_OFFSET;
        unsigned char track;

        if (limit > cur_geom_ptr->track_limit) {
            limit = cur_geom_ptr->track_limit;
        }

        zero_payload_sec();
        payload[0] = page + 1u == parts ? DOS8050_DIRECTORY_TRACK : DOS8050_BAM_TRACK;
        payload[1] = page + 1u == parts ? 1u : (unsigned char)(bam_sec + DOS8050_BAM_INTERLEAVE);
        payload[2] = DOS_CH('C');
        payload[4] = first;
        payload[5] = limit;

        for (track = first; track < limit; ++track) {
            const unsigned char side_track =
                track > DOS8050_TRACKS_PER_SIDE ? (unsigned char)(track - DOS8050_TRACKS_PER_SIDE) : track;
            unsigned char z = 0;
            while (side_track > z_end[z]) {
                ++z;
            }
            payload[offset] = z_sec[z];
            payload[(unsigned char)(offset + 1u)] = 0xffu;
            payload[(unsigned char)(offset + 2u)] = 0xffu;
            payload[(unsigned char)(offset + 3u)] = z == 3u ? 0x7fu : 0xffu;
            payload[(unsigned char)(offset + 4u)] = z_hi[z];
            offset = (unsigned char)(offset + 5u);
        }

        if (page == 0) {
            if (cur_geom == DT_GEOM_D82) {
                payload[DOS8050_BAM_ENTRY_OFFSET + (DOS8050_BAM_TRACK - 1u) * 5u] -= 4u;
                payload[DOS8050_BAM_ENTRY_OFFSET + (DOS8050_BAM_TRACK - 1u) * 5u + 1u] = 0xb6u;
                payload[DOS8050_BAM_ENTRY_OFFSET + (DOS8050_BAM_TRACK - 1u) * 5u + 2u] = 0xfdu;
            } else {
                payload[DOS8050_BAM_ENTRY_OFFSET + (DOS8050_BAM_TRACK - 1u) * 5u] -= 2u;
                payload[DOS8050_BAM_ENTRY_OFFSET + (DOS8050_BAM_TRACK - 1u) * 5u + 1u] = 0xf6u;
            }
            if (populated) {
                --payload[DOS8050_BAM_ENTRY_OFFSET + (DOS8050_BAM_TRACK - 1u) * 5u];
                payload[DOS8050_BAM_ENTRY_OFFSET + (DOS8050_BAM_TRACK - 1u) * 5u + 1u] &=
                    (unsigned char)~(1u << DOS8050_FIRST_FILE_SECTOR);
            }
            payload[DOS8050_BAM_ENTRY_OFFSET + (DOS8050_DIRECTORY_TRACK - 1u) * 5u] -= 2u;
            payload[DOS8050_BAM_ENTRY_OFFSET + (DOS8050_DIRECTORY_TRACK - 1u) * 5u + 1u] = 0xfcu;
        }
        check_raw_256(DOS8050_BAM_TRACK, bam_sec);
        first = (unsigned char)(first + DOS8050_BAM_TRACKS_PER_SECTOR);
        bam_sec = (unsigned char)(bam_sec + DOS8050_BAM_INTERLEAVE);
    }
    complete_test();
}

/** Dispatch format or populated BAM verification for cur_slot's drive family. */
static void check_slot_bam(bool populated) {
    if (cur_d80) {
        check_8050_bam(populated);
    } else {
        check_4040_bam(populated);
    }
}

/** Check the native link bytes (0, last_index) and payload of the first file's allocated sector. */
static void smoke_file_sector(void) {
    begin_phase(DT_PHASE_FIRST_SECTOR);
    payload[0] = 0;
    payload[1] = SMOKE_PAYLOAD_SIZE + 1u;
    drive_fill_payload(payload + 2u, cur_sig, SMOKE_PAYLOAD_SIZE, false);
    check_raw_sector(cur_d80 ? DOS8050_BAM_TRACK : DOS4040_FIRST_FILE_TRACK, cur_d80 ? DOS8050_FIRST_FILE_SECTOR : 0u,
                     SMOKE_PAYLOAD_SIZE + 2u);
    complete_test();
}

/** Run all 17 single-drive smoke checks against cur_slot. */
static void smoke_slot(void) {
    static const rel_case_t smoke_rel = {DT_PHASE_REL_SMOKE, 'Q', REL_RECORD_SIZE, 0u};

    check_smoke_directory(false);
    check_slot_bam(false);
    begin_phase(DT_PHASE_SMOKE_FILE);
    exec_dsl("w%n\nRS,16:%n\n=\n");
    complete_test();
    check_smoke_directory(true);
    check_slot_bam(true);
    smoke_file_sector();
    begin_phase(DT_PHASE_RENAME);
    exec_dsl(
        "=R%d:%r=%n\n+\n=C%d:%c=%r\nKCS,7\n+\n!63 R%d:%c=%r\n+\n!C%d:%c=%r\nKRS,9\nKCS,10\n+\n"
        "#1,1 S%d:%c\n+\n!62 R%d:%c=%c\n=\n+\n!31 X\n");
    complete_test();
    smoke_block();
    run_rel_case(&smoke_rel);
    test_file_types();
}

/** Generate a 256-byte sector signature for cur_slot with hoisted track/sector weights. */
static void fill_raw_block_payload(unsigned char track, unsigned char sector) {
    unsigned char t_acc = 0;
    unsigned char s_acc = 0;
    unsigned char i;

    for (i = 0; i < track; ++i) {
        t_acc = (unsigned char)(t_acc + TRACK_WEIGHT);
    }
    for (i = 0; i < sector; ++i) {
        s_acc = (unsigned char)(s_acc + SECTOR_WEIGHT);
    }
    drive_fill_payload(payload, (unsigned char)(cur_sig + t_acc + s_acc), RAW_SECTOR_SIZE, true);
    payload[3] = track;
    payload[4] = sector;
}

/** Write 256 bytes of payload[] to (current_track, current_sector) via U2 or UB on an open '#' channel 2. */
static void u2_work(const bool alias) {
    cmd_send("B-P:2,0");
    st_lstdrv_ok();
    send_ch2(RAW_SECTOR_SIZE);
    fmt_char = alias ? 'B' : '2';
    cmd_ok("U%k:2,%d,%t,%s");
}

/** Write payload[0..255] to (current_track, current_sector) via U2 on an open '#' channel 2. */
static void u2_from_payload(void) { u2_work(false); }

/** Round-trip an unused sector on cur_slot through either numeric (U2/U1) or alphabetic (UB/UA) commands. */
static void raw_block_at(const bool alias, const unsigned char track, const unsigned char sector) {
    current_track = track;
    current_sector = sector;
    fill_raw_block_payload(track, sector);
    open_direct_checked();
    u2_work(alias);
    fmt_char = alias ? 'A' : '1';
    cmd_ok("U%k:2,%d,%t,%s");
    recv_ch2(RAW_SECTOR_SIZE, DT_ERR_RAW_BYTE);
    close_ch2_ok();
}

/** Copy a retained smoke file in both directions between pair_idx's drives. */
static void test_cross_copy(void) {
    unsigned char direction;

    for (direction = 0; direction < DT_DRIVES_PER_DEVICE; ++direction) {
        const unsigned char src_idx = (unsigned char)(pair_idx + direction);
        begin_idx(DT_PHASE_CROSS_COPY, (unsigned char)(pair_idx + (direction ^ 1u)));
        cmd_ok(direction == 0 ? "C1:CPY1=0:%0" : "C0:CPY0=1:%1");
        drive_fill_payload(payload, dt_slot_sigs[src_idx], SMOKE_PAYLOAD_SIZE, false);
        format_name("CPY%d");
        read_seq_16(dir_name_buf, DT_ERR_COPY_READBACK);
        use_idx(src_idx);
        verify_cur_smoke_file('R', 'S', DT_ERR_COPY_SOURCE);
        complete_test();
    }
}

/** Check one ordinary-file type on cur_slot at the selected sector boundary, including 0/1-byte EOF quirk. */
static void test_file_boundary(const unsigned char length_index, const char type) {
    unsigned int length = dt_boundary_lengths[length_index];

    dir_name_buf[0] = type == 'S' ? 'B' : type;
    dir_name_buf[1] = (char)('0' + length_index);
    dir_name_buf[2] = '\0';
    begin_phase(type == 'S' ? DT_PHASE_SEQ_BOUNDARY : type == 'P' ? DT_PHASE_PRG_BOUNDARY : DT_PHASE_USR_BOUNDARY);
    current_length = length;

    fill_cur(length);
    write_typed_cur(dir_name_buf, type, 'W', length, false);

    if (length <= 1u) {
        if (length == 0) {
            payload[0] = PETSCII_CR;
        }
        payload[1] = 0;
        payload[2] = 2u;
        payload[3] = payload[0];
        length = 4u;
    }
    read_typed_cur(dir_name_buf, type, length, DT_ERR_BND_READBACK);
    complete_test();
}

/** Append two bytes across a sector boundary and replace the file on cur_slot. */
static void test_append_and_replace(void) {
    unsigned char step_acc = 0;
    unsigned char i;

    begin_phase(DT_PHASE_SEQ_APPEND);
    payload[0] = 0x00;
    payload[1] = 0xffu;
    exec_dsl("WSA,2:B0\nF00,253\n");
    current_length = 255u;
    payload[253] = 0x00;
    payload[254] = 0xffu;
    read_seq_cur("B0", 255u, DT_ERR_APP_READBACK);

    exec_dsl("+\n");
    for (i = 0; i < SMOKE_PAYLOAD_SIZE; ++i) {
        payload[i] = (unsigned char)(cur_sig ^ step_acc);
        step_acc = (unsigned char)(step_acc + REPLACE_STEP);
    }
    payload[0] = 0;
    payload[1] = PETSCII_CR;
    payload[2] = 0xffu;
    exec_dsl("WSW,16:@B0\n");
    current_length = SMOKE_PAYLOAD_SIZE;
    read_seq_16("B0", DT_ERR_RPL_READBACK);
    complete_test();
}

/** Quick NEW keeps the disk ID and free-sector data while replacing directory and BAM metadata. */
static void test_quick_format(void) {
    begin_phase(DT_PHASE_QUICK_FORMAT);
    raw_block_at(true, 1u, 3u);
    exec_dsl("Q\n");
    complete_test();

    check_smoke_directory(false);
    check_slot_bam(false);

    begin_phase(DT_PHASE_QUICK_RET);
    fill_raw_block_payload(1u, 3u);
    check_raw_256(1u, 3u);
    complete_test();
}

/** Seed every ROM-defined geometry zone boundary on cur_slot, then reread all seeded sectors. */
static void test_geometry_boundaries(void) {
    unsigned char phase;
    unsigned char idx;

    for (phase = 0; phase < 2u; ++phase) {
        for (idx = 0; idx < cur_geom_ptr->zone_count; ++idx) {
            unsigned char track = cur_geom_ptr->zones[idx][0];
            unsigned char sector = cur_geom_ptr->zones[idx][1];
            if (phase == 0) {
                begin_phase(DT_PHASE_GEOM_WRITE);
                raw_block_at(false, track, sector);
            } else {
                begin_phase(DT_PHASE_GEOM_RET);
                fill_raw_block_payload(track, sector);
                check_raw_256(track, sector);
            }
            complete_test();
        }
    }
}

/** Duplicate in both directions on pair_idx and verify free-sector copy plus source retention. */
static void test_duplicate_pair(void) {
    unsigned char direction;

    for (direction = 0; direction < DT_DRIVES_PER_DEVICE; ++direction) {
        unsigned char src_idx = (unsigned char)(pair_idx + direction);
        unsigned char tgt_idx = (unsigned char)(pair_idx + (direction ^ 1u));

        begin_idx(DT_PHASE_DUP_SEED, src_idx);
        raw_block_at(false, 1u, 2u);
        complete_test();

        begin_idx(DT_PHASE_DUP_DISK, tgt_idx);
        drive_long_timeout(1);
        cmd_ok(direction == 0 ? "D1=0" : "D0=1");
        drive_long_timeout(0);
        complete_test();

        use_idx(src_idx);
        fill_raw_block_payload(1u, 2u);
        begin_idx(DT_PHASE_DUP_TARGET, tgt_idx);
        check_raw_256(1u, 2u);
        complete_test();

        begin_idx(DT_PHASE_DUP_SOURCE, src_idx);
        check_raw_256(1u, 2u);
        complete_test();
    }
}

/** ASCHEX parameter test row pairing a B-P/BUFFER-P command with its resolved byte offset. */
typedef struct {
    const char* cmd;
    unsigned char offset;
} aschex_case_t;

/** Space/cursor-right delimiters, omitted offset, low-byte/3-digit wrap, and retained TEMP+2 hundreds. */
static const aschex_case_t aschex_cases[] = {
    {"BUFFER-P:2,0", 0u},
    {"B-P:2 5", 5u},
    {"B-P:2\x1d" "5", 5u},
    {"B-P:2", 0u},
    {"BUFFER-P:258,1255", 255u},
    {"B-P:2,A", 0u},
    {"B-P:258,A", 200u},
};

/** Seed cur_slot's standard 16-byte 'R...' and 512-byte 'L...' SEQ fixtures. */
static void seed_cur_fixtures(void) {
    fmt_char = 'R';
    fill_cur(SMOKE_PAYLOAD_SIZE);
    write_seq_cur(0, SMOKE_PAYLOAD_SIZE);
    fmt_char = 'L';
    fill_cur(LONG_PAYLOAD_SIZE);
    write_seq_cur(0, LONG_PAYLOAD_SIZE);
}

/** Read (current_track, current_sector) into saved_sec[] using an already-open '#' channel 2. */
static void u1_to_saved(void) {
    cmd_ok("U1:2,%d,%t,%s");
    POKE(PET_DEVICE, cur_dev);
    drive_talk();
    drive_talk_secondary(SECONDARY_DATA_MASK | FILE_CHANNEL);
    if (!drive_recv_256()) {
        fail(DT_ERR_SEC_EOI, 1u, 0u);
    }
    drive_untalk();
}

/** Receive count prefix bytes on an already-talking channel matching payload[0..count-1] with EOI clear. */
static void recv_prefix_body(const unsigned int start, const unsigned int limit, const unsigned char err_id) {
    for (byte_index = start; byte_index < limit; ++byte_index) {
        unsigned char got;
        POKE(PET_STATUS, 0);
        got = drive_acptr();
        if (got != payload[byte_index] || (PEEK(PET_STATUS) & STATUS_EOI) != 0) {
            fail(got != payload[byte_index] ? err_id : DT_ERR_READ_EOI, payload[byte_index], got);
        }
    }
}

/** Receive count prefix bytes on channel matching payload[0..count-1] with EOI remaining clear. */
static void recv_prefix_no_eoi(const unsigned char channel, const unsigned int count, const unsigned char err_id) {
    POKE(PET_DEVICE, cur_dev);
    drive_talk();
    drive_talk_secondary((unsigned char)(SECONDARY_DATA_MASK | channel));
    recv_prefix_body(0u, count, err_id);
    drive_untalk();
}

/** Fill payload[0..255] with i ^ mask using an 8-bit index loop. */
static void fill_xor_256(const unsigned char mask) {
    unsigned char i = 0;
    do {
        payload[i] = (unsigned char)(i ^ mask);
    } while (++i != 0u);
}

/** Require saved_sec[idx] == expected, reporting idx as byte_index on mismatch. */
static void require_saved_eq(const unsigned char idx, const unsigned char expected) {
    if (saved_sec[idx] != expected) {
        byte_index = idx;
        fail_sec(expected, saved_sec[idx]);
    }
}

static const char* dsl_p;

/** Consume one byte from *dsl_p via a single shared helper to avoid inline 16-bit post-increments. */
static unsigned char next_dsl(void) {
    const unsigned char c = (unsigned char)*dsl_p;
    ++dsl_p;
    return c;
}

/** Parse an unsigned 16-bit decimal integer at *dsl_p without 6502 16-bit multiply library calls. */
static unsigned int dsl_dec(void) {
    unsigned int v = 0;
    while (*dsl_p >= '0' && *dsl_p <= '9') {
        const unsigned int v2 = v << 1;
        v = (v2 << 2) + v2 + (unsigned char)(next_dsl() - '0');
    }
    return v;
}

/** Parse two uppercase/numeric hex digits at *dsl_p. */
static unsigned char dsl_hex2(void) {
    unsigned char i;
    unsigned char v = 0;
    for (i = 0; i < 2u; ++i) {
        const unsigned char c = next_dsl();
        v = (unsigned char)((v << 4) | (c <= '9' ? (c - '0') : (c - (unsigned char)'A' + 10u)));
    }
    return v;
}

/** Execute a newline-delimited declarative DOS/IEEE test script against pair_idx/cur_slot. */
static void exec_dsl(const char* const script) {
    unsigned char step_no = 0;
    unsigned char sticky_err = 30u;

    dsl_p = script;
    while (*dsl_p != '\0') {
        char op = (char)next_dsl();
        unsigned char a;
        unsigned char b;
        unsigned int len;
        bool peer_drv = false;

        current_length = ++step_no;
        if (op == '\n') {
            continue;
        }
        if (op == '0' || op == '1') {
            use_idx((unsigned char)(pair_idx + (unsigned char)(op - '0')));
        } else if (op == '+') {
            complete_test();
            begin_phase((unsigned char)(current_phase + 1u));
        } else if (op == 'K') {
            char kpfx = (char)next_dsl();
            char ktyp = (char)next_dsl();
            ++dsl_p;
            verify_cur_smoke_file(kpfx, ktyp, (unsigned char)dsl_dec());
        } else if (op == 'T') {
            drive_long_timeout((unsigned char)(next_dsl() - '0'));
        } else if (op == 'Q') {
            drive_long_timeout(1);
            cmd_ok("N%d:%n");
            drive_long_timeout(0);
        } else if (op == 'Z') {
            seed_cur_fixtures();
        } else if (op == 'D') {
            open_direct_checked();
        } else if (op == 'U') {
            u1_to_saved();
        } else if (op == 'P') {
            u2_from_payload();
        } else if (op == 'G') {
            a = (unsigned char)dsl_dec();
            ++dsl_p;
            current_track = a == 99u ? cur_dir_trk : (a == 98u ? cur_bam_trk : a);
            current_sector = (unsigned char)dsl_dec();
        } else if (op == 'M') {
            a = (unsigned char)dsl_dec();
            ++dsl_p;
            require_saved_eq(a, dsl_hex2());
        } else if (op == 'L') {
            len = dsl_dec();
            if (*dsl_p == ',') {
                ++dsl_p;
                listen_payload((unsigned char)len, dsl_dec());
            } else {
                send_ch2(len);
            }
        } else if (op == 'o') {
            a = (unsigned char)dsl_dec();
            ++dsl_p;
            format_command(dsl_p);
            open_rel_named(cmd_buf, a);
        } else if (op == 'p') {
            len = dsl_dec();
            b = next_dsl();
            if (b == '?') {
                compare_rel(len, (unsigned char)dsl_dec());
            } else {
                pos_rel1(len);
                st_code(b == '=' ? 0u : (unsigned char)dsl_dec());
            }
        } else if (op == 'E') {
            if (*dsl_p >= '0' && *dsl_p <= '9') {
                sticky_err = (unsigned char)dsl_dec();
            }
            ++dsl_p;
            cur_sa = FILE_CHANNEL;
            format_command(dsl_p);
            open_sa(cmd_buf);
            st_code(sticky_err);
            close_sa(FILE_CHANNEL);
        } else if (op == 'J') {
            a = (unsigned char)(next_dsl() - '0');
            ++dsl_p;
            b = (unsigned char)dsl_dec();
            ++dsl_p;
            out_buf = cmd_buf;
            out_pos = 0u;
            put_str_name("0:J");
            format_append(dsl_p);
            cur_sa = a;
            open_sa(cmd_buf);
            st_code(b);
            if (b == 0u) {
                expect_ch_byte(a, cur_sig);
            }
            close_sa_ok(a);
            cur_sa = FILE_CHANNEL;
        } else if (op == '=' || op == '!' || op == '#') {
            a = 0u;
            b = 0u;
            if (op == '=' && (*dsl_p == '\n' || *dsl_p == '\0')) {
                st_ok();
            } else {
                if (op != '=') {
                    if (*dsl_p >= '0' && *dsl_p <= '9') {
                        sticky_err = (unsigned char)dsl_dec();
                    }
                    a = sticky_err;
                    if (op == '#' && *dsl_p == ',') {
                        ++dsl_p;
                        b = (unsigned char)dsl_dec();
                    }
                    if (*dsl_p == ' ') {
                        ++dsl_p;
                    }
                }
                cmd_fmt(dsl_p);
                st_trk = b;
                st_code(a);
            }
        } else if (op == 'O') {
            a = FILE_CHANNEL;
            b = 0u;
            if (*dsl_p != ':') {
                a = (unsigned char)dsl_dec();
                ++dsl_p;
                b = (unsigned char)dsl_dec();
                if (*dsl_p == ',') {
                    ++dsl_p;
                    peer_drv = next_dsl() == 'P';
                }
            }
            ++dsl_p;
            cur_sa = a;
            format_command(dsl_p);
            open_sa(cmd_buf);
            check_status_drv(b, peer_drv ? (cur_drv ^ 1u) : cur_drv);
            if (b == 0u && !peer_drv) {
                last_drive_by_unit[cur_dev - DT_DEVICE_FIRST] = cur_drv;
            }
            cur_sa = FILE_CHANNEL;
        } else if (op == 'C') {
            a = FILE_CHANNEL;
            if (*dsl_p >= '0' && *dsl_p <= '9') {
                a = (unsigned char)dsl_dec();
                ++dsl_p;
            }
            b = next_dsl();
            close_sa(a);
            if (b == '=') {
                st_ok();
            } else if (b == '0' || b == '1') {
                unsigned char saved = cur_idx;
                use_idx((unsigned char)(pair_idx + (unsigned char)(b - '0')));
                st_ok();
                use_idx(saved);
            }
        } else if (op == 'F') {
            a = dsl_hex2();
            ++dsl_p;
            len = dsl_dec();
            drive_fill_payload(payload, a == 0u ? cur_sig : a, len, false);
        } else if (op == 'W' || op == 'R') {
            char ftype = (char)next_dsl();
            char fmode = 'R';
            bool rpl = false;
            if (op == 'W') {
                fmode = (char)next_dsl();
            }
            ++dsl_p;
            len = dsl_dec();
            ++dsl_p;
            if (*dsl_p == '@') {
                rpl = true;
                ++dsl_p;
            }
            format_name(dsl_p);
            if (op == 'W') {
                write_typed_cur(dir_name_buf, ftype, fmode, len, rpl);
            } else {
                read_typed_cur(dir_name_buf, ftype, len, DT_ERR_READBACK);
            }
        } else if (op == 'w') {
            fill_cur(SMOKE_PAYLOAD_SIZE);
            format_name(dsl_p);
            write_seq_cur(dir_name_buf, SMOKE_PAYLOAD_SIZE);
        } else if (op == 'X') {
            a = (unsigned char)(next_dsl() - '0');
            if (*dsl_p == ':') {
                ++dsl_p;
                format_name(dsl_p);
                check_concat(dir_name_buf, 2u, (unsigned char)(a + 1u));
            } else {
                check_concat("JOIN", a, 0u);
            }
        } else if (op == 'V') {
            a = (unsigned char)dsl_dec();
            ++dsl_p;
            len = dsl_dec();
            recv_and_verify(a, len, DT_ERR_FILE_READBACK);
        } else if (op == 'B') {
            a = (unsigned char)dsl_dec();
            ++dsl_p;
            b = *dsl_p == '*' ? (++dsl_p, cur_sig) : dsl_hex2();
            expect_ch_byte(a, b);
        } else if (op == 'N') {
            unsigned char saved = cur_idx;
            a = (unsigned char)dsl_dec();
            ++dsl_p;
            use_idx((unsigned char)(pair_idx + (unsigned char)(next_dsl() - '0')));
            expect_not_ready(a);
            use_idx(saved);
        }
        while (*dsl_p != '\0' && *dsl_p != '\n') {
            ++dsl_p;
        }
        if (*dsl_p == '\n') {
            ++dsl_p;
        }
    }
    current_length = 0u;
}

/** Exercise command parser syntax, precedence, length/CR limits, full keywords, and ASCHEX. */
static void test_parser_and_aschex(void) {
    unsigned char idx;

    /* Verify colon/comma/wildcard syntax errors (34/30/31) and parse-vs-channel precedence (30/70). */
    use_idx(pair_idx);
    begin_phase(DT_PHASE_PARSER_SYNTAX);
    exec_dsl(
        "=I%d\nZ\n"
        "!34 N0A\n!N,0:A\n!R,0:A=B\n!C,0:A=B\n!S,0:B\n!SB\n"
        "!30 N0:A?B\n!N0:A=X\n!R0:A=B?C\n!R0:A=B,\n!C0:A=B?C\n"
        "!C0:A,B=C\n!D01\n!D0=0\n!D1=1\n!D2=0\n!D0=2\n!D0 =1\n"
        "!D0= 1\n!D0=\n!D=0\n!B,P-:2,0\n"
        "!31 X0:B\n!B\n!B-\n!B-X:2,0,A,0\n!B-X:9,A\n+\n"
        "!30 B-R:9,0,0,0,0\n!70 B-P:9,A\n!B-R:9,0,A,0\n!B-W:9,0,A,0\n"
        "!U1:9,0,A,0\n!U2:9,0,A,0\n!B-R:9,0,0,255\n!B-W:9,0,0,255\n"
        "O14,00:0:%l%q\n!U1:14,0,0,255\nC14,=\n");
    complete_test();

    /* Exercise 58-byte CMDSET buffer boundary, trailing CR trimming, and empty command inputs. */
    begin_phase(DT_PHASE_CMD_BOUNDS);
    fill_payload_sec('X');
    {
        static const unsigned char lens[] = {57u, 58u, 59u, 60u, 59u, 60u, 60u};
        static const unsigned char codes[] = {31u, 31u, 32u, 32u, 31u, 31u, 32u};
        for (idx = 0; idx < count_of(lens); ++idx) {
            if (idx == 4u) {
                payload[58] = payload[59] = PETSCII_CR;
            } else if (idx == 6u) {
                payload[58] = 'X';
            }
            send_raw_command(lens[idx]);
            st_code(codes[idx]);
        }
    }
    cmd_send("X");
    send_raw_command(0u);
    st_code(31u);
    payload[0] = PETSCII_CR;
    send_raw_command(1u);
    st_code(31u);

    /* Verify unabbreviated DOS keywords, OPEN SA 15 ($FF) execution, and ASCHEX delimiters/overflow. */
    exec_dsl("+\nwK0\n=RENAME0:K1=0:K0\n=COPY0:K2=0:K1\n");
    listen_text(SECONDARY_CMD_OPEN, "R0:K3=0:K2");
    st_ok();
    exec_dsl("#1,2 SCRATCH0:K1,0:K3\n=INITIALIZE0\nT1\n=VALIDATE0\n1\n=NEW1:%n\nT0\n0\n=INITIALIZE0\nD\n=%m2,0\n");

    fill_xor_256(0x5au);
    exec_dsl("L256\n");
    for (idx = 0; idx < count_of(aschex_cases); ++idx) {
        cmd_send(aschex_cases[idx].cmd);
        st_ok();
        expect_ch2_byte((unsigned char)(aschex_cases[idx].offset ^ 0x5au));
    }
    close_ch2_ok();
    complete_test();
}

/** Rewrite all BAM sectors on cur_slot via #2 U1/U2 according to mode (BAD_VER, ZERO_PAD, FULL_ZERO, LEAVE_ONE). */
static void rewrite_bam_parts(const unsigned char mode) {
    const unsigned char parts = cur_geom_ptr->bam_parts;
    const unsigned char ent_off = cur_d80 ? DOS8050_BAM_ENTRY_OFFSET : 4u;
    const unsigned char ent_len = cur_d80 ? 250u : 140u;
    unsigned char p;

    /* Read each BAM sector on cur_bam_trk, apply the requested mutation, and write it back via U2. */
    open_direct_checked();
    for (p = 0; p < parts; ++p) {
        current_track = cur_bam_trk;
        current_sector = (unsigned char)(p * DOS8050_BAM_INTERLEAVE);
        u1_to_saved();
        copy_saved_to_payload();
        if (mode == BAM_RW_BAD_VER) {
            payload[2] = 0xffu;
        } else {
            unsigned char q;
            for (q = 0; q < ent_len; ++q) {
                payload[(unsigned char)(ent_off + q)] = 0u;
            }
            if (mode == BAM_RW_ZERO_PAD && cur_d80) {
                payload[3] = payload[255] = 0x5au;
            } else if (mode == BAM_RW_LEAVE_ONE && p == 0u) {
                payload[ent_off] = 1u;
                payload[(unsigned char)(ent_off + 1u)] = 0x01u;
            }
        }
        u2_from_payload();
    }
    if (mode >= BAM_RW_FULL_ZERO) {
        cmd_ok("I0");
    }
}

/** Check (current_track, current_sector) across 2 or 6 block/BAM commands for status 66. */
static void expect_illegal_ts_n(const unsigned char limit) {
    static const char* const cmds[] = {
        "U1:2,%d,%t,%s", "B-A:%d,%t,%s",  "U2:2,%d,%t,%s",
        "B-R:2,%d,%t,%s", "B-W:2,%d,%t,%s", "B-F:%d,%t,%s",
    };
    unsigned char idx;
    for (idx = 0; idx < limit; ++idx) {
        cmd_fmt(cmds[idx]);
        st_ts(66u);
    }
}

/** Exercise illegal geometry coordinates (66) and cached-BAM write-version gates (73). */
static void test_geom_and_bam_version(void) {
    static const char* const ver73_cmds[] = {
        "R0:TV=0:%l", "S0:%l", "C0:TV=%e", "V0", "N0:QK", "D1=0",
    };
    const drive_geom_t* const geom = cur_geom_ptr;
    unsigned char idx;

    /* Reject track 0, track_limit, 255/255, BAM track out-of-range, and every zone's last_sector + 1. */
    begin_phase(DT_PHASE_GEOM_ILLEGAL);
    open_direct_checked();
    for (idx = 0; idx < 4u; ++idx) {
        current_track = idx == 0u ? 0u : (idx == 1u ? geom->track_limit : (idx == 2u ? 255u : cur_bam_trk));
        current_sector = idx == 2u ? 255u : (idx == 3u ? (cur_d80 ? 29u : 19u) : 0u);
        expect_illegal_ts_n(idx < 3u ? count_of(ver73_cmds) : 2u);
    }
    for (idx = 0; idx < geom->zone_count; ++idx) {
        current_track = geom->zones[idx][0];
        current_sector = (unsigned char)(geom->zones[idx][1] + 1u);
        expect_illegal_ts_n(2u);
    }

    /* Verify dirty-BAM flush on CLOSE of '#' and zero-version acceptance on native writes. */
    exec_dsl("C=\n+\n=I0\nD\n=B-A:%a4\nG98,0\nU\n");
    if ((saved_sec[cur_d80 ? 7u : 5u] & 0x10u) == 0) {
        fail_sec(0x10u, 0u);
    }
    copy_saved_to_payload();
    payload[cur_d80 ? 6u : 4u] = 99u;
    exec_dsl("P\nC=\nD\nU\n");
    if ((saved_sec[cur_d80 ? 7u : 5u] & 0x10u) != 0 || saved_sec[cur_d80 ? 6u : 4u] == 99u) {
        fail_sec(0u, 1u);
    }
    exec_dsl("=B-F:%a4\nC=\nD\nU\n");

    copy_saved_to_payload();
    payload[2] = 0x00u;
    exec_dsl("P\n=I0\nD\nG1,4\nP\nC=\n=R0:TV=%e\n=R%e=0:TV\n");

    /* On DOS 2.7, verify that write gates inspect the currently resident BAM page rather than (39, 0). */
    if (cur_d80) {
        copy_saved_to_payload();
        payload[2] = 0xffu;
        exec_dsl("D\nG98,0\nP\nG99,0\nU\n");
        copy_saved_to_payload();
        payload[2] = 0xffu;
        exec_dsl("P\nC=\n=I0\n=R0:TV=%e\n=R%e=0:TV\n=B-F:%a4\nG99,1\n");
        cmd_fmt("R0:TV=%e");
        st_ts(73u);
        exec_dsl("=B-F:0,51,0\n=R0:TV=%e\n=R%e=0:TV\n");
    }

    /* Seed $FF version into all BAM sectors and verify B-W, U2, CLOSE, RENAME, SCRATCH, V, N, D, and COPY 73 gates. */
    rewrite_bam_parts(BAM_RW_BAD_VER);
    exec_dsl("G1,4\nP\n=I0\nD\n=%m2,0\n");

    for (idx = 0; idx < 6u; ++idx) {
        payload[idx] = (unsigned char)(0x10u + idx);
    }
    exec_dsl("L6\n");
    cmd_send("B-W:2,0,1,4");
    st_ts(73u);
    (void)read_ch_byte(FILE_CHANNEL);
    exec_dsl("B2,12\n=%m2,0\nB2,05\n=%m2,0\n");
    payload[0] = 0xaau;
    exec_dsl("L1\n=%m2,4\n");
    cmd_send("U2:2,0,1,4");
    st_ts(73u);
    exec_dsl("B2,14\nB2,15\n=%m2,0\nB2,AA\n");
    close_sa(FILE_CHANNEL);
    current_track = cur_d80 ? 0u : cur_bam_trk;
    current_sector = 0u;
    st_ts(cur_d80 ? 0u : 73u);

    drive_long_timeout(1);
    for (idx = 0; idx < count_of(ver73_cmds); ++idx) {
        current_track = idx < 3u ? cur_dir_trk : cur_bam_trk;
        current_sector =
            idx < 3u ? 1u : (idx == 3u ? 0u : (unsigned char)((geom->bam_parts - 1u) * DOS8050_BAM_INTERLEAVE));
        cmd_fmt(ver73_cmds[idx]);
        st_ts(73u);
    }
    drive_long_timeout(0);

    exec_dsl("T1\n=N%d:%n,%i\nT0\nZ\n");
    complete_test();
}

/** Single-drive directory filter/pattern descriptor (5 bytes per row). */
typedef struct {
    const char* req;
    unsigned char first;
    unsigned char step;
    unsigned char entries;
} dir_filter_case_t;

static const dir_filter_case_t dir_filter_cases[] = {
    {"$0:*", 0u, 1u, 18u},              {"$:*", 0u, 1u, 18u},
    {"$0:*=P", 0u, 3u, 6u},             {"$0:*=S", 1u, 3u, 6u},
    {"$0:*=U", 2u, 3u, 5u},             {"$0:*=R", 17u, 1u, 1u},
    {"$0:%y*=R", 0u, 1u, 0u},           {"$0:*=L", 0u, 1u, 18u},
    {"$0:%y?", 0u, 1u, 10u},            {"$0:DIR01*", 10u, 1u, 8u},
    {"$0:ABSENT*", 0u, 1u, 0u},         {"$0:%y1,0:%y0", 0u, 1u, 2u},
    {"$0:%y*,0:%y0", 0u, 1u, 10u},
};

/** Format 'DIR000'..'DIR223' into dir_name_buf[0..6]. */
static void make_dir_item_name(const unsigned char item) {
    dir_name_buf[0] = 'D';
    dir_name_buf[1] = 'I';
    dir_name_buf[2] = 'R';
    dir_name_buf[3] = '0';
    out_buf = dir_name_buf;
    out_pos = item >= 100u ? 3u : 4u;
    put_dec8(item, item >= 100u ? 2u : 1u);
    put_out(0u);
}

/** Build one expected 32-byte BASIC directory line (header, entry, or footer) for cur_slot in expected_status[]. */
static void build_dir_line(const unsigned char kind, const unsigned char half, const unsigned char item) {
    static const unsigned char ftr_txt[12] = {
        0x42, 0x4c, 0x4f, 0x43, 0x4b, 0x53, ' ', 0x46, 0x52, 0x45, 0x45, '.',
    };
    static const unsigned char types_txt[12] = {
        0x50, 0x52, 0x47, 0x53, 0x45, 0x51, 0x55, 0x53, 0x52, 0x52, 0x45, 0x4c,
    };
    unsigned char i;
    unsigned char pos;

    for (i = 0; i < DIRECTORY_ENTRY_SIZE; ++i) {
        expected_status[i] = ' ';
    }
    expected_status[0] = expected_status[1] = 1u;
    expected_status[31] = 0u;

    if (kind == 0u) {
        expected_status[1] = 4u;
        expected_status[2] = expected_status[3] = 1u;
        expected_status[4] = cur_drv;
        expected_status[5] = 0u;
        expected_status[6] = PETSCII_REVERSE_ON;
        expected_status[7] = expected_status[24] = '"';
        pos = 8u;
        for (i = 0; cur_name[i] != '\0'; ++i) {
            expected_status[pos++] = dos_text((unsigned char)cur_name[i]);
        }
        expected_status[26] = dos_text((unsigned char)cur_id0);
        expected_status[27] = (unsigned char)('0' + cur_drv);
        expected_status[29] = '2';
        expected_status[30] = cur_d80 ? DOS_CH('C') : DOS_CH('A');
        if (half != 0u) {
            for (i = 0; i < 29u; ++i) {
                expected_status[i] = expected_status[(unsigned char)(i + 2u)];
            }
            expected_status[29] = expected_status[30] = ' ';
        }
        return;
    }

    if (kind == 1u) {
        const char* ename = dir_single_name;
        unsigned char rem = item;
        unsigned char tidx;
        while (rem >= 3u) {
            rem -= 3u;
        }
        tidx = dir_single_name != 0 ? 3u : ((dir_rel_extra != 0u && item == 17u) ? 9u : (unsigned char)(rem * 3u));
        if (ename == 0) {
            make_dir_item_name(item);
            ename = dir_name_buf;
        }
        expected_status[2] = (dir_rel_extra != 0u && item == 17u) ? (unsigned char)(1u + dir_rel_extra) : 1u;
        expected_status[3] = 0u;
        expected_status[7] = '"';
        pos = 8u;
        for (i = 0; ename[i] != '\0'; ++i) {
            expected_status[pos++] = dos_text((unsigned char)ename[i]);
        }
        expected_status[pos] = '"';
        expected_status[26] = types_txt[tidx];
        expected_status[27] = types_txt[(unsigned char)(tidx + 1u)];
        expected_status[28] = types_txt[(unsigned char)(tidx + 2u)];
        return;
    }

    {
        const unsigned int free_blocks = cur_geom_ptr->free_blocks - dir_total_files - dir_rel_extra;
        expected_status[2] = (unsigned char)free_blocks;
        expected_status[3] = (unsigned char)(free_blocks >> 8);
        for (i = 0; i < count_of(ftr_txt); ++i) {
            expected_status[(unsigned char)(4u + i)] = ftr_txt[i];
        }
        if (!dir_dual || half != 0u) {
            expected_status[29] = expected_status[30] = 0u;
        }
    }
}

/** Stream req on SA 0 for pair_idx and compare every BASIC directory byte and EOI. */
static void verify_dir_req(const char* const req) {
    unsigned char half;
    unsigned char line;
    unsigned char col;
    unsigned char drv = dir_start_drv;
    unsigned int stream_pos = 0;

    cur_sa = DIRECTORY_CHANNEL;
    format_command(req);
    open_sa(cmd_buf);
    cur_sa = FILE_CHANNEL;
    st_lstdrv_ok();

    POKE(PET_DEVICE, cur_dev);
    drive_talk();
    drive_talk_secondary(SECONDARY_DATA_MASK | DIRECTORY_CHANNEL);

    for (half = 0; half <= (dir_dual ? 1u : 0u); ++half) {
        unsigned char item = dir_dual ? drv : dir_first_item;
        const unsigned char item_step = dir_dual ? (unsigned char)(2u - drv) : dir_step;

        use_idx((unsigned char)(pair_idx + drv));
        for (line = 0; line < (unsigned char)(dir_entries + 2u); ++line) {
            const unsigned char kind = line == 0u ? 0u : (line <= dir_entries ? 1u : 2u);
            const bool last_line = (half == (dir_dual ? 1u : 0u)) && (line == (unsigned char)(dir_entries + 1u));
            build_dir_line(kind, half, item);
            if (kind == 1u) {
                item = (unsigned char)(item + item_step);
            }
            for (col = 0; col < DIRECTORY_ENTRY_SIZE; ++col) {
                const bool last_byte = last_line && (col == DIRECTORY_ENTRY_SIZE - 1u);
                unsigned char got;
                POKE(PET_STATUS, 0);
                got = drive_acptr();
                status = PEEK(PET_STATUS);
                if (got != expected_status[col] ||
                    (((status & STATUS_EOI) != 0 ? 1u : 0u) != (last_byte ? 1u : 0u))) {
                    byte_index = stream_pos;
                    fail(got != expected_status[col] ? DT_ERR_DIR_BYTE : DT_ERR_DIR_EOI,
                         expected_status[col], got);
                }
                ++stream_pos;
            }
        }
        drv ^= 1u;
    }

    drive_untalk();
    use_idx((unsigned char)(pair_idx + (dir_dual ? (dir_start_drv ^ 1u) : dir_start_drv)));
    close_sa_ok(DIRECTORY_CHANNEL);
}

/** Exercise OPEN overrides, LSTDRV search, 254B blocks, LOAD *, seam/re-OPEN, and directories. */
static void test_open_and_directories(void) {
    static const char* const dual_reqs[] = {
        "$", "$DIR*", "$0:%y0,1:%y1", "$1:%y1,0:%y0", "$0:%y0,%y1", "$1:%y1,%y0",
    };
    const dir_filter_case_t* tc;
    unsigned char idx;

    use_idx(pair_idx);

    /* Verify SA 0/1/2 mode/type override rules, LSTDRV fallback search, and exact 254B block counts. */
    begin_phase(DT_PHASE_OPEN_OVERRIDES);
    exec_dsl(
        "F00,16\nWSW,16:J\n"
        "J2,0:\nJ2,0:%q\nJ2,0:,R,S\nJ2,0:,SEQ,READ\nJ2,0:,READ,SEQ\n"
        "J2,0:,Q,S\nJ2,0:,S,Q\nJ2,0:,P,S\nJ2,64:,S,P\nJ2,0:,W,R\nJ2,63:,R,W\n"
        "J2,0:=IG%q\nJ2,64:=IG,P,R\nJ2,0:,P,D\nJ2,64:,D,P\n"
        "J0,0:%w\nJ0,0:,S,A\nJ0,0:,W,S\nJ0,64:\nJ1,63:%q\n"
        "#1,1 S0:J\n+\n"
        "0\nF00,2\nWPW,2:M6\n"
        "1\nF00,2\nWSW,2:M6\nWSW,2:O1\n"
        "0\n=I0\nO:M6\nB2,*\nC=\n"
        "1\n=I1\nO:M6\nB2,*\nC=\n"
        "0\n=I0\nO::M6\nB2,*\nC=\n"
        "1\n=I1\nO::M6\nB2,*\nC=\n"
        "0\n=I0\n1\nO:O1\nB2,*\nC=\n"
        "#1,3 S0:M6,1:M6,1:O1\n0\n=I0\n+\n"
        "E63:%e%w\n"
        "E33:0:B*%w\nE:0:B?%w\nE:0:F=*%w\nO2,33,P:F,S,W*\nC-\nE:0:ABCDEFGHIJKLMNOP*%w\n"
        "E62:0:NF%q\nE:0:NF,S,A\n"
        "E64:%e,P,R\nE:%e,P,A\nE:@0:NP*%w\n"
        "Q\nF00,512\nWSW,512:RPT\n"
        "F5A,16\nWSW,16:@RP*\nRS,16:RPT\n#1,1 S0:RPT\n"
        "F00,508\nWSW,254:EX2\nWSW,508:EX5\nD\nG99,1\nU\nM30,01\nM62,02\nG98,0\nU\nC=\n");
    require_saved_eq(cur_d80 ? 6u + (DOS8050_BAM_TRACK - 1u) * 5u : DOS4040_FIRST_FILE_TRACK * 4u,
                     cur_d80 ? (unsigned char)(29u - (cur_geom == DT_GEOM_D82 ? 4u : 2u) - 3u)
                             : (unsigned char)(21u - 5u));

    /* Verify 255B append block growth, LOAD '*', sector-seam UNTALK, and failed re-OPEN behavior. */
    payload[0] = 0x7eu;
    exec_dsl("WSA,1:EX2\nD\nG99,1\nU\nC=\nM30,03\n");
    fill_cur(254u);
    payload[254] = 0x7eu;
    read_seq_cur("EX2", 255u, DT_ERR_APP_READBACK);
    exec_dsl(
        "#1,2 S0:EX*\nT1\n=V0\nT0\n+\n"
        "0\n!73 UJ\nQ\n1\nQ\n"
        "0\nF11,16\nWSW,16:FS\nF31,16\nWPW,16:P0\n"
        "1\nF72,16\nWPW,16:P1\n"
        "0\nO4,00:0:FS%q\n1\n=I1\n"
        "0\nO0,00:*\nF31,16\nV0,16\nC0,0\nN4,0\nC4,-\n"
        "1\nO0,00:1:P1\nF72,16\nV0,16\nC0,1\n"
        "0\nO4,00:0:FS%q\n"
        "1\nO0,00:*IG=B%w\nV0,16\nC0,1\n"
        "0\nB4,11\nC4,1\n+\n"
        "0\nF00,512\nWSW,512:SM\nO:0:SM%q\n1\nO3,00:1:P1,P,R\n0\nF00,512\n");
    recv_prefix_no_eoi(FILE_CHANNEL, 253u, DT_ERR_LONG_READBACK);
    use_idx((unsigned char)(pair_idx + 1u));
    st_ok();
    expect_ch_byte(3u, 0x72u);
    use_idx(pair_idx);
    payload_offset = 253u;
    recv_ch2(LONG_PAYLOAD_SIZE - 253u, DT_ERR_LONG_READBACK);
    exec_dsl("C2,0\nC3,0\nF00,16\nO:0:SM%q\nB2,*\nO2,62:0:NO%q\n");
    if (cur_d80) {
        expect_not_ready(FILE_CHANNEL);
    } else {
        expect_ch2_byte(payload[1]);
    }
    payload[0] = 0xa5u;
    exec_dsl("C=\nD\nL1\n=%m2,1\nO2,62:0:NO%q\nB2,A5\nC=\n");

    open_rel('Z', 4u, true);
    payload[0] = 0x5au;
    send_ch2(1u);
    st_ok();
    pos_rel1(1u);
    st_ok();
    exec_dsl("O2,62:0:NO%q\nB2,5A\nC=\n+\nQ\n");

    /* Seed 18 mixed-type files across 3 directory sectors and check formatted, filtered, and raw '$' streams. */
    payload[0] = 0x44u;
    for (idx = 0; idx < 17u; ++idx) {
        static const char ftypes[] = "PSU";
        unsigned char rem = idx;
        while (rem >= 3u) {
            rem -= 3u;
        }
        make_dir_item_name(idx);
        write_typed_cur(dir_name_buf, ftypes[rem], 'W', 1u, false);
    }
    open_rel_named("DIR017", 10u);
    payload[0] = 'R';
    listen_payload(FILE_CHANNEL, 1u);
    st_ok();
    close_rel();

    dir_dual = false;
    dir_start_drv = 0u;
    dir_first_item = 0u;
    dir_step = 1u;
    dir_entries = 18u;
    dir_total_files = 18u;
    dir_rel_extra = cur_geom == DT_GEOM_D82 ? 2u : 1u;
    verify_dir_req("$0");
    exec_dsl("+\n=I0\n");

    tc = dir_filter_cases;
    for (idx = 0; idx < count_of(dir_filter_cases); ++idx, ++tc) {
        current_length = idx + 1u;
        dir_first_item = tc->first;
        dir_step = tc->step;
        dir_entries = tc->entries;
        verify_dir_req(tc->req);
    }
    current_length = 0u;
    exec_dsl("+\nD\nO3,00:$0\n");

    current_track = cur_dir_trk;
    current_sector = 0u;
    while (current_track != 0u) {
        u1_to_saved();
        for (idx = 0; idx < 254u; ++idx) {
            payload[idx] = saved_sec[(unsigned char)(idx + 2u)];
        }
        if (saved_sec[0] == 0u) {
            recv_and_verify(3u, 254u, DT_ERR_DIR_BYTE);
        } else {
            recv_prefix_no_eoi(3u, 254u, DT_ERR_DIR_BYTE);
        }
        current_track = saved_sec[0];
        current_sector = saved_sec[1];
    }
    exec_dsl(
        "C3,=\nC=\n"
        "O4,00:0:%y1%q\nO0,00:$0:*\nC0,=\nB4,44\nC4,-\n"
        "O4,00:0:%y1%q\nO3,00:$0\nC3,=\nB4,44\nC4,-\n"
        "O4,00:0:%y1%q\nO0,00:$0\nC0,=\n");
    if (cur_d80) {
        expect_ch_byte(4u, 0x44u);
    } else {
        expect_not_ready(4u);
    }
    exec_dsl("C4,=\n+\n");

    /* Verify dual-drive BASIC '$' listings from both LSTDRV starting drives, then re-seed fixtures. */
    for (idx = 0; idx < DT_DRIVES_PER_DEVICE; ++idx) {
        use_idx((unsigned char)(pair_idx + idx));
        exec_dsl("Q\n");
        payload[0] = 0x44u;
        make_dir_item_name(idx);
        write_typed_cur(dir_name_buf, idx == 0u ? 'P' : 'S', 'W', 1u, false);
        make_dir_item_name(2u);
        write_typed_cur(dir_name_buf, 'U', 'W', 1u, false);
    }
    dir_dual = true;
    dir_total_files = 2u;
    dir_rel_extra = 0u;
    for (idx = 0; idx < count_of(dual_reqs) * 2u; ++idx) {
        current_length = idx + 1u;
        use_idx((unsigned char)(pair_idx + (idx & 1u)));
        cmd_ok("I%d");
        dir_start_drv = idx < 4u ? (idx & 1u) : ((idx & 2u) != 0u ? 1u : 0u);
        dir_entries = idx < 4u ? 2u : 1u;
        verify_dir_req(dual_reqs[idx >> 1u]);
    }
    current_length = 0u;

    use_idx(pair_idx);
    cmd_send("S0:DIR*,1:DIR*");
    st_trk = 4u;
    check_status_drv(1u, 1u);
    exec_dsl("Z\n1\nZ\n0\n");
    complete_test();
}

/** Populate num_entries minimal closed SEQ directory entries across sectors 1..N on cur_slot via #2 U2. */
static void seed_raw_dir_entries(const unsigned char num_entries) {
    unsigned char sec = 1u;
    unsigned char idx = 0u;

    open_direct_checked();
    zero_payload_sec();
    payload[1] = 2u;
    payload[2] = DOS_CH('D');
    current_track = 1u;
    current_sector = 0u;
    u2_from_payload();

    while (idx < num_entries) {
        unsigned char ent;
        zero_payload_sec();
        for (ent = 0; ent < 8u && idx < num_entries; ++ent, ++idx) {
            const unsigned char base = (unsigned char)(ent * DIRECTORY_ENTRY_SIZE);
            unsigned char k;
            make_dir_item_name(idx);
            payload[(unsigned char)(base + 2u)] = DIR_CLOSED_SEQ;
            payload[(unsigned char)(base + 3u)] = 1u;
            for (k = 0; k < DISK_LABEL_LENGTH; ++k) {
                payload[(unsigned char)(base + 5u + k)] =
                    k < 6u ? dos_text((unsigned char)dir_name_buf[k]) : PETSCII_SHIFT_SPACE;
            }
            payload[(unsigned char)(base + 30u)] = 1u;
        }
        payload[0] = idx < num_entries ? cur_dir_trk : 0u;
        payload[1] = idx < num_entries ? (unsigned char)(sec + 1u) : 0xffu;
        current_track = cur_dir_trk;
        current_sector = sec++;
        u2_from_payload();
    }
    if (num_entries > 100u) {
        const unsigned char bam_pos = cur_d80 ? 196u : 72u;
        const unsigned char bam_len = cur_d80 ? 5u : 4u;
        current_track = cur_bam_trk;
        current_sector = 0u;
        u1_to_saved();
        copy_saved_to_payload();
        for (sec = 0; sec < bam_len; ++sec) {
            payload[(unsigned char)(bam_pos + sec)] = 0u;
        }
        u2_from_payload();
    }
}

/** Exercise extended COPY, locked/>=100 SCRATCH, deep VALIDATE, NEW options, and fast 72/67 limits. */
static void test_copy_val_limits(void) {
    unsigned char sig0;
    unsigned char idx;

    /* Test whole-drive/wildcard COPY, lock clearing, 4-source concat, and USR self-append. */
    use_idx(pair_idx);
    sig0 = cur_sig;
    begin_phase(DT_PHASE_COPY_EXT);
    exec_dsl("0\nQ\n1\nQ\n0\nwCA\nWPW,1:CB\nD\nG99,1\nU\n");
    copy_saved_to_payload();
    payload[2] |= DIR_LOCKED_MASK;
    exec_dsl("P\nC=\n=I0\n=C1=0\n1\n");

    drive_fill_payload(payload, sig0, SMOKE_PAYLOAD_SIZE, false);
    read_seq_16("CA", DT_ERR_COPY_READBACK);
    payload[0] = payload[3] = sig0;
    payload[1] = 0u;
    payload[2] = 2u;
    read_typed_cur("CB", 'P', 4u, DT_ERR_COPY_READBACK);
    exec_dsl("D\nU\nC=\nM2,81\n#1,1 S1:CA\n!63 C1=0\n");
    drive_fill_payload(payload, sig0, SMOKE_PAYLOAD_SIZE, false);
    read_seq_16("CA", DT_ERR_COPY_READBACK);

    cmd_ok("I1");
    cmd_send("C1:*=1:CB");
    st_code(cur_d80 ? 30u : 63u);

    exec_dsl(
        "1\nF00,16\nWUW,16:CC\n0\nQ\n1\n=C0=1\n"
        "0\nQ\n1\n=C0:*=1:C?\n0\n#1,3 S0:C*\n"
        "1\n=C0:*IG=1:CC*\n=C0:*=1:NM*\n"
        "0\n=I0\n!30 C0:A*=1:CC\n!C0:*=1:CA,1:CB\n"
        "Q\nwS1\nwS2\nwS3\nWSW,1:S4\nWUW,16:UA\nwJN\n"
        "=C0:O4=0:S1,0:S2,0:S3,0:S4\n=C0:UA=0:UA,0:S1\n"
        "1\nwJN\nwS1\n=I1\n0\n");
    cmd_send("C0:JN=JN,1:S1");
    check_status_drv(63u, 1u);
    for (idx = 0; idx < 3u; ++idx) {
        drive_fill_payload(&payload[(unsigned char)(idx * SMOKE_PAYLOAD_SIZE)], cur_sig, SMOKE_PAYLOAD_SIZE, false);
    }
    payload[48] = cur_sig;
    read_seq_cur("O4", 49u, DT_ERR_CONCAT_READBACK);
    read_typed_cur("UA", 'U', 32u, DT_ERR_CONCAT_READBACK);

    /* Verify locked-file protection, 100-file SCRATCH formatting, and VALIDATE splat/BAM/cross-link handling. */
    exec_dsl("+\nQ\nwLK\nwDL\nD\nG99,1\nU\n");
    copy_saved_to_payload();
    payload[2] |= DIR_LOCKED_MASK;
    exec_dsl("P\nC=\n=I0\n#1,1 S0:*\nF00,16\nRS,16:LK\nQ\n");

    seed_raw_dir_entries(100u);
    exec_dsl("=I0\n#1,100 S0:*\nQ\nF00,509\nWSW,509:KP\nwLK\nD\nG99,1\nU\n");
    copy_saved_to_payload();
    payload[34] |= DIR_LOCKED_MASK;
    payload[62] = 7u;
    exec_dsl("P\nC=\n=I0\nO:0:SP%w\nL2,8\n=I0\n");

    rewrite_bam_parts(BAM_RW_ZERO_PAD);
    exec_dsl("T1\n=V0\nT0\nE62:0:SP%q\nF00,509\nRS,509:KP\nD\n");

    if (cur_d80) {
        current_track = cur_bam_trk;
        current_sector = (unsigned char)((cur_geom_ptr->bam_parts - 1u) * DOS8050_BAM_INTERLEAVE);
        u1_to_saved();
        require_saved_eq(3u, 0u);
        require_saved_eq(255u, 0u);
    }
    exec_dsl("G99,1\nU\nM34,C1\nM62,07\n");

    copy_saved_to_payload();
    for (idx = 0; idx < 30u; ++idx) {
        payload[(unsigned char)(66u + idx)] = payload[(unsigned char)(34u + idx)];
    }
    payload[66] = DIR_CLOSED_SEQ;
    payload[69] = DOS_CH('X');
    u2_from_payload();
    current_track = saved_sec[35];
    current_sector = saved_sec[36];
    drive_long_timeout(1);
    cmd_send("V0");
    if (cur_d80) {
        st_ts(65u);
    } else {
        st_ok();
    }

    /* Verify full vs quick NEW channel/sector behavior and fast U2-seeded 72/67 capacity limits. */
    exec_dsl("T0\n+\n0\nQ\nwKP\nD\n");
    fill_payload_sec(0xa5u);
    exec_dsl(
        "G99,2\nP\nG1,5\nP\nC=\n"
        "1\nO4,00:1:JN%q\n0\nO0,00:0:KP%q\nO3,00:0:KP%q\n"
        "=U0ZZZZZZ\nT1\n=N0:FL,A\nT0\nB0,*\n");

    if (cur_d80) {
        exec_dsl("N3,0\nN4,1\n");
    } else {
        exec_dsl("B3,*\n1\nB4,*\n0\n");
    }
    exec_dsl("C0,-\nC3,-\nC4,=\nD\nG99,2\nU\nM10,00\nG1,5\nU\nM10,00\n");

    fill_payload_sec(0x5au);
    exec_dsl("P\nG99,2\nP\nC=\nT1\n=N0:QL,\nT0\nD\nU\nM10,5A\nG99,0\nU\nC=\n");
    require_saved_eq(cur_d80 ? 24u : 162u, DOS_CH('A'));
    require_saved_eq(cur_d80 ? 25u : 163u, DOS_CH('Z'));

    exec_dsl("T1\n=N0:\n=N0:,%i\nT0\nQ\nF00,253\nWSW,253:F1\n");
    rewrite_bam_parts(BAM_RW_LEAVE_ONE);
    exec_dsl("O:0:W2%w\nL254\n");
    st_code(72u);
    close_sa(FILE_CHANNEL);
    rewrite_bam_parts(BAM_RW_FULL_ZERO);
    exec_dsl("O:0:F1,S,A\nL1\n");
    st_code(72u);
    close_sa(FILE_CHANNEL);

    open_sa("0:Z0,S,W");
    current_track = cur_d80 ? cur_geom_ptr->track_limit : 0u;
    current_sector = cur_d80 ? 1u : 0u;
    st_ts(cur_d80 ? 67u : 72u);
    exec_dsl("C-\nT1\n=V0\nT0\nQ\n");

    seed_raw_dir_entries(cur_d80 ? 224u : 144u);
    exec_dsl(
        "=I0\nE72:0:EX%w\n#1,1 S0:%y0\n"
        "wRU\nRS,16:RU\n"
        "Q\nZ\n1\nQ\nZ\n0\n");
    complete_test();
}

/** Read and verify the 3-byte '31,' status prefix on cur_dev without consuming EOI. */
static void read_status_31_prefix(void) {
    (void)build_expected_status(31u, 0u);
    verify_status_slice(0u, 3u, false);
}

/** Verify the remaining status suffix on cur_dev after read_status_31_prefix() consumed '31,'. */
static void verify_status_suffix3(void) {
    verify_status_slice(3u, build_expected_status(31u, 0u), true);
}

/** Pause 3 peer units at offset 253..254 of their 512B 'L...' reader with a partial '31,' status. */
static void prepare_three_peers(const unsigned char skip_idx) {
    unsigned char u;
    for (u = 0; u < DT_UNIT_COUNT; ++u) {
        const unsigned char p_idx = (unsigned char)(u * 2u);
        if (p_idx == skip_idx) {
            continue;
        }
        use_idx(p_idx);
        exec_dsl("=I0\nO:%e%q\nF00,512\n");
        recv_prefix_no_eoi(FILE_CHANNEL, 253u + (u & 1u), DT_ERR_ISO_READBACK);
        cmd_send("X");
        read_status_31_prefix();
    }
}

/** Resume and verify the pending '31,SYNTAX ERROR...' suffix and remaining 512B reader bytes on 3 peers. */
static void verify_three_peers(const unsigned char skip_idx) {
    unsigned char u;
    for (u = 0; u < DT_UNIT_COUNT; ++u) {
        const unsigned char p_idx = (unsigned char)(u * 2u);
        const unsigned int start = 253u + (u & 1u);
        if (p_idx == skip_idx) {
            continue;
        }
        use_idx(p_idx);
        verify_status_suffix3();
        fill_cur(LONG_PAYLOAD_SIZE);
        payload_offset = start;
        recv_ch2(LONG_PAYLOAD_SIZE - start, DT_ERR_ISO_READBACK);
        close_ch2_ok();
    }
}

/** Stream 256 bytes on channel matching payload[] through EOI, then verify one circular-wrap byte without EOI. */
static void recv_256_plus_wrap(const unsigned char channel, const unsigned char wrap_byte,
                               const unsigned char byte_err) {
    unsigned char got;
    drive_talk();
    drive_talk_secondary((unsigned char)(SECONDARY_DATA_MASK | channel));
    recv_body_check(RAW_SECTOR_SIZE, RAW_SECTOR_SIZE, byte_err);
    POKE(PET_STATUS, 0);
    got = drive_acptr();
    if (got != wrap_byte || (PEEK(PET_STATUS) & STATUS_EOI) != 0) {
        fail(byte_err, wrap_byte, got);
    }
    drive_untalk();
}

/** Exercise direct '#' modes, B-R/wrap/sticky EOI, ordinary block ops, pool exhaustion, and U resets. */
static void test_block_and_pool_resets(void) {
    unsigned char idx;
    unsigned char ch;
    unsigned char got;

    use_idx(pair_idx);

    /* Verify '#N' buffer selection, SA 0/1 rejection (70), CLOSE/CLSALL BAM flush, and 71 DIR ERROR. */
    begin_phase(DT_PHASE_DIRECT_MODES);
    fill_xor_256(0x3cu);
    exec_dsl(
        "=I0\nO:#\nB2,0B\nC=\n"
        "O:#5\nB2,05\nO3,70:#5\nO3,70:#12\nC3,-\nC=\n"
        "O:#10\n=%m2,0\nL256\nC=\nO0,00:#10\nO1,00:#\n"
        "!70 %m0,0\n!B-R:0,%a0\n!B-W:0,%a0\n!U1:0,%a0\n!U2:0,%a0\n"
        "!%m1,0\n!B-R:1,%a0\n!B-W:1,%a0\n!U1:1,%a0\n!U2:1,%a0\n"
        "C1,=\n");

    fill_xor_256(0x3cu);
    payload[0] = 10u;
    recv_256_plus_wrap(0u, 1u ^ 0x3cu, DT_ERR_BP_BYTE);

    exec_dsl("=B-A:%a4\nC0,-\nD\nG98,0\nU\n");
    if ((saved_sec[cur_d80 ? 7u : 5u] & 0x10u) == 0) {
        fail_sec(0x10u, 0u);
    }
    exec_dsl("=B-F:%a4\nC=\nO0,00:#\n=B-A:%a4\n");
    listen_text(SECONDARY_CLSALL, 0);
    listen_text(SECONDARY_CMD_OPEN, 0);
    exec_dsl("D\nU\n");
    if ((saved_sec[cur_d80 ? 7u : 5u] & 0x10u) != 0) {
        fail_sec(0u, 1u);
    }
    exec_dsl("=B-F:%a4\nC=\nD\nU\n");
    copy_saved_to_payload();
    payload[cur_d80 ? 6u : 4u] = 99u;
    exec_dsl("P\n=I0\nD\nC-\n");
    current_track = cur_d80 ? 0u : 1u;
    current_sector = 0u;
    st_ts(cur_d80 ? 0u : 71u);

    /* Verify B-R byte-0=0 wrap, byte-0=1 sticky EOI, and B-P:ch,0 EOI clearing on byte 0. */
    exec_dsl("T1\n=V0\nT0\n+\n");
    open_direct_checked();
    fill_xor_256(0x69u);
    payload[0] = 0u;
    payload[255] = 0x5au;
    current_track = 1u;
    current_sector = 6u;
    u2_from_payload();
    payload[0] = 1u;
    current_sector = 7u;
    u2_from_payload();

    fill_xor_256(0x69u);
    payload[255] = 0x5au;
    payload[256] = 0u;
    cmd_ok("B-R:2,%a6");
    payload_offset = 1u;
    recv_256_plus_wrap(FILE_CHANNEL, 1u ^ 0x69u, DT_ERR_BLK_BYTE);

    exec_dsl("=B-R:2,%a7\nB2,68\n");
    if ((status & STATUS_EOI) == 0) {
        fail_eoi(DT_ERR_BLK_EOI);
    }
    fill_xor_256(0x21u);
    exec_dsl("B2,68\n");
    if ((status & STATUS_EOI) == 0) {
        fail_eoi(DT_ERR_BLK_EOI);
    }
    exec_dsl("C=\nD\n=%m2,0\nL256\n=%m2,0\n");

    drive_talk();
    drive_talk_secondary(SECONDARY_DATA_MASK | FILE_CHANNEL);
    POKE(PET_STATUS, 0);
    got = drive_acptr();
    if (got != 0x21u || (PEEK(PET_STATUS) & STATUS_EOI) == 0) {
        fail(DT_ERR_BP_EOI, 0x21u, got);
    }
    payload_offset = 1u;
    recv_body_check(255u, 255u, DT_ERR_BP_BYTE);
    drive_untalk();

    /* Verify U1/UA/B-R/B-P/U2/UB/B-W against an ordinary double-buffered SEQ reader channel. */
    exec_dsl("C=\n+\nD\n");
    fill_xor_256(0x33u);
    payload[0] = 4u;
    current_track = 1u;
    current_sector = 7u;
    u2_from_payload();

    exec_dsl("C2,=\nF00,258\nWSW,258:T2\nO3,00:0:T2%q\n");

    for (idx = 0; idx < 3u; ++idx) {
        static const char* const ord_rds[] = {"U1:3,%a7", "UA:3,%a7", "B-R:3,%a7"};
        const unsigned int total = idx < 2u ? 257u : 5u;
        if (idx < 2u) {
            ch = 0;
            do {
                payload[1u + ch] = (unsigned char)(ch ^ 0x33u);
            } while (++ch != 0u);
            payload[0] = payload[1] = 4u;
        } else {
            fill_xor_256(0x33u);
            payload[0] = 1u ^ 0x33u;
        }
        cmd_ok(ord_rds[idx]);
        recv_and_verify(3u, total, DT_ERR_BLK_BYTE);
        expect_not_ready(3u);
        cmd_ok(idx < 2u ? "%m3,254" : "%m3,3");
        expect_not_ready(3u);
        cmd_ok(idx < 2u ? "%m3,255" : "%m3,4");
        expect_ch_byte(3u, (unsigned char)((idx < 2u ? 255u : 4u) ^ 0x33u));
        if ((status & STATUS_EOI) == 0) {
            fail_eoi(DT_ERR_BP_EOI);
        }
    }

    cmd_ok("B-R:3,%a6");
    cmd_ok("%m3,255");
    fill_cur(258u);
    for (idx = 0; idx < 4u; ++idx) {
        payload[(unsigned char)(2u + idx)] = payload[254u + idx];
    }
    payload[0] = payload[1] = 0x5au;
    recv_and_verify(3u, 6u, DT_ERR_BP_BYTE);
    exec_dsl(
        "=U1:3,%a7\n=U2:3,%a5\n=UB:3,%a6\n=%m3,7\n=B-W:3,%a7\nC3,0\n#1,1 S0:T2\n"
        "D\nG1,6\nU\nM0,04\nM1,32\nG1,7\nU\nM0,06\n=%m2,9\n=B-W:2,%a7\nU\nM0,08\nC2,=\n+\n");

    /* Exhaust and reclaim 5 SEQ, 6 '#', and 1 REL + 3 SEQ + 1 '#' pools across two rounds each. */
    for (idx = 0; idx < 6u; ++idx) {
        static const unsigned char r_ends[3] = {7u, 2u, 6u};
        const unsigned char kind = (unsigned char)(idx >> 1u);
        const unsigned char r_end = r_ends[kind];
        const unsigned char d_end = kind == 0u ? 7u : 8u;
        if (kind == 2u) {
            open_rel_named("PM", REL_RECORD_SIZE);
            fill_payload_sec(0x4du);
            send_ch2(REL_RECORD_SIZE);
            st_ok();
        }
        format_command("%e%q");
        for (ch = (kind == 2u ? 3u : 2u); ch < r_end; ++ch) {
            cur_sa = ch;
            open_sa(cmd_buf);
            st_ok();
        }
        for (; ch <= d_end; ++ch) {
            cur_sa = ch;
            open_sa(kind == 0u ? cmd_buf : "#");
            st_code(ch == d_end ? 70u : 0u);
        }
        for (ch = (kind == 2u ? 3u : 2u); ch < r_end; ++ch) {
            expect_ch_byte(ch, cur_sig);
        }
        if (kind == 2u) {
            fill_payload_sec(0x4du);
            compare_rel(1u, REL_RECORD_SIZE);
        }
        for (ch = 2u; ch <= d_end; ++ch) {
            close_sa(ch);
        }
        st_ok();
        if (kind == 2u) {
            exec_dsl("#1,1 S0:PM\n");
        }
    }
    cur_sa = FILE_CHANNEL;
    complete_test();

    /* Exercise U0/U;/UK/U no-ops, I0 drive-scoped reset, U9/UI warm resets, and UJ/U: cold resets. */
    begin_phase(DT_PHASE_USER_RESETS);
    prepare_three_peers(pair_idx);
    exec_dsl("1\nO5,00:%v%q\nF00,512\n");
    recv_prefix_no_eoi(5u, 254u, DT_ERR_LONG_READBACK);

    exec_dsl("0\nO4,00:%e%q\nF00,512\n");
    recv_prefix_no_eoi(4u, 254u, DT_ERR_LONG_READBACK);

    exec_dsl("D\n=U0\n=U!:2,%a6\n=UR:2,%a6\n=U;\n=U[\n=UK\n=U\nC=\nF00,512\n");
    expect_ch_byte(4u, payload[254]);
    exec_dsl("1\nF00,512\n");
    expect_ch_byte(5u, payload[254]);

    exec_dsl("0\n=I0\nN4,0\nC4,-\n1\nF00,512\n");
    payload_offset = 255u;
    recv_and_verify(5u, LONG_PAYLOAD_SIZE - 255u, DT_ERR_LONG_READBACK);
    close_sa(5u);
    check_status_drv(0u, 0u);

    for (idx = 0; idx < 2u; ++idx) {
        exec_dsl("1\nO5,00:%v%q\n0\nO4,00:%e%q\n");
        if (idx == 1u) {
            payload[0] = DOS_CH('W');
            payload[1] = DOS_CH('A');
            exec_dsl("O:#11\n=%m2,1\nL2,2\n=B-A:%a0\n");
        }
        cmd_send(idx == 0u ? "U9" : "UI");
        st_code(73u);
        st_ok();
        exec_dsl("N4,0\nN5,1\n");
    }

    cmd_send("B-A:0,1,0");
    current_track = 1u;
    current_sector = 1u;
    st_ts(65u);
    exec_dsl("=B-F:%a1\nO:#11\n");
    (void)read_ch_byte(FILE_CHANNEL);
    expect_ch2_byte(DOS_CH('A'));
    cmd_send("B-A:0,1,0");
    if (cur_d80) {
        st_ok();
        cmd_ok("B-F:%a0");
    } else {
        st_ts(65u);
        exec_dsl("=B-F:%a1\n=B-F:%a0\n");
    }
    close_ch2_ok();

    for (idx = 0; idx < 2u; ++idx) {
        exec_dsl("1\n=I1\n0\n=B-A:%a0\n");
        cmd_send(idx == 0u ? "UJ" : "U:");
        st_code(73u);
        last_drive_by_unit[cur_dev - DT_DEVICE_FIRST] = 0u;
        open_sa("#11");
        st_ok();
        (void)read_ch_byte(FILE_CHANNEL);
        expect_ch2_byte(0u);
        cmd_send("B-A:0,1,0");
        st_code(cur_d80 ? 0u : 65u);
        exec_dsl("=I0\nC=\n=B-A:%a0\n=B-F:%a0\n");
    }
    verify_three_peers(pair_idx);
    complete_test();
}

/** Populate payload[0..255] with the 24-channel bus-pressure pattern for (cur_dev, sa, round). */
static void fill_bus24_256(const unsigned char sa, const unsigned char round) {
    /* Multiply sa by 29 via (sa * 32 - sa * 2 - sa) and keep XORs 8-bit to avoid library calls. */
    const unsigned char sa_mix = (unsigned char)((unsigned char)(sa << 5) - (unsigned char)(sa << 1) - sa);
    const unsigned char r_mix = round != 0u ? 0x71u : 0x1au;
    const unsigned char base = (unsigned char)((unsigned char)((unsigned char)(cur_dev << 4) ^ sa_mix) ^ r_mix);
    unsigned char i = 0;
    do {
        const unsigned char hi = i >= 128u ? 0x5cu : 0u;
        payload[i] = (unsigned char)((unsigned char)(base ^ hi) + i);
    } while (++i != 0u);
}

/** Exercise 4-unit 24-channel '#' bus pressure and 3-peer destructive isolation. */
static void test_bus_24ch_and_peer_iso(void) {
    unsigned char round;
    unsigned char u;
    unsigned char sa;

    /* Open 6 '#' channels on each of units 8..11 (24 channels total) across two rounds. */
    begin_idx(DT_PHASE_BUS_24CH, 0u);
    for (round = 0; round < 2u; ++round) {
        for (u = 0; u < DT_UNIT_COUNT; ++u) {
            use_idx((unsigned char)(u * 2u));
            if (round == 0u) {
                cmd_ok("I0");
            }
            for (sa = 2u; sa < 8u; ++sa) {
                unsigned char half;
                cur_sa = sa;
                open_sa("#");
                st_ok();
                fmt_char = (char)('0' + sa);
                cmd_ok("%m%k,0");
                fill_bus24_256(sa, round);
                for (half = 0; half < 2u; ++half) {
                    if (half != 0u) {
                        payload_offset = 128u;
                    }
                    listen_payload(sa, 128u);
                    st_ok();
                }
            }
            cur_sa = 8u;
            open_sa("#");
            st_code(70u);
        }
        for (u = 0; u < DT_UNIT_COUNT; ++u) {
            use_idx((unsigned char)(u * 2u));
            for (sa = 2u; sa < 8u; ++sa) {
                unsigned char got;
                fmt_char = (char)('0' + sa);
                cmd_ok("%m%k,0");
                cmd_send("X");
                read_status_31_prefix();
                fill_bus24_256(sa, round);

                drive_talk();
                drive_talk_secondary((unsigned char)(SECONDARY_DATA_MASK | sa));
                POKE(PET_STATUS, 0);
                got = drive_acptr();
                if (got != payload[0] || (PEEK(PET_STATUS) & STATUS_EOI) == 0) {
                    fail(DT_ERR_BP_EOI, payload[0], got);
                }
                recv_prefix_body(1u, 128u, DT_ERR_BP_BYTE);
                drive_untalk();

                verify_status_suffix3();
                fill_bus24_256(sa, round);
                payload_offset = 128u;
                recv_and_verify(sa, 128u, DT_ERR_BP_BYTE);
                close_sa_ok(sa);
            }
        }
    }
    cur_sa = FILE_CHANNEL;
    complete_test();

    /* Run full NEW, quick NEW, DUPLICATE, and VALIDATE on unit 10 while 3 peer units stay paused. */
    begin_idx(DT_PHASE_PEER_DESTRUCT, 4u);
    prepare_three_peers(4u);
    pair_idx = 4u;
    exec_dsl("0\nT1\n=N0:%n,%i\nQ\nT1\n=D0=1\n=V0\nT0\nZ\n");
    verify_three_peers(4u);
    complete_test();
}

/** Invoke drive_kernal_io(op), requiring KERNAL STATUS == exp_st and DOS 00, OK afterwards. */
static void run_kernal_op(const unsigned char op, const unsigned char exp_st) {
    const unsigned char got = drive_kernal_io(op);
    if (got != exp_st) {
        fail(DT_ERR_KERNAL, exp_st, got);
    }
    st_ok();
}

/** Exercise extended REL streaming, trim/overflow, P/OPEN edges, super-side/lookahead, and ROM 4 KERNAL I/O. */
static void test_rel_and_kernal(void) {
    static const unsigned char bad_p_ch[] = {9u, 3u, 4u, COMMAND_CHANNEL_NUM};
    static const unsigned char ok_p_cases[20] = {
        FILE_CHANNEL, 0u, 0u, 2u, 0xffu,
        FILE_CHANNEL, 2u, 0u, 3u, 0u,
        0x62u,        2u, 0u, 4u, 0u,
        0xf2u,        2u, 3u, 5u, 0xffu,
    };
    unsigned int super_rec;
    unsigned char off;
    unsigned char i;

    use_idx(pair_idx);
    super_rec = cur_geom == DT_GEOM_D82 ? 1443u : 243u;

    /* Stream unpositioned RS=1 records, hit missing record 255, and verify WR40 status/reentry. */
    begin_phase(DT_PHASE_REL_STREAM);
    open_rel_named("RS1", 1u);
    for (i = 0; i < 3u; ++i) {
        payload[0] = (unsigned char)(0x41u + i);
        send_ch2(1u);
    }
    exec_dsl("C=\no0:RS1\n");
    for (i = 0; i < 4u; ++i) {
        expect_ch2_byte(i < 3u ? (unsigned char)(0x41u + i) : 0xffu);
        if ((status & STATUS_EOI) == 0) {
            fail_eoi(DT_ERR_REL_EOI);
        }
    }
    exec_dsl("=\np254=\nB2,FF\nB2,0D\n");
    if ((status & STATUS_EOI) == 0) {
        fail_eoi(DT_ERR_REL_EOI);
    }
    st_code(50u);
    pos_rel1(1u);
    st_ok();
    cmd_send("X");
    payload[0] = 0x51u;
    send_ch2(1u);
    st_code(cur_d80 ? 0u : 31u);
    if (!cur_d80) {
        st_ok();
    }
    expect_ch2_byte(0x42u);
    payload[0] = 0x53u;
    exec_dsl("L1\nC=\no0:RS1\nB2,51\nB2,42\nB2,53\nC=\n#1,1 S0:RS1\n+\no200:R200\n");

    /* Verify cross-sector trailing-NUL trim, all-NUL record, and 51 overflow truncation persistence. */
    zero_payload_sec();
    send_ch2(200u);
    payload[0] = 0x33u;
    payload[49] = 0x7au;
    exec_dsl("L200\nC=\no0:R200\np2?50\n");
    payload[0] = 0u;
    exec_dsl("p1?1\nC=\n#1,1 S0:R200\no127:R127\np4!50\n");
    payload[0] = 0x44u;
    exec_dsl("L1\n=\np2=\n");
    fill_cur_bin(128u);
    send_ch2(128u);
    st_code(51u);
    exec_dsl("C=\no0:R127\np2?127\n");
    payload[0] = 0xffu;
    exec_dsl("p3?1\nC=\n+\n");

    /* Check wrong-length/mode OPEN, P on non-REL channels, short/masked P packets, 52 preflight, and CLSALL. */
    open_rel_raw("R127", 126u);
    st_code(50u);
    exec_dsl("C=\nO:@0:R127\nC=\nE64:0:R127,S,A\nE64:@0:R127%w\nO3,00:0:%r%q\nO4,00:#\n");

    for (i = 0; i < count_of(bad_p_ch); ++i) {
        send_p_pkt(bad_p_ch[i], 1u, 1u, 5u);
        st_code(i == 0u ? 70u : 64u);
    }
    exec_dsl("C3,=\nC4,=\no0:R127\n");

    for (off = 0; off < count_of(ok_p_cases); off = (unsigned char)(off + 5u)) {
        send_p_pkt(ok_p_cases[off], ok_p_cases[(unsigned char)(off + 1u)], ok_p_cases[(unsigned char)(off + 2u)],
                   ok_p_cases[(unsigned char)(off + 3u)]);
        st_ok();
        expect_ch2_byte(ok_p_cases[(unsigned char)(off + 4u)]);
    }

    for (i = 0; i < 2u; ++i) {
        pos_rel1(i == 0u ? 60000u : 65534u);
        st_code(50u);
        send_ch2(1u);
        st_code(52u);
    }

    exec_dsl("p2=\nB2,00\n");
    listen_text(SECONDARY_CLSALL, 0);
    listen_text(SECONDARY_CMD_OPEN, 0);
    expect_not_ready(FILE_CHANNEL);

    fill_cur_bin(REL_RECORD_SIZE);
    exec_dsl("o0:R127\np2?127\nC=\n+\no0:R127\n");

    /* Grow R127 to record 243 (D64/D80) or super-side group 1 record 1443 (D82), then COPY and VALIDATE. */
    pos_rel1(super_rec);
    st_code(50u);
    payload[0] = cur_sig;
    payload[1] = 0x5du;
    exec_dsl("T1\nL2\n=\nC=\n=C0:RCPY=0:R127\n=V0\n");

    for (i = 0; i < 2u; ++i) {
        open_rel_named(i == 0u ? "R127" : "RCPY", 0u);
        payload[0] = cur_sig;
        payload[1] = 0x5du;
        compare_rel(super_rec, 2u);
        payload[0] = 0xffu;
        compare_rel(super_rec - 1u, 1u);
        exec_dsl("p240?1\n");
        fill_cur_bin(REL_RECORD_SIZE);
        exec_dsl("p2?127\nC=\n");
    }
    exec_dsl("#1,1 S0:RCPY\nT0\n+\no127:RLK\n");

    /* Corrupt ADDREL's unpublished lookahead tail link at record 241/1441 and prove COPY/SCRATCH see 66. */
    pos_rel1(super_rec - 2u);
    st_code(50u);
    payload[0] = 0x33u;
    exec_dsl("T1\nL2,1\n=\nC2,=\nT0\nD\n");

    current_track = cur_dir_trk;
    current_sector = 1u;
    while (current_track != 0u) {
        u1_to_saved();
        for (i = 0; i < 8u; ++i) {
            const unsigned char base = (unsigned char)(i * DIRECTORY_ENTRY_SIZE);
            if (saved_sec[(unsigned char)(base + 2u)] == DIR_CLOSED_REL &&
                saved_sec[(unsigned char)(base + 5u)] == DOS_CH('R') &&
                saved_sec[(unsigned char)(base + 6u)] == DOS_CH('L')) {
                current_track = saved_sec[(unsigned char)(base + 3u)];
                current_sector = saved_sec[(unsigned char)(base + 4u)];
                goto walk_look;
            }
        }
        current_track = saved_sec[0];
        current_sector = saved_sec[1];
    }
walk_look:
    for (;;) {
        u1_to_saved();
        if (saved_sec[0] == 0u) {
            break;
        }
        current_track = saved_sec[0];
        current_sector = saved_sec[1];
    }
    copy_saved_to_payload();
    payload[0] = cur_geom_ptr->track_limit;
    payload[1] = 0u;
    u2_from_payload();
    exec_dsl("C=\n=I0\n");

    current_track = cur_geom_ptr->track_limit;
    current_sector = 0u;
    drive_long_timeout(1);
    cmd_send("C0:RBD=0:RLK");
    st_ts(66u);
    exec_dsl("#1,1 S0:RBD\n");
    current_track = cur_geom_ptr->track_limit;
    current_sector = 0u;
    cmd_send("S0:RLK");
    st_ts(66u);
    exec_dsl("=V0\nT0\n+\n");

    /* Verify ROM 4 LD15 ($F356) and SV5 ($F6E3) entry signatures, then exercise SAVE, VERIFY, and LOAD. */
    {
        static const unsigned char rom4_sig[8] = {0xa5u, 0xd4u, 0xd0u, 0x03u, 0xa5u, 0xd4u, 0xd0u, 0x05u};
        for (i = 0; i < count_of(rom4_sig); ++i) {
            const unsigned char got_rom = PEEK((i < 4u ? ROM4_LD15_ADDR : (ROM4_SV5_ADDR - 4u)) + i);
            if (got_rom != rom4_sig[i]) {
                byte_index = i;
                fail(DT_ERR_KERNAL, rom4_sig[i], got_rom);
            }
        }
    }

    cmd_buf[0] = '0';
    cmd_buf[1] = ':';
    cmd_buf[2] = DOS_CH('K');
    cmd_buf[3] = DOS_CH('P');
    cmd_buf[4] = 0u;
    fill_cur_bin(KERNAL_PRG_SIZE);
    POKE(PET_DEVICE, cur_dev);
    run_kernal_op(KERNAL_OP_SAVE, 0u);
    run_kernal_op(KERNAL_OP_VERIFY, STATUS_EOI);
    payload[0] ^= 1u;
    run_kernal_op(KERNAL_OP_VERIFY, STATUS_EOI | STATUS_VERIFY_ERR);

    /* Clear payload[], LOAD all 509 bytes via LD15, and VERIFY the loaded RAM image before regenerating payload[]. */
    i = 0;
    do {
        payload[i] = payload[RAW_SECTOR_SIZE + i] = 0u;
    } while (++i != 0u);
    run_kernal_op(KERNAL_OP_LOAD, STATUS_EOI);
    run_kernal_op(KERNAL_OP_VERIFY, STATUS_EOI);
    fill_cur_bin(KERNAL_PRG_SIZE);

    open_typed_file("KP", 'P', 'R', false);
    POKE(PET_DEVICE, cur_dev);
    drive_talk();
    drive_talk_secondary(SECONDARY_DATA_MASK | FILE_CHANNEL);
    for (i = 0; i < 2u; ++i) {
        const unsigned char exp_addr =
            i == 0u ? (unsigned char)(uintptr_t)payload : (unsigned char)((uintptr_t)payload >> 8);
        const unsigned char got_addr = drive_acptr();
        if (got_addr != exp_addr) {
            byte_index = i;
            fail(DT_ERR_KERNAL, exp_addr, got_addr);
        }
    }
    recv_body_check(KERNAL_PRG_SIZE, KERNAL_PRG_SIZE, DT_ERR_FILE_READBACK);
    drive_untalk();
    close_ch2_ok();

    /* Leave a closed USR file alongside R.../L... (SEQ), KP (PRG), and R127 (REL) for DUPLICATE and image audit. */
    write_smoke_cur('U');
    complete_test();
}

/** Execute one complete qualification pass across all eight virtual drive slots. */
static void run_pass(void) {
    static const char boundary_types[DT_BOUNDARY_TYPE_COUNT] = {'S', 'P', 'U'};
    unsigned char i;
    unsigned char j;
    unsigned char k;

    /* Reset pass-level progress counters and print the destructive suite banner. */
    success_count = 0;
    test_number = 0;
    timeout_stage = 0;
    previous_device = 0;
    current_slot_idx = TARGET_DIAG_SLOT_NONE;
    for (i = 0; i < DT_UNIT_COUNT; ++i) {
        last_drive_by_unit[i] = 0u;
    }

    clear_screen();
    cputs("DRIVE TEST (DESTRUCTIVE)\r\n");
    cputs("DEVICES 8-11, DRIVES 0-1\r\n");

    /* Format all eight slots and run per-slot directory, BAM, file, block, and REL smoke checks. */
    for (i = 0; i < DT_SLOT_COUNT; ++i) {
        begin_idx(DT_PHASE_FULL_FORMAT, i);
        if (cur_dev != previous_device) {
            listen_text(SECONDARY_CMD_OPEN, 0);
            previous_device = cur_dev;
        }
        exec_dsl("T1\n=N%d:%n,%i\nT0\n");
        complete_test();
    }
    for (i = 0; i < DT_SLOT_COUNT; ++i) {
        use_idx(i);
        smoke_slot();
    }

    /* Verify cross-unit and alternating dual-drive stream isolation, then cross-drive COPY/concat. */
    for (i = 0; i < DT_UNIT_ISO_COUNT; ++i) {
        check_isolation_idx(dt_unit_iso_slots[i], DT_PHASE_UNIT_ISO);
    }
    for (i = 0; i < DT_SLOT_COUNT; i += DT_DRIVES_PER_DEVICE) {
        for (j = 0; j < DT_DRIVE_ISO_PASSES; ++j) {
            check_isolation_idx((unsigned char)(i + (j & 1u)), DT_PHASE_DRIVE_ISO);
        }
    }

    for (i = 0; i < DT_SLOT_COUNT; i += DT_DRIVES_PER_DEVICE) {
        pair_idx = i;
        test_cross_copy();
        begin_idx(DT_PHASE_CROSS_CONCAT, (unsigned char)(i + 1u));
        exec_dsl(
            "=C1:JOIN=0:%0,1:%1\nX2\n"
            "+\n=C1:JOIN=1:JOIN,0:%0\nX3\n"
            "+\n=C1:MIX=0:%0,1:%p\nX0:MIX\n"
            "+\n=C1:PMIX=1:%p,0:%0\nX1:PMIX\n"
            "+\n!62 C1:JOIN=1:%1,1:NO\nX3\n"
            "+\n!63 C1:JOIN=1:%1,1:%1\nX3\n"
            "+\n!64 C1:%p=1:%p,1:%1\nKPP,13\n");
        complete_test();
        check_isolation_idx(i, DT_PHASE_CONCAT_SOURCE);
        check_isolation_idx((unsigned char)(i + 1u), DT_PHASE_CONCAT_PEER);
    }

    /* Exercise 512-byte multi-sector SEQ streams, baseline REL suites, and raw U1/U2/UA/UB blocks. */
    for (i = 0; i < DT_SLOT_COUNT; ++i) {
        begin_idx(DT_PHASE_MULTI_SEQ, i);
        fmt_char = 'L';
        fill_cur(LONG_PAYLOAD_SIZE);
        write_seq_cur(0, LONG_PAYLOAD_SIZE);
        read_seq_cur(0, LONG_PAYLOAD_SIZE, DT_ERR_LONG_READBACK);
        complete_test();
    }

    for (i = 0; i < DT_REP_SLOT_COUNT; ++i) {
        use_idx(dt_rep_slots[i]);
        for (j = 0; j < count_of(rel_length_cases); ++j) {
            run_rel_case(&rel_length_cases[j]);
        }
        test_rel_growth();
        test_rel_side_boundary();
    }

    for (i = 0; i < DT_SLOT_COUNT; ++i) {
        begin_idx(DT_PHASE_RAW_BLOCK, i);
        raw_block_at(false, 1u, 2u);
        if (cur_drv == 0u && cur_dev != DT_DEVICE_LAST) {
            raw_block_at(true, 1u, 3u);
        }
        if (cur_geom == DT_GEOM_D82) {
            raw_block_at(false, DOS8250_LAST_TRACK, DOS8250_LAST_SECTOR);
        }
        complete_test();
    }

    /* Run sector-boundary lengths, append/replace, wildcard scratch, B-A/B-F, quick NEW, and zone sweeps. */
    for (i = 0; i < DT_REP_SLOT_COUNT; ++i) {
        use_idx(dt_rep_slots[i]);
        for (j = 0; j < DT_BOUNDARY_LEN_COUNT; ++j) {
            for (k = 0; k < DT_BOUNDARY_TYPE_COUNT; ++k) {
                test_file_boundary(j, boundary_types[k]);
            }
            if (j == 0) {
                test_append_and_replace();
            }
        }
        begin_phase(DT_PHASE_SCRATCH_Q);
        exec_dsl("#1,8 S%d:P?\nKPP,13\n+\n#1,1 S%d:P*\nKUU,13\n+\n=B-F:%a0\n=B-A:%a0\n");
        current_track = 1u;
        current_sector = 1u;
        cmd_fmt("B-A:%a0");
        st_ts(65u);
        exec_dsl("=B-A:%a1\n=B-F:%a1\n=B-F:%a0\n=B-F:%a0\n=B-A:%a0\n=B-F:%a0\n+\n"
                 "=I%d\n=B-A:%a0\nT1\n=V%d\nT0\n=B-A:%a0\n=B-F:%a0\n");
        complete_test();
        check_isolation_idx(cur_idx, DT_PHASE_VALIDATE_FILE);
        test_quick_format();
        test_geometry_boundaries();
    }

    /* Run extended DOS parser, BAM/OPEN/directory, block/pool/reset, 24-ch bus, REL/KERNAL, and DUPLICATE suites. */
    for (i = 0; i < DT_REP_SLOT_COUNT; ++i) {
        pair_idx = dt_rep_slots[i];
        test_parser_and_aschex();
        test_geom_and_bam_version();
        test_open_and_directories();
        test_copy_val_limits();
    }
    for (i = 0; i < DT_REP_SLOT_COUNT; ++i) {
        pair_idx = dt_rep_slots[i];
        test_block_and_pool_resets();
    }
    test_bus_24ch_and_peer_iso();

    for (i = 0; i < DT_REP_SLOT_COUNT; ++i) {
        pair_idx = dt_rep_slots[i];
        test_rel_and_kernal();
    }

    for (i = 0; i < DT_SLOT_COUNT; i += DT_DRIVES_PER_DEVICE) {
        pair_idx = i;
        test_duplicate_pair();
    }

    /* Clear the progress row, print the pass summary, and publish TARGET_DIAG_STATE_PASSED. */
    clear_row(PROGRESS_ROW);
    cputs("DRIVE TEST PASSED\r\n");
    put_u16(success_count);
    cputs(" CHECKS PASSED\r\n");

    publish_snapshot(TARGET_DIAG_STATE_PASSED);
}

/** Use load-initialized attachment flags and run standalone or explicitly commanded cycles. */
int main(void) {
    /* The ROM has initialized the editor and IEEE ports before either launcher enters RUN. */
    host_attached = PEEK(TARGET_DIAG_HOST_FLAGS_ADDR) & TARGET_DIAG_HOST_ATTACHED;
    target_mailbox = PEEK(TARGET_DIAG_PET_LINE_LENGTH) > TARGET_DIAG_COLUMNS_40
                         ? TARGET_DIAG_MAILBOX_80_ADDR : TARGET_DIAG_MAILBOX_40_ADDR;
    if (!host_attached) {
        unsigned char i;
        for (i = 0; i < TARGET_DIAG_MAILBOX_SIZE; ++i) {
            POKE(target_mailbox + i, 0u);
        }
    }
    drive_long_timeout(0);
    drive_bus_release();

    /* Initialize target-owned fields without rewriting the host's queued command. */
    TARGET_STATUS(TARGET_DIAG_OFF_VERSION) = TARGET_DIAG_VERSION;

    /* Accept one command per cycle, leaving terminal status intact until explicitly retriggered. */
    for (;;) {
        if (host_attached) {
            target_diag_next_cycle();
        }
        success_count = 0;
        current_phase = TARGET_DIAG_PHASE_NONE;
        current_slot_idx = TARGET_DIAG_SLOT_NONE;
        publish_snapshot(TARGET_DIAG_STATE_RUNNING);
        run_pass();
        if (!host_attached) {
            return 0;
        }
    }
}
