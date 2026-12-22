## Current Milestone: v18.7 — Official Port & Destructible Cargo Ships

| Feature / Fix | Status | Notes |
|---|---|---|
| Official & Dev Edition Sync (`archgame.exe`, `archgame_dev.exe`) | DONE | Both link identical `libengine.a`; cross-compiled cleanly on Linux (`x86_64-w64-mingw32-g++-posix`). |
| Official Map Promotion (`Djen Djen Port`) & Clean Names | DONE | `MapCatalog.cpp` & `Game.cpp` promote `djen_djen_port`; standardized names (`Coastal City`, `Djen Djen Port`, `Desert Base`, `Oil Refinery`, `Proving Ground`, `Oran Tower`, `Test Range`). |
| Cargo Ships (`cargo_ship_short.agvox`, `cargo_ship_long.agvox`) | DONE | Integer-math export (no vertical stripes), welded mid-hull seam (`z=268` / `z=412`), `glass_clear` windows (`2,881` vox/ship), submerged propellers (`pr.y=-2.9f`), harbor-basin placement, exact `rleLen` byte headers (28/28 `.agvox` verified). |
| Exact `JPH::MeshShape` Collision & Live Carving (`Props::carveAt`) | DONE | 1:1 triangle mesh collision for `solid >= 20,000` static props; live C4/rocket/hammer/rifle cratering; `Renderer.cpp` recomputes `bmin`/`bmax`/`hasBounds` on re-upload. |
| Port Vehicle Roster & Forklift Lifting (`PortEntities.cpp`) | DONE | `semi_tractor`, `semi_tractor_red`, `man_tgx_trailer`, `forklift_big` (`telehandler` removed); SAT OBB collision; 10× impact fragility; `68 m³` lift cap with `LMB` auto-engage; dynamic debris shove-through. |
| Player Scale Match | DONE | `src/game/Player.cpp:16` (`kRadius = 0.3f, kHeight = 1.8f, kEye = 1.62f`) matches official Teardown player height (`1.80 m`). |
| Windows DX10 Visual Verification | PARTIAL | Verified across user screenshots (v18.1–v18.6); v18.7 bounds-culling fix awaiting final Windows DX10 screenshot confirmation. |

---

# ArchGame Phase 7: Structural Realism — Status Checklist

| Stage / Feature | Status | Verification Notes |
|---|---|---|
| Stage 0: Codebase audit & baseline headless tests | DONE | All 6 existing suites (`worldcheck`, `destructiontest`, `gametest`, `flighttest`, `sandtest`, `phase6test`) passed before edits. |
| A. Lazy per-building structure graph (`src/destruction/StructuralGraph.h/.cpp`) | DONE | Built lazily on first damage on worker threads; load-bearing vs non-structural classification; contact-area edges; deterministic `[0.92..1.08]` variation; rebar boost. |
| B. Dead load, `addLiveLoad()` interface & top-down load solver | DONE | Non-structural mass attributed to supports; resting bodies & vehicles feed live loads; 3-iteration top-down relaxation proportional to contact area. |
| C. Failure modes & 0.3–2.0 s pre-failure buildup | DONE | Fails on `SF < 1`, cut ground path, or exceeded span/cantilever; `FxType::Creak` + dust trickle + pebble debris + light shake before detaching via existing `VoxelBody` path. |
| D. Pancake collapse | DONE | `evaluateSlabImpact()` compares falling kinetic + mass energy against slab punching/bending capacity; verified in `structtest` Test 4 (`pancakeBreaks=2`). |
| E. Toppling & mid-air bending fracture | DONE | `checkToppling()` compares upper COM against remaining support footprint; detaches with tipping angular velocity; `updateBodies()` snaps weak floor joints when tilt bending moment exceeds capacity. |
| F. Weak-joint fracture graph on large bodies | DONE | `buildBodyFractureGraph()` + `applyImpactFracture()` shatter glass first, peel facade cladding, and snap weak floor/seam joints on high-impulse impacts. |
| G. Stability certificate (13/13 types `SF >= 1.5`) & silent reload | DONE | All 13 building archetypes certified (`worst minSF = 3.64` on Tower); 50 random buildings x 10 idle minutes = `0` self-collapses; edited region reload emits `0` Collapse FX. |
| H. Settings (`Gameplay > Structural Realism`), `F5` Structure View & Vehicle Ramming | DONE | `structural_realism` defaults to `Low` (never `Off`); `F5` + `Settings > Debug > Structure View` wired; vehicles ram columns proportionally to kinetic energy. |
| Optional: Fire weakens steel | NOT DONE (SKIPPED) | Intentionally omitted (marked optional in Phase 7 spec); fire spread and burnout remain intact as in Phase 3. |
| Headless suites (`structtest` + all 6 existing suites) | DONE | `structtest` 10/10 PASS; `destructiontest`, `gametest`, `flighttest`, `sandtest`, `phase6test` all PASS (0 failures). |
| Shaders & Win64 cross-compile | DONE | No HLSL shaders modified; zero reserved-word issues; `x86_64-w64-mingw32` cross-compile completed with **0 warnings** (`archgame.exe` 4.4 MB stripped). |
| In-window GPU visual check (`F5` overlay, creak audio, pancake/topple visuals) | NOT TESTED | No GPU / Windows display in sandbox; requires user visual verification on Windows PC (see checklist). |

## Phase 7 Fix Pass — Status Checklist

| Fix / Stage | Status | Verification Notes |
|---|---|---|
| Fix 1: Simulation Timing (`Real-time` default vs `Accuracy`) + `F3` `sim speed %` | DONE | Adaptive fixed step up to `1/20 s` (max 5 steps = `0.25 s`, down to 4 FPS) with `1..3` Jolt collision sub-steps and bounded work. Verified in `structtest` Test 9: `6/9/15/30/60 FPS = 1.00x` in Real-time (`Acc@6fps = 0.40x`), zero NaN, zero tunnelling, body cap respected. |
| Fix 2: Auto Slow-Mo default OFF + backward-compatible `settings.ini` | DONE | `autoSlowMo = 0` default for new/missing keys; existing `auto_slowmo = 1` preserved. Verified in `structtest` Test 12. |
| Fix 3: Energy-Budget Crushing (`>= 50 t` heavy movers) + unified `evaluateSlabImpact()` | DONE | Kinetic + gravitational energy budget ordered surface-inward using per-material `crushEnergyPerM3`, momentum/energy conservation, 3 m & 0.12 s caps removed for heavy bodies, Destruction Quality work cap + body time slice + synchronous collider sync (`rebuildSync`). Verified in `structtest` Tests 10a (13,832 t tower top crushes house to ground in 1.18 s), 10b (20.8 t block stopped on roof), 10c (~635 t on Warehouse & Tower). |
| Fix 4: 7 independent Effects switches + `Effects` tab + `Clean View` (`F8`) | DONE | `Smoke`, `Dust & Shockwaves`, `Fire`, `Sparks & Embers`, `Debris Particles`, `Dynamic Explosion Lights`, `Screen Effects` (`Off/Low/Normal/High`, default `Normal = 2`) + `Clean View` master toggle + `F8` (`ACT_CLEAN_VIEW`) with instant purge & zero allocations when `Off`. Verified in `structtest` Test 11: `Off` spawns `0` particles / `0` lights / `0` debris and is **bit-for-bit identical** in physics to `Normal`. |
| Full headless regression (all 7 suites) | DONE | `worldcheck` OK, `destructiontest` PASSED (0 failures), `gametest` PASSED, `flighttest` PASSED, `sandtest` PASSED, `phase6test` 45/45 PASS, `structtest` 16/16 PASS. |
| Shaders & Win64 cross-compile | DONE | No HLSL shaders modified; 0 fxc reserved-word issues; `x86_64-w64-mingw32` cross-compile completed with **0 warnings** and system DLLs only (`d3d11`, `KERNEL32`, `msvcrt`, `SHELL32`, `USER32`, `WINMM`). |
| In-window GPU visual check (`F3` overlay, `F8` Clean View, crushing visuals, 6–9 FPS feel) | NOT TESTED | No GPU / Windows display in sandbox; requires user visual verification on Windows PC (see checklist). |

## Phase 8: Map System + Two New Maps + Teardown-Style Objectives — Status Checklist

| Stage / Feature | Status | Verification Notes |
|---|---|---|
| Stage 0: Codebase audit & baseline headless tests | DONE | All 7 existing suites (`worldcheck`, `destructiontest`, `gametest`, `flighttest`, `sandtest`, `phase6test`, `structtest`) passed before edits. |
| A. Map definition (`maps/<id>/map.json`), strict validator & `MapCatalog` (`src/world/MapCatalog.h/.cpp`) | DONE | Strict JSON parser + schema checks with clear error messages; legacy `world/` shim for `coastal_city`; one-time `world_save/` migration into `world_save/coastal_city/` keeping `world_save/profile.sav` global; per-map `progress.ini` & `preview.ppm` loader. |
| B. Shared map generator (`tools/mapgen/common.py`) + 3 map modules | DONE | Preserves `tools/citygen/` output; automatic overlap/road/support/POI/grade validation (0 errors on both new maps); pre-generated maps shipped (no Python required by players). |
| C1. New Map: Desert Base (`maps/desert_base`, 1.2 km) | DONE | `0.59 MB` on disk (34 structures, 5.21 M voxels, 37 regions, `worldcheck` OK in 0.05 s); `has_water = false`; 800 m runway, 4 hangars, ATC, barracks, fuel depot, 3 ammo bunkers, radar dome, motor pool, watchtowers, supply village; desert sand deformation active (`-19 mm` footprint). |
| C2. New Map: Oil Refinery (`maps/oil_refinery`, 1.0 km) | DONE | `0.35 MB` on disk (22 structures, 4.86 M voxels, 26 regions, `worldcheck` OK in 0.05 s); 3 distillation towers, 10-tank farm, elevated pipe racks, flare stack, 2 pump houses, control building, loading docks, coastal jetty; new `crude_oil` / `pipe_steel` / `flammable_fuel` materials with fire spread & tank boil-over chain explosions (`fuelBlasts=4`, `tanksDamaged=3/10`, `0` NaNs). |
| D. Teardown-style Objectives (`src/game/Objectives.h/.cpp`) + Alarm Phase + Medals | DONE | All 7 types (`destroy_target`, `destroy_tonnage`, `steal_extract`, `reach_point`, `protect_asset`, `survive_timer`, `clear_enemies`); 3 primary + 1 bonus per map; Alarm countdown + preset-scaled guard waves + extraction; Bronze/Silver/Gold medals + Company money/XP rewards; Sandbox optional mode. |
| E. UI: Select Map cards, Briefing screen, per-map Loading tips, Objective HUD & Tactical Map | DONE | Implemented in `src/ui/Menus.cpp` with `preview.ppm` thumbnails, map metadata cards, Sandbox/Company toggle, per-map tactical map extent & water toggle, 3D projected `[OBJ]`/`[EXIT]` markers. |
| F. Headless suites (`phase8test` + all 7 existing suites) | DONE | `phase8test` 19/19 PASS; `worldcheck` OK (all 3 maps), `destructiontest` PASSED, `gametest` PASSED, `flighttest` PASSED, `sandtest` PASSED, `phase6test` 45/45 PASS, `structtest` 16/16 PASS. |
| G. Shaders & Win64 cross-compile | DONE | No HLSL shaders modified; `x86_64-w64-mingw32` cross-compile completed with **0 warnings** (`archgame.exe` 4.5 MB stripped, system DLLs only). |
| In-window GPU visual check (Select Map thumbnails, Briefing, Desert/Refinery lighting, 3D markers, chain explosion visuals) | NOT TESTED | No GPU / Windows display in sandbox; requires user visual verification on Windows PC (see checklist). |

## Phase 9: Interiors and Furniture (with Addendum) — Status Checklist

| Stage / Feature | Status | Verification Notes |
|---|---|---|
| Stage 1: Material & Palette Remap (`23..33`, Palette `221..255`) + Pack Rebuild | DONE | Remapped 11 furniture materials to IDs `23..33` (`wood_panel..plastic_thin`), keeping Phase 8 IDs `20..22` and palette `0..220` byte-identical. Compressed 43 furniture colour entries into exact 35 free slots `221..255` (`255=mirror` uses `MAT_GLASS`) via 8 same-material aliases. `validate_pack.py --quick`: `222 assets, 666 variants, 139,314 voxels, 0 failures, 0 warnings, 26/26 presets OK`. Bumped `materials.bin` to v2 with full v1 backward compatibility. |
| Stage 2: Data-Driven C++ Runtime (`src/game/Interiors.h/.cpp`) + `ext`/`base` Fallback | DONE | Exported `data/furniture/runtime_catalog.json` (222 assets, 666 variants, 23 room recipes). Loads `furniture_ext.props.bin` by default and automatically falls back to `furniture_base.props.bin` with `mass_scale_for_base`. Exact 1:1 C++ port of `rooms.py` verified on **90/90 real `citygen` buildings (496 rooms)** in `phase9test`. |
| Stage 3: Lazy Streaming, `Interior Detail` (`Off/Low/Medium/High`), Optional `Interior Walls`, All 3 Maps & Sparse Persistence | DONE | Lazy streaming around player (`58 m / ±1 fl` on Low default, `72 m / ±1 fl` Med, `84 m / ±2 fl` High), rug-first density culling, virtual room subdivision + optional non-load-bearing `MAT_PLASTER` `Interior Walls` (`Off` default). Verified on `coastal_city`, `desert_base`, and `oil_refinery`. Sparse per-map `world_save/<map_id>/interiors.bin` (`ACIN` v1) stores only destroyed/moved items (`before=96, deltas=23, after=73`). |
| Stage 4: Destruction, Fire Spread, Phase 7 Live Load, Lighting, Interaction & Bot Cover | DONE | Destructible furniture converts to Jolt `VoxelBody` on blast/bullet/hammer/support-loss with strict body cap (`12/24/48` per detail level); flammable furniture ignites, spreads fire & burns out; Phase 7 `addLiveLoad()` preserves **13/13 undamaged stability certificate (`worst minSF = 3.64`)**; emissive lamps/TVs feed clustered lights capped by `Light Quality`; `E` opens interior doors / pushes light furniture; bots use furniture cover in `Cover` state. |
| Stage 5: Headless Suites (`phase9test` + all 8 existing suites) | DONE | `phase9test`: **22/22 PASS** (0 failures); `worldcheck` OK (all 3 maps), `destructiontest` PASSED (0 failures), `gametest` PASSED, `flighttest` PASSED, `sandtest` PASSED, `phase6test` 45/45 PASS, `structtest` 16/16 PASS, `phase8test` 19/19 PASS. |
| Stage 6: Shaders & Win64 Cross-Compile | DONE | Zero HLSL shader changes (reuses existing instanced voxel shader + shadows via lazy `furnMeshes_` GPU pool upload); `x86_64-w64-mingw32` cross-compile completed with **0 warnings** (`archgame.exe` 4.7 MB stripped, system DLLs only: `d3d11`, `KERNEL32`, `msvcrt`, `SHELL32`, `USER32`, `WINMM`). |
| In-window GPU visual check (room visuals, lighting, shadows, `E` door/push feel, 6–9 FPS Low-spec) | NOT TESTED | No GPU / Windows display in sandbox; requires user visual verification on Windows PC (see checklist). |

### Phase 9 Fix Pass (In-Game Furniture Bugs) — DONE
- [x] **Empty buildings & upper floors**: Fixed per-floor item cap starvation (each floor in the active window now receives a fair cap, rooms on a floor share budget evenly via ceiling division, never locks empty floors, unloads out-of-window floors cleanly, furnishes the player's current floor first across all nearby buildings, hooked `interiors_.update()` into vehicle/aircraft/spawn loops, raised Low budget to 75 m / 72 items/bldg / 3 floors/frame).
- [x] **Bullets vanishing furniture**: Replaced monotonic dynamic body counter with live `liveDynBodies_` tracking against `dest.bodies()`, added exact collider lookup (`itemKeyFromUserData`) for rifle/hammer/rocket hits, added `shatterItemToDebris()` so over-cap or tiny items shatter into real coloured voxel debris instead of vanishing, and applied `dest.damageBody()` on bullet/hammer hits.
- [x] **Explosions & rockets not breaking furniture**: Ground-zero items (`dist < radius * 0.60f`) shatter immediately into flying voxel debris; mid-range items convert to `VoxelBody` and get carved/shattered immediately via `dest.damageBody()`; direct rocket hits trigger immediate furniture impact/shatter.
- [x] **Regression tests**: Added Test 9a/9b/9c to `phase9test` (25/25 PASSED) and re-verified all 8 headless suites + 0-warning Win64 cross-compile.

## Polish Pass (Rendering, Interiors Distribution, Progressive Furniture Damage & Structural Stability)
- [DONE] Pre-polish full backup saved prior to any modifications
- [DONE] Ground Z-fighting fix (`rsTerrainBias_` / `rsNearTerrainBias_` reverse-Z depth bias in `Renderer.cpp` so voxel building floors cleanly win over terrain mesh)
- [DONE] Full camera frustum culling across all render passes (`Renderer.cpp`, `Renderer5.cpp`: chunks, dynamic voxel bodies with front-to-back sort, props, furniture, debris cubes, smooth meshes, beach scatter)
- [DONE] Rooftop furniture exclusion (`scanBuildingFloors` finds `topRoofY` and excludes rooftop slabs; verified 0 roof items across 25 buildings)
- [DONE] Aircraft hangar exclusion (`BK_HANGAR` excluded from room furniture; verified 0 items across 3 hangars)
- [DONE] Multi-voxel slab ceiling headroom fix (`headTop = min(topY, floorY + 8)` in `furnishFloor` fixes empty 2-voxel-slab buildings across all 3 maps, including desert_base barracks)
- [DONE] Virtual-room wall-bit tracking (`realWalls` bitmask prevents wall-mounted furniture from floating along unbuilt virtual borders on Low preset)
- [DONE] Progressive furniture HP (`FurnItem::hp/maxHp`, light bullets chip 3 colored voxel splinters + BulletHit FX instead of exploding the whole item; heavy hits/blasts shatter realistically)
- [DONE] Structural collapse sensitivity fix (replaced compounding `*=` capacity decay in `StructuralGraph.cpp` with non-compounding Euler-buckling curve + `ensureBuiltBeforeDamage()` baseline snapshot before first voxel erase in `Destruction.cpp`; 15 light rifle hits -> 0 collapse while MK-82 / Aircraft / ICBM / column cuts collapse realistically)
- [DONE] All 8 headless suites passing (`destructiontest`, `gametest`, `flighttest`, `sandtest`, `phase6test`, `structtest` 16/16, `phase8test` 19/19, `phase9test` 29/29) + 0-warning Win64 cross-compile (`archgame.exe`)
- [NOT TESTED] Live Direct3D 11 visual verification on Windows GPU (sandbox has no Windows GPU; Z-fighting depth bias and frustum culling verified via static audit + 0-warning Win64 build)
- [DONE] Full-envelope coarse+tight collision decomposition (`BodyBuild.cpp:decomposeBoxes`) so huge tilting skyscrapers cover 100% of exterior walls & corners (8/8 corners, zero ghost walls/pass-through)
- [DONE] Real-physics gravity bending-moment mid-air snapping for ANY tall tilting building (`Destruction.cpp` + `StructuralGraph.cpp`, 2-voxel fracture seams + falling debris, verified in `structtest` Test 13a/13b: 18/18 PASS)
- [DONE] Enhanced heavy-impact body shattering (up to 6 m fracture radius + 3x 2-voxel floor-joint breaks on ground/heavy-building impacts)

## Vox3D Real Fracture Engine Integration (`Tribulla/vox3D` over Jolt Physics)
- [DONE] Full pre-integration backup preserved (`backup_ArchGame_pre_vox3d`, 1,453 files).
- [DONE] Verbatim upstream `Tribulla/vox3D` (`LICENSE` MIT, `include/box3d/fracture.h` 145 lines, `src/fracture.c` 3,229 lines) integrated in `third_party/vox3d/` with zero modifications to upstream fracture/d'Alembert/section-stress code.
- [DONE] Minimal Box3D C-API shim (`third_party/vox3d/shim/`, 11 files / 912 lines) + `src/destruction/Vox3dBridge.h/.cpp` bridging live Jolt `VoxelBody` transforms, velocities, inertia, and `ContactEvent`s into `b3FractureWorld_Step` and carving jagged `b3F_valnoise` fracture seams onto full-resolution 25 cm `VoxelBody::grid`.
- [DONE] Quality scaling preserved: Low remains default (`analysisStride=3`, max 16 tracked bodies; Medium `stride=2`/24; High `stride=1`/36).
- [DONE] All 8 headless test suites passing: `destructiontest low` (0 failures), `gametest` (PASSED), `flighttest` (PASSED), `sandtest` (PASSED), `phase6test` (0 failures), `structtest` (19/19 incl. Test 14 real Vox3D `fracture.c` over Jolt), `phase8test` (19/19), `phase9test` (29/29).
- [DONE] Win64 cross-compile (`archgame.exe`) clean with 0 warnings and standard Windows DLLs only.
- [NOT TESTED] Live GPU visual rendering and real-time FPS on Windows (no GPU in sandbox).

## Shallow-Water Physics Integration (karhu/terrain-erosion)
- **Upstream Solver**: Verbatim MIT-licensed `karhu/terrain-erosion` (`third_party/karhu_fluid/Simulation/FluidSimulation.{h,cpp}`, `SimulationState.h`, `Grid2D.h`, `Math/PerlinNoise.{h,cpp}`, `Math/MathUtil.h`) with minimal zero-dependency shim.
- **Engine Bridge**: `src/game/WaterSim.{h,cpp}` (PIMPL-isolated sliding 128×128 1.0 m shallow-water grid around player, coupled to `TerrainSystem` heightmap/craters, rainfall with droplet variation, coastal swash & beach crater pooling, triggerable coastal surge/tsunami waves, hydrodynamic pressure voxel/building destruction via `Destruction::carve` + drag on dynamic `VoxelBody` pieces, and zero-cost dry-inland early-out).
- **Controls & Rendering**: `F10` cycles Rain (Off / Light / Heavy Storm), `F11` triggers a 6.5 m Coastal Surge / Tsunami wave; rendered via existing `shLod_` + `bsAlpha_` + `dsRead_` in `Renderer.cpp` (0 new HLSL shaders).
- **Verification**: All 9 headless Linux suites PASS (`watertest` 4/4, `destructiontest low`, `gametest`, `flighttest`, `sandtest`, `phase6test`, `structtest` 19/19, `phase8test` 19/19, `phase9test` 29/29); Win64 MinGW-w64 cross-compile PASS with **0 warnings**.

## Phase 11 & 12: Ray Dream DX12 DXR 1.1, MBSIN3 Audio, 12.5 cm Scale & F-16C Combat Overhaul — Status Checklist

| Module / Feature | Status | Technical & Verification Notes |
|---|---|---|
| **Ray Dream V3 (`sink_raydream.dll`, DX12 Ultimate DXR 1.1)** | DONE | External modular DLL (`src/raydream/RayDreamApi.h`, `RayDreamDll.cpp`, `RayDreamTrace.hlsl` compiled via `dxc` SM 6.5 to `RayDreamTraceDxil.h`). Uses inline `RayQuery` compute shader + DX11/DX12 NT shared handles (`rdBindSharedTextures`). Features: Hardware RT Soft Sun Shadows, Multi-Ray RT GI with per-chunk palette albedo/emissive (`rdSetPalette`), RT Reflections, Temporal Accumulation (`prevViewProj` + `historyTex`), and up to 16 live Dynamic RT Point Lights (`lightPosRad`/`lightColor`). |
| **Dual API Launcher (`--dx11` / `--dx12` / `--raydream`)** | DONE | `src/platform/Win32Main.cpp` probes DXR Tier 1.1 adapter support via `rdCheckSupport` and presents a themed Launch Options dialog (or bypasses via CLI flags `--dx11` / `--dx12`). Auto-falls back to DX11 if hardware RT is unavailable. |
| **SSGI Temporal Denoiser & 12.5 cm Voxel Scale** | DONE | `src/render/Shaders4.h` / `Renderer4.cpp`: fixed DX11 SSGI disocclusion & shimmer; `12.5 cm` world voxel scale (`voxelScale = 0.125f`) across city/map generation (`generate_maps_12cm.bat`) and Ray Dream BLAS/TLAS updates. |
| **Encrypted External Audio Packs (`MBSIN3`)** | DONE | `src/audio/Mbsin3Archive.h/.cpp` + `src/audio/Audio.cpp`: loads external encrypted `.mbsin3` archives at runtime, keeping `archgame.exe` compact. Packs: `data/audio/f16_avionics.mbsin3` (18 tracks: F-16 Betty voice callouts, RWR tones, AIM-9 growl/lock) and `data/audio/world_sfx.mbsin3` (10 tracks: M61A1 Vulcan loop, jet/AB loops, sonic boom, AIM-9 launch, flare pop, GBU release, explosions, thunder). |
| **JSBSim 6-DoF Modular Flight (`sink_aero.dll`)** | DONE | `src/aero/SinkAeroDll.cpp` + `src/flight/AeroBridge.h`: optional 6-DoF JSBSim flight dynamics DLL loaded dynamically in Realistic/Simulator modes (`data/aero/aircraft/f16/f16.xml`), with automatic fallback to `FlightModel.cpp` in Arcade mode. |
| **F-16C War Thunder Avionics, Weapons & Hangar Matrix** | DONE | `src/game/AircraftGame.cpp` + `src/game/AircraftMesh.cpp` + `data/aircraft/f16c.acf`: AN/APG-68 radar scope, AN/ALR-56M RWR threat ring, non-intrusive Betty voice alerts, CCIP bomb sight, sleek 16-sided 3D AIM-9M Sidewinder & extracted wing GBU-12s (`pylonLive[4]` persisted per plane), bottom-docked Secondary Weapons Matrix (`L` when parked with front-center hangar camera & live spec deltas), `Space` IR seeker/fire & GBU release, `U`/`Tab` weapon switch, `E` flares, `H` airbrake, `V` camera, `X` flaps, `F9` tutorial toggle. |
| **Supersonic Sonic Boom & Over-Wing Condensation** | DONE | `src/game/AircraftGame.cpp`, `src/fx/Particles.cpp`, `src/render/Shaders.h`: tuned `f16c.acf` (`parasite_cda 0.112`, `max_q=108000`) to exceed Mach 1.0 cleanly at sea level on AB; triggers `SND_SONIC_BOOM` at `Mach >= 0.98`, 3D translucent Prandtl-Glauert vapor cone (`P.vaporCone`) + velocity-matched `WaterMist` particles (`softFade` 0.14 m) and high-G over-wing condensation clouds (`wingCloud`). |
| **Win64 Cross-Compile (`archgame.exe` + `sink_raydream.dll`)** | DONE | `archgame.exe` compiled with `x86_64-w64-mingw32-g++-posix` (0 errors); `sink_raydream.dll` compiled with DXC SM 6.5 DXIL + `-ld3d12 -ldxgi -luuid`. |
