-- architect_lab.lua - Interactive DEV-ONLY building controller for dev_maps/architect_lab.
-- Pure Lua logic following ArchGame's ScriptHost conventions (same pattern as door_controller.lua).
-- Controls: light switches, main electrical breaker, lamps, doors, and openable/breakable windows.

ArchitectLab = {}

ArchitectLab.breakerOn = true
ArchitectLab.switches = {}   -- switch_id -> { on = bool, room = str, floor = int, power_w = num }
ArchitectLab.lamps    = {}   -- lamp_id   -> { on = bool, room = str, floor = int, brightness = num }
ArchitectLab.doors    = {}   -- door_id   -> { state = "closed"|"open"|"locked", angle = num }
ArchitectLab.windows  = {}   -- win_id    -> { state = "closed"|"open"|"broken", health = num }

function ArchitectLab.init()
  ArchitectLab.breakerOn = true
  ArchitectLab.switches = {}
  ArchitectLab.lamps = {}
  ArchitectLab.doors = {}
  ArchitectLab.windows = {}

  -- Ground lobby main breaker + 5 floors of apartments (left/right units + stairwell)
  for fl = 0, 4 do
    local zones = { "lobby_stair", "apt_west", "apt_east" }
    for _, z in ipairs(zones) do
      local sid = string.format("sw_f%d_%s", fl, z)
      local lid = string.format("lamp_f%d_%s", fl, z)
      ArchitectLab.switches[sid] = { on = true, room = z, floor = fl, power_w = (z == "lobby_stair") and 120 or 180 }
      ArchitectLab.lamps[lid]    = { on = true, room = z, floor = fl, brightness = 1.0 }
    end

    -- Doors: apartment entries + stairwell door
    ArchitectLab.doors[string.format("door_f%d_west", fl)]  = { state = "closed", locked = false, swing_deg = 95 }
    ArchitectLab.doors[string.format("door_f%d_east", fl)]  = { state = "closed", locked = false, swing_deg = 95 }
    ArchitectLab.doors[string.format("door_f%d_stair", fl)] = { state = "closed", locked = false, swing_deg = 95 }

    -- Windows: west, east, north, south bays
    for _, side in ipairs({ "n1", "n2", "s1", "s2", "w1", "e1" }) do
      local wid = string.format("win_f%d_%s", fl, side)
      ArchitectLab.windows[wid] = { state = "closed", health = 100 }
    end
  end

  -- Main lobby double entrance & rooftop penthouse door
  ArchitectLab.doors["door_main_entrance"] = { state = "closed", locked = false, swing_deg = 100 }
  ArchitectLab.doors["door_roof_access"]   = { state = "closed", locked = false, swing_deg = 95 }
  ArchitectLab.switches["sw_main_breaker"] = { on = true, room = "main_panel", floor = 0, power_w = 0 }
end

local function sync_lamps()
  for sid, sw in pairs(ArchitectLab.switches) do
    if sid ~= "sw_main_breaker" then
      local lid = string.gsub(sid, "^sw_", "lamp_")
      local lamp = ArchitectLab.lamps[lid]
      if lamp then
        lamp.on = ArchitectLab.breakerOn and sw.on
        lamp.brightness = lamp.on and 1.0 or 0.0
      end
    end
  end
end

function ArchitectLab.toggle_switch(switch_id)
  if switch_id == "sw_main_breaker" then
    ArchitectLab.breakerOn = not ArchitectLab.breakerOn
    ArchitectLab.switches["sw_main_breaker"].on = ArchitectLab.breakerOn
    sync_lamps()
    return {
      action = ArchitectLab.breakerOn and "breaker_on" or "breaker_off",
      sound  = ArchitectLab.breakerOn and "switch_heavy_on" or "switch_heavy_off",
      power  = ArchitectLab.breakerOn,
    }
  end
  local sw = ArchitectLab.switches[switch_id]
  if not sw then return { action = "none", sound = "" } end
  sw.on = not sw.on
  sync_lamps()
  local lit = ArchitectLab.breakerOn and sw.on
  return {
    action = lit and "light_on" or "light_off",
    sound  = lit and "switch_on" or "switch_off",
    lit    = lit,
  }
end

function ArchitectLab.interact_door(door_id, player_side)
  local d = ArchitectLab.doors[door_id]
  if not d then return { action = "none", sound = "" } end
  if d.locked then return { action = "rattle", sound = "door_locked" } end
  if d.state == "closed" then
    d.state = "open"
    return { action = "open", sound = "door_open", swing = (player_side or 1) >= 0 and -1 or 1 }
  else
    d.state = "closed"
    return { action = "close", sound = "door_close", swing = 0 }
  end
end

function ArchitectLab.interact_window(win_id)
  local w = ArchitectLab.windows[win_id]
  if not w or w.state == "broken" then return { action = "none", sound = "" } end
  if w.state == "closed" then
    w.state = "open"
    return { action = "window_open", sound = "window_slide_open" }
  else
    w.state = "closed"
    return { action = "window_close", sound = "window_slide_close" }
  end
end

function ArchitectLab.damage_window(win_id, dmg)
  local w = ArchitectLab.windows[win_id]
  if not w or w.state == "broken" then return false end
  w.health = w.health - (dmg or 50)
  if w.health <= 0 then
    w.health = 0
    w.state = "broken"
    return true -- shattered
  end
  return false
end

function ArchitectLab.interact(kind, id, player_side)
  if kind == "switch" then return ArchitectLab.toggle_switch(id) end
  if kind == "door"   then return ArchitectLab.interact_door(id, player_side) end
  if kind == "window" then return ArchitectLab.interact_window(id) end
  return { action = "none", sound = "" }
end

function ArchitectLab.total_power_watts()
  if not ArchitectLab.breakerOn then return 0 end
  local total = 0
  for sid, sw in pairs(ArchitectLab.switches) do
    if sid ~= "sw_main_breaker" and sw.on then total = total + (sw.power_w or 0) end
  end
  return total
end

function ArchitectLab.reset()
  ArchitectLab.init()
end

ArchitectLab.init()
return ArchitectLab
