// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "target_diag.h"

/** Copied immutable target publication, decoded from explicit little-endian byte offsets. */
typedef struct {
    uint8_t state;
    /** Monotonic cycle-local count of checks completed in the active cycle (0..total_cases). */
    uint16_t completed;
    uint8_t detail_id;
    uint8_t expected;
    uint8_t actual;
    uint8_t aux0;
    uint8_t aux1;
    uint16_t offset;
    uint8_t phase;
    uint8_t slot;
    uint8_t seq;
    uint8_t command_ack;
} diag_target_snapshot_t;

/** Target polling policy shared across all cases in a diagnostic plan. */
typedef struct {
    uint16_t total_cases;
    /** Inactivity timeout, renewed only by verified progress. */
    uint64_t case_timeout_us;
    /** Background peripheral service called on every poll, including acknowledgement stalls. */
    void (*service)(void);
    /** Validate catalog identity for the latest successful or failing case. */
    bool (*verify_snapshot)(const diag_target_snapshot_t* snapshot, uint16_t check_ordinal, char* out, size_t out_size);
    /** Convert retained first-failure details into a user-facing message. */
    void (*format_failure)(const diag_target_snapshot_t* snapshot, char* out, size_t out_size);
} diag_target_runner_t;

/** Select physical screen-tail SRAM from PET editor geometry, independent of the firmware viewport. */
uint16_t diag_target_mailbox_address(void);

/**
 * Copy one immutable publication and immediately acknowledge consumption.
 * With no new publication, return the last accepted snapshot. Before the first
 * valid publication, return false without modifying out.
 */
bool diag_target_read_mailbox(diag_target_snapshot_t* out);

/**
 * Boot supported BASIC 2/4 ROMs to READY, load an embedded $0401 PRG buffer
 * containing zero host flags at $040D, patch attachment, initialize the mailbox
 * and queue RUN while halted. Requires 32 KiB base RAM. Apply the profile and
 * mount media first. Return false with a descriptive error if preparation
 * cannot complete.
 */
bool diag_target_prepare_pet_prg(const uint8_t* prg, size_t prg_size, char* error_out, size_t error_size);

/** Write the 4 host-owned generic argument bytes (`ARG0..ARG3`) between cycles (immutable while a cycle is active). */
void diag_target_set_args(uint8_t arg0, uint8_t arg1, uint8_t arg2, uint8_t arg3);

/** Issue one explicit 1-based cycle command, releasing the CPU only on the first cycle. */
void diag_target_begin_cycle(uint8_t cycle);

/**
 * Service peripherals until case_ordinal completes, preserving progress across
 * awaits and failing on corrupt progress, target failure or inactivity timeout.
 */
void diag_target_await_case(const diag_target_runner_t* runner, size_t case_ordinal);
