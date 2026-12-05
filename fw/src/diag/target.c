// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "diag/target.h"

#include "breakpoint.h"
#include "diag/diag.h"
#include "driver.h"
#include "fatal.h"
#include "menu/menu.h"
#include "pet.h"
#include "system/system.h"
#include "tape.h"

/** BASIC 2/4 memory ceiling and string-allocation top (little-endian zero-page pointers). */
#define PET_BASIC_MEMSIZ_ADDR 0x0034u

/** Maximum time in microseconds allowed for the PET ROM to reach BASIC READY after reset. */
#define PET_BOOT_TIMEOUT_US UINT64_C(2000000)

/** PET KERNAL zero-page keyboard queue length byte (CHARS). */
#define PET_KEY_COUNT_ADDR 0x009eu

/** PET KERNAL 10-byte keyboard input queue (KEYD). */
#define PET_KEY_BUFFER_ADDR 0x026fu

/** Progress history for the single target mailbox, shared by all awaits in its active cycle. */
static uint16_t cycle_completed;
static bool cycle_initialized;
static uint8_t active_cycle;
static bool snapshot_valid;
static diag_target_snapshot_t last_snapshot;
static uint16_t snapshot_address;

/** Match the target editor's geometry, not the independent firmware diagnostic viewport. */
uint16_t diag_target_mailbox_address(void) {
    return spi_read_at(TARGET_DIAG_PET_LINE_LENGTH) > TARGET_DIAG_COLUMNS_40
               ? TARGET_DIAG_MAILBOX_80_ADDR : TARGET_DIAG_MAILBOX_40_ADDR;
}

/** Identify a supported BASIC READY entry from the ROM actually loaded, not its configuration ID. */
static bool target_ready_address(uint16_t* const out) {
    // READY instruction signatures from PET ROMs 901465-01 and 901465-19/23.
    static const struct {
        uint16_t address;
        uint8_t signature[8];
    } entries[] = {
        {0xc389u, {0x46u, 0x0du, 0xa9u, 0x97u, 0xa0u, 0xc2u, 0x20u, 0x1cu}},
        {0xb3ffu, {0xa9u, 0x12u, 0xa0u, 0xb3u, 0x20u, 0x1du, 0xbbu, 0x20u}},
    };
    for (size_t i = 0; i < count_of(entries); ++i) {
        uint8_t actual[sizeof(entries[i].signature)];
        spi_read(entries[i].address, sizeof(actual), actual);
        if (memcmp(actual, entries[i].signature, sizeof(actual)) == 0) {
            *out = entries[i].address;
            return true;
        }
    }
    return false;
}

/** Copy immutable target data before acknowledging it, retaining the last verified publication. */
bool diag_target_read_mailbox(diag_target_snapshot_t* const out) {
    const uint16_t base = diag_target_mailbox_address();
    const uint8_t published = spi_read_at(base + TARGET_DIAG_OFF_PUBLISHED);
    if (published == spi_read_at(base + TARGET_DIAG_OFF_CONSUMED)) {
        if (!snapshot_valid || snapshot_address != base) {
            return false;
        }
        *out = last_snapshot;
        return true;
    }

    // The producer cannot reuse this slot until the final consumption write.
    uint8_t bytes[TARGET_DIAG_MAILBOX_SIZE];
    spi_read(base, count_of(bytes), bytes);
    if (bytes[TARGET_DIAG_OFF_PUBLISHED] != published ||
        bytes[TARGET_DIAG_OFF_VERSION] != TARGET_DIAG_VERSION ||
        bytes[TARGET_DIAG_OFF_STATE] < TARGET_DIAG_STATE_RUNNING ||
        bytes[TARGET_DIAG_OFF_STATE] > TARGET_DIAG_STATE_FAILED) {
        return false;
    }
    diag_target_snapshot_t snap = {
        .state = bytes[TARGET_DIAG_OFF_STATE],
        .completed = (uint16_t)bytes[TARGET_DIAG_OFF_COMPLETED_LO] |
                     ((uint16_t)bytes[TARGET_DIAG_OFF_COMPLETED_HI] << 8),
        .detail_id = bytes[TARGET_DIAG_OFF_DETAIL_ID],
        .expected = bytes[TARGET_DIAG_OFF_EXPECTED],
        .actual = bytes[TARGET_DIAG_OFF_ACTUAL],
        .aux0 = bytes[TARGET_DIAG_OFF_AUX0],
        .aux1 = bytes[TARGET_DIAG_OFF_AUX1],
        .offset = (uint16_t)bytes[TARGET_DIAG_OFF_OFFSET_LO] |
                  ((uint16_t)bytes[TARGET_DIAG_OFF_OFFSET_HI] << 8),
        .phase = bytes[TARGET_DIAG_OFF_PHASE],
        .slot = bytes[TARGET_DIAG_OFF_SLOT],
        .seq = published,
        .command_ack = bytes[TARGET_DIAG_OFF_ACK],
    };
    last_snapshot = snap;
    snapshot_address = base;
    snapshot_valid = true;
    spi_write_at(base + TARGET_DIAG_OFF_CONSUMED, published);
    *out = snap;
    return true;
}

/** Reset and boot the loaded profile, then stage the PRG buffer with the CPU halted and "RUN\r" queued. */
bool diag_target_prepare_pet_prg(const uint8_t* const prg, const size_t prg_size,
                                 char* const error_out, const size_t error_size) {
    // Reset only after profile loading and media mounting so enabled IEEE pins are parked.
    pet_reset();
    set_cpu(CPU_HALT);

    // Reject unknown ROMs before starting the CPU, then boot to this revision's READY entry.
    uint16_t ready;
    if (!target_ready_address(&ready)) {
        snprintf(error_out, error_size, "unsupported PET BASIC ROM (expected BASIC 2 or 4)");
        return false;
    }
    const bp_run_result_t boot = bp_run_to(ready, PET_BOOT_TIMEOUT_US);
    if (boot.status != bp_run_reached) {
        snprintf(error_out, error_size, "PET failed to reach BASIC READY (status %d, PC $%04X)",
                 (int)boot.status, (unsigned)boot.halt_address);
        return false;
    }
    const uint16_t expected_mailbox = system_state.pet_display_columns == pet_display_columns_80
                                         ? TARGET_DIAG_MAILBOX_80_ADDR : TARGET_DIAG_MAILBOX_40_ADDR;
    if (diag_target_mailbox_address() != expected_mailbox) {
        snprintf(error_out, error_size, "PET editor geometry does not match diagnostic profile");
        return false;
    }

    // Require the mailbox to be backed by detected RAM, without enlarging BASIC's memory ceiling.
    const uint16_t memsiz = (uint16_t)spi_read_at(PET_BASIC_MEMSIZ_ADDR) |
                           ((uint16_t)spi_read_at(PET_BASIC_MEMSIZ_ADDR + 1u) << 8);
    if (memsiz < TARGET_DIAG_RAM_END) {
        snprintf(error_out, error_size, "target diagnostic requires 32 KiB base RAM (MEMSIZ $%04X)",
                 (unsigned)memsiz);
        return false;
    }

    // Require a $0401 BASIC stub and a load-initialized flag from this PRG, not stale SRAM.
    const bool valid_start = prg != NULL && prg_size > 2u &&
                             (((uint16_t)prg[0] | ((uint16_t)prg[1] << 8)) == TARGET_DIAG_PRG_LOAD_ADDR);
    if (!valid_start) {
        snprintf(error_out, error_size, "failed to load target PRG (%zu bytes)", prg_size);
        return false;
    }
    spi_write_at(TARGET_DIAG_HOST_FLAGS_ADDR, UINT8_MAX);
    if (!load_prg_bytes_bounded(prg, prg_size, TARGET_DIAG_RAM_END) ||
        spi_read_at(TARGET_DIAG_HOST_FLAGS_ADDR) != TARGET_DIAG_HOST_STANDALONE) {
        snprintf(error_out, error_size, "failed to load target PRG (%zu bytes)", prg_size);
        return false;
    }

    // Arm attachment after loading and clear the screen-tail protocol after ROM initialization.
    uint8_t mailbox[TARGET_DIAG_MAILBOX_SIZE] = {0};
    spi_write(diag_target_mailbox_address(), mailbox, sizeof(mailbox));
    spi_write_at(TARGET_DIAG_HOST_FLAGS_ADDR, TARGET_DIAG_HOST_ATTACHED);
    snapshot_valid = false;
    active_cycle = 0;

    // Inject "RUN\r" into the KERNAL keyboard buffer so releasing the CPU launches the BASIC stub.
    static const uint8_t run_keys[] = {'R', 'U', 'N', '\r'};
    spi_write(PET_KEY_BUFFER_ADDR, run_keys, sizeof(run_keys));
    spi_write_at(PET_KEY_COUNT_ADDR, sizeof(run_keys));
    return true;
}

/** Write host-owned generic arguments (`ARG0..ARG3`) between cycles. ARGs are immutable until the cycle terminates. */
void diag_target_set_args(const uint8_t arg0, const uint8_t arg1, const uint8_t arg2, const uint8_t arg3) {
    const uint16_t base = diag_target_mailbox_address();
    vet(spi_read_at(base + TARGET_DIAG_OFF_REQUEST) == spi_read_at(base + TARGET_DIAG_OFF_ACK),
        "target cycle command still pending");
    vet(spi_read_at(base + TARGET_DIAG_OFF_PUBLISHED) == spi_read_at(base + TARGET_DIAG_OFF_CONSUMED),
        "target snapshot still unconsumed");
    const bool cycle_finished = snapshot_valid && last_snapshot.command_ack == active_cycle &&
                                (last_snapshot.state == TARGET_DIAG_STATE_PASSED ||
                                 last_snapshot.state == TARGET_DIAG_STATE_FAILED);
    vet(active_cycle == 0u || cycle_finished,
        "cannot mutate cycle arguments while target cycle is active");
    const uint8_t args[TARGET_DIAG_ARG_COUNT] = {arg0, arg1, arg2, arg3};
    spi_write(base + TARGET_DIAG_OFF_ARG0, args, sizeof(args));
}

/** Queue a cycle command without changing any target-owned progress or status. */
void diag_target_begin_cycle(const uint8_t cycle) {
    vet(cycle != 0, "target cycle must be 1-based");
    const uint16_t base = diag_target_mailbox_address();
    vet(spi_read_at(base + TARGET_DIAG_OFF_REQUEST) == spi_read_at(base + TARGET_DIAG_OFF_ACK),
        "target cycle command still pending");
    cycle_completed = 0;
    cycle_initialized = false;
    snapshot_valid = false;
    active_cycle = cycle;
    spi_write_at(base + TARGET_DIAG_OFF_REQUEST, cycle);

    // Later commands wake the running target's command wait without releasing the CPU again.
    if (cycle == 1u) {
        set_cpu(CPU_READY);
    }
}

/** Poll the target mailbox while servicing background tasks until case_ordinal finishes or fails. */
void diag_target_await_case(const diag_target_runner_t* const runner, const size_t case_ordinal) {
    vet(active_cycle != 0 && runner->total_cases != 0 && case_ordinal < runner->total_cases,
        "invalid target case or unarmed cycle");
    // Initialize the per-case inactivity deadline before entering the polling loop.
    uint64_t deadline_us = time_us_64() + runner->case_timeout_us;

    while (true) {
        // Service emulated peripherals and refresh the HDMI elapsed-time header once per second.
        if (runner->service != NULL) {
            runner->service();
        }
        diag_refresh();

        // Inspect only a consistent snapshot initialized by the target program.
        diag_target_snapshot_t snap;
        const bool acquired = diag_target_read_mailbox(&snap);
        if (acquired && snap.command_ack == active_cycle) {
            // A restart or corrupt count is not progress and must not prolong the finite run.
            if (cycle_initialized && snap.completed < cycle_completed) {
                set_cpu(CPU_HALT);
                diag_fail("target check count regressed from %u to %u",
                          (unsigned)cycle_completed, (unsigned)snap.completed);
            }
            if (!cycle_initialized || snap.completed > cycle_completed) {
                cycle_initialized = true;
                cycle_completed = snap.completed;
                deadline_us = time_us_64() + runner->case_timeout_us;
            }

            // Guard against target check counts overflowing or marking PASSED prematurely.
            if (snap.completed > runner->total_cases ||
                (snap.state == TARGET_DIAG_STATE_PASSED && snap.completed != runner->total_cases)) {
                set_cpu(CPU_HALT);
                diag_fail("target check count mismatch (expected %u, got %u)",
                          (unsigned)runner->total_cases, (unsigned)snap.completed);
            }

            // Cross-check the mailbox's latest (phase, slot) coordinates against the host catalog.
            if (runner->verify_snapshot != NULL &&
                (snap.completed > 0u || snap.state == TARGET_DIAG_STATE_FAILED)) {
                const uint16_t check_ordinal = snap.state == TARGET_DIAG_STATE_FAILED
                                                   ? snap.completed
                                                   : (uint16_t)(snap.completed - 1u);
                char drift[DIAG_MESSAGE_MAX];
                if (!runner->verify_snapshot(&snap, check_ordinal, drift, sizeof(drift))) {
                    set_cpu(CPU_HALT);
                    diag_fail("%s", drift);
                }
            }

            // Earlier successful cases may return from a retained later failure, preserving its attribution.
            const bool is_final_case = case_ordinal + 1u >= runner->total_cases;
            if ((!is_final_case && snap.completed > case_ordinal) ||
                (snap.state == TARGET_DIAG_STATE_PASSED && snap.completed == runner->total_cases)) {
                return;
            }

            // Format and report target-detected mismatches immediately when STATE_FAILED is published.
            if (snap.state == TARGET_DIAG_STATE_FAILED) {
                set_cpu(CPU_HALT);
                char detail[DIAG_MESSAGE_MAX];
                if (runner->format_failure != NULL) {
                    runner->format_failure(&snap, detail, sizeof(detail));
                } else {
                    snprintf(detail, sizeof(detail),
                             "detail %u at +%u: expected $%02X, got $%02X",
                             (unsigned)snap.detail_id, (unsigned)snap.offset,
                             (unsigned)snap.expected, (unsigned)snap.actual);
                }
                diag_fail("%s", detail);
            }
        }

        // Abort the run if the target stops making progress past case_timeout_us.
        if (time_us_64() >= deadline_us) {
            set_cpu(CPU_HALT);
            if (!acquired) {
                diag_fail("target timeout waiting for case %zu (no consistent mailbox snapshot)", case_ordinal + 1u);
            }
            diag_fail("target timeout waiting for case %zu (state %u, completed %u)",
                      case_ordinal + 1u, (unsigned)snap.state, (unsigned)snap.completed);
        }
    }
}
