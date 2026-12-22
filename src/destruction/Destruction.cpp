#include "destruction/Destruction.h"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>

#include <algorithm>
#include <limits>
#include <cmath>
#include <cstdlib>

#include "core/Log.h"

namespace ag {

namespace {
constexpr int kBucketOffset = 1024;     // world voxel y -> bucket index
constexpr int kBucketCount = 4096;
constexpr uint32_t kRunShift = 28;
constexpr uint32_t kIdMask = (1u << kRunShift) - 1;
constexpr size_t kMaxSearchVoxels = 12000000;   // memory guard for one floating component
constexpr uint8_t MAT_FOUNDATION = 14;
const int kNb[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};

inline float hashNoise(int x, int y, int z) {
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return (h & 0xFFFF) / 65535.0f;
}
}  // namespace

Destruction::Destruction(VoxelWorld& world, TerrainSystem& terrain, Physics& physics, JobPool& jobs, const Settings& settings)
    : world_(world), terrain_(terrain), phys_(physics), jobs_(jobs), settings_(settings) {
    mt_.build(world.data());
    structural_ = std::make_unique<StructuralManager>(world_, terrain_, jobs_, mt_, settings_);
    vox3d_ = std::make_unique<Vox3dBridge>();
    vox3d_->init(terrain_.terrain().seaLevel);
    world_.onEditedRegionReloaded = [this](int rx, int rz) {
        if (structural_) structural_->onRegionReloadedEdited(rx, rz);
        seedReloadedEdits(rx, rz);
    };
    buckets_.resize(kBucketCount);
    visited_.reset(1 << 16);
    detachInFlight_ = std::make_shared<std::atomic<int>>(0);
    bodyInFlight_ = std::make_shared<std::atomic<int>>(0);
    alive_ = std::make_shared<std::atomic<bool>>(true);
    debris_.setLimit(settings.video.debrisLimit);
}

// A region that comes back with stored edits may hold structure whose support was removed before it was unloaded:
// nothing was watching it while it was away, and the structural graph is rebuilt from the voxels as they are now, so
// it cannot tell what is missing. The voxel island search can: seed it with the underside of every edited chunk
// (a floating mass is lowest where the cut was; anything standing reaches the ground within a few steps).
void Destruction::seedReloadedEdits(int rx, int rz) {
    const int c0x = rx * world::kRegionChunks, c0z = rz * world::kRegionChunks;
    size_t added = 0;
    const size_t cap = 40000;
    for (const auto& kv : world_.chunks()) {
        const VoxelChunk& c = *kv.second;
        if (!c.edited || c.cx < c0x || c.cx >= c0x + world::kRegionChunks || c.cz < c0z || c.cz >= c0z + world::kRegionChunks) continue;
        for (int z = 1; z < CH; z += 4)
            for (int x = 1; x < CH; x += 4)
                for (int y = 0; y < CH; ++y) {
                    if (!c.at(x, y, z)) continue;
                    const int wx = c.cx * CH + x, wy = c.cy * CH + y, wz = c.cz * CH + z;
                    if (!world_.get(wx, wy - 1, wz)) { seeds_.push_back(packVoxel(wx, wy, wz)); ++added; }
                    break;   // (the lowest solid voxel of this column of the chunk)
                }
        if (added >= cap) break;
    }
    if (added) logf("destruction: region %d,%d reloaded with edits at sim time %.2f s: %zu underside seeds for the floating-structure search", rx, rz, time_, added);
}

Destruction::~Destruction() {
    world_.onEditedRegionReloaded = nullptr;
    *alive_ = false;
    jobs_.waitIdle();
    for (auto& a : assemblies_)
        for (SegJoint& j : a->joints)
            if (j.c) { phys_.system().RemoveConstraint(j.c); j.c = nullptr; }
    assemblies_.clear();
    std::vector<uint32_t> ids;
    for (auto& kv : bodies_) ids.push_back(kv.first);
    for (uint32_t id : ids) destroyBody(id);
}

BuildParams Destruction::buildParams() const {
    BuildParams p;
    p.maxBoxes = settings_.budget().maxBoxesPerBody;
    p.minBodyVoxels = minBodyVoxels();
    p.splitComponents = true;
    return p;
}

int Destruction::minBodyVoxels() const {
    static const int t[4] = {6, 4, 3, 2};
    return t[std::clamp(settings_.video.destructionQuality, 0, 3)];
}

float Destruction::bakeAfterSeconds() const {
    static const float t[4] = {4.0f, 8.0f, 15.0f, 30.0f};
    return t[std::clamp(settings_.video.destructionQuality, 0, 3)];
}

bool Destruction::detachIdle() const {
    return seeds_.empty() && !searchActive_ && detachInFlight_->load() == 0 && bodyInFlight_->load() == 0 &&
           detachDone_.size() == 0 && bodyDone_.size() == 0 && deferredSeeds_.empty() && pendingBoxes_.empty() && retrySeeds_.empty() &&
           segDone_.size() == 0 && std::all_of(assemblies_.begin(), assemblies_.end(), [](const std::unique_ptr<SegAssembly>& a) { return a->released; });
}

bool Destruction::idle() const {
    return detachIdle() && waits_.empty() && (!structural_ || structural_->idle());
}

int Destruction::clearArea(const Vec3& mn, const Vec3& mx) {
    auto inside = [&](const Vec3& p) { return p.x >= mn.x && p.x <= mx.x && p.y >= mn.y && p.y <= mx.y && p.z >= mn.z && p.z <= mx.z; };
    std::vector<uint32_t> ids;
    for (auto& kv : bodies_)
        if (inside(kv.second->toWorld(kv.second->mass.com))) ids.push_back(kv.first);
    for (uint32_t id : ids) destroyBody(id);
    debris_.removeInBox(mn, mx);
    for (auto it = burning_.begin(); it != burning_.end();) {
        int x, y, z;
        unpackVoxel(it->first, x, y, z);
        if (inside(Vec3((x + 0.5f) * VS, (y + 0.5f) * VS, (z + 0.5f) * VS))) it = burning_.erase(it);
        else ++it;
    }
    if (structural_) structural_->forgetArea((int)std::floor(mn.x / VS), (int)std::floor(mn.z / VS), (int)std::floor(mx.x / VS),
                                             (int)std::floor(mx.z / VS));
    return (int)ids.size();
}

void Destruction::flush(int maxFrames) {
    for (int i = 0; i < maxFrames && !idle(); ++i) {
        update(0.0f);
        if (!idle()) jobs_.waitIdle();
    }
}

// ------------------------------------------------------------------ carving --

void Destruction::onWorldCarved(const Vec3& mn, const Vec3& mx) {
    if (onCarveHook) onCarveHook(Vec3(mn.x * VS, mn.y * VS, mn.z * VS), Vec3((mx.x + 1.0f) * VS, (mx.y + 1.0f) * VS, (mx.z + 1.0f) * VS));
    // A carve that touches voxels examined by the current batch invalidates its results.
    if (!batchActive_) return;
    if (mx.x < batchMin_.x || mn.x > batchMax_.x || mx.y < batchMin_.y || mn.y > batchMax_.y || mx.z < batchMin_.z ||
        mn.z > batchMax_.z)
        return;
    if (searchActive_) seeds_.push_back(activeSeed_);
    resetBatch();
}

int Destruction::carveInternal(const Vec3& c, float radius, float power, float glassRadius, float debrisSpeed, bool spawnDebris) {
    if (radius <= 0) return 0;
    float reach = std::max(radius * 1.6f, glassRadius);
    int x0 = (int)std::floor((c.x - reach) / VS), x1 = (int)std::floor((c.x + reach) / VS);
    int y0 = (int)std::floor((c.y - reach) / VS), y1 = (int)std::floor((c.y + reach) / VS);
    int z0 = (int)std::floor((c.z - reach) / VS), z1 = (int)std::floor((c.z + reach) / VS);
    std::vector<Removed> rem;
    const float pw = std::clamp(power, 0.1f, 4.0f);
    for (int y = y0; y <= y1; ++y)
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                uint8_t v = world_.get(x, y, z);
                if (!v) continue;
                float dx = (x + 0.5f) * VS - c.x, dy = (y + 0.5f) * VS - c.y, dz = (z + 0.5f) * VS - c.z;
                float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (d > reach) continue;
                uint8_t mat = mt_.material[v];
                if (mat == MAT_FOUNDATION && pw < 3.0f) continue;
                float h = mt_.hardness[v];
                float noise = 0.86f + 0.28f * hashNoise(x, y, z);
                float matMult = settings_.sicd.enabled ? sicdMatMultiplier(mat) : 1.0f;
                float rm = radius * std::clamp(1.15f - 0.75f * h + 0.22f * (pw - 1.0f), 0.12f, 1.6f) * std::sqrt(std::max(0.1f, matMult)) * noise;
                if (mt_.sound[v] == 2 /*glass*/) rm = std::max(rm, glassRadius * noise);
                else if (mt_.strength[v] < 0.06f) rm *= 1.25f;   // foliage, fabric: shredded further out
                if (d < rm) rem.push_back({x, y, z, v});
            }
    if (rem.empty()) return 0;
    removeVoxels(rem, c, radius, debrisSpeed, spawnDebris);
    onWorldCarved(Vec3((float)x0, (float)y0, (float)z0), Vec3((float)x1, (float)y1, (float)z1));
    return (int)rem.size();
}

void Destruction::removeVoxels(std::vector<Removed>& rem, const Vec3& c, float radius, float debrisSpeed, bool spawnDebris) {
    int rmnx = rem[0].x, rmxx = rem[0].x, rmny = rem[0].y, rmxy = rem[0].y, rmnz = rem[0].z, rmxz = rem[0].z;
    for (const Removed& r : rem) {
        rmnx = std::min(rmnx, r.x); rmxx = std::max(rmxx, r.x);
        rmny = std::min(rmny, r.y); rmxy = std::max(rmxy, r.y);
        rmnz = std::min(rmnz, r.z); rmxz = std::max(rmxz, r.z);
    }
    // Snapshot intact structural baseline BEFORE erasing voxels on a building's first hit
    if (structural_) structural_->ensureBuiltBeforeDamage(rmnx, rmnz, rmxx, rmxz);
    int counts[8] = {};
    Vec3 sum[8];
    for (const Removed& r : rem) {
        world_.set(r.x, r.y, r.z, 0);
        ledger_.worldRemoved[ledgerWhy_]++;
        ledger_.worldRemovedKg[ledgerWhy_] += mt_.density[r.pal] * VS * VS * VS;
        uint8_t s = std::min<uint8_t>(mt_.sound[r.pal], 7);
        counts[s]++;
        sum[s] = sum[s] + Vec3((r.x + 0.5f) * VS, (r.y + 0.5f) * VS, (r.z + 0.5f) * VS);
        if (!burning_.empty()) burning_.erase(packVoxel(r.x, r.y, r.z));
    }
    for (const Removed& r : rem) {
        addSeedsAround(r.x, r.y, r.z);
    }
    if (structural_) structural_->onWorldDamaged(rmnx, rmny, rmnz, rmxx, rmxy, rmxz, false);
    stats_.voxelsRemoved += rem.size();
    // FX per sound class
    for (int s = 0; s < 8; ++s) {
        if (!counts[s]) continue;
        FxEvent e;
        e.type = s == 2 ? FxType::GlassShatter : FxType::Break;
        e.pos = sum[s] / (float)counts[s];
        e.count = counts[s];
        e.material = (uint8_t)s;
        e.size = radius;
        fx_.push_back(e);
    }
    const int debrisEff = settings_.effects.effectiveDebris();
    if (!spawnDebris || debrisEff == 0) return;
    // debris fragments: a fraction of removed voxels, limited by free slots (uses debrisRng_ so physics is bit-identical)
    const DestructionBudget bud = settings_.budget();
    static const float kDebScale[4] = {0.0f, 0.4f, 1.0f, 1.5f};
    int limit = debris_.limit();
    int freeSlots = std::max(0, limit - (int)debris_.items().size()) + limit / 3;
    int want = std::min((int)(rem.size() * bud.debrisSpawnScale * kDebScale[std::clamp(debrisEff, 0, 3)]) + 1, freeSlots);
    if (want <= 0) return;
    float p = std::min(1.0f, (float)want / (float)rem.size());
    for (const Removed& r : rem) {
        if (debrisRng_.f01() > p) continue;
        Vec3 pos((r.x + 0.5f) * VS, (r.y + 0.5f) * VS, (r.z + 0.5f) * VS);
        Vec3 dir = pos - c;
        float d = length(dir);
        dir = d > 1e-3f ? dir / d : debrisRng_.unitSphere();
        float fall = std::max(0.0f, 1.0f - d / std::max(0.5f, radius * 1.8f));
        float speed = debrisSpeed * fall * debrisRng_.range(0.35f, 1.0f);
        bool glass = mt_.sound[r.pal] == 2;
        if (glass) speed *= 1.3f;
        Vec3 v = dir * speed + Vec3(0, debrisRng_.range(1.0f, 4.0f) * fall, 0) + debrisRng_.unitSphere() * (speed * 0.25f);
        float size = glass ? VS * 0.5f : (mt_.debris[r.pal] == 1 && debrisRng_.f01() < 0.12f ? VS * 1.6f : VS);
        spawnDebrisFromVoxel(pos, r.pal, v, size);
    }
}

void Destruction::spawnDebrisFromVoxel(const Vec3& centre, uint8_t pal, const Vec3& vel, float size) {
    if (settings_.effects.effectiveDebris() == 0) return;
    Debris d;
    d.p = centre;
    d.v = vel;
    d.q = Quat::axisAngle(debrisRng_.unitSphere(), debrisRng_.range(0, 6.28f));
    d.w = debrisRng_.unitSphere() * debrisRng_.range(2.0f, 12.0f);
    d.size = size;
    d.palette = pal;
    d.material = mt_.material[pal];
    d.maxLife = debrisRng_.range(7.0f, 13.0f);
    debris_.spawn(d);
}

void Destruction::explode(const Vec3& c, float radius, float power) {
    bool fuelHit = false;
    {
        int ir = (int)std::ceil((radius + 2.5f) / VS);
        int cx0 = (int)std::floor(c.x / VS), cy0 = (int)std::floor(c.y / VS), cz0 = (int)std::floor(c.z / VS);
        for (int dy = -ir; dy <= ir && !fuelHit; dy += 3)
            for (int dz = -ir; dz <= ir && !fuelHit; dz += 3)
                for (int dx = -ir; dx <= ir; dx += 3) {
                    if (isFuelVoxel(world_.get(cx0 + dx, cy0 + dy, cz0 + dz))) { fuelHit = true; break; }
                }
    }
    FxEvent e;
    e.type = FxType::Explosion;
    e.pos = c;
    e.size = radius;
    e.count = (int)(power * 100);
    fx_.push_back(e);
    float glassR = std::min(radius * 2.4f, radius + 8.0f);
    carveInternal(c, radius, power, glassR, 14.0f + 6.0f * radius, true);
    if (settings_.sicd.enabled && settings_.sicd.collateralDamage) applySicdCollateral(c, radius, power);
    // terrain crater when the blast is close to the ground
    float ground = terrain_.height(c.x, c.z);
    if (c.y - ground < radius * 0.9f) {
        float effPow = std::clamp(power, 0.2f, 6.5f);
        float craterR = std::min(32.0f, radius * (0.72f + 0.08f * effPow));
        float craterD = std::min(6.5f, radius * 0.20f * std::min(effPow, 2.4f));
        if (terrain_.crater(c, craterR, craterD)) {
            FxEvent ce;
            ce.type = FxType::Crater;
            ce.pos = Vec3(c.x, ground, c.z);
            ce.size = craterR;
            fx_.push_back(ce);
        }
    }
    blastBodies(c, radius * 3.0f, power);
    debris_.blast(c, radius * 3.0f, 10.0f * power);
    // damage dynamic voxel bodies inside the blast
    std::vector<uint32_t> hit;
    for (auto& kv : bodies_) {
        VoxelBody& b = *kv.second;
        Vec3 com = b.toWorld(b.mass.com);
        float extent = 0.5f * b.grid.vs * (float)std::max(b.grid.sx, std::max(b.grid.sy, b.grid.sz));
        if (length(com - c) < radius + extent) hit.push_back(kv.first);
    }
    for (uint32_t id : hit) damageBody(id, c, radius, power);
    if (fuelHit || rng_.f01() < 0.6f) ignite(c, fuelHit ? std::max(radius * 1.65f, 18.0f) : radius * 1.2f);
    if (fuelHit) queueFuelBlast(c, std::clamp(radius * 1.6f, 13.5f, 16.5f), std::max(2.8f, power * 1.15f), 0.45f + 0.45f * rng_.f01());
}

int Destruction::carve(const Vec3& c, float radius, float power, bool spawnDebris) {
    int removed = carveInternal(c, radius, power, radius * 1.3f, 6.0f + 3.0f * radius, spawnDebris);
    if (settings_.sicd.enabled && settings_.sicd.collateralDamage) applySicdCollateral(c, radius, power);
    if (onExplodeHook) onExplodeHook(c, radius, power);
    return removed;
}

void Destruction::bulletHit(const Vec3& p, const Vec3& dir, float energy) {
    Vec3 inside = p + normalize(dir) * (VS * 0.3f);
    int x = (int)std::floor(inside.x / VS), y = (int)std::floor(inside.y / VS), z = (int)std::floor(inside.z / VS);
    uint8_t v = world_.get(x, y, z);
    FxEvent e;
    e.type = FxType::BulletHit;
    e.pos = p;
    e.dir = -normalize(dir);
    e.palette = v;
    e.material = v ? mt_.sound[v] : 5;
    fx_.push_back(e);
    if (!v) return;
    float h = mt_.hardness[v];
    // how many joules it takes to break one voxel of this material
    float needed = 90.0f + 2800.0f * h * h;  // Teardown-tuned dynamic voxel fragility (safe for static buildings)
    if (energy < needed) return;
    std::vector<Removed> rem;
    if (mt_.sound[v] == 2) {
        // glass: punch out a ragged hole in the pane
        float r = 0.35f + 0.25f * rng_.f01();
        int ri = (int)std::ceil(r / VS);
        for (int dy = -ri; dy <= ri; ++dy)
            for (int dz = -ri; dz <= ri; ++dz)
                for (int dx = -ri; dx <= ri; ++dx) {
                    if ((dx * dx + dy * dy + dz * dz) * VS * VS > r * r) continue;
                    uint8_t g = world_.get(x + dx, y + dy, z + dz);
                    if (g && mt_.sound[g] == 2) rem.push_back({x + dx, y + dy, z + dz, g});
                }
    } else {
        rem.push_back({x, y, z, v});
    }
    removeVoxels(rem, p - normalize(dir) * 0.3f, 0.6f, 5.0f, true);
    onWorldCarved(Vec3((float)x - 3, (float)y - 3, (float)z - 3), Vec3((float)x + 3, (float)y + 3, (float)z + 3));
}

float Destruction::vehicleRam(const Vec3& center, const Vec3& fwd, const Vec3& right,
                              float halfWidth, float height, float momentum, int& outRemoved) {
    outRemoved = 0;
    if (momentum <= 0.1f) return 0.0f;
    const Vec3 f = normalize(fwd);
    const Vec3 r = normalize(right);
    float budget = momentum;
    const float maxBudget = momentum;
    std::vector<Removed> rem;
    rem.reserve(256);

    const int nW = std::clamp((int)std::ceil((halfWidth * 2.0f) / VS), 2, 14);
    const int nH = std::clamp((int)std::ceil(height / VS), 2, 12);
    const int nD = 5; // ~1.25 m slice ahead of bumper/forks so poles & walls snap cleanly
    int minX = 1e9, minY = 1e9, minZ = 1e9, maxX = -1e9, maxY = -1e9, maxZ = -1e9;
    bool hitUnbreakable = false;

    for (int id = 0; id < nD && budget > 0.0f; ++id) {
        const float dOff = (float)id * VS;
        for (int ih = 0; ih < nH; ++ih) {
            const float hOff = (float)ih * VS;
            for (int iw = 0; iw < nW; ++iw) {
                const float wOff = -halfWidth + ((float)iw + 0.5f) * (halfWidth * 2.0f / (float)nW);
                Vec3 wp = center + f * dOff + r * wOff + Vec3(0.0f, hOff, 0.0f);
                int vx = (int)std::floor(wp.x / VS);
                int vy = (int)std::floor(wp.y / VS);
                int vz = (int)std::floor(wp.z / VS);
                uint8_t v = world_.get(vx, vy, vz);
                if (!v) continue;
                if (mt_.material[v] == world::MAT_FOUNDATION) { hitUnbreakable = true; budget = 0.0f; continue; }
                const float h = mt_.hardness[v];
                // Teardown-style tiered demolition: only MAT_FOUNDATION/bedrock is indestructible.
                // Concrete poles & reinforced walls shatter cleanly under heavy momentum instead of wedging the cab.
                if (h >= 0.96f) {
                    hitUnbreakable = true;
                    budget -= 2.0f;
                    continue;
                }
                const float cost = (h < 0.35f) ? (0.015f + 0.04f * h)
                                 : (h < 0.78f) ? (0.070f + 0.18f * h * h)
                                               : (0.28f + 0.16f * h);
                if (budget < cost) continue;
                budget -= cost;
                rem.push_back({vx, vy, vz, v});
                minX = std::min(minX, vx); maxX = std::max(maxX, vx);
                minY = std::min(minY, vy); maxY = std::max(maxY, vy);
                minZ = std::min(minZ, vz); maxZ = std::max(maxZ, vz);
            }
        }
    }

    if (!rem.empty()) {
        outRemoved = (int)rem.size();
        // Zero fire/explosion: throw broken voxel chunks straight forward in the truck's travel direction
        const float debrisSpeed = std::clamp(3.0f + momentum * 0.12f, 3.0f, 12.0f);
        removeVoxels(rem, center - f * 0.7f, std::max(1.2f, halfWidth + 0.8f), debrisSpeed, true);
        // Fire carve hook directly without aborting the running island integrity search so severed poles drop immediately!
        if (onCarveHook) {
            onCarveHook(Vec3((float)(minX - 2) * VS, (float)(minY - 2) * VS, (float)(minZ - 2) * VS),
                        Vec3((float)(maxX + 3) * VS, (float)(maxY + 3) * VS, (float)(maxZ + 3) * VS));
        }
    }
    if (hitUnbreakable && outRemoved == 0) return 0.0f;
    return std::clamp(budget / maxBudget, 0.0f, 0.92f);
}

void Destruction::ignite(const Vec3& c, float radius) {
    int maxBurning = settings_.budget().maxBurning;
    int r = (int)std::ceil(radius / VS);
    int cx = (int)std::floor(c.x / VS), cy = (int)std::floor(c.y / VS), cz = (int)std::floor(c.z / VS);
    int started = 0;
    for (int dy = -r; dy <= r; ++dy)
        for (int dz = -r; dz <= r; ++dz)
            for (int dx = -r; dx <= r; ++dx) {
                if ((int)burning_.size() >= maxBurning) break;
                if ((dx * dx + dy * dy + dz * dz) > r * r) continue;
                uint8_t v = world_.get(cx + dx, cy + dy, cz + dz);
                bool fuel = isFuelVoxel(v);
                bool pipe = isPipeSteelVoxel(v);
                if (!v || (!fuel && !pipe && mt_.flammability[v] < 0.3f)) continue;
                float prob = fuel ? 0.92f : (pipe ? 0.35f : mt_.flammability[v] * 0.6f);
                if (rng_.f01() > prob) continue;
                if ((cy + dy) * VS < terrain_.terrain().seaLevel) continue;
                uint64_t k = packVoxel(cx + dx, cy + dy, cz + dz);
                if (burning_.count(k)) continue;
                burning_[k] = fuel ? (1.0f + 1.2f * rng_.f01()) : (6.0f + 10.0f * rng_.f01());
                ++started;
            }
    if (started) {
        FxEvent e;
        e.type = FxType::FireStart;
        e.pos = c;
        e.count = started;
        fx_.push_back(e);
    }
}

void Destruction::blastBodies(const Vec3& c, float radius, float power) {
    blastTime_ = time_;
    JPH::AABox box(toJ(c - Vec3(radius)), toJ(c + Vec3(radius)));
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> col;
    auto& sys = phys_.system();
    sys.GetBroadPhaseQuery().CollideAABox(box, col, sys.GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                                          sys.GetDefaultLayerFilter(Layers::MOVING));
    auto& bi = phys_.bi();
    for (const JPH::BodyID& id : col.mHits) {
        float invMass = 0;
        JPH::RVec3 com;
        {
            JPH::BodyLockRead lock(sys.GetBodyLockInterface(), id);
            if (!lock.Succeeded()) continue;
            const JPH::Body& b = lock.GetBody();
            if (!b.IsDynamic()) continue;
            invMass = b.GetMotionProperties()->GetInverseMass();
            com = b.GetCenterOfMassPosition();
        }
        Vec3 pc((float)com.GetX(), (float)com.GetY(), (float)com.GetZ());
        Vec3 r = pc - c;
        float d = length(r);
        if (d > radius) continue;
        float f = 1.0f - d / radius;
        Vec3 dir = d > 1e-3f ? r / d : Vec3(0, 1, 0);
        dir = normalize(dir + Vec3(0, 0.35f, 0));
        float mass = invMass > 0 ? 1.0f / invMass : 1e9f;
        float J = power * 2.2e4f * (radius / 3.0f) * (radius / 3.0f) * f;
        float dv = std::min(J / mass, 26.0f * power * f * f);
        Vec3 impulse = dir * (dv * mass);
        Vec3 at = pc + rng_.unitSphere() * 0.4f;
        bi.AddImpulse(id, toJ(impulse), toJR(at));
    }
}

// ------------------------------------------------------- structural search --

void Destruction::addSeedsAround(int x, int y, int z) {
    for (auto& o : kNb) {
        int nx = x + o[0], ny = y + o[1], nz = z + o[2];
        if (world_.get(nx, ny, nz)) seeds_.push_back(packVoxel(nx, ny, nz));
    }
}

double Destruction::budgetDeadline(double ms) const {
    return deterministic_ ? std::numeric_limits<double>::infinity() : nowSeconds() + ms / 1000.0;
}

bool Destruction::isAnchor(int x, int y, int z, uint8_t pal) const {
    if (mt_.material[pal] == MAT_FOUNDATION) return true;
    float ground = terrain_.height((x + 0.5f) * VS, (z + 0.5f) * VS);
    return y * VS <= ground + 0.3f;
}

void Destruction::resetBatch() {
    visited_.reset(1 << 16);
    outcome_.clear();
    for (int b = bucketMin_; b <= bucketMax_ && b < kBucketCount; ++b) buckets_[b].clear();
    bucketMin_ = kBucketCount;
    bucketMax_ = 0;
    bucketCount_ = 0;
    searchActive_ = false;
    searchPhase_ = 0;
    searchList_.clear();
    searchVals_.clear();
    searchBoundary_.clear();
    batchActive_ = false;
    batchMin_ = Vec3(1e9f);
    batchMax_ = Vec3(-1e9f);
}

void Destruction::pushBucket(uint64_t key, int y) {
    int b = std::clamp(y + kBucketOffset, 0, kBucketCount - 1);
    buckets_[b].push_back(key);
    bucketMin_ = std::min(bucketMin_, b);
    bucketMax_ = std::max(bucketMax_, b);
    bucketCount_++;
}

bool Destruction::popBucket(uint64_t& key) {
    if (bucketCount_ == 0) return false;
    while (bucketMin_ < kBucketCount && buckets_[bucketMin_].empty()) ++bucketMin_;
    if (bucketMin_ >= kBucketCount) { bucketCount_ = 0; return false; }
    key = buckets_[bucketMin_].back();
    buckets_[bucketMin_].pop_back();
    bucketCount_--;
    return true;
}

void Destruction::endSearch(uint8_t result) {
    outcome_[searchId_] = result;
    for (int b = std::max(0, bucketMin_); b <= bucketMax_ && b < kBucketCount; ++b) buckets_[b].clear();
    bucketMin_ = kBucketCount;
    bucketMax_ = 0;
    bucketCount_ = 0;
    if (result == 2) finishFloating();
    searchPhase_ = 0;
    if (result == 3) deferredSeeds_.push_back(activeSeed_);
    searchList_.clear();
    searchVals_.clear();
    searchBoundary_.clear();
    searchActive_ = false;
}

bool Destruction::runSearchStep(int& budget) {
    if (!searchActive_) {
        while (!seeds_.empty()) {
            uint64_t k = seeds_.back();
            seeds_.pop_back();
            int x, y, z;
            unpackVoxel(k, x, y, z);
            uint8_t v = world_.get(x, y, z);
            if (!v) continue;
            if (!pendingBoxes_.empty() && inPendingBox(x, y, z)) { deferredSeeds_.push_back(k); continue; }
            if (visited_.find(k)) continue;
            searchId_ = (uint32_t)outcome_.size();
            outcome_.push_back(0);
            activeSeed_ = k;
            uint32_t run = mt_.strength[v] < 0.3f ? 1u : 0u;
            visited_.insert(k, (searchId_ + 1) | (run << kRunShift));
            pushBucket(k, y);
            searchList_.clear();
            searchVals_.clear();
            searchBoundary_.clear();
            searchList_.push_back(k);
            searchVals_.push_back(v);
            sMin_[0] = sMax_[0] = x; sMin_[1] = sMax_[1] = y; sMin_[2] = sMax_[2] = z;
            searchActive_ = true;
            stats_.searches++;
            break;
        }
        if (!searchActive_) return false;
    }
    const uint32_t me = searchId_ + 1;
    uint64_t k;
    while (budget > 0) {
        if (searchPhase_ == 1) {
            if (!absorbStep(budget)) return true;   // continue next slice
            stats_.lastSearchVisited = (int)searchList_.size();
            stats_.endFloating++;
            endSearch(2);
            return true;
        }
        if (!popBucket(k)) {   // exhausted without reaching an anchor: floating -> carry weak attachments
            absorbBegin();
            continue;
        }
        --budget;
        int x, y, z;
        unpackVoxel(k, x, y, z);
        sMin_[0] = std::min(sMin_[0], x); sMax_[0] = std::max(sMax_[0], x);
        sMin_[1] = std::min(sMin_[1], y); sMax_[1] = std::max(sMax_[1], y);
        sMin_[2] = std::min(sMin_[2], z); sMax_[2] = std::max(sMax_[2], z);
        batchMin_ = vmin(batchMin_, Vec3((float)sMin_[0], (float)sMin_[1], (float)sMin_[2]));
        batchMax_ = vmax(batchMax_, Vec3((float)sMax_[0], (float)sMax_[1], (float)sMax_[2]));
        uint8_t v = world_.get(x, y, z);
        stats_.largestSearch = std::max(stats_.largestSearch, (int)searchList_.size());
        if (isAnchor(x, y, z, v)) { stats_.lastSearchVisited = (int)searchList_.size(); stats_.endAnchor++; endSearch(1); return true; }
        if (searchList_.size() > kMaxSearchVoxels) { stats_.endCapped++; endSearch(1); return true; }
        uint32_t* myVal = visited_.find(k);
        uint32_t run = myVal ? (*myVal >> kRunShift) : 0;
        for (auto& o : kNb) {
            int nx = x + o[0], ny = y + o[1], nz = z + o[2];
            uint8_t nv = world_.get(nx, ny, nz);
            if (!nv) {
                // crossing into a region that is not loaded: unknown support, assume supported
                if (((nx >> 8) != (x >> 8) || (nz >> 8) != (z >> 8)) && !world_.regionLoadedAtVoxel(nx, nz)) {
                    stats_.endUnloaded++;
                    endSearch(1);
                    return true;
                }
                continue;
            }
            uint64_t nk = packVoxel(nx, ny, nz);
            if (!pendingBoxes_.empty() && inPendingBox(nx, ny, nz)) { stats_.endDeferred++; endSearch(3); return true; }
            uint32_t nrun = mt_.strength[nv] < 0.3f ? run + 1 : 0;
            uint32_t* vv = visited_.find(nk);
            if (vv) {
                uint32_t other = *vv & kIdMask, orun = *vv >> kRunShift;
                if (orun == 3) {
                    // a boundary mark (weak voxel not carried): claim it if reachable within the limit
                    if (nrun > 2) {
                        if (other != me) { *vv = me | (3u << kRunShift); searchBoundary_.push_back(nk); }
                        continue;
                    }
                    *vv = me | (nrun << kRunShift);
                    searchList_.push_back(nk);
                    searchVals_.push_back(nv);
                    pushBucket(nk, ny);
                    continue;
                }
                if (other != me) {
                    uint8_t oc = outcome_[other - 1];
                    stats_.endJoined++;
                    endSearch(oc == 3 ? 3 : 1);   // connected to an earlier search: supported (or deferred)
                    return true;
                }
                continue;
            }
            if (nrun > 2) {   // weak materials carry load over 2 voxels at most
                visited_.insert(nk, me | (3u << kRunShift));
                searchBoundary_.push_back(nk);
                continue;
            }
            visited_.insert(nk, me | (nrun << kRunShift));
            searchList_.push_back(nk);
            searchVals_.push_back(nv);
            pushBucket(nk, ny);
        }
    }
    return true;
}

// Weak voxels (glass, plaster partitions...) attached only to a floating piece are
// carried away with it; otherwise interior walls would stay behind as static voxels
// interlocked with the falling piece. Time-sliced like the search itself.
void Destruction::absorbBegin() {
    searchPhase_ = 1;
    absorbIdx_ = 0;
    absorbWork_ = 0;
    absorbInComp_ = false;
    absorbSeen_.reset(std::min<size_t>(searchBoundary_.size() * 2 + 64, 1 << 20));
}

bool Destruction::absorbStep(int& budget) {
    const uint32_t me = searchId_ + 1;
    while (budget > 0) {
        if (!absorbInComp_) {
            if (absorbIdx_ >= searchBoundary_.size() || absorbWork_ > 3000000) break;
            uint64_t start = searchBoundary_[absorbIdx_++];
            if (absorbSeen_.find(start)) continue;
            uint32_t* sv = visited_.find(start);
            if (sv && (*sv & kIdMask) == me && (*sv >> kRunShift) != 3) continue;   // reached by the piece after all
            absorbComp_.clear();
            absorbVals_.clear();
            absorbStack_.clear();
            absorbStack_.push_back(start);
            absorbSeen_.insert(start, 1);
            absorbAttached_ = false;
            absorbInComp_ = true;
        }
        while (!absorbStack_.empty() && !absorbAttached_ && budget > 0) {
            uint64_t k = absorbStack_.back();
            absorbStack_.pop_back();
            --budget;
            ++absorbWork_;
            int x, y, z;
            unpackVoxel(k, x, y, z);
            uint8_t v = world_.get(x, y, z);
            if (!v) continue;
            if (mt_.strength[v] >= 0.3f || isAnchor(x, y, z, v) || absorbComp_.size() > 20000) { absorbAttached_ = true; break; }
            absorbComp_.push_back(k);
            absorbVals_.push_back(v);
            for (auto& o : kNb) {
                int nx = x + o[0], ny = y + o[1], nz = z + o[2];
                uint64_t nk = packVoxel(nx, ny, nz);
                if (absorbSeen_.find(nk)) continue;
                uint32_t* nvv = visited_.find(nk);
                if (nvv && (*nvv & kIdMask) == me && (*nvv >> kRunShift) != 3) continue;   // part of the floating piece
                uint8_t nv = world_.get(nx, ny, nz);
                if (!nv) {
                    if (((nx >> 8) != (x >> 8) || (nz >> 8) != (z >> 8)) && !world_.regionLoadedAtVoxel(nx, nz)) absorbAttached_ = true;
                    continue;
                }
                absorbSeen_.insert(nk, 1);
                absorbStack_.push_back(nk);
            }
        }
        if (!absorbAttached_ && !absorbStack_.empty()) return false;   // budget ran out mid-component
        if (!absorbAttached_)
            for (size_t i = 0; i < absorbComp_.size(); ++i) {
                visited_.insert(absorbComp_[i], me) = me;
                searchList_.push_back(absorbComp_[i]);
                searchVals_.push_back(absorbVals_[i]);
            }
        absorbInComp_ = false;
    }
    if (absorbInComp_ || (absorbIdx_ < searchBoundary_.size() && absorbWork_ <= 3000000)) return false;
    // boundary voxels now inside the piece are no longer seeds
    std::vector<uint64_t> keep;
    for (uint64_t k : searchBoundary_) {
        uint32_t* v = visited_.find(k);
        if (!v || (*v & kIdMask) != me || (*v >> kRunShift) == 3) keep.push_back(k);
    }
    searchBoundary_.swap(keep);
    return true;
}

void Destruction::finishFloating() {
    if (searchList_.empty()) return;
    // Instant purge for tiny floating voxel specks (<= 24 voxels): never leave crumbs hanging
    // in mid-air or waiting on body-build jobs/caps — immediately clear & crumble into falling debris.
    if (searchList_.size() <= 24) {
        size_t cleared = world_.clearMany(searchList_);
        stats_.voxelsRemoved += cleared;
        ledger_.purgedSpecks += cleared;
        int spawned = 0;
        for (size_t i = 0; i < searchList_.size() && spawned < 6; i += std::max<size_t>(1, searchList_.size() / 6)) {
            int x, y, z;
            unpackVoxel(searchList_[i], x, y, z);
            Vec3 wp((x + 0.5f) * VS, (y + 0.5f) * VS, (z + 0.5f) * VS);
            spawnDebrisFromVoxel(wp, searchVals_[i],
                                 Vec3((debrisRng_.f01() - 0.5f) * 2.0f, -1.0f, (debrisRng_.f01() - 0.5f) * 2.0f),
                                 VS * 0.9f);
            ++spawned;
        }
        for (uint64_t bk : searchBoundary_) seeds_.push_back(bk);
        searchList_.clear();
        searchVals_.clear();
        searchBoundary_.clear();
        return;
    }
    auto job = std::make_shared<DetachResult>();
    // popped voxels set the bounds; absorbed weak voxels and the last neighbours may lie outside
    int mnx = sMin_[0] - 1, mny = sMin_[1] - 1, mnz = sMin_[2] - 1, mxx = sMax_[0] + 1, mxy = sMax_[1] + 1, mxz = sMax_[2] + 1;
    for (uint64_t k : searchList_) {
        int x, y, z;
        unpackVoxel(k, x, y, z);
        if (x < mnx || x > mxx || y < mny || y > mxy || z < mnz || z > mxz) {
            mnx = std::min(mnx, x); mny = std::min(mny, y); mnz = std::min(mnz, z);
            mxx = std::max(mxx, x); mxy = std::max(mxy, y); mxz = std::max(mxz, z);
        }
    }
    job->job = nextDetachJob_++;
    job->keys.swap(searchList_);
    job->vals.swap(searchVals_);
    job->boundary.swap(searchBoundary_);
    job->ox = mnx; job->oy = mny; job->oz = mnz;
    pendingBoxes_.push_back({mnx, mny, mnz, mxx, mxy, mxz, job->job});
    for (int cy = floorDiv(mny, CH); cy <= floorDiv(mxy, CH); ++cy)
        for (int cz = floorDiv(mnz, CH); cz <= floorDiv(mxz, CH); ++cz)
            for (int cx = floorDiv(mnx, CH); cx <= floorDiv(mxx, CH); ++cx)
                if (VoxelChunk* c = world_.chunk(cx, cy, cz)) job->chunkVersions.push_back({chunkKey(cx, cy, cz), c->version});
    int sx = mxx - mnx + 1, sy = mxy - mny + 1, sz = mxz - mnz + 1;
    BuildParams bp = buildParams();
    MaterialTables* mt = &mt_;
    auto alive = alive_;
    auto counter = detachInFlight_;
    SafeQueue<std::unique_ptr<DetachResult>>* q = &detachDone_;
    counter->fetch_add(1);
    jobs_.submit([job, sx, sy, sz, bp, mt, alive, counter, q] {
        if (*alive) {
            VoxelGrid g;
            g.vs = VS;
            g.resize(sx, sy, sz);
            for (size_t i = 0; i < job->keys.size(); ++i) {
                int x, y, z;
                unpackVoxel(job->keys[i], x, y, z);
                g.ref(x - job->ox, y - job->oy, z - job->oz) = job->vals[i];
            }
            buildPieces(g, *mt, bp, job->pieces);
            if (*alive) q->push(std::make_unique<DetachResult>(std::move(*job)));
        }
        counter->fetch_sub(1);
    });
}

void Destruction::processStructure() {
    for (size_t i = 0; i < retrySeeds_.size();) {   // pieces that could not be converted to bodies earlier are examined again
        if (time_ >= retrySeeds_[i].at) {
            for (uint64_t k : retrySeeds_[i].keys) deferredSeeds_.push_back(k);
            retrySeeds_[i] = std::move(retrySeeds_.back());
            retrySeeds_.pop_back();
        } else ++i;
    }
    if (seeds_.empty() && !searchActive_) {
        if (!deferredSeeds_.empty() && pendingBoxes_.empty()) {
            seeds_.swap(deferredSeeds_);
            deferredSeeds_.clear();
            resetBatch();
        } else {
            return;
        }
    }
    if (!batchActive_) { resetBatch(); batchActive_ = true; }
    double t0 = nowSeconds();
    // voxel budget per frame, and a time budget so slow CPUs keep their frame rate
    // (a big collapse is then detected over a few frames instead of in one).
    static const float kMs[4] = {3.0f, 5.0f, 8.0f, 12.0f};
    const double deadline = budgetDeadline(kMs[std::clamp(settings_.video.destructionQuality, 0, 3)]);
    int total = settings_.budget().searchVoxels;
    while (total > 0) {
        int slice = std::min(total, 8192);
        int before = slice;
        if (!runSearchStep(slice)) break;
        total -= before - slice;
        if (before == slice) total -= 1;   // a search start that consumed nothing still counts
        if (nowSeconds() > deadline) break;
    }
    stats_.searchMsThisFrame = (float)((nowSeconds() - t0) * 1000.0);
    if (seeds_.empty() && !searchActive_) batchActive_ = false;
}

// ------------------------------------------------------------ integration --

void Destruction::addWait(uint32_t bodyId, int mnx, int mny, int mnz, int mxx, int mxy, int mxz, bool removeWhenReady) {
    ColliderWait w;
    w.bodyId = bodyId;
    w.timeLeft = 1.5f;   // safety net: release promptly; stale chunk colliders are cleared on timeout
    w.removeWhenReady = removeWhenReady;
    for (int cy = floorDiv(mny, CH); cy <= floorDiv(mxy, CH); ++cy)
        for (int cz = floorDiv(mnz, CH); cz <= floorDiv(mxz, CH); ++cz)
            for (int cx = floorDiv(mnx, CH); cx <= floorDiv(mxx, CH); ++cx) {
                VoxelChunk* c = world_.chunk(cx, cy, cz);
                if (c) w.chunks.push_back({chunkKey(cx, cy, cz), c->version});
            }
    waits_.push_back(std::move(w));
}

void Destruction::processWaits(float dt) {
    auto& bi = phys_.bi();
    for (size_t i = 0; i < waits_.size();) {
        ColliderWait& w = waits_[i];
        w.timeLeft -= dt;
        bool ready = w.timeLeft <= 0;
        if (!ready) {
            ready = true;
            for (auto& ck : w.chunks) {
                int cx, cy, cz;
                unpackVoxel(ck.first, cx, cy, cz);
                if (!world_.chunk(cx, cy, cz)) continue;
                if (phys_.colliderVersion(ck.first) < ck.second) { ready = false; break; }
            }
        }
        if (!ready) { ++i; continue; }
        if (!w.removeWhenReady && w.timeLeft <= 0) {
            for (auto& ck : w.chunks) {
                if (phys_.colliderVersion(ck.first) < ck.second) {
                    phys_.removeChunk(ck.first);
                    crushPriorityChunks_.insert(ck.first);
                }
            }
        }
        VoxelBody* b = body(w.bodyId);
        if (b) {
            if (w.removeWhenReady) {
                destroyBody(w.bodyId);
            } else {
                bi.SetMotionType(b->body, JPH::EMotionType::Dynamic, JPH::EActivation::Activate);
                bi.SetLinearAndAngularVelocity(b->body, toJ(w.vel), toJ(w.angVel));
                if (w.hinge && !b->hinge) {
                    JPH::HingeConstraintSettings hs;
                    hs.mSpace = JPH::EConstraintSpace::WorldSpace;
                    hs.mPoint1 = hs.mPoint2 = toJR(w.hingePivot);
                    hs.mHingeAxis1 = hs.mHingeAxis2 = toJ(w.hingeAxis);
                    Vec3 nrm = normalize(cross(w.hingeAxis, Vec3(0, 1, 0)));
                    hs.mNormalAxis1 = hs.mNormalAxis2 = toJ(nrm);
                    {
                        JPH::BodyLockWrite lk(phys_.system().GetBodyLockInterface(), b->body);
                        if (lk.Succeeded()) {
                            b->hinge = hs.Create(JPH::Body::sFixedToWorld, lk.GetBody());
                            lk.GetBody().SetAllowSleeping(false);   // it must not doze off balanced on the hinge
                        }
                    }
                    if (b->hinge) {
                        phys_.system().AddConstraint(b->hinge);
                        // the crushed columns tear once it leans 16..24 degrees
                        b->hingeReleaseDeg = 16.0f + 8.0f * (float)((b->id * 2654435761u) >> 8 & 0xFFFF) / 65535.0f;   // deterministic: physics must not depend on FX
                        b->hingeTime = 0.0f;
                        stats_.hingesMade++;
                    }
                }
                phys_.wakeInBox(b->pos - Vec3(1.0f), b->pos + Vec3(b->grid.vs * (float)std::max(b->grid.sx, std::max(b->grid.sy, b->grid.sz)) + 1.0f));
            }
        }
        waits_[i] = std::move(waits_.back());
        waits_.pop_back();
    }
}

void Destruction::integrateDetach() {
    std::unique_ptr<DetachResult> r;
    int n = 0;
    while (n < 4 && detachDone_.pop(r)) {
        ++n;
        // unchanged chunks mean unchanged voxels; only verify voxel by voxel if something was edited
        bool changed = false;
        for (auto& cv : r->chunkVersions) {
            int cx, cy, cz;
            unpackVoxel(cv.first, cx, cy, cz);
            VoxelChunk* c = world_.chunk(cx, cy, cz);
            if (!c || c->version != cv.second) { changed = true; break; }
        }
        bool intact = true;
        if (changed)
            for (size_t i = 0; i < r->keys.size(); ++i) {
                int x, y, z;
                unpackVoxel(r->keys[i], x, y, z);
                if (world_.get(x, y, z) != r->vals[i]) { intact = false; break; }
            }
        for (size_t i = 0; i < pendingBoxes_.size(); ++i)
            if (pendingBoxes_[i].job == r->job) { pendingBoxes_.erase(pendingBoxes_.begin() + (long)i); break; }
        double tI0 = nowSeconds();
        if (!intact) {
            // the area changed while the piece was being built: re-check what is left
            deferredSeeds_.push_back(r->keys.front());
            for (size_t i = 0; i < r->keys.size(); i += 64) deferredSeeds_.push_back(r->keys[i]);
            continue;
        }

        // ---- transactional hand-over ---------------------------------------------------------------------------
        // The voxels of this job are still in the world. Every piece first becomes a body (or, when it is below the
        // body threshold, a handful of debris particles). Only then are the voxels of the pieces that were converted
        // removed from the world; a piece that could not be converted stays where it is and is retried later, so no
        // geometry can disappear between "no longer in the world" and "not yet a body". (The old order - clear, then
        // create, and drop the piece when the body limit was reached - turned whole buildings into 48 cubes.)
        enum class Fate : uint8_t { Deferred, Body, Particles };
        const size_t np = r->pieces.size();
        std::vector<Fate> fate(np, Fate::Deferred);
        std::vector<uint32_t> ids(np, 0);
        const Vec3 origin(r->ox * VS, r->oy * VS, r->oz * VS);
        const int softCap = settings_.budget().maxBodies;
        const int hardCap = softCap * 3 + 128;   // beyond this only pieces too small to matter are given up (as particles, booked)
        float jobMass = 0.0f;
        for (const BuiltPiece& piece : r->pieces) jobMass += piece.mass.mass;
        for (size_t pi = 0; pi < np; ++pi) {
            BuiltPiece& piece = r->pieces[pi];
            const Vec3 pieceOrigin = origin + Vec3((float)piece.ox, (float)piece.oy, (float)piece.oz) * VS;
            const bool small = piece.mass.voxels < 600;
            bool toParticles = piece.debrisOnly && small;
            if (!toParticles && !piece.debrisOnly && (int)bodies_.size() >= hardCap && small) toParticles = true;
            if (toParticles) {
                ledger_.toParticles += piece.mass.voxels;
                int spawned = 0;
                const int step = (piece.mass.voxels > 512) ? 2 : 1;
                for (int y = 0; y < piece.grid.sy && spawned < 48; y += step)
                    for (int z = 0; z < piece.grid.sz && spawned < 48; z += step)
                        for (int x = 0; x < piece.grid.sx && spawned < 48; x += step) {
                            uint8_t v = piece.grid.at(x, y, z);
                            if (!v) continue;
                            Vec3 pp = pieceOrigin + Vec3(x + 0.5f, y + 0.5f, z + 0.5f) * VS;
                            spawnDebrisFromVoxel(pp, v, debrisRng_.unitSphere() * 0.6f, VS);
                            ++spawned;
                        }
                fate[pi] = Fate::Particles;
                continue;
            }
            if (piece.debrisOnly || !piece.shape) {   // a large piece no collision shape could be built for: keep it, try again later
                logf("destruction: a piece of %u voxels (%.0f t) has no collision shape - kept in the world and retried", piece.mass.voxels, piece.mass.mass / 1000.0f);
                ledger_.deferred += piece.mass.voxels;
                continue;
            }
            if (testDiscardOversized && (int)bodies_.size() >= softCap) {   // TEST HOOK: the pre-fix rule (never active in the game)
                ledger_.lostPieceBodyLimit += piece.mass.voxels;
                ledger_.massLostKg += piece.mass.mass;
                int spawned = 0;
                for (int y = 0; y < piece.grid.sy && spawned < 48; y += 8)
                    for (int z = 0; z < piece.grid.sz && spawned < 48; z += 8)
                        for (int x = 0; x < piece.grid.sx && spawned < 48; x += 8) {
                            uint8_t v = piece.grid.at(x, y, z);
                            if (!v) continue;
                            spawnDebrisFromVoxel(pieceOrigin + Vec3(x + 0.5f, y + 0.5f, z + 0.5f) * VS, v, debrisRng_.unitSphere() * 0.6f, VS * 4.0f);
                            ++spawned;
                        }
                fate[pi] = Fate::Particles;
                continue;
            }
            // A piece that matters is never dropped for the body limit: the limit is soft (updateBodies bakes sleeping
            // rubble back into the world and turns small loose bodies into particles to get back under it).
            if ((int)bodies_.size() >= softCap && !loggedBodyPressure_) {
                loggedBodyPressure_ = true;
                logf("destruction: %zu bodies (soft limit %d): large pieces are still admitted, the excess is baked / merged over the next frames", bodies_.size(), softCap);
            }
            uint32_t id = createBody(piece, pieceOrigin, Quat(), Vec3(), Vec3(), 0, true);
            if (!id) {
                logf("destruction: could not create a body for a piece of %u voxels (%.0f t) - kept in the world and retried", piece.mass.voxels, piece.mass.mass / 1000.0f);
                ledger_.deferred += piece.mass.voxels;
                continue;
            }
            ids[pi] = id;
            fate[pi] = Fate::Body;
            ledger_.toBodies += piece.mass.voxels;
            ledger_.massToBodiesKg += piece.mass.mass;
            ledger_.pieceLargest = std::max<uint64_t>(ledger_.pieceLargest, piece.mass.voxels);
        }

        // remove from the world exactly the voxels of the pieces that were converted
        std::vector<uint64_t> clearKeys;
        {
            size_t total = 0;
            for (size_t pi = 0; pi < np; ++pi) if (fate[pi] != Fate::Deferred) total += r->pieces[pi].mass.voxels;
            clearKeys.reserve(total);
            for (size_t pi = 0; pi < np; ++pi) {
                if (fate[pi] == Fate::Deferred) continue;
                const BuiltPiece& piece = r->pieces[pi];
                // (a piece that became a body handed its grid over to it)
                const VoxelGrid& g = fate[pi] == Fate::Body ? bodies_[ids[pi]]->grid : piece.grid;
                for (int y = 0; y < g.sy; ++y)
                    for (int z = 0; z < g.sz; ++z)
                        for (int x = 0; x < g.sx; ++x)
                            if (g.at(x, y, z)) clearKeys.push_back(packVoxel(r->ox + piece.ox + x, r->oy + piece.oy + y, r->oz + piece.oz + z));
            }
        }
        if (!burning_.empty())
            for (uint64_t k : clearKeys) burning_.erase(k);
        world_.clearMany(clearKeys);
        double tI1 = nowSeconds();
        for (size_t pi = 0; pi < np; ++pi)
            if (fate[pi] == Fate::Deferred && !r->pieces[pi].grid.v.empty()) {
                // retry in a few seconds (not every frame: it would fail the same way)
                const BuiltPiece& piece = r->pieces[pi];
                std::vector<uint64_t> seeds;
                for (int y = 0; y < piece.grid.sy && seeds.size() < 64; y += 4)
                    for (int z = 0; z < piece.grid.sz && seeds.size() < 64; z += 4)
                        for (int x = 0; x < piece.grid.sx && seeds.size() < 64; x += 4)
                            if (piece.grid.at(x, y, z)) seeds.push_back(packVoxel(r->ox + piece.ox + x, r->oy + piece.oy + y, r->oz + piece.oz + z));
                if (seeds.empty()) {
                    for (int y = 0; y < piece.grid.sy && seeds.empty(); ++y)
                        for (int z = 0; z < piece.grid.sz && seeds.empty(); ++z)
                            for (int x = 0; x < piece.grid.sx && seeds.empty(); ++x)
                                if (piece.grid.at(x, y, z)) seeds.push_back(packVoxel(r->ox + piece.ox + x, r->oy + piece.oy + y, r->oz + piece.oz + z));
                }
                retrySeeds_.push_back({time_ + 3.0f, std::move(seeds)});
            }
        for (uint64_t k : r->boundary) seeds_.push_back(k);
        Vec3 mn((float)r->ox, (float)r->oy, (float)r->oz);
        Vec3 mx = mn;
        for (const BuiltPiece& piece : r->pieces)
            mx = vmax(mx, mn + Vec3((float)(piece.ox + piece.grid.sx), (float)(piece.oy + piece.grid.sy), (float)(piece.oz + piece.grid.sz)));
        onWorldCarved(mn - Vec3(1), mx + Vec3(1));

        for (size_t pi = 0; pi < np; ++pi) {
            if (fate[pi] != Fate::Body) continue;
            BuiltPiece& piece = r->pieces[pi];
            const uint32_t id = ids[pi];
            Vec3 pieceOrigin = origin + Vec3((float)piece.ox, (float)piece.oy, (float)piece.oz) * VS;
            const uint32_t pieceVoxels = piece.mass.voxels;
            const float pieceMass = piece.mass.mass;
            const Vec3 pieceCom = piece.mass.com;
            const uint8_t pieceDom = piece.mass.dominantPalette;
            const VoxelGrid& bg = bodies_[id]->grid;   // (the grid itself now belongs to the body)
            const int pgx = bg.sx, pgy = bg.sy, pgz = bg.sz;
            if (pieceVoxels > 50000)
                logf("detached piece at sim time %.2f s: %u voxels, %.0f t, %zu boxes; verify %.1f ms, clear %.1f ms, body %.1f ms",
                     time_, pieceVoxels, pieceMass / 1000.0f, bodies_.count(id) ? bodies_[id]->boxes.size() : (size_t)0, (tI1 - tI0) * 1000.0, 0.0, (nowSeconds() - tI1) * 1000.0);
            stats_.piecesSpawned++;
            // wait (kinematic) for the static colliders of the chunks this piece came from
            int px = r->ox + piece.ox, py = r->oy + piece.oy, pz = r->oz + piece.oz;
            addWait(id, px, py, pz, px + pgx - 1, py + pgy - 1, pz + pgz - 1, false);
            if (!waits_.empty() && length(r->initVel) > 1e-3f) waits_.back().vel = r->initVel;
            if (r->topple && !waits_.empty()) {
                Vec3 td = r->toppleDir;
                td.y = 0.0f;
                float tl = length(td);
                if (tl > 1e-3f) td = td / tl;
                else td = Vec3(1, 0, 0);
                // tipping about the horizontal axis perpendicular to toppleDir (positive turns it towards td)
                Vec3 axis = cross(Vec3(0, 1, 0), td);
                if (r->hasPivot && pieceMass > 0.3f * jobMass) {
                    // the block turns about the edge of its remaining supports: gravity does the work,
                    // a small nudge only decides the side (the centre of mass is already past the edge)
                    ColliderWait& w = waits_.back();
                    w.hinge = true;
                    w.hingePivot = r->pivot;
                    w.hingeAxis = axis;
                    w.angVel = axis * 0.04f;
                    w.vel = cross(w.angVel, pieceOrigin + pieceCom - r->pivot);
                } else {
                    waits_.back().angVel = axis * 0.42f;
                    waits_.back().vel = td * 0.85f + Vec3(0, -0.35f, 0);
                }
                if (VoxelBody* nb = body(id)) {
                    nb->fracture = StructuralManager::buildBodyFractureGraph(nb->grid, mt_, nb->mass, true, td);
                }
            }
            if (pieceVoxels > 400) {
                FxEvent e;
                e.type = FxType::Collapse;
                e.pos = pieceOrigin + pieceCom;
                e.size = std::cbrt(pieceMass);
                e.count = (int)pieceVoxels;
                // the energy the fall will release: m g h of its centre over the ground below it
                Vec3 cw = pieceOrigin + pieceCom;
                e.mass = pieceMass;
                e.energy = pieceMass * 9.81f * std::max(1.0f, cw.y - terrain_.height(cw.x, cw.z));
                e.palette = pieceDom;
                e.material = mt_.sound[pieceDom];
                fx_.push_back(e);
            }
        }
    }
}

void Destruction::integrateBodyJobs() {
    std::unique_ptr<BodyJobResult> r;
    auto& bi = phys_.bi();
    int n = 0;
    while (n < 8 && bodyDone_.pop(r)) {
        ++n;
        VoxelBody* b = body(r->bodyId);
        if (!b) continue;
        // the grid changed after the snapshot was taken (an edit that did not ask for a rebuild of its own): the pieces would
        // bring back voxels that are already booked as gone, or lose ones added since - build again from the grid as it is
        const size_t curVoxels = b->grid.count();
        if (b->dirtyAgain || curVoxels != r->snapVoxels) {
            if (!b->dirtyAgain) stats_.staleRebuilds++;
            b->dirtyAgain = false;
            b->rebuildPending = false;
            scheduleBodyRebuild(*b);
            continue;
        }
        {
            size_t inPieces = 0;
            for (const BuiltPiece& piece : r->pieces) inPieces += piece.grid.count();
            if (inPieces != curVoxels) {
                // the piece builder dropped (or duplicated) voxels: book it so the books show it
                if (inPieces < curVoxels) ledger_.lostRebuild += curVoxels - inPieces;
                stats_.rebuildMismatch += (int64_t)curVoxels - (int64_t)inPieces;
            }
        }
        JPH::RVec3 jp;
        JPH::Quat jq;
        bi.GetPositionAndRotation(b->body, jp, jq);
        Vec3 pos((float)jp.GetX(), (float)jp.GetY(), (float)jp.GetZ());
        Quat rot = fromJ(jq);
        Vec3 v = fromJ(bi.GetLinearVelocity(b->body));
        Vec3 w = fromJ(bi.GetAngularVelocity(b->body));
        Vec3 oldCom = pos + rot.rotate(b->mass.com);
        float vs = b->grid.vs;
        uint8_t tag = b->tag;
        bool kinematic = bi.GetMotionType(b->body) == JPH::EMotionType::Kinematic;
        uint32_t oldId = b->id;
        segBeforeReplace(oldId);
        destroyBody(oldId);
        std::vector<std::pair<uint32_t, Vec3>> replaced;
        // a body still waiting for colliders keeps waiting through its replacement pieces
        for (BuiltPiece& piece : r->pieces) {
            Vec3 origin = pos + rot.rotate(Vec3((float)piece.ox, (float)piece.oy, (float)piece.oz) * vs);
            Vec3 com = origin + rot.rotate(piece.mass.com);
            Vec3 pv = v + cross(w, com - oldCom);
            if (piece.debrisOnly) {
                ledger_.bodyFragmentsToParticles += piece.mass.voxels;
                for (int y = 0; y < piece.grid.sy; ++y)
                    for (int z = 0; z < piece.grid.sz; ++z)
                        for (int x = 0; x < piece.grid.sx; ++x) {
                            uint8_t pal = piece.grid.at(x, y, z);
                            if (!pal) continue;
                            Vec3 p = origin + rot.rotate(Vec3(x + 0.5f, y + 0.5f, z + 0.5f) * vs);
                            spawnDebrisFromVoxel(p, pal, pv + debrisRng_.unitSphere() * 1.5f, vs);
                        }
                continue;
            }
            uint32_t id = createBody(piece, origin, rot, pv, w, tag, kinematic);
            if (id) replaced.push_back({id, Vec3((float)piece.ox, (float)piece.oy, (float)piece.oz) * vs});
            else ledger_.lostRebuild += piece.mass.voxels;
            if (id && kinematic) {
                for (size_t wi = 0, wn = waits_.size(); wi < wn; ++wi)
                    if (waits_[wi].bodyId == oldId) {
                        ColliderWait copy = waits_[wi];
                        copy.bodyId = id;
                        waits_.push_back(std::move(copy));
                        break;
                    }
            }
        }
        segAfterReplace(oldId, pos, rot, replaced);
    }
}

uint32_t Destruction::createBody(BuiltPiece& piece, const Vec3& origin, const Quat& rot, const Vec3& vel, const Vec3& angVel,
                                 uint8_t tag, bool kinematic) {
    if (!piece.shape) return 0;
    auto vb = std::make_unique<VoxelBody>();
    vb->id = nextBodyId_++;
    if (nextBodyId_ == 0) nextBodyId_ = 1;
    JPH::ObjectLayer layer = piece.mass.voxels < 64 ? Layers::DEBRIS : Layers::MOVING;
    JPH::BodyCreationSettings s(piece.shape.GetPtr(), toJR(origin), toJ(rot),
                                kinematic ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic, layer);
    s.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
    s.mMassPropertiesOverride.mMass = std::max(0.5f, piece.mass.mass);
    const float* I = piece.mass.inertia;
    float minI = std::max(1e-3f, piece.mass.mass * 0.001f);
    s.mMassPropertiesOverride.mInertia = JPH::Mat44(JPH::Vec4(std::max(I[0], minI), I[3], I[6], 0),
                                                    JPH::Vec4(I[1], std::max(I[4], minI), I[7], 0),
                                                    JPH::Vec4(I[2], I[5], std::max(I[8], minI), 0), JPH::Vec4(0, 0, 0, 1));
    s.mMotionQuality = JPH::EMotionQuality::LinearCast;
    s.mFriction = 0.75f;
    s.mRestitution = 0.06f;
    s.mLinearDamping = 0.05f;
    s.mAngularDamping = 0.2f;
    s.mLinearVelocity = toJ(kinematic ? Vec3() : vel);
    s.mAngularVelocity = toJ(kinematic ? Vec3() : angVel);
    s.mUserData = makeUserData(BodyTag::VoxelBody, vb->id);
    s.mAllowSleeping = true;
    JPH::BodyID id = phys_.bi().CreateAndAddBody(s, JPH::EActivation::Activate);
    if (id.IsInvalid()) {
        logf("destruction: Jolt body limit reached");
        return 0;
    }
    vb->body = id;
    vb->grid = std::move(piece.grid);
    vb->mass = piece.mass;
    vb->mesh = std::move(piece.mesh);
    vb->boxes = piece.boxes;
    vb->pos = vb->prevPos = origin;
    vb->rot = vb->prevRot = vb->spawnRot = rot;
    vb->vel = vel;
    vb->tag = tag;
    if (tag == 0 && vb->mass.voxels >= 256) {
        vb->fracture = StructuralManager::buildBodyFractureGraph(vb->grid, mt_, vb->mass, false, Vec3());
    }
    uint32_t bid = vb->id;
    if (vox3d_ && tag == 0 && vb->mass.voxels >= 256) {
        vox3d_->registerBody(*vb, mt_, settings_.video.destructionQuality);
    }
    bodies_[bid] = std::move(vb);
    return bid;
}

void Destruction::releaseHinge(VoxelBody& b) {
    if (!b.hinge) return;
    phys_.system().RemoveConstraint(b.hinge);
    b.hinge = nullptr;
    {
        JPH::BodyLockWrite lk(phys_.system().GetBodyLockInterface(), b.body);
        if (lk.Succeeded()) lk.GetBody().SetAllowSleeping(true);
    }
    stats_.hingesReleased++;
    phys_.bi().ActivateBody(b.body);
}

void Destruction::destroyBody(uint32_t id) {
    segOnGone(id);
    if (vox3d_) vox3d_->unregisterBody(id);
    auto it = bodies_.find(id);
    if (it == bodies_.end()) return;
    releaseHinge(*it->second);
    phys_.bi().RemoveBody(it->second->body);
    phys_.bi().DestroyBody(it->second->body);
    bodies_.erase(it);
    removedBodies_.push_back(id);
}

VoxelBody* Destruction::body(uint32_t id) {
    auto it = bodies_.find(id);
    return it == bodies_.end() ? nullptr : it->second.get();
}

VoxelBody* Destruction::bodyFromUserData(uint64_t ud) {
    if (tagOf(ud) != BodyTag::VoxelBody) return nullptr;
    return body((uint32_t)idOf(ud));
}

uint32_t Destruction::spawnBody(const VoxelGrid& grid, const Vec3& origin, const Quat& rot, const Vec3& vel, const Vec3& angVel,
                                uint8_t tag) {
    BuildParams bp = buildParams();
    bp.splitComponents = false;
    bp.minBodyVoxels = 1;
    std::vector<BuiltPiece> pieces;
    buildPieces(grid, mt_, bp, pieces);
    if (pieces.empty()) return 0;
    BuiltPiece& p = pieces[0];
    Vec3 o = origin + rot.rotate(Vec3((float)p.ox, (float)p.oy, (float)p.oz) * grid.vs);
    return createBody(p, o, rot, vel, angVel, tag, false);
}

int Destruction::damageBody(uint32_t id, const Vec3& wp, float radius, float power) {
    VoxelBody* b = body(id);
    if (!b) return 0;
    Vec3 lc = b->toLocalVoxel(wp);
    float rv = radius / b->grid.vs;
    int x0 = std::max(0, (int)std::floor(lc.x - rv * 1.3f)), x1 = std::min(b->grid.sx - 1, (int)std::ceil(lc.x + rv * 1.3f));
    int y0 = std::max(0, (int)std::floor(lc.y - rv * 1.3f)), y1 = std::min(b->grid.sy - 1, (int)std::ceil(lc.y + rv * 1.3f));
    int z0 = std::max(0, (int)std::floor(lc.z - rv * 1.3f)), z1 = std::min(b->grid.sz - 1, (int)std::ceil(lc.z + rv * 1.3f));
    if (x0 > x1 || y0 > y1 || z0 > z1) return 0;
    const float pw = std::clamp(power, 0.1f, 4.0f);
    int removed = 0;
    Vec3 bodyVel = fromJ(phys_.bi().GetLinearVelocity(b->body));
    int counts[8] = {};
    const DestructionBudget bud = settings_.budget();
    for (int y = y0; y <= y1; ++y)
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                uint8_t& v = b->grid.ref(x, y, z);
                if (!v) continue;
                float d = length(Vec3(x + 0.5f, y + 0.5f, z + 0.5f) - lc);
                float h = mt_.hardness[v];
                if (mt_.material[v] == MAT_FOUNDATION && pw < 3.0f) h = 1.4f;
                float rm = rv * std::clamp(1.15f - 0.75f * h + 0.22f * (pw - 1.0f), 0.1f, 1.6f) * (0.86f + 0.28f * hashNoise(x, y, z));
                if (mt_.sound[v] == 2) rm = std::max(rm, rv * 1.6f);
                if (d >= rm) continue;
                Vec3 p = b->toWorld(Vec3(x + 0.5f, y + 0.5f, z + 0.5f) * b->grid.vs);
                if (settings_.effects.effectiveDebris() > 0 && debrisRng_.f01() < bud.debrisSpawnScale) {
                    Vec3 dir = normalize(p - wp);
                    spawnDebrisFromVoxel(p, v, bodyVel + dir * debrisRng_.range(2.0f, 9.0f) * pw, b->grid.vs);
                }
                counts[std::min<uint8_t>(mt_.sound[v], 7)]++;
                ledger_.bodyDamaged++;
                ledger_.bodyRemovedKg += mt_.density[v] * b->grid.vs * b->grid.vs * b->grid.vs;
                v = 0;
                ++removed;
            }
    if (!removed) return 0;
    for (int s = 0; s < 8; ++s)
        if (counts[s]) {
            FxEvent e;
            e.type = s == 2 ? FxType::GlassShatter : FxType::Break;
            e.pos = wp;
            e.count = counts[s];
            e.material = (uint8_t)s;
            e.size = radius;
            fx_.push_back(e);
        }
    stats_.voxelsRemoved += removed;
    scheduleBodyRebuild(*b);
    return removed;
}


void Destruction::scorchBody(uint32_t id, const Vec3& wp, float radius) {
    VoxelBody* b = body(id);
    if (!b) return;
    uint8_t charPal = 1;
    float bestLum = 1e9f;
    for (int i = 1; i < 256; ++i) {
        if (mt_.color[i] == 0 || mt_.material[i] == MAT_FOUNDATION || mt_.sound[i] == 2) continue;
        float r = (float)(mt_.color[i] & 0xFFu);
        float g = (float)((mt_.color[i] >> 8) & 0xFFu);
        float bl = (float)((mt_.color[i] >> 16) & 0xFFu);
        float lum = 0.299f * r + 0.587f * g + 0.114f * bl;
        if (lum < bestLum) { bestLum = lum; charPal = (uint8_t)i; }
    }
    Vec3 lc = b->toLocalVoxel(wp);
    float rv = radius / b->grid.vs;
    int x0 = std::max(0, (int)std::floor(lc.x - rv * 1.35f)), x1 = std::min(b->grid.sx - 1, (int)std::ceil(lc.x + rv * 1.35f));
    int y0 = std::max(0, (int)std::floor(lc.y - rv * 1.35f)), y1 = std::min(b->grid.sy - 1, (int)std::ceil(lc.y + rv * 1.35f));
    int z0 = std::max(0, (int)std::floor(lc.z - rv * 1.35f)), z1 = std::min(b->grid.sz - 1, (int)std::ceil(lc.z + rv * 1.35f));
    if (x0 > x1 || y0 > y1 || z0 > z1) return;
    bool changed = false;
    for (int y = y0; y <= y1; ++y)
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                uint8_t& v = b->grid.ref(x, y, z);
                if (!v) continue;
                float d = length(Vec3(x + 0.5f, y + 0.5f, z + 0.5f) - lc);
                float rm = rv * (0.85f + 0.45f * hashNoise(x, y, z));
                if (d < rm) {
                    v = charPal;
                    changed = true;
                }
            }
    if (changed) scheduleBodyRebuild(*b);
}

void Destruction::scheduleBodyRebuild(VoxelBody& b) {
    releaseHinge(b);   // its shape is about to change: the hinge would hold a stale lever
    if (b.rebuildPending) { b.dirtyAgain = true; return; }
    b.rebuildPending = true;
    auto grid = std::make_shared<VoxelGrid>(b.grid);
    BuildParams bp = buildParams();
    MaterialTables* mt = &mt_;
    auto alive = alive_;
    auto counter = bodyInFlight_;
    SafeQueue<std::unique_ptr<BodyJobResult>>* q = &bodyDone_;
    uint32_t id = b.id;
    counter->fetch_add(1);
    jobs_.submit([grid, bp, mt, alive, counter, q, id] {
        if (*alive) {
            auto r = std::make_unique<BodyJobResult>();
            r->bodyId = id;
            r->snapVoxels = grid->count();
            buildPieces(*grid, *mt, bp, r->pieces);
            if (*alive) q->push(std::move(r));
        }
        counter->fetch_sub(1);
    });
}

int Destruction::energyBudgetCrush(VoxelBody& mover, const Vec3& contactPt, const Vec3& intoStatic,
                                   float approachSpeed, bool resting, int& frameVoxelBudget, double frameDeadline) {
    if (frameVoxelBudget <= 0 || nowSeconds() > frameDeadline) return 0;
    const double m = std::max(1.0, (double)strikeMass(mover));
    const bool heavy = (m >= 50000.0);  // >= 50 tonnes: no 3 m cap, continuous frame-by-frame crushing
    Vec3 n = intoStatic;
    float nl = length(n);
    if (nl < 1e-4f) n = Vec3(0, -1, 0);
    else n = n / nl;

    // Pre-contact velocity (mover.vel was captured before physics_->step() ran)
    Vec3 vPre = mover.vel;
    float vNPre = std::max(approachSpeed, dot(vPre, n));
    if (vNPre < 0.0f) vNPre = 0.0f;

    // Available kinetic energy along normal + gravitational potential work for heavy masses
    double kinJ = 0.5 * m * (double)vNPre * (double)vNPre;
    // several contacts of one body in one frame share its kinetic energy (and gravity's work)
    const bool sameFrame = mover.crushFrame == crushFrame_;
    if (sameFrame) kinJ = std::max(0.0, kinJ - mover.crushSpentJ);
    else { mover.crushFrame = crushFrame_; mover.crushSpentJ = 0.0; }
    double gravJ = (heavy && !sameFrame) ? (m * 9.81 * (resting ? 0.55 : std::max(0.35, (double)vNPre * 0.06))) : 0.0;
    double availJ = kinJ + gravJ;
    if (availJ < 2500.0) return 0;

    // Compute world-space search bounds of static voxels to crush
    int x0, y0, z0, x1, y1, z1;
    if (heavy) {
        // World AABB of the heavy mover (no 3 m cap!) clipped to the contact slab along `n`
        Vec3 bMin(1e9f, 1e9f, 1e9f), bMax(-1e9f, -1e9f, -1e9f);
        float ex = mover.grid.sx * mover.grid.vs;
        float ey = mover.grid.sy * mover.grid.vs;
        float ez = mover.grid.sz * mover.grid.vs;
        for (int cx = 0; cx < 2; ++cx)
            for (int cy = 0; cy < 2; ++cy)
                for (int cz = 0; cz < 2; ++cz) {
                    Vec3 wp = mover.toWorld(Vec3(cx ? ex : 0.0f, cy ? ey : 0.0f, cz ? ez : 0.0f));
                    bMin = vmin(bMin, wp);
                    bMax = vmax(bMax, wp);
                }
        float pad = 0.6f;
        Vec3 cMin = bMin - Vec3(pad, pad, pad);
        Vec3 cMax = bMax + Vec3(pad, pad, pad);
        if (n.y < -0.5f) {
            float ahead = std::clamp(1.50f + vNPre * 0.14f, 1.50f, 3.50f);
            cMax.y = std::min(cMax.y, bMin.y + 1.25f);
            cMin.y = bMin.y - ahead;
        }
        x0 = (int)std::floor(cMin.x / VS); x1 = (int)std::floor(cMax.x / VS);
        y0 = (int)std::floor(cMin.y / VS); y1 = (int)std::floor(cMax.y / VS);
        z0 = (int)std::floor(cMin.z / VS); z1 = (int)std::floor(cMax.z / VS);
        int maxSpan = 128;
        if (x1 - x0 > maxSpan) { int mid = (int)std::floor(contactPt.x / VS); x0 = mid - maxSpan / 2; x1 = mid + maxSpan / 2; }
        if (z1 - z0 > maxSpan) { int mid = (int)std::floor(contactPt.z / VS); z0 = mid - maxSpan / 2; z1 = mid + maxSpan / 2; }
        if (y1 - y0 > 24) { y1 = y0 + 24; }
    } else {
        float r = std::clamp(0.011f * std::cbrt((float)availJ), 0.35f, 3.0f);
        x0 = (int)std::floor((contactPt.x - r) / VS); x1 = (int)std::floor((contactPt.x + r) / VS);
        y0 = (int)std::floor((contactPt.y - r) / VS); y1 = (int)std::floor((contactPt.y + r) / VS);
        z0 = (int)std::floor((contactPt.z - r) / VS); z1 = (int)std::floor((contactPt.z + r) / VS);
    }

    struct Cand { int x, y, z; uint8_t pal; float depth; float energyJ; };
    std::vector<Cand> cands;
    cands.reserve(std::min(frameVoxelBudget * 2, 12000));
    const float kVoxVol = VS * VS * VS;
    const float lightR2 = heavy ? 1e9f : std::pow(std::clamp(0.011f * std::cbrt((float)availJ), 0.35f, 3.0f), 2.0f);

    const int yStep = (n.y < 0.0f) ? -1 : 1;
    const int yStart = (yStep < 0) ? y1 : y0;
    const int yStop = (yStep < 0) ? (y0 - 1) : (y1 + 1);
    for (int y = yStart; y != yStop; y += yStep) {
        if (nowSeconds() > frameDeadline) break;
        for (int z = z0; z <= z1; ++z) {
            for (int x = x0; x <= x1; ++x) {
                uint8_t v = world_.get(x, y, z);
                if (!v) continue;
                uint8_t mat = mt_.material[v];
                if (mat == MAT_FOUNDATION) continue;  // keep ground foundations intact (prevents tunnelling)
                if (!pendingBoxes_.empty() && inPendingBox(x, y, z)) continue;   // already leaving as a piece
                Vec3 vp((x + 0.5f) * VS, (y + 0.5f) * VS, (z + 0.5f) * VS);
                if (!heavy) {
                    Vec3 dp = vp - contactPt;
                    if (dot(dp, dp) > lightR2) continue;
                }
                float eM3 = materialCrushEnergyPerM3(mat);
                if (eM3 <= 0.0f) eM3 = 1.0e5f;
                float depth = dot(vp - contactPt, n);
                cands.push_back({x, y, z, v, depth, eM3 * kVoxVol});
                if ((int)cands.size() >= frameVoxelBudget * 3) break;
            }
            if ((int)cands.size() >= frameVoxelBudget * 3) break;
        }
        if ((int)cands.size() >= frameVoxelBudget * 3) break;
    }
    if (cands.empty()) {
        // If static voxels in the contact slab were already crushed on a prior frame and
        // the static chunk collider is waiting 1-2 frames for async rebuild, do not let
        // the stale collider stop a heavy falling body dead.
        if (heavy && vNPre > 0.5f) {
            auto& bi = phys_.bi();
            bi.SetLinearVelocity(mover.body, toJ(vPre));
            bi.ActivateBody(mover.body);
        }
        return 0;
    }

    // Order from contact surface inward (smallest signed depth along `n` first)
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.depth < b.depth; });

    std::vector<Removed> rem;
    rem.reserve(std::min((int)cands.size(), frameVoxelBudget));
    double spentJ = 0.0;
    int mnx = INT32_MAX, mny = INT32_MAX, mnz = INT32_MAX;
    int mxx = INT32_MIN, mxy = INT32_MIN, mxz = INT32_MIN;

    for (const Cand& c : cands) {
        if ((int)rem.size() >= frameVoxelBudget) break;
        // nothing is crushed for free: a nudge too weak to break a single voxel breaks none (rubble
        // jostling in a pile must not keep chipping the floor under it, re-meshing and waking the pile)
        if (spentJ + (double)c.energyJ > availJ) break;
        spentJ += (double)c.energyJ;
        rem.push_back({c.x, c.y, c.z, c.pal});
        mnx = std::min(mnx, c.x); mxx = std::max(mxx, c.x);
        mny = std::min(mny, c.y); mxy = std::max(mxy, c.y);
        mnz = std::min(mnz, c.z); mxz = std::max(mxz, c.z);
    }
    if (rem.empty()) return 0;

    frameVoxelBudget -= (int)rem.size();
    { WhyScope w(*this, VoxelLedger::Crush); removeVoxels(rem, contactPt, heavy ? 4.0f : 1.5f, 2.5f + vNPre * 0.25f, true); }
    onWorldCarved(Vec3((float)mnx - 1, (float)mny - 1, (float)mnz - 1),
                  Vec3((float)mxx + 1, (float)mxy + 1, (float)mxz + 1));
    for (int cy = floorDiv(mny - 1, CH); cy <= floorDiv(mxy + 1, CH); ++cy)
        for (int cz = floorDiv(mnz - 1, CH); cz <= floorDiv(mxz + 1, CH); ++cz)
            for (int cx = floorDiv(mnx - 1, CH); cx <= floorDiv(mxx + 1, CH); ++cx)
                crushPriorityChunks_.insert(chunkKey(cx, cy, cz));

    // Update energy accounting stats
    stats_.crushEnergyBudgetJ += availJ;
    stats_.crushEnergySpentJ += spentJ;
    stats_.crushVoxelsRemoved += rem.size();
    stats_.crushVolumeM3 += (double)rem.size() * (double)kVoxVol;

    // Energy balance of the crush: what crushing absorbed comes out of the mover's kinetic energy
    // (gravity's work as it sinks into the cleared space is the physics engine's: it keeps falling
    // where the floor under it is weak - a progressive crush-down - and is arrested where it is not).
    mover.crushSpentJ += spentJ;
    double remKinJ = std::max(0.0, kinJ - spentJ);
    float vNAfter = (float)std::sqrt(2.0 * remKinJ / m);
    Vec3 vTan = vPre - n * dot(vPre, n);
    Vec3 vNew = vTan * 0.92f + n * vNAfter;
    auto& bi = phys_.bi();
    if (vNAfter > 0.35f) {
        bi.SetLinearVelocity(mover.body, toJ(vNew));
        bi.ActivateBody(mover.body);
    } else {
        bi.SetLinearVelocity(mover.body, toJ(vTan * 0.45f));
    }
    return (int)rem.size();
}

// ----------------------------------------------------------------- impacts --

void Destruction::startCrushFront(uint32_t building, const VoxelBody& mover, float yFront) {
    for (const CrushFront& f : fronts_)
        if (f.building == building) return;
    Vec3 mn(1e9f), mx(-1e9f);
    for (int cx = 0; cx < 2; ++cx)
        for (int cy = 0; cy < 2; ++cy)
            for (int cz = 0; cz < 2; ++cz) {
                Vec3 c = mover.toWorld(Vec3(cx ? mover.grid.sx * mover.grid.vs : 0.0f, cy ? mover.grid.sy * mover.grid.vs : 0.0f,
                                            cz ? mover.grid.sz * mover.grid.vs : 0.0f));
                mn = vmin(mn, c);
                mx = vmax(mx, c);
            }
    CrushFront f;
    f.building = building;
    f.yFront = yFront;
    f.x0 = mn.x; f.x1 = mx.x; f.z0 = mn.z; f.z1 = mx.z;
    f.timeout = 8.0f;
    fronts_.push_back(f);
    stats_.crushFronts++;
}

void Destruction::scheduleSweep(int x0, int y0, int z0, int x1, int y1, int z1, float delay) {
    for (Sweep& sw : sweeps_)
        if (!(x1 < sw.x0 || x0 > sw.x1 || z1 < sw.z0 || z0 > sw.z1)) {   // overlapping: one sweep, later
            sw.x0 = std::min(sw.x0, x0); sw.y0 = std::min(sw.y0, y0); sw.z0 = std::min(sw.z0, z0);
            sw.x1 = std::max(sw.x1, x1); sw.y1 = std::max(sw.y1, y1); sw.z1 = std::max(sw.z1, z1);
            sw.cy = sw.y0; sw.cz = sw.z0;
            sw.delay = std::max(sw.delay, delay);
            sw.deferred = 0.0f;
            return;
        }
    sweeps_.push_back({x0, y0, z0, x1, y1, z1, y0, z0, delay, 0.0f});
}

void Destruction::runSweeps(float dt) {
    if (sweeps_.empty()) return;
    Sweep& sw = sweeps_.front();
    // wait while the site is still busy: anything still moving there restarts the wait
    sw.delay -= dt;
    if (sw.delay > 0.0f) return;
    if (sw.cy == sw.y0 && sw.cz == sw.z0 && sw.deferred < 15.0f) {   // (but not for ever)
        bool busy = !fronts_.empty();
        for (const auto& kv : bodies_)
            if (!busy && kv.second->active && kv.second->tag == 0 && length(kv.second->vel) > 1.0f) {
                Vec3 c = kv.second->toWorld(kv.second->mass.com);
                busy = c.x > sw.x0 * VS && c.x < sw.x1 * VS && c.z > sw.z0 * VS && c.z < sw.z1 * VS;
            }
        if (busy) { sw.delay = 1.0f; sw.deferred += 1.0f; return; }
    }
    // a slice of rows per frame (about a hundred thousand cells)
    int budget = 100000;
    const int w = sw.x1 - sw.x0 + 1;
    while (budget > 0 && sw.cy <= sw.y1) {
        const int y = sw.cy, z = sw.cz;
        for (int x = sw.x0; x <= sw.x1; ++x) {
            if (!world_.get(x, y, z)) continue;
            // exposed voxels only (one of its six neighbours empty): a buried one shares its piece
            if (world_.get(x + 1, y, z) && world_.get(x - 1, y, z) && world_.get(x, y + 1, z) && world_.get(x, y - 1, z) &&
                world_.get(x, y, z + 1) && world_.get(x, y, z - 1))
                continue;
            seeds_.push_back(packVoxel(x, y, z));
        }
        budget -= w;
        if (++sw.cz > sw.z1) { sw.cz = sw.z0; ++sw.cy; }
    }
    if (sw.cy > sw.y1) {
        stats_.sweepsDone++;
        sweeps_.erase(sweeps_.begin());
    }
}

void Destruction::startCrushFrontAtDrop(const StructuralFailRequest& req) {
    if (!structural_) return;
    const BuildingStructure* bs = structural_->getGraph(req.buildingId);
    if (!bs) return;
    for (const CrushFront& f : fronts_)
        if (f.building == req.buildingId) return;
    // the block lands on the highest floor still standing under the cut
    const float cut = req.minV[1] * VS;
    float top = -1e9f;
    for (const StructElement& el : bs->elements)
        if ((el.kind == ElemKind::Slab || el.kind == ElemKind::Roof) && el.state != ElemState::Failed && el.centerW.y < cut - 0.3f)
            top = std::max(top, el.maxV[1] * VS);
    if (top < -1e8f) return;
    // What is left of the failed storey's columns (stubs, a bent steel core) carried the block a moment
    // ago and has just been judged unable to: it buckles under it - rubble - and the block falls the
    // full storey onto the floor below.
    {
        std::vector<Removed> rem;
        int y0 = (int)std::floor(top / VS), y1 = req.minV[1];
        int mnx = INT32_MAX, mny = INT32_MAX, mnz = INT32_MAX, mxx = INT32_MIN, mxy = INT32_MIN, mxz = INT32_MIN;
        for (int y = y0; y < y1; ++y)
            for (int z = req.minV[2]; z < req.maxV[2]; ++z)
                for (int x = req.minV[0]; x < req.maxV[0]; ++x) {
                    uint8_t v = world_.get(x, y, z);
                    if (!v || mt_.material[v] == MAT_FOUNDATION || (!pendingBoxes_.empty() && inPendingBox(x, y, z))) continue;
                    rem.push_back({x, y, z, v});
                    mnx = std::min(mnx, x); mxx = std::max(mxx, x);
                    mny = std::min(mny, y); mxy = std::max(mxy, y);
                    mnz = std::min(mnz, z); mxz = std::max(mxz, z);
                }
        if (!rem.empty()) {
            { WhyScope w(*this, VoxelLedger::Crush); removeVoxels(rem, req.centerW, 4.0f, 1.5f, true); }
            onWorldCarved(Vec3((float)mnx - 1, (float)mny - 1, (float)mnz - 1), Vec3((float)mxx + 1, (float)mxy + 1, (float)mxz + 1));
        }
    }
    CrushFront f;
    f.building = req.buildingId;
    f.yFront = top;
    f.x0 = req.minV[0] * VS; f.x1 = req.maxV[0] * VS;
    f.z0 = req.minV[2] * VS; f.z1 = req.maxV[2] * VS;
    f.timeout = 10.0f;
    fronts_.push_back(f);
    stats_.crushFronts++;
}

void Destruction::updateCrushFronts(float dt) {
    if (fronts_.empty() || !structural_) return;
    auto& bi = phys_.bi();
    for (size_t fi = 0; fi < fronts_.size();) {
        CrushFront& f = fronts_[fi];
        f.timeout -= dt;
        // the mass coming down: the pieces over the footprint that are still above the front
        double m = 0, p = 0;
        float bottom = 1e9f;
        std::vector<VoxelBody*> movers;
        std::vector<float> lows;
        for (auto& kv : bodies_) {
            VoxelBody& b = *kv.second;
            if (b.tag != 0) continue;
            Vec3 c = b.toWorld(b.mass.com);
            if (c.x < f.x0 - 2 || c.x > f.x1 + 2 || c.z < f.z0 - 2 || c.z > f.z1 + 2 || c.y < f.yFront - 0.5f) continue;
            float lo = 1e9f;
            for (int cx = 0; cx < 2; ++cx)
                for (int cy = 0; cy < 2; ++cy)
                    for (int cz = 0; cz < 2; ++cz)
                        lo = std::min(lo, b.toWorld(Vec3(cx ? b.grid.sx * b.grid.vs : 0.0f, cy ? b.grid.sy * b.grid.vs : 0.0f,
                                                         cz ? b.grid.sz * b.grid.vs : 0.0f)).y);
            if (lo > f.yFront + 14.0f) continue;
            movers.push_back(&b);
            lows.push_back(lo);
        }
        // led by the heaviest of them (rubble already lying on the floor is not what comes down on it)
        {
            const VoxelBody* lead = nullptr;
            float leadLo = 0;
            for (size_t k = 0; k < movers.size(); ++k)
                if (!lead || movers[k]->mass.mass > lead->mass.mass) { lead = movers[k]; leadLo = lows[k]; }
            std::vector<VoxelBody*> kept;
            for (size_t k = 0; k < movers.size(); ++k) {
                if (lead && lows[k] < leadLo - 1.0f) continue;
                kept.push_back(movers[k]);
                m += movers[k]->mass.mass;
                p += movers[k]->mass.mass * std::max(0.0f, -movers[k]->vel.y);
            }
            movers.swap(kept);
            if (lead) bottom = leadLo;
        }
        const BuildingStructure* bs = structural_->getGraph(f.building);
        bool done = f.timeout <= 0 || !bs || (m < 5.0e5 && f.timeout < 7.0f);
        // it has come onto the floor when it gets there - or when it is stopped just above it, on the
        // stubs of the columns or the rubble lying there
        const double vNow = m > 0 ? p / m : 0.0;
        const bool arrived = bottom <= f.yFront + 1.0f || (bottom <= f.yFront + 2.5f && f.vIn > 2.0f && vNow < 0.5 * f.vIn);
        if (!done && m >= 5.0e5 && !arrived) f.vIn = (float)vNow;   // still coming down onto it
        if (!done && m >= 5.0e5 && arrived) {
            // it has reached the floor: the storey under it, down to the next slab
            float yNext = -1e9f, yNextBottom = 0;
            for (const StructElement& el : bs->elements) {
                if (el.kind != ElemKind::Slab && el.kind != ElemKind::Roof) continue;
                if (el.centerW.y > f.yFront - 1.5f || el.centerW.y < f.yFront - 6.5f) continue;
                if (el.centerW.x < f.x0 || el.centerW.x > f.x1 || el.centerW.z < f.z0 || el.centerW.z > f.z1) continue;
                if (el.centerW.y > yNext) { yNext = el.centerW.y; yNextBottom = el.minV[1] * VS; }
            }
            if (yNext < -1e8f || yNextBottom <= terrain_.height(0.5f * (f.x0 + f.x1), 0.5f * (f.z0 + f.z1)) + 0.5f) {
                done = true;   // down to the ground
            } else {
                // what the storey can absorb: its slabs punching out, its columns' plastic hinges (about
                // a tenth of their length worked through to failure as they buckle)
                double cap = 0, storeyKg = 0;
                for (const StructElement& el : bs->elements) {
                    if (el.state == ElemState::Failed) continue;
                    if (el.centerW.x < f.x0 || el.centerW.x > f.x1 || el.centerW.z < f.z0 || el.centerW.z > f.z1) continue;
                    if (el.centerW.y < yNextBottom - 0.1f || el.centerW.y > f.yFront) continue;
                    if (el.kind == ElemKind::Slab || el.kind == ElemKind::Roof) cap += el.punchingCapJ;
                    else if (el.kind == ElemKind::Column || el.kind == ElemKind::Wall)
                        cap += 0.1 * el.crossAreaM2 * (el.maxV[1] - el.minV[1]) * VS * materialCrushEnergyPerM3(el.dominantMat);
                    storeyKg += el.deadLoadN / 9.81f;
                }
                // (as it came onto the floor: the contact solver may already have stopped it)
                const double v = std::max((double)f.vIn, p / m);
                const double ein = 0.5 * m * v * v;
                logf("crush-down: building %u floor %.1f -> %.1f: %.0f t at %.1f m/s (%.0f MJ) against %.0f MJ (%zu pieces, storey %.0f t)", f.building,
                     f.yFront, yNextBottom, m / 1000, v, ein / 1e6, cap / 1e6, movers.size(), storeyKg / 1000);
                if (ein <= cap) {
                    stats_.crushArrests++;
                    done = true;   // arrested: the storey holds what is left
                } else {
                    // the storey gives way ahead of the mass: to rubble, with dust bursting from its floors
                    std::vector<Removed> rem;
                    int x0 = (int)std::floor(f.x0 / VS), x1 = (int)std::floor(f.x1 / VS);
                    int z0 = (int)std::floor(f.z0 / VS), z1 = (int)std::floor(f.z1 / VS);
                    int y0 = (int)std::floor(yNextBottom / VS), y1 = (int)std::floor(f.yFront / VS) + 1;
                    int mnx = INT32_MAX, mny = INT32_MAX, mnz = INT32_MAX, mxx = INT32_MIN, mxy = INT32_MIN, mxz = INT32_MIN;
                    for (int y = y0; y < y1; ++y)
                        for (int z = z0; z <= z1; ++z)
                            for (int x = x0; x <= x1; ++x) {
                                uint8_t vv = world_.get(x, y, z);
                                if (!vv || mt_.material[vv] == MAT_FOUNDATION || (!pendingBoxes_.empty() && inPendingBox(x, y, z))) continue;
                                rem.push_back({x, y, z, vv});
                                mnx = std::min(mnx, x); mxx = std::max(mxx, x);
                                mny = std::min(mny, y); mxy = std::max(mxy, y);
                                mnz = std::min(mnz, z); mxz = std::max(mxz, z);
                            }
                    const double v1 = std::sqrt(std::max(0.0, v * v - 2.0 * cap / m));
                    const double vOut = m * v1 / (m + storeyKg);
                    if (!rem.empty()) {
                        Vec3 ctr(0.5f * (f.x0 + f.x1), 0.5f * (yNextBottom + f.yFront), 0.5f * (f.z0 + f.z1));
                        { WhyScope w(*this, VoxelLedger::Crush); removeVoxels(rem, ctr, 0.5f * std::max(f.x1 - f.x0, f.z1 - f.z0), (float)vOut * 0.3f + 3.0f, true); }
                        onWorldCarved(Vec3((float)mnx - 1, (float)mny - 1, (float)mnz - 1), Vec3((float)mxx + 1, (float)mxy + 1, (float)mxz + 1));
                        // dust squibs out of every side of the floor
                        const float ds = std::clamp(0.8f * std::cbrt((float)cap / 1.0e5f), 2.0f, 9.0f);
                        for (int k = 0; k < 8; ++k) {
                            FxEvent e;
                            e.type = FxType::Dust;
                            float u = (k + 0.5f) / 8.0f;
                            e.pos = (k & 1) ? Vec3(f.x0 + (f.x1 - f.x0) * u, ctr.y, (k & 2) ? f.z0 : f.z1)
                                            : Vec3((k & 2) ? f.x0 : f.x1, ctr.y, f.z0 + (f.z1 - f.z0) * u);
                            e.size = ds;
                            fx_.push_back(e);
                        }
                    }
                    for (VoxelBody* b : movers) {
                        Vec3 nv(b->vel.x, -(float)vOut, b->vel.z);
                        bi.SetLinearVelocity(b->body, toJ(nv));
                        bi.ActivateBody(b->body);
                        b->vel = nv;
                    }
                    stats_.crushStoreys++;
                    stats_.pancakeTransfers++;
                    stats_.pancakeMomentumIn += m * v;
                    stats_.pancakeMomentumOut += (m + storeyKg) * vOut;
                    f.yFront = yNextBottom;
                    f.timeout = 8.0f;
                    f.vIn = (float)vOut;
                }
            }
        }
        if (done) {
            fronts_[fi] = fronts_.back();
            fronts_.pop_back();
            continue;
        }
        ++fi;
    }
}

// Pancake: a falling mass punching a floor slab out of its columns. Momentum is conserved through
// the (inelastic) blow and the energy the slab's connections absorb is taken from the mass.
bool Destruction::tryPancake(VoxelBody& mover, const Vec3& point, float approachSpeed, bool& crushedThrough) {
    bool punched = false;
    // every real blow on a building's members wears them down, whether or not it goes through (secondary impacts)
    if (structural_ && settings_.gameplay.structuralRealism > 0 && strikeMass(mover) >= 150.0f && approachSpeed > 1.5f)
        structural_->applyImpactDamage(point, 0.5f * strikeMass(mover) * approachSpeed * approachSpeed, 0.8f);
    if (structural_ && settings_.gameplay.structuralRealism > 0 &&
        strikeMass(mover) >= 800.0f && (mover.vel.y < -1.5f || approachSpeed > 2.5f)) {
        int sMin[3], sMax[3];
        uint32_t bldId = 0;
        float fallSpd = std::max(approachSpeed, std::fabs(mover.vel.y));
        float slabKg = 0.0f, absorbedJ = 0.0f;
        if (structural_->evaluateSlabImpact(point, strikeMass(mover), fallSpd, sMin, sMax, bldId, &slabKg, &absorbedJ)) {
            // Impulse transfer: punching the slab out absorbs its capacity from the falling
            // mass, then the two move on together (an inelastic collision conserves momentum),
            // so each floor taken slows the fall a little and adds its mass to the next blow.
            auto& bi = phys_.bi();
            Vec3 vNow = fromJ(bi.GetLinearVelocity(mover.body));
            const double m = std::max(1.0, (double)strikeMass(mover)), ms = std::max(0.0f, slabKg);
            // (its centre of mass's speed as it came in - the contact solver has already stopped
            // it against the slab; a contact point's own speed includes any spin, and taking
            // that for the whole mass would pump energy in)
            const double vIn = std::max(0.0, (double)std::max(-mover.vel.y, -vNow.y));
            const double v1 = std::sqrt(std::max(0.0, vIn * vIn - 2.0 * (double)absorbedJ / m));
            const double vOut = m * v1 / (m + ms);
            Vec3 vNew(vNow.x, -(float)vOut, vNow.z);
            if (vIn > 0.1) {
                bi.SetLinearVelocity(mover.body, toJ(vNew));
                bi.ActivateBody(mover.body);
                stats_.pancakeTransfers++;
                stats_.pancakeMomentumIn += m * vIn;
                stats_.pancakeMomentumOut += (m + ms) * vOut;
            }
            StructuralFailRequest freq;
            freq.buildingId = bldId;
            for (int k = 0; k < 3; ++k) { freq.minV[k] = sMin[k]; freq.maxV[k] = sMax[k]; }
            freq.centerW = point;
            freq.topple = false;
            freq.silent = false;
            freq.initVel = vNew;   // the slab rides down with the mass that broke it
            if (m >= 2.0e6) startCrushFront(bldId, mover, sMin[1] * VS);
            if (m >= 5.0 * ms) {
                // under a far heavier mass the slab does not leave as a raft to land on: it
                // is smashed into the debris that rides down with it (and the mass keeps
                // falling onto the next floor, which is what makes the collapse progress)
                std::vector<Removed> rem;
                int mnx = INT32_MAX, mny = INT32_MAX, mnz = INT32_MAX, mxx = INT32_MIN, mxy = INT32_MIN, mxz = INT32_MIN;
                for (int y = sMin[1]; y < sMax[1]; ++y)
                    for (int z = sMin[2]; z < sMax[2]; ++z)
                        for (int x = sMin[0]; x < sMax[0]; ++x) {
                            uint8_t v = world_.get(x, y, z);
                            if (!v || mt_.material[v] == MAT_FOUNDATION || (!pendingBoxes_.empty() && inPendingBox(x, y, z))) continue;
                            rem.push_back({x, y, z, v});
                            mnx = std::min(mnx, x); mxx = std::max(mxx, x);
                            mny = std::min(mny, y); mxy = std::max(mxy, y);
                            mnz = std::min(mnz, z); mxz = std::max(mxz, z);
                        }
                if (!rem.empty()) {
                    // (crushed by the blow: it counts with the energy-budget crushing)
                    stats_.crushVoxelsRemoved += rem.size();
                    stats_.crushVolumeM3 += (double)rem.size() * (double)(VS * VS * VS);
                    stats_.crushEnergySpentJ += absorbedJ;
                    stats_.crushEnergyBudgetJ += 0.5 * m * vIn * vIn;
                    { WhyScope w(*this, VoxelLedger::Crush); removeVoxels(rem, point, 2.0f, (float)vOut * 0.5f, true); }
                    onWorldCarved(Vec3((float)mnx - 1, (float)mny - 1, (float)mnz - 1), Vec3((float)mxx + 1, (float)mxy + 1, (float)mxz + 1));
                    FxEvent de;
                    de.type = FxType::Dust;
                    de.pos = point;
                    de.size = std::clamp(0.6f * std::cbrt(absorbedJ / 1.0e5f), 1.5f, 8.0f);
                    fx_.push_back(de);
                }
            } else {
                // the punching cone under the blow is ground to rubble; the rest of the bay leaves
                // in one piece and rides down with the mass that broke it
                std::vector<Removed> cone;
                const float rc = std::clamp(0.012f * std::cbrt((float)absorbedJ), 0.75f, 2.0f);
                for (int y = sMin[1]; y < sMax[1]; ++y)
                    for (int z = (int)std::floor((point.z - rc) / VS); z <= (int)std::floor((point.z + rc) / VS); ++z)
                        for (int x = (int)std::floor((point.x - rc) / VS); x <= (int)std::floor((point.x + rc) / VS); ++x) {
                            float dx = (x + 0.5f) * VS - point.x, dz = (z + 0.5f) * VS - point.z;
                            if (dx * dx + dz * dz > rc * rc) continue;
                            uint8_t v = world_.get(x, y, z);
                            if (!v || mt_.material[v] == MAT_FOUNDATION || (!pendingBoxes_.empty() && inPendingBox(x, y, z))) continue;
                            cone.push_back({x, y, z, v});
                        }
                if (!cone.empty()) {
                    stats_.crushVoxelsRemoved += cone.size();
                    stats_.crushVolumeM3 += (double)cone.size() * (double)(VS * VS * VS);
                    { WhyScope w(*this, VoxelLedger::Crush); removeVoxels(cone, point, rc, (float)vOut * 0.5f, true); }
                    onWorldCarved(Vec3(point.x / VS - rc / VS - 1, (float)sMin[1] - 1, point.z / VS - rc / VS - 1),
                                  Vec3(point.x / VS + rc / VS + 1, (float)sMax[1] + 1, point.z / VS + rc / VS + 1));
                }
                detachRegionFromStructural(freq);
            }
            punched = true;
            if (mover.mass.mass >= 50000.0f) crushedThrough = true;
        }
    }
    return punched;
}

void Destruction::processContacts() {
    ++crushFrame_;
    if (contacts_.empty()) return;
    int handled = 0, crushed = 0;
    std::vector<Removed> crush;
    // Per-frame energy-budget crushing work cap & time slice scaled by Destruction Quality
    static const int kCrushVoxCap[4] = {2500, 5000, 10000, 20000};
    static const double kCrushMsCap[4] = {1.2, 2.5, 4.0, 6.0};
    const int dq = std::clamp(settings_.video.destructionQuality, 0, 3);
    int frameCrushBudget = kCrushVoxCap[dq];
    double crushDeadline = budgetDeadline(kCrushMsCap[dq]);
    // weight is shared between the resting contacts of each body
    std::unordered_map<uint32_t, int> restCount;
    for (const ContactEvent& e : contacts_)
        if (e.resting) restCount[(e.massA <= 0 ? e.b : e.a).GetIndexAndSequenceNumber()]++;
    for (const ContactEvent& e : contacts_) {
        if (e.resting) {
            // weight crushing: weak static voxels under heavy bodies give way
            if (crushed >= 12 || crush.size() > 2500) continue;
            bool aStatic = e.massA <= 0;
            BodyTag st = aStatic ? tagOf(e.udA) : tagOf(e.udB);
            if (st != BodyTag::StaticChunk) continue;
            // load one contact patch of each material carries before it is crushed:
            // glass/plaster ~2 t, wood/brick ~300 t, concrete ~1500 t, reinforced concrete/steel ~4000 t
            auto capacity = [](float strength) {
                return strength < 0.3f ? 2000.0f : strength < 0.5f ? 300000.0f : strength < 0.8f ? 1500000.0f : 4000000.0f;
            };
            const float patchKg = (aStatic ? e.massB : e.massA) /
                                  (float)std::max(1, restCount[(aStatic ? e.b : e.a).GetIndexAndSequenceNumber()]);
            // Heavy resting bodies (>= 50 t) keep crushing down - but only where their weight on the
            // contact patch is more than what is under it can carry (a tower top on a house). Rubble at
            // rest on a sound floor stays put: its weight reaches the structure as a live load, and the
            // structural solver decides whether that floor holds.
            VoxelBody* heavyMover = aStatic ? bodyFromUserData(e.udB) : bodyFromUserData(e.udA);
            Vec3 intoStatic = aStatic ? -e.normal : e.normal;
            float underCap = 0.0f;
            {
                Vec3 q = e.point + intoStatic * (VS * 0.75f);
                uint8_t w = world_.get((int)std::floor(q.x / VS), (int)std::floor(q.y / VS), (int)std::floor(q.z / VS));
                underCap = w ? (mt_.material[w] == MAT_FOUNDATION ? 1e12f : capacity(mt_.strength[w])) : 0.0f;
            }
            // (a mass still coming down on it - a crush-down under way - keeps crushing too; the
            // energy balance in energyBudgetCrush decides whether it accelerates or is arrested)
            const bool descending = heavyMover && -dot(heavyMover->vel, Vec3(0, 1, 0)) > 1.0f;
            // (only building-scale blocks crush by their weight alone: rubble settling on a floor rests,
            // its weight handed to the structural solver as a live load)
            const bool blockScale = heavyMover && heavyMover->mass.mass >= 2.0e6f;
            if (descending) {
                bool ct = false;
                if (tryPancake(*heavyMover, e.point, std::max(0.5f, e.approachSpeed), ct)) { ++crushed; continue; }
            }
            if (heavyMover && heavyMover->mass.mass >= 50000.0f && frameCrushBudget > 0 && (descending || (blockScale && patchKg > underCap))) {
                if (energyBudgetCrush(*heavyMover, e.point, intoStatic, std::max(0.5f, e.approachSpeed), true,
                                      frameCrushBudget, crushDeadline) > 0) {
                    ++crushed;
                    continue;
                }
            }
            const float mass = patchKg;
            int x = (int)std::floor(e.point.x / VS), y = (int)std::floor(e.point.y / VS), z = (int)std::floor(e.point.z / VS);
            const int R = 3;
            bool any = false;
            for (int dy = -R; dy <= R; ++dy)
                for (int dz = -R; dz <= R; ++dz)
                    for (int dx = -R; dx <= R; ++dx) {
                        if (dx * dx + dy * dy + dz * dz > R * R) continue;
                        uint8_t w = world_.get(x + dx, y + dy, z + dz);
                        // only the flimsy stuff (glass, plaster, panels) is squashed here; whether a brick or
                        // concrete wall holds a resting weight is the structural solver's call (live load)
                        if (!w || mt_.material[w] == MAT_FOUNDATION || mt_.strength[w] >= 0.3f || capacity(mt_.strength[w]) > mass) continue;
                        bool dup = false;
                        for (const Removed& r : crush) dup |= (r.x == x + dx && r.y == y + dy && r.z == z + dz);
                        if (!dup) { crush.push_back({x + dx, y + dy, z + dz, w}); any = true; }
                    }
            if (!any) continue;
            ++crushed;
            continue;
        }
        if (handled > 24) continue;
        VoxelBody* va = bodyFromUserData(e.udA);
        VoxelBody* vb = bodyFromUserData(e.udB);
        BodyTag ta = tagOf(e.udA), tb = tagOf(e.udB);
        bool aStatic = e.massA <= 0, bStatic = e.massB <= 0;
        if (aStatic && bStatic) continue;
        float mu;
        if (aStatic) mu = e.massB;
        else if (bStatic) mu = e.massA;
        else mu = e.massA * e.massB / (e.massA + e.massB);
        float energy = 0.5f * mu * e.approachSpeed * e.approachSpeed;
        if (ta == BodyTag::Ball || tb == BodyTag::Ball) energy *= 2.0f;   // the wrecking ball is purpose-built
        if (energy < 2500.0f) continue;
        bool heavyHit = (va && va->mass.mass >= 50000.0f) || (vb && vb->mass.mass >= 50000.0f);
        if (!heavyHit && ((va && time_ - va->lastImpact < 0.12f) || (vb && time_ - vb->lastImpact < 0.12f))) continue;
        if (va) va->lastImpact = time_;
        if (vb) vb->lastImpact = time_;
        ++handled;
        if (impactHook) impactHook(e, energy);
        float e3 = std::cbrt(energy);
        float r = std::clamp(0.011f * e3, 0.2f, 3.0f);
        float power = std::clamp(0.5f + e3 / 120.0f, 0.5f, 1.4f);
        // static voxels / terrain on either side
        bool crushedThrough = false;
        auto hitStatic = [&](BodyTag t, const Vec3& intoStatic, VoxelBody* mover) {
            if (t == BodyTag::StaticChunk) {
                // Pancake first: a falling mass shears a floor slab off its columns as a unit (far less
                // energy than grinding through its concrete); only a slab that holds is crushed into.
                const double tp0 = nowSeconds();
                bool punched = mover && tryPancake(*mover, e.point, e.approachSpeed, crushedThrough);
                crushDeadline += nowSeconds() - tp0;   // (a structure graph built on demand is not crushing time)
                if (!punched) {
                    if (mover && mover->grid.vs > 0 && frameCrushBudget > 0) {
                        int nCrushed = energyBudgetCrush(*mover, e.point, intoStatic, e.approachSpeed, false, frameCrushBudget, crushDeadline);
                        if (nCrushed > 0 && mover->mass.mass >= 50000.0f) crushedThrough = true;
                    } else {
                        carveInternal(e.point + intoStatic * (r * 0.3f), r, power, r * 1.4f, 3.0f + e.approachSpeed * 0.3f, true);
                    }
                }
            } else if (t == BodyTag::Terrain && energy > 150000.0f) {
                if (terrain_.crater(e.point, r * 0.8f, r * 0.25f)) {
                    FxEvent ce;
                    ce.type = FxType::Crater;
                    ce.pos = e.point;
                    ce.size = r * 0.8f;
                    fx_.push_back(ce);
                }
            }
        };
        if (aStatic) hitStatic(ta, -e.normal, vb);
        if (bStatic) hitStatic(tb, e.normal, va);
        // fracture the moving voxel bodies (strong 6m shatter + 2-voxel floor-joint breaks on ground/heavy impact)
        const float fractureEnergy = 12000.0f;
        const float impulseNs = mu * e.approachSpeed;
        if (energy > fractureEnergy && !crushedThrough) {
            float fracR = std::clamp(0.015f * e3, 0.45f, 6.0f);
            // A collapse segment separates at its joints; an impact only crushes it locally where it struck (a corner, a slab
            // edge). The 6 m shatter and the seam cuts are for single large bodies that have no joints to break.
            auto hit = [&](VoxelBody* v) {
                if (!v || v->grid.vs <= 0) return;
                if (v->segAsm >= 0) damageBody(v->id, e.point, std::min(fracR, 1.0f), std::min(power, 0.9f));
                else applyImpactFracture(*v, e.point, fracR, power, impulseNs);
            };
            hit(va);
            hit(vb);
        }
        FxEvent fe;
        fe.type = FxType::Impact;
        fe.pos = e.point;
        fe.dir = e.normal;
        fe.size = e3;
        VoxelBody* src = va ? va : vb;
        fe.palette = src ? src->mass.dominantPalette : 0;
        fe.material = src ? mt_.sound[fe.palette] : 0;
        fx_.push_back(fe);
    }
    if (!crush.empty()) {
        Vec3 c((crush[0].x + 0.5f) * VS, (crush[0].y + 0.5f) * VS, (crush[0].z + 0.5f) * VS);
        int mnx = crush[0].x, mxx = mnx, mny = crush[0].y, mxy = mny, mnz = crush[0].z, mxz = mnz;
        for (const Removed& r : crush) {
            mnx = std::min(mnx, r.x); mxx = std::max(mxx, r.x);
            mny = std::min(mny, r.y); mxy = std::max(mxy, r.y);
            mnz = std::min(mnz, r.z); mxz = std::max(mxz, r.z);
        }
        { WhyScope w(*this, VoxelLedger::Crush); removeVoxels(crush, c, 0.5f, 2.0f, true); }
        onWorldCarved(Vec3((float)mnx - 1, (float)mny - 1, (float)mnz - 1), Vec3((float)mxx + 1, (float)mxy + 1, (float)mxz + 1));
    }
}

// ------------------------------------------------------------------ bodies --

bool Destruction::bakeHeld(const std::vector<BakeCell>& cells, const std::unordered_set<uint64_t>& cellKeys, double deadline, bool* undecided) const {
    // Every connected part of what would be baked must be held, by the island search's own rule:
    // a part with an anchor cell, or touching static voxels that a bounded flood proves anchored (a
    // flood that runs into the cap is the city itself, as in the search). One part left hanging -
    // cells another body occupies can split a piece in two - would be found floating, cut loose,
    // drop, sleep and bake again: then nothing is baked and the piece sleeps as a body.
    static const int d[6][3] = {{0, -1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}};
    std::unordered_set<uint64_t> partSeen, anchored;
    for (const BakeCell& start : cells) {
        uint64_t sk = packVoxel(start.x, start.y, start.z);
        if (partSeen.count(sk)) continue;
        // one connected part of the cells, and the static voxels it touches
        std::vector<uint64_t> part{sk}, support;
        partSeen.insert(sk);
        bool held = false;
        for (size_t h = 0; h < part.size(); ++h) {
            int x, y, z;
            unpackVoxel(part[h], x, y, z);
            if (!held && y * VS <= terrain_.height((x + 0.5f) * VS, (z + 0.5f) * VS) + 0.3f) held = true;   // an anchor cell
            for (const auto& o : d) {
                int nx = x + o[0], ny = y + o[1], nz = z + o[2];
                uint64_t k = packVoxel(nx, ny, nz);
                if (cellKeys.count(k)) {
                    if (partSeen.insert(k).second) part.push_back(k);
                } else if (world_.get(nx, ny, nz)) {
                    support.push_back(k);
                }
            }
        }
        if (held) continue;
        for (uint64_t k : support)
            if (anchored.count(k)) { held = true; break; }
        if (held) continue;
        if (support.empty()) return false;
        // a bounded flood through the static voxels it touches
        std::unordered_set<uint64_t> seen(support.begin(), support.end());
        std::vector<uint64_t> q(support.begin(), support.end());
        for (size_t h = 0; h < q.size() && !held; ++h) {
            // a flood through a large loose static mass can run into millions of voxels (seconds): out of time
            // it gives up - the piece is simply not baked yet (and never, as long as it stays undecided)
            if ((h & 4095) == 4095 && nowSeconds() > deadline) { if (undecided) *undecided = true; return false; }
            int x, y, z;
            unpackVoxel(q[h], x, y, z);
            uint8_t v = world_.get(x, y, z);
            if ((v && isAnchor(x, y, z, v)) || seen.size() > (size_t)kMaxSearchVoxels) { held = true; break; }
            for (const auto& o : d) {
                int nx = x + o[0], ny = y + o[1], nz = z + o[2];
                if (!world_.get(nx, ny, nz)) continue;
                uint64_t k = packVoxel(nx, ny, nz);
                if (cellKeys.count(k) || !seen.insert(k).second) continue;
                if (anchored.count(k)) { held = true; break; }
                q.push_back(k);
            }
        }
        if (!held) return false;   // what this part rests on is itself loose: it will be found and cut free first
        anchored.insert(seen.begin(), seen.end());   // proven: the next part may stop as soon as it reaches it
    }
    return true;
}

bool Destruction::restsOnStatic(const VoxelBody& b) const {
    // a piece is only baked into the world where the world holds it up: something static (voxels or
    // the ground) right under its lowest voxels. Resting on another body, it would be left floating
    // the moment that body moves or is cleared away.
    const float vs = b.grid.vs;
    float minY = 1e9f;
    for (int cx = 0; cx < 2; ++cx)
        for (int cy = 0; cy < 2; ++cy)
            for (int cz = 0; cz < 2; ++cz)
                minY = std::min(minY, b.toWorld(Vec3(cx ? b.grid.sx * vs : 0.0f, cy ? b.grid.sy * vs : 0.0f, cz ? b.grid.sz * vs : 0.0f)).y);
    int hits = 0;
    for (int y = 0; y < b.grid.sy; ++y)
        for (int z = 0; z < b.grid.sz; ++z)
            for (int x = 0; x < b.grid.sx; ++x) {
                if (!b.grid.at(x, y, z)) continue;
                Vec3 p = b.toWorld(Vec3(x + 0.5f, y + 0.5f, z + 0.5f) * vs);
                if (p.y > minY + 0.75f) continue;
                // (on the ground only where the world counts it anchored: its bottom within 0.3 m of the
                // terrain - baked any higher it would float, be cut loose again and fall, for ever)
                if (p.y - 0.5f * vs - terrain_.height(p.x, p.z) <= 0.25f) { if (++hits >= 2) return true; continue; }
                int wx = (int)std::floor(p.x / VS), wy = (int)std::floor((p.y - 0.5f * VS - 0.2f) / VS), wz = (int)std::floor(p.z / VS);
                if (world_.get(wx, wy, wz) && ++hits >= 2) return true;
            }
    return false;
}

void Destruction::bakeBody(VoxelBody& b) {
    const double bk0 = nowSeconds();
    if (!restsOnStatic(b)) { b.sleepTime = 0.0f; return; }   // not yet: whatever holds it up is not the world
    const double bk1 = nowSeconds();
    int mnx = INT32_MAX, mny = INT32_MAX, mnz = INT32_MAX, mxx = INT32_MIN, mxy = INT32_MIN, mxz = INT32_MIN;
    int written = 0;
    const float vs = b.grid.vs;
    // Sample world cells through the body (not body voxels into the world): a turned piece then bakes
    // watertight, with no pinholes splitting it into islands joined only along edges.
    Vec3 wMin(1e9f), wMax(-1e9f);
    for (int cx = 0; cx < 2; ++cx)
        for (int cy = 0; cy < 2; ++cy)
            for (int cz = 0; cz < 2; ++cz) {
                Vec3 c = b.toWorld(Vec3(cx ? b.grid.sx * vs : 0.0f, cy ? b.grid.sy * vs : 0.0f, cz ? b.grid.sz * vs : 0.0f));
                wMin = vmin(wMin, c); wMax = vmax(wMax, c);
            }
    // never bake into space another body occupies: static voxels inside a body that cannot move out
    // of them keep it buzzing for ever (it is pushed out of one and into the next)
    std::vector<const VoxelBody*> others;
    for (const auto& kv : bodies_) {
        const VoxelBody& o = *kv.second;
        if (&o == &b) continue;
        Vec3 oMin(1e9f), oMax(-1e9f);
        for (int cx = 0; cx < 2; ++cx)
            for (int cy = 0; cy < 2; ++cy)
                for (int cz = 0; cz < 2; ++cz) {
                    Vec3 c = o.toWorld(Vec3(cx ? o.grid.sx * o.grid.vs : 0.0f, cy ? o.grid.sy * o.grid.vs : 0.0f, cz ? o.grid.sz * o.grid.vs : 0.0f));
                    oMin = vmin(oMin, c); oMax = vmax(oMax, c);
                }
        if (oMin.x > wMax.x + VS || oMax.x < wMin.x - VS || oMin.y > wMax.y + VS || oMax.y < wMin.y - VS || oMin.z > wMax.z + VS || oMax.z < wMin.z - VS) continue;
        others.push_back(&o);
    }
    auto occupied = [&](const Vec3& cellCentre) {
        static const float o[7][3] = {{0, 0, 0}, {0.45f, 0, 0}, {-0.45f, 0, 0}, {0, 0.45f, 0}, {0, -0.45f, 0}, {0, 0, 0.45f}, {0, 0, -0.45f}};
        for (const VoxelBody* ob : others)
            for (const auto& d : o) {
                Vec3 lc = ob->toLocalVoxel(cellCentre + Vec3(d[0], d[1], d[2]) * VS);
                int lx = (int)std::floor(lc.x), ly = (int)std::floor(lc.y), lz = (int)std::floor(lc.z);
                if (lx < 0 || ly < 0 || lz < 0 || lx >= ob->grid.sx || ly >= ob->grid.sy || lz >= ob->grid.sz) continue;
                if (ob->grid.at(lx, ly, lz)) return true;
            }
        return false;
    };
    // the world cells it would fill
    std::vector<BakeCell> cells;
    std::unordered_set<uint64_t> cellKeys;
    for (int wy = (int)std::floor(wMin.y / VS); wy <= (int)std::floor(wMax.y / VS); ++wy)
        for (int wz = (int)std::floor(wMin.z / VS); wz <= (int)std::floor(wMax.z / VS); ++wz)
            for (int wx = (int)std::floor(wMin.x / VS); wx <= (int)std::floor(wMax.x / VS); ++wx) {
                Vec3 lc = b.toLocalVoxel(Vec3((wx + 0.5f) * VS, (wy + 0.5f) * VS, (wz + 0.5f) * VS));
                int lx = (int)std::floor(lc.x), ly = (int)std::floor(lc.y), lz = (int)std::floor(lc.z);
                if (lx < 0 || ly < 0 || lz < 0 || lx >= b.grid.sx || ly >= b.grid.sy || lz >= b.grid.sz) continue;
                uint8_t v = b.grid.at(lx, ly, lz);
                if (!v || world_.get(wx, wy, wz)) continue;
                if (!others.empty() && occupied(Vec3((wx + 0.5f) * VS, (wy + 0.5f) * VS, (wz + 0.5f) * VS))) continue;
                cells.push_back({wx, wy, wz, v});
                cellKeys.insert(packVoxel(wx, wy, wz));
            }
    // Held by the world by the island search's own rule, or not baked at all: one of the cells is an
    // anchor itself, or touches a static voxel a bounded search proves anchored. (A body resting a
    // hair above the voxels under it would otherwise bake one cell clear of them, be found floating,
    // cut loose, drop a few centimetres, sleep, bake again - for ever, waking the heap each time.)
    const double bk2 = nowSeconds();
    bool undecided = false;
    if (!bakeHeld(cells, cellKeys, budgetDeadline(8.0), &undecided)) {
        b.sleepTime = undecided ? -6.0f : 0.0f;   // out of time: the next attempt waits six seconds longer
        if (nowSeconds() - bk0 > 0.3)
            logf("destruction: refused bake of %zu voxels (grid %dx%dx%d, %zu cells): rests-on %.0f ms, cell scan %.0f ms, held test %.0f ms", (size_t)b.mass.voxels, b.grid.sx,
                 b.grid.sy, b.grid.sz, cells.size(), (bk1 - bk0) * 1000.0, (bk2 - bk1) * 1000.0, (nowSeconds() - bk2) * 1000.0);
        return;
    }
    const double bk3 = nowSeconds();
    if (bk3 - bk0 > 0.15)
        logf("destruction: slow bake of %zu voxels (grid %dx%dx%d, %zu cells, %zu overlapping bodies): rests-on %.0f ms, cell scan %.0f ms, held test %.0f ms",
             (size_t)b.mass.voxels, b.grid.sx, b.grid.sy, b.grid.sz, cells.size(), others.size(), (bk1 - bk0) * 1000.0, (bk2 - bk1) * 1000.0, (bk3 - bk2) * 1000.0);
    std::vector<uint64_t> bakedKeys;
    for (const BakeCell& c : cells) {
        if (!world_.set(c.x, c.y, c.z, c.v)) continue;
        ++written;
        ++ledger_.bakedToWorld;
        bakedKeys.push_back(packVoxel(c.x, c.y, c.z));
        mnx = std::min(mnx, c.x); mny = std::min(mny, c.y); mnz = std::min(mnz, c.z);
        mxx = std::max(mxx, c.x); mxy = std::max(mxy, c.y); mxz = std::max(mxz, c.z);
    }
    {   // (the grid itself: mass.voxels lags behind damage that is already booked until the body is rebuilt)
        const uint64_t have = b.grid.count();
        if (have > (uint64_t)written) ledger_.bakeOverlapDropped += have - (uint64_t)written;
        else ledger_.bakeResampleGained += (uint64_t)written - have;
    }
    // and check it: whatever of it the world does not hold after all comes loose again
    // (every voxel: a turned beam one voxel thick bakes as a staircase whose steps may touch only
    // along an edge; each step the world does not hold on its own is found and turned to debris)
    for (uint64_t k : bakedKeys) seeds_.push_back(k);
    stats_.bodiesBaked++;
    // keep the body (kinematic) until the new static colliders exist
    if (written) segOnBaked(b);   // its joints now hold their other ends to the world
    phys_.bi().SetMotionType(b.body, JPH::EMotionType::Kinematic, JPH::EActivation::DontActivate);
    if (!written) { destroyBody(b.id); return; }
    addWait(b.id, mnx, mny, mnz, mxx, mxy, mxz, true);
}

void Destruction::bodyToDebris(VoxelBody& b, int maxFragments, bool lost) {
    (void)lost;
    ledger_.bodiesToParticles += b.grid.count();
    size_t total = b.mass.voxels ? b.mass.voxels : 1;
    float p = std::min(1.0f, (float)maxFragments / (float)total);
    for (int y = 0; y < b.grid.sy; ++y)
        for (int z = 0; z < b.grid.sz; ++z)
            for (int x = 0; x < b.grid.sx; ++x) {
                uint8_t v = b.grid.at(x, y, z);
                if (!v || settings_.effects.effectiveDebris() == 0 || debrisRng_.f01() > p) continue;
                spawnDebrisFromVoxel(b.toWorld(Vec3(x + 0.5f, y + 0.5f, z + 0.5f) * b.grid.vs), v, b.vel, b.grid.vs);
            }
    destroyBody(b.id);
}

void Destruction::updateBodies(float dt) {
    const double tUpd0 = nowSeconds();
    auto& bi = phys_.bi();
    std::vector<VoxelBody*> settling;   // world pieces that have nearly stopped (see below)
    std::vector<uint32_t> embedded;     // pieces crushed into the ground
    const float sea = terrain_.terrain().seaLevel;
    std::vector<uint32_t> toBake, toRemove;
    std::unordered_set<uint32_t> waiting;
    for (auto& w : waits_) waiting.insert(w.bodyId);
    // segments of an assembly that has not been released yet stand in for static voxels: nothing may bake, merge,
    // squeeze or budget them away until the whole assembly goes at once
    for (auto& a : assemblies_)
        if (!a->released)
            for (uint32_t id : a->compBody) if (id) waiting.insert(id);
    int active = 0;
    for (auto& kv : bodies_) {
        VoxelBody& b = *kv.second;
        JPH::RVec3 jp;
        JPH::Quat jq;
        bi.GetPositionAndRotation(b.body, jp, jq);
        b.prevPos = b.pos;
        b.prevRot = b.rot;
        b.pos = Vec3((float)jp.GetX(), (float)jp.GetY(), (float)jp.GetZ());
        b.rot = fromJ(jq);
        b.vel = fromJ(bi.GetLinearVelocity(b.body));
        b.active = bi.IsActive(b.body);
        b.age += dt;
        // A small piece caught between a falling slab and the floor is pushed out by the contact
        // solver at whatever speed resolves the overlap - tens of metres a second in one step. Nothing
        // but a blast accelerates rubble like that: hold such a kick to a plausible one.
        if (b.tag == 0 && b.age > 0.1f && time_ - blastTime_ > 0.25f && !waiting.count(b.id)) {
            Vec3 dv = b.vel - b.lastVel;
            float dl = length(dv);
            if (dl > 25.0f) {
                Vec3 nv = b.lastVel + dv * (8.0f / dl);
                bi.SetLinearVelocity(b.body, toJ(nv));
                b.vel = nv;
                stats_.squeezeClamps++;
            }
        }
        b.lastVel = b.vel;
        if (b.damped && (length(b.vel) > 3.0f || b.hinge)) {   // knocked into real motion again
            JPH::BodyLockWrite lk(phys_.system().GetBodyLockInterface(), b.body);
            if (lk.Succeeded() && lk.GetBody().IsDynamic()) {
                lk.GetBody().GetMotionProperties()->SetLinearDamping(0.05f);
                lk.GetBody().GetMotionProperties()->SetAngularDamping(0.2f);
            }
            b.damped = false;
        }
        {
            Vec3 u0 = b.spawnRot.rotate(Vec3(0, 1, 0)), u1 = b.rot.rotate(Vec3(0, 1, 0));
            float tilt = std::acos(std::clamp(dot(u0, u1), -1.0f, 1.0f)) * 57.2958f;
            b.maxTiltDeg = std::max(b.maxTiltDeg, tilt);
            if (b.hinge) {
                b.hingeTime += dt;
                // torn once it leans far enough; let go too once it has come to rest on something
                // else (its far edge on the ground): the hinge then carries nothing
                float w = length(fromJ(bi.GetAngularVelocity(b.body)));
                b.hingeStall = (tilt > 3.0f && w < 0.015f) ? b.hingeStall + dt : 0.0f;
                if (tilt >= b.hingeReleaseDeg || b.hingeStall > 0.6f || b.hingeTime > 25.0f) releaseHinge(b);
            }
        }
        if (b.active) { b.sleepTime = 0; ++active; }
        else b.sleepTime += dt;
        Vec3 com = b.toWorld(b.mass.com);
        bool inWater = com.y < sea && terrain_.height(com.x, com.z) < sea;
        if (inWater && !b.inWater && length(b.vel) > 2.0f) {
            FxEvent e;
            e.type = FxType::Splash;
            e.pos = Vec3(com.x, sea, com.z);
            e.size = std::cbrt(b.mass.mass) * 0.4f;
            fx_.push_back(e);
        }
        b.inWater = inWater;
        bool hydroOwned = hydroSet_ && com.x > hydro_[0] && com.x < hydro_[2] && com.z > hydro_[1] && com.z < hydro_[3];
        if (inWater && b.active && dt > 0 && !hydroOwned) {
            // drag and partial buoyancy (concrete sinks slowly, light pieces float)
            float density = b.mass.mass / std::max(1e-3f, b.mass.voxels * b.grid.vs * b.grid.vs * b.grid.vs);
            float depth = std::clamp((sea - com.y) / 1.5f, 0.0f, 1.0f);
            float buoy = 1000.0f / std::max(100.0f, density) * depth;
            Vec3 f = Vec3(0, 9.81f * b.mass.mass * std::min(buoy, 1.6f), 0) - b.vel * (b.mass.mass * 1.2f);
            bi.AddForce(b.body, toJ(f));
            bi.SetAngularVelocity(b.body, bi.GetAngularVelocity(b.body) * (1.0f - std::min(1.0f, 1.5f * dt)));
        }
        if (b.tag == 0 && b.active && b.mass.mass > 1000.0f && !waiting.count(b.id)) {
            float spd = length(b.vel);
            Vec3 wv = fromJ(bi.GetAngularVelocity(b.body));
            float wspd = length(wv);
            bool clamped = false;
            Vec3 nv = b.vel;
            if (nv.y > 18.0f) { nv.y = 12.0f; clamped = true; }
            if (spd > 75.0f) { nv = nv * (75.0f / spd); clamped = true; }
            if (clamped) {
                b.vel = nv;
                bi.SetLinearVelocity(b.body, toJ(nv));
            }
            if (wspd > 4.0f) {
                bi.SetAngularVelocity(b.body, toJ(wv * (4.0f / wspd)));
            }
        }
        // Rubble comes to rest: a pile of compound bodies on broken voxels creeps and rocks for ever
        // under the default sleep test (every contact point under ~3 cm/s for half a second), and the
        // solver's velocities in a heavy heap never quite reach zero. A world piece that has gone
        // nowhere for a second - within 8 cm and 2 degrees of where it was - is at rest: it goes to
        // sleep with the pile around it (a hit, a crush or a carve nearby wakes it again).
        if (b.tag == 0 && b.active && !b.hinge && b.age > 1.5f && !waiting.count(b.id) && !b.rebuildPending && length(b.vel) < 6.0f &&
            time_ - b.wetTime > 1.0f && !b.inWater) {
            Vec3 c = b.toWorld(b.mass.com);
            float turn = std::fabs(b.rot.x * b.restRot.x + b.rot.y * b.restRot.y + b.rot.z * b.restRot.z + b.rot.w * b.restRot.w);
            if (b.slowTime > 0.0f && length(c - b.restPos) < 0.08f && turn > 0.99985f) {   // cos(2 deg / 2)
                b.slowTime += dt;
            } else {
                b.slowTime = dt;
                b.restPos = c;
                b.restRot = b.rot;
            }
            // A heap of heavy slabs also creeps - a few tens of cm a second, the contact solver
            // never quite holding a 2,000 t slab on a slope of rubble. Three seconds without a real
            // movement and it is a settled heap that only creeps: it settles.
            float wsp = length(fromJ(bi.GetAngularVelocity(b.body)));
            b.calmTime = (length(b.vel) < 0.8f && wsp < 0.5f) ? b.calmTime + dt : 0.0f;
            // and a piece squeezed between slabs shakes about without getting anywhere: jammed
            if (b.jamT <= 0.0f) { b.jamFrom = b.jamLast = c; b.jamPath = 0.0f; }
            b.jamPath += length(c - b.jamLast);
            b.jamLast = c;
            b.jamT += dt;
            if (b.jamT >= 1.0f) {
                float net = length(c - b.jamFrom);
                b.jammed = net < 0.4f && (b.jamPath < 0.4f || net < 0.25f * b.jamPath);
                b.jamT = 0.0f;
            }
            if (b.slowTime > 0.6f || b.calmTime > 3.0f || b.jammed) settling.push_back(&b);
            // rubble that has stopped moving for real only creeps and rocks: damp that out (like the
            // friction of the dust and fragments between the pieces of a heap)
            if (!b.damped && (b.calmTime > 1.5f || b.jammed)) {
                JPH::BodyLockWrite lk(phys_.system().GetBodyLockInterface(), b.body);
                if (lk.Succeeded() && lk.GetBody().IsDynamic()) {
                    lk.GetBody().GetMotionProperties()->SetLinearDamping(1.5f);
                    lk.GetBody().GetMotionProperties()->SetAngularDamping(2.5f);
                    b.damped = true;
                }
            }
        } else if (b.active) {
            b.slowTime = 0.0f;
            b.calmTime = 0.0f;
            b.jamT = 0.0f;
            b.jammed = false;
        }
        if (com.y < -80.0f || com.y > 1200.0f) { ledger_.outOfWorld += b.grid.count(); toRemove.push_back(b.id); continue; }
        // A piece driven into the ground under a falling mass (the solver pushes a squeezed piece
        // out whichever way is shortest - through the terrain's surface): it is embedded, crushed
        // into the ground. A small one goes to rubble and dust; a big one is held at the surface.
        if (b.tag == 0 && !waiting.count(b.id)) {
            float ground = terrain_.height(com.x, com.z);
            if (ground > terrain_.terrain().seaLevel - 0.5f && com.y < ground - 0.6f) {
                if (b.mass.mass < 1500.0f) {   // small rubble only: anything of weight is held at the surface, never deleted
                    embedded.push_back(b.id);
                    continue;
                }
                if (b.vel.y < 0.0f) {
                    Vec3 nv(b.vel.x, 1.0f, b.vel.z);
                    bi.SetLinearVelocity(b.body, toJ(nv));
                    b.vel = nv;
                }
            }
        }
        if (waiting.count(b.id) || b.rebuildPending) continue;
        // Phase 7E: Real-physics gravity bending-moment fracture for ANY tall tilting building/chunk
        // (not while it still turns on its hinge: a block rotating about its base under gravity carries
        // far less bending than the static cantilever estimate below)
        if (b.active && !b.hinge && !b.fracture.joints.empty() && b.grid.sy >= 12 && b.mass.voxels >= 512) {
            Vec3 upW = b.rot.rotate(Vec3(0, 1, 0));
            float sinTilt = std::sqrt(std::max(0.0f, 1.0f - upW.y * upW.y));
            if (sinTilt > 0.18f) {
                bool snapped = false;
                for (FractureJoint& j : b.fracture.joints) {
                    if (j.broken || j.axis != 1) continue;
                    if (j.sliceCoord <= 2 || j.sliceCoord >= b.grid.sy - 3) continue;
                    float fracAbove = (float)(b.grid.sy - j.sliceCoord) / (float)b.grid.sy;
                    float mAbove = b.mass.mass * std::clamp(fracAbove, 0.15f, 0.85f);
                    float leverM = 0.5f * (float)(b.grid.sy - j.sliceCoord) * b.grid.vs;
                    float momentNm = mAbove * 9.81f * sinTilt * leverM;
                    if (momentNm > j.strengthNm) {
                        // Carve a 2-voxel-thick jagged fracture seam so the upper & lower sections cleanly separate
                        int seamCut = 0;
                        int debSpawned = 0;
                        for (int dy = 0; dy <= 1; ++dy) {
                            int sy = j.sliceCoord + dy;
                            if (sy >= b.grid.sy) continue;
                            for (int z = 0; z < b.grid.sz; ++z)
                                for (int x = 0; x < b.grid.sx; ++x) {
                                    uint8_t& v = b.grid.ref(x, sy, z);
                                    if (!v) continue;
                                    if (debSpawned < 28 && settings_.effects.effectiveDebris() > 0 && ((x + z) & 7) == 0) {
                                        Vec3 wp = b.toWorld(Vec3(x + 0.5f, sy + 0.5f, z + 0.5f) * b.grid.vs);
                                        spawnDebrisFromVoxel(wp, v, b.vel + debrisRng_.unitSphere() * 3.5f, b.grid.vs);
                                        ++debSpawned;
                                    }
                                    ledger_.bodySeams++;
                                    v = 0;
                                    ++seamCut;
                                }
                        }
                        j.broken = true;
                        if (seamCut > 0) {
                            snapped = true;
                            if (structural_) structural_->statsMut().bendingSnaps++;
                            FxEvent fe;
                            fe.type = FxType::Break;
                            fe.pos = b.toWorld(Vec3(b.grid.sx * 0.5f, (float)j.sliceCoord, b.grid.sz * 0.5f) * b.grid.vs);
                            fe.count = seamCut;
                            fe.size = 3.5f;
                            fx_.push_back(fe);
                            break;  // one snap per rebuild pass for clean progressive splitting
                        }
                    }
                }
                if (snapped) {
                    scheduleBodyRebuild(b);
                    continue;
                }
            }
        }
        if (!b.active && b.sleepTime > bakeAfterSeconds() && b.tag == 0) toBake.push_back(b.id);
    }
    // A pile settles together: a piece put to sleep alone is woken at once by its still-awake
    // neighbours (and wakes them in turn), so the heap rocks for ever. Bodies touching (near enough)
    // form a heap; once nothing in a heap moves fast, nearly all of it has settled (stopped, crept for
    // long enough, or jammed) and one piece has been still for a while, it goes to sleep together.
    if (!settling.empty()) {
        std::vector<VoxelBody*> awake;
        for (auto& kv : bodies_)
            if (kv.second->active && kv.second->tag == 0) awake.push_back(kv.second.get());
        const size_t n = awake.size();
        std::vector<Vec3> ctr(n);
        std::vector<float> rad(n);
        for (size_t i = 0; i < n; ++i) {
            const VoxelBody& b = *awake[i];
            ctr[i] = b.toWorld(b.mass.com);
            rad[i] = 0.5f * b.grid.vs * std::sqrt((float)(b.grid.sx * b.grid.sx + b.grid.sy * b.grid.sy + b.grid.sz * b.grid.sz));
        }
        std::vector<int> comp(n, -1);
        std::unordered_set<VoxelBody*> settled(settling.begin(), settling.end());
        for (size_t i = 0; i < n; ++i) {
            if (comp[i] >= 0) continue;
            std::vector<size_t> q{i};
            comp[i] = (int)i;
            bool anyFast = false, anyRipe = false;
            int nSettled = 0;
            for (size_t qi = 0; qi < q.size(); ++qi) {
                size_t a = q[qi];
                VoxelBody* ba = awake[a];
                if (settled.count(ba)) ++nSettled;
                // (fast but jammed - shaking in a gap and getting nowhere - is not moving)
                if ((length(ba->vel) > 1.5f && !ba->jammed) || ba->hinge || waiting.count(ba->id) || ba->rebuildPending) anyFast = true;
                if (ba->slowTime > 1.0f || ba->calmTime > 4.0f || (ba->jammed && ba->calmTime > 1.5f)) anyRipe = true;
                for (size_t j = 0; j < n; ++j)
                    if (comp[j] < 0 && length(ctr[j] - ctr[a]) < rad[a] + rad[j] + 0.5f) { comp[j] = (int)i; q.push_back(j); }
            }
            // asleep together once nothing in it is really moving and nearly all of it has settled (a
            // last piece or two rocking in the gaps of a heap at rest is the heap settling)
            if (anyFast || !anyRipe || nSettled * 5 < (int)q.size() * 4) continue;
            for (size_t a : q) {
                VoxelBody* o = awake[a];
                if (time_ - o->wetTime < 1.0f || o->inWater) continue;   // afloat: the water moves it
                bi.SetLinearAndAngularVelocity(o->body, JPH::Vec3::sZero(), JPH::Vec3::sZero());
                bi.DeactivateBody(o->body);
                o->active = false;
                // stays ripe: woken by a re-mesh nearby that moved nothing, it goes straight back to
                // sleep; really moved (more than 8 cm), its timers start again
                o->slowTime = std::max(o->slowTime, 1.05f);
                o->calmTime = 0.0f;
                o->jamT = 0.0f;
                o->jammed = false;
                o->restPos = o->toWorld(o->mass.com);
                o->restRot = o->rot;
            }
        }
    }
    for (uint32_t id : toRemove) destroyBody(id);
    for (uint32_t id : embedded)
        if (VoxelBody* b = body(id)) {
            FxEvent e;
            e.type = FxType::Dust;
            e.pos = b->toWorld(b->mass.com) + Vec3(0, 1.0f, 0);
            e.size = std::clamp(0.4f * std::cbrt(b->mass.mass / 1000.0f), 0.6f, 3.0f);
            fx_.push_back(e);
            bodyToDebris(*b, 24, false);
        }
    const double tUpd1 = nowSeconds();   // end of the per-body loop and the settling pass
    // spread baking over frames (each baked voxel is a world write) - and over wall-clock time: a bake that
    // is refused (the piece rests on another body, or on something loose) still scans the piece's whole
    // bounding box, so a heap of 100 sleeping pieces could cost seconds in one frame. At least one attempt is
    // always made; the rest wait for the next frames. (No limit in deterministic mode.)
    const double bakeDeadline = budgetDeadline(6.0);
    int bakeTries = 0;
    size_t bakeBudget = 60000;
    for (uint32_t id : toBake) {
        VoxelBody* b = body(id);
        if (!b) continue;
        // a pile is baked once all of it is still: baking a piece out from under (or beside) pieces
        // still moving shifts the heap, which then never stops settling
        {
            Vec3 c = b->toWorld(b->mass.com);
            float rb = 0.5f * b->grid.vs * (float)std::max(b->grid.sx, std::max(b->grid.sy, b->grid.sz));
            bool busy = false;
            for (const auto& kv : bodies_) {
                const VoxelBody& o = *kv.second;
                if (&o == b || !o.active) continue;
                float ro = 0.5f * o.grid.vs * (float)std::max(o.grid.sx, std::max(o.grid.sy, o.grid.sz));
                if (length(o.toWorld(o.mass.com) - c) < rb + ro + 1.0f) { busy = true; break; }
            }
            if (busy) { b->sleepTime = bakeAfterSeconds() * 0.5f; continue; }
        }
        if (b->mass.voxels > bakeBudget) break;
        if (bakeTries > 0 && nowSeconds() > bakeDeadline) break;
        ++bakeTries;
        bakeBudget -= b->mass.voxels;
        const double tb = nowSeconds();
        const size_t vox = b->mass.voxels;
        bakeBody(*b);
        if (nowSeconds() - tb > 0.05) logf("destruction: baking a settled piece of %zu voxels took %.0f ms", vox, (nowSeconds() - tb) * 1000.0);
    }
    // enforce the body budget
    int maxBodies = settings_.budget().maxBodies;
    int over = (int)bodies_.size() - maxBodies;
    if (over > 0) {
        std::vector<VoxelBody*> cand;
        for (auto& kv : bodies_)
            if (!waiting.count(kv.first) && !kv.second->rebuildPending) cand.push_back(kv.second.get());
        std::sort(cand.begin(), cand.end(), [](const VoxelBody* a, const VoxelBody* b) {
            if (a->active != b->active) return !a->active;              // sleeping first
            if (!a->active) return a->sleepTime > b->sleepTime;
            return a->mass.voxels < b->mass.voxels;                     // then the smallest moving ones
        });
        size_t budget = 80000;
        const double overDeadline = budgetDeadline(6.0);   // same reasoning as the baking loop above
        int relieved = 0;
        for (size_t i = 0; relieved < over && i < cand.size(); ++i) {
            VoxelBody* b = cand[i];
            // the limit is soft: sleeping bodies are baked back into the world (nothing is lost); only small loose rubble
            // is turned into particles. A large moving body is never deleted to satisfy the limit.
            if (b->active && b->mass.voxels >= 400) continue;
            if (b->mass.voxels > budget) break;
            if (i > 0 && nowSeconds() > overDeadline) break;
            budget -= b->mass.voxels;
            if (!b->active) bakeBody(*b);
            else bodyToDebris(*b, 24, false);
            ++relieved;
        }
    }
    stats_.activeBodies = active;
    const double tUpd2 = nowSeconds();
    if (tUpd2 - tUpd0 > 0.25)
        logf("destruction: updateBodies took %.0f ms (%zu bodies: per-body + settling pass %.0f ms, baking and body budget %.0f ms)", (tUpd2 - tUpd0) * 1000.0,
             bodies_.size(), (tUpd1 - tUpd0) * 1000.0, (tUpd2 - tUpd1) * 1000.0);
}

// -------------------------------------------------------------------- fire --

bool Destruction::isFuelVoxel(uint8_t pal) const {
    if (!pal) return false;
    uint8_t m = world_.data().palette[pal].material;
    return m == world::MAT_CRUDE_OIL || m == world::MAT_FLAMMABLE_FUEL;
}

bool Destruction::isPipeSteelVoxel(uint8_t pal) const {
    if (!pal) return false;
    return world_.data().palette[pal].material == world::MAT_PIPE_STEEL;
}

void Destruction::queueFuelBlast(const Vec3& pos, float radius, float power, float delay) {
    if (pendingFuelBlasts_.size() >= 24) return;
    // Spatial cell cooldown (14 m cells) so each tank / pipe segment boils over once cleanly
    int gx = (int)std::floor(pos.x / 14.0f);
    int gz = (int)std::floor(pos.z / 14.0f);
    uint64_t ck = ((uint64_t)(uint32_t)(gx + 32768) << 32) | (uint64_t)(uint32_t)(gz + 32768);
    if (fuelBlastCells_.count(ck)) return;
    fuelBlastCells_[ck] = 18.0f;
    pendingFuelBlasts_.push_back({pos, radius, power, delay});
}

void Destruction::updateFire(float dt) {
    // Age spatial cooldowns and fire queued fuel boil-over chain blasts (max 2/tick)
    for (auto it = fuelBlastCells_.begin(); it != fuelBlastCells_.end(); ) {
        it->second -= dt;
        if (it->second <= 0.0f) it = fuelBlastCells_.erase(it); else ++it;
    }
    if (!pendingFuelBlasts_.empty()) {
        int fired = 0;
        for (size_t i = 0; i < pendingFuelBlasts_.size(); ) {
            pendingFuelBlasts_[i].delay -= dt;
            if (pendingFuelBlasts_[i].delay <= 0.0f && fired < 2) {
                PendingFuelBlast b = pendingFuelBlasts_[i];
                pendingFuelBlasts_.erase(pendingFuelBlasts_.begin() + (ptrdiff_t)i);
                ++stats_.fuelExplosions;
                explode(b.pos, b.radius, b.power);
                ++fired;
            } else {
                ++i;
            }
        }
    }
    if (burning_.empty()) return;
    fireTick_ += dt;
    const float tick = 0.2f;
    if (fireTick_ < tick) return;
    fireTick_ -= tick;
    if (fireTick_ > tick) fireTick_ = 0;
    const int maxBurning = settings_.budget().maxBurning;
    const bool spread = settings_.gameplay.fireSpread != 0;
    const float sea = terrain_.terrain().seaLevel;
    std::vector<uint64_t> ignite, burnout, gone;
    int flames = 0;
    for (auto& kv : burning_) {
        int x, y, z;
        unpackVoxel(kv.first, x, y, z);
        uint8_t v = world_.get(x, y, z);
        if (!v || y * VS < sea) { gone.push_back(kv.first); continue; }
        kv.second -= tick;
        if (spread) {
            for (auto& o : kNb) {
                int nx = x + o[0], ny = y + o[1], nz = z + o[2];
                uint8_t nv = world_.get(nx, ny, nz);
                bool nFuel = isFuelVoxel(nv);
                bool nPipe = isPipeSteelVoxel(nv);
                if (!nv || (!nFuel && !nPipe && mt_.flammability[nv] < 0.25f)) continue;
                float chance = nFuel ? 0.32f : (nPipe ? 0.22f : mt_.flammability[nv] * 0.035f * (o[1] > 0 ? 2.5f : 1.0f));
                if (rng_.f01() < chance) ignite.push_back(packVoxel(nx, ny, nz));
            }
        }
        if (flames < 48 && rng_.f01() < 0.35f) {
            // emit from a face open to the air
            for (auto& o : kNb) {
                if (world_.get(x + o[0], y + o[1], z + o[2])) continue;
                FxEvent e;
                e.type = FxType::Flame;
                e.pos = Vec3((x + 0.5f + o[0] * 0.5f) * VS, (y + 0.5f + o[1] * 0.5f) * VS, (z + 0.5f + o[2] * 0.5f) * VS);
                e.dir = Vec3((float)o[0], (float)o[1], (float)o[2]);
                e.size = 0.6f + 0.6f * mt_.flammability[v];
                e.palette = v;
                fx_.push_back(e);
                ++flames;
                break;
            }
        }
        if (kv.second <= 0) burnout.push_back(kv.first);
    }
    for (uint64_t k : gone) burning_.erase(k);
    for (uint64_t k : ignite) {
        if ((int)burning_.size() >= maxBurning) break;
        if (!burning_.count(k)) burning_[k] = 5.0f + 9.0f * rng_.f01();
    }
    std::vector<Removed> rem;
    for (uint64_t k : burnout) {
        burning_.erase(k);
        int x, y, z;
        unpackVoxel(k, x, y, z);
        uint8_t v = world_.get(x, y, z);
        if (v && isFuelVoxel(v)) {
            rem.push_back({x, y, z, v});
            queueFuelBlast(Vec3((x + 0.5f) * VS, (y + 0.5f) * VS, (z + 0.5f) * VS), 15.5f, 3.0f, 0.35f + 0.45f * rng_.f01());
        } else if (v && mt_.flammability[v] >= 0.5f) {
            rem.push_back({x, y, z, v});
        }
    }
    if (!rem.empty()) {
        Vec3 c((rem[0].x + 0.5f) * VS, (rem[0].y + 0.5f) * VS, (rem[0].z + 0.5f) * VS);
        for (const Removed& r : rem) {
            FxEvent e;
            e.type = FxType::Burnout;
            e.pos = Vec3((r.x + 0.5f) * VS, (r.y + 0.5f) * VS, (r.z + 0.5f) * VS);
            e.palette = r.pal;
            fx_.push_back(e);
        }
        int mnx = rem[0].x, mxx = rem[0].x, mny = rem[0].y, mxy = rem[0].y, mnz = rem[0].z, mxz = rem[0].z;
        for (const Removed& r : rem) {
            mnx = std::min(mnx, r.x); mxx = std::max(mxx, r.x);
            mny = std::min(mny, r.y); mxy = std::max(mxy, r.y);
            mnz = std::min(mnz, r.z); mxz = std::max(mxz, r.z);
        }
        { WhyScope w(*this, VoxelLedger::Fire); removeVoxels(rem, c, 0.5f, 0.0f, false); }
        onWorldCarved(Vec3((float)mnx - 1, (float)mny - 1, (float)mnz - 1), Vec3((float)mxx + 1, (float)mxy + 1, (float)mxz + 1));
    }
}

// --------------------------------------------- Phase 7 structural helpers --

void Destruction::detachRegionFromStructural(const StructuralFailRequest& req) {
    // a whole block (drop / topple): storey x bay segments joined by breakable joints - the physics decides how it goes
    if (req.elemId < 0 && segmentedCollapse && startSegmentAssembly(req)) return;
    int x0 = req.minV[0], y0 = req.minV[1], z0 = req.minV[2];
    int x1 = req.maxV[0] - 1, y1 = req.maxV[1] - 1, z1 = req.maxV[2] - 1;
    if (x0 > x1 || y0 > y1 || z0 > z1) return;

    // Toppling: the supports between the hinge line and the edge, overloaded by the whole leaning
    // block, are the ones crushed into the hinge. They go to rubble now (one storey under the cut),
    // or they would prop the block up and it could never turn.
    if (req.topple && req.hasPivot) {
        Vec3 td = req.toppleDir;
        td.y = 0.0f;
        td = normalize(td);
        std::vector<Removed> rem;
        int mnx = INT32_MAX, mny = INT32_MAX, mnz = INT32_MAX, mxx = INT32_MIN, mxy = INT32_MIN, mxz = INT32_MIN;
        for (int y = std::max(y0 - 16, 0); y < y0; ++y)
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x <= x1; ++x) {
                    Vec3 p((x + 0.5f) * VS, 0.0f, (z + 0.5f) * VS);
                    if (dot(p - Vec3(req.pivot.x, 0.0f, req.pivot.z), td) < 0.0f) continue;
                    uint8_t v = world_.get(x, y, z);
                    if (!v || mt_.material[v] == MAT_FOUNDATION || inPendingBox(x, y, z)) continue;
                    rem.push_back({x, y, z, v});
                    mnx = std::min(mnx, x); mxx = std::max(mxx, x);
                    mny = std::min(mny, y); mxy = std::max(mxy, y);
                    mnz = std::min(mnz, z); mxz = std::max(mxz, z);
                }
        if (!rem.empty()) {
            { WhyScope w(*this, VoxelLedger::ToppleHinge); removeVoxels(rem, req.pivot, 2.0f, 1.5f, true); }
            onWorldCarved(Vec3((float)mnx - 1, (float)mny - 1, (float)mnz - 1), Vec3((float)mxx + 1, (float)mxy + 1, (float)mxz + 1));
            FxEvent e;
            e.type = FxType::Dust;
            e.pos = req.pivot;
            e.size = 3.0f;
            fx_.push_back(e);
        }
    }

    std::vector<uint64_t> keys;
    std::vector<uint8_t> vals;
    int mnx = INT32_MAX, mny = INT32_MAX, mnz = INT32_MAX;
    int mxx = INT32_MIN, mxy = INT32_MIN, mxz = INT32_MIN;
    // a whole block (topple / drop) must leave as one body: split, its halves would stack and sit
    const size_t kMaxDetachedVoxels = req.elemId < 0 ? 1600000 : 450000;

    for (int y = y0; y <= y1 && keys.size() < kMaxDetachedVoxels; ++y)
        for (int z = z0; z <= z1 && keys.size() < kMaxDetachedVoxels; ++z)
            for (int x = x0; x <= x1 && keys.size() < kMaxDetachedVoxels; ++x) {
                uint8_t v = world_.get(x, y, z);
                if (!v) continue;
                if (mt_.material[v] == MAT_FOUNDATION) continue;
                if (inPendingBox(x, y, z)) continue;
                keys.push_back(packVoxel(x, y, z));
                vals.push_back(v);
                mnx = std::min(mnx, x); mxx = std::max(mxx, x);
                mny = std::min(mny, y); mxy = std::max(mxy, y);
                mnz = std::min(mnz, z); mxz = std::max(mxz, z);
            }
    if (keys.empty()) return;

    // (A silent reload re-evaluation used to clear the unstable voxels outright, without a body: whole structures
    // disappeared when an edited area was loaded again. It now takes the same road as any other failure - the
    // voxels become bodies and fall - only the spectacle is up to the caller.)

    // Body cap protection: merge tiny failing elements directly into dust/debris
    const DestructionBudget bud = settings_.budget();
    if ((int)keys.size() < minBodyVoxels() ||
        ((int)bodies_.size() >= bud.maxBodies && (int)keys.size() < 160)) {
        std::vector<Removed> rem;
        rem.reserve(keys.size());
        for (size_t i = 0; i < keys.size(); ++i) {
            int x, y, z;
            unpackVoxel(keys[i], x, y, z);
            rem.push_back({x, y, z, vals[i]});
        }
        { WhyScope w(*this, VoxelLedger::StructDust); removeVoxels(rem, req.centerW, 1.5f, 2.2f, true); }
        onWorldCarved(Vec3((float)mnx - 1, (float)mny - 1, (float)mnz - 1),
                      Vec3((float)mxx + 1, (float)mxy + 1, (float)mxz + 1));
        return;
    }

    // Standard existing piece pipeline (worker thread buildPieces -> integrateDetach -> Jolt body)
    auto job = std::make_shared<DetachResult>();
    job->job = nextDetachJob_++;
    job->keys.swap(keys);
    job->vals.swap(vals);
    job->ox = mnx; job->oy = mny; job->oz = mnz;
    job->topple = req.topple;
    job->toppleDir = req.toppleDir;
    job->hasPivot = req.hasPivot;
    job->pivot = req.pivot;
    job->initVel = req.initVel;
    if (req.drop && req.elemId < 0) startCrushFrontAtDrop(req);
    if (req.elemId < 0) {   // a whole block: sweep the site once it is over (and the rubble it lands in)
        const int m = (int)(30.0f / VS);
        scheduleSweep(req.minV[0] - m, std::max(0, req.minV[1] - 400), req.minV[2] - m, req.maxV[0] + m, req.maxV[1], req.maxV[2] + m, 12.0f);
    }
    // Whatever was attached to the region from outside (the rest of a slab, a beam, a facade) may be
    // left hanging once it is gone: seed the integrity search from every solid voxel touching the
    // region's box across its faces (inside the box everything solid but foundation goes with it).
    {
        auto edge = [&](int x, int y, int z, int ix, int iy, int iz) {
            if (!world_.get(x, y, z) || !world_.get(ix, iy, iz)) return;
            job->boundary.push_back(packVoxel(x, y, z));
        };
        for (int z = mnz; z <= mxz; ++z)
            for (int x = mnx; x <= mxx; ++x) { edge(x, mny - 1, z, x, mny, z); edge(x, mxy + 1, z, x, mxy, z); }
        for (int y = mny; y <= mxy; ++y) {
            for (int z = mnz; z <= mxz; ++z) { edge(mnx - 1, y, z, mnx, y, z); edge(mxx + 1, y, z, mxx, y, z); }
            for (int x = mnx; x <= mxx; ++x) { edge(x, y, mnz - 1, x, y, mnz); edge(x, y, mxz + 1, x, y, mxz); }
        }
    }
    pendingBoxes_.push_back({mnx, mny, mnz, mxx, mxy, mxz, job->job});
    for (int cy = floorDiv(mny, CH); cy <= floorDiv(mxy, CH); ++cy)
        for (int cz = floorDiv(mnz, CH); cz <= floorDiv(mxz, CH); ++cz)
            for (int cx = floorDiv(mnx, CH); cx <= floorDiv(mxx, CH); ++cx)
                if (VoxelChunk* c = world_.chunk(cx, cy, cz)) job->chunkVersions.push_back({chunkKey(cx, cy, cz), c->version});
    int sx = mxx - mnx + 1, sy = mxy - mny + 1, sz = mxz - mnz + 1;
    BuildParams bp = buildParams();
    MaterialTables* mt = &mt_;
    auto alive = alive_;
    auto counter = detachInFlight_;
    SafeQueue<std::unique_ptr<DetachResult>>* q = &detachDone_;
    counter->fetch_add(1);
    jobs_.submit([job, sx, sy, sz, bp, mt, alive, counter, q] {
        if (*alive) {
            VoxelGrid g;
            g.vs = VS;
            g.resize(sx, sy, sz);
            for (size_t i = 0; i < job->keys.size(); ++i) {
                int x, y, z;
                unpackVoxel(job->keys[i], x, y, z);
                g.ref(x - job->ox, y - job->oy, z - job->oz) = job->vals[i];
            }
            buildPieces(g, *mt, bp, job->pieces);
            if (*alive) q->push(std::make_unique<DetachResult>(std::move(*job)));
        }
        counter->fetch_sub(1);
    });
}

void Destruction::applyImpactFracture(VoxelBody& b, const Vec3& worldPt, float radius, float power, float impulseNs) {
    // 1. Standard impact damage (glass shatters wider via damageBody)
    int removed = damageBody(b.id, worldPt, radius, power);

    // 2. Weak-joint fracture graph: snap nearby joints whose impulse capacity is exceeded,
    //    and peel exterior glass/facade cladding on strong impacts.
    if (b.fracture.joints.empty() || settings_.gameplay.structuralRealism <= 0) return;
    Vec3 lc = b.toLocalVoxel(worldPt);
    bool jointBroke = false;
    int maxJointBreaks = 3;
    for (FractureJoint& j : b.fracture.joints) {
        if (j.broken || maxJointBreaks <= 0) continue;
        float distV = (j.axis == 1) ? std::fabs(lc.y - (float)j.sliceCoord)
                    : (j.axis == 0) ? std::fabs(lc.x - (float)j.sliceCoord)
                                    : std::fabs(lc.z - (float)j.sliceCoord);
        if (distV * b.grid.vs > 11.0f) continue;
        if (impulseNs < j.impulseCapNs) continue;
        j.broken = true;
        --maxJointBreaks;
        int cut = 0;
        if (j.axis == 1 && j.sliceCoord >= 0 && j.sliceCoord < b.grid.sy) {
            for (int dy = 0; dy <= 1 && j.sliceCoord + dy < b.grid.sy; ++dy)
                for (int z = 0; z < b.grid.sz; ++z)
                    for (int x = 0; x < b.grid.sx; ++x) {
                        uint8_t& v = b.grid.ref(x, j.sliceCoord + dy, z);
                        if (v) { v = 0; ++cut; ledger_.bodySeams++; }
                    }
        } else if (j.axis == 0 && j.sliceCoord >= 0 && j.sliceCoord < b.grid.sx) {
            for (int y = 0; y < b.grid.sy; ++y)
                for (int z = 0; z < b.grid.sz; ++z) {
                    uint8_t& v = b.grid.ref(j.sliceCoord, y, z);
                    if (v && (mt_.material[v] == 4 || mt_.material[v] == 7 || mt_.material[v] == 10)) { v = 0; ++cut; ledger_.bodySeams++; }
                }
        } else if (j.axis == 2 && j.sliceCoord >= 0 && j.sliceCoord < b.grid.sz) {
            for (int y = 0; y < b.grid.sy; ++y)
                for (int x = 0; x < b.grid.sx; ++x) {
                    uint8_t& v = b.grid.ref(x, y, j.sliceCoord);
                    if (v && (mt_.material[v] == 4 || mt_.material[v] == 7 || mt_.material[v] == 10)) { v = 0; ++cut; ledger_.bodySeams++; }
                }
        }
        if (cut > 0) jointBroke = true;
    }
    if (jointBroke && removed == 0) {
        scheduleBodyRebuild(b);
    }
}

// ------------------------------------------------------------------ update --

void Destruction::update(float dt) {
    crushPriorityChunks_.clear();
    time_ += dt;
    debris_.setLimit(settings_.video.debrisLimit);
    double t[9];
    t[0] = nowSeconds();
    updateSegmentJoints();   // first: the constraint impulses are those of the physics step that just ran
    if (structural_) structural_->immediateCollapse = segmentedCollapse;
    phys_.takeContacts(contacts_);
    segProcessContacts();
    if (vox3d_ && settings_.gameplay.structuralRealism > 0 && dt > 0.0f && !bodies_.empty()) {
        std::unordered_set<uint32_t> waitingIds;
        for (const ColliderWait& w : waits_) waitingIds.insert(w.bodyId);
        for (auto& a : assemblies_)
            if (!a->released)
                for (uint32_t id : a->compBody) if (id) waitingIds.insert(id);
        std::vector<Vox3dCutResult> cuts;
        vox3d_->step(dt, settings_.video.destructionQuality, bodies_, waitingIds, contacts_, phys_, cuts);
        for (const Vox3dCutResult& cut : cuts) {
            VoxelBody* b = body(cut.bodyId);
            if (!b || b->rebuildPending || cut.severedCells.empty()) continue;
            const int step = std::max(1, cut.step);
            const int csx = (b->grid.sx + step - 1) / step;
            const int csy = (b->grid.sy + step - 1) / step;
            const int csz = (b->grid.sz + step - 1) / step;
            std::vector<uint8_t> sev((size_t)csx * (size_t)csy * (size_t)csz, 0);
            auto cIdx = [&](int x, int y, int z) -> size_t {
                return ((size_t)y * (size_t)csz + (size_t)z) * (size_t)csx + (size_t)x;
            };
            for (const b3Vec3i& c : cut.severedCells) {
                if (c.x >= 0 && c.x < csx && c.y >= 0 && c.y < csy && c.z >= 0 && c.z < csz)
                    sev[cIdx(c.x, c.y, c.z)] = 1;
            }
            // Carve the exact jagged boundary between severed macro-cells and remaining macro-cells
            int carved = 0;
            int debSpawned = 0;
            Vec3 seamSum;
            for (int cy = 0; cy < csy; ++cy) {
                for (int cz = 0; cz < csz; ++cz) {
                    for (int cx = 0; cx < csx; ++cx) {
                        if (!sev[cIdx(cx, cy, cz)]) continue;
                        // Check 6 macro-cell neighbors for a boundary face
                        static const int nb[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
                        for (int f = 0; f < 6; ++f) {
                            int nx = cx + nb[f][0], ny = cy + nb[f][1], nz = cz + nb[f][2];
                            if (nx < 0 || nx >= csx || ny < 0 || ny >= csy || nz < 0 || nz >= csz) continue;
                            if (sev[cIdx(nx, ny, nz)]) continue;
                            // Carve 2-voxel seam along the boundary face inside this macro-cell
                            int x0 = cx * step, x1 = std::min(b->grid.sx, x0 + step);
                            int y0 = cy * step, y1 = std::min(b->grid.sy, y0 + step);
                            int z0 = cz * step, z1 = std::min(b->grid.sz, z0 + step);
                            if (nb[f][0] > 0) x0 = std::max(x0, x1 - 2);
                            else if (nb[f][0] < 0) x1 = std::min(x1, x0 + 2);
                            if (nb[f][1] > 0) y0 = std::max(y0, y1 - 2);
                            else if (nb[f][1] < 0) y1 = std::min(y1, y0 + 2);
                            if (nb[f][2] > 0) z0 = std::max(z0, z1 - 2);
                            else if (nb[f][2] < 0) z1 = std::min(z1, z0 + 2);
                            for (int y = y0; y < y1; ++y)
                                for (int z = z0; z < z1; ++z)
                                    for (int x = x0; x < x1; ++x) {
                                        uint8_t& v = b->grid.ref(x, y, z);
                                        if (!v) continue;
                                        Vec3 wp = b->toWorld(Vec3(x + 0.5f, y + 0.5f, z + 0.5f) * b->grid.vs);
                                        seamSum = seamSum + wp;
                                        if (debSpawned < 32 && settings_.effects.effectiveDebris() > 0 && ((x + y + z) & 3) == 0) {
                                            spawnDebrisFromVoxel(wp, v, b->vel + debrisRng_.unitSphere() * 3.0f, b->grid.vs);
                                            ++debSpawned;
                                        }
                                        ledger_.bodySeams++;
                                        v = 0;
                                        ++carved;
                                    }
                        }
                    }
                }
            }
            if (carved > 0) {
                if (structural_ && cut.reason == b3_fractureStress) structural_->statsMut().bendingSnaps++;
                FxEvent fe;
                fe.type = FxType::Break;
                fe.pos = seamSum / (float)carved;
                fe.count = carved;
                fe.size = 3.0f;
                fx_.push_back(fe);
                scheduleBodyRebuild(*b);
            }
        }
    }
    processContacts();
    updateCrushFronts(dt);
    runSweeps(dt);
    t[1] = nowSeconds();
    integrateDetach();
    integrateSegmentJobs();
    releaseAssemblies(dt);
    t[2] = nowSeconds();
    integrateBodyJobs();
    t[3] = nowSeconds();
    processWaits(dt);
    t[4] = nowSeconds();
    processStructure();
    if (structural_) {
        structural_->clearLiveLoads();
        for (const auto& kv : bodies_) {
            const VoxelBody& b = *kv.second;
            if (!b.active && b.mass.mass >= 200.0f) {
                structural_->addLiveLoad(b.toWorld(b.mass.com), 1.5f, b.mass.mass);
            }
        }
        std::vector<StructuralFailRequest> fails;
        std::vector<StructuralPreFailFx> preFx;
        structural_->update(dt, fails, preFx);
        for (const StructuralPreFailFx& pfx : preFx) {
            FxEvent de;
            de.type = FxType::Dust;
            de.pos = pfx.pos + Vec3(rng_.range(-pfx.halfExt.x, pfx.halfExt.x),
                                    rng_.range(-pfx.halfExt.y, pfx.halfExt.y),
                                    rng_.range(-pfx.halfExt.z, pfx.halfExt.z)) * 0.6f;
            de.size = 0.6f + pfx.urgency * 1.1f;
            fx_.push_back(de);
            if (pfx.creakSound) {
                FxEvent ce;
                ce.type = pfx.groan ? FxType::Groan : FxType::Creak;
                ce.pos = pfx.pos;
                ce.size = pfx.urgency;
                ce.mass = pfx.massKg;
                ce.energy = pfx.massKg;
                fx_.push_back(ce);
            }
            if (pfx.groan) {
                // the storey giving way: dust jets out along the whole cracking floor line
                for (int k = 0; k < 4; ++k) {
                    FxEvent ge = de;
                    ge.pos = pfx.pos + Vec3(rng_.range(-pfx.halfExt.x, pfx.halfExt.x), 0.0f, rng_.range(-pfx.halfExt.z, pfx.halfExt.z));
                    ge.size = 1.6f;
                    fx_.push_back(ge);
                }
            }
            // Small falling pebble debris during pre-failure buildup
            if (settings_.effects.effectiveDebris() > 0) {
                spawnDebrisFromVoxel(de.pos, 1, Vec3(debrisRng_.range(-0.6f, 0.6f), -1.2f, debrisRng_.range(-0.6f, 0.6f)), VS * 0.8f);
            }
        }
        for (const StructuralFailRequest& req : fails) {
            detachRegionFromStructural(req);
        }
    }
    t[5] = nowSeconds();
    updateBodies(dt);
    t[6] = nowSeconds();
    processSicdBatch(dt);
    updateFire(dt);
    t[7] = nowSeconds();
    if (dt > 0) debris_.update(dt, world_, terrain_, terrain_.terrain().seaLevel);
    t[8] = nowSeconds();
    for (int i = 0; i < 8; ++i) stats_.phaseMaxMs[i] = std::max(stats_.phaseMaxMs[i], (float)((t[i + 1] - t[i]) * 1000.0));
    stats_.bodies = (int)bodies_.size();
    stats_.debris = (int)debris_.items().size();
    stats_.burning = (int)burning_.size();
    stats_.pendingDetachJobs = detachInFlight_->load() + (int)detachDone_.size();
    stats_.pendingBodyJobs = bodyInFlight_->load() + (int)bodyDone_.size();
    stats_.seedsQueued = (int)seeds_.size() + (int)deferredSeeds_.size();
}



int Destruction::extinguish(const Vec3& center, float radius) {
    if (burning_.empty() || radius <= 0.0f) return 0;
    const float r2 = radius * radius;
    int count = 0;
    for (auto it = burning_.begin(); it != burning_.end();) {
        int x, y, z;
        unpackVoxel(it->first, x, y, z);
        Vec3 wp((x + 0.5f) * VS, (y + 0.5f) * VS, (z + 0.5f) * VS);
        if (length2(wp - center) <= r2) {
            it = burning_.erase(it);
            ++count;
        } else {
            ++it;
        }
    }
    return count;
}

float Destruction::sicdMatMultiplier(uint8_t matId) const {
    const SicdSettings& s = settings_.sicd;
    switch (matId) {
    case world::MAT_CONCRETE:
    case world::MAT_REINFORCED_CONCRETE:
    case world::MAT_FOUNDATION:
    case world::MAT_ASPHALT: return s.multConcrete * 0.01f;
    case world::MAT_BRICK:
    case world::MAT_TILE:
    case world::MAT_CERAMIC: return s.multBrick * 0.01f;
    case world::MAT_WOOD:
    case world::MAT_WOOD_PANEL:
    case world::MAT_PAPER_BOOKS:
    case world::MAT_CARDBOARD:
    case world::MAT_LAMINATE: return s.multWood * 0.01f;
    case world::MAT_STEEL:
    case world::MAT_METAL_SHEET:
    case world::MAT_PIPE_STEEL:
    case world::MAT_STEEL_TUBE: return s.multMetal * 0.01f;
    case world::MAT_GLASS: return s.multGlass * 0.01f;
    case world::MAT_PLASTER:
    case world::MAT_FOAM_CUSHION: return s.multPlaster * 0.01f;
    case world::MAT_STONE:
    case world::MAT_SOIL: return s.multStone * 0.01f;
    case world::MAT_FOLIAGE:
    case world::MAT_FABRIC:
    case world::MAT_TEXTILE_THIN: return s.multFoliage * 0.01f;
    default: return 1.0f;
    }
}

void Destruction::applySicdCollateral(const Vec3& center, float radius, float power) {
    const SicdSettings& scd = settings_.sicd;
    if (sicdLastSeed_ != scd.seed) {
        sicdLastSeed_ = scd.seed;
        sicdRng_ = Rng((uint32_t)scd.seed);
    }
    if (length2(center - sicdFocus_) > (float)(scd.processDistance * scd.processDistance)) return;

    sicdLastBlastTime_ = time_;
    sicdLastBlastPos_ = center;

    const float outerR = std::min(28.0f, radius * (1.75f + 0.35f * std::clamp(power, 0.2f, 4.0f)));
    const float innerR = radius * 0.85f;   // inside this the direct carve has already done the work
    const int x0 = (int)std::floor((center.x - outerR) / VS), x1 = (int)std::floor((center.x + outerR) / VS);
    const int y0 = (int)std::floor((center.y - outerR) / VS), y1 = (int)std::floor((center.y + outerR) / VS);
    const int z0 = (int)std::floor((center.z - outerR) / VS), z1 = (int)std::floor((center.z + outerR) / VS);

    // Blast-wave propagation by pressure rays. The wave leaves the blast in every direction; a ray
    // loses strength in what it passes through (a thick wall shields what is behind it, a thin
    // partition or a window barely slows it, an opening lets it through) and damages the brittle
    // surfaces it meets in proportion to the pressure that is left. The number of rays is the
    // "Max Calculations" budget, so the cost is fixed whatever the size of the blast; the previous
    // per-voxel scan of the blast's bounding box used up that budget in its lowest layers and never
    // reached the rest of the volume.
    std::vector<Removed> colRem;
    {
        const int maxCalc = std::clamp(scd.maxCalculations, 200, 6000);
        const float kRayChance = 0.42f;   // calibrated (labtest P7) so a ray patch removes about what the old per-voxel odds did
        const float goldenAngle = 2.39996323f;
        const float spin = sicdRng_.f01() * 6.2831853f;
        std::unordered_set<uint64_t> seen;   // packed voxel keys already queued (a ray's cluster can overlap another's)
        seen.reserve(1024);
        auto queue = [&](int x, int y, int z, uint8_t v) {
            uint64_t k = packVoxel(x, y, z);
            if (!seen.insert(k).second) return;
            colRem.push_back({x, y, z, v});
        };
        for (int i = 0; i < maxCalc; ++i) {
            const float yy = 1.0f - 2.0f * ((float)i + 0.5f) / (float)maxCalc;
            const float rr = std::sqrt(std::max(0.0f, 1.0f - yy * yy));
            const float th = goldenAngle * (float)i + spin;
            const Vec3 dir(rr * std::cos(th), yy, rr * std::sin(th));
            float transmit = 1.0f;
            int lastX = INT32_MIN, lastY = INT32_MIN, lastZ = INT32_MIN;
            for (float t = 0.5f * VS; t <= outerR && transmit > 0.03f; t += VS) {
                const Vec3 p = center + dir * t;
                const int vx = (int)std::floor(p.x / VS), vy = (int)std::floor(p.y / VS), vz = (int)std::floor(p.z / VS);
                if (vx == lastX && vy == lastY && vz == lastZ) continue;
                lastX = vx; lastY = vy; lastZ = vz;
                const uint8_t v = world_.get(vx, vy, vz);
                if (!v) continue;
                const uint8_t mat = mt_.material[v];
                if (mat == MAT_FOUNDATION) break;   // the ground slab takes everything
                const float h = mt_.hardness[v];
                float absorb = 1.25f * h * std::sqrt(h);   // per voxel: ~0.05 plaster, ~0.6 concrete, ~1.0 reinforced concrete
                if (t >= innerR) {
                    const float falloff = 1.0f - (t - innerR) / std::max(0.25f, outerR - innerR);
                    const float mult = sicdMatMultiplier(mat);
                    const bool brittle = (mat == world::MAT_GLASS || mat == world::MAT_PLASTER || mat == world::MAT_FOLIAGE ||
                                          mat == world::MAT_PAPER_BOOKS || mat == world::MAT_CARDBOARD || mat == world::MAT_TEXTILE_THIN ||
                                          mat == world::MAT_PLASTIC_THIN || mat == world::MAT_ROOF_TILE);
                    const float chance = kRayChance * (brittle ? 0.65f : 0.14f) * falloff * transmit * mult * std::clamp(power, 0.3f, 2.5f);
                    if (sicdRng_.f01() < chance) {
                        // one ray stands for the patch of surface between it and its neighbours
                        const float spacing = std::sqrt(12.566371f * t * t / (float)maxCalc);
                        const int k = std::clamp((int)std::floor(spacing / (2.0f * VS)), 0, 3);
                        for (int dz = -k; dz <= k; ++dz)
                            for (int dy = -k; dy <= k; ++dy)
                                for (int dx = -k; dx <= k; ++dx) {
                                    const uint8_t nv = world_.get(vx + dx, vy + dy, vz + dz);
                                    if (nv && mt_.material[nv] != MAT_FOUNDATION && (dx == 0 && dy == 0 && dz == 0 ? true : mt_.material[nv] == mat))
                                        queue(vx + dx, vy + dy, vz + dz, nv);
                                }
                        absorb *= 0.25f;   // a surface that has just broken lets most of the wave through
                    }
                }
                transmit *= std::exp(-absorb);
            }
        }
    }

    if (!colRem.empty()) {
        { WhyScope w(*this, VoxelLedger::Sicd); removeVoxels(colRem, center, outerR, 4.0f + 2.5f * radius, false); }
        onWorldCarved(Vec3((float)x0, (float)y0, (float)z0), Vec3((float)x1, (float)y1, (float)z1));
    }

    // SICD Dust Unsettling + Particle Budget (MaxParticles * ParticleMultiplier)
    if (scd.dustUnsettling && settings_.effects.effectiveDust() > 0) {
        FxEvent de;
        de.type = FxType::Dust;
        de.pos = center + Vec3(0, radius * 0.35f, 0);
        de.size = std::min(6.0f, outerR * 0.45f);
        de.count = std::clamp(scd.maxParticles * scd.particleMultiplier / 10, 4, 48);
        fx_.push_back(de);
    }

    if (scd.maxParticles > 0 && settings_.effects.effectiveDebris() > 0) {
        int want = std::min((int)colRem.size(), std::max(1, (scd.maxParticles * scd.particleMultiplier) / 12));
        for (int i = 0; i < want; ++i) {
            const Removed& r = colRem[(size_t)((i * 2654435761u) % colRem.size())];
            Vec3 pos((r.x + 0.5f) * VS, (r.y + 0.5f) * VS, (r.z + 0.5f) * VS);
            Vec3 dir = normalize(pos - center + Vec3(0, 0.4f, 0));
            spawnDebrisFromVoxel(pos, r.pal, dir * sicdRng_.range(3.0f, 10.0f), VS * 0.85f);
        }
    }

    // Wake sleeping bodies within collateral blast wave if Sleep Control is active
    if (scd.sleepControl) {
        for (auto& kv : bodies_) {
            VoxelBody& b = *kv.second;
            Vec3 wp = b.toWorld(b.mass.com);
            if (length(wp - center) <= outerR * 1.15f) {
                phys_.system().GetBodyInterface().ActivateBody(b.body);
                b.active = true; b.sleepTime = 0.0f;
            }
        }
    }
}

void Destruction::processSicdBatch(float dt) {
    const SicdSettings& scd = settings_.sicd;
    if (!scd.enabled || dt <= 0.0f) return;
    if (sicdLastSeed_ != scd.seed) {
        sicdLastSeed_ = scd.seed;
        sicdRng_ = Rng((uint32_t)scd.seed);
    }
    sicdAccum_ += dt * 1000.0f;
    if (scd.updateTimeMs > 0 && sicdAccum_ < (float)scd.updateTimeMs) return;
    sicdAccum_ = 0.0f;

    const float procR2 = (float)(scd.processDistance * scd.processDistance);
    const float searchR = (float)std::max(1, scd.groundedSearchDist);
    int calcs = 0;
    const int maxCalc = std::max(200, scd.maxCalculations);
    std::vector<Removed> crushed;

    for (auto& kv : bodies_) {
        if (calcs >= maxCalc) break;
        VoxelBody& b = *kv.second;
        Vec3 wp = b.toWorld(b.mass.com);
        if (length2(wp - sicdFocus_) > procR2) continue;

        // Experimental sleeping debris control: settle tiny slow debris early, wake bodies near blasts
        if (scd.sleepControl) {
            if (b.active && b.mass.mass < (float)scd.minBodyMass * 0.45f && length2(b.vel) < 0.04f && b.age > 2.0f) {
                phys_.system().GetBodyInterface().DeactivateBody(b.body);
                b.active = false;
                continue;
            }
            if (!b.active && (time_ - sicdLastBlastTime_) < 0.6f && length(wp - sicdLastBlastPos_) < searchR * 3.5f) {
                phys_.system().GetBodyInterface().ActivateBody(b.body);
                b.active = true; b.sleepTime = 0.0f;
            }
        }

        if (!b.active || b.mass.mass < (float)scd.minBodyMass) continue;

        // Heavy body weight-on-structure collapse check
        if (b.mass.mass >= (float)scd.minCollapseMass) {
            float effWeight = b.mass.mass / (float)std::max(10, scd.groundedWeightReduction);
            if (effWeight >= 1.2f && (length2(b.vel) > 0.25f || restsOnStatic(b))) {
                int cx = (int)std::floor(wp.x / VS);
                int cy = (int)std::floor((wp.y - std::max(0.5f, (0.5f * b.grid.sy * b.grid.vs))) / VS);
                int cz = (int)std::floor(wp.z / VS);
                int ir = std::clamp((int)std::ceil(searchR / VS), 1, 6);
                for (int dy = -2; dy <= 0 && calcs < maxCalc; ++dy) {
                    for (int dz = -ir; dz <= ir && calcs < maxCalc; dz += 2) {
                        for (int dx = -ir; dx <= ir && calcs < maxCalc; dx += 2) {
                            ++calcs;
                            uint8_t v = world_.get(cx + dx, cy + dy, cz + dz);
                            if (!v) continue;
                            uint8_t mat = mt_.material[v];
                            if (mat == MAT_FOUNDATION) continue;
                            float strength = std::max(0.05f, mt_.strength[v]);
                            float mult = sicdMatMultiplier(mat);
                            if (effWeight * mult > strength * 4.5f && sicdRng_.f01() < 0.35f) {
                                crushed.push_back({cx + dx, cy + dy, cz + dz, v});
                            }
                        }
                    }
                }
            }
        }
    }

    if (!crushed.empty()) {
        int mnx = crushed[0].x, mxx = crushed[0].x, mny = crushed[0].y, mxy = crushed[0].y, mnz = crushed[0].z, mxz = crushed[0].z;
        for (const Removed& r : crushed) {
            mnx = std::min(mnx, r.x); mxx = std::max(mxx, r.x);
            mny = std::min(mny, r.y); mxy = std::max(mxy, r.y);
            mnz = std::min(mnz, r.z); mxz = std::max(mxz, r.z);
        }
        Vec3 c((mnx + mxx + 1) * 0.5f * VS, (mny + mxy + 1) * 0.5f * VS, (mnz + mxz + 1) * 0.5f * VS);
        { WhyScope w(*this, VoxelLedger::Sicd); removeVoxels(crushed, c, searchR, 1.5f, scd.maxParticles > 0); }
        onWorldCarved(Vec3((float)mnx, (float)mny, (float)mnz), Vec3((float)mxx, (float)mxy, (float)mxz));
        if (scd.dustUnsettling && settings_.effects.effectiveDust() > 0) {
            FxEvent de;
            de.type = FxType::Dust;
            de.pos = c;
            de.size = std::min(3.5f, searchR);
            de.count = std::clamp(scd.maxParticles, 2, 20);
            fx_.push_back(de);
        }
    }
}

}  // namespace ag
