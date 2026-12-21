-- elevator_button.lua - labels and lamps of the elevator's buttons and indicator.
--
-- Button.label(t): t.floor is the storey index (0 = ground). Ground floor shows "G", the rest their number.
-- Button.lamp(t):  true when the button's lamp is lit (t.registered = the call is in the queue).
-- Button.indicator(t): what the floor indicator shows: the floor and an arrow for the direction of travel.

Button = {}

function Button.label(t)
  if t.floor == 0 then return "G" end
  return tostring(t.floor)
end

function Button.lamp(t)
  return t.registered == true
end

function Button.indicator(t)
  local arrow = ""
  if t.direction > 0 then arrow = "^" elseif t.direction < 0 then arrow = "v" end
  return Button.label({floor = t.floor}) .. arrow
end
