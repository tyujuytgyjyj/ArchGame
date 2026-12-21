// DEV-only data-driven Building Interactive Entities system.
// Loads <mapDir>/building_entities.manifest which embeds each entity's own voxel boxes
// (ABGR 0xAABBGGRR format matching ArchGame's CubeInstance shader; alpha < 250 = real translucent glass!)
// and references the Lua script module responsible for its gameplay logic.
// Activated strictly on dev_only maps so official release maps remain untouched.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/Math.h"
#include "physics/Physics.h"

namespace ag {

class ScriptHost;
struct FrameData;

struct EntityVoxelBox {
    Vec3 offset{0, 0, 0};          // local offset from entity leaf/anchor center (m)
    Vec3 half{0.1f, 0.1f, 0.1f};
    uint32_t color = 0xFFFFFFFFu;  // ABGR8 (0xAABBGGRR)
    uint32_t flags = 0;            // bit0: emissive when lit/active
};

struct EntityDebrisShard {
    Vec3 pos, vel;
    Quat rot;
    Vec3 angVel, half;
    uint32_t color = 0xFFFFFFFFu;
    float life = 0.0f;
};

struct BuildingEntity {
    enum Type : uint8_t {
        SmartDoor = 0,
        SmartKeypad = 1,
        HingedDoor = 2,
        Window = 3,
        LightSwitch = 4,
        CeilingLamp = 5,
    };

    uint32_t id = 0;
    Type type = HingedDoor;
    std::string script;
    std::string circuit;
    Vec3 pos{0, 0, 0};          // exact world center of closed entity (m)
    Vec3 along{1, 0, 0};        // local +X axis (horizontal unit vector)
    Vec3 normal{0, 0, 1};       // local +Z axis (horizontal unit normal)
    float width = 1.0f;
    float height = 2.0f;
    float depth = 0.125f;
    float sensorRadius = 3.4f;

    // Runtime state
    float openPos = 0.0f;       // normalized [0..1]
    float openTarget = 0.0f;    // normalized [0..1]
    bool on = true;
    bool locked = false;
    bool broken = false;
    float lightRadius = 11.0f;
    Vec3 lightColor{1.0f, 0.88f, 0.68f};

    std::vector<EntityVoxelBox> boxes;

    JPH::BodyID bodyA;
    JPH::BodyID bodyB;

    Quat baseRot() const;
};

class BuildingEntities {
public:
    BuildingEntities() = default;
    ~BuildingEntities();

    void clear(Physics* phys);
    bool loadManifest(const std::string& path, Physics& phys, ScriptHost* scripts);
    void step(float dt, const Vec3& playerFeet, Physics& phys, ScriptHost* scripts);
    bool target(const Vec3& eye, const Vec3& fwd, float& outDist, std::string& outPrompt) const;
    bool interact(const Vec3& eye, const Vec3& fwd, ScriptHost* scripts, std::string& outMsg);
    void onExplosion(const Vec3& center, float radius, Physics& phys);
    void draw(FrameData& f, const Vec3& cam) const;

    bool active() const { return !entities_.empty() || !debris_.empty(); }
    size_t count() const { return entities_.size(); }

private:
    std::vector<BuildingEntity> entities_;
    std::vector<EntityDebrisShard> debris_;
    std::unordered_map<std::string, bool> circuitOn_;
    std::unordered_map<std::string, bool> circuitLocked_;

    void createBodies(BuildingEntity& e, Physics& phys);
    void destroyBodies(BuildingEntity& e, Physics& phys);
    void syncBodies(BuildingEntity& e, float dt, Physics& phys);
    void shatterEntity(BuildingEntity& e, const Vec3& blastCenter, float radius, Physics& phys);
    static void computeLeafPose(const BuildingEntity& e, int leaf, Vec3& outCenter, Quat& outRot);
    BuildingEntity* findBestTarget(const Vec3& eye, const Vec3& fwd, float& outDist);
    const BuildingEntity* findBestTarget(const Vec3& eye, const Vec3& fwd, float& outDist) const;
};

}  // namespace ag
