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

This chapter describes the parts, files, and procedures required to order,
assemble, and initialize the EconoPET mainboard.

#note[
  Review the current
  #link("https://github.com/DLehenbauer/econopet/issues?q=is%3Aissue%20label%3Arev-b%20label%3Aerrata")[known issues]
  before ordering. Additional issues may be discovered over time.
]

The EconoPET build process requires ordering assembled PCBs from JLCPCB, basic
through-hole soldering, and initial firmware installation on the onboard
microcontroller. Review the complete chapter before ordering parts to confirm
that the required tools, procedures, and safety precautions are understood.

The build process consists of four main steps:

+ Ordering assembled PCBs from JLCPCB (see #link(<ch-1-jlcpcb>)[Ordering PCBAs from JLCPCB])
+ Ordering through-hole parts from Mouser (see #link(<ch-1-mouser>)[Ordering Through-Hole Parts])
+ Soldering the through-hole components (see #link(<ch-1-assembly>)[Assembling the Board])
+ Installing the firmware (see #link(<ch-1-firmware>)[Initial Firmware Installation])

After completing these steps, continue with the
#link("https://dlehenbauer.github.io/econopet/user-guide/")[EconoPET User's Guide]
to configure the EconoPET mainboard and install it in a PET/CBM.

The total cost of an EconoPET build fluctuates. For an accurate estimate,
follow #link(<ch-1-jlcpcb>)[Ordering PCBAs from JLCPCB] and
#link(<ch-1-mouser>)[Ordering Through-Hole Parts] through checkout to see an
up-to-date total before placing an order.

== Ordering PCBAs from JLCPCB <ch-1-jlcpcb>

JLCPCB provides low-volume SMT assembly, making it practical for prototype
and hobbyist builds. The following three manufacturing files are required for
an assembly order:

- #link(jlcpcb-gerber-url)[Gerber files]: Fabrication data for the PCB
- #link(jlcpcb-bom-url)[Bill of Materials]: List of SMT components to assemble
- #link(jlcpcb-cpl-url)[Component Placement List]: Component locations and
  orientations for PCBA

After the order is submitted, JLCPCB reviews the fabrication and assembly
data and reports any issues. Once the order is accepted, the PCBs are
fabricated, the SMT components are placed and soldered, and the completed
boards are inspected and shipped.

Through-hole components are not installed by JLCPCB. These components must be
ordered separately from Mouser and installed after the assembled PCBs arrive.

=== Minimum Quantities <ch-1-moq>

PCB fabrication and SMT assembly require fixed preparation work, including
DFM checks, panel and tool setup, feeder loading, and stencil preparation.
JLCPCB therefore enforces the minimum order quantities shown in @tbl-1-2.
Place an initial test order before ordering a larger quantity.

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

At the minimum quantities, 2 of the 5 fabricated PCBs are assembled. The other
3 PCBs are shipped bare, without SMT components.

=== Sourcing the FPGA <ch-1-fpga>

The Efinix FPGA used by the EconoPET (`T20Q144C3`) is not a standard JLCPCB
stock part. Pre-purchase the FPGA through JLCPCB's Global Sourcing service
before finalizing the PCB/PCBA order. JLCPCB purchases the part from a
distributor, such as CoreStaff or Digi-Key, and holds it in its warehouse
until an assembly order that uses it is submitted.

=== Out-of-Stock Parts <ch-1-oos>

After the BOM is uploaded, JLCPCB checks inventory and reports any
out-of-stock parts. The following sourcing options are available:

+ Purchase idle parts if available. These are unused components previously
  purchased by other JLCPCB customers and already in JLCPCB's warehouse, so
  they can be used immediately.

+ Pre-order the part and wait for it to arrive at JLCPCB before completing the
  PCB/PCBA order. This option avoids distributor markups but may require a
  minimum quantity and longer lead time.

+ Substitute an equivalent part from JLCPCB's catalog when the part is a
  simple passive component, such as a resistor or capacitor. An additional
  loading fee may apply.

+ As a last resort, source the part globally from another distributor. This is
  typically more expensive. Be aware that each BOM line must use a single
  source. For example, JLCPCB will not supply two SRAMs from its inventory and
  three from Digi-Key in the same order.

=== Ordering Procedure <ch-1-jlc-steps>

==== Pre-purchasing the FPGAs

Referring to #link(<ch-1-fpga>)[Sourcing the FPGA], pre-purchase the FPGAs as
follows:

+ Create a JLCPCB account at #link("https://jlcpcb.com/")[jlcpcb.com].

+ Open
  #link("https://jlcpcb.com/user-center/smtPrivateLibrary/orderParts/?global=1")[JLCPCB
  Global Sourcing].

+ Search for manufacturer part number `T20Q144C3`.

+ Choose a distributor and order one FPGA per assembled board.

+ Verify that the order includes at least 2 FPGAs for the minimum PCBA order.

+ Open the cart and select the *Global Sourcing Parts* tab.

+ Select the `T20Q144C3` row.

+ Complete checkout.

==== Ordering the Assembled PCBs

After JLCPCB confirms that the FPGAs have arrived in its warehouse use
the following procedure to place the PCBA order:

+ Open JLCPCB's #link("https://cart.jlcpcb.com/quote")[Instant Quote page].

+ Click *Add Gerber File* and upload
  #link(jlcpcb-gerber-url)[#raw(jlcpcb-gerber-filename)].

+ Select the PCB quantity.

+ Change the surface finish from *OSP* to *HASL (with lead)*.

+ Retain the other standard defaults (2-layer FR-4 TG135, 1.6mm thickness, 1oz
  outer copper, green solder mask, white silkscreen, tented vias, flying probe
  test).

+ Enable the *PCB Assembly* toggle and select the PCBA quantity.

+ Select the default assembly options (Economic PCBA, Top Side assembly,
  JLCPCB tooling holes, Customer parts selection).

+ Click *Next* to advance through the PCB preview to the BOM/CPL upload page.

+ Upload #link(jlcpcb-bom-url)[#raw(jlcpcb-bom-filename)] and
  #link(jlcpcb-cpl-url)[#raw(jlcpcb-cpl-filename)].

+ Click *Process BOM & CPL*.

+ Review the BOM for pricing and stock availability.

+ For each out-of-stock part, click the table row (not the magnifying glass)
  and select idle parts or pre-ordering.

+ Click *Next* to open the Component Placement preview.

+ Verify component placement and orientation in the preview.

+ Click *Next* to proceed to the Quote & Order tab.

+ Select the customs category *Research / Education / DIY / Entertainment*
  (HS Code 902300).

+ Click *Save To Cart*.

+ Verify that the cart contains both PCB fabrication and PCB assembly.

+ Click *Secure Checkout* and complete the order.

== Ordering Through-Hole Parts <ch-1-mouser>

The assembled PCBs require the through-hole components listed in @tbl-1-3.
All items are available from Mouser through
#link(mouser-bom-url)[#raw(mouser-bom-filename)]. The following generic parts
may be less expensive in quantity from other suppliers:

- Break-away pin headers (2.54mm pitch, 1x and 2x)
- Jumper caps (2.54mm pitch)
- Right-angle menu button
- Self-adhesive nylon PCB mounting pillars
- DC power jack

#note[
  Break-away headers do not always separate at the intended location.
  Ordering spare pin headers is recommended.
]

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
in the EconoPET User's Guide before soldering. The SMT components are already
installed on the assembled PCBs. The through-hole sockets, connectors,
switches, capacitors, and optional breakouts remain to be installed.

=== Recommended Assembly Order <ch-1-order>

The back of the PCB lists a suggested assembly order, roughly from shortest to
tallest component. Prepare the header segments as described in
#link(<ch-1-headers>)[Header Splitting and Keying] before installing them.
Install and solder the components in the following order:

+ Install the 3.5mm audio jack at `J21`.

+ Install the 3-position DIP switch at `SW3`. Orient the `ON` side toward the
   FPGA.

+ Install the right-angle MENU button at `SW5`. Orient the actuator toward the
   board edge.

+ Install 40-pin DIP sockets at `U1`, `U11`, `U12`, and `U13`. Align each
   socket notch with the corresponding silkscreen marking.

+ Install the two right-angle 2x6 PMOD sockets at `J17` and `J18`. Orient each
   socket so that the mating opening faces away from the board.

+ Install the 2x25 bus expansion header at `J4`.

+ Install the 2x3 5V power header at `J10`.

+ Install the 2x10 MCU header at `J9`.

+ Install the 2x11 User Port header at `J14`.

+ Install the 2x8 keyboard extension header at `J19`.

+ Install the 2x9 IEEE-488 header at `J20`.

+ Install the four 1x2 headers at `J11`, `J23`, `J27`, and `J28`.

+ Install the two 1x6 cassette headers at `J15` and `J16`.

+ Install the 1x3 User Port video/5V selection header at `J12`.

+ Install the 1x7 PET video header at `J7`. Match the keying-pin positions
   shown in #link(<ch-1-headers>)[Header Splitting and Keying].

+ Install the 1x20 PET keyboard header at `J5`. Match the keying-pin
   positions shown in #link(<ch-1-headers>)[Header Splitting and Keying].

+ Install the internal speaker at `LS1`.

+ Install the 2x8 shrouded SWD/JTAG connector at `J22`. Orient the keying
   notch toward the HDMI connector.

+ Install the DC power jack at `J13`.

+ Install the 9-pin PET power connector at `J8`. Remove pins 3 and 4 as
   described in #link(<ch-1-headers>)[Header Splitting and Keying] before
   soldering.

+ Install the 2200uF capacitors at `C111` and `C112`. Align the longer,
   positive lead with the PCB's `+` marking.

After soldering and final inspection, insert the W65C02S CPU at `U1`, W65C21N
PIA devices at `U11` and `U12`, and W65C22N VIA at `U13`. Align each IC notch
with the corresponding socket notch.

=== Component Orientation <ch-1-orientation>

Verify the orientation of the following through-hole components before
soldering:

- *ICs and IC sockets:* Align each notch with the silkscreen notch at the top
  edge of the board.
- *DIP switch:* Orient the `ON` side toward the FPGA, matching the
  silkscreen.
- *Polarized capacitors (`C110`, `C111`, `C112`):* Align the longer, positive
  (`+`) lead with the PCB's `+` marking. `C110` provides additional mounting
  patterns for optional power-supply filtering and is normally unpopulated.
- *Shrouded SWD/JTAG connector:* Orient the keying notch toward the HDMI
  connector, matching the silkscreen.

The remaining through-hole components are symmetrical or have unambiguous
orientation.

=== Header Splitting and Keying <ch-1-headers>

Several connectors are cut from break-away header strips. Referring to @tbl-1-3,
use the following procedure to cut and key the strips for one board.

*Strip 1: 1x36 header with longer pins*

#note[
  Use the 1x36 header with *longer mating pins* for the native PET video and
  keyboard connectors. The standard 1x header strips are too short and must
  not be substituted.
]

+ Cut the 1x36 strip at the marked locations using side cutters or a razor saw.

+ Using needle-nose pliers, remove the marked keying pins.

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

+ Cut the 1x20, 1x3, 2x25, and 2x12 header strips at the marked locations using
  side cutters or a razor saw.

+ Retain all unused segments as spares.

The PET power connector has 9 positions at a 3.93mm pitch. Use the following
procedure to key the connector:

+ Using needle-nose pliers, remove pins 3 and 4.

```text
         Power
|--------- 9 ---------|
| O O _ _ O O O O O O |
      ^ ^
    remove
    (key)
```

=== Final Inspection <ch-1-inspect>

Before applying power, perform the following checks:

- Inspect all solder joints for bridges and cold joints.
- Verify the orientation of all ICs, sockets, and polarized capacitors.
- Confirm that keyed headers and connectors match the silkscreen.
- Use a multimeter to check for obvious shorts across the power rails.

== Initial Firmware Installation <ch-1-firmware>

Routine firmware upgrades are performed by copying files to the microSD card.
A newly built EconoPET mainboard or one with a corrupted bootloader first
requires a one-time USB bootloader installation. The installation procedure
requires the following items:

- A microSD card initialized with the firmware archive (see
  #link("https://dlehenbauer.github.io/econopet/#ch-2-sd")[Initializing the microSD Card]
  in the EconoPET User's Guide)
- The `bootloader.uf2` file from the firmware archive
- A USB cable
- A host computer
- A 9V DC supply

=== Installing the Bootloader <ch-1-bootloader>

Install the bootloader using the following procedure:

+ If installed in a PET/CBM, remove the EconoPET mainboard.

+ Insert the prepared microSD card into the EconoPET mainboard.

+ Connect the USB cable to the EconoPET mainboard's USB-C port and the host
  computer.

#warning[
  Perform the following procedure with the EconoPET mainboard outside the
  PET/CBM and powered by an external 9V DC supply. Powering a PET/CBM CRT
  without installed firmware may produce a bright spot and damage the CRT.
]

+ Press and hold the `FLASH` button.

+ Apply 9V DC to the EconoPET mainboard through the DC power jack or 2-pin 9V
  breakout.

+ Wait two seconds, then release the `FLASH` button.

+ Wait for the host computer to detect a USB mass-storage drive named
  `RPI-RP2`.

+ Copy `bootloader.uf2` from the firmware archive to the `RPI-RP2` drive.

+ Wait for the EconoPET mainboard to reboot and complete the update from the
  microSD card. The green Status LED blinks rapidly during the update. A
  four-note beep indicates that the update is complete.

After this one-time installation, update the firmware by replacing the files
on the microSD card.

== Getting Help <ch-1-help>

For assistance with an EconoPET build, open an issue on
#link("https://github.com/DLehenbauer/econopet/issues")[GitHub] or visit the
#link("https://www.facebook.com/groups/214556078753960")[Commodore PET/CBM Enthusiasts]
group on Facebook.
]
