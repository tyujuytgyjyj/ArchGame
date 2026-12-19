#pragma once
#include "physics_world.h"
#include "../include/box3d/fracture.h"

#ifdef __cplusplus
extern "C" {
#endif

b3WorldId vox3dShimCreateWorld(b3Vec3 gravity);
void vox3dShimDestroyWorld(b3WorldId id);
void vox3dShimStep(b3WorldId id, float dt);

b3BodyId vox3dShimGetLastCreatedBody(b3WorldId id);
void vox3dShimSyncBody(b3BodyId id, b3WorldTransform xf, b3Vec3 linVel, b3Vec3 angVel,
                       b3Pos worldCom, float mass, b3Mat33 inertia, bool awake);
void vox3dShimClearContacts(b3WorldId id);
void vox3dShimPushContact(b3WorldId id, b3BodyId bodyA, b3BodyId bodyB, bool otherStatic,
                          b3Vec3 normalAtoB, b3Pos worldPt, float normalVelocity, float totalNormalImpulse);
void vox3dShimDestroyBody(b3BodyId id);


typedef struct Vox3dShimSplitFragment {
    b3BodyId parentBody;
    b3WorldTransform parentXf;
    b3BodyId childBody;
    b3WorldTransform childXf;
    int fragmentIndex;   // 0 = primary remaining piece, >= 1 = severed child
    int cellCount;
    const b3Vec3i* rcells; // relative to childXf.p in voxel units
    float voxelSize;
} Vox3dShimSplitFragment;

int vox3dShimGetSplitCount(b3WorldId worldId);
const Vox3dShimSplitFragment* vox3dShimGetSplit(b3WorldId worldId, int index);

#ifdef __cplusplus
}
#endif
