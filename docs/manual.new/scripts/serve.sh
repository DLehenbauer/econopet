#!/usr/bin/env bash
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
#
# Serve the generated HTML manual locally with Caddy.
# Usage: ./docs/manual.new/scripts/serve.sh [PORT]
#   PORT: TCP port to listen on (default: 8080).

set -euo pipefail

SCRIPT_DIR="$(readlink -f "$(dirname "$0")")"
PROJECT_DIR="$(readlink -f "$SCRIPT_DIR/..")"
SITE_DIR="$PROJECT_DIR/dist/site"
PORT="${1:-8080}"

if [[ ! -f "$SITE_DIR/user-guide/index.html" ||
      ! -f "$SITE_DIR/assembly-guide/index.html" ]]; then
    "$SCRIPT_DIR/build.sh"
fi

printf 'Serving %s at http://localhost:%s\n' "$SITE_DIR" "$PORT"
exec caddy file-server --root "$SITE_DIR" --listen ":$PORT"
