// Owns and wires the world systems: voxel streaming, chunk meshing, Jolt
// physics (static chunks, terrain tiles, bodies), destruction. Fixed 60 Hz
// physics step with render interpolation. Shared by the game and the tests.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/Jobs.h"
#include "core/Settings.h"
#include "destruction/Destruction.h"
#include "fx/SmokeField.h"
#include "fx/VolumeSmoke.h"
#include "game/WaterSim.h"
#include "physics/Physics.h"
#include "voxel/ChunkMeshes.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"
#include "world/WorldData.h"

namespace ag {

struct SimStats {
    float physicsMs = 0, destructionMs = 0, streamMs = 0;
    int stepsThisFrame = 0;
    int chunkUploads = 0;
    int terrainTiles = 0;
    float simSpeedPct = 100.0f;   // simulated time / real time * 100 (rolling window)
    float lastStepDt = 1.0f / 60.0f;
};

class Simulation : public ChunkListener {
public:
    Simulation(Settings& settings);
    ~Simulation() override;
    bool init(const std::string& worldDir, std::string& err);

    // Streams around `focus` and advances physics/destruction with a fixed step.
    // Returns the interpolation factor (0..1) between the last two physics states.
    float update(float dt, const Vec3& focus);
    // Synchronously loads everything around focus (loading screen / tests).
    void preload(const Vec3& focus, float radius);
    // Physics-only step hook: called once per fixed step before physics (vehicles, player forces...).
    std::function<void(float)> onFixedStep;

    // Renderer hand-off (only collected when keepRenderMeshes is set).
    bool keepRenderMeshes = false;
    std::vector<ChunkMeshResult>& renderUploads() { return renderUploads_; }
    std::vector<uint64_t>& renderRemovals() { return renderRemovals_; }

    world::World& data() { return *data_; }
    VoxelWorld& voxels() { return *voxels_; }
    TerrainSystem& terrain() { return *terrain_; }
    Physics& physics() { return *physics_; }
    Destruction& destruction() { return *destruction_; }
    WaterSim& waterSim() { return *waterSim_; }
    const WaterSim& waterSim() const { return *waterSim_; }
    VolumeSmoke& volumeSmoke() { return *volumeSmoke_; }
    const VolumeSmoke& volumeSmoke() const { return *volumeSmoke_; }
    SmokeField& smoke() { return *smoke_; }
    const SmokeField& smoke() const { return *smoke_; }
    void setWind(const Vec3& w) { windXZ_ = w; }
    ChunkMeshes& meshes() { return *meshes_; }
    JobPool& jobs() { return *jobs_; }
    // Deterministic run, for tests that compare two simulations bit for bit: background jobs run
    // inline in submission order, Jolt's contact reports are handed over in a canonical order and the wall-clock
    // work budgets are off (the voxel budgets stay).
    void setDeterministic(bool on) {
        jobs_->setInline(on);
        physics_->setDeterministic(on);
        destruction_->setDeterministic(on);
        destruction_->structural().setDeterministic(on);
    }
    Settings& settings() { return settings_; }
    const SimStats& stats() const { return stats_; }
    float fixedDt() const { return kStep; }
    double simTime() const { return simTime_; }
    bool paused = false;

    // ChunkListener
    void onChunkAdded(VoxelChunk& c) override;
    void onChunkRemoved(VoxelChunk& c) override;

private:
    void updateTerrainTiles(const Vec3& focus, float radius);
    void pumpMeshes(const Vec3& focus, int maxSchedule, int maxResults);
    static constexpr float kStep = 1.0f / 60.0f;
    Settings& settings_;
    std::unique_ptr<world::World> data_;
    std::unique_ptr<JobPool> jobs_;
    std::unique_ptr<VoxelWorld> voxels_;
    std::unique_ptr<TerrainSystem> terrain_;
    std::unique_ptr<Physics> physics_;
    std::unique_ptr<ChunkMeshes> meshes_;
    std::unique_ptr<Destruction> destruction_;
    std::unique_ptr<WaterSim> waterSim_;
    std::unique_ptr<SmokeField> smoke_;
    std::unique_ptr<VolumeSmoke> volumeSmoke_;
    Vec3 windXZ_{1.5f, 0.0f, 0.5f};
    std::vector<ChunkMeshResult> results_;
    std::vector<ChunkMeshResult> renderUploads_;
    std::vector<uint64_t> renderRemovals_;
    std::vector<uint64_t> removedScratch_;
    float accumulator_ = 0;
    double simTime_ = 0;
    double realWin_ = 0, simWin_ = 0;
    SimStats stats_;
};

}  // namespace ag
