// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

/** SRAM load address and trampoline entry points for fw/src/diag/ieee_worker_entry.s. */
#define IEEE_WORKER_LOAD_ADDR 0x0400u
#define IEEE_WORKER_PAD0_ADDR 0x0410u
#define IEEE_WORKER_PAD1_ADDR 0x0413u
#define IEEE_WORKER_CODE_MAX_BYTES 0x0c00u
#define IEEE_WORKER_RESET_VECTOR_ADDR 0xfffcu

/** Shared SRAM command mailbox ($1200), payload ($1210), and result ($1300) windows. */
#define IEEE_WORKER_CMD_ADDR 0x1200u
#define IEEE_WORKER_CMD_OP_OFFSET 0u
#define IEEE_WORKER_CMD_ARG_OFFSET 1u
#define IEEE_WORKER_CMD_LEN_OFFSET 2u
#define IEEE_WORKER_CMD_NEXT_PAD_OFFSET 3u
#define IEEE_WORKER_CMD_FLAGS_OFFSET 4u
#define IEEE_WORKER_CMD_HEADER_BYTES 5u

#define IEEE_WORKER_PAYLOAD_ADDR 0x1210u
#define IEEE_WORKER_PAYLOAD_MAX_BYTES 64u

#define IEEE_WORKER_RESULT_ADDR 0x1300u
#define IEEE_WORKER_STATUS_MAX_BYTES 64u

/** Command selectors written to IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_OP_OFFSET. */
typedef enum {
    IEEE_WORKER_OP_DIO_SWEEP = 1,
    IEEE_WORKER_OP_CTRL_SWEEP = 2,
    IEEE_WORKER_OP_SNOOP_WRITE = 3,
    IEEE_WORKER_OP_PHYS_LOOPBACK = 4,
    IEEE_WORKER_OP_PROBE_LISTEN = 5,
    IEEE_WORKER_OP_SEND_CMD = 6,
    IEEE_WORKER_OP_READ_STATUS = 7,
    IEEE_WORKER_OP_ISOLATION_RMW = 8,
    IEEE_WORKER_OP_RELEASE_BUS = 9,
    IEEE_WORKER_OP_START_TALK = 10,
    IEEE_WORKER_OP_CLAIMED_READS = 11,
    IEEE_WORKER_OP_READ_PIA1_PA = 12,
    IEEE_WORKER_OP_SHARED_CASS_IO = 13,
    IEEE_WORKER_OP_HOT_PARK_SETUP = 14,
} ieee_worker_op_t;

/** Status flags published in IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_FLAGS_OFFSET. */
#define IEEE_WORKER_FLAG_TIMEOUT 0x02u
#define IEEE_WORKER_FLAG_EOI 0x40u
#define IEEE_WORKER_FLAG_NOT_PRESENT 0x80u

/** Per-state 6502 observation recorded by IEEE_WORKER_OP_CTRL_SWEEP (32 entries at RESULT_ADDR). */
typedef struct {
    unsigned char pre_cra;
    unsigned char post_cra;
    unsigned char via_pb;
    unsigned char pia1_pa;
} ieee_worker_ctrl_sample_t;

/** 6502 observation recorded by IEEE_WORKER_OP_PHYS_LOOPBACK at RESULT_ADDR. */
typedef struct {
    unsigned char dio_driven;
    unsigned char cra_after_atn;
    unsigned char via_low;
    unsigned char pia1_low;
    unsigned char dio_released;
} ieee_worker_loopback_sample_t;

/** 6502 register reads recorded by IEEE_WORKER_OP_CLAIMED_READS at RESULT_ADDR. */
typedef struct {
    unsigned char pia2_ora0;
    unsigned char pia2_cra;
    unsigned char pia2_orb;
    unsigned char pia2_crb;
    unsigned char via_pb;
    unsigned char via_ddrb;
    unsigned char pia1_pa;
    unsigned char pia2_ora1;
} ieee_worker_claimed_reads_t;
