// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "menu_session_test.h"

#include <signal.h>

#include "breakpoint.h"
#include "cpu.h"
#include "diag/diag.h"
#include "diag/log/log.h"
#include "diag/target.h"
#include "display/display.h"
#include "driver.h"
#include "diskimage_test.h"
#include "ieee/ieee_drive.h"
#include "input/input.h"
#include "input/input_controls.h"
#include "input/input_routing.h"
#include "input/pet_keyboard.h"
#include "menu/menu.h"
#include "menu/menu_config.h"
#include "menu/menu_ui.h"
#include "mock.h"
#include "roms/roms.h"
#include "sd/sd.h"
#include "system/state.h"
#include "system/system.h"
#include "tape.h"
#include "usb/keymap.h"
#include "usb/keyscan.h"

extern void __real_display_task(void);
extern void __real_menu_enter(void);
static bool tape_change_expected;
static unsigned tape_init_count, tape_deinit_count, reset_count;

static void setup(void) {
    log_init();
    test_clear_files();
}

static void teardown(void) {
    test_clear_files();
}

/** Accept only the explicitly selected configuration's disabled-tape setup. */
void tape_init(const tape_config_t* config) {
    ck_assert(tape_change_expected);
    ck_assert_ptr_null(config);
    ++tape_init_count;
}

/** Record authorized destructive teardown, rejecting any Back/reset teardown. */
void tape_deinit(void) {
    ck_assert(tape_change_expected);
    ++tape_deinit_count;
}

/** Count actual reset assertions without replacing the production reset lifecycle. */
static void observe_reset(cpu_state_t state) {
    if (state & CPU_RESET) {
        ++reset_count;
    }
}

static unsigned exit_step;
static unsigned release_guard_services;
static unsigned exit_requests;
static menu_exit_t desired_exit;
static unsigned boot_rom_completions;

/** Request root Back/reset, or open Change Config and activate the selected entry. */
static tui_action_t request_exit(void) {
    ++exit_requests;
    if (!pet_keyboard_ready()) {
        ++release_guard_services;
        return tui_action_none;
    }
    if (desired_exit == MENU_EXIT_RESUME) {
        return tui_action_back;
    }
    if (desired_exit == MENU_EXIT_LOAD_CONFIG && exit_step++ < 2) {
        return tui_action_down;
    }
    return tui_action_activate;
}

/** Initialize a nondefault guest, including output latches hidden behind direction selection. */
static void prepare_guest(void) {
    mock_reset();
    mock_ram[TARGET_DIAG_PET_LINE_LENGTH] = system_state.pet_display_columns;
    ieee_drive_init();
    system_reset_guest();
    mock_clock_set(0);
    set_cpu(CPU_HALT);
    pet_io_write(0xe811, 0x38);
    pet_io_write(0xe810, 0xaf);
    pet_io_write(0xe813, 0x30);
    pet_io_write(0xe812, 0xff);
    pet_io_write(0xe811, 0x3c);
    pet_io_write(0xe810, 0x39);
    pet_io_write(0xe813, 0x34);
    pet_io_write(0xe812, 0xa5);
    pet_io_write(0xe84c, 0xcc);
}

/** Complete each diagnostic-ROM phase and publish the charset handoff. */
static void complete_boot_rom(void) {
    ++boot_rom_completions;
    spi_write_at(MENU_ROM_COMPLETION_ADDRESS, MENU_ROM_COMPLETION_VALUE);
    input_routing_request((input_system_request_t){
        .source = INPUT_SOURCE_BUTTON,
        .action = input_system_request_reset,
    });
}

/** Select the first prepared configuration after the boot menu has rendered. */
static tui_action_t select_boot_configuration(void) {
    return pet_keyboard_ready() ? tui_action_activate : tui_action_none;
}

/** One-time startup discovers the physical model and restores the embedded USB keymap. */
START_TEST(test_menu_init_discovers_model_and_embedded_keymap) {
    prepare_guest();
    mock_set_pet_model(pet_keyboard_model_business, pet_video_type_crtc);
    memset(system_state.usb_keymap_data, 0, sizeof(system_state.usb_keymap_data));
    menu_init();

    ck_assert_int_eq(system_state.pet_keyboard_model, pet_keyboard_model_business);
    ck_assert_int_eq(system_state.pet_video_type, pet_video_type_crtc);
    ck_assert_uint_eq(system_state.usb_keymap_data[0][0][0x2a].row, 7);
    ck_assert_uint_eq(system_state.usb_keymap_data[0][0][0x2a].col, 4);
}
END_TEST

/** Boot owner bypasses diagnostics only for a resolved default configuration. */
START_TEST(test_boot_owner_prepares_rom_only_without_default) {
    prepare_guest();
    tape_change_expected = true;
    test_register_file("/config.yaml", _i == 0
        ? "format-version: 1\ndefault: selected\nconfigs:\n"
          "  - id: selected\n    name: Selected\n    setup:\n"
          "      - action: set\n        columns: 40\n        cpu: 6502\n"
        : "format-version: 1\nconfigs:\n"
          "  - id: selected\n    name: Selected\n    setup:\n"
          "      - action: set\n        columns: 40\n        cpu: 6502\n");
    boot_rom_completions = 0;
    mock_cpu_set_run_callback(complete_boot_rom);
    mock_input_set_reader(select_boot_configuration);
    mock_clock_restore();

    menu_boot();

    mock_input_set_reader(NULL);
    mock_cpu_set_run_callback(NULL);
    tape_change_expected = false;
    if (_i == 0) {
        ck_assert_uint_eq(boot_rom_completions, 0);
    } else {
        ck_assert_uint_gt(boot_rom_completions, 0);
    }
    ck_assert_uint_eq(mock_display_task_count(), _i == 0 ? 0 : 1);
    ck_assert_int_eq(system_state.video_source, video_source_pet);
    ck_assert_int_eq(get_cpu(), CPU_READY);
}
END_TEST

START_TEST(test_runtime_owner_distinguishes_back_reset_and_same_configuration_activation) {
    prepare_guest();
    test_unregister_file("/config.yaml");
    test_register_file("/config.yaml", "format-version: 1\nconfigs:\n"
                                       "  - name: Guest\n"
                                       "    setup:\n"
                                       "      - action: set\n"
                                       "        columns: 40\n"
                                       "        cpu: 6502\n");
    const menu_exit_t exits[] = {MENU_EXIT_RESUME, MENU_EXIT_RESET, MENU_EXIT_LOAD_CONFIG};
    desired_exit = exits[_i];
    exit_step = release_guard_services = reset_count = tape_init_count = tape_deinit_count = 0;
    exit_requests = 0;
    tape_change_expected = desired_exit == MENU_EXIT_LOAD_CONFIG;
    system_state.video_source = video_source_pet;
    system_state.pet_display_columns = pet_display_columns_80;
    const uint8_t guest_crtc[CRTC_REG_COUNT] = {
        [CRTC_R0_H_TOTAL] = 0x31u,
        [CRTC_R1_H_DISPLAYED] = 0x28u,
        [CRTC_R2_H_SYNC_POS] = 0x29u,
        [CRTC_R3_SYNC_WIDTH] = 0x0fu,
        [CRTC_R4_V_TOTAL] = 0x20u,
        [CRTC_R5_V_ADJUST] = 0x03u,
        [CRTC_R6_V_DISPLAYED] = 0x19u,
        [CRTC_R7_V_SYNC_POS] = 0x1du,
        [CRTC_R9_MAX_SCAN_LINE] = 0x09u,
        [CRTC_R12_START_ADDR_HI] = 0x30u,
        [CRTC_R13_START_ADDR_LO] = 0x55u,
    };
    mock_input_crtc_snapshot(guest_crtc);
    set_cpu(CPU_READY);
    spi_write_at(ECONOPET_WB_AUDIO_ADDR, 0);
    mock_cpu_set_state_observer(observe_reset);
    mock_input_set_reader(request_exit);
    uint8_t* const image = diskimage_test_make_d64();
    test_register_binary_file("/disk/live.d64", image, DISKIMAGE_D64_SIZE, false);
    free(image);
    ck_assert_int_eq(ieee_drive_try_mount(0, "live.d64", NULL), DOS_MEDIA_OK);
    __real_menu_enter();
    mock_input_set_reader(NULL);
    mock_cpu_set_state_observer(NULL);
    ck_assert(!pet_keyboard_active());
    ck_assert_uint_gt(exit_requests, 0);
    ck_assert_uint_gt(release_guard_services, 0);
    mock_clock_advance(INPUT_LONG_PRESS_US + 1);
    input_task();
    ck_assert_int_eq(input_routing_pending_request().action, input_system_none);
    ck_assert_uint_eq(get_cpu(), CPU_READY);
    ck_assert_int_eq(system_state.video_source, video_source_pet);
    if (desired_exit == MENU_EXIT_RESUME) {
        ck_assert_uint_eq(reset_count, 0);
        ck_assert_uint_eq(system_state.pet_display_columns, pet_display_columns_80);
        ck_assert_str_eq(ieee_drive_filename(0), "live.d64");
        ck_assert_mem_eq(system_state.pet_crtc_registers, guest_crtc, sizeof(guest_crtc));
        ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + CRTC_R9_MAX_SCAN_LINE), 0x09u);
        ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + CRTC_R12_START_ADDR_HI), 0x30u);
        ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + CRTC_R13_START_ADDR_LO), 0x55u);
    } else {
        ck_assert_uint_gt(reset_count, 0);
        ck_assert_str_eq(ieee_drive_filename(0), "live.d64");
        static const uint8_t expected_crtc[][2] = {
            {CRTC_R4_V_TOTAL, 0x28u},
            {CRTC_R5_V_ADJUST, 0x05u},
            {CRTC_R7_V_SYNC_POS, 0x21u},
            {CRTC_R9_MAX_SCAN_LINE, 0x07u},
            {CRTC_R12_START_ADDR_HI, 0x10u},
            {CRTC_R13_START_ADDR_LO, 0x00u},
        };
        for (size_t i = 0; i < count_of(expected_crtc); ++i) {
            const uint8_t reg = expected_crtc[i][0];
            const uint8_t val = expected_crtc[i][1];
            ck_assert_uint_eq(system_state.pet_crtc_registers[reg], val);
            ck_assert_uint_eq(spi_read_at(ECONOPET_WB_CRTC_BASE_ADDR + reg), val);
        }
    }
    ck_assert_uint_eq(tape_init_count, tape_change_expected ? 1 : 0);
    ck_assert_uint_eq(tape_deinit_count, tape_change_expected ? 1 : 0);
    ck_assert_uint_eq(spi_read_at(ECONOPET_WB_AUDIO_ADDR), tape_change_expected ? ECONOPET_REG_AUDIO_ENABLE_MASK : 0);

    // A genuinely new physical chord must still request the menu after handoff.
    uint8_t matrix[ECONOPET_KBD_COL_COUNT];
    memset(matrix, UINT8_MAX, sizeof(matrix));
    mock_input_pet_snapshot(matrix);
    input_task();
    const bool business = system_state.pet_keyboard_model == pet_keyboard_model_business;
    const key_event_t left = business ? PET_KEY_LSHIFT_B : PET_KEY_LSHIFT_N;
    const key_event_t right = business ? PET_KEY_RSHIFT_B : PET_KEY_RSHIFT_N;
    matrix[PET_KEY_COL(left)] &= (uint8_t)~(1u << PET_KEY_ROW(left));
    matrix[PET_KEY_COL(right)] &= (uint8_t)~(1u << PET_KEY_ROW(right));
    mock_input_pet_snapshot(matrix);
    input_task();
    mock_clock_advance(INPUT_LONG_PRESS_US + 1);
    input_task();
    ck_assert_int_eq(input_routing_take_request().action, input_system_request_menu);
    memset(matrix, UINT8_MAX, sizeof(matrix));
    mock_input_pet_snapshot(matrix);
    input_task();
    test_unregister_file("/config.yaml");
    ck_assert(ieee_drive_unmount_all());
    tape_change_expected = false;
}
END_TEST

/** Configuration activation restores the embedded keymap, while Resume and Reset preserve it. */
START_TEST(test_configuration_restores_embedded_keymap_between_sessions) {
    prepare_guest();
    system_state_t expected = {0};
    usb_keymap_reset(&expected);
    test_register_file("/config.yaml",
        "format-version: 1\ndefault: custom\nconfigs:\n"
        "  - id: custom\n    name: Custom\n    setup:\n"
        "      - action: set\n        cpu: 6502\n"
        "      - action: set\n        cpu: 6502\n        columns: 40\n");
    tape_change_expected = true;
    menu_init();
    menu_boot();
    ck_assert_mem_eq(system_state.usb_keymap_data, expected.usb_keymap_data,
                     sizeof(expected.usb_keymap_data));

    tape_change_expected = false;
    const menu_exit_t nondestructive_exits[] = {MENU_EXIT_RESUME, MENU_EXIT_RESET};
    mock_input_set_reader(request_exit);
    for (size_t i = 0; i < count_of(nondestructive_exits); ++i) {
        desired_exit = nondestructive_exits[i];
        __real_menu_enter();
        ck_assert_mem_eq(system_state.usb_keymap_data, expected.usb_keymap_data,
                         sizeof(expected.usb_keymap_data));
    }

    test_unregister_file("/config.yaml");
    test_register_file("/config.yaml", _i == 0
        ? "format-version: 1\nconfigs:\n  - name: Default\n    setup:\n"
          "      - action: set\n        cpu: 6502\n        columns: 40\n"
        : "format-version: 1\nconfigs:\n  - name: Default\n    setup: []\n");
    tape_change_expected = true;
    desired_exit = MENU_EXIT_LOAD_CONFIG;
    exit_step = 0;
    __real_menu_enter();
    mock_input_set_reader(NULL);
    tape_change_expected = false;
    ck_assert_mem_eq(system_state.usb_keymap_data, expected.usb_keymap_data,
                     sizeof(expected.usb_keymap_data));
}
END_TEST

/** Loading a 2 KiB character ROM mirrors across 4 KiB VROM BRAM without affecting 4 KiB VROMs or SRAM loads. */
START_TEST(test_config_load_mirrors_2k_char_rom_across_vrom_bram) {
    prepare_guest();
    const size_t half_bram = 1u << (ECONOPET_BRAM_ADDR_WIDTH - 1u);
    const size_t full_bram = 1u << ECONOPET_BRAM_ADDR_WIDTH;
    uint8_t char4k[1u << ECONOPET_BRAM_ADDR_WIDTH];
    uint8_t char2k[1u << (ECONOPET_BRAM_ADDR_WIDTH - 1u)];
    for (size_t i = 0; i < full_bram; ++i) {
        char4k[i] = (uint8_t)((i < half_bram ? 0x10u : 0x90u) ^ (i & 0x7fu));
    }
    for (size_t i = 0; i < half_bram; ++i) {
        char2k[i] = (uint8_t)(0x40u + (i & 0x3fu));
    }
    test_register_binary_file("/rom/char4k.bin", char4k, sizeof(char4k), false);
    test_register_binary_file("/rom/char2k.bin", char2k, sizeof(char2k), false);

    // Boot a 4 KiB SuperPET/Waterloo-style character ROM and confirm both 2 KiB halves stay distinct.
    test_register_file("/config.yaml",
        "format-version: 1\ndefault: waterloo\nconfigs:\n"
        "  - id: waterloo\n    name: Waterloo\n    setup:\n"
        "      - action: load\n        files:\n"
        "          - address: 0x68000\n            file: /rom/char4k.bin\n"
        "      - action: set\n        columns: 80\n        cpu: 6502\n");
    tape_change_expected = true;
    menu_init();
    menu_boot();
    uint8_t actual_bram[1u << ECONOPET_BRAM_ADDR_WIDTH];
    spi_read(ECONOPET_WB_BRAM_BASE_ADDR, sizeof(actual_bram), actual_bram);
    ck_assert_mem_eq(actual_bram, char4k, sizeof(char4k));

    // Switch to a 2 KiB PET 2001 character ROM plus a 2 KiB ROM in SRAM.
    test_unregister_file("/config.yaml");
    test_register_file("/config.yaml",
        "format-version: 1\nconfigs:\n"
        "  - id: pet2001\n    name: PET 2001\n    setup:\n"
        "      - action: load\n        files:\n"
        "          - address: 0xd000\n            file: /rom/char2k.bin\n"
        "          - address: 0x68000\n            file: /rom/char2k.bin\n"
        "      - action: set\n        columns: 40\n        cpu: 6502\n");
    desired_exit = MENU_EXIT_LOAD_CONFIG;
    exit_step = 0;
    mock_input_set_reader(request_exit);
    __real_menu_enter();
    mock_input_set_reader(NULL);
    tape_change_expected = false;

    // Both 2 KiB halves of VROM BRAM match char2k, while 2 KiB ROM at $D000 leaves open-bus $D8..$DF at $D800.
    spi_read(ECONOPET_WB_BRAM_BASE_ADDR, sizeof(actual_bram), actual_bram);
    ck_assert_mem_eq(actual_bram, char2k, half_bram);
    ck_assert_mem_eq(actual_bram + half_bram, char2k, half_bram);
    ck_assert_mem_eq(mock_ram + 0xd000u, char2k, half_bram);
    for (size_t i = 0; i < half_bram; ++i) {
        ck_assert_uint_eq(mock_ram[0xd800u + i], (0xd800u + i) >> 8);
    }
}
END_TEST

/** Advance simulated time during cpu_init() so the absent-physical-CPU probe times out cleanly. */
static void advance_cpu_init_timeout(void) {
    mock_clock_advance(1000u);
}

/** Initialize the one-time CPU probe with no physical 6502 in an isolated test process. */
static void prepare_diag_cpu(void) {
    prepare_guest();
    bp_init();
    set_cpu(CPU_RESET);
    mock_cpu_set_run_callback(advance_cpu_init_timeout);
    cpu_init();
    mock_cpu_set_run_callback(NULL);
}

/** menu_apply_diag_config skips mount: actions, forces stock 6502 + tape off, and keeps diagnostic mode. */
START_TEST(test_diag_config_preserves_mode_and_ignores_mounts) {
    // Initialize breakpoint and CPU probing with no physical 6502 present.
    prepare_diag_cpu();

    // Pre-mount a diagnostic scratch disk and select a conflicting 6809 SuperPET state.
    uint8_t* const scratch = diskimage_test_make_d64();
    test_register_binary_file("/tmp/u8d0.d64", scratch, DISKIMAGE_D64_SIZE, true);
    free(scratch);
    ck_assert_int_eq(ieee_drive_mount_scratch(0, "/tmp/u8d0.d64"), DOS_MEDIA_OK);

    set_cpu_type_machine(CPU_SOFT_6809, true);
    reset_count = tape_init_count = tape_deinit_count = 0;
    tape_change_expected = true;
    mock_cpu_set_state_observer(observe_reset);

    // Apply a YAML configuration containing virtual tape, 6809 SuperPET options, and a user disk mount.
    test_register_file("/config.yaml",
        "format-version: 1\n"
        "configs:\n"
        "  - id: 8032\n"
        "    name: Custom 8032\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 80\n"
        "        tape: \"2ef415f4c9cad1d4da\"\n"
        "        cpu: 6809\n"
        "        machine: superpet\n"
        "      - action: mount\n"
        "        device: 8\n"
        "        drive: 0\n"
        "        file: missing-user-disk.d64\n");
    system_takeover();
    ck_assert(menu_apply_diag_config("8032"));
    mock_cpu_set_state_observer(NULL);
    tape_change_expected = false;

    // Confirm diagnostic mode, halted soft 6502, disabled tape, and preserved scratch mount.
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert_uint_eq(reset_count, 0);
    ck_assert_uint_eq(tape_deinit_count, 1);
    ck_assert_uint_eq(tape_init_count, 1);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_int_eq(spi_read_at(ECONOPET_WB_CPU_SEL_ADDR), CPU_SOFT_6502);
    ck_assert_str_eq(ieee_drive_filename(0), "/tmp/u8d0.d64");
}
END_TEST

/** A required-ROM fatal leaves the CPU halted without resetting or allocating media. */
static void check_missing_rom_fatal(void) {
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_uint_eq(reset_count, 0);
    ck_assert_uint_eq(tape_init_count, 0);
    ck_assert_str_eq(ieee_drive_filename(0), "");
}

/** Preserve required-ROM fatal behavior through the real configuration load path. */
START_TEST(test_diag_config_missing_rom_is_fatal) {
    prepare_diag_cpu();

    test_register_file("/rom/missing.bin", "placeholder");
    test_fail_file_opens("/rom/missing.bin", true);
    test_register_file("/config.yaml",
        "format-version: 1\n"
        "configs:\n"
        "  - id: custom\n"
        "    name: Custom\n"
        "    setup:\n"
        "      - action: load\n"
        "        files:\n"
        "          - file: /rom/missing.bin\n"
        "            address: 0xb000\n"
        "      - action: set\n"
        "        columns: 40\n");

    tape_change_expected = true;
    system_takeover();
    reset_count = tape_init_count = 0;
    mock_cpu_set_state_observer(observe_reset);
    test_expect_fatal_message("file not found '/rom/missing.bin'");
    test_expect_fatal_callback(check_missing_rom_fatal);
    menu_apply_diag_config("custom");
    ck_abort_msg("missing required ROM did not halt");
}
END_TEST

/** A valid PRG decodes its address little-endian and publishes the exclusive BASIC end. */
START_TEST(test_load_prg_valid_and_ram_boundary) {
    prepare_guest();
    const uint16_t start = _i == 0 ? 0x1234u : VIDEO_RAM_ADDRESS - 3u;
    const uint8_t prg[] = {(uint8_t)start, (uint8_t)(start >> 8), 0x55u, 0xaau, 0x42u};
    const uint16_t end = start + sizeof(prg) - 2u;
    test_register_binary_file("/prg/valid.prg", prg, sizeof(prg), false);
    for (unsigned via_buffer = 0u; via_buffer < 2u; ++via_buffer) {
        memset(mock_ram + start, 0u, sizeof(prg) - 2u);
        memset(mock_ram + 0x2au, 0u, 6u);
        memset(mock_ram + 0xc9u, 0u, 2u);
        ck_assert(via_buffer != 0u
                      ? load_prg_bytes_bounded(prg, sizeof(prg), VIDEO_RAM_ADDRESS)
                      : load_prg("/prg/valid.prg"));
        ck_assert_mem_eq(mock_ram + start, prg + 2, sizeof(prg) - 2u);
        for (uint16_t addr = 0x2au; addr <= 0x2fu; addr += 2u) {
            ck_assert_uint_eq(mock_ram[addr], (uint8_t)end);
            ck_assert_uint_eq(mock_ram[addr + 1u], end >> 8);
        }
        ck_assert_uint_eq(mock_ram[0xc9u], (uint8_t)end);
        ck_assert_uint_eq(mock_ram[0xcau], end >> 8);
    }
    ck_assert_uint_eq(test_open_file_count(), 0u);
}
END_TEST

/** Rejected PRGs do not publish BASIC end pointers or overwrite video RAM. */
START_TEST(test_load_prg_rejects_invalid_files) {
    prepare_guest();
    const uint8_t prg[] = {0xffu, 0x7fu, 0x55u, 0xaau};
    uint8_t invalid[sizeof(prg)];
    memcpy(invalid, prg, sizeof(prg));
    const size_t sizes[] = {0u, 1u, 2u, sizeof(prg), sizeof(prg)};
    if (_i == 4) {
        invalid[0] = 0u;
        invalid[1] = 0x80u;
    }
    memset(mock_ram + 0x2au, 0x5au, 6u);
    memset(mock_ram + 0xc9u, 0x5au, 2u);
    mock_ram[VIDEO_RAM_ADDRESS] = 0x5au;
    test_register_binary_file("/prg/invalid.prg", invalid, sizes[_i], false);
    ck_assert(!load_prg("/prg/invalid.prg"));
    ck_assert(!load_prg_bytes_bounded(invalid, sizes[_i], VIDEO_RAM_ADDRESS));
    for (uint16_t addr = 0x2au; addr <= 0x2fu; ++addr) {
        ck_assert_uint_eq(mock_ram[addr], 0x5au);
    }
    ck_assert_uint_eq(mock_ram[0xc9u], 0x5au);
    ck_assert_uint_eq(mock_ram[0xcau], 0x5au);
    ck_assert_uint_eq(mock_ram[VIDEO_RAM_ADDRESS], 0x5au);
    ck_assert_uint_eq(test_open_file_count(), 0u);
}
END_TEST

/** The exclusive base-RAM ceiling accepts its last byte and never loads into screen RAM. */
START_TEST(test_load_prg_reserved_ceiling) {
    prepare_guest();
    const uint16_t start = TARGET_DIAG_RAM_END - 1u;
    const uint8_t prg[] = {(uint8_t)start, (uint8_t)(start >> 8), 0x55u, 0xaau};
    const size_t size = _i == 0 ? 3u : 4u;
    memset(mock_ram + TARGET_DIAG_RAM_END, 0x5au, TARGET_DIAG_MAILBOX_SIZE);
    memset(mock_ram + 0x2au, 0x5au, 6u);
    test_register_binary_file("/prg/bounded.prg", prg, size, false);
    ck_assert_int_eq(load_prg_bounded("/prg/bounded.prg", TARGET_DIAG_RAM_END), _i == 0);
    memset(mock_ram + 0x2au, 0x5au, 6u);
    ck_assert_int_eq(load_prg_bytes_bounded(prg, size, TARGET_DIAG_RAM_END), _i == 0);
    for (uint16_t addr = TARGET_DIAG_RAM_END;
         addr < TARGET_DIAG_RAM_END + TARGET_DIAG_MAILBOX_SIZE; ++addr) {
        ck_assert_uint_eq(mock_ram[addr], 0x5au);
    }
    if (_i != 0) {
        for (uint16_t addr = 0x2au; addr <= 0x2fu; ++addr) {
            ck_assert_uint_eq(mock_ram[addr], 0x5au);
        }
    }
    ck_assert_uint_eq(test_open_file_count(), 0u);
}
END_TEST

static uint16_t target_ready_address;
static bool target_boot_timeout;
static bool target_small_ram;
static bool target_geometry_mismatch;
static unsigned target_ready_releases;

/** Resolve mailbox fields after the diagnostic profile has selected its screen geometry. */
static uint16_t address(const uint8_t offset) {
    return diag_target_mailbox_address() + offset;
}

/** Model ROM startup reaching the expected READY entry, or taking longer than its budget. */
static void reach_target_ready(void) {
    if (bp_count() == 0) return;
    ck_assert_uint_eq(bp_get(0)->addr, target_ready_address);
    if (target_boot_timeout) {
        mock_clock_advance(2000000u);
        return;
    }
    mock_ram[0x34u] = 0u;
    mock_ram[TARGET_DIAG_PET_LINE_LENGTH] =
        target_geometry_mismatch ? TARGET_DIAG_COLUMNS_80 : system_state.pet_display_columns;
    mock_ram[0x35u] = target_small_ram ? 0x40u : 0x80u;
    mock_ram[0x30u] = 0u;
    mock_ram[0x31u] = 0x80u;
    mock_ram[0x32u] = 0x55u;
    mock_ram[0x33u] = 0xaau;
    mock_breakpoint_set_hit_addr(target_ready_address);
    system_state.bp_halted = true;
}

/** Count CPU releases after staging, requiring the request and patched flag before startup. */
static void observe_target_release(cpu_state_t state) {
    if (state != CPU_READY) return;
    ++target_ready_releases;
    ck_assert_uint_eq(mock_ram[address(TARGET_DIAG_OFF_REQUEST)], 1u);
    ck_assert_uint_eq(mock_ram[TARGET_DIAG_HOST_FLAGS_ADDR], TARGET_DIAG_HOST_ATTACHED);
}

/** Staging selects the loaded ROM, reserves its mailbox, queues RUN, and distinguishes cycle retriggers. */
START_TEST(test_target_prepare_and_cycles) {
    prepare_diag_cpu();
    tape_change_expected = true;
    target_ready_address = _i == 1 ? 0xc389u : 0xb3ffu;
    target_boot_timeout = _i == 3;
    target_small_ram = _i == 5;
    target_geometry_mismatch = _i == 9;
    const unsigned columns = _i == 10 ? TARGET_DIAG_COLUMNS_80 : TARGET_DIAG_COLUMNS_40;
    // These entry bytes come from media ROMs 901465-01 and 901465-23 (also 901465-19).
    const char* const signature = _i == 1 ? "460da997a0c2201c" : "a912a0b3201dbb20";
    char config[512];
    snprintf(config, sizeof(config),
        "format-version: 1\nconfigs:\n  - id: custom\n    name: Custom\n    setup:\n"
        "      - action: set\n        columns: %u\n        cpu: 6502\n"
        "      - action: patch\n        address: %u\n        hex: \"%s\"\n",
        columns, target_ready_address, _i == 2 ? "0000000000000000" : signature);
    test_register_file("/config.yaml", config);
    const uint16_t load_address = _i == 6 ? TARGET_DIAG_RAM_END : (_i == 11 ? 0x0402u : 0x0401u);
    // Match the real BASIC SYS1038 launcher, initialized host flag, and first executable byte.
    uint8_t prg[] = {
        (uint8_t)load_address, (uint8_t)(load_address >> 8),
        0x0bu, 0x04u, 0x0au, 0x00u, 0x9eu, '1', '0', '3', '8', 0x00u, 0x00u, 0x00u,
        TARGET_DIAG_HOST_STANDALONE, 0x60u,
    };
    if (_i == 8) prg[2u + TARGET_DIAG_HOST_FLAGS_ADDR - 0x0401u] = TARGET_DIAG_HOST_ATTACHED;
    if (_i == 11) {
        prg[2u + TARGET_DIAG_HOST_FLAGS_ADDR - 0x0402u] = TARGET_DIAG_HOST_STANDALONE;
        mock_ram[0x0402u] = 0xa5u;
        mock_ram[TARGET_DIAG_HOST_FLAGS_ADDR] = 0x5au;
    }
    const uint8_t* const prg_arg = _i == 4 ? NULL : prg;
    const size_t prg_size = _i == 4 ? 0u : (_i == 7 ? 2u + TARGET_DIAG_HOST_FLAGS_ADDR - 0x0401u : count_of(prg));
    mock_cpu_set_run_callback(reach_target_ready);
    system_takeover();
    reset_count = 0;
    mock_cpu_set_state_observer(observe_reset);
    ck_assert(menu_apply_diag_config("custom"));
    ck_assert_uint_eq(reset_count, 0);

    // Mount only after profile loading, then exercise target reset with live scratch media.
    uint8_t* const scratch = diskimage_test_make_d64();
    test_register_binary_file("/tmp/u8d0.d64", scratch, DISKIMAGE_D64_SIZE, true);
    free(scratch);
    ck_assert_int_eq(ieee_drive_mount_scratch(0, "/tmp/u8d0.d64"), DOS_MEDIA_OK);
    char error[DIAG_MESSAGE_MAX] = {0};
    const bool prepared = diag_target_prepare_pet_prg(prg_arg, prg_size, error, sizeof(error));
    mock_cpu_set_state_observer(NULL);
    mock_cpu_set_run_callback(NULL);
    tape_change_expected = false;
    ck_assert_uint_gt(reset_count, 0);
    ck_assert_str_eq(ieee_drive_filename(0), "/tmp/u8d0.d64");
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_uint_eq(bp_count(), 0u);
    ck_assert(!system_state.bp_halted);
    ck_assert_int_eq(system_mode(), system_operation_diagnostic);
    if (_i >= 2 && _i != 10) {
        ck_assert(!prepared);
        ck_assert_ptr_nonnull(strstr(error, _i == 2 ? "unsupported" : _i == 3 ? "READY" :
                                           _i == 5 ? "requires 32 KiB" : _i == 9 ? "geometry" : "failed to load"));
        if (_i == 11) {
            ck_assert_uint_eq(mock_ram[0x0402u], 0xa5u);
            ck_assert_uint_eq(mock_ram[TARGET_DIAG_HOST_FLAGS_ADDR], 0x5au);
        }
        return;
    }
    ck_assert(prepared);
    ck_assert_uint_eq(diag_target_mailbox_address(), columns == TARGET_DIAG_COLUMNS_40 ?
                      TARGET_DIAG_MAILBOX_40_ADDR : TARGET_DIAG_MAILBOX_80_ADDR);
    ck_assert_mem_eq(mock_ram + 0x0401u, prg + 2, TARGET_DIAG_HOST_FLAGS_ADDR - 0x0401u);
    ck_assert_uint_eq(mock_ram[TARGET_DIAG_STARTUP_ADDR], prg[count_of(prg) - 1u]);
    ck_assert_uint_eq(mock_ram[0x009eu], 4u);
    ck_assert_mem_eq(mock_ram + 0x026fu, "RUN\r", 4u);
    ck_assert_uint_eq(mock_ram[0x34u] | ((uint16_t)mock_ram[0x35u] << 8), TARGET_DIAG_RAM_END);
    ck_assert_uint_eq(mock_ram[0x30u] | ((uint16_t)mock_ram[0x31u] << 8), TARGET_DIAG_RAM_END);
    ck_assert_uint_eq(mock_ram[0x32u], 0x55u);
    ck_assert_uint_eq(mock_ram[0x33u], 0xaau);
    ck_assert_uint_eq(mock_ram[TARGET_DIAG_HOST_FLAGS_ADDR], TARGET_DIAG_HOST_ATTACHED);

    // Replay SENDP's TBUFF,X stores for CONCAT with two maximum-length filenames.
    // KERNAL_PET_4.0_REC/dos.write builds 57 bytes at $0353, through the old mailbox.
    static const char concat[] = "C0:ABCDEFGHIJKLMNOP=0:ABCDEFGHIJKLMNOP,0:QRSTUVWXYZABCDEF";
    memcpy(mock_ram + 0x0353u, concat, sizeof(concat) - 1u);
    diag_target_snapshot_t snap = {.state = TARGET_DIAG_STATE_FAILED};
    ck_assert(!diag_target_read_mailbox(&snap));
    ck_assert_uint_eq(snap.state, TARGET_DIAG_STATE_FAILED);

    // A cycle request must never manufacture or reset target-owned state.
    uint8_t expected[TARGET_DIAG_MAILBOX_SIZE];
    memcpy(expected, mock_ram + diag_target_mailbox_address(), count_of(expected));
    expected[TARGET_DIAG_OFF_REQUEST] = 1u;
    target_ready_releases = 0u;
    mock_cpu_set_state_observer(observe_target_release);
    diag_target_begin_cycle(1u);
    ck_assert_uint_eq(target_ready_releases, 1u);
    ck_assert_int_eq(get_cpu(), CPU_READY);
    ck_assert_mem_eq(mock_ram + diag_target_mailbox_address(), expected, count_of(expected));

    // Preserve raw counters, coordinates, and pending publication while waking the next cycle.
    mock_ram[address(TARGET_DIAG_OFF_STATE)] = TARGET_DIAG_STATE_PASSED;
    mock_ram[address(TARGET_DIAG_OFF_COMPLETED_LO)] = UINT8_MAX;
    mock_ram[address(TARGET_DIAG_OFF_COMPLETED_HI)] = 1u;
    mock_ram[address(TARGET_DIAG_OFF_PHASE)] = 2u;
    mock_ram[address(TARGET_DIAG_OFF_SLOT)] = 3u;
    mock_ram[address(TARGET_DIAG_OFF_ACK)] = 1u;
    mock_ram[address(TARGET_DIAG_OFF_PUBLISHED)] = 1u;
    memcpy(expected, mock_ram + diag_target_mailbox_address(), count_of(expected));
    expected[TARGET_DIAG_OFF_REQUEST] = 2u;
    diag_target_begin_cycle(2u);
    mock_cpu_set_state_observer(NULL);
    ck_assert_uint_eq(target_ready_releases, 1u);
    ck_assert_mem_eq(mock_ram + diag_target_mailbox_address(), expected, count_of(expected));
}
END_TEST

Suite* menu_session_suite(void) {
    Suite* const suite = suite_create("menu_session");
    TCase* const test = tcase_create("borrowing");
    tcase_add_checked_fixture(test, setup, teardown);
    tcase_add_test(test, test_menu_init_discovers_model_and_embedded_keymap);
    tcase_add_loop_test(test, test_boot_owner_prepares_rom_only_without_default, 0, 2);
    tcase_add_loop_test(test, test_runtime_owner_distinguishes_back_reset_and_same_configuration_activation, 0, 3);
    tcase_add_loop_test(test, test_configuration_restores_embedded_keymap_between_sessions, 0, 2);
    tcase_add_test(test, test_config_load_mirrors_2k_char_rom_across_vrom_bram);
    tcase_add_loop_test(test, test_load_prg_valid_and_ram_boundary, 0, 2);
    tcase_add_loop_test(test, test_load_prg_rejects_invalid_files, 0, 5);
    suite_add_tcase(suite, test);
    TCase* const bounded = tcase_create("prg-bound");
    tcase_add_checked_fixture(bounded, setup, teardown);
    tcase_add_loop_test(bounded, test_load_prg_reserved_ceiling, 0, 2);
    suite_add_tcase(suite, bounded);
    return suite;
}

/** Build the isolated fork-runner suite for menu session tests that call one-time cpu_init(). */
Suite* menu_session_fatal_suite(void) {
    Suite* const suite = suite_create("menu_session_fatal");
    TCase* const test = tcase_create("isolated");
    tcase_add_checked_fixture(test, setup, teardown);
    tcase_add_test(test, test_diag_config_preserves_mode_and_ignores_mounts);
    tcase_add_test_raise_signal(test, test_diag_config_missing_rom_is_fatal, SIGABRT);
    tcase_add_loop_test(test, test_target_prepare_and_cycles, 0, 12);
    suite_add_tcase(suite, test);
    return suite;
}
