// Segmented collapse: a building-scale failure as an assembly of storey x bay segments joined by breakable
// joints (see SegmentBuild.h for the voxel side).
//
// Every joint is a Jolt FixedConstraint. After each physics step the impulse the solver needed to hold it
// (GetTotalLambdaPosition / Rotation, per collision sub-step) is turned into the force and moment across the
// interface, and those into stresses with the interface's own section (area, second moments, extreme fibres):
//
//   axial    N  = F . n          (> 0: compression)        shear  V = |F - n N|
//   bending  Mu = T . u, Mv = T . v                         torsion Tn = T . n
//   sigma_b = (|Mu| cv / Iu + |Mv| cu / Iv) / 1.5          (1.5: plastic reserve of a section over first yield)
//   tension:     (-N / A + sigma_b) / sigT
//   compression: ( N / A + sigma_b) / sigC
//   shear:       ( V / A + |Tn| rmax / J) / tau
//
// The largest ratio is the joint's utilisation u. Overload accumulates as damage (u - 1 per 50 ms); a joint
// breaks when the damage reaches 1, or at once beyond 2.5. Nothing is scripted: tilting, buckling of a storey,
// a slab tearing from its neighbour and the storey-on-storey pancake all come out of these breaks and the
// contacts that follow them.
//
// A vertical joint that fails in compression means the columns and walls under it have crushed: the lower
// segment's members above its slab are taken out and laid back as rubble on that slab (the voxels stay in the
// body: no mass is lost), and the storey above comes down onto it. Only the lowest crushing joint of each bay
// column can fail in one step - the solver loads a whole stack at once in a single step, but a crush front
// travels: once the bottom storey gives way, the ones above it are no longer being stopped.
#include "destruction/Destruction.h"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyLockMulti.h>

#include <algorithm>
#include <cmath>

#include "core/Log.h"

namespace ag {

namespace {
constexpr uint8_t kMatFoundation = 14;
constexpr float kPlastic = 1.5f;
constexpr float kInstantBreak = 2.5f;
constexpr float kDamageTime = 0.02f;   // RC connections let go abruptly once overloaded: 20 ms at twice their strength
struct SegPending { int asmId = -1, comp = -1, sub = -1, crushY = -1; float capN = 0, crushJ = 0; };
std::unordered_map<uint32_t, SegPending> gSegPending;   // bodies being rebuilt: their segment identity (main thread only)
}  // namespace

SegAssembly* Destruction::assemblyOf(const VoxelBody& b) {
    if (b.segAsm < 0) return nullptr;
    for (auto& a : assemblies_)
        if ((int)a->id == b.segAsm) return a.get();
    return nullptr;
}

bool Destruction::startSegmentAssembly(const StructuralFailRequest& req) {
    const double t0 = nowSeconds();
    const int x0 = req.minV[0], y0 = req.minV[1], z0 = req.minV[2];
    const int x1 = req.maxV[0] - 1, y1 = req.maxV[1] - 1, z1 = req.maxV[2] - 1;
    if (x0 > x1 || y0 > y1 || z0 > z1) return false;
    auto job = std::make_shared<SegJobResult>();
    job->building = req.buildingId;
    int mnx = INT32_MAX, mny = INT32_MAX, mnz = INT32_MAX, mxx = INT32_MIN, mxy = INT32_MIN, mxz = INT32_MIN;
    for (int y = y0; y <= y1; ++y)
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                const uint8_t v = world_.get(x, y, z);
                if (!v || mt_.material[v] == kMatFoundation || inPendingBox(x, y, z)) continue;
                job->keys.push_back(packVoxel(x, y, z));
                job->vals.push_back(v);
                mnx = std::min(mnx, x); mxx = std::max(mxx, x);
                mny = std::min(mny, y); mxy = std::max(mxy, y);
                mnz = std::min(mnz, z); mxz = std::max(mxz, z);
            }
    if (job->keys.size() < 4000) return false;   // too small to be worth segmenting: the ordinary pipeline takes it
    const int sx = mxx - mnx + 1, sy = mxy - mny + 1, sz = mxz - mnz + 1;
    job->ox = mnx; job->oy = mny; job->oz = mnz;

    // storey bands: the building's slab levels (a band runs from one slab up to the next: the slab, the
    // columns / walls / beams of the storey above it); without a graph, 3.5 m bands
    std::vector<int> yE{0};
    const BuildingStructure* bs = structural_ ? structural_->getGraph(req.buildingId) : nullptr;
    if (bs && bs->floorYs.size() >= 2) {
        for (int fy : bs->floorYs) {
            const int ly = fy - mny;
            if (ly > 2 && ly < sy - 2 && ly - yE.back() >= 8) yE.push_back(ly);
        }
    } else {
        for (int ly = 28; ly < sy - 8; ly += 28) yE.push_back(ly);
    }
    yE.push_back(sy);
    // bays: about 14 / 12 / 10 / 8 m by destruction quality
    static const int kTile[4] = {112, 96, 80, 64};
    const int T = kTile[std::clamp(settings_.video.destructionQuality, 0, 3)];
    auto edges = [&](int n) {
        std::vector<int> e{0};
        const int k = std::max(1, (int)std::lround((double)n / T));
        for (int i = 1; i < k; ++i) e.push_back((int)((long long)n * i / k));
        e.push_back(n);
        return e;
    };
    std::vector<int> xE = edges(sx), zE = edges(sz);
    job->nbx = (int)xE.size() - 1;
    job->nbz = (int)zE.size() - 1;

    // what still carries it from below: static solid directly under its bottom layer, over the storey's surviving supports
    std::vector<uint8_t> base;
    if (!req.supports.empty()) {
        base.assign((size_t)sx * sz, 0);
        int holding = 0;
        for (const auto& r : req.supports)
            for (int z = std::max(r[1], mnz); z < std::min(r[3], mxz + 1); ++z)
                for (int x = std::max(r[0], mnx); x < std::min(r[2], mxx + 1); ++x)
                    if (world_.get(x, mny - 1, z)) { base[(size_t)(x - mnx) + (size_t)sx * (size_t)(z - mnz)] = 1; ++holding; }
        if (!holding) base.clear();
    }

    // whatever was attached to the region from outside may be left hanging once it has gone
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
    job->job = nextDetachJob_++;
    pendingBoxes_.push_back({mnx, mny, mnz, mxx, mxy, mxz, job->job});
    for (int cy = floorDiv(mny, CH); cy <= floorDiv(mxy, CH); ++cy)
        for (int cz = floorDiv(mnz, CH); cz <= floorDiv(mxz, CH); ++cz)
            for (int cx = floorDiv(mnx, CH); cx <= floorDiv(mxx, CH); ++cx)
                if (VoxelChunk* c = world_.chunk(cx, cy, cz)) job->chunkVersions.push_back({chunkKey(cx, cy, cz), c->version});
    job->gatherMs = (float)((nowSeconds() - t0) * 1000.0);

    auto in = std::make_shared<SegBuildInput>();
    in->yEdges = std::move(yE);
    in->xEdges = std::move(xE);
    in->zEdges = std::move(zE);
    in->baseSolid = std::move(base);
    in->bp = buildParams();
    in->minSegVoxels = 400;
    MaterialTables* mt = &mt_;
    auto alive = alive_;
    auto counter = detachInFlight_;
    SafeQueue<std::unique_ptr<SegJobResult>>* q = &segDone_;
    counter->fetch_add(1);
    logf("structural: building %u - %zu voxels become a segmented collapse assembly (%zu storey bands x %d x %d bays)",
         req.buildingId, job->keys.size(), in->yEdges.size() - 1, job->nbx, job->nbz);
    jobs_.submit([job, in, sx, sy, sz, mt, alive, counter, q] {
        if (*alive) {
            in->grid.vs = VS;
            in->grid.resize(sx, sy, sz);
            for (size_t i = 0; i < job->keys.size(); ++i) {
                int x, y, z;
                unpackVoxel(job->keys[i], x, y, z);
                in->grid.ref(x - job->ox, y - job->oy, z - job->oz) = job->vals[i];
            }
            buildSegmentAssembly(*in, *mt, job->out);
            in->grid.v.clear();
            in->grid.v.shrink_to_fit();
            if (*alive) q->push(std::make_unique<SegJobResult>(std::move(*job)));
        }
        counter->fetch_sub(1);
    });
    return true;
}

void Destruction::integrateSegmentJobs() {
    std::unique_ptr<SegJobResult> r;
    while (segDone_.pop(r)) {
        for (size_t i = 0; i < pendingBoxes_.size(); ++i)
            if (pendingBoxes_[i].job == r->job) { pendingBoxes_.erase(pendingBoxes_.begin() + (long)i); break; }
        // the region may have been edited while the job ran: the voxels must still be exactly what was segmented
        bool changed = false;
        for (auto& cv : r->chunkVersions) {
            int cx, cy, cz;
            unpackVoxel(cv.first, cx, cy, cz);
            VoxelChunk* c = world_.chunk(cx, cy, cz);
            if (!c || c->version != cv.second) { changed = true; break; }
        }
        if (changed)
            for (size_t i = 0; i < r->keys.size(); ++i) {
                int x, y, z;
                unpackVoxel(r->keys[i], x, y, z);
                if (world_.get(x, y, z) != r->vals[i]) {
                    logf("structural: segmented assembly of building %u was overtaken by an edit - the region is searched again", r->building);
                    for (size_t k = 0; k < r->keys.size(); k += 64) deferredSeeds_.push_back(r->keys[k]);
                    r.reset();
                    break;
                }
            }
        if (!r) continue;
        const double tI0 = nowSeconds();
        SegBuildOutput& o = r->out;
        const int K = (int)o.comps.size();
        auto as = std::make_unique<SegAssembly>();
        as->id = nextAssemblyId_++;
        as->building = r->building;
        as->compBody.assign((size_t)K, 0);
        as->compTileXZ.assign((size_t)K, 0);
        as->compBand.assign((size_t)K, 0);
        as->subCap = K + 1024;
        as->nextSub = K;
        as->filter = new JPH::GroupFilterTable((JPH::uint)as->subCap);
        const Vec3 origin(r->ox * VS, r->oy * VS, r->oz * VS);
        std::vector<uint64_t> clearKeys;
        clearKeys.reserve(r->keys.size());
        auto clearPiece = [&](const BuiltPiece& p, const VoxelGrid& g) {
            for (int y = 0; y < g.sy; ++y)
                for (int z = 0; z < g.sz; ++z)
                    for (int x = 0; x < g.sx; ++x)
                        if (g.at(x, y, z)) clearKeys.push_back(packVoxel(r->ox + p.ox + x, r->oy + p.oy + y, r->oz + p.oz + z));
        };
        uint64_t deferredVox = 0;
        for (int c = 0; c < K; ++c) {
            SegComponent& sc = o.comps[(size_t)c];
            BuiltPiece& piece = sc.piece;
            as->compTileXZ[(size_t)c] = sc.tile % std::max(1, r->nbx * r->nbz);
            as->compBand[(size_t)c] = sc.band;
            if (piece.grid.v.empty()) continue;
            const Vec3 pieceOrigin = origin + Vec3((float)piece.ox, (float)piece.oy, (float)piece.oz) * VS;
            const bool isolatedSpeck = piece.mass.voxels < 64 && std::none_of(o.joints.begin(), o.joints.end(),
                                                                                  [&](const SegInterface& j) { return j.a == c || j.b == c; });
            if (piece.debrisOnly || !piece.shape || isolatedSpeck) {
                if (piece.mass.voxels < 600) {   // a sliver no body can be made of, a loose speck: particles (booked)
                    ledger_.toParticles += piece.mass.voxels;
                    int spawned = 0;
                    for (int y = 0; y < piece.grid.sy && spawned < 32; ++y)
                        for (int z = 0; z < piece.grid.sz && spawned < 32; ++z)
                            for (int x = 0; x < piece.grid.sx && spawned < 32; ++x)
                                if (uint8_t v = piece.grid.at(x, y, z)) {
                                    spawnDebrisFromVoxel(pieceOrigin + Vec3(x + 0.5f, y + 0.5f, z + 0.5f) * VS, v, debrisRng_.unitSphere() * 0.6f, VS);
                                    ++spawned;
                                }
                    clearPiece(piece, piece.grid);
                } else {
                    deferredVox += piece.mass.voxels;   // stays in the world; the integrity search finds it again
                }
                continue;
            }
            const uint32_t voxels = piece.mass.voxels;
            const float mass = piece.mass.mass;
            if (testDiscardOversized && (int)bodies_.size() >= settings_.budget().maxBodies) {   // TEST HOOK: the pre-fix rule (never in the game)
                ledger_.lostPieceBodyLimit += voxels;
                ledger_.massLostKg += mass;
                for (int k = 0; k < 48 && k < (int)voxels; ++k)
                    spawnDebrisFromVoxel(pieceOrigin + Vec3(piece.grid.sx * 0.5f, piece.grid.sy * 0.5f, piece.grid.sz * 0.5f) * VS, piece.mass.dominantPalette,
                                         debrisRng_.unitSphere() * 0.6f, VS * 4.0f);
                clearPiece(piece, piece.grid);
                continue;
            }
            uint32_t id = createBody(piece, pieceOrigin, Quat(), Vec3(), Vec3(), 0, true);
            if (!id) { deferredVox += voxels; continue; }
            VoxelBody* vb = body(id);
            if (vox3d_) vox3d_->unregisterBody(id);   // a segment breaks at its joints, not along stress seams of its own
            vb->fracture.joints.clear();
            vb->segAsm = (int)as->id;
            vb->segComp = c;
            vb->segSub = c;
            vb->segCrushY = sc.crushY;
            if (sc.waist.faces > 0) {
                // capacity: the waist's load-bearing area times its crushing strength. Energy: a buckled or crushed column
                // goes on resisting with a fraction of its peak (post-buckling, ~15 %) over its stroke (the storey's clear
                // height above the slab, three quarters of it at most)
                vb->segWaistCapN = (float)(sc.waist.sigC * VS * VS);
                const int members = sc.crushY >= 0 ? piece.grid.sy - sc.crushY : piece.grid.sy;   // (piece moved into the body: use vb)
                (void)members;
                const int h = sc.crushY >= 0 ? vb->grid.sy - sc.crushY : vb->grid.sy;
                vb->segCrushJ = vb->segWaistCapN * 0.15f * 0.75f * (float)h * VS;
            }
            {
                JPH::BodyLockWrite lk(phys_.system().GetBodyLockInterface(), vb->body);
                if (lk.Succeeded()) lk.GetBody().SetCollisionGroup(JPH::CollisionGroup(as->filter, as->id, (JPH::CollisionGroup::SubGroupID)c));
            }
            as->compBody[(size_t)c] = id;
            clearPiece(piece, vb->grid);
            ledger_.toBodies += voxels;
            ledger_.massToBodiesKg += mass;
            ledger_.pieceLargest = std::max<uint64_t>(ledger_.pieceLargest, voxels);
            as->voxels += voxels;
            as->massKg += mass;
            stats_.segBodiesMade++;
            stats_.piecesSpawned++;
        }
        if (deferredVox) {
            ledger_.deferred += deferredVox;
            for (size_t k = 0; k < r->keys.size(); k += 256) deferredSeeds_.push_back(r->keys[k]);
        }
        if (!burning_.empty())
            for (uint64_t k : clearKeys) burning_.erase(k);
        world_.clearMany(clearKeys);
        for (uint64_t k : r->boundary) seeds_.push_back(k);
        Vec3 mn((float)r->ox, (float)r->oy, (float)r->oz), mx = mn;
        for (const SegComponent& sc : o.comps)
            mx = vmax(mx, mn + Vec3((float)(sc.piece.ox + sc.piece.grid.sx), (float)(sc.piece.oy + sc.piece.grid.sy), (float)(sc.piece.oz + sc.piece.grid.sz)));
        onWorldCarved(mn - Vec3(1), mx + Vec3(1));
        for (int cy = floorDiv((int)mn.y - 1, CH); cy <= floorDiv((int)mx.y + 1, CH); ++cy)
            for (int cz = floorDiv((int)mn.z - 1, CH); cz <= floorDiv((int)mx.z + 1, CH); ++cz)
                for (int cx = floorDiv((int)mn.x - 1, CH); cx <= floorDiv((int)mx.x + 1, CH); ++cx)
                    if (VoxelChunk* c = world_.chunk(cx, cy, cz)) {
                        // a chunk the assembly emptied completely has nothing left to collide with: its stale collider goes
                        // now, and the assembly does not wait for it. Only chunks with static material left (the storey
                        // the block rests on, a neighbour) must have their new collider before the segments may move.
                        if (c->solid == 0) phys_.removeChunk(chunkKey(cx, cy, cz));
                        else as->waitChunks.push_back({chunkKey(cx, cy, cz), c->version});
                    }

        // the joints: section properties of each interface
        for (const SegInterface& s : o.joints) {
            if (s.b < 0 || s.b >= K || !as->compBody[(size_t)s.b]) continue;
            if (s.a >= 0 && (s.a >= K || !as->compBody[(size_t)s.a])) continue;
            SegJoint j;
            j.a = s.a;
            j.b = s.b;
            j.bodyA = s.a >= 0 ? as->compBody[(size_t)s.a] : 0;
            j.bodyB = as->compBody[(size_t)s.b];
            // a vertical joint over a storey: its compression / bending section is that storey's columns and walls at
            // their narrowest (the lower component's waist), not the wide beam-and-slab seat the two touch at
            const SegInterface& sec = (s.axis == 1 && s.a >= 0 && o.comps[(size_t)s.a].waist.faces >= 4) ? o.comps[(size_t)s.a].waist : s;
            const double n = (double)sec.faces;
            const int k = s.axis, iu = (k + 1) % 3, iv = (k + 2) % 3;
            double c[3];
            for (int q = 0; q < 3; ++q) c[q] = sec.sum[q] / n;
            const double varU = std::max(0.0, sec.sq[iu] / n - c[iu] * c[iu]) + 1.0 / 12.0;
            const double varV = std::max(0.0, sec.sq[iv] / n - c[iv] * c[iv]) + 1.0 / 12.0;
            const double A = n * VS * VS;
            j.area = (float)A;
            j.Iu = (float)(A * varV * VS * VS);   // about the u axis: stress varies along v
            j.Iv = (float)(A * varU * VS * VS);
            j.cu = (float)((std::max((double)sec.mx[iu] - c[iu], c[iu] - (double)sec.mn[iu]) + 0.5) * VS);
            j.cv = (float)((std::max((double)sec.mx[iv] - c[iv], c[iv] - (double)sec.mn[iv]) + 0.5) * VS);
            j.J = j.Iu + j.Iv;
            j.rmax = std::sqrt(j.cu * j.cu + j.cv * j.cv);
            j.sigT = (float)(sec.sigT / n);
            j.sigC = (float)(sec.sigC / n);
            j.tau = (float)(sec.tau / n);
            // the joint itself sits where the two touch
            for (int q = 0; q < 3; ++q) c[q] = s.sum[q] / (double)s.faces;
            j.vertical = (k == 1);
            Vec3 ax[3] = {Vec3(1, 0, 0), Vec3(0, 1, 0), Vec3(0, 0, 1)};
            j.nA = ax[k]; j.uA = ax[iu]; j.vA = ax[iv];
            const Vec3 P = origin + Vec3((float)c[0], (float)c[1], (float)c[2]) * VS;
            j.anchorA = j.bodyA ? P - body(j.bodyA)->pos : P;
            j.anchorB = P - body(j.bodyB)->pos;
            if (s.a >= 0) as->filter->DisableCollision((JPH::CollisionGroup::SubGroupID)s.a, (JPH::CollisionGroup::SubGroupID)s.b);
            as->joints.push_back(j);
            stats_.segJointsMade++;
        }
        int bodiesMade = 0, aliveNow = 0;
        for (uint32_t id : as->compBody) { bodiesMade += id ? 1 : 0; aliveNow += (id && body(id)) ? 1 : 0; }
        if (aliveNow != bodiesMade) logf("structural: assembly %u: %d of %d segment bodies already gone at integration", as->id, bodiesMade - aliveNow, bodiesMade);
        logf("structural: assembly %u (building %u): %d segments, %zu joints (%d to the ground), %.0f t; worker %.0f ms (labels %.0f, joints %.0f, pieces %.0f), gather %.0f ms, integrate %.0f ms, merged slivers %u",
             as->id, as->building, bodiesMade, as->joints.size(),
             (int)std::count_if(as->joints.begin(), as->joints.end(), [](const SegJoint& j) { return j.a < 0; }),
             as->massKg / 1000.0, o.ms[3], o.ms[0], o.ms[1], o.ms[2], r->gatherMs, (nowSeconds() - tI0) * 1000.0, o.mergedSlivers);
        stats_.segAssemblies++;
        // one collapse event for the audio / dust: the energy the fall can release
        if (as->massKg > 0) {
            Vec3 com;
            double m = 0;
            for (uint32_t id : as->compBody)
                if (VoxelBody* b = body(id)) { com = com + (b->pos + b->mass.com) * b->mass.mass; m += b->mass.mass; }
            com = com / (float)std::max(1.0, m);
            FxEvent e;
            e.type = FxType::Collapse;
            e.pos = com;
            e.size = std::cbrt((float)as->massKg);
            e.count = (int)std::min<uint64_t>(as->voxels, 0x7FFFFFFF);
            e.mass = (float)as->massKg;
            e.energy = (float)as->massKg * 9.81f * std::max(1.0f, com.y - terrain_.height(com.x, com.z));
            {
                // the material the dust is made of: the commonest sound class in the biggest segment (brick buildings come
                // down in red-brown dust, concrete ones in grey)
                const VoxelBody* big = nullptr;
                for (uint32_t id : as->compBody)
                    if (const VoxelBody* b = body(id)) if (!big || b->mass.mass > big->mass.mass) big = b;
                if (big) {
                    int cnt[8] = {};
                    for (uint8_t v : big->grid.v) if (v) cnt[std::min<int>(7, mt_.sound[v])]++;
                    e.material = (uint8_t)(std::max_element(cnt, cnt + 8) - cnt);
                }
            }
            fx_.push_back(e);
        }
        assemblies_.push_back(std::move(as));
    }
}

bool Destruction::makeSegConstraint(SegAssembly& as, SegJoint& j) {
    (void)as;
    auto& bi = phys_.bi();
    VoxelBody* A = j.bodyA ? body(j.bodyA) : nullptr;
    VoxelBody* B = j.bodyB ? body(j.bodyB) : nullptr;
    if ((j.bodyA && !A) || (j.bodyB && !B) || (!A && !B)) return false;
    auto world = [&](VoxelBody* b, const Vec3& anchor) {
        JPH::RVec3 p;
        JPH::Quat q;
        bi.GetPositionAndRotation(b->body, p, q);
        return Vec3((float)p.GetX(), (float)p.GetY(), (float)p.GetZ()) + fromJ(q).rotate(anchor);
    };
    const Vec3 P = A ? world(A, j.anchorA) : (B ? (j.bodyA ? world(B, j.anchorB) : j.anchorA) : Vec3());
    JPH::FixedConstraintSettings s;
    s.mSpace = JPH::EConstraintSpace::WorldSpace;
    s.mAutoDetectPoint = false;
    s.mPoint1 = s.mPoint2 = toJR(P);
    s.mNumVelocityStepsOverride = 12;
    s.mNumPositionStepsOverride = 3;
    JPH::Ref<JPH::FixedConstraint> c;
    if (A && B) {
        JPH::BodyID ids[2] = {A->body, B->body};
        JPH::BodyLockMultiWrite lk(phys_.system().GetBodyLockInterface(), ids, 2);
        if (!lk.GetBody(0) || !lk.GetBody(1)) return false;
        c = static_cast<JPH::FixedConstraint*>(s.Create(*lk.GetBody(0), *lk.GetBody(1)));
    } else {
        VoxelBody* D = A ? A : B;   // the dynamic one; the other side is the world
        JPH::BodyLockWrite lk(phys_.system().GetBodyLockInterface(), D->body);
        if (!lk.Succeeded()) return false;
        c = static_cast<JPH::FixedConstraint*>(s.Create(JPH::Body::sFixedToWorld, lk.GetBody()));
    }
    if (!c) return false;
    phys_.system().AddConstraint(c);
    j.c = c;
    return true;
}

void Destruction::releaseAssemblies(float dt) {
    auto& bi = phys_.bi();
    for (auto& ap : assemblies_) {
        SegAssembly& as = *ap;
        if (as.released) continue;
        as.waitLeft -= dt;
        bool ready = as.waitLeft <= 0.0f;
        if (!ready) {
            ready = true;
            for (auto& ck : as.waitChunks) {
                int cx, cy, cz;
                unpackVoxel(ck.first, cx, cy, cz);
                if (!world_.chunk(cx, cy, cz)) continue;
                if (phys_.colliderVersion(ck.first) < ck.second) { ready = false; break; }
            }
        } else {
            for (auto& ck : as.waitChunks)
                if (phys_.colliderVersion(ck.first) < ck.second) {
                    phys_.removeChunk(ck.first);
                    crushPriorityChunks_.insert(ck.first);
                }
        }
        if (!ready) {
            for (auto& ck : as.waitChunks) crushPriorityChunks_.insert(ck.first);
            continue;
        }
        Vec3 mn(1e30f), mx(-1e30f);
        // every body of the assembly - also the extra pieces of a segment that was damaged and split while it waited (only the
        // largest piece of a split is in compBody): left kinematic, they would hold their dynamic neighbours in the air
        for (auto& kv : bodies_) {
            VoxelBody* b = kv.second.get();
            if (!b || b->segAsm != (int)as.id || b->body.IsInvalid()) continue;
            bi.SetMotionType(b->body, JPH::EMotionType::Dynamic, JPH::EActivation::Activate);
            mn = vmin(mn, b->pos);
            mx = vmax(mx, b->pos + Vec3((float)b->grid.sx, (float)b->grid.sy, (float)b->grid.sz) * b->grid.vs);
        }
        for (SegJoint& j : as.joints)
            if (!j.broken && !makeSegConstraint(as, j)) { j.broken = true; j.mode = 4; stats_.segBroken[4]++; }
        as.released = true;
        {
            int alive = 0, zero = 0;
            for (uint32_t id : as.compBody) { if (!id) ++zero; else if (body(id)) ++alive; }
            logf("structural: assembly %u at release: %d segment bodies alive, %d components without a body, %zu ids",
                 as.id, alive, zero, as.compBody.size());
        }
        if (mn.x < mx.x) phys_.wakeInBox(mn - Vec3(1.0f), mx + Vec3(1.0f));
        logf("structural: assembly %u released at sim time %.2f s (%zu joints)", as.id, time_, as.joints.size());
    }
}

void Destruction::updateSegmentJoints() {
    if (assemblies_.empty()) return;
    auto& bi = phys_.bi();
    // forces from the impulses of the last collision sub-step (Jolt keeps those); this runs once per physics step, so damage
    // and age advance by the whole step - the same rate whatever the number of collision sub-steps
    const float dtSub = std::max(1e-4f, phys_.lastSubDt());
    const float dtStep = std::max(1e-4f, phys_.lastStepDt());
    struct Cand { SegAssembly* as; size_t j; uint8_t mode; };
    std::vector<Cand> cand;
    for (auto& ap : assemblies_) {
        SegAssembly& as = *ap;
        if (!as.released || as.retired) continue;
        as.age += dtStep;
        // crush candidates per bay column: only the lowest may go this step
        std::unordered_map<int, std::pair<int, size_t>> lowestCrush;
        for (size_t ji = 0; ji < as.joints.size(); ++ji) {
            SegJoint& j = as.joints[ji];
            if (j.broken || !j.c) continue;
            VoxelBody* A = j.bodyA ? body(j.bodyA) : nullptr;
            VoxelBody* B = j.bodyB ? body(j.bodyB) : nullptr;
            // the frame turns with A (or with B when A is the world)
            Quat q;   // identity when A is the world: the frame is then stored in world axes
            if (A) q = fromJ(bi.GetRotation(A->body));
            const Vec3 n = q.rotate(j.nA), ua = q.rotate(j.uA), va = q.rotate(j.vA);
            // the solver's impulse acts on the constraint's second body; that is B unless B is the world
            Vec3 F = fromJ(j.c->GetTotalLambdaPosition()) / dtSub;
            Vec3 T = fromJ(j.c->GetTotalLambdaRotation()) / dtSub;
            if (!B) { F = F * -1.0f; T = T * -1.0f; }
            const float N = dot(F, n);
            const Vec3 Vt = F - n * N;
            const float V = length(Vt);
            const float Mu = dot(T, ua), Mv = dot(T, va), Tn = dot(T, n);
            const float sb = (std::fabs(Mu) * j.cv / std::max(1e-9f, j.Iu) + std::fabs(Mv) * j.cu / std::max(1e-9f, j.Iv)) / kPlastic;
            const float A_ = std::max(1e-6f, j.area);
            const float ut = (-N / A_ + sb) / std::max(1.0f, j.sigT);
            const float uc = (N / A_ + sb) / std::max(1.0f, j.sigC);
            const float us = (V / A_ + std::fabs(Tn) * j.rmax / std::max(1e-9f, j.J)) / std::max(1.0f, j.tau);
            float u = ut;
            uint8_t mode = 1;
            if (uc > u) { u = uc; mode = 2; }
            if (us > u) { u = us; mode = 3; }
            j.util = u;
            j.peak = std::max(j.peak, u);
            if (u > 1.0f) j.dmg += (u - 1.0f) * dtStep / kDamageTime;
            if (j.dmg < 1.0f && u < kInstantBreak) continue;
            if (mode == 2 && j.vertical) {
                const int col = as.compTileXZ[(size_t)j.b];
                const int band = as.compBand[(size_t)j.b];
                auto it = lowestCrush.find(col);
                if (it == lowestCrush.end() || band < it->second.first) lowestCrush[col] = {band, ji};
                continue;
            }
            cand.push_back({&as, ji, mode});
        }
        for (auto& kv : lowestCrush) cand.push_back({&as, kv.second.second, 2});
        // the crushing joints that were not the lowest of their column wait: the front has not reached them
        for (SegJoint& j : as.joints)
            if (!j.broken && j.vertical && j.dmg >= 1.0f) j.dmg = std::min(j.dmg, 0.95f);
    }
    for (const Cand& c : cand) breakSegJoint(*c.as, c.as->joints[c.j], c.mode);
    // a line a second while an assembly is moving: what holds, what broke, how fast it falls
    for (auto& ap : assemblies_) {
        SegAssembly& as = *ap;
        if (!as.released || as.retired) continue;
        if (std::floor(as.age) == std::floor(as.age - dtStep) && as.age > dtStep * 1.5f) continue;
        if (as.age > 10.0f && std::none_of(as.joints.begin(), as.joints.end(), [](const SegJoint& j) { return !j.broken; })) {
            as.retired = true;
            logf("structural: assembly %u retired at t+%.0f s (no joint left)", as.id, as.age);
            continue;
        }
        int intact = 0, byMode[5] = {};
        float maxU = 0.0f;
        for (const SegJoint& j : as.joints) {
            if (j.broken) byMode[std::min<int>(j.mode, 4)]++;
            else { ++intact; maxU = std::max(maxU, j.util); }
        }
        double m = 0, vy = 0, y = 0, minY = 1e9;
        int alive = 0;
        for (uint32_t id : as.compBody)
            if (VoxelBody* b = body(id)) {
                const Vec3 c = b->pos + b->rot.rotate(b->mass.com);
                m += b->mass.mass; vy += b->vel.y * b->mass.mass; y += c.y * b->mass.mass; minY = std::min(minY, (double)c.y); ++alive;
            }
        if (m <= 0) continue;
        logf("structural: assembly %u t+%.0f s: joints intact %d (max utilisation %.2f), broken tension/bending %d, crushed %d, shear %d, gone %d; "
             "crushes %d; centre of mass y %.1f m (lowest segment %.1f m), vy %.1f m/s, %d segments",
             as.id, std::floor(as.age), intact, maxU, byMode[1], byMode[2], byMode[3], byMode[4], stats_.segCrushes, y / m, minY, vy / m, alive);
    }
}

void Destruction::breakSegJoint(SegAssembly& as, SegJoint& j, uint8_t mode) {
    if (j.broken) return;
    if (j.c) {
        phys_.system().RemoveConstraint(j.c);
        j.c = nullptr;
    }
    j.broken = true;
    j.mode = mode;
    j.brokenAt = time_;
    stats_.segBroken[std::min<int>(mode, 4)]++;
    if (stats_.segFirstBreakT < 0.0f) stats_.segFirstBreakT = time_;
    VoxelBody* A = j.bodyA ? body(j.bodyA) : nullptr;
    VoxelBody* B = j.bodyB ? body(j.bodyB) : nullptr;
    if (A && B && A->segSub >= 0 && B->segSub >= 0)
        as.filter->EnableCollision((JPH::CollisionGroup::SubGroupID)A->segSub, (JPH::CollisionGroup::SubGroupID)B->segSub);
    Vec3 P = A ? A->toWorld(j.anchorA) : (B ? B->toWorld(j.anchorB) : j.anchorA);
    if (A) phys_.bi().ActivateBody(A->body);
    if (B) phys_.bi().ActivateBody(B->body);
    if (mode != 4) {
        FxEvent e;
        e.type = FxType::Break;
        e.pos = P;
        e.count = std::max(8, (int)(j.area / (VS * VS)));
        e.size = std::sqrt(std::max(0.05f, j.area));
        uint8_t pal = B ? B->mass.dominantPalette : 0;
        e.palette = pal;
        e.material = mt_.sound[pal];
        fx_.push_back(e);
    }
    if (mode == 2 && j.vertical && A) crushSegment(*A);
}

void Destruction::crushSegment(VoxelBody& L) {
    if (L.rebuildPending) return;
    VoxelGrid& g = L.grid;
    if (L.segCrushY < 0 && L.segComp >= 0 && g.sy >= 8) {
        // a segment of columns / walls with no slab of its own (the storey the block stood on): its members crush down
        // to stubs and the rest piles round them, touching them, so the heap stays one body (nothing is thrown away)
        const int keep = std::max(2, g.sy / 4);
        std::vector<uint8_t> rub;
        for (int y = keep; y < g.sy; ++y)
            for (int z = 0; z < g.sz; ++z)
                for (int x = 0; x < g.sx; ++x) {
                    uint8_t& v = g.ref(x, y, z);
                    if (v) { rub.push_back(v); v = 0; }
                }
        if (rub.empty()) return;
        uint32_t h = (uint32_t)L.id * 2246822519u + (uint32_t)rub.size();
        auto rnd = [&]() { h ^= h << 13; h ^= h >> 17; h ^= h << 5; return h; };
        for (size_t i = rub.size(); i > 1; --i) std::swap(rub[i - 1], rub[rnd() % i]);
        size_t laid = 0;
        // fill ring after ring round the stubs, each ring from the bottom up to the stub height
        std::vector<uint8_t> occ((size_t)g.sx * g.sz, 0);
        for (int z = 0; z < g.sz; ++z)
            for (int x = 0; x < g.sx; ++x)
                for (int y = 0; y < keep; ++y)
                    if (g.at(x, y, z)) { occ[(size_t)x + (size_t)g.sx * z] = 1; break; }
        for (int ring = 0; ring < 64 && laid < rub.size(); ++ring) {
            std::vector<std::pair<int, int>> cells;
            for (int z = 0; z < g.sz; ++z)
                for (int x = 0; x < g.sx; ++x) {
                    if (occ[(size_t)x + (size_t)g.sx * z]) continue;
                    const bool touch = (x > 0 && occ[(size_t)(x - 1) + (size_t)g.sx * z] == ring + 1) ||
                                       (x + 1 < g.sx && occ[(size_t)(x + 1) + (size_t)g.sx * z] == ring + 1) ||
                                       (z > 0 && occ[(size_t)x + (size_t)g.sx * (z - 1)] == ring + 1) ||
                                       (z + 1 < g.sz && occ[(size_t)x + (size_t)g.sx * (z + 1)] == ring + 1);
                    if (touch) cells.push_back({x, z});
                }
            if (cells.empty()) break;
            for (const auto& c : cells) occ[(size_t)c.first + (size_t)g.sx * c.second] = (uint8_t)std::min(255, ring + 2);
            for (int y = 0; y < keep && laid < rub.size(); ++y)
                for (const auto& c : cells) {
                    if (laid >= rub.size()) break;
                    if (!g.at(c.first, y, c.second)) g.ref(c.first, y, c.second) = rub[laid++];
                }
        }
        if (laid < rub.size()) {
            const size_t rest = rub.size() - laid;
            ledger_.bodyFragmentsToParticles += rest;
            for (size_t i = laid; i < rub.size() && i < laid + 48; ++i)
                spawnDebrisFromVoxel(L.toWorld(Vec3(g.sx * 0.5f, (float)keep, g.sz * 0.5f) * g.vs), rub[i], L.vel + debrisRng_.unitSphere() * 2.0f, g.vs);
        }
        stats_.segCrushes++;
        stats_.segRubbleVoxels += laid;
        L.segCrushY = -2;   // crushed already
        FxEvent e;
        e.type = FxType::Dust;
        e.pos = L.toWorld(Vec3(g.sx * 0.5f, (float)keep, g.sz * 0.5f) * g.vs);
        e.size = std::min(12.0f, 1.5f + std::cbrt((float)rub.size() * g.vs * g.vs * g.vs) * 1.2f);
        e.count = (int)rub.size();
        e.mass = (float)rub.size() * 2400.0f * g.vs * g.vs * g.vs;
        e.palette = rub.front();
        e.material = mt_.sound[rub.front()];
        fx_.push_back(e);
        scheduleBodyRebuild(L);
        return;
    }
    const int cy = L.segCrushY;
    if (cy < 1 || cy >= g.sy) return;
    std::vector<uint8_t> rub;
    for (int y = cy; y < g.sy; ++y)
        for (int z = 0; z < g.sz; ++z)
            for (int x = 0; x < g.sx; ++x) {
                uint8_t& v = g.ref(x, y, z);
                if (v) { rub.push_back(v); v = 0; }
            }
    if (rub.empty()) { L.segCrushY = -1; return; }
    std::vector<std::pair<int, int>> foot;
    for (int z = 0; z < g.sz; ++z)
        for (int x = 0; x < g.sx; ++x)
            if (g.at(x, cy - 1, z)) foot.push_back({x, z});
    uint32_t h = (uint32_t)L.id * 2654435761u + (uint32_t)rub.size();
    auto rnd = [&]() { h ^= h << 13; h ^= h >> 17; h ^= h << 5; return h; };
    std::vector<int> top;
    size_t laid = 0;
    if (!foot.empty()) {
        top.assign(foot.size(), cy);
        // shuffle the material so the heap is a mix, then drop each voxel on a random spot of the slab; a spot that
        // has grown higher than its neighbours sheds to the next one (a rough angle of repose)
        for (size_t i = rub.size(); i > 1; --i) std::swap(rub[i - 1], rub[rnd() % i]);
        for (uint8_t v : rub) {
            size_t k = rnd() % foot.size();
            for (int tries = 0; tries < 8 && top[k] >= g.sy; ++tries) k = rnd() % foot.size();
            if (top[k] >= g.sy) {
                for (size_t q = 0; q < foot.size() && top[k] >= g.sy; ++q) k = (k + 1) % foot.size();
                if (top[k] >= g.sy) break;
            }
            g.ref(foot[k].first, top[k], foot[k].second) = v;
            top[k]++;
            ++laid;
        }
    }
    if (laid < rub.size()) {   // the slab is too small to take it all: the rest falls off it as debris (booked)
        const size_t rest = rub.size() - laid;
        ledger_.bodyFragmentsToParticles += rest;
        for (size_t i = laid; i < rub.size() && i < laid + 48; ++i)
            spawnDebrisFromVoxel(L.toWorld(Vec3(g.sx * 0.5f, (float)cy, g.sz * 0.5f) * g.vs), rub[i], L.vel + debrisRng_.unitSphere() * 2.0f, g.vs);
    }
    stats_.segCrushes++;
    stats_.segRubbleVoxels += laid;
    L.segCrushY = -2;   // its members are gone: it cannot crush again
    FxEvent e;
    e.type = FxType::Dust;
    e.pos = L.toWorld(Vec3(g.sx * 0.5f, (float)cy, g.sz * 0.5f) * g.vs);
    e.size = std::min(12.0f, 1.5f + std::cbrt((float)rub.size() * g.vs * g.vs * g.vs) * 1.2f);
    e.count = (int)rub.size();
    e.mass = (float)rub.size() * 2400.0f * g.vs * g.vs * g.vs;
    e.palette = rub.front();
    e.material = mt_.sound[rub.front()];
    fx_.push_back(e);
    scheduleBodyRebuild(L);
}

void Destruction::segProcessContacts() {
    if (assemblies_.empty() || contacts_.empty()) return;
    // the rigid clusters of each assembly this step: bodies held together by intact joints fall as one
    std::unordered_map<uint32_t, uint32_t> clusterOf;   // body -> cluster root body
    std::unordered_map<uint32_t, double> clusterMass;
    for (auto& ap : assemblies_) {
        SegAssembly& as = *ap;
        if (!as.released || as.retired) continue;
        std::unordered_map<uint32_t, uint32_t> parent;
        auto find = [&](uint32_t x) {
            auto it = parent.find(x);
            if (it == parent.end()) { parent[x] = x; return x; }
            while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
            return x;
        };
        for (const SegJoint& j : as.joints)
            if (!j.broken && j.bodyA && j.bodyB) {
                const uint32_t ra = find(j.bodyA), rb = find(j.bodyB);
                if (ra != rb) parent[ra] = rb;
            }
        for (auto& kv : bodies_) {
            const VoxelBody& b = *kv.second;
            if (b.segAsm != (int)as.id) continue;
            const uint32_t r = find(b.id);
            clusterOf[b.id] = r;
            clusterMass[r] += b.mass.mass;
        }
    }
    // the mass each segment strikes static material with: its cluster's, shared between the cluster's segments that touch
    // static voxels this step
    segStrikeMass_.clear();
    {
        std::unordered_map<uint32_t, int> strikers;
        std::vector<std::pair<uint32_t, uint32_t>> hits;   // body, cluster
        for (const ContactEvent& e : contacts_) {
            VoxelBody* A = bodyFromUserData(e.udA);
            VoxelBody* B = bodyFromUserData(e.udB);
            const bool aStatic = tagOf(e.udA) == BodyTag::StaticChunk, bStatic = tagOf(e.udB) == BodyTag::StaticChunk;
            VoxelBody* m = aStatic ? B : (bStatic ? A : nullptr);
            if (!m || m->segAsm < 0) continue;
            auto c = clusterOf.find(m->id);
            if (c == clusterOf.end()) continue;
            if (std::find(hits.begin(), hits.end(), std::make_pair(m->id, c->second)) != hits.end()) continue;
            hits.push_back({m->id, c->second});
            strikers[c->second]++;
        }
        for (const auto& h : hits) segStrikeMass_[h.first] = (float)(clusterMass[h.second] / std::max(1, strikers[h.second]));
    }
    // per falling cluster: what it lands on this step, and how hard
    struct Landing { double ke = 0, weight = 0; std::vector<uint32_t> lower; bool resting = false; };
    std::unordered_map<uint32_t, Landing> land;
    for (const ContactEvent& e : contacts_) {
        if (std::fabs(e.normal.y) < 0.6f) continue;
        VoxelBody* A = bodyFromUserData(e.udA);
        VoxelBody* B = bodyFromUserData(e.udB);
        if (!A || !B || A->segAsm < 0 || B->segAsm < 0) continue;
        const float ya = A->toWorld(A->mass.com).y, yb = B->toWorld(B->mass.com).y;
        VoxelBody* U = ya > yb ? A : B;
        VoxelBody* L = ya > yb ? B : A;
        if (L->segCrushY == -2 || L->segCrushJ <= 0.0f || L->rebuildPending) continue;
        auto cu = clusterOf.find(U->id), cl = clusterOf.find(L->id);
        if (cu == clusterOf.end() || (cl != clusterOf.end() && cl->second == cu->second)) continue;   // jointed together: the joints judge that
        Landing& ld = land[cu->second];
        const double M = clusterMass[cu->second];
        if (e.added) ld.ke = std::max(ld.ke, 0.5 * M * (double)e.approachSpeed * e.approachSpeed);
        ld.weight = M * 9.81;
        ld.resting = ld.resting || e.resting || !e.added;
        if (std::find(ld.lower.begin(), ld.lower.end(), L->id) == ld.lower.end()) ld.lower.push_back(L->id);
    }
    for (auto& kv : land) {
        const Landing& ld = kv.second;
        double crushJ = 0, capN = 0;
        for (uint32_t id : ld.lower)
            if (VoxelBody* L = body(id)) { crushJ += L->segCrushJ; capN += L->segWaistCapN; }
        // a landing that brings more energy than the storeys it lands on can absorb crushes them; so does a weight
        // resting on them that is more than they can carry (a heavier stack on a weakened storey)
        const bool byImpact = ld.ke > crushJ;
        const bool byWeight = ld.resting && ld.weight > capN;
        if (!byImpact && !byWeight) continue;
        for (uint32_t id : ld.lower)
            if (VoxelBody* L = body(id)) {
                if (L->segCrushY == -2 || L->rebuildPending) continue;
                if (stats_.segFirstBreakT < 0.0f) stats_.segFirstBreakT = time_;
                crushSegment(*L);
            }
    }
}

void Destruction::segBeforeReplace(uint32_t oldId) {
    VoxelBody* b = body(oldId);
    if (!b || b->segAsm < 0) return;
    gSegPending[oldId] = {b->segAsm, b->segComp, b->segSub, b->segCrushY, b->segWaistCapN, b->segCrushJ};
    SegAssembly* as = assemblyOf(*b);
    if (!as) return;
    for (SegJoint& j : as->joints)
        if (!j.broken && (j.bodyA == oldId || j.bodyB == oldId) && j.c) {
            phys_.system().RemoveConstraint(j.c);
            j.c = nullptr;
        }
}

void Destruction::segAfterReplace(uint32_t oldId, const Vec3& oldPos, const Quat& oldRot,
                                  const std::vector<std::pair<uint32_t, Vec3>>& nb) {
    (void)oldPos; (void)oldRot;
    auto it = gSegPending.find(oldId);
    if (it == gSegPending.end()) return;
    const SegPending info = it->second;
    gSegPending.erase(it);
    SegAssembly* as = nullptr;
    for (auto& a : assemblies_)
        if ((int)a->id == info.asmId) as = a.get();
    if (!as) return;
    std::vector<std::pair<uint32_t, Vec3>> order = nb;
    std::sort(order.begin(), order.end(), [&](const auto& p, const auto& q) {
        VoxelBody* a = body(p.first); VoxelBody* b = body(q.first);
        return (a ? a->mass.voxels : 0) > (b ? b->mass.voxels : 0);
    });
    bool first = true;
    for (const auto& p : order) {
        VoxelBody* b = body(p.first);
        if (!b) continue;
        if (vox3d_) vox3d_->unregisterBody(p.first);
        b->fracture.joints.clear();
        b->segAsm = info.asmId;
        b->segComp = info.comp;
        b->segSub = first ? info.sub : (as->nextSub < as->subCap ? as->nextSub++ : info.sub);
        const int oy = (int)std::lround(p.second.y / VS);
        if (first) { b->segWaistCapN = info.capN; b->segCrushJ = info.crushJ; }
        if (!first) b->segCrushY = -2;
        else if (info.crushY >= 0) b->segCrushY = (info.crushY - oy >= 1 && info.crushY - oy < b->grid.sy) ? info.crushY - oy : -2;
        else b->segCrushY = info.crushY;   // -1: no slab of its own (crushes to stubs), -2: crushed already
        if (first && info.comp >= 0 && info.comp < (int)as->compBody.size()) as->compBody[(size_t)info.comp] = p.first;
        JPH::BodyLockWrite lk(phys_.system().GetBodyLockInterface(), b->body);
        if (lk.Succeeded()) lk.GetBody().SetCollisionGroup(JPH::CollisionGroup(as->filter, as->id, (JPH::CollisionGroup::SubGroupID)b->segSub));
        first = false;
    }
    // every joint on the old body goes to the new piece that holds material at its anchor, or breaks
    auto findHolder = [&](const Vec3& anchor, uint32_t& outId, Vec3& outAnchor) {
        for (const auto& p : order) {
            VoxelBody* b = body(p.first);
            if (!b) continue;
            const Vec3 local = anchor - p.second;
            const int gx = (int)std::floor(local.x / VS), gy = (int)std::floor(local.y / VS), gz = (int)std::floor(local.z / VS);
            for (int r = 0; r <= 2; ++r)
                for (int dy = -r; dy <= r; ++dy)
                    for (int dz = -r; dz <= r; ++dz)
                        for (int dx = -r; dx <= r; ++dx)
                            if (b->grid.at(gx + dx, gy + dy, gz + dz)) { outId = p.first; outAnchor = local; return true; }
        }
        return false;
    };
    for (SegJoint& j : as->joints) {
        if (j.broken || (j.bodyA != oldId && j.bodyB != oldId)) continue;
        bool ok = true;
        if (j.bodyA == oldId) ok = findHolder(j.anchorA, j.bodyA, j.anchorA);
        if (ok && j.bodyB == oldId) ok = findHolder(j.anchorB, j.bodyB, j.anchorB);
        if (!ok || j.bodyA == j.bodyB) {
            j.c = nullptr;
            breakSegJoint(*as, j, 4);
            continue;
        }
        if (as->released && !makeSegConstraint(*as, j)) breakSegJoint(*as, j, 4);
    }
    stats_.segRemaps++;
}

void Destruction::segOnBaked(VoxelBody& b) {
    SegAssembly* as = assemblyOf(b);
    if (!as) return;
    for (SegJoint& j : as->joints) {
        if (j.broken || (j.bodyA != b.id && j.bodyB != b.id)) continue;
        if (j.c) { phys_.system().RemoveConstraint(j.c); j.c = nullptr; }
        // the baked side is static world now: the joint holds the other one to the world, at the same point
        if (j.bodyA == b.id) {
            j.anchorA = b.toWorld(j.anchorA);
            // the interface frame was A's, and A is static now: the frame is frozen where it is, in world axes
            j.nA = b.rot.rotate(j.nA);
            j.uA = b.rot.rotate(j.uA);
            j.vA = b.rot.rotate(j.vA);
            j.bodyA = 0;
        } else {
            // B becomes the world: keep A as the dynamic side (forces are read on B = world: negated in the update)
            j.anchorB = b.toWorld(j.anchorB);
            j.bodyB = 0;
        }
        if (!j.bodyA && !j.bodyB) { j.broken = true; j.mode = 4; continue; }
        if (!makeSegConstraint(*as, j)) { breakSegJoint(*as, j, 4); continue; }
        stats_.segToWorld++;
    }
    b.segAsm = -1;
}

void Destruction::segOnGone(uint32_t id) {
    if (gSegPending.count(id)) return;   // being replaced: segAfterReplace takes over its joints
    VoxelBody* b = body(id);
    if (!b) return;
    SegAssembly* as = assemblyOf(*b);
    if (!as) return;
    for (SegJoint& j : as->joints)
        if (!j.broken && (j.bodyA == id || j.bodyB == id)) breakSegJoint(*as, j, 4);
}

}  // namespace ag
