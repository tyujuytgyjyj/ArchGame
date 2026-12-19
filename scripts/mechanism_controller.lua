-- mechanism_controller.lua - the developer test sequences of the elevator laboratory (Development build only).
--
-- Mechanism.sequence(t) returns the step of a scripted failure test at time t.time (seconds since it started) as a string
-- the native side carries out ("" = nothing this time, "done" = the test is over). The steps only *trigger* failures;
-- what happens next is the elevator's physics:
--   "break_rope:N"     break suspension rope N (1-based)
--   "break_all"        break every suspension rope
--   "safety_off" / "safety_on"   disable / enable the safety gear
--   "brake_off" / "brake_on"     disable / enable the machine brake
--   "motor_fail"       the traction motor loses its torque
--   "power_loss"       mains power lost (the brake drops, the controller stops)
--   "estop"            emergency stop
--   "goto:N"           send the car to floor N
-- t.test is the test's name.

Mechanism = {}

local tests = {
  -- one rope after the other while the car travels up at full speed: the others take its load (the tension per rope rises
  -- 6/5, 6/4, ...); with the last one gone the car falls, the governor trips and the safety gear stops it on its rails
  ropes_one_by_one = { {0.5, "goto:19"}, {5.0, "break_rope:1"}, {6.5, "break_rope:2"}, {8.0, "break_rope:3"}, {9.5, "break_rope:4"},
                       {11.0, "break_rope:5"}, {12.5, "break_rope:6"}, {22.0, "done"} },
  -- total suspension failure with the safety gear in service: the governor trips and the gear stops the car on its rails
  free_fall_safety = { {0.5, "goto:18"}, {6.0, "break_all"}, {14.0, "done"} },
  -- the same with the safety gear and the brake disabled: the car falls onto the pit buffers
  free_fall_unprotected = { {0.5, "goto:18"}, {5.0, "safety_off"}, {5.1, "brake_off"}, {6.0, "break_all"}, {16.0, "done"} },
  -- the traction motor loses its torque at full speed: the controller faults, the brake stops and holds the car
  motor_failure = { {0.5, "goto:14"}, {6.0, "motor_fail"}, {12.0, "done"} },
  -- mains power lost at full speed: the brake drops (fail-safe), the car stops, the car lights go out
  power_loss = { {0.5, "goto:14"}, {6.0, "power_loss"}, {12.0, "done"} },
}

function Mechanism.sequence(t)
  local steps = tests[t.test]
  if not steps then return "done" end
  local out = ""
  for _, s in ipairs(steps) do
    if s[1] > t.prev and s[1] <= t.time then
      if out ~= "" then out = out .. ";" end
      out = out .. s[2]
    end
  end
  return out
end
