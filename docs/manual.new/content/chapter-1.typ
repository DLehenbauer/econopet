// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../components/manual.typ": (
  chapter-header,
  chapter-overview,
  item-list,
  manual-figure,
  pdf-pagebreak,
  set-section-page,
  steps,
)

#set-section-page("1", number: 0)

#manual-figure(
  "1-1",
  "64-k Expansion Memory Board",
  "expansion-memory-board.png",
  alt: "64-k Expansion Memory Board with ribbon cable, 40-pin DIP connector, and power leads",
  id: "fig-1-1",
  width: 68%,
  full-page: true,
)

#pdf-pagebreak()

#chapter-header("I", "General Description", id: "ch-1")

== Introduction <ch-1-intro>

The Expansion Memory Board adds 64k-bytes of RAM to the CBM 8032 providing a
total of 96k-bytes of RAM. The expansion memory is mapped into main memory in
32k-byte blocks. Only one 32k-byte expansion block can reside in main memory at
one time.

The Expansion Memory Board is mounted in the CBM 8032 console by four mounting
brackets, and is connected to the computer by two power cables and one logic
cable.

Control of the expansion memory is through a register on the Expansion Memory
Board that provides selection of two 16k-byte blocks, write protection, and
enabling of the expansion memory. Additional bits in the register allow the
programmer to PEEK at I/O and screen memory.

The Expansion Memory Board was designed to be used by programmers that are
familiar with the internal software operations of the CBM 8032.

This manual contains installation and operating instructions for the Expansion
Memory Board (see #link(<fig-1-1>)[Figure 1-1]). The manual is organized as
follows:

#chapter-overview((
  ("Chapter 1.", [Contains a general description of the board, lists its contents and provides unpacking instructions.]),
  ("Chapter 2.", [Contains detailed installation instructions for the Expansion Memory Board.]),
  ("Chapter 3.", [Contains operating and programming information, and sample programs for the expansion memory.]),
))

#pdf-pagebreak()

== Package Contents <ch-1-package>

The Expansion Memory Board consists of the following items:

#item-list(
  [An Expansion Memory Board, part number 8032099],
  [User's Guide, part number 324008],
)

== Unpacking/Packing Instructions <ch-1-unpacking>

Inspect the carton containing the Expansion Memory Board before opening it. If
there is external damage, request that the carrier's agent be present when the
carton is opened. Save all packing materials.

Inspect each piece of the Expansion Memory Board as it is unpacked. If it is
damaged notify the carrier and the nearest Commodore sales office immediately.
Retain the shipping carton for the carrier's inspection. Verify that the
contents of the Expansion Memory Board match the items listed under
"Package Contents."

If an item of the Expansion Memory Board is to be reshipped to Commodore,
attach a tag to the item identifying the owner and the service or repair to the
item. Pack the item in the original packing material if available.

== Related Documents <ch-1-docs>

The following documents contain information relative to the Expansion Memory
Board:

#steps(
  [Commodore Business Computer User's Guide, Series 8000, part number 320894.],
  [User's Reference Manual, Commodore BASIC Version 4.0, part number 321604.],
  [MCS6500 Microcomputer Family Hardware Manual, MOS Technology, Inc., part
  number 6500-10A.],
)
