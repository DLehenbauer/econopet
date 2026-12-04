#!/usr/bin/env bash
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
#
# Reconstruct drive ROM assembly from pinned cbmsrc sources and original binaries.
# Clone the archived source, verify installed ROMs, and invoke verify.py to
# assemble source adaptations and disassembled controller/embedded payloads.
# Compare generated ROM bytes against the originals. Source checks exclude
# declared checksum placeholders and report uncovered regions. Reconstructed
# binary payloads must match every selected byte.
# Retain generated source, compiled images, reports, and logs under
# .tmp/ai/drive-roms/out. The installed ROMs are read-only inputs.
# Usage: tools/drive-roms/verify.sh [--help]

set -euo pipefail

# Explain the input locations and fixed private workspace.
usage() {
  echo "Usage: $0 [--help]"
  echo "Clone pinned cbmsrc under .tmp/ai/ and verify installed drive ROMs."
  echo 'ROM lookup: ECONOPET_DRIVE_ROMS_DIR, then $ECONOPET_ASSETS_DIR/drive-roms, then /opt/econopet/drive-roms.'
  echo "Reconstruct and verify into .tmp/ai/drive-roms/out (must not exist)."
}

if [[ $# -eq 1 && "${1:-}" == "--help" ]]; then
  usage
  exit 0
fi
if [[ $# -ne 0 ]]; then
  usage >&2
  exit 2
fi

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "${SCRIPT_DIR}/../.." && pwd)"
readonly SCRIPT_DIR ROOT_DIR
readonly MANIFEST="${SCRIPT_DIR}/drive-emulation-roms.json"
readonly SOURCE_DIR="${ROOT_DIR}/.tmp/ai/cbmsrc"
readonly ROM_DIR="${ECONOPET_DRIVE_ROMS_DIR:-${ECONOPET_ASSETS_DIR:-/opt/econopet}/drive-roms}"
readonly OUTPUT_DIR="${ROOT_DIR}/.tmp/ai/drive-roms/out"

# Fail before network or cache changes when prerequisites or the output are unsuitable.
for tool in git python3 acme da65 ca65 ld65; do
  if ! command -v "${tool}" >/dev/null; then
    echo "Missing required tool: ${tool}" >&2
    exit 2
  fi
done
if [[ -e "${OUTPUT_DIR}" || -L "${OUTPUT_DIR}" ]]; then
  echo "Output already exists, preserve or move it before rerunning: ${OUTPUT_DIR}" >&2
  exit 2
fi

# Verify all installed chips before acquiring the source pinned by the same manifest.
SOURCE_SPEC="$(python3 - "${MANIFEST}" "${ROM_DIR}" <<'PY'
import json
from pathlib import Path
import sys

manifest_path = Path(sys.argv[1])
sys.path.insert(0, str(manifest_path.parent))
from drive_rom_verify import read_rom_chip

manifest = json.loads(manifest_path.read_text(encoding="ascii"))
try:
    for rom in manifest["drive_roms"]:
        read_rom_chip(Path(sys.argv[2]), rom)
        print(f"Verified {rom['part']}.bin", file=sys.stderr)
except OSError as error:
    raise SystemExit(
        f"Cannot read ROM fixture {error.filename}: {error.strerror}. "
        "Provision the drive ROM chips or set ECONOPET_DRIVE_ROMS_DIR."
    ) from error
except ValueError as error:
    raise SystemExit(str(error)) from error

source = manifest["source"]
print(source["repository"], source["commit"], sep="\t")
PY
)"
IFS=$'\t' read -r SOURCE_URL SOURCE_COMMIT <<< "${SOURCE_SPEC}"
readonly SOURCE_URL SOURCE_COMMIT

# Never reset or overwrite an existing source checkout.
if [[ -e "${SOURCE_DIR}" || -L "${SOURCE_DIR}" ]]; then
  if [[ ! -e "${SOURCE_DIR}/.git" ]]; then
    echo "Existing source directory is not a Git checkout: ${SOURCE_DIR}" >&2
    exit 2
  fi
  existing_origin="$(git -C "${SOURCE_DIR}" remote get-url origin)"
  existing_commit="$(git -C "${SOURCE_DIR}" rev-parse HEAD)"
  existing_status="$(git -C "${SOURCE_DIR}" status --porcelain --untracked-files=all)"
  if [[ "${existing_origin}" != "${SOURCE_URL}" ]] \
      || [[ "${existing_commit}" != "${SOURCE_COMMIT}" ]] \
      || [[ -n "${existing_status}" ]]; then
    echo "Existing cbmsrc must be clean and match the pinned origin/commit: ${SOURCE_DIR}" >&2
    exit 2
  fi
else
  mkdir -p -- "$(dirname -- "${SOURCE_DIR}")"
  GIT_TERMINAL_PROMPT=0 git clone --filter=blob:none --no-checkout "${SOURCE_URL}" "${SOURCE_DIR}"
  git -C "${SOURCE_DIR}" sparse-checkout set DOS_4040 DOS_8250 CONTROLLER_8250
  git -C "${SOURCE_DIR}" checkout --detach "${SOURCE_COMMIT}"
fi

# Reconstruct both source mappings and all selected payloads, then compare bytes.
python3 "${SCRIPT_DIR}/verify.py" \
  --source-root "${SOURCE_DIR}" \
  --rom-dir "${ROM_DIR}" \
  --manifest "${MANIFEST}" \
  --output-dir "${OUTPUT_DIR}"
