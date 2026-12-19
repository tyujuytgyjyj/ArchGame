#pragma once
// Minimal standard-C++ shim for upstream karhu/terrain-erosion (MIT)
// Eliminates Boost/GLFW/OpenGL/GLM dependencies while keeping upstream FluidSimulation.cpp verbatim.

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

using uint = unsigned int;
using ushort = unsigned short;

namespace glm {

struct vec2 {
    float x = 0.0f, y = 0.0f;
    vec2() = default;
    vec2(float a, float b) : x(a), y(b) {}
};

struct vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    vec3() = default;
    vec3(float a, float b, float c) : x(a), y(b), z(c) {}
};

inline vec3 operator+(const vec3& a, const vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline vec3 operator-(const vec3& a, const vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline vec3 operator*(const vec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline vec3 operator*(float s, const vec3& a) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(const vec3& a, const vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline vec3 cross(const vec3& a, const vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(const vec3& a) { return std::sqrt(dot(a, a)); }
inline vec3 normalize(const vec3& a) {
    float l = length(a);
    return (l > 1e-8f) ? vec3(a.x / l, a.y / l, a.z / l) : vec3(0.0f, 0.0f, 1.0f);
}
using std::clamp;
inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

}  // namespace glm
