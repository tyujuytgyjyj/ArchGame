# Real doors, the [E] prompt, and Lua scripting (phase 3)

## Doors that were walls

Every map's door leaves were voxels like the walls around them: they looked like doors and acted as walls. Now they are doors. `src/game/Doors.h/.cpp`:

- **Finding them.** Leaves are found in the loaded chunks round the player (2 chunks across, 1 up and down; a few chunks per frame). A leaf is a one-voxel-thin panel of wood, sheet metal or wood panelling, with air on both faces, at most 2400 voxels, filled to 92 % or more. It needs a floor under at least half of it, a lintel over at least half of it and at least one jamb. The frame may sit in the leaf's own plane or one voxel either side, which covers a roll-up door on the outer face of a facade or a leaf in the middle of a thick wall.
  - **Hinged:** 6-18 voxels wide (0.75-2.25 m), 14-26 high.
  - **Roll-up:** 18-48 wide, 14-40 high.
  - Regions claimed by another system (the elevator's landing openings) are skipped.
- **Making them real.** The leaf voxels leave the world and are booked in the voxel ledger as *fittings*, so the books stay closed. The door becomes a kinematic Jolt box that turns about the hinge, or rises for a roll-up. **Its collision moves with the leaf:** a closed door blocks a ray through the doorway and an open one does not (DR2, DR3). Bodies are made within 70 m of the player and dropped beyond 90 m. The leaf, a handle and the hinges are drawn as cube instances.
- **Swing.** A door swings away from the player who opens it (`Door.swing_side`). If that side has no room (a stair flight, a wall, furniture) it swings the other way, as a builder would have hung it. 95 degrees in 0.9 s; a roll-up rises in 2.6 s.
- **Obstruction.** It is checked at the angle the leaf is moving to, against three things:
  - the player's capsule;
  - walls and furniture (voxel samples on the leaf);
  - dynamic bodies (a shape query).

  An opening leaf stops where it is (DR4: it stops against a 60 kg crate rather than shoving it). A closing leaf stops and, after 0.6 s held up, `Door.on_blocked` re-opens it (DR4b), so a door never pushes through a person.
- **Locks.** Roll-up service doors and about one interior door in nine are locked. [E] rattles them ("It's locked.").
- **Blasts.** An explosion damages doors by distance and blast size; wood takes about half the blast a steel door can. A broken door is blown off as a voxel debris body, with its voxels booked from fittings back to bodies (DR8).
- **Smoke.** A closed door is a solid box for the volumetric smoke; open, broken or blown-off doors are not (DR5, E18).
- **When its wall goes.** Every 0.5 s each door checks that it still has a wall to hang in: a jamb or the lintel, and the sill. A door whose wall was carved, blasted or collapsed falls as debris instead of hanging in the air (DR10).
- **Stepped with the physics.** Doors and the elevator move their kinematic bodies in the fixed physics step with that step's time, not per rendered frame (tested at 30, 60 and 144 rendered frames per second: E19, E20).
- **Known gaps.** Doors are Jolt bodies, not voxels. Systems that look only at the voxels therefore pass through a closed door:
  - rifle bullets and the hammer neither damage nor stop it;
  - the bots' line of sight and their shots go through it;
  - the water solver flows through it.

  Blasts break doors and collapses drop them.
- **Sounds** are named by `Door.sound` and mapped to the existing sound set.

Not converted: wardrobe and cupboard doors of the interiors' furniture (they keep their snap-open behaviour), and gates or doors made of materials other than wood, sheet metal and wood panelling.

## The contextual prompt

`Game::updateMechanisms` picks, each frame, the nearest thing within reach that [E] would act on: a door, an elevator landing button, the car's panel button under the crosshair, or the machine room. It shows a key cap and the action under the crosshair ("[E] Open Door", "[E] Close Door", "[E] Call Elevator", "[E] Select Floor 10", "[E] Inspect Machinery").
- The prompt fades in at 8/s and out at 6/s.
- The text follows the state: an open door offers "Close Door" also when the player looks through the doorway; a locked door says "Locked"; an elevator in a fault says "Elevator Out of Service".
- The key cap shows the player's own binding.
- With a game controller connected, the cap shows **X**, and the controller's X button does what [E] does whenever the prompt shows something. With no prompt it does nothing (it does not fall through to [E]'s old behaviour). Walking on foot with a controller was not supported before phase 3 and still is not; only the use button was added.
- [E] uses the prompt's target first. If there is none, [E] does what it did before (interiors, then clearing charges and wrecking balls).
- The texts come from `scripts/interaction_prompt.lua`.

## Lua scripting

### Evaluation (why Lua 5.1, and how it is fenced in)

| Question | Finding |
|---|---|
| Existing scripting | None. The game had no scripting layer; behaviour was all C++. |
| Licence | Lua 5.1.5 is MIT (`third_party/lua51/COPYRIGHT`). Compatible with the project; recorded in `DEPENDENCIES_AND_LICENSES.md`. |
| Source | lua.org is not reachable from the build machine, so the unmodified 5.1.5 sources come from the `lupa` 2.9 source package on PyPI. Its sha256 was checked against the PyPI index. `ORIGIN.txt` says so. The files were not compared byte for byte with the lua.org tarball. |
| Build | 52 C files, compiled as a static library `lua51` (C, `LUA_USE_POSIX` on Linux; plain ANSI on Windows) by CMake for both platforms. The scripts are embedded at configure time into a generated header (`ScriptsBuiltin.h`), so the game runs without the `scripts/` folder. A `scripts/` folder next to the game overrides them for modding and tuning. |
| Overhead | The host's state after loading the five scripts is about 60 KB. A call from C++ (a table in, a value out) costs about 0.3 µs on this machine (test L1, 20 000 calls). While the elevator is drawn it makes about 22 calls a frame (button lamps, indicator, dispatcher). Doors call on interaction, and the prompt asks `Prompt.text` once a frame for the door in reach. |
| Security | A sandbox:
  - only the `base`, `table`, `string` and `math` libraries are opened;
  - `dofile`, `loadfile`, `load`, `loadstring`, `require`, `module`, `newproxy`, `collectgarbage`, `gcinfo`, `getfenv`, `setfenv`, `coroutine` and `string.dump` are removed; there is no `io`, `os`, `package` or `debug`, and no code can be loaded at run time;
  - precompiled (bytecode) chunks are refused, also from `scripts/`;
  - an allocator caps the state at 8 MB;
  - an instruction budget of 200 000 per call (count hook) stops runaway scripts. Once over budget every further instruction fails, so `pcall` cannot catch the error and carry on;
  - every call from the host - looking up the function, building the argument table, the call, reading the results - runs inside `lua_cpcall`, so a failed allocation is a caught error and not a Lua panic, which would end the process;
  - after a memory error the state is collected, and restarted from the scripts if it stays full;
  - a script error is logged and the native fallback is used.

  Test L2 shows:
  - the sandbox globals listed above are absent;
  - an endless loop is stopped in under a millisecond, also when it is wrapped in `pcall`;
  - bytecode is refused and a 16 MB allocation is refused;
  - a global table kept at the cap does not take the host down;
  - the host still answers afterwards.

  These protections were added after the independent review broke the first version (`REVIEW_PHASE3.md`). |
| Memory | Capped at 8 MB per state, about 36 KB in use |
| Game loop | Calls are synchronous, on the main thread, from the systems that own the objects. Scripts hold no state the engine depends on between frames; each call gets a fresh table describing the object. |
| Physics access | **Deliberately none.** Scripts decide (open or close, which floor next, what the prompt says, which failure step comes next) and the C++ systems act through the engine's real APIs (Jolt bodies, `MoveKinematic`, shape queries, the voxel world). No script can hold a body pointer, move a body or bypass an obstruction check. This keeps the physics deterministic and safe, and avoids inventing script APIs the engine does not have. |

### The scripts (`scripts/`)

| Script | Called by | Functions |
|---|---|---|
| `door_controller.lua` | `Doors.cpp` | `Door.interact` (open / close / rattle), `Door.swing_side`, `Door.on_blocked` (wait, then reverse), `Door.sound` |
| `interaction_prompt.lua` | `Doors.cpp`, `Elevator.cpp` | `Prompt.text` for doors, roll-ups, landings, the car panel and the machine room |
| `elevator_button.lua` | `Elevator.cpp` | `Button.label`, `Button.lamp`, `Button.indicator` |
| `elevator_controller.lua` | `Elevator.cpp` | `Elevator.next_stop` (collective dispatch), `Elevator.dwell` |
| `mechanism_controller.lua` | `Elevator.cpp` (developer tests) | `Mechanism.sequence`: timed failure steps for the five scripted elevator tests |

Every function has a native fallback. A script's answer is checked before use: the dispatcher's floor must exist and be called, and the dwell is clamped to 1-30 s. Unknown door actions do nothing. A missing, broken or nonsensical script therefore degrades to the built-in behaviour rather than to a bad index. The developer test script `mechanism_controller.lua` is not built into the game; it is loaded from `scripts/` only, which only the Development package ships.
