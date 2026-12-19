#pragma once
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/Math.h"
#include "destruction/BodyBuild.h"
#include "physics/Physics.h"
#include "vox3d_shim.h"

namespace ag {

struct VoxelBody;

struct Vox3dCutResult {
    uint32_t bodyId = 0;
    int reason = 0;       // 0 = impact, 1 = stress (section-stress + d'Alembert)
    int step = 2;         // macro-cell size in ArchGame 25 cm voxels
    std::vector<b3Vec3i> severedCells;
};

struct Vox3dStats {
    int trackedBodies = 0;
    int totalCells = 0;
    int stressFractures = 0;
    int impactFractures = 0;
    float maxStress = 0.0f;
    float lastStepMs = 0.0f;
};

// Bridges ArchGame's Jolt Physics VoxelBodies to the real upstream Tribulla/Vox3D
// section-stress + d'Alembert inertial relief fracture engine (third_party/vox3d/src/fracture.c).
class Vox3dBridge {
public:
    Vox3dBridge();
    ~Vox3dBridge();
    Vox3dBridge(const Vox3dBridge&) = delete;
    Vox3dBridge& operator=(const Vox3dBridge&) = delete;

    void init(float groundY);
    void shutdown();

    void registerBody(const VoxelBody& b, const MaterialTables& mt, int quality);
    void unregisterBody(uint32_t bodyId);

    // Syncs live Jolt transforms/velocities/contacts into Vox3D, runs b3FractureWorld_Step,
    // and returns any jagged cell partitions produced by fracture.c.
    void step(float dt, int quality,
              const std::unordered_map<uint32_t, std::unique_ptr<VoxelBody>>& bodies,
              const std::unordered_set<uint32_t>& waitingIds,
              const std::vector<ContactEvent>& contacts,
              Physics& phys,
              std::vector<Vox3dCutResult>& outCuts);

    const Vox3dStats& stats() const { return stats_; }
    void resetStats() { stats_.stressFractures = 0; stats_.impactFractures = 0; }

private:
    struct Tracked {
        uint32_t bodyId = 0;
        int tier = 0;          // 0 = 0.50 m (step=2), 1 = 1.00 m (step=4)
        int step = 2;
        float cellSizeM = 0.5f;
        b3BodyId b3Body = {0, 0, 0};
        b3Vec3i originCell = {0, 0, 0};
        int cellCount = 0;
        int csx = 0, csy = 0, csz = 0;
    };

    static uint64_t packB3Body(b3BodyId id) {
        return ((uint64_t)(uint32_t)id.index1 << 32) | ((uint64_t)id.world0 << 16) | (uint64_t)id.generation;
    }

    b3WorldId worlds_[2] = {{0, 0}, {0, 0}};
    bool initialized_ = false;
    int lastQuality_ = -1;
    std::unordered_map<uint32_t, Tracked> tracked_;
    std::unordered_map<uint64_t, uint32_t> b3ToArch_;
    Vox3dStats stats_;
};

}  // namespace ag
