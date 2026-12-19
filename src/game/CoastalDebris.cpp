#include "game/CoastalDebris.h"

#include <algorithm>
#include <cmath>

#include "destruction/BodyBuild.h"
#include "destruction/Destruction.h"
#include "game/FrameData.h"
#include "game/SandField.h"
#include "game/Simulation.h"
#include "game/WaterSim.h"
#include "voxel/TerrainSystem.h"
#include "world/WorldData.h"

namespace ag {
namespace {

inline uint32_t xorshift32(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

inline float rand01(uint32_t& s) {
    return (xorshift32(s) & 0xFFFFFF) / float(0x1000000);
}

inline float randRange(uint32_t& s, float lo, float hi) {
    return lo + (hi - lo) * rand01(s);
}

inline float hash2(float x, float z) {
    float d = x * 127.1f + z * 311.7f;
    float s = std::sin(d) * 43758.5453123f;
    return s - std::floor(s);
}

inline float vnoise2(float x, float z) {
    float ix = std::floor(x), iz = std::floor(z);
    float fx = x - ix, fz = z - iz;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uz = fz * fz * (3.0f - 2.0f * fz);
    float a = hash2(ix, iz);
    float b = hash2(ix + 1.0f, iz);
    float c = hash2(ix, iz + 1.0f);
    float d = hash2(ix + 1.0f, iz + 1.0f);
    return (a + (b - a) * ux) + ((c + (d - c) * ux) - (a + (b - a) * ux)) * uz;
}

// Matches Shaders.h swashLevel(xz) so floating/washing debris aligns with the rendered surf edge.
inline void evalSwash(float x, float z, float seaLevel, float timeS, float seaState, float& outY, float& outPhaseVel) {
    float ph = timeS * 0.41f + vnoise2(x * 0.025f, z * 0.025f) * 6.2831853f + vnoise2(x * 0.11f, z * 0.11f) * 1.5f;
    float s = std::sin(ph);
    float run = 0.5f + 0.5f * s;
    float amp = 0.42f + 0.35f * seaState;
    outY = seaLevel + 0.08f + amp * run * run;
    outPhaseVel = std::cos(ph);  // > 0: rising wave pushing ashore, < 0: receding backwash
}

inline float groundAt(const TerrainSystem& terrain, SandField* sand, float x, float z) {
    float y = terrain.height(x, z);
    if (sand) y += sand->offset(x, z);
    return y;
}

inline Vec2 shoreUphillDir(const TerrainSystem& terrain, float x, float z) {
    float gx = terrain.height(x + 1.0f, z) - terrain.height(x - 1.0f, z);
    float gz = terrain.height(x, z + 1.0f) - terrain.height(x, z - 1.0f);
    float len2 = gx * gx + gz * gz;
    if (len2 < 1e-6f) return Vec2(0.0f, 0.0f);
    float inv = 1.0f / std::sqrt(len2);
    return Vec2(gx * inv, gz * inv);
}

inline float itemDraft(uint8_t type) {
    switch (type) {
    case 0: return 0.006f;   // shell
    case 1: return 0.004f;   // seaweed
    case 3: return 0.015f;   // driftwood
    case 7: return 0.005f;   // kelp clump
    case 8: return 0.008f;   // starfish
    case 9: return 0.014f;   // conch
    case 10: return 0.012f;  // plastic bottle
    case 11: return 0.022f;  // buoy float
    case 12: return 0.016f;  // weird sponge
    default: return 0.010f;
    }
}

uint8_t findPaletteMat(const world::World& w, uint8_t preferred, uint8_t alt1, uint8_t alt2) {
    uint8_t fallback = 1;
    uint8_t matchAlt1 = 0, matchAlt2 = 0;
    for (size_t i = 1; i < w.palette.size(); ++i) {
        uint8_t m = w.palette[i].material;
        if (m == world::MAT_AIR) continue;
        if (fallback == 1) fallback = (uint8_t)i;
        if (m == preferred) return (uint8_t)i;
        if (!matchAlt1 && m == alt1) matchAlt1 = (uint8_t)i;
        if (!matchAlt2 && m == alt2) matchAlt2 = (uint8_t)i;
    }
    if (matchAlt1) return matchAlt1;
    if (matchAlt2) return matchAlt2;
    return fallback;
}

VoxelGrid buildLargeFlotsamGrid(int kind, uint8_t palWood, uint8_t palRubber, uint8_t palRust, uint8_t palPlastic) {
    VoxelGrid g;
    if (kind == 0) {
        // Driftwood log (irregular weathered timber)
        g.resize(12, 3, 4);
        for (int z = 0; z < g.sz; ++z)
            for (int y = 0; y < g.sy; ++y)
                for (int x = 0; x < g.sx; ++x) {
                    float dy = (y - 1.0f), dz = (z - 1.5f);
                    if (dy * dy + dz * dz <= 1.8f) {
                        if ((x == 0 || x == g.sx - 1) && ((z + y) & 1)) continue;
                        g.ref(x, y, z) = palWood;
                    }
                }
    } else if (kind == 1) {
        // Old car tire
        g.resize(6, 3, 6);
        for (int z = 0; z < g.sz; ++z)
            for (int y = 0; y < g.sy; ++y)
                for (int x = 0; x < g.sx; ++x) {
                    float dx = x - 2.5f, dz = z - 2.5f;
                    float r = std::sqrt(dx * dx + dz * dz);
                    if (r >= 1.2f && r <= 2.75f) g.ref(x, y, z) = palRubber;
                }
    } else if (kind == 2) {
        // Rusted coastal barrel
        g.resize(5, 7, 5);
        for (int z = 0; z < g.sz; ++z)
            for (int y = 0; y < g.sy; ++y)
                for (int x = 0; x < g.sx; ++x) {
                    float dx = x - 2.0f, dz = z - 2.0f;
                    float r = std::sqrt(dx * dx + dz * dz);
                    if (r <= 2.25f) g.ref(x, y, z) = palRust;
                }
    } else if (kind == 3) {
        // Damaged wooden crate
        g.resize(6, 5, 6);
        for (int z = 0; z < g.sz; ++z)
            for (int y = 0; y < g.sy; ++y)
                for (int x = 0; x < g.sx; ++x) {
                    bool shell = (x == 0 || x == g.sx - 1 || y == 0 || y == g.sy - 1 || z == 0 || z == g.sz - 1);
                    if (!shell) continue;
                    if (y == g.sy - 1 && x > 2 && z > 2) continue;  // broken corner
                    g.ref(x, y, z) = palWood;
                }
    } else {
        // Coastal buoy / float
        g.resize(4, 6, 4);
        for (int z = 0; z < g.sz; ++z)
            for (int y = 0; y < g.sy; ++y)
                for (int x = 0; x < g.sx; ++x) {
                    float dx = x - 1.5f, dz = z - 1.5f;
                    float r = std::sqrt(dx * dx + dz * dz);
                    if (r <= 1.7f) g.ref(x, y, z) = (y >= 4) ? palRust : palPlastic;
                }
    }
    return g;
}

}  // namespace

void CoastalDebris::init(Simulation& sim) {
    clear();
    const world::World& w = sim.data();
    palWood_ = findPaletteMat(w, world::MAT_WOOD, world::MAT_WOOD_PANEL, world::MAT_CARDBOARD);
    palRubber_ = findPaletteMat(w, world::MAT_RUBBER_PLASTIC, world::MAT_ASPHALT, world::MAT_PLASTIC_CASING);
    palRust_ = findPaletteMat(w, world::MAT_METAL_SHEET, world::MAT_STEEL, world::MAT_STEEL_TUBE);
    palPlastic_ = findPaletteMat(w, world::MAT_PLASTIC_CASING, world::MAT_FOAM_CUSHION, world::MAT_PLASTIC_THIN);
    initialized_ = true;
    seeded_ = false;
}

void CoastalDebris::clear() {
    for (auto& s : small_) s = SmallItem{};
    smallCursor_ = 0;
    largeBodyIds_.clear();
    seeded_ = false;
    smallSpawnAccum_ = 0.0f;
    largeSpawnAccum_ = 0.0f;
}

int CoastalDebris::activeSmallCount() const {
    int c = 0;
    for (const auto& s : small_)
        if (s.active) ++c;
    return c;
}

uint8_t CoastalDebris::pickSmallType(bool storm) {
    // Natural beach distribution:
    // ~55% seaweed & kelp (types 1, 7)
    // ~20% driftwood (type 3)
    // ~17% shells, starfish, conch, weird sponge (types 0, 8, 9, 12)
    // ~8% rare human flotsam (10 plastic bottle, 11 fishing buoy float) — slightly higher in storms
    float r = rand01(rngState_);
    float plasticCutoff = storm ? 0.88f : 0.92f;
    if (r < 0.30f) return 7;   // kelp clump
    if (r < 0.55f) return 1;   // seaweed strands
    if (r < 0.75f) return 3;   // driftwood
    if (r < 0.80f) return 0;   // scallop shell
    if (r < 0.84f) return 8;   // starfish
    if (r < 0.88f) return 9;   // spiral conch
    if (r < plasticCutoff) return 12;  // weird knobby sea sponge
    return (rand01(rngState_) < 0.65f) ? 10 : 11;  // crushed plastic bottle or fishing float
}

int CoastalDebris::allocSmallSlot(const Vec3& focus) {
    // First look for an inactive slot
    for (size_t k = 0; k < kMaxSmall; ++k) {
        size_t idx = (smallCursor_ + k) % kMaxSmall;
        if (!small_[idx].active) {
            smallCursor_ = (idx + 1) % kMaxSmall;
            return (int)idx;
        }
    }
    // Ring buffer full: prefer recycling the farthest (>115m) or oldest slot so nearby items don't pop
    int bestIdx = (int)smallCursor_;
    float bestScore = -1e9f;
    for (size_t k = 0; k < kMaxSmall; ++k) {
        const SmallItem& it = small_[k];
        float dx = it.p.x - focus.x, dz = it.p.z - focus.z;
        float dist2 = dx * dx + dz * dz;
        float score = (dist2 > 115.0f * 115.0f ? 1e6f : 0.0f) + it.age * 10.0f + dist2 * 0.01f;
        if (score > bestScore) {
            bestScore = score;
            bestIdx = (int)k;
        }
    }
    smallCursor_ = ((size_t)bestIdx + 1) % kMaxSmall;
    return bestIdx;
}

void CoastalDebris::seedInitialShoreline(const Vec3& focus, Simulation& sim, SandField* sand, float timeS) {
    const TerrainSystem& terrain = sim.terrain();
    const float seaLevel = sim.data().terrain.seaLevel;
    const float seaState = sim.waterSim().seaState();

    // Seed natural wrack-line clusters along the coast within 10..105m of focus
    int placed = 0;
    for (int attempt = 0; attempt < 2600 && placed < 260; ++attempt) {
        float ang = randRange(rngState_, 0.0f, 6.2831853f);
        float rad = std::sqrt(rand01(rngState_)) * 105.0f;
        float x = focus.x + std::cos(ang) * rad;
        float z = focus.z + std::sin(ang) * rad;
        float gy = groundAt(terrain, sand, x, z);
        if (gy < seaLevel - 0.15f || gy > seaLevel + 0.85f) continue;

        // Cluster along natural wrack bands using low-frequency noise
        float cl = vnoise2(x * 0.12f + 13.7f, z * 0.12f - 5.2f);
        if (cl < 0.42f) continue;

        int slot = allocSmallSlot(focus);
        SmallItem& it = small_[slot];
        it = SmallItem{};
        it.active = true;
        it.type = pickSmallType(false);
        it.p = Vec3(x, gy, z);
        it.yaw = randRange(rngState_, 0.0f, 6.2831853f);
        it.scale = randRange(rngState_, 0.85f, 1.45f);
        it.sink = (it.type == 3 || it.type == 12) ? randRange(rngState_, 0.005f, 0.025f) : randRange(rngState_, 0.0f, 0.008f);
        float swashY = 0.0f, pv = 0.0f;
        evalSwash(x, z, seaLevel, timeS, seaState, swashY, pv);
        it.wet = (gy < swashY + 0.25f) ? randRange(rngState_, 0.55f, 1.0f) : randRange(rngState_, 0.05f, 0.35f);
        ++placed;
    }
    seeded_ = true;
}

void CoastalDebris::spawnSmallFromWave(const Vec3& focus, Simulation& sim, SandField* sand, float timeS, bool stormOrWave) {
    const TerrainSystem& terrain = sim.terrain();
    const WaterSim& water = sim.waterSim();
    const float seaLevel = sim.data().terrain.seaLevel;
    const float seaState = water.seaState();

    for (int attempt = 0; attempt < 36; ++attempt) {
        float ang = randRange(rngState_, 0.0f, 6.2831853f);
        float rad = randRange(rngState_, 12.0f, 92.0f);
        float x = focus.x + std::cos(ang) * rad;
        float z = focus.z + std::sin(ang) * rad;
        float gy = groundAt(terrain, sand, x, z);
        if (gy < seaLevel - 0.65f || gy > seaLevel + 0.35f) continue;

        float swashY = 0.0f, pv = 0.0f;
        evalSwash(x, z, seaLevel, timeS, seaState, swashY, pv);
        float wSimY = water.surfaceYAt(x, z);
        float wDepth = water.depthAt(x, z);
        float waterY = (wDepth > 0.03f) ? std::max(swashY, wSimY) : swashY;

        // Must actually be in a rising wave or active water surge
        if (waterY <= gy + 0.03f) continue;
        if (!stormOrWave && pv < 0.05f && wDepth < 0.08f) continue;

        Vec2 up = shoreUphillDir(terrain, x, z);
        Vec2 wv = water.velocityAt(x, z);
        float push = stormOrWave ? randRange(rngState_, 1.2f, 2.8f) : randRange(rngState_, 0.55f, 1.35f);

        int slot = allocSmallSlot(focus);
        SmallItem& it = small_[slot];
        it = SmallItem{};
        it.active = true;
        it.type = pickSmallType(stormOrWave);
        it.p = Vec3(x, std::max(gy, waterY - itemDraft(it.type)), z);
        it.vel = Vec3(up.x * push + wv.x * 0.6f, 0.0f, up.y * push + wv.y * 0.6f);
        it.yaw = randRange(rngState_, 0.0f, 6.2831853f);
        it.scale = randRange(rngState_, 0.85f, 1.50f);
        it.wet = 1.0f;
        return;
    }
}

void CoastalDebris::spawnLargeFromWave(const Vec3& focus, Simulation& sim, SandField* sand) {
    Destruction& D = sim.destruction();
    // Prune destroyed bodies first
    largeBodyIds_.erase(
        std::remove_if(largeBodyIds_.begin(), largeBodyIds_.end(), [&](uint32_t id) { return D.body(id) == nullptr; }),
        largeBodyIds_.end());

    // Smart cap: recycle farthest (>95m) if at kMaxLarge
    if (largeBodyIds_.size() >= kMaxLarge) {
        int farIdx = -1;
        float farDist2 = 95.0f * 95.0f;
        for (size_t i = 0; i < largeBodyIds_.size(); ++i) {
            if (const VoxelBody* b = D.body(largeBodyIds_[i])) {
                float dx = b->pos.x - focus.x, dz = b->pos.z - focus.z;
                float d2 = dx * dx + dz * dz;
                if (d2 > farDist2) {
                    farDist2 = d2;
                    farIdx = (int)i;
                }
            }
        }
        if (farIdx < 0) return;  // all 25 are actively near the player; don't pop them
        if (const VoxelBody* fb = D.body(largeBodyIds_[farIdx])) D.damageBody(largeBodyIds_[farIdx], fb->pos, 6.0f, 80.0f);
        largeBodyIds_.erase(largeBodyIds_.begin() + farIdx);
    }

    const TerrainSystem& terrain = sim.terrain();
    const WaterSim& water = sim.waterSim();
    const float seaLevel = sim.data().terrain.seaLevel;

    for (int attempt = 0; attempt < 32; ++attempt) {
        float ang = randRange(rngState_, 0.0f, 6.2831853f);
        float rad = randRange(rngState_, 22.0f, 88.0f);
        float x = focus.x + std::cos(ang) * rad;
        float z = focus.z + std::sin(ang) * rad;
        float gy = groundAt(terrain, sand, x, z);
        if (gy < seaLevel - 1.1f || gy > seaLevel - 0.1f) continue;

        Vec2 up = shoreUphillDir(terrain, x, z);
        if (up.x == 0.0f && up.y == 0.0f) continue;

        int kind = (int)(xorshift32(rngState_) % 5);
        VoxelGrid g = buildLargeFlotsamGrid(kind, palWood_, palRubber_, palRust_, palPlastic_);
        float spawnY = std::max(gy + 0.15f, seaLevel + 0.05f);
        Vec3 origin(x - g.sx * g.vs * 0.5f, spawnY, z - g.sz * g.vs * 0.5f);
        Quat rot = Quat::axisAngle(Vec3(0, 1, 0), randRange(rngState_, 0.0f, 6.2831853f));
        Vec2 wv = water.velocityAt(x, z);
        Vec3 vel(up.x * 2.4f + wv.x * 0.5f, 0.35f, up.y * 2.4f + wv.y * 0.5f);
        Vec3 angVel(randRange(rngState_, -0.6f, 0.6f), randRange(rngState_, -0.8f, 0.8f), randRange(rngState_, -0.6f, 0.6f));

        uint32_t bid = D.spawnBody(g, origin, rot, vel, angVel, 1);
        if (bid != 0) largeBodyIds_.push_back(bid);
        return;
    }
}

void CoastalDebris::step(float dt, float timeS, const Vec3& focus, Simulation& sim, SandField* sand) {
    if (!initialized_ || dt <= 0.0f) return;
    dt = std::min(dt, 0.05f);

    if (!seeded_) seedInitialShoreline(focus, sim, sand, timeS);

    const TerrainSystem& terrain = sim.terrain();
    const WaterSim& water = sim.waterSim();
    const float seaLevel = sim.data().terrain.seaLevel;
    const float seaState = water.seaState();
    const bool stormOrTsunami = (seaState >= 0.45f) || water.stats().macroTsunamiActive || (water.rainIntensity() >= 0.4f);

    // Dynamic wave spawning
    float smallInterval = stormOrTsunami ? 0.55f : 2.1f;
    smallSpawnAccum_ += dt;
    while (smallSpawnAccum_ >= smallInterval) {
        smallSpawnAccum_ -= smallInterval;
        int burst = stormOrTsunami ? 2 : 1;
        for (int b = 0; b < burst; ++b)
            spawnSmallFromWave(focus, sim, sand, timeS, stormOrTsunami);
    }

    if (stormOrTsunami) {
        largeSpawnAccum_ += dt;
        if (largeSpawnAccum_ >= 5.5f) {
            largeSpawnAccum_ = 0.0f;
            spawnLargeFromWave(focus, sim, sand);
        }
    }

    // Step active small debris near the camera/focus
    for (size_t i = 0; i < kMaxSmall; ++i) {
        SmallItem& it = small_[i];
        if (!it.active) continue;
        it.age += dt;

        float dx = it.p.x - focus.x, dz = it.p.z - focus.z;
        if (dx * dx + dz * dz > 125.0f * 125.0f) continue;

        float gy = groundAt(terrain, sand, it.p.x, it.p.z);
        float swashY = 0.0f, pv = 0.0f;
        evalSwash(it.p.x, it.p.z, seaLevel, timeS, seaState, swashY, pv);

        float wDepth = water.depthAt(it.p.x, it.p.z);
        float waterY = swashY;
        if (wDepth > 0.02f) waterY = std::max(waterY, water.surfaceYAt(it.p.x, it.p.z));

        bool inAir = (it.p.y > std::max(gy, waterY) + 0.06f);
        bool submerged = !inAir && (waterY > gy + 0.015f);

        if (submerged) {
            float targetY = waterY - itemDraft(it.type);
            it.p.y += (targetY - it.p.y) * std::min(1.0f, dt * 8.0f);
            it.vel.y = 0.0f;

            Vec2 up = shoreUphillDir(terrain, it.p.x, it.p.z);
            Vec2 wv = water.velocityAt(it.p.x, it.p.z);
            // Rising wave pushes ashore; receding backwash pulls lightly seaward (leaves wrack stranded!)
            float surgePush = (pv > 0.0f) ? (pv * (0.45f + 0.65f * seaState)) : (pv * 0.16f);
            float targetVx = up.x * surgePush + wv.x * 0.55f;
            float targetVz = up.y * surgePush + wv.y * 0.55f;
            float drag = std::min(1.0f, dt * 3.5f);
            it.vel.x += (targetVx - it.vel.x) * drag;
            it.vel.z += (targetVz - it.vel.z) * drag;

            it.yaw += (0.4f * std::sin(timeS * 1.7f + (float)i) + (wv.x + wv.y) * 0.15f) * dt;
            it.tilt += (0.14f * std::sin(timeS * 2.8f + (float)i * 1.3f) - it.tilt) * std::min(1.0f, dt * 5.0f);
            it.wet = std::min(1.0f, it.wet + dt * 4.0f);
        } else {
            // Gravity + sand settling / crater fall
            it.vel.y -= 9.81f * dt;
            it.p.y += it.vel.y * dt;
            if (it.p.y <= gy) {
                it.p.y = gy;
                it.vel.y = 0.0f;
                float fric = std::exp(-dt * 8.5f);
                it.vel.x *= fric;
                it.vel.z *= fric;
                it.tilt *= std::exp(-dt * 4.5f);
            }
            it.wet = std::max(0.0f, it.wet - dt * 0.035f);
        }

        it.p.x += it.vel.x * dt;
        it.p.z += it.vel.z * dt;
    }
}

void CoastalDebris::emit(FrameData& f, const Vec3& camPos) const {
    for (size_t i = 0; i < kMaxSmall; ++i) {
        const SmallItem& it = small_[i];
        if (!it.active) continue;
        float dx = it.p.x - camPos.x, dz = it.p.z - camPos.z;
        if (dx * dx + dz * dz > 110.0f * 110.0f) continue;
        if (f.scatter.size() >= 13500) break;

        ScatterDraw d;
        d.p = it.p;
        d.yaw = it.yaw;
        d.scale = it.scale;
        d.type = it.type;
        d.tilt = it.tilt;
        d.sink = it.sink;
        d.wet = it.wet;
        f.scatter.push_back(d);
    }
}

void CoastalDebris::onBlast(const Vec3& center, float radius, float power) {
    float rMax = radius * 1.5f;
    float r2 = rMax * rMax;
    for (size_t i = 0; i < kMaxSmall; ++i) {
        SmallItem& it = small_[i];
        if (!it.active) continue;
        float dx = it.p.x - center.x, dz = it.p.z - center.z;
        float d2 = dx * dx + dz * dz;
        if (d2 > r2 || d2 < 1e-4f) continue;
        float d = std::sqrt(d2);
        float k = (1.0f - d / rMax) * std::min(2.5f, 0.6f + power * 0.5f);
        it.vel.x += (dx / d) * (5.5f * k);
        it.vel.z += (dz / d) * (5.5f * k);
        it.vel.y += 3.5f * k + 1.2f;
        it.tilt = 0.65f * k;
        it.sink = 0.0f;
    }
}

void CoastalDebris::onFootstep(float x, float z, float dirX, float dirZ, float speed) {
    if (speed < 0.8f) return;
    for (size_t i = 0; i < kMaxSmall; ++i) {
        SmallItem& it = small_[i];
        if (!it.active) continue;
        float dx = it.p.x - x, dz = it.p.z - z;
        float d2 = dx * dx + dz * dz;
        if (d2 > 0.30f * 0.30f) continue;
        it.vel.x += dirX * (speed * 0.25f) + dx * 1.2f;
        it.vel.z += dirZ * (speed * 0.25f) + dz * 1.2f;
        it.tilt = std::min(0.45f, it.tilt + 0.25f);
    }
}

}  // namespace ag
