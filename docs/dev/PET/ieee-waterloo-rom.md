# SuperPET Waterloo ROM reference

Use this inventory for the pinned Waterloo revision-12 6809 controller ROMs. Confirm conclusions against the pinned binaries, instruction boundaries, call sites, and reachable control flow.

## SuperPET Waterloo 6809 controller behavior

Use the exact Waterloo revision 12 ROM set downloaded by
[`.devcontainer/download.sh`](../../../.devcontainer/download.sh). Use the linked
6809 disassemblies for navigation and the pinned Zimmers.net binaries as the
primary byte-level evidence:

| Address range | Part | Disassembly | ROM binary | MD5 |
|---------------|------|-------------|------------|-----|
| `$A000-$BFFF` | `970018-12` | [waterloo-a000-bfff.asm](https://github.com/prachwal/personal-004/blob/main/docs/pet/disassembly/waterloo-a000-bfff.asm) | [waterloo-a000-bfff.970018-12.bin](https://www.zimmers.net/anonftp/pub/cbm/firmware/computers/pet/SuperPET/waterloo-a000-bfff.970018-12.bin) | `84cb402449c6107b7d2b636cb28f0042` |
| `$C000-$DFFF` | `970019-12` | [waterloo-c000-dfff.asm](https://github.com/prachwal/personal-004/blob/main/docs/pet/disassembly/waterloo-c000-dfff.asm) | [waterloo-c000-dfff.970019-12.bin](https://www.zimmers.net/anonftp/pub/cbm/firmware/computers/pet/SuperPET/waterloo-c000-dfff.970019-12.bin) | `0f9bd7123d99892ce80f1e7e438c2194` |
| `$E000-$FFFF` | `970034-12` | [waterloo-e000-ffff.asm](https://github.com/prachwal/personal-004/blob/main/docs/pet/disassembly/waterloo-e000-ffff.asm) | [waterloo-e000-ffff-970034-12.bin](https://www.zimmers.net/anonftp/pub/cbm/firmware/computers/pet/SuperPET/waterloo-e000-ffff-970034-12.bin) | `c03098d26dbb1a23737d3286f264bc97` |

These are generated linear
[Capstone 6809 disassemblies](https://github.com/prachwal/personal-004/blob/main/docs/pet/disassembly/README.md),
not original Waterloo source or an annotated reconstruction. They can decode
embedded strings and tables as instructions. Confirm conclusions against the
pinned ROM bytes, call sites, and reachable control flow.

Use the
[Waterloo investigation notes](https://github.com/prachwal/personal-004/blob/main/docs/pet/waterloo-investigation.md)
as a secondary call-path guide, not as primary compatibility evidence. The
notes distinguish verified traces from open hypotheses. Preserve that
distinction in implementations and reviews.

The Waterloo 6809 directly controls the PET's PIA2 and VIA. It does not invoke
the 6502 KERNAL as an intermediary. Its IEEE implementation spans the
`$A000-$BFFF` and `$C000-$DFFF` ROMs:

## Revision-12 IEEE routine map

The archived `OPSYSDIS*` and `MAP*` files on TPUG disks `(s)t8.d64`, `(s)t9.d64`,
and `(s)ta.d64` are an annotated 1983 navigation aid, not a revision authority.
`NOTE_FROM_JOHN` says that a disassembler bug may have produced bad code and only
comments identify sections the author considered reliable. `NOTE_FROM_DICK`
identifies the files as John A. Toebes VIII's paged operating-system disassembly
and partial map, but neither note identifies the ROM revision. Do not use their
labels or addresses without checking the pinned binaries.

The tables below were cross-checked against the revision-12 images whose MD5
values are listed above. An address is a callable entry only when the binary
starts on the archived instruction boundary and the archived disassembly shows
a caller or a complete leaf routine with its own return. Names present in `OPSYSDIS*` but absent from `MAP*` (for example `ByteOut_`,
`sysrdbyt`, and `openf`) are archived disassembly labels, not invented roles.
Neither archive is original Waterloo source. Inferred descriptions are marked
as roles in the tables.

### Callable bus and disk-command entries

These entries either access the IEEE registers directly or deliberately invoke
the lower-level routines to produce an IEEE transaction. Use the electrical
entries for focused gateware tests and the disk-command entries for integrated
gateware and firmware tests.

| Address | Archived label or role | Entry evidence | Revision-12 behavior and test relevance |
|---------|------------------------|----------------|-----------------------------------------|
| `$BCD0` | `addrbcd0`, generic OPEN sender | Starts `34 06 32 7E CC 00 14`; called by `ieeopen` and `sysdirop`. | Addresses the device as listener with OPEN secondary offset `$F0`, sends the filename, and terminates it with EOI and UNLISTEN. This is the normal end-to-end disk OPEN entry. |
| `$BD11` | `addrbd11`, CLOSE/role release | Starts `34 06 CC 00 15`; called by `$D331` and `sysdircl`. | Sends a CLOSE secondary command (`$E0 + SA`) when required, then ends TALK or LISTEN if this FCB owns the active role. |
| `$BD51` | `addrbd51`, REL OPEN sender | Starts `34 06 32 7E CC 00 16`; called by `ieeopen` at `$D308`. | Sends the REL filename followed by `L,` and the record length as the EOI byte, then UNLISTENs. |
| `$BD96` | `addrbd96`, SCRATCH sender | Starts `34 06 C6 0F AE E4`; called by `sysscrat`. | Selects command channel 15, sends `S` plus the parsed name, then sends CR with EOI and UNLISTENs. |
| `$BDC6` | `addrbdc6`, RENAME sender | Starts `34 06 C6 0F AE E4`; called by `sysrenam`. | Selects command channel 15 and sends `R` plus the new and old names separated by `=` before EOI and UNLISTEN. |
| `$BE23` | `addrbe23`, drive initialize sender | Starts `34 06 C6 0F AE E4`; called by `sysmount`. | Selects command channel 15 and sends `I0` or `I1` followed by EOI and UNLISTEN. |
| `$BE53` | final-byte and UNLISTEN helper | Starts `34 06 4F E6 61 8D 05`; called by the OPEN and REL-position paths. | Sends one EOI-marked byte through `$BE5F`, then calls `$C0D0`. It is useful for verifying final-byte EOI and command termination together. |
| `$BE5F` | EOI byte output | Starts `34 06 BD C1 76`; called by `$BE53`, `$D3DE`, and write paths. | Calls `$C176`, sends the byte through `$BE6F`, then calls `$C17E`. This is the focused EOI-send entry. |
| `$BE6F` | `ByteOut_` | Starts `34 06 CC 00 17 BD E7 6B`; called throughout the command and write paths. | Drives complemented DIO through PIA2 port B, waits for NRFD and NDAC, reports absent-device or timeout status through the active control block, and releases DAV and DIO on exit. |
| `$BEFB` | byte input | Starts `32 7F CC 00 18 BD E7 6B`; called by status, read, and directory paths. | Asserts NDAC and NRFD, waits for DAV, samples EOI and complemented DIO, releases NDAC, waits for DAV release, then re-arms NDAC and releases DIO. |
| `$BF98` | REL position sender | Starts `34 06 32 E8 EF CC 00 19`; called by `sysseek`. | Sends five bytes `P`, channel, record low, record high, and `$00` on command channel 15. The trailing position byte `$00`, not record high, carries EOI through `$BE53`, followed by UNLISTEN. |
| `$BFEF` | status-channel reader | Starts `34 06 32 E8 ED CC 00 1A`; called by seek, scratch, rename, mount, read, and error paths. | Talks on command channel 15, reads through CR, UNTALKs, and treats status prefixes `00` and `01` as success. |
| `$C072` | `SetLstnr` | Starts `34 06 CC 00 1B BD E7 6B`; called by all listener-side senders. | Resolves any prior role, asserts ATN, sends MLA and MSA, then releases ATN. This is the focused LISTEN-addressing entry. |
| `$C0D0` | `UNListen` | Starts `CC 00 1C BD E7 6B`; called by `$BE53` and role replacement. | Calls `$C14F`, sends `$3F`, releases ATN, and clears the active-role flag. |
| `$C0DD` | `SetTalkr` | Starts `34 06 CC 00 1D BD E7 6B`; called by read and directory paths. | Resolves any prior role, asserts ATN, sends MTA and MSA, asserts NRFD, then releases ATN. This is the focused TALK-addressing entry. |
| `$C13C` | `UNTalk_` | Starts `CC 00 1E BD E7 6B`; called by close and role replacement. | Calls `$C14F`, sends `$5F`, releases ATN, and clears the active-role flag. |
| `$C14F` | `ATNDown_` | Starts `4F F6 E8 40 CA 02`; called by the address and termination routines. | Releases NRFD and NDAC, waits for DAV to release, then asserts ATN. Use it to verify controller line ordering, not disk protocol. |
| `$C16E` | `ATNUp_` | Starts `4F F6 E8 40 CA 04`; called by the address and termination routines. | Releases ATN through the shared `$C1C4` store. Use it to verify the VIA mapping and ATN polarity. |
| `$C176` | `EOIDown_` | Starts `4F F6 E8 11 C4 F7`; called by `$BE5F`. | Asserts EOI through PIA1 control register `$E811`. |
| `$C17E` | `EOIUp_` | Starts `4F F6 E8 11 CA 08`; called by `$BE5F`. | Releases EOI through PIA1 control register `$E811`. |
| `$C188` | `IEEEInit` | Starts `0F 77 4F F6 E8 11 CA 38`; called by `sysioini` at `$C1F5`. | Configures the PIAs and VIA, releases DIO and EOI, establishes the initial ATN/NRFD state, and clears the active role. This is the correct focused initialization entry. |

### Internal labels that are not independent entries

Do not start a ROM test at an address merely because `MAP*` names it, unless
it is useful to do so for white-box testing.

| Address | Label | Why it is not an independent entry |
|---------|-------|------------------------------------|
| `$BEA2` | byte-output continuation | It is inside `$BE6F`, after the prologue, active-control-block lookup, absent-device check, and DIO setup. Entering here does not implement `ByteOut_`. |
| `$C137` | `SetFin_` | It is the shared tail of `$C072` and `$C0DD`. It calls `$C16E`, then falls through to `$C139`, which removes their saved `D` before returning. A direct `JSR $C137` corrupts the caller's stack. |
| `$C139` | `SetTdone` | It is only the `LEAS 2,S; RTS` epilogue for `$C072` and `$C0DD`. |
| `$C147` | `CMDFin_` | It is the shared command-completion tail reached from `$C0D0` and `$C13C`, not a separately called routine. |
| `$C184` | `EOISet_` | It is the shared final store and return reached by branches from `$C176` and `$C17E`. The archive has no caller that treats it as a standalone EOI operation. |
| `$C1C4` | `ATNSet_` | It is the shared final store and return reached by branches from `$C14F` and `$C16E` and by fall-through from `$C188`. The archive has no standalone call to it. |

The following archived numeric labels are not instruction boundaries in the
pinned revision. They must not be promoted to entries, even for white-box tests:

| Address | Archived anchor | Binary evidence and disposition |
|---------|-----------------|---------------------------------|
| `$B29C` | `addrb29c` | Operand of `JSR $C9D6` at `$B29B` (`BD C9 D6`). The complete close wrapper starts at `$B292`. |
| `$C6E7` | `addrc6e7` | Displacement of `BEQ $C6ED` at `$C6E6` (`27 05`), inside sysnl. |
| `$C6FF` | `addrc6ff` | Indexed postbyte of `STB [,S]` at `$C6FE` (`E7 F4`), inside sysnl. |
| `$D33C` | `addrd33c` | Register mask of `PSHS D` at `$D33B` (`34 06`). `$D33B` is the IEEE read adapter entry. |
| `$DD75` | `addrdd75` | Address operand of `STB $E810` at `$DD74` (`F7 E8 10`), inside keyboard initialization. |
| `$FF86` | `addrff86` | Opcode byte following the page prefix of `LDY #$0100` at `$FF85` (`10 8E 01 00`), inside reset initialization. |

### Wrappers and parser helpers without direct IEEE register access

None of these routines directly accesses `$E810`, `$E811`, `$E820-$E823`, or
`$E840`. The `$Cxxx` dispatchers and `$Dxxx` adapters can still cause bus
traffic by calling the `$BCxx-$C1xx` routines, so they are valid full-stack
entry points but not electrical primitive tests. The `$Exxx` helpers only
parse or mutate FCB state and are not evidence that the gateware or firmware
drive implementation works.

| Address | Map label or inferred role | Entry evidence | Relevance |
|---------|----------------------------|----------------|-----------|
| `$C1F5` | `sysioini` | Starts `BD E7 7A 4F 5F 34 06`; target of the `$B0A8` public trampoline. | Initializes all system I/O and eventually calls `$C188`. Use `$C188`, not `$C1F5`, for a focused IEEE initialization test. |
| `$C244` | `sysopen` | Starts `34 06 32 7E 4F 5F`; reached through the public file API. | Parses and dispatches all device types, calling `$D28C` only for IEEE. It is an application-level OPEN entry, not an IEEE primitive. |
| `$C2A5` | `sysclose` | Starts `34 06 32 7E CC 00 01`. | Dispatches IEEE close through `$D331`; it adds FCB and generic-device handling. |
| `$C2D8` | `sysread` | Starts `34 06 32 7C CC 00 02`. | Implements record buffering and format handling, then uses `$C0DD`, `$D33B`, and `$BFEF` for IEEE files. |
| `$C52C` | `syswrite` | Starts `34 06 32 7D CC 00 03`. | Implements record sizing and buffering, then uses `$C072`, `$D37B`, or `$BE5F` for IEEE files. |
| `$C6C6` | `sysnl` | Starts `34 06 32 7C CC 00 08`. | Implements end-of-record policy and dispatches IEEE termination through `$D3DE` or `$BE5F`. |
| `$C7F7` | `sysskip` | Starts `34 06 32 7D CC 00 09`. | Skips to the next record by calling `sysread` or `sysnl`; it has no IEEE logic of its own. |
| `$C846` | `sysseek` | Starts `34 06 32 7E CC 00 0A`. | Validates REL access, adds one to the caller record number, dispatches positioning through `$BF98`, and reads status through `$BFEF`. A returned `50` prefix is cleared for seek. |
| `$C8C9` | `sysscrat` | Starts `34 06 32 7E CC 00 0B`. | Parses and dispatches disk SCRATCH through `$BD96`, then reads status through `$BFEF`. |
| `$C90A` | `sysrenam` | Starts `34 06 32 7E CC 00 0C`. | Parses and dispatches disk RENAME through `$BDC6`, then reads status through `$BFEF`. |
| `$C963` | `sysmount` | Starts `34 06 32 7E CC 00 0D`. | Parses and dispatches disk initialize through `$BE23`, then reads status through `$BFEF`. |
| `$C9D6` | `geterror` | Starts `34 06 32 7E CC 00 0E`. | Applies cached FCB error policy and calls `$BFEF` only when a disk status read is required. |
| `$CA99` | `sysdirop` | Starts `34 06 32 7E CC 00 11`. | Opens a directory through `$BCD0`, addresses TALK through `$C0DD`, and consumes its two-byte header through `$BEFB`. |
| `$CAEA` | `sysdirrd` | Starts `34 06 32 7E CC 00 12`. | Reads and reformats directory records by repeated calls to `$BEFB`. |
| `$CB98` | `sysdircl` | Starts `34 06 32 7E CC 00 13`. | Dispatches disk directory close through `$BD11`. |
| `$D28C` | `ieeopen` | Starts `34 06 AE E4 E6 02`; called by `sysopen`. | Rewrites mode suffixes and dispatches to `$BD51` for REL or `$BCD0` otherwise. Use only for full OPEN-path testing. |
| `$D331` | IEEE close adapter | Starts `34 06 EC E4 BD BD 11`; called by `sysclose`. | A stack adapter around `$BD11`. It adds no IEEE behavior. |
| `$D33B` | IEEE read adapter | Starts `34 06 32 7F 4F AE 61`; called by `sysread`. | Checks cached EOF/EOR flags, calls `$BEFB`, and updates FCB status. It adds no electrical behavior. |
| `$D37B` | IEEE write adapter | Starts `34 06 4F AE E4 E6 0C`; called by `syswrite` through `outbyte`. | Clears FCB status and performs printer character translation before calling `$BE6F`. It adds no disk handshake behavior. |
| `$D3DE` | IEEE end-record adapter | Starts `34 06 CC 00 0D BD BE 5F`; called by `sysnl`. | Sends CR through `$BE5F` and updates printer state. It adds no electrical behavior. |
| `$E1EE` | `chkfname` | Starts `34 06 CC 00 0F BD E7 6B`. | Parses file type, device, secondary address, drive, and disk filename before `sysopen`. No bus access occurs. |
| `$E2EE` | `chkdirpm` | Starts `34 06 CC 00 10 BD E7 6B`. | Parses directory or mount parameters and constructs `$0` or `$1`. No bus access occurs. |
| `$E373` | `chkdevnm` | Starts `32 7E 9E 13 6F 02`. | Maps a textual device name to an FCB device code and defaults an omitted device to disk 8. No bus access occurs. |
| `$E3D1` | `chkieedv` | Starts `32 7E BD E6 D5 ED E4`. | Parses an IEEE primary address, defaulting disk to 8 and printer to 4. No bus access occurs. |
| `$E408` | `chkieesa` | Starts `32 7E 9E 68 E6 84`. | Parses a `-secondary-address` suffix or calls `$E570` for a disk default. No bus access occurs. |
| `$E444` | `chkdskdr` | Starts `32 7E 9E 68 E6 84`. | Parses a `/drive` suffix and defaults to drive 0. No bus access occurs. |
| `$E47D` | `chddevcd` | Starts `9E 13 E6 02 26 0A`. | Validates the device/file separator and marks a disk-style filename. No bus access occurs. |
| `$E4C6` | `chkrcdsz` | Starts `34 06 9E 11 EC 01`. | Validates the requested record size against the selected format. No bus access occurs. |
| `$E570` | `ieegetsa` | Starts `32 7C C6 02 9E 13`. | Allocates an unused secondary address, starting at `$02`, from the active FCB list. No bus access occurs. |
| `$E5B9` | `ieedname` | Starts `BD E4 7D 9E 11 AE 04`. | Forms the disk filename with drive prefix and default `,SEQ` or `,PRG` type. No bus access occurs. |

### Additional Waterloo application and support entries

For normal Waterloo calls, the first word argument is in D, subsequent word
arguments start at `2,S` on callee entry, and the caller removes those extra
arguments. `CALL.MACRO` implements this convention. D/B carry return values.
Use DP=0 and initialized system RAM. Application FCB pointers and their
parameter-block pointers at FCB+4 are distinct: the transport routines take
the latter, while the file API takes the former. Byte senders take the byte
in B and use the active parameter block at `$02`. `SetLstnr` takes a parameter
block in D plus a stacked secondary-command offset. `SetTalkr` takes the
parameter block in D. Preserve these distinctions in ROM tests.

| Address | Archived label or inferred role | Entry bytes | Required state and relevance |
|---------|---------------------------------|-------------|------------------------------|
| `$F303` | `monitor file-load command (unlabelled in OPSYSDIS.26)` | `32 E8 E6 BD B0 C6 E7 E4` | Reads a filename from default input, opens mode L through openf_, calls $F39E, and closes the FCB. Complete 26-byte-frame entry, distinct from loadcmd at $AC20. |
| `$F39E` | `addrf39e / monitor module reader` | `34 06 32 74 1F 41 C6 06` | FCB in D. Reads six-byte headers and payloads through $F3FB, checks errorf_, selects the bank via $EFFC for type 1, stops on type 2, and restores bank zero. Requires initialized monitor state. |
| `$F3FB` | `addrf3fb / monitor byte reader` | `34 06 EC 64 34 06 C3 00` | FCB in D, destination and nonzero count on stack. Copies bytes through fgetchar_ at $B0D8. Decrements the count after each byte; zero is not an empty transfer. |
| `$AC20` | `loadcmd` | `34 06 32 7D EC 63 34 06` | Filename string in D. Opens using mode L through openf_, invokes loadprog on success, and closes through closef_. `$AC30` is an internal argument-load instruction, not its entry. |
| `$AC59` | `loadprog` | `34 06 32 73 4F 5F DD 2A` | FCB in D. Reads six-byte module headers and payloads through progread, supports banked loads, checks errorf_, and sets the program-start vector. Requires initialized banks and FCB state. |
| `$ACFC` | `progread` | `34 06 EC 66 34 06 EC 66` | FCB in D, buffer and count on stack. Stack adapter to public sysread_ at `$B108`. |
| `$B1C1` | `initstd` | `BD D4 06 4F 5F DD 6B CC` | Initializes the FCB pool and default terminal input/output FCBs. Establishes defaults used by the application wrappers, not an IEEE reset. |
| `$B1E5` | `getchar` | `DC 6B 7E B2 A6 34 06 4F` | Reads one character from default input FCB `$6B` through fgetchar. |
| `$B1EA` | `putchar` | `34 06 4F E6 61 34 06 DC` | Byte in B. Writes through default output FCB `$6D` and fputchar. |
| `$B1F9` | `putnl` | `DC 6D 7E B3 24 34 06 EC` | Ends a record on default output FCB through fputnl. |
| `$B1FE` | `getrec` | `34 06 EC 64 34 06 EC 62` | Buffer in D, capacity on stack. Reads a record from default input through fgetrec. |
| `$B20F` | `putrec` | `34 06 EC 64 34 06 EC 62` | Buffer in D, length on stack. Writes a record to default output through fputrec. |
| `$B221` | `printf` | `35 10 34 06 34 10 1F 41` | Format string in D and variadic stack arguments. Repackages the return address and calls the archived sprintf formatter on default output. |
| `$B23B` | `openf` | `34 06 32 E8 CA BD D4 12` | Filename in D, mode-string pointer on stack. Allocates FCB, copies strings to workspace, calls sysopen and geterror, frees failed opens, and returns FCB or zero. |
| `$B292` | `closef` | `34 06 EC E4 BD C2 A5 EC` | FCB in D. Calls sysclose, geterror and freefcb. Generic file API, not the low-level CLOSE sender. |
| `$B2A6` | `fgetchar` | `34 06 32 7F AE 61 E6 98` | FCB in D. Reads through sysread and implements cached EOR/EOF and CR policy. |
| `$B2FD` | `fputchar` | `34 06 32 7F 4F E6 66 E7` | FCB in D, character word on stack. Calls syswrite for one byte and updates cached status. |
| `$B324` | `fputnl` | `34 06 CC FF FF 34 06 EC` | FCB in D. Calls sysnl with reset-status argument `$FFFF`. |
| `$B333` | `fgetrec` | `34 06 32 7E 4F 5F ED E4` | FCB in D, buffer and count on stack. Skips previous record, invokes sysread, returns count, and caches status. |
| `$B367` | `fputrec` | `34 06 EC E4 BD C7 F7 AE` | FCB in D, buffer and count on stack. Calls sysskip, syswrite and sysnl, caching status. |
| `$B3AA` | `fprintf` | `34 06 1F 41 C6 04 3A 34` | FCB in D, format and substitutions on stack. Calls the shared formatter. |
| `$B3BA` | `sprintf` | `34 06 32 E8 E5 EC F8 1F` | Archived name, not a memory-only C sprintf. FCB in D, argument-block pointer on stack. Formats through fputchar/fputnl and can therefore cause IEEE output. |
| `$B4A3` | `fseek` | `34 06 EC E4 BD C7 F7 AE` | FCB in D, record number on stack. Ends current record through sysskip, invokes sysseek and caches status. |
| `$B4C9` | `eor` | `34 06 AE E4 E6 03 C1 01` | FCB in D. Tests cached status at FCB+3 against 1. No bus transaction. |
| `$B4D3` | `eof` | `34 06 AE E4 E6 03 C1 02` | FCB in D. Tests cached status at FCB+3 against 2. No bus transaction. |
| `$B4E5` | `errorf` | `34 06 32 7F EC 61 26 07` | FCB in D, or zero for global status. A nonzero FCB can invoke geterror and a disk status read. |
| `$B510` | `errormsg` | `34 06 CC 03 00 32 62 39` | Returns pointer `$0300` to the global message buffer. Does not read the disk. |
| `$B518` | `scratchf` | `34 06 32 E8 D5 BD D4 12` | Filename in D. Allocates temporary FCB and workspace, dispatches sysscrat and frees the FCB. |
| `$B543` | `renamef` | `34 06 32 E8 AC BD D4 12` | Old filename in D, new-name pointer on stack. Allocates temporary FCB/workspace and dispatches sysrenam. |
| `$B58B` | `mount` | `34 06 32 E8 D5 BD D4 12` | Device/drive string in D. Allocates temporary FCB/workspace and dispatches sysmount. |
| `$B5BD` | `timeout` | `34 06 AE E4 AE 04 34 10` | FCB in D, timeout word on stack. Sets parameter-block+7. Zero selects unbounded handshake waits. No bus transaction. |
| `$B5D2` | `diropenf` | `34 06 32 E8 D5 BD D4 12` | Device/drive string in D. Allocates an FCB and calls sysdirop. Returns FCB or zero. Binary prologue allocates 43 bytes despite archive placeholder. |
| `$B610` | `dirreadf` | `34 06 EC 64 34 06 EC 62` | Directory FCB in D, destination buffer on stack. Calls sysdirrd and caches status. |
| `$B627` | `dirclosef` | `34 06 EC E4 BD CB 98 EC` | Directory FCB in D. Calls sysdircl then freefcb. |
| `$B636` | `global status clear` | `0F 6A 8E 03 00 6F 84 39` | Clears `$6A` and first message byte at `$0300`. Called by system I/O and allocation. No bus transaction. |
| `$B63E` | `global EOF setter` | `C6 02 D7 6A CC 03 00 34` | Sets `$6A=2` and copies eof to `$0300`. Does not receive a byte. |
| `$B650` | `timeout error setter` | `CC B6 6A 34 06 C6 03 D7` | Loads timeout message and falls through `$B653`. Sets global error 3. Does not perform a handshake. |
| `$B653` | `global error-message setter` | `34 06 C6 03 D7 6A CC 03` | Message pointer in D. Own prologue saves D, sets `$6A=3`, and copies the message to `$0300`. Independent callable entry, not an unsafe tail. |
| `$C4D2` | `sysrdbyt / MAP sysread7` | `34 06 32 7D CC 00 06 BD` | FCB in D. Complete byte-input dispatcher, hook 6. Resolves FCB+4 and calls `$D33B` for IEEE. It is not a sysread continuation despite the MAP name. |
| `$C669` | `outbyte` | `34 06 32 7E CC 00 07 BD` | FCB in D, byte on stack. Complete output dispatcher, hook 7. Resolves FCB+4 and calls `$D37B` for IEEE. |
| `$C9A5` | `getacmod` | `34 06 EC 64 BD B7 B1 34` | Parameter block in D, mode string on stack. Decodes mode through the table at `$B18C` and sets access flags or error. No bus access. |
| `$CA15` | `chekcod2` | `34 06 AE E4 E6 98 04 C1` | FCB in D. Tests parameter-block status for EOF (2), returning boolean D. Complete leaf helper even without a direct caller in the audited graph. |
| `$CA20` | `chekcod1` | `34 06 AE E4 E6 98 04 C1` | FCB in D. Tests parameter-block status for EOR (1), returning boolean D. Called repeatedly by sysread. |
| `$D406` | `initfcbs` | `CC 05 7F DD 75 DD 73 9E` | Initializes FCB-pool bounds `$73/$75` to `$057F` and clears its sentinel. Called by initstd. No bus access. |
| `$D412` | `asignfcb` | `32 7A BD B6 36 DC 75 ED` | Allocates a 26-byte slot downward within `$0480-$057F`, links it into the FCB ring and initializes status. Returns FCB in D or zero plus an error. No bus access. |
| `$D483` | `freefcb` | `34 06 32 7C EC 64 C3 FF` | FCB in D, valid circular FCB list required. Unlinks and marks the slot free, coalesces the pool boundary. No bus access. |
| `$E476` | `invfname` | `9E 68 E6 84 26 3D 39 9E` | Checks the remaining filename text at `$68`, using the existing parser state. Returns if empty, otherwise enters the invalid-filename error tail. |
| `$E4DF` | `record-format parser` | `32 7E 4F 5F 9E 11 ED 01` | Uses parser globals `$11/$13/$68`. Initializes and parses record format and optional record size. Called by chkfname. No bus access. |
| `$E6C0` | `alphabetic-prefix scanner` | `32 7E DC 68 ED E4 4F E6` | Returns the length of the alphabetic prefix at `$68`. Used by device and format parsing. |
| `$E6D5` | `numeric-prefix scanner` | `32 7E DC 68 ED E4 4F E6` | Returns the length of the numeric prefix at `$68`. Used by primary, secondary, drive and record-size parsing. |
| `$E6F1` | `consume filename prefix` | `34 06 DC 68 34 06 E3 62` | Count in D. Removes that many bytes from the string at `$68` using the overlapping copy helper. No bus access. |
| `$E76B` | `system I/O hook dispatch` | `1F 01 E6 89 05 80 27 06` | Hook index in D. Tests byte at `$0580+index`, otherwise returns. If enabled, jumps indirectly through `$05C0+index`. Clear hooks for native-ROM tests. |
| `$E77A` | `clear system I/O hooks` | `32 7E CC 05 80 ED E4 83` | Clears `$0580-$05FF`. Called by sysioini. Prevents user hooks from changing native I/O behavior. |
| `$DD48` | `keyboard/PIA1 initialization` | `C6 1E F7 01 2A 7F 01 2B` | Called by terminal initialization. Programs `$E810/$E811/$E813`, including releasing EOI. Shared hardware setup, not a complete IEEE initialization. |
| `$FE74` | `early PIA1/clock initialization` | `32 79 C6 FF F7 EF F1 7F` | Called during restart. Clears PIA1 control and data/direction registers before sysioini configures IEEE. Not a focused bus operation. |
| `$F000` | `restart1` | `10 CE 02 20 BD FE 74 BD` | Boot entry sets S itself, calls `$FE74` and system I/O initialization, then enters startup. Not a subroutine returning to a test caller. |
| `$FF80` | `reset-vector target` | `8E FF B1 C6 07 10 8E 01` | Reached through hardware vector `$FFFE`. Initializes interrupt dispatch and jumps to restart1. Do not invoke with JSR expecting a return. |

### Waterloo public file and disk vectors

Each row is an independently verified three-byte JMP. These application ABI
entries are relevant even though the trampoline itself has no electrical
behavior. Date/time, generic request, and keyboard-enable vectors interleaved
in this block are excluded from the file/disk API and recorded in the ledger.

| Address | Public label | Implementation target | Exact bytes |
|---------|--------------|-----------------------|-------------|
| `$B09F` | `diropenf_` | `$B5D2` | `7E B5 D2` |
| `$B0A2` | `dirreadf_` | `$B610` | `7E B6 10` |
| `$B0A5` | `dirclose_` | `$B627` | `7E B6 27` |
| `$B0A8` | `sysioini_` | `$C1F5` | `7E C1 F5` |
| `$B0AB` | `initstd_` | `$B1C1` | `7E B1 C1` |
| `$B0AE` | `openf_` | `$B23B` | `7E B2 3B` |
| `$B0B1` | `closef_` | `$B292` | `7E B2 92` |
| `$B0B4` | `fseek_` | `$B4A3` | `7E B4 A3` |
| `$B0B7` | `printf_` | `$B221` | `7E B2 21` |
| `$B0BA` | `putrec_` | `$B20F` | `7E B2 0F` |
| `$B0BD` | `putchar_` | `$B1EA` | `7E B1 EA` |
| `$B0C0` | `putnl_` | `$B1F9` | `7E B1 F9` |
| `$B0C3` | `getrec_` | `$B1FE` | `7E B1 FE` |
| `$B0C6` | `getchar_` | `$B1E5` | `7E B1 E5` |
| `$B0C9` | `fprintf_` | `$B3AA` | `7E B3 AA` |
| `$B0CC` | `fputrec_` | `$B367` | `7E B3 67` |
| `$B0CF` | `fputchar_` | `$B2FD` | `7E B2 FD` |
| `$B0D2` | `fputnl_` | `$B324` | `7E B3 24` |
| `$B0D5` | `fgetrec_` | `$B333` | `7E B3 33` |
| `$B0D8` | `fgetchar_` | `$B2A6` | `7E B2 A6` |
| `$B0DB` | `eor_` | `$B4C9` | `7E B4 C9` |
| `$B0DE` | `eof_` | `$B4D3` | `7E B4 D3` |
| `$B0E1` | `errorf_` | `$B4E5` | `7E B4 E5` |
| `$B0E4` | `errormsg_` | `$B510` | `7E B5 10` |
| `$B0E7` | `mount_` | `$B58B` | `7E B5 8B` |
| `$B0EA` | `scratchf_` | `$B518` | `7E B5 18` |
| `$B0ED` | `renamef_` | `$B543` | `7E B5 43` |
| `$B105` | `timeout_` | `$B5BD` | `7E B5 BD` |
| `$B108` | `sysread_` | `$C2D8` | `7E C2 D8` |
| `$B10B` | `syswrite_` | `$C52C` | `7E C5 2C` |
| `$B10E` | `sysnl_` | `$C6C6` | `7E C6 C6` |

The standard PET I/O range `$E800-$EFFF` lies inside the 6809 ROM address
range but must override ROM. In particular, `$E820-$E83F` must select PIA2 and
`$E840-$E87F` must select the VIA. This is required by the direct register
accesses above, matches
[VICE `petmem.c`](https://github.com/VICE-Team/svn-mirror/blob/main/vice/src/pet/petmem.c),
and is implemented by
[`address_decoding.sv`](../../../gw/EconoPET/src/address_decoding.sv). A test that
loads the Waterloo ROM without this I/O hole cannot establish IEEE behavior.

For TALK termination and counted-read continuation, trace these routines:

- `$C13C` calls `$C14F`, sends UNTALK byte `$5F`, then calls `$C16E` to
  release ATN.
- `$C14F-$C16D` releases NRFD by setting `$E840` bit 1, releases NDAC by
  setting `$E821` bit 3, waits for DAV to release through `$E840` bit 7, then
  clears `$E840` bit 2 to assert ATN.
- `$C16E-$C175` sets `$E840` bit 2 to release ATN.

Tests that claim Waterloo compatibility must reproduce this register-write and
handshake order. Do not substitute ATN-before-NDAC termination. A fast FPGA
talker can already have the next byte's DAV asserted when `$C14F` releases
NDAC, so review FIFO advancement and resumed TALK data explicitly.

Do not use PET 6502 BASIC or KERNAL memory-map labels as symbols for the
Waterloo 6809 ROMs merely because an address matches. Derive routine boundaries
and behavior from the pinned Waterloo binaries and their call sites.

The Waterloo module-load path starts at `loadcmd` `$AC20`. `$AC30` is an
internal instruction preparing the mode pointer before the call at `$AC37`
to `openf_` `$B0AE`, which jumps to `openf` `$B23B`. Its call at `$B240`
reaches `asignfcb` `$D412`. The allocator examines RAM pool/list state,
returns zero on exhaustion, and performs no IEEE transaction. A successful
allocation continues through `sysopen` `$C244`, `ieeopen` `$D28C`, and the
normal OPEN sender, then `geterror`. Successful module reads use `loadprog`
`$AC59` and `progread` `$ACFC` through `sysread_` `$B108`. This resolves the
static call path, not the cause of a particular failed runtime load. Displayed
`Loading` or `Program not found` text alone is not compatibility evidence.

These tables document static entry and calling-contract evidence. They do not
claim that every listed entry has an executed full-ROM compatibility test. See
[the system-test evidence reference](../../../test/system/reference.md) for
executed ROM coverage.

