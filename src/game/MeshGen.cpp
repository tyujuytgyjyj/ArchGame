#include <algorithm>
#include <cmath>

#include "game/MeshBank.h"

namespace ag {

uint32_t packColor(const Vec3& c, float gloss) {
    auto b = [](float v) { return (uint32_t)std::clamp((int)std::lround(v * 255.0f), 0, 255); };
    return b(c.x) | (b(c.y) << 8) | (b(c.z) << 16) | (b(gloss) << 24);
}

void MeshBuilder::grid(int nu, int nv, bool closedU, const Vec3& color, float gloss, Vec3 (*f)(const void*, float, float), const void* ctx,
                       bool flip) {
    uint32_t base = (uint32_t)m.v.size();
    int cu = closedU ? nu : nu + 1;
    uint32_t col = packColor(color, gloss);
    for (int j = 0; j <= nv; ++j)
        for (int i = 0; i < cu; ++i) {
            Vec3 p = f(ctx, (float)i / nu, (float)j / nv);
            m.v.push_back({p.x, p.y, p.z, 0, 0, 0, col});
        }
    for (int j = 0; j < nv; ++j)
        for (int i = 0; i < nu; ++i) {
            uint32_t a = base + (uint32_t)(j * cu + i), b = base + (uint32_t)(j * cu + (i + 1) % cu);
            uint32_t c = a + (uint32_t)cu, d = b + (uint32_t)cu;
            if (flip) m.idx.insert(m.idx.end(), {a, b, c, b, d, c});
            else m.idx.insert(m.idx.end(), {a, c, b, b, c, d});
        }
}

void MeshBuilder::finishNormals() {
    std::vector<Vec3> n(m.v.size(), Vec3());
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
        const SmoothVertex &a = m.v[m.idx[t]], &b = m.v[m.idx[t + 1]], &c = m.v[m.idx[t + 2]];
        Vec3 e1(b.px - a.px, b.py - a.py, b.pz - a.pz), e2(c.px - a.px, c.py - a.py, c.pz - a.pz);
        Vec3 fn = cross(e1, e2);   // area weighted
        for (int k = 0; k < 3; ++k) n[m.idx[t + k]] += fn;
    }
    // weld normals of vertices at the same position (seams of closed / capped surfaces)
    std::vector<uint32_t> order(m.v.size());
    for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        if (m.v[a].px != m.v[b].px) return m.v[a].px < m.v[b].px;
        if (m.v[a].py != m.v[b].py) return m.v[a].py < m.v[b].py;
        return m.v[a].pz < m.v[b].pz;
    });
    for (size_t i = 0; i < order.size();) {
        size_t j = i;
        Vec3 sum;
        while (j < order.size() && std::fabs(m.v[order[j]].px - m.v[order[i]].px) < 1e-5f && std::fabs(m.v[order[j]].py - m.v[order[i]].py) < 1e-5f &&
               std::fabs(m.v[order[j]].pz - m.v[order[i]].pz) < 1e-5f)
            sum += n[order[j++]];
        for (size_t k = i; k < j; ++k) n[order[k]] = sum;
        i = j;
    }
    for (size_t i = 0; i < m.v.size(); ++i) {
        Vec3 q = length(n[i]) > 1e-12f ? normalize(n[i]) : Vec3(0, 1, 0);
        m.v[i].nx = q.x; m.v[i].ny = q.y; m.v[i].nz = q.z;
    }
}

namespace {
float hashf(int a, int b) {
    uint32_t h = (uint32_t)a * 374761393u + (uint32_t)b * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
}
// shell: a ribbed scallop (fan) with a curved profile
Vec3 shellF(const void*, float u, float v) {
    float a = (u - 0.5f) * 2.4f;             // fan angle
    float r = v * 0.05f;
    float rib = 0.0025f * std::sin(u * 3.14159f * 18.0f) * v;
    float y = 0.016f * std::sin(v * 3.14159f * 0.85f) * std::cos(a * 0.6f) + rib;
    return Vec3(std::sin(a) * r, y, std::cos(a) * r - 0.025f);
}
Vec3 shellUnderF(const void* c, float u, float v) {
    Vec3 p = shellF(c, u, v);
    return Vec3(p.x, p.y * 0.25f, p.z);
}
struct PebbleCtx { float ax, ay, az; int seed; };
Vec3 pebbleF(const void* c, float u, float v) {
    const PebbleCtx& k = *(const PebbleCtx*)c;
    float th = u * 6.2831853f, ph = v * 3.14159265f;
    float r = 1.0f + 0.08f * std::sin(th * 3 + k.seed) * std::sin(ph * 2) + 0.05f * std::cos(th * 5 + ph * 3 + k.seed);
    return Vec3(std::sin(ph) * std::cos(th) * k.ax * r, -std::cos(ph) * k.ay * r, std::sin(ph) * std::sin(th) * k.az * r);
}
struct StrandCtx { float len, w, phase, side; };
Vec3 strandF(const void* c, float u, float v) {
    const StrandCtx& s = *(const StrandCtx*)c;
    float t = v * s.len;
    float x = (u - 0.5f) * s.w * (1.0f - v * 0.6f);
    float bend = std::sin(v * 3.0f + s.phase) * 0.05f;
    float y = 0.004f + 0.003f * std::sin(u * 3.14159f) + 0.004f * std::sin(v * 9.0f + s.phase);
    float a = s.side;
    return Vec3(std::cos(a) * x + std::sin(a) * (t + 0.0f) + bend * std::cos(a), y, -std::sin(a) * x + std::cos(a) * t);
}
struct WoodCtx { float len, r; };
Vec3 woodF(const void* c, float u, float v) {
    const WoodCtx& w = *(const WoodCtx*)c;
    float th = u * 6.2831853f;
    float z = (v - 0.5f) * w.len;
    float rr = w.r * (1.0f - 0.25f * std::fabs(v - 0.5f) * 2.0f) * (1.0f + 0.06f * std::sin(th * 5 + v * 20) + 0.05f * std::sin(v * 31.0f));
    float bend = 0.05f * std::sin(v * 3.14159f);
    return Vec3(std::cos(th) * rr + bend, std::sin(th) * rr * 0.8f + rr * 0.8f, z);
}
struct BladeCtx { float h, w, lean, a; };
Vec3 bladeF(const void* c, float u, float v) {
    const BladeCtx& b = *(const BladeCtx*)c;
    float x = (u - 0.5f) * b.w * (1.0f - v);
    float y = v * b.h;
    float l = b.lean * v * v;
    return Vec3(std::cos(b.a) * (x) + std::sin(b.a) * l, y, -std::sin(b.a) * x + std::cos(b.a) * l);
}
// 7: kelp clump (tangled undulating fronds)
struct KelpCtx { float len, w, phase, ang, arch; };
Vec3 kelpF(const void* c, float u, float v) {
    const KelpCtx& k = *(const KelpCtx*)c;
    float s = v * k.len;
    float width = k.w * std::sin(v * 3.14159f) * (1.0f + 0.35f * std::sin(v * 14.0f + k.phase));
    float x = (u - 0.5f) * width;
    float curl = std::sin(v * 5.2f + k.phase) * 0.06f;
    float y = 0.006f + k.arch * std::sin(v * 3.14159f) + 0.008f * std::sin(v * 11.0f + k.phase) + 0.004f * std::cos(u * 3.14159f);
    float ca = std::cos(k.ang), sa = std::sin(k.ang);
    return Vec3(ca * (x + curl) + sa * s, y, -sa * (x + curl) + ca * s);
}
// 8: starfish (5-arm organic star)
Vec3 starfishF(const void*, float u, float v) {
    float th = u * 6.2831853f;
    float arm = 0.5f + 0.5f * std::cos(th * 5.0f);
    float r = v * (0.042f + 0.065f * std::pow(arm, 1.6f));
    float y = (1.0f - v * 0.85f) * (0.018f + 0.007f * arm) + 0.003f * std::sin(th * 5.0f) * v;
    return Vec3(std::cos(th) * r, y, std::sin(th) * r);
}
// 9: weird spiral conch / shell
Vec3 conchF(const void*, float u, float v) {
    float th = u * 6.2831853f;
    float turns = v * 3.2f * 6.2831853f;
    float tubeR = (1.0f - v * 0.85f) * 0.026f * (1.0f + 0.18f * std::sin(th * 6.0f));
    float spiralR = (1.0f - v) * 0.032f;
    float cx = std::cos(turns) * spiralR;
    float cz = (v - 0.35f) * 0.14f;
    float cy = std::sin(turns) * spiralR * 0.55f + 0.024f;
    return Vec3(cx + std::cos(th) * tubeR, cy + std::sin(th) * tubeR * 0.85f, cz);
}
// 10: crushed plastic bottle (body + neck/cap)
Vec3 bottleF(const void*, float u, float v) {
    float th = u * 6.2831853f;
    float z = (v - 0.5f) * 0.21f;
    float r = 0.033f;
    if (v > 0.72f) {
        float t = (v - 0.72f) / 0.28f;
        r = (t < 0.55f) ? (0.033f * (1.0f - t * 1.15f)) : 0.014f;
    } else if (v < 0.08f) {
        r = 0.033f * (v / 0.08f);
    }
    // flattened dent in the middle
    float dent = 1.0f - 0.38f * std::exp(-std::pow((v - 0.42f) / 0.18f, 2.0f)) * std::max(0.0f, std::sin(th));
    float y = std::sin(th) * r * 0.68f * dent + 0.022f;
    return Vec3(std::cos(th) * r * 1.12f, y, z);
}
// 11: weathered fishing buoy float
Vec3 buoyF(const void*, float u, float v) {
    float th = u * 6.2831853f, ph = v * 3.14159265f;
    float waist = 1.0f - 0.12f * std::exp(-std::pow((v - 0.5f) / 0.10f, 2.0f));
    float r = 0.085f * waist;
    return Vec3(std::sin(ph) * std::cos(th) * r, -std::cos(ph) * r * 0.82f + 0.068f, std::sin(ph) * std::sin(th) * r);
}
// 12: weird knobby sea sponge / coral lump
Vec3 spongeF(const void*, float u, float v) {
    float th = u * 6.2831853f, ph = v * 3.14159265f;
    float knob = 1.0f + 0.28f * std::sin(th * 4.0f + ph * 3.0f) * std::sin(ph * 5.0f)
                      + 0.18f * std::cos(th * 7.0f - ph * 4.0f);
    float rx = 0.075f * knob, ry = 0.052f * knob, rz = 0.065f * knob;
    return Vec3(std::sin(ph) * std::cos(th) * rx, -std::cos(ph) * ry + 0.042f, std::sin(ph) * std::sin(th) * rz);
}
}  // namespace

void buildScatterMeshes(MeshBank& bank) {
    bank.scatterBase = (int)bank.meshes().size();
    {   // 0 shell (open scallop, pearly inside)
        MeshBuilder b;
        b.m.name = "scatter_shell";
        b.grid(24, 10, false, Vec3(0.86f, 0.80f, 0.74f), 0.55f, shellF, nullptr);
        b.grid(24, 10, false, Vec3(0.93f, 0.86f, 0.84f), 0.8f, shellUnderF, nullptr, true);
        b.finishNormals();
        bank.add(std::move(b.m));
    }
    {   // 1 seaweed (a few wet strands)
        MeshBuilder b;
        b.m.name = "scatter_seaweed";
        for (int k = 0; k < 5; ++k) {
            StrandCtx s{0.25f + 0.12f * hashf(k, 1), 0.03f + 0.02f * hashf(k, 2), hashf(k, 3) * 6.0f, (hashf(k, 4) - 0.5f) * 2.0f};
            b.grid(2, 16, false, Vec3(0.13f, 0.17f, 0.07f) * (0.8f + 0.4f * hashf(k, 5)), 0.7f, strandF, &s);
        }
        b.finishNormals();
        bank.add(std::move(b.m));
    }
    {   // 2 pebble (smooth, slightly irregular)
        MeshBuilder b;
        b.m.name = "scatter_pebble";
        PebbleCtx k{0.045f, 0.022f, 0.035f, 3};
        b.grid(16, 10, true, Vec3(0.42f, 0.42f, 0.44f), 0.25f, pebbleF, &k);
        b.finishNormals();
        for (auto& v : b.m.v) v.py += 0.012f;
        bank.add(std::move(b.m));
    }
    {   // 3 driftwood (weathered, bleached)
        MeshBuilder b;
        b.m.name = "scatter_driftwood";
        WoodCtx w{1.0f, 0.055f};
        b.grid(10, 16, true, Vec3(0.55f, 0.5f, 0.43f), 0.1f, woodF, &w);
        b.finishNormals();
        bank.add(std::move(b.m));
    }
    {   // 4 dune flowers (stems + petals)
        MeshBuilder b;
        b.m.name = "scatter_flowers";
        for (int k = 0; k < 6; ++k) {
            BladeCtx s{0.12f + 0.08f * hashf(k, 7), 0.012f, 0.03f, k * 1.05f};
            b.grid(1, 4, false, Vec3(0.18f, 0.32f, 0.12f), 0.2f, bladeF, &s);
            BladeCtx p{0.03f, 0.05f, 0.0f, k * 1.05f + 0.4f};
            size_t v0 = b.m.v.size();
            b.grid(1, 2, false, Vec3(0.85f, 0.35f, 0.65f), 0.3f, bladeF, &p);
            for (size_t i = v0; i < b.m.v.size(); ++i) b.m.v[i].py += s.h;
        }
        b.finishNormals();
        bank.add(std::move(b.m));
    }
    {   // 5 grass tuft (beach grass blades)
        MeshBuilder b;
        b.m.name = "scatter_grass";
        for (int k = 0; k < 14; ++k) {
            BladeCtx s{0.25f + 0.25f * hashf(k, 9), 0.018f, 0.08f + 0.1f * hashf(k, 10), k * 0.449f * 6.2831853f / 2.83f};
            b.grid(1, 5, false, Vec3(0.32f, 0.4f, 0.18f) * (0.8f + 0.4f * hashf(k, 11)), 0.25f, bladeF, &s);
        }
        b.finishNormals();
        bank.add(std::move(b.m));
    }
    {   // 6 rock
        MeshBuilder b;
        b.m.name = "scatter_rock";
        PebbleCtx k{0.38f, 0.26f, 0.32f, 11};
        b.grid(20, 12, true, Vec3(0.36f, 0.35f, 0.33f), 0.08f, pebbleF, &k);
        b.finishNormals();
        for (auto& v : b.m.v) v.py += 0.08f;
        bank.add(std::move(b.m));
    }
    {   // 7 kelp clump (tangled dark olive-brown ribbons)
        MeshBuilder b;
        b.m.name = "scatter_kelp_clump";
        for (int k = 0; k < 7; ++k) {
            KelpCtx kc{0.34f + 0.22f * hashf(k, 21), 0.048f + 0.025f * hashf(k, 22),
                       hashf(k, 23) * 6.28f, (hashf(k, 24) - 0.5f) * 3.4f, 0.015f + 0.02f * hashf(k, 25)};
            Vec3 col = (k & 1) ? Vec3(0.11f, 0.14f, 0.05f) : Vec3(0.18f, 0.15f, 0.06f);
            b.grid(3, 14, false, col * (0.85f + 0.3f * hashf(k, 26)), 0.82f, kelpF, &kc);
        }
        b.finishNormals();
        bank.add(std::move(b.m));
    }
    {   // 8 starfish (5-arm organic star)
        MeshBuilder b;
        b.m.name = "scatter_starfish";
        b.grid(30, 8, true, Vec3(0.74f, 0.34f, 0.22f), 0.45f, starfishF, nullptr);
        b.finishNormals();
        bank.add(std::move(b.m));
    }
    {   // 9 weird spiral conch shell
        MeshBuilder b;
        b.m.name = "scatter_conch";
        b.grid(10, 22, true, Vec3(0.84f, 0.74f, 0.58f), 0.65f, conchF, nullptr);
        b.finishNormals();
        bank.add(std::move(b.m));
    }
    {   // 10 crushed plastic bottle (rare human flotsam)
        MeshBuilder b;
        b.m.name = "scatter_plastic_bottle";
        b.grid(12, 14, true, Vec3(0.68f, 0.83f, 0.92f), 0.88f, bottleF, nullptr);
        b.finishNormals();
        bank.add(std::move(b.m));
    }
    {   // 11 weathered fishing buoy float
        MeshBuilder b;
        b.m.name = "scatter_buoy_float";
        b.grid(14, 10, true, Vec3(0.82f, 0.32f, 0.14f), 0.58f, buoyF, nullptr);
        b.finishNormals();
        bank.add(std::move(b.m));
    }
    {   // 12 weird knobby sea sponge / coral
        MeshBuilder b;
        b.m.name = "scatter_weird_sponge";
        b.grid(18, 12, true, Vec3(0.62f, 0.50f, 0.28f), 0.30f, spongeF, nullptr);
        b.finishNormals();
        bank.add(std::move(b.m));
    }
}

}  // namespace ag
