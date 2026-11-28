# IEEE compatibility sources

This catalog identifies primary drive-ROM sources and useful corroborating references. For compatibility conclusions, select the exact model and ROM revision and follow the relevant routines; this catalog is navigation, not a substitute for primary evidence.

## Primary ROM Sources

Use the exact files below. Start from `master` to understand composition, then
follow calls and constants through every routine that controls the changed
behavior.

### Commodore 4040 and D64 behavior

| Behavior area | Primary source files |
|---------------|----------------------|
| Build and source composition | [DOS_4040/master](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/master) |
| IEEE handshake, addressing, command-byte decoding, EOI, TALK, and LISTEN | [DOS_4040/ieee](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/ieee) |
| OPEN names, drive prefixes, file type/mode parsing, directory and direct channels | [DOS_4040/open](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/open) |
| CLOSE and channel teardown | [DOS_4040/close](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/close) |
| Read/write channel construction and channel state | [DOS_4040/opchnl](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/opchnl) |
| Command-channel parsing, dispatch, syntax, and termination | [DOS_4040/parsex](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/parsex), [DOS_4040/idle](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/idle) |
| Exact status numbers and strings | [DOS_4040/erproc](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/erproc) |
| Directory stream construction and final EOI | [DOS_4040/lstdir](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/lstdir) |
| File lookup and transfer | [DOS_4040/lookup](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/lookup), [DOS_4040/getact](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/getact), [DOS_4040/trnsfr](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/trnsfr) |
| Block and memory commands | [DOS_4040/block](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/block), [DOS_4040/memrw](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/memrw) |
| REL behavior | [DOS_4040/record](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/record), [DOS_4040/fndrel](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/fndrel), [DOS_4040/rel1](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/rel1), [DOS_4040/rel2](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/rel2), [DOS_4040/rel3](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/rel3), [DOS_4040/rel4](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/rel4) |
| Geometry, constants, BAM, and disk initialization | [DOS_4040/equate](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/equate), [DOS_4040/dskint](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/dskint), [DOS_4040/romtbl](https://github.com/mist64/cbmsrc/blob/master/DOS_4040/romtbl) |

### Commodore 8050/8250 shared DOS source and D80 behavior

`DOS_8250` is the shared DOS 2.7 source base used by full-size 8050 and 8250
drives. The same main ROM can branch on the hardware's single-sided 8050 or
double-sided 8250 mode. It is not a universal source for earlier DOS 2.5
revisions, vendor-specific controller ROMs, or the later 8250LP.

Select the exact ROM revision and hardware mode before drawing a compatibility
conclusion. Use the corresponding DOS 8250 files whenever D80 geometry,
8050/8250 status, or model-specific behavior is involved. EconoPET's current
D80 path primarily targets single-sided 8050 behavior:

| Behavior area | Primary source files |
|---------------|----------------------|
| Build and source composition | [DOS_8250/master](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/master) |
| IEEE handshake, addressing, command-byte decoding, EOI, TALK, and LISTEN | [DOS_8250/ieee](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/ieee) |
| OPEN names, drive prefixes, file type/mode parsing, directory and direct channels | [DOS_8250/open](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/open) |
| CLOSE and channel teardown | [DOS_8250/close](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/close) |
| Read/write channel construction and channel state | [DOS_8250/opchnl](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/opchnl) |
| Command-channel parsing, dispatch, syntax, and termination | [DOS_8250/parsex](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/parsex) |
| Exact status numbers and strings | [DOS_8250/erproc](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/erproc) |
| Directory stream construction and final EOI | [DOS_8250/lstdir](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/lstdir) |
| Block and memory commands | [DOS_8250/block](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/block), [DOS_8250/memrw](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/memrw) |
| REL record operations | [DOS_8250/record](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/record), [DOS_8250/fndrel](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/fndrel), [DOS_8250/rel1](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/rel1), [DOS_8250/rel2](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/rel2), [DOS_8250/rel3](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/rel3), [DOS_8250/rel4](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/rel4) |
| Geometry, constants, BAM, and disk initialization | [DOS_8250/equate](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/equate), [DOS_8250/dskint](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/dskint), [DOS_8250/map](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/map) |
| REL side-sector handling | [DOS_8250/sidsec](https://github.com/mist64/cbmsrc/blob/master/DOS_8250/sidsec) |

## Corroborating Sources

Use at least one independent secondary source for ordinary changes and two when
the ROM is ambiguous, timing-sensitive, or model-dependent.

- Michael Steil's Commodore Peripheral Bus series:
  - [Part 1: IEEE-488](https://www.pagetable.com/?p=1023)
  - [Part 2: TALK/LISTEN](https://www.pagetable.com/?p=1031)
  - [Part 3: Commodore DOS](https://www.pagetable.com/?p=1038)
- MAME original-hardware models:
  - [c2040.cpp](https://github.com/mamedev/mame/blob/master/src/devices/bus/ieee488/c2040.cpp)
  - [c8050.cpp](https://github.com/mamedev/mame/blob/master/src/devices/bus/ieee488/c8050.cpp)
  - [ieee488.cpp](https://github.com/mamedev/mame/blob/master/src/devices/bus/ieee488/ieee488.cpp)
  - [c4040_dsk.cpp](https://github.com/mamedev/mame/blob/master/src/lib/formats/c4040_dsk.cpp)
  - [d80_dsk.cpp](https://github.com/mamedev/mame/blob/master/src/lib/formats/d80_dsk.cpp)
- PET Universal for MiSTer:
  - [rtl/ieee_drive/ieee_drive.sv](https://github.com/raparici/PET_Universal_MiSTer/blob/main/rtl/ieee_drive/ieee_drive.sv)
  - [rtl/ieee_drive/ieeedrv_drv.sv](https://github.com/raparici/PET_Universal_MiSTer/blob/main/rtl/ieee_drive/ieeedrv_drv.sv)
  - [rtl/ieee_drive/ieeedrv_logic.sv](https://github.com/raparici/PET_Universal_MiSTer/blob/main/rtl/ieee_drive/ieeedrv_logic.sv)
- VICE ROM-level IEEE-drive emulation:
  - [vice/src/drive/ieee/ieee.c](https://github.com/VICE-Team/svn-mirror/blob/main/vice/src/drive/ieee/ieee.c)
  - [vice/src/drive/iecieee/iecieee.c](https://github.com/VICE-Team/svn-mirror/blob/main/vice/src/drive/iecieee/iecieee.c)
- Repository summaries and original-hardware references:
  - [IEEE overview](./ieee.md)
  - [PET and the IEEE-488 Bus](http://www.primrosebank.net/computers/pet/documents/PET_and_the_IEEE488_Bus_text.pdf)
  - [Rockwell R6520 PIA](http://archive.6502.org/datasheets/rockwell_r6520_pia.pdf)
  - [Western Design Center W65C22 VIA](https://www.westerndesigncenter.com/wdc/documentation/w65c22.pdf)
