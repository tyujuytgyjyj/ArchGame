// Static voxel world: 32^3 chunks streamed from voxels.pak around the player.
// Regions (64 m columns) are decoded on worker threads and integrated on the
// main thread under a per-frame budget. Edited chunks are kept (RLE-compressed)
// when their region unloads, so destruction is never undone by streaming.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/FlatSet.h"
#include "core/Jobs.h"
#include "core/Math.h"
#include "world/WorldData.h"

namespace ag {

constexpr int CH = world::kChunkDim;          // 32
inline const float& VS = world::gVoxelSize;  // active world voxel size (0.125 m default, 0.10 m for Teardown maps)

struct VoxelChunk {
    int cx = 0, cy = 0, cz = 0;
    uint8_t v[CH * CH * CH];
    uint32_t solid = 0;
    uint32_t version = 1;       // bumped on every edit (stale mesh results are dropped)
    bool edited = false;
    uint8_t& at(int x, int y, int z) { return v[x + CH * (z + CH * y)]; }
    uint8_t at(int x, int y, int z) const { return v[x + CH * (z + CH * y)]; }
};

inline uint64_t chunkKey(int cx, int cy, int cz) { return packVoxel(cx, cy, cz); }
inline uint64_t regionKey(int rx, int rz) { return packVoxel(rx, 0, rz); }

class ChunkListener {
public:
    virtual ~ChunkListener() = default;
    virtual void onChunkAdded(VoxelChunk& c) = 0;
    virtual void onChunkRemoved(VoxelChunk& c) = 0;
};

struct VoxelHit {
    bool hit = false;
    int x = 0, y = 0, z = 0;       // voxel that was hit
    int nx = 0, ny = 0, nz = 0;    // face normal (points toward the ray origin)
    float t = 0;                   // distance along the ray (m)
    uint8_t value = 0;
    Vec3 point() const { return Vec3((x + 0.5f) * VS, (y + 0.5f) * VS, (z + 0.5f) * VS); }
};

struct WorldStats {
    uint64_t loadedVoxels = 0;     // solid voxels in loaded chunks
    int loadedChunks = 0, loadedRegions = 0, pendingRegions = 0, editedChunksStored = 0;
    int remeshesThisFrame = 0;     // filled in by the mesh manager
};

class VoxelWorld {
public:
    VoxelWorld(world::World& data, JobPool& jobs);
    ~VoxelWorld();
    void setListener(ChunkListener* l) { listener_ = l; }
    // Fired after a region reloads with stored edits from editStore_ (for silent structural re-evaluation).
    std::function<void(int rx, int rz)> onEditedRegionReloaded;

    // Stream regions around focus within radius (m). Integrates at most
    // `maxIntegratePerFrame` decoded regions per call.
    void update(const Vec3& focus, float radius, int maxIntegratePerFrame = 2);
    // Load everything around focus synchronously (start-up / tests).
    void loadAround(const Vec3& focus, float radius);

    uint8_t get(int x, int y, int z) const;
    bool regionLoadedAtVoxel(int x, int z) const;
    bool regionLoaded(int rx, int rz) const { return regions_.count(regionKey(rx, rz)) != 0; }
    // Sets a voxel; creates the chunk if needed (only inside loaded regions).
    // Returns false if the region is not loaded.
    bool set(int x, int y, int z, uint8_t v);
    // Forgets every edit inside a voxel box: stored edits are dropped and the regions it touches
    // are unloaded, so they stream back in pristine (main-menu showcase demolition). Returns the
    // number of edited chunks discarded.
    int discardEdits(int x0, int z0, int x1, int z1);
    // True when any chunk in the voxel box carries edits (stored or loaded).
    bool hasEdits(int x0, int z0, int x1, int z1) const;
    // Clears many voxels (packed keys) efficiently; returns how many were solid.
    size_t clearMany(const std::vector<uint64_t>& keys);
    VoxelChunk* chunk(int cx, int cy, int cz);
    const std::unordered_map<uint64_t, std::unique_ptr<VoxelChunk>>& chunks() const { return chunks_; }

    // Chunks whose voxels (or a neighbour's border voxels) changed since the last call.
    void takeDirty(std::vector<uint64_t>& out);
    void markDirty(int cx, int cy, int cz) { dirty_.insert(chunkKey(cx, cy, cz)); }
    // Chunks whose voxels changed since the last call (a second, independent change log: the volumetric smoke uses it to learn
    // about every opened or closed wall, however the voxels were removed). Does not include the neighbour-border marks of takeDirty.
    void takeEdited(std::vector<uint64_t>& out) const {
        out.assign(editLog_.begin(), editLog_.end());
        editLog_.clear();
        lastEdit_ = ~0ull;
    }

    VoxelHit raycast(const Vec3& origin, const Vec3& dir, float maxDist) const;

    const world::World& data() const { return data_; }
    bool translucent(uint8_t pal) const { return (data_.palette[pal].flags & world::PAL_TRANSLUCENT) != 0; }
    const world::MaterialInfo& material(uint8_t pal) const { return data_.materialOf(pal); }
    const WorldStats& stats() const { return stats_; }
    WorldStats& statsMut() { return stats_; }

private:
    struct Decoded { int rx, rz; std::unique_ptr<world::DecodedRegion> region; bool ok; };
    void integrate(Decoded& d);
    void unloadRegion(int rx, int rz);
    VoxelChunk* chunkConst(int cx, int cy, int cz) const;

    world::World& data_;
    JobPool& jobs_;
    ChunkListener* listener_ = nullptr;
    std::unordered_map<uint64_t, std::unique_ptr<VoxelChunk>> chunks_;
    std::unordered_map<uint64_t, std::vector<uint64_t>> regions_;      // region -> its chunk keys
    std::unordered_set<uint64_t> requested_;                              // regions being decoded
    std::unordered_map<uint64_t, std::vector<uint8_t>> editStore_;        // chunk key -> RLE of edited chunk
    std::unordered_set<uint64_t> dirty_;
    SafeQueue<Decoded> decoded_;
    std::shared_ptr<std::atomic<bool>> alive_;
    mutable const VoxelChunk* lastChunk_ = nullptr;
    mutable uint64_t lastKey_ = ~0ull;
    uint64_t lastDirty_ = ~0ull;
    mutable std::unordered_set<uint64_t> editLog_;
    mutable uint64_t lastEdit_ = ~0ull;
    WorldStats stats_;
};

// Runs a 3-byte (value, u16 length) RLE over a chunk (same format as the pak).
void rleChunk(const uint8_t* v, std::vector<uint8_t>& out);

}  // namespace ag
