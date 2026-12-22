# Architecture

## Layers

```
platform/ (Win32Main, Launcher)  ->  Game (state machine, UI, tools)  ->  Simulation (fixed-step world)
render/   (D3D11, HLSL in Shaders*.h)        |                              |
                                             |                              +-- Destruction  (carve, collapse, debris, SICD)
                                             |                              +-- StructuralManager (per-building load graph)
                                             |                              +-- Physics (Jolt wrapper) + vox3D rigid voxel bodies
                                             |                              +-- VoxelWorld (chunks) + TerrainSystem + meshing jobs
                                             +-- Audio (software mixer)
                                             +-- Ui (immediate mode, emits a vertex list; the renderer draws it)
```

* `engine` (CMake static library) holds everything except the D3D11 renderer and the Win32 launcher.
  The headless test programs link `engine` only, so physics, audio, game logic and UI **layout** run on
  Linux with no GPU. `archgame` and `archgame_dev` are the two Windows executables; they differ only by the
  `SINK_DEV_EDITION` compile definition on the executable target.
* The renderer never decides anything: `Game::update()` fills a `FrameData` and the renderer draws it.
  Screens draw by calling `Ui` functions that append triangles; the renderer uploads the list and draws it
  with one pixel shader (`kUi` in `Shaders.h`).

## Voxel size and world units

`world::kVoxelSize = 0.125 m` (12.5 cm) is the default. The active size is a runtime value
(`world::gVoxelSize`, alias `VS`) read from the world header, so a world authored at 0.10 m loads
(`teardown_import.py` produces those). A chunk is 32 voxels (4 m), a region is 8 x 8 chunks (32 m).
Older notes in `HISTORY.md` quote 0.25 m; that was an earlier prototype value.

The Destruction Laboratory is authored at 12.5 cm. A 10 cm lab was not made: the lab generator and the
`voxio` file writer are written in voxel units throughout (see `docs/DESTRUCTION_LAB.md`), and
re-authoring them was judged not worth the risk. The engine itself does not forbid 10 cm.

## Frame loop and threading

`Simulation::update(dt, focus)` accumulates real time and advances a fixed 1/60 s step
(`Gameplay > Simulation Timing`: *Accuracy* = strict 1/60, max 4 steps/frame; *Real-time* = adaptive step
up to 1/20 s so sim time keeps pace with wall time on slow machines). Per step: Jolt `step()`, then
`Destruction::update()` (contact handling, crush fronts, structural failure requests, body jobs), then
collider synchronisation for crushed chunks.

Background work uses one `JobPool` (`hardware_concurrency - 1` workers): chunk meshing and colliders,
structural graph builds, piece detachment (`buildPieces`), body builds. Results come back through
`SafeQueue`s and are integrated on the main thread, a few per frame. Jolt has its own job system.

`Simulation::setDeterministic(true)` (used by tests) runs pool jobs inline in submission order, turns the
wall-clock work budgets into voxel budgets, and makes Jolt's contact reports (which arrive from several
threads in varying order) be handed over sorted by a total key. With it, two runs of the 30 s tower-collapse
test are bit-identical (`labtest` P10b). Without it, collapse outcomes depend on how fast the machine is,
by design (budgets are wall-clock so a slow PC degrades gracefully instead of stalling).

## Module responsibilities

| Directory | Responsibility |
|---|---|
| `src/core` | `Settings` (ini persistence, presets, SICD slots), `Math`, `Jobs`, `Log` |
| `src/audio` | `Audio` software mixer (miniaudio device), sound ids, **audio scenes** and buses (`docs/AUDIO.md`) |
| `src/physics` | Jolt wrapper `Physics`: bodies, layers, contact reports, terrain tile colliders |
| `src/voxel` | `VoxelWorld` chunk store, `TerrainSystem` (height-field tiles, craters), `ChunkMeshes` |
| `src/world` | on-disk world data, `MapCatalog` (map discovery, dev-only gating), objectives data |
| `src/destruction` | `Destruction` (carving, SICD collateral, pancake/crush, debris), `StructuralGraph`, `BodyBuild`, vox3D bridge |
| `src/game` | `Game` (state machine: Oobe, Loading, MainMenu, MapSelect, Briefing, Playing, Paused ...), `Simulation`, tutorial, weather, campaign, bots, vehicles, aircraft |
| `src/ui` | `Ui` (widgets, text, rounded shapes, focus navigation), `Menus.cpp` (all screens), fonts, logo |
| `src/render`, `src/platform` | Windows only: D3D11 renderer, launcher, video playback |
| `src/flight`, `src/aero`, `src/water`, `src/fx`, `src/raydream` | aircraft, JSBSim wrapper, water simulation, particles, optional ray-traced extras |

## Game states

`Loading -> (Oobe on first run) -> MainMenu <-> MapSelect -> Briefing -> Spawning -> Playing <-> Paused` (also `LoadFailed`, `Dead`).
`Game::audioSceneFor(state)` maps each state to an audio scene (`docs/AUDIO.md`); `Game::drawMainMenu`,
`drawMapSelect`, `drawBriefing`, `drawPauseMenu`, `drawSettings`, `drawLoading`, `drawHud` (all in
`src/ui/Menus.cpp`) build each screen.

## Maps and editions

`MapCatalog::scan(mapsRoot, legacyWorldDir, saveRoot, devMapsRoot)` lists `maps/<id>/map.json`. Maps with
`"dev_only": true` are registered only when `devMapsRoot` is given **and** the map lives under it (except promoted official map `djen_djen_port`) (the
development executable passes `dev_maps`). See `docs/EDITIONS_AND_DEV_CONTENT.md`.
