; SPDX-License-Identifier: CC0-1.0
; https://github.com/dlehenbauer/econopet
;
; SRAM-resident 6502 helper for 'test ieee' (fw/src/diag/ieee.c).
; Loaded once at $0400 and stepped between PAD0 ($0408) and PAD1 ($040B)
; via bp_run_to_polling() so consecutive operations never pulse RESB/IFC.
;
; Keep addresses and opcodes synchronized with fw/src/diag/ieee_worker_abi.h.

; Zero-page scratch and 4-byte absolute-opcode thunk ($10..$13).
ZP_BSOUR        := $00
ZP_TMP          := $01
ZP_REM          := $02
ZP_THUNK        := $10

; Shared SRAM command header ($0700..$0704), payload ($0710..$07FF), and output ($0800..$08FF).
CMD_OP          := $0700
CMD_ARG         := $0701
CMD_LEN         := $0702
CMD_NEXT_PAD    := $0703
CMD_FLAGS       := $0704
PAYLOAD_BUF     := $0710
RESULT_BUF      := $0800
STATUS_MAX_BYTES := 64

; Command opcodes matching ieee_worker_op_t.
OP_DIO_SWEEP    := 1
OP_BUS_SEQ      := 2
OP_PROBE_LISTEN := 3
OP_SEND_CMD     := 4
OP_READ_STATUS  := 5
OP_START_TALK   := 6

; Absolute read opcode and result flags matching ieee_worker_abi.h.
BUS_LDA_ABS      := $AD
FLAG_EOI         := $40
FLAG_NOT_PRESENT := $80

; Physical PET PIA1, PIA2, and VIA registers.
PIA1_PORTA      := $E810
PIA1_CRA        := $E811
PIA2_PORTA      := $E820
PIA2_CRA        := $E821
PIA2_PORTB      := $E822
PIA2_CRB        := $E823
VIA_PORTB       := $E840
VIA_DDRB        := $E842

; Control constants (keep VIA PB4 high so Cassette #2's active-low motor stays off).
PIA_C2_LOW       := $34
PIA_C2_HIGH      := $3C
VIA_CASS_IDLE    := $18
VIA_RELEASED_ORB := $1E
VIA_CINT_DDRB    := $1E

.segment "CODE"

boot_entry:
        SEI
        CLD
        LDX #$FF
        TXS
        JMP pad0

.assert * = $0408, error, "IEEE_WORKER_PAD0_ADDR drifted from $0408"
pad0:
        JMP dispatch

.assert * = $040B, error, "IEEE_WORKER_PAD1_ADDR drifted from $040B"
pad1:
        JMP dispatch

dispatch:
        LDA CMD_OP
        CMP #OP_DIO_SWEEP
        BEQ op_dio_sweep
        CMP #OP_BUS_SEQ
        BEQ op_bus_seq
        CMP #OP_PROBE_LISTEN
        BNE check_send
        JMP op_probe_listen
check_send:
        CMP #OP_SEND_CMD
        BNE check_status
        JMP op_send_cmd
check_status:
        CMP #OP_READ_STATUS
        BNE check_start_talk
        JMP op_read_status
check_start_talk:
        JMP op_start_talk

finish:
        LDA CMD_NEXT_PAD
        BNE go_pad1
        JMP pad0
go_pad1:
        JMP pad1

; Configure PIA1/PIA2/VIA for released IEEE-488 controller operation (PET CINT).
cint_ieee:
        LDA #$00
        STA PIA2_CRA
        STA PIA2_CRB
        STA PIA2_PORTA
        LDA #$FF
        STA PIA2_PORTB
        LDA #PIA_C2_HIGH
        STA PIA1_CRA
        STA PIA2_CRA
        STA PIA2_CRB
        LDA #$FF
        STA PIA2_PORTB
        LDA #VIA_RELEASED_ORB
        STA VIA_PORTB
        LDA #VIA_CINT_DDRB
        STA VIA_DDRB
        RTS

; Sweep all 256 DIO output bytes ($00..$FF) on PIA2 PB and record PIA2 PA into RESULT_BUF.
op_dio_sweep:
        LDA #$00
        STA PIA1_CRA
        LDA #$0F
        STA PIA1_PORTA
        JSR cint_ieee
        LDY #$00
dio_loop:
        STY PIA2_PORTB
        LDA PIA2_PORTA
        STA RESULT_BUF,Y
        INY
        BNE dio_loop
        JMP finish

; Execute CMD_ARG 4-byte {opcode, addr_lo, addr_hi, value} bus operations back-to-back.
op_bus_seq:
        LDA CMD_ARG
        STA ZP_REM
        LDX #$00
        LDY #$00
        LDA #$60                ; RTS
        STA ZP_THUNK + 3
seq_loop:
        LDA PAYLOAD_BUF + 0,X
        STA ZP_THUNK + 0
        LDA PAYLOAD_BUF + 1,X
        STA ZP_THUNK + 1
        LDA PAYLOAD_BUF + 2,X
        STA ZP_THUNK + 2
        LDA PAYLOAD_BUF + 3,X
        JSR ZP_THUNK
        STA ZP_TMP
        LDA ZP_THUNK + 0
        CMP #BUS_LDA_ABS
        BNE seq_next
        LDA ZP_TMP
        STA RESULT_BUF,Y
        INY
seq_next:
        INX
        INX
        INX
        INX
        DEC ZP_REM
        BNE seq_loop
        JMP finish

; ROM sources:
; https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L53-L79
;
; ISOUR handshakes the logical byte in A onto PIA2 PB, returning A=$00 on
; NDAC acknowledgement or A=$80 when neither NRFD nor NDAC is pulled low.
isour:
        EOR #$FF
        STA ZP_BSOUR
        LDA VIA_PORTB
        AND #$41
        CMP #$41
        BEQ isour_absent
        LDA ZP_BSOUR
        STA PIA2_PORTB
wait_nrfd:
        BIT VIA_PORTB
        BVC wait_nrfd
        LDA #PIA_C2_LOW
        STA PIA2_CRB
wait_ndac:
        LDA VIA_PORTB
        AND #$01
        BEQ wait_ndac
        LDA #PIA_C2_HIGH
        STA PIA2_CRB
        LDA #$FF
        STA PIA2_PORTB
        LDA #$00
        RTS
isour_absent:
        LDA #$FF
        STA PIA2_PORTB
        LDA #FLAG_NOT_PRESENT
        RTS

; ROM sources:
; https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L28-L52
; https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L80-L85
; https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L139-L141
;
; Address CMD_ARG with LISTEN + SECND($6F) and release ATN via SCATN, or send UNLISTEN ($3F).
listen_secnd15:
        LDA #$00
        STA CMD_FLAGS
        JSR cint_ieee
        LDA #(VIA_RELEASED_ORB & ~$04)
        STA VIA_PORTB
        LDA CMD_ARG
        AND #$1F
        ORA #$20
        JSR isour
        ORA CMD_FLAGS
        STA CMD_FLAGS
        LDA #$6F
        JSR isour
        ORA CMD_FLAGS
        STA CMD_FLAGS
        LDA #VIA_RELEASED_ORB
        STA VIA_PORTB
        RTS

send_unlisten:
        LDA #(VIA_RELEASED_ORB & ~$04)
        STA VIA_PORTB
        LDA #$3F
        JSR isour
        PHA
        LDA #VIA_RELEASED_ORB
        STA VIA_PORTB
        PLA
        RTS

; ROM sources:
; https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/DOS_4040/ieee#L82-L90
;
; Sample post-SCATN VIA Port B ($41 = no addressed listener in ATN50) and retire with UNLISTEN.
op_probe_listen:
        JSR listen_secnd15
        LDA VIA_PORTB
        AND #$41
        STA CMD_FLAGS
        JSR send_unlisten
        JMP finish

; Send CMD_LEN payload bytes on channel 15 with EOI_OUT asserted only on the final byte (LIST1).
op_send_cmd:
        JSR listen_secnd15
        LDX #$00
cmd_byte_loop:
        LDY PAYLOAD_BUF,X
        INX
        CPX CMD_LEN
        BNE not_last_byte
        LDA #PIA_C2_LOW
        STA PIA1_CRA
not_last_byte:
        TYA
        JSR isour
        ORA CMD_FLAGS
        STA CMD_FLAGS
        LDA #PIA_C2_HIGH
        STA PIA1_CRA
        CPX CMD_LEN
        BNE cmd_byte_loop
        JSR send_unlisten
        ORA CMD_FLAGS
        STA CMD_FLAGS
        JMP finish

; ROM sources:
; https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L104-L110
; https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L119-L122
; https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L133-L141
; https://github.com/mist64/cbmsrc/blob/01bd60f162ef92212ef0cb67546ae8f42be34168/KERNAL_PET_4.0_REC/ob1src#L142-L169
;
; Address CMD_ARG with TALK + TKSA($6F) + TKATN, stream status bytes via ACPTR until EOI,
; and terminate with 4.0 ROM UNTLK (assert ATN before releasing NRFD/NDAC).
op_read_status:
        JSR cint_ieee
        LDA #$00
        STA CMD_FLAGS
        LDA #(VIA_RELEASED_ORB & ~$04)
        STA VIA_PORTB
        LDA CMD_ARG
        AND #$1F
        ORA #$40
        JSR isour
        LDA #$6F
        JSR isour
        LDA #PIA_C2_LOW
        STA PIA2_CRA
        LDA #VIA_CASS_IDLE
        STA VIA_PORTB
        LDA #(VIA_RELEASED_ORB & ~$02)
        STA VIA_PORTB
        LDY #$00
acptr_loop:
        LDA #VIA_RELEASED_ORB
        STA VIA_PORTB
wait_dav_lo:
        BIT VIA_PORTB
        BMI wait_dav_lo
        LDA #(VIA_RELEASED_ORB & ~$02)
        STA VIA_PORTB
        BIT PIA1_PORTA
        BVS no_eoi
        LDA #FLAG_EOI
        STA CMD_FLAGS
no_eoi:
        LDA PIA2_PORTA
        EOR #$FF
        STA RESULT_BUF,Y
        INY
        LDA #PIA_C2_HIGH
        STA PIA2_CRA
wait_dav_hi:
        BIT VIA_PORTB
        BPL wait_dav_hi
        LDA #PIA_C2_LOW
        STA PIA2_CRA
        LDA CMD_FLAGS
        BNE status_done
        CPY #(STATUS_MAX_BYTES - 1)
        BNE acptr_loop
status_done:
        STY CMD_LEN
        LDA #VIA_CASS_IDLE
        STA VIA_PORTB
        LDA #(VIA_RELEASED_ORB & ~$04)
        STA VIA_PORTB
        LDA #PIA_C2_HIGH
        STA PIA2_CRA
        LDA #$5F
        JSR isour
        LDA #VIA_RELEASED_ORB
        STA VIA_PORTB
        JMP finish

; Address CMD_ARG as talker on channel CMD_LEN with NDAC=0 and NRFD=1 so a staged TX byte asserts DAV/EOI.
op_start_talk:
        JSR cint_ieee
        LDA #$05
        STA PIA1_PORTA
        LDA #(VIA_RELEASED_ORB & ~$04)
        STA VIA_PORTB
        LDA CMD_ARG
        AND #$1F
        ORA #$40
        JSR isour
        LDA CMD_LEN
        AND #$1F
        ORA #$60
        JSR isour
        LDA #PIA_C2_LOW
        STA PIA2_CRA
        LDA #VIA_RELEASED_ORB
        STA VIA_PORTB
        JMP finish
