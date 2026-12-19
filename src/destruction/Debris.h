// Lightweight debris fragments (single voxels / small chunks) simulated
// outside Jolt: gravity, drag, collision against static voxels and terrain,
// bouncing, rolling friction, settling, and fade-out. Capped by Debris Limit.
#pragma once

#include <algorithm>

#include <cstdint>
#include <vector>

#include "core/Math.h"

namespace ag {

class VoxelWorld;
class TerrainSystem;

struct Debris {
    Vec3 p, v;           // position (centre), velocity
    Quat q;              // orientation
    Vec3 w;              // angular velocity (rad/s)
    float size = 0.125f; // edge length (m) - matches world::kVoxelSize
    float life = 0;      // seconds alive
    float maxLife = 8;
    uint8_t palette = 1;
    uint8_t material = 1;
    uint8_t resting = 0;
    uint8_t burning = 0;
    float restTime = 0;
};

struct DebrisImpact { Vec3 p; float speed; uint8_t material; };

class DebrisSystem {
public:
    void setLimit(int n) { limit_ = n < 0 ? 0 : n; }
    int limit() const { return limit_; }
    // Adds a fragment; if over the limit the oldest resting (or oldest) fragment is replaced.
    void spawn(const Debris& d);
    void update(float dt, const VoxelWorld& world, const TerrainSystem& terrain, float seaLevel);
    const std::vector<Debris>& items() const { return items_; }
    std::vector<DebrisImpact>& impacts() { return impacts_; }   // loud bounces (for sounds), drained by game
    void clear() { items_.clear(); }
    void removeInBox(const Vec3& mn, const Vec3& mx) {
        items_.erase(std::remove_if(items_.begin(), items_.end(), [&](const Debris& d) {
            return d.p.x >= mn.x && d.p.x <= mx.x && d.p.y >= mn.y && d.p.y <= mx.y && d.p.z >= mn.z && d.p.z <= mx.z;
        }), items_.end());
    }
    // Pushes fragments away from an explosion centre.
    void blast(const Vec3& c, float radius, float impulse);

private:
    std::vector<Debris> items_;
    std::vector<DebrisImpact> impacts_;
    int limit_ = 300;
    Rng rng_{0xDEB815};
};

}  // namespace ag
