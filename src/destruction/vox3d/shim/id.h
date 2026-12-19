#pragma once
#include <stdint.h>

typedef struct b3WorldId {
    uint16_t index1;
    uint16_t generation;
} b3WorldId;

typedef struct b3BodyId {
    int32_t index1;
    uint16_t world0;
    uint16_t generation;
} b3BodyId;

typedef struct b3ShapeId {
    int32_t index1;
    uint16_t world0;
    uint16_t generation;
} b3ShapeId;

#define B3_ID_EQUALS(a, b) ((a).index1 == (b).index1 && (a).world0 == (b).world0 && (a).generation == (b).generation)
