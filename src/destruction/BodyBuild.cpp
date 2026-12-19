#include "destruction/BodyBuild.h"

#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>

#include <algorithm>
#include <chrono>
#include <cstring>

#include "core/Log.h"

namespace ag {

void MaterialTables::build(const world::World& w) {
    for (int i = 0; i < 256; ++i) {
        const world::PaletteEntry& p = w.palette[i];
        const world::MaterialInfo& m = w.materialOf((uint8_t)i);
        density[i] = i == 0 ? 0 : std::max(30.0f, m.density);
        hardness[i] = m.hardness;
        strength[i] = m.strength;
        flammability[i] = m.flammability;
        sound[i] = m.soundClass;
        debris[i] = m.debris;
        material[i] = p.material;
        color[i] = 0xFF000000u | ((uint32_t)p.b << 16) | ((uint32_t)p.g << 8) | p.r;
        lut.kind[i] = i == 0 ? 0 : ((p.flags & world::PAL_TRANSLUCENT) ? 2 : 1);
    }
}

size_t VoxelGrid::count() const {
    size_t n = 0;
    for (uint8_t x : v) n += x != 0;
    return n;
}

MassInfo computeMass(const VoxelGrid& g, const MaterialTables& mt) {
    MassInfo m;
    const float vol = g.vs * g.vs * g.vs;
    double M = 0, cx = 0, cy = 0, cz = 0;
    uint32_t hist[256] = {};
    for (int y = 0; y < g.sy; ++y)
        for (int z = 0; z < g.sz; ++z)
            for (int x = 0; x < g.sx; ++x) {
                uint8_t p = g.v[g.index(x, y, z)];
                if (!p) continue;
                double dm = mt.density[p] * vol;
                M += dm;
                cx += dm * (x + 0.5); cy += dm * (y + 0.5); cz += dm * (z + 0.5);
                hist[p]++;
                m.voxels++;
            }
    if (M <= 0) return m;
    cx /= M; cy /= M; cz /= M;
    double I[6] = {0, 0, 0, 0, 0, 0};   // xx yy zz xy xz yz (in voxel units^2 * kg)
    for (int y = 0; y < g.sy; ++y)
        for (int z = 0; z < g.sz; ++z)
            for (int x = 0; x < g.sx; ++x) {
                uint8_t p = g.v[g.index(x, y, z)];
                if (!p) continue;
                double dm = mt.density[p] * vol;
                double rx = x + 0.5 - cx, ry = y + 0.5 - cy, rz = z + 0.5 - cz;
                I[0] += dm * (ry * ry + rz * rz + 1.0 / 6.0);
                I[1] += dm * (rx * rx + rz * rz + 1.0 / 6.0);
                I[2] += dm * (rx * rx + ry * ry + 1.0 / 6.0);
                I[3] -= dm * rx * ry;
                I[4] -= dm * rx * rz;
                I[5] -= dm * ry * rz;
            }
    const double s2 = (double)g.vs * g.vs;
    m.mass = (float)M;
    m.com = Vec3((float)(cx * g.vs), (float)(cy * g.vs), (float)(cz * g.vs));
    m.inertia[0] = (float)(I[0] * s2); m.inertia[1] = (float)(I[3] * s2); m.inertia[2] = (float)(I[4] * s2);
    m.inertia[3] = (float)(I[3] * s2); m.inertia[4] = (float)(I[1] * s2); m.inertia[5] = (float)(I[5] * s2);
    m.inertia[6] = (float)(I[4] * s2); m.inertia[7] = (float)(I[5] * s2); m.inertia[8] = (float)(I[2] * s2);
    uint32_t best = 0;
    for (int i = 1; i < 256; ++i)
        if (hist[i] > best) { best = hist[i]; m.dominantPalette = (uint8_t)i; }
    return m;
}

// Greedy box merge on an occupancy grid (true = solid). Boxes in voxel units of that grid.
static void greedyBoxes(const std::vector<uint8_t>& occ, int sx, int sy, int sz, float scale, std::vector<BoxCollider>& out) {
    std::vector<uint8_t> used(occ.size(), 0);
    auto idx = [&](int x, int y, int z) { return (size_t)x + (size_t)sx * ((size_t)z + (size_t)sz * (size_t)y); };
    auto free = [&](int x, int y, int z) { size_t i = idx(x, y, z); return occ[i] && !used[i]; };
    for (int y = 0; y < sy; ++y)
        for (int z = 0; z < sz; ++z)
            for (int x = 0; x < sx; ++x) {
                if (!free(x, y, z)) continue;
                int x1 = x + 1;
                while (x1 < sx && free(x1, y, z)) ++x1;
                int z1 = z + 1;
                for (; z1 < sz; ++z1) {
                    bool ok = true;
                    for (int xi = x; xi < x1 && ok; ++xi) ok = free(xi, y, z1);
                    if (!ok) break;
                }
                int y1 = y + 1;
                for (; y1 < sy; ++y1) {
                    bool ok = true;
                    for (int zi = z; zi < z1 && ok; ++zi)
                        for (int xi = x; xi < x1 && ok; ++xi) ok = free(xi, y1, zi);
                    if (!ok) break;
                }
                for (int yi = y; yi < y1; ++yi)
                    for (int zi = z; zi < z1; ++zi)
                        for (int xi = x; xi < x1; ++xi) used[idx(xi, yi, zi)] = 1;
                BoxCollider b;
                b.center = Vec3((x + x1) * 0.5f, (y + y1) * 0.5f, (z + z1) * 0.5f) * scale;
                b.half = Vec3((x1 - x) * 0.5f, (y1 - y) * 0.5f, (z1 - z) * 0.5f) * scale;
                out.push_back(b);
            }
}

void decomposeBoxes(const VoxelGrid& g, int maxBoxes, std::vector<BoxCollider>& out) {
    // Exact greedy decomposition when within budget. For huge detached buildings
    // (e.g. a tilting skyscraper with thousands of exact boxes), dropping 98% of
    // boxes would leave exterior walls & corners with ZERO collision. Instead,
    // progressively coarsen the occupancy grid (2x, 4x, 8x) and clip every coarse
    // box strictly to the real solid voxels inside it so 100% of walls, floors,
    // and corners stay solid without ever poking outside the true voxel bounds.
    out.clear();
    maxBoxes = std::max(1, maxBoxes);
    std::vector<uint8_t> occ(g.v.size());
    size_t solid = 0;
    for (size_t i = 0; i < g.v.size(); ++i) { occ[i] = g.v[i] != 0; solid += occ[i]; }
    if (solid == 0) return;

    int cap = std::min(maxBoxes * 8, maxBoxes + (int)(solid / 4000));
    greedyBoxes(occ, g.sx, g.sy, g.sz, g.vs, out);
    if ((int)out.size() <= cap) return;

    // Progressive coarse-envelope decomposition preserving full exterior & floor collision
    for (int step : {2, 4, 8}) {
        int csx = (g.sx + step - 1) / step;
        int csy = (g.sy + step - 1) / step;
        int csz = (g.sz + step - 1) / step;
        if (csx <= 0 || csy <= 0 || csz <= 0) continue;
        std::vector<uint8_t> cocc((size_t)csx * (size_t)csy * (size_t)csz, 0);
        for (int y = 0; y < g.sy; ++y) {
            int cy = y / step;
            for (int z = 0; z < g.sz; ++z) {
                int cz = z / step;
                size_t rowBase = (size_t)y * g.sx * g.sz + (size_t)z * g.sx;
                size_t cRowBase = ((size_t)cy * csz + (size_t)cz) * csx;
                for (int x = 0; x < g.sx; ++x) {
                    if (occ[rowBase + (size_t)x]) cocc[cRowBase + (size_t)(x / step)] = 1;
                }
            }
        }
        std::vector<BoxCollider> cboxes;
        greedyBoxes(cocc, csx, csy, csz, g.vs * (float)step, cboxes);
        if ((int)cboxes.size() <= cap || step == 8) {
            out.clear();
            out.reserve(std::min((int)cboxes.size(), cap));
            if ((int)cboxes.size() > cap) {
                std::sort(cboxes.begin(), cboxes.end(), [](const BoxCollider& a, const BoxCollider& b) {
                    return a.half.x * a.half.y * a.half.z > b.half.x * b.half.y * b.half.z;
                });
                cboxes.resize((size_t)cap);
            }
            const float invVs = 1.0f / g.vs;
            for (const BoxCollider& cb : cboxes) {
                int x0 = std::clamp((int)std::floor((cb.center.x - cb.half.x) * invVs + 0.01f), 0, g.sx - 1);
                int y0 = std::clamp((int)std::floor((cb.center.y - cb.half.y) * invVs + 0.01f), 0, g.sy - 1);
                int z0 = std::clamp((int)std::floor((cb.center.z - cb.half.z) * invVs + 0.01f), 0, g.sz - 1);
                int x1 = std::clamp((int)std::ceil((cb.center.x + cb.half.x) * invVs - 0.01f), x0 + 1, g.sx);
                int y1 = std::clamp((int)std::ceil((cb.center.y + cb.half.y) * invVs - 0.01f), y0 + 1, g.sy);
                int z1 = std::clamp((int)std::ceil((cb.center.z + cb.half.z) * invVs - 0.01f), z0 + 1, g.sz);
                // Tighten each coarse box to exact occupied voxel extents inside its span
                int tx0 = x1, ty0 = y1, tz0 = z1, tx1 = x0, ty1 = y0, tz1 = z0;
                for (int y = y0; y < y1; ++y)
                    for (int z = z0; z < z1; ++z) {
                        size_t rb = (size_t)y * g.sx * g.sz + (size_t)z * g.sx;
                        for (int x = x0; x < x1; ++x)
                            if (occ[rb + (size_t)x]) {
                                if (x < tx0) tx0 = x;
                                if (x + 1 > tx1) tx1 = x + 1;
                                if (y < ty0) ty0 = y;
                                if (y + 1 > ty1) ty1 = y + 1;
                                if (z < tz0) tz0 = z;
                                if (z + 1 > tz1) tz1 = z + 1;
                            }
                    }
                if (tx0 < tx1 && ty0 < ty1 && tz0 < tz1) {
                    Vec3 half = Vec3((float)(tx1 - tx0), (float)(ty1 - ty0), (float)(tz1 - tz0)) * (g.vs * 0.5f);
                    // Tiny 1.5 cm inset prevents initial static-neighbor overlap pop
                    half.x = std::max(0.05f, half.x - 0.015f);
                    half.y = std::max(0.05f, half.y - 0.015f);
                    half.z = std::max(0.05f, half.z - 0.015f);
                    Vec3 ctr = Vec3((float)(tx0 + tx1), (float)(ty0 + ty1), (float)(tz0 + tz1)) * (g.vs * 0.5f);
                    out.push_back({ctr, half});
                }
            }
            if (!out.empty()) return;
        }
    }
}

JPH::ShapeRefC makeBodyShape(const std::vector<BoxCollider>& boxes, const MassInfo& m) {
    if (boxes.empty()) return nullptr;
    JPH::RefConst<JPH::Shape> inner;
    auto makeBox = [](const BoxCollider& b) {
        float minHalf = std::min(b.half.x, std::min(b.half.y, b.half.z));
        float cr = std::min(0.02f, minHalf * 0.5f);
        return new JPH::BoxShape(toJ(b.half), cr);
    };
    if (boxes.size() == 1) {
        JPH::RotatedTranslatedShapeSettings rts(toJ(boxes[0].center), JPH::Quat::sIdentity(), makeBox(boxes[0]));
        auto r = rts.Create();
        if (r.HasError()) return nullptr;
        inner = r.Get();
    } else {
        JPH::StaticCompoundShapeSettings cs;
        for (const BoxCollider& b : boxes) cs.AddShape(toJ(b.center), JPH::Quat::sIdentity(), makeBox(b));
        auto r = cs.Create();
        if (r.HasError()) { logf("body shape: compound failed: %s", r.GetError().c_str()); return nullptr; }
        inner = r.Get();
    }
    JPH::Vec3 offset = toJ(m.com) - inner->GetCenterOfMass();
    JPH::OffsetCenterOfMassShapeSettings os(offset, inner.GetPtr());
    auto r = os.Create();
    if (r.HasError()) { logf("body shape: offset COM failed: %s", r.GetError().c_str()); return nullptr; }
    return r.Get();
}

void meshGrid(const VoxelGrid& g, const MeshMaterialLut& lut, MeshData& out) {
    std::vector<uint8_t> pad((size_t)(g.sx + 2) * (g.sy + 2) * (g.sz + 2), 0);
    for (int y = 0; y < g.sy; ++y)
        for (int z = 0; z < g.sz; ++z)
            std::memcpy(&pad[paddedIndex(0, y, z, g.sx, g.sz)], &g.v[g.index(0, y, z)], g.sx);
    greedyMesh(pad.data(), g.sx, g.sy, g.sz, lut, out, false);
}

void buildPieces(const VoxelGrid& src, const MaterialTables& mt, const BuildParams& p, std::vector<BuiltPiece>& out) {
    using Clock = std::chrono::steady_clock;
    auto ms = [](Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    const auto tStart = Clock::now();
    double tMass = 0, tBoxes = 0, tMesh = 0, tFill = 0;
    out.clear();
    const size_t N = src.v.size();
    std::vector<int32_t> label;
    int comps = 0;
    struct Box { int x0, y0, z0, x1, y1, z1; uint32_t n; };
    std::vector<Box> boxes;
    if (p.splitComponents) {
        label.assign(N, -1);
        std::vector<uint32_t> stack;
        for (int y = 0; y < src.sy; ++y)
            for (int z = 0; z < src.sz; ++z)
                for (int x = 0; x < src.sx; ++x) {
                    size_t i0 = src.index(x, y, z);
                    if (!src.v[i0] || label[i0] >= 0) continue;
                    Box b{x, y, z, x + 1, y + 1, z + 1, 0};
                    label[i0] = comps;
                    stack.push_back((uint32_t)i0);
                    while (!stack.empty()) {
                        uint32_t i = stack.back();
                        stack.pop_back();
                        int cx = (int)(i % src.sx), rem = (int)(i / src.sx), cz = rem % src.sz, cy = rem / src.sz;
                        b.n++;
                        b.x0 = std::min(b.x0, cx); b.x1 = std::max(b.x1, cx + 1);
                        b.y0 = std::min(b.y0, cy); b.y1 = std::max(b.y1, cy + 1);
                        b.z0 = std::min(b.z0, cz); b.z1 = std::max(b.z1, cz + 1);
                        const int nb[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
                        for (auto& o : nb) {
                            int nx = cx + o[0], ny = cy + o[1], nz = cz + o[2];
                            if (nx < 0 || ny < 0 || nz < 0 || nx >= src.sx || ny >= src.sy || nz >= src.sz) continue;
                            size_t j = src.index(nx, ny, nz);
                            if (src.v[j] && label[j] < 0) { label[j] = comps; stack.push_back((uint32_t)j); }
                        }
                    }
                    boxes.push_back(b);
                    comps++;
                }
    } else {
        Box b{src.sx, src.sy, src.sz, 0, 0, 0, 0};
        for (int y = 0; y < src.sy; ++y)
            for (int z = 0; z < src.sz; ++z)
                for (int x = 0; x < src.sx; ++x)
                    if (src.v[src.index(x, y, z)]) {
                        b.n++;
                        b.x0 = std::min(b.x0, x); b.x1 = std::max(b.x1, x + 1);
                        b.y0 = std::min(b.y0, y); b.y1 = std::max(b.y1, y + 1);
                        b.z0 = std::min(b.z0, z); b.z1 = std::max(b.z1, z + 1);
                    }
        if (b.n) { boxes.push_back(b); comps = 1; }
    }
    const auto tLabelled = Clock::now();
    out.resize(comps);
    for (int c = 0; c < comps; ++c) {
        const Box& b = boxes[c];
        const auto tp0 = Clock::now();
        BuiltPiece& piece = out[c];
        piece.ox = b.x0; piece.oy = b.y0; piece.oz = b.z0;
        piece.grid.vs = src.vs;
        piece.grid.resize(b.x1 - b.x0, b.y1 - b.y0, b.z1 - b.z0);
        for (int y = b.y0; y < b.y1; ++y)
            for (int z = b.z0; z < b.z1; ++z)
                for (int x = b.x0; x < b.x1; ++x) {
                    size_t i = src.index(x, y, z);
                    if (src.v[i] && (!p.splitComponents || label[i] == c))
                        piece.grid.ref(x - b.x0, y - b.y0, z - b.z0) = src.v[i];
                }
        const auto tp1 = Clock::now();
        piece.mass = computeMass(piece.grid, mt);
        const auto tp2 = Clock::now();
        tFill += ms(tp0, tp1); tMass += ms(tp1, tp2);
        if ((int)b.n < p.minBodyVoxels) { piece.debrisOnly = true; continue; }
        decomposeBoxes(piece.grid, p.maxBoxes, piece.boxes);
        piece.shape = makeBodyShape(piece.boxes, piece.mass);
        // never give a large piece up because its collision shape failed: coarser decompositions, then one box
        for (int cap : {16, 4}) {
            if (piece.shape) break;
            piece.boxes.clear();
            decomposeBoxes(piece.grid, cap, piece.boxes);
            piece.shape = makeBodyShape(piece.boxes, piece.mass);
        }
        if (!piece.shape) {
            piece.boxes.clear();
            const float vs = piece.grid.vs;
            piece.boxes.push_back({Vec3((float)piece.grid.sx, (float)piece.grid.sy, (float)piece.grid.sz) * (0.5f * vs),
                                   Vec3((float)piece.grid.sx, (float)piece.grid.sy, (float)piece.grid.sz) * (0.5f * vs)});
            piece.shape = makeBodyShape(piece.boxes, piece.mass);
        }
        const auto tp3 = Clock::now();
        tBoxes += ms(tp2, tp3);
        if (!piece.shape) { piece.debrisOnly = true; continue; }
        meshGrid(piece.grid, mt.lut, piece.mesh);
        tMesh += ms(tp3, Clock::now());
    }
    const double total = ms(tStart, Clock::now());
    if (total > 500.0)
        logf("destruction worker: building %zu pieces from a %dx%dx%d grid (%.1f M cells) took %.0f ms: component labelling %.0f, piece fill %.0f, mass %.0f, boxes+shape %.0f, render mesh %.0f",
             (size_t)comps, src.sx, src.sy, src.sz, (double)N / 1e6, total, ms(tStart, tLabelled), tFill, tMass, tBoxes, tMesh);
}

}  // namespace ag
