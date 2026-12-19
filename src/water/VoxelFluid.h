#pragma once
#include <cstdint>
#include <iosfwd>
#include <vector>

#include "core/Math.h"

namespace ag {

class TerrainSystem;
class VoxelWorld;
struct WaterSimVertex;

// A stream of water in free fall this step (a breached tank, a wall blown open, a roof edge):
// where it leaves the edge, where it lands, and how much water it carries.
struct FluidFall {
    Vec3 top, land;
    float flow = 0;   // water in the falling column (cell fractions)
};

struct VoxelFluidStats {
    int activeCells = 0;
    int fallingColumns = 0;   // waterfalls this step
    float fallFlow = 0;       // their total water
    float totalVolumeM3 = 0.0f;
    float maxColumnDepthM = 0.0f;
    float lastStepMs = 0.0f;
};

// Real 3D cellular voxel fluid solver (0.5 m cells = 2x2x2 world voxels) coupled
// directly to VoxelWorld solid walls/floors/ceilings and TerrainSystem.
// Supports filling any swimming pool, concrete tank, rooftop, bomb crater, or
// indoor room with the Water Hose, overflowing rims, and draining immediately
// when a wall is breached by explosives.
class VoxelFluid {
public:
    static constexpr int kNx = 64;
    static constexpr int kNy = 40;
    static constexpr int kNz = 64;
    static constexpr float kCellM = 0.5f;   // 2 world voxels (0.25m * 2)

    VoxelFluid();

    void clear();

    // Inject water (in m^3) at world position `wp` (e.g. from the Water Hose nozzle).
    // Automatically anchors/centers the 32x20x32m active 3D fluid domain around `wp` if empty.
    void inject(const Vec3& wp, float volumeM3, const VoxelWorld& voxels, const TerrainSystem& terrain);

    // Advance 3D gravity + horizontal pressure equalization + solid-wall refresh.
    // Returns in 0.000 ms when no fluid is active.
    void step(float dt, const VoxelWorld& voxels, const TerrainSystem& terrain);

    // Sample total water depth (m) in the 3D fluid column containing (wx, wy, wz) or at (wx, wz).
    float waterDepthAt(float wx, float wz) const;
    float waterAmountAt(const Vec3& wp) const;
    bool isPointSubmerged(const Vec3& wp) const;

    // Append smooth continuous water surface geometry (using WaterSimVertex for shaders::kWater)
    // directly to outVerts / outIdx.
    void appendRenderMesh(std::vector<WaterSimVertex>& outVerts, std::vector<uint32_t>& outIdx) const;

    const VoxelFluidStats& stats() const { return stats_; }
    const std::vector<FluidFall>& falls() const { return falls_; }
    bool active() const { return active_; }
    bool saveToStream(std::ostream& os) const;
    bool loadFromStream(std::istream& is, const VoxelWorld& voxels, const TerrainSystem& terrain);

private:
    static inline size_t idx(int x, int y, int z) {
        return ((size_t)y * kNz + (size_t)z) * kNx + (size_t)x;
    }

    uint8_t cellSolidType(int ix, int iy, int iz, const VoxelWorld& voxels, const TerrainSystem& terrain) const;
    void refreshSolids(const VoxelWorld& voxels, const TerrainSystem& terrain);
    void anchorAround(const Vec3& wp, const VoxelWorld& voxels, const TerrainSystem& terrain);

    bool active_ = false;
    float originX_ = 0.0f;
    float originY_ = 0.0f;
    float originZ_ = 0.0f;
    float solidSyncAccum_ = 0.0f;

    // Active dirty bounding box (cell coords) for fast stepping
    int minX_ = kNx, maxX_ = -1;
    int minY_ = kNy, maxY_ = -1;
    int minZ_ = kNz, maxZ_ = -1;

    std::vector<float> water_;
    std::vector<float> nextWater_;
    std::vector<uint8_t> solid_;
    std::vector<float> speed_;
    std::vector<float> floorY_;
    VoxelFluidStats stats_;
    std::vector<FluidFall> falls_;
};

}  // namespace ag
