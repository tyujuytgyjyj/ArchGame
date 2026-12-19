#pragma once
// C++17 port of brihernandez/MouseFlight (MIT License) — War Thunder style mouse-aim
// flight controller + decoupled smooth chase camera rig + Bank-to-Turn / Auto-Level PID.
#include "core/Math.h"
#include "flight/FlightModel.h"

namespace ag::flight {

struct MouseFlightRig {
    Vec3 aimDir{0, 0, 1};      // World-space unit direction of the mouse aim cursor
    Vec3 camDir{0, 0, 1};      // Decoupled smooth camera forward direction
    Vec3 camUp{0, 1, 0};       // Decoupled smooth camera up vector
    bool initialized = false;

    // Tuning (faithful to brihernandez/MouseFlight)
    float camSmoothSpeed = 9.0f;
    float aggressiveTurnAngleDeg = 12.0f;
    float pitchGain = 2.6f;
    float yawGain = 1.8f;
    float rollGain = 2.2f;
    float levelGain = 2.4f;

    void reset(const Vec3& forward);

    // Rotate aimDir intuitively around the current camera's Right & Up axes (zero gimbal lock!)
    void rotateAim(float mouseDxRad, float mouseDyRad);

    // Smoothly damp camera rig toward aimDir (independent of aircraft vibration!)
    void updateCameraRig(float dt, float headYaw, float headPitch);

    // Compute War Thunder Arcade Controls (with manual A/D roll override + auto-level!)
    Controls computeControls(const FlightModel& fm, float dt,
                             float manualRoll, float throttle, float brake,
                             bool gearDown, float flaps, bool engineOn) const;
};

}  // namespace ag::flight
