# Reference research and comparison specification

Phase 2 asked for the two references - the Teardown mod "Structural Integrity & Collateral Damage System" (Steam Workshop id 2598660254) and Teardown itself (Steam app 1167630) - to be re-researched, and for a behavioural specification to be written against which ArchGame's destruction and smoke could be compared.

## What could and could not be retrieved

| Source | Result |
|---|---|
| Steam Workshop page of the mod (2598660254) | The item page itself is no longer served. What is reachable: its change log page, its pinned discussion threads (bug list, feature requests, settings explanations) and a mirror catalogue entry that keeps the author's description and option table. |
| Teardown store page (1167630) | Reachable; it says nothing about internals. |
| Mod files, Lua scripts, binary assets | **Not retrieved and not wanted.** Nothing of the mod or of the game was downloaded, read or copied. |
| Footage (videos, GIFs) of either | **Not viewable from this workspace** (no video playback, no image access to Steam media). The visual side-by-side with reference footage that the order asks for is therefore **not possible**, and none is claimed. The only visual material in this delivery is ArchGame's own (see `Evidence/Phase2`). |
| Technical write-ups of Teardown's renderer | Reached: Steven Wittens (acko.net) "Teardown Frame Teardown", a second one-frame breakdown by Juan Diego Montoya, and an article on Dennis Gustafsson's smoke experiments (80.lv). They describe rendering, not the game's physics code. |
| Companion smoke mod "ThiccSmoke & ThiccFire" (2593750226) | Change log and discussion reachable: it shows how the community extended the smoke (soot on ceilings and walls where smoke touches, wind, a "never ending smoke" report when too much is destroyed). |

Everything below is therefore a **behavioural specification written from descriptions**, not a transcription of anything protected, and it was implemented independently.

## What the references say, in our words

### The mod (structure and collateral damage)

From its author's description, option table and discussion threads, the mod computes: fragmentation of what is hit; blast pressure that damages things beyond the crater ("collateral damage"); structural integrity with collapse of what is no longer held up; the weight that structures carry; the unsettling of dust; and (planned) heat and real-time weight processing. Its options expose a particle cap, a processing distance, a cap on calculations per step, and a "performance system" that puts debris to sleep. Its own bug list warns that the performance system can leave debris floating, and that big explosions mean heavy structural work.

### Teardown (rendering and volumes, from the technical write-ups)

Everything in the world is a set of voxel volumes on regular grids; smoke and dust are simulated on the CPU and rendered volumetrically with a coarse light/shadow volume and heavy temporal and noise-based smoothing of the volumetric passes. Smoke is lit and shadowed by the scene.

## Specification and where ArchGame stands

Status vocabulary: **Implemented** = in the code; **Tested** = covered by a lab test that was run (Linux, headless); **Verified in the running game** = never claimed in this delivery (no GPU, no Windows runtime was available).

| # | Behaviour (from the references) | ArchGame implementation | Status |
|---|---|---|---|
| 1 | Voxel world; edits split what is no longer connected into pieces | Engine's voxel world + connected-component detach (earlier work); phase 2 makes the detach **transactional**: voxels leave the world only once the body that takes them exists | Implemented, Tested (P11a-c) |
| 2 | Structure is held up by load paths; losing members redistributes load | Per-member capacity (compression, tension, shear, bending, joint strength), stiffness-weighted load sharing, damage accumulation and creep, impact damage; failure of a member re-solves the graph | Implemented, Tested (P12a-d, P14, P3, P4, P8) |
| 3 | What loses its support falls as connected mass | Unsupported sections detach as dynamic bodies, large ones whole; body limit is soft, nothing is evicted | Implemented, Tested (P11a-c, S-A, S-I) |
| 4 | Weight matters (rubble, vehicles) | Live loads add to member utilisation; dropped blocks load roofs | Implemented, Tested (P5, S-K) |
| 5 | Blast damage beyond the crater, shielded by thick walls | Blast wave with line-of-sight shielding (phase 1) | Implemented, Tested (P7a, P7b, S-E) |
| 6 | Materials fracture differently | 12 materials, per-material strength and fracture behaviour | Implemented, Tested (P6) |
| 7 | Dust and smoke are 3D, drift, fill rooms, leave through openings | `VolumeSmoke`: staggered-grid fluid, buoyancy, pressure projection, solids from the live voxel world, open boundaries | Implemented, Tested (P15a-f, P16a-c, S-H, S-F) |
| 8 | Smoke is lit and shadowed | Ray-marched compute pass with sun shadow factor and self-shadowing | Implemented (HLSL front-end check only). **Never run on a GPU** |
| 9 | Performance controls | Three smoke presets, destruction quality, particle cap, processing distance, automatic degrade of the smoke | Implemented; measured on a 2-core CPU only |
| 10 | Soot where smoke touches surfaces (community smoke mod) | Not implemented | Not done |

## Intentional differences

- ArchGame's smoke is a physically based grid fluid with conservation books, not a particle approximation; that is a design choice taken in phase 2 (see `VOLUMETRIC_SMOKE.md`).
- The voxel size is 12.5 cm; Teardown's own scale is not claimed.
- The mod's option names are not reproduced; ArchGame keeps its own settings.

## What this means for the claim "Teardown-level"

The behavioural points 1-7 are implemented and covered by tests; whether the result *looks and feels* like Teardown is **not established**: there is no reference footage to compare with, no GPU render of the smoke, and no human play-test. Any statement that the visual level is reached would be unsupported.

## Licence record

No code, mod file, script, texture, sound or model of the mod or of Teardown was used. The listed sources were read as text only. The new solver, the structural model and the preview renderer are original code written for this project.
