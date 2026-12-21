#include "game/Simulation.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <thread>

#include "core/Log.h"

namespace ag {

Simulation::Simulation(Settings& s) : settings_(s), volumeSmoke_(std::make_unique<VolumeSmoke>(SmokeQuality::Low, VS)) {}   // never null: the world is bound in init()

Simulation::~Simulation() {
    destruction_.reset();
    meshes_.reset();
    if (voxels_) voxels_->setListener(nullptr);
    if (jobs_) jobs_->waitIdle();
    voxels_.reset();
    physics_.reset();
    terrain_.reset();
    jobs_.reset();
}

bool Simulation::init(const std::string& dir, std::string& err) {
    data_ = std::make_unique<world::World>();
    if (!world::loadWorld(dir, *data_, err)) return false;
    unsigned hw = std::max(2u, std::thread::hardware_concurrency());
    // leave one core for the main thread; Jolt has its own pool
    jobs_ = std::make_unique<JobPool>((int)std::max(1u, hw - 1));
    physics_ = std::make_unique<Physics>((int)std::max(1u, hw - 1));
    terrain_ = std::make_unique<TerrainSystem>(data_->terrain);
    voxels_ = std::make_unique<VoxelWorld>(*data_, *jobs_);
    voxels_->setListener(this);
    meshes_ = std::make_unique<ChunkMeshes>(*voxels_, *jobs_, [](const MeshData& m, int, int, int) {
        return Physics::buildChunkShape(m, VS);
    });
    destruction_ = std::make_unique<Destruction>(*voxels_, *terrain_, *physics_, *jobs_, settings_);
    waterSim_ = std::make_unique<WaterSim>();
    waterSim_->init(data_->terrain.seaLevel, 128, 1.0f);
    smoke_ = std::make_unique<SmokeField>();
    volumeSmoke_->bindWorld(voxels_.get(), terrain_.get());
    destruction_->onCarveHook = [](const Vec3&, const Vec3&) {};
    destruction_->onExplodeHook = [this](const Vec3& pos, float radius, float power) {
        if (smoke_) {
            float d = std::clamp(0.85f + 0.35f * radius * std::min(power, 2.5f), 0.7f, 3.2f);
            smoke_->inject(pos + Vec3(0, radius * 0.25f, 0), d, 1.35f, 0.92f,
                           Vec3(0, std::min(7.5f, 2.0f + radius * 0.8f), 0), std::max(1.2f, radius * 0.95f), *voxels_, *terrain_);
        }
    };
    logf("simulation: %u hardware threads, %d workers", hw, jobs_->threadCount());
    return true;
}

void Simulation::onChunkAdded(VoxelChunk&) {}

void Simulation::onChunkRemoved(VoxelChunk& c) {
    uint64_t k = chunkKey(c.cx, c.cy, c.cz);
    if (meshes_) meshes_->onChunkRemoved(k);
    physics_->removeChunk(k);
}

void Simulation::updateTerrainTiles(const Vec3& focus, float radius) {
    const world::Terrain& t = data_->terrain;
    float tileM = kTerrainTileCells * t.spacing;
    int tx0, tz0, tx1, tz1;
    terrain_->tileOf(focus.x - radius, focus.z - radius, tx0, tz0);
    terrain_->tileOf(focus.x + radius, focus.z + radius, tx1, tz1);
    int maxTile = terrain_->tilesPerSide() - 1;
    tx0 = std::max(0, tx0); tz0 = std::max(0, tz0);
    tx1 = std::min(maxTile, tx1); tz1 = std::min(maxTile, tz1);
    std::vector<float> samples;
    // missing tiles, nearest first; only tiles inside the circle (the drop pass uses the same metric)
    struct Want { float d; int tx, tz; };
    std::vector<Want> want;
    for (int tz = tz0; tz <= tz1; ++tz)
        for (int tx = tx0; tx <= tx1; ++tx) {
            float x0, z0;
            terrain_->tileOrigin(tx, tz, x0, z0);
            float cx = std::clamp(focus.x, x0, x0 + tileM), cz = std::clamp(focus.z, z0, z0 + tileM);
            float d = std::hypot(cx - focus.x, cz - focus.z);
            if (d > radius) continue;
            if (physics_->hasTerrainTile(tx, tz, terrain_->tileVersion(tx, tz))) continue;
            want.push_back({d, tx, tz});
        }
    std::sort(want.begin(), want.end(), [](const Want& a, const Want& b) { return a.d < b.d; });
    int built = 0;
    for (const Want& w : want) {
        if (built >= 8) break;   // spread rebuilds over frames
        float x0, z0;
        terrain_->tileOrigin(w.tx, w.tz, x0, z0);
        terrain_->tileSamples(w.tx, w.tz, samples);
        physics_->setTerrainTile(w.tx, w.tz, terrain_->tileVersion(w.tx, w.tz), x0, z0, t.spacing, samples);
        ++built;
    }
    // drop far tiles
    std::vector<std::pair<int, int>> drop;
    physics_->forEachTerrainTile([&](uint64_t k, uint32_t) {
        int tx, ty, tz;
        unpackVoxel(k, tx, ty, tz);
        float x0, z0;
        terrain_->tileOrigin(tx, tz, x0, z0);
        float cx = std::clamp(focus.x, x0, x0 + tileM), cz = std::clamp(focus.z, z0, z0 + tileM);
        if (std::hypot(cx - focus.x, cz - focus.z) > radius + 64.0f) drop.push_back({tx, tz});
    });
    for (auto& d : drop) physics_->removeTerrainTile(d.first, d.second);
    int count = 0;
    physics_->forEachTerrainTile([&](uint64_t, uint32_t) { ++count; });
    stats_.terrainTiles = count;
}

void Simulation::pumpMeshes(const Vec3& focus, int maxSchedule, int maxResults) {
    meshes_->update(focus, maxSchedule);
    meshes_->takeResults(results_, maxResults);
    for (ChunkMeshResult& r : results_) {
        if (r.collider || physics_->colliderVersion(r.key) != 0)
            physics_->setChunkCollider(r.key, r.cx, r.cy, r.cz, r.collider, r.version);
        r.collider.reset();
        r.collision.clear();
        if (keepRenderMeshes) renderUploads_.push_back(std::move(r));
    }
    stats_.chunkUploads = (int)results_.size();
    meshes_->takeRemoved(removedScratch_);
    if (keepRenderMeshes)
        for (uint64_t k : removedScratch_) renderRemovals_.push_back(k);
}

void Simulation::preload(const Vec3& focus, float radius) {
    voxels_->loadAround(focus, radius);
    for (int i = 0; i < 10000; ++i) {
        updateTerrainTiles(focus, radius + 32.0f);
        pumpMeshes(focus, 4096, 100000);
        if (meshes_->backlog() == 0 && meshes_->pendingJobs() == 0) {
            jobs_->waitIdle();
            pumpMeshes(focus, 4096, 100000);
            if (meshes_->backlog() == 0 && meshes_->pendingJobs() == 0) break;
        }
        jobs_->waitIdle();
    }
    for (int i = 0; i < 64; ++i) updateTerrainTiles(focus, std::max(radius + 64.0f, 400.0f));
    physics_->system().OptimizeBroadPhase();
}

float Simulation::update(float dt, const Vec3& focus) {
    double t0 = nowSeconds();
    if (destruction_) destruction_->setSicdFocus(focus);
    const float radius = (float)settings_.video.renderDistance;
    voxels_->update(focus, radius, 12);
    // terrain collision reaches further than voxel detail so toppling towers and
    // far-flung pieces always land on the ground
    updateTerrainTiles(focus, std::max(radius + 64.0f, 400.0f));
    // Colliders are cheap to swap, so many results are applied per frame; the renderer
    // uploads its share at its own pace (Destruction Quality -> maxRemeshPerFrame).
    destruction_->waitingChunks(meshes_->priority);
    const int maxRemesh = settings_.budget().maxRemeshPerFrame;
    // Keep colliders 1-to-1 with loaded chunks (freed cleanly in onChunkRemoved); pruning without re-enqueue left ghost walls!
    pumpMeshes(focus, (meshes_->backlog() > 128) ? std::max(64, maxRemesh * 6) : std::max(32, maxRemesh * 2), 96);
    double t1 = nowSeconds();
    stats_.streamMs = (float)((t1 - t0) * 1000.0);
    stats_.stepsThisFrame = 0;
    stats_.physicsMs = stats_.destructionMs = 0;
    if (paused || settings_.debug.freezePhysics) {
        // destruction bookkeeping (jobs, searches) keeps running so nothing is lost
        double d0 = nowSeconds();
        destruction_->update(0.0f);
        stats_.destructionMs = (float)((nowSeconds() - d0) * 1000.0);
        return 1.0f;
    }
    const float clampedDt = std::clamp(dt, 0.0f, 0.25f);
    accumulator_ += clampedDt;
    int steps = 0;
    double simAdvanced = 0.0;
    float stepDt = kStep;
    const bool realTimeMode = (settings_.gameplay.simTiming == 0);

    auto syncCrushedColliders = [&]() {
        std::vector<uint64_t> ckeys;
        destruction_->takeCrushPriorityChunks(ckeys, 12);
        for (uint64_t ck : ckeys) {
            ChunkMeshResult r;
            if (meshes_->rebuildSync(ck, r)) {
                physics_->setChunkCollider(r.key, r.cx, r.cy, r.cz, r.collider, r.version);
                r.collider.reset();
                r.collision.clear();
                if (keepRenderMeshes) renderUploads_.push_back(std::move(r));
            }
        }
    };

    if (realTimeMode) {
        // Real-time mode: keep simTime == realTime even at 6-9 FPS using an adaptive
        // fixed step up to 1/20 s (0.05 s) with 1..3 Jolt collision sub-steps per step.
        constexpr float kMaxStep = 1.0f / 20.0f;   // 0.05 s ceiling for stability
        constexpr int kMaxSteps = 5;               // 5 * 0.05 s = 0.25 s/frame (4 FPS floor)
        if (accumulator_ > kStep * 4.0f) {
            stepDt = std::clamp(accumulator_ / 4.0f, kStep, kMaxStep);
        }
        int colSubSteps = std::clamp((int)std::ceil(stepDt * 60.0f - 0.05f), 1, 3);
        while (accumulator_ + 1e-5f >= stepDt && steps < kMaxSteps) {
            if (onFixedStep) onFixedStep(stepDt);
            double p0 = nowSeconds();
            physics_->step(stepDt, colSubSteps);
            double p1 = nowSeconds();
            destruction_->update(stepDt);
            syncCrushedColliders();
            double p2 = nowSeconds();
            stats_.physicsMs += (float)((p1 - p0) * 1000.0);
            stats_.destructionMs += (float)((p2 - p1) * 1000.0);
            accumulator_ = std::max(0.0f, accumulator_ - stepDt);
            simTime_ += stepDt;
            simAdvanced += stepDt;
            ++steps;
        }
        if (steps == kMaxSteps && accumulator_ > stepDt) accumulator_ = stepDt;  // bounded work, no spiral
    } else {
        // Accuracy mode: strict 1/60 s fixed step, max 4 steps per frame (may slow-mo on weak PCs).
        while (accumulator_ >= kStep && steps < 4) {
            if (onFixedStep) onFixedStep(kStep);
            double p0 = nowSeconds();
            physics_->step(kStep, 1);
            double p1 = nowSeconds();
            destruction_->update(kStep);
            syncCrushedColliders();
            double p2 = nowSeconds();
            stats_.physicsMs += (float)((p1 - p0) * 1000.0);
            stats_.destructionMs += (float)((p2 - p1) * 1000.0);
            accumulator_ -= kStep;
            simTime_ += kStep;
            simAdvanced += kStep;
            ++steps;
        }
        if (steps == 4 && accumulator_ > kStep) accumulator_ = 0;   // spiral of death guard: slow motion instead
    }
    if (waterSim_ && simAdvanced > 0.0) {
        waterSim_->step((float)simAdvanced, focus, *terrain_, *voxels_, *destruction_, *physics_, settings_);
    }
    // SmokeField disabled: pure CPU PBF particle smoke simulation
    stats_.stepsThisFrame = steps;
    stats_.lastStepDt = stepDt;
    if (clampedDt > 0.0f) {
        realWin_ += clampedDt;
        simWin_ += simAdvanced;
        if (realWin_ >= 0.40) {
            stats_.simSpeedPct = std::clamp((float)(100.0 * simWin_ / realWin_), 0.0f, 150.0f);
            realWin_ *= 0.25;
            simWin_ *= 0.25;
        }
    }
    return std::clamp(accumulator_ / std::max(1e-4f, stepDt), 0.0f, 1.0f);
}

}  // namespace ag
