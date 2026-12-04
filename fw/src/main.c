// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"

#include "breakpoint.h"
#include "cpu.h"
#include "diag/log/log.h"
#include "diag/mem.h"
#include "display/display.h"
#include "display/dvi/dvi.h"
#include "driver.h"
#include "fatal.h"
#include "fpga_image.h"
#include "global.h"
#include "hw.h"
#include "ieee/ieee_drive.h"
#include "input/input.h"
#include "menu/menu.h"
#include "pet.h"
#include "sd/sd.h"
#include "system/state.h"
#include "system/system.h"
#include "ui/cli.h"
#include "usb/usb.h"

void measure_freqs(uint fpga_div) {
    uint32_t f_pll_sys = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_PLL_SYS_CLKSRC_PRIMARY);
    uint32_t f_pll_usb = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_PLL_USB_CLKSRC_PRIMARY);
    uint32_t f_rosc = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_ROSC_CLKSRC);
    uint32_t f_clk_sys = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_SYS);
    uint32_t f_clk_peri = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_PERI);
    uint32_t f_clk_usb = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_USB);
    uint32_t f_clk_adc = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_ADC);
    uint32_t f_clk_rtc = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_RTC);

    log_debug("clk: pll_sys=%lu pll_usb=%lu rosc=%lu kHz", f_pll_sys, f_pll_usb, f_rosc);
    log_debug("clk: sys=%lu peri=%lu usb=%lu kHz", f_clk_sys, f_clk_peri, f_clk_usb);
    log_debug("clk: adc=%lu rtc=%lu fpga=%lu kHz", f_clk_adc, f_clk_rtc, f_clk_sys / fpga_div);
}

void fpga_write_zeros(size_t count) {
    assert(count <= TEMP_BUFFER_SIZE);
    
    uint8_t* temp_buffer = acquire_temp_buffer();
    memset(temp_buffer, 0, count);
    spi_write_blocking(FPGA_SPI_INSTANCE, temp_buffer, count);
    release_temp_buffer(&temp_buffer);
}

// Called by 'fpga_image_stream' to send the given chunk to the FPGA during configuration.
static bool fpga_write_image_chunk(const uint8_t* data, size_t length, void* context) {
    (void)context;
    return spi_write_blocking(FPGA_SPI_INSTANCE, data, length) == (int)length;
}

// An MCU reset stops the PWM clock source while the JTAG-configured FPGA
// remains programmed. Allow 10 ms for its PLL to relock before SPI access
// (measured lock time is approximately 3 ms).
#define FPGA_PLL_LOCK_WAIT_MS 10

void fpga_init() {
    gpio_init(FPGA_CRESET_GP);

    // Setup 270 MHz system clock
	vreg_set_voltage(VREG_VOLTAGE_1_20);
	sleep_ms(10);
 	set_sys_clock_khz(270000, true);

    // Use PWM to generate 18 MHz clock for FPGA PLL input:
    //     270 MHz / 15 = 18 MHz
    const uint16_t fpga_div = 15;

    const uint slice = pwm_gpio_to_slice_num(FPGA_CLK_GP);
    const uint channel = pwm_gpio_to_channel(FPGA_CLK_GP);
    pwm_config config = pwm_get_default_config();
    pwm_config_set_wrap(&config, fpga_div - 1);
    pwm_init(slice, &config, /* start: */ true);
    pwm_set_chan_level(slice, channel, 2);
    gpio_set_drive_strength(FPGA_CLK_GP, GPIO_DRIVE_STRENGTH_2MA);
    gpio_set_function(FPGA_CLK_GP, GPIO_FUNC_PWM);

    // Setting 'sys_clk' causes 'peri_clk' to revert to 48 MHz.  (Re)initialize UART.
    //
    // See: https://github.com/Bodmer/TFT_eSPI/discussions/2432
    // See: https://github.com/raspberrypi/pico-examples/blob/master/clocks/hello_48MHz/hello_48MHz.c
    stdio_init_all();
    printf("\e[2J");

    log_debug("FLASH_SIZE=0x%08x XOSC_DELAY=%d", PICO_FLASH_SIZE_BYTES, PICO_XOSC_STARTUP_DELAY_MULTIPLIER);
    measure_freqs(fpga_div);

    // Initialize FPGA_SPI at 24 MHz (default format is SPI mode 0).
    const int baudrate = spi_init(FPGA_SPI_INSTANCE, FPGA_SPI_MHZ * MHZ);
    gpio_set_function(FPGA_SPI_SCK_GP, GPIO_FUNC_SPI);
    gpio_set_function(FPGA_SPI_SDO_GP, GPIO_FUNC_SPI);
    gpio_set_function(FPGA_SPI_SDI_GP, GPIO_FUNC_SPI);
    log_debug("fpga_spi=%u Bd", baudrate);

    // Configure and deassert CS_N.  We configure CS_N as GPIO_OUT rather than GPIO_FUNC_SPI
    // so we can control via software.
    gpio_init(FPGA_SPI_CSN_GP);
    gpio_set_dir(FPGA_SPI_CSN_GP, GPIO_OUT);
    gpio_put(FPGA_SPI_CSN_GP, true);

    // Configure STALL.  STALL is asserted by the FPGA while it is busy processing the last SPI command.
    gpio_init(SPI_STALL_GP);
    gpio_set_dir(SPI_STALL_GP, GPIO_IN);

    // When no programmer is attached, the onboard 100k pull-down will hold the
    // FPGA in reset. If CRESET_N is high, we know a JTAG programmer is attached
    // and skip FPGA configuration.
    if (gpio_get(FPGA_CRESET_GP)) {
        log_warn("FPGA config skipped: Programmer attached");

        // The FPGA remains programmed after an MCU-only reset, but its PWM
        // reference clock has restarted. Wait for its PLL to relock before
        // attempting communication.
        sleep_ms(FPGA_PLL_LOCK_WAIT_MS);

        // Because we skipped FPGA configuration, the FPGA state is unknown.
        // Manually synchronize the FPGA's state to match the expected initial
        // state. (Initial CPU state per `register_file.sv`)
        set_cpu(CPU_RESET);
    } else {
        fpga_image_t bitstream;
        if (!fpga_image_read_header((const uint8_t*)ECONOPET_FPGA_ADDRESS, ECONOPET_FPGA_SIZE_BYTES, &bitstream)) {
            // The FPGA and displays are not ready, so bypass fatal()'s display path.
            fatal_halt(FATAL_ERROR_FPGA_CONFIG,
                "fpga_init(): image header invalid.");
        }

        // Create a clean CRESET_N pulse to initiate FPGA configuration.
        gpio_set_dir(FPGA_CRESET_GP, GPIO_OUT);
        gpio_put(FPGA_CRESET_GP, true);
        sleep_ms(1);  // t_CRESET_N = 320 ns
        gpio_put(FPGA_CRESET_GP, false);
        sleep_ms(1);  // t_CRESET_N = 320 ns

        // Efinix requires SPI mode 3 for configuration.
        spi_set_format(FPGA_SPI_INSTANCE, 8, SPI_CPOL_1, SPI_CPHA_1, SPI_MSB_FIRST);

        // Changes in clock polarity do not seem to take effect until the next
        // write.  Send a single byte while CS_N is deasserted to transition SCK
        // to high.
        fpga_write_zeros(/* count: */ 1);
        sleep_ms(1);  // t_CRESET_N = 320 ns

        // The Efinix FPGA samples CS_N on the positive edge of CRESET_N to
        // select passive vs. active SPI configuration.  (0 = Passive, 1 =
        // Active)
        gpio_put(FPGA_SPI_CSN_GP, false);

        sleep_ms(1);  // t_CRESET_N = 320 ns
        gpio_put(FPGA_CRESET_GP, true);
        sleep_ms(1);  // t_CRESET_N = 320 ns

        // Check the CRC while sending the raw payload from flash through RAM.
        if (!fpga_image_stream(&bitstream, fpga_write_image_chunk, NULL)) {
            gpio_put(FPGA_CRESET_GP, false);
            gpio_put(FPGA_SPI_CSN_GP, true);
            // The FPGA is held in reset, so fatal() cannot safely use its display.
            fatal_halt(FATAL_ERROR_FPGA_CONFIG,
                "fpga_init(): CRC mismatch or transmission failed.");
        }

        // To ensure successful configuration, the microprocessor must continue
        // to supply the configuration clock to the Trion FPGA for at least 100
        // cycles after sending the last configuration data.
        //
        // Efinix example clocks out 1000 zero bits to generate extra clock
        // cycles.
        fpga_write_zeros(/* count: */ 125);

        // Deassert CS_N to signal end of configuration.
        sleep_ms(1);  // t_CRESET_N = 320 ns
        gpio_put(FPGA_SPI_CSN_GP, true);

        // Restore SPI mode 0
        spi_set_format(FPGA_SPI_INSTANCE, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);

        // Changes in clock polarity do not seem to take effect until the next
        // write.  Send a single byte while CS_N is deasserted to transition SCK
        // to low.
        fpga_write_zeros(/* count: */ 1);

        log_info("FPGA configured (CRC: %08" PRIx32 ")", bitstream.crc);
    }

    // At this point, we expect the FPGA to have entered user mode and the SPI
    // interface to be ready for commands.  We verify this by reading back the
    // initial CPU state defined in `register_file.sv`.
    cpu_state_t cpu_state = get_cpu();
    if (cpu_state != CPU_RESET) {
        // FPGA startup failed and displays are not initialized, so bypass fatal().
        fatal_halt(FATAL_ERROR_FPGA_CONFIG,
            "fpga_init(): initial CPU state must be CPU_RESET");
    }

    // Perform a basic self-test by toggling the CPU_READY state while holding
    // the CPU in the RESET state.  Note that the CPU remains halted when
    // CPU_RESET is asserted.
    set_cpu(CPU_RESET | CPU_READY);
    cpu_state = get_cpu();
    if (cpu_state != (CPU_READY | CPU_RESET)) {
        // FPGA startup failed and displays are not initialized, so bypass fatal().
        fatal_halt(FATAL_ERROR_FPGA_CONFIG,
            "fpga_init(): could not set CPU_READY");
    }

    // Finally, restore the original CPU state.
    set_cpu(CPU_RESET);
}

int main() {
    // Note: A prolonged period without a valid sync signal may cause the PET
    // monitor to display a "bright spot" which can damage the CRT phosphor.
    // Therefore, we initialize the FPGA as soon as possible to start generating
    // a native video for the PET.
    //
    // We limit the work done before fpga_init() to tasks that are either very
    // fast or prerequisites for FPGA configuration.

    // Turn on LED to signal that the RP2040 has booted.  'sd_init()' will
    // install an activity handler that will blink the LED during sd card
    // operations. FPGA image failures blink a Morse error code. If the SD card
    // fails to mount, the LED will remain "stuck on" to indicate an error.
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    gpio_put(PICO_DEFAULT_LED_PIN, true);

    log_init();         // Initialize logging subsystem early for boot diagnostics
    system_init();
    input_init();       // Begin charging debounce capacitor for menu button (if any)
    fpga_init();        // Setup sys_clock, FPGA_SPI, and configure FPGA
    read_pet_model(&system_state);
    display_reset_crtc();
    bup_boot_check();   // Run bring-up diagnostics if PIA1 not detected
    sd_init();          // Mount the SD card for configuration, ROMs, and disk images

    // We now are generating a valid video signal for the PET, so it's safe to proceed
    // with the rest of the initialization.

    display_init();     // Initialize firmware display subsystem
    menu_init();
    usb_init();         // Initialize USB subsystem
    cli_init();         // Start CLI on UART serial
    bp_init();          // Initialize breakpoint subsystem
    cpu_init();         // Detect the physical CPU before loading configuration
    ieee_drive_init();  // Mount /disk images, enable IEEE-488 drive emulation

    // Enter boot menu
    menu_boot();

    // PET is configured and running.  Enter main loop to synchronize displays, service
    // input queues, and check for menu/reset button.
    while (true) {
        ieee_drive_task();  // Service IEEE-488 FIFOs; an underrun desyncs the loader
        display_task();     // Sync video buffer, render to terminal if needed
        ieee_drive_task();  // Again after the loop's longest task: the FIFO must not sit empty across a display render
        input_task();       // Poll inputs, dispatch based on mode
        system_task();
    }

    __builtin_unreachable();
}
