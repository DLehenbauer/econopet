; SPDX-License-Identifier: CC0-1.0
; https://github.com/dlehenbauer/econopet
;
; Minimal 6502 reset entry and two-pad breakpoint trampoline for ieee_worker.c.
; Booting clears BSS ($1000..$10FF) and halts on PAD0 ($0410). Each step resets
; the CC65 software stack ($11FF), calls _ieee_worker_dispatch in C, and halts
; on PAD0 ($0410) or PAD1 ($0413) without pulsing RESB/IFC.

.import _ieee_worker_dispatch
.importzp sp

.segment "STARTUP"

boot_entry:
        SEI
        CLD
        LDX #$FF
        TXS
        INX
        TXA
@clear_bss:
        STA $1000,X
        INX
        BNE @clear_bss
        JMP pad0

.assert * = $0410, error, "IEEE_WORKER_PAD0_ADDR drifted from $0410"
pad0:
        JMP run_step

.assert * = $0413, error, "IEEE_WORKER_PAD1_ADDR drifted from $0413"
pad1:
        JMP run_step

run_step:
        LDA #$FF
        STA sp
        LDA #$11
        STA sp + 1
        JSR _ieee_worker_dispatch
        CMP #$00
        BNE @go_pad1
        JMP pad0
@go_pad1:
        JMP pad1
