-- port_truck_controller.lua
-- Clean, sandboxed gameplay logic for drivable port trucks, flatbed trucks, and trailers.
-- Controls (Teardown-style, 3rd-person exterior camera):
--   [F]     Enter / Exit vehicle
--   [WASD]  Drive / Steer
--   [Space] Hitch / Detach trailer (fifth-wheel)

PortTruck = {}

local LABELS = {
  semi_tractor         = "Semi Tractor",
  semi_tractor_red     = "Heavy Semi Tractor",
  flatbed_truck_pipes  = "Flatbed Truck (Pipes)",
  flatbed_truck_crates = "Flatbed Truck (Crates)",
  chassis_trailer      = "Container Trailer",
  man_tgx_trailer      = "MAN TGX Trailer",
  forklift_big         = "Heavy Forklift",
  telehandler          = "Telehandler",
}

function PortTruck.label(t)
  if t and t.asset_id and LABELS[t.asset_id] then
    return LABELS[t.asset_id]
  end
  return "Port Truck"
end

function PortTruck.prompt(t)
  if not t then return nil end
  local name = PortTruck.label(t)
  if t.occupied then
    if t.attached then
      return "WASD Drive  |  Space Detach Trailer  |  F Exit"
    elseif t.can_attach then
      return "WASD Drive  |  Space Hitch Trailer  |  F Exit"
    end
    return "WASD Drive  |  F Exit"
  end
  return "Drive " .. name
end

function PortTruck.canEnter(t)
  if not t then return false end
  if t.asset_id == "chassis_trailer" or t.asset_id == "man_tgx_trailer" then return false end
  return (t.dist or 999) <= (t.range or 7.5)
end
