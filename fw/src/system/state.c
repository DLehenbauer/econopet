// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "system/state.h"

system_state_t system_state = {
    .pet_keyboard_model = pet_keyboard_model_graphics,
    .pet_video_type = pet_video_type_fixed,
    .pet_video_refresh = pet_video_refresh_50hz,
    .pet_display_columns = pet_display_columns_40,
    .video_ram_mask = pet_video_ram_mask_1kb,
    .video_ram_bytes = 1024,    // 1KB
    .pet_jiffy_source = pet_jiffy_source_vert_drive,
    .video_source = video_source_firmware,
    .terminal_session = terminal_session_cli,
    .video_text_mode = video_text_mode_graphics,
    .pet_crtc_registers = CRTC_DEFAULTS_50HZ_INIT
};

void system_state_set_video_ram_mask(system_state_t* state, uint8_t video_ram_mask) {
    state->video_ram_mask = video_ram_mask;
    state->video_ram_bytes = (size_t)(video_ram_mask + 1) * 1024u;
}
