#!/usr/bin/env bash
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
#
# Build and validate the Typst PDF and responsive HTML manual atomically.
# Usage: ./docs/manual.new/scripts/build.sh [entry.typ]

set -euo pipefail

SCRIPT_DIR="$(readlink -f "$(dirname "$0")")"
PROJECT_DIR="$(readlink -f "$SCRIPT_DIR/..")"
DIST_DIR="$PROJECT_DIR/dist"
STAGE_DIR="$(mktemp -d "$PROJECT_DIR/.dist.tmp.XXXXXX")"
SITE_DIR="$STAGE_DIR/site"
MAIN="${1:-$PROJECT_DIR/main.typ}"

# Remove temporary staging output on exit and restore the previous dist/ backup
# if the final swap fails after moving dist/ aside.
BACKUP_DIR=""
cleanup() {
    rm -rf "$STAGE_DIR"
    if [ -n "$BACKUP_DIR" ] && [ -e "$BACKUP_DIR" ] && [ ! -e "$DIST_DIR" ]; then
        mv "$BACKUP_DIR" "$DIST_DIR"
    fi
}
trap cleanup EXIT

mkdir -p "$SITE_DIR/downloads"

# Compile the stable paged target first so PDF regressions fail independently.
typst compile \
    --root "$PROJECT_DIR" \
    --font-path "$PROJECT_DIR/assets/fonts" \
    "$MAIN" \
    "$STAGE_DIR/manual.pdf"

# Compile the experimental multi-page target and its static CSS/font assets.
typst compile \
    --root "$PROJECT_DIR" \
    --font-path "$PROJECT_DIR/assets/fonts" \
    --features html,bundle \
    --format bundle \
    "$MAIN" \
    "$SITE_DIR"

# Make the PDF and static image assets (including subdirectories) available to HTML.
cp "$STAGE_DIR/manual.pdf" "$SITE_DIR/downloads/manual.pdf"
if [ -d "$PROJECT_DIR/assets/images" ]; then
    (
        cd "$PROJECT_DIR/assets/images"
        find . -type f ! -name '.gitkeep' -print0 | while IFS= read -r -d '' rel; do
            dest="$SITE_DIR/assets/images/${rel#./}"
            mkdir -p "$(dirname "$dest")"
            cp "$rel" "$dest"
        done
    )
fi

# Verify primary staged outputs exist and are non-empty before replacing dist/.
test -s "$STAGE_DIR/manual.pdf"
test -s "$SITE_DIR/index.html"
test -s "$SITE_DIR/assets/manual.css"

# Check local HTML links, images, and internal anchors offline with lychee.
lychee --offline --include-fragments --root-dir "$SITE_DIR" "$SITE_DIR"

# Atomically swap staged build into dist/ once compilation and validation succeed.
if [ -e "$DIST_DIR" ]; then
    BACKUP_DIR="$PROJECT_DIR/.dist.old.$$"
    mv "$DIST_DIR" "$BACKUP_DIR"
fi
mv "$STAGE_DIR" "$DIST_DIR"
if [ -n "$BACKUP_DIR" ]; then
    rm -rf "$BACKUP_DIR"
    BACKUP_DIR=""
fi

printf 'Manual built in %s\n' "$DIST_DIR"
