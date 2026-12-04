# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
"""Unit tests for export_test_oracle.py checksum calculation and patching.

Exercises RM10's descending-page end-around-carry arithmetic, 4 KiB and 8 KiB
chip-placeholder solving, and invalid-placeholder rejection using synthetic
byte arrays so tests run without external cbmsrc checkouts or ROM downloads.
"""

import hashlib
import json
from pathlib import Path
import tempfile
import unittest

import drive_rom_verify as verify
import export_test_oracle as oracle


class ChecksumTest(unittest.TestCase):
    """Verify RM10 checksum arithmetic and per-chip placeholder solving."""

    def test_carry_and_page_order(self):
        """Distinguish descending-page ADC with end-around carry from naive sums."""
        # Place 255 + 1 in the upper page so carry wraps within page 1 and adds
        # 1 to the running sum before page 0 is visited (yielding 1, not 0).
        data = bytearray(512)
        data[256] = 255
        data[257] = 1
        self.assertEqual(oracle.rom_checksum(data), 1)

        # Adding 254 in page 0 reaches 255 without wrapping, whereas an
        # ascending-page traversal would carry into page 1 and wrap to 0.
        data[0] = 254
        self.assertEqual(oracle.rom_checksum(data), 255)

        # Reject inputs that are not whole 256-byte pages.
        with self.assertRaises(ValueError):
            oracle.rom_checksum(b"\x00")

    def test_patch_both_chip_sizes(self):
        """Solve three 4 KiB 4040 chips and two 8 KiB 8250 chips in place."""
        for start, size, count in ((0xD000, 4096, 3), (0xC000, 8192, 2)):
            # Populate a synthetic multi-chip ROM image with one zeroed
            # placeholder per chip.
            image = bytearray((index * 17 + 3) & 255 for index in range(size * count))
            locations = [start + chip * size + 19 for chip in range(count)]
            for address in locations:
                image[address - start] = 0
            original = image[:]

            # Solve placeholders and verify every chip sums to its high base
            # address byte.
            patches = oracle.patch_checksums(image, start, locations, size)
            self.assertEqual(len(patches), count)
            for chip in range(count):
                self.assertEqual(oracle.rom_checksum(image[chip * size:(chip + 1) * size]),
                                 (start + chip * size) >> 8)

            # Clear the patched bytes to confirm no surrounding code or data
            # bytes were altered.
            for address in locations:
                image[address - start] = 0
            self.assertEqual(image, original)

    def test_reject_invalid_placeholders(self):
        """Reject duplicate per-chip placeholders and nonzero placeholder bytes."""
        # Two placeholders in the first 4 KiB chip leave the second chip unpatched.
        with self.assertRaises(ValueError):
            oracle.patch_checksums(bytearray(8192), 0xC000, [0xC010, 0xC020], 4096)

        # Nonzero bytes at a placeholder offset indicate shifted code or data.
        with self.assertRaises(ValueError):
            oracle.patch_checksums(bytearray([1]) * 4096, 0xD000, [0xD010], 4096)

    def test_verify_oracle_dir_checks_hashes_and_commit(self):
        """Accept valid oracle fixtures and reject tampered binaries, symbols, or commits."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            families = {}
            for family, name in oracle.OUTPUT_NAMES.items():
                rom = bytes([0xEA]) * (12288 if family == "4040" else 16384)
                sym = b"\tDIAGOK\t= $d000\n"
                (root / f"{name}.bin").write_bytes(rom)
                (root / f"{name}.sym").write_bytes(sym)
                families[family] = {
                    "size": len(rom),
                    "sha256": hashlib.sha256(rom).hexdigest(),
                    "symbols_sha256": hashlib.sha256(sym).hexdigest(),
                }
            meta = {"source_commit": verify.SOURCE_COMMIT, "families": families}
            (root / "oracle.json").write_text(json.dumps(meta), encoding="ascii")
            oracle.verify_oracle_dir(root)

            # Flipping a ROM byte must fail SHA-256 verification.
            rom_path = root / "dos_4040_r2.bin"
            orig_rom = rom_path.read_bytes()
            rom_path.write_bytes(bytes([orig_rom[0] ^ 0xFF]) + orig_rom[1:])
            with self.assertRaises(ValueError):
                oracle.verify_oracle_dir(root)
            rom_path.write_bytes(orig_rom)

            # Flipping a symbol byte must fail symbols_sha256 verification.
            sym_path = root / "dos_8250_v27.sym"
            orig_sym = sym_path.read_bytes()
            sym_path.write_bytes(orig_sym + b" ")
            with self.assertRaises(ValueError):
                oracle.verify_oracle_dir(root)
            sym_path.write_bytes(orig_sym)

            # Altering source_commit must fail provenance verification.
            meta["source_commit"] = "0" * 40
            (root / "oracle.json").write_text(json.dumps(meta), encoding="ascii")
            with self.assertRaises(ValueError):
                oracle.verify_oracle_dir(root)

    def test_parse_and_format_symbols_header_and_verify_roms_dir(self):
        """Parse ACME symbols, emit sorted static C tables, and verify ROM chip SHA-256."""
        raw = b"\tNXTBUF\t= $f044\t; ?\n\tDIAGOK\t= $d09b\n"
        parsed = oracle.parse_acme_symbols(raw)
        self.assertEqual(parsed, [("DIAGOK", 0xD09B), ("NXTBUF", 0xF044)])
        header = oracle.format_symbols_header({"4040": parsed, "8250": [("BEGIN", 0xC41B)]})
        self.assertIn('{"DIAGOK", 0xd09bu},', header)
        self.assertIn('{"BEGIN", 0xc41bu},', header)

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            fake_manifest = {"drive_roms": []}
            for chips, size in ((oracle.FAMILY_CHIPS["4040"], 4096),
                                (oracle.FAMILY_CHIPS["8250"], 8192),
                                (oracle.CONTROLLER_CHIPS["4040"], 1024),
                                (oracle.CONTROLLER_CHIPS["8250"], 1024)):
                for idx, chip_name in enumerate(chips):
                    payload = bytes([0x10 + idx]) * size
                    (root / chip_name).write_bytes(payload)
                    fake_manifest["drive_roms"].append({
                        "part": chip_name[:-4],
                        "size": size,
                        "sha256": hashlib.sha256(payload).hexdigest(),
                    })
            oracle.verify_drive_roms_dir(root, fake_manifest)

            # Corrupting a chip byte must fail verify_drive_roms_dir.
            bad_chip = root / "901468-14.bin"
            bad_chip.write_bytes(b"\xff" + bad_chip.read_bytes()[1:])
            with self.assertRaises(ValueError):
                oracle.verify_drive_roms_dir(root, fake_manifest)


if __name__ == "__main__":
    unittest.main()
