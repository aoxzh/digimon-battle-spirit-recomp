#!/usr/bin/env python3
"""First-run: verify dump, lift, cmake build. Emits @progress lines for the Windows launcher."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

# Supported first dump: Digimon Tamers Battle Spirit Japan/Korea En,Ja 4 MiB
SUPPORTED_SHA1 = "757e92177385a14d979227edee1cb544b4c56bd6"
SUPPORTED_SIZE = 4_194_304
BIOS_SIZE = 8192


def progress(done: int, total: int, msg: str) -> None:
    print(f"@progress {done} {total} {msg}", flush=True)


def fail(msg: str) -> None:
    print(f"@error {msg}", flush=True)
    raise SystemExit(1)


def sha1_file(path: Path) -> str:
    h = hashlib.sha1()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", required=True, type=Path)
    ap.add_argument("--rom", required=True, type=Path)
    ap.add_argument("--bios", required=True, type=Path)
    ap.add_argument("--progress", action="store_true")
    args = ap.parse_args()
    root: Path = args.root.resolve()
    rom: Path = args.rom.resolve()
    bios: Path = args.bios.resolve()
    port = root / "port"
    game = root / "game"
    game.mkdir(parents=True, exist_ok=True)
    log = game / "build.log"

    total = 6
    progress(0, total, "Checking ROM and BIOS…")
    if not rom.is_file():
        fail(f"ROM not found: {rom}")
    if not bios.is_file():
        fail(f"BIOS not found: {bios}")
    rsize = rom.stat().st_size
    bsize = bios.stat().st_size
    if rsize != SUPPORTED_SIZE:
        fail(
            f"Unsupported ROM size {rsize}. Expected {SUPPORTED_SIZE} "
            f"(Japan/Korea En,Ja 4 MiB). Ver.1.5 8 MiB is not supported yet."
        )
    if bsize != BIOS_SIZE:
        fail(f"Unexpected BIOS size {bsize}; expected {BIOS_SIZE} bytes.")
    digest = sha1_file(rom)
    if digest != SUPPORTED_SHA1:
        fail(
            f"ROM SHA-1 {digest} does not match the supported dump "
            f"({SUPPORTED_SHA1}). A different region/revision is not supported yet."
        )

    progress(1, total, "Lifting V30MZ blocks (this can take a few minutes)…")
    lift = port / "tools" / "lift.py"
    if not lift.is_file():
        fail("port/tools/lift.py missing")
    with log.open("w", encoding="utf-8") as lf:
        rc = subprocess.call(
            [sys.executable, str(lift), "--rom", str(rom), "--bios", str(bios)],
            cwd=str(port),
            stdout=lf,
            stderr=subprocess.STDOUT,
        )
    if rc != 0:
        fail(f"lift.py failed (exit {rc}). See game/build.log")

    progress(2, total, "Configuring CMake…")
    build_dir = port / "build"
    with log.open("a", encoding="utf-8") as lf:
        rc = subprocess.call(
            ["cmake", "-S", str(port), "-B", str(build_dir), "-DCMAKE_BUILD_TYPE=Release"],
            stdout=lf,
            stderr=subprocess.STDOUT,
        )
    if rc != 0:
        fail("cmake configure failed. See game/build.log")

    progress(3, total, "Compiling…")
    with log.open("a", encoding="utf-8") as lf:
        rc = subprocess.call(
            ["cmake", "--build", str(build_dir), "-j"],
            stdout=lf,
            stderr=subprocess.STDOUT,
        )
    if rc != 0:
        fail("cmake build failed. See game/build.log")

    progress(4, total, "Installing desktop binary into game/…")
    # Prefer platforms/desktop path used by this tree
    candidates = [
        build_dir / "platforms" / "desktop" / "wsc_desktop",
        build_dir / "platforms" / "desktop" / "wsc_desktop.exe",
        build_dir / "wsc_desktop",
        build_dir / "wsc_desktop.exe",
    ]
    src_bin = next((c for c in candidates if c.is_file()), None)
    if not src_bin:
        fail("wsc_desktop binary not found after build")
    dest = game / ("wsc_desktop.exe" if os.name == "nt" else "wsc_desktop")
    shutil.copy2(src_bin, dest)

    progress(5, total, "Writing build stamp…")
    ver = (root / "VERSION").read_text(encoding="utf-8").strip() if (root / "VERSION").is_file() else "0.0.0"
    stamp = {
        "port_version": ver,
        "rom_sha1": digest,
        "rom_size": rsize,
        "bios_size": bsize,
    }
    (game / "build.json").write_text(json.dumps(stamp, indent=2) + "\n", encoding="utf-8")
    progress(6, total, "Done")
    print("first_run: ok", flush=True)


if __name__ == "__main__":
    main()
