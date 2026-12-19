# ArchGame - Test Report

This report has two parts. **Part A (phase 2)** covers the critical rework of destruction, structural collapse and smoke and
is the current state. **Part B (phase 1)** is the report of the earlier overhaul, kept for the parts that did not change
(UI, audio, packaging, regression suites); where phase 2 superseded a statement in it, the statement is marked.

Everything below was produced by running the code in this repository. Numbers are copied from the logs in `Evidence/`
(in the delivery) - none were edited or estimated.

---------------------------------------------------------------------------------------------------------------------

# Part A - Phase 2 (critical rework)

## A.0 Verdict

**Phase 2 is not declared complete.** The acceptance table is in `docs/KNOWN_ISSUES_AND_INCOMPLETE.md`. In short:

| | |
|---|---|
| Building persistence after base removal (P0) | **Met in headless simulation tests**; never seen in the running game |
| Structural failure by damage location (P0) | Met in tests |
| Smoke interacts with rooms and holes (P0) | Met in the CPU simulation; the GPU render pass **never ran** |
| Progressive collapse, fracture, debris (P1) | Tested; a clear weakness remains: the upper block of a base-cut tower hangs in the air for seconds ("hang time") |
| **Performance (P1)** | **Not met** on the build machine for the largest collapses |
| Anything on Windows / a GPU | **Not verified**: compiled and linked only |

Status words are the same as in Part B. Nothing here is "Verified in running app".

## A.1 What was run, with what, and what it is evidence of

| Kind of evidence | Source | What it is |
|---|---|---|
| Headless simulation output | `labtest` P-tests and S-scenes (real engine library, no window) | Real engine state: voxel counts, body counts, masses, positions, structural element states, smoke fields |
| CPU preview pictures | `Evidence/Phase2/sheets/*.png` | A CPU ray tracer over that state (`tools/labtest/preview.h`). **Not** the game's renderer, **not** a game capture, no GPU. Every sheet carries that caption |
| In-game capture / recordings | none | **None exist.** No Windows, no GPU, no Wine in the build environment. No recording of destruction, smoke or the foundation-failure case was made |

Machine: Linux x86-64, 2 vCPU, no GPU. Native build Release `-O3`; Windows cross-build with zig 0.17.1.

## A.2 Labtest suite on the final code (`Evidence/Phase2/logs/suite_phase2_c.log`)

One complete run: **33 PASS, 0 failures** (P0-P10, P11a-d, P12a-d, P14, P15a-f, P16a-c; P10b bit-identical).

| Test | What it proves | Result |
|---|---|---|
| P11a | tower base removed while the body limit is full: census (world + body voxels) / what the cut left standing | 99.9 % retained, 0 lost, 0 hanging (independent flood fill), 157,839-voxel piece |
| P11b | base cut while the area is unloaded, then reloaded | 100.0 % retained, one body of 323,528 voxels, 14 voxels left in the world |
| P11c | six bases at once, more pieces than the body limit | 81.2 % retained in this run (79.9 % and 82.2 % in two others; the rest crushed by the collapse already running), 0 hanging |
| P11d | **mutation**: pre-fix discard rule switched back on | 0.0 % retained, 227,072 voxels lost: the test **can** fail |
| P12a-d | shear / joint strength, creep, tie break, impact damage | pass (e.g. column wears down and gives way after 4.8 s of sustained overload, not at once) |
| P14 | graded column loss | 1 / 3 / 6 / 10 columns fail 1 / 10 / 32 / 50 elements over 1 / 2 / 3 / 3 storeys |
| P15a-f | smoke in a closed room, opened by burning or by a blast; LOW / MEDIUM / HIGH | closed room keeps 92 % of the smoke inside, **0.000 % outside**; after opening 5-28 % of the smoke made is outside, none through the intact walls |
| P16a-c | a real concrete room blown open by the engine's explosion | closed 8 s: 94 % inside, 0.000 % outside; wall 2304 -> 2175 voxels (36 open positions); 24-30 % outside after the blast |
| P8 | secondary collisions | 2227 impacts, 1634 MJ, 314,501 voxels removed after the cut, 38 pieces, 4751 of 5968 elements failed |
| P10b | deterministic replay of the 30 s collapse | bit-identical (962,229 voxels, 38 pieces, 136 bodies) |

P3 (one lost column) now fails 1 of 5968 elements on 1 storey; P4 (three columns) 10 elements on 2 storeys. The phase-1 numbers
(522 / 531) in Part B were produced by the old model.

**How P11 is measured.** The test steps in lock-step with the destruction worker until the hand-over has happened, takes a census, and
checks the world independently with a flood fill from the ground. It does not rely on the voxel ledger, which cannot see voxels
destroyed after hand-over and was found (by the review) to be unable to report some losses. A first version of the census counted
the 45 filler blocks (6253 % "retained") and measured while the area was still unloaded; both were fixed and the run repeated.

**Label correction.** In logs written before this report, the "(N t)" printed after "largest piece" in P11 and S-A lines is the total
mass handed to bodies, not the largest piece's mass. The label is corrected in the source; the logs in `Evidence/Phase2/logs` are
unedited.

## A.3 Evidence scenes S-A .. S-L (headless simulation + CPU preview)

`labtest <lab> 17 <letters>`. Each scene prints PASS/FAIL against positions, voxel counts, masses, element states and smoke books,
writes 6 preview frames (before / impact / +1 / +3 / +5 / +10 s from one camera) and a per-frame performance CSV.
Logs: `final_scenes_low.log` (A-K at LOW smoke), `final_scene_D_medium.log`, `final_scene_L_fresh.log`, `final_scene_A_dq3.log`.
**All 12 runs PASS**; scene G (material comparison) is covered by P6 (12 materials), no capture sequence was made.

| Scene | What happened (real numbers) |
|---|---|
| A foundation of the 20-storey tower removed | 7,315,590 voxels, 1,797,393 cut. First body at 1.0 s sim; hand-over idle after 16.0 s sim (30 s wall). 85.2 % of what the cut left standing is still world or body voxels at idle (world 5,600 + bodies 4,695,852); LOST 0; flood fill: 0 hanging before, at idle and at the end. At destruction quality 3: idle after 20.4 s sim / 122 s wall, 76.9 %, 368 bodies at the end, 0 hanging. Retained over time (default quality): 100 % to 4 s, 96 % at 6-10 s, 85 % at 13-14 s |
| B single column | 1 column cut, 1 element failed, 1 piece |
| C six columns | 32 elements failed on 3 storeys, 26 pieces, 11 impacts |
| D storey cut | 4748 of 5968 elements failed on 20 storeys, 2212 impacts (1633 MJ), 147 bodies (13,347 t); the cap check passes (it failed in the author's earlier log: measured between emission and step, fixed) |
| E blast through a wall | the ground-floor brick wall band loses 53.2 % of its voxels, the upper storeys 0.0 %, 2 of 203 elements failed |
| F 9 m explosion | 18,873 voxels removed; smoke mass peak 2364, 45 % of the peak left at +10 s |
| H smoke in a room, wall destroyed | closed: 0.000 of 67.5 outside; the real explosion opens 66 positions; +12 s 15.5 % outside, 94 % of it on the blown wall's side; inside the three intact walls 0.0000 |
| I full demolition of five buildings | 683,440 voxels cut; 96.1 % retained at idle; LOST 0 |
| J 65 t block from 15 m | 24 physics impacts (36.1 MJ summed, largest 9.1 MJ), 5643 voxels removed, 8 of 238 elements failed |
| K debris weight | one 65 t block: 0 of 118 elements fail; six blocks (390 t): 6 fail |
| L six different buildings destroyed one after another (fresh process) | 112 bodies at the end, LOST 0; RSS 25 MB at start, 178 MB after the sixth; sim p99 31 ms, smoke p95 59.9 ms |

Weak spots of the scenes are listed in `KNOWN_ISSUES_AND_INCOMPLETE.md` (H passes at > 3 % venting, K's mass-ratio check is trivial, J's
energy bar is low).

## A.4 Performance

`docs/PERFORMANCE_REPORT.md` (generated from the CSVs by `tools/labtest/perf_report.py`). No rendering is included in any number; **no
FPS claim** is made. Scene A at default quality: frame avg 25.2 ms, p95 76.7, p99 109.3, max 140.6; 50.3 % of frames over 16.7 ms,
1.8 % over 100 ms. At destruction quality 3 it is much worse (avg 90.7, p95 297, max 461; 34.6 % over 100 ms). Smoke at LOW costs about
1 microsecond per active cell per step (25-35 ms at 30,000 cells) on the main thread. **The performance criterion is not met.**

## A.5 Independent review and the crash it found

`docs/REVIEW_PHASE2.md`. The reviewer was a second Claude agent, **not** "GPT-6.3 Astra" (not available). It found 15 points; one was a
start-up crash: `Game::syncVolumeSmoke` dereferenced the smoke object while the world was still loading. **Reproduced** by reverting
only the fix: `gametest` dies with a segmentation fault (exit 139, `Evidence/Phase2/logs/f1_before_fix_segfault.log`). Fixed; `gametest`
runs again with the same two environmental failures as before phase 2 (no `data/` pack). Other fixes from the review: the ledger and its
tests, the solver order, mass booking of the density clamp, window assignment for far emissions, Dev Test Mode smoke fallback. Open items
are in `KNOWN_ISSUES_AND_INCOMPLETE.md`.

## A.6 Old regression suites on the final code

Final code, same world, same 2-core machine. Logs: `Evidence/Phase2/regression/`; the original's logs are `Evidence/Regression/regress_base`.
Return codes and the set of failing checks were compared with the **untouched original** (failing lines with the numbers removed, diffed). All of the following fail the **same checks as the original** (missing `data/` pack, platform,
pre-existing): gametest (3 lines), phase6test (3), hydrotest, weathertest, keybindtest, watertest, flighttest, arcadeflighttest,
tutorialtest, texturetest, phase9test (19). worldcheck, destructiontest and sandtest pass.

Three differences from the original - none hidden:

| Suite | Original | Final | What it is |
|---|---|---|---|
| structtest 10a "tower top crushes small house" | **fails** (recorded run) | fails in one of my runs, passes in others | real-time timing on 2 cores; fails on the original too (`regress_base`), passed in phase 1's last run. Not caused by phase 2 as far as the logs show |
| phase8test 6 "Oil Refinery tank-farm boil-over" | passes (43-48 bodies of a 40 limit) | **fails about half the time**: body maximum 51, 45, 53, 43, 51 in five runs (the test allows limit + 8 = 48) | **Caused by a deliberate change.** The test assumes the body limit is a (nearly) hard cap. Phase 2 removed that: a large piece is never discarded to meet the limit (that was the bug that made buildings vanish), so the count can exceed the limit while the excess is baked / merged over the next frames. The test's allowance was **not** loosened to hide it |
| collapsetest | 10 failing checks | 11 failing checks | the extra one is "storeys crushed whole under the falling block" (3 on the original, 0 in my phase-1 runs and in this one, 1 in an interrupted run): a real-time, run-to-run-varying scenario. The other 10 are the original's (scenario D etc.) |

`gametest` was the one that caught the start-up crash (F1): with the fix reverted it dies with a segmentation fault (exit 139); with
the fix it runs to the end with the same failures as the original. It was re-run after the fix and is in the table above.

## A.7 Final builds

Windows x64 cross-compile (zig 0.17.1, clang, `x86_64-windows-gnu`, Release) of source commit `4816f6f`:

| File | Size | SHA-256 |
|---|---|---|
| `ArchGame.exe` (official) | 5,795,328 B | `4f8b7fb6df336657394735b27dcbe53d9cdd2e41a6851eb42094914c97398f1d` |
| `ArchGame_Dev.exe` | 5,794,816 B | `78f9c9ca17a710a8d48e83196b4651ec3fe4d440486886cebdf4e53c645eddd3` |
| `labtest.exe` (test program, not shipped) | 3,624,960 B | `0f983b235e75e49c511db3d91645e6c68ab12992b663a68c3a7c74bae930168f` |

**Compiled and linked only - never started.** (No Windows, no GPU, no Wine.) The official exe contains no `dev_maps` string; the
dev exe does. `labtest.exe` failed to build in the middle of phase 2 (POSIX `mkdir` / `_SC_PAGESIZE`); that was fixed and it now
compiles. Report with imports: `Evidence/Phase2/build/windows_executables_report.txt`, build log next to it.
A shader that fails to compile on a real GPU cannot be detected here (Slang front-end check only, not `D3DCompile`).

## A.8 What was not verified (summary)

Windows runtime; the GPU smoke pass (never compiled by `D3DCompile`); any frame rate; render time; comparison with Teardown or the
reference mod (no footage could be viewed; the mod page itself is gone, see `docs/REFERENCE_COMPARISON.md`); whether the ~15-25 %
pulverisation of a collapsing 20-storey tower is physically right; the P11 scenario against the *pre-fix commit* (the mutation switch
replays the old rule instead); real controllers / DPI; real audio output.

---------------------------------------------------------------------------------------------------------------------

# Part B - Phase 1 (previous delivery; superseded statements are marked)

## 1. How to read the status words

| Word | Meaning |
|---|---|
| **Implemented** | the code exists in the repository |
| **Compiled** | it builds without errors (Linux x86-64 native, and Windows x64 by cross-compilation) |
| **Tested** | a headless test program passes on the Linux build (same engine library the game links) |
| **Verified in running app** | seen working in the real game, on Windows, with a GPU |
| **Not yet verified** | none of the above |

**Nothing in this delivery is "Verified in running app".** The machine that did the work was a Linux box with 2 CPU
cores, no GPU, no Windows and no Wine. The game is a Direct3D 11 program, so it could not be started. The two Windows
executables were compiled and linked (zig 0.17.1 as a cross compiler) and inspected (PE headers, import tables,
strings) but **never run**. There are consequently no gameplay screenshots, no videos and no frame-rate numbers.

## 2. Result per requirement of the directive

| Requirement | Implemented | Compiled | Tested | In running app | Notes |
|---|---|---|---|---|---|
| Official and Development builds from one code base | yes | yes (both .exe) | `devgatetest` 18 checks, package verification | no | `archgame` / `archgame_dev` share the `engine` library; they differ by one compile definition used in 3 lines of `Win32Main.cpp` |
| Lab map only in the Dev build (excluded by build, packaging, registration) | yes | yes | `devgatetest`; official exe has 0 `dev_maps` strings; official zip contains no lab path | no | |
| Structural integrity, weight-based failure, progressive collapse, secondary collisions | pre-existing, kept | yes | `labtest` P1-P5, P8 | no | see 4 for what was and was not changed |
| Pressure propagation / collateral damage | **new** | yes | `labtest` P7a, P7b | no | |
| 12 materials fracture differently | pre-existing | yes | `labtest` P6 | no | |
| Debris manager, sleeping / wake-up, limits | pre-existing | yes | `labtest` P9, P10a | no | |
| Deterministic replay | **new** | yes | `labtest` P10b (bit-identical) | n/a | |
| Jolt / vox3D evaluation, license report | yes (docs) | n/a | n/a | n/a | no second engine added |
| Destruction Laboratory, zones A-F, 20-storey tower | yes | yes | `labtest` P0-P2 | no | **12.5 cm voxels, not 10 cm** |
| UI redesign (all screens listed in the directive) | yes | yes | `gametest` flows; layout images | no | images are software renderings of the UI layer, see 6 |
| Controller / keyboard focus navigation | yes | yes | not tested with real devices | no | |
| Localization | **no** | | | | there is no string table; texts remain literals |
| Main-menu ambience removed, audio scenes, music / UI volume + mute, persistence | yes | yes | `audiotest`, `menuaudiotest` | no | verified by rendering the mixer into a buffer; no listening test |
| Documentation, repository organisation | yes | n/a | n/a | n/a | documentation was restructured; source files were **not** moved (see 8) |
| Windows builds | yes | yes | n/a | **no** | never run |
| Source-changes-only archive | yes | n/a | patch applies to the untouched upload and reproduces the final tree | n/a | |

## 3. Environment and method

* Linux x86-64, 2 cores, no GPU. Native build: CMake + Ninja + g++/clang. Windows build: zig 0.17.1
  (`tools/package/toolchain-win64-zig.cmake`), target `x86_64-windows-gnu`, Release.
* "Original" below means the repository exactly as uploaded (`ArchGame__2_.zip`). Where a comparison is made, the
  **same current test source** was linked against the **original engine libraries** (`Evidence/Before/`).
* The world used by the general regression suite is `citygen` output (seed default) generated here (not part of
  the upload).
* The `data/` folder (textures.pak, menu music, aircraft, furniture, models) is **not in the upload**; the game
  falls back to procedural assets and several old suites fail because of it - see 5.

## 4. Destruction laboratory acceptance tests (`labtest`, phase-1 final build - superseded by Part A)

Log: `Evidence/After/labtest_AFTER_final.log`. Phase 1 only (P0-P10): one complete run, **0 failures** of 15 checks. The phase-2 suite (33 checks) is in A.2:

| Test | Result | Measured |
|---|---|---|
| P0 lab world loads | PASS | tower id 0, 20 floors, 79.8 m high, 62 structures |
| P1a tower stands undamaged | PASS | 5968 elements, 30,268 t, minimum safety factor 1.68, 0 failed |
| P1b every lab structure stands | PASS | 61 solved, 0 unstable, lowest SF 11.26 |
| P1c multi-storey frames SF >= 1.5 | PASS | 5 of 5 |
| P2 ten idle minutes | PASS | 62 structures x 600 s, 0 failure requests |
| P3 one lost column stays local | PASS | 522 of 5968 elements (8.7 %), no crushed storeys |
| P4 more columns, more damage | PASS (weak) | 3 columns 531 vs 1 column 522 - **a margin of 1.7 %**; the frame is very redundant, so this shows the effect exists, not that it is strong |
| P5 weight-based failure | PASS | utilisation 0.02 with a 1.8 t car; 2.00 with 20 kt; first failure request after 1.00 s |
| P6 12 materials | PASS | same slab, same blast, removed: glass 100 %, plaster 100 %, wood 100 %, soil 100 %, plastic 99 %, aluminium 98 %, brick 95 %, asphalt 80 %, concrete 69 %, stone 54 %, reinforced concrete 3 %, steel 0 % |
| P7a blast pressure reaches past the crater | PASS | removed voxels 411 with collateral on vs 110 off; 110 when the focus is beyond the 75 m limit; a 5 m blast call took 25.7 ms |
| P7b a thick wall shields | PASS | plaster partition in the open lost 73.4 %, behind 0.5 m reinforced concrete 0.0 % |
| P8 secondary collisions | PASS | storey 4 removed (647,728 voxels); 3040 physics impacts, 4180 MJ, 444,831 more voxels removed after the cut, storeys below lost 18 % of their voxels, 1 crush front, 113 pancake transfers, 41 pieces, 4906 of 5968 elements failed on 21 floors |
| P9 sleeping / wake-up | PASS | 0 active of 88 bodies at 30 s and at 70 s; 84 active after a blast |
| P10a particle limit | PASS | peak fragments 108 with the limit at 0, 191 at 100 |
| P10b deterministic replay | PASS | two runs: 1,092,559 voxels, 41 pieces, 88 bodies, positions and velocities **bit-identical** |

### 4.1 Comparison with the original engine

`Evidence/Before/labtest_BASELINE_current_tests.log` - the same test source against the original engine libraries:
**4 failures**: P7a (collateral on = off = 110 voxels), P7b (0.0 % vs 0.0 %), P10a (66 vs 66 fragments),
P10b (two runs differ: 908,078 vs 842,833 voxels). P0-P6, P8 and P9 pass on the original.

Three honest remarks:

* P8 passes on the original as well. An earlier log, `Before/labtest_BEFORE_baseline.log`, shows P8 failing; that
  came from an older, columns-only version of the test and **is not a fair comparison**. Do not cite it.
* The particle-limit code (`maxParticles`) was not changed. Why P10a gives 66 / 66 on the original in this scenario
  was not investigated; the scenario runs in deterministic mode, which the original does not support, so the
  comparison of that single line is weak.
* P8 on the original: 1378 impacts, 2095 MJ, 338,901 more voxels removed after the cut, 104 pieces, 86 bodies. On the
  final build: 3040 impacts, 4180 MJ, 444,831 voxels, 41 pieces, 88 bodies. So the new collapse has more and harder
  impacts but fewer, larger pieces. The original's contact order varied between runs, so these are single runs of a
  chaotic process; no statement about "more realistic" is made, only that the new collapse is not weaker. A first
  version of the deterministic ordering **was** weaker (72 impacts, 34 pieces) because it sorted contacts by body id and
  starved late bodies of the per-frame budget; it was changed to strongest-impact-first
  (`docs/DESTRUCTION_PHYSICS.md`) and the whole suite re-run.

### 4.2 Step times of the 20-storey collapse (CPU only, no rendering, 2 cores)

These are simulation costs, **not frame rates**: no rendering, 1800 steps of 1/60 s.

| Mode | avg | p50 | p95 | p99 | max | steps > 100 ms | steps > 1 s |
|---|---|---|---|---|---|---|---|
| Real-time (workers + wall-clock budgets, as in the game), final full run | 17.5 ms | 17.9 | 42.0 | 63.8 | **115.4 ms** | 2 | **0** |
| Real-time, standalone `labtest ... 11` | 16.5 ms | 9.0 | 53.4 | 78.7 | 102.9 ms | 1 | 0 |
| Deterministic (inline, no budgets: an upper bound of CPU work) | 55.2 ms | 1.2 | 115.6 | 1202.7 | 2994.6 ms | 109 | 49 |

* Before the stall fix (4 archived runs of this build without it, `Evidence/After/performance/BEFORE_FIX_*`): max
  step 2.5 - 3.4 s, with 1 - 58 steps over 1 s. After it (5 archived runs + the 2 above): max 102.9 - 164.5 ms, 0 steps
  over 1 s in all 7 runs. The first 5 were taken before the contact-order change described in 4.1. The stalling loop
  is original code, but the **original engine** was run in real-time mode only once
  (`Before/labtest_BASELINE_current_tests.log`: max 133.0 ms, 4 steps over 100 ms, none over 1 s), so how often it
  stalls was not established.
* Run-to-run variation is large (the real-time outcome depends on timing); a single number is not a guarantee.
* Deterministic mode shows multi-second steps by design (no budgets). On a PC with a GPU nothing was measured.

## 5. Regression suite (all old test programs, original vs phase-1 final; phase 2 is in A.6)

Logs: `Evidence/Regression/`. Same world, same 2-core machine. The failing sets are the same unless noted.

| Suite | Original | Final | Cause of remaining failures |
|---|---|---|---|
| worldcheck, destructiontest, sandtest, phase8test | pass | pass | |
| structtest | 8a (performance) and 10a (crush) failed in the recorded run | the first run of the new build failed the same two; later runs pass (last: 0 FAIL) | timing-sensitive on a 2-core machine |
| collapsetest | 10 failing lines | 10 failing lines | scenario "D" differs run to run in **both** builds (4 runs each); its fastest-body check meets the pre-existing 75 m/s clamp for bodies over 1000 kg. Equivalence beyond that cannot be shown |
| gametest | 2 failures | 2 failures | no `data/` (3 aircraft, P-51) |
| phase6test | 3 failures | 3 failures | missing model pack (Humvee, AK-47) |
| hydrotest / watertest / weathertest | 3 / 6 / 1 failures | identical | pre-existing |
| tutorialtest | 7 failures | 7 failures | pre-existing |
| phase9test | 9 pass, 18 fail | 9 pass, 18 fail | furniture data missing |
| keybindtest | 12 findings | 12 findings | pre-existing hotkeys of the aircraft game |
| flighttest, arcadeflighttest, texturetest | environmental | environmental | no aircraft / textures.pak |

Two failures that the changes had **introduced** were found by this comparison and fixed: `gametest` clicked the old
pause-menu coordinates (now looks buttons up by id), and `weathertest` lost its thunder because the bare `Audio`
object started silent (it now starts in the Gameplay rules; `Game` switches to Loading immediately).

New tests, final build: `audiotest` 0 failures, `menuaudiotest` 0 failures (menu mix RMS 0.000000, 0 voices; the
original fails 2 checks of the same scenario), `devgatetest` 0 failures (18 checks).

## 6. UI evidence - what it is and is not

`Evidence/After/ui_official` (21 PNG) and `ui_dev` (22 PNG), `Evidence/Before/ui_official` (16 PNG),
`Evidence/Comparison/*`. They are drawn by `tools/uipreview`: the real game runs headless, the exact triangles and
image quads its UI code emits for every screen are dumped, and a small software rasterizer paints them. They show
layout, typography, colour and component shapes **as the game emits them**. They are **not screenshots of the running
game**: there is no 3D scene or video behind them, and text comes from the baked font atlas. Every PNG carries that
caption. The first-run guide screens (`oobe_*`) are incomplete because their artwork is drawn by the GPU path.

## 7. Packaging

* `ArchGame_Final_Delivery/Official_Release` and `Development_Build` (and their .zip): the executable, `maps/`,
  `materials_extra.json`, documentation subset, `LICENSES/`, a `.bat` launcher and a SHA-256 manifest.
  `tools/package/package_build.py verify` checks the official package: no `dev_maps/`, no lab-named path, no
  `dev_only` map, no `dev_maps` string in the executable. It reports **CLEAN**; it was re-run on the unzipped zip.
* **Neither package contains `world/` or `data/`.** The player must generate the world with `tools/citygen` and supply
  the `data/` pack; otherwise the game runs with procedural fallbacks.
* `Source_Changes_Only/`: `ArchGame_Changes.patch`, `CHANGE_MANIFEST.md` and `files/` (the new versions at their
  exact relative paths). The patch was applied to a pristine unzip of the upload and every tracked file was compared
  byte for byte with the final tree.

## 8. Known limitations (read these)

1. **Never run on Windows / a GPU.** D3D11 rendering, shader compilation, input devices, window handling, video
   playback, real audio output and real frame rates are unverified. The first run on a real machine may reveal
   problems that no test here could.
2. Voxel size is **12.5 cm**, not the 10 cm requested; the lab is authored at 12.5 cm.
3. ~~The structural model has no shear strength, stiffness or connection strength fields.~~ **Superseded in phase 2**: shear, joint strength, stiffness-weighted load sharing, creep and impact damage exist now (`docs/DESTRUCTION_PHYSICS.md`).
4. P3 / P4 were weak discriminators with the phase-1 model (522 vs 531 failed elements); with the phase-2 model they give 1 vs 10.
5. `data/` (menu music, textures, aircraft, furniture, models) and `world/` are not in the upload, so music is not
   audible by default; **no copyrighted music was added**. The menu is silent except UI sounds until a music pack is
   placed (`docs/AUDIO.md`, `docs/ASSETS.md`).
6. No localization layer: texts are literals. Scaling and keyboard / controller focus exist but were not tested with
   real controllers or at real DPI settings.
7. The source tree was **not** reorganised into new folders. That was a deliberate choice: moving files across a
   ~180k-line code base would have made the patch unreviewable and put the build at risk. The existing layout is
   documented in `docs/ARCHITECTURE.md` and the documentation set was rebuilt (`README.md`, `docs/`).
8. F3 / F5 diagnostics remain reachable in the official build (they existed before).
9. Licenses: `karhu_fluid` has **no license file in the tree** - its terms are unverified. The provenance of the baked
   Inter glyph atlas is not independently verified. The OFL texts of Inter and Anonymous Pro were downloaded from the
   upstream repositories. JSBSim (`src/aero/core`) is LGPL-2.1. See `docs/DEPENDENCIES_AND_LICENSES.md`.
10. Many old regression failures are pre-existing and caused by missing data; they are listed, not hidden.
11. Real-time collapse timings vary between runs; `collapsetest` scenario D is chaotic in both builds.
