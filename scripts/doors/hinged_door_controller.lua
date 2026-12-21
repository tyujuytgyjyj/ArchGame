-- scripts/hinged_door_controller.lua
-- Drives real hinged voxel doors embedded in building_entities.json.

hinged_door_controller = {}

function hinged_door_controller.interact(e)
    -- e.target : current target [0=closed, 1=open]
    if e.locked then
        engine.log("hinged_door: locked")
        return "locked"
    end
    if (e.target or 0) > 0.5 then
        return "close"
    else
        return "open"
    end
end
