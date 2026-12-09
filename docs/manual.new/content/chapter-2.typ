// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../components/manual.typ": (
  callout,
  chapter-header,
  item-list,
  manual-figure,
  pdf-pagebreak,
  set-section-page,
  steps,
)

#pdf-pagebreak()
#set-section-page("2", number: 1)

#chapter-header("II", "Installation", id: "ch-2")

== Introduction <ch-2-intro>

The following paragraphs describe the tools and procedures required to install
the Expansion Memory Board into a Commodore Model 8032 computer.

== Tools Required <ch-2-tools>

The following tools are required to install the Expansion Memory Board:

#item-list(
  [Phillips screwdriver],
  [A 4/40 Allen wrench],
  [IC puller],
)

== Installation Procedure <ch-2-procedure>

Referring to #link(<fig-2-1>)[Figure 2-1], use the following procedure to
install the Expansion Memory Board:

#callout(kind: "warning")[
  Turn power OFF at the CBM 8032 and ALL peripherals by removing the power
  cords from the power outlets. Failure to heed this warning may result in
  death or injury to personnel.
]

#steps(
  start: 1,
  [Use a Phillips screwdriver to remove the two mounting screws under each side
  of the CBM 8032 front cover.],
  [Gently lift the top of the computer and support the top with the metal
  support rod found in the bottom front of the case.],
  [Use an IC puller to remove the 6502 microprocessor from location UB14 on the
  main logic board. The location on the board is marked "UB14."],
  [Insert the 40-pin DIP connector of the logic cable into UB14. Ensure that
  the connector is inserted so that the cable runs toward the front of the
  computer.],
)

#callout(kind: "note")[
  Pin 8 of the logic-cable DIP connector (which connects to the UB14
  6502-microprocessor socket) is intentionally cut off.
]

#pdf-pagebreak()

#steps(
  start: 5,
  [Connect the short power cable to pin location J10 on the main logic board.],
  [Connect the long power cable to pin location J11 on the main logic board.],
  [Position the Expansion Memory Board in the CBM 8032 using the four mounting
  brackets on the Expansion Memory Board. See #link(<fig-2-1>)[Figure 2-1] for
  placement.],
)

#callout(kind: "note")[
  The left-hand mounting brackets fit over the inside edge of the heatsink. The
  right-hand mounting brackets fit over the right-hand edge of the CBM 8032
  case.

  The slot in the right-hand edge of the Expansion Memory Board must line up
  with the "boss" (or supporting rib) inside the top, right-hand edge of the
  case. Failure to properly locate the board may result in damage. Some cases
  may not have a boss.
]

Gently lower the top of the computer case, watching to make sure the boss fits
in the slot on the right side of the Expansion Memory Board. When the board is
properly situated, re-open the computer and support the top of the case.

#steps(
  start: 8,
  [Using a 4/40 Allen wrench, tighten the Allen screws on the mounting brackets.
  Be sure the Expansion Memory Board is securely mounted in the CBM 8032.],
  [Close the cover of the CBM 8032 and replace the screws under the front
  cover.],
  [Turn power on to the CBM 8032 and peripherals.],
)

#pdf-pagebreak()

#manual-figure(
  "2-1",
  "Expansion Memory Board Installation",
  "expansion-board-installation.png",
  alt: "Expansion Memory Board installed inside the CBM 8032 showing J10, UB14 (under board), J11, mounting brackets, and slot",
  id: "fig-2-1",
  width: 92%,
  full-page: true,
)
