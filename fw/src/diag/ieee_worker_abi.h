// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

/** SRAM load address and trampoline entry points for fw/src/diag/ieee_worker.s. */
#define IEEE_WORKER_LOAD_ADDR 0x0400u
#define IEEE_WORKER_PAD0_ADDR 0x0408u
#define IEEE_WORKER_PAD1_ADDR 0x040bu
#define IEEE_WORKER_CODE_MAX_BYTES 0x0300u
#define IEEE_WORKER_RESET_VECTOR_ADDR 0xfffcu

/** SRAM command/status mailbox and payload/result buffers shared with the 6502 worker. */
#define IEEE_WORKER_CMD_ADDR 0x0700u
#define IEEE_WORKER_CMD_OP_OFFSET 0u
#define IEEE_WORKER_CMD_ARG_OFFSET 1u
#define IEEE_WORKER_CMD_LEN_OFFSET 2u
#define IEEE_WORKER_CMD_NEXT_PAD_OFFSET 3u
#define IEEE_WORKER_CMD_FLAGS_OFFSET 4u
#define IEEE_WORKER_CMD_HEADER_BYTES 5u

#define IEEE_WORKER_PAYLOAD_ADDR 0x0710u
#define IEEE_WORKER_PAYLOAD_MAX_BYTES 240u
#define IEEE_WORKER_BUS_MAX_OPS (IEEE_WORKER_PAYLOAD_MAX_BYTES / 4u)

#define IEEE_WORKER_RESULT_ADDR 0x0800u
#define IEEE_WORKER_STATUS_MAX_BYTES 64u

/** Command selectors written to IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_OP_OFFSET. */
typedef enum {
    IEEE_WORKER_OP_DIO_SWEEP = 1,
    IEEE_WORKER_OP_BUS_SEQ = 2,
    IEEE_WORKER_OP_PROBE_LISTEN = 3,
    IEEE_WORKER_OP_SEND_CMD = 4,
    IEEE_WORKER_OP_READ_STATUS = 5,
    IEEE_WORKER_OP_START_TALK = 6,
} ieee_worker_op_t;

/** Absolute 6502 opcodes interpreted by IEEE_WORKER_OP_BUS_SEQ's zero-page thunk. */
typedef enum {
    IEEE_WORKER_BUS_ASL = 0x0eu,
    IEEE_WORKER_BUS_LSR = 0x4eu,
    IEEE_WORKER_BUS_STA = 0x8du,
    IEEE_WORKER_BUS_LDA = 0xadu,
    IEEE_WORKER_BUS_DEC = 0xceu,
    IEEE_WORKER_BUS_INC = 0xeeu,
} ieee_worker_bus_opcode_t;

/** Status flags published in IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_FLAGS_OFFSET. */
#define IEEE_WORKER_FLAG_EOI 0x40u
#define IEEE_WORKER_FLAG_NOT_PRESENT 0x80u
