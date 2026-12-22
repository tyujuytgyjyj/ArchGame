// Street props, vehicles and trees from props.bin: render meshes per template,
// static colliders near the player, and conversion into dynamic voxel bodies
// when they are blasted, shot or rammed.
#pragma once

#include <unordered_map>
#include <vector>

#include "destruction/Destruction.h"
#include "physics/Physics.h"
#include "voxel/Mesher.h"
#include "world/WorldData.h"

namespace ag {

struct PropDraw {
    uint16_t templateId;
    Mat4 model;     // template voxel units -> world
};

class Props {
public:
    void init(const world::World& w, const MaterialTables& mt);
    // Returns how many colliders were added this call (0 = the area is complete).
    int update(const Vec3& focus, Physics& physics);
    void shutdown(Physics& physics);

    // Converts an instance into a dynamic body. Returns the body id (0 if it failed).
    uint32_t convert(uint32_t index, Destruction& d, Physics& physics, const Vec3& vel, const Vec3& angVel);
    // Converts props hit by a blast and throws them; carves real voxel holes into large static props (ships).
    void blast(const Vec3& c, float radius, float power, Destruction& d, Physics& physics);
    // Carves a spherical voxel crater directly into a large destructible StaticProp and updates its mesh + collider.
    bool carveAt(uint32_t index, const Vec3& worldPos, float radius, float power, Destruction& d, Physics& physics);
    bool isLargeDestructible(int tid) const;
    int tmplOf(uint32_t i) const { return (w_ && i < w_->props.size()) ? (int)w_->props[i].templateId : -1; }
    uint32_t meshVersion(int tid) const { return (tid >= 0 && tid < (int)meshVer_.size()) ? meshVer_[tid] : 0; }
    int instanceFromUserData(uint64_t ud) const;
    void moveInstance(uint32_t index, float oldX, float oldZ, float newX, float newY, float newZ, float newYaw, Physics& physics);
    void setInstanceTransform(uint32_t index, const Vec3& pivotWorld, const Quat& rot, float yOffset, Physics& physics);

    void visible(const Vec3& cam, float radius, std::vector<PropDraw>& out) const;
    const MeshData& mesh(int tid) const { return meshes_[tid]; }
    int templateCount() const { return (int)meshes_.size(); }
    const world::PropTemplate& tmpl(int tid) const { return w_->propTemplates[tid]; }
    bool isVehicle(int tid) const { return tid >= 0 && tid < (int)vehicle_.size() && vehicle_[tid]; }
    const std::vector<int>& vehicleTemplates() const { return vehicleList_; }
    VoxelGrid templateGrid(int tid) const;
    Mat4 instanceModel(uint32_t i) const;
    Vec3 instanceOrigin(uint32_t i, Quat& rot) const;   // world position of template voxel (0,0,0)
    int liveColliders() const { return (int)colliders_.size(); }
    JPH::BodyID colliderBody(uint32_t i) const { auto it = colliders_.find(i); return it != colliders_.end() ? it->second : JPH::BodyID(); }
    int removedCount() const { return removedCount_; }
    bool isRemoved(uint32_t i) const { return i < removed_.size() && removed_[i] != 0; }

private:
    const world::World* w_ = nullptr;
    const MaterialTables* mt_ = nullptr;
    std::vector<MeshData> meshes_;
    std::vector<uint32_t> meshVer_;
    std::vector<VoxelGrid> mutableGrids_;
    std::vector<JPH::ShapeRefC> shapes_;
    std::vector<uint8_t> vehicle_;
    std::vector<int> vehicleList_;
    std::vector<uint8_t> removed_;
    int removedCount_ = 0;
    std::unordered_map<uint64_t, std::vector<uint32_t>> grid_;   // 64 m cells -> instance indices
    struct TransformOverride {
        Vec3 pivot;
        Quat rot;
        float yOffset = 0.0f;
    };
    std::unordered_map<uint32_t, TransformOverride> transformOverrides_;
    std::unordered_map<uint32_t, JPH::BodyID> colliders_;
    static constexpr float kCell = 64.0f;
};

}  // namespace ag
