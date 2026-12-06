# Digimon Battle Spirit Recomp

<p align="center"><img src="media/icon.png" width="128" alt="Digimon Battle Spirit Recomp icon"></p>

> **Follow the author on X: [@aoxzh](https://x.com/aoxzh)** for progress updates and releases.  
> **Repository:** https://github.com/aoxzh/digimon-battle-spirit-recomp

**A native port of *Digimon Tamers: Battle Spirit* (WonderSwan Color) by static recompilation. It is not an emulator.** You bring your own cartridge dump **and** an official WonderSwan Color boot ROM. This repository ships no game files and no BIOS.

English | [简体中文](README.zh-CN.md) | [日本語](README.ja.md)

[![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20macOS%20%7C%20Linux%20%7C%20Android-0078D6)](#getting-started)
[![Status](https://img.shields.io/badge/status-early%20access-orange)](#status)
[![License: MIT](https://img.shields.io/badge/license-MIT-lightgrey)](LICENSE)

## In one sentence

The game's V30MZ machine code is lifted ahead of time into C and compiled with a clean-room WonderSwan Color hardware layer (PPU, APU, timers, IRQ, banking, EEPROM, RTC). At run time there is no CPU interpreter loop for the translated blocks.

## What you must supply

| Item | Notes |
| --- | --- |
| Game dump | *Digimon Tamers: Battle Spirit* WonderSwan Color, **Japan/Korea (En,Ja), 4 MiB** (see [Supported dump](#supported-dump)) |
| Boot ROM | Official WonderSwan Color **8 KiB** console boot ROM (MAME `wscolor` set). **Required.** Never redistribute it. |
| Legal copy | Use only dumps of cartridges / hardware you obtained legally |

**This project never ships, downloads, or mirrors ROM or BIOS files.** Do not open issues that attach game data.

## Supported dump

First public target (verified on macOS and Android against a MAME 0.289 baseline):

| Field | Value |
| --- | --- |
| Title | Digimon Tamers: Battle Spirit (Japan, Korea) (En, Ja) |
| Size | 4 194 304 bytes (4 MiB) |
| SHA-1 | `757e92177385a14d979227edee1cb544b4c56bd6` |
| SHA-256 | `58220b9c050c3bf29b4953885c9576be103ea8e00a7bcb96cca18607e19e9735` |
| MD5 | `71146ab7c32bd1524c27da0faefcf46a` |

The older **Ver. 1.5 (Japan) 8 MiB** dump is not the first supported target; support may land later.

Typical WSC boot ROM fingerprint used in testing (for your own verification only — **do not share the file**):

| Field | Value |
| --- | --- |
| Size | 8 192 bytes |
| MD5 | `880893bd5a7d53fff826bd76a83d566e` |

## Status

**Early access.** Attract mode (BIOS → developer logo → title → demo) reaches a title screen that matches MAME on static content. Self-test bus math passes. Known leftovers: demo background gradient vs MAME; deeper demo callbacks still converging. A full playthrough is not claimed.

| Check | Result |
| --- | --- |
| HAL selftest (no ROM) | PASS |
| 1350 / 5300 frame soaks (with your dump) | 0 miss (reported) |
| Title vs MAME | static rows match; blink-band UI differs by design |
| Android package id | `jp.digimonbs.nativeport` |

## Getting started

### From source (all platforms)

1. Install CMake ≥ 3.20, a C11/C++17 toolchain, Python 3, and [Capstone](https://www.capstone-engine.org/) for the lifter (`pip install capstone`). SDL2 is optional for a window (otherwise headless PPM).
2. Place **your** files somewhere **outside** the repo clone, e.g. `~/Games/dbs/game.wsc` and `~/Games/dbs/bios.rom`.
3. Lift (writes `port/src/game/generated/` — gitignored):

```bash
python3 port/tools/lift.py --rom /path/to/game.wsc --bios /path/to/bios.rom
```

4. Build and run selftest (no game data required for the bus-math portion):

```bash
cmake -S port -B port/build -DCMAKE_BUILD_TYPE=Release
cmake --build port/build -j
./port/build/wsc_selftest
```

5. Play (desktop):

```bash
./run_macos.sh /path/to/game.wsc /path/to/bios.rom
# or:
WSC_BIOS=/path/to/bios.rom ./port/build/platforms/desktop/wsc_desktop /path/to/game.wsc
```

Details: [docs/BUILDING.md](docs/BUILDING.md).

### Windows first-run launcher

Build `launcher/launcher.c` (see [docs/BUILDING.md](docs/BUILDING.md#windows-launcher)). On first start it asks for your `.wsc` and boot ROM, runs lift + CMake, then starts the game. **About** links to this repository and [@aoxzh](https://x.com/aoxzh).

Windows SmartScreen may warn about an unsigned build — *More info → Run anyway*.

### Android

The Gradle project under `port/android/` builds an APK that expects `game.wsc` and `bios.rom` in the app external files directory. Do not share the APK if it embeds lifted game code from your dump. See `port/android/README.md`.

## How it works

```mermaid
flowchart LR
  R["Your .wsc + boot ROM"] --> L["lift.py\nV30MZ → C"]
  L --> G["generated/*.c\n(local only)"]
  G --> C["clang / MSVC"]
  H["HAL\nPPU APU IRQ bus"] --> C
  C --> N["Native wsc_desktop / APK"]
```

## FAQ

**Is this an emulator?**  
No. Translated blocks run as native C. The HAL reimplements hardware around the CPU.

**Why do I need a BIOS?**  
WonderSwan Color boot services are lifted and executed natively from your boot ROM dump. This project does not redistribute one. An incomplete HLE path exists for developers, but the supported play path requires your boot ROM.

**Can I share my build?**  
No. A built binary contains code derived from a copyrighted game. Share this repository link instead.

**Is there an English translation?**  
Not in this project. The supported dump already includes English and Japanese text for the Japan/Korea release.

## Legal

Unofficial fan project, not affiliated with or endorsed by Bandai Namco, Bandai, Toei Animation, Digimon, or Nintendo. *Digimon* and related names are trademarks of their owners. Source in this repository is MIT ([LICENSE](LICENSE)); the game and BIOS remain the property of their rights holders and are not included.

## Credits

- WonderSwan Color hardware semantics cross-checked against public documentation and public implementations (not copied wholesale).
- Author: [@aoxzh](https://x.com/aoxzh) · https://github.com/aoxzh/digimon-battle-spirit-recomp

## Repository layout

| Path | Contents |
| --- | --- |
| `port/src/hal/` | Clean-room WSC hardware layer |
| `port/src/recomp/` | Native block dispatcher / frame pump |
| `port/src/game/generated/` | Lift output (local; stub only in git) |
| `port/tools/lift.py` | V30MZ static lifter |
| `port/platforms/desktop/` | SDL2 / null desktop host |
| `port/android/` | Gradle / NDK app |
| `launcher/` | Windows first-run launcher sources |
| `docs/` | Building and notes |
| `media/icon.png` | Original project icon |
