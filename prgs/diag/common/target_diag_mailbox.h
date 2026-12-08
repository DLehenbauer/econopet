/* SPDX-License-Identifier: CC0-1.0 */
/* https://github.com/dlehenbauer/econopet */

/*
 * target_diag_mailbox.h -- Shared 6502 target-side diagnostic mailbox runtime.
 *
 * Implements the wrap-safe screen-tail mailbox protocol defined in
 * `target_diag.h` so every diagnostic PRG shares one verified transport.
 */

#pragma once

#include "target_diag.h"

/** Selected screen-tail mailbox address (`$83E8` on 40-col, `$87D0` on 80-col). */
extern unsigned int target_mailbox;

/** Non-zero when launched by firmware diagnostics (`$040D` patched before RUN). */
extern unsigned char host_attached;

/** Last committed snapshot sequence, advanced only after the payload is complete. */
extern unsigned char mailbox_seq;

/** Local wire image copied into SRAM (`STATE..PAYLOAD_LAST`) by `target_diag_commit()`. */
extern unsigned char target_status[TARGET_DIAG_MAILBOX_SIZE];

/** Read `$040D` attachment flag, resolve screen-tail mailbox, and initialize target fields. */
void target_diag_init(void);

/** Await consumer ownership transfer (`CONSUMED == mailbox_seq`), setting `ptr1 = target_mailbox`. */
void await_consumption(void);

/** Copy target-owned bytes (`STATE..PAYLOAD_LAST`) and increment `PUBLISHED` last. */
void target_diag_commit(void);

/** Wait for `REQUEST != ACK` and set `ACK = REQUEST`. `ARG0..ARG3` remain immutable for the whole cycle. */
void target_diag_next_cycle(void);
