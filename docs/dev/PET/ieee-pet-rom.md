# PET controller ROM reference

Use this inventory for Upgrade ROMs (KERNAL 2.0) and 4.0 ROMs (KERNAL
4.0/4.1) controller-side IEEE behavior. Confirm each conclusion against the
identified installed ROM and its reachable call path.

## PET controller-side behavior

Original ROMs (KERNAL 1.0) have a flawed IEEE implementation and are not native
compatibility targets. "ROM 2.0" in the Original set refers to a BASIC ROM
revision, not a separate KERNAL 2.0 IEEE implementation. The repository's
[ROM 2.0 entry](./roms.md#rom-20) describes it as identical to ROM 1.0 except
for BASIC H1. Upgrade ROMs use the corrected KERNAL 2.0. This reference
verifies the installed `901465-03` image specifically, along with the 4.0 ROM
family (KERNAL 4.0/4.1):

- Upgrade ROM (KERNAL 2.0) reconstructed IEEE primitives:
  [KERNAL_PET_2.0_REC/ob1src](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_2.0_REC/ob1src)
- Upgrade ROM (KERNAL 2.0) reconstructed LOAD/OPEN, SAVE/CLOSE, and
  channel-I/O paths:
  [ob2src](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_2.0_REC/ob2src),
  [ob3src](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_2.0_REC/ob3src),
  and
  [ob4src](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_2.0_REC/ob4src)
- 4.0 ROM (KERNAL 4.0) reconstructed IEEE primitives and controller
  sequences:
  [KERNAL_PET_4.0_REC/ob1src](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_4.0_REC/ob1src)

- IEEE send/receive primitives, TALK, LISTEN, UNTALK, UNLISTEN, secondary
  addressing, EOI, and handshakes:
  [KERNAL_PET_4.0_1979-10-23/ob1src](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_4.0_1979-10-23/ob1src)
- LOAD and OPEN byte sequences:
  [KERNAL_PET_4.0_1979-10-23/ob2src](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_4.0_1979-10-23/ob2src)
- SAVE and CLOSE byte sequences:
  [KERNAL_PET_4.0_1979-10-23/ob3src](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_4.0_1979-10-23/ob3src)
- CHKIN/CHRIN and channel input behavior:
  [KERNAL_PET_4.0_1979-10-23/ob4src](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_4.0_1979-10-23/ob4src)
- 4.0 ROM disk statement parsing, command construction, and public vectors:
  [dos.syntax](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_4.0_REC/dos.syntax),
  [dos.write](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_4.0_REC/dos.write),
  and
  [ob7src](https://github.com/mist64/cbmsrc/blob/master/KERNAL_PET_4.0_REC/ob7src)

In the tables, "Upgrade ROM" identifies the installed corrected KERNAL 2.0
image; `901465-03` is the byte-level authority for its `ACPTR` behavior.

| ROM family/image | Address range | Part | ROM binary | MD5 |
|-----------|---------------|------|------------|-----|
| Upgrade ROM (KERNAL 2.0) | `$F000-$FFFF` | `901465-03` | [kernal-2.901465-03.bin](https://www.zimmers.net/anonftp/pub/cbm/firmware/computers/pet/kernal-2.901465-03.bin) | `51a38bfef8f9e72cb64bf7d874b4c8c6` |
| 4.0 ROM (disk statements) | `$D000-$DFFF` | `901465-21` | [basic-4-d000.901465-21.bin](https://www.zimmers.net/anonftp/pub/cbm/firmware/computers/pet/basic-4-d000.901465-21.bin) | `ab780e94772dca756a0678a17b5bc3a2` |
| 4.0 ROMs (KERNAL 4.0/4.1) | `$F000-$FFFF` | `901465-22` | [kernal-4.901465-22.bin](https://www.zimmers.net/anonftp/pub/cbm/firmware/computers/pet/kernal-4.901465-22.bin) | `16ec21443ea5431ab63d511061054e6f` |

Use the repository's generated
[PET memory map](./memorymap-gen.csv) as the authoritative
cross-version symbol map. Its `2.0` and `4.0` columns supply the two address
columns below. Preserve the map's case-sensitive names: `DOPEN` is the public
vector while `dopen` is the disk implementation; `STOP` is BASIC's statement
handler while `stop` is the KERNAL routine; `LIST4` and `list4` are unrelated
BASIC and IEEE labels. Reconstructed listings use uppercase names in separate
assembly units, so do not join them to this map by uppercasing symbol names.
The addresses, instruction boundaries, and behavior were then
checked against the
[PET2](https://github.com/ethandicks/cbmsymbols/blob/master/listings/PET2.txt)
and
[PET4](https://github.com/ethandicks/cbmsymbols/blob/master/listings/PET4.txt)
assembler listings, the
[8032 4.0 ROM disassembly](https://www.zimmers.net/anonftp/pub/cbm/src/pet/pet_rom4_disassembly.txt),
and the installed binaries. Every listing byte present in the Upgrade ROM range
matched `901465-03`. Every listed byte in the 4.0 ROM `$D000` and `$F000` ranges
matched except the source placeholders at `CKSUMD` (`$DE9D`) and `CKSUMF`
(`$FD5C`), which contain generated checksum bytes in the installed images.
Source labels describe internal structure and are not automatically safe entry
points.

The dated 1979 4.0 ROM source is not the final byte-level revision authority.
Its LOAD path calls `SECND` after TALK, while the reconstructed source and
installed `901465-22` call `TKSA` at `$F379`. The production path therefore
performs the talk-side receive-line setup before releasing ATN. No separate
4.1 F-ROM was found. The patched BASIC B-ROM still uses `901465-22`.

### Callable IEEE transport entries

These routines directly manipulate PIA2 or VIA IEEE lines, or deliberately
enter the byte handshake. Use `ISOUR` and `ACPTR` for electrical handshake
tests. Use the addressing and termination entries for controller-sequence
tests.

| Upgrade ROM address | 4.0 ROM address | Source label or role | Entry evidence | Observable behavior and test relevance |
|-----------------|---------------|----------------------|----------------|----------------------------------------|
| `$E1DE` | `$E000` | `CINT`, editor-resident system initialization | The authoritative map names both entries. Upgrade ROM starts `A9 7F 8D 4E E8`. 4.0 ROM is editor-dependent and starts either the implementation or a jump to it. | Initializes system I/O including the IEEE-facing PIA and VIA registers. It is useful for full-machine startup, but it is outside the KERNAL ROM and is not a focused bus-reset primitive. |
| `$F0B6` | `$F0D2` | `TALK` | Upgrade ROM starts `A9 40 D0 02 A9 20`. 4.0 ROM starts `A9 40 2C A9 20`. Called by LOAD and CHKIN paths, and by 4.0 ROM `EREAD`. | Enters `LIST1` with the TALK base `$40`, combines it with `FA`, asserts ATN, and sends MTA. It does not send the secondary address. |
| `$F0BA` | `$F0D5` | `LISTN` | Both start `A9 20 48 AD 40 E8`. Called by OPEN, SAVE, CLOSE, CHKOUT, and 4.0 ROM command paths. | Enters `LIST1` with the LISTEN base `$20`, combines it with `FA`, asserts ATN, and sends MLA. |
| `$F0BC` | `$F0D7` | `LIST1`, command-byte sender | Both start `48 AD 40 E8 09 02 8D 40`. Called by `UNLSN`, and reached by `TALK`, `LISTN`, and `UNTLK`. | Releases the receive handshake lines, flushes a pending `CIOUT` byte with EOI when required, waits for DAV release, asserts ATN, and sends `A OR FA` through `ISOUR`. Use only with a valid base command in A and a valid `FA`. |
| `$F0EE` | `$F109` | `ISOUR`, physical byte output | Both start `A9 3C 8D 23 E8 AD 40 E8`. Called by `LIST1`, `SECND`, `TKSA`, and `CIOUT`. | Takes the logical byte in `BSOUR` and complements it for PIA2 output, waits for NRFD and NDAC, applies the VIA timer policy (with 4.0 ROM's optional STOP-key retry), then releases DAV and DIO. This is the focused controller-output handshake. |
| `$F128` | `$F143` | `SECND` | Upgrade ROM starts `85 A5 20 EE F0 AD 40 E8`. 4.0 ROM starts `85 A5 20 09 F1 AD 40 E8`. Called by OPEN, SAVE, CLOSE, and CHKOUT. | Sends A as a listener secondary command through `ISOUR`, then falls into `SCATN` to release ATN. |
| `$F12D` | `$F148` | `SCATN`, release ATN | Both start `AD 40 E8 09 04 8D 40 E8`. Called by `SECND` and `TKATN`, and reached after UNLISTEN. | Sets VIA port-B bit 2 to release ATN. Use it for a focused ATN-polarity test, not as a complete address sequence. |
| `$F164` | `$F193` | `TKSA` | Upgrade ROM starts `85 A5 20 EE F0 20 46 F1`. 4.0 ROM starts `85 A5 20 09 F1 20 75 F1`. Called by CHKIN. 4.0 ROM LOAD and `EREAD` also call it. | Sends A as a talker secondary command, establishes controller-listener handshake state through `TKATN`, and releases ATN. |
| `$F169` | `$F198` | `TKATN` | Upgrade ROM starts `20 46 F1 4C 2D F1`. 4.0 ROM starts `20 75 F1 4C 48 F1`. Called by `TKSA` and by CHKIN for a negative secondary address. | Asserts NRFD, prepares PIA2 for input, and then jumps to `SCATN`. It is the correct talk-to-data transition entry. |
| `$F16F` | `$F19E` | `CIOUT`, buffered IEEE output | Both start `24 A0 30 04 C6 A0 D0 05`. Called by `BSOUT`, OPEN, and SAVE paths. | Buffers A in `BSOUR` and sends the previously buffered byte when required. The final pending byte is flushed with EOI by the next command or UNLISTEN. Do not expect one call to produce the current byte immediately. |
| `$F17F` | `$F1AE` | `UNTLK` | Upgrade ROM starts `A9 5F D0 02 A9 3F`. 4.0 ROM starts `AD 40 E8 29 FB 8D 40 E8`. Called by LOAD, `CLRCHN`, and 4.0 ROM status reads. | Sends `$5F`. Upgrade ROM enters `LIST1`, which releases NRFD and NDAC before asserting ATN. 4.0 ROM asserts ATN first, then enters the shared command path. Keep these termination-order tests separate. |
| `$F183` | `$F1B9` | `UNLSN` | Upgrade ROM starts `A9 3F EA EA 20 BC F0`. 4.0 ROM starts `A9 3F 20 D7 F0 D0 88`. Called by OPEN, SAVE, CLOSE, `CLRCHN`, and 4.0 ROM disk paths. | Sends `$3F` through `LIST1`, flushing a pending output byte with EOI first, then releases ATN through `SCATN`. |
| `$F18C` | `$F1C0` | `ACPTR`, physical byte input | Both start `A9 34 8D 21 E8 AD 40 E8`. Called by LOAD, `BASIN`, and 4.0 ROM `EREAD`. | Asserts NDAC, releases NRFD, waits for DAV, asserts NRFD, samples EOI and complemented DIO, releases NDAC, waits for DAV release, then re-arms NDAC while leaving NRFD asserted. This is the focused controller-input handshake. |
| `$F146` | `$F175` | `ER001`, receive-state setup/recovery | Upgrade ROM starts `AD 40 E8 29 FD 8D 40 E8`. 4.0 ROM has the same bytes. Both `TKATN` implementations call it with `JSR`. | Asserts NRFD and NDAC and returns CR in A. Does not release ATN. A valid prepared-state helper, also entered by receive-timeout handling. |

The transport routines merge status into `SATUS`/ST at `$96`: `$01` is an
output/listener timeout, `$02` is an input timeout, `$40` is EOI, and `$80` is
device not present. VERIFY sets `SATUS` to `$10` on a compare failure (it does not OR that bit into the previous status).

### Callable KERNAL channel and file entries

These entries intentionally invoke the transport routines. They are valid
integrated tests, but they include file-table, parser, screen, cassette, and
error-message behavior that is unrelated to the electrical handshake.

| Upgrade ROM address | 4.0 ROM address | Source label or role | Entry evidence | Behavior and test relevance |
|-----------------|---------------|----------------------|----------------|-----------------------------|
| `$F466` | `$F4A5` | `OPENI`, IEEE OPEN sender | Upgrade ROM starts `A5 D3 30 F5 A4 D1 F0 F1`. 4.0 ROM starts `A5 D3 30 F5 A4 D1 F0 F1`. Called by generic OPEN, LOAD, and SAVE. | With `FA`, `SA`, `FNLEN`, and `FNADR` prepared, sends MLA, `$F0 OR SA`, the filename through `CIOUT`, and UNLISTEN. This is the generic end-to-end OPEN transaction. |
| `$F2AE` | `$F2E2` | `CLOS5`/`FCLOSE`, close logical file in A | Upgrade ROM starts `20 8D F2 D0 4D 20 99 F2`. 4.0 ROM starts `20 C1 F2 D0 4D 20 CD F2`. Called by generic CLOSE. 4.0 ROM `DCLOSE` also jumps here. | Looks up the logical file, calls `CLSE1` for IEEE devices, and removes the table entry. |
| `$F6F0` | `$F72F` | `CLSE1`, IEEE CLOSE sender | Upgrade ROM starts `24 D3 30 78 20 BA F0 A5`. 4.0 ROM starts `24 D3 30 78 20 D5 F0 A5`. Called by CLOSE and after LOAD/SAVE. | If SA is nonnegative, sends MLA, `$E0 OR (SA AND $0F)`, and UNLISTEN. A negative SA deliberately suppresses the close command. |
| `$F322` | `$F356` | `LD15`, LOAD/VERIFY device dispatcher | Upgrade ROM starts `A5 D4 D0 03 4C 03 CE C9`. 4.0 ROM starts `A5 D4 D0 03 4C 00 BF C9`. Called by LOAD and the resident monitor. | For IEEE devices, sends OPEN, TALK, the secondary address, reads the two-byte load address and data through `ACPTR`, UNTALKs, and closes. Upgrade ROM uses `SECND` after TALK. 4.0 ROM uses `TKSA` and checks status before the second address byte. |
| `$F3C9` | `$F408` | `LOADNP`, load with prepared parameters | Upgrade ROM starts `20 8D F6 A9 FF C5 9B D0`. 4.0 ROM starts `20 CC F6 A9 FF C5 9B D0`. 4.0 ROM `DLOAD` jumps here. | Copies BASIC bounds, waits for the keyboard switch state, and calls `LD15`. Use this only when the LOAD parameters have already been prepared. |
| `$F6A1` | `$F6E0` | `SV3`, save with prepared parameters | Upgrade ROM starts `20 8D F6 A5 D4 D0 05 A0`. 4.0 ROM starts `20 CC F6 A5 D4 D0 05 A0`. 4.0 ROM `DSAVE` jumps here. | Copies BASIC bounds and falls into `SV5`. It is an integrated prepared-state entry, not an IEEE primitive. |
| `$F6A4` | `$F6E3` | `SV5`, SAVE device dispatcher | Upgrade ROM starts `A5 D4 D0 05 A0 74 4C 70`. 4.0 ROM starts `A5 D4 D0 05 A0 74 4C AF`. Called by SAVE and the resident monitor. | For IEEE devices, sends OPEN, MLA, secondary `$61`, the start address and data through `CIOUT`, then UNLISTENs and closes. |
| `$F770` | `$F7AF` | `CHKIN` | Both start `48 8A 48 98 48 A9 00 85`. Public vector `$FFC6`. | Selects logical file X. For IEEE input it sends TALK and the stored secondary address, then makes the device the default input. 4.0 ROM first invalidates cached `DS$`. |
| `$F7BC` | `$F7FE` | `CHKOUT`/`CKOUT` | Both start `48 8A 48 98 48 A9 00 85`. Public vector `$FFC9`. | Selects logical file X. For IEEE output it sends LISTEN and the stored secondary address, then makes the device the default output. 4.0 ROM first invalidates cached `DS$`. |
| `$F272` | `$F2A6` | `CLRCHN`/`CLRCH` | Upgrade ROM starts `A5 B0 C9 04 90 03 20 83`. 4.0 ROM starts `A5 B0 C9 04 90 03 20 B9`. Public vector `$FFCC`. | Sends UNLISTEN for an active IEEE output and UNTALK for an active IEEE input, then restores screen and keyboard defaults. |
| `-` | `$F563` | `OP94`, prepared generic OPEN | 4.0 ROM starts `A5 D2 F0 F6 A0 0E 20 C1`. Called by `DOPEN` and `APPEND`. | Validates prepared `LA`, `FA`, `SA`, `FNLEN`, and `FNADR`, installs the file-table entry, then reaches `OPENI` for IEEE. Upgrade ROM has equivalent inline code but no archived caller or source entry at its initial `LDA LA`. |

### 4.0 ROM disk-statement and status entries

4.0 ROM's disk commands are not implemented in `901465-22`. The KERNAL adds
`JMP` trampolines at `$FF93-$FFBD`, but their implementations are in
`901465-21` at `$D000-$DFFF`. Upgrade ROM uses `$FF93-$FFBD` for resident-monitor
code and has none of these entries. The addresses below name the implementation
first and the public trampoline second.

| Upgrade ROM address | 4.0 ROM address | Source label or BASIC statement | Entry evidence | Command behavior and test relevance |
|-----------------|---------------|---------------------------------|----------------|-------------------------------------|
| `-` | `$DAC7` via `$FF93` | `CONCAT` | Starts `20 68 DC 20 1D D8 A0 22`. `$FF93` is `JMP $DAC7`. | Parses and sends `C<dest-drive>:<dest>=<dest-drive>:<dest>,<source-drive>:<source>` on command channel 15 through `TRANS`. |
| `-` | `$D942` via `$FF96` | `DOPEN` | Starts `20 68 DC 20 2E D8 29 22`. `$FF96` is `JMP $D942`. | Parses `DOPEN`, allocates a secondary address, builds the drive/name/type/mode/record-length string, and enters `OP94`. |
| `-` | `$DA07` via `$FF99` | `DCLOSE` | Starts `20 68 DC 29 F3 F0 03 4C`. `$FF99` is `JMP $DA07`. | Clears cached disk status and closes one logical file through `CLOS5`, or every open file matching the selected primary device address `FA` through `DCLALL` (both disk drive numbers). |
| `-` | `$D7AF` via `$FF9C` | `RECORD` | Starts `A9 01 8D 3A 03 20 76 00`. `$FF9C` is `JMP $D7AF`. | Parses channel, record number, and optional position, then `BOBREC` sends binary `P`, channel, record low/high, and position on command channel 15. |
| `-` | `$D9D2` via `$FF9F` | `FORMAT`/`HEADER` | Starts `20 68 DC 20 04 D8 29 11`. `$FF9F` is `JMP $D9D2`. | Validates name and optional disk ID, closes files on the drive, obtains confirmation in direct mode, and sends `N<drive>:<name>[,<id>]`. |
| `-` | `$DA65` via `$FFA2` | `COLECT`, BASIC `COLLECT` | Starts `20 68 DC 20 18 D8 20 1B`. `$FFA2` is `JMP $DA65`. | Closes files on the drive and sends `V[<drive>]` on command channel 15. |
| `-` | `$DA7E` via `$FFA5` | `BACKUP` | Starts `20 68 DC 29 30 C9 30 F0`. `$FFA5` is `JMP $DA7E`. | Closes affected files and sends `D<destination-drive>=<source-drive>`. |
| `-` | `$DAA7` via `$FFA8` | `COPY` | Starts `20 68 DC 29 30 C9 30 D0`. `$FFA8` is `JMP $DAA7`. | Sends the parsed `C<destination-drive>:<destination>=<source-drive>:<source>` command through `TRANS`. |
| `-` | `$D977` via `$FFAB` | `APPEND` | Starts `20 68 DC 20 2E D8 29 E2`. `$FFAB` is `JMP $D977`. | Allocates a secondary address, builds `<drive>:<name>,A`, and enters prepared generic OPEN through `OP94`. |
| `-` | `$DB0D` via `$FFAE` | `DSAVE` | Starts `20 68 DC 20 0B D8 29 66`. `$FFAE` is `JMP $DB0D`. | Builds the disk filename, optionally prefixes `@`, then enters `SV3` to perform the normal KERNAL SAVE transaction. |
| `-` | `$DB3A` via `$FFB1` | `DLOAD` | Starts `20 68 DC 20 0B D8 29 E6`. `$FFB1` is `JMP $DB3A`. | Builds the disk filename, clears VERIFY mode, and enters `LOADNP` to perform the normal KERNAL LOAD transaction. |
| `-` | `$D873` via `$FFB4` | `CATLOG`, BASIC `DIRECTORY`/`CATALOG` | Starts `A5 D2 85 B3 20 68 DC 20`. `$FFB4` is `JMP $D873`. | Opens `$` or `$<drive>` as logical file 14, reads and formats the directory stream, then closes it. This exercises OPEN, TALK, repeated `ACPTR`, and CLOSE. |
| `-` | `$DB55` via `$FFB7` | `RENAME` | Starts `20 68 DC 20 24 D8 29 E4`. `$FFB7` is `JMP $DB55`. | Sends `R<drive>:<new>=<drive>:<old>` through command channel 15. |
| `-` | `$DB66` via `$FFBA` | `SCRTCH`, BASIC `SCRATCH` | Starts `20 68 DC 20 04 D8 20 9E`. `$FFBA` is `JMP $DB66`. | Obtains confirmation in direct mode, sends `S<drive>:<name>`, then reads and optionally prints the disk status. |
| `-` | `$D991` | `ERRCHL`, user status entry | Starts `A5 0D D0 16 A9 28 85 0D`. Source marks it `ENTRY FOR USER`. | Reuses an allocated `DS$` buffer or falls into `GETDS` to allocate one, then performs the same status-channel read. |
| `-` | `$D995` via `$FFBD` | `GETDS`, BASIC `DS$`/`READDS` | Starts `A9 28 85 0D 20 1D C6 86`. `$FFBD` is `JMP $D995`. | Allocates the 40-byte `DS$` buffer, defaults `FA` to 8, TALKs on secondary `$6F`, reads through CR with `ACPTR`, and UNTALKs. This is the 4.0 ROM integrated status-channel entry. |

### Wrappers and helpers without direct IEEE register access

The generic I/O wrappers can cause bus traffic through the entries above. The
parsers and state helpers do not establish any gateware or drive-firmware
behavior by themselves.

| Upgrade ROM address | 4.0 ROM address | Source label or role | Entry evidence | Relevance |
|-----------------|---------------|----------------------|----------------|-----------|
| `$F521` via `$FFC0` | `$F560` via `$FFC0` | `OPEN`, BASIC OPEN parser | Upgrade ROM starts `20 CE F4 A5 D2 F0 F6 A0`. 4.0 ROM starts `20 0D F5 A5 D2 F0 F6 A0`. | Parses BASIC text, installs a file-table entry, and calls `OPENI` only for IEEE devices. Use `OPENI` or `OP94` for a prepared-state transaction. |
| `$F2A9` via `$FFC3` | `$F2DD` via `$FFC3` | `CLOSE`, BASIC CLOSE parser | Upgrade ROM starts `20 CE F4 A5 D2 20 8D F2`. 4.0 ROM starts `20 0D F5 A5 D2 20 C1 F2`. | Parses BASIC text, then enters `CLOS5`. |
| `$F3C2` via `$FFD5` | `$F401` via `$FFD5` | `LOAD`, BASIC LOAD/VERIFY front end | Upgrade ROM starts `A9 00 85 9D 20 3E F4`. 4.0 ROM starts `A9 00 85 9D 20 7D F4`. | Parses BASIC LOAD arguments, waits for key-switch stability, and calls `LD15`. |
| `$F69E` via `$FFD8` | `$F6DD` via `$FFD8` | `SAVE`, BASIC SAVE front end | Upgrade ROM starts `20 3E F4 20 8D F6 A5 D4`. 4.0 ROM starts `20 7D F4 20 CC F6 A5 D4`. | Parses BASIC SAVE arguments, copies BASIC bounds, and enters `SV5`. |
| `$F4B7` via `$FFDB` | `$F4F6` via `$FFDB` | `VER`, BASIC VERIFY front end | Upgrade ROM starts `A9 01 85 9D 20 C6 F3 A5`. 4.0 ROM starts `A9 01 85 9D 20 05 F4 A5`. | Sets `VERCK`, reuses the LOAD path, and compares received bytes instead of storing them. It sets SATUS to `$10` on a mismatch. |
| `$F1D1` via `$FFE4` | `$F205` via `$FFE4` | `GETIN` | Both start `A9 00 85 96 A5 AF D0 17`. | Dispatches keyboard, tape, or IEEE input. The IEEE branch jumps to `ACPTR`, but GETIN adds current-device policy. |
| `$F1E1` via `$FFCF` | `$F215` via `$FFCF` | `BASIN`/`CHRIN` | Both start `A5 AF D0 0B A5 C6 85 A4`. | Dispatches screen, tape, or IEEE input. Use `ACPTR` for an electrical receive test. |
| `$F232` via `$FFD2` | `$F266` via `$FFD2` | `BSOUT`/`CHROUT` | Both start `48 A5 B0 C9 03 D0 04 68`. | Dispatches screen, tape, or IEEE output. The IEEE branch jumps to buffered `CIOUT`. |
| `$F26E` via `$FFE7` | `$F2A2` via `$FFE7` | `CLALL` | Upgrade ROM starts `A9 00 85 AE A5 B0 C9 04`. 4.0 ROM starts `A9 00 85 AE A5 B0 C9 04`. | Clears the open-file count and falls into `CLRCHN`. It aborts file bookkeeping rather than issuing CLOSE commands for each file. |
| `$F43E` | `$F47D` | `PARS1` | Both start `A2 00 86 96 86 D1 86 D3`. | Parses LOAD/SAVE arguments only. It performs no IEEE access. |
| `$F4CE` | `$F50D` | `PARS2` | Both start `A2 00 86 D3 86 96 86 D1`. | Parses OPEN/CLOSE arguments only. It performs no IEEE access. |
| `$F28D` | `$F2C1` | `JLTLK`, file-table lookup | Both start `A6 AE CA 30 16 DD 51 02`. | Finds logical file A in LAT, returning index X and comparison flags. No bus access. |
| `$F299` | `$F2CD` | `JZ100`, load file parameters | Both start `BD 51 02 85 D2 BD 5B 02`. | Loads LA, FA and SA from file-table index X. No bus access. |
| `$FB7F` | `$FBC4` | `UDST`, status-bit merge | Both start `05 96 85 96 60`. | ORs A into `SATUS` and returns. It records EOI and timeout results but does not perform a handshake. |
| `-` | `$DC68` | `DOSPAR`, 4.0 ROM disk parser | Starts `A2 00 8E 3E 03 86 D2 8E`. | Parses disk-statement parameters into `LA`, `FA`, drive, filename, record, and option fields. No bus access occurs. |
| `-` | `$DA1B` | `DCLALL`, close all files on a device | Starts `A5 D4 A6 AE CA 30 0E DD`. | Walks the file table and invokes `CLOS10` for matching `FA` values, irrespective of disk drive number. It adds no electrical behavior. |
| `-` | `$DBFA` | `SENDP`, 4.0 ROM command builder | Starts `A2 00 8D 41 03 20 E1 DB`. | Expands a `TABLD` template into `TBUFF` and sets `FNLEN`/`FNADR`. It does not transmit the command. |
| `-` | `$DBE1` | `OLDCLR`, 4.0 ROM status-cache reset | Starts `98 48 A5 0D F0 0A A0 28`. | Invalidates the allocated `DS$` string and clears `SATUS`. It performs no bus access. |

The shared `$FFC0-$FFEA` entries are three-byte `JMP` trampolines to generic
OPEN, CLOSE, CHKIN, CHKOUT, CLRCHN, CHRIN, CHROUT, LOAD, SAVE, VERIFY, SYS,
STOP, GETIN, CLALL, and UDTIM implementations. The 4.0 ROM-only `$FF93-$FFBD`
disk vectors are listed above. Do not treat Upgrade ROM bytes at `$FF93-$FFBD` as
those vectors. That range contains resident-monitor code in `901465-03`.
Unlike later Commodore KERNALs, these PET OPEN, CLOSE, LOAD, SAVE, and VERIFY
targets parse the current BASIC text stream. They are not `SETNAM`/`SETLFS`
register APIs.

### Shared PET public I/O vectors

These vectors are callable ABI entries distinct from their implementation
addresses. The 4.0 ROM disk-only vectors are paired with their targets above.
SYS (`$FFDE`) and UDTIM (`$FFEA`) are generic execution/time services, not file
or IEEE entries, and are outside this file's scope.

| Upgrade ROM address | 4.0 ROM address | Source role | Exact bytes | Target and calling convention |
|-----------------|---------------|-------------|-------------|-------------------------------|
| `$FFC0` | `$FFC0` | `OPEN` public vector | Upgrade ROM: `4C 21 F5`. 4.0 ROM: `4C 60 F5`. | JMP to Upgrade ROM `$F521` or 4.0 ROM `$F560`. Uses the implementation calling convention above. |
| `$FFC3` | `$FFC3` | `CLOSE` public vector | Upgrade ROM: `4C A9 F2`. 4.0 ROM: `4C DD F2`. | JMP to Upgrade ROM `$F2A9` or 4.0 ROM `$F2DD`. Uses the implementation calling convention above. |
| `$FFC6` | `$FFC6` | `CHKIN` public vector | Upgrade ROM: `4C 70 F7`. 4.0 ROM: `4C AF F7`. | JMP to Upgrade ROM `$F770` or 4.0 ROM `$F7AF`. Uses the implementation calling convention above. |
| `$FFC9` | `$FFC9` | `CHKOUT` public vector | Upgrade ROM: `4C BC F7`. 4.0 ROM: `4C FE F7`. | JMP to Upgrade ROM `$F7BC` or 4.0 ROM `$F7FE`. Uses the implementation calling convention above. |
| `$FFCC` | `$FFCC` | `CLRCHN` public vector | Upgrade ROM: `4C 72 F2`. 4.0 ROM: `4C A6 F2`. | JMP to Upgrade ROM `$F272` or 4.0 ROM `$F2A6`. Uses the implementation calling convention above. |
| `$FFCF` | `$FFCF` | `CHRIN` public vector | Upgrade ROM: `4C E1 F1`. 4.0 ROM: `4C 15 F2`. | JMP to Upgrade ROM `$F1E1` or 4.0 ROM `$F215`. Uses the implementation calling convention above. |
| `$FFD2` | `$FFD2` | `CHROUT` public vector | Upgrade ROM: `4C 32 F2`. 4.0 ROM: `4C 66 F2`. | JMP to Upgrade ROM `$F232` or 4.0 ROM `$F266`. Uses the implementation calling convention above. |
| `$FFD5` | `$FFD5` | `LOAD` public vector | Upgrade ROM: `4C C2 F3`. 4.0 ROM: `4C 01 F4`. | JMP to Upgrade ROM `$F3C2` or 4.0 ROM `$F401`. Uses the implementation calling convention above. |
| `$FFD8` | `$FFD8` | `SAVE` public vector | Upgrade ROM: `4C 9E F6`. 4.0 ROM: `4C DD F6`. | JMP to Upgrade ROM `$F69E` or 4.0 ROM `$F6DD`. Uses the implementation calling convention above. |
| `$FFDB` | `$FFDB` | `VERIFY` public vector | Upgrade ROM: `4C B7 F4`. 4.0 ROM: `4C F6 F4`. | JMP to Upgrade ROM `$F4B7` or 4.0 ROM `$F4F6`. Uses the implementation calling convention above. |
| `$FFE1` | `$FFE1` | `STOP` public vector | Upgrade ROM: `4C 0F F3`. 4.0 ROM: `4C 43 F3`. | JMP to Upgrade ROM `$F30F` or 4.0 ROM `$F343`. Uses the implementation calling convention above. |
| `$FFE4` | `$FFE4` | `GETIN` public vector | Upgrade ROM: `4C D1 F1`. 4.0 ROM: `4C 05 F2`. | JMP to Upgrade ROM `$F1D1` or 4.0 ROM `$F205`. Uses the implementation calling convention above. |
| `$FFE7` | `$FFE7` | `CLALL` public vector | Upgrade ROM: `4C 6E F2`. 4.0 ROM: `4C A2 F2`. | JMP to Upgrade ROM `$F26E` or 4.0 ROM `$F2A2`. Uses the implementation calling convention above. |

### Internal continuations and prepared-state entries

A prepared-state entry is callable when its documented register, flag, memory,
and bus prerequisites hold. It is not the same as a stack-dependent continuation.
The following first group contains internal phases. The second group contains
legitimate alternate entries that must remain in the callable inventory.

| Upgrade ROM address | 4.0 ROM address | Label | Why it is not a standalone entry |
|-----------------|---------------|-------|----------------------------------|
| `$F0DF` | `$F0FA` | `LIST2` | It begins with `PLA` to recover the byte pushed by `LIST1`. A direct JSR consumes the caller's return address as command data and corrupts the stack. |
| `$F0E4` | `$F0FF` | `LIST4` | It assumes `LIST1` already released the receive lines and placed the addressed command in `BSOUR`. A direct call can send stale data under an invalid line state. |
| `$F103/$F10D/$F112/$F11D` | `$F11E/$F128/$F12D/$F138` | `ISR1`/`ISR0`/`ISR2`/`ISR3` | These are wait, timeout, and cleanup phases inside `ISOUR`. They require DIO, DAV, the timer, and saved state established by the prologue. |
| `$F177/$F17C` | `$F1A6/$F1AB` | `CI2`/`CI4` | These are the send-previous-byte and buffer-current-byte branches inside `CIOUT`. `CI2` relies on CIOUT's A value and `CI4` bypasses the required prior-byte decision. |
| `$F199/$F19E/$F1BA/$F1C5` | `$F1CD/$F1D2/$F1EE/$F1F9` | `ACP00`/`ACP01`/`ACP03`/`ACP05` | These are timer, wait, sample, and DAV-release phases inside `ACPTR`. They assume the input handshake was initialized at the real entry. |
| `$F7A1/$F7AE/$F7B1` | `$F7E3/$F7F0/$F7F3` | `JX3301`/`JX340`/`JX350` | These are mid-CHKIN addressing and status labels. They assume CHKIN saved the selected device on the stack. Their common tail executes `PLA`, so a direct JSR corrupts the return address. |
| `-` | `$F831` | `JX3701` | 4.0 ROM reaches this after CHKOUT saves the selected device and clears `DS$`. Direct entry skips that setup and later consumes an unsaved stack byte. Upgrade ROM has no separate label before its LISTEN call. |
| `$F7F8/$F7FB` | `$F83D/$F840` | `JX380`/`JX390` | These are mid-CHKOUT secondary-address and status labels. They assume CHKOUT's saved registers and device byte. The common tail executes `PLA`. |

Prepared-state entries (the prerequisites are part of the calling contract):

| Upgrade ROM address | 4.0 ROM address | Label | Required state and use |
|-----------------|---------------|-------|------------------------|
| `$F2B3` | `$F2E7` | `CLOS10` | Callable close-and-remove entry, explicitly called by 4.0 ROM `DCLALL`. X must identify an existing logical-file table entry. It calls `JZ100`, saves X, performs device close, then removes the table entry. Use `CLOS5` when starting with a logical file number in A. |
| `$F526` | `$F565` | `FOPEN` | The label is a `BEQ` that depends on flags set by the preceding `LDA LA` or, for 4.0 ROM CATALOG, by a prior call. 4.0 ROM's safe prepared-parameter entry is `OP94` at `$F563`. Upgrade ROM has no source-labelled equivalent. |
| `$F475` | `$F4B4` | `OPENIB` | It starts by sending a secondary command. It assumes the device is already LISTEN-addressed and that `FNLEN`/`FNADR` describe the message. 4.0 ROM `TRANS1` uses it, but it is not a complete OPEN entry. |
| `-` | `$D9B3` | `EREAD` | It is the bus-reading tail of `GETDS`. It assumes a valid `DS$` descriptor and buffer pointer. Use `$D995`/`$FFBD` for the complete status operation. |
| `-` | `$DA31` | `BOBREC` | It is the command-building tail reached after `RECORD` parsing. It assumes prepared logical-file and record fields before jumping to `TRANS1`. |
| `-` | `$DA98` | `TRANS` | It expects a command-template offset in Y and a template length in A, then calls `SENDP` and falls into `TRANS1`. It is a callable command sender with those explicit parameters. |
| `-` | `$DA9B` | `TRANS1` | It sends a prepared `FNLEN`/`FNADR` buffer on command channel 15 through `OPENIB`. It does not parse or build a command. |

### Additional called and prepared-state PET helpers

These are part of the file/disk call graph, including parser and error helpers.
They require the calling state described below. They are not all electrical
primitives, and a routine that deliberately unwinds a parser or error stack
must not be used as an ordinary leaf call. Source labels, instruction bytes,
call sites, and excluded continuations are recorded in the tables below.

| Upgrade ROM address | 4.0 ROM address | Source label | Entry bytes | Required state and relevance |
|-----------------|---------------|--------------|-------------|------------------------------|
| `$F301` | `$F335` | `STOP1` | Upgrade ROM: `A5 9B C9 EF D0 07`. 4.0 ROM: `A5 9B C9 EF D0 07`. | Tests the STOP key and clears active channels on STOP. Changes keyboard state. Required by LOAD/SAVE, directory and timeout paths. |
| `$F30F` | `$F343` | `STOP` | Upgrade ROM: `20 01 F3 4C 3F C7`. 4.0 ROM: `20 35 F3 4C C6 B7`. | Calls STOP1, then jumps to BASIC stop handling. Public vector `$FFE1`. May unwind into BASIC rather than return normally. |
| `$F3C6` | `$F405` | `LD10` | Upgrade ROM: `20 3E F4 20 8D F6`. 4.0 ROM: `20 7D F4 20 CC F6`. | Alternate LOAD parser used by VERIFY. Requires VERCK already selected and a valid BASIC text pointer. Falls through LOADNP. |
| `$F68D` | `$F6CC` | `SV60` | Upgrade ROM: `A5 2A 85 C9 A5 2B`. 4.0 ROM: `A5 2A 85 C9 A5 2B`. | Copies BASIC start/end bounds to transfer pointers. No bus access. |
| `$FB76` | `$FBBB` | `RD300` | Upgrade ROM: `A5 FC 85 C8 A5 FB`. 4.0 ROM: `A5 FC 85 C8 A5 FB`. | Copies STAL/STAH to SAL/SAH for SAVE. Despite its location in tape source, it is also a called IEEE SAVE helper. |
| `$FCC6` | `$FD0B` | `WRT62` | Upgrade ROM: `A5 C8 C5 CA D0 04`. 4.0 ROM: `A5 C8 C5 CA D0 04`. | Compares SAL/SAH with EAL/EAH for SAVE completion. Requires valid pointers. No bus access. |
| `$F460` | `$F49F` | `PR070` | Upgrade ROM: `20 16 F5 4C 78 D6`. 4.0 ROM: `20 55 F5 4C D4 C8`. | Parses a comma and byte argument through PR150 and GETBYT. Requires BASIC parser state. |
| `$F519` | `$F558` | `PR130` | Upgrade ROM: `20 76 00 D0 F7 4C`. 4.0 ROM: `20 76 00 D0 F7 4C`. | Checks that an argument follows at the current BASIC text pointer. Missing arguments raise a BASIC syntax error. |
| `$F50E` | `$F54D` | `PR140` | Upgrade ROM: `20 76 00 D0 02 68`. 4.0 ROM: `20 76 00 D0 02 68`. | Optional-argument probe. On end-of-statement it discards its own return address, returning from the enclosing parser. Requires that enclosing parser frame. |
| `$F516` | `$F555` | `PR150` | Upgrade ROM: `20 F8 CD 20 76 00`. 4.0 ROM: `20 F5 BE 20 76 00`. | Consumes a required comma then enters PR130. Requires BASIC parser state. |
| `-` | `$BFC1` | `ISVDS` | 4.0 ROM: `C9 44 D0 0E C0 D3`. | Prepared BASIC string-variable dispatch with A/Y holding the variable identity. Recognizes DS$, calls CHKDS, and returns its cached descriptor through STRLIT; other names return through STRRTS. |
| `-` | `$BFFC` | `CHKDS` | 4.0 ROM: `A5 0D D0 D3 4C BD`. | Callable DS/DS$ cache guard. Returns if DSDESC is populated; otherwise jumps through READDS at $FFBD. This routine crosses the B-ROM/C-ROM boundary at $C000. |
| `-` | `$C01C` | `QDSAV` | 4.0 ROM: `C9 44 D0 20 C0 53`. | Prepared BASIC numeric-variable dispatch with A/Y holding the variable identity. Recognizes DS, calls CHKDS, and converts the first two status-string digits to a BASIC number. Other variables continue through GOMOVF. |
| `$F4FD` | `$F53C` | `PR200` | Upgrade ROM: `20 9F CC 20 7D D5`. 4.0 ROM: `20 98 BD 20 B5 C7`. | Evaluates a filename string and sets FNLEN/FNADR. Requires BASIC expression and string workspace. |
| `$F156` | `$F185` | `MSG` | Upgrade ROM: `B9 00 F0 08 29 7F`. 4.0 ROM: `B9 00 F0 08 29 7F`. | Prints a high-bit-terminated ROM message starting at offset Y through editor PRT. Presentation helper, no IEEE transport. |
| `$F315` | `$F349` | `SPMSG` | Upgrade ROM: `20 1D F3 D0 F4 4C`. 4.0 ROM: `20 51 F3 D0 F4 4C`. | Prints MSG only in direct mode. Requires Y to name a message offset. |
| `$F31D` | `$F351` | `TXTST` | Upgrade ROM: `A5 78 C9 02 60 A5`. 4.0 ROM: `A5 78 C9 02 60 A5`. | Tests the BASIC text pointer for direct mode. No bus access. |
| `$F40A` | `$F449` | `LD300` | Upgrade ROM: `20 1D F3 D0 1E A0`. 4.0 ROM: `20 51 F3 D0 1E A0`. | Prints SEARCHING and the prepared filename when appropriate. Uses MSG and LD105. |
| `$F41D` | `$F45C` | `LD105` | Upgrade ROM: `A4 D1 F0 0C A0 00`. 4.0 ROM: `A4 D1 F0 0C A0 00`. | Prints FNLEN bytes from FNADR through current output. That output can itself be IEEE, so this is not necessarily screen-only. |
| `$F42E` | `$F46D` | `LD400` | Upgrade ROM: `A0 5F A5 9D F0 02`. 4.0 ROM: `A0 5F A5 9D F0 02`. | Selects LOADING or VERIFYING messages using VERCK and SPMSG. |
| `$F570` | `$F5AF` | `ERMSG` | Upgrade ROM: `20 6E F2 A9 0D 20`. 4.0 ROM: `20 A2 F2 A9 0D 20`. | Closes active channels through CLALL, prints the selected error, and jumps to BASIC error handling. Does not return normally. |
| `-` | `$D92F` | `ENTRY0` | 4.0 ROM: `A0 61 C8 98 A6 AE`. | Allocates an unused secondary address starting at `$62`, comparing SAT entries. Does not send OPEN. |
| `-` | `$D931` | `ENTRY1` | 4.0 ROM: `C8 98 A6 AE CA 30`. | Alternate allocator entry with initial secondary candidate in Y (incremented before testing). Called through ENTRY0 fall-through. |
| `-` | `$DBFC` | `SENDP1` | 4.0 ROM: `8D 41 03 20 E1 DB`. | Command-template builder with initial output offset X, template offset Y, and length A. Preserves an existing prefix such as `@`. |
| `-` | `$DC4C` | `TRANR` | 4.0 ROM: `86 D1 A9 53 85 DA`. | Sets FNLEN from X and FNADR to TBUFF. Used after both template expansion and binary REL-position construction. |
| `-` | `$DAD4` | `RSFN` | 4.0 ROM: `A5 D1 8D 3A 03 A5`. | Copies filename-1 descriptor to filename-2 scratch fields, then falls into RDFN. Requires buffer index X and template index Y. |
| `-` | `$DAE1` | `RDFN` | 4.0 ROM: `98 48 AC 3A 03 F0`. | Appends filename-2 to TBUFF at X, preserving Y. Used by SENDP. No bus access. |
| `-` | `$DAFD` | `RID` | 4.0 ROM: `AD 3F 03 9D 53 03`. | Appends two disk-ID bytes at TBUFF,X and advances X. No bus access. |
| `-` | `$DC57` | `RWRT` | 4.0 ROM: `AD 3D 03 F0 04 A9`. | Returns `L` for a REL record length or `W` while setting default type `S`. Used by template expansion. |
| `-` | `$D804` | `CHK1` | 4.0 ROM: `29 E6 F0 03 4C 00`. | Checks HEADER/SCRATCH option mask, then CHK2 required filename. Requires parsed PARCHK and A. |
| `-` | `$D80B` | `CHK2` | 4.0 ROM: `AD 3E 03 29 01 C9`. | Requires filename-1 in PARCHK and returns PARCHK in A. |
| `-` | `$D818` | `CHK3` | 4.0 ROM: `29 E7 D0 EC 60 29`. | Rejects invalid CATALOG/COLLECT options in A. |
| `-` | `$D81D` | `CHK4` | 4.0 ROM: `29 C4 D0 E7 AD 3E`. | Checks COPY/CONCAT options, then CHK5 required filenames. |
| `-` | `$D824` | `CHK5` | 4.0 ROM: `29 03 C9 03 D0 DE`. | Requires both filenames in PARCHK and returns PARCHK in A. |
| `-` | `$D82E` | `CHK6` | 4.0 ROM: `29 05 C9 05 D0 D4`. | Requires logical file and filename for DOPEN/APPEND. |
| `-` | `$DE2C` | `ON` | 4.0 ROM: `20 70 00 C9 55 D0`. | Consumes the ON clause and requires U, then enters UNIT. |
| `-` | `$DE33` | `UNIT` | 4.0 ROM: `20 87 DE E0 20 B0`. | Parses a unit in the ROM-accepted range 3 through 31, stores FA, and sets its PARCHK bit. |
| `-` | `$DE49` | `NEWNAM` | 4.0 ROM: `D0 D5 20 98 BD 20`. | Filename-expression helper. Requires Z set by caller option check, valid BASIC string workspace, and PARCHK. Returns filename length and pointer. |
| `-` | `$DE87` | `GETVAL` | 4.0 ROM: `20 70 00 D0 03 4C`. | Advances CHRGET then enters GTVL2 to parse a byte value. |
| `-` | `$DE8A` | `GTVL2` | 4.0 ROM: `D0 03 4C 00 BF 90`. | Alternate numeric parser entry. Requires A and condition flags from CHRGET/CHRGOT. Handles an expression in parentheses. |
| `-` | `$DB99` | `DDIREC` | 4.0 ROM: `A5 78 C9 02 60 20`. | Tests direct/program mode from TXTPTR. No bus access. |
| `-` | `$DB9E` | `RUSURE` | 4.0 ROM: `20 99 DB D0 32 A0`. | Confirmation helper for HEADER/SCRATCH. Uses CLRCH and BASIN, returns carry set on rejection in direct mode. |
| `-` | `$DBD7` | `BADDIS` | 4.0 ROM: `20 99 DB D0 FA A0`. | Prints BAD DISK only in direct mode, otherwise returns. Presentation helper. |
| `-` | `$DE9E` | `PATCH5` | 4.0 ROM: `85 96 91 0E 88 60`. | GETDS helper at `$DE9E`, after checksum data `$DE9D`. Clears SATUS, stores the high backlink byte through DSDESC, and decrements Y. |
| `-` | `$D9F8` | `FERRS` | 4.0 ROM: `20 91 D9 A0 00 B1`. | Prepared status-check tail of HEADER. Reads ERRCHL and treats first status digit >= `2` as BAD DISK. |
| `-` | `$DB78` | `NUMSCR` | 4.0 ROM: `20 99 DB D0 1B 20`. | Prepared SCRATCH completion entry. Reads and prints disk status only in direct mode. |
| `-` | `$D91A` | `SUBA` | 4.0 ROM: `20 23 D9 20 66 F2`. | Directory-output helper: selects saved output through SUBB, writes A through BSOUT, then CLRCHN. Requires CATALOG state. |
| `-` | `$D923` | `SUBB` | 4.0 ROM: `A6 BA E0 03 F0 05`. | Restores CATALOG output selection using CNTDN/WSW, possibly calling CHKOUT. Requires saved CATALOG state. |
| `-` | `$D87D` | `CATALG` | 4.0 ROM: `A0 00 A2 01 AD 3E`. | Prepared CATALOG entry after parsing and option checks. Requires PARCHK, FA, DRIVE1 and saved WSW. Builds and reads the directory. |

IEEE initialization is editor-resident, not KERNAL-resident. The Upgrade ROM
source places `CINT` at `$E1DE`. 4.0 ROM non-CRTC editor `901447-29` starts its
implementation at `$E000`. The
[4032 CRTC editor](https://www.zimmers.net/anonftp/pub/cbm/firmware/computers/pet/edit-4-40-n-60hz-901499-01.dis.txt)
uses `$E000` as a jump to `$E036`, and the cited 8032 editor uses `$E000` as a
jump to `$E04B`. Use the public `$E000` editor entry for 4.0 ROM startup tests and
load the matching editor ROM. Do not invent one fixed 4.0 ROM `CINT`
implementation address.

