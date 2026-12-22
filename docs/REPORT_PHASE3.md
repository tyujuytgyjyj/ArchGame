# Phase 3 engineering report: collapse, smoke, doors, elevator

Branch `phase3-collapse-smoke-elevator`, built on the accepted phase-2 commit `b174b46`. Numbers come from `docs/TEST_REPORT_PHASE3.md`.

## Verdict

**Phase 3 is not declared complete.** The order says to "only declare success after the actual gameplay demonstrates the required result". No gameplay was run, for three reasons:
- the build environment has no Windows and no GPU;
- the game's shaders cannot be compiled by Microsoft's compiler here (`d3dcompiler_47.dll` was requested and has not arrived);
- consequently no in-game video exists.

What exists:
- The Windows executables (official and development) are cross-compiled and linked.
- The simulation is tested headless with the game's own classes. That covers the structure, the voxel books, the smoke solver, the doors with their Jolt bodies, the Lua host, the elevator, and the real player controller riding the elevator.
- All 63 shader entry points pass an independent HLSL compiler (glslang), which is not FXC.
- Headless software previews of the real simulation state are labelled as such.

## Status by part

Labels: **Implemented** (code exists) · **Compiled** (Linux engine + Windows cross-build) · **Tested** (automated headless test passes) · **Previewed** (headless CPU picture of the real state, not the game renderer) · **Not verified on Windows / GPU / in gameplay** (applies to everything below).

| Part | What | Status |
|---|---|---|
| A destruction | Collapse as a jointed structure: storey × bay segments, breakable joints with real strengths, stress check per sub-step (N, V, M, T), damage accumulation, crushing, contact crushing, crush front | Implemented, compiled, tested (S-A, S-M at MEDIUM and LOW; S-B, S-D, S-J; suite), previewed |
| A | Scenarios A-F of the order | Rerun in phase 3: single column (S-B, P3), foundation (S-A), asymmetric (S-M), multi-column (P4), upper-floor impact and secondary damage (S-J, P8), complete failure (S-A, S-D). The phase-2 scenes S-C (multi-column, with pictures) and S-I (five buildings) were not rerun. |
| A | "Do not artificially delay" | Release about 1 s of simulated time after the cut (phase 2: 3.5 s); the old staged timer is off. The crush-down that follows is slower than a real demolition (see limits). |
| B geometry and mass | Zero unexplained voxels | Tested: P11a and S-A (MEDIUM and LOW) end with UNEXPLAINED 0. Three real leaks found and fixed (stale rebuilds, chunks created mid-run, bake resampling). |
| C smoke | Audit of `SmokeField` (10 questions) | `docs/SMOKE_AUDIT_PHASE3.md`. It had no GPU pass at all, despite a code comment claiming one. |
| C | Dev build could never show the volumetric smoke (it forced Dev Test Mode) | Fixed (standard renderer; `--dev` keeps the weak mode). Compiled; not run. |
| C | Closed room / breach | Tested (S-H, P15, P16). Closed doors now block smoke (DR5, E18). |
| C | Material profiles | 9 named event profiles; brick dust is red-brown (a conservative sub-density); glass and plaster are fine powder. Tested in the solver and the packed texture (SP1, SP2). The shader change is shader-checked only. |
| C | LOW stays volumetric | Yes: the LOW preset selects volumetric LOW (1 m cells); classic billboards only by explicit choice, a failed shader, or Dev Test Mode |
| C | S6: the real DX11 GPU pass | **Not done.** No Windows or GPU here; FXC unavailable. |
| D/F/G/H elevator | Traction elevator with 6 elastic ropes, hitch springs, sheave, capstan slip, motor and drive, brake, counterweight, compensating chains, governor, progressive safety gear, buffers, landing and car doors, 11-state controller, collective dispatch, obstruction, interlocks, structure checks, sounds, HUD indicator, machine-room inspection | Implemented, compiled, tested (E01-E22: including the player riding at 30, 60 and 144 fps and nobody staying trapped), previewed |
| E doors | Voxel door leaves become real doors with moving collision, swing, obstruction, locks, blast blow-off, smoke blocking, sounds | Implemented, compiled, tested (DR1-DR10), previewed |
| E prompt | "[E] Open Door / Close Door / Call Elevator / Select Floor N / Inspect Machinery", fading, state-dependent, the player's key or the controller's X | Implemented, compiled; the targeting is tested (DR2, E19). The drawn prompt has not been seen. |
| Lua | Evaluation, sandboxed Lua 5.1.5 host, 5 scripts on real engine APIs (scripts decide, C++ acts) | Implemented, compiled, tested (L1, L2) |
| H mechanism lab | `/elevator` console + live panel: motor torque, car load, counterweight, ropes, brake, safety gear, governor trip, door obstruction, car position, floor selection, power, motor failure, scripted tests | Implemented, compiled; Development build only. The console and panel have not been used in a running game. |
| I performance | Measured headless (see test report); no FPS claim | Partly. The worker build of a 20-storey collapse takes 1.2-2.1 s of wall time on 2 cores, and the smoke solver has 70-160 ms spikes at the largest collapses. |
| K recordings | Not possible without a running game. Delivered instead: labelled headless previews (contact sheets) and plots of the recorded elevator state | Labelled as previews and simulation, not gameplay |

## Independent review

A separate agent reviewed the phase-3 commit (no GPT-6.3 Astra agent was available). It found 18 issues; all were acted on and two are documented as not fixed (`docs/REVIEW_PHASE3.md`). The serious ones:
- a use-after-free on `/clear`, `/reset` and the tutorial restarts;
- kinematic bodies moved per rendered frame instead of per physics step;
- three Lua sandbox escapes;
- unchecked script results used as indices;
- elevator dead ends.

After the fixes: 33/33 regression tests, 38/38 mechanism tests and all scenes pass, with the voxel books at zero.

## Engine decision: Jolt stays

Replacing the physics engine was allowed with a reasoned comparison. Jolt (MIT) already provides everything this phase needed:
- `FixedConstraint` with readable impulses (`GetTotalLambdaPosition/Rotation`), which is how joint forces are measured;
- breakable constraints removed at run time;
- collision group filters per assembly;
- kinematic bodies driven by `MoveKinematic` (car, counterweight, doors);
- `CharacterVirtual`, with ground velocity, for riding the car;
- shape queries for door obstruction;
- deterministic stepping.

The alternatives each fall short:
- PhysX 5 (BSD-3) and Bullet (zlib) would add a second integration with the same features and none of the voxel work.
- Havok is commercial.
- Jolt's own `PulleyConstraint` keeps a fixed total rope length between two bodies. It cannot model six separately elastic ropes, per-rope breakage, capstan slip on a driven sheave, or the motor and brake.

So the elevator machine is a dedicated 1-D multi-body model (sheave, rope travel, car, counterweight) integrated at 1/1200 s, coupled to Jolt through kinematic bodies. The ropes are drawn as position-based (XPBD-style) chains; the chains are visual, and the tensions come from the elastic model. A half-integrated second engine was not added.

## Main defects and limits (details in `KNOWN_ISSUES_AND_INCOMPLETE.md`)

- Nothing has been run on Windows, a GPU or in gameplay, so there are no videos, and S6 is not done.
- The crush-down after a base failure is slower than a real demolition. The centre of mass falls about 1 m/s after the first storey drop, and the crushing energy per storey is not calibrated.
- The collapse build on the worker takes 1.2-2.1 s of wall time (1.2-1.6 s in the final runs) on this 2-core machine (not simulated time). Smoke solver steps reach 70-120 ms at the largest collapses in the final runs (160 ms in an earlier run).
- On this tower, LOW and MEDIUM produce the same 3 × 2 bay grid (the tile sizes round to the same count). They differ in the presets, not in the segmentation. Both close their books to zero.
- Walking on foot with a game controller was not supported before and still is not; only the use button (X) was added.
- The elevator exists only in the Lab's tower (Development build); the official maps have no 20-storey tower.
- Interior furniture doors (wardrobes) still snap open.
