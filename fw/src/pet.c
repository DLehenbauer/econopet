// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "pet.h"

#include "display/char_encoding.h"
#include "display/display.h"
#include "driver.h"
#include "ieee/ieee_drive.h"
#include "ieee/ieee_io.h"
#include "input/input_routing.h"
#include "input/keyboard_core.h"
#include "menu/menu.h"
#include "sd/activity.h"
#include "system/state.h"
#include "usb/keyboard.h"

#define STORAGE_IDLE_POLL_US 1000u

void pet_wait_for_storage_idle(void) {
    for (;;) {
        ieee_drive_task();
        if (sd_activity_quiet())
            return;
        sleep_us(STORAGE_IDLE_POLL_US);
    }
}

void pet_task(void) {
    if (input_routing_pending_request().action == input_system_none || !sd_activity_quiet())
        return;
    const input_system_request_t request = input_routing_take_request();
    // Consume only when execution can begin, leaving input and drive servicing to the main loop.
    if (request.action == input_system_request_reset)
        pet_reset();
    else
        menu_enter();
}

// Performs a full PET reset, including CPU, IEEE-488 drive, and USB keyboard
// state.
//
// NOTE: PET/fabric resets *must* go through `pet_reset()`. Pulling the CPU
//       /RESB pin low independently is unsupported, as firmware does not detect
//       or recover from an independent fabric reset.
void pet_reset() {
    // Per the W65C02S datasheet (sections 3.10 - 3.11):
    //
    //  * The CPU requires a minimum of 2 clock cycles to reset.  The CPU clock is 1 MHz (1 us period).
    //  * Deasserting RDY prevents the CPU from advancing it's state on negative PHI2 edges.
    // 
    // (See: https://www.westerndesigncenter.com/wdc/documentation/w65c02s.pdf)

    // Out of paranoia, deassert CPU 'reset' to ensure the CPU observes a clean reset pulse.
    set_cpu(CPU_HALT);
    sleep_us(4);

    ieee_drive_reset();
    input_routing_reset();
    keyboard_core_reset(&system_state);
    dispatch_key_events();

    // Initialize CRTC registers to the default state for a 40-column CRTC
    // model. This is necessary for original and upgrade ROMs, which do not
    // initialize the CRTC registers themselves.
    display_reset_crtc();

    memset(system_state.video_char_buffer, VROM_SPACE, VIDEO_PLANE_CAPACITY);
    memset(system_state.video_char_buffer + VIDEO_COLOR_OFFSET,
           VIDEO_DEFAULT_ATTRIBUTE, VIDEO_COLOR_CAPACITY);
    // Keep the last physical observation for held-key suppression across the reset.
    memset(usb_key_matrix, 0xff, sizeof(usb_key_matrix));           // Clear USB keyboard matrix
    
    // Assert CPU 'reset' while execution remains suspended.
    set_cpu(CPU_RESET);
    sleep_us(4);

    // When virtual IEEE drives are mounted, deassert peripheral RESB while holding
    // the CPU halted so physical VIA/PIA2 IEEE pins can be pre-charged high and
    // parked as inputs before the guest begins execution.
    if (ieee_drive_enabled()) {
        set_cpu(CPU_HALT);
        sleep_us(4);
        ieee_io_park_after_reset();
    }

    // A breakpoint can latch after the last status poll but before a pending reset
    // is serviced. Reset abandons the interrupted instruction, so its halt event
    // must not remain latched and block the new reset-vector execution. Clearing
    // the halt does not remove the breakpoint entry or its STP patch. If execution
    // reaches that address after reset, the breakpoint fires again normally.
    bp_clear_halt();

    // Finally, deassert CPU 'reset' and allow the CPU to execute instructions.
    set_cpu(CPU_READY);
}

void pet_nmi() {
    // NMI preserves the interrupted CPU context, unlike reset. The caller must
    // finish any pending breakpoint transaction before pulsing NMI. Clearing a
    // halt here would leave STP at the saved PC, while pulsing NMI before the
    // temporary patch, restore, and optional rearm complete could change the
    // execution point for the entire breakpoint sequence.
    // Out of paranoia, deassert CPU 'NMI' to ensure the CPU observes a clean pulse.
    set_cpu(CPU_READY);
    sleep_us(4);
    
    // Assert CPU 'nmi'.
    set_cpu(CPU_READY | CPU_NMI);
    sleep_us(4);
    
    // Finally, deassert CPU 'NMI'.
    set_cpu(CPU_READY);
}
