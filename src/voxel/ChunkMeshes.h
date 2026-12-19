// Keeps render meshes and collision meshes of world chunks up to date.
// Dirty chunks are copied (with a 1-voxel border) on the main thread and meshed
// on worker threads; finished results are handed to the renderer and physics.
#pragma once

#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "voxel/Mesher.h"
#include "voxel/VoxelWorld.h"

namespace ag {

struct ChunkMeshResult {
    uint64_t key = 0;
    int cx = 0, cy = 0, cz = 0;
    uint32_t seq = 0;
    uint32_t version = 0;               // VoxelChunk::version the mesh was built from
    bool empty = false;                 // chunk has no visible faces (or was removed)
    MeshData render;
    MeshData collision;
    std::shared_ptr<void> collider;     // built on the worker by the collider callback (may be null)
    std::vector<Vec3> nightLights;      // world-space centers of PAL_NIGHT_LIGHT clusters in this chunk
};

class ChunkMeshes {
public:
    // colliderFn runs on worker threads and turns a collision mesh (voxel units,
    // chunk local) into an opaque physics shape. May be empty (tests, renderer only).
    using ColliderFn = std::function<std::shared_ptr<void>(const MeshData&, int cx, int cy, int cz)>;
    ChunkMeshes(VoxelWorld& world, JobPool& jobs, ColliderFn fn);
    ~ChunkMeshes();

    // Collect dirty chunks and schedule up to maxSchedule jobs (nearest first).
    void update(const Vec3& focus, int maxSchedule);
    // Finished results, at most maxResults per call. Stale results are dropped.
    void takeResults(std::vector<ChunkMeshResult>& out, int maxResults);
    // Synchronously rebuilds a single chunk's mesh/collider (used for heavy crushing so colliders never lag).
    bool rebuildSync(uint64_t key, ChunkMeshResult& out);
    // Chunks removed from the world since last call (renderer/physics must drop them).
    void takeRemoved(std::vector<uint64_t>& out) { out.swap(removed_); removed_.clear(); }
    void onChunkRemoved(uint64_t key);
    int pendingJobs() const { return inFlight_; }
    int backlog() const { return (int)queue_.size(); }
    int rebuildsLastFrame() const { return rebuildsLastFrame_; }
    const MeshMaterialLut& lut() const { return lut_; }
    const std::unordered_map<uint64_t, std::vector<Vec3>>& chunkNightLights() const { return chunkNightLights_; }
    // Chunks to mesh before anything else (e.g. colliders a falling piece is waiting for).
    std::unordered_set<uint64_t> priority;

private:
    void schedule(uint64_t key);
    VoxelWorld& world_;
    JobPool& jobs_;
    ColliderFn colliderFn_;
    MeshMaterialLut lut_;
    std::vector<uint64_t> queue_;                       // dirty, not yet scheduled
    std::unordered_map<uint64_t, uint32_t> latestSeq_;
    std::unordered_map<uint64_t, std::vector<Vec3>> chunkNightLights_;
    std::array<uint8_t, 256> nightMask_{};  // newest scheduled seq per chunk
    uint32_t seqCounter_ = 1;
    SafeQueue<std::unique_ptr<ChunkMeshResult>> done_;
    std::shared_ptr<std::atomic<bool>> alive_;
    std::shared_ptr<std::atomic<int>> inFlightAtomic_;
    int inFlight_ = 0;
    int rebuildsLastFrame_ = 0;
    std::vector<uint64_t> removed_;
    std::vector<uint64_t> scratchDirty_;
    Vec3 lastFocus_{};
    bool hasFocus_ = false;
    float physicsRadius_ = 112.0f;
};

MeshMaterialLut makeMaterialLut(const world::World& w);

}  // namespace ag
