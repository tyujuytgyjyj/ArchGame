// Aircraft in the game world: procedural meshes built from the .acf geometry, and the
// per-aircraft game state around the flight model (weapons, crash state, lights, audio).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/Math.h"
#include "flight/FlightModel.h"
#include "flight/Pilot.h"
#include "flight/MouseFlight.h"
#include "flight/AeroBridge.h"
#include "destruction/BodyBuild.h"
#include "game/MeshBank.h"

namespace ag {

// Mesh ids (MeshBank) of one aircraft type. Moving parts are built around their pivot.
struct AircraftParts {
    int fuselage = -1, canopy = -1;
    struct Panel {
        int fixed = -1, moving = -1;   // moving: control surface / flap, built relative to the hinge
        Vec3 hingeA, hingeAxis;        // body frame
        float flapDeg = 0;             // > 0: a flap (deflects with the flap setting)
        Vec3 normal;
    };
    std::vector<Panel> panels;         // parallel to AircraftDef::surfaces
    int spinner = -1, blade = -1, propDisc = -1;
    int nozzle = -1, flame = -1, flameCore = -1, flameDiamond = -1, nacelle = -1, pylon = -1;
    int strut = -1, wheel = -1;        // unit strut (1 m long, along -y), unit wheel (radius 1, width 1)
    int bomb = -1, aim9 = -1, vaporCone = -1, navLight = -1, wreckFire = -1;
    int gbuMeshes[4] = {-1, -1, -1, -1};
    Vec3 gbuOffsets[4];
    bool hasExtractedGbu = false;
    std::vector<Vec3> navLights;       // body frame: left (red), right (green), tail (white)
    float radius = 10;                 // bounding radius (culling, collision broad phase)
    std::vector<Vec3> probes;          // body-frame points tested against the voxel world each step
    // Cached dynamic VoxelBody blueprint (Teardown-style destructible aircraft physics)
    VoxelGrid voxelBlueprint;
    Vec3 voxelOriginLocal;
    bool voxelBlueprintBuilt = false;
};

class ModelPak;
void buildAircraftMeshes(const flight::AircraftDef& d, MeshBank& bank, AircraftParts& out, const ModelPak* pak = nullptr);
void buildAircraftVoxelBlueprint(const AircraftParts& P, const MeshBank& bank, const MaterialTables& mt, AircraftParts& out);

struct Plane {
    int type = 0;
    flight::FlightModel fm;
    flight::Pilot pilot;
    flight::PilotInput in;
    Vec3 parkPos;
    float parkYaw = 0;
    bool occupied = false;
    bool wreck = false;            // destroyed: a burning wreck until it is replaced
    float wreckTimer = 0;
    Vec3 wreckVel;
    uint32_t wreckBodyId = 0;      // live Jolt VoxelBody spawned on crash or parked blast
    Vec3 scorchPos;                // localized impact fire/smoke point (airstrike style)
    bool hasScorch = false;
    Vec3 camSmoothPos;             // render-smoothed position (shared by camera & aircraftFrame -> 0% jitter)
    Quat camSmoothRot;
    bool camSmoothInit = false;
    flight::MouseFlightRig mouseRig; // War Thunder style MouseFlight controller (Arcade default)
    void* aeroHandle = nullptr;      // Modular sink_aero.dll instance (Realistic / Simulator)
    bool aeroActive = false;
    bool propBroken = false;         // bent/broken propeller blades after ground strike (Realistic/Sim)
    std::vector<Vec3> probePrev;   // world positions of the collision probes last step
    // controls owned by the game (latched keys)
    float throttle = 0;
    bool gearDown = true;
    int flapStep = 0;              // 0 up, 1 takeoff, 2 landing
    bool airbrake = false;
    float trim = 0;
    bool engineOn = false;
    // weapons
    std::vector<int> ammo;         // per gun
    std::vector<float> gunPhase;
    int bombsLeft = 0;
    int pylonSlot[4] = {1, 2, 2, 1}; // 0=Empty, 1=AIM-9M, 2=GBU-12 (L-Out, L-In, R-In, R-Out)
    int pylonLive[4] = {1, 2, 2, 1}; // live remaining per pylon in 3D (persists when exiting plane!)
    float bombTimer = 0;
    float gunReloadTimer = 0.0f;     // Arcade 6-sec infinite gun reload
    float rearmTimer = 0.0f;         // Airport 8-sec rearm/refuel/repair progress
    float fxTimer = 0.0f;            // jet smoke / contrail / wingtip vortex cadence
    // effects / audio
    std::vector<Vec3> trackLast;   // last tyre-track stamp per wheel
    std::vector<bool> trackValid;
    uint32_t engineVoice = 0, abVoice = 0, airVoice = 0, gunVoice = 0;
    float strobe = 0;
    float smokeTimer = 0;
    float lastSpeed = 0;
    float idleTime = 0;            // unoccupied and moved away from its parking spot
};

struct Bomb {
    Vec3 p, v;
    int plane = -1;
    float life = 0;
    uint32_t voice = 0;
    bool guided = false;
    Vec3 targetPos;
    int customMesh = -1;
};

struct Bullet {
    Vec3 p, v;
    float life = 0;
    float energy = 0;        // J
    bool explosive = false;  // 20 mm HEI
    bool tracer = false;
    int plane = -1;
};

}  // namespace ag
