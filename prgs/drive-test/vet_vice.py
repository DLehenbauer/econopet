#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

"""Vet drive-test.prg in headless VICE (xpet -console -warp) against real Commodore ROMs."""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
DEFAULT_MANIFEST = ROOT / "tools/drive-roms/drive-emulation-roms.json"
DEFAULT_DRIVE_ROM_CACHE = ROOT / ".tmp/ai/drive-roms/download"
DEFAULT_PRG = ROOT / "build/prgs/drive-test/bin/drive-test.prg"
DEFAULT_LABELS = ROOT / "build/prgs/drive-test/bin/drive-test.lbl"

BASIC_READY = 0xB3FF
BASIC_VARTAB = 0x002A
KEY_COUNT = 0x009E
KEY_BUFFER = 0x026F
PRG_LOAD_ADDRESS = 0x0401
MAILBOX_ADDR = 0x87D0
MAILBOX_SIZE = 17
HOST_FLAGS_ADDR = 0x040D
OFF_STATE = 4
VERSION = 1
STATE_PASSED = 2
STATE_FAILED = 3
EXPECTED_CASES = 565

DISK_SPECS = (
    ("u8d0.d64", 174_848),
    ("u8d1.d64", 174_848),
    ("u9d0.d80", 533_248),
    ("u9d1.d80", 533_248),
    ("u10d0.d82", 1_066_496),
    ("u10d1.d82", 1_066_496),
    ("u11d0.d64", 174_848),
    ("u11d1.d64", 174_848),
)

CONTROLLER_ROMS = (
    "basic-4-b000.901465-23.bin",
    "basic-4-c000.901465-20.bin",
    "basic-4-d000.901465-21.bin",
    "edit-4-80-b-60Hz.901474-03.bin",
    "kernal-4.901465-22.bin",
    "characters-2.901447-10.bin",
)

DRIVE_4040_PARTS = ("901468-14", "901468-15", "901468-16")
DRIVE_8050_PARTS = ("901887-01", "901888-01")

PAGE_SIZE = 256
SIDE_POINTERS = 120
SIDES_PER_GROUP = 6
SUPER_GROUPS = 91
LOCKED_FILE_MASK = 0x40
CLOSED_FILE_TYPES = (0x81, 0x82, 0x83, 0x84)


def _require(condition: bool, message: str) -> None:
    """Raise ValueError when a structural disk-image invariant is violated."""
    if not condition:
        raise ValueError(message)


def disk_geometry(size: int, label: str = "image") -> tuple[int, int, bool, dict[int, int], dict[tuple[int, int], int]]:
    """Return (tracks, directory_track, is_d82, sectors_per_track, offsets) for a D64/D80/D82 size."""
    if size == 174_848:
        tracks, directory_track, is_d82 = 35, 18, False
    elif size == 533_248:
        tracks, directory_track, is_d82 = 77, 39, False
    elif size == 1_066_496:
        tracks, directory_track, is_d82 = 154, 39, True
    else:
        raise ValueError(f"{label}: unsupported image size ({size} bytes)")

    sectors_per_track: dict[int, int] = {}
    offsets: dict[tuple[int, int], int] = {}
    cursor = 0
    for track in range(1, tracks + 1):
        if tracks == 35:
            count = 21 if track <= 17 else 19 if track <= 24 else 18 if track <= 30 else 17
        else:
            side_track = (track - 1) % 77 + 1
            count = 29 if side_track <= 39 else 27 if side_track <= 53 else 25 if side_track <= 64 else 23
        sectors_per_track[track] = count
        for sector in range(count):
            offsets[track, sector] = cursor
            cursor += PAGE_SIZE
    _require(cursor == size, f"{label}: internal geometry offset mismatch")
    return tracks, directory_track, is_d82, sectors_per_track, offsets


def audit_disk_image(path: Path) -> dict[str, int]:
    """Verify BAM headers/bitmaps, directory chains, file block counts, and REL pointer tables."""
    # Infer container geometry from exact byte size and build the physical (track, sector) map.
    content = path.read_bytes()
    tracks, directory_track, is_d82, sectors_per_track, offsets = disk_geometry(len(content), path.name)

    bam_sectors = [(18, 0)] if tracks == 35 else [(38, part * 3) for part in range((tracks + 49) // 50)]
    claimed: set[tuple[int, int]] = set(bam_sectors) | {(directory_track, 0)}

    def get_page(coord: tuple[int, int]) -> bytes:
        """Return the 256-byte sector slice at (track, sector), rejecting out-of-range coordinates."""
        _require(coord in offsets, f"{path.name}: out-of-range sector {coord}")
        pos = offsets[coord]
        return content[pos:pos + PAGE_SIZE]

    def claim_page(coord: tuple[int, int]) -> bytes:
        """Mark (track, sector) allocated once and return its 256-byte slice, rejecting cycles/cross-links."""
        _require(coord not in claimed, f"{path.name}: cross-linked or cyclic sector {coord}")
        page = get_page(coord)
        claimed.add(coord)
        return page

    def walk_chain(start: tuple[int, int], *, directory: bool = False) -> list[tuple[int, int]]:
        """Follow a (track, sector) link chain through track 0, claiming every visited sector."""
        pages: list[tuple[int, int]] = []
        coord = start
        while True:
            page = claim_page(coord)
            pages.append(coord)
            _require(len(pages) <= len(offsets), f"{path.name}: unbounded sector chain from {start}")
            if page[0] == 0:
                if directory:
                    _require(page[1] == 0xFF, f"{path.name}: directory terminal byte 1 is ${page[1]:02X}")
                else:
                    _require(1 <= page[1] <= 255, f"{path.name}: invalid terminal byte index {page[1]} at {coord}")
                return pages
            coord = (page[0], page[1])

    # Verify volume header format markers and DOS 2.7 (39, 0) -> (38, 0) raw-directory link.
    header = get_page((directory_track, 0))
    if tracks == 35:
        _require(header[2] == ord("A") and header[0xA5:0xA7] == b"2A", f"{path.name}: invalid 4040 header version")
    else:
        _require(
            (header[0], header[1]) == (38, 0) and header[2] == ord("C") and header[27:29] == b"2C",
            f"{path.name}: invalid DOS 2.7 header link or version",
        )

    # Walk the directory chain and verify every active entry's type, uniqueness, chains, and block count.
    dir_pages = walk_chain((directory_track, 1), directory=True)
    seen_names: set[bytes] = set()
    seen_types: set[int] = set()
    file_count = 0
    for dir_coord in dir_pages:
        dir_sector = get_page(dir_coord)
        for off in range(0, PAGE_SIZE, 32):
            entry = dir_sector[off:off + 32]
            ftype = entry[2]
            if ftype == 0:
                continue
            base_type = ftype & ~LOCKED_FILE_MASK
            _require(base_type in CLOSED_FILE_TYPES, f"{path.name}: unclosed/invalid entry type ${ftype:02X}")
            name = entry[5:21].rstrip(b"\xa0")
            _require(len(name) > 0 and name not in seen_names, f"{path.name}: duplicate or empty filename {name!r}")
            seen_names.add(name)
            seen_types.add(base_type)
            file_count += 1

            before_claimed = len(claimed)
            data_pages = walk_chain((entry[3], entry[4]))
            if base_type == 0x84:
                rec_len = entry[23]
                _require(1 <= rec_len <= 255, f"{path.name}: invalid REL record length {rec_len}")
                root = (entry[21], entry[22])
                if is_d82:
                    super_page = claim_page(root)
                    _require(super_page[2] == 0xFE, f"{path.name}: invalid super-side marker ${super_page[2]:02X}")
                    roots = []
                    for g in range(SUPER_GROUPS):
                        ptr = (super_page[3 + g * 2], super_page[4 + g * 2])
                        if ptr[0] == 0:
                            _require(not any(super_page[3 + g * 2:]), f"{path.name}: non-zero trailing super-side")
                            break
                        roots.append(ptr)
                    else:
                        _require(
                            not any(super_page[3 + SUPER_GROUPS * 2:]),
                            f"{path.name}: super-side exceeds {SUPER_GROUPS} RDLG groups or has non-zero tail",
                        )
                    _require(len(roots) >= 1 and (super_page[0], super_page[1]) == roots[0],
                             f"{path.name}: malformed super-side root pointer")
                else:
                    roots = [root]

                indexed_pages: list[tuple[int, int]] = []
                for g_idx, g_root in enumerate(roots):
                    first_side = get_page(g_root)
                    sides = []
                    for s_idx in range(SIDES_PER_GROUP):
                        s_ptr = (first_side[4 + s_idx * 2], first_side[5 + s_idx * 2])
                        if s_ptr[0] == 0:
                            _require(not any(first_side[4 + s_idx * 2:16]), f"{path.name}: sparse side-sector table")
                            break
                        sides.append(s_ptr)
                    _require(len(sides) >= 1 and sides[0] == g_root, f"{path.name}: side table root mismatch")
                    if g_idx + 1 < len(roots):
                        _require(
                            len(sides) == SIDES_PER_GROUP,
                            f"{path.name}: incomplete non-final super-side group {g_idx} ({len(sides)} sides)",
                        )
                    for s_idx, s_coord in enumerate(sides):
                        side = claim_page(s_coord)
                        _require(side[2] == s_idx and side[3] == rec_len, f"{path.name}: bad side header at {s_coord}")
                        _require(side[4:16] == first_side[4:16], f"{path.name}: inconsistent side table at {s_coord}")
                        ptrs = []
                        for p_idx in range(SIDE_POINTERS):
                            d_ptr = (side[16 + p_idx * 2], side[17 + p_idx * 2])
                            if d_ptr[0] == 0:
                                _require(not any(side[16 + p_idx * 2:]), f"{path.name}: sparse data pointer table")
                                break
                            ptrs.append(d_ptr)
                        _require(len(ptrs) >= 1, f"{path.name}: empty side sector at {s_coord}")
                        if s_idx + 1 < len(sides) or g_idx + 1 < len(roots):
                            _require(
                                len(ptrs) == SIDE_POINTERS,
                                f"{path.name}: incomplete non-final side sector at {s_coord} ({len(ptrs)} pointers)",
                            )
                        exp_link = (
                            sides[s_idx + 1] if s_idx + 1 < len(sides) else
                            roots[g_idx + 1] if g_idx + 1 < len(roots) else
                            (0, 15 + len(ptrs) * 2)
                        )
                        _require((side[0], side[1]) == exp_link, f"{path.name}: wrong side link at {s_coord}")
                        indexed_pages.extend(ptrs)

                # Account for ADDREL's optional single unpublished lookahead data sector at chain tail.
                if len(data_pages) == len(indexed_pages) + 1:
                    tail = get_page(data_pages[-1])
                    _require(tail[0] == 0 and tail[1] == 0xFF and tail[2:] == b"\xff" * 254,
                             f"{path.name}: unexpected unindexed REL tail sector")
                    _require(indexed_pages == data_pages[:-1], f"{path.name}: REL side pointers mismatch data chain")
                else:
                    _require(indexed_pages == data_pages, f"{path.name}: REL side pointers mismatch data chain")

            recorded_blocks = int.from_bytes(entry[30:32], "little")
            actual_blocks = len(claimed) - before_claimed
            _require(recorded_blocks == actual_blocks,
                     f"{path.name}: {name.decode('latin1')} block count {recorded_blocks} != {actual_blocks}")

    # Verify BAM version/chain/padding bytes and exact per-track free bitmaps and counts.
    for part, bam_coord in enumerate(bam_sectors):
        bam = get_page(bam_coord)
        exp_ver = ord("A") if tracks == 35 else ord("C")
        _require(bam[2] == exp_ver, f"{path.name}: BAM {bam_coord} version ${bam[2]:02X} != ${exp_ver:02X}")
        next_bam = bam_sectors[part + 1] if part + 1 < len(bam_sectors) else (directory_track, 1)
        _require((bam[0], bam[1]) == next_bam, f"{path.name}: BAM {bam_coord} link {(bam[0], bam[1])} != {next_bam}")
        low, high = (1, 36) if tracks == 35 else (part * 50 + 1, min(part * 50 + 51, tracks + 1))
        if tracks != 35:
            _require(
                bam[3] == 0 and not any(bam[6 + (high - low) * 5:]),
                f"{path.name}: non-zero DOS 2.7 BAM padding at {bam_coord}",
            )
            _require((bam[4], bam[5]) == (low, high), f"{path.name}: BAM {bam_coord} range {(bam[4], bam[5])}")
        for track in range(low, high):
            pos = track * 4 if tracks == 35 else 6 + (track - low) * 5
            width = 3 if tracks == 35 else 4
            bitmap = int.from_bytes(bam[pos + 1:pos + 1 + width], "little")
            expected_bitmap = sum(
                1 << sec for sec in range(sectors_per_track[track]) if (track, sec) not in claimed
            )
            _require(
                bitmap == expected_bitmap and bam[pos] == expected_bitmap.bit_count(),
                f"{path.name}: track {track} BAM mismatch (count={bam[pos]} bitmap=${bitmap:X}, "
                f"expected count={expected_bitmap.bit_count()} bitmap=${expected_bitmap:X})",
            )

    return {"files": file_count, "types": len(seen_types), "claimed_blocks": len(claimed)}


def audit_paths(targets: list[Path]) -> list[Path]:
    """Expand directories or image files and run structural audits across every discovered image."""
    images: list[Path] = []
    for target in targets:
        resolved = target.resolve()
        if resolved.is_dir():
            for ext in ("*.d64", "*.d80", "*.d82"):
                images.extend(sorted(resolved.glob(ext)))
        else:
            images.append(resolved)
    _require(len(images) > 0, "no .d64/.d80/.d82 disk images found to audit")
    for image_path in images:
        audit_disk_image(image_path)
    return images


def resolve_symbol(labels_text: str, symbol: str) -> int:
    """Resolve one exported C/assembly label from a CC65 .lbl file."""
    # Match CC65's 'al <hex_addr> ._<symbol>' line format and return the integer address.
    match = re.search(rf"^al ([0-9A-Fa-f]{{6}}) \._{re.escape(symbol)}$", labels_text, re.MULTILINE)
    if match is None:
        raise ValueError(f"missing symbol _{symbol} in label file")
    return int(match.group(1), 16)


def verify_sha256(path: Path, size: int, expected_sha256: str) -> bytes:
    """Read a ROM binary and verify its exact byte length and SHA-256 digest."""
    # Load the file bytes and reject any size or SHA-256 mismatch against the pinned manifest.
    data = path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if len(data) != size or digest != expected_sha256:
        raise ValueError(f"ROM digest/size mismatch for {path}")
    return data


def ensure_drive_roms(manifest: dict, rom_dir: Path, download: bool) -> dict[str, bytes]:
    """Load and verify the approved 4040 and 8050/8250 main-DOS ROM parts."""
    # Index the required 4040 and 8050/8250 ROM entries from the manifest.
    needed = set(DRIVE_4040_PARTS + DRIVE_8050_PARTS)
    specs = {entry["part"]: entry for entry in manifest["drive_roms"] if entry["part"] in needed}
    if set(specs) != needed:
        raise ValueError("manifest is missing required drive ROM entries")

    # Verify each cached ROM part, optionally downloading missing parts atomically via .part files.
    rom_dir.mkdir(parents=True, exist_ok=True)
    loaded: dict[str, bytes] = {}
    for part in sorted(needed):
        spec = specs[part]
        target = rom_dir / f"{part}.bin"
        if not target.exists():
            if not download:
                raise FileNotFoundError(f"missing drive ROM {target} (pass --download-roms to fetch)")
            request = urllib.request.Request(spec["url"], headers={"User-Agent": "Mozilla/5.0"})
            with urllib.request.urlopen(request, timeout=60) as response:
                raw = response.read()
            partial = target.with_suffix(".bin.part")
            partial.write_bytes(raw)
            verify_sha256(partial, spec["size"], spec["sha256"])
            partial.replace(target)
        loaded[part] = verify_sha256(target, spec["size"], spec["sha256"])
    return loaded


def load_controller_roms(manifest: dict, media_rom_dir: Path) -> dict[str, Path]:
    """Verify the PET ROM 4 controller binaries in ECONOPET_MEDIA_DIR/rom."""
    # Validate each required BASIC 4, Editor, KERNAL, and character ROM against its manifest SHA-256.
    specs = {entry["file"]: entry for entry in manifest["controller_roms"]}
    verified: dict[str, Path] = {}
    for filename in CONTROLLER_ROMS:
        spec = specs[filename]
        path = media_rom_dir / filename
        if not path.exists():
            raise FileNotFoundError(f"missing PET controller ROM: {path}")
        verify_sha256(path, spec["size"], spec["sha256"])
        verified[filename] = path
    return verified


def write_monitor_scripts(
    workspace: Path,
    prg_path: Path,
    prg_end: int,
    fail_halt_addr: int,
    *,
    dirty_mailbox: bool = False,
) -> Path:
    """Write VICE monitor scripts that load, run, and capture completion or failure."""
    start = workspace / "start.mon"
    run = workspace / "run.mon"
    finish = workspace / "finish.mon"

    # Capture the unused 80-column screen tail without changing the loaded standalone host flag.
    finish.write_text(
        f'bsave "{workspace / "result.bin"}" 0 ${MAILBOX_ADDR:04x} ${MAILBOX_ADDR + MAILBOX_SIZE - 1:04x}\n'
        "screen\n"
        "quit\n",
        encoding="ascii",
    )

    # Optionally leave hostile control/payload bytes to verify ordinary LOAD/RUN clears stale screen RAM.
    seed = f"> ${MAILBOX_ADDR:04x} {bytes([0xa5] * MAILBOX_SIZE).hex(' ')}\n" if dirty_mailbox else ""
    run.write_text(
        "delete\n"
        + seed
        + f'load "{prg_path}" 0\n'
        f"> ${BASIC_VARTAB:04x} {prg_end & 0xff:02x} {(prg_end >> 8) & 0xff:02x}\n"
        f"break ${fail_halt_addr:04x}\n"
        f'command 1 "playback \\"{finish}\\""\n'
        f"break ${BASIC_READY:04x}\n"
        f"condition 2 if @ram:${MAILBOX_ADDR + OFF_STATE:04x} >= ${STATE_PASSED:02x}\n"
        f'command 2 "playback \\"{finish}\\""\n'
        f"> ${KEY_BUFFER:04x} 52 55 4e 0d\n"
        f"> ${KEY_COUNT:04x} 04\n"
        "g\n",
        encoding="ascii",
    )

    # Break on the initial boot entry into BASIC READY ($B3FF) to trigger run.mon.
    start.write_text(
        f"break ${BASIC_READY:04x}\n"
        f'command 1 "playback \\"{run}\\""\n'
        "g\n",
        encoding="ascii",
    )
    return start


def decode_result(raw_bsave: bytes) -> dict[str, int]:
    """Decode the shared 17-byte target mailbox captured from the 80-column screen tail."""
    # Strip VICE bsave's 2-byte load-address prefix when present and unpack the mailbox fields.
    if len(raw_bsave) not in (MAILBOX_SIZE, MAILBOX_SIZE + 2):
        raise ValueError(f"invalid mailbox capture size ({len(raw_bsave)} bytes)")
    if len(raw_bsave) == MAILBOX_SIZE + 2:
        if int.from_bytes(raw_bsave[:2], "little") != MAILBOX_ADDR:
            raise ValueError("wrong mailbox capture address")
        payload = raw_bsave[2:]
    else:
        payload = raw_bsave
    return {
        "request": payload[0],
        "ack": payload[1],
        "published": payload[2],
        "consumed": payload[3],
        "state": payload[4],
        "version": payload[5],
        "completed": int.from_bytes(payload[6:8], "little"),
        "detail_id": payload[8],
        "expected": payload[9],
        "actual": payload[10],
        "aux0": payload[11],
        "aux1": payload[12],
        "offset": int.from_bytes(payload[13:15], "little"),
        "phase": payload[15],
        "slot": payload[16],
    }


def extract_screen(monitor_log: str) -> str:
    """Return the final 80x25 screen dump from a VICE monitor log."""
    # Locate the last 'screen' command header in the monitor log, falling back to trailing log lines.
    marker = "Displaying 80x25 screen"
    pos = monitor_log.rfind(marker)
    if pos < 0:
        return "\n".join(monitor_log.splitlines()[-30:])
    lines = monitor_log[pos:].splitlines()[1:26]
    return "\n".join(line.rstrip() for line in lines)


def drive_arguments(disks: dict[str, Path]) -> list[str]:
    """Configure true-drive units and their paired scratch images in VICE argument order."""
    options = []
    attachments = []
    for device, model, extension in (
        (8, "4040", "d64"),
        (9, "8050", "d80"),
        (10, "8250", "d82"),
        (11, "4040", "d64"),
    ):
        options.extend([
            f"-drive{device}type", model,
            f"-drive{device}truedrive",
            f"-drive{device}idle", "0",
            f"+virtualdev{device}",
        ])
        for drive in range(2):
            flag = f"-{device}" if drive == 0 else f"-{device}d1"
            attachments.extend([flag, str(disks[f"u{device}d{drive}.{extension}"])])
    return options + attachments


def run_vice(args: argparse.Namespace) -> int:
    """Execute drive-test.prg in headless xpet -warp and validate completion."""
    # Validate the PRG load address, resolve _drive_fail_halt, and verify all PET and drive ROM images.
    prg_path = args.prg.resolve()
    labels_path = args.labels.resolve()
    manifest = json.loads(args.manifest.read_text(encoding="ascii"))

    prg_bytes = prg_path.read_bytes()
    if len(prg_bytes) < 3 or int.from_bytes(prg_bytes[:2], "little") != PRG_LOAD_ADDRESS:
        raise ValueError(f"invalid PET PRG header in {prg_path}")
    host_flags_index = 2 + HOST_FLAGS_ADDR - PRG_LOAD_ADDRESS
    if len(prg_bytes) <= host_flags_index or prg_bytes[host_flags_index] != 0:
        raise ValueError(f"missing initialized standalone host flag in {prg_path}")
    prg_end = PRG_LOAD_ADDRESS + len(prg_bytes) - 2

    labels_text = labels_path.read_text(encoding="ascii")
    fail_halt_addr = resolve_symbol(labels_text, "drive_fail_halt")

    controller = load_controller_roms(manifest, args.media_dir.resolve() / "rom")
    drive_roms = ensure_drive_roms(manifest, args.drive_rom_dir.resolve(), args.download_roms)

    with tempfile.TemporaryDirectory(prefix="drive-test-vice-", dir=Path.cwd()) as temp_name:
        workspace = Path(temp_name)

        # Concatenate multi-chip BASIC 4, 4040 DOS 2.0, and 8050/8250 DOS 2.7 ROM images expected by xpet.
        basic_rom = workspace / "basic4.bin"
        basic_rom.write_bytes(
            controller["basic-4-b000.901465-23.bin"].read_bytes()
            + controller["basic-4-c000.901465-20.bin"].read_bytes()
            + controller["basic-4-d000.901465-21.bin"].read_bytes()
        )
        dos4040_rom = workspace / "dos4040.bin"
        dos4040_rom.write_bytes(b"".join(drive_roms[part] for part in DRIVE_4040_PARTS))
        dos8050_rom = workspace / "dos8050.bin"
        dos8050_rom.write_bytes(b"".join(drive_roms[part] for part in DRIVE_8050_PARTS))

        # Create eight zero-filled D64/D80/D82 scratch containers for true-drive units 8..11.
        disks: dict[str, Path] = {}
        for name, size in DISK_SPECS:
            target = workspace / name
            target.write_bytes(bytes(size))
            disks[name] = target

        # Generate monitor automation scripts and launch headless xpet in warp mode with true-drive emulation.
        monitor_start = write_monitor_scripts(
            workspace, prg_path, prg_end, fail_halt_addr, dirty_mailbox=args.dirty_mailbox
        )
        monitor_log = workspace / "monitor.txt"
        command = [
            args.vice,
            "-default",
            "-console",
            "-warp",
            "+sound",
            "-model",
            "8032",
            "-limitcycles",
            str(args.limit_cycles),
            "-jamaction",
            "5",
            "-initbreak",
            "reset",
            "-kernal",
            str(controller["kernal-4.901465-22.bin"]),
            "-editor",
            str(controller["edit-4-80-b-60Hz.901474-03.bin"]),
            "-chargen",
            str(controller["characters-2.901447-10.bin"]),
            "-basic",
            str(basic_rom),
            "-dos4040",
            str(dos4040_rom),
            "-dos1001",
            str(dos8050_rom),
            *drive_arguments(disks),
            "-moncommands",
            str(monitor_start),
            "-monlog",
            "-monlogname",
            str(monitor_log),
        ]

        started = time.monotonic()
        completed = subprocess.run(command, cwd=workspace, capture_output=True, text=True, timeout=args.timeout)
        elapsed = time.monotonic() - started
        log_text = monitor_log.read_text(encoding="utf-8", errors="replace") if monitor_log.exists() else ""
        screen = extract_screen(log_text)

        # Fail if xpet exited abnormally or never reached the finish.mon mailbox dump.
        result_path = workspace / "result.bin"
        if completed.returncode != 0 or not result_path.exists():
            print(f"VICE exited with code {completed.returncode} after {elapsed:.2f}s", file=sys.stderr)
            if screen:
                print(screen, file=sys.stderr)
            if completed.stderr:
                print("\n".join(completed.stderr.splitlines()[-20:]), file=sys.stderr)
            return 1

        # Decode the final committed snapshot and require one complete standalone pass.
        result = decode_result(result_path.read_bytes())
        print(screen)
        print(
            f"\nVICE result ({elapsed:.2f}s): version={result['version']} "
            f"state={result['state']} completed={result['completed']} "
            f"detail={result['detail_id']} offset={result['offset']} "
            f"expected=${result['expected']:02X} actual=${result['actual']:02X}"
        )
        if (
            result["version"] != VERSION
            or result["request"] != 0
            or result["ack"] != 0
            or result["state"] != STATE_PASSED
            or result["completed"] != EXPECTED_CASES
        ):
            return 1

        # Structurally audit all eight post-pass disk images (requiring all 4 file types on each image).
        for name in disks:
            summary = audit_disk_image(disks[name])
            _require(summary["types"] == 4, f"{name}: expected SEQ/PRG/USR/REL fixtures, got {summary['types']} types")
        print(f"Image audit passed: {len(disks)} containers clean (BAM, directory, ordinary, and REL/super-side chains).")
        return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    """Parse CLI options for headless VICE vetting or standalone image auditing."""
    media_default = os.environ.get("ECONOPET_MEDIA_DIR", "")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--audit-only",
        nargs="+",
        type=Path,
        metavar="PATH",
        help="Audit existing .d64/.d80/.d82 image file(s) or directory without launching VICE",
    )
    parser.add_argument("--prg", type=Path, default=DEFAULT_PRG, help="Built drive-test.prg path")
    parser.add_argument("--labels", type=Path, default=DEFAULT_LABELS, help="CC65 .lbl file for drive-test.prg")
    parser.add_argument(
        "--media-dir",
        type=Path,
        default=Path(media_default) if media_default else ROOT / "sdcard",
        help="Media root containing rom/ (defaults to $ECONOPET_MEDIA_DIR)",
    )
    parser.add_argument("--drive-rom-dir", type=Path, default=DEFAULT_DRIVE_ROM_CACHE, help="Directory of drive ROMs")
    parser.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST, help="ROM hash manifest JSON")
    parser.add_argument("--vice", default="xpet", help="xpet executable")
    parser.add_argument("--download-roms", action="store_true", help="Download missing drive ROMs from manifest URLs")
    parser.add_argument("--dirty-mailbox", action="store_true", help="Seed stale screen-tail bytes before standalone LOAD/RUN")
    parser.add_argument("--limit-cycles", type=int, default=3_000_000_000, help="Emulated CPU cycle ceiling")
    parser.add_argument("--timeout", type=int, default=240, help="Wall-clock timeout in seconds")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    """CLI entry point."""
    try:
        args = parse_args(argv)
        if args.audit_only:
            audited = audit_paths(args.audit_only)
            print(f"Image audit passed: {len(audited)} container(s) structurally clean.")
            return 0
        return run_vice(args)
    except (OSError, ValueError, subprocess.TimeoutExpired) as error:
        print(f"VICE vetting failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
