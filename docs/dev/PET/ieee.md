# IEEE

## Signals

Name   | Description
-------|------------
DIO1-8 | Data Input/Output 1-8, used for transmitting and receiving data or commands.
EOI    | End Or Identify, indicates the last byte of a data transfer or is used in parallel polling.
DAV    | Data Valid, signals when data is ready on the data bus for reading.
NRFD   | Not Ready For Data, indicates that a device is not ready to accept data.
NDAC   | Not Data Accepted, signals that a device has not yet accepted the data.
IFC    | Interface Clear, used to initialize the bus and set all devices to a known state.
SRQ    | Service Request, indicates that a device requires attention from the controller.
ATN    | Attention, asserted only by the controller to gain attention and to denote address/control information on the data bus.
SHIELD | Ground shield for reducing electrical noise.
REN    | Remote Enable, allows the controller to set devices into remote or local mode.
GND    | Signal Ground, provides a reference point for all signals on the bus.

## Addresses

Outputs are captured on write
Inputs are intercepted on read

Chip | Address | Register | Bit | Pin   | Signal
-----|---------|----------|-----|-------|------------
PIA1 | E810    | ORA      |  0  | PA0   | KEY_A (Out)
PIA1 | E810    | ORA      |  1  | PA1   | KEY_B (Out)
PIA1 | E810    | ORA      |  2  | PA2   | KEY_C (Out)
PIA1 | E810    | ORA      |  3  | PA3   | KEY_D (Out)
PIA1 | E810    | PIBA     |  4  | PA4   | CASS1_SWITCH (In)
PIA1 | E810    | PIBA     |  5  | PA5   | CASS2_SWITCH (In)
PIA1 | E810    | PIBA     |  6  | PA6   | EOI (In)
PIA1 | E810    | PIBA     |  7  | PA7   | DIAG (In)
PIA1 | E811    | CRA      |  3  | CA2   | EOI (Out)
PIA2 | E820    | PIBA     | 0-7 | PA0-7 | DIO1-8 (In)
PIA2 | E821    | CRA      |  3  | CA2   | NDAC (Out)
PIA2 | E821    | CRA      |  7  | CA1   | ATN (In)
PIA2 | E822    | ORB      | 0-7 | PB0-7 | DIO1-8 (Out)
PIA2 | E823    | CRB      |  3  | CB2   | DAV (Out)
PIA2 | E823    | CRB      |  7  | CB1   | SRQ (In)
VIA  | E840    | IRB      |  0  | PB0   | NDAC (In)
VIA  | E840    | ORB      |  1  | PB1   | NRFD (Out)
VIA  | E840    | ORB      |  2  | PB2   | ATN (Out)
VIA  | E840    | ORB      |  3  | PB3   | CASS_WRITE (Out)
VIA  | E840    | ORB      |  4  | PB4   | CASS2_MOTOR (Out)
VIA  | E840    | IRB      |  5  | PB5   | VERT (In)
VIA  | E840    | IRB      |  6  | PB6   | NRFD (In)
VIA  | E840    | IRB      |  7  | PB7   | DAV (In)

REN is held permanently low by the PET
IFC is tied to RESB

### Virtual drive reset, physical bus isolation, and status

When any virtual IEEE-488 unit (8-11) has mounted media, EconoPET selectively
isolates external IEEE-488 traffic while preserving physical cassette and keyboard I/O.
This is not complete electrical isolation: PIA1 CA2 (`EOI_OUT`) still drives
connector EOI, IFC remains tied to RESB, and REN remains asserted. Virtual
transfers can therefore toggle physical EOI even while ATN/DAV are parked.

Physical parking, external-session retirement, hand-back, and non-IEEE VIA
direction synchronization are owned by `fw/src/ieee/ieee_io.c`. Reset and menu
resume call distinct operations so a hot transition preserves snooped cassette
latches and directions rather than installing reset defaults. Menu suspension
already interrupts timing-sensitive cassette transfers, which are not guaranteed
to resume intact.

The isolation sequence is:

- While the CPU is halted during `pet_reset()` (after `RESB`/`IFC` has already
  reset external peripherals) or menu `system_restore()` (where firmware first
  issues a bounded `ATN` + `UNLISTEN` `$3F` / `UNTALK` `$5F` sequence and waits
  for external `DAV`, `NRFD`, and `NDAC` to release), firmware pre-charges high
  and configures physical `VIA` `PB2:1` (`ATN_OUT`, `NRFD_OUT`) and `PIA2`
  (`DIO_OUT`, `NDAC_OUT`, `DAV_OUT`) as inputs over the I/O bridge, keeping the
  external `SN74LS07` open-collector drivers held off.
  `PIA1 CRA` (`$E811`) continues to pass through so keyboard row selection and
  cassette #1 read IRQs work normally. When retirement succeeds, external
  peripherals are unaddressed and `ATN`/`DAV` are held released, so IEEE-488
  listeners ignore `EOI_OUT` transitions on `PIA1 CA2`.
  Ejecting all virtual drives in the menu restores
  physical `PIA2` and `VIA` registers from `ieee.sv`'s snooped guest shadow
  registers (`$70008` through `$7000F`) so external IEEE-488 peripherals resume
  without rebooting. Reset parking leaves physical `VIA DDRB` at `$00` (so
  guests like SuperPET Waterloo 6809 that leave `PB4:3` as inputs never
  energize Cassette #2's active-low motor), and `system_task()` + menu
  restoration lazily synchronize any non-IEEE guest `VIA DDRB` changes (such as
  PET `CINT` enabling `PB4:3` cassette outputs) from `$7000F` while keeping
  `PB2:1` parked as inputs.
  Retirement allows 100 us after DAV release for interrupt-driven acceptors to
  assert NRFD/NDAC. All retirement waits remain bounded and best-effort, so an
  unpowered peripheral cannot block a virtual mount.
- In gateware (`ieee.sv` and `main.sv`), external `PIA2` chip-selects (`$E820`
  through `$E823`) and `VIA DDRB` (`$E842`) writes are suppressed while `VIA
  ORB` (`$E840`) and `PIA1` writes pass through untouched. Virtual IEEE inputs
  are injected on `$E820-$E823`, `$E840` (keeping `PB5` `VERT` non-inverted to
  match physical `BJIFFY`), `$E842`, and `$E810` (while `DAV` or `EOI` is
  actively asserted) by muting transceiver `U8` (`~IO_OE`) while still
  asserting external `PIA1` and `VIA` chip-selects on reads so `BIT/LDA $E810`
  (Cassette #1 `CA1`) and `BIT/LDA $E840` (Cassette #2 / User Port `CB1`/`CB2`)
  clear physical interrupt flags even during virtual IEEE activity. Injected
  `$E810` reads retain the cassette switch bits (`PA5:4`) from the last
  unclaimed physical `ORA` read (initially both released) and refresh them on
  unclaimed idle and inter-byte `$E810` reads.
- On hardware, the built-in `test ieee` CLI diagnostic (`fw/src/diag/ieee.c`,
  requiring an unconnected external IEEE port) first verifies physical IEEE-488
  open-collector loopback, termination, `PIA2 CA1` (`ATN`) edge detection, and
  pin-to-pin isolation with virtual drives disabled, then cycles a scratch D64
  across all eight virtual drive slots (`U8/D0` through `U11/D1`) while reading
  physical `PIA1`/`PIA2`/`VIA` over the I/O bridge to confirm write/RMW/read-CS
  isolation, `PIA1`/`VIA` read IRQ clearing, `VIA PB5` (`VERT`) polarity, `VIA`
  cassette `DDRB` synchronization, hot-mount retirement, and unmount shadow
  restoration.

Firmware-initiated PET resets reset DOS/channel state and flush the FPGA's IEEE
FIFOs before releasing the CPU, without ejecting mounted images. This is the
normal reset path used by the menu and long MENU-button hold.

Externally resetting only the CPU or MCU is a development edge case. The FPGA
still releases emulated IEEE lines while RES/IFC is asserted, but firmware-owned
peripheral state is not guaranteed to be coordinated. Power-cycle the board or
use a firmware-initiated reset for normal operation.

Status formatting follows the drive that produced the status. D64 images use
4040 behavior and report four fields, while D80 images use 8050
behavior and report a fifth drive-number field. This also applies when a
dual-drive unit contains mixed image types. Power-on status follows drive 0,
or the sole mounted drive when drive 0 is empty. Therefore, D64 power-on status
is `73,CBM DOS V2,00,00`, while D80 power-on status is
`73,CBM DOS V2.7,00,00,0`.

Channel-15 `I` and `V` commands use an explicit drive 0/1 when present and
otherwise retain the previous drive, matching the ROM's `SIMPRS`/`SETANY`
selection.

### Native one-byte file EOF bug

EconoPET deliberately preserves the native ordinary-file read bug for D64
(4040) and D80 (single-sided 8050, shared DOS 2.7 source) images. A whole file
containing exactly one stored byte `X` is transmitted as `X, 0, 2, X`, with
EOI only on the fourth byte. An EOF-driven reader therefore consumes three
extra bytes before stopping. Two or more stored bytes use normal final-byte
EOI, including a multi-sector file with just one byte in its final sector.
SEQ, PRG and USR streams share this behavior. A one-byte PRG is truncated
relative to the usual two-byte load address, but a one-byte SEQ is legitimate.

The primary evidence is the pinned
[`mist64/cbmsrc` revision `01bd60f`](https://github.com/mist64/cbmsrc/tree/01bd60f162ef92212ef0cb67546ae8f42be34168).
In `DOS_4040/opchnl` and `DOS_8250/opchnl`, `OR30` prefetches the first byte
through `RDBYT` and then unconditionally replaces `EOIOUT` with `RDYTLK`.
`GETBYT` has already wrapped the buffer pointer to zero. Subsequent reads
expose the final sector's `0, 2` link bytes and reread the payload. This time
the final-byte EOI survives because no OPEN initialization overwrites it.
The ordinary TALK paths consume that readiness state.

The compatibility adjustment belongs to the drive's transmit path, not raw
image extraction. Detection uses the ordinary stream's own sector count and
cursor, so interleaved REL reads cannot suppress its initial-EOF behavior.
REL record reads do not reproduce this ordinary-stream bug.
[`ieee_drive_test.c`](../../../fw/test/ieee_drive_test.c) checks both native
image types and all three ordinary file types, including reopening, the
two-byte threshold and interleaved REL reads on the same or another device.
[`drive_test.cpp`](../../../test/system/ieee/drive_test.cpp) checks eventual
EOF independently through CPU reads and passive production-FPGA wire traces.
These are source-derived regressions, not execution of a native drive ROM.

## ROM

PIA Addressing

Address | CRA (Bit 2) | CRB (Bit 2) | Read | Write
--------|-------------|-------------|------|-------
      0 |           1 |           x | PIBA | ORA
      0 |           0 |           x | DDRA | DDRA
      1 |           x |           x | CRA  | CRA
      2 |           x |           1 | PIBB | ORB
      2 |           x |           0 | DDRB | DDRB
      3 |           x |           x | CRB  | CRB

```
; cint1 Initialize I/O
...

; Configure PIA 1 Port B:
; PB0-3: KEYA-D (Select Key Row)
 E631   LDA #$0F
 E633   STA $E810 ; ORA = 0000_1111 (Key Row = F)
 
; Configures VIA Port B:
; PB0: NDAC (Input)
; PB1: NRFD (Output = 1)
; PB2: ATN  (Output = 1)
; PB3: CASS_WRITE (Output = 1)
; PB4: CASS2_MOTOR (Output = 1)
; PB5: VERT (Input)
; PB6: NRFD (Input)
; PB7: DAV (Input)
 E636   ASL       ; A = 0001_1110
 E637   STA $E840 ; ORB  = 0001_1110
 E63A   STA $E842 ; DDRB = 0001_1110

; Configure PIA 2 Port B
; PB0-7: DIO1-8
 E63D   STX $E822 ; ORB  = 1111_1111

; Configure VIA T1 High Order Counter
 E640   STX $E845 ; = FF

; 
 E643   LDA #$3D
 E645   STA $E813 ; CRB = 0011_1101
 E648   BIT $E812

 E64B   LDA #$3C
 E64D   STA $E821 ; CRA = 0011_1100
 E650   STA $E823 ; CRB = 0011_1100
 E653   STA $E811 ; CRA = 0011_1100
 E656   STX $E822 ; ORB = 1111_1111
 E659   LDA #$0E

; Send TALK Command on IEEE Bus
 F0D2 LDA #$40
 F0D4 BIT $20A9 ; BIT used as 2-byte jump that skips LDA #$20 (A9 20)

; *** Resyncing ***
; Send LISTEN Command on IEEE Bus
 F0D5   LDA #$20

; TALK/LISTEN continue here
 F0D7   PHA
 F0D8   LDA $E840 ; VIA
 F0DB   ORA #$02
 F0DD   STA $E840 ; VIA
 F0E0   LDA #$3C
 F0E2   STA $E821
 F0E5   BIT $A0
 F0E7   BEQ $F0FA
 F0E9   LDA #$34
 F0EB   STA $E811
 F0EE   JSR $F109 ; - Send Data On IEEE Bus
 F0F1   LDA #$00
 F0F3   STA $A0   ; Flag: IEEE Bus-Output Char. Buffered
 F0F5   LDA #$3C
 F0F7   STA $E811
 F0FA   PLA
 F0FB   ORA $D4   ; Current Device Number
 F0FD   STA $A5   ; Buffered Character for IEEE Bus
 F0FF   LDA $E840 ; VIA
 F102   BPL $F0FF
 F104   AND #$FB
 F106   STA $E840 ; VIA
```

## Reference

- [Commodore Peripheral Bus](https://www.pagetable.com/?p=1018)
  - [Part 1: IEEE-488](https://www.pagetable.com/?p=1023)
  - [Part 2: The TALK/LISTEN Layer](https://www.pagetable.com/?p=1031)
  - [Part 3: The Commodore DOS Layer](https://www.pagetable.com/?p=1038)
- [PET and the IEEE488 Bus](http://www.primrosebank.net/computers/pet/documents/PET_and_the_IEEE488_Bus_text.pdf)
- [The Hewlett-Packard Interface Bus (HP-IB)](https://www.hp9845.net/9845/tutorials/hpib/)
- ROM Disassembly
  - [Kernal 4.0](https://www.zimmers.net/anonftp/pub/cbm/src/pet/pet_rom4_disassembly.txt)
  - [4040](https://github.com/mist64/cbmsrc/tree/master/DOS_4040)
  - [8250](https://github.com/mist64/cbmsrc/tree/master/DOS_8250)
- Datasheets
  - [WDC W65C21](https://www.westerndesigncenter.com/wdc/documentation/w65c21.pdf)
  - [Rockwell R6520](http://archive.6502.org/datasheets/rockwell_r6520_pia.pdf)
  - [WDC W65C22](https://www.westerndesigncenter.com/wdc/documentation/w65c22.pdf)
