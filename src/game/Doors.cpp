#include "game/Doors.h"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <deque>

#include "core/FlatSet.h"
#include "core/Log.h"
#include "destruction/Destruction.h"
#include "fx/VolumeSmoke.h"
#include "game/FrameData.h"
#include "game/Script.h"
#include "voxel/VoxelWorld.h"

namespace ag {

namespace {
constexpr uint8_t kMatWood = 6, kMatSheet = 10, kMatWoodPanel = 23;
bool doorMaterial(uint8_t m) { return m == kMatWood || m == kMatSheet || m == kMatWoodPanel; }
uint32_t hash3(int x, int y, int z) {
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return h;
}
float yawOf(const Vec3& along) { return std::atan2(-along.z, along.x); }
// distance from a point to an oriented box (half extents) given in the box's frame
float pointBox(const Vec3& pl, const Vec3& half) {
    const float dx = std::max(0.0f, std::fabs(pl.x) - half.x), dy = std::max(0.0f, std::fabs(pl.y) - half.y), dz = std::max(0.0f, std::fabs(pl.z) - half.z);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
// only dynamic bodies count as something in a door's way (not other doors, not static chunks)
class DynamicOnly : public JPH::BodyFilter {
public:
    JPH::BodyID self;
    bool ShouldCollide(const JPH::BodyID& id) const override { return id != self; }
    bool ShouldCollideLocked(const JPH::Body& b) const override { return b.IsDynamic(); }
};
}  // namespace

std::string Door::state() const {
    if (blocked) return "blocked";
    if (pos <= 1e-3f && target <= 1e-3f) return "closed";
    if (target > pos + 1e-4f) return "opening";
    if (target < pos - 1e-4f) return "closing";
    return "open";
}

void Door::poseAt(float p, Vec3& centre, Quat& rot) const {
    const float yaw0 = yawOf(along);
    if (kind == Hinged) {
        const float yaw = yaw0 + (float)swing * p;
        const Vec3 dir(std::cos(yaw), 0.0f, -std::sin(yaw));
        centre = hinge + dir * (0.5f * width) + Vec3(0, 0.5f * height, 0);
        rot = Quat::axisAngle(Vec3(0, 1, 0), yaw);
    } else if (kind == RollUp) {
        centre = hinge + Vec3(0, 0.5f * height + p, 0);
        rot = Quat::axisAngle(Vec3(0, 1, 0), yaw0);
    } else {
        centre = hinge + along * p + Vec3(0, 0.5f * height, 0);
        rot = Quat::axisAngle(Vec3(0, 1, 0), yaw0);
    }
}
void Door::pose(Vec3& centre, Quat& rot) const { poseAt(pos, centre, rot); }

DoorSystem::DoorSystem(VoxelWorld& world, Physics& phys, Destruction& des, VolumeSmoke* smoke, ScriptHost* scripts)
    : world_(world), phys_(phys), des_(des), smoke_(smoke), scripts_(scripts) {}

DoorSystem::~DoorSystem() {
    for (auto& kv : doors_) dropBody(kv.second);
    if (smoke_) smoke_->setBlockers({});
}

void DoorSystem::claim(int x0, int y0, int z0, int x1, int y1, int z1) { claims_.push_back({x0, y0, z0, x1, y1, z1}); }

JPH::ShapeRefC DoorSystem::shapeFor(const Door& d) const {
    // a hair smaller than the opening so the leaf never rubs on its jambs or lintel
    const JPH::Vec3 half(std::max(0.05f, 0.5f * d.width - 0.02f), std::max(0.05f, 0.5f * d.height - 0.015f), std::max(0.02f, 0.5f * d.thick));
    return new JPH::BoxShape(half, 0.01f);
}

void DoorSystem::makeBody(Door& d) {
    if (!d.body.IsInvalid() || d.broken) return;
    Vec3 c; Quat q;
    d.pose(c, q);
    JPH::BodyCreationSettings s(shapeFor(d).GetPtr(), toJR(c), toJ(q), JPH::EMotionType::Kinematic, Layers::MOVING);
    s.mUserData = makeUserData(BodyTag::Door, d.id);
    s.mFriction = 0.6f;
    d.body = phys_.bi().CreateAndAddBody(s, JPH::EActivation::DontActivate);
    if (!d.body.IsInvalid()) stats_.bodies++;
}

void DoorSystem::dropBody(Door& d) {
    if (d.body.IsInvalid()) return;
    phys_.bi().RemoveBody(d.body);
    phys_.bi().DestroyBody(d.body);
    d.body = JPH::BodyID();
    stats_.bodies--;
}

bool DoorSystem::tryLeaf(int x, int y, int z, std::unordered_set<uint64_t>& seen) {
    const uint8_t pal = world_.get(x, y, z);
    // the leaf's normal: the axis with air on both sides
    int nAx;
    if (!world_.get(x - 1, y, z) && !world_.get(x + 1, y, z)) nAx = 0;
    else if (!world_.get(x, y, z - 1) && !world_.get(x, y, z + 1)) nAx = 2;
    else return false;
    const int aAx = 2 - nAx;   // across the leaf
    auto thin = [&](int px, int py, int pz) {
        if (world_.get(px, py, pz) != pal) return false;
        if (nAx == 0) return !world_.get(px - 1, py, pz) && !world_.get(px + 1, py, pz);
        return !world_.get(px, py, pz - 1) && !world_.get(px, py, pz + 1);
    };
    std::vector<DoorVoxel> leaf;
    std::deque<std::array<int, 3>> q;
    q.push_back({x, y, z});
    seen.insert(packVoxel(x, y, z));
    int a0 = INT32_MAX, a1 = INT32_MIN, y0 = INT32_MAX, y1 = INT32_MIN;
    while (!q.empty() && leaf.size() < 2400) {
        const auto c = q.front();
        q.pop_front();
        leaf.push_back({c[0], c[1], c[2], pal});
        const int a = aAx == 0 ? c[0] : c[2];
        a0 = std::min(a0, a); a1 = std::max(a1, a + 1);
        y0 = std::min(y0, c[1]); y1 = std::max(y1, c[1] + 1);
        const int nb[4][3] = {{aAx == 0 ? 1 : 0, 0, aAx == 2 ? 1 : 0}, {aAx == 0 ? -1 : 0, 0, aAx == 2 ? -1 : 0}, {0, 1, 0}, {0, -1, 0}};
        for (const auto& n : nb) {
            const int px = c[0] + n[0], py = c[1] + n[1], pz = c[2] + n[2];
            const uint64_t k = packVoxel(px, py, pz);
            if (seen.count(k) || !thin(px, py, pz)) continue;
            seen.insert(k);
            q.push_back({px, py, pz});
        }
    }
    const int w = a1 - a0, h = y1 - y0;
    const bool dbg = std::getenv("DOOR_DEBUG") && leaf.size() >= 60;
    if (dbg) logf("leaf candidate at %d %d %d: %zu voxels, %d x %d, normal axis %d", x, y, z, leaf.size(), w, h, nAx);
    Door::Kind kind;
    if (w >= 6 && w <= 18 && h >= 14 && h <= 26) kind = Door::Hinged;
    else if (w > 18 && w <= 48 && h >= 14 && h <= 40) kind = Door::RollUp;
    else return false;
    if ((int)leaf.size() * 100 < w * h * 92) return false;   // not a full panel
    const int p = nAx == 0 ? x : z;
    // in an opening: it stands on a floor and has a lintel over it (and a jamb on at least one side)
    // the frame may sit in the leaf's own plane or one voxel either side of it (a roll-up door on the outer face of a
    // facade, a leaf set in the middle of a thick wall)
    auto at = [&](int a, int yy) {
        for (int dp = -1; dp <= 1; ++dp)
            if (nAx == 0 ? world_.get(p + dp, yy, a) : world_.get(a, yy, p + dp)) return true;
        return false;
    };
    int floorN = 0, lintelN = 0;
    for (int a = a0; a < a1; ++a) { floorN += at(a, y0 - 1) ? 1 : 0; lintelN += at(a, y1) ? 1 : 0; }
    const int ym = (y0 + y1) / 2;
    const bool jambLo = at(a0 - 1, ym) != 0, jambHi = at(a1, ym) != 0;
    if (floorN * 2 < w || lintelN * 2 < w || (!jambLo && !jambHi)) {
        if (dbg) logf("  rejected: floor %d lintel %d of %d, jambs %d %d", floorN, lintelN, w, jambLo, jambHi);
        return false;
    }
    // the elevator's own doors are not ordinary doors
    int bx0, bx1, bz0, bz1;
    if (nAx == 0) { bx0 = p; bx1 = p + 1; bz0 = a0; bz1 = a1; } else { bx0 = a0; bx1 = a1; bz0 = p; bz1 = p + 1; }
    for (const auto& c : claims_)
        if (bx1 > c[0] && bx0 < c[3] && y1 > c[1] && y0 < c[4] && bz1 > c[2] && bz0 < c[5]) return false;
    const uint64_t key = packVoxel(bx0, y0, bz0);
    if (byKey_.count(key)) return false;

    Door d;
    d.id = nextId_++;
    d.kind = kind;
    d.voxels = std::move(leaf);
    d.vx0 = bx0; d.vx1 = bx1; d.vy0 = y0; d.vy1 = y1; d.vz0 = bz0; d.vz1 = bz1;
    d.width = w * VS; d.height = h * VS; d.thick = VS;
    d.normal = nAx == 0 ? Vec3(1, 0, 0) : Vec3(0, 0, 1);
    const Vec3 acrossAxis = nAx == 0 ? Vec3(0, 0, 1) : Vec3(1, 0, 0);
    const float pc = (p + 0.5f) * VS;   // the plane, at the middle of the leaf's thickness
    auto worldAt = [&](float a, float yy) { return nAx == 0 ? Vec3(pc, yy, a) : Vec3(a, yy, pc); };
    d.color = des_.materials().color[pal];
    if (kind == Door::Hinged) {
        // the hinge goes on the side with a jamb (both: chosen by position, so the same door hinges the same way every time)
        const bool hingeLo = jambLo && (!jambHi || (hash3(bx0, y0, bz0) & 1));
        d.hinge = worldAt(hingeLo ? a0 * VS : a1 * VS, y0 * VS);
        d.along = hingeLo ? acrossAxis : acrossAxis * -1.0f;
        d.maxPos = 95.0f * 3.14159265f / 180.0f;
        d.speed = d.maxPos / 0.9f;
        d.locked = (hash3(bx0, y0, bz0) % 9u) == 0u;   // some offices are locked
    } else {
        d.hinge = worldAt((a0 + a1) * 0.5f * VS, y0 * VS);
        d.along = acrossAxis;
        d.maxPos = std::max(0.3f, d.height - 0.25f);
        d.speed = d.height / 2.6f;
        d.locked = true;   // service doors
    }
    // the leaf leaves the static world: it is a door body from now on (booked as a fitting)
    for (const DoorVoxel& v : d.voxels) world_.set(v.x, v.y, v.z, 0);
    des_.bookToFittings(d.voxels.size());
    byKey_[key] = d.id;
    doors_[d.id] = std::move(d);
    stats_.found++;
    return true;
}

void DoorSystem::scanChunk(int cx, int cy, int cz) {
    VoxelChunk* c = world_.chunk(cx, cy, cz);
    if (!c || c->solid == 0) return;
    const MaterialTables& mt = des_.materials();
    std::unordered_set<uint64_t> seen;
    for (int y = 0; y < CH; ++y)
        for (int z = 0; z < CH; ++z)
            for (int x = 0; x < CH; ++x) {
                const uint8_t v = c->at(x, y, z);
                if (!v || !doorMaterial(mt.material[v])) continue;
                const int X = cx * CH + x, Y = cy * CH + y, Z = cz * CH + z;
                if (seen.count(packVoxel(X, Y, Z))) continue;
                tryLeaf(X, Y, Z, seen);
            }
}

bool DoorSystem::frameStands(const Door& d) const {
    const bool nx = (d.vx1 - d.vx0) == 1;   // the leaf is one voxel thick along its normal axis
    const int p = nx ? d.vx0 : d.vz0, a0 = nx ? d.vz0 : d.vx0, a1 = nx ? d.vz1 : d.vx1;
    auto solid = [&](int a, int y) {
        for (int dp = -1; dp <= 1; ++dp)
            if (nx ? world_.get(p + dp, y, a) : world_.get(a, y, p + dp)) return true;
        return false;
    };
    const int ym = (d.vy0 + d.vy1) / 2;
    const bool jamb = solid(a0 - 1, ym) || solid(a1, ym) || solid(a0 - 1, d.vy0 + 2) || solid(a1, d.vy0 + 2);
    int lintel = 0, sill = 0;
    for (int a = a0; a < a1; ++a) { lintel += solid(a, d.vy1) ? 1 : 0; sill += solid(a, d.vy0 - 1) ? 1 : 0; }
    const int w = std::max(1, a1 - a0);
    return (jamb || lintel * 4 >= w) && sill * 4 >= w;
}

void DoorSystem::update(float dt, const Vec3& focus, const Vec3& feet, float radius, float height) {
    // 0. a door whose wall has been destroyed (carved, blown, collapsed) does not hang in the air: it falls as debris
    frameCheck_ += dt;
    if (frameCheck_ >= 0.5f) {
        frameCheck_ = 0.0f;
        for (auto& kv : doors_) {
            Door& d = kv.second;
            if (d.broken || !world_.regionLoadedAtVoxel(d.vx0, d.vz0)) continue;   // (only where the world is loaded)
            if (!frameStands(d)) {
                Vec3 c; Quat q;
                d.pose(c, q);
                blowOff(d, c + d.normal * 0.3f, 0.15f);
                stats_.fellWithWall++;
            }
        }
    }

    // 1. find the leaves round the player (each chunk once; a chunk that was unloaded is scanned again when it comes back,
    //    its door leaves are gone from it by then - the doors themselves stay, keyed by position)
    const auto t0 = std::chrono::steady_clock::now();
    for (auto it = scanned_.begin(); it != scanned_.end();) {
        int cx, cy, cz;
        unpackVoxel(*it, cx, cy, cz);
        if (!world_.chunk(cx, cy, cz)) it = scanned_.erase(it);
        else ++it;
    }
    const int r = 2;   // chunks (4 m each) round the player
    const int fcx = floorDiv((int)std::floor(focus.x / VS), CH), fcy = floorDiv((int)std::floor(focus.y / VS), CH), fcz = floorDiv((int)std::floor(focus.z / VS), CH);
    int budget = 6;    // chunks scanned per frame
    for (int dy = -1; dy <= 1 && budget > 0; ++dy)
        for (int dz = -r; dz <= r && budget > 0; ++dz)
            for (int dx = -r; dx <= r && budget > 0; ++dx) {
                const uint64_t k = chunkKey(fcx + dx, fcy + dy, fcz + dz);
                if (scanned_.count(k) || !world_.chunk(fcx + dx, fcy + dy, fcz + dz)) continue;
                scanned_.insert(k);
                scanChunk(fcx + dx, fcy + dy, fcz + dz);
                --budget;
                stats_.chunksScanned++;
            }
    stats_.lastScanMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();

    // 2. bodies near the player only; move every door
    std::vector<VolumeSmoke::VoxBox> block;
    for (auto& kv : doors_) {
        Door& d = kv.second;
        if (d.broken) continue;
        const float dist = length(d.hinge - focus);
        if (dist < 70.0f) makeBody(d);
        else if (dist > 90.0f) dropBody(d);
        if (std::fabs(d.target - d.pos) > 1e-4f) {
            const float step = d.speed * dt;
            const float next = d.target > d.pos ? std::min(d.target, d.pos + step) : std::max(d.target, d.pos - step);
            if (obstructed(d, next, feet, radius, height)) {
                if (!d.blocked) stats_.blockedEvents++;
                d.blocked = true;
                d.blockedFor += dt;
                std::string act = "wait";
                if (scripts_ && scripts_->ok())
                    act = scripts_->callStr("Door", "on_blocked", {{"blocked_for", ScriptHost::Val::num(d.blockedFor)}, {"state", ScriptHost::Val::str(d.state())}});
                else if (d.blockedFor > 0.6f) act = "reverse";
                if (act == "reverse") {
                    // closing onto someone: open again; opening into something: stop where it is
                    d.target = d.target < d.pos ? d.maxPos : d.pos;
                    d.blocked = false;
                    d.blockedFor = 0.0f;
                }
            } else {
                d.pos = next;
                d.blocked = false;
                d.blockedFor = 0.0f;
            }
        }
        if (!d.body.IsInvalid()) {
            Vec3 c; Quat q;
            d.pose(c, q);
            phys_.bi().MoveKinematic(d.body, toJR(c), toJ(q), std::max(1e-3f, dt));
        }
        if (d.pos <= 0.02f && dist < 140.0f) block.push_back({d.vx0, d.vy0, d.vz0, d.vx1, d.vy1, d.vz1});
    }
    if (smoke_ && block != smoke_->blockers()) smoke_->setBlockers(block);
}

float DoorSystem::freeAngle(const Door& d, int swing) const {
    Door t = d;
    t.swing = swing;
    t.body = JPH::BodyID();   // walls and furniture only
    for (float p = 0.1f; p <= d.maxPos; p += 0.05f)
        if (obstructed(t, p, Vec3(), 0.0f, 0.0f)) return p - 0.05f;
    return d.maxPos;
}

bool DoorSystem::obstructed(const Door& d, float p, const Vec3& feet, float radius, float height) const {
    Vec3 c; Quat q;
    d.poseAt(p, c, q);
    const Vec3 half(0.5f * d.width, 0.5f * d.height, 0.5f * d.thick);
    // the player (a capsule standing at feet)
    if (height > 0.0f) {
        for (int i = 0; i <= 4; ++i) {
            const Vec3 pt = feet + Vec3(0, radius + (height - 2.0f * radius) * (float)i / 4.0f, 0);
            if (pointBox(q.conj().rotate(pt - c), half) < radius) { if (std::getenv("DOOR_DEBUG")) logf("door %u blocked at %.2f rad by the player", d.id, p); return true; }
        }
    }
    // a swinging leaf meets a wall or furniture voxels (not near its hinge, where it is in its own frame)
    if (d.kind == Door::Hinged && p > 0.05f) {
        for (int i = 1; i <= 4; ++i) {
            // (the outermost sample 8 cm in from the free edge: at small angles the edge itself is still in the doorway, a hair
            // from the jamb, and must not count as touching it)
            const float u = (0.2f + 0.8f * (float)i / 4.0f) * (d.width - 0.08f) - 0.5f * d.width;
            for (float yy : {0.2f, 0.5f * d.height, d.height - 0.2f}) {
                const Vec3 pt = c + q.rotate(Vec3(u, yy - 0.5f * d.height, 0));
                if (world_.get((int)std::floor(pt.x / VS), (int)std::floor(pt.y / VS), (int)std::floor(pt.z / VS))) {
                    if (std::getenv("DOOR_DEBUG")) logf("door %u blocked at %.2f rad by voxel %d %d %d (u %.2f y %.2f) pal %d", d.id, p, (int)std::floor(pt.x / VS), (int)std::floor(pt.y / VS), (int)std::floor(pt.z / VS), u, yy, world_.get((int)std::floor(pt.x / VS), (int)std::floor(pt.y / VS), (int)std::floor(pt.z / VS)));
                    return true;
                }
            }
        }
    }
    // a body (crate, debris, a car) in its way
    if (!d.body.IsInvalid()) {
        JPH::BoxShape box(JPH::Vec3(half.x - 0.03f, half.y - 0.03f, half.z + 0.02f));
        JPH::CollideShapeSettings cs;
        JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> hit;
        DynamicOnly bf;
        bf.self = d.body;
        const JPH::RMat44 xf = JPH::RMat44::sRotationTranslation(toJ(q), toJR(c));
        phys_.system().GetNarrowPhaseQuery().CollideShape(&box, JPH::Vec3::sReplicate(1.0f), xf, cs, JPH::RVec3::sZero(), hit,
                                                          JPH::SpecifiedBroadPhaseLayerFilter(JPH::BroadPhaseLayer(1)), JPH::ObjectLayerFilter(), bf);
        if (hit.HadHit()) { if (std::getenv("DOOR_DEBUG")) logf("door %u blocked at %.2f rad by a body", d.id, p); return true; }
    }
    return false;
}

bool DoorSystem::target(const Vec3& eye, const Vec3& fwd, Target& out) const {
    bool found = false;
    for (const auto& kv : doors_) {
        const Door& d = kv.second;
        if (d.broken || d.controlled) continue;
        // the leaf where it is now, and (for an open door) the doorway it closes: looking through an open doorway offers
        // "Close Door" as well as looking at the leaf
        const Vec3 half(0.5f * d.width, 0.5f * d.height, 0.5f * d.thick);
        float dist = 1e9f;
        for (int k = 0; k < (d.closed() ? 1 : 2); ++k) {
            Vec3 c; Quat q;
            d.poseAt(k == 0 ? d.pos : 0.0f, c, q);
            const Vec3 pl = q.conj().rotate(eye - c);
            const float dk = pointBox(pl, half);
            if (dk > reach) continue;
            // the point nearest to the eye must be in front, within a cone
            const Vec3 closest = c + q.rotate(Vec3(std::clamp(pl.x, -half.x, half.x), std::clamp(pl.y, -half.y, half.y), std::clamp(pl.z, -half.z, half.z)));
            const Vec3 to = closest - eye;
            const float tl = length(to);
            if (tl > 1e-3f && dot(to / tl, fwd) < 0.55f) continue;
            dist = std::min(dist, dk);
        }
        if (dist > reach) continue;
        if (found && dist >= out.dist) continue;
        out.id = d.id;
        out.dist = dist;
        out.what = d.kind == Door::RollUp ? "rollup" : "door";
        std::string prompt;
        if (scripts_ && scripts_->ok())
            prompt = scripts_->callStr("Prompt", "text", {{"what", ScriptHost::Val::str(out.what)}, {"state", ScriptHost::Val::str(d.state())}, {"locked", ScriptHost::Val::boolean(d.locked)}});
        if (prompt.empty()) prompt = d.locked ? "Locked" : (d.closed() || d.target < d.pos ? (d.kind == Door::RollUp ? "Raise Door" : "Open Door") : (d.kind == Door::RollUp ? "Lower Door" : "Close Door"));
        out.prompt = prompt;
        found = true;
    }
    return found;
}

std::string DoorSystem::interact(uint32_t id, const Vec3& playerPos, std::string& msg) {
    Door* dp = doorMut(id);
    if (!dp || dp->broken || dp->controlled) return "";
    Door& d = *dp;
    const int side = dot(playerPos - d.hinge, d.normal) >= 0.0f ? 1 : -1;
    const std::string kindName = d.kind == Door::RollUp ? "rollup" : "hinged";
    std::string act;
    if (scripts_ && scripts_->ok())
        act = scripts_->callStr("Door", "interact", {{"kind", ScriptHost::Val::str(kindName)}, {"state", ScriptHost::Val::str(d.state())},
                                                      {"locked", ScriptHost::Val::boolean(d.locked)}, {"player_side", ScriptHost::Val::num(side)}});
    if (act.empty()) act = d.locked ? "rattle" : (d.closed() || d.target < d.pos ? "open" : "close");
    if (act == "rattle") {
        msg = "It's locked.";
    } else if (act == "open") {
        if (d.kind == Door::Hinged && d.pos <= 1e-3f) {
            int swing = -side;
            if (scripts_ && scripts_->ok()) {
                std::vector<ScriptHost::Val> r;
                if (scripts_->call("Door", "swing_side", {{"player_side", ScriptHost::Val::num(side)}}, r) && !r.empty() && r[0].t == ScriptHost::Val::Num)
                    swing = r[0].n >= 0 ? 1 : -1;
            }
            // the leaf turns about +Y by `swing`: pick the sense that moves its free edge to the chosen side of the wall
            const Vec3 dirTest(std::cos(yawOf(d.along) + 0.3f), 0.0f, -std::sin(yawOf(d.along) + 0.3f));
            const float sidePlus = dot(dirTest - d.along, d.normal) >= 0.0f ? 1.0f : -1.0f;   // which side +Y rotation goes to
            d.swing = (sidePlus > 0.0f) == (swing > 0) ? 1 : -1;
            // a leaf that would swing straight into a stair flight, a wall or furniture swings the other way (as the
            // builder would have hung it); if both sides are tight, the side with more room
            const float freeHere = freeAngle(d, d.swing), freeOther = freeAngle(d, -d.swing);
            if (freeHere < std::min(d.maxPos, 1.2f) && freeOther > freeHere) d.swing = -d.swing;
        }
        d.target = d.maxPos;
        msg = d.kind == Door::RollUp ? "Door raised." : "Door opened.";
    } else if (act == "close") {
        d.target = 0.0f;
        msg = d.kind == Door::RollUp ? "Door lowered." : "Door closed.";
    }
    std::string sound;
    if (scripts_ && scripts_->ok())
        sound = scripts_->callStr("Door", "sound", {{"kind", ScriptHost::Val::str(kindName)}, {"action", ScriptHost::Val::str(act)}});
    if (sound.empty()) sound = act == "rattle" ? "door_locked" : (d.kind == Door::RollUp ? "rollup" : (act == "open" ? "door_open" : "door_close"));
    return sound;
}

void DoorSystem::blowOff(Door& d, const Vec3& from, float power) {
    if (d.broken) return;
    Vec3 c; Quat q;
    d.pose(c, q);
    // the leaf as a voxel grid in its own frame: x across, y up, z through
    const int w = std::max(1, (int)std::lround(d.width / VS)), h = std::max(1, (int)std::lround(d.height / VS));
    VoxelGrid g;
    g.vs = VS;
    g.resize(w, h, 1);
    int n = 0;
    for (const DoorVoxel& v : d.voxels) {
        const Vec3 wc((v.x + 0.5f) * VS, (v.y + 0.5f) * VS, (v.z + 0.5f) * VS);
        // where the voxel sat in the closed leaf, in leaf coordinates
        Vec3 c0; Quat q0;
        d.poseAt(0.0f, c0, q0);
        const Vec3 l = q0.conj().rotate(wc - c0) + Vec3(0.5f * d.width, 0.5f * d.height, 0.0f);
        const int gx = std::clamp((int)std::floor(l.x / VS), 0, w - 1), gy = std::clamp((int)std::floor(l.y / VS), 0, h - 1);
        if (!g.at(gx, gy, 0)) { g.ref(gx, gy, 0) = v.pal; ++n; }
    }
    dropBody(d);
    d.broken = true;
    const Vec3 origin = c - q.rotate(Vec3(0.5f * d.width, 0.5f * d.height, 0.5f * VS));
    Vec3 dir = c - from;
    const float dl = length(dir);
    dir = dl > 1e-3f ? dir / dl : d.normal;
    const Vec3 vel = dir * std::min(22.0f, 5.0f + 6.0f * power) + Vec3(0, 2.0f, 0);
    const Vec3 ang(dir.z * 3.0f, 1.5f, -dir.x * 3.0f);
    if (n > 0 && des_.spawnBody(g, origin, q, vel, ang, 0)) des_.bookFittingsToBodies((uint64_t)n);
    else des_.bookFittingsToBodies(0);
    stats_.blownOff++;
}

void DoorSystem::onExplosion(const Vec3& centre, float radius, float power) {
    for (auto& kv : doors_) {
        Door& d = kv.second;
        if (d.broken) continue;
        Vec3 c; Quat q;
        d.pose(c, q);
        const float dist = length(c - centre);
        const float reachM = radius * 1.6f + 0.5f * d.width;
        if (dist > reachM) continue;
        const float k = 1.0f - dist / reachM;
        const float tough = des_.materials().material[d.voxels.empty() ? 0 : d.voxels[0].pal] == kMatSheet ? 0.6f : 1.2f;
        d.hp -= power * k * tough;
        if (d.hp <= 0.0f) blowOff(d, centre, power);
    }
}

uint32_t DoorSystem::addSliding(const std::vector<DoorVoxel>& leaf, const Vec3& slideDir) {
    if (leaf.empty()) return 0;
    int x0 = INT32_MAX, y0 = INT32_MAX, z0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN, z1 = INT32_MIN;
    for (const DoorVoxel& v : leaf) {
        x0 = std::min(x0, v.x); x1 = std::max(x1, v.x + 1);
        y0 = std::min(y0, v.y); y1 = std::max(y1, v.y + 1);
        z0 = std::min(z0, v.z); z1 = std::max(z1, v.z + 1);
    }
    Door d;
    d.id = nextId_++;
    d.kind = Door::Sliding;
    d.controlled = true;
    d.voxels = leaf;
    d.vx0 = x0; d.vx1 = x1; d.vy0 = y0; d.vy1 = y1; d.vz0 = z0; d.vz1 = z1;
    const bool alongZ = (z1 - z0) >= (x1 - x0);
    d.width = (alongZ ? z1 - z0 : x1 - x0) * VS;
    d.height = (y1 - y0) * VS;
    d.thick = (alongZ ? x1 - x0 : z1 - z0) * VS;
    d.normal = alongZ ? Vec3(1, 0, 0) : Vec3(0, 0, 1);
    d.along = normalize(slideDir);
    d.hinge = Vec3((x0 + x1) * 0.5f * VS, y0 * VS, (z0 + z1) * 0.5f * VS);
    d.maxPos = std::max(0.3f, d.width - 0.08f);
    d.speed = d.width / 1.4f;
    d.color = des_.materials().color[leaf[0].pal];
    for (const DoorVoxel& v : leaf) world_.set(v.x, v.y, v.z, 0);
    des_.bookToFittings(leaf.size());
    byKey_[packVoxel(x0, y0, z0)] = d.id;
    const uint32_t id = d.id;
    doors_[id] = std::move(d);
    return id;
}

void DoorSystem::command(uint32_t id, bool open) {
    if (Door* d = doorMut(id)) if (!d->broken) d->target = open ? d->maxPos : 0.0f;
}

const Door* DoorSystem::door(uint32_t id) const {
    auto it = doors_.find(id);
    return it == doors_.end() ? nullptr : &it->second;
}
Door* DoorSystem::doorMut(uint32_t id) {
    auto it = doors_.find(id);
    return it == doors_.end() ? nullptr : &it->second;
}

void DoorSystem::draw(FrameData& f, const Vec3& cam) const {
    for (const auto& kv : doors_) {
        const Door& d = kv.second;
        if (d.broken || length(d.hinge - cam) > 140.0f) continue;
        Vec3 c; Quat q;
        d.pose(c, q);
        const Vec3 half(0.5f * d.width, 0.5f * d.height, 0.5f * d.thick);
        const uint32_t dark = 0xFF282A2Fu, mid = 0xFF666A70u, steel = 0xFF9AA2ACu;
        const uint32_t brass = 0xFFD9A640u, glass = 0xCC7FB8D8u;
        const uint32_t woodDark = 0xFF473120u, woodMid = 0xFF6E4B2Fu;
        // Core door leaf
        const uint32_t baseCol = (d.kind == Door::Hinged) ? woodMid : d.color;
        f.cubes.push_back({c, q, half, baseCol, 0});
        if (d.kind == Door::Hinged) {
            const float ft = 0.055f;  // outer stile/rail border width
            const float zOff = half.z + 0.008f;
            // Perimeter dark steel edge frame around the leaf (left, right, top, bottom)
            f.cubes.push_back({c + q.rotate(Vec3(-half.x + 0.5f * ft, 0, 0)), q, Vec3(0.5f * ft, half.y, half.z + 0.006f), dark, 0});
            f.cubes.push_back({c + q.rotate(Vec3(half.x - 0.5f * ft, 0, 0)), q, Vec3(0.5f * ft, half.y, half.z + 0.006f), dark, 0});
            f.cubes.push_back({c + q.rotate(Vec3(0, half.y - 0.5f * ft, 0)), q, Vec3(half.x, 0.5f * ft, half.z + 0.006f), dark, 0});
            f.cubes.push_back({c + q.rotate(Vec3(0, -half.y + 0.5f * ft, 0)), q, Vec3(half.x, 0.5f * ft, half.z + 0.006f), dark, 0});

            // Both faces: kickplate, recessed lower panels, upper vision glass + mullions, brass lever handle + lock plate
            const float kickH = std::min(0.24f, d.height * 0.13f);
            const float winY0 = d.height * 0.56f, winY1 = d.height * 0.88f;
            const float winHW = std::max(0.08f, half.x - 0.14f);
            const float winHH = 0.5f * (winY1 - winY0);
            const float winCY = 0.5f * (winY0 + winY1) - half.y;
            const float panY0 = kickH + 0.08f, panY1 = d.height * 0.46f;
            const float panHH = 0.5f * (panY1 - panY0);
            const float panCY = 0.5f * (panY0 + panY1) - half.y;
            const float panHW = std::max(0.06f, 0.5f * (half.x - 0.16f));

            for (float s : {1.0f, -1.0f}) {
                // Brushed steel kickplate
                f.cubes.push_back({c + q.rotate(Vec3(0, -half.y + 0.5f * kickH, s * zOff)), q, Vec3(half.x - 0.01f, 0.5f * kickH, 0.009f), steel, 0});
                // Lower recessed wood molding panels (left & right)
                if (panHH > 0.08f && panHW > 0.06f) {
                    for (float side : {-1.0f, 1.0f}) {
                        const float px = side * (panHW + 0.03f);
                        f.cubes.push_back({c + q.rotate(Vec3(px, panCY, s * (half.z + 0.006f))), q, Vec3(panHW, panHH, 0.007f), woodDark, 0});
                    }
                }
                // Upper glass vision window + steel mullion cross
                if (winHH > 0.08f && winHW > 0.08f) {
                    f.cubes.push_back({c + q.rotate(Vec3(0, winCY, s * (half.z + 0.005f))), q, Vec3(winHW + 0.025f, winHH + 0.025f, 0.007f), dark, 0});
                    f.cubes.push_back({c + q.rotate(Vec3(0, winCY, s * (half.z + 0.011f))), q, Vec3(winHW, winHH, 0.005f), glass, 0});
                    // Mullions (vertical + horizontal cross)
                    f.cubes.push_back({c + q.rotate(Vec3(0, winCY, s * (half.z + 0.015f))), q, Vec3(0.015f, winHH, 0.006f), dark, 0});
                    f.cubes.push_back({c + q.rotate(Vec3(0, winCY, s * (half.z + 0.015f))), q, Vec3(winHW, 0.015f, 0.006f), dark, 0});
                }
                // Escutcheon backplate + keyhole + brass lever handle
                const float hy = std::min(1.02f, d.height * 0.48f) - half.y;
                f.cubes.push_back({c + q.rotate(Vec3(half.x - 0.11f, hy - 0.02f, s * (half.z + 0.014f))), q, Vec3(0.035f, 0.09f, 0.012f), steel, 0});
                f.cubes.push_back({c + q.rotate(Vec3(half.x - 0.15f, hy, s * (half.z + 0.038f))), q, Vec3(0.075f, 0.017f, 0.018f), brass, 0});
                f.cubes.push_back({c + q.rotate(Vec3(half.x - 0.09f, hy, s * (half.z + 0.024f))), q, Vec3(0.022f, 0.024f, 0.020f), brass, 0});
            }
            // Triple steel barrel hinges along hinge edge
            for (float frac : {0.14f, 0.50f, 0.86f}) {
                f.cubes.push_back({c + q.rotate(Vec3(-half.x + 0.01f, d.height * frac - half.y, 0.0f)), q, Vec3(0.022f, 0.065f, half.z + 0.014f), mid, 0});
            }
        } else if (d.kind == Door::RollUp) {
            for (int i = 1; i < 6; ++i)   // the slats
                f.cubes.push_back({c + q.rotate(Vec3(0, -half.y + d.height * (float)i / 6.0f, 0)), q, Vec3(half.x, 0.015f, half.z + 0.01f), mid, 0});
            f.cubes.push_back({c + q.rotate(Vec3(0, -half.y + 0.12f, half.z + 0.03f)), q, Vec3(0.18f, 0.025f, 0.025f), dark, 0});
        }
    }
}

}  // namespace ag
