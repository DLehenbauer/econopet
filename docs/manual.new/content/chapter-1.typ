// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../components/manual.typ": note, warning

= General Description <ch-1>

== Introduction <ch-1-intro>

The EconoPET 40/8096 is an open hardware recreation of the Commodore PET/CBM
mainboard. It can be used to repair or upgrade a 2001, 30xx, 40xx, or 80xx
series machine, or run independently as a stand-alone computer with an HDMI
display and USB keyboard (see @fig-1-1 and @fig-1-2).

#figure(
  image(
    "/assets/images/overview/mainboard-replacement.jpg",
    alt: "Commodore CBM 8032 running with an EconoPET replacement mainboard",
    width: 48%,
  ),
  caption: [EconoPET as Mainboard Replacement],
) <fig-1-1>

#figure(
  image(
    "/assets/images/overview/standalone-setup.jpg",
    alt: "EconoPET mainboard operating stand-alone with an HDMI monitor and USB keyboard",
    width: 66%,
  ),
  caption: [EconoPET as Stand-Alone Computer],
) <fig-1-2>

This manual covers building, configuring, and installing the EconoPET 40/8096
mainboard. If you already have an assembled and flashed board, you may skip
@ch-2 and begin directly with @ch-3. The manual is organized as follows:

/ @ch-1.: Introduces the EconoPET 40/8096, lists its features and limitations,
  and summarizes safety and handling guidelines.
/ @ch-2.: Explains how to order PCBs and parts, assemble the through-hole
  components, and flash the initial bootloader.
/ @ch-3.: Covers initializing the microSD card, configuring jumpers and DIP
  switches, installing the board in a CBM/PET case, and stand-alone operation.

== Features <ch-1-features>

Functionally, the EconoPET 40/8096 hardware is most similar to the Universal
Dynamic PET v2 mainboard with a 64KB Expansion Memory Board installed:

- 96KB RAM (32KB base plus 64KB banked expansion)
- Compatible I/O:
  - IEEE-488 port
  - User Port (with optional +5V supply on pin 2)
  - Two cassette ports (with configurable device numbers)
- Native PET video generator:
  - Supports both 40 and 80 columns
  - Supports 9" (15 kHz) and 12" (20 kHz) monitors
  - Programmable CRTC (when using a 12" monitor only)
- Support for both US graphics and business keyboard layouts
- Small internal speaker

The EconoPET also adds modern conveniences:

- Menu-selectable ROM sets with 40/80-column switching
- 3.5mm audio jack (requires amplified speakers)
- USB-C port for use with an ANSI/ISO keyboard
- HDMI port for use with modern displays (720x480p at 60Hz)
- Updateable firmware via microSD card

For troubleshooting and hardware experimentation, the EconoPET breaks out most
board signals on pin headers.

== Limitations <ch-1-limitations>

Limitations of the EconoPET mainboard replacement include:

- The EconoPET is not compatible with expansion boards that connect to IC
  sockets (such as custom ROMs, RAM boards, or original SuperPET boards).
- The CRTC is only programmable when using a 12" monitor. When using a 9"
  monitor, the CRTC registers are read-only to prevent accidental damage.
- ROMs have been patched to fix bugs and support hardware combinations not
  originally produced by Commodore.
- Only US keyboards are supported currently. This applies to both USB
  keyboards and native PET keyboards.

Note that the EconoPET CPU operates at 3.3V instead of 5V logic levels, making
the EconoPET incompatible with original accessories that connect to the CPU
socket.

There are also no ROM ICs. ROMs are loaded from the microSD card to SRAM at
power-on. Custom ROMs can be loaded by editing `config.yaml` on the microSD
card, though firmware updates overwrite `config.yaml` and custom changes must
be reapplied afterward.

== Safety and Handling Guidelines <ch-1-safety>

Read these safety and handling guidelines before assembling, configuring, or
installing the EconoPET mainboard.

#warning[
  If you are not experienced with high-voltage electronics, seek guidance or
  supervision before proceeding. Always unplug the machine before opening it
  and be aware that the CRT monitor can retain a deadly high-voltage charge
  even when unplugged.

  PCBs can contain hazardous materials, including lead-based solder. Use
  appropriate personal protective equipment (PPE), and do not eat, drink, or
  smoke while handling PCBs. The monitor tube is under vacuum and may implode
  if physically damaged. The machine case may contain sharp metal edges.

  Soldering involves high heat, molten metal, fumes, and burn risk. Work in a
  ventilated area, wear safety glasses, keep flammables away, and unplug the
  iron when not in use.
]

Follow these handling and care precautions to protect both the EconoPET and
your original PET/CBM mainboard:

+ Hold the board by its edges when installing or servicing, and avoid flexing
  or bending the PCB.

+ Keep boards away from moisture, dust, direct sunlight, and extreme
  temperatures.

+ Be gentle with PCB-mounted connectors and use straight-on pressure when
  inserting or removing cables. The microSD card reader uses a push-to-eject
  mechanism.

+ Handle all boards using proper ESD precautions. Always work on an ESD-safe
  surface or wear a grounded wrist strap, avoid touching circuitry directly,
  and store boards in anti-static bags when not in use.

== Hardware Revisions and Errata <ch-1-revisions>

#warning[
  Hardware Rev. A is not perfect. Before ordering or building a board, review
  the currently tracked
  #link("https://github.com/DLehenbauer/econopet/issues?q=is%3Aissue%20label%3Arev-a%20label%3Aerrata")[Rev. A errata]
  on GitHub and understand that new issues may be discovered over time.
]

#note[
  Later board revisions (such as Rev. B) add hardware refinements including a
  50/60 Hz DIP switch for CRT refresh selection and legacy PET 2001 `VIDEO ON`
  (`SYNC`) interrupt timing. Verify your PCB revision silkscreen before
  downloading manufacturing files or firmware packages.
]
