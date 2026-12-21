#include "game/Props.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/Log.h"

namespace ag {

VoxelGrid Props::templateGrid(int tid) const {
    const world::PropTemplate& t = w_->propTemplates[tid];
    VoxelGrid g;
    g.vs = t.voxelSize;
    g.resize(t.sx, t.sy, t.sz);
    std::memcpy(g.v.data(), t.voxels.data(), std::min(g.v.size(), t.voxels.size()));
    return g;
}

void Props::init(const world::World& w, const MaterialTables& mt) {
    w_ = &w;
    mt_ = &mt;
    grid_.clear();
    colliders_.clear();
    vehicleList_.clear();
    meshes_.clear();
    shapes_.clear();
    removed_.clear();
    removedCount_ = 0;
    const int n = (int)w.propTemplates.size();
    meshes_.resize(n);
    shapes_.resize(n);
    vehicle_.assign(n, 0);
    for (int i = 0; i < n; ++i) {
        VoxelGrid g = templateGrid(i);
        meshGrid(g, mt.lut, meshes_[i]);
        std::vector<BoxCollider> boxes;
        decomposeBoxes(g, 12, boxes);
        MassInfo m = computeMass(g, mt);
        if (!boxes.empty()) shapes_[i] = makeBodyShape(boxes, m);
        const std::string& nm = w.propTemplates[i].name;
        bool veh = nm.rfind("sedan", 0) == 0 || nm.rfind("suv", 0) == 0 || nm.rfind("van", 0) == 0 ||
                   nm.rfind("pickup", 0) == 0 || nm.rfind("police", 0) == 0 || nm.rfind("taxi", 0) == 0 || nm == "bus" ||
                   nm.rfind("semi_tractor", 0) == 0 || nm.rfind("chassis_trailer", 0) == 0 || nm.rfind("man_tgx_trailer", 0) == 0 ||
                   nm.rfind("flatbed_truck", 0) == 0 || nm.rfind("reach_stacker", 0) == 0 ||
                   nm.rfind("forklift", 0) == 0 || nm.rfind("diesel_locomotive", 0) == 0 ||
                   nm.rfind("flatcar", 0) == 0 || nm.rfind("grain_hopper", 0) == 0;
        vehicle_[i] = veh;
        if (veh) vehicleList_.push_back(i);
    }
    removed_.assign(w.props.size(), 0);
    for (uint32_t i = 0; i < w.props.size(); ++i) {
        const auto& p = w.props[i];
        int cx = (int)std::floor(p.x / kCell), cz = (int)std::floor(p.z / kCell);
        grid_[packVoxel(cx, 0, cz)].push_back(i);
    }
    logf("props: %d templates (%zu vehicles), %zu instances", n, vehicleList_.size(), w.props.size());
}

Vec3 Props::instanceOrigin(uint32_t i, Quat& rot) const {
    const auto& p = w_->props[i];
    const world::PropTemplate& t = w_->propTemplates[p.templateId];
    rot = Quat::axisAngle(Vec3(0, 1, 0), p.yaw);
    Vec3 local(-t.pivotX * t.voxelSize, 0, -t.pivotZ * t.voxelSize);
    return Vec3(p.x, p.y, p.z) + rot.rotate(local);
}

Mat4 Props::instanceModel(uint32_t i) const {
    Quat r;
    Vec3 o = instanceOrigin(i, r);
    const world::PropTemplate& t = w_->propTemplates[w_->props[i].templateId];
    return Mat4::translation(o) * Mat4::rotation(r) * Mat4::scale(Vec3(t.voxelSize));
}


void Props::moveInstance(uint32_t i, float oldX, float oldZ, float /*newX*/, float /*newY*/, float /*newZ*/, float /*newYaw*/, Physics& physics) {
    if (!w_ || i >= w_->props.size() || (i < removed_.size() && removed_[i])) return;
    const auto& p = w_->props[i];
    int oldCx = (int)std::floor(oldX / kCell), oldCz = (int)std::floor(oldZ / kCell);
    int newCx = (int)std::floor(p.x / kCell), newCz = (int)std::floor(p.z / kCell);
    if (oldCx != newCx || oldCz != newCz) {
        auto it = grid_.find(packVoxel(oldCx, 0, oldCz));
        if (it != grid_.end()) {
            auto& v = it->second;
            v.erase(std::remove(v.begin(), v.end(), i), v.end());
        }
        grid_[packVoxel(newCx, 0, newCz)].push_back(i);
    }
    auto cit = colliders_.find(i);
    if (cit != colliders_.end() && !cit->second.IsInvalid()) {
        Quat r;
        Vec3 o = instanceOrigin(i, r);
        physics.bi().SetPositionAndRotation(cit->second, toJR(o), toJ(r), JPH::EActivation::DontActivate);
    }
}

int Props::instanceFromUserData(uint64_t ud) const {
    if (tagOf(ud) != BodyTag::StaticProp) return -1;
    return (int)idOf(ud);
}

int Props::update(const Vec3& focus, Physics& physics) {
    if (!w_) return 0;
    const float addR = 70.0f, dropR = 95.0f;
    auto& bi = physics.bi();
    // drop far colliders
    std::vector<uint32_t> drop;
    for (auto& kv : colliders_) {
        const auto& p = w_->props[kv.first];
        if (std::hypot(p.x - focus.x, p.z - focus.z) > dropR) drop.push_back(kv.first);
    }
    for (uint32_t i : drop) {
        bi.RemoveBody(colliders_[i]);
        bi.DestroyBody(colliders_[i]);
        colliders_.erase(i);
    }
    // add near ones
    int c0x = (int)std::floor((focus.x - addR) / kCell), c1x = (int)std::floor((focus.x + addR) / kCell);
    int c0z = (int)std::floor((focus.z - addR) / kCell), c1z = (int)std::floor((focus.z + addR) / kCell);
    int added = 0;
    for (int cz = c0z; cz <= c1z; ++cz)
        for (int cx = c0x; cx <= c1x; ++cx) {
            auto it = grid_.find(packVoxel(cx, 0, cz));
            if (it == grid_.end()) continue;
            for (uint32_t i : it->second) {
                if (removed_[i] || colliders_.count(i)) continue;
                const auto& p = w_->props[i];
                if (std::hypot(p.x - focus.x, p.z - focus.z) > addR) continue;
                if (!shapes_[p.templateId]) continue;
                if (added >= 64) return added;   // spread the work over frames
                Quat r;
                Vec3 o = instanceOrigin(i, r);
                JPH::BodyCreationSettings s(shapes_[p.templateId].GetPtr(), toJR(o), toJ(r), JPH::EMotionType::Static,
                                            Layers::STATIC);
                s.mUserData = makeUserData(BodyTag::StaticProp, i);
                s.mFriction = 0.7f;
                JPH::BodyID id = bi.CreateAndAddBody(s, JPH::EActivation::DontActivate);
                if (id.IsInvalid()) return added;
                colliders_[i] = id;
                ++added;
            }
        }
    return added;
}

void Props::shutdown(Physics& physics) {
    auto& bi = physics.bi();
    for (auto& kv : colliders_) {
        if (!kv.second.IsInvalid() && bi.IsAdded(kv.second)) {
            bi.RemoveBody(kv.second);
            bi.DestroyBody(kv.second);
        }
    }
    colliders_.clear();
    grid_.clear();
    removed_.clear();
    removedCount_ = 0;
    vehicleList_.clear();
    vehicle_.clear();
    meshes_.clear();
    shapes_.clear();
    w_ = nullptr;
    mt_ = nullptr;
}

uint32_t Props::convert(uint32_t i, Destruction& d, Physics& physics, const Vec3& vel, const Vec3& angVel) {
    if (!w_ || i >= removed_.size() || removed_[i]) return 0;
    auto it = colliders_.find(i);
    if (it != colliders_.end()) {
        physics.bi().RemoveBody(it->second);
        physics.bi().DestroyBody(it->second);
        colliders_.erase(it);
    }
    removed_[i] = 1;
    removedCount_++;
    Quat r;
    Vec3 o = instanceOrigin(i, r);
    VoxelGrid g = templateGrid(w_->props[i].templateId);
    return d.spawnBody(g, o, r, vel, angVel, 1);
}

void Props::blast(const Vec3& c, float radius, float power, Destruction& d, Physics& physics) {
    if (!w_) return;
    float reach = radius * 2.4f;
    int c0x = (int)std::floor((c.x - reach) / kCell), c1x = (int)std::floor((c.x + reach) / kCell);
    int c0z = (int)std::floor((c.z - reach) / kCell), c1z = (int)std::floor((c.z + reach) / kCell);
    std::vector<uint32_t> hit;
    for (int cz = c0z; cz <= c1z; ++cz)
        for (int cx = c0x; cx <= c1x; ++cx) {
            auto it = grid_.find(packVoxel(cx, 0, cz));
            if (it == grid_.end()) continue;
            for (uint32_t i : it->second) {
                if (removed_[i]) continue;
                const auto& p = w_->props[i];
                const world::PropTemplate& t = w_->propTemplates[p.templateId];
                Vec3 centre(p.x, p.y + t.sy * t.voxelSize * 0.4f, p.z);
                float dist = length(centre - c);
                bool tree = t.name.rfind("palm", 0) == 0 || t.name.rfind("pine", 0) == 0 || t.name.rfind("broadleaf", 0) == 0;
                if (dist < (tree ? radius * 1.3f : reach)) hit.push_back(i);
            }
        }
    Rng rng((uint32_t)(c.x * 13 + c.z * 7));
    for (uint32_t i : hit) {
        const auto& p = w_->props[i];
        Vec3 r = Vec3(p.x, p.y + 0.8f, p.z) - c;
        float dist = std::max(0.5f, length(r));
        float f = std::max(0.0f, 1.0f - dist / reach);
        Vec3 dir = normalize(normalize(r) + Vec3(0, 0.6f, 0));
        Vec3 vel = dir * (22.0f * power * f + 2.0f);
        Vec3 ang = rng.unitSphere() * (6.0f * f);
        convert(i, d, physics, vel, ang);
    }
}

void Props::visible(const Vec3& cam, float radius, std::vector<PropDraw>& out) const {
    out.clear();
    if (!w_) return;
    int c0x = (int)std::floor((cam.x - radius) / kCell), c1x = (int)std::floor((cam.x + radius) / kCell);
    int c0z = (int)std::floor((cam.z - radius) / kCell), c1z = (int)std::floor((cam.z + radius) / kCell);
    for (int cz = c0z; cz <= c1z; ++cz)
        for (int cx = c0x; cx <= c1x; ++cx) {
            auto it = grid_.find(packVoxel(cx, 0, cz));
            if (it == grid_.end()) continue;
            for (uint32_t i : it->second) {
                if (removed_[i]) continue;
                const auto& p = w_->props[i];
                float dx = p.x - cam.x, dz = p.z - cam.z;
                if (dx * dx + dz * dz > radius * radius) continue;
                out.push_back({p.templateId, instanceModel(i)});
            }
        }
}

}  // namespace ag
