-- scripts/window_controller.lua
-- Drives openable/closable translucent voxel casement windows.

window_controller = {}

function window_controller.interact(e)
    if (e.target or 0) > 0.5 then
        return "close"
    else
        return "open"
    end
end
