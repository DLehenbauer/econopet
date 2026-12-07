// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "mock.h"

#include <check.h>

#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "tusb.h"

#include "driver.h"
#include "fatal.h"
#include "hardware_contract.h"
#include "hw.h"
#include "ieee/ieee_protocol.h"
#include "input/input_controls.h"
#include "input/input.h"
#include "input/input_routing.h"
#include "input/input_uart.h"
#include "pet.h"
#include "reset.h"
#include "roms/roms.h"
#include "system/state.h"
#include "system/system.h"
#include "input/term_inject.h"
#include "usb/keyboard.h"
#include "usb/keyscan.h"
#include "usb/usb.h"
#include "input/pet_keyboard.h"
#include "display/dvi/dvi.h"

// ---------------------------------------------------------------------------
// Driver mocks
// ---------------------------------------------------------------------------

uint8_t mock_ram[MOCK_RAM_SIZE];
static uint8_t mock_char_rom[1u << ECONOPET_BRAM_ADDR_WIDTH];
static tui_action_t (*input_reader)(void);
static unsigned int input_reader_display_count;
static bool button_pressed;
static bool sd_card_present;
static uint8_t physical_matrix[ECONOPET_KBD_COL_COUNT];
static uint8_t published_matrix[ECONOPET_KBD_COL_COUNT];
static uint8_t fpga_crtc[ECONOPET_CRTC_SYNC_REG_COUNT];
static unsigned int matrix_publish_count;
static unsigned int spi_read_count, spi_write_count;
static unsigned int spi_access_count;
#define MOCK_SPI_ADDR_MASK ((1u << ECONOPET_WB_ADDR_WIDTH) - 1u)
#define MOCK_SPI_WRITE_REPLY UINT8_MAX
static uint32_t spi_cursor_addr;
static uint8_t spi_latched_rx;
static bool fault_enabled;
static uint32_t fault_addr;
static uint8_t fault_stuck_one, fault_stuck_zero;
static unsigned int usb_service_count, hid_service_count, button_sample_count;

#define MOCK_UART_LOG2_CAPACITY 8
#define MOCK_UART_CAPACITY (1u << MOCK_UART_LOG2_CAPACITY)
#define MOCK_UART_CAPACITY_MASK (MOCK_UART_CAPACITY - 1u)
#define MOCK_HID_LOG2_CAPACITY 5
#define MOCK_HID_CAPACITY (1u << MOCK_HID_LOG2_CAPACITY)
#define MOCK_HID_CAPACITY_MASK (MOCK_HID_CAPACITY - 1u)

static uint8_t uart_bytes[MOCK_UART_CAPACITY];
static size_t uart_head, uart_tail;
static struct {
    uint8_t device, instance;
    hid_keyboard_report_t report;
} hid_reports[MOCK_HID_CAPACITY];
static size_t hid_head, hid_tail;
static void (*cpu_run_callback)(void);
static void (*cpu_state_observer)(cpu_state_t);
static cpu_state_t mock_cpu_state;
static cpu_type_t selected_cpu;
static uint8_t audio_control = ECONOPET_REG_AUDIO_ENABLE_MASK;
static uint8_t video_control, via_orb, via_ddrb, via_pcr;
static uint8_t pia_control[4], pia_ddr[4], pia_output[4];
static bool pia_irq1[4];
static bool pia_c2_strobed_low[4];
static bool ieee_loopback_enabled;
static bool prev_phys_atn = true;
static bool prev_phys_srq = true;
static uint16_t bus_stuck_low_mask, bus_stuck_high_mask, bus_bridge_a_mask, bus_bridge_b_mask;
static bool isolation_leak_writes;
static uint8_t isolation_leak_read_mask;
static uint8_t suppress_shared_read_cs_mask;
static bool invert_virtual_vert;
static bool drop_mcu_via_ddrb_restore;
static bool cpu_forwarding_io_write;
static unsigned via_cass2_motor_energized_count;
static bool pia2_ca1_both_edges;
#define MOCK_IEEE_PAYLOAD_LOG_MAX 64u
static uint8_t rx_payload_bytes[MOCK_IEEE_PAYLOAD_LOG_MAX];
static bool rx_payload_eoi[MOCK_IEEE_PAYLOAD_LOG_MAX];
static size_t rx_payload_count;
static bool pia1_absent;
static uint8_t pia1_stuck_low, pia1_bus;
static uint16_t pia1_rows;
static void (*video_init_handler)(void);
static bool text_mode_lower = true;
static bool clock_overridden;
static uint64_t clock_us;
static unsigned int display_task_count;
static unsigned int term_begin_count, term_end_count, term_refresh_count;
static unsigned int term_inject_count;
static int term_inject_last;
static void (*diag_loop_handler)(diag_session_t*);
static void (*diag_complete_handler)(void);
static void (*spi_read_observer)(uint32_t);
static bool spi_read_observing;
static void (*system_reset_handler)(void);
static void (*sleep_handler)(uint64_t);
static pet_keyboard_model_t physical_keyboard_model;
static pet_video_type_t physical_video_type;
static pet_video_refresh_t physical_video_refresh = pet_video_refresh_50hz;

uint64_t __real_time_us_64(void);

// Keep ordinary tests on monotonic time and allow deterministic breakpoint waits.
uint64_t __wrap_time_us_64(void) {
    return clock_overridden ? clock_us : __real_time_us_64();
}

void mock_clock_set(uint64_t now) {
    clock_overridden = true;
    clock_us = now;
}

void mock_clock_advance(uint64_t delta) {
    ck_assert(clock_overridden);
    clock_us += delta;
}

void mock_clock_restore(void) {
    clock_overridden = false;
}

void mock_sleep_set_handler(void (*handler)(uint64_t us)) {
    sleep_handler = handler;
}

void mock_set_pet_model(
    const pet_keyboard_model_t keyboard, const pet_video_type_t video) {
    physical_keyboard_model = keyboard;
    physical_video_type = video;
}

void mock_set_pet_video_refresh(const pet_video_refresh_t refresh) {
    physical_video_refresh = refresh;
}

// Model the probe's minimum reset pulse without delaying host tests.
void sleep_us(uint64_t us) {
    if (clock_overridden) {
        clock_us += us;
    }
    if (sleep_handler != NULL) sleep_handler(us);
}

typedef struct {
    uint8_t byte;
    bool eoi;
} mock_ieee_tx_byte_t;

static struct {
    uint8_t ctrl;
    uint8_t prefetched;
    uint8_t status_prefetched;
    struct {
        uint8_t byte;
        bool atn;
        bool eoi;
        bool atn_end;
        bool talk_event;
    } rx[MOCK_IEEE_RX_CAPACITY];
    size_t rx_head;
    size_t rx_count;
    mock_ieee_tx_byte_t data[MOCK_IEEE_TX_CAPACITY];
    size_t data_count;
    mock_ieee_tx_byte_t status[MOCK_IEEE_TXS_CAPACITY];
    size_t status_count;
    size_t status_repeat_after;
    uint8_t tx_owner;
    uint8_t pia2_ora;
    uint8_t pia2_ddra;
    uint8_t pia2_cra;
    uint8_t pia2_orb;
    uint8_t pia2_ddrb;
    uint8_t pia2_crb;
    uint8_t via_orb;
    uint8_t via_ddrb;
    uint8_t pia1_pa_out;
    uint8_t pia1_cra;
    uint8_t cassette_sense;
    uint8_t listen_units;
    bool talking;
    bool addressed;
    uint8_t addressed_unit;
    uint8_t talk_unit;
    uint8_t sa;
    uint8_t unit_sa[4];
    uint8_t talk_st;
    bool dev_nrfd_n;
    bool dev_ndac_n;
    bool dev_dav_n;
    bool dev_eoi_n;
    uint8_t dev_dio;
    bool prev_atn_n;
    bool prev_bus_dav_n;
} mock_ieee;

enum {
    MOCK_TALK_IDLE = 0,
    MOCK_TALK_DAV,
    MOCK_TALK_PREFETCH,
    MOCK_TALK_ACK,
    MOCK_TALK_REARM,
};

static void advance_virtual_ieee(void);

/** Reset virtual IEEE bus lines and protocol roles to ieee.sv's idle/IFC state. */
static void mock_ieee_reset_bus_state(void) {
    mock_ieee.listen_units = 0;
    mock_ieee.talking = false;
    mock_ieee.addressed = false;
    mock_ieee.addressed_unit = 0;
    mock_ieee.talk_unit = 0;
    mock_ieee.sa = 0;
    memset(mock_ieee.unit_sa, 0, sizeof(mock_ieee.unit_sa));
    mock_ieee.talk_st = MOCK_TALK_IDLE;
    mock_ieee.dev_nrfd_n = true;
    mock_ieee.dev_ndac_n = true;
    mock_ieee.dev_dav_n = true;
    mock_ieee.dev_eoi_n = true;
    mock_ieee.dev_dio = 0xffu;
    mock_ieee.prev_atn_n = true;
    mock_ieee.prev_bus_dav_n = true;
}

/** Reset snooped guest PIA2 and VIA shadow registers to ieee.sv's IFC reset defaults. */
static void mock_ieee_reset_io_shadows(void) {
    // Match ieee.sv's initial and IFC values (all W65C21N/W65C22N latches, directions, and control cleared to 0).
    mock_ieee.pia2_ora = 0;
    mock_ieee.pia2_ddra = 0;
    mock_ieee.pia2_cra = 0;
    mock_ieee.pia2_orb = 0;
    mock_ieee.pia2_ddrb = 0;
    mock_ieee.pia2_crb = 0;
    mock_ieee.via_orb = 0;
    mock_ieee.via_ddrb = 0;
    mock_ieee.pia1_pa_out = 0;
    mock_ieee.pia1_cra = 0;
    mock_ieee.cassette_sense = 0x03u;
    mock_ieee_reset_bus_state();
}

// Identifies addresses belonging to the emulated FPGA IEEE register block.
static bool mock_ieee_addr(uint32_t addr) {
    return addr >= ECONOPET_WB_IEEE_BASE_ADDR && addr < ECONOPET_WB_IEEE_BASE_ADDR + ECONOPET_IEEE_REG_COUNT;
}

// Flushes captured data, optionally clearing receive and status queues too.
static void mock_ieee_flush(bool data_only) {
    mock_ieee.data_count = 0;
    if (!data_only) {
        mock_ieee.prefetched = 0;
        mock_ieee.status_prefetched = 0;
        mock_ieee.rx_head = 0;
        mock_ieee.rx_count = 0;
        mock_ieee.status_count = 0;
        mock_ieee.tx_owner = 0;
        mock_ieee_reset_bus_state();
    }
}

// Appends one PET byte and ATN tag to the bounded receive FIFO.
void mock_ieee_enqueue_rx(bool atn, uint8_t byte) {
    mock_ieee_enqueue_rx_eoi(atn, byte, false);
}

// Appends explicit DAV-sampled metadata without inferring EOI from later commands.
void mock_ieee_enqueue_rx_eoi(bool atn, uint8_t byte, bool eoi) {
    ck_assert_uint_lt(mock_ieee.rx_count, MOCK_IEEE_RX_CAPACITY);
    size_t index = (mock_ieee.rx_head + mock_ieee.rx_count) % MOCK_IEEE_RX_CAPACITY;
    mock_ieee.rx[index].atn = atn;
    mock_ieee.rx[index].byte = byte;
    mock_ieee.rx[index].eoi = eoi;
    mock_ieee.rx[index].atn_end = false;
    mock_ieee.rx[index].talk_event = false;
    mock_ieee.rx_count++;
}

// Queue the native ATN50 boundary independently of command and payload bytes.
void mock_ieee_enqueue_atn_end(void) {
    mock_ieee_enqueue_rx(false, 0);
    const size_t index = (mock_ieee.rx_head + mock_ieee.rx_count - 1) % MOCK_IEEE_RX_CAPACITY;
    mock_ieee.rx[index].atn_end = true;
}

// Use the existing ordered-boundary tag without inventing a command or GET.
void mock_ieee_enqueue_listen_end(uint8_t units) {
    ck_assert_uint_gt(units, 0);
    ck_assert_uint_eq(units & ~ECONOPET_IEEE_RX_LISTEN_UNITS_MASK, 0);
    mock_ieee_enqueue_atn_end();
    const size_t index = (mock_ieee.rx_head + mock_ieee.rx_count - 1) % MOCK_IEEE_RX_CAPACITY;
    mock_ieee.rx[index].byte = units;
}

// Retain native source progress separately from controller-sent bytes.
void mock_ieee_enqueue_talk_event(uint8_t owner, uint8_t flags) {
    mock_ieee_enqueue_rx(false,
        (owner & ~(ECONOPET_IEEE_TX_OWNER_VALID_MASK | ECONOPET_IEEE_TX_OWNER_PAUSE_MASK)) | flags);
    const size_t index = (mock_ieee.rx_head + mock_ieee.rx_count - 1) % MOCK_IEEE_RX_CAPACITY;
    mock_ieee.rx[index].talk_event = true;
}

// Returns the captured file-channel byte count.
size_t mock_ieee_data_count(void) {
    return mock_ieee.data_count;
}

// Returns a captured file-channel byte after checking its index.
uint8_t mock_ieee_data_byte(size_t index) {
    ck_assert_uint_lt(index, mock_ieee.data_count);
    return mock_ieee.data[index].byte;
}

// Returns the EOI marker for a captured file-channel byte.
bool mock_ieee_data_eoi(size_t index) {
    ck_assert_uint_lt(index, mock_ieee.data_count);
    return mock_ieee.data[index].eoi;
}

// Models the controller consuming all captured file-channel bytes.
void mock_ieee_clear_data(void) {
    mock_ieee_consume_data(mock_ieee.data_count);
}

// Advances only native GET progress, preserving the unread FIFO suffix.
void mock_ieee_consume_data(size_t count) {
    ck_assert_uint_le(count, mock_ieee.data_count);
    for (size_t index = 0; index < count; ++index)
        if (mock_ieee.data[index].eoi)
            mock_ieee_enqueue_talk_event(mock_ieee.tx_owner,
                ECONOPET_IEEE_RX_TALK_EOI_GET_MASK | ECONOPET_IEEE_RX_TALK_RECHECK_MASK);
    mock_ieee.prefetched = (uint8_t) (mock_ieee.prefetched + count);
    mock_ieee.data_count -= count;
    memmove(mock_ieee.data, mock_ieee.data + count,
        mock_ieee.data_count * sizeof(mock_ieee.data[0]));
}

// Returns the captured command-channel byte count.
size_t mock_ieee_status_count(void) {
    return mock_ieee.status_count;
}

// Returns a captured command-channel byte after checking its index.
uint8_t mock_ieee_status_byte(size_t index) {
    ck_assert_uint_lt(index, mock_ieee.status_count);
    return mock_ieee.status[index].byte;
}

// Returns the EOI marker for a captured command-channel byte.
bool mock_ieee_status_eoi(size_t index) {
    ck_assert_uint_lt(index, mock_ieee.status_count);
    return mock_ieee.status[index].eoi;
}

// Discards transport storage independently of status GET progress.
void mock_ieee_discard_status(void) {
    mock_ieee.status_count = 0;
}

// Injects one ordered hardware selection in the middle of firmware publication.
void mock_ieee_repeat_status_after(size_t writes) {
    ck_assert_uint_gt(writes, 0);
    mock_ieee.status_repeat_after = writes;
}

// Observes the firmware's source gate without treating SA readback as the owner.
bool mock_ieee_tx_paused(void) {
    return (mock_ieee.tx_owner & ECONOPET_IEEE_TX_OWNER_PAUSE_MASK) != 0;
}

// Models a prefix of status GETs, retaining its unread transport suffix.
void mock_ieee_consume_status(size_t count) {
    ck_assert_uint_le(count, mock_ieee.status_count);
    mock_ieee.status_prefetched = (uint8_t) (mock_ieee.status_prefetched + count);
    mock_ieee.status_count -= count;
    memmove(mock_ieee.status, mock_ieee.status + count,
        mock_ieee.status_count * sizeof(mock_ieee.status[0]));
}

// Models fetching the complete queued response.
void mock_ieee_clear_status(void) {
    mock_ieee_consume_status(mock_ieee.status_count);
}

/** Apply the configured stuck-bit read fault without changing stored memory. */
static uint8_t fault_read(uint32_t addr, uint8_t value) {
    return fault_enabled && addr == fault_addr ?
        (uint8_t)((value | fault_stuck_one) & ~fault_stuck_zero) : value;
}

// Reads an IEEE register without popping RX, or reads the mocked PET RAM.
static uint8_t spi_read_at_raw(uint32_t addr) {
    ++spi_access_count;
    if (addr == ECONOPET_WB_CPU_SEL_ADDR) {
        return selected_cpu;
    }
    if (addr == ECONOPET_WB_AUDIO_ADDR) {
        return audio_control;
    }
    if (addr == ECONOPET_WB_VIDEO_ADDR) {
        return video_control;
    }
    if (addr >= ECONOPET_WB_CRTC_BASE_ADDR && addr - ECONOPET_WB_CRTC_BASE_ADDR < ECONOPET_CRTC_SYNC_REG_COUNT) {
        return fpga_crtc[addr - ECONOPET_WB_CRTC_BASE_ADDR];
    }
    if (addr == ECONOPET_WB_STATUS_ADDR) {
        if (mock_cpu_state == CPU_READY && !system_state.bp_halted && cpu_run_callback != NULL) {
            cpu_run_callback();
        }
        return (physical_video_refresh == pet_video_refresh_50hz ? ECONOPET_REG_STATUS_HZ_MASK : 0)
            | (system_state.bp_halted ? ECONOPET_REG_STATUS_BP_HALT_MASK : 0)
            | (physical_video_type == pet_video_type_fixed ? ECONOPET_REG_STATUS_CRT_MASK : 0)
            | (physical_keyboard_model == pet_keyboard_model_graphics ? ECONOPET_REG_STATUS_KEYBOARD_MASK : 0)
            | (text_mode_lower ? ECONOPET_REG_STATUS_TEXT_MODE_MASK : 0);
    }
    // Synthesize FIFO readiness and peek at the pending receive byte.
    if (mock_ieee_addr(addr)) {
        if (addr == ECONOPET_WB_IEEE_TX_ADDR) return mock_ieee.prefetched;
        if (addr == ECONOPET_WB_IEEE_TXS_ADDR) return mock_ieee.status_prefetched;
        if (addr == ECONOPET_WB_IEEE_CTRL_ADDR) {
            uint8_t ctrl = (mock_ieee.ctrl & ECONOPET_IEEE_CTRL_UNIT_MASK)
                ? ECONOPET_IEEE_CTRL_RD_ENABLE_MASK : 0;
            if (mock_ieee.data_count <= MOCK_IEEE_TX_CAPACITY - ECONOPET_IEEE_TX_BURST_CHUNK) {
                ctrl |= ECONOPET_IEEE_CTRL_RD_TX_ROOM_MASK;
            }
            if (mock_ieee.rx_count != 0 && mock_ieee.rx[mock_ieee.rx_head].eoi) {
                ctrl |= ECONOPET_IEEE_CTRL_RD_RX_EOI_MASK;
            }
            if (mock_ieee.rx_count != 0 && mock_ieee.rx[mock_ieee.rx_head].atn_end)
                ctrl |= ECONOPET_IEEE_CTRL_RD_RX_ATN_END_MASK;
            if (mock_ieee.rx_count != 0 && mock_ieee.rx[mock_ieee.rx_head].talk_event)
                ctrl |= ECONOPET_IEEE_CTRL_RD_RX_TALK_EVENT_MASK;
            if (ieee_loopback_enabled && !mock_ieee.dev_dav_n) {
                const bool serving_status = (mock_ieee.unit_sa[mock_ieee.talk_unit] & 0x0fu) == 0x0fu;
                ctrl |= serving_status ? ECONOPET_IEEE_CTRL_RD_STATUS_ACTIVE_MASK
                                       : ECONOPET_IEEE_CTRL_RD_DATA_ACTIVE_MASK;
            }
            return ctrl;
        }
        if (addr == ECONOPET_WB_IEEE_SA_ADDR) {
            return mock_ieee.sa;
        }
        if (addr == ECONOPET_WB_IEEE_STATUS_ADDR) {
            uint8_t status = 0;
            if (mock_ieee.rx_count != 0) {
                status |= ECONOPET_IEEE_ST_RX_AVAIL_MASK;
                if (mock_ieee.rx[mock_ieee.rx_head].atn) status |= ECONOPET_IEEE_ST_RX_ATN_MASK;
            }
            if (mock_ieee.data_count == MOCK_IEEE_TX_CAPACITY) status |= ECONOPET_IEEE_ST_TX_FULL_MASK;
            if (mock_ieee.data_count == 0) status |= ECONOPET_IEEE_ST_TX_EMPTY_MASK;
            return status;
        }
        if (addr == ECONOPET_WB_IEEE_RX_ADDR) {
            return mock_ieee.rx_count == 0 ? 0 : mock_ieee.rx[mock_ieee.rx_head].byte;
        }
        if (addr == ECONOPET_WB_IEEE_PIA2_ORA_ADDR) return mock_ieee.pia2_ora;
        if (addr == ECONOPET_WB_IEEE_PIA2_DDRA_ADDR) return mock_ieee.pia2_ddra;
        if (addr == ECONOPET_WB_IEEE_PIA2_CRA_ADDR) return mock_ieee.pia2_cra & 0x3fu;
        if (addr == ECONOPET_WB_IEEE_PIA2_ORB_ADDR) return mock_ieee.pia2_orb;
        if (addr == ECONOPET_WB_IEEE_PIA2_DDRB_ADDR) return mock_ieee.pia2_ddrb;
        if (addr == ECONOPET_WB_IEEE_PIA2_CRB_ADDR) return mock_ieee.pia2_crb & 0x3fu;
        if (addr == ECONOPET_WB_IEEE_VIA_ORB_ADDR) return mock_ieee.via_orb;
        if (addr == ECONOPET_WB_IEEE_VIA_DDRB_ADDR) return mock_ieee.via_ddrb;
        return 0;
    }
    if (addr >= ECONOPET_WB_BRAM_BASE_ADDR &&
        addr - ECONOPET_WB_BRAM_BASE_ADDR < sizeof(mock_char_rom)) {
        return fault_read(addr, mock_char_rom[addr - ECONOPET_WB_BRAM_BASE_ADDR]);
    }
    // Enforce the address-space bound before accessing ordinary RAM.
    ck_assert_uint_lt(addr, MOCK_RAM_SIZE);
    return fault_read(addr, mock_ram[addr]);
}

/** Notify once per read transaction, allowing observers to inspect memory without recursion. */
static void observe_spi_read(uint32_t addr) {
    if (spi_read_observer != NULL && !spi_read_observing) {
        spi_read_observing = true;
        spi_read_observer(addr);
        spi_read_observing = false;
    }
}

/** Record a register read without notifying again for bytes within a bulk transaction. */
static uint8_t spi_read_recorded(uint32_t addr) {
    spi_cursor_addr = addr & MOCK_SPI_ADDR_MASK;
    spi_latched_rx = spi_read_at_raw(spi_cursor_addr);
    return spi_latched_rx;
}

/** Preserve isolated register reads while observing the transaction and recording its result. */
uint8_t spi_read_at(uint32_t addr) {
    observe_spi_read(addr);
    return spi_read_recorded(addr);
}

unsigned int mock_spi_access_count(void) { return spi_access_count; }

void mock_spi_inject_fault(uint32_t addr, uint8_t stuck_one_mask, uint8_t stuck_zero_mask) {
    fault_enabled = true;
    fault_addr = addr;
    fault_stuck_one = stuck_one_mask;
    fault_stuck_zero = stuck_zero_mask;
}

void mock_spi_clear_fault(void) { fault_enabled = false; }

// Report bulk reads independently of their per-byte register accesses.
unsigned int mock_spi_read_count(void) { return spi_read_count; }

// Report bulk writes independently of their per-byte register accesses.
unsigned int mock_spi_write_count(void) { return spi_write_count; }

/** Install an optional callback notified before each isolated read or bulk burst. */
void mock_spi_read_set_observer(void (*observer)(uint32_t addr)) { spi_read_observer = observer; }

// Reads consecutive mocked addresses into the caller's buffer.
void spi_read(uint32_t addr, size_t byteLength, uint8_t* pDest) {
    ++spi_read_count;
    observe_spi_read(addr);
    if (addr == ECONOPET_WB_KBD_BASE_ADDR) {
        ck_assert_uint_eq(byteLength, sizeof(physical_matrix));
        memcpy(pDest, physical_matrix, sizeof(physical_matrix));
        return;
    }
    if (addr == ECONOPET_WB_CRTC_BASE_ADDR) {
        ck_assert_uint_eq(byteLength, ECONOPET_CRTC_SYNC_REG_COUNT);
        memcpy(pDest, fpga_crtc, byteLength);
        return;
    }
    for (size_t i = 0; i < byteLength; i++) {
        pDest[i] = spi_read_recorded(addr + i);
    }
}

// Applies IEEE register side effects or writes RAM, returning the mock's zero reply.
uint8_t spi_write_at(uint32_t addr, uint8_t data) {
    ++spi_access_count;
    spi_cursor_addr = addr & MOCK_SPI_ADDR_MASK;
    spi_latched_rx = MOCK_SPI_WRITE_REPLY;
    if (addr == ECONOPET_WB_AUDIO_ADDR) {
        audio_control = data;
        return 0;
    }
    if (addr == ECONOPET_WB_VIDEO_ADDR) {
        video_control = data;
        return 0;
    }
    if (addr >= ECONOPET_WB_CRTC_BASE_ADDR && addr - ECONOPET_WB_CRTC_BASE_ADDR < ECONOPET_CRTC_SYNC_REG_COUNT) {
        fpga_crtc[addr - ECONOPET_WB_CRTC_BASE_ADDR] = data;
        return 0;
    }
    // Apply FIFO flush/pop operations and capture outgoing bytes with EOI.
    if (mock_ieee_addr(addr)) {
        if (addr == ECONOPET_WB_IEEE_CTRL_ADDR) {
            mock_ieee.ctrl = data;
            if (data & ECONOPET_IEEE_CTRL_FLUSH_MASK) mock_ieee_flush(false);
            if (data & ECONOPET_IEEE_CTRL_DATA_FLUSH_MASK) mock_ieee_flush(true);
            if (data & ECONOPET_IEEE_CTRL_STATUS_FLUSH_MASK) mock_ieee_discard_status();
        } else if (addr == ECONOPET_WB_IEEE_SA_ADDR) {
            mock_ieee.tx_owner = data;
        } else if (addr == ECONOPET_WB_IEEE_RX_ADDR) {
            if (mock_ieee.rx_count != 0) {
                mock_ieee.rx_head = (mock_ieee.rx_head + 1) % MOCK_IEEE_RX_CAPACITY;
                mock_ieee.rx_count--;
            }
        } else if (addr == ECONOPET_WB_IEEE_TX_ADDR || addr == ECONOPET_WB_IEEE_TX_LAST_ADDR) {
            ck_assert_uint_lt(mock_ieee.data_count, MOCK_IEEE_TX_CAPACITY);
            mock_ieee.data[mock_ieee.data_count++] = (mock_ieee_tx_byte_t) {
                .byte = data,
                .eoi = addr == ECONOPET_WB_IEEE_TX_LAST_ADDR,
            };
        } else if (addr == ECONOPET_WB_IEEE_TXS_ADDR || addr == ECONOPET_WB_IEEE_TXS_LAST_ADDR) {
            ck_assert_uint_lt(mock_ieee.status_count, MOCK_IEEE_TXS_CAPACITY);
            mock_ieee.status[mock_ieee.status_count++] = (mock_ieee_tx_byte_t) {
                .byte = data,
                .eoi = addr == ECONOPET_WB_IEEE_TXS_LAST_ADDR,
            };
            if (mock_ieee.status_repeat_after != 0 && --mock_ieee.status_repeat_after == 0) {
                mock_ieee_discard_status();
                mock_ieee_enqueue_rx(true, IEEE_CMD_SECONDARY(IEEE_COMMAND_CHANNEL));
                mock_ieee_enqueue_atn_end();
            }
        }
        if (ieee_loopback_enabled) {
            advance_virtual_ieee();
        }
        return 0;
    }
    if (addr >= ECONOPET_WB_BRAM_BASE_ADDR &&
        addr - ECONOPET_WB_BRAM_BASE_ADDR < sizeof(mock_char_rom)) {
        mock_char_rom[addr - ECONOPET_WB_BRAM_BASE_ADDR] = data;
        return 0;
    }
    // Preserve the existing no-op behavior for writes outside mocked RAM.
    if (addr < MOCK_RAM_SIZE) {
        mock_ram[addr] = data;
    }
    return 0;
}

// Writes the caller's bytes to consecutive mocked addresses.
void spi_write(uint32_t addr, const uint8_t* pSrc, size_t byteLength) {
    ++spi_write_count;
    if (addr == ECONOPET_WB_KBD_BASE_ADDR) {
        ck_assert_uint_eq(byteLength, sizeof(published_matrix));
        memcpy(published_matrix, pSrc, sizeof(published_matrix));
        ++matrix_publish_count;
        return;
    }
    for (size_t i = 0; i < byteLength; i++) {
        spi_write_at(addr + i, pSrc[i]);
    }
}

// Writes all bytes to one register, as required by FIFO burst transfers.
void spi_write_same_block(uint32_t addr, const uint8_t* pSrc, size_t byteLength) {
    for (size_t i = 0; i < byteLength; i++) spi_write_at(addr, pSrc[i]);
}

/** Queue the first memory read without returning its value. */
void spi_read_seek(uint32_t addr) {
    spi_cursor_addr = addr & MOCK_SPI_ADDR_MASK;
    spi_latched_rx = spi_read_at_raw(spi_cursor_addr);
}

/** Return the old RX latch and queue another read at the current address. */
uint8_t spi_read_same(void) {
    const uint8_t prev = spi_latched_rx;
    spi_latched_rx = spi_read_at_raw(spi_cursor_addr);
    return prev;
}

/** Return the old RX latch and advance the read cursor. */
uint8_t spi_read_next(void) {
    const uint8_t prev = spi_latched_rx;
    spi_cursor_addr = (spi_cursor_addr + 1u) & MOCK_SPI_ADDR_MASK;
    spi_latched_rx = spi_read_at_raw(spi_cursor_addr);
    return prev;
}

/** Return the old RX latch and retreat the read cursor. */
uint8_t spi_read_prev(void) {
    const uint8_t prev = spi_latched_rx;
    spi_cursor_addr = (spi_cursor_addr - 1u) & MOCK_SPI_ADDR_MASK;
    spi_latched_rx = spi_read_at_raw(spi_cursor_addr);
    return prev;
}

/** Write to the current address and replace the RX latch with an undefined write reply. */
uint8_t spi_write_same(uint8_t data) {
    const uint8_t prev = spi_latched_rx;
    spi_write_at(spi_cursor_addr, data);
    return prev;
}

// Fill memory with the same per-address writes used by the driver.
void spi_fill(uint32_t addr, uint8_t byte, size_t byteLength) {
    for (size_t index = 0; index < byteLength; ++index) spi_write_at(addr + index, byte);
}

// Keep transport-pop commands unsupported by the memory-only pipeline fixture.
uint8_t spi_read_pop(void) {
    fatal("spi_read_pop is unsupported by the register-only SPI fixture");
}

// Model an isolated register read without an adjacent-read side effect.
uint8_t spi_read_once(uint32_t address) { return spi_read_at(address); }

// Records CPU control flags for subsequent host-side reads.
void set_cpu(cpu_state_t state) {
    if (cpu_state_observer != NULL)
        cpu_state_observer(state);
    mock_cpu_state = state;
    if (state & CPU_RESET) {
        memset(physical_matrix, UINT8_MAX, sizeof(physical_matrix));
        mock_ieee_flush(false);
        mock_ieee_reset_io_shadows();
        if (ieee_loopback_enabled) {
            via_orb = 0;
            via_ddrb = 0;
            via_pcr = 0;
            memset(pia_control, 0, sizeof(pia_control));
            memset(pia_ddr, 0, sizeof(pia_ddr));
            memset(pia_output, 0, sizeof(pia_output));
            memset(pia_irq1, 0, sizeof(pia_irq1));
            memset(pia_c2_strobed_low, 0, sizeof(pia_c2_strobed_low));
            prev_phys_atn = true;
            prev_phys_srq = true;
        }
    }
}

void mock_cpu_set_state_observer(void (*observer)(cpu_state_t)) {
    cpu_state_observer = observer;
}

// Supplies CPU execution effects independently of the breakpoint probe.
void mock_cpu_set_run_callback(void (*callback)(void)) {
    cpu_run_callback = callback;
}

// Sets the character-set status returned by the FPGA mock.
void mock_set_text_mode_lower(bool lower) {
    text_mode_lower = lower;
}

// Record socket/soft-core routing independently of execution flags.
void set_cpu_type(cpu_type_t cpu) {
    selected_cpu = cpu;
}

/** Record the independent SuperPET machine bit used by configuration activation. */
void set_cpu_type_machine(cpu_type_t cpu, bool superpet_io) {
    selected_cpu = (cpu_type_t)((uint8_t)cpu | (superpet_io ? ECONOPET_CPU_SEL_SUPERPET_IO_MASK : 0));
}

/** Return whether a PIA port's C2 pin is currently driven low (manual low or un-restored Read-A/Write-B strobe). */
static bool pia_c2_is_low(const unsigned port) {
    const uint8_t mode = pia_control[port] & 0x38u;
    return mode == 0x30u || ((pia_control[port] & 0x30u) == 0x20u && pia_c2_strobed_low[port]);
}

/** Compute physical PCB IEEE-488 connector nets and latch PIA2 CA1/CB1 edges when loopback is active. */
static uint16_t compute_physical_ieee_nets(void) {
    uint16_t nets = (uint16_t)(pia_output[3] | (uint8_t)~pia_ddr[3]);
    if (((via_orb | (uint8_t)~via_ddrb) & ECONOPET_VIA_PORTB_ATN_OUT_MASK) != 0u) nets |= MOCK_IEEE_NET_ATN;
    if (!pia_c2_is_low(3u)) nets |= MOCK_IEEE_NET_DAV;
    if (((via_orb | (uint8_t)~via_ddrb) & ECONOPET_VIA_PORTB_NRFD_OUT_MASK) != 0u) nets |= MOCK_IEEE_NET_NRFD;
    if (!pia_c2_is_low(2u)) nets |= MOCK_IEEE_NET_NDAC;
    if (!pia_c2_is_low(0u)) nets |= MOCK_IEEE_NET_EOI;
    nets |= MOCK_IEEE_NET_SRQ;

    // Apply injected open-collector shorts before hard stuck-high/stuck-low clamps.
    if (bus_bridge_a_mask != 0u && bus_bridge_b_mask != 0u) {
        if ((nets & bus_bridge_a_mask) != bus_bridge_a_mask || (nets & bus_bridge_b_mask) != bus_bridge_b_mask) {
            nets &= (uint16_t)~(bus_bridge_a_mask | bus_bridge_b_mask);
        }
    }
    nets = (uint16_t)((nets | bus_stuck_high_mask) & ~bus_stuck_low_mask);

    // Update asynchronous CA1 (ATN_IN) and CB1 (SRQ_IN) edge detectors on PIA2.
    const bool atn = (nets & MOCK_IEEE_NET_ATN) != 0u;
    if (atn != prev_phys_atn) {
        const bool pos_mode = (pia_control[2] & 0x02u) != 0u;
        if (atn == pos_mode || (pia2_ca1_both_edges && pos_mode)) {
            pia_irq1[2] = true;
            if ((pia_control[2] & 0x38u) == 0x20u) pia_c2_strobed_low[2] = false;
        }
        prev_phys_atn = atn;
    }
    const bool srq = (nets & MOCK_IEEE_NET_SRQ) != 0u;
    if (srq != prev_phys_srq) {
        if (srq == ((pia_control[3] & 0x02u) != 0u)) {
            pia_irq1[3] = true;
            if ((pia_control[3] & 0x38u) == 0x20u) pia_c2_strobed_low[3] = false;
        }
        prev_phys_srq = srq;
    }
    return nets;
}

/** Model 60 Hz PET vertical drive (0 during 800 us VSYNC, 1 during 15,867 us active scan). */
static bool mock_physical_vert_high(void) {
    return !ieee_loopback_enabled || (time_us_64() % 16667u) >= 800u;
}

/** Normalize aliased PET I/O addresses ($E810-$E87F) to their canonical register offsets. */
static uint16_t normalize_pet_io_addr(const uint16_t address) {
    if (address >= 0xe810u && address <= 0xe81fu) return (uint16_t)(0xe810u | (address & 3u));
    if (address >= 0xe820u && address <= 0xe83fu) return (uint16_t)(0xe820u | (address & 3u));
    if (address >= 0xe840u && address <= 0xe87fu) return (uint16_t)(0xe840u | (address & 0x0fu));
    return address;
}

/** Model readable PIA/VIA direction/data selection and the separate hidden output latches. */
uint8_t pet_io_read(const uint16_t raw_address) {
    const uint16_t address = normalize_pet_io_addr(raw_address);
    ck_assert(!(mock_cpu_state & CPU_READY));
    if (address >= 0xe810 && address <= 0xe813 && pia1_absent) {
        return pia1_bus;
    }
    const uint16_t nets = ieee_loopback_enabled ? compute_physical_ieee_nets() : 0xffffu;
    if (address == 0xe840) {
        uint8_t ext_pb = 0xffu;
        if (ieee_loopback_enabled) {
            if ((nets & MOCK_IEEE_NET_DAV) == 0u) ext_pb &= (uint8_t)~ECONOPET_VIA_PORTB_DAV_IN_MASK;
            if ((nets & MOCK_IEEE_NET_NRFD) == 0u) ext_pb &= (uint8_t)~ECONOPET_VIA_PORTB_NRFD_IN_MASK;
            if (!mock_physical_vert_high()) ext_pb &= (uint8_t)~0x20u;
            if ((nets & MOCK_IEEE_NET_NDAC) == 0u) ext_pb &= (uint8_t)~ECONOPET_VIA_PORTB_NDAC_IN_MASK;
        }
        return (ext_pb & ~via_ddrb) | (via_orb & via_ddrb);
    }
    if (address == 0xe842) {
        return via_ddrb;
    }
    if (address == 0xe84c) {
        return via_pcr;
    }
    const bool is_pia1 = address >= 0xe810 && address <= 0xe813;
    const bool is_pia2 = address >= 0xe820 && address <= 0xe823;
    ck_assert(is_pia1 || is_pia2);
    const unsigned port = (is_pia1 ? (address - 0xe810) : (address - 0xe820 + 4)) / 2;
    if (address & 1) {
        return (uint8_t)(pia_control[port] | (ieee_loopback_enabled && pia_irq1[port] ? 0x80u : 0x00u));
    }
    if (!(pia_control[port] & 4)) {
        return pia_ddr[port];
    }
    if (ieee_loopback_enabled) {
        pia_irq1[port] = false;
    }
    const unsigned row = pia_output[0] & 15;
    uint8_t input = port != 1 || row >= ECONOPET_KBD_COL_COUNT ? 0xff : physical_matrix[row];
    if (ieee_loopback_enabled) {
        if (port == 0 && (nets & MOCK_IEEE_NET_EOI) == 0u) input &= (uint8_t)~0x40u;
        if (port == 2 || port == 3) input = (uint8_t)(nets & MOCK_IEEE_NET_DIO_MASK);
        // W65C21N Read-A Handshake ($24): reading ORA strobes CA2 low after sampling input pins.
        if ((port == 0 || port == 2) && (pia_control[port] & 0x38u) == 0x20u) {
            pia_c2_strobed_low[port] = true;
        }
    }
    const uint8_t value = (input & ~pia_ddr[port]) | (pia_output[port] & pia_ddr[port]);
    return port == 0 ? value & (uint8_t)~pia1_stuck_low : value;
}

/** Record physical PIA/VIA writes in the register selected by the current control byte. */
void pet_io_write(const uint16_t raw_address, const uint8_t data) {
    const uint16_t address = normalize_pet_io_addr(raw_address);
    ck_assert(!(mock_cpu_state & CPU_READY));
    if (address >= 0xe810 && address <= 0xe813) {
        pia1_bus = data;
        if (pia1_absent) return;
    }
    if (address == 0xe840) {
        via_orb = data;
        if ((via_ddrb & 0x10u) != 0u && (via_orb & 0x10u) == 0u) {
            ++via_cass2_motor_energized_count;
        }
        if (ieee_loopback_enabled) (void)compute_physical_ieee_nets();
        return;
    }
    if (address == 0xe842) {
        if (drop_mcu_via_ddrb_restore && !cpu_forwarding_io_write &&
            (mock_ieee.ctrl & ECONOPET_IEEE_CTRL_UNIT_MASK) == 0u && data != 0x00u) {
            return;
        }
        via_ddrb = data;
        if ((via_ddrb & 0x10u) != 0u && (via_orb & 0x10u) == 0u) {
            ++via_cass2_motor_energized_count;
        }
        if (ieee_loopback_enabled) (void)compute_physical_ieee_nets();
        return;
    }
    if (address == 0xe84c) {
        via_pcr = data;
        text_mode_lower = (data & 0x0e) == 0x0e;
        return;
    }
    const bool is_pia1 = address >= 0xe810 && address <= 0xe813;
    const bool is_pia2 = address >= 0xe820 && address <= 0xe823;
    ck_assert(is_pia1 || is_pia2);
    const unsigned port = (is_pia1 ? (address - 0xe810) : (address - 0xe820 + 4)) / 2;
    if (address & 1) {
        pia_control[port] = data & 0x3f;
        pia_c2_strobed_low[port] = false;
    } else if (pia_control[port] & 4) {
        pia_output[port] = data;
        if (port == 0 && (data & 0x0f) < ECONOPET_KBD_COL_COUNT)
            pia1_rows |= (uint16_t)(1u << (data & 0x0f));
        if (ieee_loopback_enabled && (port == 1 || port == 3) && (pia_control[port] & 0x38u) == 0x20u) {
            pia_c2_strobed_low[port] = true;
        }
    } else {
        pia_ddr[port] = data;
    }
    if (ieee_loopback_enabled) {
        (void)compute_physical_ieee_nets();
    }
}

/** Step the mocked ieee.sv listener/talker protocol state after a guest or MCU register write. */
static void advance_virtual_ieee(void) {
    const uint8_t unit_mask = (uint8_t)((mock_ieee.ctrl & ECONOPET_IEEE_CTRL_UNIT_MASK) >>
                                        ECONOPET_IEEE_CTRL_UNIT_MASK_SHIFT);
    if (unit_mask == 0u) {
        mock_ieee_reset_bus_state();
        return;
    }

    const uint8_t cpu_dio = (uint8_t)(mock_ieee.pia2_orb | (uint8_t)~mock_ieee.pia2_ddrb);
    const bool cpu_eoi_n = (mock_ieee.pia1_cra & 0x30u) == 0x30u ? (mock_ieee.pia1_cra & 0x08u) != 0u : true;
    const bool cpu_ndac_n = (mock_ieee.pia2_cra & 0x30u) == 0x30u ? (mock_ieee.pia2_cra & 0x08u) != 0u : true;
    const bool cpu_dav_n = (mock_ieee.pia2_crb & 0x30u) == 0x30u ? (mock_ieee.pia2_crb & 0x08u) != 0u : true;
    const bool cpu_atn_n = ((mock_ieee.via_orb | (uint8_t)~mock_ieee.via_ddrb) & ECONOPET_VIA_PORTB_ATN_OUT_MASK) != 0u;
    const bool cpu_nrfd_n =
        ((mock_ieee.via_orb | (uint8_t)~mock_ieee.via_ddrb) & ECONOPET_VIA_PORTB_NRFD_OUT_MASK) != 0u;

    mock_ieee.listen_units &= unit_mask;
    if (mock_ieee.addressed && (unit_mask & (uint8_t)(1u << mock_ieee.addressed_unit)) == 0u) {
        mock_ieee.addressed = false;
    }
    if (mock_ieee.talking && (unit_mask & (uint8_t)(1u << mock_ieee.talk_unit)) == 0u) {
        mock_ieee.talking = false;
        mock_ieee.talk_st = MOCK_TALK_IDLE;
        mock_ieee.dev_dav_n = true;
        mock_ieee.dev_eoi_n = true;
        mock_ieee.dev_dio = 0xffu;
    }

    if (!mock_ieee.prev_atn_n && cpu_atn_n) {
        mock_ieee_enqueue_atn_end();
    }

    const bool atn_active = !cpu_atn_n;
    bool listening = (mock_ieee.listen_units & unit_mask) != 0u;
    if (atn_active || listening) {
        if (mock_ieee.prev_atn_n && !cpu_atn_n) {
            mock_ieee.dev_ndac_n = false;
            mock_ieee.dev_nrfd_n = true;
        }
        const bool bus_dav_n = cpu_dav_n && mock_ieee.dev_dav_n;
        if (mock_ieee.prev_bus_dav_n && !bus_dav_n) {
            const uint8_t cmd = (uint8_t)~(atn_active ? cpu_dio : (uint8_t)(cpu_dio & mock_ieee.dev_dio));
            if (atn_active) {
                const uint8_t primary_unit = (uint8_t)(cmd & 0x03u);
                const bool own_addr =
                    (cmd & 0x1cu) == 0x08u && (unit_mask & (uint8_t)(1u << primary_unit)) != 0u;
                if (cmd == IEEE_CMD_UNLISTEN) {
                    mock_ieee.listen_units = 0u;
                    mock_ieee.addressed = false;
                } else if (cmd == IEEE_CMD_UNTALK) {
                    mock_ieee.talking = false;
                    mock_ieee.addressed = false;
                } else if ((cmd & IEEE_CMD_CLASS_MASK) == IEEE_CMD_LISTEN_BASE) {
                    mock_ieee.addressed = own_addr;
                    if (own_addr) {
                        mock_ieee.addressed_unit = primary_unit;
                        mock_ieee.listen_units |= (uint8_t)(1u << primary_unit);
                        mock_ieee.unit_sa[primary_unit] = 0x20u;
                        if (mock_ieee.talk_unit == primary_unit) mock_ieee.talking = false;
                    }
                } else if ((cmd & IEEE_CMD_CLASS_MASK) == IEEE_CMD_TALK_BASE) {
                    mock_ieee.addressed = own_addr;
                    mock_ieee.talking = own_addr;
                    if (own_addr) {
                        mock_ieee.addressed_unit = primary_unit;
                        mock_ieee.listen_units &= (uint8_t)~(1u << primary_unit);
                        mock_ieee.unit_sa[primary_unit] = 0x20u;
                        mock_ieee.talk_unit = primary_unit;
                    }
                } else if ((cmd & IEEE_CMD_CLASS_MASK) == IEEE_CMD_SECONDARY_BASE) {
                    if (mock_ieee.addressed && (unit_mask & (uint8_t)(1u << mock_ieee.addressed_unit)) != 0u) {
                        mock_ieee.sa = cmd;
                        mock_ieee.unit_sa[mock_ieee.addressed_unit] = cmd;
                        if (mock_ieee.talking && mock_ieee.talk_unit == mock_ieee.addressed_unit &&
                            (cmd & 0x0fu) == 0x0fu) {
                            mock_ieee_discard_status();
                        }
                    }
                } else if ((cmd & IEEE_CMD_CLASS_MASK) == IEEE_CMD_CLOSE_BASE) {
                    if (mock_ieee.addressed && (unit_mask & (uint8_t)(1u << mock_ieee.addressed_unit)) != 0u &&
                        (mock_ieee.listen_units & (uint8_t)(1u << mock_ieee.addressed_unit)) != 0u) {
                        mock_ieee.sa = cmd;
                        mock_ieee.unit_sa[mock_ieee.addressed_unit] = cmd;
                        if ((cmd & 0x0fu) != 0x0fu) mock_ieee_flush(true);
                    }
                }
                mock_ieee_enqueue_rx_eoi(true, cmd, !cpu_eoi_n);
            } else {
                const bool payload_eoi = !(cpu_eoi_n && mock_ieee.dev_eoi_n);
                mock_ieee_enqueue_rx_eoi(false, cmd, payload_eoi);
                if (rx_payload_count < MOCK_IEEE_PAYLOAD_LOG_MAX) {
                    rx_payload_bytes[rx_payload_count] = cmd;
                    rx_payload_eoi[rx_payload_count] = payload_eoi;
                    ++rx_payload_count;
                }
            }
            mock_ieee.dev_nrfd_n = false;
            mock_ieee.dev_ndac_n = true;
        } else if (!mock_ieee.prev_bus_dav_n && bus_dav_n) {
            mock_ieee.dev_ndac_n = false;
            mock_ieee.dev_nrfd_n = true;
        }
    } else {
        mock_ieee.dev_ndac_n = true;
        mock_ieee.dev_nrfd_n = true;
    }

    if (atn_active) {
        mock_ieee.talk_st = MOCK_TALK_IDLE;
        mock_ieee.dev_dav_n = true;
        mock_ieee.dev_dio = 0xffu;
        mock_ieee.dev_eoi_n = true;
    } else if (mock_ieee.talking) {
        const uint8_t talk_sa = mock_ieee.unit_sa[mock_ieee.talk_unit];
        const bool serving_status = (talk_sa & 0x0fu) == 0x0fu;
        const bool owner_matches =
            (mock_ieee.tx_owner & ECONOPET_IEEE_TX_OWNER_PAUSE_MASK) == 0u &&
            ((mock_ieee.tx_owner & ECONOPET_IEEE_TX_OWNER_VALID_MASK) == 0u ||
             ((((mock_ieee.tx_owner >> ECONOPET_IEEE_TX_OWNER_UNIT_SHIFT) & 0x03u) == mock_ieee.talk_unit) &&
              ((mock_ieee.tx_owner & 0x0fu) == (talk_sa & 0x0fu))));
        const size_t q_count = serving_status ? mock_ieee.status_count : mock_ieee.data_count;

        if (mock_ieee.talk_st == MOCK_TALK_IDLE && owner_matches && q_count > 0u) {
            mock_ieee.talk_st = MOCK_TALK_DAV;
        }
        const bool bus_nrfd_n = cpu_nrfd_n && mock_ieee.dev_nrfd_n;
        const bool bus_ndac_n = cpu_ndac_n && mock_ieee.dev_ndac_n;
        if (mock_ieee.talk_st == MOCK_TALK_DAV && bus_nrfd_n && !bus_ndac_n && owner_matches && q_count > 0u) {
            const mock_ieee_tx_byte_t head = serving_status ? mock_ieee.status[0] : mock_ieee.data[0];
            mock_ieee.dev_dio = (uint8_t)~head.byte;
            mock_ieee.dev_eoi_n = !head.eoi;
            mock_ieee.dev_dav_n = false;
            mock_ieee.talk_st = MOCK_TALK_PREFETCH;
        } else if (mock_ieee.talk_st == MOCK_TALK_PREFETCH || mock_ieee.talk_st == MOCK_TALK_ACK) {
            if (mock_ieee.talk_st == MOCK_TALK_PREFETCH && !bus_nrfd_n) {
                if (serving_status) mock_ieee_consume_status(1u);
                else mock_ieee_consume_data(1u);
                mock_ieee.talk_st = MOCK_TALK_ACK;
            }
            if (bus_ndac_n) {
                mock_ieee.dev_dav_n = true;
                mock_ieee.dev_dio = 0xffu;
                mock_ieee.dev_eoi_n = true;
                mock_ieee.talk_st = MOCK_TALK_REARM;
            }
        } else if (mock_ieee.talk_st == MOCK_TALK_REARM && !bus_ndac_n) {
            mock_ieee.talk_st = MOCK_TALK_IDLE;
            if (owner_matches && (serving_status ? mock_ieee.status_count : mock_ieee.data_count) > 0u && bus_nrfd_n) {
                const mock_ieee_tx_byte_t head = serving_status ? mock_ieee.status[0] : mock_ieee.data[0];
                mock_ieee.dev_dio = (uint8_t)~head.byte;
                mock_ieee.dev_eoi_n = !head.eoi;
                mock_ieee.dev_dav_n = false;
                mock_ieee.talk_st = MOCK_TALK_PREFETCH;
            }
        }
    } else {
        mock_ieee.dev_dav_n = true;
        mock_ieee.dev_eoi_n = true;
        mock_ieee.dev_dio = 0xffu;
        mock_ieee.talk_st = MOCK_TALK_IDLE;
    }

    mock_ieee.prev_bus_dav_n = cpu_dav_n && mock_ieee.dev_dav_n;
    mock_ieee.prev_atn_n = cpu_atn_n;
}

/**
 * Simulate one running-CPU I/O write, updating ieee.sv's snooped guest shadows
 * and suppressing physical PIA2 and VIA DDRB writes when virtual drives are enabled.
 */
void mock_cpu_io_write(const uint16_t raw_address, const uint8_t data) {
    const uint16_t address = normalize_pet_io_addr(raw_address);
    // Snoop PIA1, PIA2, and VIA writes into mock_ieee, dropping suppressed external writes when enabled.
    const bool enabled = (mock_ieee.ctrl & ECONOPET_IEEE_CTRL_UNIT_MASK) != 0;
    const bool is_pia2 = address >= 0xe820 && address <= 0xe823;
    if (is_pia2) {
        switch (address & 3u) {
            case 0u:
                if (mock_ieee.pia2_cra & 4u) mock_ieee.pia2_ora = data;
                else mock_ieee.pia2_ddra = data;
                break;
            case 1u:
                mock_ieee.pia2_cra = data;
                break;
            case 2u:
                if (mock_ieee.pia2_crb & 4u) mock_ieee.pia2_orb = data;
                else mock_ieee.pia2_ddrb = data;
                break;
            case 3u:
                mock_ieee.pia2_crb = data;
                break;
        }
        if (ieee_loopback_enabled) advance_virtual_ieee();
        if (enabled && !isolation_leak_writes) return;
    } else if (address == 0xe840) {
        mock_ieee.via_orb = data;
        if (ieee_loopback_enabled) advance_virtual_ieee();
    } else if (address == 0xe842) {
        mock_ieee.via_ddrb = data;
        if (ieee_loopback_enabled) advance_virtual_ieee();
        if (enabled && !isolation_leak_writes) return;
    } else if (address == 0xe810 && (mock_ieee.pia1_cra & 4u)) {
        mock_ieee.pia1_pa_out = data & 0x0fu;
    } else if (address == 0xe811) {
        mock_ieee.pia1_cra = data;
        if (ieee_loopback_enabled) advance_virtual_ieee();
    }

    // Forward unsuppressed writes to the physical PIA/VIA model without tripping pet_io_write's halt check.
    const cpu_state_t saved_state = mock_cpu_state;
    mock_cpu_state &= (cpu_state_t)~CPU_READY;
    cpu_forwarding_io_write = true;
    pet_io_write(address, data);
    cpu_forwarding_io_write = false;
    mock_cpu_state = saved_state;
}

/** Simulate one running-CPU I/O read, matching ieee.sv's virtual read injection and claim rules. */
uint8_t mock_cpu_io_read(const uint16_t raw_address) {
    const uint16_t address = normalize_pet_io_addr(raw_address);
    const bool enabled = (mock_ieee.ctrl & ECONOPET_IEEE_CTRL_UNIT_MASK) != 0u;
    if (enabled) {
        const bool leak_pia1 =
            (isolation_leak_read_mask & MOCK_IEEE_READ_LEAK_PIA1) != 0u && address >= 0xe810u && address <= 0xe813u;
        const bool leak_pia2 =
            (isolation_leak_read_mask & MOCK_IEEE_READ_LEAK_PIA2) != 0u && address >= 0xe820u && address <= 0xe823u;
        const bool leak_via =
            (isolation_leak_read_mask & MOCK_IEEE_READ_LEAK_VIA) != 0u && (address == 0xe840u || address == 0xe842u);
        if (leak_pia2) {
            // Simulate a leaked external PIA2 read chip-select clearing IRQA1/IRQB1.
            const cpu_state_t saved = mock_cpu_state;
            mock_cpu_state &= (cpu_state_t)~CPU_READY;
            (void)pet_io_read(address);
            mock_cpu_state = saved;
        }
        if (leak_pia1 || leak_via) {
            // Simulate leaked external /IO_OE returning physical PIA1/VIA data instead of virtual injection.
            const cpu_state_t saved = mock_cpu_state;
            mock_cpu_state &= (cpu_state_t)~CPU_READY;
            const uint8_t phys = pet_io_read(address);
            mock_cpu_state = saved;
            return phys;
        }

        const uint8_t cpu_dio = (uint8_t)(mock_ieee.pia2_orb | (uint8_t)~mock_ieee.pia2_ddrb);
        const bool cpu_eoi_n = (mock_ieee.pia1_cra & 0x30u) == 0x30u ? (mock_ieee.pia1_cra & 0x08u) != 0u : true;
        const bool cpu_ndac_n = (mock_ieee.pia2_cra & 0x30u) == 0x30u ? (mock_ieee.pia2_cra & 0x08u) != 0u : true;
        const bool cpu_dav_n = (mock_ieee.pia2_crb & 0x30u) == 0x30u ? (mock_ieee.pia2_crb & 0x08u) != 0u : true;
        const bool cpu_atn_n =
            ((mock_ieee.via_orb | (uint8_t)~mock_ieee.via_ddrb) & ECONOPET_VIA_PORTB_ATN_OUT_MASK) != 0u;
        const bool cpu_nrfd_n =
            ((mock_ieee.via_orb | (uint8_t)~mock_ieee.via_ddrb) & ECONOPET_VIA_PORTB_NRFD_OUT_MASK) != 0u;

        const bool bus_dav_n = cpu_dav_n && mock_ieee.dev_dav_n;
        const bool bus_nrfd_n = cpu_nrfd_n && mock_ieee.dev_nrfd_n;
        const bool bus_ndac_n = cpu_ndac_n && mock_ieee.dev_ndac_n;
        const bool bus_eoi_n = cpu_eoi_n && mock_ieee.dev_eoi_n;
        const uint8_t bus_dio = (uint8_t)(cpu_dio & mock_ieee.dev_dio);

        if (address >= 0xe820u && address <= 0xe823u) {
            switch (address & 3u) {
            case 0u:
                return (mock_ieee.pia2_cra & 4u)
                           ? (uint8_t)((mock_ieee.pia2_ora & mock_ieee.pia2_ddra) | (bus_dio & ~mock_ieee.pia2_ddra))
                           : mock_ieee.pia2_ddra;
            case 1u:
                return mock_ieee.pia2_cra & 0x3fu;
            case 2u:
                return (mock_ieee.pia2_crb & 4u) ? cpu_dio : mock_ieee.pia2_ddrb;
            default:
                return mock_ieee.pia2_crb & 0x3fu;
            }
        }
        if (address == 0xe842u) {
            if ((suppress_shared_read_cs_mask & MOCK_IEEE_READ_LEAK_VIA) == 0u) {
                const cpu_state_t saved = mock_cpu_state;
                mock_cpu_state &= (cpu_state_t)~CPU_READY;
                (void)pet_io_read(address);
                mock_cpu_state = saved;
            }
            return mock_ieee.via_ddrb;
        }
        if (address == 0xe840u) {
            // main.sv mutes /IO_OE while keeping physical VIA CS enabled on $E840 reads so IRB clears IFR[4:3].
            if ((suppress_shared_read_cs_mask & MOCK_IEEE_READ_LEAK_VIA) == 0u) {
                const cpu_state_t saved = mock_cpu_state;
                mock_cpu_state &= (cpu_state_t)~CPU_READY;
                (void)pet_io_read(address);
                mock_cpu_state = saved;
            }
            const bool phys_vert = mock_physical_vert_high();
            const bool vert_bit =
                (mock_ieee.via_ddrb & 0x20u) != 0u ? (mock_ieee.via_orb & 0x20u) != 0u
                                                   : (invert_virtual_vert ? !phys_vert : phys_vert);
            uint8_t composed = vert_bit ? 0x20u : 0x00u;
            if (bus_dav_n) composed |= ECONOPET_VIA_PORTB_DAV_IN_MASK;
            if (bus_nrfd_n) composed |= ECONOPET_VIA_PORTB_NRFD_IN_MASK;
            if ((mock_ieee.via_ddrb & 0x10u) == 0u || (mock_ieee.via_orb & 0x10u) != 0u) composed |= 0x10u;
            if ((mock_ieee.via_ddrb & 0x08u) == 0u || (mock_ieee.via_orb & 0x08u) != 0u) composed |= 0x08u;
            if (cpu_atn_n) composed |= ECONOPET_VIA_PORTB_ATN_OUT_MASK;
            if (cpu_nrfd_n) composed |= ECONOPET_VIA_PORTB_NRFD_OUT_MASK;
            if (bus_ndac_n) composed |= ECONOPET_VIA_PORTB_NDAC_IN_MASK;
            return composed;
        }
        if (address == 0xe810u && (mock_ieee.pia1_cra & 4u) != 0u && (!bus_dav_n || !bus_eoi_n)) {
            // main.sv mutes /IO_OE while keeping physical PIA1 CS enabled on $E810 reads so ORA clears CRA[7:6].
            if ((suppress_shared_read_cs_mask & MOCK_IEEE_READ_LEAK_PIA1) == 0u) {
                const cpu_state_t saved = mock_cpu_state;
                mock_cpu_state &= (cpu_state_t)~CPU_READY;
                (void)pet_io_read(address);
                mock_cpu_state = saved;
            }
            return (uint8_t)(0x80u | (bus_eoi_n ? 0x40u : 0x00u) | ((mock_ieee.cassette_sense & 0x03u) << 4u) |
                             (mock_ieee.pia1_pa_out & 0x0fu));
        }
    }

    const cpu_state_t saved_state = mock_cpu_state;
    mock_cpu_state &= (cpu_state_t)~CPU_READY;
    const uint8_t phys = pet_io_read(address);
    mock_cpu_state = saved_state;
    if (address == 0xe810u && (mock_ieee.pia1_cra & 4u) != 0u) {
        mock_ieee.cassette_sense = (uint8_t)((phys >> 4u) & 0x03u);
    }
    return phys;
}

void mock_ieee_loopback_enable(const bool enabled) {
    ieee_loopback_enabled = enabled;
    prev_phys_atn = true;
    prev_phys_srq = true;
    memset(pia_irq1, 0, sizeof(pia_irq1));
    memset(pia_c2_strobed_low, 0, sizeof(pia_c2_strobed_low));
    bus_stuck_low_mask = bus_stuck_high_mask = bus_bridge_a_mask = bus_bridge_b_mask = 0u;
    isolation_leak_writes = false;
    isolation_leak_read_mask = 0u;
    suppress_shared_read_cs_mask = 0u;
    invert_virtual_vert = false;
    drop_mcu_via_ddrb_restore = false;
    via_cass2_motor_energized_count = 0u;
    pia2_ca1_both_edges = false;
    rx_payload_count = 0u;
}

void mock_ieee_set_bus_faults(const uint16_t stuck_low_mask, const uint16_t stuck_high_mask,
                              const uint16_t bridge_a_mask, const uint16_t bridge_b_mask) {
    bus_stuck_low_mask = stuck_low_mask;
    bus_stuck_high_mask = stuck_high_mask;
    bus_bridge_a_mask = bridge_a_mask;
    bus_bridge_b_mask = bridge_b_mask;
}

void mock_ieee_set_isolation_faults(const bool leak_writes, const bool leak_reads) {
    isolation_leak_writes = leak_writes;
    isolation_leak_read_mask = leak_reads ? MOCK_IEEE_READ_LEAK_ALL : 0u;
}

void mock_ieee_set_read_leak_mask(const uint8_t chip_mask) {
    isolation_leak_read_mask = chip_mask;
}

void mock_ieee_set_suppress_shared_read_cs_mask(const uint8_t chip_mask) {
    suppress_shared_read_cs_mask = chip_mask;
}

void mock_ieee_set_invert_virtual_vert(const bool invert) {
    invert_virtual_vert = invert;
}

void mock_ieee_set_drop_unmounted_via_ddrb_writes(const bool drop) {
    drop_mcu_via_ddrb_restore = drop;
}

unsigned mock_via_cass2_motor_energized_count(void) {
    return via_cass2_motor_energized_count;
}

void mock_ieee_set_pia2_ca1_both_edges(const bool both_edges) {
    pia2_ca1_both_edges = both_edges;
}

size_t mock_ieee_captured_rx_payload(uint8_t* const bytes_out, bool* const eoi_out, const size_t max_count) {
    const size_t copy = rx_payload_count < max_count ? rx_payload_count : max_count;
    if (bytes_out != NULL && copy > 0u) {
        memcpy(bytes_out, rx_payload_bytes, copy);
    }
    if (eoi_out != NULL && copy > 0u) {
        memcpy(eoi_out, rx_payload_eoi, copy * sizeof(eoi_out[0]));
    }
    return rx_payload_count;
}

void mock_ieee_clear_captured_rx_payload(void) {
    rx_payload_count = 0u;
}

void mock_pia1_fault(bool absent, uint8_t stuck_low) {
    pia1_absent = absent;
    pia1_stuck_low = stuck_low;
    pia1_bus = 0xff;
    pia1_rows = 0;
}

uint16_t mock_pia1_rows_written(void) { return pia1_rows; }

cpu_type_t mock_cpu_type(void) {
    return selected_cpu;
}

// Returns the most recently recorded CPU control flags.
cpu_state_t get_cpu(void) {
    return mock_cpu_state;
}

// ---------------------------------------------------------------------------
// Breakpoint mocks
// ---------------------------------------------------------------------------

static uint16_t mock_bp_addr;
static bool mock_bp_cleared;

// Returns the configured breakpoint-hit address.
uint16_t bp_hit_addr(void) {
    return mock_bp_addr;
}

// Records halt acknowledgement and clears the shared halted state.
void bp_clear_halt(void) {
    mock_bp_cleared = true;
    system_state.bp_halted = false;
}

// ---------------------------------------------------------------------------
// Test fixture helpers
// ---------------------------------------------------------------------------

// Restores deterministic RAM contents and clears register/control observations.
void mock_reset(void) {
    system_init();
    pet_keyboard_end();
    audio_control = ECONOPET_REG_AUDIO_ENABLE_MASK;
    video_control = via_orb = via_ddrb = via_pcr = 0;
    memset(pia_control, 0, sizeof(pia_control));
    memset(pia_ddr, 0, sizeof(pia_ddr));
    memset(pia_output, 0, sizeof(pia_output));
    mock_ieee_loopback_enable(false);
    mock_pia1_fault(false, 0);
    video_init_handler = NULL;
    // Restore the RAM fixture and empty all emulated IEEE queues.
    memset(mock_ram, 0xEA, sizeof(mock_ram));
    memset(mock_char_rom, 0, sizeof(mock_char_rom));
    memset(&mock_ieee, 0, sizeof(mock_ieee));
    mock_ieee_reset_io_shadows();
    // Clear breakpoint observations and hold the CPU in reset.
    system_state.bp_halted = false;
    mock_bp_addr = 0;
    mock_bp_cleared = false;
    mock_cpu_state = CPU_RESET;
    input_reader = NULL;
    uart_head = uart_tail = hid_head = hid_tail = 0;
    button_pressed = false;
    sd_card_present = true;
    memset(physical_matrix, UINT8_MAX, sizeof(physical_matrix));
    memset(published_matrix, UINT8_MAX, sizeof(published_matrix));
    memset(fpga_crtc, 0, sizeof(fpga_crtc));
    matrix_publish_count = usb_service_count = hid_service_count = button_sample_count = 0;
    spi_read_count = spi_write_count = 0;
    spi_access_count = 0;
    spi_cursor_addr = 0;
    spi_latched_rx = 0;
    fault_enabled = false;
    cpu_run_callback = NULL;
    cpu_state_observer = NULL;
    display_task_count = 0;
    term_begin_count = term_end_count = term_refresh_count = 0;
    term_inject_count = 0;
    term_inject_last = EOF;
    input_init();
    diag_loop_handler = NULL;
    diag_complete_handler = NULL;
    spi_read_observer = NULL;
    spi_read_observing = false;
    system_reset_handler = NULL;
    sleep_handler = NULL;
    text_mode_lower = true;
    selected_cpu = CPU_PHYS_6502;
    clock_overridden = false;
    clock_us = 0;
    physical_keyboard_model = pet_keyboard_model_graphics;
    physical_video_type = pet_video_type_fixed;
    physical_video_refresh = pet_video_refresh_50hz;
    system_state.pet_keyboard_model = physical_keyboard_model;
    system_state.pet_video_type = physical_video_type;
    system_state.pet_video_refresh = physical_video_refresh;
}

// Configures the address observed by breakpoint handling.
void mock_breakpoint_set_hit_addr(uint16_t addr) {
    mock_bp_addr = addr;
}

// Reports whether breakpoint handling acknowledged a halt.
bool mock_breakpoint_halt_was_cleared(void) {
    return mock_bp_cleared;
}

// ---------------------------------------------------------------------------
// Display mocks
// ---------------------------------------------------------------------------

// Counts presentations without writing to hardware or a terminal.
void __wrap_display_task(void) { display_task_count++; }

// Reports presentations since the last fixture reset.
unsigned int mock_display_task_count(void) { return display_task_count; }

// Avoids ANSI rendering in host tests.
void __wrap_display_term_begin(void) {
    term_begin_count++;
    fflush(stdout);
}
void __wrap_display_term_end(void) {
    term_end_count++;
    fflush(stdout);
}
void __wrap_display_term_refresh(void) { term_refresh_count++; }

void mock_video_init_set_handler(void (*handler)(void)) { video_init_handler = handler; }

/** Reject hardware video startup unless the fixture observes it explicitly. */
void video_init(void) {
    vet(video_init_handler != NULL, "unexpected hardware video initialization in host test");
    video_init_handler();
}

unsigned int mock_term_begin_count(void) { return term_begin_count; }
unsigned int mock_term_end_count(void) { return term_end_count; }
unsigned int mock_term_refresh_count(void) { return term_refresh_count; }

bool __real_term_inject_char(int ch);

// Observe accepted runtime characters while retaining the real injection backend.
bool __wrap_term_inject_char(int ch) {
    const bool accepted = __real_term_inject_char(ch);
    if (accepted) {
        ++term_inject_count;
        term_inject_last = ch;
    }
    return accepted;
}

unsigned int mock_term_inject_count(void) { return term_inject_count; }
int mock_term_inject_last(void) { return term_inject_last; }

void __attribute__((noreturn)) mcu_reset(void) {
    vet(system_reset_handler != NULL, "unexpected system reset in host test");
    system_reset_handler();
    fatal("system reset observer returned");
}

// ---------------------------------------------------------------------------
// Input mocks
// ---------------------------------------------------------------------------

// Supplies component-level menu actions during USB servicing, never during a queue read.
void mock_input_set_reader(tui_action_t (*reader)(void)) {
    input_reader = reader;
    input_reader_display_count = display_task_count;
}

void mock_input_uart_bytes(const uint8_t* bytes, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        const size_t next = (uart_head + 1u) & MOCK_UART_CAPACITY_MASK;
        ck_assert_msg(next != uart_tail, "mock UART queue full");
        uart_bytes[uart_head] = bytes[i];
        uart_head = next;
    }
}

void mock_input_hid_report(uint8_t device, uint8_t instance, const hid_keyboard_report_t* report) {
    const size_t next = (hid_head + 1u) & MOCK_HID_CAPACITY_MASK;
    ck_assert_msg(next != hid_tail, "mock HID queue full");
    hid_reports[hid_head].device = device;
    hid_reports[hid_head].instance = instance;
    hid_reports[hid_head].report = *report;
    hid_head = next;
}

void mock_input_button_level(bool pressed) { button_pressed = pressed; }
void mock_sd_card_present(bool present) { sd_card_present = present; }

void mock_input_pet_snapshot(const uint8_t matrix[ECONOPET_KBD_COL_COUNT]) {
    memcpy(physical_matrix, matrix, sizeof(physical_matrix));
}

void mock_input_crtc_snapshot(const uint8_t registers[ECONOPET_CRTC_SYNC_REG_COUNT]) {
    memcpy(fpga_crtc, registers, sizeof(fpga_crtc));
}

const uint8_t* mock_input_published_matrix(void) { return published_matrix; }
unsigned int mock_input_publish_count(void) { return matrix_publish_count; }
unsigned int mock_input_usb_service_count(void) { return usb_service_count; }
unsigned int mock_input_hid_service_count(void) { return hid_service_count; }
unsigned int mock_input_button_sample_count(void) { return button_sample_count; }

// Validate the production input initializer's menu-button hardware configuration.
void __real_gpio_init(uint gpio);
void __real_gpio_set_dir(uint gpio, bool out);

void __wrap_gpio_init(uint gpio) {
    if (gpio != MENU_BTN_GP && gpio != SD_DETECT)
        __real_gpio_init(gpio);
}
void gpio_pull_up(uint gpio) { ck_assert(gpio == MENU_BTN_GP || gpio == SD_DETECT); }
void __wrap_gpio_set_dir(uint gpio, bool out) {
    if (gpio == MENU_BTN_GP || gpio == SD_DETECT)
        ck_assert(!out);
    else
        __real_gpio_set_dir(gpio, out);
}

// Publish the active-low button level at the GPIO sampling boundary.
bool gpio_get(uint gpio) {
    if (gpio == SD_DETECT) return !sd_card_present;
    ck_assert_uint_eq(gpio, MENU_BTN_GP);
    ++button_sample_count;
    return !button_pressed;
}

// Expose queued UART bytes through the SDK acquisition boundary.
bool uart_is_readable(uart_inst_t* uart) {
    ck_assert_ptr_eq(uart, uart_default);
    return uart_tail != uart_head;
}

char uart_getc(uart_inst_t* uart) {
    ck_assert_ptr_eq(uart, uart_default);
    ck_assert_msg(uart_tail != uart_head, "UART read without available data");
    const uint8_t byte = uart_bytes[uart_tail];
    uart_tail = (uart_tail + 1u) & MOCK_UART_CAPACITY_MASK;
    return (char)byte;
}

// Deliver reports during the real orchestrator's USB-host service call.
void tuh_task_ext(uint32_t timeout_ms, bool in_isr) {
    ck_assert_uint_eq(timeout_ms, UINT32_MAX);
    ck_assert(!in_isr);
    ++usb_service_count;
    while (hid_tail != hid_head) {
        process_kbd_report(hid_reports[hid_tail].device, hid_reports[hid_tail].instance,
            &hid_reports[hid_tail].report);
        hid_tail = (hid_tail + 1u) & MOCK_HID_CAPACITY_MASK;
    }
}

// Component menu fixtures begin observations only after the menu's first render.
void hid_app_task(void) {
    ++hid_service_count;
    if (input_reader != NULL && input_routing_menu_active()
        && display_task_count > input_reader_display_count) {
        (void)input_routing_submit(INPUT_SOURCE_PET, input_reader());
    }
}

input_system_request_t mock_take_request(void) {
    input_controls_poll();
    return input_routing_take_request();
}

bool mock_menu_requested(void) {
    input_controls_poll();
    return input_routing_pending_request().action == input_system_request_menu;
}

bool mock_input_empty(void) {
    const input_system_request_t request = mock_take_request();
    const tui_action_t navigation = input_routing_navigation();
    return request.action == input_system_none && navigation == tui_action_none;
}

void mock_consume_requests(void) {
    (void)mock_take_request();
    input_controls_consume();
}

// ---------------------------------------------------------------------------
// ROM, PET, and IEEE mocks
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Diagnostic mocks
// ---------------------------------------------------------------------------

// Installs an observer that must escape the nonreturning diagnostic loop.
void mock_diag_loop_set_handler(void (*handler)(diag_session_t*)) { diag_loop_handler = handler; }

/** Install an observer that escapes the finite-pass diagnostic completion halt. */
void mock_diag_complete_set_handler(void (*handler)(void)) { diag_complete_handler = handler; }
void mock_system_reset_set_handler(void (*handler)(void)) { system_reset_handler = handler; }

void __real_diag_loop(diag_session_t* session) __attribute__((noreturn));

/** Allow lifecycle tests to escape after initialization, otherwise execute the real loop. */
void __attribute__((noreturn)) __wrap_diag_loop(diag_session_t* session) {
    if (diag_loop_handler != NULL) {
        diag_loop_handler(session);
        fatal("diagnostic observer returned");
    }
    __real_diag_loop(session);
}

/** Escape the finite-pass diagnostic halt endpoint in host tests. */
void __attribute__((noreturn)) __wrap_diag_complete_halt(void) {
    vet(diag_complete_handler != NULL, "unexpected diag_complete_halt in host test");
    diag_complete_handler();
    fatal("diag_complete_halt observer returned");
}
