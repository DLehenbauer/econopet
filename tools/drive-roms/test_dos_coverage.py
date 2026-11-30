# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
"""Unit tests for tools/drive-roms/dos_coverage.py.

Verifies DosSources.cmake discovery, gcov JSON multi-target merging, 0-line
const-table handling (dos_romtbl.c), compact uncovered-range formatting, and
.gcda cleanup without running full CMake or CTest builds.
"""

import gzip
import json
from pathlib import Path
import tempfile
import unittest

import dos_coverage as cov


class DosCoverageTest(unittest.TestCase):
    """Verify gcov JSON parsing, merging, and summary formatting."""

    def test_load_dos_engine_filenames_matches_51_modules(self):
        """Confirm DosSources.cmake lists all 51 DOS engine files and excludes dos_media.c."""
        names = cov.load_dos_engine_filenames()
        self.assertEqual(len(names), 51)
        self.assertIn("dos_addfil.c", names)
        self.assertIn("dos_romtbl.c", names)
        self.assertIn("dos_host.c", names)
        self.assertNotIn("dos_media.c", names)

    def test_merge_multiple_targets_and_const_tables(self):
        """Sum counts across firmware-test and dos-oracle-test while handling 0-line modules."""
        engine = ["dos_addfil.c", "dos_romtbl.c"]

        # Simulate firmware-test covering line 10 (1 branch) and leaving line 14 uncovered.
        doc_a = {
            "files": [
                {
                    "file": "/workspaces/econopet/fw/src/ieee/dos_addfil.c",
                    "lines": [
                        {
                            "line_number": 10,
                            "count": 3,
                            "branches": [
                                {"count": 3, "throw": False},
                                {"count": 0, "throw": False},
                                {"count": 0, "throw": True},
                            ],
                        },
                        {"line_number": 14, "count": 0, "branches": []},
                        {"line_number": 15, "count": 0, "branches": []},
                    ],
                },
                {
                    "file": "/usr/include/stdint.h",
                    "lines": [{"line_number": 1, "count": 99, "branches": []}],
                },
            ]
        }

        # Simulate dos-oracle-test covering the other branch on line 10, keeping 14-15 uncovered.
        doc_b = {
            "files": [
                {
                    "file": "/workspaces/econopet/fw/src/ieee/dos_addfil.c",
                    "lines": [
                        {
                            "line_number": 10,
                            "count": 2,
                            "branches": [
                                {"count": 0, "throw": False},
                                {"count": 2, "throw": False},
                            ],
                        },
                        {"line_number": 14, "count": 0, "branches": []},
                        {"line_number": 15, "count": 0, "branches": []},
                    ],
                }
            ]
        }

        raw = (json.dumps(doc_a) + "\n" + json.dumps(doc_b) + "\n").encode("utf-8")
        files = cov.parse_gcov_stdout(raw, engine)

        addfil = files["dos_addfil.c"]
        self.assertEqual(addfil.executable_lines, 3)
        self.assertEqual(addfil.covered_lines, 1)
        self.assertEqual(addfil.uncovered_lines, [14, 15])
        self.assertEqual(addfil.executable_branches, 2)
        self.assertEqual(addfil.taken_branches, 2)

        romtbl = files["dos_romtbl.c"]
        self.assertEqual(romtbl.executable_lines, 0)
        self.assertEqual(romtbl.covered_lines, 0)
        self.assertEqual(romtbl.executable_branches, 0)

        report = cov.SuiteCoverageReport(suite="fw", elapsed_seconds=1.25, files=files)
        rendered = cov.format_suite_report(report, show_uncovered=True)
        self.assertIn("N/A (const tables)", rendered)
        self.assertIn("uncovered: 14-15", rendered)

    def test_gzip_json_and_gcda_cleanup(self):
        """Support gzip-compressed gcov streams and recursive .gcda deletion."""
        doc = {
            "files": [
                {
                    "file": "fw/src/ieee/dos_rel4.c",
                    "lines": [{"line_number": 20, "count": 1, "branches": []}],
                }
            ]
        }
        compressed = gzip.compress(json.dumps(doc).encode("utf-8"))
        files = cov.parse_gcov_stdout(compressed, ["dos_rel4.c"])
        self.assertEqual(files["dos_rel4.c"].covered_lines, 1)

        with tempfile.TemporaryDirectory() as tmp:
            nested = Path(tmp) / "CMakeFiles" / "dos-oracle-test.dir"
            nested.mkdir(parents=True)
            (nested / "dos_rel4.c.gcda").write_bytes(b"gcda")
            (nested / "dos_rel4.c.gcno").write_bytes(b"gcno")
            self.assertEqual(cov.clear_gcda_files(tmp), 1)
            self.assertFalse((nested / "dos_rel4.c.gcda").exists())
            self.assertTrue((nested / "dos_rel4.c.gcno").exists())

    def test_format_line_ranges(self):
        """Compress contiguous line runs while preserving isolated line numbers."""
        self.assertEqual(cov.format_line_ranges([]), "-")
        self.assertEqual(cov.format_line_ranges([5, 6, 7, 10, 12, 13]), "5-7, 10, 12-13")

    def test_default_build_dir_is_isolated_from_sanitizer_build(self):
        """Ensure default --build-dir uses build/coverage so build/ keeps ASan+UBSan."""
        args = cov.parse_args([])
        self.assertEqual(args.build_dir.resolve(), (cov.ROOT / "build" / "coverage").resolve())
        self.assertNotEqual(args.build_dir.resolve(), (cov.ROOT / "build").resolve())


if __name__ == "__main__":
    unittest.main()
