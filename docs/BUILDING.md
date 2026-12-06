# Building Digimon Battle Spirit Recomp

## Requirements

- CMake ≥ 3.20
- C11 / C++17 compiler (clang, gcc, or MSVC)
- Python 3.10+
- Capstone (`pip install capstone`) for `port/tools/lift.py`
- Optional: SDL2 for a windowed desktop build (otherwise null/PPM backend)
- Your own **4 MiB** Japan/Korea (En,Ja) `.wsc` and **8 KiB** WSC boot ROM

Never put ROM or BIOS files inside the git working tree you intend to push.

## Lift then build

```bash
python3 port/tools/lift.py --rom /abs/path/game.wsc --bios /abs/path/bios.rom
cmake -S port -B port/build -DCMAKE_BUILD_TYPE=Release
cmake --build port/build -j
./port/build/wsc_selftest          # bus math; no ROM required
WSC_BIOS=/abs/path/bios.rom ./port/build/platforms/desktop/wsc_desktop /abs/path/game.wsc
```

Or use `./run_macos.sh /abs/path/game.wsc /abs/path/bios.rom`.

`port/src/game/generated/gen_blocks.c` and `gen_registry.c` are produced by lift and are **gitignored**. The repository ships only `gen_registry_stub.c` so CI can link without game data.

## One-shot first run

```bash
python3 scripts/first_run.py --root . --rom /abs/path/game.wsc --bios /abs/path/bios.rom --progress
```

This checks the supported SHA-1, lifts, builds, and copies the desktop binary into `game/` (local only — gitignored via build patterns; keep `game/` and `rom/` out of commits).

## Windows launcher

```bash
# with llvm-mingw on PATH
cd launcher
x86_64-w64-mingw32-windres launcher.rc -O coff -o launcher.res
x86_64-w64-mingw32-clang -O2 -municode -mwindows launcher.c launcher.res \
  -lcomctl32 -lcomdlg32 -lshell32 -o "../Digimon Battle Spirit Recomp.exe"
```

Place the exe next to the repository root layout (`port/`, `scripts/`, `VERSION`). On first start it asks for ROM and BIOS.

GitHub Releases already ship this exe inside `DigimonBattleSpiritRecomp-win64-<version>.zip` (launcher, sources, docs, `LICENSE`; no ROM or BIOS). The zip is built by [`.github/workflows/release.yml`](../.github/workflows/release.yml) on `v*` tags.

Pass `--about` to show the repository and X links without starting the game.

## Android

See `port/android/README.md`. Provide `local.properties` locally (never commit). Push your own `game.wsc` / `bios.rom` to the app files directory.

## CI

GitHub Actions builds `wsc_selftest` with the stub registry only — **no game files**. See `.github/workflows/ci.yml`.
