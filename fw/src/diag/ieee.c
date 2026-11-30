// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "diag/ieee.h"

#include "breakpoint.h"
#include "cpu.h"
#include "diag/ieee_worker_abi.h"
#include "diag/scratch.h"
#include "driver.h"
#include "fatal.h"
#include "hardware_contract.h"
#include "ieee/diskimage_file.h"
#include "ieee/ieee_drive.h"
#include "ieee/ieee_protocol.h"
#include "menu/menu_browser.h"
#include "pet.h"
#include "system/system.h"

/** Unformatted zero-filled D64 scratch container cycled across slots 0..7 in Suite 2. */
#define IEEE_DIAG_SCRATCH_PATH (DIAG_SCRATCH_TMP_DIR "/ieee-iso.d64")

/** Total virtual drive slots across units 8..11 and drives 0..1. */
#define IEEE_DIAG_SLOT_COUNT 8u
#define IEEE_DIAG_FIRST_UNIT_ADDR 8u
#define IEEE_DIAG_UNMOUNTED_PRINTER_ADDR 4u

/** Reset pulse and post-halt bus-settle delays in microseconds. */
#define RESET_PULSE_US 4u
#define CPU_HALT_SETTLE_US 4u
#define IDLE_SETTLE_SAMPLES 8u
#define CPU_STEP_TIMEOUT_US UINT64_C(50000)
#define CPU_DRIVE_TIMEOUT_US UINT64_C(2000000)

/** PIA control and Port A bit masks supplementing hardware_contract.h. */
#define PIA_CONTROL_C1_POS_EDGE_MASK 0x02u
#define PIA_CONTROL_C2_OUTPUT_MASK 0x20u
#define PIA_CONTROL_IRQ1_MASK 0x80u
#define PIA1_PORTA_CASS_SENSE_MASK 0x30u
#define PIA1_PORTA_EOI_IN_MASK 0x40u

/** VIA Port B and IFR/PCR bit masks supplementing hardware_contract.h. */
#define VIA_IFR_ADDR 0xe84du
#define VIA_PORTB_CASS_WRITE_MASK 0x08u
#define VIA_PORTB_CASS2_MOTOR_MASK 0x10u
#define VIA_PCR_CB1_POS_EDGE_MASK 0x10u
#define VIA_IFR_CB1_MASK 0x10u
#define VIA_PORTB_CINT_DDRB (ECONOPET_VIA_PORTB_CASS_OUT_MASK | ECONOPET_VIA_PORTB_IEEE_OUT_MASK)
#define VIA_PORTB_RELEASED_ORB (VIA_PORTB_CASS2_MOTOR_MASK | VIA_PORTB_CASS_WRITE_MASK | ECONOPET_VIA_PORTB_IEEE_OUT_MASK)

/** Open-collector bus byte constants. */
#define IEEE_BUS_ALL_LOW 0x00u
#define IEEE_BUS_ALL_HIGH 0xffu

/** Bit layout for the 32-state {DAV, NRFD, EOI, ATN, NDAC} control-line sweep. */
#define CTRL_STATE_NDAC_MASK 0x01u
#define CTRL_STATE_ATN_MASK 0x02u
#define CTRL_STATE_EOI_MASK 0x04u
#define CTRL_STATE_NRFD_MASK 0x08u
#define CTRL_STATE_DAV_MASK 0x10u
#define CTRL_STATE_COUNT 32u

/** Expected 4040 DOS 2.0 status strings for D64 virtual drives. */
#define STATUS_4040_POWER_ON "73,CBM DOS V2,00,00\r"
#define STATUS_4040_OK "00, OK,00,00\r"
#define STATUS_4040_UNMOUNTED_DRIVE "21,READ ERROR,18,00\r"

/** Pre-assembled 6502 SRAM helper image built from fw/src/diag/ieee_worker.s. */
static const uint8_t ieee_worker_blob[] = {
#include "diag/ieee_worker_blob.h"
};
_Static_assert(sizeof(ieee_worker_blob) <= IEEE_WORKER_CODE_MAX_BYTES, "ieee_worker_blob exceeds SRAM code window");

/** Controllable IEEE-488 lines exercised individually in the 13-line short matrix. */
typedef enum {
    IEEE_LINE_DIO1 = 0,
    IEEE_LINE_DIO2,
    IEEE_LINE_DIO3,
    IEEE_LINE_DIO4,
    IEEE_LINE_DIO5,
    IEEE_LINE_DIO6,
    IEEE_LINE_DIO7,
    IEEE_LINE_DIO8,
    IEEE_LINE_ATN,
    IEEE_LINE_DAV,
    IEEE_LINE_NRFD,
    IEEE_LINE_NDAC,
    IEEE_LINE_EOI,
    IEEE_LINE_COUNT,
} ieee_line_id_t;

/** Bus operation kind encoded into 4-byte descriptors for IEEE_WORKER_OP_BUS_SEQ. */
typedef enum {
    CPU_BUS_WRITE = IEEE_WORKER_BUS_STA,
    CPU_BUS_READ = IEEE_WORKER_BUS_LDA,
    CPU_BUS_INC = IEEE_WORKER_BUS_INC,
    CPU_BUS_DEC = IEEE_WORKER_BUS_DEC,
    CPU_BUS_ASL = IEEE_WORKER_BUS_ASL,
    CPU_BUS_LSR = IEEE_WORKER_BUS_LSR,
} cpu_bus_op_kind_t;

/** One 6502 memory-mapped I/O access executed by IEEE_WORKER_OP_BUS_SEQ. */
typedef struct {
    cpu_bus_op_kind_t kind;
    uint16_t addr;
    uint8_t value;
} cpu_bus_op_t;

/** Snapshot of physical IEEE-488 receiver levels and edge latches read over io_controller. */
typedef struct {
    uint8_t dio;
    bool dav;
    bool nrfd;
    bool ndac;
    bool eoi;
    bool atn_irq;
    bool srq_irq;
} physical_bus_sample_t;

/** Slot context passed to each static per-slot isolation case in Suite 2. */
typedef struct {
    uint8_t slot;
} slot_case_context_t;

static const char* const line_names[IEEE_LINE_COUNT] = {
    "DIO1", "DIO2", "DIO3", "DIO4", "DIO5", "DIO6", "DIO7",
    "DIO8", "ATN",  "DAV",  "NRFD", "NDAC", "EOI",
};

static const slot_case_context_t slot_contexts[IEEE_DIAG_SLOT_COUNT] = {
    {0u}, {1u}, {2u}, {3u}, {4u}, {5u}, {6u}, {7u},
};

/** Active trampoline index (0 = $0408, 1 = $040B) where the halted 6502 is parked. */
static uint8_t active_pad;

/** Clear every firmware breakpoint entry while the CPU is halted. */
static void clear_all_breakpoints(void) {
    while (bp_count() > 0) {
        (void)bp_remove(bp_get(0)->addr);
    }
    bp_clear_halt();
}

/** Pulse hardware RESB/IFC and return to halted state with RESB released. */
static void pulse_hardware_reset(void) {
    set_cpu(CPU_RESET);
    sleep_us(RESET_PULSE_US);
    set_cpu(CPU_HALT);
    sleep_us(CPU_HALT_SETTLE_US);
}

/** Load ieee_worker_blob at $0400 and boot the 6502 to IEEE_WORKER_PAD0_ADDR without leaving RESB asserted. */
static void cpu_boot(void) {
    set_cpu(CPU_RESET);
    sleep_us(RESET_PULSE_US);
    set_cpu_type_machine(physical_cpu_present() ? CPU_PHYS_6502 : CPU_SOFT_6502, false);
    clear_all_breakpoints();

    const uint8_t reset_vec[] = {
        (uint8_t)(IEEE_WORKER_LOAD_ADDR & 0xffu),
        (uint8_t)(IEEE_WORKER_LOAD_ADDR >> 8u),
    };
    spi_write(IEEE_WORKER_LOAD_ADDR, ieee_worker_blob, sizeof(ieee_worker_blob));
    spi_write(IEEE_WORKER_RESET_VECTOR_ADDR, reset_vec, sizeof(reset_vec));

    // Run from reset until the CPU stretches on the first fetch of IEEE_WORKER_PAD0_ADDR.
    const bp_run_result_t result = bp_run_to(IEEE_WORKER_PAD0_ADDR, CPU_STEP_TIMEOUT_US);
    diag_check(result.status == bp_run_reached, "6502 failed to reach boot trampoline (status %d, addr $%04X)",
               (int)result.status, (unsigned)result.halt_address);
    sleep_us(CPU_HALT_SETTLE_US);
    active_pad = 0u;
}

/** Service virtual IEEE drives and refresh the diagnostic timer while polling for breakpoint completion. */
static void poll_virtual_drive_step(void* const context) {
    (void)context;
    ieee_drive_task();
    diag_refresh();
}

/** Execute one command in the resident 6502 SRAM worker without pulsing CPU_RESET. */
static void cpu_run_worker(const ieee_worker_op_t op, const uint8_t arg, const uint8_t len, const bool service_drive) {
    const uint8_t next_pad_idx = (uint8_t)(active_pad ^ 1u);
    const uint16_t next_pad_addr = next_pad_idx == 0u ? IEEE_WORKER_PAD0_ADDR : IEEE_WORKER_PAD1_ADDR;
    const uint8_t cmd_hdr[IEEE_WORKER_CMD_HEADER_BYTES] = {
        (uint8_t)op, arg, len, next_pad_idx, 0x00u,
    };
    spi_write(IEEE_WORKER_CMD_ADDR, cmd_hdr, sizeof(cmd_hdr));

    const bp_run_result_t result = bp_run_to_polling(next_pad_addr, service_drive ? CPU_DRIVE_TIMEOUT_US : CPU_STEP_TIMEOUT_US,
                                                     service_drive ? poll_virtual_drive_step : NULL, NULL);
    sleep_us(CPU_HALT_SETTLE_US);
    if (service_drive) {
        for (unsigned pass = 0u; pass < 8u; ++pass) {
            ieee_drive_task();
        }
    }
    diag_check(result.status == bp_run_reached, "6502 worker op %u did not complete (status %d, addr $%04X)",
               (unsigned)op, (int)result.status, (unsigned)result.halt_address);
    active_pad = next_pad_idx;
}

/** Execute an ordered list of 6502 I/O reads, writes, and RMW instructions, copying read results to reads_out. */
static void cpu_run_bus_ops(const cpu_bus_op_t* const ops, const size_t count, uint8_t* const reads_out) {
    vet(count > 0u && count <= IEEE_WORKER_BUS_MAX_OPS, "invalid 6502 bus-operation count");
    uint8_t payload[IEEE_WORKER_PAYLOAD_MAX_BYTES];
    size_t read_count = 0u;
    for (size_t i = 0u; i < count; ++i) {
        payload[i * 4u + 0u] = (uint8_t)ops[i].kind;
        payload[i * 4u + 1u] = (uint8_t)(ops[i].addr & 0xffu);
        payload[i * 4u + 2u] = (uint8_t)(ops[i].addr >> 8u);
        payload[i * 4u + 3u] = ops[i].value;
        if (ops[i].kind == CPU_BUS_READ) {
            ++read_count;
        }
    }
    spi_write(IEEE_WORKER_PAYLOAD_ADDR, payload, count * 4u);
    cpu_run_worker(IEEE_WORKER_OP_BUS_SEQ, (uint8_t)count, 0u, false);
    if (read_count > 0u && reads_out != NULL) {
        spi_read(IEEE_WORKER_RESULT_ADDR, read_count, reads_out);
    }
}

/** Configure physical PIA1, PIA2, and VIA for released un-isolated controller operation over io_controller. */
static void configure_mcu_controller_released(void) {
    // Configure PIA1 PA3:0 as keyboard outputs while keeping PA6 (EOI_IN) as an input and CA2 (EOI_OUT) high.
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA1_PORTA_ADDR, ECONOPET_PIA1_PORTA_KEY_MASK);
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    pet_io_write(ECONOPET_PIA1_PORTA_ADDR, ECONOPET_PIA1_PORTA_KEY_MASK);

    // Configure PIA2 PA as DIO inputs, PB as released ($FF) DIO outputs, and CA2/CB2 (NDAC/DAV) high.
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_PORTA_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_HIGH);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_HIGH);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);

    // Release ATN_OUT and NRFD_OUT while keeping ~CASS2_MOTOR (PB4) high so the motor stays off.
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB);
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, VIA_PORTB_CINT_DDRB);

    // Clear any latched CA1 (ATN_IN) and CB1 (SRQ_IN) edge flags by reading ORA and ORB.
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    (void)pet_io_read(ECONOPET_PIA2_PORTB_ADDR);
}

/** Sample physical IEEE-488 receiver levels and PIA2 edge flags without clearing IRQA1/IRQB1 first. */
static physical_bus_sample_t sample_physical_bus(void) {
    // Read CRA and CRB before ORA so IRQA1 and IRQB1 are observed prior to any port read.
    const uint8_t cra = pet_io_read(ECONOPET_PIA2_CRA_ADDR);
    const uint8_t crb = pet_io_read(ECONOPET_PIA2_CRB_ADDR);
    const uint8_t dio = pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    const uint8_t via_pb = pet_io_read(ECONOPET_VIA_PORTB_ADDR);
    const uint8_t pia1_pa = pet_io_read(ECONOPET_PIA1_PORTA_ADDR);
    return (physical_bus_sample_t){
        .dio = dio,
        .dav = (via_pb & ECONOPET_VIA_PORTB_DAV_IN_MASK) != 0u,
        .nrfd = (via_pb & ECONOPET_VIA_PORTB_NRFD_IN_MASK) != 0u,
        .ndac = (via_pb & ECONOPET_VIA_PORTB_NDAC_IN_MASK) != 0u,
        .eoi = (pia1_pa & PIA1_PORTA_EOI_IN_MASK) != 0u,
        .atn_irq = (cra & PIA_CONTROL_IRQ1_MASK) != 0u,
        .srq_irq = (crb & PIA_CONTROL_IRQ1_MASK) != 0u,
    };
}

/** Report the first mismatched DIO bit (1-based DIO1..DIO8) alongside full hex bytes. */
static void check_dio_byte(const char* const context, const uint8_t actual, const uint8_t expected) {
    if (actual == expected) {
        return;
    }
    const uint8_t diff = (uint8_t)(actual ^ expected);
    unsigned bad_dio = 1u;
    while (bad_dio <= ECONOPET_DATA_WIDTH && (diff & (uint8_t)(1u << (bad_dio - 1u))) == 0u) {
        ++bad_dio;
    }
    diag_fail("%s: DIO%u mismatch (expected $%02X, got $%02X)", context, bad_dio, (unsigned)expected, (unsigned)actual);
}

/** Arm physical PIA2 CA1 (ATN_IN) and CB1 (SRQ_IN) edge detectors while parked as inputs. */
static void arm_parked_pia2_edge_traps(const bool ca1_rising_edge) {
    const uint8_t cra = (uint8_t)(ECONOPET_PIA_CONTROL_DATA_SELECT_MASK |
                                  (ca1_rising_edge ? PIA_CONTROL_C1_POS_EDGE_MASK : 0x00u));
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, cra);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    (void)pet_io_read(ECONOPET_PIA2_PORTB_ADDR);
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) == 0u,
               "PIA2 CA1 (ATN_IN) flag did not clear while parking");
    diag_check((pet_io_read(ECONOPET_PIA2_CRB_ADDR) & PIA_CONTROL_IRQ1_MASK) == 0u,
               "PIA2 CB1 (SRQ_IN) flag did not clear while parking");
}

/** Verify physical PIA2 and VIA remain parked with all IEEE connector nets high and zero ATN/SRQ edges. */
static void verify_physical_isolated(const char* const stage, const uint8_t expected_via_ddrb) {
    // Sample edge latches and connector levels before switching PIA2 to inspect DDRA/DDRB.
    const uint8_t cra = pet_io_read(ECONOPET_PIA2_CRA_ADDR);
    const uint8_t crb = pet_io_read(ECONOPET_PIA2_CRB_ADDR);
    diag_check((cra & ECONOPET_PIA_CONTROL_DATA_SELECT_MASK) != 0u &&
                   (crb & ECONOPET_PIA_CONTROL_DATA_SELECT_MASK) != 0u,
               "%s: physical PIA2 left ORA/ORB data selection (CRA=$%02X, CRB=$%02X)", stage, (unsigned)cra,
               (unsigned)crb);
    diag_check((cra & PIA_CONTROL_IRQ1_MASK) == 0u, "%s: physical ATN glitched (PIA2 CRA=$%02X)", stage, (unsigned)cra);
    diag_check((crb & PIA_CONTROL_IRQ1_MASK) == 0u, "%s: spurious SRQ edge (PIA2 CRB=$%02X)", stage, (unsigned)crb);
    diag_check((cra & PIA_CONTROL_C2_OUTPUT_MASK) == 0u, "%s: physical PIA2 CA2 (NDAC) left input mode ($%02X)", stage,
               (unsigned)cra);
    diag_check((crb & PIA_CONTROL_C2_OUTPUT_MASK) == 0u, "%s: physical PIA2 CB2 (DAV) left input mode ($%02X)", stage,
               (unsigned)crb);

    const uint8_t dio = pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    check_dio_byte(stage, dio, IEEE_BUS_ALL_HIGH);

    const uint8_t via_ddrb = pet_io_read(ECONOPET_VIA_DDRB_ADDR);
    diag_check(via_ddrb == expected_via_ddrb, "%s: physical VIA DDRB expected $%02X, got $%02X", stage,
               (unsigned)expected_via_ddrb, (unsigned)via_ddrb);
    const uint8_t via_pb = pet_io_read(ECONOPET_VIA_PORTB_ADDR);
    diag_check((via_pb & ECONOPET_VIA_PORTB_IEEE_IN_MASK) == ECONOPET_VIA_PORTB_IEEE_IN_MASK,
               "%s: physical VIA IEEE inputs low ($%02X)", stage, (unsigned)via_pb);

    // Inspect physical PIA2 DDRA and DDRB, then restore ORA/ORB selection and re-arm edge traps.
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, (uint8_t)(cra & ~ECONOPET_PIA_CONTROL_DATA_SELECT_MASK));
    const uint8_t ddra = pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, (uint8_t)(cra & ECONOPET_PIA_CONTROL_WRITABLE_MASK));
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, (uint8_t)(crb & ~ECONOPET_PIA_CONTROL_DATA_SELECT_MASK));
    const uint8_t ddrb = pet_io_read(ECONOPET_PIA2_PORTB_ADDR);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, (uint8_t)(crb & ECONOPET_PIA_CONTROL_WRITABLE_MASK));
    (void)pet_io_read(ECONOPET_PIA2_PORTB_ADDR);
    diag_check(ddra == 0x00u, "%s: physical PIA2 DDRA leaked ($%02X)", stage, (unsigned)ddra);
    diag_check(ddrb == 0x00u, "%s: physical PIA2 DDRB leaked ($%02X)", stage, (unsigned)ddrb);
}

/** Verify physical PIA2 and VIA registers match the snooped guest shadows ($70008-$7000F) after unmount. */
static void verify_physical_restored_from_shadows(const char* const stage) {
    const uint8_t s_ddra = spi_read_at(ECONOPET_WB_IEEE_PIA2_DDRA_ADDR);
    const uint8_t s_cra = (uint8_t)(spi_read_at(ECONOPET_WB_IEEE_PIA2_CRA_ADDR) & ECONOPET_PIA_CONTROL_WRITABLE_MASK);
    const uint8_t s_orb = spi_read_at(ECONOPET_WB_IEEE_PIA2_ORB_ADDR);
    const uint8_t s_ddrb = spi_read_at(ECONOPET_WB_IEEE_PIA2_DDRB_ADDR);
    const uint8_t s_crb = (uint8_t)(spi_read_at(ECONOPET_WB_IEEE_PIA2_CRB_ADDR) & ECONOPET_PIA_CONTROL_WRITABLE_MASK);
    const uint8_t s_vorb = spi_read_at(ECONOPET_WB_IEEE_VIA_ORB_ADDR);
    const uint8_t s_vddrb = spi_read_at(ECONOPET_WB_IEEE_VIA_DDRB_ADDR);

    const uint8_t phys_vddrb = pet_io_read(ECONOPET_VIA_DDRB_ADDR);
    diag_check(phys_vddrb == s_vddrb, "%s: physical VIA DDRB expected $%02X, got $%02X", stage, (unsigned)s_vddrb,
               (unsigned)phys_vddrb);
    const uint8_t phys_vorb_mask = (uint8_t)(s_vddrb & (ECONOPET_VIA_PORTB_CASS_OUT_MASK | ECONOPET_VIA_PORTB_IEEE_OUT_MASK));
    const uint8_t phys_vpb = pet_io_read(ECONOPET_VIA_PORTB_ADDR);
    diag_check((phys_vpb & phys_vorb_mask) == (s_vorb & phys_vorb_mask),
               "%s: physical VIA PORTB outputs expected $%02X, got $%02X", stage, (unsigned)(s_vorb & phys_vorb_mask),
               (unsigned)(phys_vpb & phys_vorb_mask));

    const uint8_t phys_cra = (uint8_t)(pet_io_read(ECONOPET_PIA2_CRA_ADDR) & ECONOPET_PIA_CONTROL_WRITABLE_MASK);
    const uint8_t phys_crb = (uint8_t)(pet_io_read(ECONOPET_PIA2_CRB_ADDR) & ECONOPET_PIA_CONTROL_WRITABLE_MASK);
    diag_check(phys_cra == s_cra && phys_crb == s_crb,
               "%s: physical PIA2 CRA/CRB expected $%02X/$%02X, got $%02X/$%02X", stage, (unsigned)s_cra,
               (unsigned)s_crb, (unsigned)phys_cra, (unsigned)phys_crb);

    pet_io_write(ECONOPET_PIA2_CRA_ADDR, (uint8_t)(s_cra | ECONOPET_PIA_CONTROL_DATA_SELECT_MASK));
    const uint8_t phys_dio = pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    check_dio_byte(stage, phys_dio, (uint8_t)(s_orb | (uint8_t)~s_ddrb));

    pet_io_write(ECONOPET_PIA2_CRA_ADDR, (uint8_t)(s_cra & ~ECONOPET_PIA_CONTROL_DATA_SELECT_MASK));
    const uint8_t phys_ddra = pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, s_cra);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, (uint8_t)(s_crb & ~ECONOPET_PIA_CONTROL_DATA_SELECT_MASK));
    const uint8_t phys_ddrb = pet_io_read(ECONOPET_PIA2_PORTB_ADDR);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, s_crb);
    diag_check(phys_ddra == s_ddra && phys_ddrb == s_ddrb,
               "%s: physical PIA2 DDRA/DDRB expected $%02X/$%02X, got $%02X/$%02X", stage, (unsigned)s_ddra,
               (unsigned)s_ddrb, (unsigned)phys_ddra, (unsigned)phys_ddrb);
}

/** Drive a 5-bit {DAV, NRFD, EOI, ATN, NDAC} control state over io_controller and verify all loopbacks. */
static void verify_mcu_control_state(const uint8_t state) {
    const bool want_ndac = (state & CTRL_STATE_NDAC_MASK) != 0u;
    const bool want_atn = (state & CTRL_STATE_ATN_MASK) != 0u;
    const bool want_eoi = (state & CTRL_STATE_EOI_MASK) != 0u;
    const bool want_nrfd = (state & CTRL_STATE_NRFD_MASK) != 0u;
    const bool want_dav = (state & CTRL_STATE_DAV_MASK) != 0u;

    // Drive DAV, EOI, NRFD, and the opposite ATN level first so ATN makes a guaranteed active edge.
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, want_dav ? ECONOPET_PIA_CONTROL_C2_HIGH : ECONOPET_PIA_CONTROL_C2_LOW);
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, want_eoi ? ECONOPET_PIA_CONTROL_C2_HIGH : ECONOPET_PIA_CONTROL_C2_LOW);
    const uint8_t base_orb = (uint8_t)(VIA_PORTB_CASS2_MOTOR_MASK | VIA_PORTB_CASS_WRITE_MASK |
                                       (want_nrfd ? ECONOPET_VIA_PORTB_NRFD_OUT_MASK : 0x00u));
    pet_io_write(ECONOPET_VIA_PORTB_ADDR,
                 (uint8_t)(base_orb | (want_atn ? 0x00u : ECONOPET_VIA_PORTB_ATN_OUT_MASK)));

    // Select the matching CA1 edge polarity alongside NDAC, clear IRQA1/IRQB1, and confirm IRQA1 starts clear.
    const uint8_t cra_target = (uint8_t)((want_ndac ? ECONOPET_PIA_CONTROL_C2_HIGH : ECONOPET_PIA_CONTROL_C2_LOW) |
                                         (want_atn ? PIA_CONTROL_C1_POS_EDGE_MASK : 0x00u));
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, cra_target);
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    (void)pet_io_read(ECONOPET_PIA2_PORTB_ADDR);
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) == 0u,
               "ATN IRQA1 set before edge in control state $%02X", (unsigned)state);

    // Transition ATN to its target level and verify every receiver and edge latch.
    pet_io_write(ECONOPET_VIA_PORTB_ADDR,
                 (uint8_t)(base_orb | (want_atn ? ECONOPET_VIA_PORTB_ATN_OUT_MASK : 0x00u)));
    const physical_bus_sample_t sample = sample_physical_bus();
    check_dio_byte("control matrix DIO", sample.dio, IEEE_BUS_ALL_HIGH);
    diag_check(sample.dav == want_dav, "DAV mismatch in state $%02X: expected %u, got %u", (unsigned)state,
               (unsigned)want_dav, (unsigned)sample.dav);
    diag_check(sample.nrfd == want_nrfd,
               "NRFD mismatch in state $%02X: expected %u, got %u (disconnect any external IEEE device)",
               (unsigned)state, (unsigned)want_nrfd, (unsigned)sample.nrfd);
    diag_check(sample.eoi == want_eoi, "EOI mismatch in state $%02X: expected %u, got %u", (unsigned)state,
               (unsigned)want_eoi, (unsigned)sample.eoi);
    diag_check(sample.ndac == want_ndac,
               "NDAC mismatch in state $%02X: expected %u, got %u (disconnect any external IEEE device)",
               (unsigned)state, (unsigned)want_ndac, (unsigned)sample.ndac);
    diag_check(sample.atn_irq, "ATN %s edge not detected on PIA2 CA1 in state $%02X",
               want_atn ? "rising" : "falling", (unsigned)state);
    diag_check(!sample.srq_irq, "SRQ shorted or glitched in control state $%02X", (unsigned)state);
}

// ==========================================================================
// Suite 1: Physical IEEE-488 Port Self-Tests (virtual drives disabled)
// ==========================================================================

/** Verify passive bus termination holds all 12 level inputs high and ATN/SRQ edge latches quiet. */
static void case_port_idle_termination(const void* const context) {
    (void)context;
    diag_check(!ieee_drive_enabled(), "virtual drives unexpectedly enabled during port test");
    diag_check((spi_read_at(ECONOPET_WB_IEEE_CTRL_ADDR) & ECONOPET_IEEE_CTRL_RD_ENABLE_MASK) == 0u,
               "IEEE fabric enable bit set with no mounted drives");

    // Reset PIA1, PIA2, and VIA to all-inputs so passive termination alone defines bus levels.
    pulse_hardware_reset();
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);

    // Check both CA1/CB1 edge polarities across multiple samples to catch floating oscillation or clamped nets.
    for (unsigned polarity = 0u; polarity < 2u; ++polarity) {
        const uint8_t edge_bit = polarity != 0u ? PIA_CONTROL_C1_POS_EDGE_MASK : 0x00u;
        pet_io_write(ECONOPET_PIA2_CRA_ADDR, (uint8_t)(ECONOPET_PIA_CONTROL_DATA_SELECT_MASK | edge_bit));
        pet_io_write(ECONOPET_PIA2_CRB_ADDR, (uint8_t)(ECONOPET_PIA_CONTROL_DATA_SELECT_MASK | edge_bit));
        (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
        (void)pet_io_read(ECONOPET_PIA2_PORTB_ADDR);

        for (unsigned sample_idx = 0u; sample_idx < IDLE_SETTLE_SAMPLES; ++sample_idx) {
            const physical_bus_sample_t sample = sample_physical_bus();
            check_dio_byte("idle termination", sample.dio, IEEE_BUS_ALL_HIGH);
            diag_check(sample.dav, "idle DAV stuck low (check U16/U18/RN3/RN4 or disconnect external IEEE device)");
            diag_check(sample.nrfd, "idle NRFD stuck low (check U16/U18/RN3/RN4 or disconnect external IEEE device)");
            diag_check(sample.ndac, "idle NDAC stuck low (check U16/U18/RN3/RN4 or disconnect external IEEE device)");
            diag_check(sample.eoi, "idle EOI stuck low (check U16/U18/RN3/RN4 or disconnect external IEEE device)");
            diag_check(!sample.atn_irq, "spurious idle %s edge on ATN (PIA2 CA1)",
                       polarity != 0u ? "rising" : "falling");
            diag_check(!sample.srq_irq, "spurious idle %s edge on SRQ (PIA2 CB1)",
                       polarity != 0u ? "rising" : "falling");
        }
    }
}

/** Sweep all 256 DIO byte patterns and walk PIA2 DDRB bits to verify open-collector pull-ups. */
static void case_port_dio_sweep_and_ddr(const void* const context) {
    (void)context;
    pulse_hardware_reset();
    configure_mcu_controller_released();

    // Sweep $00..$FF on PIA2 ORB ($E822) and verify PIA2 PA ($E820) matches, mirroring cbm-burnin-tests.
    for (unsigned value = 0u; value <= IEEE_BUS_ALL_HIGH; ++value) {
        pet_io_write(ECONOPET_PIA2_PORTB_ADDR, (uint8_t)value);
        const physical_bus_sample_t sample = sample_physical_bus();
        check_dio_byte("DIO 8-bit sweep", sample.dio, (uint8_t)value);
        diag_check(sample.dav && sample.nrfd && sample.ndac && sample.eoi && !sample.atn_irq && !sample.srq_irq,
                   "control/SRQ disturbed during DIO=$%02X", value);
    }

    // Latch ORB=$00 and walk DDRB bits (0, 1<<b, $FF) so open-collector release is proven per DIO line.
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_LOW);
    check_dio_byte("DIO all-low latch", pet_io_read(ECONOPET_PIA2_PORTA_ADDR), IEEE_BUS_ALL_LOW);

    for (unsigned step = 0u; step <= ECONOPET_DATA_WIDTH + 1u; ++step) {
        const uint8_t ddrb = step == 0u                      ? 0x00u
                             : step <= ECONOPET_DATA_WIDTH   ? (uint8_t)(1u << (step - 1u))
                                                             : IEEE_BUS_ALL_HIGH;
        pet_io_write(ECONOPET_PIA2_CRB_ADDR, 0x00u);
        pet_io_write(ECONOPET_PIA2_PORTB_ADDR, ddrb);
        pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);

        const uint8_t actual = pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
        check_dio_byte("DIO DDRB open-collector gating", actual, (uint8_t)~ddrb);
    }

    // Restore released DIO outputs ($FF).
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_HIGH);
}

/** Run Commodore Diagnostic Clip per-signal checks, CA1 polarity checks, and all 32 control combinations. */
static void case_port_control_lines_and_matrix(const void* const context) {
    (void)context;
    pulse_hardware_reset();
    configure_mcu_controller_released();

    // Verify DAV (PIA2 CB2 -> VIA PB7) manual low, manual high, and input-mode release.
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_LOW);
    diag_check(!sample_physical_bus().dav, "DAV failed to assert low");
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    diag_check(sample_physical_bus().dav, "DAV failed to release in CB2 input mode");
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    diag_check(sample_physical_bus().dav, "DAV failed to release high");

    // Verify NRFD (VIA PB1 -> VIA PB6) output low, DDRB[1]=0 input release, and output high.
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, (uint8_t)(VIA_PORTB_RELEASED_ORB & ~ECONOPET_VIA_PORTB_NRFD_OUT_MASK));
    diag_check(!sample_physical_bus().nrfd, "NRFD failed to assert low");
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, (uint8_t)(VIA_PORTB_CINT_DDRB & ~ECONOPET_VIA_PORTB_NRFD_OUT_MASK));
    diag_check(sample_physical_bus().nrfd, "NRFD failed to release when VIA DDRB[1]=0");
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, VIA_PORTB_CINT_DDRB);
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB);
    diag_check(sample_physical_bus().nrfd, "NRFD failed to release high");

    // Verify NDAC (PIA2 CA2 -> VIA PB0) manual low, input-mode release, and manual high.
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW);
    diag_check(!sample_physical_bus().ndac, "NDAC failed to assert low");
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    diag_check(sample_physical_bus().ndac, "NDAC failed to release in CA2 input mode");
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    diag_check(sample_physical_bus().ndac, "NDAC failed to release high");

    // Verify EOI (PIA1 CA2 -> PIA1 PA6) manual low, input-mode release, and manual high.
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW);
    diag_check(!sample_physical_bus().eoi, "EOI failed to assert low");
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    diag_check(sample_physical_bus().eoi, "EOI failed to release in PIA1 CA2 input mode");
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    diag_check(sample_physical_bus().eoi, "EOI failed to release high");

    // Verify ATN (VIA PB2 -> PIA2 CA1) distinguishes falling vs rising edges and VIA DDRB[2] release.
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, (uint8_t)(VIA_PORTB_RELEASED_ORB & ~ECONOPET_VIA_PORTB_ATN_OUT_MASK));
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) != 0u,
               "ATN falling edge did not set PIA2 IRQA1");
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB);
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) == 0u,
               "ATN rising edge falsely triggered falling-mode PIA2 IRQA1");

    // Switch CA1 to rising-edge mode, clear IRQA1 first, drive ATN low, and confirm no false falling trigger.
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, (uint8_t)(ECONOPET_PIA_CONTROL_C2_HIGH | PIA_CONTROL_C1_POS_EDGE_MASK));
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, (uint8_t)(VIA_PORTB_RELEASED_ORB & ~ECONOPET_VIA_PORTB_ATN_OUT_MASK));
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) == 0u,
               "ATN falling edge falsely triggered rising-mode PIA2 IRQA1");
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, (uint8_t)(VIA_PORTB_CINT_DDRB & ~ECONOPET_VIA_PORTB_ATN_OUT_MASK));
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) != 0u,
               "ATN release via VIA DDRB[2]=0 did not set rising-mode PIA2 IRQA1");
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB);
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, VIA_PORTB_CINT_DDRB);

    // Sweep all 32 combinations of {DAV, NRFD, EOI, ATN, NDAC} with fresh IRQA1 edge verification per step.
    for (uint8_t state = 0u; state < CTRL_STATE_COUNT; ++state) {
        verify_mcu_control_state(state);
    }
    configure_mcu_controller_released();
}

/** Drive each of the 13 controllable IEEE signals low and high in isolation to detect pin-to-pin shorts. */
static void case_port_cross_short_matrix(const void* const context) {
    (void)context;
    pulse_hardware_reset();
    configure_mcu_controller_released();

    // Walking-0: pull exactly one of the 13 signals low while the other 12 remain high.
    for (unsigned line = 0u; line < IEEE_LINE_COUNT; ++line) {
        configure_mcu_controller_released();
        const uint8_t expected_dio = line <= IEEE_LINE_DIO8 ? (uint8_t)~(1u << line) : IEEE_BUS_ALL_HIGH;

        switch ((ieee_line_id_t)line) {
        case IEEE_LINE_DIO1:
        case IEEE_LINE_DIO2:
        case IEEE_LINE_DIO3:
        case IEEE_LINE_DIO4:
        case IEEE_LINE_DIO5:
        case IEEE_LINE_DIO6:
        case IEEE_LINE_DIO7:
        case IEEE_LINE_DIO8:
            pet_io_write(ECONOPET_PIA2_PORTB_ADDR, expected_dio);
            break;
        case IEEE_LINE_ATN:
            pet_io_write(ECONOPET_VIA_PORTB_ADDR,
                         (uint8_t)(VIA_PORTB_RELEASED_ORB & ~ECONOPET_VIA_PORTB_ATN_OUT_MASK));
            break;
        case IEEE_LINE_DAV:
            pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_LOW);
            break;
        case IEEE_LINE_NRFD:
            pet_io_write(ECONOPET_VIA_PORTB_ADDR,
                         (uint8_t)(VIA_PORTB_RELEASED_ORB & ~ECONOPET_VIA_PORTB_NRFD_OUT_MASK));
            break;
        case IEEE_LINE_NDAC:
            pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW);
            break;
        case IEEE_LINE_EOI:
            pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW);
            break;
        case IEEE_LINE_COUNT:
            break;
        }

        const physical_bus_sample_t sample = sample_physical_bus();
        check_dio_byte(line_names[line], sample.dio, expected_dio);
        diag_check(sample.dav == (line != IEEE_LINE_DAV),
                   line == IEEE_LINE_DAV ? "DAV failed to pull low" : "driving %s low pulled DAV low",
                   line_names[line]);
        diag_check(sample.nrfd == (line != IEEE_LINE_NRFD),
                   line == IEEE_LINE_NRFD ? "NRFD failed to pull low" : "driving %s low pulled NRFD low",
                   line_names[line]);
        diag_check(sample.ndac == (line != IEEE_LINE_NDAC),
                   line == IEEE_LINE_NDAC ? "NDAC failed to pull low" : "driving %s low pulled NDAC low",
                   line_names[line]);
        diag_check(sample.eoi == (line != IEEE_LINE_EOI),
                   line == IEEE_LINE_EOI ? "EOI failed to pull low" : "driving %s low pulled EOI low",
                   line_names[line]);
        diag_check(sample.atn_irq == (line == IEEE_LINE_ATN), "driving %s low %s ATN edge", line_names[line],
                   line == IEEE_LINE_ATN ? "missed" : "coupled into");
        diag_check(!sample.srq_irq, "driving %s low coupled into SRQ", line_names[line]);
    }

    // Walking-1: pull all 13 lines low and arm rising-edge traps first, then release one line high at a time.
    for (unsigned line = 0u; line < IEEE_LINE_COUNT; ++line) {
        pet_io_write(ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_LOW);
        pet_io_write(ECONOPET_PIA2_CRB_ADDR, (uint8_t)(ECONOPET_PIA_CONTROL_C2_LOW | PIA_CONTROL_C1_POS_EDGE_MASK));
        pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW);
        pet_io_write(ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_CASS2_MOTOR_MASK);
        pet_io_write(ECONOPET_PIA2_CRA_ADDR, (uint8_t)(ECONOPET_PIA_CONTROL_C2_LOW | PIA_CONTROL_C1_POS_EDGE_MASK));
        (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
        (void)pet_io_read(ECONOPET_PIA2_PORTB_ADDR);

        // Release only the selected signal high so any coupled rising edge on ATN or SRQ is captured.
        switch ((ieee_line_id_t)line) {
        case IEEE_LINE_DIO1:
        case IEEE_LINE_DIO2:
        case IEEE_LINE_DIO3:
        case IEEE_LINE_DIO4:
        case IEEE_LINE_DIO5:
        case IEEE_LINE_DIO6:
        case IEEE_LINE_DIO7:
        case IEEE_LINE_DIO8:
            pet_io_write(ECONOPET_PIA2_PORTB_ADDR, (uint8_t)(1u << line));
            break;
        case IEEE_LINE_ATN:
            pet_io_write(ECONOPET_VIA_PORTB_ADDR,
                         (uint8_t)(VIA_PORTB_CASS2_MOTOR_MASK | ECONOPET_VIA_PORTB_ATN_OUT_MASK));
            break;
        case IEEE_LINE_DAV:
            pet_io_write(ECONOPET_PIA2_CRB_ADDR,
                         (uint8_t)(ECONOPET_PIA_CONTROL_C2_HIGH | PIA_CONTROL_C1_POS_EDGE_MASK));
            break;
        case IEEE_LINE_NRFD:
            pet_io_write(ECONOPET_VIA_PORTB_ADDR,
                         (uint8_t)(VIA_PORTB_CASS2_MOTOR_MASK | ECONOPET_VIA_PORTB_NRFD_OUT_MASK));
            break;
        case IEEE_LINE_NDAC:
            pet_io_write(ECONOPET_PIA2_CRA_ADDR,
                         (uint8_t)(ECONOPET_PIA_CONTROL_C2_HIGH | PIA_CONTROL_C1_POS_EDGE_MASK));
            break;
        case IEEE_LINE_EOI:
            pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
            break;
        case IEEE_LINE_COUNT:
            break;
        }

        const physical_bus_sample_t sample = sample_physical_bus();
        const uint8_t expected_dio = line <= IEEE_LINE_DIO8 ? (uint8_t)(1u << line) : IEEE_BUS_ALL_LOW;
        check_dio_byte(line_names[line], sample.dio, expected_dio);
        diag_check(sample.dav == (line == IEEE_LINE_DAV), "walking-1 %s: DAV expected %u, got %u", line_names[line],
                   (unsigned)(line == IEEE_LINE_DAV), (unsigned)sample.dav);
        diag_check(sample.nrfd == (line == IEEE_LINE_NRFD), "walking-1 %s: NRFD expected %u, got %u", line_names[line],
                   (unsigned)(line == IEEE_LINE_NRFD), (unsigned)sample.nrfd);
        diag_check(sample.ndac == (line == IEEE_LINE_NDAC), "walking-1 %s: NDAC expected %u, got %u", line_names[line],
                   (unsigned)(line == IEEE_LINE_NDAC), (unsigned)sample.ndac);
        diag_check(sample.eoi == (line == IEEE_LINE_EOI), "walking-1 %s: EOI expected %u, got %u", line_names[line],
                   (unsigned)(line == IEEE_LINE_EOI), (unsigned)sample.eoi);
        diag_check(sample.atn_irq == (line == IEEE_LINE_ATN), "walking-1 %s: %s ATN rising edge", line_names[line],
                   line == IEEE_LINE_ATN ? "missed" : "coupled into");
        diag_check(!sample.srq_irq, "walking-1 %s: coupled into SRQ", line_names[line]);
    }

    configure_mcu_controller_released();
}

/** Run 6502 CPU passthrough DIO and control loopbacks and verify passive snoop shadow tracking. */
static void case_port_cpu_passthrough_and_snoop(const void* const context) {
    (void)context;
    cpu_boot();

    // Run the 256-byte DIO sweep in the resident 6502 worker and check every recorded byte.
    cpu_run_worker(IEEE_WORKER_OP_DIO_SWEEP, 0u, 0u, false);
    uint8_t observed_dio[256];
    spi_read(IEEE_WORKER_RESULT_ADDR, sizeof(observed_dio), observed_dio);
    for (unsigned value = 0u; value <= IEEE_BUS_ALL_HIGH; ++value) {
        check_dio_byte("6502 DIO sweep", observed_dio[value], (uint8_t)value);
    }

    // Sweep all 32 control combinations from the 6502 CPU and verify CPU-side readback.
    for (uint8_t state = 0u; state < CTRL_STATE_COUNT; ++state) {
        const bool want_ndac = (state & CTRL_STATE_NDAC_MASK) != 0u;
        const bool want_atn = (state & CTRL_STATE_ATN_MASK) != 0u;
        const bool want_eoi = (state & CTRL_STATE_EOI_MASK) != 0u;
        const bool want_nrfd = (state & CTRL_STATE_NRFD_MASK) != 0u;
        const bool want_dav = (state & CTRL_STATE_DAV_MASK) != 0u;
        const uint8_t base_orb = (uint8_t)(VIA_PORTB_CASS2_MOTOR_MASK | VIA_PORTB_CASS_WRITE_MASK |
                                           (want_nrfd ? ECONOPET_VIA_PORTB_NRFD_OUT_MASK : 0x00u));
        const uint8_t cra_target =
            (uint8_t)((want_ndac ? ECONOPET_PIA_CONTROL_C2_HIGH : ECONOPET_PIA_CONTROL_C2_LOW) |
                      (want_atn ? PIA_CONTROL_C1_POS_EDGE_MASK : 0x00u));

        const cpu_bus_op_t ops[] = {
            {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_HIGH},
            {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR,
             want_dav ? ECONOPET_PIA_CONTROL_C2_HIGH : ECONOPET_PIA_CONTROL_C2_LOW},
            {CPU_BUS_WRITE, ECONOPET_PIA1_CRA_ADDR,
             want_eoi ? ECONOPET_PIA_CONTROL_C2_HIGH : ECONOPET_PIA_CONTROL_C2_LOW},
            {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR,
             (uint8_t)(base_orb | (want_atn ? 0x00u : ECONOPET_VIA_PORTB_ATN_OUT_MASK))},
            {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, cra_target},
            {CPU_BUS_READ, ECONOPET_PIA2_PORTA_ADDR, 0u}, // Clear IRQA1
            {CPU_BUS_READ, ECONOPET_PIA2_CRA_ADDR, 0u},   // Pre-edge CRA
            {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR,
             (uint8_t)(base_orb | (want_atn ? ECONOPET_VIA_PORTB_ATN_OUT_MASK : 0x00u))},
            {CPU_BUS_READ, ECONOPET_PIA2_CRA_ADDR, 0u},   // Post-edge CRA
            {CPU_BUS_READ, ECONOPET_VIA_PORTB_ADDR, 0u},  // DAV/NRFD/NDAC
            {CPU_BUS_READ, ECONOPET_PIA1_PORTA_ADDR, 0u}, // EOI
        };
        uint8_t reads[5];
        cpu_run_bus_ops(ops, count_of(ops), reads);
        diag_check((reads[1] & PIA_CONTROL_IRQ1_MASK) == 0u, "6502 pre-edge IRQA1 set in state $%02X", (unsigned)state);
        diag_check((reads[2] & PIA_CONTROL_IRQ1_MASK) != 0u, "6502 missed ATN edge in state $%02X", (unsigned)state);
        diag_check((((reads[3] & ECONOPET_VIA_PORTB_DAV_IN_MASK) != 0u) == want_dav) &&
                       (((reads[3] & ECONOPET_VIA_PORTB_NRFD_IN_MASK) != 0u) == want_nrfd) &&
                       (((reads[3] & ECONOPET_VIA_PORTB_NDAC_IN_MASK) != 0u) == want_ndac) &&
                       (((reads[4] & PIA1_PORTA_EOI_IN_MASK) != 0u) == want_eoi),
                   "6502 control loopback mismatch in state $%02X (VIA=$%02X, PIA1=$%02X)", (unsigned)state,
                   (unsigned)reads[3], (unsigned)reads[4]);
    }

    // Write distinct guest values while disabled and verify ieee.sv passively snooped $70008-$7000F.
    const cpu_bus_op_t snoop_ops[] = {
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, 0x00u},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTA_ADDR, 0x00u},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTA_ADDR, 0x5au},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, 0x00u},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, 0xa5u},
        {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB},
        {CPU_BUS_WRITE, ECONOPET_VIA_DDRB_ADDR, VIA_PORTB_CINT_DDRB},
    };
    cpu_run_bus_ops(snoop_ops, count_of(snoop_ops), NULL);
    diag_check(spi_read_at(ECONOPET_WB_IEEE_PIA2_ORA_ADDR) == 0x5au &&
                   spi_read_at(ECONOPET_WB_IEEE_PIA2_DDRA_ADDR) == 0x00u &&
                   spi_read_at(ECONOPET_WB_IEEE_PIA2_CRA_ADDR) == ECONOPET_PIA_CONTROL_C2_HIGH &&
                   spi_read_at(ECONOPET_WB_IEEE_PIA2_ORB_ADDR) == 0xa5u &&
                   spi_read_at(ECONOPET_WB_IEEE_PIA2_DDRB_ADDR) == IEEE_BUS_ALL_HIGH &&
                   spi_read_at(ECONOPET_WB_IEEE_PIA2_CRB_ADDR) == ECONOPET_PIA_CONTROL_C2_HIGH &&
                   spi_read_at(ECONOPET_WB_IEEE_VIA_ORB_ADDR) == VIA_PORTB_RELEASED_ORB &&
                   spi_read_at(ECONOPET_WB_IEEE_VIA_DDRB_ADDR) == VIA_PORTB_CINT_DDRB,
               "passive IEEE shadow registers did not match 6502 writes");
    diag_check(pet_io_read(ECONOPET_PIA2_PORTA_ADDR) == 0xa5u, "physical DIO did not reflect 6502 $A5 output");
}

// ==========================================================================
// Suite 2: Virtual-Drive IEEE-488 Isolation Helpers & Cases
// ==========================================================================

/**
 * Probe whether virtual device (4 or 8..11) is present as a listener after ATN+LISTEN+SECND($6F)
 * and cleanly UNLISTEN afterward.
 */
static bool cpu_ieee_probe_listener(const uint8_t device) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L28-L85
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L139-L141
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L82-L90
    //
    // The 6502 worker sends LISTEN(device) + SECND($6F) + SCATN and records VIA PB & $41
    // (addressed virtual unit holds NRFD/NDAC low in ATN50, unaddressed units release both in ATN60).
    cpu_run_worker(IEEE_WORKER_OP_PROBE_LISTEN, device, 0u, true);
    const uint8_t flags = spi_read_at(IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_FLAGS_OFFSET);
    return flags != (ECONOPET_VIA_PORTB_NRFD_IN_MASK | ECONOPET_VIA_PORTB_NDAC_IN_MASK);
}

/** Send an ASCII command string on channel 15 (LISTEN + SECND $6F + data with final EOI + UNLISTEN). */
static void cpu_ieee_send_command(const uint8_t device, const char* const command) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L28-L85
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L139-L141
    //
    // Delegates LISTN + SECND($6F) + payload ISOUR (with final-byte EOI) + UNLSN to ieee_worker.s.
    const size_t cmd_len = strlen(command);
    vet(cmd_len > 0u && cmd_len <= 16u, "invalid diagnostic IEEE command length");
    spi_write(IEEE_WORKER_PAYLOAD_ADDR, (const uint8_t*)command, cmd_len);
    cpu_run_worker(IEEE_WORKER_OP_SEND_CMD, device, (uint8_t)cmd_len, true);
    diag_check(spi_read_at(IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_FLAGS_OFFSET) == 0x00u,
               "virtual unit %u rejected channel-15 command '%s'", (unsigned)device, command);
}

/** Read channel-15 status from virtual device via TALK + TKSA($6F) + ACPTR + UNTLK and assert exact match. */
static void cpu_ieee_expect_status(const uint8_t device, const char* const expected) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L104-L169
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L74-L106
    //
    // Delegates TALK + TKSA($6F) + ACPTR + UNTLK to ieee_worker.s and compares the full CR-terminated status.
    cpu_run_worker(IEEE_WORKER_OP_READ_STATUS, device, 0u, true);

    const uint8_t actual_len = spi_read_at(IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_LEN_OFFSET);
    const uint8_t flags = spi_read_at(IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_FLAGS_OFFSET);
    char actual[IEEE_WORKER_STATUS_MAX_BYTES];
    const size_t copy_len = actual_len < sizeof(actual) - 1u ? actual_len : sizeof(actual) - 1u;
    spi_read(IEEE_WORKER_RESULT_ADDR, copy_len, (uint8_t*)actual);
    actual[copy_len] = '\0';

    const size_t expected_len = strlen(expected);
    const size_t expected_print =
        (expected_len > 0u && expected[expected_len - 1u] == '\r') ? expected_len - 1u : expected_len;
    const size_t actual_print = (copy_len > 0u && actual[copy_len - 1u] == '\r') ? copy_len - 1u : copy_len;

    diag_check((flags & IEEE_WORKER_FLAG_EOI) != 0u, "unit %u status missing final EOI ('%.*s')", (unsigned)device,
               (int)actual_print, actual);
    diag_check(actual_len == expected_len && memcmp(actual, expected, expected_len) == 0,
               "unit %u status expected '%.*s' (len %zu), got '%.*s' (len %u)", (unsigned)device, (int)expected_print,
               expected, expected_len, (int)actual_print, actual, (unsigned)actual_len);
}

/** Verify un-isolated physical loopback from the 6502 CPU for both DIO and ATN/DAV/NRFD/NDAC/EOI. */
static void verify_cpu_physical_loopback(const char* const stage, const uint8_t dio_pattern) {
    const cpu_bus_op_t ops[] = {
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, 0x00u},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTA_ADDR, 0x00u},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, dio_pattern},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, 0x00u},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_LOW},  // DAV low
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW},  // NDAC low + CA1 falling
        {CPU_BUS_WRITE, ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW},  // EOI low
        {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB},      // ATN=1, NRFD=1
        {CPU_BUS_WRITE, ECONOPET_VIA_DDRB_ADDR, VIA_PORTB_CINT_DDRB},
        {CPU_BUS_READ, ECONOPET_PIA2_PORTA_ADDR, 0u},                          // Clear IRQA1 & read DIO
        {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_CASS2_MOTOR_MASK},  // ATN=0, NRFD=0
        {CPU_BUS_READ, ECONOPET_PIA2_CRA_ADDR, 0u},                            // IRQA1 == 1
        {CPU_BUS_READ, ECONOPET_VIA_PORTB_ADDR, 0u},                           // DAV=0, NRFD=0, NDAC=0
        {CPU_BUS_READ, ECONOPET_PIA1_PORTA_ADDR, 0u},                          // EOI=0
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
        {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB},
        {CPU_BUS_READ, ECONOPET_PIA2_PORTA_ADDR, 0u},                          // Clear IRQA1 & read $FF
    };
    uint8_t reads[5];
    cpu_run_bus_ops(ops, count_of(ops), reads);
    check_dio_byte(stage, reads[0], dio_pattern);
    diag_check((reads[1] & PIA_CONTROL_IRQ1_MASK) != 0u, "%s: physical ATN loopback did not latch IRQA1", stage);
    diag_check((reads[2] & ECONOPET_VIA_PORTB_IEEE_IN_MASK) == 0x00u,
               "%s: physical DAV/NRFD/NDAC did not pull low ($%02X)", stage, (unsigned)reads[2]);
    diag_check((reads[3] & PIA1_PORTA_EOI_IN_MASK) == 0x00u, "%s: physical EOI did not pull low ($%02X)", stage,
               (unsigned)reads[3]);
    check_dio_byte(stage, reads[4], IEEE_BUS_ALL_HIGH);
}

/** Cycle one drive slot (0..7) through physical loopback -> mount/isolate -> virtual DOS -> eject/restore. */
static void case_isolation_slot_cycle(const void* const context) {
    const slot_case_context_t* const sc = context;
    const uint8_t slot = sc->slot;
    const uint8_t unit = slot / 2u;
    const uint8_t device = (uint8_t)(IEEE_DIAG_FIRST_UNIT_ADDR + unit);
    const uint8_t drive = slot & 1u;

    // Ensure clean unmounted starting state and verify physical loopback before mounting.
    diag_check(ieee_drive_unmount_all(), "failed to unmount before slot %u test", (unsigned)slot);
    diag_check(!ieee_drive_enabled(), "ieee_drive_enabled() remained true before slot %u mount", (unsigned)slot);
    cpu_boot();
    const uint8_t pattern = (uint8_t)(0x55u ^ (uint8_t)(1u << slot));
    verify_cpu_physical_loopback("pre-mount physical loopback", pattern);

    // Mount the scratch D64 solely on this slot, park physical IEEE I/O, and arm glitch traps.
    const dos_media_result_t mounted = ieee_drive_mount_scratch(slot, IEEE_DIAG_SCRATCH_PATH);
    diag_check(mounted == DOS_MEDIA_OK, "mount failed on slot %u (err %u)", (unsigned)slot, (unsigned)mounted);
    diag_check(ieee_drive_enabled(), "mounting slot %u did not enable virtual drives", (unsigned)slot);
    diag_check((spi_read_at(ECONOPET_WB_IEEE_CTRL_ADDR) & ECONOPET_IEEE_CTRL_RD_ENABLE_MASK) != 0u,
               "mounting slot %u did not set IEEE fabric enable", (unsigned)slot);

    pet_io_write(ECONOPET_VIA_DDRB_ADDR, 0x00u);
    system_park_ieee_io();
    arm_parked_pia2_edge_traps(false);

    // Probe devices 4 and 8..11: only the mounted unit may respond on the virtual bus, and physical stays idle.
    const uint8_t probe_addrs[] = {IEEE_DIAG_UNMOUNTED_PRINTER_ADDR, 8u, 9u, 10u, 11u};
    for (size_t i = 0u; i < count_of(probe_addrs); ++i) {
        const uint8_t addr = probe_addrs[i];
        const bool present = cpu_ieee_probe_listener(addr);
        diag_check(present == (addr == device), "slot %u: device %u listener presence=%u (expected %u)",
                   (unsigned)slot, (unsigned)addr, (unsigned)present, (unsigned)(addr == device));
    }
    verify_physical_isolated("address probe isolation", 0x00u);

    // Read power-on channel-15 status, then initialize both drives 0 and 1 to verify per-drive binding.
    cpu_ieee_expect_status(device, STATUS_4040_POWER_ON);
    cpu_ieee_send_command(device, drive == 0u ? "I0" : "I1");
    cpu_ieee_expect_status(device, STATUS_4040_OK);
    cpu_ieee_send_command(device, drive == 0u ? "I1" : "I0");
    cpu_ieee_expect_status(device, STATUS_4040_UNMOUNTED_DRIVE);

    // Confirm physical PIA2 and VIA saw zero glitches across the entire virtual LISTEN/TALK/EOI session.
    verify_physical_isolated("virtual DOS session isolation", 0x00u);

    // Eject all virtual drives, restore physical registers from guest shadows, and verify physical loopback returns.
    diag_check(ieee_drive_unmount_all(), "failed to unmount slot %u", (unsigned)slot);
    diag_check(!ieee_drive_enabled(), "unmounting slot %u left virtual drives enabled", (unsigned)slot);
    diag_check((spi_read_at(ECONOPET_WB_IEEE_CTRL_ADDR) & ECONOPET_IEEE_CTRL_RD_ENABLE_MASK) == 0u,
               "unmounting slot %u left IEEE fabric enable set", (unsigned)slot);
    system_restore_unmounted_ieee_io();
    verify_physical_restored_from_shadows("post-eject shadow restore");
    verify_cpu_physical_loopback("post-eject physical loopback", (uint8_t)~pattern);
}

/** Hammer suppressed registers with 6502 stores and RMW instructions under both CA1 polarities. */
static void case_isolation_write_and_rmw_suppression(const void* const context) {
    (void)context;
    diag_check(ieee_drive_unmount_all(), "unmount failed before write suppression check");
    cpu_boot();
    diag_check(ieee_drive_mount_scratch(0u, IEEE_DIAG_SCRATCH_PATH) == DOS_MEDIA_OK,
               "mount failed for write suppression check");
    system_park_ieee_io();

    for (unsigned rising = 0u; rising < 2u; ++rising) {
        arm_parked_pia2_edge_traps(rising != 0u);

        // Attempt direct stores and 6502 RMW opcodes (INC/DEC/ASL/LSR) across PIA2 and VIA IEEE registers.
        const cpu_bus_op_t ops[] = {
            {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
            {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_HIGH},
            {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, 0x00u},
            {CPU_BUS_WRITE, ECONOPET_PIA2_PORTA_ADDR, IEEE_BUS_ALL_HIGH}, // Try DDRA = $FF
            {CPU_BUS_DEC, ECONOPET_PIA2_PORTA_ADDR, 0u},                  // RMW DDRA -> $FE
            {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW}, // Try NDAC low
            {CPU_BUS_WRITE, ECONOPET_PIA2_PORTA_ADDR, IEEE_BUS_ALL_LOW},  // Try ORA = $00 (reads $01 via ~DDRA[0])
            {CPU_BUS_INC, ECONOPET_PIA2_PORTA_ADDR, 0u},                  // RMW ORA: $01 + 1 -> $02
            {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, 0x00u},
            {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_HIGH}, // Try DDRB = $FF
            {CPU_BUS_LSR, ECONOPET_PIA2_PORTB_ADDR, 0u},                  // RMW DDRB -> $7F
            {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_LOW}, // Try DAV low
            {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_LOW},  // Try DIO = $00
            {CPU_BUS_ASL, ECONOPET_PIA2_PORTB_ADDR, 0u},                  // RMW ORB -> $00
            {CPU_BUS_WRITE, ECONOPET_VIA_DDRB_ADDR, IEEE_BUS_ALL_HIGH},   // Try VIA DDRB = $FF
            {CPU_BUS_DEC, ECONOPET_VIA_DDRB_ADDR, 0u},                    // RMW VIA DDRB -> $FE
            {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_CASS2_MOTOR_MASK}, // Try ATN=0, NRFD=0
            {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB},     // Try ATN=1, NRFD=1
            {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_CASS2_MOTOR_MASK}, // Try ATN=0, NRFD=0
        };
        cpu_run_bus_ops(ops, count_of(ops), NULL);

        // Physical PIA2 and VIA DDRs and IEEE pins must remain untouched with zero ATN/SRQ edges.
        verify_physical_isolated("write & RMW suppression", 0x00u);

        // Meanwhile ieee.sv must have snooped the final guest values in $70008-$7000F.
        const uint8_t s_ora = spi_read_at(ECONOPET_WB_IEEE_PIA2_ORA_ADDR);
        const uint8_t s_ddra = spi_read_at(ECONOPET_WB_IEEE_PIA2_DDRA_ADDR);
        const uint8_t s_cra = spi_read_at(ECONOPET_WB_IEEE_PIA2_CRA_ADDR);
        const uint8_t s_orb = spi_read_at(ECONOPET_WB_IEEE_PIA2_ORB_ADDR);
        const uint8_t s_ddrb = spi_read_at(ECONOPET_WB_IEEE_PIA2_DDRB_ADDR);
        const uint8_t s_crb = spi_read_at(ECONOPET_WB_IEEE_PIA2_CRB_ADDR);
        const uint8_t s_vorb = spi_read_at(ECONOPET_WB_IEEE_VIA_ORB_ADDR);
        const uint8_t s_vddrb = spi_read_at(ECONOPET_WB_IEEE_VIA_DDRB_ADDR);
        diag_check(s_ddra == 0xfeu && s_ora == 0x02u && s_cra == ECONOPET_PIA_CONTROL_C2_LOW && s_ddrb == 0x7fu &&
                       s_orb == 0x00u && s_crb == ECONOPET_PIA_CONTROL_C2_LOW && s_vddrb == 0xfeu &&
                       s_vorb == VIA_PORTB_CASS2_MOTOR_MASK,
                   "snooped shadows mismatch (%02X/%02X/%02X %02X/%02X/%02X %02X/%02X)",
                   (unsigned)s_ora, (unsigned)s_ddra, (unsigned)s_cra, (unsigned)s_orb, (unsigned)s_ddrb,
                   (unsigned)s_crb, (unsigned)s_vorb, (unsigned)s_vddrb);
    }

    // Release snooped virtual ATN/DAV/NDAC before flushing and unmounting so flush does not re-sample held DAV.
    const cpu_bus_op_t release_ops[] = {
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
        {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB},
    };
    cpu_run_bus_ops(release_ops, count_of(release_ops), NULL);
    ieee_drive_reset();
    diag_check(ieee_drive_unmount_all(), "unmount failed after write suppression check");
    pulse_hardware_reset();
}

/** Verify isolated 6502 reads never leak chip-selects to clear pre-armed PIA2 IRQA1 and obey $E810 EOI claim rules. */
static void case_isolation_read_cs_and_turnaround(const void* const context) {
    (void)context;
    diag_check(ieee_drive_unmount_all(), "unmount failed before read CS check");
    cpu_boot();
    configure_mcu_controller_released();

    // Pre-arm physical PIA2 IRQA1 (CRA[7] = 1) by pulsing physical ATN before parking VIA/PIA2 as inputs.
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, (uint8_t)(VIA_PORTB_RELEASED_ORB & ~ECONOPET_VIA_PORTB_ATN_OUT_MASK));
    sleep_us(RESET_PULSE_US);
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB);
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) != 0u,
               "failed to pre-arm physical PIA2 IRQA1 trap");

    // Mount virtual unit 8 so ieee.sv claims all PIA2 and VIA ($E840/$E842) reads.
    diag_check(ieee_drive_mount_scratch(0u, IEEE_DIAG_SCRATCH_PATH) == DOS_MEDIA_OK,
               "mount failed for read CS check");

    // Address virtual unit 8 as talker on channel 0 and stage one final byte ('Z' with EOI) in the TX FIFO
    // so dev_dav_n == 0 and dev_eoi_n == 0 while physical EOI_IN ($E810[6]) and DAV_IN ($E840[7]) stay high.
    cpu_run_worker(IEEE_WORKER_OP_START_TALK, 8u, IEEE_LOAD_CHANNEL, false);

    // Stage one EOI byte directly into TX_LAST while physical PIA1 PA6 (EOI_IN) remains high,
    // and select negative-edge VIA CB1 after op_start_talk's VIA ORB writes have settled.
    spi_write_at(ECONOPET_WB_IEEE_SA_ADDR, 0x00u);
    spi_write_at(ECONOPET_WB_IEEE_TX_LAST_ADDR, 'Z');
    const uint8_t saved_pcr = pet_io_read(ECONOPET_VIA_PCR_ADDR);
    pet_io_write(VIA_IFR_ADDR, VIA_IFR_CB1_MASK);
    pet_io_write(ECONOPET_VIA_PCR_ADDR, (uint8_t)(saved_pcr & ~VIA_PCR_CB1_POS_EDGE_MASK));
    sleep_us(RESET_PULSE_US);
    const bool pia1_irqa1_armed = (pet_io_read(ECONOPET_PIA1_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) != 0u;
    const bool via_cb1_armed = (pet_io_read(VIA_IFR_ADDR) & VIA_IFR_CB1_MASK) != 0u;

    // Run back-to-back 6502 reads across PIA2, VIA, and claimed PIA1 ($E810).
    const cpu_bus_op_t active_reads[] = {
        {CPU_BUS_READ, ECONOPET_PIA2_PORTA_ADDR, 0u},
        {CPU_BUS_READ, ECONOPET_PIA2_CRA_ADDR, 0u},
        {CPU_BUS_READ, ECONOPET_PIA2_PORTB_ADDR, 0u},
        {CPU_BUS_READ, ECONOPET_PIA2_CRB_ADDR, 0u},
        {CPU_BUS_READ, ECONOPET_VIA_PORTB_ADDR, 0u},
        {CPU_BUS_READ, ECONOPET_VIA_DDRB_ADDR, 0u},
        {CPU_BUS_READ, ECONOPET_PIA1_PORTA_ADDR, 0u},
        {CPU_BUS_READ, ECONOPET_PIA2_PORTA_ADDR, 0u},
    };
    uint8_t reads[count_of(active_reads)];
    cpu_run_bus_ops(active_reads, count_of(active_reads), reads);

    diag_check(reads[0] == (uint8_t)~'Z', "virtual DIO read expected $%02X, got $%02X", (unsigned)(uint8_t)~'Z',
               (unsigned)reads[0]);
    diag_check((reads[4] & ECONOPET_VIA_PORTB_DAV_IN_MASK) == 0u,
               "virtual VIA DAV_IN did not assert low ($%02X)", (unsigned)reads[4]);
    diag_check((reads[6] & PIA1_PORTA_EOI_IN_MASK) == 0u && (reads[6] & ECONOPET_PIA1_PORTA_KEY_MASK) == 0x05u,
               "claimed PIA1 $E810 read expected EOI=0 and row=5, got $%02X", (unsigned)reads[6]);

    // Pre-armed physical PIA2 IRQA1 (plus PIA1 IRQA1 and VIA CB1 when armed) MUST survive claimed reads.
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) != 0u,
               "leaked physical PIA2 $E820 read chip-select cleared pre-armed IRQA1");
    if (pia1_irqa1_armed) {
        diag_check((pet_io_read(ECONOPET_PIA1_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) != 0u,
                   "leaked physical PIA1 $E810 read chip-select cleared pre-armed IRQA1");
    }
    if (via_cb1_armed) {
        diag_check((pet_io_read(VIA_IFR_ADDR) & VIA_IFR_CB1_MASK) != 0u,
                   "leaked physical VIA $E840 read chip-select cleared pre-armed CB1");
        (void)pet_io_read(ECONOPET_VIA_PORTB_ADDR);
        diag_check((pet_io_read(VIA_IFR_ADDR) & VIA_IFR_CB1_MASK) == 0u,
                   "direct physical VIA $E840 read did not clear IFR[4] (CB1)");
    }
    pet_io_write(ECONOPET_VIA_PCR_ADDR, saved_pcr);
    // Confirm the trap itself clears when read directly over io_controller.
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) == 0u,
               "direct physical PIA2 $E820 read did not clear IRQA1");

    // Flush the staged virtual talker byte so DAV and EOI release, then verify idle $E810 passes through to PIA1.
    ieee_drive_reset();
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW); // Pull physical EOI low while virtual is idle
    const cpu_bus_op_t idle_pia1_read[] = {
        {CPU_BUS_READ, ECONOPET_PIA1_PORTA_ADDR, 0u},
    };
    uint8_t idle_pa = IEEE_BUS_ALL_HIGH;
    cpu_run_bus_ops(idle_pia1_read, count_of(idle_pia1_read), &idle_pa);
    diag_check((idle_pa & PIA1_PORTA_EOI_IN_MASK) == 0u,
               "idle $E810 read failed to pass through to physical PIA1 ($%02X)", (unsigned)idle_pa);
    if (pia1_irqa1_armed) {
        diag_check((pet_io_read(ECONOPET_PIA1_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) == 0u,
                   "idle $E810 passthrough read did not clear physical PIA1 IRQA1");
    }
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);

    diag_check(ieee_drive_unmount_all(), "unmount failed after read CS check");
    pulse_hardware_reset();
}

/** Verify VIA cassette PB4:3 DDRB lazy sync and PIA1 keyboard/cassette passthrough while IEEE stays isolated. */
static void case_isolation_shared_cassette_and_pia1(const void* const context) {
    (void)context;
    diag_check(ieee_drive_unmount_all(), "unmount failed before shared I/O check");
    cpu_boot();
    configure_mcu_controller_released();
    diag_check(ieee_drive_mount_scratch(0u, IEEE_DIAG_SCRATCH_PATH) == DOS_MEDIA_OK,
               "mount failed for shared I/O check");
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, 0x00u);
    system_park_ieee_io();
    arm_parked_pia2_edge_traps(false);

    // Guest writes VIA DDRB=$1E (cassette PB4:3 + IEEE PB2:1) and VIA ORB=$10 (CASS2_MOTOR=1, CASS_WRITE=0, ATN=0, NRFD=0).
    const cpu_bus_op_t guest_cass_ops[] = {
        {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_CASS2_MOTOR_MASK},
        {CPU_BUS_WRITE, ECONOPET_VIA_DDRB_ADDR, VIA_PORTB_CINT_DDRB},
        {CPU_BUS_WRITE, ECONOPET_PIA1_PORTA_ADDR, 0x09u},
        {CPU_BUS_READ, ECONOPET_VIA_DDRB_ADDR, 0u},
    };
    uint8_t cpu_ddrb = 0x00u;
    cpu_run_bus_ops(guest_cass_ops, count_of(guest_cass_ops), &cpu_ddrb);
    diag_check(cpu_ddrb == VIA_PORTB_CINT_DDRB, "guest VIA DDRB readback expected $%02X, got $%02X",
               (unsigned)VIA_PORTB_CINT_DDRB, (unsigned)cpu_ddrb);

    // Before sync, physical VIA DDRB remains $00 while PIA1 PA3:0 updated to row 9.
    verify_physical_isolated("pre-sync VIA cassette check", 0x00u);
    diag_check((pet_io_read(ECONOPET_PIA1_PORTA_ADDR) & ECONOPET_PIA1_PORTA_KEY_MASK) == 0x09u,
               "PIA1 keyboard row write was blocked during IEEE isolation");

    // Sync non-IEEE VIA DDRB bits: PB4:3 ($18) must enable on physical VIA while PB2:1 stay 0 and ATN stays quiet.
    system_sync_parked_via_ddrb();
    verify_physical_isolated("post-sync VIA cassette check", ECONOPET_VIA_PORTB_CASS_OUT_MASK);
    diag_check((pet_io_read(ECONOPET_VIA_PORTB_ADDR) & ECONOPET_VIA_PORTB_CASS_OUT_MASK) == VIA_PORTB_CASS2_MOTOR_MASK,
               "physical VIA cassette outputs PB4:3 did not reflect guest ORB ($10)");

    // Toggle CASS_WRITE high while still trying to pull ATN/NRFD low ($18).
    const cpu_bus_op_t toggle_cass[] = {
        {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, ECONOPET_VIA_PORTB_CASS_OUT_MASK},
    };
    cpu_run_bus_ops(toggle_cass, count_of(toggle_cass), NULL);
    verify_physical_isolated("VIA cassette toggle check", ECONOPET_VIA_PORTB_CASS_OUT_MASK);
    diag_check((pet_io_read(ECONOPET_VIA_PORTB_ADDR) & ECONOPET_VIA_PORTB_CASS_OUT_MASK) ==
                   ECONOPET_VIA_PORTB_CASS_OUT_MASK,
               "physical VIA CASS_WRITE toggle did not pass through");

    const cpu_bus_op_t release_atn[] = {
        {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB},
    };
    cpu_run_bus_ops(release_atn, count_of(release_atn), NULL);
    ieee_drive_reset();
    diag_check(ieee_drive_unmount_all(), "unmount failed after shared I/O check");
    pulse_hardware_reset();
}

/**
 * Verify hot-parking from an active controller state without pulsing RESB and
 * glitch-free physical restoration on unmount (external-peer UNLISTEN/UNTALK
 * retirement is covered separately by menu_session_test.cpp).
 */
static void case_isolation_hot_park_and_restore(const void* const context) {
    (void)context;
    diag_check(ieee_drive_unmount_all(), "unmount failed before hot-park check");
    cpu_boot();

    // Leave the un-isolated physical bus mid-transfer with DIO=$3C and ATN, DAV, NRFD, and NDAC all asserted low.
    const cpu_bus_op_t active_bus_ops[] = {
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, 0x00u},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTA_ADDR, 0x00u},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, 0x00u},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_LOW},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, 0x3cu},
        {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_CASS2_MOTOR_MASK},
        {CPU_BUS_WRITE, ECONOPET_VIA_DDRB_ADDR, VIA_PORTB_CINT_DDRB},
    };
    cpu_run_bus_ops(active_bus_ops, count_of(active_bus_ops), NULL);
    const physical_bus_sample_t before_park = sample_physical_bus();
    check_dio_byte("pre-hot-park active DIO", before_park.dio, 0x3cu);
    diag_check(!before_park.dav && !before_park.nrfd && !before_park.ndac,
               "pre-hot-park physical handshake lines were not active low");

    // Hot-mount slot 0 without pulsing RESB: system_hot_park_ieee_io() must park all IEEE outputs high.
    diag_check(ieee_drive_mount_scratch(0u, IEEE_DIAG_SCRATCH_PATH) == DOS_MEDIA_OK,
               "mount failed during hot-park check");
    system_hot_park_ieee_io();
    arm_parked_pia2_edge_traps(false);
    verify_physical_isolated("hot-parked bus", ECONOPET_VIA_PORTB_CASS_OUT_MASK);

    // While isolated, program a new guest controller state ($C3 on DIO, DAV/NDAC/ATN/NRFD released) into shadows.
    const cpu_bus_op_t shadow_update_ops[] = {
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH},
        {CPU_BUS_WRITE, ECONOPET_PIA2_PORTB_ADDR, 0xc3u},
        {CPU_BUS_WRITE, ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_RELEASED_ORB},
        {CPU_BUS_WRITE, ECONOPET_VIA_DDRB_ADDR, VIA_PORTB_CINT_DDRB},
    };
    cpu_run_bus_ops(shadow_update_ops, count_of(shadow_update_ops), NULL);
    verify_physical_isolated("isolated shadow update", ECONOPET_VIA_PORTB_CASS_OUT_MASK);

    // Unmount and restore physical PIA2/VIA from $70008-$7000F without pulsing RESB.
    ieee_drive_reset();
    diag_check(ieee_drive_unmount_all(), "unmount failed during shadow restore check");
    system_restore_unmounted_ieee_io();
    verify_physical_restored_from_shadows("hot-unmount shadow restore");

    const physical_bus_sample_t restored = sample_physical_bus();
    check_dio_byte("hot-unmount restored DIO", restored.dio, 0xc3u);
    diag_check(restored.dav && restored.nrfd && restored.ndac && !restored.atn_irq && !restored.srq_irq,
               "hot-unmount restored unexpected control state");
    verify_cpu_physical_loopback("post-hot-unmount loopback", 0x69u);
}

/** Drain storage, unmount existing disks, purge /test/tmp, and create a fresh unmounted scratch D64. */
static bool ieee_prepare(char* const error_out, const size_t error_size) {
    pet_wait_for_storage_idle();
    set_cpu(CPU_HALT);
    clear_all_breakpoints();
    if (!menu_browser_abandon_scan()) {
        snprintf(error_out, error_size, "could not close the active disk scan");
        return false;
    }
    if (!ieee_drive_unmount_all()) {
        snprintf(error_out, error_size, "could not unmount existing IEEE disks");
        return false;
    }
    if (!diag_scratch_purge(error_out, error_size)) {
        return false;
    }
    if (!diag_scratch_ensure_dirs(error_out, error_size)) {
        return false;
    }
    if (!diskimage_create_file(IEEE_DIAG_SCRATCH_PATH, diskimage_type_d64)) {
        snprintf(error_out, error_size, "failed to create '%s'", IEEE_DIAG_SCRATCH_PATH);
        return false;
    }
    return true;
}

/** Reset IFC/snooped shadows, flush any aborted scratch session, unmount, and purge /test/tmp. */
static bool ieee_cleanup(char* const error_out, const size_t error_size) {
    // Pulse RESB/IFC so a Suite 2 case that failed mid-handshake releases snooped
    // virtual ATN/DAV lines before resetting and unmounting the disposable scratch disk.
    pulse_hardware_reset();
    clear_all_breakpoints();
    ieee_drive_reset();
    if (!ieee_drive_unmount_all()) {
        snprintf(error_out, error_size, "could not unmount diagnostic IEEE disk (scratch files were retained)");
        return false;
    }
    return diag_scratch_purge(error_out, error_size);
}

static const diag_case_t ieee_port_cases[] = {
    {"Idle termination & edge flags", case_port_idle_termination},
    {"DIO 8-bit sweep & DDR gating", case_port_dio_sweep_and_ddr},
    {"Control lines & 32-state matrix", case_port_control_lines_and_matrix},
    {"13-line cross-signal short matrix", case_port_cross_short_matrix},
    {"CPU bus passthrough & snoop", case_port_cpu_passthrough_and_snoop},
};

static const diag_case_t ieee_isolation_cases[] = {
    {"Slot U8/D0 mount, isolate, & eject", case_isolation_slot_cycle},
    {"Slot U8/D1 mount, isolate, & eject", case_isolation_slot_cycle},
    {"Slot U9/D0 mount, isolate, & eject", case_isolation_slot_cycle},
    {"Slot U9/D1 mount, isolate, & eject", case_isolation_slot_cycle},
    {"Slot U10/D0 mount, isolate, & eject", case_isolation_slot_cycle},
    {"Slot U10/D1 mount, isolate, & eject", case_isolation_slot_cycle},
    {"Slot U11/D0 mount, isolate, & eject", case_isolation_slot_cycle},
    {"Slot U11/D1 mount, isolate, & eject", case_isolation_slot_cycle},
    {"Write & RMW suppression", case_isolation_write_and_rmw_suppression},
    {"Read CS suppression & turnaround", case_isolation_read_cs_and_turnaround},
    {"Shared VIA cassette & PIA1 passthrough", case_isolation_shared_cassette_and_pia1},
    {"Hot-park & unmount shadow restore", case_isolation_hot_park_and_restore},
};

/** Return the static case name for Suite 2 while allowing per-slot context dispatch. */
static const char* ieee_isolation_case_name(const diag_suite_t* const suite, const size_t index, char* const buf,
                                            const size_t size) {
    (void)buf;
    (void)size;
    return suite->cases[index].name;
}

/** Dispatch Suite 2 cases, passing &slot_contexts[index] for the 8 per-slot cases. */
static void ieee_isolation_run_case(const diag_suite_t* const suite, const size_t index) {
    const void* const context = index < IEEE_DIAG_SLOT_COUNT ? (const void*)&slot_contexts[index] : NULL;
    suite->cases[index].run(context);
}

static const diag_suite_t ieee_suites[] = {
    DIAG_SUITE("IEEE-488 Port", ieee_port_cases, NULL),
    {
        .name = "IEEE-488 Isolation",
        .cases = ieee_isolation_cases,
        .case_count = count_of(ieee_isolation_cases),
        .context = NULL,
        .case_name = ieee_isolation_case_name,
        .run_case = ieee_isolation_run_case,
    },
};

const diag_plan_t diag_plan_ieee = {
    .name = "ieee",
    .description = "IEEE-488 port loopback and virtual-drive isolation test",
    .confirm = NULL,
    .prepare = ieee_prepare,
    .begin_cycle = NULL,
    .cleanup = ieee_cleanup,
    .suites = ieee_suites,
    .suite_count = count_of(ieee_suites),
};
