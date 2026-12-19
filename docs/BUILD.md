# Building

## Targets

| Target | Platform | What it is |
|---|---|---|
| `archgame` | Windows | Official / Release executable |
| `archgame_dev` | Windows | Development executable (`SINK_DEV_EDITION=1`, adds the Destruction Lab and dev options) |
| `engine` | all | static library with everything except the D3D11 renderer and Win32 launcher |
| `worldcheck`, `labtest`, `devgatetest`, `audiotest`, `menuaudiotest`, `structtest`, ... | all | headless test programs (`docs/TESTING.md`) |
| `uipreview` | all | dumps the UI vertex lists of every screen (`docs/UI_UX.md`) |
| `SINK_TrailerRender`, `SINK_Director` | Windows | trailer tooling |

## Windows, Visual Studio 2022

From an "x64 Native Tools Command Prompt":

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target archgame archgame_dev
```

Requirements to *run*: Windows 10/11, a Direct3D 11 GPU (feature level 11_0). HLSL is compiled at first
start by the system `d3dcompiler_47.dll` and cached in `shadercache\`; with no hardware device the game
uses WARP (very slow but starts). Errors go to `archgame.log`.

## Windows cross-compile from Linux (used for the compile check in this overhaul)

A cross build that needs only Python (no MinGW or Windows SDK):

```bash
pip install ziglang
# (wrappers zcc/zcxx/zar/zranlib/zrc around `python3 -m ziglang cc|c++|ar|ranlib|rc -target x86_64-windows-gnu` are in tools/package/zig/)
cmake -S . -B build_win -G Ninja -DCMAKE_TOOLCHAIN_FILE=tools/package/toolchain-win64-zig.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build_win --target archgame archgame_dev
```

`tools/package/toolchain-win64-zig.cmake` (with the wrappers in `tools/package/zig/`) is the toolchain file used (compilers, `ar`, `ranlib`, and
`zig rc /:output-format coff` for `sink.rc`). The result is a **compile and link check only**: the executables
were not run (no Windows, no GPU here).

## Linux / macOS headless

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build                      # engine + every test program, no window
```

Compilers used: g++ 13.3 and clang, `-std=gnu++17`, `-Wall -Wextra` with no warnings from project code.
No GPU is needed; the physics, audio, game logic and UI layout code is the same code the game runs.

## World data and runtime assets

* `python3 tools/citygen/citygen.py --out world` generates the Coastal City (`pip install numpy`; about 15 min on
  2 cores; ~170 MB). Maps under `maps/` and `dev_maps/` are committed.
* `data/` (textures, audio packs, aircraft, furniture) is not in the repository - `docs/ASSETS.md`.

## Packaging

`tools/package/package_build.py` assembles `Official_Release/` and `Development_Build/` from a build tree and
verifies the official package is free of development content. See `docs/EDITIONS_AND_DEV_CONTENT.md`.
