// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "config_parser_test.h"

#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config/config.h"
#include "diag/log/log.h"
#include "diskimage_test.h"
#include "fatal.h"
#include "global.h"
#include "hw.h"
#include "ieee/diskimage.h"
#include "ieee/ieee_drive.h"
#include "menu/menu_config.h"
#include "mock.h"
#include "sd/sd.h"
#include "system/state.h"

#define TEST_CONFIG_FIRST 0
#define TEST_CONFIG_SECOND 1
#define TEST_OVERSIZED_KEY_CAPACITY 951
#define TEST_OVERSIZED_YAML_CAPACITY 1100
#define TEST_CATALOG_PAGE_SIZE 4u
#define TEST_CATALOG_COUNT (3u * TEST_CATALOG_PAGE_SIZE + 1u)
#define TEST_VROM_SIZE (1u << ECONOPET_BRAM_ADDR_WIDTH)
#define TEST_VROM_HALF_SIZE (TEST_VROM_SIZE / 2u)

enum test_path_kind {
    TEST_PATH_LOAD,
    TEST_PATH_MOUNT,
    TEST_PATH_KIND_COUNT,
};

// Test fixture data structure
typedef struct test_context_s {
    int config_enter_count;
    int config_exit_count;
    int default_count;
    int load_count;
    int patch_count;
    int copy_count;
    int mount_count;
    int set_options_count;
    int fix_checksum_count;
    
    char last_config_id[CONFIG_TEXT_CAPACITY];
    char last_config_name[CONFIG_TEXT_CAPACITY];
    char last_default_id[CONFIG_TEXT_CAPACITY + 1];
    size_t last_config_id_length;
    size_t last_config_name_length;
    size_t last_default_id_length;
    char last_load_file[SD_PATH_MAX];
    uint32_t last_load_address;
    uint32_t last_patch_address;
    size_t last_patch_size;
    uint32_t last_copy_source;
    uint32_t last_copy_dest;
    uint32_t last_copy_length;
    uint32_t last_mount_device;
    uint32_t last_mount_drive;
    char last_mount_file[SD_PATH_MAX];
    uint32_t last_columns;
    uint32_t last_video_ram_mask;
    tape_config_t last_tape;
    bool last_tape_enabled;
    bool last_superpet_io;
    pet_jiffy_source_t last_jiffy_source;
    uint32_t last_checksum_start;
    uint32_t last_checksum_end;
    uint32_t last_checksum_fix;
    uint32_t last_checksum_value;
    uint8_t vrom[TEST_VROM_SIZE];
    uint8_t vrom_written[TEST_VROM_SIZE];
} test_context_t;

static test_context_t test_ctx;
static const char* mounted_image_root = NULL;

// Global shared test state (sink structs with const members must be initialized statically)
static system_state_t sys_state; // defaults applied in setup()
static void setup(void);
static void teardown(void);

// Counts entries into configuration mappings.
static void test_on_enter_config(void* context) {
    test_context_t* ctx = (test_context_t*)context;
    ctx->config_enter_count++;
}

// Records the identity of the last completed configuration mapping.
static void test_on_exit_config(void* context, const char* id, const char* name) {
    test_context_t* ctx = (test_context_t*)context;
    ctx->config_exit_count++;
    ctx->last_config_id_length = strlen(id);
    ctx->last_config_name_length = strlen(name);
    strncpy(ctx->last_config_id, id, sizeof(ctx->last_config_id) - 1);
    ctx->last_config_id[sizeof(ctx->last_config_id) - 1] = '\0';
    strncpy(ctx->last_config_name, name, sizeof(ctx->last_config_name) - 1);
    ctx->last_config_name[sizeof(ctx->last_config_name) - 1] = '\0';
}

// Records the default configuration ID reported by the parser.
static void test_on_default(void* context, const char* id) {
    test_context_t* ctx = (test_context_t*)context;
    ctx->default_count++;
    ctx->last_default_id_length = strlen(id);
    strncpy(ctx->last_default_id, id, sizeof(ctx->last_default_id) - 1);
    ctx->last_default_id[sizeof(ctx->last_default_id) - 1] = '\0';
}

// Records the filename and target address of the last load action.
static void test_on_load(void* context, const char* filename, uint32_t address) {
    test_context_t* ctx = (test_context_t*)context;
    ctx->load_count++;
    strncpy(ctx->last_load_file, filename, sizeof(ctx->last_load_file) - 1);
    ctx->last_load_file[sizeof(ctx->last_load_file) - 1] = '\0';
    ctx->last_load_address = address;

    // Track VROM BRAM coverage when validating the shipped config.yaml against media.
    if (mounted_image_root != NULL &&
        address >= ECONOPET_WB_BRAM_BASE_ADDR &&
        address < ECONOPET_WB_BRAM_BASE_ADDR + TEST_VROM_SIZE) {
        const uint32_t offset = address - ECONOPET_WB_BRAM_BASE_ADDR;

        char rom_path[PATH_MAX];
        snprintf(rom_path, sizeof(rom_path), "%s%s", mounted_image_root, filename);
        FILE* const rom = fopen(rom_path, "rb");
        ck_assert_msg(rom != NULL, "Configured character ROM '%s' is missing", rom_path);
        const size_t bytes_read = fread(ctx->vrom + offset, 1, TEST_VROM_SIZE - offset, rom);
        uint8_t extra = 0;
        const size_t overflow = fread(&extra, 1, 1, rom);
        fclose(rom);
        ck_assert_uint_gt(bytes_read, 0u);
        ck_assert_uint_eq(overflow, 0u);
        memset(ctx->vrom_written + offset, 1, bytes_read);
    }
}

// Records the destination and decoded byte count of the last patch action.
static void test_on_patch(void* context, uint32_t address, const binary_t* binary) {
    test_context_t* ctx = (test_context_t*)context;
    ctx->patch_count++;
    ctx->last_patch_address = address;
    ctx->last_patch_size = binary->size;
}

// Records the source, destination, and length of the last copy action.
static void test_on_copy(void* context, uint32_t source, uint32_t destination, uint32_t length) {
    test_context_t* ctx = (test_context_t*)context;
    ctx->copy_count++;
    ctx->last_copy_source = source;
    ctx->last_copy_dest = destination;
    ctx->last_copy_length = length;

    // Mirror VROM BRAM state when validating copy actions overlapping character ROM BRAM.
    const uint64_t bram_start = ECONOPET_WB_BRAM_BASE_ADDR;
    const uint64_t bram_end = bram_start + TEST_VROM_SIZE;
    const bool src_overlaps = (uint64_t)source < bram_end && (uint64_t)source + length > bram_start;
    const bool dst_overlaps = (uint64_t)destination < bram_end && (uint64_t)destination + length > bram_start;
    if (mounted_image_root != NULL && (src_overlaps || dst_overlaps)) {
        ck_assert_uint_ge(source, ECONOPET_WB_BRAM_BASE_ADDR);
        ck_assert_uint_ge(destination, ECONOPET_WB_BRAM_BASE_ADDR);
        const uint32_t src_offset = source - ECONOPET_WB_BRAM_BASE_ADDR;
        const uint32_t dst_offset = destination - ECONOPET_WB_BRAM_BASE_ADDR;
        ck_assert_uint_le(src_offset, TEST_VROM_SIZE);
        ck_assert_uint_le(dst_offset, TEST_VROM_SIZE);
        ck_assert_uint_le(length, TEST_VROM_SIZE - src_offset);
        ck_assert_uint_le(length, TEST_VROM_SIZE - dst_offset);
        memmove(ctx->vrom + dst_offset, ctx->vrom + src_offset, length);
        memmove(ctx->vrom_written + dst_offset, ctx->vrom_written + src_offset, length);
    }
}

// Records a mount request and checks media existence during shipped-config tests.
static void test_on_mount(void* context, uint32_t device, uint32_t drive, const char* filename) {
    // Capture the parsed mount coordinates and filename.
    test_context_t* ctx = (test_context_t*)context;
    ctx->mount_count++;
    ctx->last_mount_device = device;
    ctx->last_mount_drive = drive;
    strncpy(ctx->last_mount_file, filename, sizeof(ctx->last_mount_file) - 1);
    ctx->last_mount_file[sizeof(ctx->last_mount_file) - 1] = '\0';

    // Confirm configured media exists when validating the installed media tree.
    if (mounted_image_root != NULL) {
        char image_path[PATH_MAX];
        snprintf(image_path, sizeof(image_path), "%s%s%s", mounted_image_root,
                 sd_dir_prefix(SD_DIR_DISK), filename);
        FILE* image = fopen(image_path, "rb");
        ck_assert_msg(image != NULL,
                      "Configured IEEE image '%s' is missing", image_path);
        fclose(image);
    }
}

// Copies the last parsed display, keyboard, and tape options into the fixture.
static void test_on_set_options(void* context, options_t* options) {
    test_context_t* ctx = (test_context_t*)context;
    ctx->set_options_count++;
    ctx->last_columns = options->columns;
    ctx->last_video_ram_mask = options->video_ram_mask;
    ctx->last_tape = options->tape;
    ctx->last_tape_enabled = options->tape_enabled;
    ctx->last_superpet_io = options->superpet_io;
    ctx->last_jiffy_source = options->jiffy_source;
}

// Records the range, fix address, and target checksum of the last checksum action.
static void test_on_fix_checksum(void* context, uint32_t start_addr, uint32_t end_addr, 
                                   uint32_t fix_addr, uint32_t checksum) {
    test_context_t* ctx = (test_context_t*)context;
    ctx->fix_checksum_count++;
    ctx->last_checksum_start = start_addr;
    ctx->last_checksum_end = end_addr;
    ctx->last_checksum_fix = fix_addr;
    ctx->last_checksum_value = checksum;
}

// Static sink initializations
static const setup_sink_t setup_sink = {
    .context = &test_ctx,
    .on_load = test_on_load,
    .on_patch = test_on_patch,
    .on_copy = test_on_copy,
    .on_mount = test_on_mount,
    .on_set_options = test_on_set_options,
    .on_fix_checksum = test_on_fix_checksum,
    .system_state = &sys_state,
};

static const config_sink_t config_sink = {
    .context = &test_ctx,
    .on_enter_config = test_on_enter_config,
    .on_exit_config = test_on_exit_config,
    .on_default = test_on_default,
    .setup = &setup_sink,
};

typedef struct {
    unsigned int copies, options, mounts;
} loader_actions_t;

static void loader_copy(void* context, uint32_t source, uint32_t destination, uint32_t length) {
    (void)source;
    (void)destination;
    (void)length;
    ++((loader_actions_t*)context)->copies;
}

static void loader_options(void* context, options_t* options) {
    (void)options;
    ++((loader_actions_t*)context)->options;
}

static void loader_mount(void* context, uint32_t device, uint32_t drive, const char* filename) {
    ++((loader_actions_t*)context)->mounts;
    const unsigned int slot = (device - 8) * DOS_MEDIA_SLOTS_PER_UNIT + drive;
    vet(ieee_drive_try_mount(slot, filename, NULL) == DOS_MEDIA_OK, "configured disk could not mount");
}

static void configuration_loader_setup(void) {
    setup();
    mock_reset();
    log_init();
    ieee_drive_init();
}

static void configuration_loader_teardown(void) {
    ieee_drive_unmount_all();
    teardown();
}

static void register_loader_image(diskimage_type_t type, const char* name) {
    static const size_t sizes[] = {
        0, DISKIMAGE_D64_SIZE, DISKIMAGE_D80_SIZE, DISKIMAGE_D82_SIZE
    };
    uint8_t* image = type == diskimage_type_d64 ? diskimage_test_make_d64() :
        diskimage_test_make_d80();
    if (type == diskimage_type_d82) {
        uint8_t* const expanded = realloc(image, sizes[type]);
        ck_assert_ptr_nonnull(expanded);
        image = expanded;
        memset(image + DISKIMAGE_D80_SIZE, 0, DISKIMAGE_D80_SIZE);
    }
    char path[SD_PATH_MAX];
    sd_make_path(path, SD_DIR_DISK, name);
    test_register_binary_file(path, image, sizes[type], false);
    free(image);
}

static void mount_loader_image(unsigned int slot, diskimage_type_t type, const char* name) {
    register_loader_image(type, name);
    ck_assert_int_eq(ieee_drive_try_mount(slot, name, NULL), DOS_MEDIA_OK);
}

// Clears callback observations and restores graphics-keyboard/CRTC defaults.
static void setup(void) {
    // Remove any previously registered mock files
    test_clear_files();
    
    // Clear the test context
    memset(&test_ctx, 0, sizeof(test_ctx));

    // Initialize default system state (most tests use graphics/crtc)
    sys_state.pet_keyboard_model = pet_keyboard_model_graphics;
    sys_state.pet_video_type = pet_video_type_crtc;

}

// Removes registered fixtures after each parser test.
static void teardown(void) {
    test_clear_files();
}

// Test: Parse minimal valid config
START_TEST(test_parse_minimal_config) {
    // Prepare the smallest valid configuration fixture.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Test Config\n"
        "    setup: []\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the selected configuration and check mapping callbacks.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.config_enter_count, 1);
    ck_assert_int_eq(test_ctx.config_exit_count, 1);
    ck_assert_str_eq(test_ctx.last_config_name, "Test Config");
}
END_TEST

// Test: Parse config with load action
START_TEST(test_parse_load_action) {
    // Register a single file-load action.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Load Test\n"
        "    setup:\n"
        "      - action: load\n"
        "        files:\n"
        "          - file: basic.bin\n"
        "            address: 0xC000\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and inspect the parsed load request.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.load_count, 1);
    ck_assert_str_eq(test_ctx.last_load_file, "basic.bin");
    ck_assert_int_eq(test_ctx.last_load_address, 0xC000);
}
END_TEST

// Verifies explicit device and drive coordinates reach the mount callback.
START_TEST(test_parse_mount_action) {
    // Register a mount action with explicit coordinates.
    const char* yaml_content =
        "format-version: 1\nconfigs:\n"
        "  - name: Mount Test\n"
        "    setup:\n"
        "      - action: mount\n"
        "        device: 11\n"
        "        drive: 1\n"
        "        file: some/disk.d64\n";

    test_register_file("/config.yaml", yaml_content);

    // Execute the fixture and inspect the parsed mount request.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);

    ck_assert_int_eq(test_ctx.mount_count, 1);
    ck_assert_int_eq(test_ctx.last_mount_device, 11);
    ck_assert_int_eq(test_ctx.last_mount_drive, 1);
    ck_assert_str_eq(test_ctx.last_mount_file, "some/disk.d64");
}
END_TEST

// Verifies omitted mount coordinates default to device 8, drive 0.
START_TEST(test_parse_mount_action_defaults) {
    // Register a mount action without device or drive fields.
    const char* yaml_content =
        "format-version: 1\nconfigs:\n"
        "  - name: Mount Defaults Test\n"
        "    setup:\n"
        "      - action: mount\n"
        "        file: some/disk.d80\n";

    test_register_file("/config.yaml", yaml_content);

    // Execute the fixture and inspect the defaulted mount coordinates.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);

    ck_assert_int_eq(test_ctx.mount_count, 1);
    ck_assert_int_eq(test_ctx.last_mount_device, 8);
    ck_assert_int_eq(test_ctx.last_mount_drive, 0);
    ck_assert_str_eq(test_ctx.last_mount_file, "some/disk.d80");
}
END_TEST

// Test: Parse config with patch action
START_TEST(test_parse_patch_action) {
    // Register a patch action containing a known binary payload.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Patch Test\n"
        "    setup:\n"
        "      - action: patch\n"
        "        address: 0x8000\n"
        "        hex: DEADBEEF\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and inspect the decoded patch request.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.patch_count, 1);
    ck_assert_int_eq(test_ctx.last_patch_address, 0x8000);
    ck_assert_int_eq(test_ctx.last_patch_size, 4);
}
END_TEST

// Test: Parse config with copy action
START_TEST(test_parse_copy_action) {
    // Register a memory-copy action with distinct source and destination.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Copy Test\n"
        "    setup:\n"
        "      - action: copy\n"
        "        source: 0x1000\n"
        "        destination: 0x2000\n"
        "        length: 256\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and inspect the copy range.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.copy_count, 1);
    ck_assert_int_eq(test_ctx.last_copy_source, 0x1000);
    ck_assert_int_eq(test_ctx.last_copy_dest, 0x2000);
    ck_assert_int_eq(test_ctx.last_copy_length, 256);
}
END_TEST

// Test: Parse config with set options action
START_TEST(test_parse_set_action) {
    // Register display options with video RAM left unspecified.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Set Options Test\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 80\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and inspect explicit and default display options.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.set_options_count, 1);
    ck_assert_int_eq(test_ctx.last_columns, pet_display_columns_80);
    // video-ram-kb defaults to 1, which maps to mask 0
    ck_assert_int_eq(test_ctx.last_video_ram_mask, pet_video_ram_mask_1kb);
}
END_TEST

// Test: Parse config with video-ram-kb setting (1KB = mask 0)
START_TEST(test_parse_set_video_ram_1kb) {
    // Register the monochrome 40-column video RAM configuration.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Video RAM 1KB Test\n"
        "    setup:\n"
        "      - action: set\n"
        "        video-ram-kb: 1\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and inspect its address mask.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.set_options_count, 1);
    ck_assert_int_eq(test_ctx.last_video_ram_mask, pet_video_ram_mask_1kb);
}
END_TEST

// Test: Parse config with video-ram-kb setting (2KB = mask 1)
START_TEST(test_parse_set_video_ram_2kb) {
    // Register the monochrome 80-column video RAM configuration.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Video RAM 2KB Test\n"
        "    setup:\n"
        "      - action: set\n"
        "        video-ram-kb: 2\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and inspect its address mask.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.set_options_count, 1);
    ck_assert_int_eq(test_ctx.last_video_ram_mask, pet_video_ram_mask_2kb);
}
END_TEST

// Test: Parse config with video-ram-kb setting (3KB = mask 2, ColourPET mode)
START_TEST(test_parse_set_video_ram_3kb) {
    // Register the split character/color video RAM configuration.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Video RAM 3KB Test\n"
        "    setup:\n"
        "      - action: set\n"
        "        video-ram-kb: 3\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and inspect the ColourPET address mask.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.set_options_count, 1);
    ck_assert_int_eq(test_ctx.last_video_ram_mask, pet_video_ram_mask_colourpet);
}
END_TEST

// Test: Parse config with video-ram-kb setting (4KB = mask 3)
START_TEST(test_parse_set_video_ram_4kb) {
    // Register the full four-kilobyte video RAM configuration.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Video RAM 4KB Test\n"
        "    setup:\n"
        "      - action: set\n"
        "        video-ram-kb: 4\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and inspect its address mask.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.set_options_count, 1);
    ck_assert_int_eq(test_ctx.last_video_ram_mask, pet_video_ram_mask_4kb);
}
END_TEST

// Test: Parse config with combined columns and video-ram-kb settings
START_TEST(test_parse_set_columns_and_video_ram) {
    // Register explicit column count and video RAM settings together.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Combined Options Test\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 80\n"
        "        video-ram-kb: 2\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and inspect both parsed options.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.set_options_count, 1);
    ck_assert_int_eq(test_ctx.last_columns, pet_display_columns_80);
    ck_assert_int_eq(test_ctx.last_video_ram_mask, pet_video_ram_mask_2kb);
}
END_TEST

// Test: Parse config with fix-checksum action
START_TEST(test_parse_fix_checksum_action) {
    // Register a checksum action with distinct range and fix addresses.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Checksum Test\n"
        "    setup:\n"
        "      - action: fix-checksum\n"
        "        start-addr: 0xC000\n"
        "        end-addr: 0xE000\n"
        "        fix-addr: 0xE001\n"
        "        checksum: 0x42\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and inspect the checksum callback arguments.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.fix_checksum_count, 1);
    ck_assert_int_eq(test_ctx.last_checksum_start, 0xC000);
    ck_assert_int_eq(test_ctx.last_checksum_end, 0xE000);
    ck_assert_int_eq(test_ctx.last_checksum_fix, 0xE001);
    ck_assert_int_eq(test_ctx.last_checksum_value, 0x42);
}
END_TEST

// Test: Parse multiple configs and select specific one
START_TEST(test_parse_multiple_configs_select_second) {
    // Register three configurations with distinguishable display settings.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: First Config\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 40\n"
        "  - name: Second Config\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 80\n"
        "  - name: Third Config\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 40\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Select second config (index 1)
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_SECOND);
    
    // Should only execute the second config's actions
    ck_assert_int_eq(test_ctx.set_options_count, 1);
    ck_assert_int_eq(test_ctx.last_columns, pet_display_columns_80);
    // Note: on_exit_config is called for all configs, so last_config_name will be the last one
    ck_assert_int_eq(test_ctx.config_enter_count, 3);
    ck_assert_int_eq(test_ctx.config_exit_count, 3);
}
END_TEST

// Test: Parse config with conditional (if/then/else) for graphics keyboard
START_TEST(test_parse_conditional_graphics) {
    // Register alternate display settings for graphics and business keyboards.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Conditional Test\n"
        "    setup:\n"
        "      - if: graphics\n"
        "        then:\n"
        "          - action: set\n"
        "            columns: 40\n"
        "        else:\n"
        "          - action: set\n"
        "            columns: 80\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute with the graphics-keyboard default and inspect the selected branch.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    // Should execute 'then' branch (40 columns)
    ck_assert_int_eq(test_ctx.set_options_count, 1);
    ck_assert_int_eq(test_ctx.last_columns, pet_display_columns_40);
}
END_TEST

// Test: Parse config with conditional (if/then/else) for business keyboard
START_TEST(test_parse_conditional_business) {
    // Register alternate display settings for graphics and business keyboards.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Conditional Test\n"
        "    setup:\n"
        "      - if: graphics\n"
        "        then:\n"
        "          - action: set\n"
        "            columns: 40\n"
        "        else:\n"
        "          - action: set\n"
        "            columns: 80\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Override system state for business keyboard scenario
    sys_state.pet_keyboard_model = pet_keyboard_model_business;
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    // Should execute 'else' branch (80 columns)
    ck_assert_int_eq(test_ctx.set_options_count, 1);
    ck_assert_int_eq(test_ctx.last_columns, pet_display_columns_80);
}
END_TEST

// Test: Parse config with multiple load files
START_TEST(test_parse_multiple_load_files) {
    // Register a load action containing three separate files.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Multi Load Test\n"
        "    setup:\n"
        "      - action: load\n"
        "        files:\n"
        "          - file: file1.bin\n"
        "            address: 0x8000\n"
        "          - file: file2.bin\n"
        "            address: 0xC000\n"
        "          - file: file3.bin\n"
        "            address: 0xE000\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the action and check that the final load callback retains its file.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    // Should have called load 3 times
    ck_assert_int_eq(test_ctx.load_count, 3);
    // Last file loaded should be file3.bin at 0xE000
    ck_assert_str_eq(test_ctx.last_load_file, "file3.bin");
    ck_assert_int_eq(test_ctx.last_load_address, 0xE000);
}
END_TEST

// Test: Enumerate all configs (target_index = -1)
START_TEST(test_enumerate_all_configs) {
    // Register two configurations with actions that enumeration must not execute.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Config A\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 40\n"
        "  - name: Config B\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 80\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Enumerate mode: target_index = -1
    parse_config_file("/config.yaml", &config_sink, CONFIG_ENUMERATE);
    
    // Should enter/exit both configs but not execute actions
    ck_assert_int_eq(test_ctx.config_enter_count, 2);
    ck_assert_int_eq(test_ctx.config_exit_count, 2);
    ck_assert_int_eq(test_ctx.set_options_count, 0);
}
END_TEST

typedef struct {
    uint32_t addresses[3];
    size_t count;
    size_t peak_readers;
    bool valid;
} alias_capture_t;

// Records selected action order while observing the real parser's live readers.
static void capture_alias_load(void* context, const char* filename, uint32_t address) {
    alias_capture_t* const capture = context;
    capture->valid &= strcmp(filename, "shared.bin") == 0;
    if (capture->count >= count_of(capture->addresses)) {
        capture->valid = false;
        return;
    }
    capture->addresses[capture->count++] = address;
    if (test_open_file_count() > capture->peak_readers)
        capture->peak_readers = test_open_file_count();
}

// Aliases keep independent cursors, restore selection state, and retire every reader.
START_TEST(test_alias_readers_restore_selected_actions) {
    test_register_file("/config.yaml",
        "format-version: 1\n"
        "configs:\n"
        "  - id: common\n"
        "    name: Common\n"
        "    setup:\n"
        "      - &load\n"
        "        action: load\n"
        "        files: [{file: shared.bin, address: 0x1000}]\n"
        "  - id: shared\n"
        "    name: Shared\n"
        "    setup: &steps\n"
        "      - *load\n"
        "      - action: load\n"
        "        files: [{file: shared.bin, address: 0x2000}]\n"
        "  - id: first\n"
        "    name: First\n"
        "    setup: *steps\n"
        "  - id: second\n"
        "    name: Second\n"
        "    setup:\n"
        "      - action: load\n"
        "        files: [{file: shared.bin, address: 0x3000}]\n"
        "      - *load\n"
        "      - action: load\n"
        "        files: [{file: shared.bin, address: 0x4000}]\n");
    static const uint32_t expected[][3] = {
        {0x1000, 0x2000}, {0x3000, 0x1000, 0x4000},
    };
    for (unsigned int pass = 0; pass < 3; ++pass) {
        for (int selected = 0; selected < 2; ++selected) {
            alias_capture_t capture = {.valid = true};
            const setup_sink_t actions = {
                .context = &capture, .on_load = capture_alias_load, .system_state = &sys_state,
            };
            const config_sink_t sink = {.setup = &actions};
            parse_config_file("/config.yaml", &sink, selected + 2);
            const size_t count = selected == 0 ? 2u : 3u;
            ck_assert(capture.valid);
            ck_assert_uint_eq(capture.count, count);
            ck_assert_mem_eq(capture.addresses, expected[selected], count * sizeof(uint32_t));
            ck_assert_uint_ge(capture.peak_readers, selected == 0 ? 3u : 2u);
            ck_assert_uint_eq(test_open_file_count(), 0);
        }
    }
}
END_TEST

// Catalog pages retain exact identities/defaults and stay within the supplied capacity.
START_TEST(test_catalog_multiple_pages) {
    char yaml[TEST_CATALOG_COUNT * 128u];
    int used = snprintf(yaml, sizeof(yaml), "format-version: 1\ndefault: model11\nconfigs:\n");
    ck_assert_int_gt(used, 0);
    for (size_t index = 0; index < TEST_CATALOG_COUNT; ++index) {
        const int written = snprintf(yaml + used, sizeof(yaml) - (size_t)used,
            "  - id: model%02zu\n    name: Model %02zu\n    setup: []\n", index, index);
        ck_assert_int_gt(written, 0);
        ck_assert_uint_lt((size_t)written, sizeof(yaml) - (size_t)used);
        used += written;
    }
    test_register_file("/config.yaml", yaml);
    struct {
        char names[TEST_CATALOG_PAGE_SIZE][CONFIG_TEXT_CAPACITY];
        uint8_t guard[8];
    } page;
    for (size_t first = 0; first < TEST_CATALOG_COUNT; first += TEST_CATALOG_PAGE_SIZE) {
        memset(&page, 0x5a, sizeof(page));
        const menu_config_catalog_t catalog =
            menu_config_enumerate(first, TEST_CATALOG_PAGE_SIZE, page.names);
        ck_assert_uint_eq(catalog.count, TEST_CATALOG_COUNT);
        ck_assert_int_eq(catalog.default_index, 11);
        for (size_t row = 0; row < MIN(TEST_CATALOG_PAGE_SIZE, TEST_CATALOG_COUNT - first); ++row) {
            char expected[CONFIG_TEXT_CAPACITY];
            snprintf(expected, sizeof(expected), "Model %02zu", first + row);
            ck_assert_str_eq(page.names[row], expected);
        }
        for (size_t index = 0; index < sizeof(page.guard); ++index)
            ck_assert_uint_eq(page.guard[index], 0x5a);
        ck_assert_uint_eq(test_open_file_count(), 0);
    }
}
END_TEST

// Helper function to read a file from disk into a string
static char* read_file_to_string(const char* host_path) {
    FILE* file = fopen(host_path, "r");
    if (!file) {
        fprintf(stderr, "FATAL: Could not open file '%s' for reading\n", host_path);
        return NULL;
    }
    
    // Get file size
    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    fseek(file, 0, SEEK_SET);
    
    // Allocate buffer and read file
    char* buffer = malloc(file_size + 1);
    if (!buffer) {
        fclose(file);
        fprintf(stderr, "FATAL: Could not allocate memory for file contents\n");
        return NULL;
    }
    
    size_t bytes_read = fread(buffer, 1, file_size, file);
    buffer[bytes_read] = '\0';
    
    fclose(file);
    return buffer;
}

// Test: Validate actual /sdcard/config.yaml by enumerating and loading each config
START_TEST(test_validate_sdcard_config_yaml) {
    // Read the actual config.yaml file from disk
    const char* sdcard_root = getenv("ECONOPET_TEST_SDCARD_ROOT");
    ck_assert_msg(sdcard_root != NULL, "ECONOPET_TEST_SDCARD_ROOT environment variable not set");
    const char* media_root = getenv("ECONOPET_MEDIA_DIR");
    ck_assert_msg(media_root != NULL, "ECONOPET_MEDIA_DIR environment variable not set");
    
    char config_path[PATH_MAX];
    snprintf(config_path, sizeof(config_path), "%s/config.yaml", sdcard_root);
    
    char* config_contents = read_file_to_string(config_path);
    ck_assert_msg(config_contents != NULL, "Failed to read config.yaml from %s", config_path);
    
    // Register the file contents with the mock file system
    test_register_file("/config.yaml", config_contents);
    
    // First, enumerate to count the number of configs
    memset(&test_ctx, 0, sizeof(test_ctx));
    parse_config_file("/config.yaml", &config_sink, CONFIG_ENUMERATE);
    
    int num_configs = test_ctx.config_exit_count;
    ck_assert_int_eq(num_configs, 11);
    ck_assert_int_eq(menu_config_find_id("pet-80xx-60hz"), 3);
    ck_assert_int_eq(menu_config_find_id("missing-id"), -1);

    // Load each configuration across both keyboard models and verify media and 4 KiB VROM coverage.
    const pet_keyboard_model_t saved_keyboard_model = sys_state.pet_keyboard_model;
    static const pet_keyboard_model_t keyboard_models[] = {
        pet_keyboard_model_graphics,
        pet_keyboard_model_business,
    };
    mounted_image_root = media_root;
    for (size_t k = 0; k < count_of(keyboard_models); ++k) {
        sys_state.pet_keyboard_model = keyboard_models[k];
        for (int i = 0; i < num_configs; i++) {
            memset(&test_ctx, 0, sizeof(test_ctx));
            memset(test_ctx.vrom, 0xa5, sizeof(test_ctx.vrom));
            parse_config_file("/config.yaml", &config_sink, i);
            
            // Should have entered and exited all configs up to and including target
            ck_assert_int_eq(test_ctx.config_enter_count, num_configs);
            ck_assert_int_eq(test_ctx.config_exit_count, num_configs);
            
            // Should have a valid config name
            ck_assert_int_gt(strlen(test_ctx.last_config_name), 0);

            // Every shipped profile must initialize all 4 KiB of character VROM BRAM so TA13=1
            // or stale SuperPET glyphs cannot leak across configurations.
            for (size_t offset = 0; offset < TEST_VROM_SIZE; ++offset) {
                ck_assert_msg(test_ctx.vrom_written[offset] != 0u,
                              "Config %d left VROM byte 0x%03zx uninitialized", i, offset);
            }
            if (test_ctx.last_superpet_io) {
                ck_assert(memcmp(test_ctx.vrom, test_ctx.vrom + TEST_VROM_HALF_SIZE,
                                 TEST_VROM_HALF_SIZE) != 0);
            } else {
                ck_assert_mem_eq(test_ctx.vrom, test_ctx.vrom + TEST_VROM_HALF_SIZE,
                                 TEST_VROM_HALF_SIZE);
            }
        }
    }
    sys_state.pet_keyboard_model = saved_keyboard_model;
    mounted_image_root = NULL;
    
    // Clean up
    free(config_contents);
    test_unregister_file("/config.yaml");
}
END_TEST

// Test: Parse config with jiffy source option and verify REG_VIDEO encoding
START_TEST(test_parse_set_jiffy_source) {
    const system_state_t saved_state = system_state;

    // Default when omitted is vert-drive.
    test_register_file("/config.yaml",
        "format-version: 1\nconfigs:\n"
        "  - name: Default Jiffy\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 40\n");
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    ck_assert_int_eq(test_ctx.last_jiffy_source, pet_jiffy_source_vert_drive);
    test_unregister_file("/config.yaml");

    // Explicit video-on selects legacy VIDEO ON / SYNC and sets REG_VIDEO bit 3.
    test_register_file("/config.yaml",
        "format-version: 1\nconfigs:\n"
        "  - name: Video On Jiffy\n"
        "    setup:\n"
        "      - action: set\n"
        "        jiffy: video-on\n");
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    ck_assert_int_eq(test_ctx.last_jiffy_source, pet_jiffy_source_video_on);
    test_unregister_file("/config.yaml");

    system_state.pet_display_columns = pet_display_columns_40;
    system_state_set_video_ram_mask(&system_state, pet_video_ram_mask_1kb);
    system_state.pet_jiffy_source = pet_jiffy_source_video_on;
    write_pet_model(&system_state);
    ck_assert_uint_eq(spi_read_at(ECONOPET_WB_VIDEO_ADDR) & ECONOPET_REG_VIDEO_JIFFY_VIDEO_ON_MASK,
                      ECONOPET_REG_VIDEO_JIFFY_VIDEO_ON_MASK);

    // Explicit vert-drive clears REG_VIDEO bit 3.
    test_register_file("/config.yaml",
        "format-version: 1\nconfigs:\n"
        "  - name: Vert Drive Jiffy\n"
        "    setup:\n"
        "      - action: set\n"
        "        jiffy: vert-drive\n");
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    ck_assert_int_eq(test_ctx.last_jiffy_source, pet_jiffy_source_vert_drive);

    system_state.pet_jiffy_source = pet_jiffy_source_vert_drive;
    write_pet_model(&system_state);
    ck_assert_uint_eq(spi_read_at(ECONOPET_WB_VIDEO_ADDR) & ECONOPET_REG_VIDEO_JIFFY_VIDEO_ON_MASK,
                      0u);

    system_state = saved_state;
}
END_TEST

// Verifies invalid jiffy source strings fail with the expected diagnostic.
START_TEST(test_parser_rejects_invalid_jiffy) {
    test_register_file("/config.yaml",
        "format-version: 1\nconfigs:\n"
        "  - name: Invalid Jiffy\n"
        "    setup:\n"
        "      - action: set\n"
        "        jiffy: invalid\n");
    test_expect_fatal_message("Invalid jiffy: 'invalid' (expected vert-drive or video-on)");
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Test: Parse config with tape hex blob in set action
START_TEST(test_parse_set_tape) {
    // Register the ROM 4 tape blob with known code and zero-page addresses.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - name: Tape Test\n"
        "    setup:\n"
        "      - action: set\n"
        "        tape: \"2ef415f4c9cad1d4da\"\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Execute the fixture and check the decoded tape fields.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    
    ck_assert_int_eq(test_ctx.set_options_count, 1);
    ck_assert(test_ctx.last_tape_enabled);
    
    // Verify LD210 address ($F42E)
    ck_assert_int_eq(test_ctx.last_tape.ld210, 0xF42E);
    
    // Verify breakpoint address ($F415 = JSR LD15)
    ck_assert_int_eq(test_ctx.last_tape.bp_addr, 0xF415);
    
    // Verify zero page locations
    ck_assert_int_eq(test_ctx.last_tape.eal, 0xC9);
    ck_assert_int_eq(test_ctx.last_tape.eah, 0xCA);
    ck_assert_int_eq(test_ctx.last_tape.fnlen, 0xD1);
    ck_assert_int_eq(test_ctx.last_tape.devnum, 0xD4);
    ck_assert_int_eq(test_ctx.last_tape.fnadr, 0xDA);
}
END_TEST

// Test: Parse config with default key before configs
START_TEST(test_parse_default_config) {
    // Register a default ID before the configuration list.
    const char* yaml_content = 
        "format-version: 1\n"
        "default: second\n"
        "configs:\n"
        "  - id: first\n"
        "    name: First Config\n"
        "    setup: []\n"
        "  - id: second\n"
        "    name: Second Config\n"
        "    setup: []\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Enumerate mappings and inspect the reported default ID.
    parse_config_file("/config.yaml", &config_sink, CONFIG_ENUMERATE);
    
    ck_assert_int_eq(test_ctx.default_count, 1);
    ck_assert_str_eq(test_ctx.last_default_id, "second");
    ck_assert_int_eq(test_ctx.config_exit_count, 2);
}
END_TEST

// Test: Parse config with default key after configs
START_TEST(test_parse_default_after_configs) {
    // Register a default ID after the configuration list.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - id: first\n"
        "    name: First Config\n"
        "    setup: []\n"
        "  - id: second\n"
        "    name: Second Config\n"
        "    setup: []\n"
        "default: first\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Enumerate mappings and inspect the reported default ID.
    parse_config_file("/config.yaml", &config_sink, CONFIG_ENUMERATE);
    
    ck_assert_int_eq(test_ctx.default_count, 1);
    ck_assert_str_eq(test_ctx.last_default_id, "first");
    ck_assert_int_eq(test_ctx.config_exit_count, 2);
}
END_TEST

// Test: Parse config without default key
START_TEST(test_parse_no_default) {
    // Register a configuration list with no default key.
    const char* yaml_content = 
        "format-version: 1\nconfigs:\n"
        "  - id: test\n"
        "    name: Test Config\n"
        "    setup: []\n";
    
    test_register_file("/config.yaml", yaml_content);
    
    // Enumerate mappings and ensure no default callback was emitted.
    parse_config_file("/config.yaml", &config_sink, CONFIG_ENUMERATE);
    
    ck_assert_int_eq(test_ctx.default_count, 0);
    ck_assert_str_eq(test_ctx.last_default_id, "");
}
END_TEST

// Test: Validate actual /sdcard/config.yaml has a valid default
START_TEST(test_validate_sdcard_config_yaml_default) {
    // Load and register the shipped configuration file.
    const char* sdcard_root = getenv("ECONOPET_TEST_SDCARD_ROOT");
    ck_assert_msg(sdcard_root != NULL, "ECONOPET_TEST_SDCARD_ROOT environment variable not set");
    
    char config_path[PATH_MAX];
    snprintf(config_path, sizeof(config_path), "%s/config.yaml", sdcard_root);
    
    char* config_contents = read_file_to_string(config_path);
    ck_assert_msg(config_contents != NULL, "Failed to read config.yaml from %s", config_path);
    
    test_register_file("/config.yaml", config_contents);
    
    // Enumerate its mappings and inspect the shipped default policy.
    parse_config_file("/config.yaml", &config_sink, CONFIG_ENUMERATE);
    
    // The sdcard config.yaml ships with no default specified (commented out)
    ck_assert_int_eq(test_ctx.default_count, 0);
    
    // Release the host buffer and its registered copy.
    free(config_contents);
    test_unregister_file("/config.yaml");
}
END_TEST

// Verifies the required format header follows leading comments.
START_TEST(test_parse_format_version_after_comment) {
    test_register_file("/config.yaml",
        "# The format header may follow comments.\n"
        "format-version: 1\n"
        "configs:\n"
        "  - name: Versioned\n"
        "    setup: []\n");

    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);

    ck_assert_int_eq(test_ctx.config_exit_count, 1);
}
END_TEST

// Verifies legacy files identify their incompatibility with this firmware.
START_TEST(test_parser_rejects_missing_format_version) {
    test_register_file("/config.yaml",
        "# A legacy file without a format header.\n"
        "configs:\n"
        "  - name: Legacy\n"
        "    setup: []\n");
    test_expect_fatal_message(
        "config.yaml is incompatible with the installed firmware");

    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Verifies the format header cannot be moved after another top-level entry.
START_TEST(test_parser_rejects_late_format_version) {
    test_register_file("/config.yaml",
        "configs: []\n"
        "format-version: 1\n");
    test_expect_fatal_message(
        "format-version must be the first entry");

    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Verifies unsupported format values identify the installed firmware mismatch.
START_TEST(test_parser_rejects_unknown_format_version) {
    test_register_file("/config.yaml",
        "format-version: 2\n"
        "configs: []\n");
    test_expect_fatal_message(
        "expected format-version 1, found '2'");

    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Verifies semantic failures report the offending scalar's line and column.
START_TEST(test_parser_error_reports_semantic_location) {
    // Register an unknown action and require its exact semantic diagnostic.
    const char* yaml_content =
        "format-version: 1\nconfigs:\n"
        "  - name: Invalid Action\n"
        "    setup:\n"
        "      - action: invalid\n";

    test_register_file("/config.yaml", yaml_content);
    test_expect_fatal_message("Line 5, Column 17:\nUnknown action 'invalid'");

    // Trigger the parser's fatal path under the suite's expected abort.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Verifies malformed YAML reports libyaml's problem location and diagnostic.
START_TEST(test_parser_error_reports_yaml_problem) {
    // Register an unterminated scalar and require libyaml's exact diagnostic.
    const char* yaml_content =
        "format-version: 1\nconfigs:\n"
        "  - name: \"Malformed\n"
        "    setup: []\n";

    test_register_file("/config.yaml", yaml_content);
    test_expect_fatal_message(
        "Line 5, Column 1:\nfound unexpected end of stream"
    );

    // Trigger the parser's fatal path under the suite's expected abort.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Verifies oversized semantic diagnostics use the bounded replacement message.
START_TEST(test_parser_error_replaces_oversized_message) {
    // Construct a key whose diagnostic exceeds the parser's message capacity.
    char key[TEST_OVERSIZED_KEY_CAPACITY];
    memset(key, 'x', sizeof(key) - 1);
    key[sizeof(key) - 1] = '\0';

    char yaml_content[TEST_OVERSIZED_YAML_CAPACITY];
    const int written = snprintf(
        yaml_content,
        sizeof(yaml_content),
        "format-version: 1\nconfigs:\n"
        "  - name: Long Error\n"
        "    setup:\n"
        "      - action: set\n"
        "        %s: 1\n",
        key
    );
    ck_assert_int_gt(written, 0);
    ck_assert_int_lt(written, (int) sizeof(yaml_content));

    // Require a bounded replacement diagnostic instead of the oversized key.
    test_register_file("/config.yaml", yaml_content);
    test_expect_fatal_message(
        "Line 6, Column 9:\nerror details too long to display"
    );

    // Trigger the parser's fatal path under the suite's expected abort.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Verifies undersized tape blobs fail with the exact size diagnostic.
START_TEST(test_parser_rejects_short_tape_before_allocation) {
    // Register an undersized tape blob and require its length diagnostic.
    const char* yaml_content =
        "format-version: 1\nconfigs:\n"
        "  - name: Short Tape\n"
        "    setup:\n"
        "      - action: set\n"
        "        tape: 00\n";

    test_register_file("/config.yaml", yaml_content);
    test_expect_fatal_message("expected 18 chars, got 2");

    // Trigger tape validation under the suite's expected abort.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Verifies oversized tape blobs fail with the exact size diagnostic.
START_TEST(test_parser_rejects_long_tape_before_allocation) {
    // Register an oversized tape blob and require its length diagnostic.
    const char* yaml_content =
        "format-version: 1\nconfigs:\n"
        "  - name: Long Tape\n"
        "    setup:\n"
        "      - action: set\n"
        "        tape: 000000000000000000000000000000\n";

    test_register_file("/config.yaml", yaml_content);
    test_expect_fatal_message("expected 18 chars, got 30");

    // Trigger tape validation under the suite's expected abort.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Verifies embedded newlines in configuration names are rejected.
START_TEST(test_parser_rejects_multiline_config_name) {
    // Register a multiline name and require the single-line diagnostic.
    const char* yaml_content =
        "format-version: 1\nconfigs:\n"
        "  - name: \"First\\ncontinued\"\n"
        "    setup: []\n";

    test_register_file("/config.yaml", yaml_content);
    test_expect_fatal_message("config name must be a single line");

    // Trigger name validation under the suite's expected abort.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Checks shared configuration and FPGA mask values independently of their users.
START_TEST(test_shared_config_constants) {
    ck_assert_int_eq(CONFIG_ENUMERATE, -1);
    ck_assert_uint_eq(CONFIG_TEXT_CAPACITY, 41);
    ck_assert_int_eq(pet_video_ram_mask_1kb, 0);
    ck_assert_int_eq(pet_video_ram_mask_2kb, 1);
    ck_assert_int_eq(pet_video_ram_mask_colourpet, 2);
    ck_assert_int_eq(pet_video_ram_mask_4kb, 3);
}
END_TEST

// Checks 40-byte IDs/names and the existing truncation of a 41st text byte.
START_TEST(test_config_text_capacity_preserves_existing_behavior) {
    // Register a boundary-length ID and name, optionally followed by one more byte.
    const char expected[] = "0123456789012345678901234567890123456789";
    const char* suffix = _i == 0 ? "" : "X";
    char expected_default[CONFIG_TEXT_CAPACITY + 1];
    const int default_length = snprintf(
        expected_default, sizeof(expected_default), "%s%s", expected, suffix);
    ck_assert_int_ge(default_length, 0);
    ck_assert_uint_lt((size_t) default_length, sizeof(expected_default));
    char yaml[TEST_OVERSIZED_YAML_CAPACITY];
    const int written = snprintf(
        yaml, sizeof(yaml),
        "format-version: 1\n"
        "default: '%s%s'\n"
        "configs:\n"
        "  - id: '%s%s'\n"
        "    name: '%s%s'\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 80\n",
        expected, suffix, expected, suffix, expected, suffix);
    ck_assert_int_ge(written, 0);
    ck_assert_uint_lt((size_t) written, sizeof(yaml));
    test_register_file("/config.yaml", yaml);

    // Enumeration captures text without executing the setup action.
    parse_config_file("/config.yaml", &config_sink, CONFIG_ENUMERATE);
    ck_assert_uint_eq(test_ctx.last_config_id_length, strlen(expected));
    ck_assert_uint_eq(test_ctx.last_config_name_length, strlen(expected));
    ck_assert_str_eq(test_ctx.last_config_id, expected);
    ck_assert_str_eq(test_ctx.last_config_name, expected);
    ck_assert_uint_eq(test_ctx.last_default_id_length, (size_t) default_length);
    ck_assert_str_eq(test_ctx.last_default_id, expected_default);
    ck_assert_uint_eq(test_ctx.set_options_count, 0);

    // Selection executes the same action without changing the stored text.
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    ck_assert_uint_eq(test_ctx.set_options_count, 1);
    ck_assert_uint_eq(test_ctx.last_config_id_length, strlen(expected));
    ck_assert_uint_eq(test_ctx.last_config_name_length, strlen(expected));
    ck_assert_str_eq(test_ctx.last_config_id, expected);
    ck_assert_str_eq(test_ctx.last_config_name, expected);
    ck_assert_uint_eq(test_ctx.last_default_id_length, (size_t) default_length);
    ck_assert_str_eq(test_ctx.last_default_id, expected_default);
}
END_TEST

// Verifies the boot catalog preselects the same truncated default ID.
START_TEST(test_menu_default_text_capacity) {
    // Select the second menu entry using a boundary-length default ID before configs.
    const char id[] = "0123456789012345678901234567890123456789";
    const char* suffix = _i == 0 ? "" : "X";
    char yaml[TEST_OVERSIZED_YAML_CAPACITY];
    const int written = snprintf(
        yaml, sizeof(yaml),
        "format-version: 1\n"
        "default: '%s%s'\n"
        "configs:\n"
        "  - id: other\n"
        "    name: Other\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 40\n"
        "  - id: '%s%s'\n"
        "    name: Default\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 80\n",
        id, suffix, id, suffix);
    ck_assert_int_ge(written, 0);
    ck_assert_uint_lt((size_t) written, sizeof(yaml));
    test_register_file("/config.yaml", yaml);

    // Enumerating the dashboard must not execute setup or automatically boot.
    const menu_config_catalog_t catalog = menu_config_enumerate(0, 0, NULL);
    ck_assert_uint_eq(catalog.count, 2);
    ck_assert_int_eq(catalog.default_index, TEST_CONFIG_SECOND);
    ck_assert_uint_eq(test_ctx.set_options_count, 0);
    load_config(&setup_sink, catalog.default_index);
    ck_assert_uint_eq(test_ctx.set_options_count, 1);
    ck_assert_uint_eq(test_ctx.last_columns, pet_display_columns_80);
}
END_TEST

// Rejects late defaults explicitly rather than reparsing to resolve their indices.
START_TEST(test_menu_rejects_default_after_configs) {
    test_register_file("/config.yaml",
        "format-version: 1\nconfigs:\n"
        "  - id: first\n"
        "    name: First\n"
        "    setup: []\n"
        "default: first\n");
    test_expect_fatal_message("/config.yaml: default must appear before configs");
    menu_config_enumerate(0, 0, NULL);
    ck_abort_msg("late default was accepted");
}
END_TEST

static const char* const expected_sd_prefixes[SD_DIR_COUNT] = {
    [SD_DIR_NONE] = "",
    [SD_DIR_ROOT] = "/",
    [SD_DIR_DISK] = "/disk/",
    [SD_DIR_ROM] = "/rom/",
    [SD_DIR_PRG] = "/prg/",
};

// Checks the SD layout independently of the production prefix lookup.
START_TEST(test_sd_dir_prefixes) {
    for (sd_dir_t directory = SD_DIR_NONE;
         directory < SD_DIR_COUNT; directory++) {
        ck_assert_str_eq(sd_dir_prefix(directory), expected_sd_prefixes[directory]);
    }
}
END_TEST

// Checks that every directory retains a complete 255-byte path and its null.
START_TEST(test_sd_make_path_boundary) {
    const char* prefix = expected_sd_prefixes[_i];
    const size_t prefix_length = strlen(prefix);
    char name[SD_PATH_MAX];
    const size_t length = SD_PATH_MAX - 1 - prefix_length;
    memset(name, 'a', length);
    if (_i == SD_DIR_NONE) name[0] = '/';
    name[length] = '\0';

    char path[SD_PATH_MAX];
    sd_make_path(path, _i, name);
    ck_assert_uint_eq(strlen(path), 255);
    ck_assert_int_eq(memcmp(path, prefix, prefix_length), 0);
    ck_assert_str_eq(path + prefix_length, name);
}
END_TEST

// Checks the first invalid full path length for every directory prefix.
START_TEST(test_sd_make_path_rejects_overlong_path) {
    const size_t length = SD_PATH_MAX - strlen(expected_sd_prefixes[_i]);
    char name[SD_PATH_MAX + 1];
    memset(name, 'a', length);
    if (_i == SD_DIR_NONE) name[0] = '/';
    name[length] = '\0';
    char path[SD_PATH_MAX];
    test_expect_fatal_message("SD path exceeds 255 characters (got 256)");
    sd_make_path(path, _i, name);
}
END_TEST

// Checks invalid directory categories are diagnosed rather than defaulted.
START_TEST(test_sd_dir_rejects_invalid_category) {
    test_expect_fatal_message("invalid SD directory");
    sd_dir_prefix(_i == 0 ? -1 : SD_DIR_COUNT);
}
END_TEST

// Registers a path at the selected action's limit, optionally one byte too long.
static void register_boundary_path(enum test_path_kind kind, bool oversized,
                                   char* path) {
    const sd_dir_t directory = kind == TEST_PATH_MOUNT
        ? SD_DIR_DISK : SD_DIR_NONE;
    const size_t capacity = SD_PATH_MAX - strlen(sd_dir_prefix(directory));
    const size_t length = capacity - 1 + oversized;
    memset(path, 'a', length);
    path[length] = '\0';
    if (kind != TEST_PATH_MOUNT) path[0] = '/';

    const char* format = NULL;
    switch (kind) {
        case TEST_PATH_LOAD:
            format = "format-version: 1\nconfigs:\n"
                     "  - name: Boundary\n"
                     "    setup:\n"
                     "      - action: load\n"
                     "        files:\n"
                     "          - file: '%s'\n"
                     "            address: 0xC000\n";
            break;
        case TEST_PATH_MOUNT:
            format = "format-version: 1\nconfigs:\n"
                     "  - name: Boundary\n"
                     "    setup:\n"
                     "      - action: mount\n"
                     "        file: '%s'\n";
            break;
        default:
            ck_abort_msg("invalid boundary path kind");
    }
    char yaml[TEST_OVERSIZED_YAML_CAPACITY];
    const int written = snprintf(yaml, sizeof(yaml), format, path);
    ck_assert_int_ge(written, 0);
    ck_assert_uint_lt((size_t) written, sizeof(yaml));
    test_register_file("/config.yaml", yaml);
}

// Verifies every path-bearing action retains the complete maximum-length path.
START_TEST(test_parse_maximum_sd_path) {
    char path[SD_PATH_MAX];
    register_boundary_path(_i, false, path);
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
    switch (_i) {
        case TEST_PATH_LOAD: ck_assert_str_eq(test_ctx.last_load_file, path); break;
        case TEST_PATH_MOUNT: ck_assert_str_eq(test_ctx.last_mount_file, path); break;
        default: ck_abort_msg("invalid boundary path kind");
    }
}
END_TEST

// Verifies overlong paths produce a diagnostic rather than a truncated callback.
START_TEST(test_parser_rejects_overlong_sd_path) {
    char path[SD_PATH_MAX + 1];
    register_boundary_path(_i, true, path);
    test_expect_fatal_message("SD path exceeds");
    parse_config_file("/config.yaml", &config_sink, TEST_CONFIG_FIRST);
}
END_TEST

// Verifies fixture storage and SD reads retain the terminating byte at the limit.
START_TEST(test_mock_sd_path_boundary) {
    ck_assert_uint_eq(SD_PATH_MAX, 256);
    vet_path_length(0);
    vet_path_length(SD_PATH_MAX - 1);
    char path[SD_PATH_MAX];
    memset(path, 'a', sizeof(path) - 1);
    path[0] = '/';
    path[sizeof(path) - 1] = '\0';
    test_register_file(path, "boundary");
    FILE* file = sd_open(path, "r");
    ck_assert_ptr_nonnull(file);
    char content[sizeof("boundary")] = { 0 };
    ck_assert_uint_eq(fread(content, 1, sizeof(content) - 1, file), sizeof(content) - 1);
    ck_assert_str_eq(content, "boundary");
    fclose(file);
}
END_TEST

// Verifies host SD reads and fixture registration reject overlong paths.
START_TEST(test_mock_sd_rejects_overlong_path) {
    char path[SD_PATH_MAX + 1];
    memset(path, 'a', SD_PATH_MAX);
    path[0] = '/';
    path[SD_PATH_MAX] = '\0';
    test_expect_fatal_message("SD path exceeds");
    if (_i == 0) sd_open(path, "r");
    else test_register_file(path, "overlong");
}
END_TEST

// Verifies the shared helper rejects the first invalid and largest byte lengths.
START_TEST(test_vet_path_length_rejects_overlong_path) {
    test_expect_fatal_message("SD path exceeds 255 characters");
    vet_path_length(_i == 0 ? SD_PATH_MAX : SIZE_MAX);
}
END_TEST

static void expect_mount_failure_after_settings(
    void* context, uint32_t source, uint32_t destination, uint32_t length) {
    loader_actions_t* const actions = context;
    loader_copy(context, source, destination, length);
    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_uint_eq(actions->options, 1);
    ck_assert_uint_eq(actions->copies, 1);
    test_expect_fatal_message("configured disk could not mount");
}

/** A loader failure follows completed option and copy actions without menu policy. */
START_TEST(test_configuration_mount_failure_is_fatal_after_settings) {
    mount_loader_image(0, diskimage_type_d64, "old.d64");
    mount_loader_image(2, diskimage_type_d80, "next.d80");
    loader_actions_t actions = {0};
    system_state_t state = {0};
    const setup_sink_t sink = {
        .context = &actions,
        .on_copy = expect_mount_failure_after_settings,
        .on_set_options = loader_options,
        .on_mount = loader_mount,
        .system_state = &state,
    };
    test_register_file("/config.yaml",
        "format-version: 1\nconfigs:\n"
        "  - id: invalid\n"
        "    name: Invalid\n"
        "    setup:\n"
        "      - action: set\n"
        "        columns: 80\n"
        "      - action: copy\n"
        "        source: 4096\n"
        "        destination: 8192\n"
        "        length: 256\n"
        "      - action: mount\n"
        "        device: 8\n"
        "        drive: 0\n"
        "        file: old.d64\n"
        "      - action: mount\n"
        "        device: 8\n"
        "        drive: 1\n"
        "        file: missing.d64\n");
    test_expect_fatal_message("configuration setup actions did not finish");
    set_cpu(CPU_READY);
    load_config(&sink, 0);
    ck_abort_msg("invalid configuration returned instead of reporting a fatal error");
}
END_TEST

/** Configuration mounts apply normal partner-ejection policy to existing media. */
START_TEST(test_configuration_mounts_eject_incompatible_partner) {
    mount_loader_image(0, diskimage_type_d64, "old.d64");
    mount_loader_image(1, diskimage_type_d64, "old-partner.d64");
    register_loader_image(diskimage_type_d80, "system.d80");
    register_loader_image(diskimage_type_d80, "languages.d80");
    loader_actions_t actions = {0};
    system_state_t state = {0};
    const setup_sink_t sink = {
        .context = &actions,
        .on_copy = loader_copy,
        .on_set_options = loader_options,
        .on_mount = loader_mount,
        .system_state = &state,
    };
    char yaml[768];
    const int length = snprintf(yaml, sizeof(yaml),
        "format-version: 1\nconfigs:\n"
        "  - name: replace\n"
        "    setup:\n"
        "      - action: copy\n"
        "        source: 4096\n"
        "        destination: 8192\n"
        "        length: 256\n"
        "      - action: mount\n"
        "        device: 8\n"
        "        drive: 0\n"
        "        file: system.d80\n"
        "      - action: mount\n"
        "        device: 8\n"
        "        drive: 1\n"
        "        file: languages.d80\n"
        "      - action: set\n"
        "        columns: 80\n");
    ck_assert_int_gt(length, 0);
    ck_assert_uint_lt((size_t)length, sizeof(yaml));
    test_register_file("/config.yaml", yaml);
    set_cpu(CPU_READY);
    load_config(&sink, 0);

    ck_assert_int_eq(get_cpu(), CPU_HALT);
    ck_assert_uint_eq(actions.copies, 1);
    ck_assert_uint_eq(actions.options, 1);
    ck_assert_uint_eq(actions.mounts, 2);
    ck_assert_str_eq(ieee_drive_filename(0), "system.d80");
    ck_assert_str_eq(ieee_drive_filename(1), "languages.d80");
}
END_TEST

/** A loader retains existing media when its selected setup has no mounts. */
START_TEST(test_configuration_without_mount_actions_retains_disks) {
    mount_loader_image(0, diskimage_type_d64, "live.d64");
    mount_loader_image(1, diskimage_type_d64, "partner.d64");
    loader_actions_t actions = {0};
    system_state_t state = {0};
    const setup_sink_t sink = {
        .context = &actions,
        .on_set_options = loader_options,
        .on_mount = loader_mount,
        .system_state = &state,
    };
    test_register_file("/config.yaml",
        "format-version: 1\nconfigs:\n  - name: selected\n    setup:\n"
        "      - action: set\n        columns: 40\n");

    load_config(&sink, 0);

    ck_assert_uint_eq(actions.mounts, 0);
    ck_assert_str_eq(ieee_drive_filename(0), "live.d64");
    ck_assert_str_eq(ieee_drive_filename(1), "partner.d64");
}
END_TEST

/** A host without mount callbacks also retains previously mounted media. */
START_TEST(test_configuration_without_mount_callback_retains_disks) {
    mount_loader_image(0, diskimage_type_d64, "live.d64");
    const setup_sink_t sink = {
        .context = &test_ctx,
        .on_set_options = test_on_set_options,
        .system_state = &system_state,
    };
    test_register_file("/config.yaml",
        "format-version: 1\nconfigs:\n  - name: selected\n    setup:\n"
        "      - action: set\n        columns: 40\n");

    load_config(&sink, 0);

    ck_assert_str_eq(ieee_drive_filename(0), "live.d64");
}
END_TEST

// Builds the successful parsing and shipped-configuration test suite.
Suite *config_parser_suite(void) {
    // Create an isolated fixture-backed case for successful parses.
    Suite *s;
    TCase *tc_core;

    s = suite_create("config_parser");
    tc_core = tcase_create("Core");

    tcase_add_checked_fixture(tc_core, setup, teardown);
    tcase_add_test(tc_core, test_shared_config_constants);
    tcase_add_loop_test(tc_core, test_config_text_capacity_preserves_existing_behavior, 0, 2);
    tcase_add_loop_test(tc_core, test_menu_default_text_capacity, 0, 2);
    tcase_add_loop_test(tc_core, test_parse_maximum_sd_path, 0, TEST_PATH_KIND_COUNT);
    tcase_add_test(tc_core, test_mock_sd_path_boundary);
    tcase_add_test(tc_core, test_sd_dir_prefixes);
    tcase_add_loop_test(tc_core, test_sd_make_path_boundary, 0, SD_DIR_COUNT);
    
    // Register action, selection, conditional, and shipped-config coverage.
    tcase_add_test(tc_core, test_parse_minimal_config);
    tcase_add_test(tc_core, test_alias_readers_restore_selected_actions);
    tcase_add_test(tc_core, test_catalog_multiple_pages);
    tcase_add_test(tc_core, test_parse_load_action);
    tcase_add_test(tc_core, test_parse_mount_action);
    tcase_add_test(tc_core, test_parse_mount_action_defaults);
    tcase_add_test(tc_core, test_parse_patch_action);
    tcase_add_test(tc_core, test_parse_copy_action);
    tcase_add_test(tc_core, test_parse_set_action);
    tcase_add_test(tc_core, test_parse_set_video_ram_1kb);
    tcase_add_test(tc_core, test_parse_set_video_ram_2kb);
    tcase_add_test(tc_core, test_parse_set_video_ram_3kb);
    tcase_add_test(tc_core, test_parse_set_video_ram_4kb);
    tcase_add_test(tc_core, test_parse_set_columns_and_video_ram);
    tcase_add_test(tc_core, test_parse_fix_checksum_action);
    tcase_add_test(tc_core, test_parse_multiple_configs_select_second);
    tcase_add_test(tc_core, test_parse_conditional_graphics);
    tcase_add_test(tc_core, test_parse_conditional_business);
    tcase_add_test(tc_core, test_parse_multiple_load_files);
    tcase_add_test(tc_core, test_enumerate_all_configs);
    tcase_add_test(tc_core, test_validate_sdcard_config_yaml);
    tcase_add_test(tc_core, test_parse_set_jiffy_source);
    tcase_add_test(tc_core, test_parse_set_tape);
    tcase_add_test(tc_core, test_parse_default_config);
    tcase_add_test(tc_core, test_parse_default_after_configs);
    tcase_add_test(tc_core, test_parse_no_default);
    tcase_add_test(tc_core, test_validate_sdcard_config_yaml_default);
    tcase_add_test(tc_core, test_parse_format_version_after_comment);

    TCase* const loader = tcase_create("loader policy");
    tcase_add_checked_fixture(loader, configuration_loader_setup, configuration_loader_teardown);
    tcase_add_test(loader, test_configuration_mounts_eject_incompatible_partner);
    tcase_add_test(loader, test_configuration_without_mount_actions_retains_disks);
    tcase_add_test(loader, test_configuration_without_mount_callback_retains_disks);
    suite_add_tcase(s, loader);
    
    suite_add_tcase(s, tc_core);

    return s;
}

// Builds parser failure tests that must terminate with the expected SIGABRT.
Suite *config_parser_fatal_suite(void) {
    // Isolate fixtures before exercising fatal parser paths.
    Suite* s = suite_create("config_parser-fatal");
    TCase* tc = tcase_create("Core");

    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_loop_test_raise_signal(tc, test_parser_rejects_overlong_sd_path,
                                    SIGABRT, 0, TEST_PATH_KIND_COUNT);
    tcase_add_loop_test_raise_signal(tc, test_mock_sd_rejects_overlong_path,
                                    SIGABRT, 0, 2);
    tcase_add_loop_test_raise_signal(tc, test_vet_path_length_rejects_overlong_path,
                                    SIGABRT, 0, 2);
    tcase_add_loop_test_raise_signal(tc, test_sd_make_path_rejects_overlong_path,
                                    SIGABRT, 0, SD_DIR_COUNT);
    tcase_add_loop_test_raise_signal(tc, test_sd_dir_rejects_invalid_category,
                                    SIGABRT, 0, 2);
    // Require every invalid fixture to emit its diagnostic and abort.
    tcase_add_test_raise_signal(tc, test_menu_rejects_default_after_configs, SIGABRT);
    tcase_add_test_raise_signal(tc, test_parser_error_reports_semantic_location, SIGABRT);
    tcase_add_test_raise_signal(tc, test_parser_error_reports_yaml_problem, SIGABRT);
    tcase_add_test_raise_signal(tc, test_parser_error_replaces_oversized_message, SIGABRT);
    tcase_add_test_raise_signal(tc, test_parser_rejects_short_tape_before_allocation, SIGABRT);
    tcase_add_test_raise_signal(tc, test_parser_rejects_long_tape_before_allocation, SIGABRT);
    tcase_add_test_raise_signal(tc, test_parser_rejects_multiline_config_name, SIGABRT);
    tcase_add_test_raise_signal(tc, test_parser_rejects_missing_format_version, SIGABRT);
    tcase_add_test_raise_signal(tc, test_parser_rejects_late_format_version, SIGABRT);
    tcase_add_test_raise_signal(tc, test_parser_rejects_unknown_format_version, SIGABRT);
    tcase_add_test_raise_signal(tc, test_parser_rejects_invalid_jiffy, SIGABRT);
    TCase* const loader = tcase_create("loader failure");
    tcase_add_checked_fixture(loader, configuration_loader_setup, configuration_loader_teardown);
    tcase_add_test_raise_signal(loader,
        test_configuration_mount_failure_is_fatal_after_settings, SIGABRT);
    suite_add_tcase(s, loader);
    suite_add_tcase(s, tc);

    return s;
}
