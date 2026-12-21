-- elevator_controller.lua - the dispatcher of the traction elevator (collective control).
--
-- The native side (src/game/Elevator.cpp) owns everything physical: the traction machine, the ropes, the brake, the governor
-- and safety gear, the doors and their interlocks. It asks this script only the questions an elevator controller answers:
-- which call to serve next, and how long the doors stay open. A script error falls back to "nearest call".
--
-- Elevator.next_stop(t)
--   t.floor       standing: the floor the cabin is at; moving: the next floor it can still stop at (0-based)
--   t.direction   +1 up, -1 down, 0 idle
--   t.moving      true while the cabin travels (then t.floor itself may be chosen)
--   t.calls       string of 0/1 per floor: "1" = a landing or cabin call is registered at that floor
--   t.floors      number of floors
-- returns the floor to go to next, or -1 when nothing is waiting.
--
-- Collective control: keep going the way you are going while there are calls ahead; then turn round; when idle take the
-- nearest call (ties: the lower floor).

Elevator = {}

Elevator.DOOR_DWELL = 3.0       -- seconds the doors stay open at a stop
Elevator.DOOR_DWELL_LOBBY = 5.0 -- longer at the ground floor

local function called(t, f)
  return string.sub(t.calls, f + 1, f + 1) == "1"
end

function Elevator.next_stop(t)
  local n = t.floors
  local ahead = t.moving and 0 or 1
  if t.direction > 0 then
    for f = t.floor + ahead, n - 1 do if called(t, f) then return f end end
  elseif t.direction < 0 then
    for f = t.floor - ahead, 0, -1 do if called(t, f) then return f end end
  end
  local best, bestd = -1, 1e9
  for f = 0, n - 1 do
    if called(t, f) then
      local dd = math.abs(f - t.floor)
      if dd < bestd then best, bestd = f, dd end
    end
  end
  return best
end

function Elevator.dwell(t)
  if t.floor == 0 then return Elevator.DOOR_DWELL_LOBBY end
  return Elevator.DOOR_DWELL
end
