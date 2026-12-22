# Known issues and incomplete items

## Phase 3 (read this first)

**Phase 3 is NOT declared complete.** The order makes success conditional on actual gameplay, and none was run.

### Not verified at all

| Item | Why | Consequence |
|---|---|---|
| Anything in the running Windows game: doors, the [E] prompt, the elevator, the new collapse, the smoke changes | No Windows and no GPU in the build environment. Under Wine (Ubuntu's own package) the real executable reached D3D11 device creation on a software device and then failed in Wine's HLSL compiler (vkd3d-shader) on the first UI shader. Microsoft's `d3dcompiler_47.dll` was requested and has not been supplied. | How any of it looks, sounds and performs in the game is unknown. No gameplay video exists (Part K). |
| S6, the DX11 GPU smoke pass | Same | The shader passes glslang's HLSL front-end (63/63 entry points) - not FXC, not a GPU run |
| The drawn [E] prompt, the elevator HUD and the developer panel | Same | Their layout and readability are unknown; only the targeting logic is tested |
| Teardown / reference footage comparison | No footage could be watched here | "Teardown-level" is not claimed |
| The use-after-free fix for `/clear`, `/reset` and the tutorial restarts | That path needs the running game | Compiled and reviewed only |

### Known defects and limits

| Item | Detail |
|---|---|
| Crush-down speed | After a base failure the first storey drop is fast (about 5.7 m/s at +1 s), then the tower comes down by joint failures, tilting and sliding at about 1 m/s. A real 20-storey demolition takes roughly 7-10 s; this takes longer. The crushing energy per storey has not been calibrated against real demolitions. |
| Collapse build time | Building the joints and segments of a 5.5 M-voxel tower takes 1.2-2.1 s of wall time (1.2-1.6 s in the final runs) on this 2-core machine, on a worker thread. The building waits that long before it moves (wall time, not simulated time). |
| Smoke solver spikes | 70-120 ms steps at the largest collapses in the final runs on this machine (160 ms in an earlier run; CPU solver). The automatic degrade makes them rarer, not shorter. |
| LOW vs MEDIUM segmentation | On the Lab tower both give a 3 × 2 bay grid (the tile sizes round to the same count). They differ in the presets, not in the segments. |
| P11a residual | Before the review fixes, one P11a run ended at UNEXPLAINED -1756 (over-booked by about 0.03 % of 6 M); other runs ended at 0. Every run after the fixes ended at 0. The run is not deterministic (body-limit fillers, worker timing). No specific cause was identified, so the problem is not shown to be gone. |
| Doors and voxel-only systems | Rifle bullets and the hammer neither damage nor stop a door. The bots' sight and shots go through closed doors. Water flows through them. Blasts break doors, and a door whose wall is destroyed falls. |
| Release timeout | When an assembly's release wait runs out, colliders of chunks that still hold static material are removed until their rebuild arrives; things on the storey below can drop briefly (review finding 15, not fixed). |
| The elevator exists only in the Lab | The 20-storey tower is development content. The official maps have no tower with a lift shaft. |
| Elevator model limits | Lumped ropes (no waves along them); no guide-shoe colliders; rails do not bend; debris on the car roof does not load the ropes; shaft B has no car. |
| Controller on foot | Walking on foot with a game controller was not supported before phase 3 and still is not; only the use button (X) works. |
| Furniture doors | Wardrobe and cupboard doors still snap open (not converted to hinged bodies) |

## Phase 2 (unchanged below)

Read this before the test report. Order: what blocks a "complete" verdict, what is missing, then smaller defects.

**Phase 2 is NOT declared complete.** The performance criterion (section 10 of the order) is not met on the machine
that built this, and nothing in this delivery has been run on Windows or on a GPU. Nothing below is "Verified in
running app".

## Not verified at all

| Item | Why | Consequence |
|---|---|---|
| Anything in the running Windows game | No Windows, no GPU in the build environment. Both `.exe` files were cross-compiled and linked, never started. | Every statement about how the game *looks* or *runs* on Windows is unverified. |
| The volumetric smoke render pass (`kVolSmoke` + compositing) | It has only passed a Slang HLSL front-end check, which is not `D3DCompile`. If the shader fails to compile on the player's machine the game logs it and falls back to billboard smoke. In the normal (non-Dev-Test-Mode) renderer the pass is **on by default** although it has never run. | Look, brightness, cost and ordering of the pass are unknown. Options -> Video -> Smoke Quality -> Classic turns it off. |
| Comparison with Teardown / mod footage | No footage could be viewed (see `REFERENCE_COMPARISON.md`). | "Teardown-level" is not claimed. |
| Frame rate on any real machine | Measured on 2 CPU cores with no rendering. | No 60 FPS (or any FPS) claim is made. Render time was not measured at all. |
| The structural / smoke fixes against the **pre-fix commit** | The P11 mutation switch (`testDiscardOversized`) replays the old rule; the old commit itself was not rebuilt and rerun. | The "pre-fix loses the building" evidence is the earlier reproduction logs (`fill56.log`, `away54.log`) plus the mutation test. |
| Windows build of the final source | See `TEST_REPORT.md` section "Final builds". | |

## Acceptance criteria of the order against what was achieved

| Criterion | State |
|---|---|
| **P0 a building never vanishes when its base is destroyed** | **Met in the headless simulation, not seen in the running game.** Evidence: a census of (world voxels + body voxels) against what the cut left standing (P11a 99.9 %, P11b 100.0 %, P11c 80-82 %, S-A 85.2 %, S-I 96.1 %), an independent flood fill showing 0 floating voxels, and a mutation test (P11d) that turns the same checks red (0.0 % retained, 227,072 voxels lost) when the old discard rule is switched on. The remainder in P11c / S-A / S-I is material that the collapse itself then crushed (body-side destruction); it is real destruction, but **it is not booked in the ledger**, so the census is the only measure of it. |
| P0 geometry preservation | **Partly.** The ledger (`lost*`) is 0 in every scene, but it only covers the hand-over from the world to bodies / particles. Voxels destroyed afterwards by impacts and crushing are not counted as "lost" (they are removed from the bodies). In S-A, 14 s after the cut, 85 % (default quality) and 79 % (destruction quality 3) of what the cut left standing was still in the world or in bodies; the rest had been crushed to dust. Whether that is physically right for a 20-storey concrete tower falling on itself is **not established**. |
| P0 structural failure by damage location | Met in tests (P12-P14, S-B/C/D). |
| P0 smoke interacts with the environment (room, hole) | Met in the simulation (P15, P16, S-H: 0.000 % outside the closed room before the blast; 15.5 % outside 12 s after the wall was blown out, 94 % of it on the blown wall's side). **Render unverified.** |
| P1 progressive collapse, material fracture, debris | Tested, with a clear weakness: **hang time** (below). |
| **P1 performance** | **Not met** on the build machine for the largest collapses (`PERFORMANCE_REPORT.md`): scene A has 50 % of its frames over 16.7 ms and 1.8 % over 100 ms (default quality); at destruction quality 3, 35 % over 100 ms. Smoke steps cost 25-35 ms at LOW with ~30,000 active cells and run on the main thread. Auto-degrade makes them rarer, not shorter. |
| P1 replay | Deterministic replay of the 30 s tower collapse is bit-identical (P10b). |
| P2 visual quality | Not established (no GPU render, no footage). The pictures in `Evidence/Phase2/` are a CPU ray tracer on the simulation state. |

## Incomplete work

1. **Hang time (the most visible defect).** After the base of the 20-storey tower is removed, the first bodies are
   handed over after about 1 s of simulated time, but the large upper block (3.9 M voxels) is only detached
   at about 9 s of simulated time (S-A at the default quality: hand-over idle after 16.0 s; at destruction quality 3:
   20.4 s and 122 s of wall time). The cause is the time-sliced search for floating structure (3-12 ms per frame
   depending on the quality setting), not the piece builder (0.5-1.3 s even for 30 M-cell grids). In the preview
   pictures the tower stands visibly unsupported for several seconds. The structural solver does fail elements on the
   way, but the detach is late. Not fixed.
2. **Search cap.** The floating-structure search is capped at 12 M voxels per search; structures above that are
   treated as supported. Not tested above that.
3. **Reload seeding.** After a cut area is unloaded and reloaded, floating structure is searched from at most 40,000
   seeds (every 4th column). Tested for one region only (P11b), not for several.
4. **Body limit is soft.** The limit is never allowed to discard a piece, so a large collapse exceeds it (659 bodies at
   a limit of 40 in a test). By design, but the cost grows with the body count.
5. **Smoke solver hitch.** A step costs about 1 microsecond per active cell (including its halo bricks): 25-30 ms at
   30,000 cells on the build machine, on the main thread. Not done: run the step on the job pool with double-buffered
   published fields, slice a step over several frames, trim the halo to the bricks that smoke can reach.
6. **Sealed-room pressure solve.** In a room with no open face the Poisson problem has no solution when a divergence
   source is present. The iteration stays bounded and the room still holds its smoke (blocked faces carry no flux),
   but the projection is not converging there.
7. **Resolution.** One cell is 1.0 / 0.75 / 0.5 m at LOW / MEDIUM / HIGH. A wall thinner than a cell blocks flow when it
   covers 85 % of the cell; a one-voxel gap or a diagonal wall is not represented exactly.
8. **Smoke compositing** uses opaque depth only, so smoke is drawn over water and translucent surfaces; LOW renders at
   quarter resolution and upsamples. Unverified on a GPU either way.
9. **Soot deposit** on surfaces where smoke touches (a feature of the community smoke mod): not implemented.
10. **Debris impact dust and fracture dust** (`FxType::Break`, `Impact`) are still billboard puffs; only explosions,
    collapses and fires feed the volume.
11. **Plume height.** A window is 36-56 m high; a very tall plume is cut at its top.
12. **Rigid fall of large frames** (see `DESTRUCTION_PHYSICS.md`): a 10-storey frame often falls as one body;
    progressive break-up on the way down is limited to bodies that hit something.
13. **Weak scene thresholds.** S-H passes when more than 3 % of the smoke has left the room (measured 15.5 %); the
    mass-ratio check of S-K is trivial; the energy bar of S-J is low. They show that the effect exists, not how large
    it should be.
14. **Scenes G and K only partly mirror the order's text.** G (material comparison) is covered by P6 (12 materials,
    one blast); no capture sequence was made for it.
15. **Scene S-D** runs in deterministic mode (inline jobs): single steps up to 3 s are an artefact of that mode.
16. **`VoxelWorld::takeEdited() const`** mutates a `mutable` set (and `get` a one-chunk cache): single-thread only.
17. **Reviewer.** The independent review (section 14 of the order) was done by a second agent of the same product
    family (a general-purpose Claude agent), **not by "GPT-6.3 Astra"** - no such model is available here. It found
    15 points, one of them a start-up crash (F1) that is fixed; see `REVIEW_PHASE2.md`.

## Smaller known defects

- At LOW the smoke halo round thin walls (about one cell, 1 m) is visible in the pictures (resolution, not leakage;
  tested at zero leakage).
- The preview renderer draws smoke without the noise erosion the GPU shader has, so smoke in the pictures looks
  smoother and more "blobby" than it would in the game.
- Smoke auto-degrade is wall-clock driven, so performance runs are not reproducible; it is off in the correctness
  scenes and in P15 / P16.
- The old regression suites that fail for missing data (`gametest` 2, `phase6test`, `tutorialtest`, ...) fail the same
  way as before this work (`TEST_REPORT.md`).
- `SINK_Director` (an unrelated tool target) fails to link on Windows (`d3dcompiler`); it is not part of either build
  and failed the same way before this work.
