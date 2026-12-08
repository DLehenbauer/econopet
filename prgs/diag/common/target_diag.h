// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

/*
 * Architecture-neutral diagnostic transport. The PRG loads a zeroed
 * 'host-flags' byte after its BASIC launcher. Firmware diagnostics patch it
 * before starting the CPU, which allows us to distinguish when the program is
 * running under firmware diagnostics or standalone.
 *
 * While running, the host and program communicate through the mailbox, which
 * occupies the unused tail of the normal 40/80-column screen.
 *
 * Host owns REQUEST, CONSUMED, and ARG0..ARG3. Target owns ACK, PUBLISHED, and
 * the payload (STATE..SLOT). With one outstanding command/publication, equality
 * remains safe across byte sequence wrap. Host writes ARG0..ARG3 before
 * advancing REQUEST and holds them immutable for the entire cycle (until the
 * target publishes a terminal PASSED or FAILED snapshot and the host consumes
 * it). Target freezes the payload until CONSUMED equals PUBLISHED, then writes
 * a complete snapshot (STATE..SLOT only) and increments PUBLISHED last. Host
 * copies the immutable payload before acknowledging. Standalone targets never
 * wait. All multi-byte fields use little-endian encoding, not native structures.
 */

/** Required PET BASIC TXTTAB load address for RUN-launched diagnostic PRGs. */
#define TARGET_DIAG_PRG_LOAD_ADDR    0x0401u

/** Initialized PRG byte patched by firmware after loading, before CPU release. */
#define TARGET_DIAG_HOST_FLAGS_ADDR  0x040du

/** First executable byte after the BASIC launcher and host flags. */
#define TARGET_DIAG_STARTUP_ADDR     0x040eu

/** Exclusive base-RAM program/stack ceiling. */
#define TARGET_DIAG_RAM_END          0x8000u

/** Mailbox addresses beyond 40*25 and 80*25 displayed characters. */
#define TARGET_DIAG_MAILBOX_40_ADDR   0x83e8u
#define TARGET_DIAG_MAILBOX_80_ADDR   0x87d0u

/** PET editor line length used by CC65 conio to select screen geometry. */
#define TARGET_DIAG_PET_LINE_LENGTH  0x00d5u

/** Normal PET display dimensions. */
#define TARGET_DIAG_COLUMNS_40       40u
#define TARGET_DIAG_COLUMNS_80       80u
#define TARGET_DIAG_ROWS             25u

/** Wire layout revision, not a startup or attachment marker. */
#define TARGET_DIAG_VERSION          1u

/** Standalone mode loaded from the PRG, or firmware-attached acknowledgement mode. */
#define TARGET_DIAG_HOST_STANDALONE  0u
#define TARGET_DIAG_HOST_ATTACHED    1u

/** No cycle started, active cycle, successful cycle, or sticky first failure. */
#define TARGET_DIAG_STATE_IDLE       0u
#define TARGET_DIAG_STATE_RUNNING    1u
#define TARGET_DIAG_STATE_PASSED     2u
#define TARGET_DIAG_STATE_FAILED     3u

/** Coordinates before any case has completed. */
#define TARGET_DIAG_PHASE_NONE       0xffu
#define TARGET_DIAG_SLOT_NONE        0xffu

/** Host's cycle request sequence and target's acceptance acknowledgement. */
#define TARGET_DIAG_OFF_REQUEST      0u
#define TARGET_DIAG_OFF_ACK          1u

/** Target's snapshot publication and host's consumption acknowledgement. */
#define TARGET_DIAG_OFF_PUBLISHED    2u
#define TARGET_DIAG_OFF_CONSUMED     3u

/** Target state and wire version. */
#define TARGET_DIAG_OFF_STATE        4u
#define TARGET_DIAG_OFF_VERSION      5u

/** Cycle-local completed cases (16-bit, 0..total_cases). */
#define TARGET_DIAG_OFF_COMPLETED_LO 6u
#define TARGET_DIAG_OFF_COMPLETED_HI 7u

/** First-failure category, expected/actual bytes and auxiliary coordinates. */
#define TARGET_DIAG_OFF_DETAIL_ID    8u
#define TARGET_DIAG_OFF_EXPECTED     9u
#define TARGET_DIAG_OFF_ACTUAL       10u
#define TARGET_DIAG_OFF_AUX0         11u
#define TARGET_DIAG_OFF_AUX1         12u

/** First-failure byte offset within the transfer (16-bit). */
#define TARGET_DIAG_OFF_OFFSET_LO    13u
#define TARGET_DIAG_OFF_OFFSET_HI    14u

/** Latest completed or failing case's phase and zero-based slot index. */
#define TARGET_DIAG_OFF_PHASE        15u
#define TARGET_DIAG_OFF_SLOT         16u

/** Inclusive end offset of the target-owned payload (`STATE..SLOT`). */
#define TARGET_DIAG_PAYLOAD_LAST     TARGET_DIAG_OFF_SLOT

/** Offsets 17..19 are reserved for future target-owned status fields. */

/** Host-owned generic arguments (last 4 bytes of the 24-byte 40-col tail). */
#define TARGET_DIAG_OFF_ARG0         20u
#define TARGET_DIAG_OFF_ARG1         21u
#define TARGET_DIAG_OFF_ARG2         22u
#define TARGET_DIAG_OFF_ARG3         23u
#define TARGET_DIAG_ARG_COUNT        4u

/** One shared layout, including controls and host arguments, for both screen geometries. */
#define TARGET_DIAG_MAILBOX_SIZE     24u
