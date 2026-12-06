#!/usr/bin/env bash
# run_macos.sh — desktop launcher helper (macOS/Linux). Bring your own ROM + BIOS.
# Usage:
#   ./run_macos.sh /path/to/game.wsc /path/to/bios.rom [extra wsc_desktop args...]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
BIN="$ROOT/port/build/platforms/desktop/wsc_desktop"
if [[ $# -lt 2 ]]; then
  echo "usage: $0 /path/to/game.wsc /path/to/bios.rom [wsc_desktop args...]" >&2
  exit 2
fi
ROM=$1; BIOS=$2; shift 2
if [[ ! -x "$BIN" ]]; then
  echo "missing binary: $BIN" >&2
  echo "build first: cmake -S port -B port/build -DCMAKE_BUILD_TYPE=Release && cmake --build port/build -j" >&2
  exit 1
fi
exec env WSC_BIOS="$BIOS" "$BIN" "$ROM" --sram "${ROM%.*}.sav" "$@"
