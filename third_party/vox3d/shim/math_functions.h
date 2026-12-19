#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct b3Vec3 { float x, y, z; } b3Vec3;
typedef struct b3Vec3i { int x, y, z; } b3Vec3i;
typedef struct b3Pos { double x, y, z; } b3Pos;
typedef struct b3Quat { float x, y, z, w; } b3Quat;
typedef struct b3Mat33 { b3Vec3 cx, cy, cz; } b3Mat33;

typedef struct b3WorldTransform {
    b3Pos p;
    b3Quat q;
} b3WorldTransform;

typedef struct b3Plane {
    b3Vec3 normal;
    float offset;
} b3Plane;

static const b3Vec3 b3Vec3_zero = { 0.0f, 0.0f, 0.0f };
static const b3Quat b3Quat_identity = { 0.0f, 0.0f, 0.0f, 1.0f };

static inline b3Vec3 b3Add(b3Vec3 a, b3Vec3 b) { return (b3Vec3){ a.x + b.x, a.y + b.y, a.z + b.z }; }
static inline b3Vec3 b3Sub(b3Vec3 a, b3Vec3 b) { return (b3Vec3){ a.x - b.x, a.y - b.y, a.z - b.z }; }
static inline b3Vec3 b3MulSV(float s, b3Vec3 v) { return (b3Vec3){ s * v.x, s * v.y, s * v.z }; }
static inline b3Vec3 b3MulAdd(b3Vec3 a, float s, b3Vec3 b) { return (b3Vec3){ a.x + s * b.x, a.y + s * b.y, a.z + s * b.z }; }
static inline b3Vec3 b3MulSub(b3Vec3 a, float s, b3Vec3 b) { return (b3Vec3){ a.x - s * b.x, a.y - s * b.y, a.z - s * b.z }; }
static inline float b3Dot(b3Vec3 a, b3Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline b3Vec3 b3Cross(b3Vec3 a, b3Vec3 b) {
    return (b3Vec3){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
static inline float b3LengthSquared(b3Vec3 v) { return b3Dot(v, v); }
static inline float b3Length(b3Vec3 v) { return sqrtf(b3LengthSquared(v)); }
static inline b3Vec3 b3Normalize(b3Vec3 v) {
    float l = b3Length(v);
    if (l < 1e-12f) return b3Vec3_zero;
    return b3MulSV(1.0f / l, v);
}
static inline b3Pos b3ToPos(b3Vec3 v) { return (b3Pos){ (double)v.x, (double)v.y, (double)v.z }; }
static inline b3Vec3 b3ToVec3(b3Pos p) { return (b3Vec3){ (float)p.x, (float)p.y, (float)p.z }; }
static inline b3Pos b3OffsetPos(b3Pos p, b3Vec3 d) { return (b3Pos){ p.x + (double)d.x, p.y + (double)d.y, p.z + (double)d.z }; }

static inline b3Vec3 b3RotateVector(b3Quat q, b3Vec3 v) {
    b3Vec3 u = { q.x, q.y, q.z };
    b3Vec3 t = b3MulSV(2.0f, b3Cross(u, v));
    return b3Add(b3Add(v, b3MulSV(q.w, t)), b3Cross(u, t));
}
static inline b3Vec3 b3InvRotateVector(b3Quat q, b3Vec3 v) {
    b3Quat iq = { -q.x, -q.y, -q.z, q.w };
    return b3RotateVector(iq, v);
}
static inline b3Pos b3TransformWorldPoint(b3WorldTransform xf, b3Vec3 local) {
    b3Vec3 r = b3RotateVector(xf.q, local);
    return (b3Pos){ xf.p.x + (double)r.x, xf.p.y + (double)r.y, xf.p.z + (double)r.z };
}
static inline b3Vec3 b3InvTransformWorldPoint(b3WorldTransform xf, b3Pos worldPt) {
    b3Vec3 d = { (float)(worldPt.x - xf.p.x), (float)(worldPt.y - xf.p.y), (float)(worldPt.z - xf.p.z) };
    return b3InvRotateVector(xf.q, d);
}
static inline b3Vec3 b3Solve3(b3Mat33 A, b3Vec3 b) {
    float det = b3Dot(A.cx, b3Cross(A.cy, A.cz));
    if (fabsf(det) < 1e-12f) return b3Vec3_zero;
    float inv = 1.0f / det;
    b3Vec3 x;
    x.x = inv * b3Dot(b, b3Cross(A.cy, A.cz));
    x.y = inv * b3Dot(A.cx, b3Cross(b, A.cz));
    x.z = inv * b3Dot(A.cx, b3Cross(A.cy, b));
    return x;
}
