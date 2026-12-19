// Between the player and the control surfaces:
//  - the mouse-aim "instructor" (fly the nose to where the camera points),
//  - fly-by-wire (F-16: stick = G / roll-rate command, AoA limiter),
//  - assists per realism level (Arcade: auto-coordination, stall and spin protection;
//    Realistic: instructor protection only in mouse aim; Simulator: nothing).
#pragma once

#include "flight/FlightModel.h"

namespace ag::flight {

enum class Realism { Arcade = 0, Realistic = 1, Simulator = 2 };

struct PilotInput {
    bool mouseAim = true;
    Vec3 aimDir{0, 0, -1};     // world direction the player wants the nose to point (mouse aim)
    float pitch = 0, roll = 0, yaw = 0;   // keyboard / stick (-1..1). In mouse aim they override the instructor
    float throttle = 0.8f;
    float flaps = 0, airbrake = 0, brake = 0, trim = 0;
    bool gearDown = true, engineOn = true;
    float agl = 1e4f;          // height of the wheels above the ground (m): arcade terrain floor and auto-flare
};

// What the arcade instructor is doing (HUD / tests).
struct ArcadeState {
    float bankCmd = 0;        // deg
    float nCmd = 1;           // load factor commanded
    float pathErr = 0;        // deg between the flight path and the aim
    bool alphaLimited = false, floorActive = false, flaring = false, rotating = false;
    bool levelling = false;   // a roll key was let go: rolling the wings level
    bool syncAim = false;     // this frame: the caller should put the aim on the flight path
};

class Pilot {
public:
    Controls fly(const FlightModel& fm, const PilotInput& in, Realism realism, float dt);
    void reset() {
        nzInt_ = aiInt_ = elevInt_ = rudInt_ = 0;
        rollOverride_ = levelling_ = false;
        levelTime_ = 0;
        arc = ArcadeState();
    }
    // stall speed (m/s TAS at the current altitude and mass, flaps as set), from the wing data
    static float stallSpeed(const FlightModel& fm);
    ArcadeState arc;
    // angle of attack where the main wing stalls (rad), estimated from the airfoil data
    static float stallAlpha(const AircraftDef& d);
    float lastNzCmd = 1;

private:
    // Arcade + mouse aim: the instructor flies the flight path (not the nose) onto the aim
    Controls flyArcade(const FlightModel& fm, const PilotInput& in, float dt, Controls c);
    float nzInt_ = 0;
    float aiInt_ = 0;   // mouse-aim instructor: elevator integrator of its G loop
    float elevInt_ = 0, rudInt_ = 0;   // arcade loops
    bool rollOverride_ = false, levelling_ = false;
    float lastV_ = 0, accel_ = 0;
    bool landed_ = false;   // wheels touched with the power back: lift dump through small bounces
    float landedTheta_ = 0; // body pitch at that touchdown (rad)
    float levelTime_ = 0;
};

}  // namespace ag::flight
