#pragma once
#include "../base.h"
#include "../id.h"
#include "../math_functions.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum b3BodyType {
    b3_staticBody = 0,
    b3_kinematicBody = 1,
    b3_dynamicBody = 2,
} b3BodyType;

typedef enum b3ShapeType {
    b3_sphereShape = 0,
    b3_capsuleShape = 1,
    b3_hullShape = 2,
    b3_voxelShape = 3,
} b3ShapeType;

typedef struct b3MotionLocks {
    bool linearX, linearY, linearZ;
    bool angularX, angularY, angularZ;
} b3MotionLocks;

typedef struct b3MassData {
    float mass;
    b3Vec3 center;
    b3Mat33 inertia;
} b3MassData;

typedef struct b3SurfaceMaterial {
    float friction;
    float restitution;
    uint32_t customColor;
} b3SurfaceMaterial;

typedef struct b3BodyDef {
    b3BodyType type;
    b3Pos position;
    b3Quat rotation;
    b3Vec3 linearVelocity;
    b3Vec3 angularVelocity;
    float linearDamping;
    float angularDamping;
    float gravityScale;
    float sleepThreshold;
    bool enableSleep;
    bool isBullet;
    b3MotionLocks motionLocks;
    int internalValue;
} b3BodyDef;

typedef struct b3ShapeDef {
    b3SurfaceMaterial baseMaterial;
    float density;
    bool enableContactEvents;
    int internalValue;
} b3ShapeDef;

typedef struct b3ManifoldPoint {
    b3Vec3 anchorA;
    b3Vec3 anchorB;
    float normalVelocity;
    float totalNormalImpulse;
} b3ManifoldPoint;

typedef struct b3Manifold {
    b3Vec3 normal;
    int pointCount;
    b3ManifoldPoint points[8];
} b3Manifold;

typedef struct b3ContactData {
    b3ShapeId shapeIdA;
    b3ShapeId shapeIdB;
    int manifoldCount;
    b3Manifold manifolds[2];
} b3ContactData;

typedef struct b3HullData {
    b3Vec3* points;
    int vertexCount;
    b3Plane* planes;
    int faceCount;
    b3Vec3 centroid;
    float volume;
} b3HullData;

typedef struct b3BoxHull {
    b3HullData base;
} b3BoxHull;

typedef struct b3VoxelData {
    b3Vec3i* cells;
    int count;
    float voxelSize;
} b3VoxelData;

b3BodyDef b3DefaultBodyDef(void);
b3ShapeDef b3DefaultShapeDef(void);

b3BodyId b3CreateBody(b3WorldId worldId, const b3BodyDef* def);
void b3DestroyBody(b3BodyId bodyId);
bool b3Body_IsValid(b3BodyId bodyId);
b3BodyType b3Body_GetType(b3BodyId bodyId);
b3WorldTransform b3Body_GetTransform(b3BodyId bodyId);
b3Vec3 b3Body_GetLinearVelocity(b3BodyId bodyId);
b3Vec3 b3Body_GetAngularVelocity(b3BodyId bodyId);
void b3Body_SetAngularVelocity(b3BodyId bodyId, b3Vec3 v);
b3Pos b3Body_GetWorldCenter(b3BodyId bodyId);
b3Vec3 b3Body_GetWorldPointVelocity(b3BodyId bodyId, b3Pos worldPt);
float b3Body_GetMass(b3BodyId bodyId);
b3MassData b3Body_GetMassData(b3BodyId bodyId);
bool b3Body_IsAwake(b3BodyId bodyId);
float b3Body_GetLinearDamping(b3BodyId bodyId);
void b3Body_SetLinearDamping(b3BodyId bodyId, float v);
float b3Body_GetAngularDamping(b3BodyId bodyId);
void b3Body_SetAngularDamping(b3BodyId bodyId, float v);
float b3Body_GetGravityScale(b3BodyId bodyId);
void b3Body_SetGravityScale(b3BodyId bodyId, float v);
float b3Body_GetSleepThreshold(b3BodyId bodyId);
void b3Body_SetSleepThreshold(b3BodyId bodyId, float v);
bool b3Body_IsSleepEnabled(b3BodyId bodyId);
void b3Body_EnableSleep(b3BodyId bodyId, bool v);
bool b3Body_IsBullet(b3BodyId bodyId);
void b3Body_SetBullet(b3BodyId bodyId, bool v);
b3MotionLocks b3Body_GetMotionLocks(b3BodyId bodyId);
void b3Body_SetMotionLocks(b3BodyId bodyId, b3MotionLocks v);
int b3Body_GetJointCount(b3BodyId bodyId);
int b3Body_GetShapeCount(b3BodyId bodyId);
int b3Body_GetShapes(b3BodyId bodyId, b3ShapeId* out, int cap);
int b3Body_GetContactCapacity(b3BodyId bodyId);
int b3Body_GetContactData(b3BodyId bodyId, b3ContactData* out, int cap);

b3ShapeId b3CreateVoxelShape(b3BodyId bodyId, const b3ShapeDef* def, const b3VoxelData* vd);
b3ShapeId b3CreateHullShape(b3BodyId bodyId, const b3ShapeDef* def, const b3HullData* hull);
bool b3Shape_IsValid(b3ShapeId shapeId);
b3BodyId b3Shape_GetBody(b3ShapeId shapeId);
b3ShapeType b3Shape_GetType(b3ShapeId shapeId);
b3SurfaceMaterial b3Shape_GetSurfaceMaterial(b3ShapeId shapeId);
void b3Shape_SetSurfaceMaterial(b3ShapeId shapeId, b3SurfaceMaterial m);
const b3HullData* b3Shape_GetHull(b3ShapeId shapeId);

b3VoxelData* b3CreateVoxelData(const b3Vec3i* cells, int count, float voxelSize);
void b3DestroyVoxelData(b3VoxelData* vd);

b3HullData* b3CreateHull(const b3Vec3* pts, int count, int maxFaces);
b3HullData* b3CloneHull(const b3HullData* src);
void b3DestroyHull(b3HullData* hull);
b3BoxHull b3MakeOffsetBoxHull(float hx, float hy, float hz, b3Vec3 center);
const b3Vec3* b3GetHullPoints(const b3HullData* hull);
const b3Plane* b3GetHullPlanes(const b3HullData* hull);
b3MassData b3ComputeHullMass(const b3HullData* hull, float density);

#ifdef __cplusplus
}
#endif
