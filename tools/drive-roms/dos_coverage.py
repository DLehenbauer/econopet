#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
"""Measure independent gcov C line and branch coverage for DOS engine modules.

Builds the host firmware test targets with ECONOPET_DOS_COVERAGE=ON, clears
.gcda execution counters before each requested CTest suite (deterministic, fw,
soak, or both),
collects gcov JSON branch reports across the DOS engine and media adapter,
and prints per-module and aggregate coverage tables paired with their Commodore
cbmsrc assembly counterparts.
"""

import argparse
from dataclasses import dataclass, field
import gzip
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time


# Repository root used to resolve CMake presets and fw/src/ieee sources.
ROOT = Path(__file__).resolve().parents[2]

# Directory containing the DOS engine C translation units and media adapter.
IEEE_DIR = ROOT / "fw" / "src" / "ieee"

# Shared CMake source manifest listing the DOS engine files.
DOS_SOURCES_CMAKE = ROOT / "fw" / "cmake" / "DosSources.cmake"

# Explicit assembly-unit labels for host adapters and merged ROM modules.
ASM_UNIT_OVERRIDES = {
    "dos_controller.c": "(job controller)",
    "dos_host.c": "(host adapter)",
    "dos_lookup.c": "lookup / autoit",
    "dos_media.c": "(host media)",
    "dos_new.c": "new / fmt40",
    "dos_schedule.c": "(host scheduler)",
    "dos_system.c": "system / sss",
}


@dataclass
class FileCoverage:
    """Aggregated line and branch execution counts for one DOS C source file."""

    filename: str
    asm_unit: str
    line_counts: dict = field(default_factory=dict)
    branch_counts: dict = field(default_factory=dict)

    @property
    def executable_lines(self):
        """Return the number of instrumented executable source lines."""
        return len(self.line_counts)

    @property
    def covered_lines(self):
        """Return the number of instrumented source lines executed at least once."""
        return sum(1 for count in self.line_counts.values() if count > 0)

    @property
    def uncovered_lines(self):
        """Return sorted 1-based line numbers with zero execution count."""
        return sorted(line for line, count in self.line_counts.items() if count == 0)

    @property
    def executable_branches(self):
        """Return the number of non-exception branch arcs in this module."""
        return sum(len(arcs) for arcs in self.branch_counts.values())

    @property
    def taken_branches(self):
        """Return the number of branch arcs taken at least once."""
        return sum(
            1
            for arcs in self.branch_counts.values()
            for count in arcs
            if count > 0
        )


@dataclass
class SuiteCoverageReport:
    """Complete coverage report and wall-clock runtime for one CTest suite."""

    suite: str
    elapsed_seconds: float
    files: dict


def asm_unit_for_source(filename):
    """Return the cbmsrc assembly module label corresponding to a DOS C file."""
    if filename in ASM_UNIT_OVERRIDES:
        return ASM_UNIT_OVERRIDES[filename]
    if filename.startswith("dos_") and filename.endswith(".c"):
        return filename[len("dos_"):-len(".c")]
    return filename


def load_dos_engine_filenames(cmake_path=DOS_SOURCES_CMAKE):
    """Parse canonical DOS engine filenames and include the host media adapter."""
    text = Path(cmake_path).read_text(encoding="ascii")
    names = sorted(set(re.findall(r"\$\{IEEE_DIR\}/(dos_[a-z0-9_]+\.c)", text)))
    if not names:
        raise ValueError(f"no DOS engine sources found in {cmake_path}")
    return sorted(names + ["dos_media.c"])


VET_CALL_RE = re.compile(r"\b(?:vet|vet_index)\s*\(")


def load_vet_lines(engine_filenames, source_dir=IEEE_DIR):
    """Find 1-based line numbers belonging to vet()/vet_index() invariant checks."""
    vet_lines = {}
    for name in engine_filenames:
        lines = (Path(source_dir) / name).read_text(encoding="utf-8").splitlines()
        matched = set()
        depth = 0
        for index, raw_line in enumerate(lines, 1):
            code = raw_line.split("//", 1)[0]
            if depth == 0:
                m = VET_CALL_RE.search(code)
                if not m:
                    continue
                code = code[m.end() - 1:]
            matched.add(index)
            for ch in code:
                if ch == "(":
                    depth += 1
                elif ch == ")":
                    depth -= 1
                    if depth == 0:
                        break
        vet_lines[name] = matched
    return vet_lines


def format_line_ranges(lines):
    """Compress a sorted list of line numbers into compact ASCII ranges."""
    if not lines:
        return "-"
    ordered = sorted(set(lines))
    ranges = []
    start = ordered[0]
    prev = ordered[0]
    for line in ordered[1:]:
        if line == prev + 1:
            prev = line
            continue
        ranges.append(f"{start}" if start == prev else f"{start}-{prev}")
        start = line
        prev = line
    ranges.append(f"{start}" if start == prev else f"{start}-{prev}")
    return ", ".join(ranges)


def merge_gcov_json_payload(files_by_name, payload, vet_lines=None):
    """Merge one decoded gcov JSON object into the FileCoverage map in place."""
    for file_entry in payload.get("files", ()):
        source_name = Path(file_entry.get("file", "")).name
        target = files_by_name.get(source_name)
        if target is None:
            continue

        file_vet_lines = (vet_lines or {}).get(source_name, set())

        # Sum execution counts per line and per non-throw branch index across targets.
        # On vet()/vet_index() lines, exclude only arcs entering the noreturn fatal()
        # call block so compound-predicate short-circuit branches remain measured.
        for line_entry in file_entry.get("lines", ()):
            line_no = int(line_entry["line_number"])
            count = int(line_entry.get("count", 0))
            target.line_counts[line_no] = target.line_counts.get(line_no, 0) + count

            branches = [
                branch
                for branch in line_entry.get("branches", ())
                if not branch.get("throw", False)
            ]
            if line_no in file_vet_lines and branches:
                branch_sources = {branch.get("source_block_id") for branch in branches}
                fatal_blocks = {
                    call.get("source_block_id")
                    for call in line_entry.get("calls", ())
                    if int(call.get("returned", 0)) == 0
                    and call.get("source_block_id") not in branch_sources
                }
                if fatal_blocks:
                    branches = [
                        branch
                        for branch in branches
                        if branch.get("destination_block_id") not in fatal_blocks
                    ]
                else:
                    branches = [branch for branch in branches if int(branch.get("count", 0)) > 0]

            non_throw = [int(branch.get("count", 0)) for branch in branches]
            if not non_throw:
                continue
            existing = target.branch_counts.get(line_no)
            if existing is None:
                target.branch_counts[line_no] = list(non_throw)
            else:
                if len(non_throw) > len(existing):
                    existing.extend([0] * (len(non_throw) - len(existing)))
                for idx, branch_count in enumerate(non_throw):
                    existing[idx] += branch_count


def parse_gcov_stdout(raw_bytes, engine_filenames, vet_lines=None):
    """Decode gcov --json-format --stdout output into a FileCoverage mapping."""
    files_by_name = {
        name: FileCoverage(filename=name, asm_unit=asm_unit_for_source(name))
        for name in engine_filenames
    }
    if not raw_bytes:
        return files_by_name

    # Decompress gzip streams when produced by older gcov builds, otherwise decode UTF-8.
    if raw_bytes[:2] == b"\x1f\x8b":
        text = gzip.decompress(raw_bytes).decode("utf-8")
    else:
        text = raw_bytes.decode("utf-8")

    # Each .gcno file passed to gcov emits one JSON document line on stdout.
    for raw_line in text.splitlines():
        stripped = raw_line.strip()
        if not stripped or not stripped.startswith("{"):
            continue
        merge_gcov_json_payload(files_by_name, json.loads(stripped), vet_lines)
    return files_by_name


def clear_gcda_files(test_build_dir):
    """Delete all .gcda execution-count files under test_build_dir."""
    root = Path(test_build_dir)
    if not root.exists():
        return 0
    removed = 0
    for gcda in root.rglob("*.gcda"):
        gcda.unlink()
        removed += 1
    return removed


def cache_has_dos_coverage(build_dir):
    """Return True when both root and host-test CMake caches enable DOS coverage."""
    for rel in ("CMakeCache.txt", "test/CMakeCache.txt"):
        cache_file = Path(build_dir) / rel
        if not cache_file.exists():
            return False
        content = cache_file.read_text(encoding="utf-8", errors="replace")
        if "ECONOPET_DOS_COVERAGE:BOOL=ON" not in content:
            return False
    return True


def ensure_coverage_build(build_dir, deterministic_only=False):
    """Configure and build the requested instrumented host test targets."""
    if not cache_has_dos_coverage(build_dir):
        subprocess.run(
            [
                "cmake",
                "--preset",
                "default",
                "-B",
                str(build_dir),
                "-DECONOPET_DOS_COVERAGE=ON",
            ],
            cwd=ROOT,
            check=True,
        )

    if deterministic_only:
        # Configure the host subproject without building unrelated firmware tests.
        subprocess.run(
            ["cmake", "--build", str(build_dir), "--target",
             "test_project-prefix/src/test_project-stamp/test_project-configure"],
            cwd=ROOT, check=True,
        )
        subprocess.run(
            ["cmake", "--build", str(Path(build_dir) / "test"), "--target", "dos-oracle-test"],
            cwd=ROOT, check=True,
        )
    else:
        subprocess.run(
            ["cmake", "--build", str(build_dir), "--target", "test_project"],
            cwd=ROOT, check=True,
        )


def collect_gcno_files(test_build_dir, engine_filenames):
    """Locate .gcno note files for DOS engine units under test_build_dir."""
    wanted = {f"{name}.gcno" for name in engine_filenames}
    found = sorted(
        path
        for path in Path(test_build_dir).rglob("dos_*.c.gcno")
        if path.name in wanted
    )
    found_names = {path.name[:-len(".gcno")] for path in found}
    missing = sorted(set(engine_filenames) - found_names)
    if missing:
        raise RuntimeError(
            f"missing .gcno coverage notes under {test_build_dir}: {', '.join(missing)}"
        )
    return found


def run_suite_and_collect(build_dir, suite_name, jobs, engine_filenames, vet_lines=None):
    """Zero .gcda counters, run one CTest preset, and collect gcov metrics."""
    test_build_dir = Path(build_dir) / "test"
    clear_gcda_files(test_build_dir)

    # Run deterministic fw or manual fw-soak directly in build_dir (without --preset,
    # whose configurePreset binaryDir would point back to default build/).
    cmd = [
        "ctest",
        "--test-dir",
        str(build_dir),
        "--parallel",
        str(jobs),
        "--output-on-failure",
    ]
    if suite_name == "deterministic":
        cmd += ["-R", "^dos_oracle_det_"]
    else:
        cmd += ["-L", "^fw$" if suite_name == "fw" else "^soak$"]
    start = time.monotonic()
    subprocess.run(cmd, cwd=ROOT, check=True)
    elapsed = time.monotonic() - start

    # Invoke gcov in JSON stdout mode across all DOS engine .gcno files.
    gcno_files = collect_gcno_files(test_build_dir, engine_filenames)
    if suite_name == "deterministic":
        gcno_files = [path for path in gcno_files if "dos-oracle-test.dir" in path.parts]
    if not gcno_files:
        raise RuntimeError(f"no DOS .gcno files found under {test_build_dir}")

    proc = subprocess.run(
        ["gcov", "-j", "-t", "-b", *(str(path) for path in gcno_files)],
        cwd=ROOT,
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    files = parse_gcov_stdout(proc.stdout, engine_filenames, vet_lines)
    return SuiteCoverageReport(suite=suite_name, elapsed_seconds=elapsed, files=files)


def summarize_totals(files_by_name):
    """Compute aggregate line and branch totals across all FileCoverage entries."""
    exec_lines = sum(fc.executable_lines for fc in files_by_name.values())
    cov_lines = sum(fc.covered_lines for fc in files_by_name.values())
    exec_branches = sum(fc.executable_branches for fc in files_by_name.values())
    taken_branches = sum(fc.taken_branches for fc in files_by_name.values())
    line_pct = (100.0 * cov_lines / exec_lines) if exec_lines else 100.0
    branch_pct = (100.0 * taken_branches / exec_branches) if exec_branches else 100.0
    return exec_lines, cov_lines, line_pct, exec_branches, taken_branches, branch_pct


def format_pct_ratio(covered, total):
    """Format a covered/total pair as 'NN.N% (cov/tot)' or 'N/A (const tables)'."""
    if total == 0:
        return "N/A (const tables)"
    return f"{(100.0 * covered / total):5.1f}% ({covered}/{total})"


def format_suite_report(report, show_uncovered=False):
    """Render an ASCII coverage summary table for a single suite run."""
    lines = []
    preset_label = {
        "deterministic": "ctest -R ^dos_oracle_det_",
        "fw": "ctest --preset fw",
        "soak": "ctest --preset fw-soak",
    }[report.suite]
    lines.append(
        f"=== DOS C Coverage: {report.suite} ({preset_label}, {report.elapsed_seconds:.2f}s) ==="
    )
    header = (
        f"{'Module':<20} {'ROM Unit':<18} {'Lines':<22} "
        f"{'Branches':<22} {'Miss':>5}"
    )
    lines.append(header)
    lines.append("-" * len(header))

    # Sort modules with the most uncovered lines first so gaps stand out at the top.
    ordered = sorted(
        report.files.values(),
        key=lambda fc: (-(fc.executable_lines - fc.covered_lines), fc.filename),
    )
    for fc in ordered:
        missed = fc.executable_lines - fc.covered_lines
        line_col = format_pct_ratio(fc.covered_lines, fc.executable_lines)
        branch_col = (
            "-"
            if fc.executable_lines == 0
            else format_pct_ratio(fc.taken_branches, fc.executable_branches)
        )
        lines.append(
            f"{fc.filename:<20} {fc.asm_unit:<18} {line_col:<22} "
            f"{branch_col:<22} {missed:>5}"
        )
        if show_uncovered and missed > 0:
            lines.append(f"    uncovered: {format_line_ranges(fc.uncovered_lines)}")

    lines.append("-" * len(header))
    exec_l, cov_l, l_pct, exec_b, taken_b, b_pct = summarize_totals(report.files)
    module_label = f"{len(report.files)} modules"
    lines.append(
        f"{'TOTAL':<20} {module_label:<18} "
        f"{f'{l_pct:5.2f}% ({cov_l}/{exec_l})':<22} "
        f"{f'{b_pct:5.2f}% ({taken_b}/{exec_b})':<22} "
        f"{(exec_l - cov_l):>5}"
    )
    return "\n".join(lines)


def format_comparison_report(fw_report, soak_report):
    """Render a side-by-side aggregate and per-file comparison for fw vs. soak."""
    lines = ["=== Independent Suite Comparison (fw vs. fw-soak) ==="]
    header = (
        f"{'Module':<20} {'ROM Unit':<18} "
        f"{'fw Lines':<18} {'fw Br':<10} "
        f"{'soak Lines':<18} {'soak Br':<10}"
    )
    lines.append(header)
    lines.append("-" * len(header))

    for name in sorted(fw_report.files):
        fw_fc = fw_report.files[name]
        soak_fc = soak_report.files[name]
        if fw_fc.executable_lines == 0 and soak_fc.executable_lines == 0:
            lines.append(
                f"{name:<20} {fw_fc.asm_unit:<18} "
                f"{'N/A (const)':<18} {'-':<10} {'N/A (const)':<18} {'-':<10}"
            )
            continue
        fw_l = f"{100.0 * fw_fc.covered_lines / fw_fc.executable_lines:5.1f}% ({fw_fc.covered_lines}/{fw_fc.executable_lines})"
        fw_b = (
            f"{100.0 * fw_fc.taken_branches / fw_fc.executable_branches:5.1f}%"
            if fw_fc.executable_branches
            else "-"
        )
        sk_l = f"{100.0 * soak_fc.covered_lines / soak_fc.executable_lines:5.1f}% ({soak_fc.covered_lines}/{soak_fc.executable_lines})"
        sk_b = (
            f"{100.0 * soak_fc.taken_branches / soak_fc.executable_branches:5.1f}%"
            if soak_fc.executable_branches
            else "-"
        )
        lines.append(
            f"{name:<20} {fw_fc.asm_unit:<18} "
            f"{fw_l:<18} {fw_b:<10} {sk_l:<18} {sk_b:<10}"
        )

    lines.append("-" * len(header))
    fw_el, fw_cl, fw_lp, fw_eb, fw_tb, fw_bp = summarize_totals(fw_report.files)
    sk_el, sk_cl, sk_lp, sk_eb, sk_tb, sk_bp = summarize_totals(soak_report.files)
    module_label = f"{len(fw_report.files)} modules"
    lines.append(
        f"{'TOTAL':<20} {module_label:<18} "
        f"{f'{fw_lp:5.2f}% ({fw_cl}/{fw_el})':<18} {f'{fw_bp:5.2f}%':<10} "
        f"{f'{sk_lp:5.2f}% ({sk_cl}/{sk_el})':<18} {f'{sk_bp:5.2f}%':<10}"
    )
    lines.append(
        f"Wall-clock runtime: fw={fw_report.elapsed_seconds:.2f}s, "
        f"fw-soak={soak_report.elapsed_seconds:.2f}s"
    )
    return "\n".join(lines)


def parse_args(argv=None):
    """Parse CLI options for dos_coverage.py."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--build-dir",
        type=Path,
        default=ROOT / "build" / "coverage",
        help="Isolated CMake coverage build directory (default: build/coverage)",
    )
    parser.add_argument(
        "--suite",
        choices=("deterministic", "fw", "soak", "both"),
        default="both",
        help="Suite(s) to measure with clean .gcda counters (default: both)",
    )
    parser.add_argument(
        "--jobs",
        type=int,
        default=os.cpu_count() or 4,
        help="Parallel job count passed to ctest --parallel",
    )
    parser.add_argument(
        "--show-uncovered",
        action="store_true",
        help="Print exact uncovered line ranges beneath each incomplete module",
    )
    return parser.parse_args(argv)


def main(argv=None):
    """Run requested DOS coverage suites and print formatted tables."""
    args = parse_args(argv)
    build_dir = args.build_dir.resolve()
    engine_filenames = load_dos_engine_filenames()
    vet_lines = load_vet_lines(engine_filenames)

    ensure_coverage_build(build_dir, deterministic_only=args.suite == "deterministic")

    suites = ("fw", "soak") if args.suite == "both" else (args.suite,)
    reports = {}
    for suite_name in suites:
        report = run_suite_and_collect(build_dir, suite_name, args.jobs, engine_filenames, vet_lines)
        reports[suite_name] = report
        print(format_suite_report(report, show_uncovered=args.show_uncovered))
        print()

    if "fw" in reports and "soak" in reports:
        print(format_comparison_report(reports["fw"], reports["soak"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
