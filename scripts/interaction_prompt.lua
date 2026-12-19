-- interaction_prompt.lua - the text of the contextual prompt ([E] Open Door, [E] Call Elevator, ...).
--
-- Prompt.text(t) is called with the object the player looks at:
--   what   "door" | "rollup" | "landing" | "cabin" | "panel" | "machine"
--   state  that object's state (see door_controller.lua / elevator_controller.lua)
--   locked, here (the cabin is at this landing), moving, floor (1-based, as the buttons show it)
-- It returns the verb shown after the key, or nil for no prompt.

Prompt = {}

function Prompt.text(t)
  if t.what == "door" then
    if t.locked then return "Locked" end
    if t.state == "closed" or t.state == "closing" then return "Open Door" end
    return "Close Door"
  elseif t.what == "rollup" then
    if t.locked then return "Locked" end
    if t.state == "closed" or t.state == "closing" then return "Raise Door" end
    return "Lower Door"
  elseif t.what == "landing" then
    if t.fault then return "Elevator Out of Service" end
    if t.here and t.doors_open then return "Enter Elevator" end
    if t.called then return "Elevator Called" end
    return "Call Elevator"
  elseif t.what == "cabin" then
    if t.fault then return "Emergency Stop - Alarm" end
    return "Select Floor"
  elseif t.what == "machine" then
    return "Inspect Machinery"
  end
  return nil
end
