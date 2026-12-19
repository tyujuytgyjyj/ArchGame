#include "vox3d_shim.h"
#include "core.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

struct ShimShape {
    bool alive = false;
    uint16_t gen = 1;
    b3BodyId body = {0, 0, 0};
    b3ShapeType type = b3_voxelShape;
    b3SurfaceMaterial material = {0.6f, 0.05f, 0};
    const b3HullData* hull = nullptr;
};

struct ShimBody {
    bool alive = false;
    uint16_t gen = 1;
    b3BodyType type = b3_dynamicBody;
    b3WorldTransform xf = {{0.0, 0.0, 0.0}, {0.0f, 0.0f, 0.0f, 1.0f}};
    b3Vec3 linVel = {0.0f, 0.0f, 0.0f};
    b3Vec3 angVel = {0.0f, 0.0f, 0.0f};
    b3Pos worldCom = {0.0, 0.0, 0.0};
    b3MassData massData = {1.0f, {0.0f, 0.0f, 0.0f}, {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    bool awake = true;
    float linearDamping = 0.05f;
    float angularDamping = 0.2f;
    float gravityScale = 1.0f;
    float sleepThreshold = 0.05f;
    bool enableSleep = true;
    bool isBullet = false;
    b3MotionLocks locks = {};
    std::vector<b3ShapeId> shapes;
    std::vector<b3ContactData> contacts;
};

struct RecordedSplit {
    b3BodyId parentBody = {0, 0, 0};
    b3WorldTransform parentXf = {{0, 0, 0}, {0, 0, 0, 1}};
    b3BodyId childBody = {0, 0, 0};
    b3WorldTransform childXf = {{0, 0, 0}, {0, 0, 0, 1}};
    int fragmentIndex = 0;
    float voxelSize = 0.5f;
    std::vector<b3Vec3i> rcells;
    Vox3dShimSplitFragment pub = {};
};

struct ShimWorld {
    bool alive = false;
    uint16_t gen = 1;
    b3World pub = {};
    std::vector<ShimBody> bodies;
    std::vector<ShimShape> shapes;
    b3BodyId lastCreatedBody = {0, 0, 0};
    b3BodyId staticDummyBody = {0, 0, 0};
    b3ShapeId staticDummyShape = {0, 0, 0};
    bool inStep = false;
    b3BodyId activeSplitParent = {0, 0, 0};
    b3WorldTransform activeSplitParentXf = {{0, 0, 0}, {0, 0, 0, 1}};
    int activeSplitChildCount = 0;
    std::vector<RecordedSplit> splits;
};

std::vector<ShimWorld*> gWorlds;

ShimWorld* getWorld(b3WorldId id) {
    if (id.index1 == 0 || id.index1 > gWorlds.size()) return nullptr;
    ShimWorld* w = gWorlds[id.index1 - 1];
    if (!w || !w->alive || w->gen != id.generation) return nullptr;
    return w;
}

ShimWorld* getWorld0(uint16_t w0) {
    if (w0 >= gWorlds.size()) return nullptr;
    ShimWorld* w = gWorlds[w0];
    return (w && w->alive) ? w : nullptr;
}

ShimBody* getBody(b3BodyId id) {
    ShimWorld* w = getWorld0(id.world0);
    if (!w || id.index1 <= 0 || (size_t)id.index1 > w->bodies.size()) return nullptr;
    ShimBody& b = w->bodies[(size_t)(id.index1 - 1)];
    return (b.alive && b.gen == id.generation) ? &b : nullptr;
}

ShimShape* getShape(b3ShapeId id) {
    ShimWorld* w = getWorld0(id.world0);
    if (!w || id.index1 <= 0 || (size_t)id.index1 > w->shapes.size()) return nullptr;
    ShimShape& s = w->shapes[(size_t)(id.index1 - 1)];
    return (s.alive && s.gen == id.generation) ? &s : nullptr;
}

b3ShapeId firstShapeOf(ShimWorld* w, b3BodyId bid) {
    ShimBody* b = getBody(bid);
    if (b && !b->shapes.empty()) return b->shapes[0];
    return w ? w->staticDummyShape : b3ShapeId{0, 0, 0};
}

}  // namespace

extern "C" {

uint64_t b3GetTicks(void) {
    using clk = std::chrono::steady_clock;
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(clk::now().time_since_epoch()).count();
}

float b3GetMilliseconds(uint64_t ticks) {
    uint64_t now = b3GetTicks();
    return (now >= ticks) ? (float)((double)(now - ticks) * 1e-6) : 0.0f;
}

b3WorldId vox3dShimCreateWorld(b3Vec3 gravity) {
    uint16_t slot = 0;
    for (size_t i = 0; i < gWorlds.size(); ++i) {
        if (!gWorlds[i] || !gWorlds[i]->alive) {
            slot = (uint16_t)(i + 1);
            break;
        }
    }
    if (slot == 0) {
        gWorlds.push_back(new ShimWorld());
        slot = (uint16_t)gWorlds.size();
    } else if (!gWorlds[slot - 1]) {
        gWorlds[slot - 1] = new ShimWorld();
    }
    ShimWorld* w = gWorlds[slot - 1];
    w->alive = true;
    w->gen++;
    if (w->gen == 0) w->gen = 1;
    w->bodies.clear();
    w->shapes.clear();
    w->lastCreatedBody = {0, 0, 0};
    w->pub = {};
    w->pub.id = {slot, w->gen};
    w->pub.gravity = gravity;
    w->pub.workerCount = 1;
    w->pub.fractureWorld = nullptr;

    // Create dummy static world body+shape for static-world/terrain contacts
    b3BodyDef sbd = b3DefaultBodyDef();
    sbd.type = b3_staticBody;
    w->staticDummyBody = b3CreateBody(w->pub.id, &sbd);
    b3ShapeDef ssd = b3DefaultShapeDef();
    w->staticDummyShape = b3CreateVoxelShape(w->staticDummyBody, &ssd, nullptr);
    w->lastCreatedBody = {0, 0, 0};
    return w->pub.id;
}

void vox3dShimDestroyWorld(b3WorldId id) {
    ShimWorld* w = getWorld(id);
    if (!w) return;
    if (w->pub.fractureWorld) {
        b3FractureWorld_Destroy(&w->pub);
    }
    w->bodies.clear();
    w->shapes.clear();
    w->alive = false;
}

void vox3dShimStep(b3WorldId id, float dt) {
    ShimWorld* w = getWorld(id);
    if (!w || !w->pub.fractureWorld) return;
    w->splits.clear();
    w->activeSplitParent = {0, 0, 0};
    w->activeSplitChildCount = 0;
    w->inStep = true;
    b3FractureWorld_Step(&w->pub, dt);
    w->inStep = false;
    w->activeSplitParent = {0, 0, 0};
}

int vox3dShimGetSplitCount(b3WorldId worldId) {
    ShimWorld* w = getWorld(worldId);
    return w ? (int)w->splits.size() : 0;
}

const Vox3dShimSplitFragment* vox3dShimGetSplit(b3WorldId worldId, int index) {
    ShimWorld* w = getWorld(worldId);
    if (!w || index < 0 || index >= (int)w->splits.size()) return nullptr;
    RecordedSplit& rs = w->splits[(size_t)index];
    rs.pub.parentBody = rs.parentBody;
    rs.pub.parentXf = rs.parentXf;
    rs.pub.childBody = rs.childBody;
    rs.pub.childXf = rs.childXf;
    rs.pub.fragmentIndex = rs.fragmentIndex;
    rs.pub.cellCount = (int)rs.rcells.size();
    rs.pub.rcells = rs.rcells.empty() ? nullptr : rs.rcells.data();
    rs.pub.voxelSize = rs.voxelSize;
    return &rs.pub;
}

b3BodyId vox3dShimGetLastCreatedBody(b3WorldId id) {
    ShimWorld* w = getWorld(id);
    return w ? w->lastCreatedBody : b3BodyId{0, 0, 0};
}

void vox3dShimSyncBody(b3BodyId id, b3WorldTransform xf, b3Vec3 linVel, b3Vec3 angVel,
                       b3Pos worldCom, float mass, b3Mat33 inertia, bool awake) {
    ShimBody* b = getBody(id);
    if (!b) return;
    b->xf = xf;
    b->linVel = linVel;
    b->angVel = angVel;
    b->worldCom = worldCom;
    b->massData.mass = std::max(0.5f, mass);
    b->massData.inertia = inertia;
    b->massData.center = b3InvTransformWorldPoint(xf, worldCom);
    b->awake = awake;
}

void vox3dShimClearContacts(b3WorldId id) {
    ShimWorld* w = getWorld(id);
    if (!w) return;
    for (ShimBody& b : w->bodies) {
        if (b.alive) b.contacts.clear();
    }
}

void vox3dShimPushContact(b3WorldId id, b3BodyId bodyA, b3BodyId bodyB, bool otherStatic,
                          b3Vec3 normalAtoB, b3Pos worldPt, float normalVelocity, float totalNormalImpulse) {
    ShimWorld* w = getWorld(id);
    if (!w) return;
    ShimBody* ba = getBody(bodyA);
    if (!ba) return;
    b3BodyId realB = otherStatic ? w->staticDummyBody : bodyB;
    b3ShapeId sA = firstShapeOf(w, bodyA);
    b3ShapeId sB = otherStatic ? w->staticDummyShape : firstShapeOf(w, realB);

    b3ContactData cd = {};
    cd.shapeIdA = sA;
    cd.shapeIdB = sB;
    cd.manifoldCount = 1;
    cd.manifolds[0].normal = normalAtoB;
    cd.manifolds[0].pointCount = 1;
    b3ManifoldPoint& mp = cd.manifolds[0].points[0];
    mp.anchorA = {(float)(worldPt.x - ba->worldCom.x), (float)(worldPt.y - ba->worldCom.y), (float)(worldPt.z - ba->worldCom.z)};
    if (ShimBody* bb = getBody(realB)) {
        mp.anchorB = {(float)(worldPt.x - bb->worldCom.x), (float)(worldPt.y - bb->worldCom.y), (float)(worldPt.z - bb->worldCom.z)};
    }
    mp.normalVelocity = normalVelocity;
    mp.totalNormalImpulse = totalNormalImpulse;
    if (ba->contacts.size() < 32) ba->contacts.push_back(cd);
}

void vox3dShimDestroyBody(b3BodyId id) {
    b3DestroyBody(id);
}

b3World* b3GetWorldFromId(b3WorldId id) {
    ShimWorld* w = getWorld(id);
    return w ? &w->pub : nullptr;
}

b3BodyDef b3DefaultBodyDef(void) {
    b3BodyDef d = {};
    d.type = b3_dynamicBody;
    d.rotation = b3Quat_identity;
    d.linearDamping = 0.05f;
    d.angularDamping = 0.2f;
    d.gravityScale = 1.0f;
    d.sleepThreshold = 0.05f;
    d.enableSleep = true;
    d.internalValue = B3_SECRET_COOKIE;
    return d;
}

b3ShapeDef b3DefaultShapeDef(void) {
    b3ShapeDef d = {};
    d.baseMaterial.friction = 0.7f;
    d.baseMaterial.restitution = 0.05f;
    d.density = 1.0f;
    d.enableContactEvents = true;
    d.internalValue = B3_SECRET_COOKIE;
    return d;
}

b3BodyId b3CreateBody(b3WorldId worldId, const b3BodyDef* def) {
    ShimWorld* w = getWorld(worldId);
    if (!w || !def) return {0, 0, 0};
    int32_t idx1 = 0;
    for (size_t i = 0; i < w->bodies.size(); ++i) {
        if (!w->bodies[i].alive) {
            idx1 = (int32_t)(i + 1);
            break;
        }
    }
    if (idx1 == 0) {
        w->bodies.emplace_back();
        idx1 = (int32_t)w->bodies.size();
    }
    ShimBody& b = w->bodies[(size_t)(idx1 - 1)];
    b.alive = true;
    b.gen++;
    if (b.gen == 0) b.gen = 1;
    b.type = def->type;
    b.xf = {def->position, def->rotation};
    b.linVel = def->linearVelocity;
    b.angVel = def->angularVelocity;
    b.worldCom = def->position;
    b.massData = {1000.0f, {0, 0, 0}, {{1000, 0, 0}, {0, 1000, 0}, {0, 0, 1000}}};
    b.awake = (def->type != b3_staticBody);
    b.linearDamping = def->linearDamping;
    b.angularDamping = def->angularDamping;
    b.gravityScale = def->gravityScale;
    b.sleepThreshold = def->sleepThreshold;
    b.enableSleep = def->enableSleep;
    b.isBullet = def->isBullet;
    b.locks = def->motionLocks;
    b.shapes.clear();
    b.contacts.clear();
    b3BodyId bid = {idx1, (uint16_t)(worldId.index1 - 1), b.gen};
    w->lastCreatedBody = bid;
    return bid;
}

void b3DestroyBody(b3BodyId bodyId) {
    ShimWorld* w = getWorld0(bodyId.world0);
    ShimBody* b = getBody(bodyId);
    if (!w || !b) return;
    if (w->inStep) {
        w->activeSplitParent = bodyId;
        w->activeSplitParentXf = b->xf;
        w->activeSplitChildCount = 0;
    }
    for (b3ShapeId sid : b->shapes) {
        if (ShimShape* s = getShape(sid)) s->alive = false;
    }
    b->shapes.clear();
    b->contacts.clear();
    b->alive = false;
}

bool b3Body_IsValid(b3BodyId bodyId) { return getBody(bodyId) != nullptr; }
b3BodyType b3Body_GetType(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->type : b3_staticBody; }
b3WorldTransform b3Body_GetTransform(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->xf : b3WorldTransform{{0, 0, 0}, b3Quat_identity}; }
b3Vec3 b3Body_GetLinearVelocity(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->linVel : b3Vec3_zero; }
b3Vec3 b3Body_GetAngularVelocity(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->angVel : b3Vec3_zero; }
void b3Body_SetAngularVelocity(b3BodyId bodyId, b3Vec3 v) { if (ShimBody* b = getBody(bodyId)) b->angVel = v; }
b3Pos b3Body_GetWorldCenter(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->worldCom : b3Pos{0, 0, 0}; }
b3Vec3 b3Body_GetWorldPointVelocity(b3BodyId bodyId, b3Pos worldPt) {
    ShimBody* b = getBody(bodyId);
    if (!b) return b3Vec3_zero;
    b3Vec3 r = {(float)(worldPt.x - b->worldCom.x), (float)(worldPt.y - b->worldCom.y), (float)(worldPt.z - b->worldCom.z)};
    return b3Add(b->linVel, b3Cross(b->angVel, r));
}
float b3Body_GetMass(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->massData.mass : 0.0f; }
b3MassData b3Body_GetMassData(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->massData : b3MassData{}; }
bool b3Body_IsAwake(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->awake : false; }
float b3Body_GetLinearDamping(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->linearDamping : 0.0f; }
void b3Body_SetLinearDamping(b3BodyId bodyId, float v) { if (ShimBody* b = getBody(bodyId)) b->linearDamping = v; }
float b3Body_GetAngularDamping(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->angularDamping : 0.0f; }
void b3Body_SetAngularDamping(b3BodyId bodyId, float v) { if (ShimBody* b = getBody(bodyId)) b->angularDamping = v; }
float b3Body_GetGravityScale(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->gravityScale : 1.0f; }
void b3Body_SetGravityScale(b3BodyId bodyId, float v) { if (ShimBody* b = getBody(bodyId)) b->gravityScale = v; }
float b3Body_GetSleepThreshold(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->sleepThreshold : 0.05f; }
void b3Body_SetSleepThreshold(b3BodyId bodyId, float v) { if (ShimBody* b = getBody(bodyId)) b->sleepThreshold = v; }
bool b3Body_IsSleepEnabled(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->enableSleep : true; }
void b3Body_EnableSleep(b3BodyId bodyId, bool v) { if (ShimBody* b = getBody(bodyId)) b->enableSleep = v; }
bool b3Body_IsBullet(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->isBullet : false; }
void b3Body_SetBullet(b3BodyId bodyId, bool v) { if (ShimBody* b = getBody(bodyId)) b->isBullet = v; }
b3MotionLocks b3Body_GetMotionLocks(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? b->locks : b3MotionLocks{}; }
void b3Body_SetMotionLocks(b3BodyId bodyId, b3MotionLocks v) { if (ShimBody* b = getBody(bodyId)) b->locks = v; }
int b3Body_GetJointCount(b3BodyId bodyId) { (void)bodyId; return 0; }
int b3Body_GetShapeCount(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? (int)b->shapes.size() : 0; }
int b3Body_GetShapes(b3BodyId bodyId, b3ShapeId* out, int cap) {
    ShimBody* b = getBody(bodyId);
    if (!b || !out || cap <= 0) return 0;
    int n = std::min(cap, (int)b->shapes.size());
    for (int i = 0; i < n; ++i) out[i] = b->shapes[(size_t)i];
    return n;
}
int b3Body_GetContactCapacity(b3BodyId bodyId) { ShimBody* b = getBody(bodyId); return b ? (int)b->contacts.size() : 0; }
int b3Body_GetContactData(b3BodyId bodyId, b3ContactData* out, int cap) {
    ShimBody* b = getBody(bodyId);
    if (!b || !out || cap <= 0) return 0;
    int n = std::min(cap, (int)b->contacts.size());
    for (int i = 0; i < n; ++i) out[i] = b->contacts[(size_t)i];
    return n;
}

static b3ShapeId allocShape(ShimWorld* w, b3BodyId bodyId, const b3ShapeDef* def, b3ShapeType type, const b3HullData* hull) {
    ShimBody* b = getBody(bodyId);
    if (!w || !b) return {0, 0, 0};
    int32_t idx1 = 0;
    for (size_t i = 0; i < w->shapes.size(); ++i) {
        if (!w->shapes[i].alive) { idx1 = (int32_t)(i + 1); break; }
    }
    if (idx1 == 0) {
        w->shapes.emplace_back();
        idx1 = (int32_t)w->shapes.size();
    }
    ShimShape& s = w->shapes[(size_t)(idx1 - 1)];
    s.alive = true;
    s.gen++;
    if (s.gen == 0) s.gen = 1;
    s.body = bodyId;
    s.type = type;
    if (def) s.material = def->baseMaterial;
    s.hull = hull;
    b3ShapeId sid = {idx1, bodyId.world0, s.gen};
    b->shapes.push_back(sid);
    return sid;
}

b3ShapeId b3CreateVoxelShape(b3BodyId bodyId, const b3ShapeDef* def, const b3VoxelData* vd) {
    ShimWorld* w = getWorld0(bodyId.world0);
    b3ShapeId sid = allocShape(w, bodyId, def, b3_voxelShape, nullptr);
    if (w && w->inStep && w->activeSplitParent.index1 != 0 && vd && vd->cells && vd->count > 0) {
        ShimBody* cb = getBody(bodyId);
        if (cb) {
            RecordedSplit rs;
            rs.parentBody = w->activeSplitParent;
            rs.parentXf = w->activeSplitParentXf;
            rs.childBody = bodyId;
            rs.childXf = cb->xf;
            rs.fragmentIndex = w->activeSplitChildCount++;
            rs.voxelSize = vd->voxelSize;
            rs.rcells.assign(vd->cells, vd->cells + vd->count);
            w->splits.push_back(std::move(rs));
        }
    }
    return sid;
}
b3ShapeId b3CreateHullShape(b3BodyId bodyId, const b3ShapeDef* def, const b3HullData* hull) {
    return allocShape(getWorld0(bodyId.world0), bodyId, def, b3_hullShape, hull);
}
bool b3Shape_IsValid(b3ShapeId shapeId) { return getShape(shapeId) != nullptr; }
b3BodyId b3Shape_GetBody(b3ShapeId shapeId) { ShimShape* s = getShape(shapeId); return s ? s->body : b3BodyId{0, 0, 0}; }
b3ShapeType b3Shape_GetType(b3ShapeId shapeId) { ShimShape* s = getShape(shapeId); return s ? s->type : b3_voxelShape; }
b3SurfaceMaterial b3Shape_GetSurfaceMaterial(b3ShapeId shapeId) { ShimShape* s = getShape(shapeId); return s ? s->material : b3SurfaceMaterial{}; }
void b3Shape_SetSurfaceMaterial(b3ShapeId shapeId, b3SurfaceMaterial m) { if (ShimShape* s = getShape(shapeId)) s->material = m; }
const b3HullData* b3Shape_GetHull(b3ShapeId shapeId) { ShimShape* s = getShape(shapeId); return s ? s->hull : nullptr; }

b3VoxelData* b3CreateVoxelData(const b3Vec3i* cells, int count, float voxelSize) {
    b3VoxelData* vd = (b3VoxelData*)calloc(1, sizeof(b3VoxelData));
    if (!vd) return nullptr;
    vd->count = count;
    vd->voxelSize = voxelSize;
    if (cells && count > 0) {
        vd->cells = (b3Vec3i*)malloc((size_t)count * sizeof(b3Vec3i));
        if (vd->cells) memcpy(vd->cells, cells, (size_t)count * sizeof(b3Vec3i));
    }
    return vd;
}
void b3DestroyVoxelData(b3VoxelData* vd) {
    if (!vd) return;
    free(vd->cells);
    free(vd);
}

b3HullData* b3CreateHull(const b3Vec3* pts, int count, int maxFaces) {
    (void)maxFaces;
    b3HullData* h = (b3HullData*)calloc(1, sizeof(b3HullData));
    if (!h) return nullptr;
    if (pts && count > 0) {
        h->points = (b3Vec3*)malloc((size_t)count * sizeof(b3Vec3));
        if (h->points) {
            memcpy(h->points, pts, (size_t)count * sizeof(b3Vec3));
            h->vertexCount = count;
        }
    }
    return h;
}
b3HullData* b3CloneHull(const b3HullData* src) {
    if (!src) return nullptr;
    b3HullData* h = b3CreateHull(src->points, src->vertexCount, src->faceCount);
    if (h && src->planes && src->faceCount > 0) {
        h->planes = (b3Plane*)malloc((size_t)src->faceCount * sizeof(b3Plane));
        if (h->planes) {
            memcpy(h->planes, src->planes, (size_t)src->faceCount * sizeof(b3Plane));
            h->faceCount = src->faceCount;
        }
    }
    if (h) { h->centroid = src->centroid; h->volume = src->volume; }
    return h;
}
void b3DestroyHull(b3HullData* hull) {
    if (!hull) return;
    free(hull->points);
    free(hull->planes);
    free(hull);
}
b3BoxHull b3MakeOffsetBoxHull(float hx, float hy, float hz, b3Vec3 center) {
    b3BoxHull bh = {};
    bh.base.centroid = center;
    bh.base.volume = 8.0f * hx * hy * hz;
    return bh;
}
const b3Vec3* b3GetHullPoints(const b3HullData* hull) { return hull ? hull->points : nullptr; }
const b3Plane* b3GetHullPlanes(const b3HullData* hull) { return hull ? hull->planes : nullptr; }
b3MassData b3ComputeHullMass(const b3HullData* hull, float density) {
    b3MassData md = {};
    float v = (hull && hull->volume > 1e-6f) ? hull->volume : 0.1f;
    md.mass = std::max(0.5f, v * density);
    md.center = hull ? hull->centroid : b3Vec3_zero;
    float I = md.mass * 0.25f;
    md.inertia = {{I, 0, 0}, {0, I, 0}, {0, 0, I}};
    return md;
}

}  // extern "C"
