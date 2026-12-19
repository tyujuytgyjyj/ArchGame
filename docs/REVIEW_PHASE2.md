# Independent review of phase 2

## Who reviewed, and what that is worth

The order (section 14) asks for a second agent, named "GPT-6.3 Astra", to review the work. **No such model is available in this
environment.** The review was done by a second Claude agent (a general-purpose sub-agent of the same product family as the author).
It did not write the code, got no instruction about what to conclude, and was told to look for what is wrong rather than to confirm.
It is therefore *independent in session and in context*, but **not independent in model family**: it can share the author's blind spots.
Treat this document as a self-review with a fresh pair of eyes, not as an external audit.

Inputs it received: the source diff of phase 2 (`review_pack/phase2_source.patch`), the repository, the author's logs
(`scenes_all_low.log`, `suite_phase2_b.log`), the picture sheets, and the list of the author's claims. It could run short `labtest`
runs; it could not run the game (no Windows, no GPU, as for the author). Its full report is
`Evidence/Phase2/review/REVIEW_FINDINGS.md` (unedited). What follows is the author's check of each finding against the code, and what was done.

Every finding was checked by the author against the source or by running it before it was accepted or rejected. A finding that the reviewer
marked "unverified" is treated as unverified here too.

## Findings, verification and disposition

Status words: **fixed** (code changed and re-tested), **fixed (docs)** (the claim was corrected, the limitation remains), **open** (not fixed,
listed in `KNOWN_ISSUES_AND_INCOMPLETE.md`), **not a defect** (checked, explained).

| # | Reviewer's finding | Author's check | Disposition |
|---|---|---|---|
| F1 | Null dereference of the smoke object while the world loads (every start-up and map switch) | **Confirmed by running it.** With only the fix reverted, `gametest` dies with a segmentation fault (exit 139, log `Evidence/Phase2/logs/f1_before_fix_segfault.log`). No headless test except `gametest` drives `Game::update` through Loading, and that binary had not been rebuilt since before the smoke integration. | **fixed**: the smoke object is created in the `Simulation` constructor and `Game::syncVolumeSmoke` does nothing while Loading / LoadFailed. `gametest` runs again with the same two environmental failures as before phase 2 (no `data/` pack: aircraft). |
| F2 | The voxel ledger cannot report a loss; "LOST 0" is a tautology | **Confirmed** (grep: six `lost*` columns never written, `lostBodyBudget` only with a flag no caller sets, `carved` never booked). The author's earlier claim that "LOST 0 proves nothing was thrown away" was wrong. What is true: the detach hand-over is transactional by construction. | **fixed**: dead columns removed; speck purges, bake overlap, bodies deleted for leaving the world are booked; `outOfWorld` counts as lost. The tests now use a census (world + body voxels) and an independent flood-fill for hanging voxels instead of the ledger. **Mutation check P11d**: with the pre-fix rule switched back on (`Destruction::testDiscardOversized`, test only) the P11a scenario retains 0.0 % and loses 227,072 voxels, so the test can fail. **Not fixed**: body-side destruction (crushing, impact fracture) is still not booked in the ledger; it is visible in the census series. See "What the census shows" below. |
| F3 | The detached structure hangs in the air for seconds; no test measures it | **Confirmed as behaviour.** Measured here: the worker needs only 0.5 - 1.3 s to build even the 4 M-voxel pieces (new timing log in `buildPieces`), so the wait is the time-sliced floating search (3 - 12 ms per frame by quality). First piece of the 20-storey tower becomes a body 1.0 s after the cut, the large upper piece at about 9 s (sim) on this machine at destruction quality 1. | **open** for the latency itself (documented, measured). **fixed** for measurement: S-A and P11 now record time-to-first-body, time-to-idle and a flood-fill count of hanging voxels before / at hand-over / at the end (all 0 after hand-over). |
| F4.1 | Deferred pieces are not part of `idle()` | Confirmed (code). | **fixed**. |
| F4.2 | Detach truncation at `kMaxDetachedVoxels` may leave voxels | Not reproduced; the reviewer marks it unverified. | open (unverified suspicion) |
| F4.3 | A search over 12 M voxels is treated as "supported" | Confirmed (code). The biggest structure in the lab is 5.5 M voxels (21.6 kt). | open: documented limit |
| F4.4 | Reload seeding is capped (every 4th column, 40,000 seeds) and tested only for single-region buildings | The reviewer itself ran the 4-region tower with `away = 8` and it detached. Cap behaviour is untested. | open: documented |
| F4.7 | The body soft limit is not enforced (659 bodies at limit 40) | By design (the order forbids discarding detached geometry for a body limit); the limit is soft. The LOW preset therefore is not light on bodies after a big collapse. | **fixed (docs)** |
| F5 | P11a failed in the reviewer's run, passed in the author's; P11 never run against the old code; `toBodies` double counts | **Confirmed.** Cause: the test advanced simulated time without waiting for the worker, so it depended on machine load. | **fixed**: P11 and S-A/S-I step in lock-step with the worker until the pipeline is idle; criteria use the census, not `toBodies`; P11d is the mutation run. P11 was **not** run on the commit before the fix (the engine API differs); the mutation switch is what shows the test is able to fail. |
| F6 | S-D fails in the committed log; S-A/S-I skip `commonChecks`; H weak; L misnamed; S-K trivial | S-D: confirmed, the cell-cap was measured between emission and step; fixed in the harness (`cellsAfterStep`) and re-run (see test report). S-A/S-I: confirmed. H: the threshold (3 %) is low because the venting is weak; stated in the docs. L: it destroys six *different* buildings; renamed. S-K: the mass-ratio check only checks the setup. | **fixed** (S-D, S-A/S-I, L name); **fixed (docs)** (H, S-K) |
| F7a | Density clamp creates unbooked mass | Confirmed (code). | **fixed**: booked as `massClamped` (part of `massIn`). |
| F7b | Velocity advected after projection (not divergence-free when it carries the smoke) | Confirmed (code). | **fixed**: order is now forces, advect velocity, project, advect smoke. P15 / P16 re-run: all pass, closed-room hold unchanged (92 - 94 % inside, 0.000 % outside). |
| F7c | Sealed-room Poisson problem has no compatible solution when a divergence source exists | Confirmed in principle. The hold test passes because blocked faces carry no flux. | open: documented in `VOLUMETRIC_SMOKE.md` |
| F7d | `emit` can move smoke up to ~38 m into the nearest window | Confirmed (code). | **fixed**: limit is now 4 cells; farther points get their own window (the least-loaded one is recycled and its mass booked). |
| F7e | Auto-degrade depends on wall-clock time, so results are not reproducible | Confirmed, by design. | **fixed (docs)**: correctness scenes switch it off (P15 / P16 now too); performance scenes (A, D, I, L) keep it on and say so. |
| F7f | 1 m cells at LOW cannot represent a window frame; thin-wall rule is a threshold | Confirmed. | open: documented |
| F7g | `VoxelWorld::takeEdited() const` mutates a `mutable` set | Confirmed; everything is main-thread today. | open (minor) |
| F8.1 | Dev Test Mode (weak hardware): the smoke pass is never created but the simulation suppresses billboards, so no smoke is drawn | Confirmed (code). | **fixed**: the pass is registered as disabled in that mode, so the game keeps classic smoke. |
| F8.2 | The never-run GPU pass is on by default | True. Kept on deliberately (the deliverable is volumetric smoke); a runtime failure cannot be detected from the CPU side. | open: **the first run on a real GPU is the test.** Options -> Video -> Smoke Quality -> Classic switches it off. |
| F8.3 | The smoke pass depended on the cloud shader compiling | Confirmed (code). | **fixed**. |
| F8.4 | Composite uses opaque depth only (smoke over water / glass), quarter-resolution at LOW | Plausible from the code; not visible without a GPU. | open (unverified visual impact) |
| F9 | `TEST_REPORT.md` and `CHANGELOG.md` say "0 failures of 15 checks" and "no shear / stiffness model"; docs refer to files that do not exist; P0 "Met" on vacuous evidence | Confirmed. | **fixed** |
| F10-F15 | Minor: unbooked speck purge; box-decomposition truncation; selector 12 does not wait; `deferred` cumulative; preview labelling; other process shared the CPU during timing | F10 booked. F12 fixed by the lock-step wait. F13 documented in the ledger comment. F15: timings in the final run were taken on an otherwise idle machine (the reviewer had finished). F11, F14: no action. | fixed / noted |

## What the census shows (and the ledger did not)

For the 20-storey tower with its foundation removed (scene S-A, real-time mode, this machine), the share of "what the cut left standing" that is
still a world voxel or a body voxel, per second after the cut, is recorded in `Evidence/Phase2/logs/final_scenes_low.log` and `final_scene_A_dq3.log`. The number falls
slowly as the falling tower crushes itself: that is the engine's crushing and fracture turning solid voxels into dust particles. It is **not**
discarding at the body limit, but it is mass that leaves the physical simulation without being booked in the ledger. Four real-time runs of the
same scene on this machine kept 66.5 % (idle after 24 s of simulated time), 94.5 % (15.6 s), 85.2 % (16.0 s, the final run) and, at destruction
quality 3, 76.9 % (20.4 s): the loss is a function of how far the collapse has progressed and of timing, not a constant. Whether that much pulverisation is "right" for a real 20-storey collapse is a modelling judgement
that was not validated against reference footage.

## What the reviewer could not check (and neither could the author)

The Direct3D 11 smoke pass at run time, the look of the smoke, real frame rates, `StructuralGraph` formulas beyond the passing P12 / P14 lines,
and sheets B, C, E, F, I, J, K one by one. The author viewed sheets A, D, E, F, H, I, J.
