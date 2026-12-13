// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../components/manual.typ": note, warning

= Building an EconoPET <ch-2>

== Overview and Cost <ch-2-overview>

#warning[
  Rev. A is not perfect. Before ordering, review the currently tracked
  #link("https://github.com/DLehenbauer/econopet/issues?q=is%3Aissue%20label%3Arev-a%20label%3Aerrata")[known issues]
  and understand that new issues may be discovered over time.
]

Building an EconoPET requires ordering PCBs with SMT assembly from a
manufacturer, basic through-hole soldering skills, and flashing initial
firmware to the onboard microcontroller. Read through this entire chapter
before ordering parts to ensure you are comfortable with the full process.

The build process consists of four main steps:

+ Ordering PCBs and SMT assembly from JLCPCB (see #link(<ch-2-jlcpcb>)[Ordering PCBs from JLCPCB])
+ Ordering through-hole parts from Mouser (see #link(<ch-2-mouser>)[Ordering Through-Hole Parts])
+ Assembling the through-hole components (see #link(<ch-2-assembly>)[Assembling the Board])
+ Installing the initial bootloader and firmware (see #link(<ch-2-firmware>)[Initial Firmware Installation])

The total cost to build an EconoPET fluctuates with component pricing,
shipping, and tariffs. The best way to get an accurate estimate is to follow
#link(<ch-2-jlcpcb>)[Ordering PCBs from JLCPCB] and
#link(<ch-2-mouser>)[Ordering Through-Hole Parts] up to checkout, where you
can see an up-to-date total before placing an order. As a rough guideline,
@tbl-2-1 breaks down the per-board cost of a February 2025 order (prior to
later US import tariff changes). Items marked with `*` are one-time setup
fees that amortize toward zero with higher volume orders.

#figure(
  kind: table,
  caption: [Representative Per-Board Build Cost Breakdown],
  table(
    columns: (1fr, auto, auto),
    align: (left, right, right),
    table.header([Item], [Cost], [Percentage]),
    [TH DIP ICs], [\$48.45], [36.61%],
    [TH Other Components], [\$23.09], [17.45%],
    [PCBA Global Sourcing (FPGA)], [\$15.99], [12.08%],
    [Tax], [\$12.25], [9.25%],
    [PCBA Components], [\$8.06], [6.09%],
    [Shipping from JLCPCB], [\$7.57], [5.72%],
    [PCBA Loading Fee\*], [\$4.80], [3.63%],
    [Shipping from Mouser], [\$3.26], [2.47%],
    [Tariff], [\$2.35], [1.77%],
    [PCB], [\$2.16], [1.63%],
    [PCBA SMT Assembly], [\$1.63], [1.23%],
    [PCBA Setup Fee\*], [\$1.60], [1.21%],
    [PCB Engineering Fee\*], [\$0.80], [0.60%],
    [PCBA Stencil\*], [\$0.30], [0.23%],
    [PCBA Special Component Fee], [\$0.03], [0.02%],
    [*Total*], [*\$132.34*], [],
  ),
) <tbl-2-1>

== Ordering PCBs from JLCPCB <ch-2-jlcpcb>

JLCPCB is a PCB manufacturer that offers low-volume SMT assembly (PCBA),
making it practical for prototyping and hobbyist builds. To place an order,
upload three manufacturing files to JLCPCB's website:

- #link("https://dlehenbauer.github.io/econopet/downloads/EconoPET_408096_A.zip")[Gerber files (`EconoPET_408096_A.zip`)]:
  Fabrication data for the PCB
- #link("https://dlehenbauer.github.io/econopet/downloads/jlcpcb-rev-a-bom.csv")[Bill of Materials (`jlcpcb-rev-a-bom.csv`)]:
  List of SMT components to be assembled
- #link("https://dlehenbauer.github.io/econopet/downloads/jlcpcb-rev-a-cpl.csv")[Component Placement List (`jlcpcb-rev-a-cpl.csv`)]:
  Component locations and orientations for PCBA

After you submit the order, JLCPCB engineers review the fabrication and
assembly data and notify you if any issues arise. Once accepted, JLCPCB
fabricates the PCB, places and solders the SMT components, performs final
inspection, and ships the boards.

This project does not use JLCPCB's through-hole assembly service. You will
order the through-hole parts separately from Mouser and solder them yourself
when your PCBs arrive.

=== Minimum Quantities <ch-2-moq>

PCB fabrication and SMT assembly involve fixed setup work (CAM checks, drill
setup, feeder loading, and stencil creation), so JLCPCB enforces the minimum
order quantities listed in @tbl-2-2. Place a small initial test order to
verify the build before committing to a larger quantity.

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
) <tbl-2-2>

=== Sourcing the FPGA <ch-2-fpga>

The Efinix FPGA used by the EconoPET (`T20Q144C3`) is not a standard JLCPCB
stock part. You must pre-purchase the FPGA through JLCPCB's Global Sourcing
service before finalizing your PCB/PCBA order. When you order through Global
Sourcing, JLCPCB purchases the part from a distributor (such as CoreStaff or
Digi-Key) and holds it in their warehouse until you submit an assembly order
that uses it.

=== Out-of-Stock Parts <ch-2-oos>

When you upload the BOM, JLCPCB checks inventory and warns you if any parts
are out of stock. If this occurs, you have two options:

+ Buy "idle parts" (extra parts pre-ordered by other JLCPCB customers) if
  available. Idle parts are already in JLCPCB's warehouse and can be used
  immediately.

+ Pre-order the part and wait for it to arrive at JLCPCB before finalizing
  your PCB/PCBA order. Pre-ordering avoids third-party distributor markups
  but may carry a minimum order quantity and lead time.

=== Ordering Procedure <ch-2-jlc-steps>

#note[
  To get a rough cost estimate before pre-ordering the FPGA, you can perform a
  dry run by uploading the Gerber, BOM, and CPL files to JLCPCB and stopping
  before checkout. Remember to add the cost of the through-hole parts from
  Mouser to your total estimate.
]

+ Create a JLCPCB account at #link("https://jlcpcb.com/")[jlcpcb.com].

+ Pre-order the FPGA using
  #link("https://jlcpcb.com/user-center/smtPrivateLibrary/orderParts/?global=1")[JLCPCB Global Sourcing].
  Search for manufacturer part number `T20Q144C3`, pick a distributor, and
  order one unit per assembled board (at least 2 units for the minimum PCBA
  order; CoreStaff has previously offered a price break at 5+ units). Open
  your cart, select the *Global Sourcing Parts* tab, check the `T20Q144C3`
  row, and complete checkout.

+ Open JLCPCB's #link("https://cart.jlcpcb.com/quote")[Instant Quote page],
  click *Add Gerber File*, and upload `EconoPET_408096_A.zip`. Choose your PCB
  quantity and keep the standard defaults (2-layer FR-4 TG135, 1.6mm
  thickness, 1oz outer copper, HASL surface finish, green solder mask, white
  silkscreen, tented vias, flying probe test).

+ Enable the *PCB Assembly* toggle and select your PCBA quantity. Keep the
  default assembly options (Economic PCBA, Top Side assembly, JLCPCB tooling
  holes, Customer parts selection).

+ Click *Next* through the PCB preview to the BOM/CPL upload page. Upload
  `jlcpcb-rev-a-bom.csv` and `jlcpcb-rev-a-cpl.csv`, then click
  *Process BOM & CPL*.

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

== Ordering Through-Hole Parts <ch-2-mouser>

The through-hole components listed in @tbl-2-3 are hand-soldered onto the PCB
after your assembled boards arrive from JLCPCB. All items can be sourced from
Mouser, though several generic parts are often cheaper in bulk from other
suppliers:

- Break-away pin headers (2.54mm pitch, 1x and 2x)
- Jumper caps (2.54mm pitch)
- Small tactile push buttons and right-angle menu button
- Self-adhesive nylon PCB mounting pillars
- DC power jack (5.5mm OD / 2.1mm ID)

If you buy pin headers from Mouser, consider ordering a few spares because
cutting headers to exact lengths is easy to mismeasure on the first try.

#figure(
  kind: table,
  caption: [Through-Hole Bill of Materials (Mouser)],
  table(
    columns: (auto, auto, auto, 1fr),
    align: (left, left, center, left),
    table.header([Mfr Part Number], [Mouser Part], [Qty], [Description]),
    [#link("https://www.westerndesigncenter.com/wdc/documentation/w65c02s.pdf")[`W65C02S6TPG-14`]], [`955-W65C02S6TPG-14`], [1], [W65C02S CPU (DIP-40). Do not substitute other 6502 variants.],
    [#link("https://www.westerndesigncenter.com/wdc/documentation/w65c21.pdf")[`W65C21N6TPG-14`]], [`955-W65C21N6TPG-14`], [2], [W65C21N PIA (DIP-40). Do not substitute W65C21S (lacks current-limiting resistors).],
    [#link("https://www.westerndesigncenter.com/wdc/documentation/w65c22.pdf")[`W65C22N6TPG-14`]], [`955-W65C22N6TPG-14`], [1], [W65C22N VIA (DIP-40). Do not substitute W65C22S (lacks current-limiting resistors).],
    [#link("https://www.mouser.com/datasheet/3/893/1/AS6C1008_Mar_2023V1.2.pdf")[`AS6C1008-55PCN`]], [`913-AS6C1008-55PCN`], [1], [128KB SRAM (DIP-32, 55ns)],
    [`1-2199299-5`], [`571-1-2199299-5`], [4], [DIP-40 IC socket (optional, recommended)],
    [`DILB32P-223TLF`], [`649-DILB32P223TLF`], [1], [DIP-32 IC socket (optional, recommended)],
    [`640384-9`], [`571-6403849`], [1], [PET power connector (optional if stand-alone)],
    [`10129378-936003BLF`], [`649-10129378936003BLF`], [1], [36x1 header: PET keyboard/video (optional if stand-alone)],
    [`AT-1220-TT-9-R`], [`665-AT1220TT9R`], [1], [Internal PCB-mounted speaker (optional)],
    [`SJ-43504-SMT-TR`], [`490-SJ-43504-SMT-TR`], [1], [3.5mm audio jack (required for sound)],
    [`DS04-254-1L-02BK`], [`490-DS04-254-1L-02BK`], [1], [2-position DIP switch (display and keyboard config)],
    [`MSA-G`], [`737-MSA-G`], [1], [Jumper shunt (User Port video or +5V)],
    [`MJTP1117`], [`642-MJTP1117`], [1], [Right-angle push button (MENU)],
    [`PTS636SK43 LFS`], [`611-PTS636SK43LFS`], [4], [Push buttons: FLASH and RUN required, RESET and NMI optional],
    [`10129381-950002BLF`], [`649-10129381950002BLF`], [2], [25x2 header: bus, user, MCU, 5V, menu (optional breakouts)],
    [`10129381-940002BLF`], [`649-10129381940002BLF`], [1], [20x2 header: IEEE, KeyEx (optional breakouts)],
    [`613012243121`], [`710-613012243121`], [2], [PMOD connectors (6x2, right angle, optional)],
    [`61201621621`], [`710-61201621621`], [1], [Shrouded SWD/JTAG connector (8x2 pin, optional)],
    [`10129378-910002BLF`], [`649-10129378910002BLF`], [2], [10x1 header: User Port config (required) and cassette/6V/9V (optional)],
    [`SC1628`], [`358-SC1628`], [1], [32GB microSD card (known good; other cards may work)],
    [`RASPC722X`], [`502-RASPC722X`], [1], [DC power jack (optional, for stand-alone use)],
    [`LCBSBM-7-01A-RT`], [`144-LCBSBM-7-01A-RT`], [2-4], [Self-adhesive nylon PCB mounting pillars (4 if stand-alone)],
    [`EEU-FM1V331`], [`667-EEU-FM1V331`], [1], [330uF 35V low-ESR electrolytic capacitor (`C89`)],
    [`25YXJ4700M16X31.5`], [`232-25YXJ4700M16X315`], [1], [4700uF 25V low-ESR electrolytic capacitor (`C7`, 7.5mm pitch, 16mm dia.)],
  ),
) <tbl-2-3>

== Assembling the Board <ch-2-assembly>

Read #link(<ch-1-safety>)[Safety and Handling Guidelines] in @ch-1 before
soldering. If you ordered your boards with SMT assembly from JLCPCB, the
surface-mount components are already installed and only the through-hole
sockets, connectors, switches, capacitors, and optional breakouts remain.

=== Recommended Assembly Order <ch-2-order>

The back of the PCB lists a suggested assembly order sorted roughly by
component height (shortest first). The exact sequence is not critical, and
you may omit optional header breakouts and add them later.

#warning[
  *Rev. 40/8096-A silkscreen errata:* Steps 22-23 on the back silkscreen
  incorrectly list `8x2 Header (2)`, implying two generic 8x2 pin headers are
  needed. In reality, one of these locations is the shrouded SWD/JTAG
  connector (`61201621621`), not a generic pin header. Do not cut an extra
  8x2 header from your 25x2 or 20x2 headers or you may end up short.
]

=== Component Orientation <ch-2-orientation>

Most through-hole parts are symmetrical or keyed, but verify the orientation
of these parts before soldering:

- *ICs and IC sockets:* Align the notch with the silkscreen (notch toward the
  top edge of the board).
- *DIP switch:* Orient so the `ON` side faces toward the FPGA, matching the
  silkscreen.
- *Polarized capacitors (`C89` and `C7`):* The longer lead is positive (`+`)
  and must match the PCB `+` marking. `C89` provides multiple hole patterns;
  use the pair that matches your capacitor's lead spacing.
- *Shrouded SWD/JTAG connector:* Orient the keying notch toward the HDMI
  connector, matching the silkscreen.

=== Header Splitting and Keying <ch-2-headers>

Several connectors are supplied as break-away headers that must be cut to
length between pins with side cutters or a razor saw. Keyed headers have
specific pins removed using needle-nose pliers after cutting.

*1x36 header (PET keyboard and video):*

```text
               cut                                       cut
      Video     v                Keyboard                 v
|------ 7 ------|------------------ 20 -------------------|-------- 9 --------|
| O _ O O O O O | O _ O O O O O O O O O O O O O O O O O O | O O O O O O O O O |
    ^               ^
 remove          remove
  (key)           (key)
```

*25x2 headers (bus, MCU, user, 5V, menu):* One 25x2 header is used uncut for
the bus expansion breakout. Divide the second 25x2 header as shown:

```text
                     cut                     cut     cut
           MCU        v          User         v  5V   v Menu
|--------- 10 --------|---------- 11 ---------|-- 3 --| 1 |
| O O O O O O O O O O | O O O O O O O O O O O | O O O | O |
| O O O O O O O O O O | O O O O O O O O O O O | O O O | O |
```

*20x2 header (KeyEx and IEEE):*

```text
                 cut                 cut
       KeyEx      v       IEEE        v
|------- 8 -------|-------- 9 --------|-- 3 --|
| O O O O O O O O | O O O O O O O O O | O O O |
| O O O O O O O O | O O O O O O O O O | O O O |
```

*10x1 headers (User Port config, cassette, 9V, 6V):* Cut the two 10x1 headers
as shown:

```text
Header #1 (User Port config and cassette):
       cut           cut
   Cfg  v     Cass    v
|-- 3 --|----- 6 -----| 1 |
| O O O | O O O O O O | O |

Header #2 (9V, cassette, and 6V):
     cut           cut
  9V  v     Cass    v  6V
|- 2 -|----- 6 -----|- 2 -|
| O O | O O O O O O | O O |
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

=== Final Inspection <ch-2-inspect>

Before applying power for the first time:

- Inspect all solder joints for bridges and cold joints.
- Verify the orientation of all ICs, sockets, and polarized capacitors.
- Confirm that keyed headers and connectors match the silkscreen.
- Use a multimeter to check for obvious shorts across the power rails.

== Initial Firmware Installation <ch-2-firmware>

Routine firmware upgrades are performed by copying files onto the microSD
card. However, a newly built board (or a board with a corrupted bootloader)
requires a one-time USB bootloader install first:

+ Initialize a microSD card with the firmware archive (see #link(<ch-3-sd>)[Initializing the microSD Card] in @ch-3).
+ Install `bootloader.uf2` over USB-C using the procedure below.
+ Allow the EconoPET to reboot and automatically finish updating its firmware
  from the microSD card.

=== Installing the Bootloader <ch-2-bootloader>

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

== Getting Help <ch-2-help>

If you run into trouble or have questions about building an EconoPET, open an
issue on #link("https://github.com/DLehenbauer/econopet/issues")[GitHub] or
visit the
#link("https://www.facebook.com/groups/214556078753960")[Commodore PET/CBM Enthusiasts]
group on Facebook.
