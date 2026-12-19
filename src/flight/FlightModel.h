// Six-degree-of-freedom flight model.
//
// Data files use x = right wing, y up, z nose. Internally the body frame is right-handed:
// +x LEFT wing, +y up, +z nose (the loader mirrors x). The aircraft is a rigid body with a full inertia
// tensor. Every lifting surface (wing panels, ailerons, flaps, tailplane, elevators, fin,
// rudder, fuselage) is a separate aerodynamic section with its own airfoil curves (CL, CD, CM
// versus angle of attack, with stall and post-stall), its own local airflow (rotation, downwash,
// propeller slipstream), Mach effects and control effectiveness that depends on dynamic
// pressure. Engines: piston + constant-speed propeller (power lapse with altitude, thrust from
// propeller efficiency, torque, P-factor, gyroscopic precession, slipstream swirl) and jets
// (spool lag, thrust lapse, afterburner). Gear: spring/damper struts, tyre friction, brakes,
// steering, retraction. Everything that describes a particular aircraft lives in a text file
// (data/aircraft/*.acf).
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "core/Math.h"

namespace ag::flight {

// ---------------------------------------------------------------- ISA --
struct Atmosphere {
    float rho, T, p, a;   // kg/m3, K, Pa, m/s
};
Atmosphere isa(float altitudeM);
constexpr float kRho0 = 1.225f, kP0 = 101325.0f, kA0 = 340.294f, kG = 9.80665f;
// calibrated (indicated) airspeed from true airspeed at an altitude (compressible pitot formula)
float casFromTas(float tas, float altitudeM);

// ----------------------------------------------------------- definitions --
struct Airfoil {
    std::string name;
    float cla = 6.0f;          // 2D lift slope per radian
    float alpha0 = 0;          // zero-lift angle (rad)
    float clmax = 1.4f;        // positive stall CL (2D section)
    float clmin = -1.0f;       // negative stall CL
    float stallWidth = 0.06f;  // rad, blend into post-stall
    float cd0 = 0.007f;        // minimum profile drag
    float cdk = 0.004f;        // profile drag growth with CL^2
    float cm0 = 0;             // moment about the quarter chord
    float mcrit = 0.72f;       // critical Mach (drag rise, loss of lift slope)
};

enum class Ctl { None, Aileron, Elevator, Rudder, Flap, Airbrake };

struct Surface {
    std::string name;
    Vec3 pos;                  // aerodynamic centre (quarter chord), body metres
    Vec3 normal{0, 1, 0};      // lift direction at zero angle of attack
    float area = 1, chord = 1, ar = 6, incidence = 0, oswald = 0.8f;
    int airfoil = 0;
    Ctl control = Ctl::None;
    float ctlSign = 1;         // +1 / -1 (left / right ailerons)
    float cf = 0.25f;          // control chord fraction (effectiveness)
    float dmaxUp = 20, dmaxDown = 20;   // degrees
    float flapDcl = 0;         // extra CL at full flap (if control == Flap)
    float flapDcd = 0;
    bool tail = false;         // sees the wing downwash
    float propwash = 0;        // 0..1 fraction immersed in the slipstream
    // mesh hints (optional)
    bool mesh = true;
    float taper = 0.6f, sweep = 0, thickness = 0.12f;
    Vec3 color{0.6f, 0.62f, 0.64f};
};

struct Engine {
    enum class Type { Piston, Jet } type = Type::Piston;
    Vec3 pos, axis{0, 0, 1};
    // piston + propeller
    float powerW = 1.1e6f;     // max power at sea level / critical altitude
    float critAlt = 0;         // full power held up to this altitude (supercharger)
    float rpmMax = 3000;
    float propDiameter = 3.4f;
    float propInertia = 40;    // kg m2
    float propEff = 0.85f;     // peak efficiency
    float propGear = 0.479f;   // prop rpm / engine rpm
    int propSpin = 1;          // +1 clockwise seen from the cockpit (yaws/rolls left)
    int blades = 4;
    // jet
    float thrustMil = 76e3f, thrustAB = 0;   // N at sea level, static
    float spool = 3.5f;        // s (idle -> max)
    float tsfc = 0.76f, tsfcAB = 1.95f;      // kg / (daN h)
    float bsfc = 0.27f;        // piston: kg / kWh
    float nozzleR = 0.5f;
    float ram1 = 0.2f, ram2 = 0.25f;
    float maxQ = 0;                    // Pa: burner-pressure limit, thrust is cut back above this dynamic pressure (0 = none)   // jet thrust vs Mach: T *= 1 + ram1 M + ram2 M^2 (turbofans lapse: ram1 < 0)
};

struct Gear {
    std::string name;
    Vec3 pos;                  // attachment point (strut top), body metres
    float rest = 0.5f;         // strut length (top to wheel centre), extended
    float k = 2e5f, c = 2e4f;  // spring N/m, damper N s/m
    float radius = 0.35f, width = 0.2f;
    bool brake = false, steer = false, retract = true, caster = false;
    float steerMax = 0;        // degrees (0 = castering)
    float friction = 0.8f;
};

struct Contact { Vec3 pos; float stiffness = 4e5f; };   // hard points (wing tips, belly, tail)

struct Gun { Vec3 pos, dir{0, 0, 1}; float rate = 13, speed = 870, damage = 35; int ammo = 400; };
struct BombBay { Vec3 pos; int count = 0; float mass = 227; float spacing = 0.4f; };

struct FuseStation { float z, w, h, y; };   // fuselage loft (metres along the body, half width/height, centre y)

struct AircraftDef {
    std::string name, file;
    float massEmpty = 3500, fuelMax = 600, fuelStart = 500;   // kg
    Vec3 inertia{20000, 22000, 7000};   // body (pitch x, yaw y, roll z) kg m2 at the reference mass
    float iyz = 0;                       // roll-yaw product of inertia
    float refMass = 4000;                // mass at which 'inertia' is given (scaled with mass)
    std::vector<Airfoil> airfoils;
    std::vector<Surface> surfaces;
    std::vector<Engine> engines;
    std::vector<Gear> gear;
    std::vector<Contact> contacts;
    std::vector<Gun> guns;
    std::vector<BombBay> bombs;
    std::vector<FuseStation> fuselage;
    float fuseCd = 0.08f;                // fuselage drag on its frontal area
    float extraCdA = 0;                  // m2: radiators, pylons, pods, interference (not modelled as surfaces)
    float fuseSide = 8;                  // fuselage side area (yaw stability, sideslip drag)
    // limits and handling
    float gLimit = 8, gLimitNeg = -4;
    float flapSpeed = 280;               // km/h IAS: flaps are blown up above this
    float gearSpeed = 320;               // km/h IAS: gear damage above this when down
    float stiffenQ = 0;                  // Pa: above this, the pilot cannot reach full deflection (0 = hydraulic)
    float vne = 800;                     // km/h IAS: structural failure above this
    bool fbw = false;                    // fly-by-wire (F-16): G command, AoA limiter
    float fbwAlphaMax = 25, fbwRollRate = 300;   // deg, deg/s
    float airbrakeArea = 0, airbrakeCd = 1.0f;
    float canopyZ = 1, canopyLen = 1.5f, canopyW = 0.4f, canopyH = 0.4f, canopyY = 0.6f;
    Vec3 eye{0, 0.7f, 0.5f};            // pilot eye (cockpit camera)
    Vec3 paint{0.62f, 0.64f, 0.66f};
    float paintGloss = 0.6f;
    float wreckRadius = 6;               // explosion size when destroyed
    // derived
    float wingArea = 0, span = 0;        // main wing (for downwash / ground effect)
    bool load(const std::string& path, std::string& err);
};

// ------------------------------------------------------------- inputs --
struct Controls {
    float pitch = 0, roll = 0, yaw = 0;  // -1..1 (pitch + = nose up, roll + = right wing down, yaw + = nose right)
    float throttle = 0;                  // 0..1, up to 1.1 = afterburner / war emergency power
    float flaps = 0;                     // 0..1 target
    bool gearDown = true;
    float airbrake = 0;                  // 0..1
    float brake = 0;                     // 0..1 wheel brakes
    float trim = 0;                      // -1..1 elevator trim
    bool engineOn = true;
    float assist = 0;                    // 0..1 arcade assists: propeller torque / P-factor / gyro / swirl
                                         // tamed, a spin and tumble damper (0 = the raw model)
};

struct GroundHit {
    bool hit = false;
    float y = -1e9f;
    Vec3 normal{0, 1, 0};
    float friction = 0.8f, rolling = 0.02f;   // tyre grip / rolling resistance (sand: low grip, high rolling)
    bool water = false;
};
using GroundFn = std::function<GroundHit(float x, float z)>;

struct SectionInfo { Vec3 force, pos; float alpha, cl, q; bool stalled; };

// ------------------------------------------------------------- the model --
class FlightModel {
public:
    void init(const AircraftDef* def, const Vec3& pos, float yaw, bool onGround, float speed = 0);
    void step(float dt, const Controls& in, const GroundFn& ground);   // integrates in <= 1/240 s substeps

    // state
    Vec3 pos, vel;            // world
    Quat rot;                 // body -> world
    Vec3 omega;               // body rates (rad/s): x pitch, y yaw, z roll
    float fuel = 0;
    float rpm = 0;            // engine rpm (piston) or N2 % (jet)
    float spool = 0;          // jet spool 0..1
    float gear = 1;           // 0 up .. 1 down
    float flaps = 0, airbrake = 0;
    float elev = 0, ail = 0, rud = 0;   // actual surface deflections (deg)
    bool engineRunning = true;
    bool destroyed = false;
    float damageWings = 0, damageTail = 0, damageEngine = 0;   // 0..1
    std::vector<bool> gearBroken;
    float propAngle = 0;

    // derived each step (telemetry)
    float mass() const;
    float tas() const { return length(vel); }
    float ias() const { return casFromTas(tas(), pos.y); }
    float mach() const { return tas() / isa(pos.y).a; }
    float alpha = 0, beta = 0;          // angle of attack / sideslip (rad)
    float gLoad = 1;                    // normal load factor
    float thrust = 0, enginePower = 0;
    float vsi() const { return vel.y; }
    Vec3 forward() const { return rot.rotate(Vec3(0, 0, 1)); }
    Vec3 up() const { return rot.rotate(Vec3(0, 1, 0)); }
    Vec3 right() const { return rot.rotate(Vec3(-1, 0, 0)); }   // right wing (internal x is the left wing)
    float rollRate() const { return omega.z; }      // rad/s, + = right wing down
    float pitchRate() const { return -omega.x; }    // rad/s, + = nose up
    float yawRate() const { return -omega.y; }      // rad/s, + = nose right
    float heading() const;              // deg, 0 = north (-z), 90 = east
    float wheelHeight(const GroundFn& ground) const;   // lowest wheel above the ground (radar altimeter)
    float pitchDeg() const;
    float bankDeg() const;
    bool onGround() const { return wheelsOnGround_ > 0; }
    int wheelsOnGround() const { return wheelsOnGround_; }
    float lastImpact() const { return lastImpact_; }   // m/s of the hardest contact this step (crash detection)
    const std::vector<SectionInfo>& sections() const { return info_; }
    Vec3 totalForce, totalMoment;       // body frame, last substep (debug panel)
    Vec3 aeroForce, thrustForce, gearForce;
    const AircraftDef* def() const { return def_; }
    // wheel contact points of the last step (world), for tyre tracks
    struct WheelContact { Vec3 p; float load; float slip; float width; bool valid; };
    const std::vector<WheelContact>& wheelContacts() const { return wheels_; }
    std::vector<float> strutCompression;
    void applyImpulse(const Vec3& worldPoint, const Vec3& impulse);
    Vec3 worldPoint(const Vec3& body) const { return pos + rot.rotate(body); }

private:
    void substep(float dt, const Controls& in, const GroundFn& ground);
    Vec3 inertiaMul(const Vec3& w) const;
    Vec3 inertiaSolve(const Vec3& m) const;
    const AircraftDef* def_ = nullptr;
    std::vector<SectionInfo> info_;
    std::vector<WheelContact> wheels_;
    float wingCl_ = 0;
    float lastImpact_ = 0;
    int wheelsOnGround_ = 0;
    float bombMass_ = 0;
public:
    float payload = 0;                  // bombs / ammo mass (kg)
};

}  // namespace ag::flight
