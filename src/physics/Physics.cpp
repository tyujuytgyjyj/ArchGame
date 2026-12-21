#include "physics/Physics.h"
#include <algorithm>
#include "world/WorldData.h"

#include <Jolt/Core/Factory.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/RegisterTypes.h>

#include <cstdarg>
#include <cstdio>

#include "core/FlatSet.h"
#include "core/Log.h"

JPH_SUPPRESS_WARNINGS

namespace ag {

static void joltTrace(const char* fmt, ...) {
    va_list list;
    va_start(list, fmt);
    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, list);
    va_end(list);
    logf("[jolt] %s", buf);
}

#ifdef JPH_ENABLE_ASSERTS
static bool joltAssert(const char* expr, const char* msg, const char* file, JPH::uint line) {
    logf("[jolt assert] %s:%u: (%s) %s", file, line, expr, msg ? msg : "");
    return false;
}
#endif

static bool gJoltInit = false;

void physicsGlobalInit() {
    if (gJoltInit) return;
    JPH::RegisterDefaultAllocator();
    JPH::Trace = joltTrace;
    JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = joltAssert;)
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
    gJoltInit = true;
}

void physicsGlobalShutdown() {
    if (!gJoltInit) return;
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
    gJoltInit = false;
}

Physics::Physics(int threads) {
    physicsGlobalInit();
    temp_ = std::make_unique<JPH::TempAllocatorImpl>(64 * 1024 * 1024);
    jobs_ = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, std::max(1, threads));
    system_ = std::make_unique<JPH::PhysicsSystem>();
    const JPH::uint maxBodies = 65536, mutexes = 0, maxPairs = 65536, maxContacts = 32768;
    system_->Init(maxBodies, mutexes, maxPairs, maxContacts, bpl_, ovbp_, opf_);
    system_->SetGravity(JPH::Vec3(0, -9.81f, 0));
    system_->SetContactListener(this);
    JPH::PhysicsSettings ps = system_->GetPhysicsSettings();
    ps.mPointVelocitySleepThreshold = 0.06f;
    ps.mTimeBeforeSleep = 0.6f;
    system_->SetPhysicsSettings(ps);
}

Physics::~Physics() {
    auto& b = bi();
    for (auto& kv : chunkBodies_) { b.RemoveBody(kv.second); b.DestroyBody(kv.second); }
    for (auto& kv : terrainBodies_) { b.RemoveBody(kv.second.id); b.DestroyBody(kv.second.id); }
    system_.reset();
    jobs_.reset();
    temp_.reset();
}

void Physics::step(float dt, int collisionSteps) {
    if (addedSinceOptimize_ > 400) {
        system_->OptimizeBroadPhase();
        addedSinceOptimize_ = 0;
    }
    int steps = collisionSteps > 0 ? std::clamp(collisionSteps, 1, 4)
                                   : std::clamp((int)std::ceil(dt * 60.0f - 0.05f), 1, 3);
    lastSubDt_ = dt / (float)steps;
    lastStepDt_ = dt;
    system_->Update(dt, steps, temp_.get(), jobs_.get());
}

std::shared_ptr<void> Physics::buildChunkShape(const MeshData& m, float vs) {
    if (m.idx.size() < 3) return nullptr;
    JPH::VertexList verts;
    verts.reserve(m.verts.size());
    for (const MeshVertex& v : m.verts) verts.push_back(JPH::Float3(v.x * vs, v.y * vs, v.z * vs));
    JPH::IndexedTriangleList tris;
    tris.reserve(m.idx.size() / 3);
    for (size_t i = 0; i + 2 < m.idx.size(); i += 3) tris.push_back(JPH::IndexedTriangle(m.idx[i], m.idx[i + 1], m.idx[i + 2], 0));
    JPH::MeshShapeSettings s(std::move(verts), std::move(tris));
    s.mActiveEdgeCosThresholdAngle = 0.996195f;
    JPH::ShapeSettings::ShapeResult r = s.Create();
    if (r.HasError()) return nullptr;
    auto* ref = new JPH::ShapeRefC(r.Get());
    return std::shared_ptr<void>(ref, [](void* p) { delete static_cast<JPH::ShapeRefC*>(p); });
}

void Physics::setChunkCollider(uint64_t key, int cx, int cy, int cz, const std::shared_ptr<void>& shape, uint32_t version) {
    auto& b = bi();
    colliderVersion_[key] = version;
    auto it = chunkBodies_.find(key);
    const float cm = world::kChunkDim * world::gVoxelSize;
    Vec3 mn((float)cx * cm, (float)cy * cm, (float)cz * cm);
    if (!shape) {
        if (it != chunkBodies_.end()) {
            b.RemoveBody(it->second);
            b.DestroyBody(it->second);
            chunkBodies_.erase(it);
            wakeInBox(mn - Vec3(0.5f), mn + Vec3(cm + 0.5f));
        }
        return;
    }
    const JPH::ShapeRefC& s = *static_cast<JPH::ShapeRefC*>(shape.get());
    if (it != chunkBodies_.end()) {
        b.SetShape(it->second, s.GetPtr(), false, JPH::EActivation::DontActivate);
        wakeInBox(mn - Vec3(0.5f), mn + Vec3(cm + 0.5f));
        return;
    }
    JPH::BodyCreationSettings bcs(s.GetPtr(), toJR(mn), JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::STATIC);
    bcs.mUserData = makeUserData(BodyTag::StaticChunk, key);
    bcs.mFriction = 0.8f;
    bcs.mRestitution = 0.05f;
    JPH::BodyID id = b.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    if (id.IsInvalid()) { logf("physics: out of bodies for static chunk"); return; }
    chunkBodies_[key] = id;
    addedSinceOptimize_++;
}

void Physics::removeChunk(uint64_t key) {
    colliderVersion_.erase(key);
    auto it = chunkBodies_.find(key);
    if (it == chunkBodies_.end()) return;
    bi().RemoveBody(it->second);
    bi().DestroyBody(it->second);
    chunkBodies_.erase(it);
}

void Physics::pruneFarChunkColliders(const Vec3& focus, float maxDist, int maxRemove) {
    if (chunkBodies_.empty()) return;
    const float cm = world::kChunkDim * world::gVoxelSize;
    const float maxDist2 = maxDist * maxDist;
    auto& b = bi();
    int removed = 0;
    for (auto it = chunkBodies_.begin(); it != chunkBodies_.end() && removed < maxRemove; ) {
        int cx, cy, cz;
        unpackVoxel(it->first, cx, cy, cz);
        float dx = (cx + 0.5f) * cm - focus.x;
        float dz = (cz + 0.5f) * cm - focus.z;
        if (dx * dx + dz * dz > maxDist2) {
            b.RemoveBody(it->second);
            b.DestroyBody(it->second);
            colliderVersion_.erase(it->first);
            it = chunkBodies_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
}

void Physics::setTerrainTile(int tx, int tz, uint32_t version, float x0, float z0, float spacing, const std::vector<float>& samples) {
    uint64_t k = packVoxel(tx, 0, tz);
    removeTerrainTile(tx, tz);
    uint32_t n = 1;
    while ((size_t)n * n < samples.size()) ++n;
    JPH::HeightFieldShapeSettings hs(samples.data(), JPH::Vec3(0, 0, 0), JPH::Vec3(spacing, 1.0f, spacing), n);
    hs.mBlockSize = 4;
    hs.mBitsPerSample = 8;
    JPH::ShapeSettings::ShapeResult r = hs.Create();
    if (r.HasError()) { logf("terrain tile (%d,%d): %s", tx, tz, r.GetError().c_str()); return; }
    JPH::BodyCreationSettings bcs(r.Get(), JPH::RVec3(x0, 0, z0), JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::STATIC);
    bcs.mUserData = makeUserData(BodyTag::Terrain, k);
    bcs.mFriction = 0.9f;
    JPH::BodyID id = bi().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    if (id.IsInvalid()) { logf("terrain tile (%d,%d): out of physics bodies (%u)", tx, tz, system_->GetNumBodies()); return; }
    terrainBodies_[k] = {id, version};
    addedSinceOptimize_++;
    wakeInBox(Vec3(x0, -100, z0), Vec3(x0 + spacing * (n - 1), 1000, z0 + spacing * (n - 1)));
}

void Physics::removeTerrainTile(int tx, int tz) {
    auto it = terrainBodies_.find(packVoxel(tx, 0, tz));
    if (it == terrainBodies_.end()) return;
    bi().RemoveBody(it->second.id);
    bi().DestroyBody(it->second.id);
    terrainBodies_.erase(it);
}

bool Physics::hasTerrainTile(int tx, int tz, uint32_t version) const {
    auto it = terrainBodies_.find(packVoxel(tx, 0, tz));
    return it != terrainBodies_.end() && it->second.version == version;
}

void Physics::wakeInBox(const Vec3& mn, const Vec3& mx) {
    JPH::AABox box(toJ(mn), toJ(mx));
    bi().ActivateBodiesInAABox(box, system_->GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                               system_->GetDefaultLayerFilter(Layers::MOVING));
}

void Physics::record(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, bool added) {
    if (m.mRelativeContactPointsOn1.empty()) return;
    JPH::RVec3 p = m.GetWorldSpaceContactPointOn1(0);
    JPH::Vec3 n = m.mWorldSpaceNormal;   // from body 1 to body 2
    JPH::Vec3 v1 = b1.GetPointVelocity(p), v2 = b2.GetPointVelocity(p);
    float approach = (v1 - v2).Dot(n);
    bool resting = false;
    if (approach < impactThreshold) {
        // heavy bodies resting on static geometry: report so weak voxels can be crushed
        bool s1 = !b1.IsDynamic(), s2 = !b2.IsDynamic();
        if (s1 == s2) return;
        const JPH::Body& dyn = s1 ? b2 : b1;
        float inv = dyn.GetMotionProperties()->GetInverseMass();
        if (inv <= 0 || 1.0f / inv < crushMass) return;
        resting = true;
    }
    ContactEvent e;
    e.a = b1.GetID(); e.b = b2.GetID();
    e.udA = b1.GetUserData(); e.udB = b2.GetUserData();
    e.point = Vec3((float)p.GetX(), (float)p.GetY(), (float)p.GetZ());
    e.normal = fromJ(n);
    e.approachSpeed = approach;
    e.massA = b1.IsDynamic() ? 1.0f / std::max(1e-6f, b1.GetMotionProperties()->GetInverseMass()) : 0.0f;
    e.massB = b2.IsDynamic() ? 1.0f / std::max(1e-6f, b2.GetMotionProperties()->GetInverseMass()) : 0.0f;
    e.added = added;
    e.resting = resting;
    std::lock_guard<std::mutex> lk(contactMtx_);
    if (contacts_.size() < (resting ? 2048u : 4096u)) contacts_.push_back(e);
}

// Rubble piles mix 700 t slabs with 2 t chunks. An iterative contact solver handles a mass ratio of
// a few hundred poorly: a light piece squeezed under a heavy one sinks and buzzes and the whole heap
// never settles. Between two moving bodies the solver sees the lighter one as at most 10x lighter
// (its effective mass raised for this contact only; contacts with the world, and the blow of a heavy
// mass coming down hard, are untouched).
static void limitMassRatio(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, JPH::ContactSettings& s) {
    if (!b1.IsDynamic() || !b2.IsDynamic()) return;
    (void)m;
    const float i1 = b1.GetMotionProperties()->GetInverseMass(), i2 = b2.GetMotionProperties()->GetInverseMass();
    if (i1 <= 0.0f || i2 <= 0.0f) return;
    constexpr float kMaxRatio = 10.0f;
    // not when the heavy one comes down hard: a falling block meets what is in its way at full weight
    const JPH::Body& heavy = (i1 > i2) ? b2 : b1;
    if (heavy.GetLinearVelocity().LengthSq() > 5.0f * 5.0f) return;
    if (i1 > i2 * kMaxRatio) {           // body 1 is the light one
        float k = kMaxRatio * i2 / i1;
        s.mInvMassScale1 = k;
        s.mInvInertiaScale1 = k;
    } else if (i2 > i1 * kMaxRatio) {
        float k = kMaxRatio * i1 / i2;
        s.mInvMassScale2 = k;
        s.mInvInertiaScale2 = k;
    }
}

void Physics::OnContactAdded(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, JPH::ContactSettings& s) {
    limitMassRatio(b1, b2, m, s);
    record(b1, b2, m, true);
}

void Physics::OnContactPersisted(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m, JPH::ContactSettings& s) {
    limitMassRatio(b1, b2, m, s);
    // persisted contacts with a large closing speed are new hits too (bounces)
    record(b1, b2, m, false);
}

void Physics::takeContacts(std::vector<ContactEvent>& out) {
    std::lock_guard<std::mutex> lk(contactMtx_);
    out.swap(contacts_);
    contacts_.clear();
    if (deterministic_)
        std::sort(out.begin(), out.end(), [](const ContactEvent& x, const ContactEvent& y) {
            // strongest impact first: the per-frame caps of the consumers (crushing, fracture) then spend their
            // budget on the contacts that matter, instead of favouring bodies with a low index
            if (x.approachSpeed != y.approachSpeed) return x.approachSpeed > y.approachSpeed;
            const uint32_t xa = x.a.GetIndexAndSequenceNumber(), ya = y.a.GetIndexAndSequenceNumber();
            if (xa != ya) return xa < ya;
            const uint32_t xb = x.b.GetIndexAndSequenceNumber(), yb = y.b.GetIndexAndSequenceNumber();
            if (xb != yb) return xb < yb;
            if (x.point.x != y.point.x) return x.point.x < y.point.x;
            if (x.point.y != y.point.y) return x.point.y < y.point.y;
            if (x.point.z != y.point.z) return x.point.z < y.point.z;
            return x.added < y.added;
        });
}

Physics::RayHit Physics::castRay(const Vec3& origin, const Vec3& dir, float maxDist, bool movingOnly) {
    RayHit h;
    JPH::RRayCast ray(toJR(origin), toJ(normalize(dir) * maxDist));
    JPH::RayCastResult res;
    JPH::ObjectLayer layer = movingOnly ? Layers::DEBRIS : Layers::MOVING;
    class MovingOnlyFilter : public JPH::ObjectLayerFilter {
    public:
        bool ShouldCollide(JPH::ObjectLayer l) const override { return l != Layers::STATIC; }
    } movingFilter;
    JPH::DefaultObjectLayerFilter defFilter = system_->GetDefaultLayerFilter(layer);
    const JPH::ObjectLayerFilter& olf = movingOnly ? (const JPH::ObjectLayerFilter&)movingFilter : (const JPH::ObjectLayerFilter&)defFilter;
    if (system_->GetNarrowPhaseQuery().CastRay(ray, res, system_->GetDefaultBroadPhaseLayerFilter(Layers::MOVING), olf)) {
        h.hit = true;
        h.body = res.mBodyID;
        h.t = res.mFraction * maxDist;
        JPH::RVec3 p = ray.GetPointOnRay(res.mFraction);
        h.point = Vec3((float)p.GetX(), (float)p.GetY(), (float)p.GetZ());
        JPH::BodyLockRead lock(system_->GetBodyLockInterface(), res.mBodyID);
        if (lock.Succeeded()) {
            const JPH::Body& b = lock.GetBody();
            h.userData = b.GetUserData();
            h.normal = fromJ(b.GetWorldSpaceSurfaceNormal(res.mSubShapeID2, p));
        }
    }
    return h;
}

Physics::RayHit Physics::castRayIgnore(const Vec3& origin, const Vec3& dir, float maxDist, const std::vector<JPH::BodyID>& ignoreBodies) {
    RayHit h;
    JPH::RRayCast ray(toJR(origin), toJ(normalize(dir) * maxDist));
    JPH::RayCastResult res;
    class IgnoreListFilter : public JPH::BodyFilter {
    public:
        const std::vector<JPH::BodyID>* list = nullptr;
        bool ShouldCollide(const JPH::BodyID& id) const override {
            if (!list) return true;
            for (const auto& ig : *list) if (ig == id) return false;
            return true;
        }
        bool ShouldCollideLocked(const JPH::Body& b) const override { return ShouldCollide(b.GetID()); }
    } bf;
    bf.list = &ignoreBodies;
    JPH::DefaultObjectLayerFilter olf = system_->GetDefaultLayerFilter(Layers::MOVING);
    if (system_->GetNarrowPhaseQuery().CastRay(ray, res, system_->GetDefaultBroadPhaseLayerFilter(Layers::MOVING), olf, bf)) {
        h.hit = true;
        h.body = res.mBodyID;
        h.t = res.mFraction * maxDist;
        JPH::RVec3 p = ray.GetPointOnRay(res.mFraction);
        h.point = Vec3((float)p.GetX(), (float)p.GetY(), (float)p.GetZ());
        JPH::BodyLockRead lock(system_->GetBodyLockInterface(), res.mBodyID);
        if (lock.Succeeded()) {
            const JPH::Body& b = lock.GetBody();
            h.userData = b.GetUserData();
            h.normal = fromJ(b.GetWorldSpaceSurfaceNormal(res.mSubShapeID2, p));
        }
    }
    return h;
}

Physics::RayHit Physics::castRayNoChunks(const Vec3& origin, const Vec3& dir, float maxDist, JPH::BodyID ignore) {
    RayHit h;
    class NoChunks : public JPH::BodyFilter {
    public:
        JPH::BodyID skip;
        bool ShouldCollide(const JPH::BodyID& id) const override { return id != skip; }
        bool ShouldCollideLocked(const JPH::Body& b) const override { return tagOf(b.GetUserData()) != BodyTag::StaticChunk; }
    } filter;
    filter.skip = ignore;
    JPH::RRayCast ray(toJR(origin), toJ(normalize(dir) * maxDist));
    JPH::RayCastResult res;
    if (system_->GetNarrowPhaseQuery().CastRay(ray, res, system_->GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                                               system_->GetDefaultLayerFilter(Layers::MOVING), filter)) {
        h.hit = true;
        h.body = res.mBodyID;
        h.t = res.mFraction * maxDist;
        JPH::RVec3 p = ray.GetPointOnRay(res.mFraction);
        h.point = Vec3((float)p.GetX(), (float)p.GetY(), (float)p.GetZ());
        JPH::BodyLockRead lock(system_->GetBodyLockInterface(), res.mBodyID);
        if (lock.Succeeded()) {
            h.userData = lock.GetBody().GetUserData();
            h.normal = fromJ(lock.GetBody().GetWorldSpaceSurfaceNormal(res.mSubShapeID2, p));
        }
    }
    return h;
}

bool Physics::hasAnyTerrainTile(int tx, int tz) const { return terrainBodies_.count(packVoxel(tx, 0, tz)) != 0; }

bool Physics::capsuleBlocked(const Vec3& feet, float radius, float height, float minDepth) {
    float half = std::max(0.01f, (height - 2 * radius) * 0.5f);
    JPH::RefConst<JPH::Shape> cap = new JPH::CapsuleShape(half, radius);
    JPH::RMat44 xf = JPH::RMat44::sTranslation(toJR(feet + Vec3(0, half + radius, 0)));
    class NoChunks : public JPH::BodyFilter {
    public:
        bool ShouldCollideLocked(const JPH::Body& b) const override {
            BodyTag t = tagOf(b.GetUserData());
            return t != BodyTag::StaticChunk && t != BodyTag::Anchor && !b.IsSensor();
        }
    } filter;
    JPH::CollideShapeSettings cs;
    cs.mMaxSeparationDistance = 0.0f;
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> col;
    system_->GetNarrowPhaseQuery().CollideShape(cap, JPH::Vec3::sReplicate(1.0f), xf, cs, JPH::RVec3::sZero(), col,
                                                system_->GetDefaultBroadPhaseLayerFilter(Layers::MOVING),
                                                system_->GetDefaultLayerFilter(Layers::MOVING), filter);
    for (const auto& h : col.mHits)
        if (h.mPenetrationDepth > minDepth) return true;
    return false;
}

int Physics::activeBodies() const {
    return (int)system_->GetNumActiveBodies(JPH::EBodyType::RigidBody);
}

}  // namespace ag
