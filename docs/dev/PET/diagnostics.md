# Diagnostics

## EconoPET Built-In Diagnostics

EconoPET firmware includes built-in hardware diagnostics for people building,
bringing up, or repairing EconoPET boards.

> **Warning:** Some diagnostics are destructive and can erase floppy disks or
> SD cards.

### Accessing Diagnostics

Run built-in diagnostics from a serial terminal connected to the UART pins on
the 16-pin (2x8) SWD/JTAG header (`J22`).

> **Warning:** Use a **3.3 V** USB-to-UART adapter, such as a Raspberry Pi
> Debug Probe. A 5 V TTL adapter can damage the RP2040.

With the EconoPET powered off, connect the adapter to the `MCU` row
(odd-numbered pins) of `J22`:

| `J22` pin | Silkscreen | EconoPET signal | Serial adapter pin |
| --- | --- | --- | --- |
| 1 | `GND` | Ground | `GND` |
| 7 | `RX` | RP2040 UART0 RX (input) | `TX` (transmit) |
| 9 | `TX` | RP2040 UART0 TX (output) | `RX` (receive) |

Configure the terminal for **115200 baud, 8 data bits, no parity, and 1 stop
bit (8N1)**, with hardware and software flow control disabled. Power on the
EconoPET and press **Enter** to display the `econopet>` prompt.

Enter `test` to list diagnostic plans, or run a plan with:

```text
test <plan> [count]
```

The optional `count` is the number of passes, from `1` to `255` (default `1`).
Enter `help` to list all firmware command-line commands.

### Built-In Diagnostic Plans

| Plan | Command | Description |
| --- | --- | --- |
| Memory | `test memory` | Runs an extended March C- test on PET SRAM and character BRAM, overwriting memory. |
| Bring-up | `test bup` | Runs memory checks for surface-mount bring-up before through-hole parts are installed. |
| SD card | `test sd` | Prompts you to replace the current card with a sacrificial microSD card, then runs a destructive full-stack SD test. |
| Drive | `test drive` | Tests virtual drives using an embedded PET test program and temporary scratch images in `/tmp`. Disconnect external IEEE-488 devices first. |
| IEEE-488 | `test ieee` | Runs IEEE-488 loopback and bus-isolation checks using a temporary scratch image in `/tmp`. Disconnect external IEEE-488 devices first. |

Diagnostics take exclusive control of the board and halt on completion or
failure. Reset or power-cycle the EconoPET to return to normal operation.

Plans that use SD-card scratch storage create `/tmp` before running and remove
`/tmp` and its contents during cleanup. The drive plan loads its configuration
profile before creating or mounting scratch images (a missing required ROM is a
fatal configuration error), then mounts its scratch images before resetting and
booting the PET so the IEEE pins are parked correctly, and stages its embedded
`drive-test.prg` directly into PET SRAM.

## Classic PET Diagnostics

| Test | Type | Notes |
| --- | --- | --- |
| [cbm-burnin-tests](https://github.com/fachat/cbm-burnin-tests/archive/refs/heads/master.zip) | RAM/ROM + 64K | Updated classic PET burn-in suite. ([README](https://github.com/fachat/cbm-burnin-tests#readme)) |
| [8032.mem.prg](https://www.zimmers.net/anonftp/pub/cbm/pet/utilities/8032.mem.prg) | 64K Only | Despite the name, this program tests the 64K expansion board only. |
| [testram9000.d80.gz](https://www.zimmers.net/anonftp/pub/cbm/pet/SuperPET/os9/testram9000.d80.gz) | SuperPET Only | Insert disk into drive 1 (not 0) and then run `test.main`, `test.banks`, or `test.os9` from the Waterloo menu |
| [4.0 System RAM/ROM Test V300](https://www.zimmers.net/anonftp/pub/cbm/pet/utilities/cbm_technician_disk.d80.gz) | RAM/ROM 4.0 | On the CBM technician disk, run `4.0 system 40c` or `40xx memory test`. |
| [RAM/ROM TT110 V250](https://www.zimmers.net/anonftp/pub/cbm/pet/utilities/cbm_technician_disk.d80.gz) | RAM/ROM 2.0 | On the CBM technician disk, run `40c 2.0`. |
| [System Burn-In V2007TT](https://www.zimmers.net/anonftp/pub/cbm/pet/utilities/cbm_technician_disk.d80.gz) | RAM/ROM 4.0 | On the CBM technician disk, run `80sysburn1039` or `80xx memory test`. |
| [sp9000](https://www.zimmers.net/anonftp/pub/cbm/pet/utilities/cbm_technician_disk.d80.gz) | SuperPET Only | On the CBM technician disk, run `sp9000` to test SuperPET banked memory. |

## References

* Burn-in Tests
  * [cbm-burnin-tests](https://github.com/fachat/cbm-burnin-tests)
  * [4.0 System RAM/ROM Test V300](https://www.zimmers.net/anonftp/pub/cbm/pet/utilities/cbm_technician_disk.d80.gz) - Run '4.0 system 40c' or '40xx memory test' - For 4.0 roms
  * [RAM/ROM TT110 V250](https://www.zimmers.net/anonftp/pub/cbm/pet/utilities/cbm_technician_disk.d80.gz) - Run '40c 2.0' -- For upgrade roms
  * [System Burn-In V2007TT](https://www.zimmers.net/anonftp/pub/cbm/pet/utilities/cbm_technician_disk.d80.gz) - Run '80sysburn1039' or '80xx memory test' -- For 80 col
* memory tests
  * [sp9000](https://www.zimmers.net/anonftp/pub/cbm/pet/utilities/cbm_technician_disk.d80.gz) - Run 'sp9000' -- SuperPET banked memory
  * SuperPET Memory Tests: [testram9000.d80.gz](https://www.zimmers.net/anonftp/pub/cbm/pet/SuperPET/os9/testram9000.d80.gz)
* Diagnostic Clip
  * [Andre's PET Diagnostic Site](https://6502.org/users/andre/petindex/diag/index.html)
  * [diagnostics.txt](https://www.zimmers.net/anonftp/pub/cbm/schematics/computers/pet/diagnostics.txt)
