// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../../components/manual.typ": note, warning
#import "../../components/microsd.typ": microsd-initialization
#import "../../theme/common.typ": site-asset-link

#let component-map = "/assets/images/assembly/mainboard-assembly-top.svg"
#let assembly-site = "https://dlehenbauer.github.io/econopet/assembly-guide"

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
= Before Starting <ch-1>

== Scope and Prerequisites <ch-1-overview>

This manual describes the parts, files, and procedures required to order,
assemble, inspect, and initialize the EconoPET mainboard.

#note[
  Review the current
  #link("https://github.com/DLehenbauer/econopet/issues?q=is%3Aissue%20label%3Arev-b%20label%3Aerrata")[known issues]
  before ordering. Additional issues may be discovered over time.
]

The EconoPET build process requires ordering assembled PCBs from JLCPCB,
basic through-hole soldering, and initial firmware installation. The reader
is advised to review the complete manual before ordering parts and
confirm that they are comfortable with the required skills, tools, costs,
procedures, and safety precautions.

The following tools and supplies are required to assemble the EconoPET mainboard:

- A temperature-controlled, ESD-safe soldering station with a 1-2 mm chisel
  tip. Start at approximately 330 C (625 F) for leaded solder or 360 C (680 F)
  for lead-free solder.
- Electronics-grade flux-core solder (rosin or no-clean), 0.5-0.8 mm in
  diameter. Use 63/37 tin-lead solder where permitted, or lead-free SAC305
  solder.
- Electronics-grade rosin or no-clean flux. Do not use acid or plumbing flux.
- A brass wool tip cleaner or damp soldering sponge.
- Desoldering braid (solder wick) or a solder sucker.
- Flush-cut side cutters and needle-nose pliers.
- A digital multimeter with continuity testing.
- Safety glasses and suitable solder fume extraction.

A PCB holder, magnifying lamp, and larger chisel tip are useful but not
required.

The following additional items are required to install the firmware:

- A host computer with access to the EconoPET firmware archive.
- A microSD card with a capacity of at least 8 GB but less than 1 TB.
- A microSD card reader compatible with the host computer.
- A USB data cable connecting the host computer to the EconoPET mainboard's
  USB-C port.
- An external 9 V DC power supply.

== Safety and Handling <ch-1-safety>

#warning[
  Soldering involves high heat, molten metal, toxic or irritating fumes, and
  burn hazards. PCBs and solder may contain hazardous substances, including
  lead.
]

Observe the following safety and handling procedures during assembly:

+ Work in a ventilated area.

+ Keep flammable materials away from the soldering work area.

+ Wear safety glasses.

+ Unplug the soldering iron when it is not in use.

+ Wear appropriate personal protective equipment when handling PCBs and
   soldering materials.

+ Do not eat, drink, or smoke while handling PCBs and soldering materials.

+ Do not flex or bend the PCB.

+ Work on an ESD-safe surface or wear a grounded wrist strap.

+ Store the EconoPET mainboard in an anti-static bag when it is not in use.

Installing the EconoPET mainboard in a PET/CBM places the installer in close
proximity to exposed high voltage and other hazards. Before opening the
computer, read the complete
#link("https://dlehenbauer.github.io/econopet/user-guide/#ch-1-safety")[Safety and Handling Guidelines]
and
#link("https://dlehenbauer.github.io/econopet/user-guide/#ch-2-install")[installation procedure]
in the EconoPET User's Guide.

== Build Flow

The build process has four phases:

+ Order the assembled PCBs and through-hole components (see #link(<ch-1-jlcpcb>)[Ordering Parts])
+ Prepare the connector and header components (see #link(<ch-1-headers>)[Preparing Components])
+ Assemble and inspect the EconoPET mainboard (see #link(<ch-1-assembly>)[Assembling the Mainboard])
+ Install the initial firmware (see #link(<ch-1-firmware>)[Initial Firmware Installation])

After completing these steps, continue with the
#link("https://dlehenbauer.github.io/econopet/user-guide/")[EconoPET User's Guide]
to configure the EconoPET mainboard and install it in a PET/CBM.

== Cost and Lead Time

The cost of an EconoPET build fluctuates with supplier pricing, inventory, and
shipping. Costs and scheduling requirements are addressed before the ordering
procedures in the next chapter.

= Ordering Parts <ch-1-jlcpcb>

The build requires two independent orders: PCB fabrication and SMT assembly
from JLCPCB, and through-hole components from Mouser. Begin by pre-purchasing
the FPGAs from JLCPCB. The PCBA order can be placed after JLCPCB confirms
that the FPGAs have arrived in its warehouse. The Mouser order may be placed
in parallel with FPGA delivery or PCBA production.

#note[
  To estimate the cost before pre-ordering the FPGAs, upload the manufacturing
  files to JLCPCB and proceed through the quote process without completing
  checkout. Add the cost of the through-hole components from Mouser to the
  estimate.
]

== Ordering PCB Fabrication and SMT Assembly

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

==== Placing the PCBA Order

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

== Ordering Through-Hole Components <ch-1-mouser>

The assembled PCBs require the through-hole components listed in @tbl-1-3. The
BOM quantities cover the through-hole components for assembling a single board.
The procedure after the table describes uploading the BOM file to Mouser as an
alternative to manual entry. Mouser provides a quantity multiplier when ordering
for multiple boards.

#note[
  Break-away headers do not always separate at the intended location.
  Ordering spare pin headers is recommended.
]

#block(breakable: false)[
#figure(
  kind: table,
  caption: [#link(mouser-bom-url)[Through-Hole Bill of Materials (Mouser)]],
  table(
    columns: (auto, auto, 1fr),
    align: (left, center, left),
    table.header([Mouser Part], [Qty], [Description]),
    [#link("https://www.mouser.com/ProductDetail/490-SJ-43504-SMT-TR")[`490-SJ-43504-SMT-TR`]], [1], [3.5mm audio jack],
    [#link("https://www.mouser.com/ProductDetail/490-DS04-254-1L-03BK")[`490-DS04-254-1L-03BK`]], [1], [3-position DIP switch],
    [#link("https://www.mouser.com/ProductDetail/642-MJTP1117")[`642-MJTP1117`]], [1], [Right-angle push button (MENU)],
    [#link("https://www.mouser.com/ProductDetail/571-1-2199299-5")[`571-1-2199299-5`]], [4], [DIP-40 IC socket],
    [#link("https://www.mouser.com/ProductDetail/710-613012243121")[`710-613012243121`]], [2], [PMOD connectors (6x2, right angle)],
    [#link("https://www.mouser.com/ProductDetail/649-1012937892001BLF")[`649-1012937892001BLF`]], [1], [1x20 header strip (5V, 6V, 9V, Menu, and Cassette)],
    [#link("https://www.mouser.com/ProductDetail/649-68001-203HLF")[`649-68001-203HLF`]], [1], [1x3 header (User Port video or +5V select)],
    [#link("https://www.mouser.com/ProductDetail/649-1012938195001BLF")[`649-1012938195001BLF`]], [1], [2x25 header strip (Bus Expansion)],
    [#link("https://www.mouser.com/ProductDetail/649-1012938192401BLF")[`649-1012938192401BLF`]], [4], [2x12 header strips (MCU, User Port, IEEE, KeyEx, and 5V PWR)],
    [#link("https://www.mouser.com/ProductDetail/649-1012937893603BLF")[`649-1012937893603BLF`]], [1], [Longer pins for PET Video/Keyboard],
    [#link("https://www.mouser.com/ProductDetail/665-AT1220TT9R")[`665-AT1220TT9R`]], [1], [Internal PCB-mounted speaker],
    [#link("https://www.mouser.com/ProductDetail/710-61201621621")[`710-61201621621`]], [1], [Shrouded SWD/JTAG connector (8x2 pin)],
    [#link("https://www.mouser.com/ProductDetail/806-KLDX-0202-B")[`806-KLDX-0202-B`]], [1], [DC power jack (for stand-alone use)],
    [#link("https://www.mouser.com/ProductDetail/571-6403849")[`571-6403849`]], [1], [PET power connector],
    [#link("https://www.mouser.com/ProductDetail/232-25PK2200MEFC125X")[`232-25PK2200MEFC125X`]], [2], [2200uF 25V low-ESR electrolytic capacitors (`C111` and `C112`)],
    [#link("https://www.mouser.com/ProductDetail/955-W65C02S6TPG-14")[`955-W65C02S6TPG-14`]], [1], [W65C02S CPU (DIP-40). Do not substitute.],
    [#link("https://www.mouser.com/ProductDetail/955-W65C21N6TPG-14")[`955-W65C21N6TPG-14`]], [2], [W65C21N PIA (DIP-40). Do not substitute.],
    [#link("https://www.mouser.com/ProductDetail/955-W65C22N6TPG-14")[`955-W65C22N6TPG-14`]], [1], [W65C22N VIA (DIP-40). Do not substitute.],
    [#link("https://www.mouser.com/ProductDetail/737-MSA-G")[`737-MSA-G`]], [1], [Jumper shunt (User Port video or +5V)],
    [#link("https://www.mouser.com/ProductDetail/144-LCBSBM-7-01A-RT")[`144-LCBSBM-7-01A-RT`]], [4], [Self-adhesive nylon PCB mounting pillars],
  ),
) <tbl-1-3>
]

Use Mouser's BOM tool to load the parts and quantities:

+ Download #link(mouser-bom-url)[#raw(mouser-bom-filename)].

+ Open the #link("https://www.mouser.com/bomtool/")[Mouser BOM Tool (FORTE)].

+ Sign in to a My Mouser account or create one.

+ Select *Upload Spreadsheet* and click *Choose File*.

+ Select the downloaded CSV file and click *Upload My Spreadsheet*.

+ If prompted to map columns, select *Mouser Part Number* for the part numbers
  and *Quantity 1* for the quantities. Verify that the imported parts and
  quantities match @tbl-1-3.

Review stock availability and pricing. Use the following procedure to purchase
the parts:

+ Click *Select All* at the top of the table in Mouser.

+ If building more than one board, increase the multiplier next to
  *Buy selected items* to the number of boards.

+ Click the green *Buy selected items* button, then complete checkout.

= Preparing Components <ch-1-preparation>

The SMT components are already installed on the assembled PCBs. Prepare and
identify the through-hole components before beginning soldering.

== Header Splitting and Keying <ch-1-headers>

Several connectors are cut from break-away header strips. Referring to @tbl-1-3,
use side cutters or a razor saw for the cuts. Retain unused segments as spares.

=== PET Video and Keyboard Headers <ch-1-pet-headers>

#note[
  Use the 1x36 header with *longer mating pins* for `J7` (PET video) and `J5`
  (PET keyboard). The standard 1x headers are too short.
]

+ Cut the 1x36 strip at the marked locations to make `J7` (1x7) and `J5`
  (1x20). Retain the remaining 9 positions as a spare.

+ Using needle-nose pliers, remove the marked keying pin from each segment.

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

=== Other Single-Row Headers <ch-1-single-row-headers>

Use standard 1x header strips for the remaining single-row connectors.

+ Cut the 1x20 strip at the marked locations to make `J11`, `J23`, `J27`, and
  `J28` (1x2 each), and `J15` and `J16` (1x6 each).

  ```text
            cut    cut        cut        cut             cut
             v      v          v          v               v
  |   J11    | J23  |   J27    |   J28    |      J15      |      J16      |
  | 9V POWER | MENU | 6V POWER | 5V POWER | CASS_A_HEADER | CASS_B_HEADER |
  |---1x2----|-1x2--|---1x2----|---1x2----|------1x6------|------1x6------|
  |   O O    | O O  |   O O    |   O O    |  O O O O O O  |  O O O O O O  |
  ```

+ Use the 1x3 strip uncut for `J12` (User Port video or +5V selection).

  ```text
  |     J12     |
  | VIDEO_OR_5V |
  |-----1x3-----|
  |    O O O    |
  ```

=== Double-Row Headers <ch-1-double-row-headers>

Use the 2x25 strip uncut and cut four 2x12 strips as shown below.

+ Use the 2x25 strip uncut for `J4` (bus expansion).

  ```text
  |                         J4                        |
  |                   BUS_EXPANSION                   |
  |------------------------2x25-----------------------|
  | O O O O O O O O O O O O O O O O O O O O O O O O O |
  | O O O O O O O O O O O O O O O O O O O O O O O O O |
  ```

+ Cut one 2x12 strip for `J14` (2x11, User Port). Retain the remaining 2x1
  segment as a spare.

  ```text
                         cut
                          v
  |          J14          |     Unused    |
  |      USER_HEADER      | Keep as spare |
  |----------2x11---------|------2x1------|
  | O O O O O O O O O O O |       O       |
  | O O O O O O O O O O O |       O       |
  ```

+ Cut a second 2x12 strip for `J9` (2x10, MCU). Retain the remaining 2x2
  segment as a spare.

  ```text
                       cut
                        v
  |          J9         |     Unused    |
  |       FPGA_MCU      | Keep as spare |
  |---------2x10--------|------2x2------|
  | O O O O O O O O O O |      O O      |
  | O O O O O O O O O O |      O O      |
  ```

+ Cut a third 2x12 strip for `J20` (2x9, IEEE-488). Retain the remaining 2x3
  segment as a spare.

  ```text
                     cut
                      v
  |        J20        |     Unused    |
  |    IEEE_HEADER    | Keep as spare |
  |--------2x9--------|------2x3------|
  | O O O O O O O O O |     O O O     |
  | O O O O O O O O O |     O O O     |
  ```

+ Cut a fourth 2x12 strip for `J10` (2x3, 5V power) and `J19` (2x8, keyboard
  extension). Retain the remaining 2x1 segment as a spare.

  ```text
          cut               cut
           v                 v
  |  J10   |       J19       |     Unused    |
  | 5V PWR |   KEYBOARD_EX   | Keep as spare |
  |--2x3---|-------2x8-------|------2x1------|
  | O O O  | O O O O O O O O |       O       |
  | O O O  | O O O O O O O O |       O       |
  ```

== PET Power Connector <ch-1-pet-power>

The PET power connector at `J8` has 9 positions at a 3.93mm pitch. Use
needle-nose pliers to key it as follows:

+ Remove positions 3 and 4 from the left, as shown below.

  ```text
           Power
  |--------- 9 ---------|
  | O O _ _ O O O O O |
        ^ ^
      remove
      (key)
  ```

= Assembling the Mainboard <ch-1-assembly>

== Safety and Assembly Preparation

Review the safety and handling precautions in #link(<ch-1-overview>)[Before
Starting]. Verify that the header and connector segments have been prepared as
described in
#link(<ch-1-headers>)[Preparing Components].

#figure(
  kind: image,
  site-asset-link(component-map, assembly-site)[
    #image(
      component-map,
      alt: "Top view of the EconoPET mainboard showing through-hole component locations and designators",
      width: 100%,
    )
  ],
  caption: [Through-Hole Component Locations (Top View) (#site-asset-link(component-map, assembly-site)[full-size SVG])],
) <fig-4-1>

== Recommended Assembly Order <ch-1-order>

The back of the PCB lists a suggested assembly order, roughly from shortest to
tallest component. Use @fig-4-1 to locate the components.

=== Component Orientation <ch-1-orientation>

Verify the orientation of the following through-hole components before
soldering:

- *ICs and IC sockets:* Orient each notch upward toward the top edge of the
  board, matching the silkscreen.
- *DIP switch:* Orient the `ON` side upward toward the FPGA, matching the
  silkscreen.
- *Polarized capacitors:* Orient the negative stripe rightward toward the
  PCB's striped area, matching the silkscreen. The longer, positive lead
  goes through the square pad.
- *Shrouded SWD/JTAG connector:* Orient the keying notch downward toward the
  HDMI connector, matching the silkscreen.

The remaining through-hole components are symmetrical or have unambiguous
orientation. Install and solder the components in the following order:

+ Install the 3.5mm audio jack at `J21`. Orient the jack opening rightward
   toward the board edge, matching the silkscreen.

+ Install the 3-position DIP switch at `SW3`. Orient the `ON` side upward toward
   the FPGA, matching the silkscreen.

+ Install the right-angle MENU button at `SW5`. Orient the actuator rightward
   toward the board edge, matching the silkscreen.

+ Install 40-pin DIP sockets at `U1`, `U11`, `U12`, and `U13`. Orient each
   socket notch upward toward the top edge of the board, matching the
   silkscreen.

+ Install the two right-angle 2x6 PMOD sockets at `J17` and `J18`. Orient each
   mating opening downward toward the bottom edge of the board, matching the
   silkscreen.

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
  shown in #link(<ch-1-pet-headers>)[PET Video and Keyboard Headers].

+ Install the 1x20 PET keyboard header at `J5`. Match the keying-pin positions
  shown in #link(<ch-1-pet-headers>)[PET Video and Keyboard Headers].

+ Install the internal speaker at `LS1`.

+ Install the 2x8 shrouded SWD/JTAG connector at `J22`. Orient the keying
  notch downward toward the HDMI connector, matching the silkscreen.

+ Install the DC power jack at `J13`. Orient the jack opening leftward toward
   the board edge, matching the silkscreen.

+ Install the 9-pin PET power connector at `J8`. Remove the marked keying pins
  as described in #link(<ch-1-pet-power>)[PET Power Connector] before soldering.

+ Install the 2200uF capacitors at `C111` and `C112`. Orient the negative
  stripe rightward toward the PCB's striped area, matching the silkscreen.
  Insert the longer, positive lead through the square pad and the shorter,
  negative lead through the round pad. `C110` is normally unpopulated.

= Final Inspection and IC Installation <ch-1-inspect>

Before applying power, perform the following checks:

- Inspect all solder joints for bridges and cold joints.
- Verify the orientation of all ICs, sockets, and polarized capacitors.
- Confirm that keyed headers and connectors match the silkscreen.
- Use a multimeter to check for obvious shorts across the power rails.

Install the four 40-pin ICs after all inspection checks pass:

+ Install the W65C02S CPU at `U1`. Orient its notch upward toward the top edge
  of the board, matching the silkscreen.

+ Install the W65C21N PIA devices at `U11` and `U12`. Orient each IC notch
  upward toward the top edge of the board, matching the silkscreen.

+ Install the W65C22N VIA at `U13`. Orient its notch upward toward the top edge
  of the board, matching the silkscreen.

+ Verify that all four ICs are seated fully and their notches align with the
  socket notches.

= Initial Firmware Installation <ch-1-firmware>

Routine firmware upgrades are performed by copying files to the microSD card.
A newly built EconoPET mainboard first requires a one-time USB bootloader installation.
The installation procedure requires the following items:

- A freshly prepared microSD card initialized with the firmware archive (see
  #link(<ch-1-sd>)[Initializing the microSD Card])
- The `bootloader.uf2` file from the firmware archive
- A USB data cable matching the host computer's USB port and the EconoPET
  mainboard's USB-C port
- A host computer
- A 9V DC supply

== Initializing the microSD Card <ch-1-sd>

#microsd-initialization()

== Installing the Bootloader <ch-1-bootloader>

If installed in a PET/CBM, remove the EconoPET mainboard.

#warning[
  Perform the following procedure with the EconoPET mainboard outside the
  PET/CBM and powered by an external 9V DC supply. Powering a PET/CBM CRT
  without installed firmware may produce a bright spot and damage the CRT.
]

Install the bootloader using the following procedure:

+ Insert a freshly prepared microSD card containing the contents of the
  firmware archive into the EconoPET mainboard.

+ Connect the host computer to the EconoPET mainboard's USB-C port using the
  USB data cable.

+ Apply 9V DC to the EconoPET mainboard through the DC power jack or 2-pin 9V
  breakout.

+ Press and hold `FLASH`. While holding `FLASH`, press and release `RUN`, then
  release `FLASH`.

+ Wait for the host computer to detect a USB mass-storage drive named
  `RPI-RP2`.

+ Copy `bootloader.uf2` from the firmware archive to the `RPI-RP2` drive.

+ Wait for the EconoPET mainboard to reboot and complete the update from the
  microSD card. The green Status LED blinks rapidly during the update. An
  ascending four-note chime indicates that the update is complete.

= Getting Help <ch-1-help>

For assistance with an EconoPET build, open an issue on
#link("https://github.com/DLehenbauer/econopet/issues")[GitHub] or visit the
#link("https://www.facebook.com/groups/214556078753960")[Commodore PET/CBM Enthusiasts]
group on Facebook.
]
