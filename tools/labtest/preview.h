// Offline software preview renderer for the lab tests.
//
// THIS IS NOT THE GAME'S RENDERER. It is a small CPU ray tracer that draws the *real simulation state* (the live VoxelWorld, every rigid
// VoxelBody at its simulated position and rotation, the terrain height field and the VolumeSmoke densities) from a fixed camera, so that
// a test can leave "before / impact / +1 s / +3 s / +5 s / +10 s" pictures behind. It has flat face shading, no textures, no shadow
// maps, no bloom or TAA: the pictures show where the matter and the smoke are, not what the game looks like on a GPU. Frames made with it
// are labelled "headless software preview" everywhere they are shown.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "core/Math.h"
#include "destruction/Destruction.h"
#include "fx/VolumeSmoke.h"
#include "game/FrameData.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

namespace ag {
namespace preview {

struct Cam {
    Vec3 eye, target;
    float fovDeg = 55.0f;
    int w = 640, h = 360;
};

struct Scene {
    const VoxelWorld* world = nullptr;
    const Destruction* des = nullptr;
    const MaterialTables* mt = nullptr;
    const TerrainSystem* terrain = nullptr;
    const VolumeSmoke* smoke = nullptr;
    Vec3 sun = normalize(Vec3(0.45f, 0.78f, 0.35f));
    float farM = 700.0f;
    float clipMaxZ = 1e30f;   // cut-away: world voxels beyond this z (towards the camera side) are not drawn (section views of rooms)
    const std::vector<CubeInstance>* cubes = nullptr;   // the game's cube instances (elevator, doors, machinery) as their draw() made them
};

namespace detail {

struct BodyView {
    const VoxelBody* b;
    Quat inv;
    Vec3 center;       // world
    float radius;      // world
};

struct Hit {
    float t = 1e30f;
    Vec3 n;
    uint32_t color = 0;   // 0xAABBGGRR
    int kind = 0;         // 1 world voxel, 2 body voxel, 3 terrain
};

inline Vec3 rgbOf(uint32_t abgr) { return Vec3((abgr & 255) / 255.0f, ((abgr >> 8) & 255) / 255.0f, ((abgr >> 16) & 255) / 255.0f); }

inline void traceWorld(const Scene& S, const std::unordered_map<uint64_t, const VoxelChunk*>& chunks, const Vec3& o, const Vec3& d, float tmax, Hit& hit) {
    const float cs = CH * VS;
    float t = 0.0f;
    int guard = 0;
    while (t < tmax && guard++ < 4000) {
        const Vec3 p = o + d * (t + 1e-4f);
        const int cx = (int)std::floor(p.x / cs), cy = (int)std::floor(p.y / cs), cz = (int)std::floor(p.z / cs);
        auto it = chunks.find(chunkKey(cx, cy, cz));
        const VoxelChunk* ch = it == chunks.end() ? nullptr : it->second;
        // exit of this chunk cell along the ray
        float tex = 1e30f;
        const float lo[3] = {cx * cs, cy * cs, cz * cs};
        const float oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
        for (int a = 0; a < 3; ++a) {
            if (std::fabs(dd[a]) < 1e-9f) continue;
            const float tb = ((dd[a] > 0 ? lo[a] + cs : lo[a]) - oo[a]) / dd[a];
            tex = std::min(tex, tb);
        }
        if (!(tex > t)) tex = t + 1e-3f;
        if (!ch || ch->solid == 0) { t = tex + 1e-4f; continue; }
        // voxel DDA through the chunk
        int vx = (int)std::floor(p.x / VS), vy = (int)std::floor(p.y / VS), vz = (int)std::floor(p.z / VS);
        const int sx = d.x > 0 ? 1 : -1, sy = d.y > 0 ? 1 : -1, sz = d.z > 0 ? 1 : -1;
        const float idx = std::fabs(d.x) < 1e-9f ? 1e30f : std::fabs(1.0f / d.x), idy = std::fabs(d.y) < 1e-9f ? 1e30f : std::fabs(1.0f / d.y), idz = std::fabs(d.z) < 1e-9f ? 1e30f : std::fabs(1.0f / d.z);
        float tx = std::fabs(d.x) < 1e-9f ? 1e30f : ((d.x > 0 ? (vx + 1) * VS : vx * VS) - o.x) / d.x;
        float ty = std::fabs(d.y) < 1e-9f ? 1e30f : ((d.y > 0 ? (vy + 1) * VS : vy * VS) - o.y) / d.y;
        float tz = std::fabs(d.z) < 1e-9f ? 1e30f : ((d.z > 0 ? (vz + 1) * VS : vz * VS) - o.z) / d.z;
        int axis = -1;
        float tcur = t;
        for (int k = 0; k < 400; ++k) {
            if (floorDiv(vx, CH) != cx || floorDiv(vy, CH) != cy || floorDiv(vz, CH) != cz) break;
            const uint8_t v = ch->v[(size_t)(vx - cx * CH) + (size_t)CH * ((size_t)(vz - cz * CH) + (size_t)CH * (size_t)(vy - cy * CH))];
            if (v && !(S.clipMaxZ < 1e29f && (vz + 0.5f) * VS > S.clipMaxZ)) {
                if (tcur < hit.t) {
                    hit.t = tcur; hit.kind = 1; hit.color = S.mt->color[v];
                    hit.n = axis == 0 ? Vec3(-(float)sx, 0, 0) : axis == 1 ? Vec3(0, -(float)sy, 0) : axis == 2 ? Vec3(0, 0, -(float)sz) : Vec3(0, 1, 0);
                }
                return;
            }
            if (tx < ty && tx < tz) { tcur = tx; tx += VS * idx; vx += sx; axis = 0; }
            else if (ty < tz) { tcur = ty; ty += VS * idy; vy += sy; axis = 1; }
            else { tcur = tz; tz += VS * idz; vz += sz; axis = 2; }
            if (tcur > tmax) return;
        }
        t = std::max(tex, t) + 1e-4f;
    }
}

inline void traceBody(const Scene& S, const BodyView& bv, const Vec3& o, const Vec3& d, Hit& hit) {
    const VoxelBody& b = *bv.b;
    const float vs = b.grid.vs;
    // sphere test
    const Vec3 oc = o - bv.center;
    const float bq = dot(oc, d), cq = dot(oc, oc) - bv.radius * bv.radius;
    const float disc = bq * bq - cq;
    if (disc < 0) return;
    const float sq = std::sqrt(disc);
    if (-bq + sq < 0 || -bq - sq > hit.t) return;
    // into local voxel space (the ray parameter stays the same: d is scaled with the space)
    const Vec3 ol = bv.inv.rotate(o - b.pos) / vs, dl = bv.inv.rotate(d) / vs;
    const float dim[3] = {(float)b.grid.sx, (float)b.grid.sy, (float)b.grid.sz};
    const float ob[3] = {ol.x, ol.y, ol.z}, db[3] = {dl.x, dl.y, dl.z};
    float t0 = 0.0f, t1 = std::min(hit.t, 1e30f);
    int enterAxis = -1;
    for (int a = 0; a < 3; ++a) {
        if (std::fabs(db[a]) < 1e-9f) { if (ob[a] < 0 || ob[a] >= dim[a]) return; continue; }
        float ta = (0 - ob[a]) / db[a], tb = (dim[a] - ob[a]) / db[a];
        if (ta > tb) std::swap(ta, tb);
        if (ta > t0) { t0 = ta; enterAxis = a; }
        t1 = std::min(t1, tb);
        if (t0 > t1) return;
    }
    const float tstart = t0 + 1e-4f;
    int v[3] = {(int)std::floor(ob[0] + db[0] * tstart), (int)std::floor(ob[1] + db[1] * tstart), (int)std::floor(ob[2] + db[2] * tstart)};
    int step[3], axis = enterAxis;
    float tn[3], dt[3];
    for (int a = 0; a < 3; ++a) {
        step[a] = db[a] > 0 ? 1 : -1;
        dt[a] = std::fabs(db[a]) < 1e-9f ? 1e30f : std::fabs(1.0f / db[a]);
        tn[a] = std::fabs(db[a]) < 1e-9f ? 1e30f : ((db[a] > 0 ? v[a] + 1 : v[a]) - ob[a]) / db[a];
    }
    float tcur = tstart;
    const int sdim[3] = {b.grid.sx, b.grid.sy, b.grid.sz};
    for (int k = 0; k < 4096; ++k) {
        if (v[0] < 0 || v[1] < 0 || v[2] < 0 || v[0] >= sdim[0] || v[1] >= sdim[1] || v[2] >= sdim[2]) return;
        if (tcur > hit.t) return;
        const uint8_t pal = b.grid.v[b.grid.index(v[0], v[1], v[2])];
        if (pal) {
            if (tcur < hit.t) {
                hit.t = tcur; hit.kind = 2; hit.color = S.mt->color[pal];
                Vec3 nl = axis == 0 ? Vec3(-(float)step[0], 0, 0) : axis == 1 ? Vec3(0, -(float)step[1], 0) : axis == 2 ? Vec3(0, 0, -(float)step[2]) : Vec3(0, 1, 0);
                hit.n = b.rot.rotate(nl);
            }
            return;
        }
        int a = (tn[0] < tn[1] && tn[0] < tn[2]) ? 0 : (tn[1] < tn[2] ? 1 : 2);
        tcur = tn[a]; tn[a] += dt[a]; v[a] += step[a]; axis = a;
        if (tcur > t1) return;
    }
}

inline Vec3 sky(const Vec3& d, const Vec3& sun) {
    const float h = std::clamp(d.y, 0.0f, 1.0f);
    Vec3 c = lerp(Vec3(0.76f, 0.83f, 0.92f), Vec3(0.30f, 0.50f, 0.82f), std::pow(h, 0.55f));
    const float s = std::max(0.0f, dot(d, sun));
    c = c + Vec3(1.0f, 0.92f, 0.75f) * (std::pow(s, 180.0f) * 1.5f + std::pow(s, 8.0f) * 0.12f);
    return c;
}

}  // namespace detail

// Renders RGB8 (w*h*3). Single call, two worker threads.
inline void render(const Scene& S, const Cam& cam, std::vector<uint8_t>& rgb) {
    using namespace detail;
    rgb.assign((size_t)cam.w * cam.h * 3, 0);
    // read-only copies for the workers
    std::unordered_map<uint64_t, const VoxelChunk*> chunks;
    for (const auto& kv : S.world->chunks()) if (kv.second->solid > 0) chunks[kv.first] = kv.second.get();
    std::vector<BodyView> bodies;
    for (const auto& kv : S.des->bodies()) {
        const VoxelBody& b = *kv.second;
        if (b.grid.sx <= 0) continue;
        BodyView bv;
        bv.b = &b; bv.inv = b.rot.conj();
        const Vec3 half(b.grid.sx * b.grid.vs * 0.5f, b.grid.sy * b.grid.vs * 0.5f, b.grid.sz * b.grid.vs * 0.5f);
        bv.center = b.toWorld(half);
        bv.radius = length(half) + 0.1f;
        bodies.push_back(bv);
    }
    const Vec3 fwd = normalize(cam.target - cam.eye);
    const Vec3 right = normalize(cross(fwd, Vec3(0, 1, 0)));
    const Vec3 up = cross(right, fwd);
    const float tanH = std::tan(cam.fovDeg * 0.5f * 3.14159265f / 180.0f);
    const float aspect = (float)cam.w / (float)cam.h;
    auto work = [&](int phase) {
        for (int y = phase; y < cam.h; y += 2) {
            for (int x = 0; x < cam.w; ++x) {
                const float u = ((x + 0.5f) / cam.w * 2.0f - 1.0f) * tanH * aspect, v = (1.0f - (y + 0.5f) / cam.h * 2.0f) * tanH;
                const Vec3 d = normalize(fwd + right * u + up * v);
                const Vec3 o = cam.eye;
                Hit hit;
                traceWorld(S, chunks, o, d, S.farM, hit);
                for (const BodyView& bv : bodies) traceBody(S, bv, o, d, hit);
                bool emissive = false;
                if (S.cubes) {
                    // oriented boxes: the ray in each box's own frame against its slabs
                    for (const CubeInstance& c : *S.cubes) {
                        const Quat iq = c.q.conj();
                        const Vec3 lo = iq.rotate(o - c.p), ld = iq.rotate(d);
                        const float lo3[3] = {lo.x, lo.y, lo.z}, ld3[3] = {ld.x, ld.y, ld.z}, hf[3] = {c.half.x, c.half.y, c.half.z};
                        float t0 = 0.0f, t1 = hit.t;
                        int axis = -1;
                        float sgn = 1.0f;
                        bool miss = false;
                        for (int a = 0; a < 3 && !miss; ++a) {
                            if (std::fabs(ld3[a]) < 1e-9f) { if (std::fabs(lo3[a]) > hf[a]) miss = true; continue; }
                            float ta = (-hf[a] - lo3[a]) / ld3[a], tb = (hf[a] - lo3[a]) / ld3[a];
                            float s0 = -1.0f;
                            if (ta > tb) { std::swap(ta, tb); s0 = 1.0f; }
                            if (ta > t0) { t0 = ta; axis = a; sgn = s0; }
                            t1 = std::min(t1, tb);
                            if (t0 > t1) miss = true;
                        }
                        if (miss || axis < 0 || t0 >= hit.t) continue;
                        Vec3 ln(axis == 0 ? sgn : 0.0f, axis == 1 ? sgn : 0.0f, axis == 2 ? sgn : 0.0f);
                        hit.t = t0; hit.n = c.q.rotate(ln); hit.color = c.color; hit.kind = 4;
                        emissive = (c.flags & 1u) != 0;
                    }
                }
                // terrain: march the height field
                {
                    float tPrev = 0.0f, tt = 0.5f;
                    bool found = false;
                    const float step0 = 0.75f;
                    const float tLimit = std::min(hit.t, S.farM);
                    float lastDiff = (o.y - S.terrain->height(o.x, o.z));
                    for (int k = 0; k < 1400 && tt < tLimit; ++k) {
                        const Vec3 p = o + d * tt;
                        const float diff = p.y - S.terrain->height(p.x, p.z);
                        if (diff < 0.0f && lastDiff >= 0.0f) {
                            float a = tPrev, bq = tt;
                            for (int it = 0; it < 12; ++it) {
                                const float m = 0.5f * (a + bq);
                                const Vec3 pm = o + d * m;
                                if (pm.y - S.terrain->height(pm.x, pm.z) > 0) a = m; else bq = m;
                            }
                            tt = 0.5f * (a + bq);
                            found = true;
                            break;
                        }
                        lastDiff = diff; tPrev = tt;
                        tt += step0 * (1.0f + tt * 0.01f);
                    }
                    if (found && tt < hit.t) {
                        const Vec3 p = o + d * tt;
                        const float e = 0.5f;
                        Vec3 n = normalize(Vec3(S.terrain->height(p.x - e, p.z) - S.terrain->height(p.x + e, p.z), 2.0f * e, S.terrain->height(p.x, p.z - e) - S.terrain->height(p.x, p.z + e)));
                        const bool line = std::fmod(std::fabs(p.x), 10.0f) < 0.12f || std::fmod(std::fabs(p.z), 10.0f) < 0.12f;   // 10 m grid for scale
                        hit.t = tt; hit.kind = 3; hit.n = n;
                        hit.color = line ? 0xFF8C8C8Cu : 0xFF7BAEC9u;
                    }
                }
                Vec3 col;
                float tEnd = S.farM;
                if (hit.kind) {
                    const Vec3 base = rgbOf(hit.color);
                    const float ndl = std::max(0.0f, dot(hit.n, S.sun));
                    const float amb = 0.38f + 0.22f * (hit.n.y * 0.5f + 0.5f);
                    col = (hit.kind == 4 && emissive) ? base * 1.6f : base * (amb + 0.78f * ndl);
                    const float fog = 1.0f - std::exp(-hit.t * 0.0016f);
                    col = lerp(col, sky(d, S.sun) * 0.95f, fog);
                    tEnd = hit.t;
                } else {
                    col = sky(d, S.sun);
                }
                // smoke: march the domains up to the opaque surface
                if (S.smoke) {
                    for (int di = 0; di < S.smoke->domainCount(); ++di) {
                        VolumeSmoke::DomainView dv;
                        if (!S.smoke->domainView(di, dv) || dv.cropDims[0] <= 0) continue;
                        const float bmin[3] = {dv.origin.x + dv.cropMin[0] * dv.cellM, dv.origin.y + dv.cropMin[1] * dv.cellM, dv.origin.z + dv.cropMin[2] * dv.cellM};
                        const float bmax[3] = {bmin[0] + dv.cropDims[0] * dv.cellM, bmin[1] + dv.cropDims[1] * dv.cellM, bmin[2] + dv.cropDims[2] * dv.cellM};
                        const float oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
                        float t0 = 0.0f, t1 = tEnd;
                        bool miss = false;
                        for (int a = 0; a < 3 && !miss; ++a) {
                            if (std::fabs(dd[a]) < 1e-9f) { if (oo[a] < bmin[a] || oo[a] > bmax[a]) miss = true; continue; }
                            float ta = (bmin[a] - oo[a]) / dd[a], tb = (bmax[a] - oo[a]) / dd[a];
                            if (ta > tb) std::swap(ta, tb);
                            t0 = std::max(t0, ta); t1 = std::min(t1, tb);
                            if (t0 > t1) miss = true;
                        }
                        if (miss) continue;
                        const float ds = dv.cellM * 0.45f;
                        float T = 1.0f; Vec3 Sacc;
                        const float jit = 0.5f + 0.5f * std::sin((float)(x * 12.9898 + y * 78.233));
                        for (float t = t0 + ds * jit; t < t1 && T > 0.02f; t += ds) {
                            const Vec3 p = o + d * t;
                            const float g = S.smoke->channelAt(p, 0), c1 = S.smoke->channelAt(p, 1), f1 = S.smoke->channelAt(p, 2);
                            const float dens = g + 0.7f * c1 + 0.45f * f1;
                            if (dens < 0.004f) continue;
                            const float sigma = 0.9f * dens;
                            const float wsum = g + 0.7f * c1 + 0.45f * f1 + 1e-5f;
                            const float tint = c1 > 1e-5f ? std::clamp(S.smoke->channelAt(p, 3) / c1, 0.0f, 1.0f) : 0.0f;   // brick part of the coarse dust
                            const Vec3 coarseAlb = lerp(Vec3(0.60f, 0.57f, 0.52f), Vec3(0.58f, 0.40f, 0.31f), tint);
                            const Vec3 alb = (Vec3(0.20f, 0.19f, 0.18f) * g + coarseAlb * (0.7f * c1) + Vec3(0.86f, 0.88f, 0.90f) * (0.45f * f1)) / wsum;
                            float od = 0.0f;
                            for (int j = 1; j <= 3; ++j) od += 0.9f * S.smoke->densityAt(p + S.sun * (dv.cellM * 1.5f * j)) * dv.cellM * 1.5f;
                            const float lit = std::exp(-od);
                            const Vec3 irr = Vec3(1.0f, 0.96f, 0.88f) * (0.80f * lit) + Vec3(0.30f, 0.36f, 0.45f);
                            Vec3 lum(alb.x * irr.x, alb.y * irr.y, alb.z * irr.z);
                            const float heat = S.smoke->tempAt(p);
                            if (heat > 0.35f) lum = lum + Vec3(1.9f, 0.62f, 0.14f) * (std::min(1.0f, heat - 0.35f) * std::min(1.0f, g) * 1.6f);
                            const float st = std::exp(-sigma * ds);
                            Sacc = Sacc + lum * (T * (1.0f - st));
                            T *= st;
                        }
                        col = Sacc + col * T;
                    }
                }
                // tone: simple exposure + gamma
                auto enc = [](float c) { c = c / (1.0f + 0.15f * c); return (uint8_t)std::clamp((int)std::lround(std::pow(std::max(c, 0.0f), 1.0f / 1.9f) * 255.0f), 0, 255); };
                uint8_t* px = &rgb[((size_t)y * cam.w + x) * 3];
                px[0] = enc(col.x); px[1] = enc(col.y); px[2] = enc(col.z);
            }
        }
    };
    std::thread th(work, 1);
    work(0);
    th.join();
}

inline bool writePpm(const std::string& path, const std::vector<uint8_t>& rgb, int w, int h) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    std::fwrite(rgb.data(), 1, rgb.size(), f);
    std::fclose(f);
    return true;
}

}  // namespace preview
}  // namespace ag
