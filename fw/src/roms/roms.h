// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include "system/state.h"

#define MENU_ROM_START_ADDRESS 0xFF00
#define MENU_ROM_STAGE_ADDRESS 0x0200u

/**
 * Monotonically increasing progress stages published by menu.rom at
 * MENU_ROM_STAGE_ADDRESS (cleared to MENU_ROM_STAGE_RESET by start_menu_rom()).
 */
typedef enum {
    MENU_ROM_STAGE_RESET = 0,
    MENU_ROM_STAGE_INIT  = 1,
    MENU_ROM_STAGE_DONE  = 2,
} menu_rom_stage_t;

extern const uint8_t rom_chars_e800[0x800];
extern const uint8_t* const p_video_font_000;
extern const uint8_t* const p_video_font_400;

// Refresh the HDMI renderer's character ROM from FPGA SRAM.
void roms_refresh_char_rom(void);

/** Load built-in flash glyphs into the HDMI renderer's SRAM font without SPI access. */
void roms_use_builtin_char_rom(void);

// 1KB glyph table for the HDMI renderer.
const uint8_t* roms_get_char_rom(video_text_mode_t mode);

/**
 * Reason for starting the menu ROM. Each entry corresponds to a jump table
 * entry in the menu ROM at $FF00 (see rom/src/main.s).  Each entry is a multiple
 * of 3 bytes, matching the size of a 6502 JMP instruction.
 */
typedef enum {
    /* 0: */ MENU_ROM_BOOT_NORMAL = 0,
    /* 1: */ MENU_ROM_BOOT_ERROR  = 1,
} menu_rom_boot_reason_t;

/**
 * Boot menu.rom, restore DIP-selected 50/60 Hz CRTC defaults once init_io
 * publishes MENU_ROM_STAGE_INIT, and wait for MENU_ROM_STAGE_DONE.
 * Calls service() while polling when non-NULL; otherwise sleeps briefly between polls.
 * Returns true if both stages completed before the deadline, or false on timeout
 * without calling fatal().
 */
bool menu_rom_try_run(menu_rom_boot_reason_t reason, void (*service)(void));

/**
 * Boot menu.rom, restore DIP-selected 50/60 Hz CRTC defaults after init_io,
 * and wait for completion, aborting via fatal() if either stage times out.
 */
void menu_rom_run(menu_rom_boot_reason_t reason, void (*service)(void));
