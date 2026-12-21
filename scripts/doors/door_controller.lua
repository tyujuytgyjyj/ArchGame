-- door_controller.lua - what a door does when the player uses it.
--
-- Called by src/game/Doors.cpp with a flat table that describes one door:
--   kind        "hinged" | "rollup"
--   state       "closed" | "opening" | "open" | "closing" | "blocked"
--   locked      true when it is locked
--   player_side +1 / -1: which side of the leaf the player stands on (along the leaf's normal)
--   blocked_for seconds the leaf has been held up by something in its way (Door.on_blocked)
-- The script only decides. The engine moves the door (a kinematic body whose collision turns with the leaf), checks
-- obstructions and plays the sounds this script names.

Door = {}

Door.SWING_DEG = 95          -- how far a hinged door opens
Door.SWING_SECONDS = 0.9     -- time for a full swing
Door.ROLLUP_SECONDS = 2.6    -- a roll-up door rises slowly

-- The action for [E]: "open", "close" or "rattle" (locked).
function Door.interact(d)
  if d.locked then return "rattle" end
  if d.state == "closed" or d.state == "closing" then return "open" end
  return "close"
end

-- Which way a hinged door swings: away from the player who opens it.
function Door.swing_side(d)
  if d.player_side >= 0 then return -1 end
  return 1
end

-- Something is in the leaf's way: "wait" a moment, then "reverse" (never push through a person).
function Door.on_blocked(d)
  if d.blocked_for > 0.6 then return "reverse" end
  return "wait"
end

-- The sound for an action d.action (names the engine knows: "door_open", "door_close", "door_locked", "rollup").
function Door.sound(d)
  if d.action == "rattle" then return "door_locked" end
  if d.kind == "rollup" then return "rollup" end
  if d.action == "open" then return "door_open" end
  return "door_close"
end
