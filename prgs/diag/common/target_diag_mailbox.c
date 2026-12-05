/* SPDX-License-Identifier: CC0-1.0 */
/* https://github.com/dlehenbauer/econopet */

/*
 * target_diag_mailbox.c -- Shared 6502 target-side diagnostic mailbox runtime.
 *
 * Kept in C with CC65 inline assembly (rather than pure CA65 assembly) so it
 * can include `target_diag.h` directly and consume every mailbox offset via
 * `%b` without duplicating constants across C and `.s` files.
 */

#include <peekpoke.h>

#include "target_diag_mailbox.h"

unsigned int target_mailbox;
unsigned char host_attached;
unsigned char mailbox_seq;
unsigned char target_status[TARGET_DIAG_MAILBOX_SIZE];

void target_diag_init(void) {
    host_attached = PEEK(TARGET_DIAG_HOST_FLAGS_ADDR) & TARGET_DIAG_HOST_ATTACHED;
    target_mailbox = PEEK(TARGET_DIAG_PET_LINE_LENGTH) > TARGET_DIAG_COLUMNS_40
                         ? TARGET_DIAG_MAILBOX_80_ADDR
                         : TARGET_DIAG_MAILBOX_40_ADDR;
    mailbox_seq = 0u;
    if (!host_attached) {
        unsigned char i;
        for (i = 0u; i < TARGET_DIAG_MAILBOX_SIZE; ++i) {
            POKE(target_mailbox + i, 0u);
        }
    }
    target_status[TARGET_DIAG_OFF_VERSION] = TARGET_DIAG_VERSION;
}

void await_consumption(void) {
    __asm__("lda %v", target_mailbox);
    __asm__("sta ptr1");
    __asm__("lda %v+1", target_mailbox);
    __asm__("sta ptr1+1");
    __asm__("lda %v", host_attached);
    __asm__("beq @ready");
    __asm__("ldy #%b", TARGET_DIAG_OFF_CONSUMED);
    __asm__("@wait:");
    __asm__("lda (ptr1),y");
    __asm__("cmp %v", mailbox_seq);
    __asm__("bne @wait");
    __asm__("@ready:");
}

void target_diag_commit(void) {
    __asm__("jsr %v", await_consumption);
    __asm__("ldy #%b", TARGET_DIAG_PAYLOAD_LAST);
    __asm__("@copy:");
    __asm__("lda %v,y", target_status);
    __asm__("sta (ptr1),y");
    __asm__("dey");
    __asm__("cpy #%b", TARGET_DIAG_OFF_STATE - 1u);
    __asm__("bne @copy");
    __asm__("inc %v", mailbox_seq);
    __asm__("lda %v", mailbox_seq);
    __asm__("ldy #%b", TARGET_DIAG_OFF_PUBLISHED);
    __asm__("sta (ptr1),y");
}

void target_diag_next_cycle(void) {
    __asm__("jsr %v", await_consumption);
    __asm__("@wait:");
    __asm__("ldy #%b", TARGET_DIAG_OFF_REQUEST);
    __asm__("lda (ptr1),y");
    __asm__("ldy #%b", TARGET_DIAG_OFF_ACK);
    __asm__("cmp (ptr1),y");
    __asm__("beq @wait");
    __asm__("sta (ptr1),y");
}
