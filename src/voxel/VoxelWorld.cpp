#include "voxel/VoxelWorld.h"

#include <algorithm>
#include <cstring>

#include "core/Log.h"

namespace ag {

static constexpr int kRegionVox = CH * world::kRegionChunks;   // 256 voxels
static inline float regionM() { return (float)kRegionVox * VS; }

void rleChunk(const uint8_t* v, std::vector<uint8_t>& out) {
    out.clear();
    int i = 0;
    const int n = CH * CH * CH;
    while (i < n) {
        uint8_t val = v[i];
        int j = i + 1;
        while (j < n && v[j] == val && j - i < 65535) ++j;
        int len = j - i;
        out.push_back(val);
        out.push_back((uint8_t)(len & 0xFF));
        out.push_back((uint8_t)(len >> 8));
        i = j;
    }
}

struct DecodedQueueHolder;

VoxelWorld::VoxelWorld(world::World& data, JobPool& jobs) : data_(data), jobs_(jobs) {
    alive_ = std::make_shared<std::atomic<bool>>(true);
}

VoxelWorld::~VoxelWorld() {
    *alive_ = false;
    jobs_.waitIdle();
}

VoxelChunk* VoxelWorld::chunk(int cx, int cy, int cz) {
    auto it = chunks_.find(chunkKey(cx, cy, cz));
    return it == chunks_.end() ? nullptr : it->second.get();
}

VoxelChunk* VoxelWorld::chunkConst(int cx, int cy, int cz) const {
    uint64_t k = chunkKey(cx, cy, cz);
    if (k == lastKey_) return const_cast<VoxelChunk*>(lastChunk_);
    auto it = chunks_.find(k);
    lastKey_ = k;
    lastChunk_ = it == chunks_.end() ? nullptr : it->second.get();
    return const_cast<VoxelChunk*>(lastChunk_);
}

uint8_t VoxelWorld::get(int x, int y, int z) const {
    const VoxelChunk* c = chunkConst(floorDiv(x, CH), floorDiv(y, CH), floorDiv(z, CH));
    if (!c) return 0;
    return c->at(floorMod(x, CH), floorMod(y, CH), floorMod(z, CH));
}

bool VoxelWorld::regionLoadedAtVoxel(int x, int z) const {
    return regions_.count(regionKey(floorDiv(x, kRegionVox), floorDiv(z, kRegionVox))) != 0;
}

bool VoxelWorld::set(int x, int y, int z, uint8_t val) {
    if (!regionLoadedAtVoxel(x, z)) return false;
    int cx = floorDiv(x, CH), cy = floorDiv(y, CH), cz = floorDiv(z, CH);
    VoxelChunk* c = chunk(cx, cy, cz);
    if (!c) {
        if (val == 0) return true;
        auto nc = std::make_unique<VoxelChunk>();
        nc->cx = cx; nc->cy = cy; nc->cz = cz;
        std::memset(nc->v, 0, sizeof(nc->v));
        c = nc.get();
        uint64_t k = chunkKey(cx, cy, cz);
        chunks_[k] = std::move(nc);
        regions_[regionKey(floorDiv(cx, world::kRegionChunks), floorDiv(cz, world::kRegionChunks))].push_back(k);
        lastKey_ = ~0ull;
        stats_.loadedChunks++;
        if (listener_) listener_->onChunkAdded(*c);
    }
    int lx = floorMod(x, CH), ly = floorMod(y, CH), lz = floorMod(z, CH);
    uint8_t& v = c->at(lx, ly, lz);
    if (v == val) return true;
    if (v == 0 && val != 0) { c->solid++; stats_.loadedVoxels++; }
    if (v != 0 && val == 0) { c->solid--; stats_.loadedVoxels--; }
    v = val;
    c->version++;
    c->edited = true;
    uint64_t ck = chunkKey(cx, cy, cz);
    if (ck != lastDirty_) { dirty_.insert(ck); lastDirty_ = ck; }
    if (ck != lastEdit_) { editLog_.insert(ck); lastEdit_ = ck; }
    if (lx == 0) dirty_.insert(chunkKey(cx - 1, cy, cz));
    if (lx == CH - 1) dirty_.insert(chunkKey(cx + 1, cy, cz));
    if (ly == 0) dirty_.insert(chunkKey(cx, cy - 1, cz));
    if (ly == CH - 1) dirty_.insert(chunkKey(cx, cy + 1, cz));
    if (lz == 0) dirty_.insert(chunkKey(cx, cy, cz - 1));
    if (lz == CH - 1) dirty_.insert(chunkKey(cx, cy, cz + 1));
    return true;
}

size_t VoxelWorld::clearMany(const std::vector<uint64_t>& keys) {
    size_t n = 0;
    VoxelChunk* c = nullptr;
    uint64_t cur = ~0ull;
    for (uint64_t k : keys) {
        int x, y, z;
        unpackVoxel(k, x, y, z);
        int cx = floorDiv(x, CH), cy = floorDiv(y, CH), cz = floorDiv(z, CH);
        uint64_t ck = chunkKey(cx, cy, cz);
        if (ck != cur) {
            cur = ck;
            auto it = chunks_.find(ck);
            c = it == chunks_.end() ? nullptr : it->second.get();
            if (c) { dirty_.insert(ck); editLog_.insert(ck); c->edited = true; }
        }
        if (!c) continue;
        int lx = x - cx * CH, ly = y - cy * CH, lz = z - cz * CH;
        uint8_t& v = c->at(lx, ly, lz);
        if (!v) continue;
        v = 0;
        c->solid--;
        c->version++;
        stats_.loadedVoxels--;
        ++n;
        if (lx == 0) dirty_.insert(chunkKey(cx - 1, cy, cz));
        else if (lx == CH - 1) dirty_.insert(chunkKey(cx + 1, cy, cz));
        if (ly == 0) dirty_.insert(chunkKey(cx, cy - 1, cz));
        else if (ly == CH - 1) dirty_.insert(chunkKey(cx, cy + 1, cz));
        if (lz == 0) dirty_.insert(chunkKey(cx, cy, cz - 1));
        else if (lz == CH - 1) dirty_.insert(chunkKey(cx, cy, cz + 1));
    }
    lastDirty_ = ~0ull;
    return n;
}

void VoxelWorld::takeDirty(std::vector<uint64_t>& out) {
    lastDirty_ = ~0ull;
    out.clear();
    for (uint64_t k : dirty_)
        if (chunks_.count(k)) out.push_back(k);
    dirty_.clear();
}

void VoxelWorld::update(const Vec3& focus, float radius, int maxIntegratePerFrame) {
    int rx0 = (int)std::floor((focus.x - radius) / regionM()), rx1 = (int)std::floor((focus.x + radius) / regionM());
    int rz0 = (int)std::floor((focus.z - radius) / regionM()), rz1 = (int)std::floor((focus.z + radius) / regionM());
    struct Cand { float d; int rx, rz; };
    std::vector<Cand> want;
    for (int rz = rz0; rz <= rz1; ++rz)
        for (int rx = rx0; rx <= rx1; ++rx) {
            float cx = std::clamp(focus.x, rx * regionM(), (rx + 1) * regionM());
            float cz = std::clamp(focus.z, rz * regionM(), (rz + 1) * regionM());
            float d = std::hypot(cx - focus.x, cz - focus.z);
            if (d > radius) continue;
            uint64_t rk = regionKey(rx, rz);
            if (regions_.count(rk) || requested_.count(rk)) continue;
            want.push_back({d, rx, rz});
        }
    std::sort(want.begin(), want.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
    int maxInFlight = std::max(4, jobs_.threadCount() * 3);
    for (const Cand& c : want) {
        if ((int)requested_.size() >= maxInFlight) break;
        uint64_t rk = regionKey(c.rx, c.rz);
        int idx = data_.pak.findRegion(c.rx, c.rz);
        if (idx < 0) {   // no buildings here: an empty but editable region
            Decoded d{c.rx, c.rz, nullptr, true};
            requested_.insert(rk);
            integrate(d);
            continue;
        }
        requested_.insert(rk);
        auto alive = alive_;
        const world::RegionInfo info = data_.pak.regions()[idx];
        const world::VoxelPak* pak = &data_.pak;
        SafeQueue<Decoded>* q = &decoded_;
        int rx = c.rx, rz = c.rz;
        jobs_.submit([alive, info, pak, q, rx, rz] {
            if (!*alive) return;
            Decoded d{rx, rz, std::make_unique<world::DecodedRegion>(), false};
            std::string err;
            d.ok = pak->loadRegion(info, *d.region, err);
            if (!d.ok) logf("region (%d,%d) failed to load: %s", rx, rz, err.c_str());
            if (*alive) q->push(std::move(d));
        });
    }
    Decoded d;
    for (int i = 0; i < maxIntegratePerFrame && decoded_.pop(d); ++i) integrate(d);
    // unload far regions (hysteresis 32 m)
    std::vector<std::pair<int, int>> drop;
    for (auto& kv : regions_) {
        int rx, ry, rz;
        unpackVoxel(kv.first, rx, ry, rz);
        float cx = std::clamp(focus.x, rx * regionM(), (rx + 1) * regionM());
        float cz = std::clamp(focus.z, rz * regionM(), (rz + 1) * regionM());
        if (std::hypot(cx - focus.x, cz - focus.z) > radius + std::max(32.0f, regionM())) drop.push_back({rx, rz});
    }
    for (auto& p : drop) unloadRegion(p.first, p.second);
    stats_.loadedRegions = (int)regions_.size();
    stats_.pendingRegions = (int)requested_.size();
    stats_.editedChunksStored = (int)editStore_.size();
}

void VoxelWorld::loadAround(const Vec3& focus, float radius) {
    for (int guard = 0; guard < 100000; ++guard) {
        update(focus, radius, 64);
        if (requested_.empty()) {
            bool missing = false;
            int rx0 = (int)std::floor((focus.x - radius) / regionM()), rx1 = (int)std::floor((focus.x + radius) / regionM());
            int rz0 = (int)std::floor((focus.z - radius) / regionM()), rz1 = (int)std::floor((focus.z + radius) / regionM());
            for (int rz = rz0; rz <= rz1 && !missing; ++rz)
                for (int rx = rx0; rx <= rx1 && !missing; ++rx) {
                    float cx = std::clamp(focus.x, rx * regionM(), (rx + 1) * regionM());
                    float cz = std::clamp(focus.z, rz * regionM(), (rz + 1) * regionM());
                    if (std::hypot(cx - focus.x, cz - focus.z) <= radius && !regions_.count(regionKey(rx, rz))) missing = true;
                }
            if (!missing) break;
        }
        jobs_.waitIdle();
    }
}

void VoxelWorld::integrate(Decoded& d) {
    uint64_t rk = regionKey(d.rx, d.rz);
    requested_.erase(rk);
    if (regions_.count(rk)) return;
    std::vector<uint64_t>& list = regions_[rk];
    auto addChunk = [&](std::unique_ptr<VoxelChunk> c) {
        uint64_t k = chunkKey(c->cx, c->cy, c->cz);
        list.push_back(k);
        VoxelChunk* raw = c.get();
        stats_.loadedVoxels += raw->solid;
        stats_.loadedChunks++;
        chunks_[k] = std::move(c);
        if (listener_) listener_->onChunkAdded(*raw);
        static const int nb[7][3] = {{0, 0, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (auto& o : nb) dirty_.insert(chunkKey(raw->cx + o[0], raw->cy + o[1], raw->cz + o[2]));
    };
    std::unordered_set<uint64_t> fromStore;
    if (d.ok && d.region) {
        for (auto& src : d.region->chunks) {
            auto c = std::make_unique<VoxelChunk>();
            c->cx = src.cx; c->cy = src.cy; c->cz = src.cz;
            uint64_t k = chunkKey(c->cx, c->cy, c->cz);
            auto es = editStore_.find(k);
            if (es != editStore_.end()) {
                world::rleDecode(es->second.data(), es->second.size(), c->v, sizeof(c->v));
                c->edited = true;
                editStore_.erase(es);
                fromStore.insert(k);
            } else {
                std::memcpy(c->v, src.v.data(), sizeof(c->v));
            }
            c->solid = (uint32_t)(CH * CH * CH - std::count(c->v, c->v + CH * CH * CH, (uint8_t)0));
            addChunk(std::move(c));
        }
    }
    // edited chunks that did not exist in the pak (e.g. rubble baked onto a street)
    std::vector<uint64_t> extra;
    for (auto& kv : editStore_) {
        int cx, cy, cz;
        unpackVoxel(kv.first, cx, cy, cz);
        if (floorDiv(cx, world::kRegionChunks) == d.rx && floorDiv(cz, world::kRegionChunks) == d.rz) extra.push_back(kv.first);
    }
    for (uint64_t k : extra) {
        auto c = std::make_unique<VoxelChunk>();
        unpackVoxel(k, c->cx, c->cy, c->cz);
        auto& rle = editStore_[k];
        world::rleDecode(rle.data(), rle.size(), c->v, sizeof(c->v));
        c->edited = true;
        c->solid = (uint32_t)(CH * CH * CH - std::count(c->v, c->v + CH * CH * CH, (uint8_t)0));
        editStore_.erase(k);
        addChunk(std::move(c));
    }
    lastKey_ = ~0ull;
    if ((!fromStore.empty() || !extra.empty()) && onEditedRegionReloaded) {
        onEditedRegionReloaded(d.rx, d.rz);
    }
}

int VoxelWorld::discardEdits(int x0, int z0, int x1, int z1) {
    int cx0 = (int)std::floor((float)x0 / CH), cx1 = (int)std::floor((float)x1 / CH);
    int cz0 = (int)std::floor((float)z0 / CH), cz1 = (int)std::floor((float)z1 / CH);
    int dropped = 0;
    // loaded regions first (their edited chunks would be written back to the store on unload)
    std::vector<std::pair<int, int>> regs;
    for (auto& kv : regions_) {
        int rx, ry, rz;
        unpackVoxel(kv.first, rx, ry, rz);
        float r0x = rx * regionM(), r0z = rz * regionM();
        if (r0x > (x1 + 1) * VS || r0x + regionM() < x0 * VS || r0z > (z1 + 1) * VS || r0z + regionM() < z0 * VS) continue;
        regs.push_back({rx, rz});
    }
    for (auto& r : regs) {
        uint64_t rk = regionKey(r.first, r.second);
        for (uint64_t k : regions_[rk]) {
            auto ci = chunks_.find(k);
            if (ci != chunks_.end()) ci->second->edited = false;   // nothing to keep
        }
        unloadRegion(r.first, r.second);
    }
    for (auto it = editStore_.begin(); it != editStore_.end();) {
        int cx, cy, cz;
        unpackVoxel(it->first, cx, cy, cz);
        if (cx >= cx0 && cx <= cx1 && cz >= cz0 && cz <= cz1) { it = editStore_.erase(it); ++dropped; }
        else ++it;
    }
    stats_.editedChunksStored = (int)editStore_.size();
    return dropped;
}

bool VoxelWorld::hasEdits(int x0, int z0, int x1, int z1) const {
    int cx0 = (int)std::floor((float)x0 / CH), cx1 = (int)std::floor((float)x1 / CH);
    int cz0 = (int)std::floor((float)z0 / CH), cz1 = (int)std::floor((float)z1 / CH);
    for (const auto& kv : editStore_) {
        int cx, cy, cz;
        unpackVoxel(kv.first, cx, cy, cz);
        if (cx >= cx0 && cx <= cx1 && cz >= cz0 && cz <= cz1) return true;
    }
    for (const auto& kv : chunks_) {
        const VoxelChunk& c = *kv.second;
        if (c.edited && c.cx >= cx0 && c.cx <= cx1 && c.cz >= cz0 && c.cz <= cz1) return true;
    }
    return false;
}

void VoxelWorld::unloadRegion(int rx, int rz) {
    uint64_t rk = regionKey(rx, rz);
    auto it = regions_.find(rk);
    if (it == regions_.end()) return;
    for (uint64_t k : it->second) {
        auto ci = chunks_.find(k);
        if (ci == chunks_.end()) continue;
        VoxelChunk& c = *ci->second;
        if (c.edited) rleChunk(c.v, editStore_[k]);
        if (listener_) listener_->onChunkRemoved(c);
        stats_.loadedVoxels -= c.solid;
        stats_.loadedChunks--;
        static const int nb[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (auto& o : nb) dirty_.insert(chunkKey(c.cx + o[0], c.cy + o[1], c.cz + o[2]));
        chunks_.erase(ci);
    }
    regions_.erase(it);
    lastKey_ = ~0ull;
}

VoxelHit VoxelWorld::raycast(const Vec3& origin, const Vec3& dirIn, float maxDist) const {
    VoxelHit h;
    Vec3 dir = normalize(dirIn);
    Vec3 p = origin / VS;
    int x = (int)std::floor(p.x), y = (int)std::floor(p.y), z = (int)std::floor(p.z);
    int sx = dir.x > 0 ? 1 : -1, sy = dir.y > 0 ? 1 : -1, sz = dir.z > 0 ? 1 : -1;
    auto inv = [](float d) { return std::fabs(d) > 1e-9f ? 1.0f / std::fabs(d) : 1e30f; };
    float tdx = inv(dir.x), tdy = inv(dir.y), tdz = inv(dir.z);
    auto first = [](float pc, int c, float d) {
        if (d > 0) return (c + 1 - pc);
        return (pc - c);
    };
    float tx = first(p.x, x, dir.x) * tdx, ty = first(p.y, y, dir.y) * tdy, tz = first(p.z, z, dir.z) * tdz;
    float maxT = maxDist / VS, t = 0;
    int nx = 0, ny = 0, nz = 0;
    while (t <= maxT) {
        uint8_t v = get(x, y, z);
        if (v) {
            h.hit = true; h.x = x; h.y = y; h.z = z; h.nx = nx; h.ny = ny; h.nz = nz; h.t = t * VS; h.value = v;
            return h;
        }
        if (tx < ty && tx < tz) { x += sx; t = tx; tx += tdx; nx = -sx; ny = 0; nz = 0; }
        else if (ty < tz) { y += sy; t = ty; ty += tdy; nx = 0; ny = -sy; nz = 0; }
        else { z += sz; t = tz; tz += tdz; nx = 0; ny = 0; nz = -sz; }
    }
    return h;
}

}  // namespace ag
