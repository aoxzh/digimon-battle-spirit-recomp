# wsc_desktop — desktop platform layer

Desktop (macOS/Linux/Windows) front-end for the WonderSwan Color native
port. Links the shared HAL core (`port/src/hal`) and drives it through the
`WscHostVt` callbacks defined in `port/src/hal/wsc_hal.h`.

Two output backends behind one interface (`backend_null.h`):

| backend    | when built                                           | video                | audio              |
|------------|------------------------------------------------------|----------------------|--------------------|
| `backend_sdl.cpp` | SDL2 found at configure time (`WSC_DESKTOP_SDL2`) | 224×144 RGB565 streaming texture, `RenderCopy` integer scale, nearest-neighbour | 48 kHz s16 stereo `SDL_QueueAudio` |
| `backend_null.cpp`| always (also the automatic SDL fallback)          | PPM (P6) frame dumps via `--ppm` | dropped            |

## Build

### Standalone (this directory as the cmake source tree)

```sh
cmake -S /path/to/port/platforms/desktop -B /tmp/wsc-desktop-build \
      -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/wsc-desktop-build
```

The standalone build globs the HAL core from `../../src/hal/*.cpp`, so it
needs no parent project configuration. On macOS with Homebrew SDL2 that
`find_package` misses, pass `-DCMAKE_PREFIX_PATH=$(brew --prefix)` or rely
on the automatic `sdl2-config` fallback.

### As part of the port tree

The top-level `port/CMakeLists.txt` `add_subdirectory`s this directory when
it exists; the `wsc_desktop` target then reuses the already-configured
`wsc_hal` core target:

```sh
cmake -S /path/to/port -B /tmp/wsc-build -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/wsc-build --target wsc_desktop
```

### Smoke test before the HAL modules land (stub mode)

`src/hal/wsc_ppu.cpp`, `wsc_apu.cpp`, `wsc_sys.cpp`, `wsc_io.cpp`,
`wsc_bus.cpp` are delivered by parallel agents; until they exist the link
fails on their symbols (expected: 待集成). To verify the platform layer
itself meanwhile:

```sh
cmake -S /path/to/port/platforms/desktop -B /tmp/wsc-desktop-stub \
      -DCMAKE_BUILD_TYPE=Release -DWSC_DESKTOP_STUB_HAL=ON
cmake --build /tmp/wsc-desktop-stub
/tmp/wsc-desktop-stub/wsc_desktop "rom/Digimon Tamers - Battle Spirit Ver. 1.5 (Japan).wsc" \
      --frames 8 --ppm /tmp/wsc_desktop_frame
```

Stub mode links `hal_stubs.cpp` (minimal memory/video/apu/sys stubs, video
paints a moving gradient) and is **standalone-only** — it is never linked
into the shared `wsc_hal` target.

## Usage

```
wsc_desktop <rom.wsc> [--frames N] [--ppm PREFIX] [--scale N] [--no-audio] [--sram PATH]
```

| option        | meaning                                                                 |
|---------------|-------------------------------------------------------------------------|
| `--frames N`  | run N frames then exit. Headless: no window, no pacing (regression mode) |
| `--ppm PREFIX`| write every frame to `PREFIX_<nnnnnn>.ppm` (P6, 224×144). Implies headless/null backend |
| `--scale N`   | SDL window scale factor, default 3 (window = 224N × 144N)               |
| `--no-audio`  | do not open an audio device                                             |
| `--sram PATH` | save file, default `<rom>.sav`; flushed on clean exit                    |

### Keys

| host key            | WonderSwan                    |
|---------------------|-------------------------------|
| Arrow keys          | directions (Y group up/down, X group left/right) |
| `X` or `J`          | A                             |
| `Z` or `K`          | B                             |
| `Return`            | START                         |
| `Esc` / `Q` / close | quit (sram is flushed)        |

`Ctrl-C` also stops the run; on SIGINT the sram flush happens in the
shutdown path as long as the process gets to run it.

### PPM dumps

`--ppm /tmp/frame` produces `frame_000000.ppm`, `frame_000001.ppm`, ...
Binary P6, maxval 255, RGB565 expanded to RGB888 with bit replication
(0x1F → 0xFF). Verify with e.g.:

```sh
head -c 20 /tmp/frame_000000.ppm   # "P6\n224 144\n255\n"
ls -l /tmp/frame_00000*.ppm        # 96,723 bytes per file (15 + 224*144*3)
```

While the PPU module is not yet integrated the picture content is
irrelevant — the pass criteria are: no crash, and correct PPM geometry
(224×144).

## Layout

```
platforms/desktop/
├── CMakeLists.txt     dual-mode build (standalone / add_subdirectory)
├── main.cpp           arg parsing, HostVt wiring, 75.47 Hz pacing loop
├── backend_null.h/.cpp common WscBackend interface + PPM/null backend
├── backend_sdl.h/.cpp SDL2 backend (compiled only when WSC_DESKTOP_SDL2)
└── hal_stubs.cpp      temporary module stubs (stub smoke-test mode only)
```

## TODO

- combined SDL window + `--ppm` capture (currently `--ppm` forces null backend)
- game controller / gamepad mapping
- audio buffer Underrun stats and configurable latency
- remove `hal_stubs.cpp` once the real modules land in `src/hal/`
