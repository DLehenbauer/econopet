#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

"""Test deterministic Drive Test image generation and base-RAM PRG bounds."""

import importlib.util
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parent


def load_module(name: str, path: Path):
    """Load a local Python script from path under module name."""
    # Construct and execute a module spec directly so hyphenated parent directories need no package init.
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


prg_check = load_module("drive_test_prg_check", ROOT / "check_prg.py")
vice_vet = load_module("drive_test_vet_vice", ROOT / "vet_vice.py")


class DriveTestAssetTests(unittest.TestCase):
    """Check base-RAM PRG bounds and screen-tail mailbox decoding."""

    def test_prg_must_fit_entirely_below_expansion_window(self):
        """Verify that check_prg accepts valid base-RAM layouts and rejects load, BSS, or SYS faults."""
        with tempfile.TemporaryDirectory(dir=Path.cwd()) as temporary:
            # Build a minimal initialized host flag and a matching SYS 1038 launcher.
            prg = Path(temporary) / "test.prg"
            map_file = Path(temporary) / "test.map"
            map_file.write_text(
                "Segment list:\n"
                "EXEHDR 000401 00040C 00000C 00001\n"
                "HOSTFLAGS 00040D 00040D 000001 00001\n"
                "STARTUP 00040E 00040E 000001 00001\n"
                "CODE 00040F 00040F 000001 00001\n"
                "BSS 000410 000410 000001 00001\n"
                "Exports list by name:\n"
            )
            valid_map = map_file.read_text()
            launcher = b"\x0b\x04\x20\x03\x9e1038\x00\x00\x00"
            valid_prg = b"\x01\x04" + launcher + b"\x00\x60\x60"
            prg.write_bytes(valid_prg)
            self.assertEqual(prg_check.main(prg, map_file), 0)

            # Reject a load address outside $0401.
            prg.write_bytes(b"\xef\x7f\x60")
            with self.assertRaisesRegex(ValueError, "does not fit below"):
                prg_check.main(prg, map_file)

            # Accept BSS through $7E0F and reject collision with the default $01F0 stack at $7E10.
            prg.write_bytes(valid_prg)
            map_file.write_text(valid_map.replace(
                "BSS 000410 000410 000001", "BSS 007E0F 007E0F 000001"))
            self.assertEqual(prg_check.main(prg, map_file), 0)
            map_file.write_text(valid_map.replace(
                "BSS 000410 000410 000001", "BSS 007E0F 007E10 000002"))
            with self.assertRaisesRegex(ValueError, "invalid resident segment BSS"):
                prg_check.main(prg, map_file)

            # Reject a BASIC SYS target that disagrees with the STARTUP segment base.
            map_file.write_text(valid_map)
            prg.write_bytes(valid_prg.replace(b"1038", b"1037"))
            with self.assertRaisesRegex(ValueError, "invalid BASIC SYS launcher"):
                prg_check.main(prg, map_file)

            # Honor a custom stack export without reserving any screen-tail bytes in base RAM.
            map_file.write_text(
                valid_map.replace("BSS 000410 000410 000001", "BSS 007DFF 007E00 000002")
                + "__STACKSIZE__ 000200 REA\n"
            )
            prg.write_bytes(valid_prg)
            with self.assertRaisesRegex(ValueError, "invalid resident segment BSS"):
                prg_check.main(prg, map_file)

            # Reject missing, oversized, moved, or nonzero initialized host flags.
            for host_segment in ("", "HOSTFLAGS 00040D 00040E 000002 00001\n",
                                 "HOSTFLAGS 00040C 00040C 000001 00001\n"):
                map_file.write_text(valid_map.replace("HOSTFLAGS 00040D 00040D 000001 00001\n", host_segment))
                with self.assertRaisesRegex(ValueError, "missing resident segments|invalid initialized HOSTFLAGS"):
                    prg_check.main(prg, map_file)
            map_file.write_text(valid_map)
            prg.write_bytes(b"\x01\x04" + launcher + b"\x01\x60\x60")
            with self.assertRaisesRegex(ValueError, "invalid initialized HOSTFLAGS"):
                prg_check.main(prg, map_file)
            prg.write_bytes(valid_prg)
            map_file.write_text(valid_map.replace(
                "STARTUP 00040E 00040E 000001", "STARTUP 00040D 00040D 000001"))
            with self.assertRaisesRegex(ValueError, "invalid initialized HOSTFLAGS or STARTUP"):
                prg_check.main(prg, map_file)

    def test_vice_helpers_decode_result_and_symbols(self):
        """Verify CC65 .lbl symbol lookup and VICE bsave mailbox decoding."""
        # Resolve an underscore-prefixed exported symbol from CC65's label format.
        labels = "al 003E18 ._drive_fail_halt\n"
        self.assertEqual(vice_vet.resolve_symbol(labels, "drive_fail_halt"), 0x3E18)

        # Decode a committed 24-byte screen-tail snapshot (17 target bytes + 3 reserved + 4 host args).
        payload = bytes((1, 1, 17, 16, 2, 1)) + (565).to_bytes(2, "little")
        payload += bytes((3, 0x31, 0x30, 4, 5)) + (0x010D).to_bytes(2, "little")
        payload += bytes((7, 6)) + bytes(7)
        decoded = vice_vet.decode_result(b"\xd0\x87" + payload)
        self.assertEqual(decoded["state"], 2)
        self.assertEqual(decoded["published"], 17)
        self.assertEqual(decoded["completed"], 565)
        self.assertEqual(decoded["detail_id"], 3)
        self.assertEqual(decoded["offset"], 0x010D)
        self.assertEqual(decoded["phase"], 7)
        self.assertEqual(decoded["slot"], 6)
        self.assertEqual(vice_vet.decode_result(payload), decoded)
        with self.assertRaisesRegex(ValueError, "capture size"):
            vice_vet.decode_result(payload[:-1])
        with self.assertRaisesRegex(ValueError, "capture address"):
            vice_vet.decode_result(b"\xf0\x7f" + payload)

    def test_vice_monitor_load_leaves_host_flags_untouched(self):
        """Keep ordinary LOAD/RUN standalone even when the optional mailbox dirt test is enabled."""
        with tempfile.TemporaryDirectory(dir=Path.cwd()) as temporary:
            workspace = Path(temporary)
            for dirty in (False, True):
                vice_vet.write_monitor_scripts(workspace, workspace / "test.prg", 0x1234, 0x4321,
                                              dirty_mailbox=dirty)
                run = (workspace / "run.mon").read_text()
                self.assertNotIn("> $040d", run)
                self.assertEqual("> $87d0" in run, dirty)
                self.assertIn("@ram:$87d4", run)
                self.assertIn("$87d0 $87e7", (workspace / "finish.mon").read_text())

    def test_structural_image_auditor_and_audit_only_cli(self):
        """Verify structural D64/D82 auditing accepts valid REL/lookahead layouts and rejects corruption."""
        def build_valid_d82(*, with_lookahead: bool = False, rec_len: int = 127) -> bytearray:
            """Construct a minimal structurally valid 154-track D82 image with SEQ and super-side REL files."""
            raw = bytearray(1_066_496)
            _, _, _, sectors, offsets = vice_vet.disk_geometry(len(raw))

            def put(coord: tuple[int, int], page: bytes) -> None:
                """Write a 256-byte sector into raw at coord."""
                pos = offsets[coord]
                raw[pos:pos + 256] = page

            # Seed (39, 0) header, (39, 1) directory with 1 SEQ ((1, 0)) + 1 REL ((1, 1), side (1, 2), super (1, 3)).
            used = {(38, 0), (38, 3), (38, 6), (38, 9), (39, 0), (39, 1), (1, 0), (1, 1), (1, 2), (1, 3)}
            if with_lookahead:
                used.add((1, 4))
            hdr = bytearray(256)
            hdr[0], hdr[1], hdr[2] = 38, 0, ord("C")
            hdr[6:22] = b"U10D0".ljust(16, b"\xa0")
            hdr[24:29] = b"A0\xa02C"
            put((39, 0), hdr)

            put((1, 0), bytes((0, 3, 0x11, 0x22)) + bytes(252))
            if with_lookahead:
                put((1, 1), bytes((1, 4)) + b"\x55" + b"\xff" * 253)
                put((1, 4), bytes((0, 0xFF)) + b"\xff" * 254)
            else:
                put((1, 1), bytes((0, 0xFF)) + b"\x55" + b"\xff" * 253)
            side = bytearray(256)
            side[:6] = bytes((0, 17, 0, rec_len, 1, 2))
            side[16:18] = bytes((1, 1))
            put((1, 2), side)
            sup = bytearray(256)
            sup[:5] = bytes((1, 2, 0xFE, 1, 2))
            put((1, 3), sup)

            dsec = bytearray(256)
            dsec[1] = 0xFF
            dsec[2:5] = bytes((0x81, 1, 0))
            dsec[5:21] = b"SEQ1".ljust(16, b"\xa0")
            dsec[30] = 1
            dsec[34:37] = bytes((0x84, 1, 1))
            dsec[37:53] = b"REL1".ljust(16, b"\xa0")
            dsec[53:56] = bytes((1, 3, rec_len))
            dsec[62] = 4 if with_lookahead else 3
            put((39, 1), dsec)

            bams = [(38, 0), (38, 3), (38, 6), (38, 9)]
            for idx, bcoord in enumerate(bams):
                bpage = bytearray(256)
                nxt = bams[idx + 1] if idx + 1 < 4 else (39, 1)
                low, high = idx * 50 + 1, min(idx * 50 + 51, 155)
                bpage[:6] = bytes((*nxt, ord("C"), 0, low, high))
                for t in range(low, high):
                    p = 6 + (t - low) * 5
                    bm = sum(1 << s for s in range(sectors[t]) if (t, s) not in used)
                    bpage[p] = bm.bit_count()
                    bpage[p + 1:p + 5] = bm.to_bytes(4, "little")
                put(bcoord, bpage)
            return raw

        def build_valid_d64() -> bytearray:
            """Construct a minimal structurally valid 35-track 4040 D64 image with one closed PRG entry."""
            raw = bytearray(174_848)
            _, _, _, sectors, offsets = vice_vet.disk_geometry(len(raw))

            used = {(18, 0), (18, 1), (17, 0)}
            bam = bytearray(256)
            bam[:3] = bytes((18, 1, ord("A")))
            for t in range(1, 36):
                p = t * 4
                bm = sum(1 << s for s in range(sectors[t]) if (t, s) not in used)
                bam[p] = bm.bit_count()
                bam[p + 1:p + 4] = bm.to_bytes(3, "little")
            bam[0x90:0xAB] = b"U8D0".ljust(16, b"\xa0") + b"\xa0\xa080\xa02A" + b"\xa0" * 4
            raw[offsets[18, 0]:offsets[18, 0] + 256] = bam

            dsec = bytearray(256)
            dsec[1] = 0xFF
            dsec[2:5] = bytes((0x82, 17, 0))
            dsec[5:21] = b"KP".ljust(16, b"\xa0")
            dsec[30] = 1
            raw[offsets[18, 1]:offsets[18, 1] + 256] = dsec
            raw[offsets[17, 0]:offsets[17, 0] + 4] = bytes((0, 3, 0x01, 0x04))
            return raw

        with tempfile.TemporaryDirectory(dir=Path.cwd()) as temporary:
            img_path = Path(temporary) / "u10d0.d82"
            d64_path = Path(temporary) / "u8d0.d64"
            clean = build_valid_d82()
            img_path.write_bytes(clean)
            d64_clean = build_valid_d64()
            d64_path.write_bytes(d64_clean)
            self.assertEqual(vice_vet.main(["--audit-only", temporary]), 0)

            # Accept ADDREL's single $FF-filled unpublished lookahead tail sector, then reject corrupted tail data.
            lookahead = build_valid_d82(with_lookahead=True)
            img_path.write_bytes(lookahead)
            self.assertEqual(vice_vet.audit_disk_image(img_path)["files"], 2)
            bad_tail = bytearray(lookahead)
            bad_tail[4 * 256 + 10] = 0x00
            img_path.write_bytes(bad_tail)
            with self.assertRaisesRegex(ValueError, "REL tail"):
                vice_vet.audit_disk_image(img_path)

            # Corrupt DOS 2.7 (39, 0) -> (38, 0) header link -> rejected.
            off_39_0 = sum(29 * 256 for _ in range(38))
            bad_hdr = bytearray(clean)
            bad_hdr[off_39_0] = 39
            img_path.write_bytes(bad_hdr)
            with self.assertRaisesRegex(ValueError, "header link"):
                vice_vet.audit_disk_image(img_path)

            # Corrupt DOS 2.7 BAM padding byte 3 on (38, 0) -> rejected.
            off_38_0 = sum(29 * 256 for _ in range(37))
            bad_pad = bytearray(clean)
            bad_pad[off_38_0 + 3] = 0x5A
            img_path.write_bytes(bad_pad)
            with self.assertRaisesRegex(ValueError, "BAM padding"):
                vice_vet.audit_disk_image(img_path)

            # Corrupt REL side-sector pointer -> rejected.
            bad_rel = bytearray(clean)
            bad_rel[2 * 256 + 17] = 9
            img_path.write_bytes(bad_rel)
            with self.assertRaisesRegex(ValueError, "mismatch|block count"):
                vice_vet.audit_disk_image(img_path)

            # Corrupt BAM free count on D64 track 17 -> rejected.
            bad_d64 = bytearray(d64_clean)
            bad_d64[17 * 21 * 256 + 17 * 4] -= 1
            d64_path.write_bytes(bad_d64)
            with self.assertRaisesRegex(ValueError, "BAM mismatch"):
                vice_vet.audit_disk_image(d64_path)

            # Accept 255-byte ($FF) REL record length while still rejecting zero.
            rel255 = build_valid_d82(rec_len=255)
            img_path.write_bytes(rel255)
            self.assertEqual(vice_vet.audit_disk_image(img_path)["files"], 2)
            rel0 = build_valid_d82(rec_len=0)
            img_path.write_bytes(rel0)
            with self.assertRaisesRegex(ValueError, "invalid REL record length"):
                vice_vet.audit_disk_image(img_path)

            # Reject a short non-final side sector (< 120 data pointers before chaining to side 1).
            _, _, _, d82_sectors, d82_offsets = vice_vet.disk_geometry(len(clean))

            def write_d82_bams(buf: bytearray, used_coords: set[tuple[int, int]]) -> None:
                bams = [(38, 0), (38, 3), (38, 6), (38, 9)]
                for idx_b, bcoord in enumerate(bams):
                    bpage = bytearray(256)
                    nxt = bams[idx_b + 1] if idx_b + 1 < 4 else (39, 1)
                    low, high = idx_b * 50 + 1, min(idx_b * 50 + 51, 155)
                    bpage[:6] = bytes((*nxt, ord("C"), 0, low, high))
                    for trk in range(low, high):
                        p = 6 + (trk - low) * 5
                        bm = sum(1 << sec for sec in range(d82_sectors[trk]) if (trk, sec) not in used_coords)
                        bpage[p] = bm.bit_count()
                        bpage[p + 1:p + 5] = bm.to_bytes(4, "little")
                    pos = d82_offsets[bcoord]
                    buf[pos:pos + 256] = bpage

            base_used = {(38, 0), (38, 3), (38, 6), (38, 9), (39, 0), (39, 1), (1, 0), (1, 1), (1, 2), (1, 3)}
            short_side = bytearray(clean)
            short_side[d82_offsets[1, 1]:d82_offsets[1, 1] + 2] = bytes((1, 4))
            short_side[d82_offsets[1, 4]:d82_offsets[1, 4] + 256] = bytes((0, 0xFF, 0x66)) + b"\xff" * 253
            side0 = bytearray(256)
            side0[:8] = bytes((1, 5, 0, 127, 1, 2, 1, 5))
            side0[16:18] = bytes((1, 1))
            side1 = bytearray(256)
            side1[:8] = bytes((0, 17, 1, 127, 1, 2, 1, 5))
            side1[16:18] = bytes((1, 4))
            short_side[d82_offsets[1, 2]:d82_offsets[1, 2] + 256] = side0
            short_side[d82_offsets[1, 5]:d82_offsets[1, 5] + 256] = side1
            short_side[d82_offsets[39, 1] + 62] = 5
            write_d82_bams(short_side, base_used | {(1, 4), (1, 5)})
            img_path.write_bytes(short_side)
            with self.assertRaisesRegex(ValueError, "incomplete non-final side sector"):
                vice_vet.audit_disk_image(img_path)

            # Reject a short non-final D82 super-side group (< 6 side sectors in group 0 before group 1).
            short_group = bytearray(clean)
            data_coords = [(t, s) for t in range(2, 8) for s in range(d82_sectors[t])][:121]
            for idx_c, coord in enumerate(data_coords):
                nxt_c = data_coords[idx_c + 1] if idx_c + 1 < len(data_coords) else (0, 0xFF)
                short_group[d82_offsets[coord]:d82_offsets[coord] + 256] = bytes((*nxt_c, 0x55)) + b"\xff" * 253
            short_group[d82_offsets[39, 1] + 35:d82_offsets[39, 1] + 37] = bytes(data_coords[0])
            short_group[d82_offsets[39, 1] + 62:d82_offsets[39, 1] + 64] = (124).to_bytes(2, "little")
            full_s0 = bytearray(256)
            full_s0[:6] = bytes((1, 5, 0, 127, 1, 2))
            for idx_c, coord in enumerate(data_coords[:120]):
                full_s0[16 + idx_c * 2:18 + idx_c * 2] = bytes(coord)
            grp1_s0 = bytearray(256)
            grp1_s0[:6] = bytes((0, 17, 0, 127, 1, 5))
            grp1_s0[16:18] = bytes(data_coords[120])
            short_group[d82_offsets[1, 2]:d82_offsets[1, 2] + 256] = full_s0
            short_group[d82_offsets[1, 5]:d82_offsets[1, 5] + 256] = grp1_s0
            short_group[d82_offsets[1, 3] + 5:d82_offsets[1, 3] + 7] = bytes((1, 5))
            write_d82_bams(short_group, (base_used - {(1, 1)}) | {(1, 5)} | set(data_coords))
            img_path.write_bytes(short_group)
            with self.assertRaisesRegex(ValueError, "incomplete non-final super-side group"):
                vice_vet.audit_disk_image(img_path)

            # Reject a super-side sector exceeding RDLG's 91-group ($00..$5A) reachable bound.
            over_groups = bytearray(clean)
            for grp in range(92):
                over_groups[d82_offsets[1, 3] + 3 + grp * 2:d82_offsets[1, 3] + 5 + grp * 2] = bytes((1, 2))
            img_path.write_bytes(over_groups)
            with self.assertRaisesRegex(ValueError, "super-side"):
                vice_vet.audit_disk_image(img_path)

            # Reject half-zero (track=0, sector!=0) table terminators and non-zero super-side byte 255.
            half_zero = bytearray(clean)
            half_zero[d82_offsets[1, 3] + 5:d82_offsets[1, 3] + 7] = bytes((0, 9))
            img_path.write_bytes(half_zero)
            with self.assertRaisesRegex(ValueError, "trailing super-side"):
                vice_vet.audit_disk_image(img_path)
            tail_255 = bytearray(clean)
            tail_255[d82_offsets[1, 3] + 255] = 0x7F
            img_path.write_bytes(tail_255)
            with self.assertRaisesRegex(ValueError, "trailing super-side"):
                vice_vet.audit_disk_image(img_path)

            # Accept locked ordinary ($C1..$C3) and locked REL ($C4) entries, deduplicating base file types
            # while still running full REL validation on $C4 and rejecting unclosed/replaced ($A2/$62) flags.
            _, _, _, _, d64_offsets = vice_vet.disk_geometry(len(d64_clean))
            locked_prg = bytearray(d64_clean)
            locked_prg[d64_offsets[18, 1] + 2] = 0xC2
            d64_path.write_bytes(locked_prg)
            self.assertEqual(vice_vet.audit_disk_image(d64_path), {"files": 1, "types": 1, "claimed_blocks": 3})

            locked_d82 = bytearray(clean)
            locked_d82[d82_offsets[39, 1] + 2] = 0xC1
            locked_d82[d82_offsets[39, 1] + 34] = 0xC4
            img_path.write_bytes(locked_d82)
            self.assertEqual(vice_vet.audit_disk_image(img_path)["types"], 2)

            bad_locked_rel = bytearray(locked_d82)
            bad_locked_rel[d82_offsets[1, 2] + 3] = 0
            img_path.write_bytes(bad_locked_rel)
            with self.assertRaisesRegex(ValueError, "bad side header"):
                vice_vet.audit_disk_image(img_path)

            for bad_ftype in (0x42, 0x92, 0xA2, 0xE2):
                bad_flags = bytearray(d64_clean)
                bad_flags[d64_offsets[18, 1] + 2] = bad_ftype
                d64_path.write_bytes(bad_flags)
                with self.assertRaisesRegex(ValueError, "entry type"):
                    vice_vet.audit_disk_image(d64_path)

            # Accept a valid filename consisting of $A0 (stored as 16 $A0 bytes), while rejecting duplicates.
            a0_d64 = bytearray(d64_clean)
            a0_d64[d64_offsets[18, 1] + 5:d64_offsets[18, 1] + 21] = b"\xa0" * 16
            d64_path.write_bytes(a0_d64)
            self.assertEqual(vice_vet.audit_disk_image(d64_path), {"files": 1, "types": 1, "claimed_blocks": 3})

            a0_d82 = bytearray(clean)
            a0_d82[d82_offsets[39, 1] + 5:d82_offsets[39, 1] + 21] = b"\xa0" * 16
            img_path.write_bytes(a0_d82)
            self.assertEqual(vice_vet.audit_disk_image(img_path)["files"], 2)

            dup_a0_d82 = bytearray(a0_d82)
            dup_a0_d82[d82_offsets[39, 1] + 37:d82_offsets[39, 1] + 53] = b"\xa0" * 16
            img_path.write_bytes(dup_a0_d82)
            with self.assertRaisesRegex(ValueError, "duplicate filename"):
                vice_vet.audit_disk_image(img_path)


if __name__ == "__main__":
    unittest.main()
