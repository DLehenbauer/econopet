// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "system/system.h"

#include "breakpoint.h"
#include "display/display.h"
#include "display/window.h"
#include "driver.h"
#include "fatal.h"
#include "hardware_contract.h"
#include "ieee/ieee_drive.h"
#include "ieee/ieee_io.h"
#include "input/pet_keyboard.h"
#include "pet.h"
#include "reset.h"
#include "roms/roms.h"
#include "system/state.h"

#define CONSOLE_SCREEN_BYTES VIDEO_PLANE_CAPACITY
#define CONSOLE_COLOR_BYTES VIDEO_COLOR_CAPACITY
#define CONSOLE_FONT_BYTES 0x800u

typedef enum {
    CONSOLE_BORROW_INACTIVE,
    CONSOLE_BORROW_ENTERING,
    CONSOLE_BORROW_ACTIVE,
} console_borrow_state_t;

static system_operation_t mode = system_operation_boot;
static struct {
    console_borrow_state_t state;
    uint8_t screen[CONSOLE_SCREEN_BYTES], colors[CONSOLE_COLOR_BYTES], font[CONSOLE_FONT_BYTES];
    uint8_t physical_colors[VIDEO_RAM_UNIT_BYTES];
    uint8_t crtc[ECONOPET_CRTC_SYNC_REG_COUNT], host_crtc[ECONOPET_CRTC_SYNC_REG_COUNT];
    uint8_t cra, crb, ddra, ddrb, ora, pcr, video, audio, cpu, selection;
    /** Whether virtual IEEE emulation was active when system_suspend() borrowed the console. */
    bool ieee_enabled;
    video_source_t source;
    video_text_mode_t text;
    pet_display_columns_t columns;
    uint8_t video_mask;
    pet_jiffy_source_t jiffy_source;
} console_borrow;

/** Capture DDRs through their selected registers without driving input pins to inspect latches. */
static void save_pia(void) {
    console_borrow.cra = pet_io_read(ECONOPET_PIA1_CRA_ADDR) & ECONOPET_PIA_CONTROL_WRITABLE_MASK;
    console_borrow.crb = pet_io_read(ECONOPET_PIA1_CRB_ADDR) & ECONOPET_PIA_CONTROL_WRITABLE_MASK;
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, console_borrow.cra & ~ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    console_borrow.ddra = pet_io_read(ECONOPET_PIA1_PORTA_ADDR);
    pet_io_write(ECONOPET_PIA1_CRB_ADDR, console_borrow.crb & ~ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    console_borrow.ddrb = pet_io_read(ECONOPET_PIA1_PORTB_ADDR);
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, console_borrow.cra | ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    console_borrow.ora = pet_io_read(ECONOPET_PIA1_PORTA_ADDR);
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, console_borrow.cra);
    pet_io_write(ECONOPET_PIA1_CRB_ADDR, console_borrow.crb);
}

/** Borrow only keyboard direction/data-selection fields, leaving ORB and C2 modes alone. */
static void setup_pia(void) {
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, console_borrow.cra & ~ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA1_PORTA_ADDR, console_borrow.ddra | ECONOPET_PIA1_PORTA_KEY_MASK);
    pet_io_write(ECONOPET_PIA1_CRB_ADDR, console_borrow.crb & ~ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA1_PORTB_ADDR, 0);
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, console_borrow.cra | ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA1_CRB_ADDR, console_borrow.crb | ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
}

/** Restore observable ORA before returning guest directions and register selection. */
static void restore_pia(void) {
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, console_borrow.cra | ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA1_PORTA_ADDR, console_borrow.ora);
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, console_borrow.cra & ~ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA1_PORTA_ADDR, console_borrow.ddra);
    pet_io_write(ECONOPET_PIA1_CRB_ADDR, console_borrow.crb & ~ECONOPET_PIA_CONTROL_DATA_SELECT_MASK);
    pet_io_write(ECONOPET_PIA1_PORTB_ADDR, console_borrow.ddrb);
    pet_io_write(ECONOPET_PIA1_CRA_ADDR, console_borrow.cra);
    pet_io_write(ECONOPET_PIA1_CRB_ADDR, console_borrow.crb);
}

/** Retire a completed or partial console borrow without restoring its snapshot. */
static void abandon_console(void) {
    if (console_borrow.state == CONSOLE_BORROW_INACTIVE) {
        return;
    }
    pet_keyboard_end();
    // Leave coordinated fabric/firmware reset to the terminal path.
    set_cpu(CPU_HALT);
    console_borrow.state = CONSOLE_BORROW_INACTIVE;
}

void system_init(void) {
    mode = system_operation_boot;
    ieee_io_init();
    console_borrow.state = CONSOLE_BORROW_INACTIVE;
}

system_operation_t system_mode(void) {
    return mode;
}

bool system_suspend(void) {
    if (mode == system_operation_diagnostic ||
        mode == system_operation_console ||
        console_borrow.state != CONSOLE_BORROW_INACTIVE) {
        return false;
    }
    console_borrow.state = CONSOLE_BORROW_ENTERING;

    // Acquire CPU ownership without rewriting the guest control or breakpoint latch.
    console_borrow.cpu = get_cpu();
    console_borrow.selection = spi_read_at(ECONOPET_WB_CPU_SEL_ADDR);
    console_borrow.audio =
        spi_read_at(ECONOPET_WB_AUDIO_ADDR) & ECONOPET_REG_AUDIO_ENABLE_MASK;
    spi_write_at(ECONOPET_WB_AUDIO_ADDR, 0);
    set_cpu((cpu_state_t)(console_borrow.cpu & ~CPU_READY));

    // Save physical bytes, not stale host pixels or the replacement font.
    spi_read(VIDEO_RAM_ADDRESS, sizeof(console_borrow.screen), console_borrow.screen);
    memcpy(console_borrow.colors,
           system_state.video_char_buffer + VIDEO_COLOR_OFFSET,
           sizeof(console_borrow.colors));
    spi_read(ECONOPET_WB_BRAM_BASE_ADDR, sizeof(console_borrow.font), console_borrow.font);
    console_borrow.video = spi_read_at(ECONOPET_WB_VIDEO_ADDR);
    console_borrow.ieee_enabled = ieee_drive_enabled();
    console_borrow.pcr = pet_io_read(ECONOPET_VIA_PCR_ADDR);
    save_pia();
    console_borrow.source = system_state.video_source;
    console_borrow.text = system_state.video_text_mode;
    console_borrow.columns = system_state.pet_display_columns;
    console_borrow.video_mask = system_state.video_ram_mask;
    console_borrow.jiffy_source = system_state.pet_jiffy_source;
    if (console_borrow.video_mask == pet_video_ram_mask_colourpet) {
        spi_read(VIDEO_COLOR_ADDRESS,
                 sizeof(console_borrow.physical_colors), console_borrow.physical_colors);
    }
    memcpy(console_borrow.host_crtc,
           system_state.pet_crtc_registers, sizeof(console_borrow.host_crtc));
    spi_read(ECONOPET_WB_CRTC_BASE_ADDR, sizeof(console_borrow.crtc), console_borrow.crtc);

    // Install the console policy only after the complete snapshot is valid.
    setup_pia();
    pet_io_write(ECONOPET_VIA_PCR_ADDR, (console_borrow.pcr & ~ECONOPET_VIA_PCR_CA2_MASK) | ECONOPET_VIA_PCR_CA2_HIGH);
    (void)display_init_firmware(pet_display_columns_40, VIDEO_DEFAULT_ATTRIBUTE);
    pet_keyboard_begin(console_borrow.ora);
    console_borrow.state = CONSOLE_BORROW_ACTIVE;
    mode = system_operation_console;
    return true;
}

void system_restore(const bool resume) {
    vet(mode == system_operation_console,
        "restoring firmware console outside console operation");
    vet(console_borrow.state == CONSOLE_BORROW_ACTIVE,
        "restoring incomplete firmware console borrow");
    pet_keyboard_end();

    // Keep the guest suspended until physical bytes and renderer state agree.
    system_state.video_source = video_source_pet;
    spi_write(VIDEO_RAM_ADDRESS,
              console_borrow.screen, sizeof(console_borrow.screen));
    if (console_borrow.video_mask == pet_video_ram_mask_colourpet) {
        spi_write(VIDEO_COLOR_ADDRESS,
                  console_borrow.physical_colors,
                  sizeof(console_borrow.physical_colors));
    }
    spi_write(ECONOPET_WB_BRAM_BASE_ADDR,
              console_borrow.font, sizeof(console_borrow.font));
    roms_refresh_char_rom();
    spi_write(ECONOPET_WB_CRTC_BASE_ADDR, console_borrow.crtc, sizeof(console_borrow.crtc));
    spi_write_at(ECONOPET_WB_VIDEO_ADDR, console_borrow.video);
    restore_pia();
    // Only synchronize physical IEEE I/O when resuming the suspended guest; Reset/Change Config
    // immediately invoke pet_reset() (asserting RESB/IFC) and must not drive stale virtual shadows.
    if (resume) {
        ieee_io_resume(console_borrow.ieee_enabled);
    }
    pet_io_write(ECONOPET_VIA_PCR_ADDR, console_borrow.pcr);
    memcpy(system_state.video_char_buffer,
           console_borrow.screen, sizeof(console_borrow.screen));
    memcpy(system_state.video_char_buffer + VIDEO_COLOR_OFFSET,
           console_borrow.colors, sizeof(console_borrow.colors));
    memcpy(system_state.pet_crtc_registers,
           console_borrow.host_crtc, sizeof(console_borrow.host_crtc));
    system_state.pet_display_columns = console_borrow.columns;
    system_state_set_video_ram_mask(&system_state, console_borrow.video_mask);
    system_state.pet_jiffy_source = console_borrow.jiffy_source;
    system_state.video_text_mode = console_borrow.text;
    system_state.video_source = console_borrow.source;
    vet(get_cpu() == (cpu_state_t)(console_borrow.cpu & ~CPU_READY) &&
            spi_read_at(ECONOPET_WB_CPU_SEL_ADDR) == console_borrow.selection,
        "guest control changed during firmware console");

    if (resume) {
        set_cpu((cpu_state_t)console_borrow.cpu);
        mode = system_operation_guest;
    }
    spi_write_at(ECONOPET_WB_AUDIO_ADDR, console_borrow.audio);
    console_borrow.state = CONSOLE_BORROW_INACTIVE;
}

void system_reset_guest(void) {
    system_state.video_source = video_source_pet;
    pet_reset();
    mode = system_operation_guest;
}

void system_takeover(void) {
    if (mode == system_operation_diagnostic) {
        return;
    }
    mode = system_operation_diagnostic;
    abandon_console();
}

void __attribute__((noreturn)) system_reset(void) {
    system_takeover();
    mcu_reset();
    __builtin_unreachable();
}

void system_task(void) {
    if (mode != system_operation_guest) {
        return;
    }
    bp_task();
    pet_task();
    if (mode == system_operation_guest) {
        ieee_io_task();
    }
}
