# Changelog

## v18.7 — Official Port Release, Destructible Cargo Ships & Collision Overhaul

Verified via Linux `x86_64-w64-mingw32-g++-posix` cross-compile (both `archgame.exe` and `archgame_dev.exe` link identical `libengine.a`) and user Windows DX10 testing feedback.

### Official Maps & Catalog (`src/world/MapCatalog.cpp`, `src/game/Game.cpp`)
* Promoted **`Djen Djen Port`** (`djen_djen_port`) to the official build so it appears directly in `Select map` and loads its `prefabs.json`, `pureVoxelTerrain`, and `portEntities_` in both `archgame.exe` and `archgame_dev.exe` (scanning `dev_maps/` strictly for `djen_djen_port` if not yet moved to `maps/`).
* Standardized map display names and descriptions across `MapCatalog.cpp` and `map.json`: `Coastal City`, `Djen Djen Port`, `Desert Base`, `Oil Refinery`, `Proving Ground`, `Oran Tower` (dev), and `Test Range` (dev).

### Cargo Ships (`data/ships/cargo_ship_short.agvox`, `cargo_ship_long.agvox`, `src/game/PortEntities.cpp`)
* Replaced the legacy harbor tugboat with `cargo_ship_short.agvox` (`129×111×483`, `393,036` solid voxels, `479,265` RLE bytes) and the crane barge with `cargo_ship_long.agvox` (`129×111×627`, `484,299` solid voxels, `606,258` RLE bytes). Both remain non-drivable destructible static props.
* Fixed odd-dimension rounding stripes by exporting with pure integer math; welded the single empty z-slice seam between hull sections (`z=268` short, `z=412` long).
* Replaced opaque stone-mapped window voxels (`idx=84`, originally MagicaVoxel `_glass`) with translucent `glass_clear` (`idx=85`, `MAT_GLASS`, `2,881` voxels per ship).
* Lowered waterline draft from `pr.y = -2.0f` to `pr.y = -2.9f` so propellers and rudder housings sit submerged while the orange hull remains afloat.
* Restricted `cargo_ship_long` open-water clearance search to the harbor-basin half-space facing `MSG` / `EVER-STUCK` (preventing spawns inside piers or on the outer breakwater side).
* Corrected AGVX v1 `rleLen` header field to byte count (multiple of 3), verified across all 28 `.agvox` files against `PrefabLoader.cpp`.

### Exact Static Collision & Live Voxel Carving (`src/game/Props.h/.cpp`, `src/game/Tools.cpp`, `src/render/Renderer.h/.cpp`)
* Switched large non-vehicle static props (`solid >= 20,000`) from capped coarse box decomposition (`maxBoxes = 12` / `cap = 96`) to exact 1:1 `JPH::MeshShape` colliders (`addR = 120m`, `dropR = 145m`).
* Added `Props::carveAt()` for real-time spherical voxel cratering (with `1.35×` glass radius) on explosions (`Props::blast()` using OBB surface distance + `scanReach >= 48m`), rockets (`r=1.85m`), hammer (`r=0.65m`), and rifle (`r=0.30m`), updating both `MeshShape` physics and GPU meshes live via `meshVersion`.
* Fixed frustum-culling disappearance after destruction in `Renderer.cpp` by recomputing `bmin`, `bmax`, and `hasBounds = true` on every live prop mesh re-upload.

### Port Vehicles & Physics (`src/game/PortEntities.cpp`, `src/destruction/StructuralGraph.cpp`)
* Active roster: `semi_tractor`, `semi_tractor_red`, `man_tgx_trailer`, and `forklift_big` (replaces legacy red forklift; `telehandler` removed).
* Replaced oversized AABB collision with rotated 2D SAT OBB checks (`obbOverlap2D`); enabled destructible unoccupied vehicles/trailers with 10× impact fragility and 3-point directional carving.
* Enabled forklift vehicle lifting (`maxLiftVolM3 = 68.0f`, fixed `"rail"`/`"trailer"` substring filter, auto-engage lift on `LMB` within `5.5m`, counterweight pitch impulse).
* Allowed vehicles to shove/pass through detached `BodyTag::VoxelBody` debris rather than stopping abruptly.
* Tightened `StructuralGraph.cpp` realtime budgets and per-frame dirty-queue caps.

## Unreleased - phase 2: critical rework (vanishing building, structural model, volumetric smoke)

Same status words as above. **Nothing here is verified on Windows or a GPU, and phase 2 is not declared complete**
(`docs/KNOWN_ISSUES_AND_INCOMPLETE.md`).

### Fixed: buildings that vanish when their foundation is destroyed
* Root cause 1 (reproduced from the real code path, log `fill56.log`): when a cut-off piece was larger than the
  body limit allowed, `Destruction` converted it to <= 48 debris cubes and discarded the rest ("piece of 157839
  voxels (642 t) DISCARDED"). With the limit pre-filled a 20-storey cut lost 2,747,097 voxels (12,780 t).
* Root cause 2: when the area was unloaded while the base was cut, nothing searched for floating structures on
  reload, so a building could hang or be rebuilt without its support ("world solid voxels near the buildings 0").
* Fix: `Destruction::integrateDetach` is transactional. A piece gets a fate (body, deferred, or particles for
  pieces below 600 voxels); only voxels that were really converted are cleared; un-convertible pieces are
  re-queued. The body limit is soft (large pieces are always admitted, nothing is evicted). `VoxelLedger` counts every
  voxel and its `lost*` columns must stay 0. `seedReloadedEdits` seeds floating structures after a region reload.
  Tested: P11a-d (census of world + body voxels, independent flood fill, mutation test). `LOST 0` alone proves little: see the review fixes below.

### Structural model
* Per-member shear capacity, joint (tie) strength, stiffness-weighted load sharing, creep / sustained-overload
  wear, impact damage accumulation, graded failure with the amount of support lost. Fixed two bugs found on the way
  (curtain-wall row recount; as-built capacity calibration reset). Tested: P12a-d, P14, scenes B-D.

### Volumetric smoke (`src/fx/VolumeSmoke.*`, `Renderer::renderVolumeSmoke`)
* 3D staggered-grid gas solver (advection, buoyancy, pressure projection, vorticity, settling dust, temperature),
  voxel-world solid mask so smoke is stopped by walls and leaves through breaches, sparse bricks, mass books,
  LOW / MEDIUM / HIGH presets, automatic step-length / cap degradation under load, ray-marched compute-shader
  rendering. Explosion, concrete-dust, wood, glass-dust and fire smoke channels. See `docs/VOLUMETRIC_SMOKE.md`.
* Collapse dust is now emitted by mass (six ring emitters + one up) into the volume.
* Tested headless: P15a-f, P16a-c, scenes E, F, H. **The GPU pass has never run.**

### Fixed after the independent review (`docs/REVIEW_PHASE2.md`)
* **Crash at start-up and at every map switch** (found by the reviewer reading the code, then reproduced: `gametest` died with a segmentation
  fault, exit code 139, before the fix): `Game::syncVolumeSmoke` dereferenced the simulation's smoke object while the loader thread had not
  created it yet. The object is now created with the `Simulation`, and nothing touches it while the game is in the Loading / LoadFailed state.
* **The voxel ledger could not report a loss** (most `lost*` columns were never written, so "LOST 0" was a tautology). The dead columns are gone;
  speck purges, bake overlap and bodies deleted for leaving the world are booked; `outOfWorld` now counts as lost. The tests no longer rely on the
  ledger: they take a census (world voxels + body voxels) and an independent flood-fill audit for hanging voxels. A mutation switch
  (`Destruction::testDiscardOversized`, test only) replays the pre-fix rule, and P11d shows the test fail on it (0 % retained, 227,072 voxels lost).
* `Destruction::idle()` now includes the deferred-piece retry queue; `detachIdle()` added.
* P11 / S-A / S-I no longer depend on how busy the machine is: they step in lock-step with the worker thread until the detach pipeline is idle.
* Volumetric smoke: the smoke system is switched off on the weak-hardware (Dev Test Mode) renderer so the game keeps its classic smoke instead of
  drawing nothing; the smoke pass no longer depends on the cloud shader compiling; velocity is advected before the projection (the field that carries the
  smoke is divergence-free); mass created by the density clamp is booked (`massClamped`); a smoke point is no longer moved up to ~38 m into the nearest
  window (limit now 4 cells, else a window of its own).
* Docs: `TEST_REPORT.md`, `KNOWN_ISSUES_AND_INCOMPLETE.md`, `DESTRUCTION_PHYSICS.md` corrected (no "0 failures of 15 checks", no "P0 met" on vacuous evidence).

### Known side effects of the soft body limit
* `phase8test` check 6 (oil-refinery chain explosion) assumed the body limit is a near-hard cap (limit + 8). Since a piece is no
  longer discarded to meet the limit, its body maximum is 43-53 (limit 40) and the check fails about half the time. The test was
  not loosened.
* Test-output label: the "(N t)" printed after "largest piece" in P11 / S-A lines of earlier logs is the total mass handed to
  bodies, not that piece's mass; corrected.

### Evidence / tooling
* `labtest` selector 17 (scenes S-A..S-L with CPU preview frames and per-frame performance CSV), selector 96,
  `tools/labtest/preview.h` (CPU ray tracer; **not** the game renderer).
* New docs: `REFERENCE_COMPARISON.md`, `VOLUMETRIC_SMOKE.md`, `KNOWN_ISSUES_AND_INCOMPLETE.md`, phase-2 section of
  `DESTRUCTION_PHYSICS.md`, `PERFORMANCE_REPORT.md`, `REVIEW_PHASE2.md`.

## Unreleased - destruction / UI / audio overhaul

Base: the repository as uploaded (`ArchGame__2_.zip`, commit `8033293` in the working history).
Status words are defined in `TEST_REPORT.md`: *compiled* = builds without errors, *tested* = a headless test passes,
*verified in the running app* = seen on a real Windows + GPU run (**nothing in this list is verified that way**).

### Destruction
* **Blast-pressure propagation** (`Destruction::applySicdCollateral`): the old collateral pass scanned a bounding box
  cell by cell and spent its whole budget in the lowest layers, so "collateral damage on" and "off" gave the same
  result. It is replaced by a fixed-cost ray march from the blast centre with per-material absorption, so thick
  walls shield what is behind them and thin or brittle ones break beyond the crater. Tested (`labtest` P7a, P7b).
* **Deterministic replay**: Jolt reports contacts from several job threads in varying order; in deterministic mode
  contacts are now sorted into a canonical order (`Physics::takeContacts`: strongest approach speed first, then body
  ids and contact point). Two runs of the 30 s tower collapse are bit-identical. Tested (`labtest` P10b). Before the
  fix, both the original and the changed code failed this test. (A first version sorted by body id only and made the
  deterministic collapse far less fragmented than the original's; see `docs/DESTRUCTION_PHYSICS.md`.)
* **Stall fix for large collapses (real-time mode)**: when a collapse leaves more rubble bodies than the body limit,
  the "merge sleeping rubble back into the world" loop retried every frame and its "is it held up?" flood through
  loose voxels could take 1.4 - 3 s in one step. Baking and that loop are now bounded by wall-clock deadlines
  (`Destruction::bakeHeld`, `budgetDeadline`); deterministic mode is unchanged. Tested on the 20-storey collapse,
  2-core CPU-only machine: worst step 2.5 - 3.4 s before the fix (4 archived runs of this build), 0.10 - 0.16 s after (7 runs). The loop is
  original code; the original engine was measured once in real-time mode (133 ms, no stall), so its stall frequency
  is unknown.
* Existing structural system (load solver, pre-failure timers, pancaking, toppling, energy-budget crush), the 12
  material table, debris sleeping and the SICD settings were kept; they are described in
  `docs/DESTRUCTION_PHYSICS.md`. No second physics engine was added.

### Development laboratory (development build only)
* `dev_maps/destruction_lab`: flat 2 km x 2 km terrain, zones A-F, 20-storey reinforced-concrete tower (79.8 m), 62
  structures, 11.05 M solid voxels. Generated by `tools/mapgen/destruction_lab.py`.
* Dev-only gating by the map catalog, the loader and a separate executable flag; `devgatetest`.

### UI
* New UI core (`src/ui/Ui.*`): Inter typography, rounded surfaces, soft shadows, hover / press motion, vector
  icons, keyboard + controller focus navigation, tooltips.
* Redesigned main menu, map selection, briefing, pause menu, loading screen and Options tabs; the development
  build adds a badge, a Destruction Lab tile and the Debug / SICD tabs; the official Options show a reduced
  destruction page.
* Brand logo and orange palette unchanged.
* `tools/uipreview`: UI geometry dump + software rasterizer for GPU-less review.

### Audio
* Audio scenes `MainMenu`, `Loading`, `Gameplay`, `Paused`, `Silent` with an explicit rule table. The main menu
  no longer plays world ambience (the cause: the ambience update ran in every game state).
* Separate music bus; `music`, `music_mute`, `ui_mute` settings, persisted; new navigation / confirm / open
  interface sounds. Tested (`audiotest`, `menuaudiotest`).

### Repository, documentation, tooling
* New `README.md`; the previous README is kept as `docs/HISTORY.md`.
* Added `docs/` (architecture, build, testing, editions, physics, lab, UI/UX, audio, assets, licenses,
  contributing, troubleshooting), `CREDITS.txt`, the OFL texts of the two fonts.
* New test programs: `labtest`, `devgatetest`, `audiotest`, `menuaudiotest`.
* `tools/package/package_build.py`: assembles and verifies the official and development packages and the
  source-changes archive.
* `tools/gametest` now finds pause-menu buttons by id instead of fixed pixel positions.

### Known limitations
See `TEST_REPORT.md` and the final report. In short: nothing was run on Windows / a GPU; the runtime `data/` packs
are not in the repository; the voxel size is 12.5 cm, not 10 cm; the structural model had no shear / stiffness /
connection-strength fields (phase 2 added them).
