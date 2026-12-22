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
    transformOverrides_.clear();
    vehicleList_.clear();
    meshes_.clear();
    meshVer_.clear();
    mutableGrids_.clear();
    shapes_.clear();
    removed_.clear();
    removedCount_ = 0;
    const int n = (int)w.propTemplates.size();
    meshes_.resize(n);
    meshVer_.assign(n, 0);
    mutableGrids_.assign(n, VoxelGrid());
    shapes_.resize(n);
    vehicle_.assign(n, 0);
    for (int i = 0; i < n; ++i) {
        VoxelGrid g = templateGrid(i);
        meshGrid(g, mt.lut, meshes_[i]);
        const std::string& nm = w.propTemplates[i].name;
        bool veh = nm.rfind("sedan", 0) == 0 || nm.rfind("suv", 0) == 0 || nm.rfind("van", 0) == 0 ||
                   nm.rfind("pickup", 0) == 0 || nm.rfind("police", 0) == 0 || nm.rfind("taxi", 0) == 0 || nm == "bus" ||
                   nm.rfind("semi_tractor", 0) == 0 || nm.rfind("chassis_trailer", 0) == 0 || nm.rfind("man_tgx_trailer", 0) == 0 ||
                   nm.rfind("flatbed_truck", 0) == 0 || nm.rfind("reach_stacker", 0) == 0 ||
                   nm.rfind("forklift", 0) == 0 || nm.rfind("telehandler", 0) == 0 || nm.rfind("diesel_locomotive", 0) == 0 ||
                   nm.rfind("flatcar", 0) == 0 || nm.rfind("grain_hopper", 0) == 0;
        vehicle_[i] = veh;
        if (veh) vehicleList_.push_back(i);
        // Phase 18.2: Use exact 1:1 JPH::MeshShape for large non-vehicle StaticProps (ships, barges, giant structures)
        // so decks, stairs, rooms, doorways, and thin hulls never drop boxes or let the player fall through.
        bool builtExactMesh = false;
        if (!veh && w.propTemplates[i].solid >= 20000 && meshes_[i].idx.size() >= 3) {
            const float vs = w.propTemplates[i].voxelSize;
            JPH::VertexList verts;
            verts.reserve(meshes_[i].verts.size());
            for (const MeshVertex& v : meshes_[i].verts) verts.push_back(JPH::Float3(v.x * vs, v.y * vs, v.z * vs));
            JPH::IndexedTriangleList tris;
            tris.reserve(meshes_[i].idx.size() / 3);
            for (size_t k = 0; k + 2 < meshes_[i].idx.size(); k += 3)
                tris.push_back(JPH::IndexedTriangle(meshes_[i].idx[k], meshes_[i].idx[k + 1], meshes_[i].idx[k + 2], 0));
            JPH::MeshShapeSettings ms(std::move(verts), std::move(tris));
            ms.mActiveEdgeCosThresholdAngle = 0.996195f;
            JPH::ShapeSettings::ShapeResult sr = ms.Create();
            if (!sr.HasError()) {
                shapes_[i] = sr.Get();
                builtExactMesh = true;
                logf("props: exact MeshShape collider for '%s' (%u solid, %zu tris)",
                     nm.c_str(), w.propTemplates[i].solid, meshes_[i].idx.size() / 3);
            }
        }
        if (!builtExactMesh) {
            std::vector<BoxCollider> boxes;
            const int maxB = (w.propTemplates[i].solid >= 8000) ? 96 : 12;
            decomposeBoxes(g, maxB, boxes);
            MassInfo m = computeMass(g, mt);
            if (!boxes.empty()) shapes_[i] = makeBodyShape(boxes, m);
        }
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
    auto ov = transformOverrides_.find(i);
    if (ov != transformOverrides_.end()) {
        rot = ov->second.rot;
        Vec3 local(-t.pivotX * t.voxelSize, ov->second.yOffset, -t.pivotZ * t.voxelSize);
        return ov->second.pivot + rot.rotate(local);
    }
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

void Props::setInstanceTransform(uint32_t i, const Vec3& pivotWorld, const Quat& rot, float yOffset, Physics& physics) {
    if (!w_ || i >= w_->props.size() || (i < removed_.size() && removed_[i])) return;
    transformOverrides_[i] = TransformOverride{pivotWorld, rot, yOffset};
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
        const float effDrop = (p.templateId < w_->propTemplates.size() && w_->propTemplates[p.templateId].solid >= 20000) ? 145.0f : dropR;
        if (std::hypot(p.x - focus.x, p.z - focus.z) > effDrop) drop.push_back(kv.first);
    }
    for (uint32_t i : drop) {
        bi.RemoveBody(colliders_[i]);
        bi.DestroyBody(colliders_[i]);
        colliders_.erase(i);
    }
    // add near ones
    const float scanR = 120.0f;
    int c0x = (int)std::floor((focus.x - scanR) / kCell), c1x = (int)std::floor((focus.x + scanR) / kCell);
    int c0z = (int)std::floor((focus.z - scanR) / kCell), c1z = (int)std::floor((focus.z + scanR) / kCell);
    int added = 0;
    for (int cz = c0z; cz <= c1z; ++cz)
        for (int cx = c0x; cx <= c1x; ++cx) {
            auto it = grid_.find(packVoxel(cx, 0, cz));
            if (it == grid_.end()) continue;
            for (uint32_t i : it->second) {
                if (removed_[i] || colliders_.count(i)) continue;
                const auto& p = w_->props[i];
                const float effAdd = (p.templateId < w_->propTemplates.size() && w_->propTemplates[p.templateId].solid >= 20000) ? 120.0f : addR;
                if (std::hypot(p.x - focus.x, p.z - focus.z) > effAdd) continue;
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
    meshVer_.clear();
    mutableGrids_.clear();
    shapes_.clear();
    w_ = nullptr;
    mt_ = nullptr;
}

uint32_t Props::convert(uint32_t i, Destruction& d, Physics& physics, const Vec3& vel, const Vec3& angVel) {
    if (!w_ || i >= removed_.size() || removed_[i]) return 0;
    Quat r;
    Vec3 o = instanceOrigin(i, r);
    VoxelGrid g = templateGrid(w_->props[i].templateId);
    uint32_t bid = d.spawnBody(g, o, r, vel, angVel, 1);
    if (bid == 0) return 0;  // keep static prop intact if dynamic body spawn fails (never vanish!)
    auto it = colliders_.find(i);
    if (it != colliders_.end()) {
        physics.bi().RemoveBody(it->second);
        physics.bi().DestroyBody(it->second);
        colliders_.erase(it);
    }
    transformOverrides_.erase(i);
    removed_[i] = 1;
    removedCount_++;
    return bid;
}

bool Props::isLargeDestructible(int tid) const {
    if (!w_ || tid < 0 || tid >= (int)w_->propTemplates.size()) return false;
    return !isVehicle(tid) && w_->propTemplates[tid].solid >= 20000;
}

bool Props::carveAt(uint32_t i, const Vec3& worldPos, float radius, float power, Destruction& d, Physics& physics) {
    (void)power; (void)d;
    if (!w_ || !mt_ || i >= w_->props.size() || (i < removed_.size() && removed_[i])) return false;
    const int tid = (int)w_->props[i].templateId;
    if (!isLargeDestructible(tid)) return false;

    VoxelGrid& g = mutableGrids_[tid];
    if (g.v.empty()) {
        g = templateGrid(tid);
    }
    const float vs = g.vs;
    if (vs <= 1e-5f) return false;

    Quat rot;
    Vec3 origin = instanceOrigin(i, rot);
    Quat invRot(-rot.x, -rot.y, -rot.z, rot.w);
    Vec3 localM = invRot.rotate(worldPos - origin);
    const float lx = localM.x / vs;
    const float ly = localM.y / vs;
    const float lz = localM.z / vs;

    const float effR = std::max(0.25f, radius);
    const float rv = effR / vs;
    const float glassRv = (effR * 1.35f) / vs;
    const float r2 = rv * rv;
    const float gr2 = glassRv * glassRv;

    int x0 = std::max(0, (int)std::floor(lx - glassRv));
    int x1 = std::min(g.sx - 1, (int)std::ceil(lx + glassRv));
    int y0 = std::max(0, (int)std::floor(ly - glassRv));
    int y1 = std::min(g.sy - 1, (int)std::ceil(ly + glassRv));
    int z0 = std::max(0, (int)std::floor(lz - glassRv));
    int z1 = std::min(g.sz - 1, (int)std::ceil(lz + glassRv));
    if (x0 > x1 || y0 > y1 || z0 > z1) return false;

    int removed = 0;
    for (int y = y0; y <= y1; ++y) {
        float dy = (float)y + 0.5f - ly;
        float dy2 = dy * dy;
        for (int z = z0; z <= z1; ++z) {
            float dz = (float)z + 0.5f - lz;
            float dyz2 = dy2 + dz * dz;
            if (dyz2 > gr2) continue;
            size_t row = ((size_t)y * g.sz + (size_t)z) * g.sx;
            for (int x = x0; x <= x1; ++x) {
                uint8_t val = g.v[row + (size_t)x];
                if (val == 0) continue;
                float dx = (float)x + 0.5f - lx;
                float d2 = dx * dx + dyz2;
                bool isGlass = (w_->palette[val].material == world::MAT_GLASS);
                if (d2 <= (isGlass ? gr2 : r2)) {
                    g.v[row + (size_t)x] = 0;
                    ++removed;
                }
            }
        }
    }
    if (removed == 0) return false;

    meshGrid(g, mt_->lut, meshes_[tid]);
    meshVer_[tid]++;

    if (meshes_[tid].idx.size() >= 3) {
        JPH::VertexList verts;
        verts.reserve(meshes_[tid].verts.size());
        for (const MeshVertex& v : meshes_[tid].verts) verts.push_back(JPH::Float3(v.x * vs, v.y * vs, v.z * vs));
        JPH::IndexedTriangleList tris;
        tris.reserve(meshes_[tid].idx.size() / 3);
        for (size_t k = 0; k + 2 < meshes_[tid].idx.size(); k += 3)
            tris.push_back(JPH::IndexedTriangle(meshes_[tid].idx[k], meshes_[tid].idx[k + 1], meshes_[tid].idx[k + 2], 0));
        JPH::MeshShapeSettings ms(std::move(verts), std::move(tris));
        ms.mActiveEdgeCosThresholdAngle = 0.996195f;
        JPH::ShapeSettings::ShapeResult sr = ms.Create();
        if (!sr.HasError()) {
            shapes_[tid] = sr.Get();
            auto cit = colliders_.find(i);
            if (cit != colliders_.end() && !cit->second.IsInvalid() && physics.bi().IsAdded(cit->second)) {
                physics.bi().SetShape(cit->second, shapes_[tid].GetPtr(), false, JPH::EActivation::DontActivate);
            }
        }
    }
    logf("props: carved %d voxels from ship/prop '%s' (r=%.2fm, meshVer=%u)",
         removed, w_->propTemplates[tid].name.c_str(), effR, meshVer_[tid]);
    return true;
}

void Props::blast(const Vec3& c, float radius, float power, Destruction& d, Physics& physics) {
    if (!w_) return;
    float reach = radius * 2.4f;
    // Scan wide enough so blasts on the bow/stern of a 63m ship still find the ship's center cell!
    float scanReach = std::max(reach, 48.0f);
    int c0x = (int)std::floor((c.x - scanReach) / kCell), c1x = (int)std::floor((c.x + scanReach) / kCell);
    int c0z = (int)std::floor((c.z - scanReach) / kCell), c1z = (int)std::floor((c.z + scanReach) / kCell);
    std::vector<uint32_t> hit;
    for (int cz = c0z; cz <= c1z; ++cz)
        for (int cx = c0x; cx <= c1x; ++cx) {
            auto it = grid_.find(packVoxel(cx, 0, cz));
            if (it == grid_.end()) continue;
            for (uint32_t i : it->second) {
                if (removed_[i]) continue;
                const auto& p = w_->props[i];
                const int tid = (int)p.templateId;
                const world::PropTemplate& t = w_->propTemplates[tid];
                if (isLargeDestructible(tid)) {
                    // Exact oriented-box distance from blast center to ship hull!
                    Quat rot;
                    Vec3 origin = instanceOrigin(i, rot);
                    Quat invRot(-rot.x, -rot.y, -rot.z, rot.w);
                    Vec3 lc = invRot.rotate(c - origin);
                    float wx = (float)t.sx * t.voxelSize;
                    float wy = (float)t.sy * t.voxelSize;
                    float wz = (float)t.sz * t.voxelSize;
                    float dx = std::max({0.0f, -lc.x, lc.x - wx});
                    float dy = std::max({0.0f, -lc.y, lc.y - wy});
                    float dz = std::max({0.0f, -lc.z, lc.z - wz});
                    float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (dist <= radius * 1.45f) {
                        carveAt(i, c, radius * 1.15f, power, d, physics);
                    }
                    continue;
                }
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
