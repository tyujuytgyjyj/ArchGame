# Testing

Every test is a headless console program that links the real `engine` library (no GPU, no window). Exit code 0 =
all checks passed. Build them with the normal CMake build; run from the repository root so `maps/`, `dev_maps/`
and `data/` resolve. The results of the run that accompanies this overhaul are in `TEST_REPORT.md`
(Implemented / Compiled / Tested / Verified-in-running-app labels).

## Programs

| Program | Usage | What it checks |
|---|---|---|
| `worldcheck` | `worldcheck <world>` | loads a world with the engine loader and validates structure, grades, supports, POIs |
| `destructiontest` | `<world> [low]` | scripted destruction scenarios: no NaN, no tunnelling, body caps, budgets |
| `structtest` | `<world>` | structural realism certification: stability certificate, pancake, topple, timing modes, effects switches |
| `collapsetest` | `<world>` | overturning, progressive pancaking with momentum transfer, creaks, dust, no floating blocks |
| `gametest` | `<world>` | the real `Game` with scripted input: menus, player, all tools, FX, audio mixer, HUD |
| `phase6test`, `phase8test`, `phase9test` | see headers | company/sandbox modes and vehicles; map catalog and objectives; interiors and furniture |
| `hydrotest`, `watertest`, `weathertest` | `<world>` | water / tsunami, shallow-water solver, weather and lightning |
| `keybindtest` | `<src> <world>` | every action is bound, rebindable and reachable |
| `flighttest`, `arcadeflighttest` | | flight models and the arcade instructor |
| `tutorialtest` | `<world>` | runs the 12-stage tutorial headless |
| `texturetest` | | texture pack, tiers, fallback |
| **`audiotest`** (new) | | audio scenes, buses, mutes, held voices, no leaks, buffer safety (10 sections) |
| **`menuaudiotest`** (new) | `<world>` | the real `Game` through Loading, MainMenu, Playing, Pause, MainMenu: rendered RMS and voice counts per state |
| **`devgatetest`** (new) | | official vs development edition: dev-only map registration and refusal paths (18 checks) |
| **`labtest`** (new) | `<lab dir> [n]` | destruction, structural and volumetric-smoke acceptance tests P0-P16 below; selector `17` runs the evidence scenes S-A..S-L, selector `96` renders one CPU preview frame |
| **`mechtest`** (phase 3) | `<lab dir> [scripts dir] [filter] [csv dir]` | the Lua host and sandbox (L1-L2), smoke event profiles (SP1-SP2), real doors (DR1-DR9), the traction elevator (E01-E19, including the real player riding it); writes a CSV of the elevator state per test. Filter `VIS <dir>` renders headless preview frames of the elevator and doors instead |
| **`shadercheck`** (phase 3) | `tools/shadercheck/run.sh <shadercheck> <out> [--dx10]` | writes every renderer entry point as `Renderer::compile` assembles it and compiles it with glslang's HLSL front-end to validated SPIR-V. **Not FXC, not a DX11 run** |
| `uipreview` | `<world> <out> [w h [dev]]` | not a pass/fail test: dumps every screen's UI geometry for the preview renderer |

## Destruction acceptance tests (`labtest`)

Run against `dev_maps/destruction_lab` (62 structures, a 20-storey tower).

| Test | Criterion |
|---|---|
| P0 | the lab loads and contains the 20-storey tower |
| P1 | structures stand undamaged: tower minimum safety factor, every structure solves stable, all multi-storey frames SF >= 1.5 |
| P2 | 10 idle minutes: no structure fails by itself |
| P3 | removing one column keeps the collapse local (< 25 % of elements, no crushing of storeys) |
| P4 | removing three columns fails more elements than one |
| P5 | weight-based failure: a 1.8 t car on a slab changes nothing; 20 kt makes it fail, with a delay |
| P6 | 12 materials: the same blast on identical panels removes materially different amounts, ordered by hardness (soft >= 95 %, hard <= 10 %) |
| P7a | collateral damage on removes more voxels than off, and only within the processing distance |
| P7b | a thick wall shields: a partition behind 0.5 m of reinforced concrete loses far less than one in the open |
| P8 | secondary collisions: removing a whole storey drops the block above; >= 10 floors fail, a crush / pancake event occurs, >= 20 physics impacts with > 10 MJ, > 1000 voxels removed after the cut, the storeys below lose >= 5 % of their voxels |
| P9 | debris falls asleep after settling and wakes when a blast reaches it |
| P10a | the debris limit takes effect (peak fragments differ between limit 0 and 100) |
| P10b | deterministic replay: two runs of the 30 s collapse agree bit for bit (voxels, pieces, bodies, positions, velocities) |

### Phase 2 additions (vanishing building, structural model, volumetric smoke)

| Test | Criterion |
|---|---|
| P11a | tower base removed while the body limit is already full. The test steps in lock-step with the destruction worker until the hand-over is done, then takes a **census**: (world voxels + voxels inside bodies, filler bodies excluded) / (voxels before the cut - voxels cut) >= 0.90, ledger `LOST` 0, largest piece >= 100,000 voxels, an **independent 6-connected flood fill** from the ground finds <= 1 % hanging voxels at hand-over and at the end (0 before the cut), no body is non-finite or outside the world |
| P11b | base cut while the area is unloaded, then reloaded: the same census and flood-fill criteria (largest piece >= 300,000 voxels). The test waits until the hand-over really happened before it measures |
| P11c | six bases removed at once (more pieces than the body limit): retained >= 0.70 (the collapse already running crushes some), >= 6 pieces, <= 2 % hanging |
| P11d | **mutation test**: the same scenario as P11a with `Destruction::testDiscardOversized` (replays the old rule "over the body limit -> turn the piece into <= 48 debris cubes after its voxels were cleared"). It passes only if P11a's criteria **fail** (retained < 0.5, lost > 0). It shows that the P11 criteria are able to go red; the pre-fix commit itself was not rebuilt |
| P12a-d | per-member shear capacity and joint strength exist and start undamaged; sustained overload wears a member down until it fails; an overloaded tie breaks and cuts the load path; impact damage accumulates in the struck member |
| P14 | graded column loss: 1 / 3 / 6 / 10 columns fail 1 / 10 / 32 / more elements over a growing number of storeys |
| P15a-f | smoke in a closed room (opened by burning, or by a blast), at LOW / MEDIUM / HIGH: the closed room holds the smoke (no leak through intact walls), the hole lets it out, mass books balance within 0.2 %. Auto-degrade is switched off in these tests so the numbers do not depend on machine speed |
| P16a-c | the same with a real concrete room blown open with the engine's own explosion and the smoke bound to the voxel world |

### Evidence scenes S-A .. S-L (`labtest <lab> 17 <letters> [smoke 0/1/2] [outdir] [destruction quality]`)

Each scene is a *test* (it prints PASS/FAIL against positions, voxel counts, masses, element states, smoke
books) *and* an evidence generator (CPU-preview frames at before / impact / +1 / +3 / +5 / +10 s plus a per-frame
performance CSV). Scenes: A foundation removal of the 20-storey tower, B single column, C six columns, D storey cut,
E blast through a brick wall, F 9 m large explosion, G material comparison (covered by P6), H smoke in a room then a
wall destroyed, I full demolition of five buildings, J 65 t block dropped 15 m on a building, K 1 vs 6 blocks of
debris weight on a roof, L six destroy-again cycles (stability, memory, time). Common checks in every scene: the
voxel ledger `LOST` is 0 (the ledger covers only the hand-over from world to bodies / particles - see `DESTRUCTION_PHYSICS.md`; S-A and S-I additionally run the census and the flood fill of P11), no body is NaN, buried or flung, smoke books balance within 0.2 %, active smoke cells
stay under the preset cap, particles stay under the limit.

The CPU preview (`tools/labtest/preview.h`) is a ray tracer over the real simulation state. **It is not the game's
renderer and not a game capture**: flat shading, no smoke noise erosion, no particles, no GPU.

Also printed, for information only (no pass / fail): step-time statistics of the 30 s collapse (average, p50, p95,
p99, max, steps over 16.7 ms / 100 ms / 1 s, the breakdown of the slowest step and the slowest call of every
destruction phase), once in **deterministic mode** (jobs inline, no wall-clock budgets: total CPU work) and once
in **real-time mode** (`labtest <lab> 11`: worker threads and budgets, as in the game). **These are CPU-only
timings on a 2-core machine with no rendering**, not frame rates; the real-time run varies from run to run.

### Phase 3 additions

See `docs/TEST_REPORT_PHASE3.md` for the results and the mapping from the order's tests (D1-D7, S1-S6, E1-E8, door tests) to these programs. In short:
- `labtest` S-A / S-M are run at MEDIUM and at LOW, and the D6 books must close to UNEXPLAINED 0.
- `mechtest` covers the doors, the Lua host, the elevator, smoke profiles and smoke in the shaft.
- `shadercheck` covers the HLSL.

## What these tests do **not** show

* Nothing was run on Windows or on a GPU: D3D11 rendering, shader compilation, real input devices, window
  handling, video playback and real audio output are **not verified**. This includes the volumetric smoke
  ray-march pass (`kVolSmoke`), which was only checked with a shader front-end and cross-compiled.
* The UI pictures are software rasterizations of the UI layer (`docs/UI_UX.md`), not screenshots of the game.
* The ledger cannot see voxels destroyed *after* hand-over (crushing, impact fracture of bodies); only the census shows them.
* S-H (smoke vents out of a blown wall) passes at > 3 % of the smoke outside; S-K's mass-ratio check and S-J's energy bar are weak.
* P3 / P4 are weak discriminators: removing three columns of the 20-storey tower fails 530 elements against 521 for
  one (the tower's frame is strongly redundant - the load re-routes through the slabs and walls), so P4 passes
  on a margin of a few percent. It shows that the progressive effect exists, not that it is large.
* Listening tests are not possible here; audio is verified by rendering the mixer to a buffer and measuring it.
* The destruction collapse outcome in normal (non-deterministic) mode depends on machine speed (wall-clock
  budgets); thresholds in P8 were chosen with margin over that variation, and P10b removes it.
* Flight, texture, tutorial and other suites that need the external `data/` pack cannot pass without it
  (`docs/ASSETS.md`); their results are reported as environmental, never as passes.
