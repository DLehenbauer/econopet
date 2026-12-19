#!/usr/bin/env bash
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
#
# Download and run the KiCad assembly drawing tool for the rev-b mainboard.
# Usage: tools/assembly-drawing/run.sh [--help] [--download-only] [BOARD] [-o DIR] [--title TEXT] [--paper A4|A3|A2]

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
CACHE_DIR="$SCRIPT_DIR/.cache"
DRAWER="$CACHE_DIR/kicad_assembly_drawing.py"
LICENSE="$CACHE_DIR/LICENSE"
BOARD="$ROOT_DIR/hw/rev-b/mainboard/kicad/Mainboard.kicad_pcb"
OUTPUT="$SCRIPT_DIR/drawings"
UPSTREAM="https://raw.githubusercontent.com/cmolson/co2/0ae6375787fc4dcd41c4090f68e08bf9d61460c8/tools/kicad-assembly-drawing"
DRAWER_HASH=c0877838053c26013a85007d5b62fa215b6691be2d971cac4bc4cbb5a8e6eb05
TEMP_FILE=""

# Show the repository defaults and upstream options without requiring KiCad.
usage() {
    echo "Usage: $0 [--help] [--download-only] [BOARD] [-o DIR] [--title TEXT] [--paper A4|A3|A2]"
    echo "Default board: hw/rev-b/mainboard/kicad/Mainboard.kicad_pcb"
    echo "Default output: tools/assembly-drawing/drawings/ (Mainboard-assembly-{top,bottom}.svg)"
    echo "Default title: the board's title block (or file name)."
    echo "Default paper: A3. Wide boards use landscape. Other choices: A4, A2."
    echo "Use --download-only to cache the upstream script and license without KiCad."
    echo "Set KICAD_PYTHON to the Python executable that provides KiCad's pcbnew module."
}

# Compare cached downloads against the pinned source without needing Python or pip.
valid_hash() {
    local path="$1" expected="$2" actual
    [[ -f "$path" ]] || return 1
    if command -v sha256sum >/dev/null 2>&1; then
        actual="$(sha256sum -- "$path")"
    elif command -v shasum >/dev/null 2>&1; then
        actual="$(shasum -a 256 -- "$path")"
    else
        echo "Missing SHA-256 tool: install sha256sum or shasum." >&2
        return 2
    fi
    [[ "${actual%% *}" == "$expected" ]]
}

# Download to a temporary file so an interrupted or invalid download cannot poison the cache.
download() {
    local name="$1" expected="${2:-}" destination="$CACHE_DIR/$1"
    if [[ -z "$expected" ]]; then
        [[ -f "$destination" ]] && return
    elif valid_hash "$destination" "$expected"; then
        return
    else
        local status=$?
        if [[ $status -ne 1 ]]; then return "$status"; fi
        if [[ -e "$destination" ]]; then
            echo "Replacing invalid cached download: $destination" >&2
        fi
    fi
    if ! command -v curl >/dev/null 2>&1; then
        echo "Missing required tool: curl" >&2
        return 2
    fi
    TEMP_FILE="$(mktemp "$CACHE_DIR/.download.XXXXXX")"
    curl --fail --location --silent --show-error --retry 2 "$UPSTREAM/$name" -o "$TEMP_FILE"
    if [[ -n "$expected" ]] && ! valid_hash "$TEMP_FILE" "$expected"; then
        echo "SHA-256 mismatch for $name (pinned upstream source)." >&2
        return 1
    fi
    mv -f -- "$TEMP_FILE" "$destination"
    TEMP_FILE=""
}

# Locate KiCad's Python, not a generic virtual environment that lacks pcbnew.
find_python() {
    local candidate
    if [[ -n "${KICAD_PYTHON:-}" ]]; then
        if ! command -v "$KICAD_PYTHON" >/dev/null 2>&1; then
            echo "KICAD_PYTHON is not executable: $KICAD_PYTHON" >&2
            return 1
        fi
        if ! "$KICAD_PYTHON" -c 'import pcbnew' >/dev/null 2>&1; then
            echo "KICAD_PYTHON does not provide KiCad's pcbnew module: $KICAD_PYTHON" >&2
            return 1
        fi
        printf '%s\n' "$KICAD_PYTHON"
        return
    fi
    if command -v uv >/dev/null 2>&1; then
        candidate="$(uv python find --no-python-downloads 2>/dev/null)" || candidate=""
        if [[ -n "$candidate" ]] && "$candidate" -c 'import pcbnew' >/dev/null 2>&1; then
            printf '%s\n' "$candidate"
            return
        fi
    fi
    for candidate in python3 /usr/bin/python3 \
        /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3; do
        if command -v "$candidate" >/dev/null 2>&1 && "$candidate" -c 'import pcbnew' >/dev/null 2>&1; then
            printf '%s\n' "$candidate"
            return
        fi
    done
    echo "KiCad's pcbnew Python module was not found. Install KiCad or set KICAD_PYTHON to its Python executable." >&2
    return 1
}

if [[ $# -eq 1 && ( "$1" == "--help" || "$1" == "-h" ) ]]; then
    usage
    exit 0
fi

board="" output="" download_only=false
args=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --download-only)
            download_only=true
            shift
            ;;
        -o|--out|--title|--paper)
            if [[ $# -lt 2 || "$2" == -* ]]; then
                echo "Missing value for $1" >&2
                exit 2
            fi
            case "$1" in
                -o|--out) output=true ;;
            esac
            args+=("$1" "$2")
            shift 2
            ;;
        --out=*|--title=*|--paper=*)
            case "$1" in
                --out=*) output=true ;;
            esac
            args+=("$1")
            shift
            ;;
        --)
            shift
            if [[ $# -gt 0 && -z "$board" ]]; then board="$1"; shift; fi
            if [[ $# -gt 0 ]]; then
                echo "Unexpected arguments: $*" >&2
                exit 2
            fi
            ;;
        -*)
            args+=("$1")
            shift
            ;;
        *)
            if [[ -n "$board" ]]; then
                echo "Unexpected board argument: $1" >&2
                exit 2
            fi
            board="$1"
            shift
            ;;
    esac
done

if [[ "$download_only" == true && ( -n "$board" || ${#args[@]} -gt 0 ) ]]; then
    echo "--download-only does not accept board or drawing options." >&2
    exit 2
fi

trap 'if [[ -n "$TEMP_FILE" ]]; then rm -f -- "$TEMP_FILE"; fi' EXIT
mkdir -p -- "$CACHE_DIR"
download kicad_assembly_drawing.py "$DRAWER_HASH"
download LICENSE
if [[ "$download_only" == true ]]; then
    printf 'Cached %s and %s\n' "$DRAWER" "$LICENSE"
    exit 0
fi

python="$(find_python)"
if [[ -z "$board" ]]; then board="$BOARD"; fi
if [[ -z "$output" ]]; then args+=(-o "$OUTPUT"); fi
exec "$python" "$DRAWER" "$board" "${args[@]}"
