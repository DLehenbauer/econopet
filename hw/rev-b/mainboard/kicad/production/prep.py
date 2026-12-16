# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

import csv
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile


def read_csv(path):
    with path.open(newline="", encoding="utf-8-sig") as csv_file:
        reader = csv.DictReader(csv_file)
        if reader.fieldnames is None:
            raise ValueError(f"{path.name} has no header")
        return reader.fieldnames, list(reader)


def write_csv(path, fieldnames, rows):
    with path.open("w", newline="", encoding="utf-8-sig") as csv_file:
        writer = csv.DictWriter(csv_file, fieldnames=fieldnames, lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def include_disclaimer(directory):
    """Add the project disclaimer to the generated Gerber archive."""
    disclaimer_path = directory.parents[4] / "DISCLAIMER.txt"
    gerber_path = directory / "econopet-rev-b-jlcpcb-gerber.zip"
    if not disclaimer_path.is_file():
        raise FileNotFoundError(f"Missing disclaimer: {disclaimer_path}")
    if not gerber_path.is_file():
        raise FileNotFoundError(f"Missing Gerber archive: {gerber_path}")
    with ZipFile(gerber_path, "a", compression=ZIP_DEFLATED) as archive:
        disclaimer = disclaimer_path.read_bytes()
        if "DISCLAIMER.txt" not in archive.namelist():
            archive.writestr("DISCLAIMER.txt", disclaimer)
        elif archive.read("DISCLAIMER.txt") != disclaimer:
            raise ValueError("Gerber archive contains a stale DISCLAIMER.txt")


directory = Path(__file__).parent
bom_path = directory / "econopet-rev-b-jlcpcb-bom.csv"
positions_path = directory / "econopet-rev-b-jlcpcb-cpl.csv"

# Replace previous outputs with the newly generated fabrication files.
(directory / "gerber_bom.csv").replace(bom_path)
(directory / "gerber_positions.csv").replace(positions_path)

bom_fields, bom_rows = read_csv(bom_path)
position_fields, position_rows = read_csv(positions_path)
if "LCSC Part #" not in bom_fields or "Designator" not in bom_fields:
    raise ValueError(f"{bom_path.name} is missing a required column")
if "Designator" not in position_fields:
    raise ValueError(f"{positions_path.name} is missing a required column")

filtered_bom = [row for row in bom_rows if row["LCSC Part #"].strip()]
bom_designators = {
    designator.strip()
    for row in filtered_bom
    for designator in row["Designator"].split(",")
}
filtered_positions = [
    row for row in position_rows if row["Designator"].strip() in bom_designators
]

write_csv(bom_path, bom_fields, filtered_bom)
write_csv(positions_path, position_fields, filtered_positions)
include_disclaimer(directory)
print(f"Removed {len(bom_rows) - len(filtered_bom)} BOM rows")
print(f"Removed {len(position_rows) - len(filtered_positions)} position rows")