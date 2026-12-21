-- scripts/light_switch_controller.lua
-- Drives wall-mounted light switches linked to anchored ceiling lamps by circuit ID.

light_switch_controller = {}

function light_switch_controller.interact(e)
    if e.on then
        engine.log("light_switch: circuit " .. tostring(e.circuit) .. " OFF")
        return "off"
    else
        engine.log("light_switch: circuit " .. tostring(e.circuit) .. " ON")
        return "on"
    end
end
