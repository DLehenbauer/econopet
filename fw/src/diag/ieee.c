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
#include "ieee/ieee_io.h"
#include "ieee/ieee_protocol.h"
#include "menu/menu_browser.h"
#include "pet.h"
#include "system/system.h"

/** Unformatted zero-filled D64 scratch container cycled across slots 0..7 in Suite 2. */
#define IEEE_DIAG_SCRATCH_PATH (DIAG_SCRATCH_DIR "/ieee-iso.d64")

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
#define PIA_CONTROL_C2_READ_STROBE 0x24u
#define PIA_CONTROL_IRQ1_MASK 0x80u
#define PIA1_PORTA_EOI_IN_MASK 0x40u

/** VIA Port B bit masks supplementing hardware_contract.h. */
#define VIA_PORTB_CASS_WRITE_MASK 0x08u
#define VIA_PORTB_CASS2_MOTOR_MASK 0x10u
#define VIA_PORTB_VERT_MASK 0x20u
#define VIA_PORTB_CINT_DDRB (ECONOPET_VIA_PORTB_CASS_OUT_MASK | ECONOPET_VIA_PORTB_IEEE_OUT_MASK)
#define VIA_PORTB_RELEASED_ORB (VIA_PORTB_CASS2_MOTOR_MASK | VIA_PORTB_CASS_WRITE_MASK | ECONOPET_VIA_PORTB_IEEE_OUT_MASK)
#define VERT_POLL_STEP_US 100u
#define VERT_PHASE_TIMEOUT_US UINT64_C(30000)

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

/** Pre-compiled CC65 6502 SRAM helper image built from fw/src/diag/ieee_worker.c. */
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

/** Table entry describing how to pull one IEEE-488 line low (walking-0) or release it high (walking-1). */
typedef struct {
    const char* name;
    uint16_t reg_addr;
    uint8_t walk0_reg_val;
    uint8_t walk1_reg_val;
} ieee_signal_desc_t;

/** Table entry for Commodore Diagnostic Clip per-control-line assert/input-release/high checks. */
typedef struct {
    const char* name;
    ieee_line_id_t line_id;
    uint16_t drive_reg;
    uint8_t low_val;
    uint8_t high_val;
    uint16_t release_reg;
    uint8_t release_val;
    uint8_t restore_release_val;
    const char* release_mode_desc;
} control_line_check_t;

/** Slot context passed to each static per-slot isolation case in Suite 2. */
typedef struct {
    uint8_t slot;
} slot_case_context_t;

#define DIO_SIGNAL_DESC(bit, label)                                                                                    \
    {                                                                                                                  \
        .name = (label),                                                                                               \
        .reg_addr = ECONOPET_PIA2_PORTB_ADDR,                                                                          \
        .walk0_reg_val = (uint8_t)~(1u << (bit)),                                                                      \
        .walk1_reg_val = (uint8_t)(1u << (bit)),                                                                       \
    }

static const ieee_signal_desc_t ieee_signals[IEEE_LINE_COUNT] = {
    DIO_SIGNAL_DESC(0u, "DIO1"),
    DIO_SIGNAL_DESC(1u, "DIO2"),
    DIO_SIGNAL_DESC(2u, "DIO3"),
    DIO_SIGNAL_DESC(3u, "DIO4"),
    DIO_SIGNAL_DESC(4u, "DIO5"),
    DIO_SIGNAL_DESC(5u, "DIO6"),
    DIO_SIGNAL_DESC(6u, "DIO7"),
    DIO_SIGNAL_DESC(7u, "DIO8"),
    {
        .name = "ATN",
        .reg_addr = ECONOPET_VIA_PORTB_ADDR,
        .walk0_reg_val = (uint8_t)(VIA_PORTB_RELEASED_ORB & ~ECONOPET_VIA_PORTB_ATN_OUT_MASK),
        .walk1_reg_val = (uint8_t)(VIA_PORTB_CASS2_MOTOR_MASK | ECONOPET_VIA_PORTB_ATN_OUT_MASK),
    },
    {
        .name = "DAV",
        .reg_addr = ECONOPET_PIA2_CRB_ADDR,
        .walk0_reg_val = ECONOPET_PIA_CONTROL_C2_LOW,
        .walk1_reg_val = (uint8_t)(ECONOPET_PIA_CONTROL_C2_HIGH | PIA_CONTROL_C1_POS_EDGE_MASK),
    },
    {
        .name = "NRFD",
        .reg_addr = ECONOPET_VIA_PORTB_ADDR,
        .walk0_reg_val = (uint8_t)(VIA_PORTB_RELEASED_ORB & ~ECONOPET_VIA_PORTB_NRFD_OUT_MASK),
        .walk1_reg_val = (uint8_t)(VIA_PORTB_CASS2_MOTOR_MASK | ECONOPET_VIA_PORTB_NRFD_OUT_MASK),
    },
    {
        .name = "NDAC",
        .reg_addr = ECONOPET_PIA2_CRA_ADDR,
        .walk0_reg_val = ECONOPET_PIA_CONTROL_C2_LOW,
        .walk1_reg_val = (uint8_t)(ECONOPET_PIA_CONTROL_C2_HIGH | PIA_CONTROL_C1_POS_EDGE_MASK),
    },
    {
        .name = "EOI",
        .reg_addr = ECONOPET_PIA1_CRA_ADDR,
        .walk0_reg_val = ECONOPET_PIA_CONTROL_C2_LOW,
        .walk1_reg_val = ECONOPET_PIA_CONTROL_C2_HIGH,
    },
};

static const control_line_check_t control_line_checks[] = {
    {
        .name = "DAV",
        .line_id = IEEE_LINE_DAV,
        .drive_reg = ECONOPET_PIA2_CRB_ADDR,
        .low_val = ECONOPET_PIA_CONTROL_C2_LOW,
        .high_val = ECONOPET_PIA_CONTROL_C2_HIGH,
        .release_reg = ECONOPET_PIA2_CRB_ADDR,
        .release_val = ECONOPET_PIA_CONTROL_DATA_SELECT_MASK,
        .restore_release_val = ECONOPET_PIA_CONTROL_C2_HIGH,
        .release_mode_desc = "in CB2 input mode",
    },
    {
        .name = "NRFD",
        .line_id = IEEE_LINE_NRFD,
        .drive_reg = ECONOPET_VIA_PORTB_ADDR,
        .low_val = (uint8_t)(VIA_PORTB_RELEASED_ORB & ~ECONOPET_VIA_PORTB_NRFD_OUT_MASK),
        .high_val = VIA_PORTB_RELEASED_ORB,
        .release_reg = ECONOPET_VIA_DDRB_ADDR,
        .release_val = (uint8_t)(VIA_PORTB_CINT_DDRB & ~ECONOPET_VIA_PORTB_NRFD_OUT_MASK),
        .restore_release_val = VIA_PORTB_CINT_DDRB,
        .release_mode_desc = "when VIA DDRB[1]=0",
    },
    {
        .name = "NDAC",
        .line_id = IEEE_LINE_NDAC,
        .drive_reg = ECONOPET_PIA2_CRA_ADDR,
        .low_val = ECONOPET_PIA_CONTROL_C2_LOW,
        .high_val = ECONOPET_PIA_CONTROL_C2_HIGH,
        .release_reg = ECONOPET_PIA2_CRA_ADDR,
        .release_val = ECONOPET_PIA_CONTROL_DATA_SELECT_MASK,
        .restore_release_val = ECONOPET_PIA_CONTROL_C2_HIGH,
        .release_mode_desc = "in CA2 input mode",
    },
    {
        .name = "EOI",
        .line_id = IEEE_LINE_EOI,
        .drive_reg = ECONOPET_PIA1_CRA_ADDR,
        .low_val = ECONOPET_PIA_CONTROL_C2_LOW,
        .high_val = ECONOPET_PIA_CONTROL_C2_HIGH,
        .release_reg = ECONOPET_PIA1_CRA_ADDR,
        .release_val = ECONOPET_PIA_CONTROL_DATA_SELECT_MASK,
        .restore_release_val = ECONOPET_PIA_CONTROL_C2_HIGH,
        .release_mode_desc = "in PIA1 CA2 input mode",
    },
};

static const slot_case_context_t slot_contexts[IEEE_DIAG_SLOT_COUNT] = {
    {0u}, {1u}, {2u}, {3u}, {4u}, {5u}, {6u}, {7u},
};

/** Active trampoline index (0 = PAD0, 1 = PAD1) where the halted 6502 is parked. */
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

/** Load ieee_worker_blob at $0400 and boot the requested 6502 core to IEEE_WORKER_PAD0_ADDR. */
static void cpu_boot_mode(const cpu_type_t cpu) {
    set_cpu(CPU_RESET);
    sleep_us(RESET_PULSE_US);
    set_cpu_type_machine(cpu, false);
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

/** Boot the board's default 6502 core (physical W65C02S when socketed, else soft 6502). */
static void cpu_boot(void) {
    cpu_boot_mode(physical_cpu_present() ? CPU_PHYS_6502 : CPU_SOFT_6502);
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

/** Return the sampled level of a control line (DAV, NRFD, NDAC, or EOI) from *sample. */
static bool sample_control_line_level(const physical_bus_sample_t* const sample, const ieee_line_id_t line_id) {
    switch (line_id) {
    case IEEE_LINE_DAV:
        return sample->dav;
    case IEEE_LINE_NRFD:
        return sample->nrfd;
    case IEEE_LINE_NDAC:
        return sample->ndac;
    default:
        return sample->eoi;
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
                   "control/SRQ disturbed during DIO=$%02X (dav=%u nrfd=%u ndac=%u eoi=%u atn_irq=%u srq_irq=%u)",
                   value, (unsigned)sample.dav, (unsigned)sample.nrfd, (unsigned)sample.ndac, (unsigned)sample.eoi,
                   (unsigned)sample.atn_irq, (unsigned)sample.srq_irq);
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

    // Table-driven assert-low, input-mode release, and output-high checks for DAV, NRFD, NDAC, and EOI.
    for (size_t i = 0u; i < count_of(control_line_checks); ++i) {
        const control_line_check_t* const chk = &control_line_checks[i];
        pet_io_write(chk->drive_reg, chk->low_val);
        physical_bus_sample_t sample = sample_physical_bus();
        diag_check(!sample_control_line_level(&sample, chk->line_id), "%s failed to assert low", chk->name);

        pet_io_write(chk->release_reg, chk->release_val);
        sample = sample_physical_bus();
        diag_check(sample_control_line_level(&sample, chk->line_id), "%s failed to release %s", chk->name,
                   chk->release_mode_desc);

        if (chk->release_reg != chk->drive_reg) {
            pet_io_write(chk->release_reg, chk->restore_release_val);
        }
        pet_io_write(chk->drive_reg, chk->high_val);
        sample = sample_physical_bus();
        diag_check(sample_control_line_level(&sample, chk->line_id), "%s failed to release high", chk->name);
    }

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

/** Drive each of the 13 controllable IEEE signals low and high via ieee_signals[] to detect pin-to-pin shorts. */
static void case_port_cross_short_matrix(const void* const context) {
    (void)context;
    pulse_hardware_reset();
    configure_mcu_controller_released();

    // Walking-0: pull exactly one of the 13 signals low while the other 12 remain high.
    for (unsigned line = 0u; line < IEEE_LINE_COUNT; ++line) {
        const ieee_signal_desc_t* const sig = &ieee_signals[line];
        configure_mcu_controller_released();
        pet_io_write(sig->reg_addr, sig->walk0_reg_val);

        const physical_bus_sample_t sample = sample_physical_bus();
        const uint8_t expected_dio = line <= IEEE_LINE_DIO8 ? sig->walk0_reg_val : IEEE_BUS_ALL_HIGH;
        check_dio_byte(sig->name, sample.dio, expected_dio);
        diag_check(sample.dav == (line != IEEE_LINE_DAV),
                   line == IEEE_LINE_DAV ? "DAV failed to pull low" : "driving %s low pulled DAV low", sig->name);
        diag_check(sample.nrfd == (line != IEEE_LINE_NRFD),
                   line == IEEE_LINE_NRFD ? "NRFD failed to pull low"
                                          : (line == IEEE_LINE_ATN
                                                 ? "driving %s low pulled NRFD low (short or external IEEE device - disconnect IEEE cable)"
                                                 : "driving %s low pulled NRFD low"),
                   sig->name);
        diag_check(sample.ndac == (line != IEEE_LINE_NDAC),
                   line == IEEE_LINE_NDAC ? "NDAC failed to pull low"
                                          : (line == IEEE_LINE_ATN
                                                 ? "driving %s low pulled NDAC low (short or external IEEE device - disconnect IEEE cable)"
                                                 : "driving %s low pulled NDAC low"),
                   sig->name);
        diag_check(sample.eoi == (line != IEEE_LINE_EOI),
                   line == IEEE_LINE_EOI ? "EOI failed to pull low" : "driving %s low pulled EOI low", sig->name);
        diag_check(sample.atn_irq == (line == IEEE_LINE_ATN), "driving %s low %s ATN edge", sig->name,
                   line == IEEE_LINE_ATN ? "missed" : "coupled into");
        diag_check(!sample.srq_irq, "driving %s low coupled into SRQ", sig->name);
    }

    // Walking-1: pull all 13 lines low and arm rising-edge traps first, then release one line high at a time.
    for (unsigned line = 0u; line < IEEE_LINE_COUNT; ++line) {
        const ieee_signal_desc_t* const sig = &ieee_signals[line];
        pet_io_write(ECONOPET_PIA2_PORTB_ADDR, IEEE_BUS_ALL_LOW);
        pet_io_write(ECONOPET_PIA2_CRB_ADDR, (uint8_t)(ECONOPET_PIA_CONTROL_C2_LOW | PIA_CONTROL_C1_POS_EDGE_MASK));
        pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW);
        pet_io_write(ECONOPET_VIA_PORTB_ADDR, VIA_PORTB_CASS2_MOTOR_MASK);
        pet_io_write(ECONOPET_PIA2_CRA_ADDR, (uint8_t)(ECONOPET_PIA_CONTROL_C2_LOW | PIA_CONTROL_C1_POS_EDGE_MASK));
        (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
        (void)pet_io_read(ECONOPET_PIA2_PORTB_ADDR);

        pet_io_write(sig->reg_addr, sig->walk1_reg_val);

        const physical_bus_sample_t sample = sample_physical_bus();
        const uint8_t expected_dio = line <= IEEE_LINE_DIO8 ? sig->walk1_reg_val : IEEE_BUS_ALL_LOW;
        check_dio_byte(sig->name, sample.dio, expected_dio);
        diag_check(sample.dav == (line == IEEE_LINE_DAV), "walking-1 %s: DAV expected %u, got %u", sig->name,
                   (unsigned)(line == IEEE_LINE_DAV), (unsigned)sample.dav);
        diag_check(sample.nrfd == (line == IEEE_LINE_NRFD), "walking-1 %s: NRFD expected %u, got %u", sig->name,
                   (unsigned)(line == IEEE_LINE_NRFD), (unsigned)sample.nrfd);
        diag_check(sample.ndac == (line == IEEE_LINE_NDAC), "walking-1 %s: NDAC expected %u, got %u", sig->name,
                   (unsigned)(line == IEEE_LINE_NDAC), (unsigned)sample.ndac);
        diag_check(sample.eoi == (line == IEEE_LINE_EOI), "walking-1 %s: EOI expected %u, got %u", sig->name,
                   (unsigned)(line == IEEE_LINE_EOI), (unsigned)sample.eoi);
        diag_check(sample.atn_irq == (line == IEEE_LINE_ATN), "walking-1 %s: %s ATN rising edge", sig->name,
                   line == IEEE_LINE_ATN ? "missed" : "coupled into");
        diag_check(!sample.srq_irq, "walking-1 %s: coupled into SRQ", sig->name);
    }

    configure_mcu_controller_released();
}

/** Run 6502 CPU passthrough DIO and control loopbacks and verify passive snoop shadow tracking. */
static void case_port_cpu_passthrough_and_snoop(const void* const context) {
    (void)context;
    cpu_boot();

    // Run the 256-byte DIO sweep in the CC65 6502 worker and check every recorded byte.
    cpu_run_worker(IEEE_WORKER_OP_DIO_SWEEP, 0u, 0u, false);
    uint8_t observed_dio[256];
    spi_read(IEEE_WORKER_RESULT_ADDR, sizeof(observed_dio), observed_dio);
    for (unsigned value = 0u; value <= IEEE_BUS_ALL_HIGH; ++value) {
        check_dio_byte("6502 DIO sweep", observed_dio[value], (uint8_t)value);
    }

    // Run all 32 control states in a single CC65 worker pass and verify every recorded sample.
    cpu_run_worker(IEEE_WORKER_OP_CTRL_SWEEP, 0u, 0u, false);
    ieee_worker_ctrl_sample_t ctrl_samples[CTRL_STATE_COUNT];
    spi_read(IEEE_WORKER_RESULT_ADDR, sizeof(ctrl_samples), (uint8_t*)ctrl_samples);
    for (uint8_t state = 0u; state < CTRL_STATE_COUNT; ++state) {
        const bool want_ndac = (state & CTRL_STATE_NDAC_MASK) != 0u;
        const bool want_eoi = (state & CTRL_STATE_EOI_MASK) != 0u;
        const bool want_nrfd = (state & CTRL_STATE_NRFD_MASK) != 0u;
        const bool want_dav = (state & CTRL_STATE_DAV_MASK) != 0u;
        const ieee_worker_ctrl_sample_t* const s = &ctrl_samples[state];

        diag_check((s->pre_cra & PIA_CONTROL_IRQ1_MASK) == 0u, "6502 pre-edge IRQA1 set in state $%02X",
                   (unsigned)state);
        diag_check((s->post_cra & PIA_CONTROL_IRQ1_MASK) != 0u, "6502 missed ATN edge in state $%02X", (unsigned)state);
        diag_check((((s->via_pb & ECONOPET_VIA_PORTB_DAV_IN_MASK) != 0u) == want_dav) &&
                       (((s->via_pb & ECONOPET_VIA_PORTB_NRFD_IN_MASK) != 0u) == want_nrfd) &&
                       (((s->via_pb & ECONOPET_VIA_PORTB_NDAC_IN_MASK) != 0u) == want_ndac) &&
                       (((s->pia1_pa & PIA1_PORTA_EOI_IN_MASK) != 0u) == want_eoi),
                   "6502 control loopback mismatch in state $%02X (VIA=$%02X, PIA1=$%02X)", (unsigned)state,
                   (unsigned)s->via_pb, (unsigned)s->pia1_pa);
    }

    // Write distinct guest values while disabled and verify ieee.sv passively snooped $70008-$7000F.
    cpu_run_worker(IEEE_WORKER_OP_SNOOP_WRITE, 0u, 0u, false);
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
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L29-L82
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L131-L133
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L80-L90
    //
    // The CC65 worker sends LISTEN(device) + SECND($6F) + SCATN and records VIA PB & $41
    // (addressed virtual unit holds NRFD/NDAC low in ATN50, unaddressed units release both in ATN60).
    cpu_run_worker(IEEE_WORKER_OP_PROBE_LISTEN, device, 0u, true);
    const uint8_t flags = spi_read_at(IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_FLAGS_OFFSET);
    return flags != (ECONOPET_VIA_PORTB_NRFD_IN_MASK | ECONOPET_VIA_PORTB_NDAC_IN_MASK);
}

/** Send an ASCII command string on channel 15 (LISTEN + SECND $6F + data with final EOI + UNLISTEN). */
static void cpu_ieee_send_command(const uint8_t device, const char* const command) {
    // ROM sources:
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L29-L82
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L117-L125
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L131-L133
    //
    // Delegates LISTN + SECND($6F) + payload ISOUR (with final-byte EOI) + UNLSN to ieee_worker.c.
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
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L27-L28
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L98-L104
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L113-L116
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L126-L130
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L134-L162
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L71-L75
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L115-L116
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L186-L206
    // https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/erproc#L303-L339
    //
    // Delegates TALK + TKSA($6F) + ACPTR + UNTLK to ieee_worker.c and compares the full CR-terminated status.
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

    diag_check((flags & (IEEE_WORKER_FLAG_NOT_PRESENT | IEEE_WORKER_FLAG_TIMEOUT)) == 0u,
               "unit %u status handshake failed (flags $%02X)", (unsigned)device, (unsigned)flags);
    diag_check((flags & IEEE_WORKER_FLAG_EOI) != 0u, "unit %u status missing final EOI ('%.*s')", (unsigned)device,
               (int)actual_print, actual);
    diag_check(actual_len == expected_len && memcmp(actual, expected, expected_len) == 0,
               "unit %u status expected '%.*s' (len %zu), got '%.*s' (len %u)", (unsigned)device, (int)expected_print,
               expected, expected_len, (int)actual_print, actual, (unsigned)actual_len);
}

/** Verify un-isolated physical loopback from the 6502 CPU for both DIO and ATN/DAV/NRFD/NDAC/EOI. */
static void verify_cpu_physical_loopback(const char* const stage, const uint8_t dio_pattern) {
    cpu_run_worker(IEEE_WORKER_OP_PHYS_LOOPBACK, dio_pattern, 0u, false);
    ieee_worker_loopback_sample_t sample;
    spi_read(IEEE_WORKER_RESULT_ADDR, sizeof(sample), (uint8_t*)&sample);

    check_dio_byte(stage, sample.dio_driven, dio_pattern);
    diag_check((sample.cra_after_atn & PIA_CONTROL_IRQ1_MASK) != 0u,
               "%s: physical ATN loopback did not latch IRQA1", stage);
    diag_check((sample.via_low & ECONOPET_VIA_PORTB_IEEE_IN_MASK) == 0x00u,
               "%s: physical DAV/NRFD/NDAC did not pull low ($%02X)", stage, (unsigned)sample.via_low);
    diag_check((sample.pia1_low & PIA1_PORTA_EOI_IN_MASK) == 0x00u, "%s: physical EOI did not pull low ($%02X)",
               stage, (unsigned)sample.pia1_low);
    check_dio_byte(stage, sample.dio_released, IEEE_BUS_ALL_HIGH);
}

/** Cycle one drive slot (0..7) through physical loopback -> mount/isolate -> virtual DOS -> eject/restore. */
static void case_isolation_slot_cycle(const void* const context) {
    const slot_case_context_t* const sc = context;
    const uint8_t slot = sc->slot;
    const uint8_t unit = slot / 2u;
    const uint8_t device = (uint8_t)(IEEE_DIAG_FIRST_UNIT_ADDR + unit);
    const uint8_t drive = slot & 1u;

    // Ensure clean unmounted starting state and verify physical loopback before mounting.
    pulse_hardware_reset();
    ieee_drive_reset();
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

    ieee_io_park_after_reset();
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
    ieee_io_restore_unmounted();
    verify_physical_restored_from_shadows("post-eject shadow restore");
    verify_cpu_physical_loopback("post-eject physical loopback", (uint8_t)~pattern);
}

/** Hammer suppressed registers (and aliases) with 6502 stores and RMW opcodes on both physical and soft 6502. */
static void case_isolation_write_and_rmw_suppression(const void* const context) {
    (void)context;
    const cpu_type_t cpus[2] = {CPU_SOFT_6502, CPU_PHYS_6502};
    const unsigned cpu_count = physical_cpu_present() ? 2u : 1u;

    for (unsigned cpu_idx = 0u; cpu_idx < cpu_count; ++cpu_idx) {
        pulse_hardware_reset();
        ieee_drive_reset();
        diag_check(ieee_drive_unmount_all(), "unmount failed before write suppression check");
        cpu_boot_mode(cpus[cpu_idx]);
        diag_check(ieee_drive_mount_scratch(0u, IEEE_DIAG_SCRATCH_PATH) == DOS_MEDIA_OK,
                   "mount failed for write suppression check");
        ieee_io_park_after_reset();

        for (unsigned rising = 0u; rising < 2u; ++rising) {
            arm_parked_pia2_edge_traps(rising != 0u);
            cpu_run_worker(IEEE_WORKER_OP_ISOLATION_RMW, 0u, 0u, false);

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
        cpu_run_worker(IEEE_WORKER_OP_RELEASE_BUS, 0u, 0u, false);
        ieee_drive_reset();
        diag_check(ieee_drive_unmount_all(), "unmount failed after write suppression check");
        pulse_hardware_reset();
    }
}

/** Verify isolated 6502 reads return virtual values, suppress physical PIA1/PIA2 read side effects, and turn around $E810. */
static void case_isolation_read_cs_and_turnaround(const void* const context) {
    (void)context;
    pulse_hardware_reset();
    ieee_drive_reset();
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

    // Mount virtual unit 8 and address it as talker on channel 0.
    diag_check(ieee_drive_mount_scratch(0u, IEEE_DIAG_SCRATCH_PATH) == DOS_MEDIA_OK,
               "mount failed for read CS check");
    cpu_run_worker(IEEE_WORKER_OP_START_TALK, 8u, IEEE_LOAD_CHANNEL, false);
    diag_check(spi_read_at(IEEE_WORKER_CMD_ADDR + IEEE_WORKER_CMD_FLAGS_OFFSET) == 0x00u,
               "virtual unit 8 failed OP_START_TALK handshake");

    // Stage one EOI byte ('Z') in TX_LAST so dev_dav_n == 0 and dev_eoi_n == 0 claim $E810,
    // and arm physical PIA1 CA2 in Read-A Handshake mode ($24, EOI_OUT initially high).
    // During OP_CLAIMED_READS, ~IO_OE mutes U8 so the 6502 receives virtual EOI=0 even while
    // physical PA6 is still high, while pia1_cs_n_o asserts on physical U11 and latches CA2
    // (EOI_OUT -> PA6) low at the end of that claimed read cycle.
    spi_write_at(ECONOPET_WB_IEEE_SA_ADDR, 0x00u);
    spi_write_at(ECONOPET_WB_IEEE_TX_LAST_ADDR, 'Z');

    pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    diag_check((pet_io_read(ECONOPET_PIA1_PORTA_ADDR) & PIA1_PORTA_EOI_IN_MASK) != 0u,
               "physical EOI_IN was not high before arming PIA1 Read-A strobe");
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, PIA_CONTROL_C2_READ_STROBE);

    // Run back-to-back 6502 reads across PIA2, VIA, and claimed PIA1 ($E810) and inspect all 8 results.
    cpu_run_worker(IEEE_WORKER_OP_CLAIMED_READS, 0u, 0u, false);
    ieee_worker_claimed_reads_t claimed;
    spi_read(IEEE_WORKER_RESULT_ADDR, sizeof(claimed), (uint8_t*)&claimed);

    diag_check(claimed.pia2_ora0 == (uint8_t)~'Z' && claimed.pia2_ora1 == (uint8_t)~'Z',
               "virtual DIO read expected $%02X, got $%02X/$%02X", (unsigned)(uint8_t)~'Z',
               (unsigned)claimed.pia2_ora0, (unsigned)claimed.pia2_ora1);
    diag_check(claimed.pia2_cra == ECONOPET_PIA_CONTROL_C2_LOW && claimed.pia2_orb == IEEE_BUS_ALL_HIGH &&
                   claimed.pia2_crb == ECONOPET_PIA_CONTROL_C2_HIGH,
               "claimed PIA2 CRA/ORB/CRB mismatch ($%02X/$%02X/$%02X)", (unsigned)claimed.pia2_cra,
               (unsigned)claimed.pia2_orb, (unsigned)claimed.pia2_crb);
    diag_check((claimed.via_pb & ECONOPET_VIA_PORTB_DAV_IN_MASK) == 0u &&
                   claimed.via_ddrb == VIA_PORTB_CINT_DDRB,
               "claimed VIA read mismatch (VIA_PB=$%02X, VIA_DDRB=$%02X)", (unsigned)claimed.via_pb,
               (unsigned)claimed.via_ddrb);
    diag_check((claimed.pia1_pa & PIA1_PORTA_EOI_IN_MASK) == 0u &&
                   (claimed.pia1_pa & ECONOPET_PIA1_PORTA_KEY_MASK) == 0x05u,
               "claimed PIA1 $E810 read expected EOI=0 and row=5, got $%02X", (unsigned)claimed.pia1_pa);

    // Pre-armed physical PIA2 IRQA1 MUST remain set (any leaked $E820 read CS would clear ATN glitch latches),
    // and clear on a direct physical $E820 read over io_controller.
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) != 0u,
               "leaked physical PIA2 $E820 read chip-select cleared pre-armed IRQA1");
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) == 0u,
               "direct physical PIA2 $E820 read did not clear IRQA1");

    // Conversely, the claimed $E810 read MUST have asserted physical PIA1 CS behind muted U8
    // (clearing Cassette #1 IRQA1 in normal operation and strobing CA2 -> PA6 low here in $24 mode),
    // and the concurrent INC $E810 RMW must have advanced the physical keyboard row from 5 to 6.
    sleep_us(RESET_PULSE_US);
    const uint8_t pia1_after_pa = pet_io_read(ECONOPET_PIA1_PORTA_ADDR);
    diag_check((pia1_after_pa & PIA1_PORTA_EOI_IN_MASK) == 0u,
               "claimed $E810 read suppressed physical PIA1 CS (CA2 Read-A strobe stayed high)");
    diag_check((pia1_after_pa & ECONOPET_PIA1_PORTA_KEY_MASK) == 0x06u,
               "INC $E810 RMW under virtual DAV failed to advance physical PIA1 row 5->6 (got $%02X)",
               (unsigned)pia1_after_pa);

    // Flush the staged virtual talker byte so DAV and EOI release, then verify idle $E810 passes through to PIA1.
    ieee_drive_reset();
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_LOW);
    cpu_run_worker(IEEE_WORKER_OP_READ_PIA1_PA, 0u, 0u, false);
    const uint8_t idle_pa = spi_read_at(IEEE_WORKER_RESULT_ADDR);
    diag_check((idle_pa & PIA1_PORTA_EOI_IN_MASK) == 0u,
               "idle $E810 read failed to pass through to physical PIA1 ($%02X)", (unsigned)idle_pa);
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);

    diag_check(ieee_drive_unmount_all(), "unmount failed after read CS check");
    pulse_hardware_reset();
}

/** Verify VIA cassette PB4:3 DDRB lazy sync and PIA1 keyboard/cassette passthrough while IEEE stays isolated. */
static void case_isolation_shared_cassette_and_pia1(const void* const context) {
    (void)context;
    pulse_hardware_reset();
    ieee_drive_reset();
    diag_check(ieee_drive_unmount_all(), "unmount failed before shared I/O check");
    cpu_boot();
    configure_mcu_controller_released();
    diag_check(ieee_drive_mount_scratch(0u, IEEE_DIAG_SCRATCH_PATH) == DOS_MEDIA_OK,
               "mount failed for shared I/O check");
    ieee_io_park_after_reset();
    arm_parked_pia2_edge_traps(false);

    // Guest writes VIA DDRB=$1E (cassette PB4:3 + IEEE PB2:1), VIA ORB=$10, and PIA1 PA=$09.
    spi_write_at(IEEE_WORKER_PAYLOAD_ADDR, 0x09u);
    cpu_run_worker(IEEE_WORKER_OP_SHARED_CASS_IO, VIA_PORTB_CASS2_MOTOR_MASK, VIA_PORTB_CINT_DDRB, false);
    const uint8_t cpu_ddrb = spi_read_at(IEEE_WORKER_RESULT_ADDR);
    diag_check(cpu_ddrb == VIA_PORTB_CINT_DDRB, "guest VIA DDRB readback expected $%02X, got $%02X",
               (unsigned)VIA_PORTB_CINT_DDRB, (unsigned)cpu_ddrb);

    // Before sync, physical VIA DDRB remains $00 while PIA1 PA3:0 updated to row 9.
    verify_physical_isolated("pre-sync VIA cassette check", 0x00u);
    diag_check((pet_io_read(ECONOPET_PIA1_PORTA_ADDR) & ECONOPET_PIA1_PORTA_KEY_MASK) == 0x09u,
               "PIA1 keyboard row write was blocked during IEEE isolation");

    // Sync non-IEEE VIA DDRB bits: PB4:3 ($18) must enable on physical VIA while PB2:1 stay 0 and ATN stays quiet.
    ieee_io_sync_parked_via_ddrb();
    verify_physical_isolated("post-sync VIA cassette check", ECONOPET_VIA_PORTB_CASS_OUT_MASK);
    diag_check((pet_io_read(ECONOPET_VIA_PORTB_ADDR) & ECONOPET_VIA_PORTB_CASS_OUT_MASK) == VIA_PORTB_CASS2_MOTOR_MASK,
               "physical VIA cassette outputs PB4:3 did not reflect guest ORB ($10)");

    // Toggle CASS_WRITE high while still trying to pull ATN/NRFD low ($18), and bracket
    // both active-scan (PB5=1) and vertical-sync (PB5=0) phases within one frame (~20 ms).
    spi_write_at(IEEE_WORKER_PAYLOAD_ADDR, IEEE_BUS_ALL_HIGH);
    bool vert_phase_checked[2] = {false, false};
    const uint64_t vert_deadline = time_us_64() + VERT_PHASE_TIMEOUT_US;
    while (!(vert_phase_checked[0] && vert_phase_checked[1]) && time_us_64() < vert_deadline) {
        const uint8_t vert_before = (uint8_t)(pet_io_read(ECONOPET_VIA_PORTB_ADDR) & VIA_PORTB_VERT_MASK);
        const unsigned phase = vert_before != 0u ? 1u : 0u;
        if (vert_phase_checked[phase]) {
            sleep_us(VERT_POLL_STEP_US);
            continue;
        }
        cpu_run_worker(IEEE_WORKER_OP_SHARED_CASS_IO, ECONOPET_VIA_PORTB_CASS_OUT_MASK, VIA_PORTB_CINT_DDRB, false);
        const uint8_t vert_after = (uint8_t)(pet_io_read(ECONOPET_VIA_PORTB_ADDR) & VIA_PORTB_VERT_MASK);
        if (vert_before == vert_after) {
            const uint8_t cpu_vert = (uint8_t)(spi_read_at(IEEE_WORKER_RESULT_ADDR + 1u) & VIA_PORTB_VERT_MASK);
            diag_check(cpu_vert == vert_before,
                       "isolated $E840 VIA PB5 (VERT) polarity mismatch: guest=$%02X physical=$%02X",
                       (unsigned)cpu_vert, (unsigned)vert_before);
            vert_phase_checked[phase] = true;
        }
    }
    verify_physical_isolated("VIA cassette toggle check", ECONOPET_VIA_PORTB_CASS_OUT_MASK);
    diag_check((pet_io_read(ECONOPET_VIA_PORTB_ADDR) & ECONOPET_VIA_PORTB_CASS_OUT_MASK) ==
                   ECONOPET_VIA_PORTB_CASS_OUT_MASK,
               "physical VIA CASS_WRITE toggle did not pass through");
    diag_check(vert_phase_checked[0] && vert_phase_checked[1],
               "VIA PB5 vertical retrace failed to bracket both VSYNC and active phases (%u/%u)",
               (unsigned)vert_phase_checked[0], (unsigned)vert_phase_checked[1]);

    cpu_run_worker(IEEE_WORKER_OP_RELEASE_BUS, 0u, 0u, false);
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
    pulse_hardware_reset();
    ieee_drive_reset();
    diag_check(ieee_drive_unmount_all(), "unmount failed before hot-park check");
    cpu_boot();

    // Leave the un-isolated physical bus mid-transfer with DIO=$3C and ATN, DAV, NRFD, and NDAC all asserted low.
    cpu_run_worker(IEEE_WORKER_OP_HOT_PARK_SETUP, 0u, 0u, false);
    const physical_bus_sample_t before_park = sample_physical_bus();
    check_dio_byte("pre-hot-park active DIO", before_park.dio, 0x3cu);
    diag_check(!before_park.dav && !before_park.nrfd && !before_park.ndac,
               "pre-hot-park physical handshake lines were not active low");

    // Hot-mount slot 0 without pulsing RESB: ieee_io_park_for_mount() must park all IEEE outputs high
    // and clear PIA2 IRQA1/IRQB1 without needing a manual re-arm.
    diag_check(ieee_drive_mount_scratch(0u, IEEE_DIAG_SCRATCH_PATH) == DOS_MEDIA_OK,
               "mount failed during hot-park check");
    ieee_io_park_for_mount();
    verify_physical_isolated("hot-parked bus", ECONOPET_VIA_PORTB_CASS_OUT_MASK);

    // While isolated, program a new guest controller state ($C3 on DIO, DAV/NDAC/ATN/NRFD released) into shadows.
    cpu_run_worker(IEEE_WORKER_OP_HOT_PARK_SETUP, 1u, 0u, false);
    verify_physical_isolated("isolated shadow update", ECONOPET_VIA_PORTB_CASS_OUT_MASK);

    // Unmount and restore physical PIA2/VIA from $70008-$7000F without pulsing RESB.
    ieee_drive_reset();
    diag_check(ieee_drive_unmount_all(), "unmount failed during shadow restore check");
    ieee_io_restore_unmounted();
    diag_check((pet_io_read(ECONOPET_PIA2_CRA_ADDR) & PIA_CONTROL_IRQ1_MASK) == 0u &&
                   (pet_io_read(ECONOPET_PIA2_CRB_ADDR) & PIA_CONTROL_IRQ1_MASK) == 0u,
               "unmount shadow restore left stale physical PIA2 IRQ flags set");
    verify_physical_restored_from_shadows("hot-unmount shadow restore");

    const physical_bus_sample_t restored = sample_physical_bus();
    check_dio_byte("hot-unmount restored DIO", restored.dio, 0xc3u);
    diag_check(restored.dav && restored.nrfd && restored.ndac && !restored.atn_irq && !restored.srq_irq,
               "hot-unmount restored unexpected control state");
    verify_cpu_physical_loopback("post-hot-unmount loopback", 0x69u);
}

/** Drain storage, unmount existing disks, purge /tmp, and create a fresh unmounted scratch D64. */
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
    if (!diag_scratch_ensure_dir(error_out, error_size)) {
        return false;
    }
    if (!diskimage_create_file(IEEE_DIAG_SCRATCH_PATH, diskimage_type_d64)) {
        snprintf(error_out, error_size, "failed to create '%s'", IEEE_DIAG_SCRATCH_PATH);
        return false;
    }
    return true;
}

/** Reset IFC/snooped shadows, flush any aborted scratch session, unmount, and purge /tmp. */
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
    .description = "IEEE-488 loopback and isolation test (disconnect IEEE cable)",
    .confirm = NULL,
    .prepare = ieee_prepare,
    .begin_cycle = NULL,
    .cleanup = ieee_cleanup,
    .suites = ieee_suites,
    .suite_count = count_of(ieee_suites),
};
