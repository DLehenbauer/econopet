cmake_minimum_required(VERSION 3.13)

project("firmware"
    VERSION 0.3.0
    LANGUAGES C CXX ASM)
add_compile_options(-Wall -Wextra -Wnull-dereference)

# Include ROM header generation function
include(${FW_DIR}/cmake/AddRomHeader.cmake)
include(${FW_DIR}/cmake/Add6502BlobHeader.cmake)

# Include version header generation function
include(${FW_DIR}/cmake/AddVersionHeader.cmake)

# Include external projects
set(FW_EXTERNAL_DIR ${FW_DIR}/external)

add_subdirectory(
    ${FW_EXTERNAL_DIR}/PicoDVI/software/libdvi
    ${CMAKE_BINARY_DIR}/libdvi)

add_subdirectory(
    ${FW_EXTERNAL_DIR}/pico-vfs
    ${CMAKE_BINARY_DIR}/pico-vfs)

# Temporarily disable BUILD_TESTING for libyaml
set(BUILD_TESTING OFF CACHE BOOL "Disable testing for libyaml" FORCE)
add_subdirectory(
    ${FW_EXTERNAL_DIR}/libyaml
    ${CMAKE_BINARY_DIR}/libyaml)
# Restore BUILD_TESTING to its original value
set(BUILD_TESTING ON CACHE BOOL "Enable testing for the rest of the project" FORCE)

# Include source files
set(FW_SRC_DIR ${FW_DIR}/src)
get_filename_component(PRGS_DIR "${FW_DIR}/../prgs" ABSOLUTE)

# 'picotool' requires that the executable name ends with '.elf' extension
set(FW_EXECUTABLE_NAME "${PROJECT_NAME}.elf")

add_executable(${FW_EXECUTABLE_NAME}
    ${FW_SRC_DIR}/breakpoint.c
    ${FW_SRC_DIR}/cbm/filename.c
    ${FW_SRC_DIR}/cbm/petscii.c
    ${FW_SRC_DIR}/cpu.c
    ${FW_SRC_DIR}/display/char_encoding.c
    ${FW_SRC_DIR}/driver.c
    ${FW_SRC_DIR}/driver_io.c
    ${FW_SRC_DIR}/driver_sync.c
    ${FW_SRC_DIR}/fatal.c
    ${FW_SRC_DIR}/fpga_image.c
    ${FW_SRC_DIR}/global.c
    ${FW_SRC_DIR}/input/input.c
    ${FW_SRC_DIR}/input/input_actions.c
    ${FW_SRC_DIR}/input/input_controls.c
    ${FW_SRC_DIR}/input/input_routing.c
    ${FW_SRC_DIR}/input/input_uart.c
    ${FW_SRC_DIR}/input/pet_keyboard.c
    ${FW_SRC_DIR}/input/keyboard_core.c
    ${FW_SRC_DIR}/main.c
    ${FW_SRC_DIR}/reset.c
    ${FW_SRC_DIR}/menu/menu.c
    ${FW_SRC_DIR}/menu/menu_browser.c
    ${FW_SRC_DIR}/menu/menu_config.c
    ${FW_SRC_DIR}/menu/menu_ui.c
    ${FW_SRC_DIR}/display/display.c
    ${FW_SRC_DIR}/display/window.c
    ${FW_SRC_DIR}/system/state.c
    ${FW_SRC_DIR}/system/system.c
    ${FW_SRC_DIR}/tape.c
    ${FW_SRC_DIR}/ieee/diskimage.c
    ${FW_SRC_DIR}/ieee/diskimage_file.c
    ${FW_SRC_DIR}/ieee/dos_media.c
    ${FW_SRC_DIR}/ieee/dos_addfil.c
    ${FW_SRC_DIR}/ieee/dos_addrel.c
    ${FW_SRC_DIR}/ieee/dos_begin.c
    ${FW_SRC_DIR}/ieee/dos_block.c
    ${FW_SRC_DIR}/ieee/dos_close.c
    ${FW_SRC_DIR}/ieee/dos_controller.c
    ${FW_SRC_DIR}/ieee/dos_copyall.c
    ${FW_SRC_DIR}/ieee/dos_copysetup.c
    ${FW_SRC_DIR}/ieee/dos_dskint.c
    ${FW_SRC_DIR}/ieee/dos_duplct.c
    ${FW_SRC_DIR}/ieee/dos_erproc.c
    ${FW_SRC_DIR}/ieee/dos_fndrel.c
    ${FW_SRC_DIR}/ieee/dos_frets.c
    ${FW_SRC_DIR}/ieee/dos_getact.c
    ${FW_SRC_DIR}/ieee/dos_host.c
    ${FW_SRC_DIR}/ieee/dos_idle.c
    ${FW_SRC_DIR}/ieee/dos_ieee.c
    ${FW_SRC_DIR}/ieee/dos_jobs.c
    ${FW_SRC_DIR}/ieee/dos_lookup.c
    ${FW_SRC_DIR}/ieee/dos_lstdir.c
    ${FW_SRC_DIR}/ieee/dos_map.c
    ${FW_SRC_DIR}/ieee/dos_new.c
    ${FW_SRC_DIR}/ieee/dos_newss.c
    ${FW_SRC_DIR}/ieee/dos_nulbuf.c
    ${FW_SRC_DIR}/ieee/dos_opchnl.c
    ${FW_SRC_DIR}/ieee/dos_open.c
    ${FW_SRC_DIR}/ieee/dos_parsex.c
    ${FW_SRC_DIR}/ieee/dos_ramvar.c
    ${FW_SRC_DIR}/ieee/dos_record.c
    ${FW_SRC_DIR}/ieee/dos_rel1.c
    ${FW_SRC_DIR}/ieee/dos_rel2.c
    ${FW_SRC_DIR}/ieee/dos_rel3.c
    ${FW_SRC_DIR}/ieee/dos_rel4.c
    ${FW_SRC_DIR}/ieee/dos_rename.c
    ${FW_SRC_DIR}/ieee/dos_romtbl.c
    ${FW_SRC_DIR}/ieee/dos_schedule.c
    ${FW_SRC_DIR}/ieee/dos_scrtch.c
    ${FW_SRC_DIR}/ieee/dos_setdrv.c
    ${FW_SRC_DIR}/ieee/dos_ssend.c
    ${FW_SRC_DIR}/ieee/dos_sstest.c
    ${FW_SRC_DIR}/ieee/dos_ssutil.c
    ${FW_SRC_DIR}/ieee/dos_system.c
    ${FW_SRC_DIR}/ieee/dos_trnsfr.c
    ${FW_SRC_DIR}/ieee/dos_tst2.c
    ${FW_SRC_DIR}/ieee/dos_tst3.c
    ${FW_SRC_DIR}/ieee/dos_tst4.c
    ${FW_SRC_DIR}/ieee/dos_tstflg.c
    ${FW_SRC_DIR}/ieee/dos_tstfnd.c
    ${FW_SRC_DIR}/ieee/dos_tsutil.c
    ${FW_SRC_DIR}/ieee/dos_vector.c
    ${FW_SRC_DIR}/ieee/dos_verdir.c
    ${FW_SRC_DIR}/ieee/ieee_drive.c
    ${FW_SRC_DIR}/tape_dir.c
    ${FW_SRC_DIR}/input/term_inject.c
    ${FW_SRC_DIR}/pet.c
    ${FW_SRC_DIR}/roms/roms.c
    ${FW_SRC_DIR}/roms/checksum.c
    ${FW_SRC_DIR}/sd/sd.c
    ${FW_SRC_DIR}/sd/activity.c
    ${FW_SRC_DIR}/sd/path.c
    ${FW_SRC_DIR}/sd/resolve.c
    ${FW_SRC_DIR}/config/config.c
    ${FW_SRC_DIR}/diag/diag.c
    ${FW_SRC_DIR}/diag/drive.c
    ${FW_SRC_DIR}/diag/ieee.c
    ${FW_SRC_DIR}/diag/mem.c
    ${FW_SRC_DIR}/diag/scratch.c
    ${FW_SRC_DIR}/diag/sd.c
    ${FW_SRC_DIR}/diag/sd_confirm.c
    ${FW_SRC_DIR}/diag/runner.c
    ${FW_SRC_DIR}/diag/target.c
    ${FW_SRC_DIR}/diag/log/log.c
    ${FW_SRC_DIR}/ui/cli.c
    ${FW_SRC_DIR}/ui/console.c
    ${FW_SRC_DIR}/ui/tui.c
    ${FW_SRC_DIR}/usb/hid_app.c
    ${FW_SRC_DIR}/usb/keyboard.c
    ${FW_SRC_DIR}/usb/keymap.c
    ${FW_SRC_DIR}/usb/keyscan.c
    ${FW_SRC_DIR}/usb/keystate.c
    ${FW_SRC_DIR}/usb/msc_app.c
    ${FW_SRC_DIR}/usb/usb.c
    ${FW_SRC_DIR}/display/dvi/dvi.c
    ${FW_SRC_DIR}/display/dvi/tmds_encode.c
    ${FW_SRC_DIR}/display/dvi/tmds_encode.S
)

# Use the SD bootloader's stage-2 exit so SWD sector programming restores the
# stub that enters the installed stage-3 bootloader on reset.
set(BOOTLOADER_DIR "${FW_EXTERNAL_DIR}/pico-sdcard-bootloader")
if(NOT EXISTS "${BOOTLOADER_DIR}/src/boot2/boot2_helpers/exit_from_boot2.S")
    message(FATAL_ERROR "Initialize the pico-sdcard-bootloader submodule before building firmware")
endif()
pico_clone_default_boot_stage2(econopet_boot_stage2)
target_include_directories(econopet_boot_stage2 BEFORE PRIVATE "${BOOTLOADER_DIR}/src/boot2")
target_compile_definitions(econopet_boot_stage2 PRIVATE
    PICO_FLASH_SIZE_BYTES=${ECONOPET_FLASH_SIZE_BYTES}
    BOOTLOADER_SIZE=${ECONOPET_BOOTLOADER_SIZE_BYTES})
pico_set_boot_stage2(${FW_EXECUTABLE_NAME} econopet_boot_stage2)

# On early EconoPET 40/8096 Rev. A boards, xosc requires a little extra time to stabilize
# due to AMS1117-3.3 output-capacitor compensation not being implemented as intended.
# (See https://github.com/DLehenbauer/econopet/issues/4)
#
# On tested sample (45240-60), 8ms was intermittent and 16ms was reliable.
# 64ms provides a large tolerance. (Maximum startup delay is 174 ms)
target_compile_definitions(${FW_EXECUTABLE_NAME} PUBLIC PICO_XOSC_STARTUP_DELAY_MULTIPLIER=64)

# Have the SDK install an MPU guard at each core's stack bottom.
target_compile_definitions(${FW_EXECUTABLE_NAME} PRIVATE PICO_USE_STACK_GUARDS=1)

# Reserve all SCRATCH_Y for nested config/FatFs calls and interrupt headroom.
# Core 1's DVI stack remains in the separate SCRATCH_X bank.
target_compile_definitions(${FW_EXECUTABLE_NAME} PRIVATE PICO_STACK_SIZE=0x1000)

# The W25Q128JV has 16 MiB of storage (65,536 programmable pages of 256 bytes each).
target_compile_definitions(${FW_EXECUTABLE_NAME} PUBLIC PICO_FLASH_SIZE_BYTES=${ECONOPET_FLASH_SIZE_BYTES})
target_compile_definitions(${FW_EXECUTABLE_NAME} PRIVATE
    ECONOPET_FPGA_ADDRESS=${ECONOPET_FPGA_ADDRESS}
    ECONOPET_FPGA_SIZE_BYTES=${ECONOPET_FPGA_SIZE_BYTES})

# Not required for RP2040B2 silicon and conflicts with use of GPIO15 (FPGA_CLK)
# (See https://datasheets.raspberrypi.com/rp2040/rp2040-datasheet.pdf#errata-e5)
#target_compile_definitions(${FW_EXECUTABLE_NAME} PRIVATE PICO_RP2040_USB_DEVICE_ENUMERATION_FIX=1)

# Expose tusb_config.h to TinyUSB and shared target diagnostic headers
target_include_directories(${FW_EXECUTABLE_NAME} PUBLIC ${FW_SRC_DIR})
target_include_directories(${FW_EXECUTABLE_NAME} PRIVATE "${PRGS_DIR}" "${PRGS_DIR}/include")

target_precompile_headers(${FW_EXECUTABLE_NAME} PRIVATE ${FW_SRC_DIR}/pch.h)

# Configure PicoDVI library.  Setting DVI_VERTICAL_REPEAT=2 halves the vertical resolution to
# 240p by displaying each scanline twice, which buys us more time to prepare each frame.
#
# We increase DVI_N_TMDS_BUFFERS from the default of 3 to 4.  One buffer is permanently reserved
# for a precalculated blank scanline (see 'blank_tmdsbuf' in dvi.c), used for non-visible regions
# and margins. This leaves 3 buffers in the free queue for active video scanlines.
target_compile_definitions(${FW_EXECUTABLE_NAME} PRIVATE
    DVI_VERTICAL_REPEAT=2
    DVI_N_TMDS_BUFFERS=4)

# pull in common dependencies
target_link_libraries(${FW_EXECUTABLE_NAME} PUBLIC
    hardware_dma
    hardware_pio
    hardware_pwm
    hardware_spi
    libdvi
    pico_multicore
    pico_stdlib
    pico_util
    tinyusb_host
    tinyusb_board

    # libyaml
    yaml

    # pico-vfs
    blockdevice_flash
    blockdevice_heap
    blockdevice_loopback
    blockdevice_sd
    filesystem_fat
    filesystem_littlefs
    filesystem_vfs
)

# We have a lot in SRAM4 (particularly TMDS LUT) but don't need much stack on
# core 1. Probably even 256 bytes would be fine.
target_compile_definitions(${FW_EXECUTABLE_NAME} PRIVATE PICO_CORE1_STACK_SIZE=0x200)

# Add include directories for external libraries
include_directories(
    "${FW_EXTERNAL_DIR}/libyaml/include"
    "${FW_EXTERNAL_DIR}/PicoDVI/software/include")

pico_enable_filesystem(${FW_EXECUTABLE_NAME})

# Generate ROM headers from binary files
# These are generated in the build directory and only updated if content changes
add_rom_header(${FW_EXECUTABLE_NAME}
    ${ECONOPET_ROMS_DIR}/characters-2.901447-10.bin
    ${CMAKE_CURRENT_BINARY_DIR}/roms/901447_10.h
)

add_rom_header(${FW_EXECUTABLE_NAME}
    ${ECONOPET_ROM_BIN_DIR}/menu.rom
    ${CMAKE_CURRENT_BINARY_DIR}/roms/menu_rom.h
)

# Embed the built-in USB keyboard map in firmware flash.
add_rom_header(${FW_EXECUTABLE_NAME}
    ${FW_SRC_DIR}/usb/us.ukm
    ${CMAKE_CURRENT_BINARY_DIR}/usb/us_keymap.h
)

# Compile and embed the CC65 C 6502 SRAM helper for 'test ieee'.
add_6502_blob_header(${FW_EXECUTABLE_NAME}
    ${FW_SRC_DIR}/diag/ieee_worker.c
    ${FW_SRC_DIR}/diag/ieee_worker_entry.s
    ${FW_SRC_DIR}/diag/ieee_worker.cfg
    ${CMAKE_CURRENT_BINARY_DIR}/diag/ieee_worker_blob.h
)

# Generate version header in build directory
add_version_header(${FW_EXECUTABLE_NAME})

# Add build directory to include path for generated ROM headers
target_include_directories(${FW_EXECUTABLE_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

# create map/bin/hex/uf2 file etc.
pico_add_extra_outputs(${FW_EXECUTABLE_NAME})
