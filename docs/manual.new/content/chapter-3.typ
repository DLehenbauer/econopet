// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../components/manual.typ": callout

= Operation <ch-3>

== Introduction <ch-3-intro>

The following paragraphs describe the operation and programming of the
Expansion Memory Board. Included in this chapter is a description of the memory
control register and a sample program for handling interrupts.

=== Memory Mapping <ch-3-mapping>

Expansion memory can be mapped into main memory addresses \$8000 through
\$FFFF. See @fig-3-1. Only two of the 16k expansion blocks can reside in main
memory at _one time_. This provides an additional 32k bytes of memory to the
user.

Selection of the expansion blocks is by bits 2 and 3 of the expansion memory
control register. Each 16k block has a 16k alternate that can be selected by
bits 2 and 3 of the control register.

Main memory addresses \$8000 through \$BFFF can only be mapped by expansion
blocks 0 or 1. Main memory addresses \$C000 through \$FFFF can only be mapped
by expansion blocks 2 or 3.

#figure(
  image(
    "/assets/images/expansion-memory-mapping.svg",
    alt: "Diagram mapping 8032 Main Memory (0 to 64K) to Expansion Memory Blocks 0 and 1 ($8000 to $BFFF) and Blocks 2 and 3 ($C000 to $FFFF)",
    width: 96%,
  ),
  caption: [Expansion Memory Mapping],
) <fig-3-1>

== Programming the Expansion Memory Board <ch-3-programming>

The user may choose to write his own programs to operate the Expansion Memory
Board. A sample program is included in this chapter.

=== Control Register <ch-3-control-reg>

Control of the expansion memory is through a memory control register on the
Expansion Memory Board located at address \$FFF0. The memory control register
provides selection of 16k-byte blocks, write protection, enabling the expansion
memory, I/O peek through and screen peek through. Because the memory control
register is write only, a copy of the register should be kept in the lower 32k
of main memory.

@fig-3-2 depicts the functions of the memory control register. The paragraphs
following it describe these functions in detail.

#figure(
  image(
    "/assets/images/expansion-memory-control-register.svg",
    alt: "Bit diagram of the Expansion Memory Control Register at Address $FFF0",
    width: 92%,
  ),
  caption: [Expansion Memory Control Register],
) <fig-3-2>

*Control Register Bit 7* - When equal to 1, enables the expansion memory. When
bit 7 equal to 0, expansion memory is disabled. Bit 7 defaults to 0 on power up.

*Control Register Bit 6* - When equal to 1, I/O peek through is enabled.

*Control Register Bit 5* - When equal to 1, screen peek through is enabled.

*Control Register Bit 4* - Reserved.

*Control Register Bit 3* - When equal to 1, block 3 (16k-byte) is selected.
When equal to 0, block 2 (16k-byte) is selected.

*Control Register Bit 2* - When equal to 1, block 1 (16k-byte) is selected.
When equal to 0, block 0 (16k-byte) is selected.

*Control Register Bit 1* - When equal to 1, addresses \$C000 through \$FFFF on
the Expansion Memory Board only are write protected. I/O is not write protected
if I/O peek through is enabled. When equal to 0, the addresses are not write
protected.

*Control Register Bit 0* - When equal to 1, addresses \$8000 through \$BFFF on
the Expansion Memory Board only are write protected. The screen is not write
protected if screen peek through is enabled. When equal to 0, the addresses are
not write protected.

=== I/O Handling <ch-3-io>

I/O in the CBM 8032 consists of the following five devices:

+ A 6520 PIA at \$E810
+ A 6520 PIA at \$E820
+ A 6522 PIA at \$E840
+ A CRT controller at \$E880
+ Screen memory at \$8000 through \$87FF

These five I/O devices may be accessed in two ways. The first way is to simply
switch out the expansion memory and restore main memory. This may be already
accomplished by the memory manager software when a CBM I/O subroutine is
called.

The second way (necessary when a RAM-loaded application program accesses I/O)
uses the I/O peek through feature. Bit 6 of the control register enables I/O
peek through.

#callout(kind: "note")[
  When using the I/O peek through, ensure that the currently running subroutine
  does not reside over the top of the peek through.
]

Accessing screen memory is accomplished in the same way as accessing the other
I/O devices. When accessed, screen memory is seen as 25 lines of 80 columns.
The data is stored row-wise as sequential bytes.

The CRT display circuitry cannot directly display out of the expansion RAM. A
suggested memory manager function is to page whole screen-fulls of data out of
the expansion RAM.

=== Interrupt Processing <ch-3-interrupts>

The 6502 microprocessor is designed for a simple system architecture in which
the lower 32k of the address space is RAM and the upper 32k is ROM. This allows
the microprocessor to fetch the starting address of the first instruction out
of ROM upon reset. The result is that three hardware vectors are stored in
addresses \$FFFA - \$FFFF.

The memory manager must accomplish the following functions:

+ Ensure that there is a valid address at each ROM address in the two 16k
  expansion blocks that are active. The only exception is if interrupts are
  disabled by a SEI instruction executed before bit 7 is set to a 1.

+ To avoid being interrupted when changing a vector, execute a SEI.

+ The ROM interrupt vectors in the CBM point to routines in ROM which are not
  accessible when the expansion memory is selected. For that reason, the memory
  manager should a) set the vectors to point at a routine that switches to main
  memory mode, b) call the interrupt service routine, and c) restore the
  expansion memory mode.

=== Interrupt Handler Program <ch-3-handler>

The following sample program (Refer to @tbl-3-1) handles interrupts and passes
control to the ROM routines for processing. The global variable MEMMAP contains
the current contents of the control register. The user program must first call
the INIT routine to load the 6502 interrupt vectors into the expansion RAM.
After that, interrupts are pre-processed by the subroutines NMI and IRQ.
Interrupts are exited by RTIP.

#figure(
  kind: table,
  caption: [Interrupt Handler Program],
  ```
; INITIALIZE INTERRUPT PROCESS
;
; ASSUME MEMMAP SETUP
;
INIT    SEI
        LDA MEMMAP
        STA $FFF0
;
; INIT USER IRQ VECTOR
;
        LDA #<IRQ
        STA $FFFE
        LDA #>IRQ
        STA $FFFF
;
; INIT USER NMI VECTOR
;
        LDA #<NMI
        STA $FFFA
        LDA #>NMI
        STA $FFFB

        CLI
;
        RTS
;
; PROCESS IRQ
;
IRQ     STA TMPA                        ; PRESERVE .A
;
        PLA
        PHA
        STA TMPPS
;
        LDA #%00000000
        STA $FFF0
;
; PUSH RETURN FROM INTERRUPT ADDRESS
;
        LDA #>RTIP
        PHA
        LDA #<RTIP
        PHA
;
        LDA TMPPS
        PHA                             ; PUSH DUMMY STATUS
;
        LDA TMPA                        ; RESTORE .A
;
; GO TO ROM IRQ SERVICE
;
        JMP ($FFFE)
;
; PROCESS NMI
;
NMI     STA TMPA                        ; PRESERVE .A
;
        PLA
        PHA
        STA TMPPS
;
        LDA #%00000000
        STA $FFF0
;
; PUSH RETURN FROM INTERRUPT ADDRESS
;
        LDA #>RTIP
        PHA
        LDA #<RTIP
        PHA
;
        LDA TMPPS
        PHA                             ; PUSH DUMMY STATUS
;
        LDA TMPA
;
; GO TO ROM IRQ SERVICE
;
        JMP ($FFFA)
;
; RETURN FROM INTERRUPT PROCESS
;
RTIP    PHA
;
; MAP BACK TO ORIGINAL RAM
;
        LDA MEMMAP
        STA $FFF0
;
; RESTORE OLD .A
;
        PLA
;
; BACK TO USER
;
        RTI
        .END
        .LIB MONITOR
  ```,
) <tbl-3-1>
