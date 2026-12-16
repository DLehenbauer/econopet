// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#import "../../components/manual.typ": note, warning

= Setup and Installation <ch-2>

== Overview <ch-2-overview>

This chapter describes how to get an EconoPET board up and running. There are
three main steps for installing the board in a CBM/PET machine:

/ Initializing the microSD card: Downloading the board firmware and copying
  it to a formatted microSD card (see #link(<ch-2-sd>)[Initializing the microSD Card]).
/ Board configuration: Setting switches and jumpers to match your CBM/PET
  model (see #link(<ch-2-config>)[Board Configuration]).
/ Board installation: Opening the CBM/PET case, removing the original
  mainboard, and installing the EconoPET (see #link(<ch-2-install>)[Installing in a CBM/PET Case]).

If you plan to run the EconoPET outside a PET case with an HDMI display and
USB keyboard, see #link(<ch-2-standalone>)[Stand-Alone Operation] after
preparing the microSD card.

== Initializing the microSD Card <ch-2-sd>

The EconoPET uses a microSD card to configure the system at power-on and
reset. To prepare a microSD card, or upgrade the firmware later, follow these
steps:

+ Download and unzip the latest firmware archive from the
  #link("https://dlehenbauer.github.io/econopet/40-8096-A.html")[EconoPET site].

+ Format the microSD card with the FAT32 or exFAT filesystem. If you have
  trouble formatting the card, use the
  #link("https://www.sdcard.org/downloads/")[SD Memory Card Formatter] tool
  from the SD Association.

+ Copy the unzipped contents of the firmware archive to the root of the
  microSD card, then insert the card into the EconoPET.

#note[
  The microSD card reader uses a push-to-eject mechanism. Do not pull the card
  out by hand, and be gentle with PCB-mounted connectors.

  Hot insertion is not recommended. Ensure the CBM/PET is powered off before
  removing or inserting the microSD card.

  Formatting permanently erases all data on the selected drive. Verify that
  you have chosen the intended drive before starting.
]

== Board Configuration <ch-2-config>

Read #link(<ch-1-safety>)[Safety and Handling Guidelines] in @ch-1 before
proceeding. If you are not experienced with high-voltage electronics, seek
guidance or supervision before working inside a CBM/PET computer.

Before installing the EconoPET replacement board, complete four hardware
configuration choices:

- Assign device numbers to the cassette ports via solder jumpers
- Select the video configuration for your monitor
- Select the layout for your keyboard
- Choose whether User Port pin 2 provides a video signal or +5V

=== Cassette Port Device Number <ch-2-cassette>

Most CBM/PET models designate the rear cassette port as device `#1` and the
internal port as device `#2` (see @fig-2-1). The exception is the original
PET 2001 with the chiclet keyboard and integrated Datasette, where the
built-in Datasette is device `#1` and the rear port is device `#2` (see
@fig-2-2).

Use the solder jumpers on the back side of the PCB to assign device `#1` and
`#2`:

- *Typical (external Datasette is device `#1`):* Bridge all left and middle
  solder pads.
- *Built-in Datasette (internal Datasette is device `#1`):* Bridge all right
  and middle solder pads.

#figure(
  image(
    "/assets/images/setup/cassette-jumpers-typical.jpg",
    alt: "Back of EconoPET PCB with left and middle cassette solder jumper pads bridged for typical external Datasette configuration",
    width: 66%,
  ),
  caption: [Cassette Solder Jumpers for Typical CBM/PET (Rear Port = Device 1)],
) <fig-2-1>

#figure(
  image(
    "/assets/images/setup/cassette-jumpers-builtin.jpg",
    alt: "Back of EconoPET PCB with right and middle cassette solder jumper pads bridged for original PET 2001 built-in Datasette",
    width: 66%,
  ),
  caption: [Cassette Solder Jumpers for Built-In Datasette (Internal Port = Device 1)],
) <fig-2-2>

=== Monitor Type <ch-2-monitor>

CBM/PET machines with 9" and 12" monitors use different, incompatible video
timings. To determine your monitor type, measure the CRT tube diagonally from
top-left corner to bottom-right corner (see @fig-2-3).

#figure(
  image(
    "/assets/images/setup/crt-size-diagram.png",
    alt: "Diagram comparing 9-inch and 12-inch CBM/PET CRT monitor profiles",
    width: 72%,
  ),
  caption: [Identifying 9-Inch vs. 12-Inch CBM/PET Monitors],
) <fig-2-3>

Use DIP switch `#1` on the top of the EconoPET PCB to select the matching
video configuration (see @fig-2-4 and @fig-2-5):

- *9" Monitor (15 kHz):* Set DIP switch 1 to the down (`OFF`) position.
- *12" Monitor (20 kHz):* Set DIP switch 1 to the up (`ON`) position.

#figure(
  image(
    "/assets/images/setup/dip-switch-9in-graphics.png",
    alt: "DIP switch 1 set down/off for a 9-inch CRT monitor and switch 2 set down/off for a graphics keyboard",
    width: 42%,
  ),
  caption: [DIP Switch Setting for 9-Inch Monitor (Switch 1 Off)],
) <fig-2-4>

#figure(
  image(
    "/assets/images/setup/dip-switch-12in-graphics.png",
    alt: "DIP switch 1 set up/on for a 12-inch CRT monitor",
    width: 42%,
  ),
  caption: [DIP Switch Setting for 12-Inch Monitor (Switch 1 On)],
) <fig-2-5>

#warning[
  If you see a bright spot or bright line on the CRT, or hear a repeated
  ticking sound when powering on the CBM/PET, turn the machine off
  immediately to prevent monitor damage.
]

=== Keyboard Type <ch-2-keyboard>

CBM/PET machines shipped with two keyboard layouts: the *graphics* keyboard
and the *business* keyboard. An easy way to identify your keyboard is to
inspect the numeric keypad: the graphics keypad has PETSCII graphic symbols
printed on the front of the number keys (see @fig-2-6), whereas the business
keypad has plain numerals and a double-wide zero key (see @fig-2-7).

#figure(
  image(
    "/assets/images/setup/keypad-graphics.png",
    alt: "Numeric keypad of a CBM/PET graphics keyboard showing PETSCII symbols",
    width: 38%,
  ),
  caption: [Graphics Keyboard Numeric Keypad],
) <fig-2-6>

#figure(
  image(
    "/assets/images/setup/keypad-business.png",
    alt: "Numeric keypad of a CBM/PET business keyboard showing plain numerals",
    width: 38%,
  ),
  caption: [Business Keyboard Numeric Keypad],
) <fig-2-7>

Use DIP switch `#2` on the top of the EconoPET PCB to select your keyboard
layout (see @fig-2-4 and @fig-2-8):

- *Graphics keyboard:* Set DIP switch 2 to the down (`OFF`) position.
- *Business keyboard:* Set DIP switch 2 to the up (`ON`) position.

#figure(
  image(
    "/assets/images/setup/dip-switch-business.png",
    alt: "DIP switch 2 set up/on for a business keyboard layout",
    width: 42%,
  ),
  caption: [DIP Switch Setting for Business Keyboard (Switch 2 On)],
) <fig-2-8>

=== User Port Pin 2 <ch-2-user-port>

The EconoPET allows you to convert User Port pin 2 to a +5V supply using a
jumper shunt, which lets you power compatible peripherals (such as a TexElec
SNES adapter) directly from the User Port without an external power supply.
If you are unsure, or if you use a composite video adapter connected to the
User Port, choose *Normal*.

- *Normal (video signal):* Bridge the left and middle pins with the jumper
  shunt for full CBM/PET compatibility (see @fig-2-9).
- *+5V supply:* Bridge the right and middle pins to connect User Port pin 2
  to +5V (see @fig-2-10).

#figure(
  image(
    "/assets/images/setup/user-port-normal.jpg",
    alt: "User Port pin 2 jumper bridging left and middle pins for Normal video mode",
    width: 62%,
  ),
  caption: [User Port Pin 2 Jumper Set to Normal],
) <fig-2-9>

#figure(
  image(
    "/assets/images/setup/user-port-5v.jpg",
    alt: "User Port pin 2 jumper bridging right and middle pins for +5V supply",
    width: 62%,
  ),
  caption: [User Port Pin 2 Jumper Set to +5V],
) <fig-2-10>

== Installing in a CBM/PET Case <ch-2-install>

Read #link(<ch-1-safety>)[Safety and Handling Guidelines] in @ch-1 before
proceeding. If you are not experienced with high-voltage electronics, seek
guidance or supervision before opening a CBM/PET computer.

+ Turn the machine off, unplug the power cord from the wall outlet, and
  disconnect all external peripherals (see @fig-2-11).

  #figure(
    image(
      "/assets/images/install/step-01-disconnect.jpg",
      alt: "Rear of CBM/PET with power cord and all external peripherals disconnected",
      width: 62%,
    ),
    caption: [Step 1: Power Off and Disconnect External Peripherals],
  ) <fig-2-11>

+ Unscrew and remove the expansion cover on the right side of the machine
  (see @fig-2-12).

  #figure(
    image(
      "/assets/images/install/step-02-expansion-cover.jpg",
      alt: "Right side of CBM/PET case with expansion slot cover removed",
      width: 62%,
    ),
    caption: [Step 2: Remove the Side Expansion Cover],
  ) <fig-2-12>

+ With the machine resting on its back, remove the two screws at the front
  that connect the bottom of the case to the front cover (see @fig-2-13).

  #figure(
    image(
      "/assets/images/install/step-03-front-screws.jpg",
      alt: "Underside of CBM/PET case showing the two front retaining screws",
      width: 62%,
    ),
    caption: [Step 3: Remove the Front Case Screws],
  ) <fig-2-13>

+ Set the machine upright and open the case like a clamshell, securing the
  lid with the metal support rod (see @fig-2-14).

  #warning[
    *High Voltage Warning:* Never insert fingers, tools, or any objects
    through the opening into the monitor compartment. Cathode Ray Tubes
    (CRTs) can retain a deadly high-voltage charge even when unplugged.
  ]

  #figure(
    image(
      "/assets/images/install/step-04-open-case.jpg",
      alt: "CBM/PET case opened like a clamshell with the monitor compartment visible above",
      width: 52%,
    ),
    caption: [Step 4: Open the Case (Avoid the High-Voltage Monitor Opening)],
  ) <fig-2-14>

+ Disconnect the internal power, keyboard, and video connectors from the
  original mainboard (see @fig-2-15). Be gentle and support the board with
  your fingers because flexing the PCB can damage traces or solder joints.

  #note[
    The placement of the power, keyboard, and video connectors varies between
    CBM/PET models.
  ]

  #figure(
    image(
      "/assets/images/install/step-05-disconnect-cables.jpg",
      alt: "Original CBM/PET mainboard showing internal power, keyboard, and video cables",
      width: 62%,
    ),
    caption: [Step 5: Disconnect Internal Power, Keyboard, and Video Cables],
  ) <fig-2-15>

+ Remove the screws securing the original mainboard to the case and save them
  for mounting the EconoPET (see @fig-2-16). Mounting hardware locations vary
  between CBM/PET models.

  #figure(
    image(
      "/assets/images/install/step-06-remove-screws.jpg",
      alt: "Original CBM/PET mainboard mounting screws inside the lower case",
      width: 50%,
    ),
    caption: [Step 6: Remove the Original Mainboard Mounting Screws],
  ) <fig-2-16>

+ If the original mainboard is also retained by plastic tabs, pinch each tab
  flat with pliers while gently working the PCB free one hole at a time (see
  @fig-2-17).

  #figure(
    image(
      "/assets/images/install/step-07-plastic-tabs.jpg",
      alt: "Plastic retaining tabs holding the original CBM/PET mainboard",
      width: 62%,
    ),
    caption: [Step 7: Release Plastic Retaining Tabs],
  ) <fig-2-17>

+ Confirm that you have completed every step in #link(<ch-2-config>)[Board Configuration].
  Gather two of the original mounting screws and two 11mm nylon spacers to
  support the front of the EconoPET PCB (see @fig-2-18).

  #figure(
    image(
      "/assets/images/install/step-08-prepare-board.jpg",
      alt: "Configured EconoPET board with two original mounting screws and two nylon spacers",
      width: 62%,
    ),
    caption: [Step 8: Prepare the EconoPET Board and Mounting Hardware],
  ) <fig-2-18>

+ Mount the EconoPET PCB at the back of the case (see @fig-2-19): insert the
  nylon spacers into the front mounting holes near the power and HDMI
  connectors, start the top-left mounting screw without tightening it, rotate
  the board until the top-right hole aligns, insert the second screw, and
  tighten both screws until just snug. Do not overtighten.

  #figure(
    image(
      "/assets/images/install/step-09-mount-board.jpg",
      alt: "EconoPET mainboard mounted at the rear of the CBM/PET lower case",
      width: 50%,
    ),
    caption: [Step 9: Mount the EconoPET PCB in the Case],
  ) <fig-2-19>

+ Reconnect the internal power, keyboard, and video cables (see @fig-2-20).
  The keyboard, video, and 9-pin power connectors are keyed and fit only one
  way. If your CBM/PET has a 5-pin power connector, connect it to the
  right-most 5 pins on the EconoPET power header (see @fig-2-21); the 5-pin
  connector is symmetrical so orientation does not matter.

  #note[
    Gently support the underside of the PCB when pressing connectors down to
    avoid flexing the board.
  ]

  #figure(
    image(
      "/assets/images/install/step-10-reconnect-cables.jpg",
      alt: "EconoPET mainboard with power, keyboard, and video cables reconnected",
      width: 62%,
    ),
    caption: [Step 10: Reconnect Power, Keyboard, and Video Cables],
  ) <fig-2-20>

  #figure(
    image(
      "/assets/images/install/step-10-power-connectors.jpg",
      alt: "Close-up of 9-pin and 5-pin PET power connector placement on the EconoPET",
      width: 50%,
    ),
    caption: [Step 10: 9-Pin vs. 5-Pin Power Connector Placement],
  ) <fig-2-21>

+ Close the CBM/PET case and reconnect the AC power cord, leaving external
  peripherals disconnected for now. Turn the power switch on. After a brief
  pause, you should hear a 4-note startup beep and see the power-on menu (see
  @fig-2-22).

  #warning[
    If you see a bright spot or bright line on the CRT, or hear a repeated
    ticking sound when powering on, turn the machine off immediately to
    prevent monitor damage.
  ]

  #figure(
    image(
      "/assets/images/install/step-11-power-on.jpg",
      alt: "CBM 8032 powered on displaying the EconoPET boot menu",
      width: 52%,
    ),
    caption: [Step 11: First Power-On Verification],
  ) <fig-2-22>

== Stand-Alone Operation <ch-2-standalone>

The EconoPET can also operate outside a CBM/PET case as a stand-alone
computer (see @fig-1-2). To run stand-alone:

+ Attach four nylon mounting pillars to the board corners so the underside
  of the PCB does not contact conductive surfaces.

+ Insert a microSD card initialized as described in
  #link(<ch-2-sd>)[Initializing the microSD Card].

+ Connect an HDMI monitor to the HDMI port (720x480p at 60Hz) and a USB
  ANSI/ISO keyboard to the USB-C port.

+ Optionally connect amplified speakers to the 3.5mm audio jack.

+ Apply 9V DC (center-positive, 5.5mm OD / 2.1mm ID) to the DC power jack.
  After a brief pause, the EconoPET plays its 4-note startup beep and shows
  the boot menu on the HDMI display.
