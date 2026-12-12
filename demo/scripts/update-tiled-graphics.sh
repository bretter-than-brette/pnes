#!/usr/bin/env bash
# Regenerate the Tiled metatile tileset (demo/tiled/tilesheets/metatiles.png/.tsx).
# Reads from a debug build (NES pass-1 ELF or linux debug), so build one first.
# Needs Pillow. Extra options pass through to the script (see --help).
#   demo/scripts/update-tiled-graphics.sh [options]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PY="$(command -v python3 || command -v python)"
exec "$PY" "${ROOT}/demo/tiled/metatiles_to_tileset.py" "$@"
