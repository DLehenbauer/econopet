// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hardware_contract.h"
#include "diag/diag.h"
#include "driver.h"
#include "input/input_actions.h"
#include "input/keyboard_core.h"
#include "test_support.h"

#define MOCK_RAM_SIZE (1u << ECONOPET_RAM_ADDR_WIDTH)
#define MOCK_IEEE_RX_CAPACITY 32
#define MOCK_IEEE_TX_CAPACITY 1024
#define MOCK_IEEE_TXS_CAPACITY 32

extern uint8_t mock_ram[MOCK_RAM_SIZE];

// Resets RAM, register FIFOs, CPU flags, breakpoint observations, and input.
void mock_reset(void);
// Count bulk SPI transactions since the last reset.
unsigned int mock_spi_read_count(void);
unsigned int mock_spi_write_count(void);
/** Observe isolated SPI reads and bulk bursts once each, without recursive observer reads. */
void mock_spi_read_set_observer(void (*observer)(uint32_t addr));
/** Count all per-address SPI accesses, including non-bulk register transactions. */
unsigned int mock_spi_access_count(void);
/** Inject stuck-high and stuck-low bits at one SRAM or BRAM read address. */
void mock_spi_inject_fault(uint32_t addr, uint8_t stuck_one_mask, uint8_t stuck_zero_mask);
/** Remove the selected read fault. */
void mock_spi_clear_fault(void);
// Invokes the callback on status polls while the mocked CPU is running.
void mock_cpu_set_run_callback(void (*callback)(void));
/** Observe real CPU control transitions while testing machine lifecycle sequencing. */
void mock_cpu_set_state_observer(void (*observer)(cpu_state_t state));
/** Model an absent PIA1's retained data bus or row outputs stuck low. */
void mock_pia1_fault(bool absent, uint8_t stuck_low);
/** Simulate one running-CPU I/O write, snooped by IEEE and gated against external CS claims. */
void mock_cpu_io_write(uint16_t address, uint8_t data);
/** Simulate one running-CPU I/O read, returning virtual IEEE injection when claimed or physical I/O otherwise. */
uint8_t mock_cpu_io_read(uint16_t address);

/** Physical IEEE-488 connector net bit positions for loopback and fault-injection tests. */
enum {
    MOCK_IEEE_NET_DIO_MASK = 0x00ffu,
    MOCK_IEEE_NET_ATN = 1u << 8,
    MOCK_IEEE_NET_DAV = 1u << 9,
    MOCK_IEEE_NET_NRFD = 1u << 10,
    MOCK_IEEE_NET_NDAC = 1u << 11,
    MOCK_IEEE_NET_EOI = 1u << 12,
    MOCK_IEEE_NET_SRQ = 1u << 13,
};

/** Enable or disable on-board IEEE-488 loopback and virtual-bus protocol modeling in mock I/O. */
void mock_ieee_loopback_enable(bool enabled);
/** Inject stuck-low, stuck-high, or two-net open-collector bridge faults onto the mocked physical IEEE bus. */
void mock_ieee_set_bus_faults(uint16_t stuck_low_mask, uint16_t stuck_high_mask, uint16_t bridge_a_mask,
                              uint16_t bridge_b_mask);
/** Per-chip read-select leakage bitmask flags for mock_ieee_set_read_leak_mask(). */
enum {
    MOCK_IEEE_READ_LEAK_PIA1 = 1u << 0,
    MOCK_IEEE_READ_LEAK_PIA2 = 1u << 1,
    MOCK_IEEE_READ_LEAK_VIA = 1u << 2,
    MOCK_IEEE_READ_LEAK_ALL = MOCK_IEEE_READ_LEAK_PIA1 | MOCK_IEEE_READ_LEAK_PIA2 | MOCK_IEEE_READ_LEAK_VIA,
};

/** Inject write or read chip-select leakage faults while virtual IEEE isolation is active. */
void mock_ieee_set_isolation_faults(bool leak_writes, bool leak_reads);
/** Inject selective per-chip read chip-select / transceiver leakage while virtual IEEE isolation is active. */
void mock_ieee_set_read_leak_mask(uint8_t chip_mask);
/** Suppress physical PIA1/VIA read chip-selects during claimed reads (simulating stuck Cassette #1/#2 IRQ bug). */
void mock_ieee_set_suppress_shared_read_cs_mask(uint8_t chip_mask);
/** Invert virtual VIA PB5 (VERT) polarity during claimed $E840 reads (simulating VSYNC inversion bug). */
void mock_ieee_set_invert_virtual_vert(bool invert);
/** Drop physical VIA DDRB writes while virtual drives are unmounted to simulate broken VIA DDRB shadow restoration. */
void mock_ieee_set_drop_unmounted_via_ddrb_writes(bool drop);
/** Return how many physical VIA register transitions energized active-low ~CASS2_MOTOR (DDRB[4]=1 and ORB[4]=0). */
unsigned mock_via_cass2_motor_energized_count(void);
/** Inject a PIA2 CA1 polarity fault that latches falling edges even when rising-edge mode (CRA[1]=1) is selected. */
void mock_ieee_set_pia2_ca1_both_edges(bool both_edges);
/** Copy non-ATN controller-sent payload bytes and per-byte EOI flags observed on the virtual IEEE bus. */
size_t mock_ieee_captured_rx_payload(uint8_t* bytes_out, bool* eoi_out, size_t max_count);
/** Clear the captured non-ATN controller payload log. */
void mock_ieee_clear_captured_rx_payload(void);
/** Return the set of row-select values written while PIA1 port A was selected. */
uint16_t mock_pia1_rows_written(void);
/** Allow a fixture to observe otherwise unsupported hardware video initialization. */
void mock_video_init_set_handler(void (*handler)(void));
// Selects the character-set status returned by the FPGA mock.
void mock_set_text_mode_lower(bool lower);
// Returns the last CPU selected through the driver mock.
cpu_type_t mock_cpu_type(void);
// Switches the firmware clock to deterministic time until mock_reset().
void mock_clock_set(uint64_t now);
// Advances the deterministic firmware clock without sleeping.
void mock_clock_advance(uint64_t delta);
// Returns clock observations to the host monotonic clock.
void mock_clock_restore(void);
/** Observe simulated sleeps while driving a nonreturning terminal interaction. */
void mock_sleep_set_handler(void (*handler)(uint64_t us));
/** Select the physical model reported by real register-backed discovery. */
void mock_set_pet_model(pet_keyboard_model_t keyboard, pet_video_type_t video);
/** Select the physical refresh-rate DIP switch level reported by REG_STATUS. */
void mock_set_pet_video_refresh(pet_video_refresh_t refresh);
// Supplies component menu actions during USB servicing after the first render.
void mock_input_set_reader(tui_action_t (*reader)(void));
/** Queue bytes for the production UART adapter's SDK reads. */
void mock_input_uart_bytes(const uint8_t* bytes, size_t size);
/** Queue a report for delivery at the USB host boundary. */
void mock_input_hid_report(uint8_t device, uint8_t instance, const hid_keyboard_report_t* report);
/** Supply the active-low button GPIO's next physical level. */
void mock_input_button_level(bool pressed);
/** Supply the active-low SD socket detect level. */
void mock_sd_card_present(bool present);
/** Supply the SD takeover result to the framework-only fixture. */
void mock_sd_prepare_set_handler(bool (*handler)(void));
/** Publish a freshly scanned physical PET matrix at the FPGA boundary. */
void mock_input_pet_snapshot(const uint8_t matrix[ECONOPET_KBD_COL_COUNT]);
/** Supply CRTC bytes independently of the firmware's cached display state. */
void mock_input_crtc_snapshot(const uint8_t registers[ECONOPET_CRTC_SYNC_REG_COUNT]);
/** Inspect the most recently published runtime matrix, independent of physical input. */
const uint8_t* mock_input_published_matrix(void);
/** Count FPGA exchanges and individual hardware service calls. */
unsigned int mock_input_publish_count(void);
unsigned int mock_input_usb_service_count(void);
unsigned int mock_input_hid_service_count(void);
unsigned int mock_input_button_sample_count(void);
/** Poll gesture adapters without consuming their latched request. */
bool mock_menu_requested(void);
/** Require both independent input groups to be empty, consuming observed input. */
bool mock_input_empty(void);
/** Consume machine requests and suppress current gesture holds in a fixture. */
void mock_consume_requests(void);
/** Explicitly poll fixture gestures, then read the request latch without application dispatch. */
input_system_request_t mock_take_request(void);
// Returns the number of display presentations since the last reset.
unsigned int mock_display_task_count(void);
// Reports terminal screen transitions and refreshes since the last reset.
unsigned int mock_term_begin_count(void);
unsigned int mock_term_end_count(void);
unsigned int mock_term_refresh_count(void);
// Reports PET keystrokes received from terminal routing.
unsigned int mock_term_inject_count(void);
int mock_term_inject_last(void);
/** Observe entry after real diagnostic ownership, preparation, and display initialization. */
void mock_diag_loop_set_handler(void (*handler)(diag_session_t* session));
/** Observe entry to the finite-pass diagnostic halt endpoint. */
void mock_diag_complete_set_handler(void (*handler)(void));
// Observes entry to the nonreturning MCU reset.
void mock_system_reset_set_handler(void (*handler)(void));
// Sets the address returned by the mocked breakpoint register.
void mock_breakpoint_set_hit_addr(uint16_t addr);
// Reports whether the breakpoint halt was cleared since reset.
bool mock_breakpoint_halt_was_cleared(void);

// Queues a receive byte with its IEEE command/data tag.
void mock_ieee_enqueue_rx(bool atn, uint8_t byte);
// Queues a receive byte with explicit ATN and EOI metadata.
void mock_ieee_enqueue_rx_eoi(bool atn, uint8_t byte, bool eoi);
// Queues an ordered ATN-release event without inventing a received byte.
void mock_ieee_enqueue_atn_end(void);
// Queues the first data DAV-release checkpoint for the specified listener units.
void mock_ieee_enqueue_listen_end(uint8_t units);
// Queue ordered source progress using the hardware owner unit/channel layout.
void mock_ieee_enqueue_talk_event(uint8_t owner, uint8_t flags);
// Returns the number of captured file-channel bytes.
size_t mock_ieee_data_count(void);
// Returns a captured file-channel byte, asserting the index is valid.
uint8_t mock_ieee_data_byte(size_t index);
// Returns a captured file-channel byte's EOI marker.
bool mock_ieee_data_eoi(size_t index);
// Models NRFD-triggered advancement through a prefix of captured data.
void mock_ieee_consume_data(size_t count);
// Models NRFD-triggered advancement through all captured file-channel bytes.
void mock_ieee_clear_data(void);
// Returns the number of captured command-channel bytes.
size_t mock_ieee_status_count(void);
// Returns a captured command-channel byte, asserting the index is valid.
uint8_t mock_ieee_status_byte(size_t index);
// Returns a captured command-channel byte's EOI marker.
bool mock_ieee_status_eoi(size_t index);
// Models NRFD-triggered advancement through a prefix of captured status.
void mock_ieee_consume_status(size_t count);
// Discards status transport storage without fetching any response bytes.
void mock_ieee_discard_status(void);
// Accepts a repeated status secondary after this many TXS writes, flushing storage.
void mock_ieee_repeat_status_after(size_t writes);
// Reports whether firmware has paused new data/status presentations.
bool mock_ieee_tx_paused(void);
// Models fetching every captured command-channel byte.
void mock_ieee_clear_status(void);
