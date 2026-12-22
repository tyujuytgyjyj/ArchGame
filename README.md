# ArchGame (SINK) - structural demolition sandbox

C++17 / DirectX 11 (HLSL SM 5) voxel-destruction game. Everything is destructible: voxel buildings
carry load through a structural graph, fail progressively, fall as rigid bodies (Jolt Physics + vox3D)
and shatter on impact. This repository builds two Windows editions from one source tree.

| | Official / Release | Development |
|---|---|---|
| Target | `archgame` | `archgame_dev` (`SINK_DEV_EDITION=1`) |
| Player content | Coastal City, Djen Djen Port, Desert Base, Oil Refinery, tutorial, sandbox | the same, **plus** Oran Tower & Test Range |
| Options screen | Video, Audio, Controls, Gameplay, Effects, Destruction | + Debug and full SICD tuning pages, "Development build" badge |
| Dev-only maps | not registered (except promoted `djen_djen_port`) | `dev_maps/architect_lab` (`Oran Tower`), `dev_maps/destruction_lab` (`Test Range`) |

Both editions link the same `engine` static library - there is no forked engine code. Details:
[docs/EDITIONS_AND_DEV_CONTENT.md](docs/EDITIONS_AND_DEV_CONTENT.md).

## Quick start

* **Windows (Visual Studio 2022 or a MinGW-w64 / zig cross toolchain):** see [docs/BUILD.md](docs/BUILD.md).
* **Headless Linux build (physics, audio, UI logic and all tests; no window, no GPU):**

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
build/labtest dev_maps/destruction_lab          # destruction acceptance tests
build/devgatetest                               # dev/release content gating
build/menuaudiotest <world>                     # audio scene integration test
```

* **City world data** (`world/`, ~170 MB) is generated, not committed: `python3 tools/citygen/citygen.py`.
  The small maps under `maps/` and `dev_maps/` are committed.
* **Runtime assets** (`data/`: texture pack, audio packs, menu music, aircraft and furniture models) are
  **not part of this repository**. Without them the game falls back to procedural meshes and has no
  menu music. See [docs/ASSETS.md](docs/ASSETS.md).

## Documentation

| Document | What it covers |
|---|---|
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | modules, data flow, threading, voxel size, frame loop |
| [docs/BUILD.md](docs/BUILD.md) | building both editions, Linux headless, Windows cross-compile with zig |
| [docs/EDITIONS_AND_DEV_CONTENT.md](docs/EDITIONS_AND_DEV_CONTENT.md) | how dev-only content is excluded (build, registration, packaging) |
| [docs/DESTRUCTION_PHYSICS.md](docs/DESTRUCTION_PHYSICS.md) | structural integrity, materials, collapse, blast pressure, debris, limits, engine evaluation |
| [docs/DESTRUCTION_LAB.md](docs/DESTRUCTION_LAB.md) | the Dev-only test map and how to use it |
| [docs/UI_UX.md](docs/UI_UX.md) | design system, components, navigation, preview tooling |
| [docs/AUDIO.md](docs/AUDIO.md) | audio scenes, buses, volume/mute settings |
| [docs/TESTING.md](docs/TESTING.md) | every test program, how to run it, what each proves and does not prove |
| [docs/ASSETS.md](docs/ASSETS.md) | the external `data/` pack layout and what happens when it is missing |
| [docs/DEPENDENCIES_AND_LICENSES.md](docs/DEPENDENCIES_AND_LICENSES.md) | third-party code, fonts, licenses, open questions |
| [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md), [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) | working on the code, common problems |
| [docs/WORLD_FORMAT.md](docs/WORLD_FORMAT.md) | on-disk world / map format |
| [docs/HISTORY.md](docs/HISTORY.md) | the original phase-by-phase notes (controls, tools, flight, weather ...) |
| [CHANGELOG.md](CHANGELOG.md) | what changed in this overhaul |

## Repository layout

```
src/
  core/ audio/ physics/ voxel/ world/   foundation: settings, mixer, Jolt wrapper, voxel chunks, map catalog
  destruction/                          Destruction, StructuralGraph, vox3d (rigid voxel bodies)
  game/                                 Game state machine, Simulation, tutorial, weather, objectives, bots
  ui/                                   immediate-mode UI (Ui.*), screens (Menus.cpp), fonts
  render/ platform/                     D3D11 renderer, Win32 launcher (Windows only)
  flight/ aero/ water/ fx/ raydream/    aircraft, JSBSim wrapper, water, particles, ray-traced extras
maps/            player maps (committed)            dev_maps/   development-only maps (never packaged for release)
tools/           map generators, asset packers, and one directory per headless test program
third_party/     Jolt, miniz, miniaudio, vox3D, karhu_fluid ...
```

## Honest status

What was implemented, compiled, tested and what could **not** be verified in a running Windows build
is listed in [docs/TESTING.md](docs/TESTING.md) and in `TEST_REPORT.md` of the delivery. In short: all
physics, audio-state, gating and UI-logic checks ran headless on Linux against the real engine code;
nothing here has been run on a GPU or on Windows by the authors of this overhaul.
