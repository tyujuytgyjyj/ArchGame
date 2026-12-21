-- scripts/smart_door_controller.lua
-- Drives the double-leaf automatic electronic sliding glass entrance door.
-- Called by ArchGame DEV BuildingEntities host.

smart_door_controller = {}

function smart_door_controller.update(e)
    -- e.dist     : distance from player to door center (metres)
    -- e.locked   : boolean (set by adjacent keypad switch)
    -- e.pos      : current normalized open amount [0..1]
    -- e.sensor_r : proximity detection radius (metres)
    local r = e.sensor_r or 3.4
    if e.locked then
        return "close"
    end
    if e.dist ~= nil and e.dist <= r then
        return "open"
    end
    return "close"
end

function smart_door_controller.interact_keypad(e)
    if e.locked then
        engine.log("smart_door: unlocked")
        return "unlock"
    else
        engine.log("smart_door: locked")
        return "lock"
    end
end
