# Destruction physics

The behavioural reference is the Teardown "Structural Integrity & Collateral Damage" (SICD) mod: structures
that lose support fail, blasts do damage beyond the crater, and settled debris sleeps. The engine already
had most of it; this overhaul **audited it against 10 acceptance tests, fixed what failed, and left the rest
alone** rather than replacing a working system (see "Engine evaluation").

## Pipeline

```
tool / impact / blast
   -> Destruction::carve / explode           direct damage: material-scaled crater (voxels removed)
   -> applySicdCollateral                    blast pressure wave beyond the crater (below)
   -> StructuralManager::onWorldDamaged      re-evaluates the affected buildings' load graphs
   -> StructuralFailRequest                  an element / a block fails after its pre-failure time
   -> detach (worker thread buildPieces)     connected voxel islands become VoxelBody rigid bodies (Jolt)
   -> Destruction::update (per step)         contacts -> impact fracture, pancake / crush, debris, sleeping
   -> Vox3dBridge                            section-stress fracture of large moving bodies
```

### Structural integrity (`StructuralGraph.*`)

Per building, built lazily on first damage on a worker thread. Elements are Column / Wall / Slab / Beam /
Roof bands found from the voxel profile; edges carry contact area and direction. A top-down solver
propagates dead load (self + attributed non-structural mass) and live load (`addLiveLoad`: props, vehicles,
debris) through the supports; utilisation = load / capacity. An element fails when utilisation >= 1, its
ground path is cut, or its span / cantilever exceeds the material limit. Failure is **not instant**: 0.3 - 1.85 s of
pre-failure buildup (creak, dust, pebbles, shake) first. Failed blocks fall; slabs hit by a falling mass are
checked against punching / bending capacity (**pancake collapse**); a body whose centre of mass leaves its
support footprint **topples**; large moving bodies snap weak floor joints (**bending fracture**). A
stability certificate test requires every building archetype to stand with safety factor >= 1.5.

Per-material structural data (`StructMatSpec`): load-bearing flag, compressive / tensile / punching
capacity, max span and cantilever, crush energy per m3. Mass, hardness and strength come from
`materials.bin`.

### Heavy-mass crushing

A falling block of >= 50 t that meets static structure does not just carve a hole: `energyBudgetCrush`
spends its kinetic + gravitational energy surface-inward using each material's crush energy per m3, with
per-frame work caps so a slow PC degrades instead of stalling.

### Direct damage by material

`carve()` removes a sphere whose radius is scaled by material hardness `h` and power `pw`:
`r = R * clamp(1.15 - 0.75 h + 0.22 (pw - 1), 0.12, 1.6) * noise`; glass uses its own wider shatter radius.
Measured response of the 12 materials to one identical blast (lab test P6, 4 x 3 x 0.5 m panels, R = 4 m,
standoff 2 m):

| material | hardness | density kg/m3 | removed |
|---|---|---|---|
| glass | 0.04 | 100 | 100 % |
| plaster | 0.12 | 400 | 100 % |
| soil | 0.15 | 1500 | 100 % |
| wood | 0.30 | 550 | 100 % |
| plastic | 0.35 | 900 | 99 % |
| aluminium | 0.45 | 160 | 98 % |
| brick | 0.50 | 1900 | 95 % |
| asphalt | 0.55 | 2300 | 80 % |
| concrete | 0.60 | 2400 | 69 % |
| stone | 0.65 | 2300 | 54 % |
| reinforced concrete | 0.85 | 2500 | 3 % |
| steel | 0.95 | 3900 | 0 % |

### Blast pressure propagation (collateral damage) - rewritten in this overhaul

`applySicdCollateral` models the pressure wave beyond the crater. The previous implementation scanned the
blast's bounding box cell by cell under a `maxCalculations` budget; the budget was spent in the lowest
layers, so large blasts never reached the rest of the volume (lab test P7 failed: collateral on == off).
It is replaced by a **fixed-cost ray march**: `clamp(maxCalculations, 200, 6000)` Fibonacci-sphere rays with a
random spin, marched in voxel steps out to `min(28 m, R * (1.75 + 0.35 * clamp(power, 0.2, 4)))`.
Each solid voxel absorbs `1.25 h sqrt(h)` (foundations stop the ray); the ray carries a transmission
factor `exp(-absorption)`. Beyond 0.85 R a voxel breaks with probability
`0.42 * (brittle 0.65 : tough 0.14) * falloff * transmission * materialMultiplier * clamp(power, 0.3, 2.5)`,
and the break takes a cluster of the same material along. Consequences, all measured:
* walls shield: a plaster partition 5.5 m behind a 0.5 m reinforced-concrete wall lost 0.0 %, the same
  partition in the open lost 73.4 % (P7b);
* collateral reaches past the crater (411 vs 110 voxels with it off, P7a) and is limited by the processing
  distance (focus beyond 75 m: 110 = crater only);
* cost is bounded: a 5 m blast including the crater took 31 - 45 ms on the 2-core test machine.

### Debris, sleeping, limits

* `maxParticles` / `particleMultiplier` cap the debris spawned per event (peak 108 fragments with the limit
  at 0 vs 191 at 100, P10a); `processDistance` limits collateral and collapse checks around the player.
* Settled bodies sleep (Jolt sleep + `sleepControl`) and wake when a blast or a moving piece reaches
  them (`wakeInBox`, `blastBodies`): 0 active bodies 30 s and 70 s after a collapse, 36 active after a blast (P9).
* Heavy-vs-light stacking: contacts between two moving bodies limit the mass ratio the solver sees to 10:1
  so rubble heaps settle instead of buzzing.
* Presets: Video > Destruction Quality (Low/Medium/High) sets the per-frame voxel and body budgets;
  Options > Destruction exposes the debris limit, multiplier, process distance and the collateral / dust /
  sleeping switches to players. The full SICD tuning page (seed, slots, mass thresholds, per-material
  multipliers) is development-build only.

## Engine evaluation (Jolt, vox3D)

| | Role here | Decision |
|---|---|---|
| **Jolt Physics** (MIT) | rigid-body dynamics for every detached piece, vehicles, terrain / chunk colliders, contact events | keep; it is the dynamics engine |
| **vox3D** (MIT, `fracture.c`) | section-stress + d'Alembert inertial-relief **fracture** of large moving voxel bodies (`Vox3dBridge`) | keep; complementary - it decides *where* a body breaks, Jolt moves the pieces |

Both were already integrated and are used for different jobs, so there was nothing to choose between and no
second physics engine was added (the directive forbids integrating several full engines). Nothing was
migrated to another language or graphics API.

## Not done / known limits

* *(Phase 1 statement, superseded by phase 2: `StructMatSpec` had no separate shear strength, stiffness or connection strength fields. Phase 2 added them; see "Structural model" below.)*
* Voxel size stays 12.5 cm, not 10 cm (`docs/ARCHITECTURE.md`).
* The pancake of a very large block is energy-budgeted and wall-clock-limited: on a slow PC a collapse
  completes later and with less crushing per frame than on a fast one. Deterministic mode removes that
  dependence for tests. In that mode `Physics::takeContacts` hands the contacts of a step to the destruction
  code in a canonical order - **strongest approach speed first**, then body ids and contact point - so the
  per-frame caps of crushing and fracture are spent on the hardest hits and the order does not depend on which
  thread reported a contact first. (An earlier version sorted by body id only; that systematically starved
  late-created bodies of the per-frame budget and made the deterministic collapse of the 20-storey tower
  much less fragmented than the original engine's - 72 impacts / 34 pieces against 1378 / 104 in the same
  test. Sorting by impact strength gives 3040 impacts / 41 pieces / 88 bodies, and the replay is still bit-identical.)
* **Step times of the 20-storey collapse** (2-core CPU-only test machine, no rendering; `labtest`, see
  `TEST_REPORT.md`): in real-time mode this repository, before the fix, showed multi-second stalls in most runs (4
  archived runs: worst step 2.5 - 3.4 s, up to 58 steps over 1 s). The code responsible is original; the original
  engine itself was measured in real-time mode only once (worst step 133 ms, no stall), so how often it stalls was not
  established. The cause was the merge of sleeping rubble back into the world when there are more
  bodies than the limit - a "is it held up?" flood through loose static voxels could run for 1.4 - 3 s in one frame
  and was retried every frame. Baking and that loop are now bounded by wall-clock time (not in deterministic mode)
  and the flood has a deadline; in 7 of 7 runs afterwards the worst step was <= 165 ms (4 archived runs before:
  2.5 - 3.4 s). Deterministic mode, which
  has no wall-clock budgets by design, still shows steps of up to ~3 s: it measures total CPU work, not frame
  time. Everyday-hardware frame rates with a GPU were not measured.
* Real GPU frame rates were not measured (no GPU).

---

# Phase 2 - the vanishing building, the structural model, conservation

This section was added by the "critical rework" (phase 2). It supersedes the statement above that the engine's detach logic "was audited and left alone".

## The vanishing building: root causes (found by instrumenting the real code path)

Reproduced in the lab with `labtest <lab> 12` (foundation and ground storey of the 20-storey tower cut away; logs kept in the evidence folder: `fill56.log`, `away54.log`):

1. **Body limit.** A detached piece was converted to at most 48 debris cubes when the body count was at the limit, *after* its voxels had already been cleared from the world:
   `DIAG detach: piece of 157839 voxels (642 t) DISCARDED to <=48 debris cubes: debrisOnly=0 shape=1 bodies=45 cap=40`.
   With the limit pre-filled the run lost 2 747 097 voxels (12 780 t): 161 725 through the limit, 6 bodies evicted to make room, 2 585 366 through the "body budget" rule that turned large bodies into particles.
2. **Unloaded area.** When the base was cut while the focus was away (the region streamed out), the cut was saved but the load-path search that finds what is now floating never ran for the reloaded region; on return the building was neither standing nor fallen (`world solid voxels near the buildings 0`).

Neither was fixed by hiding or forcing anything. The fixes:

- **Transactional detach** (`Destruction::integrateDetach`). A detached piece gets a fate: *Body*, *Deferred* or *Particles* (only pieces far below the body threshold). The world's voxels are cleared **only for pieces that were converted**; a piece that cannot be converted this frame is left in the world and re-queued (`retrySeeds_`). Nothing is cleared before the body exists.
- **The body limit is soft.** Small bodies are merged or baked to make room, but a large piece is always admitted; no body is evicted to make room for another and no piece is replaced by cubes. (Optimisation never discards geometry.)
- **Reload seeding** (`seedReloadedEdits`): when a region reloads with edits, the voxels on the underside of the edited volume seed the floating-structure search (`540 underside seeds`).
- **Voxel ledger** (`VoxelLedger`, `Destruction::ledger()`). It books the detach hand-over (world -> bodies / particles / deferred), bodies baked back into the world, small bodies turned into particles, floating specks purged at once, the part of a baked body that overlapped other material, and bodies deleted for leaving the world (`outOfWorld`, counted as lost). **What it does not book**: material that body-side physics destroys (impact fracture, crushing, bending-seam carves) and what explosions or tools carve out of the static world. An earlier version of this document said the `lost*` columns "must stay at zero" and that tests asserted it; that was weaker than it sounded - most of those columns were never written to by any code, so the assertion could not fail. They were removed.
- **The tests that can fail** (added after the independent review, `REVIEW_PHASE2.md`): a *census* - voxels in the world around the building plus voxels in dynamic bodies, taken the moment the detach pipeline is idle, against what the cut left standing - and an independent *flood fill* from the ground that counts hanging voxels. Neither uses the ledger. A **mutation switch** (`Destruction::testDiscardOversized`, test only, off in the game) replays the old rule; the same scenario then ends with 0.0 % retained and 227 072 voxels lost, and test P11d passes only because P11a's criteria fail on it.

Result after the fix (final run, `labtest <lab> 11`): P11a (45 big blocks use up the body limit; 5-storey building, 157 951 voxels left standing by the cut) - 99.9 % retained at hand-over, 0 hanging voxels at hand-over and at the end, largest piece 157 839 voxels (older logs print a "(N t)" after it that is the total mass handed to bodies, not that piece's mass; the label was corrected afterwards); P11b (cut while the area is away) - 100.0 % retained, one body of 323 528 voxels (1580 t), 14 voxels left in the world; P11c (six bases at once) - 80 - 82 % retained (79.9, 81.2 and 82.2 % in three runs) at hand-over (the rest was crushed by the collapse that was already running), 0 hanging; P11d (mutation) - fails as it must. Scene S-A (20-storey tower, real-time mode): see `PERFORMANCE_REPORT.md` and `TEST_REPORT.md` for the census series.

## Structural model

Per element: mass, density, compressive / tensile / **shear** capacity, bending resistance, **joint (connection) strength**, stiffness, accumulated damage, capacity and residual capacity. Load is shared between supports **in proportion to their stiffness** (not equally), a member that fails reduces the capacity of its neighbours, a tie that is overloaded breaks (cutting that load path), sustained overload wears a member down (**creep**: the same load that holds for a second fails it after a while), and **impact damage** accumulates in the struck member (a light blow leaves it intact, repeated heavy blows do not). Failure of a member re-solves the graph, so the outcome depends on where and how much was removed: P14 shows 1 -> 3 -> 6 -> 10 lost columns giving growing failures; scene S-B (one column) stays on one storey, S-C (six columns) reaches three storeys, S-D (a storey removed) brings down 15 storeys onto 4 and crushes them.

Two defects of the old model were fixed on the way: the curtain-wall element recount after a failure (counts used a stale row mask: `liveRowMask`) and the as-built calibration being reset on re-solve (`baseCapacityN`).

Tests: P12a-d (members have the properties, overload wears them down, ties break, impacts accumulate), P14 (graded column loss), P3, P4, P8.

## What is not solved

- A 10-storey frame whose lower storeys go often falls as **one rigid body** rather than breaking up on the way down; the vox3D section-stress fracture only acts on large moving bodies after contact. Looks stiffer than the real thing.
- **Hang time.** After a cut, the unsupported structure stays in the world, unmoving, until the floating search (time-sliced to 3 - 12 ms per frame by destruction quality) has covered it and the worker has built its body (0.5 - 1.3 s even for 4 M voxels). For the 20-storey tower on the 2-vCPU build machine the first piece becomes a body after 1.0 s and the large upper piece after about 9 s of simulated time (destruction quality 1). It does not vanish and nothing is discarded, but it visibly hovers first. A faster machine or a higher destruction quality shortens it; making it instant (a kinematic proxy at once, or a structural-graph trigger instead of the voxel search) was not done.
- Scene S-D in deterministic mode (inline jobs, no wall-clock budgets) has single steps of up to 3 s: that mode is for replay tests, not for play; the real-time numbers are in `PERFORMANCE_REPORT.md`.

# Phase 3 - collapse as a jointed structure, and books that close to zero

## What changed

In phase 2 a building that lost its base was handed to the physics as a few very large rigid pieces, so it moved as a block. Phase 3 hands it over as a **jointed assembly** of storey-and-bay segments held together by breakable joints that carry real forces (`src/destruction/SegmentBuild.*`, `SegmentJoints.cpp`).

- **Segments.** When the structural graph decides that a building can no longer stand (a storey drop or a topple, rather than a local member failure), the detached part is cut into storey bands × bay tiles:
  - band edges are the building's slab levels (`BuildingStructure::floorYs`);
  - tiles are 14, 12, 10 or 8 m by destruction quality;
  - each tile's voxels are split into 6-connected components, and slivers under 400 voxels are merged into their strongest neighbour;
  - specks under 64 voxels with no joint go to particles (booked).

  Each segment is a voxel body; no voxel is created or dropped in the cut.
- **Joints.** Every interface between two segments becomes a Jolt `FixedConstraint`. Its section is the contact faces (count, centroid, second moments of area); for a vertical joint it is the lower segment's *waist* (its narrowest load-bearing layer). Its strengths come from the material (`jointStrength`, MPa):

  | Material | compression | tension | shear |
  |---|---|---|---|
  | reinforced concrete | 42 | 2.5 | 2.5 |
  | plain concrete | 30 | 0.5 | 1.0 |
  | brick | 12 | 0.2 | 0.4 |
  | steel | 160 | 120 | 80 |
  | wood | 20 | 3 | 1.5 |
  | stone | 35 | 0.3 | 0.6 |
  | foundation | 60 | 3 | 4 |
  | non-structural | 2 | 0.05 | 0.1 |

  Joints to the ground exist only over the vertical elements that still stand on the ground.
- **Stress check every physics step.**
  - From the constraint impulses of the step's last collision sub-step (Jolt's `GetTotalLambdaPosition/Rotation` divided by the sub-step time) the joint's axial force N, shear V and moments M, T are recovered. Damage and age advance by the whole step, so the rate does not depend on the number of collision sub-steps (the first version advanced them by the sub-step and was 2-3 times slower on a slow PC; found by the review).
  - Bending stress is σb = (|Mu| cv / Iu + |Mv| cu / Iv) / 1.5. Utilisation u is the larger of tension (N/A + σb against tensile strength), compression (against compressive strength) and shear.
  - Above u = 1 the joint accumulates damage at (u - 1) / 0.02 s; it breaks at damage 1 or at once above u = 2.5. This gives plastic yielding, then fracture.
  - Only the lowest crushing joint of each bay column fails per step, so a crush front moves downward instead of every storey failing at once.
- **Crushing.** A crushed segment keeps its voxels:
  - a segment with a slab re-lays the members above its crush line as rubble on that slab;
  - a segment without one (column and wall storeys) is crushed to quarter-height stubs with the rest ring-filled around them as rubble.
- **Impacts between pieces of the building.** Segments touching each other are clustered through their intact joints. A cluster that lands on lower storeys crushes them if its kinetic energy exceeds their crushing energy, or if its resting weight exceeds their capacity. A falling segment that strikes static material does so with its cluster's mass, not only its own.
- **No artificial delay.** A failed building is released to the physics about 1 s of simulated time after the cut (phase 2: about 3.5 s); `immediateCollapse` removes the old staged timer. Chunks emptied by the cut lose their colliders immediately.
- **Release.** Every body of the assembly becomes dynamic at release, including extra pieces of a segment that was damaged and split while it waited (the first version released only the largest piece, so the rest hung in the air; found by the review). An assembly with no joint left for 10 s is retired: its pieces are ordinary debris.
- **Limits on secondary shattering.** Segments are kept out of the generic 6 m impact shatter (which turned 1.3 million voxels to particles in early runs) and of the fracture graphs. An impact damages a segment locally, within 1 m.

## Books (D6) - "zero unexplained geometry or mass loss"

The voxel ledger books every removal by cause: carved or blasted, crushed, burnt, small elements, SICD, hinge, body damage, body seams, rebuild losses, fittings (door leaves and the elevator's pit), fittings returned to bodies, bake overlap and bake resample gain.

The tests check the identity *world before + bodies before = world after + bodies after + booked*, where the voxel census covers a fixed region round the buildings. Phase 3 found and fixed three real causes of a non-zero residual, besides fixing the tests' own bookkeeping:
- **Stale body rebuilds.** A body's rebuild ran from a snapshot of its grid. Damage booked in the meantime by an edit that did not ask for a rebuild came back to life in the new pieces. Rebuilds whose snapshot no longer matches the grid are now discarded and redone (`staleRebuilds`).
- **Chunks created during the run.** Bodies baked into open air by the body limit create chunks that did not exist at the first census. The census now covers the region, not the initial chunk set.
- **Bake resampling.** A turned body resampled onto the world grid can fill a few more cells than it had voxels; this is now booked.

Results:
- P11a (base removed with the body limit full): UNEXPLAINED 0.
- Scene S-A (foundation of the tower removed): UNEXPLAINED 0, 99.3 % of what the cut left standing still in the world or in bodies, no floating voxels.

The largest booked removal besides the cut itself is SICD (small isolated chunks to dust), about 0.28 M of 7.3 M voxels in S-A.

## What it looks like, and what is not right yet

The headless CPU previews (`sheet_A_foundation_removal_medium.png`, `sheet_M_asymmetric_medium.png`; previews, not the game's renderer) show:
- **S-A:** the tower drops one storey, buckles at the bottom, tilts and breaks into large storey sections by +10 s.
- **S-M (east half of the base removed):** it leans, topples and breaks into large pieces.

Not right yet:
- **The crush-down is slow.** After the first one-storey drop (5.7 m/s at +1 s), the tower comes down by joint failures, tilting and sliding at about 1 m/s. Its centre of mass falls from 39.5 m to about 22.5 m by +15 s. A demolished 20-storey tower comes down in roughly 7-10 s. The energy balance per storey (crushing energy against m g h) has not been calibrated against real demolitions.
- **The worker-side build is slow.** Building the joints and pieces for a 5.5 M-voxel tower takes 1.2-2.1 s of wall time on this 2-core machine, during which the building waits (it is not a simulated delay, but the player sees it).
- **No GPU or Windows run.** All of this is headless; frame times in the game are not known.
