#include "destruction/Vox3dBridge.h"
#include "core.h"

#include <algorithm>
#include <cmath>

#include "core/Log.h"
#include "destruction/Destruction.h"

namespace ag {

namespace {

b3FractureMaterial mapArchMaterialToVox3d(uint8_t matId) {
    // ArchGame material IDs: 1=concrete, 2=brick, 3=plaster/wood, 4=glass, 5=steel/metal, 6=stone/asphalt
    switch (matId) {
        case 2: return b3GetFractureMaterial(b3_fractureBrick);
        case 3: return b3GetFractureMaterial(b3_fractureWood);
        case 4: return b3GetFractureMaterial(b3_fractureGlass);
        case 5: return b3GetFractureMaterial(b3_fractureMetal);
        case 6: return b3GetFractureMaterial(b3_fractureStone);
        default: return b3GetFractureMaterial(b3_fractureConcrete);
    }
}

void applyTuning(b3WorldId wid, int quality) {
    b3FractureTuning t = b3DefaultFractureTuning();
    t.strengthScale = 1.0f;
    t.contactSmoothing = 0.35f;
    t.fractureRoughness = 1.25f;   // organic jagged concrete/masonry fracture surface
    t.settleSpeed = 45.0f;         // d'Alembert inertial relief handles moving/tilting bodies cleanly
    t.impactSpeed = 3.5f;
    t.impactBearing = 1.4f;
    t.impactRadius = 2;
    t.minFragment = 2;
    t.fractureHoldFrames = 2;
    t.warmupFrames = 1;
    t.analysisStride = (quality <= 0) ? 3 : (quality == 1 ? 2 : 1);
    t.maxDebris = 64;
    t.fractureEnabled = true;
    t.stressEnabled = true;
    t.contactStress = true;
    t.parallelAnalysis = false;
    b3World_SetFractureTuning(wid, t);
}

}  // namespace

Vox3dBridge::Vox3dBridge() = default;

Vox3dBridge::~Vox3dBridge() {
    shutdown();
}

void Vox3dBridge::init(float groundY) {
    shutdown();
    b3Vec3 g = {0.0f, -9.81f, 0.0f};
    worlds_[0] = vox3dShimCreateWorld(g);
    worlds_[1] = vox3dShimCreateWorld(g);
    b3World_EnableFracture(worlds_[0], 0.50f, groundY);  // Tier 0: 0.50 m macro-cells (2x2x2 voxels)
    b3World_EnableFracture(worlds_[1], 1.00f, groundY);  // Tier 1: 1.00 m macro-cells (4x4x4 voxels)
    applyTuning(worlds_[0], 0);
    applyTuning(worlds_[1], 0);
    lastQuality_ = 0;
    initialized_ = true;
}

void Vox3dBridge::shutdown() {
    if (!initialized_) return;
    tracked_.clear();
    b3ToArch_.clear();
    for (int i = 0; i < 2; ++i) {
        if (worlds_[i].index1 != 0) {
            vox3dShimDestroyWorld(worlds_[i]);
            worlds_[i] = {0, 0};
        }
    }
    stats_ = {};
    initialized_ = false;
}

void Vox3dBridge::registerBody(const VoxelBody& b, const MaterialTables& mt, int quality) {
    if (!initialized_ || b.tag != 0 || b.mass.voxels < 256) return;
    if (tracked_.count(b.id)) return;

    const int maxTracked = (quality <= 0) ? 16 : (quality == 1 ? 24 : 36);
    if ((int)tracked_.size() >= maxTracked) return;

    const int tier = (b.mass.voxels > 10000 || b.grid.sy >= 48) ? 1 : 0;
    const int step = (tier == 1) ? 4 : 2;
    const float cellSizeM = b.grid.vs * (float)step;

    int csx = (b.grid.sx + step - 1) / step;
    int csy = (b.grid.sy + step - 1) / step;
    int csz = (b.grid.sz + step - 1) / step;
    if (csx <= 0 || csy <= 0 || csz <= 0) return;

    std::vector<b3Vec3i> cells;
    cells.reserve(std::min<size_t>((size_t)csx * csy * csz, 3000));
    for (int cy = 0; cy < csy; ++cy) {
        int y0 = cy * step, y1 = std::min(b.grid.sy, y0 + step);
        for (int cz = 0; cz < csz; ++cz) {
            int z0 = cz * step, z1 = std::min(b.grid.sz, z0 + step);
            for (int cx = 0; cx < csx; ++cx) {
                int x0 = cx * step, x1 = std::min(b.grid.sx, x0 + step);
                bool occ = false;
                for (int y = y0; y < y1 && !occ; ++y)
                    for (int z = z0; z < z1 && !occ; ++z)
                        for (int x = x0; x < x1; ++x)
                            if (b.grid.at(x, y, z) != 0) { occ = true; break; }
                if (occ) cells.push_back({cx, cy, cz});
            }
        }
    }
    if (cells.size() < 4 || cells.size() > 6000) return;

    uint8_t domMat = mt.material[b.mass.dominantPalette];
    b3FractureMaterial fm = mapArchMaterialToVox3d(domMat);
    b3FractureDef fd = b3DefaultFractureDef();
    fd.velocity = {b.vel.x, b.vel.y, b.vel.z};
    fd.isStatic = false;
    fd.merge = true;

    b3WorldId wid = worlds_[tier];
    int pieceIdx = b3World_CreateFractureVoxels(wid, cells.data(), (int)cells.size(), fm, &fd);
    if (pieceIdx < 0) return;
    b3BodyId b3Bid = vox3dShimGetLastCreatedBody(wid);
    if (!b3Body_IsValid(b3Bid)) return;

    Tracked tr;
    tr.bodyId = b.id;
    tr.tier = tier;
    tr.step = step;
    tr.cellSizeM = cellSizeM;
    tr.b3Body = b3Bid;
    tr.originCell = cells[0];
    tr.cellCount = (int)cells.size();
    tr.csx = csx;
    tr.csy = csy;
    tr.csz = csz;

    tracked_[b.id] = tr;
    b3ToArch_[packB3Body(b3Bid)] = b.id;
}

void Vox3dBridge::unregisterBody(uint32_t bodyId) {
    auto it = tracked_.find(bodyId);
    if (it == tracked_.end()) return;
    b3ToArch_.erase(packB3Body(it->second.b3Body));
    if (b3Body_IsValid(it->second.b3Body)) {
        vox3dShimDestroyBody(it->second.b3Body);
    }
    tracked_.erase(it);
}

void Vox3dBridge::step(float dt, int quality,
                       const std::unordered_map<uint32_t, std::unique_ptr<VoxelBody>>& bodies,
                       const std::unordered_set<uint32_t>& waitingIds,
                       const std::vector<ContactEvent>& contacts,
                       Physics& phys,
                       std::vector<Vox3dCutResult>& outCuts) {
    outCuts.clear();
    if (!initialized_ || tracked_.empty() || dt <= 1e-5f) return;

    if (quality != lastQuality_) {
        applyTuning(worlds_[0], quality);
        applyTuning(worlds_[1], quality);
        lastQuality_ = quality;
    }

    uint64_t t0 = b3GetTicks();
    vox3dShimClearContacts(worlds_[0]);
    vox3dShimClearContacts(worlds_[1]);

    auto& bi = phys.bi();
    int totalCells = 0;

    // 1. Sync live Jolt rigid-body state into Vox3D proxy bodies
    std::vector<uint32_t> stale;
    for (auto& kv : tracked_) {
        Tracked& tr = kv.second;
        auto bit = bodies.find(tr.bodyId);
        if (bit == bodies.end() || !b3Body_IsValid(tr.b3Body)) {
            stale.push_back(tr.bodyId);
            continue;
        }
        const VoxelBody& vb = *bit->second;
        bool isWaiting = waitingIds.count(vb.id) > 0 || vb.rebuildPending;
        Vec3 g0Local(((float)tr.originCell.x + 0.5f) * tr.cellSizeM,
                     ((float)tr.originCell.y + 0.5f) * tr.cellSizeM,
                     ((float)tr.originCell.z + 0.5f) * tr.cellSizeM);
        Vec3 curPos = fromJ(bi.GetPosition(vb.body));
        Quat curRot = fromJ(bi.GetRotation(vb.body));
        Vec3 curVel = fromJ(bi.GetLinearVelocity(vb.body));
        Vec3 angVel = fromJ(bi.GetAngularVelocity(vb.body));
        bool isActive = bi.IsActive(vb.body);
        Vec3 originW = curPos + curRot.rotate(g0Local);
        Vec3 comW = curPos + curRot.rotate(vb.mass.com);

        b3WorldTransform xf;
        xf.p = {(double)originW.x, (double)originW.y, (double)originW.z};
        xf.q = {curRot.x, curRot.y, curRot.z, curRot.w};
        b3Pos wcom = {(double)comW.x, (double)comW.y, (double)comW.z};
        const float* I = vb.mass.inertia;
        float minI = std::max(1.0f, vb.mass.mass * 0.01f);
        b3Mat33 inertia = {
            {std::max(I[0], minI), I[1], I[2]},
            {I[3], std::max(I[4], minI), I[5]},
            {I[6], I[7], std::max(I[8], minI)}
        };
        vox3dShimSyncBody(tr.b3Body, xf, {curVel.x, curVel.y, curVel.z},
                          {angVel.x, angVel.y, angVel.z}, wcom, vb.mass.mass, inertia,
                          isActive && !isWaiting);
        totalCells += tr.cellCount;
    }
    for (uint32_t id : stale) unregisterBody(id);

    // 2. Push live Jolt contacts (impacts + resting support reactions) into Vox3D
    std::unordered_map<uint32_t, int> restCnt;
    for (const ContactEvent& ce : contacts) {
        if (!ce.resting) continue;
        if (tagOf(ce.udA) == BodyTag::VoxelBody) restCnt[(uint32_t)idOf(ce.udA)]++;
        if (tagOf(ce.udB) == BodyTag::VoxelBody) restCnt[(uint32_t)idOf(ce.udB)]++;
    }
    for (const ContactEvent& ce : contacts) {
        auto pushFor = [&](uint64_t selfUd, uint64_t otherUd, float selfMass, float otherMass, Vec3 normSelfToOther) {
            if (tagOf(selfUd) != BodyTag::VoxelBody) return;
            uint32_t sid = (uint32_t)idOf(selfUd);
            auto it = tracked_.find(sid);
            if (it == tracked_.end()) return;
            Tracked& tr = it->second;
            bool otherStatic = (otherMass <= 0.0f);
            b3BodyId otherB3 = {0, 0, 0};
            if (!otherStatic && tagOf(otherUd) == BodyTag::VoxelBody) {
                auto oit = tracked_.find((uint32_t)idOf(otherUd));
                if (oit != tracked_.end() && oit->second.tier == tr.tier) otherB3 = oit->second.b3Body;
                else otherStatic = true;
            } else if (!otherStatic) {
                otherStatic = true;
            }
            // StaticChunk building voxels yield/crush under mega-structures (>500 t) rather than acting
            // as an infinitely rigid bedrock wall; cap their reaction impulse to realistic masonry bearing
            // while Terrain and body-body impacts transmit full rigid impulse.
            bool otherChunk = (tagOf(otherUd) == BodyTag::StaticChunk);
            float mu = otherStatic ? selfMass : (selfMass * otherMass / std::max(1.0f, selfMass + otherMass));
            float imp = ce.resting
                ? (selfMass * 9.81f * dt / (float)std::max(1, restCnt[sid]))
                : (mu * std::max(0.5f, ce.approachSpeed));
            if (otherChunk && !ce.resting && selfMass > 500000.0f) {
                return;  // handled by Destruction::processContacts energy-budget crush until bedrock/terrain impact
            }
            float vn = ce.resting ? 0.0f : -std::fabs(ce.approachSpeed);
            vox3dShimPushContact(worlds_[tr.tier], tr.b3Body, otherB3, otherStatic,
                                 {normSelfToOther.x, normSelfToOther.y, normSelfToOther.z},
                                 {(double)ce.point.x, (double)ce.point.y, (double)ce.point.z},
                                 vn, imp);
        };
        pushFor(ce.udA, ce.udB, ce.massA, ce.massB, ce.normal);
        pushFor(ce.udB, ce.udA, ce.massB, ce.massA, -ce.normal);
    }

    // 3. Step both real Vox3D fracture worlds & collect exact jagged fragments from fracture.c
    std::vector<uint32_t> fracturedArchIds;
    float peakStress = 0.0f;
    for (int tier = 0; tier < 2; ++tier) {
        b3WorldId wid = worlds_[tier];
        vox3dShimStep(wid, dt);
        peakStress = std::max(peakStress, b3World_GetFractureMaxStress(wid));
        int nSplits = vox3dShimGetSplitCount(wid);
        for (int i = 0; i < nSplits; ++i) {
            const Vox3dShimSplitFragment* frag = vox3dShimGetSplit(wid, i);
            if (!frag || frag->fragmentIndex == 0 || frag->cellCount <= 0 || !frag->rcells) continue;
            auto ait = b3ToArch_.find(packB3Body(frag->parentBody));
            if (ait == b3ToArch_.end()) continue;
            uint32_t archId = ait->second;
            auto tit = tracked_.find(archId);
            if (tit == tracked_.end()) continue;
            if (waitingIds.count(archId)) continue;

            const Tracked& tr = tit->second;
            Vox3dCutResult* dst = nullptr;
            for (Vox3dCutResult& c : outCuts) {
                if (c.bodyId == archId) { dst = &c; break; }
            }
            if (!dst) {
                int reason = (peakStress >= 0.95f) ? b3_fractureStress : b3_fractureImpact;
                outCuts.push_back({archId, reason, tr.step, {}});
                dst = &outCuts.back();
                fracturedArchIds.push_back(archId);
                if (reason == b3_fractureStress) stats_.stressFractures++;
                else stats_.impactFractures++;
            }
            // Transform each severed fragment cell from child local space back to parent macro-cell grid
            float vs = std::max(0.05f, frag->voxelSize);
            for (int k = 0; k < frag->cellCount; ++k) {
                b3Vec3i r = frag->rcells[k];
                b3Vec3 cloc = {r.x * vs, r.y * vs, r.z * vs};
                b3Pos wpt = b3TransformWorldPoint(frag->childXf, cloc);
                b3Vec3 ploc = b3InvTransformWorldPoint(frag->parentXf, wpt);
                b3Vec3i cell = {
                    tr.originCell.x + (int)std::lround(ploc.x / vs),
                    tr.originCell.y + (int)std::lround(ploc.y / vs),
                    tr.originCell.z + (int)std::lround(ploc.z / vs)
                };
                dst->severedCells.push_back(cell);
            }
        }
    }

    for (uint32_t id : fracturedArchIds) unregisterBody(id);

    stats_.trackedBodies = (int)tracked_.size();
    stats_.totalCells = totalCells;
    stats_.maxStress = peakStress;
    stats_.lastStepMs = b3GetMilliseconds(t0);
}

}  // namespace ag
