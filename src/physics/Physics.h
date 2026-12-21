// Jolt Physics wrapper: world setup, layers, static chunk/terrain bodies,
// contact events (for impact damage and sounds) and conversions.
#pragma once

#include <Jolt/Jolt.h>

#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "core/Math.h"
#include "voxel/Mesher.h"

namespace ag {

namespace Layers {
constexpr JPH::ObjectLayer STATIC = 0;
constexpr JPH::ObjectLayer MOVING = 1;
constexpr JPH::ObjectLayer DEBRIS = 2;     // small bodies: collide with static + moving, not with each other
constexpr JPH::ObjectLayer COUNT = 3;
}  // namespace Layers

enum class BodyTag : uint8_t { None = 0, StaticChunk = 1, Terrain = 2, VoxelBody = 3, StaticProp = 4, Ball = 5, Anchor = 6, Vehicle = 7, Furniture = 8, Door = 9, Elevator = 10 };
inline uint64_t makeUserData(BodyTag t, uint64_t id) { return ((uint64_t)t << 56) | (id & 0x00FFFFFFFFFFFFFFull); }
inline BodyTag tagOf(uint64_t ud) { return (BodyTag)(ud >> 56); }
inline uint64_t idOf(uint64_t ud) { return ud & 0x00FFFFFFFFFFFFFFull; }

inline JPH::Vec3 toJ(const Vec3& v) { return JPH::Vec3(v.x, v.y, v.z); }
inline JPH::RVec3 toJR(const Vec3& v) { return JPH::RVec3(v.x, v.y, v.z); }
inline Vec3 fromJ(JPH::Vec3Arg v) { return Vec3(v.GetX(), v.GetY(), v.GetZ()); }
#ifdef JPH_DOUBLE_PRECISION
inline Vec3 fromJ(JPH::RVec3Arg v) { return Vec3((float)v.GetX(), (float)v.GetY(), (float)v.GetZ()); }
#endif
inline Quat fromJ(JPH::QuatArg q) { return Quat(q.GetX(), q.GetY(), q.GetZ(), q.GetW()); }
inline JPH::Quat toJ(const Quat& q) { return JPH::Quat(q.x, q.y, q.z, q.w); }

struct ContactEvent {
    JPH::BodyID a, b;
    uint64_t udA = 0, udB = 0;
    Vec3 point, normal;          // normal from a to b
    float approachSpeed = 0;     // m/s along normal (positive = closing)
    float massA = 0, massB = 0;  // 0 for static/kinematic
    bool added = true;
    bool resting = false;        // slow contact of a heavy body (used for crushing weak voxels)
};

class BPLayerInterface final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer l) const override {
        return JPH::BroadPhaseLayer(l == Layers::STATIC ? 0 : 1);
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer l) const override { return (JPH::BroadPhaseLayer::Type)l == 0 ? "STATIC" : "MOVING"; }
#endif
};

class ObjVsBPFilter final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer o, JPH::BroadPhaseLayer bp) const override {
        if (o == Layers::STATIC) return (JPH::BroadPhaseLayer::Type)bp == 1;
        return true;
    }
};

class ObjPairFilter final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        if (a == Layers::STATIC) return b != Layers::STATIC;
        if (a == Layers::DEBRIS) return b != Layers::DEBRIS;
        if (a == Layers::MOVING) return true;
        return false;
    }
};

class Physics : public JPH::ContactListener {
public:
    explicit Physics(int threads);
    ~Physics() override;

    void step(float dt, int collisionSteps = 0);
    // length of the last collision sub-step of step(): constraint impulses (GetTotalLambda*) are per sub-step
    float lastSubDt() const { return lastSubDt_; }
    float lastStepDt() const { return lastStepDt_; }   // the whole step (all collision sub-steps)
    JPH::PhysicsSystem& system() { return *system_; }
    JPH::BodyInterface& bi() { return system_->GetBodyInterface(); }
    JPH::TempAllocator& temp() { return *temp_; }
    Vec3 gravity() const { return Vec3(0, -9.81f, 0); }

    // ---- static world chunks (voxel units -> metres)
    static std::shared_ptr<void> buildChunkShape(const MeshData& collisionMesh, float voxelSize);
    void setChunkCollider(uint64_t key, int cx, int cy, int cz, const std::shared_ptr<void>& shape, uint32_t version);
    // VoxelChunk::version the current collider of a chunk was built from (0 = never).
    uint32_t colliderVersion(uint64_t key) const {
        auto it = colliderVersion_.find(key);
        return it == colliderVersion_.end() ? 0 : it->second;
    }
    void removeChunk(uint64_t key);
    void pruneFarChunkColliders(const Vec3& focus, float maxDist, int maxRemove = 64);
    int staticChunkBodies() const { return (int)chunkBodies_.size(); }

    // ---- terrain tiles
    void setTerrainTile(int tx, int tz, uint32_t version, float x0, float z0, float spacing, const std::vector<float>& samples);
    void removeTerrainTile(int tx, int tz);
    bool hasTerrainTile(int tx, int tz, uint32_t version) const;
    bool hasAnyTerrainTile(int tx, int tz) const;
    // True if a standing capsule (feet position, radius, height) overlaps any body other than
    // static voxel chunks (those are checked exactly on the voxel grid by the caller).
    bool capsuleBlocked(const Vec3& feet, float radius, float height, float minDepth = 0.02f);
    template <class F> void forEachTerrainTile(F f) const {
        for (auto& kv : terrainBodies_) f(kv.first, kv.second.version);
    }

    // ---- contacts
    void takeContacts(std::vector<ContactEvent>& out);
    // Jolt reports contacts from several job threads, so the arrival order varies from run to run. In deterministic
    // mode takeContacts() hands them over sorted by a total key (body ids, then geometry), so a replay sees the same order.
    void setDeterministic(bool on) { deterministic_ = on; }
    float impactThreshold = 3.0f;    // m/s closing speed before an event is recorded
    float crushMass = 2000.0f;       // kg: slower contacts of heavier bodies are reported as 'resting'

    // ---- queries
    struct RayHit { bool hit = false; JPH::BodyID body; uint64_t userData = 0; Vec3 point, normal; float t = 0; };
    RayHit castRay(const Vec3& origin, const Vec3& dir, float maxDist, bool movingOnly = false);
    RayHit castRayIgnore(const Vec3& origin, const Vec3& dir, float maxDist, const std::vector<JPH::BodyID>& ignoreBodies);
    // Everything except static voxel chunks (those are ray-cast exactly on the voxel grid).
    RayHit castRayNoChunks(const Vec3& origin, const Vec3& dir, float maxDist, JPH::BodyID ignore = JPH::BodyID());
    void wakeInBox(const Vec3& mn, const Vec3& mx);

    // ContactListener
    void OnContactAdded(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, JPH::ContactSettings& s) override;
    void OnContactPersisted(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, JPH::ContactSettings& s) override;

    int activeBodies() const;
    int totalBodies() const { return (int)system_->GetNumBodies(); }

private:
    void record(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, bool added);
    float lastStepDt_ = 1.0f / 60.0f;
    float lastSubDt_ = 1.0f / 60.0f;
    std::unique_ptr<JPH::TempAllocatorImpl> temp_;
    std::unique_ptr<JPH::JobSystemThreadPool> jobs_;
    std::unique_ptr<JPH::PhysicsSystem> system_;
    BPLayerInterface bpl_;
    ObjVsBPFilter ovbp_;
    ObjPairFilter opf_;
    std::unordered_map<uint64_t, JPH::BodyID> chunkBodies_;
    std::unordered_map<uint64_t, uint32_t> colliderVersion_;
    struct TerrainTile { JPH::BodyID id; uint32_t version; };
    std::unordered_map<uint64_t, TerrainTile> terrainBodies_;
    std::mutex contactMtx_;
    std::vector<ContactEvent> contacts_;
    bool deterministic_ = false;
    int addedSinceOptimize_ = 0;
};

void physicsGlobalInit();      // Jolt allocator, factory, types (call once)
void physicsGlobalShutdown();

}  // namespace ag
