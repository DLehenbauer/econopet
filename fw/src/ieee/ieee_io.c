// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "ieee/ieee_io.h"

#include "driver.h"
#include "fatal.h"
#include "hardware_contract.h"
#include "ieee/ieee_drive.h"
#include "ieee/ieee_protocol.h"

/** Settle delay (microseconds) after clearing CPU_READY before issuing an I/O bridge write. */
#define CPU_HALT_SETTLE_US 4u
/** Bounded per-phase wait (microseconds) when retiring external IEEE-488 devices on hot-mount. */
#define IEEE_ABORT_TIMEOUT_US 2000u
/** Allow interrupt-driven external adapters to respond to ATN without hardware ATNA. */
#define IEEE_ATN_SETTLE_US 100u

/** Last non-IEEE VIA DDRB value written to physical VIA while virtual IEEE drives are enabled. */
static uint8_t parked_via_ddrb;

void ieee_io_init(void) {
    parked_via_ddrb = 0x00u;
}

/**
 * Park physical PIA2 Port A/B and CA2/CB2 as inputs with ORA/ORB selected.
 *
 * When precharge is true, briefly drives Port B and CA2/CB2 high first so the
 * W65C21N output latches hold released ('1') states and charge capacitive bus
 * nodes high before switching to passive pull-ups / input mode.
 */
static void park_pia2_inputs(const bool precharge) {
    // Pre-charge Port B pins and manual C2 outputs high before switching to input mode.
    if (precharge) {
        pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
        pet_io_write(ECONOPET_PIA2_PORTB_ADDR, 0xffu);
        pet_io_write(ECONOPET_PIA2_CRB_ADDR, 0x00u);
        pet_io_write(ECONOPET_PIA2_PORTB_ADDR, 0xffu);
        pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
        pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    }

    // Clear DDRA and DDRB to all-inputs (leaving CA2/CB2 as inputs) and reselect ORA/ORB.
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_PORTA_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);

    // Clear latched edge flags (such as ATN_IN from hot-park retirement) so PIA2 stays quiet.
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    (void)pet_io_read(ECONOPET_PIA2_PORTB_ADDR);
}

/** Poll physical VIA Port B until (IRB & mask) == expected or IEEE_ABORT_TIMEOUT_US elapses. */
static bool wait_via_ieee_mask(const uint8_t mask, const uint8_t expected) {
    // Sample physical VIA Port B until the masked inputs match expected or the deadline expires.
    const uint64_t start = time_us_64();
    for (;;) {
        if ((pet_io_read(ECONOPET_VIA_PORTB_ADDR) & mask) == expected) {
            return true;
        }
        if (time_us_64() - start >= IEEE_ABORT_TIMEOUT_US) {
            return false;
        }
    }
}

/**
 * Handshake one IEEE-488 command byte over physical PIA2 under already-asserted ATN.
 *
 * Mirrors PET KERNAL ISOUR (KERNAL_PET_4.0_REC/ob1src): returns false immediately
 * when no external acceptor holds NRFD or NDAC low (device not present), or if
 * an acceptor stalls past IEEE_ABORT_TIMEOUT_US.
 */
static bool send_physical_atn_command(const uint8_t command) {
    // Bail out immediately if neither NRFD nor NDAC is pulled low by an external acceptor.
    const uint8_t initial = pet_io_read(ECONOPET_VIA_PORTB_ADDR) & (ECONOPET_VIA_PORTB_NRFD_IN_MASK | ECONOPET_VIA_PORTB_NDAC_IN_MASK);
    if (initial == (ECONOPET_VIA_PORTB_NRFD_IN_MASK | ECONOPET_VIA_PORTB_NDAC_IN_MASK)) {
        return false;
    }

    // Drive active-low DIO on PIA2 Port B and wait for all acceptors to release NRFD.
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, (uint8_t)~command);
    if (!wait_via_ieee_mask(ECONOPET_VIA_PORTB_NRFD_IN_MASK, ECONOPET_VIA_PORTB_NRFD_IN_MASK)) {
        pet_io_write(ECONOPET_PIA2_PORTB_ADDR, 0xffu);
        return false;
    }

    // Assert DAV low until all acceptors release NDAC, then release DAV and DIO.
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_LOW);
    const bool accepted = wait_via_ieee_mask(ECONOPET_VIA_PORTB_NDAC_IN_MASK, ECONOPET_VIA_PORTB_NDAC_IN_MASK);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, 0xffu);

    // Wait for acceptors to re-arm NDAC low before the next command or ATN release.
    return accepted && wait_via_ieee_mask(ECONOPET_VIA_PORTB_NDAC_IN_MASK, 0x00u);
}

/**
 * Retire any active external IEEE-488 talkers or listeners before hot-isolating
 * the physical port in the menu (where RESB/IFC was not pulsed).
 *
 * Per Commodore 4040/8050/8250 DOS (DOS_4040/ieee, DOS_8250/ieee ATNIRQ), merely
 * releasing control lines leaves an addressed listener holding NDAC low in LSN10
 * or advances an addressed talker into driving DIO/DAV low in TLK20. Asserting
 * ATN triggers ATNIRQ + ATNA to free peripheral DAV/EOI/DIO immediately, and
 * UNLISTEN ($3F) + UNTALK ($5F) clear LSNACT/TLKACT so ATN release returns all
 * external peripherals to IDLE with DAV, NRFD, and NDAC released.
 */
static void retire_physical_ieee_bus(const uint8_t parked_ddrb) {
    // Preserve non-IEEE VIA ORB outputs while releasing NRFD_OUT and asserting ATN_OUT low.
    // Note: VIA Port B reads return external pin levels on input bits rather than
    // the output latch, so reconstruct the guest ORB latch from ieee.sv's snoop.
    const uint8_t preserved_orb =
        (uint8_t)(spi_read_at(ECONOPET_WB_IEEE_VIA_ORB_ADDR) & ~ECONOPET_VIA_PORTB_IEEE_OUT_MASK);
    // Release any active external ATN first so already-asserted ATN (e.g. guest halted
    // mid-ISOUR) still generates a fresh falling ATN edge for external ATNIRQ.
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, 0xffu);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, 0xffu);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_C2_HIGH);
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, (uint8_t)(preserved_orb | ECONOPET_VIA_PORTB_IEEE_OUT_MASK));
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, (uint8_t)(parked_ddrb | ECONOPET_VIA_PORTB_IEEE_OUT_MASK));
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, (uint8_t)(preserved_orb | ECONOPET_VIA_PORTB_NRFD_OUT_MASK));

    // DAV may already be released before an interrupt-driven adapter responds.
    // Give it a bounded settling interval before deciding no acceptor is present.
    if (wait_via_ieee_mask(ECONOPET_VIA_PORTB_DAV_IN_MASK, ECONOPET_VIA_PORTB_DAV_IN_MASK)) {
        sleep_us(IEEE_ATN_SETTLE_US);
        if (send_physical_atn_command(IEEE_CMD_UNLISTEN)) {
            (void)send_physical_atn_command(IEEE_CMD_UNTALK);
        }
    }

    // Release ATN_OUT high and wait up to IEEE_ABORT_TIMEOUT_US for peripherals to enter IDLE.
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, (uint8_t)(preserved_orb | ECONOPET_VIA_PORTB_IEEE_OUT_MASK));
    (void)wait_via_ieee_mask(ECONOPET_VIA_PORTB_IEEE_IN_MASK, ECONOPET_VIA_PORTB_IEEE_IN_MASK);
}

/**
 * Isolate external IEEE-488 outputs on physical VIA and PIA2 after reset while
 * leaving non-IEEE VIA directions at their 0x00 hardware reset state until the
 * guest writes VIA DDRB.
 */
void ieee_io_park_after_reset(void) {
    // Preserve snooped non-IEEE VIA ORB bits (such as PB4 ~CASS2_MOTOR) and clear
    // DDRB to 0x00 first so PB2:1 pre-charge never arms or asserts ~CASS2_MOTOR.
    vet(!(get_cpu() & CPU_READY), "parking IEEE I/O while CPU is ready");
    const uint8_t preserved_orb =
        (uint8_t)(spi_read_at(ECONOPET_WB_IEEE_VIA_ORB_ADDR) & ~ECONOPET_VIA_PORTB_IEEE_OUT_MASK);
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, 0x00u);
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, (uint8_t)(preserved_orb | ECONOPET_VIA_PORTB_IEEE_OUT_MASK));
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, ECONOPET_VIA_PORTB_IEEE_OUT_MASK);
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, 0x00u);
    parked_via_ddrb = 0x00u;

    // Pre-charge and park PIA2 DIO, NDAC, and DAV pins as inputs.
    park_pia2_inputs(true);
}

void ieee_io_park_for_mount(void) {
    // Reconstruct non-IEEE VIA directions from the guest snoop, retire external peers, and park.
    vet(!(get_cpu() & CPU_READY), "hot-parking IEEE I/O while CPU is ready");
    const uint8_t guest_ddrb = spi_read_at(ECONOPET_WB_IEEE_VIA_DDRB_ADDR);
    const uint8_t parked_ddrb = (uint8_t)(guest_ddrb & ~ECONOPET_VIA_PORTB_IEEE_OUT_MASK);
    retire_physical_ieee_bus(parked_ddrb);
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, parked_ddrb);
    parked_via_ddrb = parked_ddrb;
    park_pia2_inputs(true);
}

void ieee_io_sync_parked_via_ddrb(void) {
    // Apply the settled non-IEEE guest VIA DDRB bits while keeping PB2:1 parked as inputs.
    vet(!(get_cpu() & CPU_READY), "syncing parked VIA DDRB while CPU is ready");
    const uint8_t settled_ddrb =
        (uint8_t)(spi_read_at(ECONOPET_WB_IEEE_VIA_DDRB_ADDR) & ~ECONOPET_VIA_PORTB_IEEE_OUT_MASK);
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, settled_ddrb);
    parked_via_ddrb = settled_ddrb;
}

void ieee_io_restore_unmounted(void) {
    // Read the contiguous guest PIA2 and VIA shadow block snooped by ieee.sv.
    vet(!(get_cpu() & CPU_READY), "restoring unmounted IEEE I/O while CPU is ready");
    enum {
        SHADOW_PIA2_ORA = 0,
        SHADOW_PIA2_DDRA,
        SHADOW_PIA2_CRA,
        SHADOW_PIA2_ORB,
        SHADOW_PIA2_DDRB,
        SHADOW_PIA2_CRB,
        SHADOW_VIA_ORB,
        SHADOW_VIA_DDRB,
        SHADOW_COUNT,
    };
    static_assert(
        ECONOPET_WB_IEEE_PIA2_DDRA_ADDR == ECONOPET_WB_IEEE_PIA2_ORA_ADDR + SHADOW_PIA2_DDRA &&
            ECONOPET_WB_IEEE_PIA2_CRA_ADDR == ECONOPET_WB_IEEE_PIA2_ORA_ADDR + SHADOW_PIA2_CRA &&
            ECONOPET_WB_IEEE_PIA2_ORB_ADDR == ECONOPET_WB_IEEE_PIA2_ORA_ADDR + SHADOW_PIA2_ORB &&
            ECONOPET_WB_IEEE_PIA2_DDRB_ADDR == ECONOPET_WB_IEEE_PIA2_ORA_ADDR + SHADOW_PIA2_DDRB &&
            ECONOPET_WB_IEEE_PIA2_CRB_ADDR == ECONOPET_WB_IEEE_PIA2_ORA_ADDR + SHADOW_PIA2_CRB &&
            ECONOPET_WB_IEEE_VIA_ORB_ADDR == ECONOPET_WB_IEEE_PIA2_ORA_ADDR + SHADOW_VIA_ORB &&
            ECONOPET_WB_IEEE_VIA_DDRB_ADDR == ECONOPET_WB_IEEE_PIA2_ORA_ADDR + SHADOW_VIA_DDRB,
        "IEEE guest I/O shadow registers must remain contiguous");
    uint8_t shadow[SHADOW_COUNT];
    spi_read(ECONOPET_WB_IEEE_PIA2_ORA_ADDR, sizeof(shadow), shadow);

    // Program PIA2 Port A/B output latches before enabling DDRs, then clear stale edge flags
    // while IRQs are still masked before restoring final guest control modes.
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA2_PORTA_ADDR, shadow[SHADOW_PIA2_ORA]);
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_PORTA_ADDR, shadow[SHADOW_PIA2_DDRA]);
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    (void)pet_io_read(ECONOPET_PIA2_PORTA_ADDR);
    pet_io_write(ECONOPET_PIA2_CRA_ADDR, (uint8_t)(shadow[SHADOW_PIA2_CRA] & ECONOPET_PIA_CONTROL_WRITABLE_MASK));

    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, shadow[SHADOW_PIA2_ORB]);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, 0x00u);
    pet_io_write(ECONOPET_PIA2_PORTB_ADDR, shadow[SHADOW_PIA2_DDRB]);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    (void)pet_io_read(ECONOPET_PIA2_PORTB_ADDR);
    pet_io_write(ECONOPET_PIA2_CRB_ADDR, (uint8_t)(shadow[SHADOW_PIA2_CRB] & ECONOPET_PIA_CONTROL_WRITABLE_MASK));

    // Restore physical VIA ORB before VIA DDRB so external ATN/NRFD resume at their guest levels.
    pet_io_write(ECONOPET_VIA_PORTB_ADDR, shadow[SHADOW_VIA_ORB]);
    pet_io_write(ECONOPET_VIA_DDRB_ADDR, shadow[SHADOW_VIA_DDRB]);
    parked_via_ddrb = 0x00u;
}

/**
 * Propagate non-IEEE guest VIA DDRB changes (such as PET CINT enabling PB4:3
 * cassette outputs) to physical VIA when virtual IEEE emulation suppresses $E842.
 */
void ieee_io_task(void) {
    if (!ieee_drive_enabled()) {
        return;
    }

    // Fast path: return immediately when physical VIA DDRB already matches the masked snoop.
    const uint8_t target_ddrb =
        (uint8_t)(spi_read_at(ECONOPET_WB_IEEE_VIA_DDRB_ADDR) & ~ECONOPET_VIA_PORTB_IEEE_OUT_MASK);
    if (target_ddrb == parked_via_ddrb) {
        return;
    }

    // Only borrow a bus slot when the guest CPU is actively running outside a breakpoint halt.
    const cpu_state_t cpu = get_cpu();
    if (cpu != CPU_READY ||
        (spi_read_at(ECONOPET_WB_STATUS_ADDR) & ECONOPET_REG_STATUS_BP_HALT_MASK) != 0) {
        return;
    }

    // Pause CPU_READY, let any in-flight 6502 write sequence finish, and apply the settled mask.
    set_cpu(CPU_HALT);
    sleep_us(CPU_HALT_SETTLE_US);
    ieee_io_sync_parked_via_ddrb();
    set_cpu(cpu);
}

/**
 * Synchronize physical VIA and PIA2 IEEE pin directions with virtual-drive
 * presence when returning from the firmware menu to the guest.
 */
void ieee_io_resume(const bool was_enabled) {
    const bool enabled = ieee_drive_enabled();
    if (enabled) {
        if (!was_enabled) {
            ieee_io_park_for_mount();
        } else {
            ieee_io_sync_parked_via_ddrb();
            park_pia2_inputs(false);
        }
    } else if (was_enabled) {
        ieee_io_restore_unmounted();
    }
}
