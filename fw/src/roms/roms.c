// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "roms.h"

#include "diag/log/log.h"
#include "display/display.h"
#include "driver.h"
#include "fatal.h"
#include "hardware_contract.h"
#include "menu/menu.h"
#include "pet.h"
#include "sd/sd.h"
#include "system/state.h"
#include "usb/keyboard.h"

const uint8_t __in_flash(".rom_chars_e800") rom_chars_e800[0x800] = {
    #include "roms/901447_10.h"
};

const uint8_t __in_flash(".rom_menu_ff00") rom_menu_ff00[] = {
    #include "roms/menu_rom.h"
};

const uint8_t* const p_video_font_000 = rom_chars_e800;
const uint8_t* const p_video_font_400 = rom_chars_e800 + 0x400;

#define CHAR_ROM_SRAM_ADDRESS ECONOPET_WB_BRAM_BASE_ADDR
#define CHAR_ROM_SRAM_SIZE (1u << ECONOPET_BRAM_ADDR_WIDTH)
#define MENU_ROM_TIMEOUT_US 2000000u
#define MENU_ROM_POLL_US 1000u

static uint8_t custom_char_rom[CHAR_ROM_SRAM_SIZE];

/** Poll MENU_ROM_STAGE_ADDRESS until stage <= observed <= DONE or MENU_ROM_TIMEOUT_US elapses from start. */
static bool wait_menu_rom_stage(const menu_rom_stage_t stage, const uint64_t start,
                                void (*service)(void)) {
    uint8_t observed;

    // The caller initializes MENU_ROM_STAGE_ADDRESS before polling. Requiring
    // observed to stay within [stage, MENU_ROM_STAGE_DONE] guards against SRAM
    // read faults (such as 0xFF on an unseated or dead bus).
    while ((observed = spi_read_once(MENU_ROM_STAGE_ADDRESS)) < (uint8_t)stage ||
           observed > (uint8_t)MENU_ROM_STAGE_DONE) {
        if (time_us_64() - start >= MENU_ROM_TIMEOUT_US) {
            log_warn("ROM timeout: stage=%02X (expected >=%02X)", observed, (unsigned int)stage);
            log_warn("ROM CPU=%02X select=%02X status=%02X", (unsigned int)get_cpu(),
                     spi_read_at(ECONOPET_WB_CPU_SEL_ADDR), spi_read_at(ECONOPET_WB_STATUS_ADDR));
            log_warn("ROM breakpoint address=$%04X", bp_hit_addr());
            return false;
        }
        if (service != NULL) {
            service();
        } else {
            sleep_us(MENU_ROM_POLL_US);
        }
    }
    return true;
}

void roms_refresh_char_rom(void) {
    spi_read(CHAR_ROM_SRAM_ADDRESS, sizeof(custom_char_rom), custom_char_rom);
}

void roms_use_builtin_char_rom(void) {
    _Static_assert(sizeof(rom_chars_e800) <= sizeof(custom_char_rom),
                   "built-in character ROM exceeds SRAM font buffer");
    memset(custom_char_rom, 0, sizeof(custom_char_rom));
    memcpy(custom_char_rom, rom_chars_e800, sizeof(rom_chars_e800));
}

const uint8_t* roms_get_char_rom(video_text_mode_t mode) {
    // Quadrant is {crtc_chr_option, mode}, matching video.sv.
    // crtc_chr_option is MA13 -- bit 5 of R12.
    const bool crtc_chr_option =
        (system_state.pet_crtc_registers[CRTC_R12_START_ADDR_HI] & 0x20) != 0;
    const unsigned int quadrant =
        ((unsigned int) crtc_chr_option << 1) | (mode == video_text_mode_lower ? 1u : 0u);
    return custom_char_rom + quadrant * 0x400;
}

/** Load menu.rom into SRAM, point the reset vector at reason, and reset the soft 6502. */
static void start_menu_rom(menu_rom_boot_reason_t reason) {
    vet(reason < 2, "Menu ROM boot reason out of range: %d", reason);
    log_info("diagnostic ROM: %s", reason == MENU_ROM_BOOT_NORMAL ? "startup" : "fatal tune");

    // Suspended CPU while initializing ROMs.
    set_cpu(CPU_HALT);

    // Menus and fatal rendering must not depend on physical CPU detection.
    set_cpu_type(CPU_SOFT_6502);

    // ROM diagnostics use a fixed 40-column lowercase display.
    system_state.pet_display_columns = pet_display_columns_40;
    system_state.video_text_mode = video_text_mode_graphics;
    system_state_set_video_ram_mask(&system_state, pet_video_ram_mask_1kb);
    system_state.pet_jiffy_source = pet_jiffy_source_vert_drive;
    write_pet_model(&system_state);

    spi_write(/* dest: */ MENU_ROM_START_ADDRESS, /* pSrc: */ rom_menu_ff00,  sizeof(rom_menu_ff00));   // Load menu ROM
    spi_write(/* dest: */ CHAR_ROM_SRAM_ADDRESS, /* pSrc: */ rom_chars_e800, sizeof(rom_chars_e800));   // Load character ROM
    roms_refresh_char_rom();

    // Set reset vector to jump table entry at $FF00 + reason.
    uint16_t reset_vector = MENU_ROM_START_ADDRESS + (reason * 3);
    spi_write_at(0xFFFC, reset_vector & 0xFF);         // Low byte
    spi_write_at(0xFFFD, (reset_vector >> 8) & 0xFF);  // High byte

    spi_write_at(MENU_ROM_STAGE_ADDRESS, MENU_ROM_STAGE_RESET);
    pet_reset();
}

bool menu_rom_try_run(const menu_rom_boot_reason_t reason, void (*service)(void)) {
    start_menu_rom(reason);
    const uint64_t start = time_us_64();

    // Wait for init_io before restoring DIP-selected 50/60 Hz CRTC defaults so menu.rom's
    // fixed CRTC table does not overwrite them.
    if (!wait_menu_rom_stage(MENU_ROM_STAGE_INIT, start, service)) {
        set_cpu(CPU_HALT);
        display_reset_crtc();
        return false;
    }

    display_reset_crtc();

    const bool completed = wait_menu_rom_stage(MENU_ROM_STAGE_DONE, start, service);
    set_cpu(CPU_HALT);
    return completed;
}

void menu_rom_run(const menu_rom_boot_reason_t reason, void (*service)(void)) {
    const bool ok = menu_rom_try_run(reason, service);
    vet(ok, "menu_rom_run(): ROM timed out");
}
