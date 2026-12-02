# config.yaml

The `config.yaml` file describes the startup choices shown by the boot menu and the configuration steps taken when the user selects a configuration.

> **⚠️ Important — please read before customizing `config.yaml`:**
>
> - **Firmware updates overwrite `config.yaml`.** If you have customized the file, be sure to back it up before applying a firmware update.
> - **The format is not stable.** It is likely to change in future firmware revisions. Do not expect forward or backward compatibility between versions.
> - **The YAML parser is custom and does not support all YAML features.** Stick to the constructs you see used in the shipped `config.yaml`.

YAML is a general file format for serializing a tree of data. It is designed to be easy for people to read and edit. If you are new to YAML, the following references are helpful:

- [YAML Basic Syntax - Learn YAML Fundamentals | YAML.cc](https://yaml.cc/tutorial/basic-syntax.html) — a gentle introduction that builds up the syntax one concept at a time.
- [Learn YAML in Y Minutes](https://learnxinyminutes.com/yaml/) — a concise tour of the language with small examples of each feature.
- [YAML Ain't Markup Language (YAML™) revision 1.2.2](https://yaml.org/spec/1.2.2/#chapter-2-language-overview) — the official specification, for when you need the authoritative details.

## Top-level settings

The root of the YAML file has two properties:

| Property | Meaning |
| --- | --- |
| `default` | Optional. The `id` of the configuration to use on power-on. If omitted, the boot menu is shown at power-on. |
| `configs` | A list of configurations to show in the boot menu. |

## Configurations

Each item in `configs` describes one boot menu option:

| Property | Meaning |
| --- | --- |
| `id` | A unique string that identifies the configuration. This is what `default` refers to. |
| `name` | A human-readable name to show in the boot menu. |
| `setup` | A list of actions to perform when this configuration is selected. |

The parser stores up to 40 text bytes for configuration IDs and names, plus
the terminating null. Longer values are truncated. The parser forwards the
`default` scalar unchanged, but the boot menu stores only its first 40 text
bytes when matching configuration IDs. Keep IDs, names, and `default` within
this limit so the menu and default selection use the intended text.

## Setup actions

Each item in a `setup` list is an action. The `action` property tells the
firmware what kind of action to perform:

| Action | Meaning |
| --- | --- |
| `load` | Copies a list of binary files from the SD card to memory addresses. This is used to initialize ROMs. |
| `patch` | Overwrites a range of bytes in memory with a hex string. This is used to overlay patches over ROMs. |
| `copy` | Copies a range of bytes in memory from one address to another. This is also used for patching ROMs. |
| `mount` | Inserts a disk image from `/disk` into an IEEE drive slot. |
| `fix-checksum` | Modifies the byte at the target address so memory matches the desired Commodore checksum after patching. |
| `set` | Configures firmware options. |

SD paths have a capacity of 256 bytes including the terminating null, matching
pico-vfs. The full path may contain at most 255 bytes, including any directory
prefix. `load` values are complete paths. `mount` filenames
are relative to `/disk/`, leaving at most 249 bytes for the filename. Overlong
paths are fatal errors, not truncated filenames.

Setup lists may also contain `if` / `then` / `else` entries. These are used when
a configuration needs different setup steps for different hardware, such as
loading different ROMs for the graphics and business keyboards.

## Firmware options

The `set` action can configure these firmware options:

| Option | Values | Meaning |
| --- | --- | --- |
| `columns` | `80` or `40` | Selects the screen width. |
| `video-ram-kb` | `1`, `2`, `3`[^vram-3], or `4` | Selects the amount of video RAM. |
| `tape` | ROM-specific bytes | Tells the firmware how to intercept `LOAD` commands for the virtual tape drive. |
| `cpu` | `physical`, `6502`, `6809`, or `auto` | Selects which CPU drives the bus: the socketed 6502, the soft 6502, the soft 6809 (SuperPET), or auto-detect (physical if populated, else soft 6502). Defaults to `auto`. |
| `machine` | `pet` or `superpet` | Selects machine I/O decoding: stock PET (default) or SuperPET expansion I/O (also implied by `cpu: "6809"`). |
| `jiffy` | `vert-drive` or `video-on` | Selects the JIFFY clock source routed to PIA1 CB1 and VIA PB5: CRTC `VERT DRIVE` (default, for 40xx/80xx/SuperPET) or legacy 2001/2001N `VIDEO ON` / `SYNC` (for Original and Upgrade ROMs). |

### Mounting disk images

Add a `mount` action to a configuration's `setup` list to automatically mount an
image when that configuration starts:

- `device`: 8 through 11 (defaults to 8)
- `drive`: 0 or 1 (defaults to 0)
- `file`: image path relative to `/disk` (for example, `example.d80` for `/disk/example.d80`)

This example mounts two images on device 8, one in each drive:

```yaml
      # Mount on device 8, drive 0 using the defaults.
      - action: "mount"
        file: "example1.d80"
      # Mount a second image on device 8, drive 1.
      - action: "mount"
        device: 8
        drive: 1
        file: "example2.d80"
```

Mounting any image enables the virtual drives and disables access to devices
connected to the physical IEEE-488 port. Eject all images to re-enable the port.
See [disk/README.md](disk/README.md) for menu instructions.

[^vram-3]: `video-ram-kb: 3` activates the experimental ColourPET 40-column mode.

## Example: *Attack of the PETSCII Robots*

The full version of [*Attack of the PETSCII Robots*](https://www.the8bitguy.com/product/petscii-robots/)
ships with a custom character ROM that replaces the stock PET font with the
graphics tiles used by the game. This example walks through adding a new boot
menu entry that loads that custom character ROM alongside the standard BASIC 4
ROMs for a 40-column PET.

### 1. Back up your existing `config.yaml`

Firmware updates overwrite `config.yaml`, so make a copy before editing:

```
/config.yaml          ← the live file
/config.backup.yaml   ← your copy
```

### 2. Copy the custom character ROM onto the SD card

Place the custom character ROM from the PETSCII Robots download onto the SD
card under `/rom/`. For this example we'll assume the file is named:

```
/rom/CHAR-ROM.bin
```

### 3. Pick an existing configuration to base the new entry on

The shipped `config.yaml` already contains a configuration named
`pet-40xx-60hz` ("PET 40xx (40 Col 60 Hz)") that loads BASIC 4, the editor
ROM, the kernal, and the standard character ROM. The only thing we need to
change is the character ROM file loaded at address `0x68000`.

### 4. Add a new configuration to `configs`

Open `config.yaml` and add a new entry to the `configs` list. The new entry
should be a sibling of the existing `- id: pet-40xx-60hz` block. Indentation
matters in YAML — line the new `- id:` up with the other `- id:` entries.

```yaml
  - id: pet-40xx-60hz-robots
    name: "PET 40xx + PETSCII Robots font"
    setup:
      - action: "load"
        files:
          - address: 0xb000
            file: "/rom/basic-4-b000.901465-23.bin"
          - address: 0xc000
            file: "/rom/basic-4-c000.901465-20.bin"
          - address: 0xd000
            file: "/rom/basic-4-d000.901465-21.bin"
          - address: 0xe000
            file: "/rom/edit-4-40-n-60Hz.901499-01.bin"
          - address: 0xf000
            file: "/rom/kernal-4.901465-22.bin"
          - address: 0x68000
            file: "/rom/CHAR-ROM.bin"   # Custom character ROM
      # Mirror 2 KB character ROM across 4 KB VROM.
      - action: "copy"
        source: 0x68000
        destination: 0x68800
        length: 0x800
      - action: "set"
        video-ram-kb: 1
        tape: "2ef415f4c9cad1d4da"
```

The only change from `pet-40xx-60hz` is the `file:` value at address
`0x68000`, which now points at the PETSCII Robots character ROM.

### 5. Save and reboot

Save `config.yaml` back to the SD card, reinsert it, and power-on the PET. The
new entry should now appear in the boot menu. Loading a BASIC program from the
game will now use the custom font.

**Tip:** If the new entry does not appear, or the machine fails to boot,
restore `config.backup.yaml` and re-check your indentation.
