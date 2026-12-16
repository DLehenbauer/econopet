# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

"""Generate a Mouser BOM and matching header cutting guide from a KiCad export."""

import argparse
from collections import Counter, defaultdict
import csv
from dataclasses import dataclass
from functools import cache
import io
import os
from pathlib import Path
import re
import shutil
import tempfile


@dataclass(frozen=True)
class HeaderStock:
    """A compatible purchasable strip, priced in integer cents."""

    part: str
    rows: int
    positions: int
    price: int


@dataclass(frozen=True)
class HeaderPiece:
    """One intact connector segment assigned to a schematic reference."""

    reference: str
    value: str
    rows: int
    positions: int


@dataclass(frozen=True)
class CutStrip:
    """One purchased strip and the connector segments cut from it."""

    stock: HeaderStock
    pieces: tuple[HeaderPiece, ...]


# Mouser export prices from 2026-12-07, without quantity discounts or tariffs.
# All have gold contacts, 5.84 mm mating posts, and 3.05 mm tails.
HEADER_STOCK = (
    HeaderStock("649-68001-203HLF", 1, 3, 24),
    HeaderStock("649-1012937892001BLF", 1, 20, 44),
    HeaderStock("649-1012938192401BLF", 2, 12, 40),
    HeaderStock("649-1012938195001BLF", 2, 25, 104),
)
HEADER_SOURCE_ROWS = {
    "649-1012937891002BLF": 1,
    "649-1012938195002BLF": 2,
    **{stock.part: stock.rows for stock in HEADER_STOCK},
}
HEADER_FOOTPRINT = re.compile(
    r"(?:Connector_PinHeader_2\.54mm|EconoPET):"
    r"PinHeader_([12])x(\d+)_P2\.54mm_Vertical(?:_or_SolderJumper)?"
)


def cutting_patterns(lengths, demand, capacity, prefix=()):
    """Enumerate whole-segment combinations that fit one stock strip."""
    if not lengths:
        if any(prefix):
            yield prefix
        return
    for count in range(min(demand[0], capacity // lengths[0]) + 1):
        yield from cutting_patterns(
            lengths[1:], demand[1:], capacity - count * lengths[0], prefix + (count,)
        )


def plan_headers(pieces, stock=HEADER_STOCK):
    """Minimize fixed-price cost, then waste and strip count, without joining pieces."""
    plan = []
    for rows in sorted({piece.rows for piece in pieces}):
        by_length = defaultdict(list)
        for piece in pieces:
            if piece.rows == rows:
                by_length[piece.positions].append(piece)
        lengths = tuple(sorted(by_length))
        demand = tuple(len(by_length[length]) for length in lengths)
        available = [item for item in stock if item.rows == rows]
        if not available or max(lengths) > max(item.positions for item in available):
            raise ValueError(f"No stock strip can supply a {rows}x{max(lengths)} header")

        # Restrict each step to patterns containing the longest outstanding piece.
        patterns = [
            (item, pattern)
            for item in available
            for pattern in cutting_patterns(lengths, demand, item.positions)
        ]
        containing = [
            [index for index, (_, pattern) in enumerate(patterns) if pattern[position]]
            for position in range(len(lengths))
        ]

        @cache
        def solve(remaining):
            """Return the optimal cost/capacity/count and first pattern for this demand."""
            if not any(remaining):
                return (0, 0, 0, -1)
            longest = max(index for index, count in enumerate(remaining) if count)
            best = None
            for index in containing[longest]:
                item, pattern = patterns[index]
                if any(cut > needed for cut, needed in zip(pattern, remaining)):
                    continue
                rest = tuple(needed - cut for cut, needed in zip(pattern, remaining))
                cost, capacity, count, _ = solve(rest)
                candidate = (
                    cost + item.price, capacity + item.positions, count + 1, index
                )
                if best is None or candidate < best:
                    best = candidate
            if best is None:
                raise ValueError(f"No cutting pattern can satisfy {remaining}")
            return best

        # Reconstruct actual reference assignments from the same optimal plan.
        remaining = demand
        offsets = Counter()
        while any(remaining):
            _, _, _, index = solve(remaining)
            item, pattern = patterns[index]
            assigned = []
            for length, count in zip(lengths, pattern):
                start = offsets[length]
                assigned.extend(by_length[length][start:start + count])
                offsets[length] += count
            plan.append(CutStrip(item, tuple(assigned)))
            remaining = tuple(needed - cut for cut, needed in zip(pattern, remaining))
        solve.cache_clear()
    return plan


def strip_diagram(strip):
    """Render cut boundaries, destination labels, lengths, and every physical pin."""
    labels = [piece.reference for piece in strip.pieces]
    values = [piece.value for piece in strip.pieces]
    lengths = [piece.positions for piece in strip.pieces]
    unused = strip.stock.positions - sum(lengths)
    if unused:
        labels.append("Unused")
        values.append("Keep as spare")
        lengths.append(unused)
    sizes = [f"{strip.stock.rows}x{length}" for length in lengths]
    pins = [" ".join(["O"] * length) for length in lengths]
    widths = [
        max(len(label), len(value), len(size), len(pin)) + 2
        for label, value, size, pin in zip(labels, values, sizes, pins)
    ]

    # Place both cut markers over the separator between adjacent segments.
    markers = [" "] * (sum(widths) + len(widths) + 1)
    arrows = markers.copy()
    boundary = 0
    for width in widths[:-1]:
        boundary += width + 1
        markers[boundary - 1:boundary + 2] = "cut"
        arrows[boundary] = "v"

    def line(cells, fill=" "):
        """Align one diagram row to the shared segment boundaries."""
        return "|" + "|".join(
            cell.center(width, fill) for cell, width in zip(cells, widths)
        ) + "|"

    return "\n".join([
        "".join(markers).rstrip(),
        "".join(arrows).rstrip(),
        line(labels),
        line(values),
        line(sizes, "-"),
        *[line(pins) for _ in range(strip.stock.rows)],
    ]).lstrip("\n")


def cutting_guide(plan):
    """Render only the strip labels and cutting diagrams."""
    lines = ["# Header cutting guide", ""]
    if not plan:
        lines.extend(["No approved standard headers require cutting.", ""])
    for number, strip in enumerate(plan, 1):
        lines.extend([
            f"## Strip {number}: {strip.stock.part} ({strip.stock.rows}x{strip.stock.positions})",
            "", "```txt", strip_diagram(strip), "```", "",
        ])
    return "\n".join(lines)


def read_kicad_export(source_path):
    """Collect ordinary purchases and header segments from a one-board KiCad export."""
    with source_path.open(newline="", encoding="utf-8-sig") as csv_file:
        reader = csv.DictReader(csv_file)
        required_fields = {"MOUSER", "Qty", "DNP", "Reference", "Value", "Footprint"}
        if not required_fields.issubset(reader.fieldnames or []):
            raise ValueError(f"{source_path.name} is missing a required column")
        rows = list(reader)

    # A component can require multiple purchases, such as an IC and its socket.
    quantities = {}
    pieces = []
    destinations = set()
    skipped = 0
    for row in rows:
        part_numbers = [
            part.strip() for part in (row["MOUSER"] or "").split(",") if part.strip()
        ]
        if not part_numbers or (row["DNP"] or "").strip():
            skipped += 1
            continue
        quantity = int(row["Qty"])
        if quantity <= 0:
            raise ValueError(f"Quantity must be positive for {', '.join(part_numbers)}")
        for part in part_numbers:
            if part in HEADER_SOURCE_ROWS:
                footprint = row.get("Footprint") or ""
                match = HEADER_FOOTPRINT.fullmatch(footprint)
                if not match or int(match[1]) != HEADER_SOURCE_ROWS[part]:
                    raise ValueError(f"Unsupported header footprint for {part}: {footprint}")
                positions = int(match[2])
                if positions <= 0:
                    raise ValueError(f"Header positions must be positive: {footprint}")
                references = [
                    ref.strip() for ref in (row.get("Reference") or "").split(",")
                    if ref.strip()
                ]
                if len(references) != quantity:
                    raise ValueError(f"Reference count does not match Qty for {part}")
                for reference in references:
                    if reference in destinations:
                        raise ValueError(f"Duplicate header destination: {reference}")
                    destinations.add(reference)
                    pieces.append(HeaderPiece(
                        reference, row.get("Value") or "", int(match[1]), positions,
                    ))
            else:
                quantities[part] = quantities.get(part, 0) + quantity
    return quantities, pieces, skipped


def format_mouser_bom(quantities):
    """Render the Mouser import columns without pricing and product metadata."""
    output_fields = ["Mouser Part Number", "Quantity 1"]
    with io.StringIO(newline="") as csv_file:
        writer = csv.DictWriter(
            csv_file,
            fieldnames=output_fields,
            lineterminator="\n",
        )
        writer.writeheader()
        writer.writerows(
            {"Mouser Part Number": part, "Quantity 1": quantity}
            for part, quantity in quantities.items()
        )
        return csv_file.getvalue().encode("utf-8-sig")


def publish_outputs(output_path, bom, guide_path, guide):
    """Stage both outputs and restore prior files if publication fails."""
    temporary_paths = set()

    def temporary_file(path, suffix):
        """Create a unique file alongside its destination for same-filesystem replacement."""
        with tempfile.NamedTemporaryFile(
            dir=path.parent, prefix=f".{path.name}.", suffix=suffix, delete=False
        ) as file:
            temporary = Path(file.name)
            temporary_paths.add(temporary)
        return temporary

    try:
        # Stage both outputs and save the BOM before publishing either file.
        staged_bom = temporary_file(output_path, ".tmp")
        staged_bom.write_bytes(bom)
        staged_guide = temporary_file(guide_path, ".tmp")
        staged_guide.write_bytes(guide)
        try:
            output_path.stat()
        except FileNotFoundError:
            backup = None
        else:
            backup = temporary_file(output_path, ".bak")
            shutil.copyfile(output_path, backup)

        # A failed guide replacement leaves the old guide in place, so restore the BOM.
        staged_bom.replace(output_path)
        try:
            staged_guide.replace(guide_path)
        except OSError as error:
            try:
                if backup is None:
                    output_path.unlink()
                else:
                    backup.replace(output_path)
            except OSError as rollback_error:
                if backup is not None:
                    temporary_paths.remove(backup)
                    recovery = f"Previous contents remain at {backup}"
                else:
                    recovery = f"Could not remove new file {output_path}"
                raise RuntimeError(
                    f"Output publication failed: {error}. "
                    f"Could not restore {output_path}: {rollback_error}. {recovery}"
                ) from error
            raise
    finally:
        for path in temporary_paths:
            path.unlink(missing_ok=True)


def prepare_bom(source_path, output_path, guide_path):
    """Write one-board purchases and their matching guide, preserving the input."""
    if len({path.resolve() for path in (source_path, output_path, guide_path)}) != 3:
        raise ValueError("Input, BOM, and cutting guide paths must be different")

    # Derive purchases and diagrams from one plan before touching either output.
    quantities, pieces, skipped = read_kicad_export(source_path)
    plan = plan_headers(pieces)
    for strip in plan:
        quantities[strip.stock.part] = quantities.get(strip.stock.part, 0) + 1
    bom = format_mouser_bom(quantities)
    guide = cutting_guide(plan).replace("\n", os.linesep).encode("utf-8")
    publish_outputs(output_path, bom, guide_path, guide)

    print(f"Removed {skipped} BOM rows")
    print(f"Wrote {len(quantities)} part rows to {output_path.name}")
    print(f"Wrote {len(plan)} strip diagrams to {guide_path.name}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    directory = Path(__file__).parent
    prepare_bom(
        directory / "econopet-rev-b-mouser-bom.csv",
        directory / "mouser_bom.csv",
        directory / "mouser_cutting_guide.md",
    )
