# The traction elevator of the 20-storey tower (phase 3)

`src/game/Elevator.h/.cpp` (machine, ropes, control, drawing), `src/game/MechanismsGame.cpp` (game glue, prompt, HUD, developer console), `scripts/elevator_controller.lua`, `scripts/elevator_button.lua`, `scripts/mechanism_controller.lua`. Tests: `tools/mechtest` (E01-E19).

**Where it is.** The 20-storey tower is part of the Destruction Laboratory, which is development content (`dev_maps/`, `archgame_dev` only). So the elevator exists **in the Development build only**. The official build has no 20-storey tower; putting an elevator into an official map needs a tower with a lift shaft there.

**Status.**
- Implemented, compiled (Linux and the Windows cross-build).
- Tested headless: 19 elevator tests. These use the game's own classes, Jolt physics, the voxel world and the real player controller, but no renderer.
- **Not run in the Windows game, and not filmed.** No gameplay video exists.

## What is built

| Part | How |
|---|---|
| Shaft | Lift shaft A of the tower's core, 3.5 x 3.25 m, 20 landings. On installation the code checks the shaft against the voxels (open shaft, walls standing, landing leaves present) and refuses to install on a mismatch. A 1.5 m pit is cut into the foundation and rope holes into the machine-room floor; the removed voxels are booked in the voxel ledger as fittings. |
| Car | 1.44 x 2.5 x 1.64 m car (empty mass 1150 kg). It is a kinematic Jolt compound body (floor flush with the sills, roof, three walls, front wall with a 0.9 m door opening) and carries a separate sliding car door. It is drawn with handrails, a ceiling light (dark without power), a 20-button operating panel whose lamps show registered calls, an alarm/stop button, a floor indicator, the car frame (stiles, crosshead, plank), the rope hitch and safety-gear wedges (red when engaged). |
| Counterweight | 1600 kg (car + 45 % of a 1000 kg rated load), its own guide rails, a frame with filler weights, a kinematic body |
| Ropes | 6 steel ropes, 10 mm, 0.35 kg/m, EA 4.2 MN, breaking load about 62 kN each (60-63 kN, no two alike) and lengths within +-3 mm of each other. Each span (sheave to car, deflector to counterweight) is the elastic rope in series with a 100 kN/m hitch spring; it pulls and never pushes. It has its own damping, carries its own tension (at the hitch, and at the sheave where the hanging rope weight is added), its own peak, and breaks when its sheave-side tension passes its breaking load. The load then redistributes to the rest through the same equations. |
| Compensating chains | From the car's underside to the pit and up to the counterweight; they balance the rope weight as the car travels |
| Traction sheave and machine | 640 mm sheave driven by the motor (3200 N m), 18 kg m^2 rotor and sheave inertia, a machine brake (6000 N m static) on the shaft, a deflector sheave over the counterweight. Bedplate, motor with cooling fins, brake drum and shoes (red when applied), controller cabinet with a status lamp. The sheave and deflector are drawn turning with the rope travel. |
| Traction (rope grip) | Capstan law: the grooves can pull on the rope at most (e^(mu alpha) - 1) x the lower tension, with mu alpha = 0.2 pi (an undercut U-groove with 180 degrees of wrap: T1/T2 up to 1.87). Above that the ropes **slide** over the sheave (kinetic friction 80 % of the limit) and grip again when the speeds match and the tensions allow. |
| Drive | S-curve speed command (rated 2.0 m/s, 0.9 m/s^2, jerk 1.2 m/s^3), a speed loop with load-torque feed-forward measured from the rope tensions, and a braking curve that allows for the jerk limit, ending in a 0.15 m/s levelling approach |
| Governor and safety gear | Overspeed governor trips at 115 % of rated speed downwards. Progressive safety gear on the car rails (friction about 1.6 g x the car mass, so about 0.6 g net deceleration), which only works where the rail brackets are still anchored. Ascending overspeed is detected too. |
| Buffers | Car buffer 0.6 m, counterweight buffer 0.5 m, spring 140 kN/m with damping; below them the pit floor |
| Landing doors | The steel leaves in the 20 landing openings become sliding doors driven by the elevator (they open only with the car level at that floor). Shaft B's openings are reserved too (out of service). The door system's scan never turns a landing leaf into an ordinary hinged door. |
| Indicators and buttons | A call button and an indicator at every landing; in the car the panel and an indicator. On the HUD, a floor indicator while the player is in the car. |

**Physics step.** The elevator is stepped with the physics (the game's fixed step, just before each Jolt step, with that step's time), not per rendered frame. The machine, ropes, car and counterweight run in 1/1200 s sub-steps (symplectic Euler) inside it. The car, its door and the counterweight are then moved as kinematic bodies with `MoveKinematic`, so the player, debris and doors collide with them. The player stands on the car floor and rides with it: `Player` now adds the vertical velocity of a kinematic ground (the car, a door), which it previously ignored. Tumbling debris does not count. The ride is tested at 30, 60 and 144 rendered frames per second (E19, E20). The rope drawing is a position-based chain (24 nodes per span, inextensible, sagging when slack). A broken rope falls loose on its broken side.

## Control (state machine)

Idle -> Door Opening -> Boarding -> Door Closing -> Moving -> Approaching Floor -> Leveling -> Stopped -> Door Opening at Destination; Fault and Emergency Stop from anywhere.
- The states only move forward during a trip.
- The doors re-open if the doorway is obstructed while closing: a person in the doorway, or the developer's obstruction switch, which stands in for the light curtain.
- The car never moves unless every landing door is closed and locked. A door opening while moving is an emergency stop.
- Dispatch is collective (`scripts/elevator_controller.lua`):
  - it keeps the direction of travel while calls lie ahead;
  - while moving, it is given the next floor the car can still stop at;
  - the native side only accepts a nearer call than the current target;
  - dwell is 3 s (5 s in the lobby).
- **Faults:** overspeed (the governor trips), ascending overspeed, power lost, motor failed, door interlock, a landing door destroyed, guide rails torn out at the car, the traction machine's floor gone, an obstruction in the shaft, travel time exceeded. In a fault the motor is off and the brake applied.
- **Nobody stays trapped.** A car button in a fault does one of three things:
  - at a floor (within 0.25 m), it releases the doors;
  - between floors, if the machine can still drive the car (ropes whole, safety gear free, motor and machine in place), the alarm brings a rescue run on the drive's battery at 0.3 m/s to the nearest floor, where the doors open;
  - otherwise the player climbs out through the roof hatch to the nearest landing.

  The car stays out of service after any of these. (A landing door destroyed used to leave the controller waiting for ever for the doors to close; it is now a fault. Found by the review; tested by E21 and E22.)

## Interaction

- **[E] Call Elevator** at a landing button.
- **[E] Select Floor N** at the car panel, for the button under the crosshair.
- **[E] Inspect Machinery** in the machine room, which shows the state, speed, sheave rpm, motor torque, brake, ropes and governor.

The prompts come from `scripts/interaction_prompt.lua`. Each prompt shows the key the player has bound and fades in and out. Sounds are mapped to the existing sound set: start, chime, rope snap, governor, impact.

## Destruction meets the elevator

Every 0.5 s the elevator samples the voxel world:
- **Guide rails:** the rail brackets on each storey's shaft walls. Torn out at the car means a fault, and the safety gear cannot grip there.
- **Machine-room floor:** the floor under the machine. If it is gone the machine falls and every rope goes slack.
- **Landing doors:** a blown-off landing door opens the shaft.
- **Shaft obstruction:** voxels in the car's path (rubble from a collapse). The car stops on them and goes out of service.

Smoke enters the shaft through open (or destroyed) landing doors and is held back by closed ones, because closed doors block the volumetric smoke.

## Developer controls (Development build only)

These are console commands, `/elevator ...`, refused unless the build is the Development edition. The elevator itself exists only on the Lab map.
- **Panel:** `/elevator panel` toggles a live panel with every rope's tension, peak and breaking load, plus the machine, the safety chain and the log.
- **Commands:** `goto N`, `place N` (moves the car to a landing), `break N`, `break all`, `safety on/off`, `governor trip`, `brake on/off`, `motor fail`, `power off/on`, `load KG`, `counterweight KG`, `torque NM`, `door block/free`, `estop`, `reset` (which also puts a disabled brake and safety gear back in service).
- **Scripted sequences (`test ...`)** in `scripts/mechanism_controller.lua` (loaded from the Development package's `scripts/` folder; not built into the game): `ropes_one_by_one`, `free_fall_safety`, `free_fall_unprotected`, `motor_failure`, `power_loss`.

## Tests (headless, `mechtest <lab> scripts E`)

| Order's test | mechtest | What it shows |
|---|---|---|
| E1 call, prompt | E19, E01 | The player at the ground-floor landing gets "Call Elevator", presses [E], the car comes |
| E2 doors open | E03-E06, E19 | Landing and car doors open at the floor, close after the dwell, re-open when obstructed |
| E3 enter and exit | E19 | The real player controller walks 3.2 m into the car and out again at floor 10 |
| E4 floor selection | E19, E03, E07 | The panel button under the crosshair ("Select Floor 10"); collective dispatch of three calls |
| E5 physical movement | E02, E03, E15 | Ropes share the weight; travel levels within 2 mm; sheave rim travel equals car travel (no slip); traction lost when overloaded |
| E6 cable failure | E08, E09, E10, E11 | One rope breaks at full speed (5 carry on); all six one by one (tension per rope rises 6/5, 6/4, ...; then free fall); all at once |
| E7 safety system | E09, E10, E12, E13, E14 | Governor trips at 2.3-2.45 m/s, the safety gear stops the car within about 1 m; motor failure, power loss and emergency stop each stop and hold the car |
| E8 shaft damage | E16, E17, E18, E21 | Rubble in the shaft stops the car; the machine-room floor destroyed drops the machine, slackens the ropes and the safety gear holds; smoke enters through an open landing door, not a closed one; a landing door blown off puts the elevator out of service |
| (not trapped) | E22 | Power cut between floors: rescue run to the nearest floor, doors open; held by the safety gear: roof hatch; stopped at a floor: doors released |
| (frame rate) | E20 | The ride of E19 at 144 and at 30 rendered frames per second |

The numbers are in `docs/TEST_REPORT_PHASE3.md`. Plots of the recorded state are in the evidence folder (`elevator_E03_travel.png`, `elevator_E09_ropes.png`, `elevator_E10_E11_falls.png`), labelled as headless simulation.

## Limits

- **Not run in the Windows game and not on a GPU.** Nothing here has been seen rendered. The car, machine and rope geometry is built from coloured boxes (the engine's cube instances), and its look is unknown.
- The ropes are a lumped elastic model, one stretch per span, plus a separate position-based chain for drawing. Rope waves along the length are not simulated.
- The car's guide shoes and the rails are not separate colliders; the car moves on a fixed line. Rail damage is sampled from the shaft wall voxels; the rails do not bend.
- Debris that lands on the car roof does not add load to the ropes; only rubble in the car's path is detected.
- Shaft B is reserved and has no car.
- Only the tallest building of the Lab has an elevator.
