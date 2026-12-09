#!/usr/bin/env bash
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
#
# Build the Typst PDF and responsive HTML manual.
# Usage: ./docs/manual.new/scripts/build.sh

set -euo pipefail

SCRIPT_DIR="$(readlink -f "$(dirname "$0")")"
PROJECT_DIR="$(readlink -f "$SCRIPT_DIR/..")"
DIST_DIR="$PROJECT_DIR/dist"
SITE_DIR="$DIST_DIR/site"
MAIN="$PROJECT_DIR/main.typ"

rm -rf "$DIST_DIR"
mkdir -p "$SITE_DIR/downloads"

# Compile the stable paged target first so PDF regressions fail independently.
typst compile \
    --root "$PROJECT_DIR" \
    --font-path "$PROJECT_DIR/assets/fonts" \
    "$MAIN" \
    "$DIST_DIR/manual.pdf"

# Compile the experimental multi-page target and its static CSS asset.
typst compile \
    --root "$PROJECT_DIR" \
    --font-path "$PROJECT_DIR/assets/fonts" \
    --features html,bundle \
    --format bundle \
    "$MAIN" \
    "$SITE_DIR"

# Make the PDF and static image assets available from the generated HTML site.
cp "$DIST_DIR/manual.pdf" "$SITE_DIR/downloads/manual.pdf"
mkdir -p "$SITE_DIR/assets/images"
find "$PROJECT_DIR/assets/images" -maxdepth 1 -type f ! -name '.gitkeep' -exec cp {} "$SITE_DIR/assets/images/" \;

printf 'Manual built in %s\n' "$DIST_DIR"
