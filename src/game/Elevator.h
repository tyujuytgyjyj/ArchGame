// A traction elevator: car, counterweight, six suspension ropes over a traction sheave, the electric machine and its brake,
// an overspeed governor with progressive safety gear, pit buffers, landing and car doors - installed in a lift shaft of the
// 20-storey tower of the Destruction Laboratory.
//
// Physics (src/game/Elevator.cpp, own fixed sub-steps of 1/1200 s):
//   * each rope is an elastic steel rope on each side of the sheave: T = EA/l * stretch + damping (it cannot push); the car
//     hangs on the car-side tensions, the counterweight on the other side's. A broken rope carries nothing: the others take
//     its share, stretch further and get closer to their breaking load;
//   * the ropes drive (and are driven by) the sheave through friction (capstan: T_high <= T_low * e^(mu*alpha)); beyond that the
//     ropes slip on the sheave;
//   * the machine: J dw/dt = motor torque - brake torque + r (sum T_cw - sum T_car). The motor follows a speed profile
//     (acceleration-limited, levelling at the floor); the brake holds whenever the car stands or the power is lost;
//   * the governor trips at 115 % of rated speed downwards; the safety gear then clamps the guide rails (if they are intact
//     where the car is) and stops the car at a limited deceleration. The buffers in the pit stop a car (or counterweight)
//     that comes down past its lowest landing;
//   * the car stops on static material in its way (debris in the shaft), and leaves service when the shaft round it is
//     damaged, the rails are gone, or the machine room floor under the machine is destroyed (then the machine falls and every
//     rope goes slack).
// The ropes are also drawn as flexible chains (position-based dynamics, 24 points a side): straight under tension, sagging and
// swinging when slack, whipping free when broken.
//
// Gameplay: landing call buttons, a car operating panel whose buttons the player presses by looking at them ([E]), a floor
// indicator, door interlocks (the car does not move unless every landing door and the car door are closed; doors re-open on an
// obstruction). The dispatching decisions and the button lamps come from scripts/elevator_controller.lua and elevator_button.lua.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/Math.h"
#include "physics/Physics.h"

namespace world { struct Building; struct World; }

namespace ag {

class VoxelWorld;
class Destruction;
class DoorSystem;
class ScriptHost;
struct FrameData;

struct ElevatorRope {
    bool broken = false;
    float tCar = 0.0f, tCw = 0.0f;      // tension at the car / counterweight hitch (N)
    float tSheave = 0.0f;               // highest tension along the rope (at the sheave: hitch tension + hanging rope weight)
    float peak = 0.0f;
    float breakN = 62000.0f;            // minimum breaking load of a 10 mm wire rope
    float slack = 0.0f;                 // individual length tolerance (m): real ropes are never exactly equal
    // visual chains (car side, counterweight side): points and their previous positions
    std::vector<Vec3> pc, pcPrev, pw, pwPrev;
    bool looseCar = false, looseCw = false;   // an end that has let go (after a break)
};

class ElevatorSystem {
public:
    enum class State { Idle, DoorOpening, Boarding, DoorClosing, Moving, Approaching, Leveling, Stopped, DoorOpeningAtDest, Fault, EmergencyStop };
    static const char* stateName(State s);

    ElevatorSystem(VoxelWorld& world, Physics& phys, Destruction& des, DoorSystem& doors, ScriptHost* scripts);
    ~ElevatorSystem();
    // Installs the elevator in lift shaft A of the laboratory tower (the generator's layout, checked against the voxels).
    bool installLabTower(const world::Building& tower);
    // Installs a full-scale voxel traction elevator inside any qualifying medium or tall building across any map.
    bool installBuilding(const world::Building& b);
    static bool qualifiesForElevator(const world::Building& b);
    static constexpr int maxElevatorsPerMap() { return 24; }
    uint32_t buildingId() const { return buildingId_; }
    // Reserves both lift shafts' landing openings with the door system before it scans the world (so the scanner never turns
    // a landing leaf into an ordinary hinged door). Call right after the door system is made.
    static void claimLabTower(const world::Building& tower, DoorSystem& doors);
    // the laboratory's 20-storey tower (the tallest building), or nullptr
    static const world::Building* findLabTower(const world::World& w);
    bool installed() const { return installed_; }

    void update(float dt, const Vec3& playerFeet, bool playerInCarAllowed = true);
    void draw(FrameData& f, const Vec3& cam) const;

    // interaction ---------------------------------------------------------------------------------
    struct Target { int kind = 0; int floor = -1; float dist = 0; std::string prompt; };   // kind 1 landing, 2 car panel, 3 machine
    bool target(const Vec3& eye, const Vec3& fwd, Target& out) const;
    std::string use(const Target& t, std::string& msg);   // returns a sound name ("" none)

    // controls (gameplay calls; the developer controls below)
    void callAt(int floor);
    void selectFloor(int floor);
    void emergencyStop();
    void reset();                          // out of fault, ropes renewed (developer)
    // developer controls (Development build only; the game never calls them in the official build)
    void breakRope(int i);
    void breakAll();
    void setSafetyGear(bool on) { safetyEnabled_ = on; }
    void setBrake(bool on) { brakeEnabled_ = on; }
    void failMotor() { motorFailed_ = true; }
    void powerLoss() { power_ = false; }
    void setPower(bool on) { power_ = on; }
    void setCarLoad(float kg) { carLoad_ = std::max(0.0f, kg); }
    void setCounterweight(float kg) { cwMass_ = std::max(100.0f, kg); }
    void setMotorTorque(float nm) { motorMaxT_ = std::max(0.0f, nm); }
    void setDoorBlock(bool blocked) { doorTestBlock_ = blocked; }
    void teleportCar(int floor);
    // developer: trip the overspeed governor by hand (the governor's test lever): the safety gear engages if it is in service
    void tripGovernor() {
        if (governorTripped_) return;
        governorTripped_ = true;
        if (safetyEnabled_) safetyEngaged_ = true;
        enterFault("governor tripped by hand (test)");
    }
    bool runTest(const std::string& name);   // a scripted failure sequence (scripts/mechanism_controller.lua)

    // state for the HUD, tests and the developer panel -------------------------------------------
    State state() const { return state_; }
    int floors() const { return (int)landingY_.size(); }
    int currentFloor() const;              // nearest landing
    int direction() const { return dir_; }
    float carY() const { return yCar_; }   // car floor (m)
    float carSpeed() const { return vCar_; }
    float cwY() const { return yCw_; }
    float sheaveAngle() const { return theta_; }
    float sheaveSpeed() const { return omega_; }
    float motorTorque() const { return motorT_; }
    float brakeTorque() const { return brakeT_; }
    bool governorTripped() const { return governorTripped_; }
    bool safetyEngaged() const { return safetyEngaged_; }
    bool safetyEnabled() const { return safetyEnabled_; }
    bool brakeEnabled() const { return brakeEnabled_; }
    bool brakeApplied() const { return brakeOn_; }
    bool motorFailed() const { return motorFailed_; }
    bool power() const { return power_; }
    bool slipping() const { return slipping_; }
    bool onBuffer() const { return carBufferF_ > 0.0f; }
    float carBufferForce() const { return carBufferF_; }
    float landingY(int f) const { return landingY_[(size_t)f]; }
    float carMass() const;
    float cwMass() const { return cwMass_; }
    float carLoad() const { return carLoad_; }
    float peakDecel() const { return peakDecel_; }
    float impactSpeed() const { return impactSpeed_; }
    const std::vector<ElevatorRope>& ropes() const { return ropes_; }
    int intactRopes() const;
    bool doorsClosed() const;
    bool carDoorOpen() const { return carDoor_ > 0.02f; }
    float carDoorOpenFrac() const { return carDoor_ / std::max(0.1f, carDoorMax_); }
    uint32_t landingDoor(int f) const { return landingDoors_[(size_t)f]; }
    const std::string& faultReason() const { return fault_; }
    bool playerInCar() const { return playerIn_; }
    bool calls(int f) const { return calls_[(size_t)f] != 0; }
    std::string indicatorText() const;
    std::vector<std::string> log;          // what happened (tests, developer panel): newest last
    std::vector<std::pair<std::string, Vec3>> sounds;   // sound events for the game to play (drained by the game)
    float time() const { return t_; }
    bool shaftDamaged() const { return shaftDamaged_; }
    bool railsDamagedAtCar() const { return railsBrokenAtCar_; }
    bool machineFell() const { return machineFell_; }
    float playerExtraKg = 80.0f;           // a person in the car
    // the way out through the roof hatch: the nearest landing, a step into the lobby (the game moves the player there)
    Vec3 hatchExit() const { return Vec3(doorX_ - 1.2f, landingY_[(size_t)currentFloor()] + 0.05f, 0.5f * (doorZ0_ + doorZ1_)); }
    bool rescuing() const { return rescue_; }
    // geometry for the tests (tools/mechtest)
    Vec3 carCentreForTest() const { return carCentre(); }
    uint64_t carvedForTest() const { return carved_; }   // voxels the installation cut (pit, rope holes), booked as fittings
    Vec3 machinePosForTest() const { return Vec3(sheaveX_ + 0.6f, machineFloorY_, sheaveZ_); }
    float doorXForTest() const { return doorX_; }
    float doorZ0ForTest() const { return doorZ0_; }
    float doorZ1ForTest() const { return doorZ1_; }
    Vec3 shaftMinForTest() const { return Vec3(shaftMin_.x, pitY_, shaftMin_.z); }
    Vec3 shaftMaxForTest() const { return shaftMax_; }

private:
    VoxelWorld& world_;
    Physics& phys_;
    Destruction& des_;
    DoorSystem& doors_;
    ScriptHost* scripts_;
    bool installed_ = false;
    uint32_t buildingId_ = 0;
    // geometry (world metres): the shaft, the car's and counterweight's footprints, the machine
    Vec3 shaftMin_, shaftMax_;
    float doorX_ = 0, doorZ0_ = 0, doorZ1_ = 0;       // the landing openings (west wall)
    Vec3 carHalf_{1.12f, 1.35f, 1.18f};                  // car body half extents (x: depth, z: width)
    float carX_ = 0, carZ_ = 0;                        // car centre in plan
    float cwX_ = 0, cwZ_ = 0;                          // counterweight centre in plan
    float sheaveY_ = 0, sheaveX_ = 0, sheaveZ_ = 0, sheaveR_ = 0.45f, deflX_ = 0, deflR_ = 0.34f;
    float machineFloorY_ = 0;
    float pitY_ = 0;                                   // pit floor
    std::vector<float> landingY_;
    std::vector<uint32_t> landingDoors_;
    std::vector<int> railOk_;                          // per storey: guide rails still anchored in the shaft walls
    // dynamics
    float yCar_ = 0, vCar_ = 0, yCw_ = 0, vCw_ = 0;    // car floor / counterweight bottom (m), velocities
    float theta_ = 0, omega_ = 0;                      // sheave
    float u_ = 0, vRope_ = 0;                          // rope travel over the sheave (m): + moves rope to the counterweight side
    float l1_0_ = 0, l2_0_ = 0;                        // unstretched rope lengths at u = 0
    float carEmpty_ = 1150.0f, carLoad_ = 0.0f, cwMass_ = 1600.0f;
    float ropeEA_ = 4.2e6f, ropeKgPerM_ = 0.35f;
    float J_ = 28.0f;                                  // machine rotor + sheave inertia (kg m^2)
    float motorMaxT_ = 4500.0f, brakeMaxT_ = 8500.0f;
    float rated_ = 2.0f, accel_ = 0.9f;
    float motorT_ = 0, brakeT_ = 0;
    bool brakeOn_ = true, brakeEnabled_ = true, safetyEnabled_ = true, safetyEngaged_ = false, governorTripped_ = false;
    bool motorFailed_ = false, power_ = true, slipping_ = false;
    float carBufferF_ = 0, cwBufferF_ = 0;
    float peakDecel_ = 0, impactSpeed_ = 0;
    std::vector<ElevatorRope> ropes_;
    // control
    State state_ = State::Idle;
    int dir_ = 0, targetFloor_ = -1;
    std::vector<uint8_t> calls_;
    float stateT_ = 0, dwell_ = 3.0f, t_ = 0;
    float carDoor_ = 0, carDoorMax_ = 0.78f;
    bool doorTestBlock_ = false;
    bool playerIn_ = false;
    std::string fault_;
    bool shaftDamaged_ = false, railsBrokenAtCar_ = false, machineFell_ = false;
    float checkT_ = 0;
    // scripted test
    std::string test_;
    float testT_ = 0, testPrev_ = -1;
    // bodies
    JPH::BodyID carBody_, cwBody_, carDoorBody_, carDoorBody2_;
    float sheaveCar_ = 0, sheaveCw_ = 0;              // summed rope tensions at the sheave, car and counterweight side
    bool rescue_ = false, doorsReleased_ = false, landingBroken_ = false;
    uint64_t carved_ = 0;
    int rescueFloor_ = 0;
    float vCmd_ = 0, aCmd_ = 0;                         // the speed and acceleration the drive is commanding (S-curve)
    float accF_ = 0;                                    // the car's acceleration, averaged over 50 ms
    float spanK(float l) const;
    void retension(float d1, float d2);
    void say(const std::string& s);
    void physicsStep(float h);
    void control(float dt, const Vec3& feet);
    void doorsStep(float dt, const Vec3& feet);
    void checkStructure();
    void enterFault(const std::string& why, bool estop = false);
    void ropeVisuals(float dt);
    void moveBodies(float dt);
    int nextStop();
    float doorX() const { return doorX_; }
    Vec3 carCentre() const;   // car body centre (world)
    bool playerInsideCar(const Vec3& feet) const;
    bool landingObstructed(int floor, const Vec3& feet) const;
};

}  // namespace ag
