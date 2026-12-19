#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/Math.h"
#include "water/VoxelFluid.h"


namespace ag {

class TerrainSystem;
class SandField;
class VoxelWorld;
class Destruction;
class Physics;
struct Settings;

struct WaterSimVertex {
    float pos[3];     // world x, y, z
    float norm[3];    // smooth surface normal (Y-up)
    float extra[2];   // x = crest/foam boost, y = water depth (m)
};

// A fast wave front hitting a wall this frame (spray, foam, crash sound).
struct WaterImpact {
    Vec3 pos;            // on the wall face, at the water line
    Vec2 flow;           // m/s
    float pressureKPa = 0;
    int removed = 0;     // voxels the wave broke there
};

struct WaterSimStats {
    int gridN = 0;
    float cellSizeM = 1.0f;
    int wetCells = 0;
    float totalVolumeM3 = 0.0f;
    float maxDepthM = 0.0f;
    float maxSpeedMs = 0.0f;
    float maxPressureKPa = 0.0f;
    uint64_t voxelsDamaged = 0;
    float rainIntensity = 0.0f;
    float surgeTimeLeft = 0.0f;
    float lastStepMs = 0.0f;
    bool macroTsunamiActive = false;
    int macroWetCells = 0;
    float macroMaxDepthM = 0.0f;
    // nesting of the 4 km tsunami grid into the local 1 m grid (both surfaces, metres)
    float seamRmsM = 0.0f, seamMaxM = 0.0f;
    // hydrodynamics on rigid bodies this step
    int bodiesInWater = 0, bodiesFloating = 0;
    float maxBuoyancyN = 0.0f, maxDragN = 0.0f;
    uint64_t voxelsEroded = 0;   // progressive erosion (sustained pressure) as opposed to instant breaks
};

// Real shallow-water / virtual-pipe fluid simulation wrapping verbatim upstream
// karhu/terrain-erosion (MIT, Mei et al. 2007 / St'ava et al. 2008 / Jako et al. 2011)
// in a sliding local domain around the player, coupled to ArchGame terrain, craters,
// rain, coastal waves, storm surges, and hydrodynamic voxel/building destruction.
class WaterSim {
public:
    WaterSim();
    ~WaterSim();
    WaterSim(const WaterSim&) = delete;
    WaterSim& operator=(const WaterSim&) = delete;

    void init(float seaLevel, int gridN = 128, float cellSizeM = 1.0f);
    void shutdown();

    // Sync bed heights from TerrainSystem around focus and advance shallow-water physics.
    void step(float dt, const Vec3& focus, const TerrainSystem& terrain,
              VoxelWorld& voxels, Destruction& destruction, Physics& physics,
              const Settings& settings);

    // Sea state 0..1 (calm .. storm swell): the swell height at the coast (0.15 .. 0.9 m).
    void setSeaState(float s) { seaState_ = std::clamp(s, 0.0f, 1.0f); }
    float seaState() const { return seaState_; }
    // Rain intensity in [0..1] (0=dry, 0.35=light rain, 1.0=heavy storm).
    void setRainIntensity(float intensity);
    float rainIntensity() const { return rainIntensity_; }

    // Trigger a physical city-wide tsunami wave sweeping from ONE ocean direction across the entire 4x4 km city.
    void triggerWave(float heightM = 8.5f, float durationS = 22.0f, Vec2 dir = Vec2(1.0f, 0.0f));

    // Inject 3D hose water at world position (fills pools, tanks, craters, rooftops, indoor rooms).
    void injectHoseWater(const Vec3& wp, float volumeM3, const VoxelWorld& voxels, const TerrainSystem& terrain);
    VoxelFluid& voxelFluid() { return voxelFluid_; }
    const VoxelFluid& voxelFluid() const { return voxelFluid_; }
    bool hasRenderableWater() const { return stats_.wetCells > 0 || stats_.macroWetCells > 0 || voxelFluid_.active(); }
    float macroDepthAt(float wx, float wz) const;
    // Water surface of the 4 km tsunami grid, bilinear (what the local grid is nested into).
    float macroSurfaceAt(float wx, float wz, float* depth = nullptr) const;
    // Wave impacts of the last step (consumed by the game: spray, foam, sound).
    std::vector<WaterImpact>& impacts() { return impacts_; }
    // Diagnostics: 0 = the Phase 10 rim coupling (depth from the nearest 16 m cell, raise only),
    // 1 = surface-based two-way nesting (default).
    void setCouplingMode(int m) { couplingMode_ = m; }
    void setSandField(SandField* s) { sand_ = s; }
    Vec2 waveOrigin() const { return waveOrigin_; }
    Vec2 waveDirection() const { return surgeDir_; }
    // The rectangle (world x0, z0, x1, z1) where this simulation applies hydrodynamic forces.
    bool domain(float& x0, float& z0, float& x1, float& z1) const {
        if (!initialized_ || !centered_) return false;
        x0 = originX_; z0 = originZ_; x1 = originX_ + gridN_ * cellSizeM_; z1 = originZ_ + gridN_ * cellSizeM_;
        return true;
    }
    void stopWave() { surgeTimeLeft_ = 0.0f; }
    void clearAll();
    bool saveState(const std::string& path) const;
    bool loadState(const std::string& path, const VoxelWorld& voxels, const TerrainSystem& terrain);

    // Sample local water depth (m) and 2D velocity (m/s) at world (wx, wz).
    float depthAt(float wx, float wz) const;
    Vec2 velocityAt(float wx, float wz) const;
    float surfaceYAt(float wx, float wz) const;
    float pressurePaAt(float wx, float wz) const;

    // Build translucent shaded mesh for active puddles, waves, and surges.
    void buildRenderMesh(std::vector<WaterSimVertex>& outVerts, std::vector<uint32_t>& outIdx) const;

    const WaterSimStats& stats() const { return stats_; }
    bool initialized() const { return initialized_; }

private:
    void recenter(const Vec3& focus, const TerrainSystem& terrain);
    void syncBedHeights(const TerrainSystem& terrain);
    void initMacroGrid(const TerrainSystem& terrain);
    void stepMacroTsunami(float dt, const TerrainSystem& terrain);
    void applyOceanAndRain(float dt, const TerrainSystem& terrain);
    void applyHydrodynamicInteraction(float dt, VoxelWorld& voxels, Destruction& destruction,
                                      Physics& physics, const Settings& settings);
    void applyFluidForces(float dt, Physics& physics);
    std::vector<uint64_t> wetBodies_;   // bodies the water acted on this step
    void coupleMacroToLocal(float dt);
    Vec2 cellVelocity(int z, int x) const;
    // vertical velocity of the water at height y in the column (m/s): the surface rate, linear to 0 at the bed
    float verticalVelocityAt(float wx, float wz, float y) const;
    // bilinear water surface (cell centres), wet cells only; -1e9 where there is no water
    float surfaceSmooth(float wx, float wz) const;
    // distance (m) from p to open sea (300 m of water deeper than 3 m) going along d, or -1
    float seaAlong(const TerrainSystem& terrain, Vec2 p, Vec2 d, float maxDist, Vec2* origin) const;

    int gridN_ = 128;
    float cellSizeM_ = 1.0f;
    float seaLevel_ = 0.0f;
    float originX_ = 0.0f;
    float originZ_ = 0.0f;
    bool initialized_ = false;
    bool centered_ = false;

    float rainIntensity_ = 0.0f;
    float seaState_ = 0.45f;   // 0.55 m swell, the Phase 10 constant
    float wavePhase_ = 0.0f;
    float surgeHeightM_ = 0.0f;
    float surgeTimeLeft_ = 0.0f;
    Vec2 surgeDir_ = Vec2(1.0f, 0.0f);
    float bedSyncAccum_ = 0.0f;
    float hydroCooldown_ = 0.0f;
    float hydroAccum_ = 0.0f;
    uint32_t rngState_ = 0x51A7F00Du;

    struct Impl;
    std::unique_ptr<Impl> impl_;
    static constexpr int kMacroN = 256;
    static constexpr float kMacroCellM = 16.0f;  // 256*16 = 4096m x 4096m city-wide tsunami
    float macroOriginX_ = -2048.0f;
    float macroOriginZ_ = -2048.0f;
    bool macroInitialized_ = false;
    float macroActiveTime_ = 0.0f;
    VoxelFluid voxelFluid_;
    WaterSimStats stats_;
    std::vector<WaterImpact> impacts_;
    std::vector<float> prevDepth_;   // last step's depths: the surface's vertical velocity (swell, waves)
    float lastDt_ = 1.0f / 60.0f;
    std::unordered_map<uint64_t, float> wear_;   // progressive erosion per wall voxel (0..1)
    int couplingMode_ = 1;
    Vec3 lastFocus_;
    bool waveOriginPending_ = false;
    bool macroRecenterPending_ = false;
    bool nestedWave_ = false;   // the wave was launched offshore in the city grid (else the Phase 10 edge wave)
    Vec2 waveOrigin_{0, 0};
    SandField* sand_ = nullptr;
    float sandErodeAccum_ = 0.0f;    // centre of the offshore line the city-grid wave starts from
};

}  // namespace ag
