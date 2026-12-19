#!/usr/bin/env bash
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
#
# Build the static site and publish the Typst manuals with legacy redirects.
# Usage: npm --prefix site run build

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
MANUAL_DIR="$ROOT_DIR/docs/manual"
DIST_DIR="$SCRIPT_DIR/dist"
STAGE_DIR="$(mktemp -d "$SCRIPT_DIR/.dist.tmp.XXXXXX")"
BACKUP_DIR=""

# Restore the previous site if the staged output cannot be published.
cleanup() {
    rm -rf -- "$STAGE_DIR"
    if [[ -n "$BACKUP_DIR" && -e "$BACKUP_DIR" && ! -e "$DIST_DIR" ]]; then
        mv -- "$BACKUP_DIR" "$DIST_DIR"
    fi
}
trap cleanup EXIT

# Preserve legacy URLs without retaining the old MkDocs site or its sources.
redirect() {
    local path="$1" target="$2"
    mkdir -p -- "$STAGE_DIR/$path"
    cat > "$STAGE_DIR/$path/index.html" <<EOF
<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta http-equiv="refresh" content="0; url=$target">
  <link rel="canonical" href="$target">
  <title>Redirecting to the EconoPET Assembly Guide</title>
</head>
<body><a href="$target">Continue to the EconoPET Assembly Guide</a></body>
</html>
EOF
}

# Keep the existing static user manual and its links unchanged.
cp -R -- "$SCRIPT_DIR/static/." "$STAGE_DIR/"
mkdir -p -- "$STAGE_DIR/downloads"
for name in econopet-rev-b-jlcpcb-gerber.zip econopet-rev-b-jlcpcb-bom.csv \
    econopet-rev-b-jlcpcb-cpl.csv econopet-rev-b-mouser-bom.csv; do
    cp -- "$ROOT_DIR/hw/rev-b/mainboard/kicad/production/$name" "$STAGE_DIR/downloads/"
done

# Publish the assembly guide and retain the user-guide cross-links used by it.
"$MANUAL_DIR/scripts/build.sh"
cp -R -- "$MANUAL_DIR/dist/site/assembly-guide" "$STAGE_DIR/assembly-guide"
cp -R -- "$MANUAL_DIR/dist/site/user-guide" "$STAGE_DIR/user-guide"

# Route old and alternate assembly-guide URLs to the published guide.
redirect manual ../assembly-guide/
redirect manual/assembly-guide ../../assembly-guide/
redirect manual/build-an-econopet ../../assembly-guide/
redirect manual/build-an-econopet/ordering-pcbs-from-jlcpcb ../../../assembly-guide/#ch-1-jlcpcb
redirect manual/build-an-econopet/ordering-parts-from-mouser ../../../assembly-guide/#ch-1-mouser
redirect manual/build-an-econopet/assembling-the-board ../../../assembly-guide/#ch-1-assembly
redirect manual/build-an-econopet/installing-the-firmware ../../../assembly-guide/#ch-1-firmware

# Replace the previous site only after all inputs and redirects are ready.
if [[ -e "$DIST_DIR" ]]; then
    BACKUP_DIR="$SCRIPT_DIR/.dist.old.$$"
    mv -- "$DIST_DIR" "$BACKUP_DIR"
fi
mv -- "$STAGE_DIR" "$DIST_DIR"
if [[ -n "$BACKUP_DIR" ]]; then
    rm -rf -- "$BACKUP_DIR"
    BACKUP_DIR=""
fi

printf 'Site built in %s\n' "$DIST_DIR"
