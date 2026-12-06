#!/usr/bin/env bash
# Tooling-only Windows zip: launcher exe, lift/build sources, docs, LICENSE.
# Refuses ROMs, BIOS images, saves, and ROM-derived generated game C.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
version="${1:-$(tr -d '[:space:]' < "$root/VERSION")}"
exe="${2:-$root/Digimon Battle Spirit Recomp.exe}"
name="DigimonBattleSpiritRecomp-win64-${version}"
out_dir="$root/dist"
stage="$(mktemp -d)"
dest="$stage/$name"

cleanup() { rm -rf "$stage"; }
trap cleanup EXIT

if [[ ! -f "$exe" ]]; then
  echo "launcher exe not found: $exe" >&2
  exit 1
fi
python3 - "$exe" <<'PY'
import sys
data = open(sys.argv[1], "rb").read(2)
if data != b"MZ":
    sys.exit("exe is not a Windows PE image")
PY

mkdir -p \
  "$dest/docs" \
  "$dest/scripts" \
  "$dest/media" \
  "$dest/launcher" \
  "$dest/port/src/game/generated" \
  "$dest/port/platforms" \
  "$dest/port/tools"

cp "$exe" "$dest/Digimon Battle Spirit Recomp.exe"
cp "$root/LICENSE" \
   "$root/README.md" \
   "$root/README.zh-CN.md" \
   "$root/README.ja.md" \
   "$root/THIRD_PARTY_NOTICES.md" \
   "$root/VERSION" \
   "$root/requirements.txt" \
   "$dest/"
cp "$root/docs/BUILDING.md" "$root/docs/RELEASE_NOTES.md" "$dest/docs/"
cp "$root/media/icon.png" "$root/media/icon-256.png" "$dest/media/"
cp "$root/scripts/first_run.py" "$root/scripts/iterate_relift.sh" "$dest/scripts/"
cp "$root/launcher/README.md" "$root/launcher/launcher.c" \
   "$root/launcher/launcher.rc" "$root/launcher/app.ico" \
   "$dest/launcher/"
cp "$root/port/CMakeLists.txt" "$root/port/README.md" "$dest/port/"
cp "$root/port/src/selftest.cpp" "$dest/port/src/"
cp -a "$root/port/src/hal" "$root/port/src/recomp" "$dest/port/src/"
cp "$root/port/src/game/generated/gen_registry_stub.c" \
   "$dest/port/src/game/generated/"
cp -a "$root/port/platforms/desktop" "$dest/port/platforms/"
cp "$root/port/tools/lift.py" \
   "$root/port/tools/lift_roots.json" \
   "$root/port/tools/lift_bios_roots.json" \
   "$dest/port/tools/"

python3 - "$dest" <<'PY'
import os, sys
root = sys.argv[1]
bad_ext = {
    ".wsc", ".wss", ".ws", ".nds", ".sav", ".sram", ".rom",
    ".gba", ".gb", ".bin", ".zip", ".7z", ".rar", ".pyc", ".exe",
}
# The launcher exe is the only executable that may ship.
allowed_exe = "Digimon Battle Spirit Recomp.exe"
bad_names = {"gen_blocks.c", "gen_blocks.h", "gen_registry.c", "boot.rom", "bios.rom"}
# Player data folders at the zip root. port/src/game/ is the source tree and is allowed.
root_data_dirs = {"rom", "roms", "bios", "game", "save", "nvram"}
problems = []
for dirpath, dirnames, filenames in os.walk(root):
    for d in dirnames:
        rel = os.path.relpath(os.path.join(dirpath, d), root)
        parts = rel.split(os.sep)
        if parts[0].lower() in root_data_dirs or "__pycache__" in parts:
            problems.append(os.path.join(dirpath, d) + "/")
    for name in filenames:
        path = os.path.join(dirpath, name)
        ext = os.path.splitext(name)[1].lower()
        if name in bad_names or (ext in bad_ext and name != allowed_exe):
            problems.append(path)
        if os.path.getsize(path) > 2_000_000:
            problems.append(path + " (larger than 2 MiB)")
if problems:
    print("refusing to pack:", *problems, sep="\n", file=sys.stderr)
    sys.exit(1)
print("pack guard: ok")
PY

mkdir -p "$out_dir"
rm -f "$out_dir/$name.zip" "$out_dir/$name.zip.sha256"
(
  cd "$stage"
  zip -r -X "$out_dir/$name.zip" "$name"
)
(
  cd "$out_dir"
  sha256sum "$name.zip" > "$name.zip.sha256"
)
echo "wrote $out_dir/$name.zip"
cat "$out_dir/$name.zip.sha256"
