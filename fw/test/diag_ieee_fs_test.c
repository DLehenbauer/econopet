// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include <check.h>
#include <errno.h>
#include <sys/stat.h>

#include "blockdevice/heap.h"
#include "filesystem/fat.h"

#include "breakpoint.h"
#include "cpu.h"
#include "diag/diag.h"
#include "diag/ieee.h"
#include "driver.h"
#include "ieee/diskimage.h"
#include "ieee/diskimage_file.h"
#include "ieee/ieee_drive.h"
#include "menu/menu_browser.h"
#include "pet.h"
#include "sd/sd.h"
#include "sd_diag_mock.h"
#include "system/system.h"

#define IEEE_FS_TEST_CARD_BYTES (4u * 1024u * 1024u)
#define IEEE_FS_SCRATCH_PATH "/test/tmp/ieee-iso.d64"

static blockdevice_t* card;
static filesystem_t* fat;
static bool scan_close_succeeds;
static bool unmount_succeeds;
static bool create_succeeds;
static unsigned reset_calls;
static unsigned unmount_calls;
static unsigned bp_clear_calls;

bool __real_diskimage_create_file(const char* path, diskimage_type_t type);

bool __wrap_diskimage_create_file(const char* const path, const diskimage_type_t type) {
    if (!create_succeeds) {
        return false;
    }
    return __real_diskimage_create_file(path, type);
}

void __wrap_sleep_us(uint64_t us) { (void)us; }
void pet_wait_for_storage_idle(void) {}
void set_cpu(cpu_state_t state) { (void)state; }
cpu_state_t get_cpu(void) { return CPU_HALT; }
int bp_count(void) { return 0; }
const bp_entry_t* bp_get(int index) {
    (void)index;
    ck_abort_msg("unexpected bp_get on empty table");
    return NULL;
}
bool bp_remove(uint16_t addr) {
    (void)addr;
    ck_abort_msg("unexpected bp_remove on empty table");
    return false;
}
void bp_clear_halt(void) { ++bp_clear_calls; }

bool menu_browser_abandon_scan(void) { return scan_close_succeeds; }

void ieee_drive_reset(void) { ++reset_calls; }

bool ieee_drive_unmount_all(void) {
    ++unmount_calls;
    return unmount_succeeds;
}

/* Unused case-execution entry points in this FatFs setup/cleanup fixture. */
const char* diag_table_case_name(const diag_suite_t* suite, size_t index, char* buffer, size_t buffer_size) {
    (void)suite;
    (void)index;
    (void)buffer;
    (void)buffer_size;
    ck_abort_msg("unexpected diag_table_case_name during prepare/cleanup");
    return NULL;
}
void diag_table_run_case(const diag_suite_t* suite, size_t index) {
    (void)suite;
    (void)index;
    ck_abort_msg("unexpected diag_table_run_case during prepare/cleanup");
}
bool physical_cpu_present(void) {
    ck_abort_msg("unexpected physical_cpu_present during prepare/cleanup");
    return false;
}
void set_cpu_type_machine(cpu_type_t cpu, bool superpet_io) {
    (void)cpu;
    (void)superpet_io;
    ck_abort_msg("unexpected set_cpu_type_machine during prepare/cleanup");
}
bp_run_result_t bp_run_to(uint16_t addr, uint64_t timeout_us) {
    (void)addr;
    (void)timeout_us;
    ck_abort_msg("unexpected bp_run_to during prepare/cleanup");
    return (bp_run_result_t){0};
}
bp_run_result_t bp_run_to_polling(uint16_t addr, uint64_t timeout_us, bp_poll_fn on_poll, void* context) {
    (void)addr;
    (void)timeout_us;
    (void)on_poll;
    (void)context;
    ck_abort_msg("unexpected bp_run_to_polling during prepare/cleanup");
    return (bp_run_result_t){0};
}
void spi_write(uint32_t addr, const uint8_t* src, size_t len) {
    (void)addr;
    (void)src;
    (void)len;
    ck_abort_msg("unexpected spi_write during prepare/cleanup");
}
void spi_read(uint32_t addr, size_t len, uint8_t* dst) {
    (void)addr;
    (void)len;
    (void)dst;
    ck_abort_msg("unexpected spi_read during prepare/cleanup");
}
uint8_t spi_read_at(uint32_t addr) {
    (void)addr;
    ck_abort_msg("unexpected spi_read_at during prepare/cleanup");
    return 0;
}
uint8_t spi_write_at(uint32_t addr, uint8_t data) {
    (void)addr;
    (void)data;
    ck_abort_msg("unexpected spi_write_at during prepare/cleanup");
    return 0;
}
uint8_t pet_io_read(uint16_t addr) {
    (void)addr;
    ck_abort_msg("unexpected pet_io_read during prepare/cleanup");
    return 0;
}
void pet_io_write(uint16_t addr, uint8_t data) {
    (void)addr;
    (void)data;
    ck_abort_msg("unexpected pet_io_write during prepare/cleanup");
}
bool ieee_drive_enabled(void) {
    ck_abort_msg("unexpected ieee_drive_enabled during prepare/cleanup");
    return false;
}
dos_media_result_t ieee_drive_mount_scratch(unsigned int slot, const char* path) {
    (void)slot;
    (void)path;
    ck_abort_msg("unexpected ieee_drive_mount_scratch during prepare/cleanup");
    return DOS_MEDIA_IO_ERROR;
}
void ieee_drive_task(void) { ck_abort_msg("unexpected ieee_drive_task during prepare/cleanup"); }
void system_park_ieee_io(void) { ck_abort_msg("unexpected system_park_ieee_io during prepare/cleanup"); }
void system_hot_park_ieee_io(void) { ck_abort_msg("unexpected system_hot_park_ieee_io during prepare/cleanup"); }
void system_sync_parked_via_ddrb(void) { ck_abort_msg("unexpected system_sync_parked_via_ddrb during prepare/cleanup"); }
void system_restore_unmounted_ieee_io(void) {
    ck_abort_msg("unexpected system_restore_unmounted_ieee_io during prepare/cleanup");
}
void diag_refresh(void) { ck_abort_msg("unexpected diag_refresh during prepare/cleanup"); }
void diag_fail(const char* fmt, ...) {
    (void)fmt;
    ck_abort_msg("unexpected diag_fail during prepare/cleanup");
    abort();
}

static bool path_is_file_of_size(const char* const path, const off_t expected_size) {
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode) && info.st_size == expected_size;
}

static bool path_is_absent(const char* const path) {
    struct stat info;
    return stat(path, &info) != 0 && errno == ENOENT;
}

static void setup(void) {
    card = blockdevice_heap_create(IEEE_FS_TEST_CARD_BYTES);
    ck_assert_ptr_nonnull(card);
    fat = filesystem_fat_create();
    ck_assert_ptr_nonnull(fat);
    sd_diag_mock_bind(card, fat);
    ck_assert_int_eq(fat->format(fat, card), 0);
    ck_assert(sd_mount_root());

    ck_assert_int_eq(mkdir("/test", 0777), 0);
    ck_assert_int_eq(mkdir("/test/tmp", 0777), 0);

    FILE* const keep = fopen("/test/drive-test.prg", "wb");
    ck_assert_ptr_nonnull(keep);
    static const uint8_t marker = 0xa5u;
    ck_assert_uint_eq(fwrite(&marker, 1, 1, keep), 1u);
    ck_assert_int_eq(fclose(keep), 0);

    FILE* const stale = fopen("/test/tmp/stale.bin", "wb");
    ck_assert_ptr_nonnull(stale);
    ck_assert_uint_eq(fwrite(&marker, 1, 1, stale), 1u);
    ck_assert_int_eq(fclose(stale), 0);

    scan_close_succeeds = true;
    unmount_succeeds = true;
    create_succeeds = true;
    reset_calls = 0u;
    unmount_calls = 0u;
    bp_clear_calls = 0u;
}

static void teardown(void) {
    const size_t leaked = sd_diag_mock_open_handles();
    sd_diag_mock_cleanup();
    if (fat != NULL) {
        filesystem_fat_free(fat);
        fat = NULL;
    }
    if (card != NULL) {
        blockdevice_heap_free(card);
        card = NULL;
    }
    ck_assert_uint_eq(leaked, 0u);
}

/** Verify prepare purges stale /test/tmp files, creates a zero-filled D64 without resetting user drives, and cleanup removes /test/tmp. */
START_TEST(test_ieee_prepare_and_cleanup_lifecycle_without_drive_reset) {
    char error[DIAG_MESSAGE_MAX] = "";
    ck_assert(diag_plan_ieee.prepare(error, sizeof(error)));
    ck_assert_uint_eq(reset_calls, 0u);
    ck_assert_uint_eq(unmount_calls, 1u);
    ck_assert_uint_eq(bp_clear_calls, 1u);
    ck_assert(path_is_absent("/test/tmp/stale.bin"));
    ck_assert(path_is_file_of_size("/test/drive-test.prg", 1));
    ck_assert(path_is_file_of_size(IEEE_FS_SCRATCH_PATH, DISKIMAGE_D64_SIZE));

    FILE* const d64 = fopen(IEEE_FS_SCRATCH_PATH, "rb");
    ck_assert_ptr_nonnull(d64);
    uint8_t sector[DISKIMAGE_SECTOR_SIZE];
    while (fread(sector, 1, sizeof(sector), d64) == sizeof(sector)) {
        for (size_t i = 0u; i < sizeof(sector); ++i) {
            ck_assert_uint_eq(sector[i], 0x00u);
        }
    }
    ck_assert_int_eq(fclose(d64), 0);

    ck_assert(diag_plan_ieee.cleanup(error, sizeof(error)));
    ck_assert_uint_eq(reset_calls, 1u);
    ck_assert_uint_eq(unmount_calls, 2u);
    ck_assert(path_is_absent("/test/tmp"));
    ck_assert(path_is_file_of_size("/test/drive-test.prg", 1));
}
END_TEST

/** Active user-drive work rejected by ieee_drive_unmount_all() must abort prepare without resetting or purging /test/tmp. */
START_TEST(test_ieee_prepare_preserves_busy_user_drive_without_reset) {
    char error[DIAG_MESSAGE_MAX] = "";
    unmount_succeeds = false;

    ck_assert(!diag_plan_ieee.prepare(error, sizeof(error)));
    ck_assert_ptr_nonnull(strstr(error, "could not unmount existing IEEE disks"));
    ck_assert_uint_eq(reset_calls, 0u);
    ck_assert(path_is_file_of_size("/test/tmp/stale.bin", 1));
}
END_TEST

/** Scan-close and container-create failures surface clear messages, and failed cleanup unmount retains scratch files. */
START_TEST(test_ieee_prepare_and_cleanup_error_paths_retain_mounted_scratch) {
    char error[DIAG_MESSAGE_MAX] = "";
    scan_close_succeeds = false;
    ck_assert(!diag_plan_ieee.prepare(error, sizeof(error)));
    ck_assert_ptr_nonnull(strstr(error, "could not close the active disk scan"));
    ck_assert_uint_eq(unmount_calls, 0u);

    scan_close_succeeds = true;
    create_succeeds = false;
    ck_assert(!diag_plan_ieee.prepare(error, sizeof(error)));
    ck_assert_ptr_nonnull(strstr(error, "failed to create"));

    create_succeeds = true;
    ck_assert(diag_plan_ieee.prepare(error, sizeof(error)));
    ck_assert_uint_eq(reset_calls, 0u);
    unmount_succeeds = false;
    ck_assert(!diag_plan_ieee.cleanup(error, sizeof(error)));
    ck_assert_ptr_nonnull(strstr(error, "scratch files were retained"));
    ck_assert_uint_eq(reset_calls, 1u);
    ck_assert(path_is_file_of_size(IEEE_FS_SCRATCH_PATH, DISKIMAGE_D64_SIZE));
}
END_TEST

int main(void) {
    Suite* const suite = suite_create("diag_ieee_fs");
    TCase* const tc = tcase_create("fatfs");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, test_ieee_prepare_and_cleanup_lifecycle_without_drive_reset);
    tcase_add_test(tc, test_ieee_prepare_preserves_busy_user_drive_without_reset);
    tcase_add_test(tc, test_ieee_prepare_and_cleanup_error_paths_retain_mounted_scratch);
    suite_add_tcase(suite, tc);

    SRunner* const runner = srunner_create(suite);
    srunner_run_all(runner, CK_VERBOSE);
    const int failed = srunner_ntests_failed(runner);
    srunner_free(runner);
    return failed == 0 ? 0 : 1;
}
