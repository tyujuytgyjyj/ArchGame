// Procedural aircraft meshes from the flight-model geometry (.acf): a lofted fuselage through
// the stations, every lifting surface as a tapered, swept NACA-section panel (control surfaces
// and flaps split off at their hinge line so they can move), canopy, propeller or nozzle and
// afterburner, engine pods, landing gear and bombs. Everything is in the flight model's body
// frame (internal +x = left wing, +y up, +z nose), so the instance transform is pos + rot.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>

#include "assets/ModelPak.h"
#include "game/Aircraft.h"

namespace ag {

using flight::AircraftDef;
using flight::Ctl;
using flight::Surface;

namespace {

// Grid builder with per-vertex normals from the parametric surface (no welding across parts),
// triangles wound so that cross(v1 - v0, v2 - v0) points along the normal (outside).
struct Grid {
    SmoothMesh& m;
    void build(int nu, int nv, bool closedU, const Vec3& color, float gloss, const std::function<Vec3(float, float)>& f,
               const std::function<Vec3(const Vec3& p, float u, float v)>& outward) {
        uint32_t base = (uint32_t)m.v.size();
        int cu = closedU ? nu : nu + 1;
        uint32_t col = packColor(color, gloss);
        const float e = 1e-3f;
        for (int j = 0; j <= nv; ++j)
            for (int i = 0; i < cu; ++i) {
                float u = (float)i / nu, v = (float)j / nv;
                Vec3 p = f(u, v);
                float ua = closedU ? u - e : std::max(0.0f, u - e), ub = closedU ? u + e : std::min(1.0f, u + e);
                float va = std::max(0.0f, v - e), vb = std::min(1.0f, v + e);
                Vec3 du = f(ub, v) - f(ua, v), dv = f(u, vb) - f(u, va);
                Vec3 n = cross(du, dv);
                if (length(n) < 1e-9f) n = outward(p, u, v);
                n = normalize(n);
                if (dot(n, outward(p, u, v)) < 0) n = n * -1.0f;
                m.v.push_back({p.x, p.y, p.z, n.x, n.y, n.z, col});
            }
        for (int j = 0; j < nv; ++j)
            for (int i = 0; i < nu; ++i) {
                uint32_t a = base + (uint32_t)(j * cu + i), b = base + (uint32_t)(j * cu + (i + 1) % cu);
                uint32_t c = a + (uint32_t)cu, d = b + (uint32_t)cu;
                tri(a, b, d);
                tri(a, d, c);
            }
    }
    void tri(uint32_t a, uint32_t b, uint32_t c) {
        const SmoothVertex &A = m.v[a], &B = m.v[b], &C = m.v[c];
        Vec3 g = cross(Vec3(B.px - A.px, B.py - A.py, B.pz - A.pz), Vec3(C.px - A.px, C.py - A.py, C.pz - A.pz));
        Vec3 n(A.nx + B.nx + C.nx, A.ny + B.ny + C.ny, A.nz + B.nz + C.nz);
        if (dot(g, n) < 0) std::swap(b, c);
        m.idx.insert(m.idx.end(), {a, b, c});
    }
    // flat polygon fan (caps), normal given
    void fan(const std::vector<Vec3>& ring, const Vec3& n, const Vec3& color, float gloss) {
        if (ring.size() < 3) return;
        uint32_t col = packColor(color, gloss);
        Vec3 c;
        for (const Vec3& p : ring) c += p;
        c = c / (float)ring.size();
        uint32_t base = (uint32_t)m.v.size();
        m.v.push_back({c.x, c.y, c.z, n.x, n.y, n.z, col});
        for (const Vec3& p : ring) m.v.push_back({p.x, p.y, p.z, n.x, n.y, n.z, col});
        for (uint32_t i = 0; i < ring.size(); ++i) tri(base, base + 1 + i, base + 1 + (i + 1) % (uint32_t)ring.size());
    }
};

// NACA 4-digit half thickness (fraction of chord) at x (0 leading edge .. 1 trailing edge)
float naca(float x, float t) {
    x = std::clamp(x, 0.0f, 1.0f);
    return 5.0f * t * (0.2969f * std::sqrt(x) - 0.1260f * x - 0.3516f * x * x + 0.2843f * x * x * x - 0.1036f * x * x * x * x);
}

float catmull(float p0, float p1, float p2, float p3, float t) {
    float t2 = t * t, t3 = t2 * t;
    return 0.5f * (2 * p1 + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 + (-p0 + 3 * p1 - 3 * p2 + p3) * t3);
}

struct PanelGeo {
    Vec3 pos, sd, cdir, tn;
    float b, cRoot, cTip, sweepT, thick;
    // point at span fraction v (0 inboard .. 1 outboard), chord fraction x (0 LE .. 1 TE), side (+1 upper, -1 lower)
    Vec3 at(float v, float x, float side) const {
        float sv = (v - 0.5f) * b;
        float cl = cRoot + (cTip - cRoot) * v;
        Vec3 qc = pos + sd * sv - cdir * (sweepT * sv);
        Vec3 le = qc + cdir * (0.25f * cl);
        return le - cdir * (x * cl) + tn * (side * naca(x, thick) * cl);
    }
};

PanelGeo panelGeo(const Surface& s) {
    PanelGeo g;
    g.cdir = Vec3(0, 0, 1);
    Vec3 n = s.normal - g.cdir * dot(s.normal, g.cdir);
    g.tn = normalize(n);
    g.sd = normalize(cross(g.tn, g.cdir));
    Vec3 radial(s.pos.x, s.pos.y, 0);
    if (dot(g.sd, radial) < 0) g.sd = g.sd * -1.0f;
    g.pos = s.pos;
    g.b = s.area / std::max(0.05f, s.chord);
    float lam = std::clamp(s.taper, 0.1f, 1.5f);
    g.cRoot = 2.0f * s.chord / (1.0f + lam);
    g.cTip = g.cRoot * lam;
    g.sweepT = std::tan(std::clamp(s.sweep, -1.2f, 1.2f));
    g.thick = std::clamp(s.thickness, 0.03f, 0.25f);
    return g;
}

// Panel section between chord fractions x0..x1 (closed loop around the section, flat end caps).
// 'origin' is subtracted from every vertex (moving parts are built around their hinge).
void buildPanel(SmoothMesh& m, const PanelGeo& g, float x0, float x1, const Vec3& color, float gloss, const Vec3& origin) {
    Grid G{m};
    const int nu = 20, nv = std::max(2, (int)std::ceil(g.b / 1.2f));
    auto f = [&](float u, float v) {
        float side = u < 0.5f ? 1.0f : -1.0f;
        float t = u < 0.5f ? 1.0f - u * 2.0f : (u - 0.5f) * 2.0f;   // upper: TE -> LE, lower: LE -> TE
        float xc = 0.5f - 0.5f * std::cos(t * kPi);                    // cosine spacing (dense at the leading edge)
        float x = x0 + (x1 - x0) * xc;
        return g.at(v, x, side) - origin;
    };
    auto out = [&](const Vec3& p, float, float v) {
        float xm = (x0 + x1) * 0.5f;
        Vec3 c = (g.at(v, xm, 0) - origin);
        Vec3 d = p - c;
        if (length(d) < 1e-6f) return g.tn;
        return d;
    };
    G.build(nu, nv, true, color, gloss, f, out);
    // end caps
    for (int e = 0; e < 2; ++e) {
        std::vector<Vec3> ring;
        float v = (float)e;
        for (int i = 0; i < nu; ++i) ring.push_back(f((float)i / nu, v));
        G.fan(ring, e == 0 ? g.sd * -1.0f : g.sd, color, gloss);
    }
}

// body of revolution along +z (radius profile r(t) for t 0 tail .. 1 nose), length L, centred at origin
void buildRevolution(SmoothMesh& m, float L, const std::function<float(float)>& r, int nu, int nv, const Vec3& color, float gloss,
                     float zOffset = 0) {
    Grid G{m};
    auto f = [&](float u, float v) {
        float a = u * 2.0f * kPi;
        float rr = r(v);
        return Vec3(std::cos(a) * rr, std::sin(a) * rr, zOffset + (v - 0.5f) * L);
    };
    auto out = [&](const Vec3& p, float, float v) {
        Vec3 d(p.x, p.y, 0);
        if (length(d) < 1e-5f) return Vec3(0, 0, v < 0.5f ? -1.0f : 1.0f);
        return d;
    };
    G.build(nu, nv, true, color, gloss, f, out);
}

// Loads a pre-baked binary SmoothMesh pair (opaque body + optional translucent glass)
// stored next to the .acf file (e.g. data/aircraft/b52h.smesh).
bool loadCustomAircraftSmesh(const std::string& acfPath, const std::string& pre, MeshBank& bank, int& outBody, int& outCanopy,
                             float& ioRadius, AircraftParts* outParts) {
    if (acfPath.size() < 4) return false;
    std::string path = acfPath;
    size_t dot = path.rfind('.');
    if (dot != std::string::npos) path.replace(dot, path.size() - dot, ".smesh");
    else path += ".smesh";
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char magic[8] = {};
    uint32_t partCount = 0;
    f.read(magic, 8);
    f.read(reinterpret_cast<char*>(&partCount), 4);
    if (!f || std::memcmp(magic, "SMESH001", 8) != 0 || partCount == 0 || partCount > 4) return false;
    for (uint32_t pi = 0; pi < partCount; ++pi) {
        uint32_t nv = 0, ni = 0;
        f.read(reinterpret_cast<char*>(&nv), 4);
        f.read(reinterpret_cast<char*>(&ni), 4);
        if (!f || nv > 2000000 || ni > 6000000) return false;
        SmoothMesh m;
        m.name = pre + (pi == 0 ? "custom_body" : "custom_glass");
        m.v.resize(nv);
        m.idx.resize(ni);
        if (nv > 0) f.read(reinterpret_cast<char*>(m.v.data()), (std::streamsize)(nv * sizeof(SmoothVertex)));
        if (ni > 0) f.read(reinterpret_cast<char*>(m.idx.data()), (std::streamsize)(ni * sizeof(uint32_t)));
        if (!f) return false;
        for (const auto& v : m.v) ioRadius = std::max(ioRadius, length(Vec3(v.px, v.py, v.pz)) + 0.5f);
        if (nv > 0 && ni > 0) {
            // Surgical runtime extraction of F-16C's 4 under-wing baked bombs into detachable GBU meshes!
            if (pi == 0 && outParts && acfPath.find("f16") != std::string::npos) {
                std::vector<uint32_t> candTris;
                float minAbsX = 1e9f, maxAbsX = 0.0f;
                for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
                    const auto& v0 = m.v[m.idx[t]];
                    const auto& v1 = m.v[m.idx[t + 1]];
                    const auto& v2 = m.v[m.idx[t + 2]];
                    float cx = (v0.px + v1.px + v2.px) * (1.0f / 3.0f);
                    float cy = (v0.py + v1.py + v2.py) * (1.0f / 3.0f);
                    float cz = (v0.pz + v1.pz + v2.pz) * (1.0f / 3.0f);
                    float ax = std::fabs(cx);
                    if (cy < -0.26f && ax > 1.35f && ax < 3.85f && cz > -3.2f && cz < 2.2f) {
                        candTris.push_back((uint32_t)t);
                        minAbsX = std::min(minAbsX, ax);
                        maxAbsX = std::max(maxAbsX, ax);
                    }
                }
                if (candTris.size() >= 96 && maxAbsX > minAbsX + 0.25f) {
                    float midAbsX = 0.5f * (minAbsX + maxAbsX);
                    std::vector<uint32_t> slotTris[4];
                    std::vector<uint8_t> removed(m.idx.size() / 3, 0);
                    for (uint32_t t : candTris) {
                        const auto& v0 = m.v[m.idx[t]];
                        const auto& v1 = m.v[m.idx[t + 1]];
                        const auto& v2 = m.v[m.idx[t + 2]];
                        float cx = (v0.px + v1.px + v2.px) * (1.0f / 3.0f);
                        int slot = (cx < 0.0f) ? (std::fabs(cx) >= midAbsX ? 0 : 2) : (std::fabs(cx) >= midAbsX ? 1 : 3);
                        slotTris[slot].push_back(t);
                        removed[t / 3] = 1;
                    }
                    int validSlots = 0;
                    for (int sl = 0; sl < 4; ++sl) {
                        if (slotTris[sl].size() < 16) continue;
                        Vec3 ctr(0, 0, 0);
                        int cnt = 0;
                        for (uint32_t t : slotTris[sl]) {
                            for (int k = 0; k < 3; ++k) {
                                const auto& vx = m.v[m.idx[t + k]];
                                ctr += Vec3(vx.px, vx.py, vx.pz);
                                ++cnt;
                            }
                        }
                        if (cnt > 0) ctr = ctr * (1.0f / (float)cnt);
                        SmoothMesh gm;
                        gm.name = pre + "gbu_" + std::to_string(sl);
                        std::vector<int32_t> remap(m.v.size(), -1);
                        for (uint32_t t : slotTris[sl]) {
                            for (int k = 0; k < 3; ++k) {
                                uint32_t oi = m.idx[t + k];
                                if (remap[oi] < 0) {
                                    remap[oi] = (int32_t)gm.v.size();
                                    SmoothVertex sv = m.v[oi];
                                    sv.px -= ctr.x; sv.py -= ctr.y; sv.pz -= ctr.z;
                                    gm.v.push_back(sv);
                                }
                                gm.idx.push_back((uint32_t)remap[oi]);
                            }
                        }
                        outParts->gbuMeshes[sl] = bank.add(std::move(gm));
                        outParts->gbuOffsets[sl] = ctr;
                        ++validSlots;
                    }
                    if (validSlots >= 2) {
                        std::vector<uint32_t> keptIdx;
                        keptIdx.reserve(m.idx.size());
                        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
                            if (!removed[t / 3]) {
                                keptIdx.push_back(m.idx[t]);
                                keptIdx.push_back(m.idx[t + 1]);
                                keptIdx.push_back(m.idx[t + 2]);
                            }
                        }
                        m.idx.swap(keptIdx);
                        outParts->hasExtractedGbu = true;
                    }
                }
            }
            int id = bank.add(std::move(m));
            if (pi == 0) outBody = id;
            else if (pi == 1) outCanopy = id;
        }
    }
    return outBody >= 0;
}

}  // namespace

void buildAircraftMeshes(const AircraftDef& d, MeshBank& bank, AircraftParts& P, const ModelPak* pak) {
    const Vec3 paint = d.paint;
    const float gloss = d.paintGloss;
    const std::string pre = d.file + ":";
    float radius = 2;
    auto grow = [&](const Vec3& p) { radius = std::max(radius, length(p) + 0.5f); };

    bool customMesh = loadCustomAircraftSmesh(d.file, pre, bank, P.fuselage, P.canopy, radius, &P);
    if (!customMesh && pak && d.file.find("b52") != std::string::npos) {
        if (const CookedAsset* ca = pak->find("aircraft_b52h")) {
            P.fuselage = ca->lodMesh[0];
            P.canopy = ca->glassMesh;
            radius = std::max(radius, length(ca->bMax - ca->bMin) * 0.55f);
            customMesh = (P.fuselage >= 0);
        }
    }
    // ---- fuselage loft (superellipse sections through the stations, Catmull-Rom between them)
    if (!customMesh && !d.fuselage.empty()) {
        std::vector<flight::FuseStation> st = d.fuselage;
        std::sort(st.begin(), st.end(), [](const auto& a, const auto& b) { return a.z > b.z; });   // nose first
        // pointed ends
        flight::FuseStation nose = st.front(), tail = st.back();
        nose.z += std::max(0.05f, nose.w * 0.8f);
        nose.w = nose.h = 0.0f;
        tail.z -= std::max(0.05f, tail.w * 0.5f);
        tail.w *= 0.15f;
        tail.h *= 0.15f;
        st.insert(st.begin(), nose);
        st.push_back(tail);
        const int sub = 5;
        int nRings = (int)(st.size() - 1) * sub + 1;
        std::vector<flight::FuseStation> ring(nRings);
        for (int i = 0; i < nRings; ++i) {
            int s = std::min(i / sub, (int)st.size() - 2);
            float t = (float)(i - s * sub) / sub;
            auto g = [&](int k) { return st[(size_t)std::clamp(k, 0, (int)st.size() - 1)]; };
            flight::FuseStation a = g(s - 1), b = g(s), c = g(s + 1), e = g(s + 2);
            ring[i].z = b.z + (c.z - b.z) * t;
            ring[i].w = std::max(0.0f, catmull(a.w, b.w, c.w, e.w, t));
            ring[i].h = std::max(0.0f, catmull(a.h, b.h, c.h, e.h, t));
            ring[i].y = catmull(a.y, b.y, c.y, e.y, t);
        }
        SmoothMesh m;
        m.name = pre + "fuselage";
        Grid G{m};
        const float ex = 2.0f / 2.4f;   // superellipse exponent 2.4: fuller than an ellipse
        auto f = [&](float u, float v) {
            float fi = v * (nRings - 1);
            int i = std::min((int)fi, nRings - 2);
            float t = fi - i;
            const auto &A = ring[i], &B = ring[i + 1];
            float w = A.w + (B.w - A.w) * t, h = A.h + (B.h - A.h) * t, y = A.y + (B.y - A.y) * t, z = A.z + (B.z - A.z) * t;
            float a = u * 2.0f * kPi, c = std::cos(a), s = std::sin(a);
            float cx = (c < 0 ? -1.0f : 1.0f) * std::pow(std::fabs(c), ex), sy = (s < 0 ? -1.0f : 1.0f) * std::pow(std::fabs(s), ex);
            return Vec3(cx * w, y + sy * h, z);
        };
        auto out = [&](const Vec3& p, float, float v) {
            float fi = v * (nRings - 1);
            int i = std::min((int)fi, nRings - 2);
            Vec3 d(p.x, p.y - ring[i].y, 0);
            if (length(d) < 1e-4f) return Vec3(0, 0, v < 0.5f ? 1.0f : -1.0f);
            return d;
        };
        G.build(28, nRings - 1, true, paint, gloss, f, out);
        for (const auto& r : ring) grow(Vec3(r.w, r.y + r.h, r.z));
        P.fuselage = bank.add(std::move(m));
    }

    // ---- canopy: glass half-ellipsoid on the spine
    if (!customMesh) {
        SmoothMesh m;
        m.name = pre + "canopy";
        Grid G{m};
        float L = d.canopyLen * 0.5f, W = d.canopyW, H = d.canopyH;
        Vec3 c(0, d.canopyY, d.canopyZ);
        auto f = [&](float u, float v) {
            float a = u * kPi;                 // 0..pi: right side over the top to the left side
            float b = (v - 0.5f) * kPi;        // nose .. tail
            float cb = std::cos(b);
            float zz = std::sin(b) * L;
            // teardrop: blunter at the front
            float k = zz > 0 ? 1.0f : 1.0f + 0.25f * (-zz / L);
            return c + Vec3(-std::cos(a) * W * cb, std::sin(a) * H * cb, -zz * k);
        };
        auto out = [&](const Vec3& p, float, float) { return p - (c - Vec3(0, H * 0.3f, 0)); };
        G.build(16, 16, false, Vec3(0.14f, 0.18f, 0.22f), 1.0f, f, out);
        P.canopy = bank.add(std::move(m));
    }

    // ---- lifting surfaces (fixed part + hinged control surface / flap)
    if (!customMesh) { P.panels.assign(d.surfaces.size(), AircraftParts::Panel());
    for (size_t i = 0; i < d.surfaces.size(); ++i) {
        const Surface& s = d.surfaces[i];
        if (!s.mesh) continue;
        PanelGeo g = panelGeo(s);
        AircraftParts::Panel& pn = P.panels[i];
        pn.normal = g.tn;
        bool moving = s.control == Ctl::Aileron || s.control == Ctl::Elevator || s.control == Ctl::Rudder || s.control == Ctl::Flap;
        float cf = std::clamp(s.control == Ctl::Flap ? std::max(0.22f, s.cf) : s.cf, 0.1f, 0.6f);
        // all-moving tails (cf >= 0.6, e.g. the F-16 stabilator) still read as split surfaces at 0.6
        float xh = moving ? 1.0f - cf : 1.0f;
        Vec3 surfColor = paint;
        {
            SmoothMesh m;
            m.name = pre + s.name;
            buildPanel(m, g, 0.0f, xh, surfColor, gloss, Vec3());
            pn.fixed = bank.add(std::move(m));
        }
        if (moving) {
            Vec3 a = g.at(0, xh, 0), b = g.at(1, xh, 0);
            pn.hingeA = a;
            pn.hingeAxis = normalize(b - a);
            pn.flapDeg = s.control == Ctl::Flap ? 35.0f : 0.0f;
            SmoothMesh m;
            m.name = pre + s.name + "_ctl";
            buildPanel(m, g, xh, 1.0f, surfColor * 0.94f, gloss, a);
            pn.moving = bank.add(std::move(m));
        }
        grow(g.at(1, 0, 0));
        grow(g.at(1, 1, 0));
    }

    }

    // ---- engines
    bool hasPiston = false, hasJet = false, hasPod = false;
    float maxNozzle = 0.5f;
    for (const auto& e : d.engines) {
        if (e.type == flight::Engine::Type::Piston) hasPiston = true;
        else {
            hasJet = true;
            maxNozzle = std::max(maxNozzle, e.nozzleR);
            if (std::fabs(e.pos.x) > 1.0f) hasPod = true;
        }
    }
    if (hasPiston) {
        const auto& e = d.engines[0];
        {
            SmoothMesh m;
            m.name = pre + "spinner";
            // cone from the base (t = 0, z = -0.375) to the tip (t = 1, z = +0.375)
            buildRevolution(m, 0.75f, [](float t) { return 0.26f * std::sqrt(std::max(0.0f, 1.0f - t * t)); }, 16, 8,
                            Vec3(0.08f, 0.08f, 0.09f), 0.7f, 0.0f);
            P.spinner = bank.add(std::move(m));
        }
        {
            // one blade along +y from the hub, slightly twisted paddle; the instance rotates it
            SmoothMesh m;
            m.name = pre + "blade";
            Grid G{m};
            float R = e.propDiameter * 0.5f;
            auto f = [&](float u, float v) {
                float r = 0.2f + (R - 0.2f) * v;
                float chord = 0.22f * (1.0f - 0.45f * v) * (v < 0.15f ? 0.6f + v * 2.6f : 1.0f);
                float tw = (0.9f - 0.7f * v);   // twist (rad)
                float side = u < 0.5f ? 1.0f : -1.0f;
                float t = u < 0.5f ? 1.0f - u * 2.0f : (u - 0.5f) * 2.0f;
                float x = 0.5f - 0.5f * std::cos(t * kPi);
                float cx = (0.3f - x) * chord, cz = side * naca(x, 0.12f) * chord;
                return Vec3(cx * std::cos(tw) - cz * std::sin(tw), r, cx * std::sin(tw) + cz * std::cos(tw));
            };
            auto out = [&](const Vec3& p, float, float) {
                Vec3 d(p.x, 0, p.z);
                return length(d) < 1e-5f ? Vec3(0, 0, 1) : d;
            };
            G.build(12, 6, true, Vec3(0.05f, 0.05f, 0.05f), 0.35f, f, out);
            P.blade = bank.add(std::move(m));
        }
        {
            SmoothMesh m;
            m.name = pre + "propdisc";
            Grid G{m};
            float R = e.propDiameter * 0.5f;
            auto f = [&](float u, float v) {
                float a = u * 2.0f * kPi, r = 0.25f + (R - 0.25f) * v;
                return Vec3(std::cos(a) * r, std::sin(a) * r, 0);
            };
            auto out = [&](const Vec3&, float, float) { return Vec3(0, 0, 1); };
            G.build(32, 3, true, Vec3(0.2f, 0.2f, 0.2f), 0.0f, f, out);
            P.propDisc = bank.add(std::move(m));
        }
    }
    if (hasJet) {
        if (!customMesh) {
            // nozzle: a short open cylinder (length 1, radius 1) facing -z; scaled per engine
            SmoothMesh m;
            m.name = pre + "nozzle";
            Grid G{m};
            auto f = [&](float u, float v) {
                float a = u * 2.0f * kPi, r = 1.0f - 0.12f * v;
                return Vec3(std::cos(a) * r, std::sin(a) * r, -v);
            };
            auto out = [&](const Vec3& p, float, float) { return Vec3(p.x, p.y, 0); };
            G.build(20, 2, true, Vec3(0.22f, 0.2f, 0.19f), 0.5f, f, out);
            // dark inside (turbine face)
            std::vector<Vec3> disc;
            for (int i = 0; i < 20; ++i) disc.push_back(Vec3(std::cos(i * kPi / 10) * 0.95f, std::sin(i * kPi / 10) * 0.95f, -0.3f));
            G.fan(disc, Vec3(0, 0, -1), Vec3(0.03f, 0.03f, 0.03f), 0.2f);
            P.nozzle = bank.add(std::move(m));
        }
        {
            // Multi-layer supersonic afterburner: outer orange-gold envelope + inner blue-white core + Mach shock diamonds
            SmoothMesh m;
            m.name = pre + "flame";
            buildRevolution(m, 1.0f, [](float t) {
                float x = 1.0f - t;
                float swell = 1.0f + 0.10f * std::sin(x * 26.0f);
                return 0.92f * std::pow(std::max(0.0f, 1.0f - x), 0.62f) * swell + 0.015f;
            }, 20, 28, Vec3(1.0f, 0.52f, 0.18f), 0.0f, -0.5f);
            P.flame = bank.add(std::move(m));

            SmoothMesh core;
            core.name = pre + "flame_core";
            buildRevolution(core, 1.0f, [](float t) {
                float x = 1.0f - t;
                float mach = 1.0f + 0.22f * std::cos(x * 32.0f);
                return 0.50f * std::pow(std::max(0.0f, 1.0f - x), 0.78f) * mach + 0.01f;
            }, 16, 24, Vec3(0.62f, 0.84f, 1.0f), 0.0f, -0.5f);
            P.flameCore = bank.add(std::move(core));

            SmoothMesh dia;
            dia.name = pre + "flame_diamond";
            buildRevolution(dia, 1.0f, [](float t) {
                // Sharp double-cone Mach shock diamond
                float r = 1.0f - std::fabs(t * 2.0f - 1.0f);
                return std::max(0.01f, r * 0.55f);
            }, 14, 8, Vec3(1.0f, 0.92f, 0.75f), 0.0f, 0.0f);
            P.flameDiamond = bank.add(std::move(dia));
        }
        if (!customMesh && hasPod) {
            SmoothMesh m;
            m.name = pre + "nacelle";
            buildRevolution(m, 1.0f, [](float t) {
                float a = std::sin(std::clamp(t, 0.0f, 1.0f) * kPi);
                return 0.75f + 0.25f * std::pow(a, 0.5f);
            }, 18, 10, paint * 0.9f, gloss, 0.0f);
            P.nacelle = bank.add(std::move(m));
            SmoothMesh py;
            py.name = pre + "pylon";
            PanelGeo g;
            g.cdir = Vec3(0, 0, 1);
            g.tn = Vec3(1, 0, 0);
            g.sd = Vec3(0, 1, 0);
            g.pos = Vec3(0, 0.5f, 0);
            g.b = 1.0f;
            g.cRoot = g.cTip = 1.0f;
            g.sweepT = 0;
            g.thick = 0.1f;
            buildPanel(py, g, 0, 1, paint * 0.9f, gloss, Vec3());
            P.pylon = bank.add(std::move(py));
        }
    }
    (void)maxNozzle;

    // ---- detailed voxel-styled landing gear strut (oleo cylinder + chrome piston + torque link + axle)
    {
        SmoothMesh m;
        m.name = pre + "strut";
        auto gBox = [&](Vec3 c, Vec3 h, Vec3 col, float gl) {
            uint32_t rgba = packColor(col, gl);
            static const Vec3 N[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
            static const Vec3 U[6] = {{0,0,1},{0,0,-1},{1,0,0},{1,0,0},{1,0,0},{-1,0,0}};
            static const Vec3 V[6] = {{0,1,0},{0,1,0},{0,0,-1},{0,0,1},{0,1,0},{0,1,0}};
            for (int f = 0; f < 6; ++f) {
                uint32_t b = (uint32_t)m.v.size();
                Vec3 fc = c + Vec3(N[f].x * h.x, N[f].y * h.y, N[f].z * h.z);
                Vec3 du(U[f].x * h.x, U[f].y * h.y, U[f].z * h.z);
                Vec3 dv(V[f].x * h.x, V[f].y * h.y, V[f].z * h.z);
                Vec3 p[4] = {fc - du - dv, fc + du - dv, fc + du + dv, fc - du + dv};
                for (int k = 0; k < 4; ++k) m.v.push_back({p[k].x, p[k].y, p[k].z, N[f].x, N[f].y, N[f].z, rgba});
                m.idx.insert(m.idx.end(), {b, b+1, b+2, b, b+2, b+3});
            }
        };
        Vec3 grey(0.62f, 0.64f, 0.66f), chrome(0.84f, 0.86f, 0.88f), dark(0.18f, 0.19f, 0.20f);
        gBox({0, -0.25f, 0.0f},  {0.085f, 0.36f, 0.085f}, grey, 0.55f);    // Upper oleo housing (extends slightly up into bay!)
        gBox({0, -0.76f, 0.0f},  {0.055f, 0.24f, 0.055f}, chrome, 0.88f);  // Chrome shock piston
        gBox({0, -0.62f, -0.10f},{0.03f,  0.14f, 0.07f},  dark, 0.45f);    // Torque scissors link
        gBox({0, -0.96f, 0.0f},  {0.18f,  0.055f, 0.055f}, dark, 0.50f);   // Wheel axle yoke
        P.strut = bank.add(std::move(m));
    }
    {
        SmoothMesh m;
        m.name = pre + "wheel";
        Grid G{m};
        // tyre: a torus-like profile around the x axle
        auto f = [&](float u, float v) {
            float a = u * 2.0f * kPi, b = v * 2.0f * kPi;
            float r = 0.78f + 0.22f * std::cos(b);
            float x = 0.5f * std::sin(b);
            return Vec3(x, std::cos(a) * r, std::sin(a) * r);
        };
        auto out = [&](const Vec3& p, float u, float) {
            float a = u * 2.0f * kPi;
            Vec3 c(0, std::cos(a) * 0.78f, std::sin(a) * 0.78f);
            return p - c;
        };
        G.build(24, 12, true, Vec3(0.06f, 0.06f, 0.06f), 0.15f, f, out);
        for (int sdir = -1; sdir <= 1; sdir += 2) {
            std::vector<Vec3> hub;
            for (int i = 0; i < 16; ++i) hub.push_back(Vec3(0.3f * sdir, std::cos(i * kPi / 8) * 0.62f, std::sin(i * kPi / 8) * 0.62f));
            G.fan(hub, Vec3((float)sdir, 0, 0), Vec3(0.5f, 0.5f, 0.52f), 0.6f);
        }
        P.wheel = bank.add(std::move(m));
    }

    // ---- voxel-styled tactical bomb (Mk 82 / JSOW style: olive steel body, yellow HE band, silver fuze, cruciform fins, pylon lug)
    if (!d.bombs.empty()) {
        SmoothMesh m;
        m.name = pre + "bomb";
        auto vBox = [&](Vec3 c, Vec3 h, Vec3 col, float gl) {
            uint32_t rgba = packColor(col, gl);
            static const Vec3 N[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
            static const Vec3 U[6] = {{0,0,1},{0,0,-1},{1,0,0},{1,0,0},{1,0,0},{-1,0,0}};
            static const Vec3 V[6] = {{0,1,0},{0,1,0},{0,0,-1},{0,0,1},{0,1,0},{0,1,0}};
            for (int f = 0; f < 6; ++f) {
                uint32_t b = (uint32_t)m.v.size();
                Vec3 fc = c + Vec3(N[f].x * h.x, N[f].y * h.y, N[f].z * h.z);
                Vec3 du(U[f].x * h.x, U[f].y * h.y, U[f].z * h.z);
                Vec3 dv(V[f].x * h.x, V[f].y * h.y, V[f].z * h.z);
                Vec3 p[4] = {fc - du - dv, fc + du - dv, fc + du + dv, fc - du + dv};
                for (int k = 0; k < 4; ++k) m.v.push_back({p[k].x, p[k].y, p[k].z, N[f].x, N[f].y, N[f].z, rgba});
                m.idx.insert(m.idx.end(), {b, b+1, b+2, b, b+2, b+3});
            }
        };
        Vec3 olive(0.24f, 0.29f, 0.19f), dark(0.14f, 0.15f, 0.16f), yellow(0.92f, 0.78f, 0.14f), steel(0.68f, 0.70f, 0.72f);
        // Main octagonal-voxel body (length ~2.0m, +Z forward)
        vBox({0, 0,  0.05f}, {0.13f, 0.13f, 0.62f}, olive, 0.35f);
        vBox({0, 0,  0.05f}, {0.15f, 0.09f, 0.58f}, olive, 0.35f);
        vBox({0, 0,  0.05f}, {0.09f, 0.15f, 0.58f}, olive, 0.35f);
        // Yellow high-explosive nose band
        vBox({0, 0,  0.58f}, {0.135f, 0.135f, 0.08f}, yellow, 0.45f);
        // Tapered warhead nose + silver impact fuze tip
        vBox({0, 0,  0.76f}, {0.095f, 0.095f, 0.12f}, olive, 0.35f);
        vBox({0, 0,  0.94f}, {0.055f, 0.055f, 0.08f}, steel, 0.75f);
        // Tapered tail cone
        vBox({0, 0, -0.72f}, {0.095f, 0.095f, 0.18f}, dark, 0.35f);
        vBox({0, 0, -0.94f}, {0.065f, 0.065f, 0.10f}, dark, 0.35f);
        // 4 crisp cruciform voxel tail fins
        vBox({0, 0, -0.88f}, {0.24f, 0.022f, 0.18f}, dark, 0.30f);
        vBox({0, 0, -0.88f}, {0.022f, 0.24f, 0.18f}, dark, 0.30f);
        // Top mounting pylon bracket (connects snugly up into the wing!)
        vBox({0, 0.22f, 0.04f}, {0.04f, 0.14f, 0.42f}, dark, 0.40f);
        P.bomb = bank.add(std::move(m));
    }

    // ---- Sleek cylindrical 3D AIM-9M Sidewinder (16-sided turned body, pointed IR seeker dome, X-pattern delta canards & rollerons, LAU-129 rail)
    {
        SmoothMesh m;
        m.name = pre + "aim9";
        Grid G{m};
        auto addLathe = [&](float z0, float z1, float r0, float r1, Vec3 col, float gl, int segs = 16) {
            auto f = [&](float u, float v) {
                float a = u * 2.0f * kPi;
                float r = r0 + (r1 - r0) * v;
                return Vec3(std::cos(a) * r, std::sin(a) * r, z0 + (z1 - z0) * v);
            };
            auto out = [&](const Vec3& pt, float, float) {
                Vec3 d(pt.x, pt.y, 0.0f);
                return length(d) > 1e-4f ? normalize(d) : Vec3(0, 0, 1);
            };
            G.build(segs, 2, true, col, gl, f, out);
        };
        auto addFin = [&](float angleRad, float zFront, float zBack, float rBase, float rTip, float sweepZ, float thick, Vec3 col, float gl) {
            uint32_t rgba = packColor(col, gl);
            float ca = std::cos(angleRad), sa = std::sin(angleRad);
            Vec3 rDir(ca, sa, 0.0f);
            Vec3 tDir(-sa, ca, 0.0f);
            Vec3 p0 = rDir * rBase + Vec3(0, 0, zFront);
            Vec3 p1 = rDir * rTip  + Vec3(0, 0, zFront - sweepZ);
            Vec3 p2 = rDir * rTip  + Vec3(0, 0, zBack);
            Vec3 p3 = rDir * rBase + Vec3(0, 0, zBack);
            for (int side = -1; side <= 1; side += 2) {
                Vec3 n = tDir * (float)side;
                Vec3 off = n * (thick * 0.5f);
                uint32_t b = (uint32_t)m.v.size();
                Vec3 q[4] = {p0 + off, p1 + off, p2 + off, p3 + off};
                for (int k = 0; k < 4; ++k) m.v.push_back({q[k].x, q[k].y, q[k].z, n.x, n.y, n.z, rgba});
                if (side > 0) m.idx.insert(m.idx.end(), {b, b+1, b+2, b, b+2, b+3});
                else          m.idx.insert(m.idx.end(), {b, b+2, b+1, b, b+3, b+2});
            }
        };
        Vec3 grey(0.76f, 0.78f, 0.80f), gunmetal(0.16f, 0.18f, 0.21f), dome(0.06f, 0.08f, 0.11f);
        Vec3 yellow(0.92f, 0.78f, 0.14f), brown(0.45f, 0.24f, 0.12f), railCol(0.30f, 0.33f, 0.37f);
        const float R = 0.068f; // true AIM-9M 127mm diameter
        // Pointed dark glass IR seeker dome (+Z forward, total length 2.85m: -1.42 .. +1.43)
        addLathe( 1.32f,  1.45f, R * 0.85f, 0.008f, dome,     0.92f);
        addLathe( 1.20f,  1.32f, R,         R * 0.85f, gunmetal, 0.55f);
        // Guidance & warhead section with authentic yellow HE band
        addLathe( 0.76f,  1.20f, R,         R,      grey,     0.42f);
        addLathe( 0.66f,  0.76f, R * 1.02f, R * 1.02f, yellow, 0.45f);
        // Rocket motor body with authentic brown live-motor band
        addLathe( 0.20f,  0.66f, R,         R,      grey,     0.42f);
        addLathe( 0.10f,  0.20f, R * 1.02f, R * 1.02f, brown,  0.40f);
        addLathe(-1.36f,  0.10f, R,         R,      grey,     0.42f);
        // Exhaust nozzle collar
        addLathe(-1.45f, -1.36f, R * 0.82f, R,      gunmetal, 0.35f);
        // 4 Swept-delta forward guidance canards (45-deg X-pattern)
        for (int k = 0; k < 4; ++k)
            addFin(kPi * (0.25f + 0.5f * k), 1.18f, 0.90f, R * 0.92f, 0.25f, 0.19f, 0.014f, gunmetal, 0.40f);
        // 4 Swept-delta rear stabilizing fins with rolleron tips (45-deg X-pattern)
        for (int k = 0; k < 4; ++k)
            addFin(kPi * (0.25f + 0.5f * k), -0.82f, -1.36f, R * 0.92f, 0.34f, 0.32f, 0.016f, gunmetal, 0.40f);
        // Sleek LAU-129 missile launch rail cleanly connecting missile up into the wing pylon
        uint32_t rCol = packColor(railCol, 0.45f);
        auto rBox = [&](Vec3 c, Vec3 h) {
            static const Vec3 N[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
            static const Vec3 U[6] = {{0,0,1},{0,0,-1},{1,0,0},{1,0,0},{1,0,0},{-1,0,0}};
            static const Vec3 V[6] = {{0,1,0},{0,1,0},{0,0,-1},{0,0,1},{0,1,0},{0,1,0}};
            for (int f = 0; f < 6; ++f) {
                uint32_t b = (uint32_t)m.v.size();
                Vec3 fc = c + Vec3(N[f].x * h.x, N[f].y * h.y, N[f].z * h.z);
                Vec3 du(U[f].x * h.x, U[f].y * h.y, U[f].z * h.z);
                Vec3 dv(V[f].x * h.x, V[f].y * h.y, V[f].z * h.z);
                Vec3 p[4] = {fc - du - dv, fc + du - dv, fc + du + dv, fc - du + dv};
                for (int k = 0; k < 4; ++k) m.v.push_back({p[k].x, p[k].y, p[k].z, N[f].x, N[f].y, N[f].z, rCol});
                m.idx.insert(m.idx.end(), {b, b+1, b+2, b, b+2, b+3});
            }
        };
        rBox({0.0f, R + 0.055f, -0.08f}, {0.036f, 0.055f, 1.05f});
        P.aim9 = bank.add(std::move(m));
    }

    // ---- Load approved v2 ultra-detail SMESH001 overrides for gear, wheels, GBU-12 & AIM-9M (airframes untouched!)
    {
        auto loadAcSmesh = [&](const char* path, const char* nm, int& outId) {
            std::ifstream sf(path, std::ios::binary);
            if (!sf) return;
            char magic[8] = {};
            uint32_t partCount = 0;
            sf.read(magic, 8);
            sf.read(reinterpret_cast<char*>(&partCount), 4);
            if (!sf || std::memcmp(magic, "SMESH001", 8) != 0 || partCount == 0 || partCount > 4) return;
            uint32_t nv = 0, ni = 0;
            sf.read(reinterpret_cast<char*>(&nv), 4);
            sf.read(reinterpret_cast<char*>(&ni), 4);
            if (!sf || nv == 0 || ni == 0 || nv > 2000000 || ni > 6000000) return;
            SmoothMesh sm;
            sm.name = pre + nm;
            sm.v.resize(nv);
            sm.idx.resize(ni);
            sf.read(reinterpret_cast<char*>(sm.v.data()), (std::streamsize)(nv * sizeof(SmoothVertex)));
            sf.read(reinterpret_cast<char*>(sm.idx.data()), (std::streamsize)(ni * sizeof(uint32_t)));
            if (sf) outId = bank.add(std::move(sm));
        };
        loadAcSmesh("data/aircraft/gear_strut.smesh", "gear_strut_v2", P.strut);
        loadAcSmesh("data/aircraft/gear_wheel.smesh", "gear_wheel_v2", P.wheel);
        if (!d.bombs.empty()) loadAcSmesh("data/aircraft/gbu12.smesh", "gbu12_v2", P.bomb);
        loadAcSmesh("data/aircraft/aim9m.smesh", "aim9m_v2", P.aim9);
    }

    // ---- 3D Translucent Prandtl-Glauert Transonic Mach Vapor Cone (War Thunder iconic shock cone!)
    {
        SmoothMesh m;
        m.name = pre + "vapor_cone";
        Grid G{m};
        auto f = [&](float u, float v) {
            float a = u * 2.0f * kPi;
            // Swept Mach shockwave cone: narrow at nose-mid (+1.8m), flaring out to 4.8m radius at tail (-3.4m)
            float r = 0.72f + 4.25f * std::pow(v, 0.85f);
            float z = 1.6f - 5.0f * v;
            return Vec3(std::cos(a) * r, std::sin(a) * r, z);
        };
        auto out = [&](const Vec3& pt, float, float) {
            return normalize(Vec3(pt.x, pt.y, 0.85f));
        };
        G.build(28, 6, true, Vec3(0.96f, 0.98f, 1.00f), 0.05f, f, out);
        P.vaporCone = bank.add(std::move(m));
    }

    // ---- small emissive sphere (navigation lights, strobes, fires)
    {
        SmoothMesh m;
        m.name = pre + "light";
        Grid G{m};
        auto f = [&](float u, float v) {
            float a = u * 2.0f * kPi, b = (v - 0.5f) * kPi;
            return Vec3(std::cos(a) * std::cos(b), std::sin(b), std::sin(a) * std::cos(b));
        };
        auto out = [&](const Vec3& p, float, float) { return p; };
        G.build(10, 6, true, Vec3(1, 1, 1), 0.0f, f, out);
        P.navLight = bank.add(std::move(m));
    }
    // navigation light positions: the outermost wing-tip contacts and the top of the fin
    {
        Vec3 left, right, top;
        float lx = -1e9f, rx = 1e9f, ty = -1e9f;
        for (const auto& c : d.contacts) {
            if (c.pos.x > lx) { lx = c.pos.x; left = c.pos; }
            if (c.pos.x < rx) { rx = c.pos.x; right = c.pos; }
            if (c.pos.y > ty) { ty = c.pos.y; top = c.pos; }
        }
        P.navLights = {left, right, top};
    }
    // collision probes: contacts, fuselage outline, wing tips and leading edges, tail
    P.probes.clear();
    for (const auto& c : d.contacts) P.probes.push_back(c.pos);
    for (const auto& s : d.fuselage) {
        P.probes.push_back(Vec3(0, s.y + s.h, s.z));
        P.probes.push_back(Vec3(0, s.y - s.h, s.z));
        P.probes.push_back(Vec3(s.w, s.y, s.z));
        P.probes.push_back(Vec3(-s.w, s.y, s.z));
    }
    for (const auto& s : d.surfaces) {
        PanelGeo g = panelGeo(s);
        P.probes.push_back(g.at(1, 0, 0));
        P.probes.push_back(g.at(0.5f, 0, 0));
        P.probes.push_back(g.at(1, 1, 0));
    }
    for (const auto& e : d.engines) P.probes.push_back(e.pos + Vec3(0, 0, 1.0f));
    for (const Vec3& p : P.probes) grow(p);
    P.radius = radius;
}


namespace {
uint8_t matchPaletteColor(uint32_t rgba, bool isGlass, const MaterialTables& mt) {
    // Lift dark sRGB aircraft paint so VoxelBody keeps natural gunship grey/camo
    // and NEVER turns all-black (pure black is reserved exclusively for localized scorchBody!)
    // Compensate for VoxelBody matte sRGB->linear shading (pow(c,2.2)):
    // dark gunship grey (38,42,47) must map to ~125-155 steel grey, NOT charcoal (60) which renders pitch-black!
    float r = std::clamp((float)(rgba & 0xFFu) * 1.35f + 82.0f, 108.0f, 242.0f);
    float g = std::clamp((float)((rgba >> 8) & 0xFFu) * 1.35f + 82.0f, 108.0f, 242.0f);
    float b = std::clamp((float)((rgba >> 16) & 0xFFu) * 1.35f + 84.0f, 110.0f, 244.0f);
    uint8_t best = 1;
    float bestD = 1e30f;
    for (int i = 1; i < 256; ++i) {
        if (mt.color[i] == 0) continue;
        if (mt.material[i] == world::MAT_FOUNDATION) continue;
        if (isGlass) {
            if (mt.sound[i] != 2) continue;
        } else {
            if (mt.sound[i] == 2) continue;
        }
        float cr = (float)(mt.color[i] & 0xFFu);
        float cg = (float)((mt.color[i] >> 8) & 0xFFu);
        float cb = (float)((mt.color[i] >> 16) & 0xFFu);
        float lum = 0.299f * cr + 0.587f * cg + 0.114f * cb;
        if (!isGlass && lum < 105.0f) continue; // reserve dark charcoal/black strictly for blast scorch!
        float d = (r - cr) * (r - cr) + (g - cg) * (g - cg) + (b - cb) * (b - cb);
        if (d < bestD) { bestD = d; best = (uint8_t)i; }
    }
    if (bestD > 1e29f) {
        for (int i = 1; i < 256; ++i) {
            if (mt.color[i] == 0 || mt.material[i] == world::MAT_FOUNDATION) continue;
            float cr = (float)(mt.color[i] & 0xFFu);
            float cg = (float)((mt.color[i] >> 8) & 0xFFu);
            float cb = (float)((mt.color[i] >> 16) & 0xFFu);
            float d = (r - cr) * (r - cr) + (g - cg) * (g - cg) + (b - cb) * (b - cb);
            if (d < bestD) { bestD = d; best = (uint8_t)i; }
        }
    }
    return best;
}
}  // namespace

void buildAircraftVoxelBlueprint(const AircraftParts& P, const MeshBank& bank, const MaterialTables& mt, AircraftParts& out) {
    if (out.voxelBlueprintBuilt && out.voxelBlueprint.count() > 0) return;

    struct MeshEntry { int id; bool glass; };
    std::vector<MeshEntry> entries;
    if (P.fuselage >= 0) entries.push_back({P.fuselage, false});
    if (P.canopy >= 0)   entries.push_back({P.canopy, true});
    for (const auto& pn : P.panels) {
        if (pn.fixed >= 0)  entries.push_back({pn.fixed, false});
        if (pn.moving >= 0) entries.push_back({pn.moving, false});
    }
    if (entries.empty()) return;

    Vec3 minP(1e9f, 1e9f, 1e9f), maxP(-1e9f, -1e9f, -1e9f);
    for (const auto& e : entries) {
        const SmoothMesh& sm = bank.meshes()[e.id];
        for (const auto& v : sm.v) {
            minP.x = std::min(minP.x, v.px); minP.y = std::min(minP.y, v.py); minP.z = std::min(minP.z, v.pz);
            maxP.x = std::max(maxP.x, v.px); maxP.y = std::max(maxP.y, v.py); maxP.z = std::max(maxP.z, v.pz);
        }
    }
    if (minP.x > maxP.x) return;

    // Crisp voxel resolution: 25cm for giant B-52H (56m span), 20cm for nimble fighters (F-16 / P-51D)
    float vs = (P.radius > 18.0f) ? 0.25f : 0.20f;
    Vec3 origin = minP - Vec3(vs, vs, vs);
    Vec3 span = maxP - minP + Vec3(vs * 2.0f, vs * 2.0f, vs * 2.0f);
    int sx = std::clamp((int)std::ceil(span.x / vs) + 1, 4, 260);
    int sy = std::clamp((int)std::ceil(span.y / vs) + 1, 4, 140);
    int sz = std::clamp((int)std::ceil(span.z / vs) + 1, 4, 260);

    VoxelGrid g;
    g.vs = vs;
    g.resize(sx, sy, sz);

    auto stamp = [&](const Vec3& p, uint8_t pal) {
        int ix = (int)std::floor((p.x - origin.x) / vs);
        int iy = (int)std::floor((p.y - origin.y) / vs);
        int iz = (int)std::floor((p.z - origin.z) / vs);
        if (ix >= 0 && ix < sx && iy >= 0 && iy < sy && iz >= 0 && iz < sz) {
            uint8_t& cell = g.ref(ix, iy, iz);
            if (cell == 0) cell = pal;
        }
    };

    const float step = vs * 0.45f;
    for (const auto& e : entries) {
        const SmoothMesh& sm = bank.meshes()[e.id];
        for (size_t i = 0; i + 2 < sm.idx.size(); i += 3) {
            const SmoothVertex& v0 = sm.v[sm.idx[i]];
            const SmoothVertex& v1 = sm.v[sm.idx[i + 1]];
            const SmoothVertex& v2 = sm.v[sm.idx[i + 2]];
            Vec3 p0(v0.px, v0.py, v0.pz), p1(v1.px, v1.py, v1.pz), p2(v2.px, v2.py, v2.pz);
            Vec3 e1 = p1 - p0, e2 = p2 - p0;
            Vec3 n = cross(e1, e2);
            float nl = length(n);
            if (nl < 1e-6f) continue;
            n = n / nl;
            uint8_t pal = matchPaletteColor(v0.color, e.glass, mt);
            float len1 = length(e1), len2 = length(e2);
            int n1 = std::max(1, (int)std::ceil(len1 / step));
            int n2 = std::max(1, (int)std::ceil(len2 / step));
            for (int a = 0; a <= n1; ++a) {
                float u = (float)a / (float)n1;
                for (int b = 0; b <= n2; ++b) {
                    float v = (float)b / (float)n2;
                    if (u + v > 1.001f) continue;
                    Vec3 pt = p0 + e1 * u + e2 * v;
                    stamp(pt, pal);
                    // Thicken 1 voxel inward so wings/fuselage never form disconnected paper sheets
                    if (!e.glass) stamp(pt - n * (vs * 0.65f), pal);
                }
            }
        }
    }

    out.voxelBlueprint = std::move(g);
    out.voxelOriginLocal = origin;
    out.voxelBlueprintBuilt = true;
}

}  // namespace ag
