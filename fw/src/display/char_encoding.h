// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <assert.h>
#include <stdint.h>

/**
 * @file char_encoding.h
 * @brief Character encoding conversion tables for PET video display.
 *
 * This module provides the canonical tables for converting between:
 * - ASCII characters and PET Video ROM (VROM) offsets
 * - PET VROM offsets (per 4KB character ROM quadrant) and VT102 terminal strings
 *
 * These tables are used by:
 * - window.c: For rendering ASCII text to the character buffer
 * - menu_ui.c and diag.c: For shared display glyphs
 * - display.c: For terminal output to VT102 compatible terminals
 */

/** Number of 1KB quadrants in the 4KB character ROM and glyphs per quadrant. */
#define VROM_QUADRANT_COUNT 4u
#define VROM_GLYPH_COUNT 128u

/** PET VROM reverse-video bit and shared screen glyphs. */
#define VROM_REVERSE_MASK 0x80u
#define VROM_SPACE 0x20u
#define VROM_REVERSE_SPACE (VROM_SPACE | VROM_REVERSE_MASK)
#define VROM_HLINE 0x40u
#define VROM_VLINE 0x5du
#define VROM_CORNER_TOP_LEFT 0x70u
#define VROM_CORNER_TOP_RIGHT 0x6eu
#define VROM_CORNER_BOTTOM_LEFT 0x6du
#define VROM_CORNER_BOTTOM_RIGHT 0x7du
#define VROM_EDGE_LEFT 0x61u
#define VROM_PROGRESS_FILLED 0x62u
#define VROM_PROGRESS_EMPTY 0x68u
#define VROM_UNDERLINE 0x63u
#define VROM_SHADE 0x66u
#define VROM_CAP_TOP 0x71u
#define VROM_TEE_DOWN 0x72u
#define VROM_LINE_RIGHT 0x74u
#define VROM_EDGE_RIGHT 0x76u

/**
 * Maps ASCII characters (0x00-0x7F) to PET Video ROM offsets.
 * Used for lower-case character set (POKE 59468,14).
 *
 * Index: ASCII character code (0-127)
 * Value: Corresponding PET VROM offset
 */
extern const uint8_t ascii_to_vrom_map[128];

/**
 * Maps 4KB character ROM quadrant (0-3) and PET Video ROM offset (0x00-0x7F)
 * to VT102 terminal strings. Used for rendering PET characters on a VT102
 * compatible terminal.
 *
 * First index: Character ROM quadrant (0-3), matching {crtc_chr_option, text_mode}:
 *   0 = PET uppercase / graphics
 *   1 = PET lowercase / business
 *   2 = SuperPET ASCII
 *   3 = SuperPET APL
 * Second index: PET VROM offset (0-127)
 * Value: Pointer to null-terminated string (may contain escape sequences)
 *
 * Note: Graphics and math glyphs use VT102 DEC Special Graphics mode:
 *   \e(0 enters DEC Special Graphics mode
 *   \e(B returns to US-ASCII mode
 */
extern const char* const vrom_to_term_map[VROM_QUADRANT_COUNT][VROM_GLYPH_COUNT];

/**
 * Convert an ASCII character to a PET VROM offset.
 *
 * @param ascii ASCII character code (0-127)
 * @return PET VROM offset, or 0 for out-of-range input
 */
static inline uint8_t ascii_to_vrom(uint8_t ascii) {
    return (ascii < 128) ? ascii_to_vrom_map[ascii] : 0;
}

/**
 * Convert a character ROM quadrant and PET VROM offset to a VT102 terminal string.
 *
 * @param quadrant Character ROM quadrant (0-3)
 * @param vrom PET VROM offset (0-127, high bit ignored)
 * @return Pointer to terminal string representation
 */
static inline const char* vrom_to_term(unsigned int quadrant, uint8_t vrom) {
    assert(quadrant < VROM_QUADRANT_COUNT);
    return vrom_to_term_map[quadrant & (VROM_QUADRANT_COUNT - 1u)][vrom & (uint8_t)~VROM_REVERSE_MASK];
}
