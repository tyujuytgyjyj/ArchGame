#include "destruction/Debris.h"

#include <algorithm>
#include <cmath>

#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

namespace ag {

void DebrisSystem::spawn(const Debris& d) {
    if (limit_ <= 0) return;
    if ((int)items_.size() < limit_) { items_.push_back(d); return; }
    // replace the oldest resting fragment, otherwise the oldest one
    int best = -1;
    float bestScore = -1;
    for (int i = 0; i < (int)items_.size(); ++i) {
        float s = items_[i].life / items_[i].maxLife + (items_[i].resting ? 2.0f : 0.0f);
        if (s > bestScore) { bestScore = s; best = i; }
    }
    if (best >= 0) items_[best] = d;
}

void DebrisSystem::blast(const Vec3& c, float radius, float impulse) {
    for (Debris& d : items_) {
        Vec3 r = d.p - c;
        float dist = length(r);
        if (dist > radius || dist < 1e-3f) continue;
        float k = impulse * (1.0f - dist / radius);
        d.v = d.v + r / dist * k + Vec3(0, k * 0.4f, 0);
        d.w = d.w + rng_.unitSphere() * (k * 2.0f);
        d.resting = 0;
        d.restTime = 0;
    }
}

static bool solidAt(const VoxelWorld& w, const TerrainSystem& t, const Vec3& p) {
    if (w.get((int)std::floor(p.x / VS), (int)std::floor(p.y / VS), (int)std::floor(p.z / VS))) return true;
    return p.y < t.height(p.x, p.z);
}

void DebrisSystem::update(float dt, const VoxelWorld& world, const TerrainSystem& terrain, float seaLevel) {
    if (limit_ < (int)items_.size()) items_.resize(limit_);
    const float g = 9.81f;
    for (size_t i = 0; i < items_.size();) {
        Debris& d = items_[i];
        d.life += dt;
        if (d.life > d.maxLife || d.p.y < -60.0f) {
            d = items_.back();
            items_.pop_back();
            continue;
        }
        if (d.resting) {
            // wake if the support vanished
            Vec3 below = d.p - Vec3(0, d.size * 0.5f + 0.06f, 0);
            if (!solidAt(world, terrain, below)) { d.resting = 0; d.restTime = 0; }
            else { ++i; continue; }
        }
        bool inWater = d.p.y < seaLevel;
        d.v.y -= g * dt * (inWater ? 0.25f : 1.0f);
        float drag = inWater ? 2.5f : 0.02f + 0.6f / std::max(0.05f, d.size * 8.0f) * 0.05f;
        d.v = d.v * std::max(0.0f, 1.0f - drag * dt);
        // sub-step so fast fragments do not tunnel through 25 cm voxels
        float speed = length(d.v);
        int steps = std::clamp((int)std::ceil(speed * dt / (VS * 0.5f)), 1, 8);
        float h = dt / steps;
        for (int s = 0; s < steps; ++s) {
            Vec3 np = d.p + d.v * h;
            if (!solidAt(world, terrain, np)) { d.p = np; continue; }
            // find which axis caused the collision
            Vec3 hitN(0, 0, 0);
            if (solidAt(world, terrain, Vec3(np.x, d.p.y, d.p.z))) hitN.x = d.v.x > 0 ? -1.0f : 1.0f;
            if (solidAt(world, terrain, Vec3(d.p.x, np.y, d.p.z))) hitN.y = d.v.y > 0 ? -1.0f : 1.0f;
            if (solidAt(world, terrain, Vec3(d.p.x, d.p.y, np.z))) hitN.z = d.v.z > 0 ? -1.0f : 1.0f;
            if (hitN.x == 0 && hitN.y == 0 && hitN.z == 0) hitN.y = 1.0f;
            float vn = std::fabs(dot(d.v, normalize(hitN)));
            if (vn > 4.0f && impacts_.size() < 64) impacts_.push_back({d.p, vn, d.material});
            const float restitution = 0.28f, friction = 0.55f;
            if (hitN.x != 0) { d.v.x = -d.v.x * restitution; d.v.y *= friction; d.v.z *= friction; }
            if (hitN.y != 0) { d.v.y = -d.v.y * restitution; d.v.x *= friction; d.v.z *= friction; }
            if (hitN.z != 0) { d.v.z = -d.v.z * restitution; d.v.x *= friction; d.v.y *= friction; }
            d.w = d.w * 0.6f + Vec3(d.v.z, 0, -d.v.x) * (1.0f / std::max(0.05f, d.size));
            // terrain penetration: lift out
            float th = terrain.height(d.p.x, d.p.z);
            if (d.p.y < th + d.size * 0.5f) d.p.y = th + d.size * 0.5f;
            break;
        }
        // orientation integrate
        float wl = length(d.w);
        if (wl > 1e-4f) d.q = normalize(Quat::axisAngle(d.w / wl, wl * dt) * d.q);
        d.w = d.w * std::max(0.0f, 1.0f - 0.8f * dt);
        // settle
        if (length(d.v) < 0.35f) {
            d.restTime += dt;
            if (d.restTime > 0.4f) {
                Vec3 below = d.p - Vec3(0, d.size * 0.5f + 0.06f, 0);
                if (solidAt(world, terrain, below)) { d.resting = 1; d.v = Vec3(); d.w = Vec3(); }
            }
        } else {
            d.restTime = 0;
        }
        ++i;
    }
}

}  // namespace ag
