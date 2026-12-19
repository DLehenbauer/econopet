#!/usr/bin/env bash
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
#
# Build and validate the Typst PDF and responsive HTML manuals atomically.
# Usage: ./docs/manual/scripts/build.sh

set -euo pipefail

if (( $# != 0 )); then
    echo "Usage: $0" >&2
    exit 2
fi

SCRIPT_DIR="$(readlink -f "$(dirname "$0")")"
PROJECT_DIR="$(readlink -f "$SCRIPT_DIR/..")"
DIST_DIR="$PROJECT_DIR/dist"
STAGE_DIR="$(mktemp -d "$PROJECT_DIR/.dist.tmp.XXXXXX")"
SITE_DIR="$STAGE_DIR/site"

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

# Keep the repository disclaimer synchronized with the shared manual source.
uv run --no-project python -m unittest discover -s "$SCRIPT_DIR" -p 'test_*.py'
uv run --no-project python "$SCRIPT_DIR/disclaimer.py" --check

# Build one manual's PDF and HTML bundle and stage its downloadable assets.
build_manual() {
    local entry="$1"
    local pdf_dir="$2"
    local pdf_filename="$3"
    local site_dir="$4"
    local pdf_path="$pdf_dir/$pdf_filename"

    mkdir -p "$site_dir/downloads"

    # Compile the stable paged target first so PDF regressions fail independently.
    typst compile \
        --root "$PROJECT_DIR" \
        --font-path "$PROJECT_DIR/assets/fonts" \
        "$entry" \
        "$pdf_path"

    # Compile the experimental HTML target and its static CSS/font assets.
    typst compile \
        --root "$PROJECT_DIR" \
        --font-path "$PROJECT_DIR/assets/fonts" \
        --features html,bundle \
        --format bundle \
        "$entry" \
        "$site_dir"

    cp "$pdf_path" "$site_dir/downloads/$pdf_filename"
    if [ -d "$PROJECT_DIR/assets/images" ]; then
        (
            cd "$PROJECT_DIR/assets/images"
            find . -type f ! -name '.gitkeep' -print0 | \
            while IFS= read -r -d '' rel; do
                dest="$site_dir/assets/images/${rel#./}"
                mkdir -p "$(dirname "$dest")"
                cp "$rel" "$dest"
            done
        )
    fi

    test -s "$pdf_path"
    test -s "$site_dir/index.html"
    test -s "$site_dir/assets/manual.css"
}

build_manual \
    "$PROJECT_DIR/user-guide/main.typ" \
    "$STAGE_DIR" \
    "econopet-user-guide.pdf" \
    "$SITE_DIR/user-guide"

build_manual \
    "$PROJECT_DIR/assembly-guide/main.typ" \
    "$STAGE_DIR" \
    "econopet-assembly-guide.pdf" \
    "$SITE_DIR/assembly-guide"

# Add the manual selector at the site root.
cp "$PROJECT_DIR/index.html" "$SITE_DIR/index.html"
test -s "$SITE_DIR/index.html"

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

printf 'Manuals built in %s\n' "$DIST_DIR"
