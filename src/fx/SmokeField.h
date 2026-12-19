// 3D voxel smoke simulation coupled directly to VoxelWorld walls/openings,
// TerrainSystem, burning voxels, dynamic VoxelBodies, wind, and the Fire Extinguisher.
#pragma once

#include <cstdint>
#include <vector>

#include "core/Math.h"

namespace ag {

class Destruction;
struct ParticleInstance;
class TerrainSystem;
class VoxelWorld;

struct SmokeStats {
    int activeCells = 0;
    float totalDensity = 0.0f;
    float maxTemp = 0.0f;
    float lastStepMs = 0.0f;
};

class SmokeField {
public:
    static constexpr int kNx = 64;
    static constexpr int kNy = 36;
    static constexpr int kNz = 64;
    static constexpr float kCellM = 0.5f;   // 2x2x2 world voxels (0.25m * 2)

    SmokeField();

    void clear();

    // Inject smoke (density, temperature 0..1+, soot 0=white/steam .. 1=black) and velocity at world pos.
    void inject(const Vec3& wp, float density, float temp, float soot, const Vec3& vel, float radiusM,
                const VoxelWorld& voxels, const TerrainSystem& terrain);

    // Apply Fire Extinguisher jet: pushes smoke along dir, cools temperature, dilutes density/soot, adds white CO2 mist.
    void applyExtinguisher(const Vec3& origin, const Vec3& dir, float rangeM, float dt,
                           const VoxelWorld& voxels, const TerrainSystem& terrain);

    // Notify that world voxels in [mn, mx] changed (hole blown in wall/ceiling): refreshes solid mask immediately.
    void notifyWorldCarved(const Vec3& mn, const Vec3& mx, const VoxelWorld& voxels, const TerrainSystem& terrain);

    // Displace/swirl smoke around a moving vehicle or dynamic body.
    void pushMovingBody(const Vec3& wp, const Vec3& vel, float radiusM);

    // Advance buoyancy, vorticity confinement, wind, moving-body wake, pressure projection, and advection.
    void step(float dt, const Vec3& focus, const Vec3& windXZ,
              const VoxelWorld& voxels, const TerrainSystem& terrain, const Destruction& destruction);

    // Smooth trilinear sampling at a world point (for particle coupling, tests, and HUD).
    float densityAt(const Vec3& wp) const;
    float tempAt(const Vec3& wp) const;
    float sootAt(const Vec3& wp) const;
    Vec3 velocityAt(const Vec3& wp) const;
    bool inBounds(const Vec3& wp) const;
    bool isSolidAt(const Vec3& wp) const;

    // Append sorted back-to-front ParticleInstance puffs into FrameData::particles (after additive particles).
    void appendInstances(const Vec3& camPos, std::vector<ParticleInstance>& out, uint32_t additiveCount, int smokeLevel) const;

    const SmokeStats& stats() const { return stats_; }
    bool active() const { return active_; }
    Vec3 origin() const { return Vec3(originX_, originY_, originZ_); }
    uint32_t version() const { return version_; }
    void packVolumeRGBA8(std::vector<uint8_t>& out) const;

private:
    static inline size_t idx(int x, int y, int z) {
        return ((size_t)y * kNz + (size_t)z) * kNx + (size_t)x;
    }

    uint8_t sampleSolidCell(int ix, int iy, int iz, const VoxelWorld& voxels, const TerrainSystem& terrain) const;
    void refreshSolids(const VoxelWorld& voxels, const TerrainSystem& terrain, int x0, int y0, int z0, int x1, int y1, int z1);
    void anchorAround(const Vec3& wp, const VoxelWorld& voxels, const TerrainSystem& terrain);
    void projectVelocity(int x0, int y0, int z0, int x1, int y1, int z1);
    void advectFields(float dt, int x0, int y0, int z0, int x1, int y1, int z1);

    bool active_ = false;
    float originX_ = 0.0f;
    float originY_ = 0.0f;
    float originZ_ = 0.0f;
    float solidSyncAccum_ = 0.0f;
    float fireEmitAccum_ = 0.0f;
    float simTime_ = 0.0f;

    int minX_ = kNx, maxX_ = -1;
    int minY_ = kNy, maxY_ = -1;
    int minZ_ = kNz, maxZ_ = -1;

    std::vector<float> dens_, nextDens_;
    std::vector<float> temp_, nextTemp_;
    std::vector<float> soot_, nextSoot_;
    std::vector<float> vx_, vy_, vz_;
    std::vector<float> nvx_, nvy_, nvz_;
    std::vector<float> div_, press_;
    std::vector<uint8_t> solid_;
    std::vector<uint8_t> skyOpen_;
    uint32_t version_ = 1;
    SmokeStats stats_;
};

}  // namespace ag
