// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../../components/manual.typ": note, warning

#let chapter-one(
  jlcpcb-gerber-filename,
  jlcpcb-gerber-url,
  jlcpcb-bom-filename,
  jlcpcb-bom-url,
  jlcpcb-cpl-filename,
  jlcpcb-cpl-url,
  mouser-bom-filename,
  mouser-bom-url,
) = [
= Building an EconoPET <ch-1>

== Overview and Cost <ch-1-overview>

#note[
  Before ordering, review the current
  #link("https://github.com/DLehenbauer/econopet/issues?q=is%3Aissue%20label%3Arev-b%20label%3Aerrata")[known issues]
  and understand that new issues may be discovered over time.
]

Building an EconoPET requires ordering PCBs with SMT assembly from a
manufacturer, basic through-hole soldering skills, and flashing initial
firmware to the onboard microcontroller. Read through this entire chapter
before ordering parts to ensure you are comfortable with the full process.

The build process consists of four main steps:

+ Ordering PCBAs from JLCPCB (see #link(<ch-1-jlcpcb>)[Ordering PCBAs from JLCPCB])
+ Ordering through-hole parts from Mouser (see #link(<ch-1-mouser>)[Ordering Through-Hole Parts])
+ Soldering the through-hole components (see #link(<ch-1-assembly>)[Assembling the Board])
+ Installing the firmware (see #link(<ch-1-firmware>)[Initial Firmware Installation])

After completing the build steps, continue with the
#link("https://dlehenbauer.github.io/econopet/user-guide/")[EconoPET User's Guide]
to initialize firmware, configure the board, and install it in a PET/CBM.

The total cost to build an EconoPET fluctuates. The best way to get an accurate
estimate is to follow #link(<ch-1-jlcpcb>)[Ordering PCBAs from JLCPCB] and
#link(<ch-1-mouser>)[Ordering Through-Hole Parts] up to checkout, where you can
see an up-to-date total before placing an order.

== Ordering PCBAs from JLCPCB <ch-1-jlcpcb>

JLCPCB is a PCB manufacturer that offers low-volume SMT assembly (PCBA),
making it practical for prototyping and hobbyist builds. To place an order,
upload three manufacturing files to JLCPCB's website:

- #link(jlcpcb-gerber-url)[Gerber files]: Fabrication data for the PCB
- #link(jlcpcb-bom-url)[Bill of Materials]: List of SMT components to be assembled
- #link(jlcpcb-cpl-url)[Component Placement List]: Component locations and
  orientations for PCBA

After you submit the order, JLCPCB engineers review the fabrication and
assembly data and notify you if any issues arise. Once accepted, JLCPCB
fabricates the PCB, places and solders the SMT components, performs final
inspection, and ships the boards.

This project does not use JLCPCB's through-hole assembly service. You will
order the through-hole parts separately from Mouser and solder them yourself
when your PCBs arrive.

=== Minimum Quantities <ch-1-moq>

PCB fabrication and SMT assembly require fixed preparation work, including
DFM checks, panel and tool setup, feeder loading, and stencil preparation.
JLCPCB therefore enforces the minimum order quantities shown in @tbl-1-2.
Consider placing a small initial test order before committing to a larger
quantity.

#figure(
  kind: table,
  caption: [JLCPCB Minimum Order Quantities],
  table(
    columns: (1fr, auto),
    align: (left, left),
    table.header([Service], [Minimum Order]),
    [PCB fabrication], [5 PCBs],
    [SMT assembly], [2 assembled PCBs],
  ),
) <tbl-1-2>

=== Sourcing the FPGA <ch-1-fpga>

The Efinix FPGA used by the EconoPET (`T20Q144C3`) is not a standard JLCPCB
stock part. You must pre-purchase the FPGA through JLCPCB's Global Sourcing
service before finalizing your PCB/PCBA order. When you order through Global
Sourcing, JLCPCB purchases the part from a distributor (such as CoreStaff or
Digi-Key) and holds it in their warehouse until you submit an assembly order
that uses it.

=== Out-of-Stock Parts <ch-1-oos>

When you upload the BOM, JLCPCB checks inventory and warns you if any parts
are out of stock. If this occurs, you have the following options:

+ Buy idle parts if available. These are unused components previously
  purchased by other JLCPCB customers and already in JLCPCB's warehouse, so
  they can be used immediately.

+ Pre-order the part and wait for it to arrive at JLCPCB before completing
  your PCB/PCBA order. This avoids third-party distributor markups, but may
  require a minimum quantity and a longer lead time.

+ Substitute an equivalent part from JLCPCB's catalog when the part is a
  simple passive, such as a resistor or capacitor. An extra loading fee may
  apply.

+ As a last resort, source the part globally from another distributor, which is
  typically more expensive. Note that each BOM line must use a single source.
  For example, JLCPCB will not supply two SRAMs from its inventory and three
  from Digi-Key in the same order.

=== Ordering Procedure <ch-1-jlc-steps>

#note[
  To get a rough cost estimate before pre-ordering the FPGA, you can perform a
  dry run by uploading the Gerber, BOM, and CPL files to JLCPCB and stopping
  before checkout. Remember to add the cost of the through-hole parts from
  Mouser to your total estimate.
]

+ Create a JLCPCB account at #link("https://jlcpcb.com/")[jlcpcb.com].

+ Pre-order the FPGA using
  #link("https://jlcpcb.com/user-center/smtPrivateLibrary/orderParts/?global=1")[JLCPCB
  Global Sourcing]. Search for manufacturer part number `T20Q144C3`, pick a
  distributor, and order one unit per assembled board (at least 2 units for the
  minimum PCBA order). Open your cart, select the *Global Sourcing Parts* tab,
  check the `T20Q144C3` row, and complete checkout.

+ Open JLCPCB's #link("https://cart.jlcpcb.com/quote")[Instant Quote page],
  click *Add Gerber File*, and upload
  #link(jlcpcb-gerber-url)[#raw(jlcpcb-gerber-filename)]. Choose your PCB
  quantity and keep the standard defaults (2-layer FR-4 TG135, 1.6mm
  thickness, 1oz outer copper, HASL surface finish, green solder mask, white
  silkscreen, tented vias, flying probe test).

+ Enable the *PCB Assembly* toggle and select your PCBA quantity. Keep the
  default assembly options (Economic PCBA, Top Side assembly, JLCPCB tooling
  holes, Customer parts selection).

+ Click *Next* through the PCB preview to the BOM/CPL upload page. Upload
  #link(jlcpcb-bom-url)[#raw(jlcpcb-bom-filename)] and
  #link(jlcpcb-cpl-url)[#raw(jlcpcb-cpl-filename)], then click *Process BOM &
  CPL*.

+ Review the BOM table for pricing and stock availability. If any part is out
  of stock, click the table row (not the magnifying glass) to choose idle
  parts or pre-ordering, then click *Next* to open the Component Placement
  preview.

+ Sanity-check component placement and orientation on the preview, then click
  *Next* to proceed to the Quote & Order tab.

+ Select the customs category *Research / Education / DIY / Entertainment*
  (HS Code 902300), click *Save To Cart* (your cart will show both PCB
  fabrication and PCB assembly), and click *Secure Checkout* to place the
  order.

== Ordering Through-Hole Parts <ch-1-mouser>

The through-hole components listed in @tbl-1-3 are hand-soldered onto the PCB
after your assembled boards arrive from JLCPCB. All items can be sourced from
Mouser using #link(mouser-bom-url)[#raw(mouser-bom-filename)], though several
generic parts are often cheaper in bulk from other suppliers:

- Break-away pin headers (2.54mm pitch, 1x and 2x)
- Jumper caps (2.54mm pitch)
- Right-angle menu button
- Self-adhesive nylon PCB mounting pillars
- DC power jack

If you buy pin headers from Mouser, consider ordering a few spares because
cutting headers to exact lengths is easy to mismeasure on the first try.

#figure(
  kind: table,
  caption: [#link(mouser-bom-url)[Through-Hole Bill of Materials (Mouser)]],
  table(
    columns: (auto, auto, 1fr),
    align: (left, center, left),
    table.header([Mouser Part], [Qty], [Description]),
    [#link("https://www.mouser.com/ProductDetail/955-W65C02S6TPG-14")[`955-W65C02S6TPG-14`]], [1], [W65C02S CPU (DIP-40). Do not substitute.],
    [#link("https://www.mouser.com/ProductDetail/955-W65C21N6TPG-14")[`955-W65C21N6TPG-14`]], [2], [W65C21N PIA (DIP-40). Do not substitute.],
    [#link("https://www.mouser.com/ProductDetail/955-W65C22N6TPG-14")[`955-W65C22N6TPG-14`]], [1], [W65C22N VIA (DIP-40). Do not substitute.],
    [#link("https://www.mouser.com/ProductDetail/571-1-2199299-5")[`571-1-2199299-5`]], [4], [DIP-40 IC socket],
    [#link("https://www.mouser.com/ProductDetail/571-6403849")[`571-6403849`]], [1], [PET power connector],
    [#link("https://www.mouser.com/ProductDetail/649-1012937893603BLF")[`649-1012937893603BLF`]], [1], [Longer pins for PET Video/Keyboard],
    [#link("https://www.mouser.com/ProductDetail/665-AT1220TT9R")[`665-AT1220TT9R`]], [1], [Internal PCB-mounted speaker],
    [#link("https://www.mouser.com/ProductDetail/490-SJ-43504-SMT-TR")[`490-SJ-43504-SMT-TR`]], [1], [3.5mm audio jack],
    [#link("https://www.mouser.com/ProductDetail/490-DS04-254-1L-03BK")[`490-DS04-254-1L-03BK`]], [1], [3-position DIP switch],
    [#link("https://www.mouser.com/ProductDetail/737-MSA-G")[`737-MSA-G`]], [1], [Jumper shunt (User Port video or +5V)],
    [#link("https://www.mouser.com/ProductDetail/642-MJTP1117")[`642-MJTP1117`]], [1], [Right-angle push button (MENU)],
    [#link("https://www.mouser.com/ProductDetail/710-613012243121")[`710-613012243121`]], [2], [PMOD connectors (6x2, right angle)],
    [#link("https://www.mouser.com/ProductDetail/710-61201621621")[`710-61201621621`]], [1], [Shrouded SWD/JTAG connector (8x2 pin)],
    [#link("https://www.mouser.com/ProductDetail/806-KLDX-0202-B")[`806-KLDX-0202-B`]], [1], [DC power jack (for stand-alone use)],
    [#link("https://www.mouser.com/ProductDetail/144-LCBSBM-7-01A-RT")[`144-LCBSBM-7-01A-RT`]], [4], [Self-adhesive nylon PCB mounting pillars],
    [#link("https://www.mouser.com/ProductDetail/232-25PK2200MEFC125X")[`232-25PK2200MEFC125X`]], [2], [2200uF 25V low-ESR electrolytic capacitors (`C111` and `C112`)],
    [#link("https://www.mouser.com/ProductDetail/649-1012937892001BLF")[`649-1012937892001BLF`]], [1], [1x20 header strip (5V, 6V, 9V, Menu, and Cassette)],
    [#link("https://www.mouser.com/ProductDetail/649-68001-203HLF")[`649-68001-203HLF`]], [1], [1x3 header (User Port video or +5V select)],
    [#link("https://www.mouser.com/ProductDetail/649-1012938195001BLF")[`649-1012938195001BLF`]], [1], [2x25 header strip (Bus Expansion)],
    [#link("https://www.mouser.com/ProductDetail/649-1012938192401BLF")[`649-1012938192401BLF`]], [4], [2x12 header strips (MCU, User Port, IEEE, KeyEx, and 5V PWR)],
  ),
) <tbl-1-3>

== Assembling the Board <ch-1-assembly>

Read the
#link("https://dlehenbauer.github.io/econopet/user-guide/#ch-1-safety")[Safety and Handling Guidelines]
in the EconoPET User's Guide before soldering. If you ordered your boards
with SMT assembly from JLCPCB, the
surface-mount components are already installed and only the through-hole
sockets, connectors, switches, capacitors, and optional breakouts remain.

=== Recommended Assembly Order <ch-1-order>

The back of the PCB lists a suggested assembly order sorted roughly by
component height (shortest first). The exact sequence is not critical, and
you may omit optional header breakouts and add them later.

=== Component Orientation <ch-1-orientation>

Most through-hole parts are symmetrical or keyed, but verify the orientation
of these parts before soldering:

- *ICs and IC sockets:* Align the notch with the silkscreen (notch toward the
  top edge of the board).
- *DIP switch:* Orient so the `ON` side faces toward the FPGA, matching the
  silkscreen.
- *Polarized capacitors (`C110`, `C111`, `C112`):* Align the longer, positive
  (`+`) lead with the PCB's `+` marking. `C110` provides multiple hole patterns
  for optional additional power-supply filtering and is normally unpopulated.
- *Shrouded SWD/JTAG connector:* Orient the keying notch toward the HDMI
  connector, matching the silkscreen.

=== Header Splitting and Keying <ch-1-headers>

Several connectors are supplied as break-away header strips. Cut the strips
between pins with side cutters or a razor saw. The following diagrams show
the cutting plan for one board and identify the resulting segments by
connector reference and function. Keep any unused segments as spares.

*Strip 1: 1x36 header with longer pins*

#warning[
  Use the 1x36 header with *longer mating pins* for the native PET video and
  keyboard connectors. The standard 1x header strips are too short and must
  not be substituted.
]

Cut the special 1x36 strip as shown, then remove the marked keying pins with
needle-nose pliers:

```text
               cut                                       cut
                v                                         v
|      J7       |                   J5                    |      Unused       |
|     VIDEO     |                Keyboard                 |   Keep as spare   |
|------ 7 ------|------------------ 20 -------------------|-------- 9 --------|
| O _ O O O O O | O _ O O O O O O O O O O O O O O O O O O | O O O O O O O O O |
    ^               ^
 remove          remove
  (key)           (key)
```

*Strip 2: 1x20 header*

```text
          cut    cut        cut        cut             cut
           v      v          v          v               v
|   J11    | J23  |   J27    |   J28    |      J15      |      J16      |
| 9V POWER | MENU | 6V POWER | 5V POWER | CASS_A_HEADER | CASS_B_HEADER |
|---1x2----|-1x2--|---1x2----|---1x2----|------1x6------|------1x6------|
|   O O    | O O  |   O O    |   O O    |  O O O O O O  |  O O O O O O  |
```

*Strip 3: 1x3 header*

```text
|     J12     |
| VIDEO_OR_5V |
|-----1x3-----|
|    O O O    |
```

*Strip 4: 2x25 header*

```text
|                         J4                        |
|                   BUS_EXPANSION                   |
|------------------------2x25-----------------------|
| O O O O O O O O O O O O O O O O O O O O O O O O O |
| O O O O O O O O O O O O O O O O O O O O O O O O O |
```

*Strip 5: 2x12 header*

```text
                       cut
                        v
|          J14          |     Unused    |
|      USER_HEADER      | Keep as spare |
|----------2x11---------|------2x1------|
| O O O O O O O O O O O |       O       |
| O O O O O O O O O O O |       O       |
```

*Strip 6: 2x12 header*

```text
                     cut
                      v
|          J9         |     Unused    |
|       FPGA_MCU      | Keep as spare |
|---------2x10--------|------2x2------|
| O O O O O O O O O O |      O O      |
| O O O O O O O O O O |      O O      |
```

*Strip 7: 2x12 header*

```text
                   cut
                    v
|        J20        |     Unused    |
|    IEEE_HEADER    | Keep as spare |
|--------2x9--------|------2x3------|
| O O O O O O O O O |     O O O     |
| O O O O O O O O O |     O O O     |
```

*Strip 8: 2x12 header*

```text
        cut               cut
         v                 v
|  J10   |       J19       |     Unused    |
| 5V PWR |   KEYBOARD_EX   | Keep as spare |
|--2x3---|-------2x8-------|------2x1------|
| O O O  | O O O O O O O O |       O       |
| O O O  | O O O O O O O O |       O       |
```

*PET power connector (9-pin, 3.93mm pitch):* Remove pins 3 and 4 to key the
connector:

```text
         Power
|--------- 9 ---------|
| O O _ _ O O O O O O |
      ^ ^
    remove
    (key)
```

=== Final Inspection <ch-1-inspect>

Before applying power for the first time:

- Inspect all solder joints for bridges and cold joints.
- Verify the orientation of all ICs, sockets, and polarized capacitors.
- Confirm that keyed headers and connectors match the silkscreen.
- Use a multimeter to check for obvious shorts across the power rails.

== Initial Firmware Installation <ch-1-firmware>

Routine firmware upgrades are performed by copying files onto the microSD
card. However, a newly built board (or a board with a corrupted bootloader)
requires a one-time USB bootloader install first:

+ Initialize a microSD card with the firmware archive (see
  #link("https://dlehenbauer.github.io/econopet/#ch-2-sd")[Initializing the microSD Card]
  in the EconoPET User's Guide).
+ Install `bootloader.uf2` over USB-C using the procedure below.
+ Allow the EconoPET to reboot and automatically finish updating its firmware
  from the microSD card.

=== Installing the Bootloader <ch-1-bootloader>

#warning[
  To avoid powering a CBM/PET CRT without firmware installed (which can cause
  a bright spot and damage the CRT), perform the initial bootloader install
  with the EconoPET board outside the machine using an external 9V DC supply.
]

+ Remove the EconoPET from the CBM/PET if it is installed.

+ Insert the prepared microSD card into the EconoPET.

+ Connect a USB cable from the EconoPET's USB-C port to your computer.

+ Enter flash mode: press and hold the `FLASH` button, apply 9V power to the
  EconoPET (via the DC power jack or the 2-pin 9V breakout), wait a couple of
  seconds, and release `FLASH`.

+ Wait for the EconoPET to appear on your computer as a USB mass-storage
  drive named `RPI-RP2`.

+ Drag and drop `bootloader.uf2` (from the unzipped firmware archive) onto
  the `RPI-RP2` drive.

+ Wait for the EconoPET to reboot and complete the firmware update from the
  microSD card. The green Status LED blinks rapidly during the update, and a
  short 4-note success beep plays when the update finishes.

After this one-time step, future firmware updates are performed by updating
the files on the microSD card.

== Getting Help <ch-1-help>

If you run into trouble or have questions about building an EconoPET, open an
issue on #link("https://github.com/DLehenbauer/econopet/issues")[GitHub] or
visit the
#link("https://www.facebook.com/groups/214556078753960")[Commodore PET/CBM Enthusiasts]
group on Facebook.
]
