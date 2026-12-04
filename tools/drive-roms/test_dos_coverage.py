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
from unittest import mock

import dos_coverage as cov


class DosCoverageTest(unittest.TestCase):
    """Verify gcov JSON parsing, merging, and summary formatting."""

    def test_load_dos_engine_filenames_includes_media(self):
        """Measure the host media adapter as well as the DOS engine."""
        names = cov.load_dos_engine_filenames()
        self.assertEqual(len(names), 52)
        self.assertIn("dos_addfil.c", names)
        self.assertIn("dos_romtbl.c", names)
        self.assertIn("dos_host.c", names)
        self.assertIn("dos_media.c", names)

    def test_ignore_only_fatal_vet_branches_and_preserve_compound_predicates(self):
        """Exclude only arcs entering the fatal() block on vet() lines."""
        doc = {"files": [{
            "file": "dos_schedule.c",
            "lines": [
                {
                    "line_number": 10,
                    "count": 7,
                    "block_ids": [16, 17, 18],
                    "branches": [
                        {"count": 4, "throw": False, "source_block_id": 16, "destination_block_id": 17},
                        {"count": 3, "throw": False, "source_block_id": 16, "destination_block_id": 19},
                        {"count": 0, "throw": False, "source_block_id": 17, "destination_block_id": 18},
                        {"count": 4, "throw": False, "source_block_id": 17, "destination_block_id": 19},
                    ],
                    "calls": [{"source_block_id": 18, "destination_block_id": 1, "returned": 0}],
                },
                {
                    "line_number": 11,
                    "count": 0,
                    "block_ids": [20, 21],
                    "branches": [
                        {"count": 0, "throw": False, "source_block_id": 20, "destination_block_id": 21},
                        {"count": 0, "throw": False, "source_block_id": 20, "destination_block_id": 22},
                    ],
                    "calls": [{"source_block_id": 21, "destination_block_id": 1, "returned": 0}],
                },
                {
                    "line_number": 20,
                    "count": 2,
                    "branches": [
                        {"count": 0, "throw": False, "source_block_id": 30, "destination_block_id": 31},
                        {"count": 2, "throw": False, "source_block_id": 30, "destination_block_id": 32},
                    ],
                    "calls": [],
                },
            ],
        }]}
        raw = json.dumps(doc).encode()
        fc = cov.parse_gcov_stdout(raw, ["dos_schedule.c"], {"dos_schedule.c": {10, 11}})["dos_schedule.c"]
        self.assertEqual(fc.line_counts, {10: 7, 11: 0, 20: 2})
        self.assertEqual(fc.branch_counts, {10: [4, 3, 4], 11: [0], 20: [0, 2]})

    def test_preserve_unidentified_arcs_on_vet_line_without_call_metadata(self):
        """Do not drop untaken arcs on vet() lines when fatal-call metadata is absent."""
        doc = {"files": [{
            "file": "dos_schedule.c",
            "lines": [{
                "line_number": 10,
                "count": 7,
                "branches": [
                    {"count": 7, "throw": False},
                    {"count": 0, "throw": False},
                    {"count": 0, "throw": False},
                    {"count": 7, "throw": False},
                ],
            }],
        }]}
        raw = json.dumps(doc).encode()
        fc = cov.parse_gcov_stdout(raw, ["dos_schedule.c"], {"dos_schedule.c": {10}})["dos_schedule.c"]
        self.assertEqual(fc.branch_counts, {10: [7, 0, 0, 7]})

    def test_collect_gcno_files_rejects_missing_module(self):
        """Fail explicitly when an expected module was not built with --coverage."""
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "dos_addfil.c.gcno").write_bytes(b"gcno")
            with self.assertRaisesRegex(RuntimeError, "dos_media.c"):
                cov.collect_gcno_files(tmp, ["dos_addfil.c", "dos_media.c"])

    def test_deterministic_selection_does_not_run_full_firmware_suite(self):
        """Select only deterministic cases and their CTest fixture."""
        with mock.patch.object(cov, "clear_gcda_files"), \
             mock.patch.object(cov, "collect_gcno_files",
                               return_value=[Path("dos-oracle-test.dir/dos_example.c.gcno")]), \
             mock.patch.object(cov.subprocess, "run") as run:
            run.return_value.stdout = b""
            cov.run_suite_and_collect("/isolated", "deterministic", 2, ["dos_example.c"])
        self.assertIn("-R", run.call_args_list[0].args[0])
        self.assertIn("^dos_oracle_det_", run.call_args_list[0].args[0])
        self.assertNotIn("-L", run.call_args_list[0].args[0])

    def test_load_vet_lines_handles_multiline_calls_and_comments(self):
        """Detect single- and multi-line vet()/vet_index() calls while ignoring comments."""
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "dos_example.c"
            path.write_text(
                "// vet(false, \"comment\");\n"
                "vet(ok, \"bad\");\n"
                "vet(\n"
                "    a == b,\n"
                "    \"mismatch\");\n"
                "vet_index(i, n);\n"
                "run();\n",
                encoding="utf-8",
            )
            self.assertEqual(cov.load_vet_lines([path.name], tmp), {path.name: {2, 3, 4, 5, 6}})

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
