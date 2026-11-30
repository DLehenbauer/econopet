/* SPDX-License-Identifier: CC0-1.0 */
/* https://github.com/dlehenbauer/econopet */

/*
 * ieee_worker.c -- Freestanding CC65 6502 helper for 'test ieee'.
 *
 * Executes 6502-side DIO/control sweeps, passive snoop/loopback checks,
 * RMW isolation probes, and ROM 4-aligned IEEE-488 controller handshakes
 * in SRAM ($0400) while stepped via bp_run_to_polling().
 */

#include <peekpoke.h>

#include "diag/ieee_worker_abi.h"

/* Physical PET PIA1, PIA2, and VIA register addresses. */
#define PIA1_PORTA 0xe810u
#define PIA1_CRA 0xe811u
#define PIA2_PORTA 0xe820u
#define PIA2_CRA 0xe821u
#define PIA2_PORTB 0xe822u
#define PIA2_CRB 0xe823u
#define VIA_PORTB 0xe840u
#define VIA_DDRB 0xe842u

/* Register control constants (keep VIA PB4 high so Cassette #2's active-low motor stays off). */
#define PIA_C1_POS_EDGE 0x02u
#define PIA_DATA_SELECT 0x04u
#define PIA_C2_LOW 0x34u
#define PIA_C2_HIGH 0x3cu
#define VIA_NDAC_IN 0x01u
#define VIA_NRFD_OUT 0x02u
#define VIA_ATN_OUT 0x04u
#define VIA_CASS_WRITE 0x08u
#define VIA_CASS2_MOTOR 0x10u
#define VIA_NRFD_IN 0x40u
#define VIA_DAV_IN 0x80u
#define VIA_CASS_IDLE (VIA_CASS2_MOTOR | VIA_CASS_WRITE)
#define VIA_RELEASED_ORB (VIA_CASS_IDLE | VIA_ATN_OUT | VIA_NRFD_OUT)
#define VIA_CINT_DDRB (VIA_CASS_IDLE | VIA_ATN_OUT | VIA_NRFD_OUT)
#define PIA1_EOI_IN 0x40u

/* Bounded poll budget (~65k iterations > 500 ms at 1 MHz) preventing 6502 hangs on bus faults. */
#define HANDSHAKE_POLL_LIMIT 0xffffu

/* Volatile memory-mapped I/O helpers so cl65 -Os never elides side-effecting reads. */
#define IO_READ(addr) (*(volatile unsigned char*)(addr))
#define IO_WRITE(addr, val) (*(volatile unsigned char*)(addr) = (unsigned char)(val))

#define CMD_PTR ((volatile unsigned char*)IEEE_WORKER_CMD_ADDR)
#define PAYLOAD_PTR ((const unsigned char*)IEEE_WORKER_PAYLOAD_ADDR)
#define RESULT_PTR ((volatile unsigned char*)IEEE_WORKER_RESULT_ADDR)

static unsigned char idx;
static volatile unsigned char val;
static unsigned char state;
static unsigned char base_orb;
static unsigned char cra_target;
static unsigned int guard;

/** Configure PIA1, PIA2, and VIA for released IEEE-488 controller operation (PET CINT). */
static void cint_ieee(void) {
    IO_WRITE(PIA2_CRA, 0x00u);
    IO_WRITE(PIA2_CRB, 0x00u);
    IO_WRITE(PIA2_PORTA, 0x00u);
    IO_WRITE(PIA2_PORTB, 0xffu);
    IO_WRITE(PIA1_CRA, PIA_C2_HIGH);
    IO_WRITE(PIA2_CRA, PIA_C2_HIGH);
    IO_WRITE(PIA2_CRB, PIA_C2_HIGH);
    IO_WRITE(PIA2_PORTB, 0xffu);
    IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
    IO_WRITE(VIA_DDRB, VIA_CINT_DDRB);
}

/**
 * Handshake one logical byte onto PIA2 PB (`ob1src:ISOUR`), merging absent/timeout flags.
 *
 * ROM sources:
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L52-L76
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L94-L95
 */
static unsigned char isour(unsigned char byte) {
    if ((IO_READ(VIA_PORTB) & (VIA_NRFD_IN | VIA_NDAC_IN)) == (VIA_NRFD_IN | VIA_NDAC_IN)) {
        IO_WRITE(PIA2_PORTB, 0xffu);
        return IEEE_WORKER_FLAG_NOT_PRESENT;
    }

    IO_WRITE(PIA2_PORTB, (unsigned char)~byte);
    guard = HANDSHAKE_POLL_LIMIT;
    while ((IO_READ(VIA_PORTB) & VIA_NRFD_IN) == 0u) {
        if (--guard == 0u) {
            IO_WRITE(PIA2_PORTB, 0xffu);
            return IEEE_WORKER_FLAG_TIMEOUT;
        }
    }

    IO_WRITE(PIA2_CRB, PIA_C2_LOW);
    guard = HANDSHAKE_POLL_LIMIT;
    while ((IO_READ(VIA_PORTB) & VIA_NDAC_IN) == 0u) {
        if (--guard == 0u) {
            IO_WRITE(PIA2_CRB, PIA_C2_HIGH);
            IO_WRITE(PIA2_PORTB, 0xffu);
            return IEEE_WORKER_FLAG_TIMEOUT;
        }
    }

    IO_WRITE(PIA2_CRB, PIA_C2_HIGH);
    IO_WRITE(PIA2_PORTB, 0xffu);
    return 0x00u;
}

/**
 * Address device with LISTEN + SECND($6F) and release ATN via SCATN (`ob1src:LISTN`, `SECND`).
 *
 * ROM sources:
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L29-L51
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L77-L82
 */
static unsigned char listen_secnd15(unsigned char device) {
    unsigned char st = 0x00u;
    cint_ieee();
    IO_WRITE(VIA_PORTB, (unsigned char)(VIA_RELEASED_ORB & ~VIA_ATN_OUT));
    st |= isour((unsigned char)(0x20u | (device & 0x1fu)));
    st |= isour(0x6fu);
    IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
    return st;
}

/**
 * Assert ATN, wait for DAV high (`LIST4`), and send command byte $3F (`UNLSN`) or $5F (`UNTLK`).
 *
 * ROM sources:
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L44-L51
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L126-L133
 */
static unsigned char send_atn_terminator(unsigned char cmd) {
    unsigned char st;
    IO_WRITE(VIA_PORTB, (unsigned char)(VIA_RELEASED_ORB & ~VIA_ATN_OUT));
    IO_WRITE(PIA2_CRA, PIA_C2_HIGH);
    IO_WRITE(PIA2_CRB, PIA_C2_HIGH);
    guard = HANDSHAKE_POLL_LIMIT;
    while ((IO_READ(VIA_PORTB) & VIA_DAV_IN) == 0u) {
        if (--guard == 0u) {
            IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
            return IEEE_WORKER_FLAG_TIMEOUT;
        }
    }
    st = isour(cmd);
    IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
    return st;
}

/** Sweep all 256 DIO output bytes ($00..$FF) on PIA2 PB and record PIA2 PA into RESULT_PTR. */
static void op_dio_sweep(void) {
    IO_WRITE(PIA1_CRA, 0x00u);
    IO_WRITE(PIA1_PORTA, 0x0fu);
    cint_ieee();
    idx = 0u;
    do {
        IO_WRITE(PIA2_PORTB, idx);
        RESULT_PTR[idx] = IO_READ(PIA2_PORTA);
        ++idx;
    } while (idx != 0u);
}

/** Sweep all 32 {DAV, NRFD, EOI, ATN, NDAC} states on the 6502 and record receiver/edge samples. */
static void op_ctrl_sweep(void) {
    volatile ieee_worker_ctrl_sample_t* out = (volatile ieee_worker_ctrl_sample_t*)IEEE_WORKER_RESULT_ADDR;
    cint_ieee();
    for (state = 0u; state < 32u; ++state) {
        const unsigned char want_ndac = (state & 0x01u) != 0u;
        const unsigned char want_atn = (state & 0x02u) != 0u;
        const unsigned char want_eoi = (state & 0x04u) != 0u;
        const unsigned char want_nrfd = (state & 0x08u) != 0u;
        const unsigned char want_dav = (state & 0x10u) != 0u;

        base_orb = (unsigned char)(VIA_CASS_IDLE | (want_nrfd ? VIA_NRFD_OUT : 0x00u));
        cra_target = (unsigned char)((want_ndac ? PIA_C2_HIGH : PIA_C2_LOW) |
                                     (want_atn ? PIA_C1_POS_EDGE : 0x00u));

        IO_WRITE(PIA2_PORTB, 0xffu);
        IO_WRITE(PIA2_CRB, want_dav ? PIA_C2_HIGH : PIA_C2_LOW);
        IO_WRITE(PIA1_CRA, want_eoi ? PIA_C2_HIGH : PIA_C2_LOW);
        IO_WRITE(VIA_PORTB, (unsigned char)(base_orb | (want_atn ? 0x00u : VIA_ATN_OUT)));
        IO_WRITE(PIA2_CRA, cra_target);
        val = IO_READ(PIA2_PORTA);
        out[state].pre_cra = IO_READ(PIA2_CRA);
        IO_WRITE(VIA_PORTB, (unsigned char)(base_orb | (want_atn ? VIA_ATN_OUT : 0x00u)));
        out[state].post_cra = IO_READ(PIA2_CRA);
        out[state].via_pb = IO_READ(VIA_PORTB);
        out[state].pia1_pa = IO_READ(PIA1_PORTA);
    }
}

/** Write distinct guest values while virtual drives are disabled to test passive shadow snooping. */
static void op_snoop_write(void) {
    IO_WRITE(PIA2_CRA, 0x00u);
    IO_WRITE(PIA2_PORTA, 0x00u);
    IO_WRITE(PIA2_CRA, PIA_C2_HIGH);
    IO_WRITE(PIA2_PORTA, 0x5au);
    IO_WRITE(PIA2_CRB, 0x00u);
    IO_WRITE(PIA2_PORTB, 0xffu);
    IO_WRITE(PIA2_CRB, PIA_C2_HIGH);
    IO_WRITE(PIA2_PORTB, 0xa5u);
    IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
    IO_WRITE(VIA_DDRB, VIA_CINT_DDRB);
}

/** Verify un-isolated physical loopback for DIO=pattern plus ATN/DAV/NRFD/NDAC/EOI from the 6502. */
static void op_phys_loopback(unsigned char pattern) {
    volatile ieee_worker_loopback_sample_t* out = (volatile ieee_worker_loopback_sample_t*)IEEE_WORKER_RESULT_ADDR;
    IO_WRITE(PIA2_CRA, 0x00u);
    IO_WRITE(PIA2_PORTA, 0x00u);
    IO_WRITE(PIA2_CRA, PIA_C2_HIGH);
    IO_WRITE(PIA2_CRB, PIA_DATA_SELECT);
    IO_WRITE(PIA2_PORTB, pattern);
    IO_WRITE(PIA2_CRB, 0x00u);
    IO_WRITE(PIA2_PORTB, 0xffu);
    IO_WRITE(PIA2_CRB, PIA_C2_LOW);
    IO_WRITE(PIA2_CRA, PIA_C2_LOW);
    IO_WRITE(PIA1_CRA, PIA_C2_LOW);
    IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
    IO_WRITE(VIA_DDRB, VIA_CINT_DDRB);
    out->dio_driven = IO_READ(PIA2_PORTA);
    IO_WRITE(VIA_PORTB, VIA_CASS2_MOTOR);
    out->cra_after_atn = IO_READ(PIA2_CRA);
    out->via_low = IO_READ(VIA_PORTB);
    out->pia1_low = IO_READ(PIA1_PORTA);
    IO_WRITE(PIA2_PORTB, 0xffu);
    IO_WRITE(PIA2_CRB, PIA_C2_HIGH);
    IO_WRITE(PIA2_CRA, PIA_C2_HIGH);
    IO_WRITE(PIA1_CRA, PIA_C2_HIGH);
    IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
    out->dio_released = IO_READ(PIA2_PORTA);
}

/**
 * Probe post-SCATN VIA Port B ($41 = no addressed listener in ATN50) and retire with UNLISTEN.
 *
 * ROM sources:
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L80-L90
 */
static void op_probe_listen(unsigned char device) {
    (void)listen_secnd15(device);
    val = (unsigned char)(IO_READ(VIA_PORTB) & (VIA_NRFD_IN | VIA_NDAC_IN));
    (void)send_atn_terminator(0x3fu);
    CMD_PTR[IEEE_WORKER_CMD_FLAGS_OFFSET] = val;
}

/**
 * Send CMD_LEN payload bytes on channel 15 with EOI asserted only on the final byte (`LIST1`, `CIOUT`).
 *
 * ROM sources:
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L36-L44
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L117-L125
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L131-L133
 */
static void op_send_cmd(unsigned char device, unsigned char len) {
    unsigned char flags = listen_secnd15(device);
    for (idx = 0u; idx < len; ++idx) {
        if ((unsigned char)(idx + 1u) == len) {
            IO_WRITE(PIA1_CRA, PIA_C2_LOW);
        }
        flags |= isour(PAYLOAD_PTR[idx]);
        IO_WRITE(PIA1_CRA, PIA_C2_HIGH);
    }
    flags |= send_atn_terminator(0x3fu);
    CMD_PTR[IEEE_WORKER_CMD_FLAGS_OFFSET] = flags;
}

/**
 * Read channel-15 status via TALK + TKSA($6F) + ACPTR + UNTLK (`TALK`, `TKSA`, `ACPTR`, `UNTLK`).
 *
 * ROM sources:
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L27-L28
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L98-L104
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L113-L116
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L126-L130
 * https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L134-L162
 */
static void op_read_status(unsigned char device) {
    unsigned char flags = 0x00u;
    cint_ieee();
    IO_WRITE(VIA_PORTB, (unsigned char)(VIA_RELEASED_ORB & ~VIA_ATN_OUT));
    flags |= isour((unsigned char)(0x40u | (device & 0x1fu)));
    flags |= isour(0x6fu);
    if (flags != 0x00u) {
        IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
        CMD_PTR[IEEE_WORKER_CMD_LEN_OFFSET] = 0u;
        CMD_PTR[IEEE_WORKER_CMD_FLAGS_OFFSET] = flags;
        return;
    }

    /* TKATN: pull NDAC low before releasing ATN so the addressed talker waits on NRFD. */
    IO_WRITE(PIA2_CRA, PIA_C2_LOW);
    IO_WRITE(VIA_PORTB, VIA_CASS_IDLE);
    IO_WRITE(VIA_PORTB, (unsigned char)(VIA_RELEASED_ORB & ~VIA_NRFD_OUT));

    idx = 0u;
    while (idx < (unsigned char)(IEEE_WORKER_STATUS_MAX_BYTES - 1u)) {
        IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
        guard = HANDSHAKE_POLL_LIMIT;
        while ((IO_READ(VIA_PORTB) & VIA_DAV_IN) != 0u) {
            if (--guard == 0u) {
                flags |= IEEE_WORKER_FLAG_TIMEOUT;
                goto terminate_talk;
            }
        }

        IO_WRITE(VIA_PORTB, (unsigned char)(VIA_RELEASED_ORB & ~VIA_NRFD_OUT));
        if ((IO_READ(PIA1_PORTA) & PIA1_EOI_IN) == 0u) {
            flags |= IEEE_WORKER_FLAG_EOI;
        }
        RESULT_PTR[idx] = (unsigned char)~IO_READ(PIA2_PORTA);
        ++idx;
        IO_WRITE(PIA2_CRA, PIA_C2_HIGH);

        guard = HANDSHAKE_POLL_LIMIT;
        while ((IO_READ(VIA_PORTB) & VIA_DAV_IN) == 0u) {
            if (--guard == 0u) {
                flags |= IEEE_WORKER_FLAG_TIMEOUT;
                goto terminate_talk;
            }
        }
        IO_WRITE(PIA2_CRA, PIA_C2_LOW);
        if ((flags & IEEE_WORKER_FLAG_EOI) != 0u) {
            break;
        }
    }

terminate_talk:
    CMD_PTR[IEEE_WORKER_CMD_LEN_OFFSET] = idx;
    IO_WRITE(VIA_PORTB, VIA_CASS_IDLE);
    flags |= send_atn_terminator(0x5fu);
    CMD_PTR[IEEE_WORKER_CMD_FLAGS_OFFSET] = flags;
}

/** Hammer suppressed PIA2 and VIA IEEE registers (including address aliases) with stores and 6502 RMW opcodes. */
static void op_isolation_rmw(void) {
    /* Also probe aliased PIA2 ($E826 -> ORB/DDRB) and VIA ($E852 -> DDRB) addresses. */
    IO_WRITE(0xe827u, 0x00u);
    IO_WRITE(0xe826u, 0xffu);
    IO_WRITE(0xe852u, 0xffu);

    IO_WRITE(PIA2_CRB, PIA_C2_HIGH);
    IO_WRITE(PIA2_PORTB, 0xffu);
    IO_WRITE(PIA2_CRA, 0x00u);
    IO_WRITE(PIA2_PORTA, 0xffu);
    __asm__("DEC $E820");
    IO_WRITE(PIA2_CRA, PIA_C2_LOW);
    IO_WRITE(PIA2_PORTA, 0x00u);
    __asm__("INC $E820");
    IO_WRITE(PIA2_CRB, 0x00u);
    IO_WRITE(PIA2_PORTB, 0xffu);
    __asm__("LSR $E822");
    IO_WRITE(PIA2_CRB, PIA_C2_LOW);
    IO_WRITE(PIA2_PORTB, 0x00u);
    __asm__("ASL $E822");
    IO_WRITE(VIA_DDRB, 0xffu);
    __asm__("DEC $E842");
    IO_WRITE(VIA_PORTB, VIA_CASS2_MOTOR);
    IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
    IO_WRITE(VIA_PORTB, VIA_CASS2_MOTOR);
}

/** Address device as talker on channel with NDAC=0 and NRFD=1 so a staged TX byte asserts DAV/EOI. */
static void op_start_talk(unsigned char device, unsigned char channel) {
    unsigned char flags = 0x00u;
    cint_ieee();
    IO_WRITE(PIA1_PORTA, 0x05u);
    IO_WRITE(VIA_PORTB, (unsigned char)(VIA_RELEASED_ORB & ~VIA_ATN_OUT));
    flags |= isour((unsigned char)(0x40u | (device & 0x1fu)));
    flags |= isour((unsigned char)(0x60u | (channel & 0x1fu)));
    IO_WRITE(PIA2_CRA, PIA_C2_LOW);
    IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
    CMD_PTR[IEEE_WORKER_CMD_FLAGS_OFFSET] = flags;
}

/** Perform back-to-back 6502 reads across claimed PIA2, VIA, and PIA1 registers, plus an INC $E810 RMW. */
static void op_claimed_reads(void) {
    volatile ieee_worker_claimed_reads_t* out = (volatile ieee_worker_claimed_reads_t*)IEEE_WORKER_RESULT_ADDR;
    out->pia2_ora0 = IO_READ(PIA2_PORTA);
    out->pia2_cra = IO_READ(PIA2_CRA);
    out->pia2_orb = IO_READ(PIA2_PORTB);
    out->pia2_crb = IO_READ(PIA2_CRB);
    out->via_pb = IO_READ(VIA_PORTB);
    out->via_ddrb = IO_READ(VIA_DDRB);
    out->pia1_pa = IO_READ(PIA1_PORTA);
    /* Exercise 60 Hz PET keyboard-scan RMW (INC $E810) while virtual DAV/EOI remain asserted. */
    __asm__("INC $E810");
    out->pia2_ora1 = IO_READ(PIA2_PORTA);
}

/** Program active physical bus state (arg==0) or isolated guest shadow update (arg!=0). */
static void op_hot_park_setup(unsigned char shadow_phase) {
    if (shadow_phase == 0u) {
        IO_WRITE(PIA2_CRA, 0x00u);
        IO_WRITE(PIA2_PORTA, 0x00u);
        IO_WRITE(PIA2_CRA, PIA_C2_LOW);
        IO_WRITE(PIA2_CRB, 0x00u);
        IO_WRITE(PIA2_PORTB, 0xffu);
        IO_WRITE(PIA2_CRB, PIA_C2_LOW);
        IO_WRITE(PIA2_PORTB, 0x3cu);
        IO_WRITE(VIA_PORTB, VIA_CASS2_MOTOR);
        IO_WRITE(VIA_DDRB, VIA_CINT_DDRB);
    } else {
        IO_WRITE(PIA2_CRA, PIA_C2_HIGH);
        IO_WRITE(PIA2_CRB, PIA_C2_HIGH);
        IO_WRITE(PIA2_PORTB, 0xc3u);
        IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
        IO_WRITE(VIA_DDRB, VIA_CINT_DDRB);
    }
}

/** Dispatch the command in IEEE_WORKER_CMD_ADDR and return the next landing-pad selector (0 or 1). */
unsigned char ieee_worker_dispatch(void) {
    const unsigned char op = CMD_PTR[IEEE_WORKER_CMD_OP_OFFSET];
    const unsigned char arg = CMD_PTR[IEEE_WORKER_CMD_ARG_OFFSET];
    const unsigned char len = CMD_PTR[IEEE_WORKER_CMD_LEN_OFFSET];

    switch ((ieee_worker_op_t)op) {
    case IEEE_WORKER_OP_DIO_SWEEP:
        op_dio_sweep();
        break;
    case IEEE_WORKER_OP_CTRL_SWEEP:
        op_ctrl_sweep();
        break;
    case IEEE_WORKER_OP_SNOOP_WRITE:
        op_snoop_write();
        break;
    case IEEE_WORKER_OP_PHYS_LOOPBACK:
        op_phys_loopback(arg);
        break;
    case IEEE_WORKER_OP_PROBE_LISTEN:
        op_probe_listen(arg);
        break;
    case IEEE_WORKER_OP_SEND_CMD:
        op_send_cmd(arg, len);
        break;
    case IEEE_WORKER_OP_READ_STATUS:
        op_read_status(arg);
        break;
    case IEEE_WORKER_OP_ISOLATION_RMW:
        op_isolation_rmw();
        break;
    case IEEE_WORKER_OP_RELEASE_BUS:
        IO_WRITE(PIA2_CRA, PIA_C2_HIGH);
        IO_WRITE(PIA2_CRB, PIA_C2_HIGH);
        IO_WRITE(VIA_PORTB, VIA_RELEASED_ORB);
        break;
    case IEEE_WORKER_OP_START_TALK:
        op_start_talk(arg, len);
        break;
    case IEEE_WORKER_OP_CLAIMED_READS:
        op_claimed_reads();
        break;
    case IEEE_WORKER_OP_READ_PIA1_PA:
        RESULT_PTR[0] = IO_READ(PIA1_PORTA);
        break;
    case IEEE_WORKER_OP_SHARED_CASS_IO:
        IO_WRITE(VIA_PORTB, arg);
        IO_WRITE(VIA_DDRB, len);
        if (PAYLOAD_PTR[0] != 0xffu) {
            IO_WRITE(PIA1_PORTA, PAYLOAD_PTR[0]);
        }
        RESULT_PTR[0] = IO_READ(VIA_DDRB);
        RESULT_PTR[1] = IO_READ(VIA_PORTB);
        break;
    case IEEE_WORKER_OP_HOT_PARK_SETUP:
        op_hot_park_setup(arg);
        break;
    }

    return CMD_PTR[IEEE_WORKER_CMD_NEXT_PAD_OFFSET];
}
