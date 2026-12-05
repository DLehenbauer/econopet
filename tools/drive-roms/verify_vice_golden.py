#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

"""Build the 6 progressive golden DOS disk layers in headless VICE 3.9 and print CRC-32s.

Executes `prgs/drive-golden/drive-golden.prg` (which mirrors
`fw/test/dos_golden.c`'s `dos_corpus_build_layers`) in headless
`xpet -console -warp` with true-drive emulation for 4040, 8050, and 8250 using
the cached Commodore drive ROMs, and prints the IEEE 802.3 CRC-32 of each layer.
"""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_PRG = ROOT / "build" / "prgs" / "diag" / "drive-golden" / "bin" / "drive-golden.prg"
PRG_SOURCE = ROOT / "prgs" / "diag" / "drive-golden" / "drive-golden.c"
PRG_INCLUDE = ROOT / "prgs" / "diag" / "common"
PRG_HEADER = PRG_INCLUDE / "target_diag_hdr.s"
PRG_CFG = PRG_INCLUDE / "target_diag.cfg"

# Standard diagnostic mailbox addresses (80-column PET 8032, prgs/diag/common/target_diag.h).
HOST_FLAGS_ADDR = 0x040D
MAILBOX_80_ADDR = 0x87D0
MAILBOX_SIZE = 24
OFF_REQUEST = 0
OFF_PUBLISHED = 2
OFF_CONSUMED = 3
OFF_STATE = 4
OFF_DETAIL_ID = 8
OFF_ACTUAL = 10
OFF_ARG0 = 20
STATE_PASSED = 2
STATE_FAILED = 3

DRIVE_4040_PARTS = ("901468-14.bin", "901468-15.bin", "901468-16.bin")
DRIVE_8050_PARTS = ("901887-01.bin", "901888-01.bin")

MODELS = (
    (8, "4040", "d64", 174848),
    (9, "8050", "d80", 533248),
    (10, "8250", "d82", 1066496),
)

LAYER_NAMES = (
    "L0_FORMAT",
    "L1_FILES",
    "L2_REL",
    "L3_MUTATE",
    "L4_SCRATCH_SPLAT",
    "L5_VALIDATE",
)


def resolve_prg(prg_arg: Path | None, workspace: Path) -> Path:
    """Resolve an explicit `--prg` or build `drive-test-corpus.c` when missing or stale."""
    if prg_arg is not None:
        resolved = prg_arg.resolve()
        if not resolved.exists():
            raise FileNotFoundError(f"explicit --prg does not exist: {resolved}")
        return resolved

    newest_src = max(
        PRG_SOURCE.stat().st_mtime,
        PRG_HEADER.stat().st_mtime,
        PRG_CFG.stat().st_mtime,
        (PRG_INCLUDE / "target_diag.h").stat().st_mtime,
        (PRG_INCLUDE / "target_diag_mailbox.h").stat().st_mtime,
        (PRG_INCLUDE / "target_diag_mailbox.c").stat().st_mtime,
    )
    if DEFAULT_PRG.exists() and DEFAULT_PRG.stat().st_mtime >= newest_src:
        return DEFAULT_PRG.resolve()

    # Compile each source into workspace so cl65 never drops .o files into the source tree.
    objs = []
    for src, obj_name, extra in (
        (PRG_SOURCE, "drive-golden.o", ["-O", "-W", "-unknown-pragma", "-I", str(PRG_INCLUDE)]),
        (PRG_INCLUDE / "target_diag_mailbox.c", "target_diag_mailbox.o",
         ["-O", "-W", "-unknown-pragma", "-I", str(PRG_INCLUDE)]),
        (PRG_HEADER, "target_diag_hdr.o", []),
    ):
        obj = workspace / obj_name
        res = subprocess.run(
            ["cl65", "-t", "pet", "--cpu", "6502", *extra, "-c", "-o", str(obj), str(src)],
            cwd=workspace,
            capture_output=True, text=True,
        )
        if res.returncode != 0:
            raise RuntimeError(f"cl65 compile failed for {src}:\n{res.stdout}\n{res.stderr}")
        objs.append(str(obj))

    prg = workspace / "drive-golden.prg"
    res = subprocess.run(
        ["cl65", "-t", "pet", "--cpu", "6502", "-C", str(PRG_CFG), "-o", str(prg), *objs],
        cwd=workspace,
        capture_output=True, text=True,
    )
    if res.returncode != 0:
        raise RuntimeError(f"cl65 link failed:\n{res.stdout}\n{res.stderr}")
    return prg.resolve()


def vice_version(vice: str) -> str:
    """Return the first line of `xpet --version` for provenance reporting."""
    res = subprocess.run([vice, "--version"], capture_output=True, text=True, check=True)
    return (res.stdout.splitlines() or res.stderr.splitlines() or [vice])[0].strip()


def run_layer_in_vice(
    vice: str,
    workspace: Path,
    roms: dict[str, Path],
    prg_path: Path,
    disks: dict[int, Path],
    layer: int,
    expected_state: int = STATE_PASSED,
    tag: str | None = None,
) -> bytes:
    label = tag or f"L{layer}"
    prg_bytes = prg_path.read_bytes()
    prg_end = 0x0401 + len(prg_bytes) - 2
    done_file = workspace / f"done_{label}.bin"
    finish = workspace / f"finish_{label}.mon"
    run_mon = workspace / f"run_{label}.mon"
    start_mon = workspace / f"start_{label}.mon"
    mon_log = workspace / f"mon_{label}.log"

    finish.write_text(
        f'bsave "{done_file}" 0 ${MAILBOX_80_ADDR:04x} ${MAILBOX_80_ADDR + MAILBOX_SIZE - 1:04x}\nquit\n',
        encoding="ascii",
    )
    # Acknowledge the initial STATE_RUNNING publication (`PUBLISHED == 1`) when expecting a layer run,
    # or capture immediate STATE_FAILED directly for invalid-layer selectors.
    ack_running = workspace / f"ack_{label}.mon"
    ack_running.write_text(
        f"> ${MAILBOX_80_ADDR + OFF_CONSUMED:04x} 01\n"
        f"watch store ${MAILBOX_80_ADDR + OFF_PUBLISHED:04x}\n"
        f"condition 2 if @ram:${MAILBOX_80_ADDR + OFF_STATE:04x} >= ${STATE_PASSED:02x}\n"
        f'command 2 "playback \\"{finish}\\""\n'
        "g\n",
        encoding="ascii",
    )
    zero_mailbox = " ".join(["00"] * MAILBOX_SIZE)
    first_action = finish if layer >= len(LAYER_NAMES) else ack_running
    run_mon.write_text(
        "delete\n"
        f'load "{prg_path}" 0\n'
        f"> ${HOST_FLAGS_ADDR:04x} 01\n"
        f"> $002a {prg_end & 0xff:02x} {(prg_end >> 8) & 0xff:02x}\n"
        f"> ${MAILBOX_80_ADDR:04x} {zero_mailbox}\n"
        f"> ${MAILBOX_80_ADDR + OFF_ARG0:04x} {layer:02x}\n"
        f"> ${MAILBOX_80_ADDR + OFF_REQUEST:04x} 01\n"
        f"watch store ${MAILBOX_80_ADDR + OFF_PUBLISHED:04x}\n"
        f'command 1 "playback \\"{first_action}\\""\n'
        "> $026f 52 55 4e 0d\n"
        "> $009e 04\n"
        "g\n",
        encoding="ascii",
    )
    start_mon.write_text(
        "break $b3ff\n"
        f'command 1 "playback \\"{run_mon}\\""\n'
        "g\n",
        encoding="ascii",
    )

    drive_args: list[str] = []
    for unit, model, _, _ in MODELS:
        drive_args.extend([
            f"-drive{unit}type", model,
            f"-drive{unit}truedrive",
            f"-drive{unit}idle", "0",
            f"+virtualdev{unit}",
        ])
    for unit, _, _, _ in MODELS:
        drive_args.extend([f"-{unit}", str(disks[unit])])

    cmd = [
        vice,
        "-default",
        "-console",
        "-warp",
        "+sound",
        "-model", "8032",
        "-limitcycles", "600000000",
        "-jamaction", "5",
        "-initbreak", "reset",
        "-kernal", str(roms["kernal"]),
        "-editor", str(roms["editor"]),
        "-chargen", str(roms["chargen"]),
        "-basic", str(roms["basic"]),
        "-dos4040", str(roms["dos4040"]),
        "-dos1001", str(roms["dos8050"]),
        *drive_args,
        "-moncommands", str(start_mon),
        "-monlog",
        "-monlogname", str(mon_log),
    ]
    res = subprocess.run(cmd, cwd=workspace, capture_output=True, text=True, timeout=180)
    if res.returncode != 0 or not done_file.exists():
        log_tail = mon_log.read_text(errors="replace")[-1000:] if mon_log.exists() else ""
        raise RuntimeError(
            f"VICE failed for {label} (rc={res.returncode}):\n"
            f"{res.stderr[-1000:]}\n{log_tail}"
        )
    raw = done_file.read_bytes()
    mailbox = raw[2:] if len(raw) == MAILBOX_SIZE + 2 else raw
    if len(mailbox) != MAILBOX_SIZE:
        raise RuntimeError(f"unexpected mailbox dump size for {label}: {len(mailbox)}")
    if mailbox[OFF_STATE] != expected_state:
        raise RuntimeError(
            f"unexpected mailbox state for {label}: got {mailbox[OFF_STATE]} "
            f"(detail={mailbox[OFF_DETAIL_ID]} actual={mailbox[OFF_ACTUAL]}), expected {expected_state}"
        )
    return mailbox


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--vice", default="xpet")
    parser.add_argument("--prg", type=Path, default=None)
    parser.add_argument("--media-dir", type=Path, default=Path("/opt/econopet/media"))
    parser.add_argument("--drive-roms-dir", type=Path, default=Path("/opt/econopet/drive-roms"))
    parser.add_argument("--self-test", action="store_true",
                        help="Also verify failure retention (L3 on empty L0 disk) and bad-layer rejection")
    args = parser.parse_args()

    rom_dir = args.media_dir / "rom"
    with tempfile.TemporaryDirectory(prefix="vice-golden-") as tmp:
        ws = Path(tmp)
        prg = resolve_prg(args.prg, ws)

        basic_rom = ws / "basic4.bin"
        basic_rom.write_bytes(
            (rom_dir / "basic-4-b000.901465-23.bin").read_bytes()
            + (rom_dir / "basic-4-c000.901465-20.bin").read_bytes()
            + (rom_dir / "basic-4-d000.901465-21.bin").read_bytes()
        )
        dos4040_rom = ws / "dos4040.bin"
        dos4040_rom.write_bytes(b"".join((args.drive_roms_dir / p).read_bytes() for p in DRIVE_4040_PARTS))
        dos8050_rom = ws / "dos8050.bin"
        dos8050_rom.write_bytes(b"".join((args.drive_roms_dir / p).read_bytes() for p in DRIVE_8050_PARTS))

        roms = {
            "kernal": rom_dir / "kernal-4.901465-22.bin",
            "editor": rom_dir / "edit-4-80-b-60Hz.901474-03.bin",
            "chargen": rom_dir / "characters-2.901447-10.bin",
            "basic": basic_rom,
            "dos4040": dos4040_rom,
            "dos8050": dos8050_rom,
        }

        t0 = time.monotonic()
        prev_disks: dict[int, Path] | None = None
        l0_disks: dict[int, Path] = {}
        crcs: dict[str, list[int]] = {model: [] for _, model, _, _ in MODELS}

        for layer in range(len(LAYER_NAMES)):
            disks: dict[int, Path] = {}
            for unit, model, ext, size in MODELS:
                disk = ws / f"{model}_L{layer}.{ext}"
                if prev_disks is None:
                    disk.write_bytes(bytes(size))
                else:
                    shutil.copy2(prev_disks[unit], disk)
                disks[unit] = disk

            run_layer_in_vice(args.vice, ws, roms, prg, disks, layer)

            for unit, model, _, size in MODELS:
                data = disks[unit].read_bytes()
                assert len(data) == size, f"size mismatch: {len(data)} != {size}"
                crcs[model].append(zlib.crc32(data) & 0xFFFFFFFF)
            if layer == 0:
                l0_disks = disks
            prev_disks = disks

        if args.self_test:
            # Regression: early R0 failure (62, FILE NOT FOUND) on an empty L0 disk must not be masked
            # by later successful B-A commands in L3_MUTATE.
            bad_l3_disks = {}
            for unit, model, ext, _ in MODELS:
                dst = ws / f"{model}_badL3.{ext}"
                shutil.copy2(l0_disks[unit], dst)
                bad_l3_disks[unit] = dst
            mb = run_layer_in_vice(args.vice, ws, roms, prg, bad_l3_disks, 3,
                                   expected_state=STATE_FAILED, tag="badL3")
            assert mb[OFF_DETAIL_ID] == 3 and mb[OFF_ACTUAL] == 62, (
                f"expected DOS status 62 failure, got detail={mb[OFF_DETAIL_ID]} actual={mb[OFF_ACTUAL]}"
            )
            # Regression: out-of-range layer selector must publish STATE_FAILED (detail=1).
            mb_oob = run_layer_in_vice(args.vice, ws, roms, prg, bad_l3_disks, 9,
                                       expected_state=STATE_FAILED, tag="badLayer")
            assert mb_oob[OFF_DETAIL_ID] == 1 and mb_oob[OFF_ACTUAL] == 9, (
                f"expected bad-layer failure, got detail={mb_oob[OFF_DETAIL_ID]} actual={mb_oob[OFF_ACTUAL]}"
            )
            print("Self-test regressions passed (early DOS error 62 retained, out-of-range layer 9 rejected).",
                  flush=True)

        elapsed = time.monotonic() - t0
        ver = vice_version(args.vice)
        for _, model, ext, size in MODELS:
            print(f"\n=== {ver} model={model} ({ext}, {size} bytes) ===", flush=True)
            for layer, name in enumerate(LAYER_NAMES):
                print(f"  {name:18s} crc32=0x{crcs[model][layer]:08x}", flush=True)
        print(f"\nTotal {ver} elapsed (6 layers x 3 drives): {elapsed:.2f}s", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
