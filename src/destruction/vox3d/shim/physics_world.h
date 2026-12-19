#pragma once
#include "box3d/box3d.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct b3FractureWorld b3FractureWorld;

typedef struct b3Profile {
    float fracture;
    float fractureGather;
    float fractureAnalyze;
    float fractureSever;
    float fractureImpact;
    float fractureDebris;
} b3Profile;

typedef struct b3World {
    b3WorldId id;
    b3Vec3 gravity;
    int workerCount;
    b3Profile profile;
    b3FractureWorld* fractureWorld;
} b3World;

b3World* b3GetWorldFromId(b3WorldId id);
void b3FractureWorld_Step(b3World* world, float dt);
void b3FractureWorld_Destroy(b3World* world);

#ifdef __cplusplus
}
#endif
