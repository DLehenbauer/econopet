# Video

## Non-CRTC (9" monitor)

Thomas Skibo documented the Non-CRTC (9") video timings [here](https://github.com/skibo/attiny2313_petvid).

Some additional measurements from a 2001-32N (1979):

Signal | Frequency  | Period   | Width  | Polarity    | Source
-------|------------|----------|--------|-------------|-----------
Crystal| 16.007 MHz |        - |      - |         -   | I1 pin 1
CPU    | 1.0009 MHz |        - |      - |         -   | 6502 pin 37
HSync  | 15.63 KHz  |    64us  |   24us | Active High | Video pin 5 (consistent with 16.007 MHz / 1024 = 15.632 KHz)
VSync  | 60.12 Hz   | 16.64ms  | 1.28ms | Active Low  | Video pin 3 (consistent with 15.632 KHz / 260 lines = ~60.122 Hz)
Video  |          - |        - |      - | Active Low  | -

### Legacy VIDEO ON / SYNC signal

The non-CRTC PET's `VIDEO ON` (also labeled `SYNC` on the static-board
schematic) is a **vertical display-active envelope**, not the CRT's
`VERT DRIVE` pulse and not a CRTC combined display-enable (`DE`) signal.
It stays high for 200 complete scanlines (including their horizontal
blanking intervals) and low for 60 scanlines. Its falling edge drives
the approximately 60 Hz jiffy interrupt.

#### Schematic cross-reference

Commodore [320008-3.gif][static-video] (and page 3 of
[320008.pdf][static-pdf]) is schematic **320026, sheet 3**, for the
original static-RAM 2001 board (assembly 320008), paired with I/O sheet
[320130-1.gif][static-io]. The 2001N dynamic-RAM board is schematic
**320349**, sheets [6 (master timing)][dynamic-timing],
[7 (display logic)][dynamic-logic], [8 (display RAM)][dynamic-ram], and
[3 (I/O)][dynamic-io]. Both boards implement the same vertical state
machine and steady-state waveform:

| Function | Static 2001 (320026-3) | Dynamic 2001N (320349) |
| --- | --- | --- |
| Master oscillator | Y1, 8 MHz | Y1, 16 MHz (divided to 8 MHz and 1 MHz) |
| Vertical state flip-flops | B6, dual 74LS107 | H8, dual 74LS107 (sheet 6) |
| VIDEO ON / SYNC output | C6, 74LS08 AND, pin 8 | H10, 74LS08 AND, pin 11 (sheet 6) |
| VERT DRIVE output | D8, 74LS00 NAND, pin 11 | G10, 74LS00 NAND, pin 11 (sheet 6) |
| State-advance pulse | C7 pin 3 (`Q`) and pin 2 (`/Q`) | `NEXT` / `/NEXT`, G8 pins 9 and 8 (sheet 7) |
| Raster-in-char counter | A1, 74LS93 | H11, 74LS93 (sheet 8) |
| Display address and row latch | D5/D6/D7 and E6 (74100) | H6 (`/RA1` for `SA0`, sheet 6), G6/F4/F2, and G3 (74LS373, sheet 7) |

On 320026-3, C6 pin 8 carries the bent `VIDEO ON` label and continues
right to `SYNC`. It also feeds the final video-data NAND (E9 pin 4)
separately from horizontal `DIS. ON` (pin 5), pixel data (pin 1), and
PIA-controlled `BLANK TV` (pin 2). On 320349-8, `VIDEO ON` likewise
gates the final video NAND (G11 pin 2) separately from `HORZ DISP ON`
(pin 1). SYNC is therefore distinct from pixel data, horizontal blanking,
and software blanking.

#### State machine and line-count decode

Define `A` as B6/H8 pin 3 (`!A` = pin 2) and `B` as B6/H8 pin 5
(`!B` = pin 6). Both halves share the falling-edge advance clock with
Johnson-counter cross-coupling:

```text
A: J = NOT B, K = B   ->   A_next = NOT B
B: J = A,     K = NOT A -> B_next = A

SYNC       = A AND B
VERT_DRIVE = NOT ((NOT A) AND (NOT B)) = A OR B
```

Writing the state as **(B,A)** yields the cycle annotated on 320026-3:

```text
00 (VERT DRIVE) -> 01 (TOP BLANK) -> 11 (VIDEO ON) -> 10 (BOTTOM BLANK) -> 00
```

`SYNC` is high only in state `11`, while `VERT DRIVE` is active low only
in state `00`. Neither inverting nor delaying `VERT DRIVE` reproduces
`SYNC`'s pulse width.

The advance clock is not a uniform divide-by-four clock. Two decode
branches request a state advance after 200 active lines or 20 blank
lines, qualified with horizontal blank (`DIS. OFF` at C6 pin 11 on
320026-3, `HORZ DISP OFF` at G1 pin 3 on 320349-7) and shaped into a
clocked pulse (`C7` on 320026-3, `G8` on 320349-7):

- **Active interval (200 lines)**: On 320026-3, E6 pins 8, 9, 18, and 17
  (latched row-address bits 64, 128, 256, 512) feed NAND E8 pin 6 ->
  inverter E5 pin 10 -> NAND D8 pin 3 with E6 pin 4 (weight 8). On
  320349-7, the same selected-bit decode from G3 feeds G2 pin 8 ->
  I1 pin 8 -> H5 pin 6 (`/200 LINES`). This tests
  `(L & $3C8) == $3C8`. Because the row latch advances by 40 after each
  8-line character row, the first matching boundary is
  `25 * 40 = 1000` (`$3E8`), ending 200 active lines.
- **Blank intervals (20 lines each)**: On 320026-3, live display-address
  bit 64 (D7 pin 5), raster bit 4 (A1 pin 11), and inverted `SYNC`
  (E5 pin 12) feed NAND E8 pin 8. On 320349-7, F2 pin 5, `RA9` (H11
  pin 11), and inverted `VIDEO ON` (I1 pin 6) feed NAND G2 pin 6
  (`/20 LINES`). Row-latch reloading (`load_` driven by `DIS. ON` /
  `HORZ DISP ON`) operates in all four states, not only active video.
  During horizontal blank, the counters asynchronously reload the
  latched row start (preventing a false trigger on blank line 12 when
  the live counter passes 64 during active horizontal time, since
  latched `40` has bit 6 clear). From cleared counters, two 8-line rows
  advance the latched address to `80` (setting bit 64), and 4 more lines
  set raster bit 4 (`2 * 8 + 4 = 20` lines).
- **Combine and clear**: D8 pin 6 (static) or H5 pin 8 (2001N) combines
  both active-low branches. When the pulse fires, its active-low output
  (`C7` pin 2 / `G8` pin 8 `/NEXT`) clears the address counters
  (`D6`/`D7` or `F4`/`F2`, where 74177 pin 13 is active-low `CLR`
  despite being mislabeled `CLK` on 320349-7) and forces the row latch
  (`E6` via C2 pin 8 / `G3` via H5 pin 11) transparent so it latches
  `0`. The active-high output (`C7` pin 3 / `G8` pin 9 `NEXT`) resets
  the raster counter (`A1` / `H11`) and clocks the vertical flip-flops
  (`B6` / `H8`) on its falling edge.

#### Waveform and cycle-level phase

At nominal crystal rates (64 us per line, 1 CPU cycle = 1 us), one frame
is `200 + 20 + 20 + 20 = 260` lines:

| Quantity | Lines | Nominal time (CPU cycles) |
| --- | --- | --- |
| Frame period | 260 | 16,640 us (60.096154 Hz) |
| SYNC high (vertical display active) | 200 | 12,800 us (76.923% duty) |
| SYNC low (entire vertical blank) | 60 | 3,840 us |
| VERT DRIVE low (VSYNC pulse) | 20 | 1,280 us (92.308% high) |
| Top blank / Bottom blank | 20 each | 1,280 us each |

"60 Hz" is crystal-derived (not mains-locked or exact 60.000 Hz) and
scales with the crystal oscillator.

| Line interval | State (B,A) | Phase | SYNC | VERT DRIVE |
| --- | --- | --- | --- | --- |
| 0-199 | 11 | Active display | High | High |
| 200-219 | 10 | Bottom blank | Low | High |
| 220-239 | 00 | Vertical drive | Low | Low |
| 240-259 | 01 | Top blank | Low | High |

```text
Time (us)        0                 12800   14080   15360   16640
                 |                   |       |       |       |
SYNC             +-------------------+                       +----
                                     +-----------------------+
VERT DRIVE       ----------------------------+       +------------
                                             +-------+
Phase            active display      bottom  vert    top     active
```

Relative to the interrupt-producing `SYNC` falling edge:

```text
SYNC falls (t = 0, jiffy IRQ)
   +1,280 us: VERT DRIVE falls
   +2,560 us: VERT DRIVE rises
   +3,840 us: SYNC rises
   +3,863 us: first visible pixel (row 0, col 0, line 0)
  +16,639 us: last visible pixel ends (row 24, col 39, line 7)
  +16,640 us: SYNC falls again
```

Horizontal phase matters for cycle-exact raster software (such as
*A Bright Shining Star* and Cursor #18 *Hi-Res*). Because the advance
pulse fires at the start of horizontal blank (~1 us after `horz_disp_on`
falls), both `SYNC` and `VERT DRIVE` transition approximately **5 us
before `HORZ DRIVE` rises** (59 us after the previous `HORZ DRIVE` rise).
Visible pixel data occupies 40 us starting approximately **18 us after
`HORZ DRIVE` rises**, so:

- **`SYNC` rises ~23 us (23 CPU cycles) before Row 0, Col 0, Line 0
  visible pixels begin** (5 us before `HORZ DRIVE` + 18 us after
  `HORZ DRIVE`), with the Col 0 VRAM fetch latched 1 us earlier at
  ~22 cycles.
- **`SYNC` falls ~1 us after Row 24, Col 39, Line 7 visible pixels
  end** (`23 + 40 + 1 = 64` us per line).

Each of the 200 active scanlines inside `SYNC` high is therefore
structured as `~23 us H-blank -> 40 us visible -> ~1 us trailing
H-blank`. Cycle-exact demos synchronize on the `SYNC` falling-edge IRQ
(or `$E840` bit 5 polling) and wait a hardcoded cycle count (3,863
cycles from IRQ) to begin their 64-cycle-per-line VRAM rewrite loop.

#### Simulation cross-check

Both circuit models in [PetVideoSim][petvideosim] (static `pet2001vid.v`
and 2001N `dynamicpet.v`, revision
`ed4a136eb91ec9447d6addc2e602e3c8de3cd378`) were simulated for 100 ms in
Icarus Verilog. Both match every steady-state duration above
(12,800 us / 3,840 us `SYNC`, 1,280 us / 15,360 us `VERT DRIVE`,
16,640 us frame, and all three 1,280 us edge separations), with edges at
59.0000 us (static) and 58.9375 us (dynamic) after `HORZ DRIVE` rises.
These simplified TTL models corroborate the logic and cycle phase, not
gate propagation delays or deterministic power-on startup.

#### CPU-visible connections

On [320130-1][static-io] (static) and [320349-3][dynamic-io] (2001N),
`SYNC` / `VIDEO ON` connects to:

| Device | Pin | Function |
| --- | --- | --- |
| PIA1 (G8 static, C7 2001N) | CB1, pin 18 | Falling-edge jiffy interrupt |
| VIA (A5 static, C5 2001N) | PB5, pin 15 | Software-readable `VIDEO ON` level (`$E840` bit 5 when configured as input) |

VIA **CB1 pin 18 is not this signal** (it is cassette #2 read). The
6502 never observes `VERT DRIVE` directly. Original and Upgrade ROM
snow-avoidance loops (see [Killer Poke](killerpoke.md)) poll `$E840`
bit 5 and wait while high. Substituting `VERT DRIVE` shrinks the
blanking window from 3,840 us to 1,280 us and delays the jiffy
interrupt by 1,280 us (1,536 us in EconoPET's 9" CRTC override).

### EconoPET 9" timing override

The 9" mode overrides the CRTC register outputs to reproduce the timing
[documented by Thomas Skibo](https://github.com/skibo/attiny2313_petvid) as closely as is possible using the CRTC.  Conveniently, the math works out such that 1us = one 8-pixel character.

Register | Value | Description
---------|-------|-----------------------------------------------
 R0      |   63  | H_TOTAL = 8 MHz pixel clock / 8 pixel char / (64 chars - 1) = 15.625 KHz
 R1      |   40  | H_DISPLAYED = 40 columns
 R2      |   48  | H_SYNC_POS = 48 us into each line, 16 us before the next line
 R3[3:0] |   24  | H_SYNC_WIDTH = 24 us (EconoPET internally extends H_SYNC_WIDTH to 5 bits)
 R3[7:4] |   20  | V_SYNC_WIDTH = 20 scan-line lines (EconoPET internally extends V_SYNC_WIDTH to 5 bits)
 R4      |   31  | V_TOTAL = 15.625 KHz / ((33 rows - 1) * 8 lines per row) = 61.04 Hz
 R5      |    4  | V_LINE_ADJUST = 15.625 KHz / (33 rows * 8 lines per row + 5 lines) = 60.10 Hz
 R6      |   25  | V_DISPLAYED = 25 rows
 R7      |   28  | V_SYNC_POS = character-row position
 R9      |    7  | SCAN_LINE = 8 pixel character height (-1)

HSYNC is active high for 24 us every 64 us. The CRTC display-enable signal
starts 16 us after the internal HSYNC rising edge and lasts 40 us. The video
output pipeline adds approximately 1.9 us relative to the HORZ output
pipeline, producing a measured 17.8 us from HORZ rising edge to video data.
VSYNC is active low for 20 lines (1.28 ms), with a 260-line frame period of
16.64 ms (about 60.1 Hz).

The CRTC can position VSYNC only on an 8-line character-row boundary. R7=28
starts it at frame line 224, four lines after the measured line 220. This gives
24 blank lines before VSYNC and 16 after it, rather than the measured 20/20
split. VSYNC also changes at the line boundary, 48 us before HSYNC, rather than
the measured 5 us. R7=27 has the same four-line error in the opposite direction,
so R7=28 retains the existing closest CRTC configuration.

`video_crtc_timing_tb` verifies these timings under Verilator.

## CRTC

### Address decoding

Address decoding asserts the CRTC's CS line (Chip Select) for $E880-E8FF.
The CRTC has a single RS (Register Select) input that is tied to A0.

### Timing (CRTC)

EconoPET 12" 40-column CRTC defaults:

Mode  | HSync                | VSync                 | Width | Polarity   | ROM reference
------|----------------------|-----------------------|-------|------------|---------------------------
50 Hz | 20 kHz (50us, 15us)  | 50.000 Hz (20.00ms)   | 800us | Active Low | `edit-4-40-n-50Hz.901498-01` (power-on default, S3 open)
60 Hz | 20 kHz (50us, 15us)  | 60.060 Hz (16.65ms)   | 800us | Active Low | `edit-4-40-n-60Hz.901499-01` (S3 closed)

Reference measurements from a North American 8032 (60 Hz) at power on:

Signal | Frequency  | Period   | Width  | Polarity    | Source
-------|------------|----------|--------|-------------|-----------
HSync  |     20 KHz |    50us  |   15us | Active Low  | Video pin 5
VSync  | 60.062 Hz  | 16.65ms  |  800us | Active Low  | Video pin 3
Video  |          - |        - |      - | Active High | -

`video_crtc_timing_tb` verifies the 50 Hz 40-column power-on default (`20.00ms` /
`50.00 Hz`) and the 60 Hz 40-column register set (`16.65ms` / `60.06 Hz`),
including their CRTC counter positions.

## EconoPET JIFFY / SYNC integration

### DE is not VIDEO ON

In [video_crtc.sv](../../../gw/EconoPET/src/video_crtc.sv), `de_o` is
`h_display && v_display`. It drops on every scanline's horizontal blank,
so routing it to JIFFY would generate line-rate interrupts. The
vertical-only counterpart is `v_display` alone (not `de_o` and not
`!crtc_v_sync`, which covers only the vertical-sync pulse).

### Current rev-b routing

Rev-b maps `jiffy_clock_o` to `GPIOR_151` (FPGA pin 78), through
non-inverting level shifter U7 (`SN74LVC4245A`, net `BJIFFY`) to PIA1
CB1 (pin 18) and via 1K protection resistor R38 to VIA PB5 (pin 15),
separate from `VERT_DRIVE`.

[main.sv](../../../gw/EconoPET/src/main.sv) selects the JIFFY source
using `REG_VIDEO` bit 3 (`REG_VIDEO_JIFFY_VIDEO_ON_BIT`, configured via
`jiffy: "video-on" | "vert-drive"` in `config.yaml`, defaulting to
`vert-drive` at power-on):

- `0` (`vert-drive`): routes `vert_drive_o` (inverted `crtc_v_sync`
  through a 4-cycle delay in [video.sv](../../../gw/EconoPET/src/video.sv)).
- `1` (`video-on`): routes `video_on_o` (generated in
  [video_crtc.sv](../../../gw/EconoPET/src/video_crtc.sv) and registered
  mid-`PHI2=0` in `video.sv` on `load_sr2_i && !load_sr1_i`).

`main.sv` drives both `jiffy_clock_o` and `ieee.vert_i` in
[ieee.sv](../../../gw/EconoPET/src/ieee.sv) from the same selected
`jiffy_clock` wire so CPU polling (`$E840` bit 5) and PIA1 CB1
interrupts always match.

### Synchronization behavior

Legacy `SYNC` is a ROM-compatibility requirement independent of the
physical monitor type (`config_crt_i` selects 9" vs 12" CRT timing, not
ROM semantics).

- **9" fixed mode (`config_crt_i = 1`)**: The CRTC runs at 64 us/line
  and 260 lines/frame (16,640 us). `video_crtc.sv` transitions
  `video_on_o` at `h_total_counter == h_sync_pos - 6` (column 42), and
  `video.sv` registers that edge mid-`PHI2=0` (~656 ns before `PHI2`
  falls, ~5.70 us before `h_sync_o` rises) so PIA1 `CB1` -> `/IRQ`
  settles ahead of the same-cycle `PHI2` falling edge (matching 2001N
  `B02H` / `NEXT` timing) and Row 0 Col 0 VRAM fetch lands at exact
  CPU cycle 3,862. Anchoring to the active-display timebase (rather than
  `v_display` directly, which is ~21 cycles late, or EconoPET's 9"
  `VERT DRIVE` at line 224, which is 4 lines late) preserves exact
  2001N CPU-to-VRAM-fetch timing for cycle-exact demos such as
  *A Bright Shining Star* and Cursor #18 *Hi-Res*.
- **12" programmable CRTC mode (`config_crt_i = 0`)**: `video_crtc.sv`
  transitions `video_on_o` at `h_total_counter == h_displayed` (start of
  horizontal blank) on the last frame line and last active line, keeping
  the vertical-active envelope frame-locked with zero drift on both
  60 Hz (333 lines x 50 us = 16,650 us) and 50 Hz (400 lines x 50 us =
  20,000 us) displays. Note that 50 us/line scan timing is fundamentally
  incompatible with 64-cycle-per-line 2001N raster kernels (such as
  *A Bright Shining Star* and *Hi-Res*) regardless of `SYNC` phase lock.
- **Halted CPU**: Because `crtc_clk_en_i` runs continuously from the
  system timing generator, `video_on_o` continues ticking while the
  guest CPU is halted.

## Reference

- non-CRTC
  - [PET 2001 static video schematic (320008-3 / 320026 sheet 3)][static-video] and [3-page scan (320008.pdf)][static-pdf]
  - [PET 2001 static I/O schematic (320130-1)][static-io]
  - [PET 2001N dynamic schematics (320349 sheets 3, 6, 7, 8)][dynamic-timing] ([sheet 3][dynamic-io], [sheet 7][dynamic-logic], [sheet 8][dynamic-ram])
  - [Restoring the Early PET Computer 9" VDU](https://www.worldphaco.com/uploads/RESTORING%20THE%20%20PET%20COMPUTER%209.pdf)
  - [attiny2313_petvid](https://github.com/skibo/attiny2313_petvid)
  - [PET/CBM 4 State Machine](https://forum.vcfed.org/index.php?attachments/cbm4state-jpg.1251230/)
  - [PetVideoSim][petvideosim] ([VCDs](https://github.com/skibo/PetVideoSim/releases))
  - [Character Bitmap Graphics on the PET 2001 (A Bright Shining Star / Cursor #18 timing)](https://www.masswerk.at/nowgobang/2025/character-bitmaps-on-the-pet2001)
- CRTC
  - [Operation](http://www.6502.org/users/andre/hwinfo/crtc/crtc.html)
  - [Internals](http://www.6502.org/users/andre/hwinfo/crtc/internals/index.html)
  - [CRTC - BeebWiki](https://beebwiki.mdfs.net/CRTC)
  - [The Amstrad CPC CRTC
Compendium](https://www.cpcwiki.eu/imgs/4/4a/ACCC1.8-EN.pdf)
  - [Wikipedia](https://en.wikipedia.org/wiki/Motorola_6845)
  - Register Values
    - [Spreadsheet](https://view.officeapps.live.com/op/view.aspx?src=https%3A%2F%2Finchocks.co.uk%2Fcommodore%2FPET%2FPET_CRTC.xls)
    - [SJGray](https://github.com/sjgray/cbm-edit-rom/blob/master/docs/CRTC%20Registers.txt)
  - [Reverse Engineering](https://stardot.org.uk/forums/viewtopic.php?t=22008)
  - [Part Info](https://www.amiga-stuff.com/hardware/crtc.html)
  - Datasheet
    - [Motorolla MC6845](https://archive.org/details/bitsavers_motorolada_1431515/page/n9/mode/2up)
    - [Motorolla AN-851](https://archive.org/details/bitsavers_motorolaapaMC6845CRTCSimplifiesVideoDisplayControl_9722748/mode/2up)
    - [Rockwell R6545](http://archive.6502.org/datasheets/rockwell_r6545-1_crtc.pdf)
    - [C6845 CRT Controller IP](https://colorcomputerarchive.com/repo/Documents/Datasheets/SY6845E-C6845%20CRT%20Controller%20(CAST).pdf)
    - [DB6845 CRTC IP](https://www.digitalblocks.com/files/DB6845-DS-V1_1.pdf)
- VGA
  - [VGA Timings](http://martin.hinner.info/vga/timing.html)
  - [TinyVGA Timings](http://www.tinyvga.com/vga-timing)
- DVI
  - [CEA-861-D](https://ia903002.us.archive.org/1/items/CEA-861-D/CEA-861-D.pdf)
- NTSC / PAL
  - [Timing Characteristics](http://www.kolumbus.fi/pami1/video/pal_ntsc.html)

## Tools

- [VGA Timing Calculator](https://www.epanorama.net/faq/vga2rgb/calc.html)
- [Pixel Clock Calculator](https://www.monitortests.com/pixelclock.php)
- [Hunter](https://gitlab.com/rabenauge/hunter/)

[static-video]: https://www.zimmers.net/anonftp/pub/cbm/schematics/computers/pet/2001/320008-3.gif
[static-pdf]: https://www.zimmers.net/anonftp/pub/cbm/schematics/computers/pet/2001/320008.pdf#page=3
[static-io]: https://www.zimmers.net/anonftp/pub/cbm/schematics/computers/pet/2001/320130-1.gif
[dynamic-timing]: https://www.zimmers.net/anonftp/pub/cbm/schematics/computers/pet/2001N/320349-6.gif
[dynamic-logic]: https://www.zimmers.net/anonftp/pub/cbm/schematics/computers/pet/2001N/320349-7.gif
[dynamic-ram]: https://www.zimmers.net/anonftp/pub/cbm/schematics/computers/pet/2001N/320349-8.gif
[dynamic-io]: https://www.zimmers.net/anonftp/pub/cbm/schematics/computers/pet/2001N/320349-3.gif
[petvideosim]: https://github.com/skibo/PetVideoSim/tree/ed4a136eb91ec9447d6addc2e602e3c8de3cd378/PetVideoSim.srcs/sim_1
