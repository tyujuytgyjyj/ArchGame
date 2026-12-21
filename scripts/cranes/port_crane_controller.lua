-- port_crane_controller.lua
-- Compact ground lifting vehicles only (Reach Stacker, Forklift).
-- Giant STS / RTG cranes and ships are intentionally STATIC (not enterable).
-- Controls (Teardown-style, 3rd-person exterior camera):
--   [F]         Enter / Exit
--   [WASD]      Drive / Steer
--   [LMB / RMB] Raise / Lower forks or boom
--   [Space]     Grab / Release

PortCrane = {}

local LABELS = {
  reach_stacker = "Reach Stacker",
  forklift      = "Forklift",
}

function PortCrane.label(t)
  if t and t.asset_id and LABELS[t.asset_id] then
    return LABELS[t.asset_id]
  end
  return "Forklift"
end

function PortCrane.prompt(t)
  if not t then return nil end
  local name = PortCrane.label(t)
  if t.occupied then
    local lock = t.holding and "Space Release" or "Space Grab"
    return "WASD Drive  |  LMB/RMB Lift/Lower  |  " .. lock .. "  |  F Exit"
  end
  return "Drive " .. name
end

function PortCrane.canEnter(t)
  if not t then return false end
  if t.asset_id ~= "reach_stacker" and t.asset_id ~= "forklift" then return false end
  return (t.dist or 999) <= (t.range or 7.5)
end
