// Production-ready articulated ground port vehicles (semi trucks, flatbeds, reach stackers, forklifts, hitchable trailers).
// Features:
//   - Loads optional data/vehicles/<asset_id>/rig.json + separate .agvox parts (chassis, wheels, boom, spreader, forks)
//   - Independent wheel spin (distance / radius) & steering (+-30 deg; rear-wheel steering on reach_stacker)
//   - Real hinged boom & level spreader (reach_stacker) and prismatic vertical forks (forklift) on LMB / RMB
//   - 4-corner Jolt ground raycasts for realistic pitch/roll, quay-edge gravity drop, and sea sinking/flooding
//   - 3-ray Jolt bumper collision sweep (zero ghosting through containers/walls/buildings)
//   - Live container grab/lift/carry/drop on Space + articulated fifth-wheel trailer hitching
//   - Giant STS/RTG cranes, ships, and trains remain strictly STATIC.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/Math.h"

namespace world {
struct World;
}

namespace ag {

class ScriptHost;
class Props;
class Physics;
class TerrainSystem;
struct PropDraw;

enum class PortEntityKind : uint8_t {
    None = 0,
    Truck,
    Trailer,
    Forklift,
    ReachStacker
};

struct RigWheel {
    std::string name;
    uint16_t templateId = 0;
    Vec3 localPos;                // wheel center relative to chassis origin (meters)
    Vec3 pivotVox;                // template voxel pivot
    float voxelSize = 0.03125f;
    float radius = 0.5f;
    bool steerable = false;
    bool driven = false;
    float spin = 0.0f;            // cumulative spin angle (rad)
    // Phase 11: Independent per-wheel raycast suspension state (Jolt-ray driven)
    float suspTravel = 0.24f;     // max suspension travel (m)
    float compression = 0.5f;     // normalized spring compression [0..1]
    float prevCompression = 0.5f; // previous frame compression for damper velocity
    float suspOffset = 0.0f;      // visual vertical wheel offset in chassis local space (m)
    bool grounded = true;         // true when wheel ray hits ground/curb/rubble
};

struct RigJoint {
    std::string name;             // "boom", "spreader", "forks"
    bool isPrismatic = false;     // true = linear slide along axis, false = hinge rotation
    uint16_t templateId = 0;
    Vec3 pivot;                   // joint pivot relative to chassis origin (meters)
    Vec3 axis{1, 0, 0};
    Vec3 pivotVox;                // template voxel pivot
    float voxelSize = 0.03125f;
    float minVal = 0.0f;
    float maxVal = 1.0f;
    float value = 0.0f;           // current angle (rad) or offset (m)
};

struct PortEntity {
    uint32_t propIndex = 0;       // index inside world::World::props (chassis)
    uint16_t templateId = 0;
    PortEntityKind kind = PortEntityKind::None;
    std::string assetId;
    Vec3 basePos;                 // live world anchor (ground contact center)
    float yaw = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
    float pitchVel = 0.0f;          // spring-damper angular velocity (rad/s)
    float rollVel = 0.0f;           // spring-damper angular velocity (rad/s)
    float speed = 0.0f;           // signed forward speed (m/s)
    float vx = 0.0f;              // world-space X velocity (momentum + drift)
    float vz = 0.0f;              // world-space Z velocity (momentum + drift)
    float vy = 0.0f;              // vertical velocity (gravity / falling / sinking)
    float crashCooldown = 0.0f;   // cooldown between voxel crash bursts
    float steerAngle = 0.0f;      // visual front/rear wheel steer (rad)
    float maxSpeed = 14.0f;
    float accel = 9.0f;
    float turnRate = 1.35f;
    float enterRange = 7.0f;
    float halfLength = 3.2f;
    float halfWidth = 1.3f;
    float chaseDist = 11.0f;
    float chaseHeight = 3.2f;
    Vec3 exitLocalOffset{-3.4f, 0.25f, 0.5f};
    Vec3 hitchPos{0, 1.2f, -1.7f};
    Vec3 kingpinPos{0, 0.8f, 5.2f};

    bool hasRig = false;
    float chassisYOffset = 0.25f;
    float maxLiftVolM3 = 1000.0f;  // weight/volume capacity limit (m^3) for cargo lifting
    bool airborne = false;
    bool flooded = false;
    float hp = 100.0f;
    std::vector<RigWheel> wheels;
    std::vector<RigJoint> joints;

    struct AttachedCargo {
        int propIndex = -1;
        Vec3 localOffset;         // offset relative to trailer basePos in trailer local space
        float relYaw = 0.0f;
    };

    // Runtime interactive state
    float liftHeight = 0.0f;
    bool attached = false;
    int attachedIdx = -1;
    int heldContainerProp = -1;
    std::vector<AttachedCargo> cargo;  // containers resting on top of a hitched trailer (fixes floating EVER-STUCK!)
};

struct PortPrompt {
    bool visible = false;
    bool occupied = false;
    std::string keyBadge = "F";
    std::string title;
    std::string action;
    float dist = 0.0f;
};

class PortEntities {
public:
    void clear();

    // Call BEFORE Props::init(): loads rig.json parts into w.propTemplates and swaps monolithic
    // vehicle props to chassis.agvox so Props::init meshes all wheels/booms/forks automatically.
    void prepareRigs(world::World& w);

    // Call AFTER Props::init() (or with prepareRigs): registers all ground vehicle entities.
    void init(const world::World& w);

    void setSeaLevel(float y) { seaLevel_ = y; }

    PortPrompt updatePrompt(const Vec3& playerFeet, ScriptHost* scripts) const;
    bool toggleEnterExit(const Vec3& playerFeet, ScriptHost* scripts, Vec3& outExitFeet, std::string& outMsg);

    // Full driving + gravity + terrain tilt + water sinking/flooding + bumper collision + trailer hitching + container lift
    // Returns fraction of vehicle momentum kept after ramming [0 = stopped solidly, 0..1 = plowed through wall]
    using CrashFn = std::function<float(const Vec3& hitPos, const Vec3& fwd, const Vec3& right, float halfW, float impactSpeed, bool isWorldVoxel)>;
    using PropHitFn = std::function<float(uint32_t propIndex, const Vec3& hitPos, const Vec3& moveDir, float impactSpeed)>;
    void step(float dt, float throttle, float steer, bool spacePressed, bool lmbDown, bool rmbDown,
              world::World& w, Props& props, Physics& physics, const TerrainSystem& terrain, ScriptHost* scripts,
              std::string& outNotice, bool& outForceExit, Vec3& outForceExitPos, CrashFn onCrash = {}, PropHitFn onPropHit = {});

    // Appends animated wheel / boom / spreader / fork PropDraw instances for the current frame.
    void emitArticulatedDraws(std::vector<PropDraw>& out, const Props& props) const;

    bool isOccupied() const { return activeIdx_ >= 0; }
    int activeIndex() const { return activeIdx_; }
    size_t count() const { return entities_.size(); }
    bool getChaseCamera(const Vec3& lookDir, Vec3& outCamPos, Vec3& outTarget) const;

private:
    struct FallingProp {
        int propIndex = -1;
        float vy = 0.0f;
    };
    std::vector<PortEntity> entities_;
    std::vector<FallingProp> fallingProps_;
    int activeIdx_ = -1;
    float seaLevel_ = -1.5f;

    std::string formatPrompt(const PortEntity& e, bool occupied, float dist, bool canAttach,
                             ScriptHost* scripts, std::string& outTitle) const;
    int findNearestEnterable(const Vec3& feet) const;
    int findNearestTrailer(const PortEntity& truck, float maxDist) const;
    Vec3 computeCarryPoint(const PortEntity& e) const;
};

}  // namespace ag
