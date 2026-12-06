#!/usr/bin/env bash
# miss → relift → rebuild convergence loop (relative paths; no machine home paths)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PORT="$ROOT/port"
ROM=${ROM:?set ROM=/path/to/game.wsc}
BIOS=${BIOS:?set BIOS=/path/to/bios.rom}
BIN="$PORT/build/platforms/desktop/wsc_desktop"
RUNDIR="$ROOT/rundir"
FRAMES="${FRAMES:-1350}"
MAX="${MAX:-40}"
ML="$RUNDIR/recomp_miss.log"
mkdir -p "$RUNDIR"
cd "$PORT"
for i in $(seq 1 "$MAX"); do
  if [[ ! -f "$ML" ]]; then echo "CLEAN (iter $i: no miss log)"; break; fi
  echo "=== iter $i: relift ==="
  python3 tools/lift.py --rom "$ROM" --bios "$BIOS" --add-miss "$ML"
  cmake --build build -j "$(nproc 2>/dev/null || echo 8)"
  rm -f "$ML"
  ( cd "$RUNDIR" && WSC_BIOS="$BIOS" "$BIN" "$ROM" --frames "$FRAMES" > "run_$i.log" 2>&1 )
  M=$(grep -c "MISS" "$RUNDIR/run_$i.log" || true)
  echo "iter $i: misses=$M"
  if [[ "$M" = "0" ]]; then echo "CONVERGED at iter $i"; break; fi
done
