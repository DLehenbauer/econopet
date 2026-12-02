// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hardware_contract.h"

// In the 8296, the CRTC can address 8KB of video RAM from $8000-$9FFF.  This is the
// upper bound on the amount of display RAM we may need to synchronize between PET
// video, DVI output, and the terminal.
#define PET_MAX_VIDEO_RAM_BYTES 0x2000

// Number of CRTC (6545) registers synchronized from the FPGA
#define CRTC_REG_COUNT 14

// ---------------------------------------------------------------------------
// CRTC (6545) register indices
// http://archive.6502.org/datasheets/rockwell_r6545-1_crtc.pdf
// ---------------------------------------------------------------------------

#define CRTC_R0_H_TOTAL             0   // [7:0] Total displayed and non-displayed characters, minus one, per horizontal line.
#define CRTC_R1_H_DISPLAYED         1   // [7:0] Number of displayed characters per horizontal line.
#define CRTC_R2_H_SYNC_POS          2   // [7:0] Position of the HSYNC on the horizontal line.
#define CRTC_R3_SYNC_WIDTH          3   // [3:0] Width of HSYNC, [7:4] Width of VSYNC
#define CRTC_R4_V_TOTAL             4   // [6:0] Total number of character rows in a frame, minus one.
#define CRTC_R5_V_ADJUST            5   // [4:0] Number of additional scan lines to complete a frame.
#define CRTC_R6_V_DISPLAYED         6   // [6:0] Number of displayed character rows in each frame.
#define CRTC_R7_V_SYNC_POS          7   // [6:0] Character row at which VSYNC pulse occurs.
#define CRTC_R8_MODE_CONTROL        8   // [7:0] Operating mode (not implemented)
#define CRTC_R9_MAX_SCAN_LINE       9   // [4:0] Number of scan lines per character row, minus one.
#define CRTC_R10_CURSOR_START_LINE  10  // [6:0] Cursor blink mode and starting scan line (not implemented)
#define CRTC_R11_CURSOR_END_LINE    11  // [4:0] Ending scan line of cursor (not implemented)
#define CRTC_R12_START_ADDR_HI      12  // [5:0] High 6 bits of display start address.
#define CRTC_R13_START_ADDR_LO      13  // [7:0] Low 8 bits of display start address.

/** Canonical 50 Hz 12" CRTC state for 40-column upper/graphics mode (edit-4-40-n-50Hz.901498-01). */
#define CRTC_DEFAULTS_50HZ_INIT { \
    [CRTC_R0_H_TOTAL]        = 0x31, /* Horizontal total (minus one) */ \
    [CRTC_R1_H_DISPLAYED]    = 0x28, /* Displayed (40 chars) */ \
    [CRTC_R2_H_SYNC_POS]     = 0x29, /* HSYNC position */ \
    [CRTC_R3_SYNC_WIDTH]     = 0x0f, /* Sync widths */ \
    [CRTC_R4_V_TOTAL]        = 0x31, /* Vertical total (minus one, 50 Hz) */ \
    [CRTC_R5_V_ADJUST]       = 0x00, /* Vertical adjust (50 Hz) */ \
    [CRTC_R6_V_DISPLAYED]    = 0x19, /* Vertical displayed (25 rows) */ \
    [CRTC_R7_V_SYNC_POS]     = 0x25, /* VSYNC position (50 Hz) */ \
    [CRTC_R8_MODE_CONTROL]   = 0x00, /* Mode control (unused) */ \
    [CRTC_R9_MAX_SCAN_LINE]  = 0x07, /* Num scan lines per row (minus one) */ \
    [CRTC_R12_START_ADDR_HI] = 0x10, /* Display start high (ma[13]=0: no option ROM, ma[12]=1: normal video) */ \
    [CRTC_R13_START_ADDR_LO] = 0x00, /* Display start low */ \
}

typedef enum pet_keyboard_model_e {
    pet_keyboard_model_business = ECONOPET_CONFIG_KEYBOARD_BUSINESS,
    pet_keyboard_model_graphics = ECONOPET_CONFIG_KEYBOARD_GRAPHICS,
} pet_keyboard_model_t;

typedef enum pet_video_type_e {
    pet_video_type_crtc = ECONOPET_CONFIG_CRT_CRTC,   // CRTC (12"/20kHz display)
    pet_video_type_fixed = ECONOPET_CONFIG_CRT_FIXED, // non-CRTC (9"/15kHz display)
} pet_video_type_t;

typedef enum pet_video_refresh_e {
    pet_video_refresh_60hz = ECONOPET_CONFIG_HZ_60, // S3 closed (60 Hz CRTC defaults)
    pet_video_refresh_50hz = ECONOPET_CONFIG_HZ_50, // S3 open or Rev-A pull-up (50 Hz CRTC defaults)
} pet_video_refresh_t;

typedef enum pet_display_columns_e {
    pet_display_columns_40 = 40,
    pet_display_columns_80 = 80,
} pet_display_columns_t;

// FPGA video RAM address-mask encodings. ColourPET splits character and color RAM.
typedef enum pet_video_ram_mask_e {
    pet_video_ram_mask_1kb = 0,
    pet_video_ram_mask_2kb = 1,
    pet_video_ram_mask_colourpet = 2,
    pet_video_ram_mask_4kb = 3,
} pet_video_ram_mask_t;

typedef enum pet_jiffy_source_e {
    pet_jiffy_source_vert_drive = 0, // CRTC VERT DRIVE (40xx/80xx/SuperPET)
    pet_jiffy_source_video_on   = 1, // Legacy 2001/2001N VIDEO ON / SYNC
} pet_jiffy_source_t;

typedef enum video_source_e {
    video_source_pet,       // $8000 mirrored to `video_char_buffer`
    video_source_firmware,  // `video_char_buffer` mirrored to $8000
} video_source_t;

/** The user's terminal session determines both ordinary rendering and input routing. */
typedef enum {
    terminal_session_cli,
    terminal_session_remote,
} terminal_session_t;

typedef enum video_text_mode_e {
    video_text_mode_graphics, // CA2 low: uppercase/graphics charset
    video_text_mode_lower,    // CA2 high: lowercase/text charset
} video_text_mode_t;

typedef struct __attribute__((packed)) usb_keymap_entry_s {
    // First byte contains PET keyboard matrix row/col packed as nibbles
    unsigned int row: 4;        // Rows   : 0-7  (F = undefined key mapping)
    unsigned int col: 4;        // Column : 0-15 (PET uses 0-9, A-F support KeyEx extensions)

    // Second byte contains flags
    unsigned int reserved: 6;   // (Six reserved bits for future use)
    unsigned int unshift: 1;    // 0 = Normal, 1 = Implicitly remove shift
    unsigned int shift: 1;      // 0 = Normal, 1 = Implicitly add shift
} usb_keymap_entry_t;

typedef enum usb_keymap_kind_e {
    usb_keymap_kind_symbolic   = 0,
    usb_keymap_kind_positional = 1,
} usb_keymap_kind_t;

typedef struct system_state_s {
    // First indexer: pet_keyboard_model_t (0 = business, 1 = graphics)
    // Second indexer: (0 = symbolic, 1 = positional)
    // The third indexer maps USB HID codes to usb_keymap_entry_t.
    usb_keymap_entry_t usb_keymap_data[2][2][512];

    // Reflects the state of the current keyboard model (graphics or business)
    // as determined by the config DIP switch on the board.
    pet_keyboard_model_t pet_keyboard_model;

    // Reflects the PET video type (non-CRTC or CRTC) as determined by the config DIP
    // switch on the board.
    pet_video_type_t pet_video_type;

    // Reflects the default CRTC vertical refresh rate (60 Hz or 50 Hz) as
    // determined by the S3 config DIP switch on the board.
    pet_video_refresh_t pet_video_refresh;

    // Reflects the number of displayed columns (40 or 80).  This is configured by
    // the firmware and and sent to the FPGA via SPI.
    pet_display_columns_t pet_display_columns;

    // Video RAM mask (0-3).  Controls which address bits are used for video RAM:
    //  00 = 1KB at $8000 (40 column monochrome)
    //  01 = 2KB at $8000 (80 column monochrome)
    //  10 = 1KB at $8000 + 1KB at $8800 (40 column color)
    //  11 = 4KB at $8000 (80 column color)
    // This is configured by the firmware and sent to the FPGA via SPI.
    uint8_t video_ram_mask;  // pet_video_ram_mask_t encoded for the FPGA.

    // Precomputed size of video RAM in bytes. Updated whenever video_ram_mask changes.
    size_t video_ram_bytes;

    // Selects whether the FPGA drives JIFFY (PIA1 CB1 / VIA PB5) from CRTC VERT DRIVE
    // or the legacy 2001/2001N VIDEO ON / SYNC vertical display-active envelope.
    pet_jiffy_source_t pet_jiffy_source;

    // I/O routing configuration
    video_source_t video_source;        // Where HDMI gets its video data
    terminal_session_t terminal_session;

    // Video character buffer (shared between PET, DVI output, and terminal)
    uint8_t video_char_buffer[PET_MAX_VIDEO_RAM_BYTES];

    // Character-ROM charset selected by PET VIA CA2/A10.
    video_text_mode_t video_text_mode;

    // True when the FPGA has halted the CPU on a breakpoint (STP opcode)
    bool bp_halted;

    // CRTC (6545) registers read from the FPGA, controlling video timing
    uint8_t pet_crtc_registers[CRTC_REG_COUNT];
} system_state_t;

extern system_state_t system_state;

// Setter to keep derived fields in sync.
void system_state_set_video_ram_mask(system_state_t* state, uint8_t video_ram_mask);
