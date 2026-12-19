#include "voxel/ChunkMeshes.h"

#include <algorithm>
#include <cstring>

namespace ag {

static void extractChunkNightLights(const uint8_t* g, int cx, int cy, int cz,
                                    const std::array<uint8_t, 256>& mask, std::vector<Vec3>& out) {
    out.clear();
    // Cluster by 2x2x2-voxel (0.25m-0.5m) or 4x4x4 (1m) cells so a 2x2 lamp head emits one clean light
    constexpr int B = 4; // 8x8x8 cells per 32^3 chunk
    struct Acc { float sx = 0, sy = 0, sz = 0; int n = 0; };
    Acc bins[8 * 8 * 8];
    bool any = false;
    for (int y = 0; y < CH; ++y) {
        for (int z = 0; z < CH; ++z) {
            const uint8_t* row = &g[paddedIndex(0, y, z, CH, CH)];
            for (int x = 0; x < CH; ++x) {
                uint8_t v = row[x];
                if (v && mask[v]) {
                    int bi = ((y / B) * 8 + (z / B)) * 8 + (x / B);
                    bins[bi].sx += (cx * CH + x + 0.5f) * VS;
                    bins[bi].sy += (cy * CH + y + 0.5f) * VS;
                    bins[bi].sz += (cz * CH + z + 0.5f) * VS;
                    bins[bi].n++;
                    any = true;
                }
            }
        }
    }
    if (!any) return;
    for (const Acc& a : bins) {
        if (a.n > 0) {
            float inv = 1.0f / (float)a.n;
            out.push_back(Vec3(a.sx * inv, a.sy * inv - 0.15f, a.sz * inv));
        }
    }
}

MeshMaterialLut makeMaterialLut(const world::World& w) {
    MeshMaterialLut l;
    l.kind[0] = 0;
    for (int i = 1; i < 256; ++i) l.kind[i] = (w.palette[i].flags & world::PAL_TRANSLUCENT) ? 2 : 1;
    return l;
}

ChunkMeshes::ChunkMeshes(VoxelWorld& world, JobPool& jobs, ColliderFn fn)
    : world_(world), jobs_(jobs), colliderFn_(std::move(fn)) {
    lut_ = makeMaterialLut(world.data());
    nightMask_.fill(0);
    for (int i = 1; i < 256; ++i) {
        if (world.data().palette[i].flags & world::PAL_NIGHT_LIGHT) nightMask_[i] = 1;
    }
    alive_ = std::make_shared<std::atomic<bool>>(true);
    inFlightAtomic_ = std::make_shared<std::atomic<int>>(0);
}

ChunkMeshes::~ChunkMeshes() {
    *alive_ = false;
    jobs_.waitIdle();
}

void ChunkMeshes::onChunkRemoved(uint64_t key) {
    latestSeq_.erase(key);
    chunkNightLights_.erase(key);
    removed_.push_back(key);
}

void ChunkMeshes::update(const Vec3& focus, int maxSchedule) {
    lastFocus_ = focus;
    hasFocus_ = true;
    world_.takeDirty(scratchDirty_);
    for (uint64_t k : scratchDirty_) queue_.push_back(k);
    if (queue_.empty()) return;
    std::sort(queue_.begin(), queue_.end());
    queue_.erase(std::unique(queue_.begin(), queue_.end()), queue_.end());
    // nearest first
    const float fx = focus.x / (CH * VS), fy = focus.y / (CH * VS), fz = focus.z / (CH * VS);
    auto dist = [&](uint64_t k) {
        int x, y, z;
        unpackVoxel(k, x, y, z);
        float dx = x + 0.5f - fx, dy = y + 0.5f - fy, dz = z + 0.5f - fz;
        float d = dx * dx + dy * dy * 0.5f + dz * dz;
        return priority.count(k) ? d - 1e9f : d;
    };
    std::sort(queue_.begin(), queue_.end(), [&](uint64_t a, uint64_t b) { return dist(a) < dist(b); });
    int maxInFlight = std::max(16, jobs_.threadCount() * 8);
    int scheduled = 0;
    size_t i = 0;
    for (; i < queue_.size() && scheduled < maxSchedule && inFlightAtomic_->load() < maxInFlight; ++i) {
        schedule(queue_[i]);
        ++scheduled;
    }
    queue_.erase(queue_.begin(), queue_.begin() + (long)i);
}

void ChunkMeshes::schedule(uint64_t key) {
    int cx, cy, cz;
    unpackVoxel(key, cx, cy, cz);
    VoxelChunk* c = world_.chunk(cx, cy, cz);
    uint32_t seq = seqCounter_++;
    latestSeq_[key] = seq;
    if (!c || c->solid == 0) {
        auto r = std::make_unique<ChunkMeshResult>();
        r->key = key; r->cx = cx; r->cy = cy; r->cz = cz; r->seq = seq; r->empty = true;
        r->version = c ? c->version : 0;
        done_.push(std::move(r));
        return;
    }
    // padded copy: interior from the chunk, border from neighbours
    constexpr int P = CH + 2;
    auto grid = std::make_shared<std::vector<uint8_t>>((size_t)P * P * P, 0);
    uint8_t* g = grid->data();
    for (int y = 0; y < CH; ++y)
        for (int z = 0; z < CH; ++z)
            std::memcpy(&g[paddedIndex(0, y, z, CH, CH)], &c->v[CH * (z + CH * y)], CH);
    const int bx = cx * CH, by = cy * CH, bz = cz * CH;
    for (int y = -1; y <= CH; ++y)
        for (int z = -1; z <= CH; ++z)
            for (int x = -1; x <= CH; ++x) {
                bool border = x < 0 || y < 0 || z < 0 || x == CH || y == CH || z == CH;
                if (!border) { x = CH - 1; continue; }   // skip interior span quickly
                g[paddedIndex(x, y, z, CH, CH)] = world_.get(bx + x, by + y, bz + z);
            }
    inFlightAtomic_->fetch_add(1);
    auto alive = alive_;
    auto counter = inFlightAtomic_;
    MeshMaterialLut lut = lut_;
    std::array<uint8_t, 256> nmask = nightMask_;
    const float cM = (float)CH * VS;
    const float ccx = (cx + 0.5f) * cM, ccz = (cz + 0.5f) * cM;
    const bool needCol = !hasFocus_ || ((ccx - lastFocus_.x) * (ccx - lastFocus_.x) + (ccz - lastFocus_.z) * (ccz - lastFocus_.z) <= physicsRadius_ * physicsRadius_);
    ColliderFn fn = needCol ? colliderFn_ : ColliderFn{};
    SafeQueue<std::unique_ptr<ChunkMeshResult>>* q = &done_;
    uint32_t version = c->version;
    jobs_.submit([alive, counter, grid, lut, nmask, fn, needCol, q, key, cx, cy, cz, seq, version] {
        if (*alive) {
            auto r = std::make_unique<ChunkMeshResult>();
            r->key = key; r->cx = cx; r->cy = cy; r->cz = cz; r->seq = seq; r->version = version;
            greedyMesh(grid->data(), CH, CH, CH, lut, r->render, false);
            if (needCol) greedyMesh(grid->data(), CH, CH, CH, lut, r->collision, true);
            extractChunkNightLights(grid->data(), cx, cy, cz, nmask, r->nightLights);
            r->empty = r->render.idx.empty();
            if (fn && !r->collision.idx.empty()) r->collider = fn(r->collision, cx, cy, cz);
            if (*alive) q->push(std::move(r));
        }
        counter->fetch_sub(1);
    });
}

bool ChunkMeshes::rebuildSync(uint64_t key, ChunkMeshResult& out) {
    int cx, cy, cz;
    unpackVoxel(key, cx, cy, cz);
    VoxelChunk* c = world_.chunk(cx, cy, cz);
    uint32_t seq = seqCounter_++;
    latestSeq_[key] = seq;
    out = ChunkMeshResult();
    out.key = key; out.cx = cx; out.cy = cy; out.cz = cz; out.seq = seq;
    out.version = c ? c->version : 0;
    if (!c || c->solid == 0) {
        out.empty = true;
        return true;
    }
    constexpr int P = CH + 2;
    std::vector<uint8_t> grid((size_t)P * P * P, 0);
    uint8_t* g = grid.data();
    for (int y = 0; y < CH; ++y)
        for (int z = 0; z < CH; ++z)
            std::memcpy(&g[paddedIndex(0, y, z, CH, CH)], &c->v[CH * (z + CH * y)], CH);
    const int bx = cx * CH, by = cy * CH, bz = cz * CH;
    for (int y = -1; y <= CH; ++y)
        for (int z = -1; z <= CH; ++z)
            for (int x = -1; x <= CH; ++x) {
                bool border = x < 0 || y < 0 || z < 0 || x == CH || y == CH || z == CH;
                if (!border) { x = CH - 1; continue; }
                g[paddedIndex(x, y, z, CH, CH)] = world_.get(bx + x, by + y, bz + z);
            }
    greedyMesh(g, CH, CH, CH, lut_, out.render, false);
    greedyMesh(g, CH, CH, CH, lut_, out.collision, true);
    extractChunkNightLights(g, cx, cy, cz, nightMask_, out.nightLights);
    if (out.nightLights.empty()) chunkNightLights_.erase(key);
    else chunkNightLights_[key] = out.nightLights;
    out.empty = out.render.idx.empty();
    if (colliderFn_ && !out.collision.idx.empty()) out.collider = colliderFn_(out.collision, cx, cy, cz);
    return true;
}

void ChunkMeshes::takeResults(std::vector<ChunkMeshResult>& out, int maxResults) {
    out.clear();
    std::unique_ptr<ChunkMeshResult> r;
    int n = 0;
    while (n < maxResults && done_.pop(r)) {
        auto it = latestSeq_.find(r->key);
        if (it == latestSeq_.end() || it->second != r->seq) continue;   // stale or chunk removed
        if (r->nightLights.empty()) chunkNightLights_.erase(r->key);
        else chunkNightLights_[r->key] = r->nightLights;
        out.push_back(std::move(*r));
        ++n;
    }
    rebuildsLastFrame_ = n;
}

}  // namespace ag
