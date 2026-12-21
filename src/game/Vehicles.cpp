#include <fstream>
#include <cstring>
#include "game/Vehicles.h"

#include <algorithm>
#include <cmath>

#include "fx/Particles.h"
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include "game/Simulation.h"
#include "game/SandField.h"

namespace ag {

namespace {


uint32_t packCol(const Vec3& c, float gloss = 0.25f) {
    auto b = [](float v) -> uint32_t { return (uint32_t)std::clamp((int)std::lround(v * 255.0f), 0, 255); };
    return b(c.x) | (b(c.y) << 8) | (b(c.z) << 16) | (b(gloss) << 24);
}

void addBox(SmoothMesh& m, const Vec3& ctr, const Vec3& sz, const Vec3& col, float gloss = 0.25f) {
    Vec3 h = sz * 0.5f;
    uint32_t c = packCol(col, gloss);
    struct Face { Vec3 n; Vec3 v[4]; };
    Face faces[6] = {
        {{ 1,0,0}, {{ h.x,-h.y,-h.z},{ h.x, h.y,-h.z},{ h.x, h.y, h.z},{ h.x,-h.y, h.z}}},
        {{-1,0,0}, {{-h.x,-h.y, h.z},{-h.x, h.y, h.z},{-h.x, h.y,-h.z},{-h.x,-h.y,-h.z}}},
        {{0, 1,0}, {{-h.x, h.y,-h.z},{-h.x, h.y, h.z},{ h.x, h.y, h.z},{ h.x, h.y,-h.z}}},
        {{0,-1,0}, {{-h.x,-h.y, h.z},{-h.x,-h.y,-h.z},{ h.x,-h.y,-h.z},{ h.x,-h.y, h.z}}},
        {{0,0, 1}, {{-h.x,-h.y, h.z},{ h.x,-h.y, h.z},{ h.x, h.y, h.z},{-h.x, h.y, h.z}}},
        {{0,0,-1}, {{ h.x,-h.y,-h.z},{-h.x,-h.y,-h.z},{-h.x, h.y,-h.z},{ h.x, h.y,-h.z}}},
    };
    for (const auto& f : faces) {
        uint32_t base = (uint32_t)m.v.size();
        for (int k = 0; k < 4; ++k) {
            Vec3 p = ctr + f.v[k];
            m.v.push_back({p.x, p.y, p.z, f.n.x, f.n.y, f.n.z, c});
        }
        m.idx.push_back(base + 0); m.idx.push_back(base + 1); m.idx.push_back(base + 2);
        m.idx.push_back(base + 0); m.idx.push_back(base + 2); m.idx.push_back(base + 3);
    }
}

void addCylinderX(SmoothMesh& m, float radius, float width, int segs, const Vec3& tireCol, const Vec3& rimCol) {
    uint32_t tc = packCol(tireCol, 0.12f);
    uint32_t rc = packCol(rimCol, 0.55f);
    float hx = width * 0.5f;
    // Tread ring
    for (int i = 0; i < segs; ++i) {
        float a0 = (2.0f * kPi * i) / segs;
        float a1 = (2.0f * kPi * (i + 1)) / segs;
        float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
        uint32_t base = (uint32_t)m.v.size();
        m.v.push_back({-hx, s0 * radius, c0 * radius, 0, s0, c0, tc});
        m.v.push_back({ hx, s0 * radius, c0 * radius, 0, s0, c0, tc});
        m.v.push_back({ hx, s1 * radius, c1 * radius, 0, s1, c1, tc});
        m.v.push_back({-hx, s1 * radius, c1 * radius, 0, s1, c1, tc});
        m.idx.push_back(base); m.idx.push_back(base + 1); m.idx.push_back(base + 2);
        m.idx.push_back(base); m.idx.push_back(base + 2); m.idx.push_back(base + 3);
    }
    // Sidewalls + visible spoke bar so wheel rotation is unmistakably visible!
    for (int side = -1; side <= 1; side += 2) {
        float x = side * hx;
        uint32_t centerIdx = (uint32_t)m.v.size();
        m.v.push_back({x, 0, 0, (float)side, 0, 0, rc});
        for (int i = 0; i < segs; ++i) {
            float a = (2.0f * kPi * i) / segs;
            m.v.push_back({x, std::sin(a) * radius, std::cos(a) * radius, (float)side, 0, 0, (i % 4 == 0) ? rc : tc});
        }
        for (int i = 0; i < segs; ++i) {
            uint32_t i0 = centerIdx + 1 + i;
            uint32_t i1 = centerIdx + 1 + ((i + 1) % segs);
            if (side > 0) { m.idx.push_back(centerIdx); m.idx.push_back(i0); m.idx.push_back(i1); }
            else          { m.idx.push_back(centerIdx); m.idx.push_back(i1); m.idx.push_back(i0); }
        }
    }
    // Raised hub spoke bar on both sides for crisp spin readability
    addBox(m, {0, 0, 0}, {width + 0.05f, radius * 1.15f, radius * 0.22f}, rimCol, 0.6f);
}

Mat4 matTranslate(const Vec3& t) {
    Mat4 m; m.identity();
    m.m[12] = t.x; m.m[13] = t.y; m.m[14] = t.z;
    return m;
}
Mat4 matScale(float sx, float sy, float sz) {
    Mat4 m; m.identity();
    m.m[0] = sx; m.m[5] = sy; m.m[10] = sz;
    return m;
}
Mat4 matRotY(float a) {
    Mat4 m; m.identity();
    float c = std::cos(a), s = std::sin(a);
    m.m[0] = c; m.m[2] = -s; m.m[8] = s; m.m[10] = c;
    return m;
}
Mat4 matRotX(float a) {
    Mat4 m; m.identity();
    float c = std::cos(a), s = std::sin(a);
    m.m[5] = c; m.m[6] = s; m.m[9] = -s; m.m[10] = c;
    return m;
}
[[maybe_unused]] Mat4 matRotZ(float a) {
    Mat4 m; m.identity();
    float c = std::cos(a), s = std::sin(a);
    m.m[0] = c; m.m[1] = s; m.m[4] = -s; m.m[5] = c;
    return m;
}

Mat4 buildBasisFromFwd(const Vec3& pos, const Vec3& fwd, float roll = 0.0f) {
    Vec3 f = normalize(fwd);
    Vec3 upRef = (std::fabs(f.y) > 0.96f) ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
    Vec3 r = normalize(cross(f, upRef));
    Vec3 u = cross(r, f);
    if (std::fabs(roll) > 1e-4f) {
        float cr = std::cos(roll), sr = std::sin(roll);
        Vec3 r2 = r * cr + u * sr;
        Vec3 u2 = u * cr - r * sr;
        r = r2; u = u2;
    }
    Mat4 m; m.identity();
    m.m[0] = r.x; m.m[1] = r.y; m.m[2] = r.z;
    m.m[4] = u.x; m.m[5] = u.y; m.m[6] = u.z;
    m.m[8] = -f.x; m.m[9] = -f.y; m.m[10] = -f.z;
    m.m[12] = pos.x; m.m[13] = pos.y; m.m[14] = pos.z;
    return m;
}

uint8_t matchNearestPalette(const MaterialTables& mt, uint32_t col) {
    float r = (float)(col & 0xFFu);
    float g = (float)((col >> 8) & 0xFFu);
    float b = (float)((col >> 16) & 0xFFu);
    uint8_t best = 1;
    float bestD = 1e30f;
    for (int i = 1; i < 256; ++i) {
        if (mt.color[i] == 0 || mt.material[i] == world::MAT_FOUNDATION) continue;
        if (mt.sound[i] == 2) continue;
        float cr = (float)(mt.color[i] & 0xFFu);
        float cg = (float)((mt.color[i] >> 8) & 0xFFu);
        float cb = (float)((mt.color[i] >> 16) & 0xFFu);
        float d = (r - cr) * (r - cr) + (g - cg) * (g - cg) + (b - cb) * (b - cb);
        if (d < bestD) { bestD = d; best = (uint8_t)i; }
    }
    return best;
}

uint32_t spawnMeshesAsVoxelBody(const std::vector<std::pair<int, Vec3>>& meshOffsets, const MeshBank& bank,
                                Simulation* sim, const Vec3& worldPos, const Quat& worldRot,
                                const Vec3& vel, const Vec3& angVel, float vs,
                                const Vec3& blastPos, float blastRad, float blastPow) {
    if (!sim || meshOffsets.empty()) return 0;
    Vec3 minP(1e9f, 1e9f, 1e9f), maxP(-1e9f, -1e9f, -1e9f);
    for (const auto& mo : meshOffsets) {
        if (mo.first < 0 || mo.first >= (int)bank.meshes().size()) continue;
        const SmoothMesh& sm = bank.meshes()[mo.first];
        for (const auto& v : sm.v) {
            Vec3 p(v.px + mo.second.x, v.py + mo.second.y, v.pz + mo.second.z);
            minP.x = std::min(minP.x, p.x); minP.y = std::min(minP.y, p.y); minP.z = std::min(minP.z, p.z);
            maxP.x = std::max(maxP.x, p.x); maxP.y = std::max(maxP.y, p.y); maxP.z = std::max(maxP.z, p.z);
        }
    }
    if (minP.x > maxP.x) return 0;

    Vec3 origin = minP - Vec3(vs, vs, vs);
    Vec3 span = maxP - minP + Vec3(vs * 2.0f, vs * 2.0f, vs * 2.0f);
    int sx = std::clamp((int)std::ceil(span.x / vs) + 1, 4, 140);
    int sy = std::clamp((int)std::ceil(span.y / vs) + 1, 4, 140);
    int sz = std::clamp((int)std::ceil(span.z / vs) + 1, 4, 140);

    VoxelGrid g;
    g.vs = vs;
    g.resize(sx, sy, sz);
    const MaterialTables& mt = sim->destruction().materials();

    auto stamp = [&](const Vec3& p, uint8_t pal) {
        int ix = (int)std::floor((p.x - origin.x) / vs);
        int iy = (int)std::floor((p.y - origin.y) / vs);
        int iz = (int)std::floor((p.z - origin.z) / vs);
        if (ix >= 0 && ix < sx && iy >= 0 && iy < sy && iz >= 0 && iz < sz) {
            uint8_t& cell = g.ref(ix, iy, iz);
            if (cell == 0) cell = pal;
        }
    };

    const float step = vs * 0.48f;
    for (const auto& mo : meshOffsets) {
        if (mo.first < 0 || mo.first >= (int)bank.meshes().size()) continue;
        const SmoothMesh& sm = bank.meshes()[mo.first];
        for (size_t i = 0; i + 2 < sm.idx.size(); i += 3) {
            const SmoothVertex& v0 = sm.v[sm.idx[i]];
            const SmoothVertex& v1 = sm.v[sm.idx[i + 1]];
            const SmoothVertex& v2 = sm.v[sm.idx[i + 2]];
            Vec3 p0 = Vec3(v0.px, v0.py, v0.pz) + mo.second;
            Vec3 p1 = Vec3(v1.px, v1.py, v1.pz) + mo.second;
            Vec3 p2 = Vec3(v2.px, v2.py, v2.pz) + mo.second;
            uint8_t pal = matchNearestPalette(mt, v0.color);
            stamp(p0, pal); stamp(p1, pal); stamp(p2, pal);
            float e01 = length(p1 - p0), e02 = length(p2 - p0), e12 = length(p2 - p1);
            int nu = std::clamp((int)std::ceil(std::max(e01, e02) / step), 1, 14);
            int nv = std::clamp((int)std::ceil(std::max(e02, e12) / step), 1, 14);
            for (int iu = 0; iu <= nu; ++iu) {
                float u = (float)iu / (float)nu;
                for (int iv = 0; iv <= nv; ++iv) {
                    float w = (float)iv / (float)nv;
                    if (u + w > 1.001f) continue;
                    stamp(p0 * (1.0f - u - w) + p1 * u + p2 * w, pal);
                }
            }
        }
    }
    if (g.count() < 4) return 0;

    Vec3 originWorld = worldPos + worldRot.rotate(origin);
    uint32_t bid = sim->destruction().spawnBody(g, originWorld, worldRot, vel, angVel, 1);
    if (bid && blastRad > 0.1f) {
        sim->destruction().damageBody(bid, blastPos, blastRad, blastPow);
        sim->destruction().scorchBody(bid, blastPos, blastRad * 1.55f);
    }
    return bid;
}

}  // namespace

const char* VehicleSystem::kindName(VehicleKind k) {
    switch (k) {
    case VehicleKind::Humvee:     return "Humvee 4x4";
    case VehicleKind::BM21Grad:   return "BM-21 Grad MLRS";
    case VehicleKind::Yukon:      return "GMC Yukon";
    case VehicleKind::Savana:     return "GMC Savana";
    case VehicleKind::PoliceBoat: return "Police Patrol Boat";
    default:                      return "Vehicle";
    }
}

const char* VehicleSystem::kindRole(VehicleKind k) {
    switch (k) {
    case VehicleKind::Humvee:     return "veh_humvee";
    case VehicleKind::BM21Grad:   return "veh_bm21";
    case VehicleKind::Yukon:      return "veh_yukon";
    case VehicleKind::Savana:     return "veh_savana";
    case VehicleKind::PoliceBoat: return "boat_police";
    default:                      return "";
    }
}

const char* VehicleSystem::fireModeName(GradFireMode m) {
    switch (m) {
    case GradFireMode::Single:     return "SINGLE (1)";
    case GradFireMode::ShortBurst: return "BURST (6)";
    case GradFireMode::FullSalvo:  return "FULL SALVO (40)";
    default:                       return "SALVO";
    }
}

std::vector<WheelDef> VehicleSystem::defaultWheels(VehicleKind k) {
    // All vehicles face -Z (front = negative Z, rear = positive Z)
    switch (k) {
    case VehicleKind::BM21Grad:
        return {
            {{-1.18f, 0.62f, -2.35f}, 0.62f, true},
            {{ 1.18f, 0.62f, -2.35f}, 0.62f, true},
            {{-1.18f, 0.62f,  1.45f}, 0.62f, false},
            {{ 1.18f, 0.62f,  1.45f}, 0.62f, false},
            {{-1.18f, 0.62f,  2.75f}, 0.62f, false},
            {{ 1.18f, 0.62f,  2.75f}, 0.62f, false},
        };
    case VehicleKind::Humvee:
        return {
            {{-1.05f, 0.52f, -1.62f}, 0.52f, true},
            {{ 1.05f, 0.52f, -1.62f}, 0.52f, true},
            {{-1.05f, 0.52f,  1.62f}, 0.52f, false},
            {{ 1.05f, 0.52f,  1.62f}, 0.52f, false},
        };
    case VehicleKind::Yukon:
    case VehicleKind::Savana:
        return {
            {{-0.96f, 0.45f, -1.55f}, 0.45f, true},
            {{ 0.96f, 0.45f, -1.55f}, 0.45f, true},
            {{-0.96f, 0.45f,  1.55f}, 0.45f, false},
            {{ 0.96f, 0.45f,  1.55f}, 0.45f, false},
        };
    default:
        return {};
    }
}


static bool loadVehicleVoxelSmesh(const char* path, const char* name, MeshBank& bank, int& outBody, int* outGlass = nullptr) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char magic[8] = {};
    uint32_t partCount = 0;
    f.read(magic, 8);
    f.read(reinterpret_cast<char*>(&partCount), 4);
    if (!f || std::memcmp(magic, "SMESH001", 8) != 0 || partCount == 0 || partCount > 4) return false;
    bool gotBody = false;
    for (uint32_t pi = 0; pi < partCount; ++pi) {
        uint32_t nv = 0, ni = 0;
        f.read(reinterpret_cast<char*>(&nv), 4);
        f.read(reinterpret_cast<char*>(&ni), 4);
        if (!f || nv > 2000000 || ni > 6000000) return false;
        SmoothMesh m;
        m.name = std::string(name) + (pi == 0 ? "_body" : "_glass");
        m.v.resize(nv);
        m.idx.resize(ni);
        if (nv > 0) f.read(reinterpret_cast<char*>(m.v.data()), (std::streamsize)(nv * sizeof(SmoothVertex)));
        if (ni > 0) f.read(reinterpret_cast<char*>(m.idx.data()), (std::streamsize)(ni * sizeof(uint32_t)));
        if (!f) return false;
        if (nv > 0 && ni > 0) {
            int id = bank.add(std::move(m));
            if (pi == 0) { outBody = id; gotBody = true; }
            else if (pi == 1 && outGlass) { *outGlass = id; }
        }
    }
    return gotBody;
}

void VehicleSystem::buildProceduralMeshes(MeshBank& bank) {
    // All chassis face -Z (front hood/bumper at negative Z, rear bed/trunk at positive Z)!
    // 1. Humvee 4x4 (proportioned from ArchGame_Ultra.cpp L4456)
    {
        SmoothMesh m; m.name = "proc_humvee";
        addBox(m, {0, 0.85f,  0.0f},  {2.18f, 0.72f, 4.65f}, {0.54f, 0.49f, 0.36f}, 0.2f);
        addBox(m, {0, 1.38f, -1.45f}, {2.05f, 0.42f, 1.55f}, {0.50f, 0.46f, 0.34f}, 0.2f); // Hood (-Z front)
        addBox(m, {0, 1.58f,  0.45f}, {2.02f, 0.80f, 2.35f}, {0.52f, 0.47f, 0.35f}, 0.2f); // Cab
        addBox(m, {0, 2.02f,  0.45f}, {1.88f, 0.12f, 2.10f}, {0.48f, 0.44f, 0.32f}, 0.2f); // Roof
        addBox(m, {0, 0.85f, -2.42f}, {2.24f, 0.32f, 0.24f}, {0.14f, 0.14f, 0.15f}, 0.4f); // Front steel bumper
        addBox(m, {0, 1.62f, -0.74f}, {1.86f, 0.48f, 0.10f}, {0.12f, 0.18f, 0.24f}, 0.85f);// Windshield
        procBody_[(int)VehicleKind::Humvee] = bank.add(std::move(m));
    }
    // 2. BM-21 Grad Ural-375D Cab & Chassis (-Z front!)
    {
        SmoothMesh m; m.name = "proc_bm21";
        addBox(m, {0, 1.15f,  0.20f}, {2.38f, 0.55f, 7.60f}, {0.18f, 0.23f, 0.14f}, 0.25f); // Frame
        addBox(m, {0, 1.85f, -2.90f}, {1.75f, 0.90f, 1.95f}, {0.20f, 0.25f, 0.15f}, 0.3f);  // Ural engine nose (-Z)
        addBox(m, {0, 2.15f, -1.35f}, {2.28f, 1.45f, 1.75f}, {0.20f, 0.25f, 0.15f}, 0.3f);  // Armored cab
        addBox(m, {0, 2.25f, -2.24f}, {1.95f, 0.58f, 0.08f}, {0.12f, 0.18f, 0.22f}, 0.85f); // Windshield
        addBox(m, {0, 1.05f, -3.95f}, {2.40f, 0.34f, 0.26f}, {0.12f, 0.12f, 0.13f}, 0.45f); // Front bumper
        procBody_[(int)VehicleKind::BM21Grad] = bank.add(std::move(m));
    }
    // 3. GMC Yukon (-Z front)
    {
        SmoothMesh m; m.name = "proc_yukon";
        addBox(m, {0, 0.82f, 0.0f},  {2.05f, 0.72f, 5.10f}, {0.16f, 0.18f, 0.22f}, 0.65f);
        addBox(m, {0, 1.48f, 0.35f}, {1.92f, 0.68f, 2.95f}, {0.16f, 0.18f, 0.22f}, 0.65f);
        addBox(m, {0, 1.46f, -1.14f},{1.78f, 0.52f, 0.08f}, {0.10f, 0.16f, 0.22f}, 0.85f);
        procBody_[(int)VehicleKind::Yukon] = bank.add(std::move(m));
    }
    // 4. GMC Savana Van (-Z front)
    {
        SmoothMesh m; m.name = "proc_savana";
        addBox(m, {0, 1.15f, 0.15f}, {2.05f, 1.45f, 5.35f}, {0.82f, 0.84f, 0.86f}, 0.55f);
        addBox(m, {0, 0.85f, -2.35f},{1.98f, 0.78f, 0.85f}, {0.80f, 0.82f, 0.84f}, 0.55f);
        procBody_[(int)VehicleKind::Savana] = bank.add(std::move(m));
    }
    // 5. Police Patrol Boat (-Z bow)
    {
        SmoothMesh m; m.name = "proc_boat";
        addBox(m, {0, 0.45f, 0.0f},  {3.2f, 0.95f, 10.5f}, {0.14f, 0.20f, 0.32f}, 0.7f);
        addBox(m, {0, 1.45f, 0.6f},  {2.1f, 1.15f, 3.6f},  {0.82f, 0.84f, 0.86f}, 0.7f);
        procBody_[(int)VehicleKind::PoliceBoat] = bank.add(std::move(m));
    }
    // 6. Articulated Wheel (unit radius=1.0, width=0.44, centered at (0,0,0), scaled by wheel.radius!)
    {
        SmoothMesh m; m.name = "proc_wheel";
        addCylinderX(m, 1.0f, 0.56f, 16, {0.06f, 0.06f, 0.07f}, {0.32f, 0.34f, 0.30f});
        procWheel_ = bank.add(std::move(m));
    }
    // 7. BM-21 Rotating Azimuth Turntable Base (centered at turretPivot)
    {
        SmoothMesh m; m.name = "proc_bm21_turret";
        addBox(m, {0, 0.15f, 0.0f}, {1.65f, 0.32f, 1.85f}, {0.15f, 0.19f, 0.12f}, 0.4f);
        addBox(m, {-0.75f, 0.55f, 0.45f}, {0.22f, 0.75f, 0.32f}, {0.14f, 0.18f, 0.11f}, 0.4f);
        addBox(m, { 0.75f, 0.55f, 0.45f}, {0.22f, 0.75f, 0.32f}, {0.14f, 0.18f, 0.11f}, 0.4f);
        procTurretBase_ = bank.add(std::move(m));
    }
    // 8. BM-21 40-Tube Elevating Rocket Launcher Pack (4 rows x 10 cols open steel frame, forward = -Z)
    {
        SmoothMesh m; m.name = "proc_bm21_pod";
        // Outer steel shroud + vertical dividers so individual loaded rockets stand out clearly
        addBox(m, {0, -0.44f, 0}, {1.92f, 0.08f, 3.20f}, {0.15f, 0.19f, 0.12f}, 0.45f);
        addBox(m, {0,  0.44f, 0}, {1.92f, 0.08f, 3.20f}, {0.15f, 0.19f, 0.12f}, 0.45f);
        addBox(m, {-0.96f, 0, 0}, {0.08f, 0.88f, 3.20f}, {0.15f, 0.19f, 0.12f}, 0.45f);
        addBox(m, { 0.96f, 0, 0}, {0.08f, 0.88f, 3.20f}, {0.15f, 0.19f, 0.12f}, 0.45f);
        // Horizontal shelves separating the 4 rows of 10 tubes
        for (int r = 1; r < 4; ++r) {
            float ry = -0.40f + r * 0.20f;
            addBox(m, {0, ry, 0}, {1.88f, 0.03f, 3.15f}, {0.12f, 0.15f, 0.10f}, 0.4f);
        }
        procLauncherPod_ = bank.add(std::move(m));
    }
    // 9. Rear Stabilizer Jack
    {
        SmoothMesh m; m.name = "proc_jack";
        addBox(m, {0, -0.45f, 0}, {0.18f, 0.90f, 0.18f}, {0.18f, 0.19f, 0.17f}, 0.4f);
        addBox(m, {0, -0.92f, 0}, {0.42f, 0.08f, 0.42f}, {0.12f, 0.12f, 0.12f}, 0.3f);
        procJack_ = bank.add(std::move(m));
    }
    // 10. 122mm 9M22U Rocket (length 2.87m, nose at -Z, bright warhead cap so loaded vs empty tubes are unmistakable!)
    {
        SmoothMesh m; m.name = "proc_grad_rocket";
        addBox(m, {0, 0,  0.15f}, {0.125f, 0.125f, 2.35f}, {0.24f, 0.30f, 0.18f}, 0.45f); // Olive body
        addBox(m, {0, 0, -1.20f}, {0.105f, 0.105f, 0.45f}, {0.82f, 0.72f, 0.24f}, 0.65f); // Brass/gold warhead nose (-Z)
        addBox(m, {0, 0,  1.32f}, {0.22f,  0.03f,  0.22f}, {0.14f, 0.14f, 0.15f}, 0.4f);  // Stabilizer fins
        addBox(m, {0, 0,  1.32f}, {0.03f,  0.22f,  0.22f}, {0.14f, 0.14f, 0.15f}, 0.4f);
        procRocket_ = bank.add(std::move(m));
    }
    // 11. ICBM & Launch Pad
    {
        SmoothMesh m; m.name = "proc_icbm";
        addBox(m, {0,  8.5f, 0}, {1.65f, 17.0f, 1.65f}, {0.88f, 0.89f, 0.90f}, 0.65f);
        addBox(m, {0, 17.8f, 0}, {1.15f,  2.6f, 1.15f}, {0.14f, 0.14f, 0.16f}, 0.5f);
        procIcbm_ = bank.add(std::move(m));
    }
    {
        SmoothMesh m; m.name = "proc_icbm_pad";
        addBox(m, {0, 0.4f, 0}, {16.0f, 0.8f, 16.0f}, {0.42f, 0.43f, 0.44f}, 0.15f);
        addBox(m, {0, 1.0f, 0}, { 6.0f, 0.4f,  6.0f}, {0.24f, 0.24f, 0.26f}, 0.25f);
        procPad_ = bank.add(std::move(m));
    }
    // Load multi-resolution voxel SMESH001 overrides if present in data/vehicles/
    hasVoxelSmesh_[(int)VehicleKind::Humvee] = loadVehicleVoxelSmesh(
        "data/vehicles/humvee.smesh", "vox_humvee", bank,
        procBody_[(int)VehicleKind::Humvee], &procBodyGlass_[(int)VehicleKind::Humvee]);
    hasVoxelSmesh_[(int)VehicleKind::BM21Grad] = loadVehicleVoxelSmesh(
        "data/vehicles/bm21_chassis.smesh", "vox_bm21_chassis", bank,
        procBody_[(int)VehicleKind::BM21Grad], &procBodyGlass_[(int)VehicleKind::BM21Grad]);
    loadVehicleVoxelSmesh("data/vehicles/bm21_turret.smesh", "vox_bm21_turret", bank, procTurretBase_);
    loadVehicleVoxelSmesh("data/vehicles/bm21_pod.smesh",    "vox_bm21_pod",    bank, procLauncherPod_);
    hasVoxelSmesh_[(int)VehicleKind::Yukon] = loadVehicleVoxelSmesh(
        "data/vehicles/yukon.smesh", "vox_yukon", bank,
        procBody_[(int)VehicleKind::Yukon], &procBodyGlass_[(int)VehicleKind::Yukon]);
    hasVoxelSmesh_[(int)VehicleKind::Savana] = loadVehicleVoxelSmesh(
        "data/vehicles/savana.smesh", "vox_savana", bank,
        procBody_[(int)VehicleKind::Savana], &procBodyGlass_[(int)VehicleKind::Savana]);
    hasVoxelSmesh_[(int)VehicleKind::PoliceBoat] = loadVehicleVoxelSmesh(
        "data/vehicles/boat_police.smesh", "vox_boat_police", bank,
        procBody_[(int)VehicleKind::PoliceBoat], &procBodyGlass_[(int)VehicleKind::PoliceBoat]);
    loadVehicleVoxelSmesh("data/vehicles/wheel_mil.smesh",   "vox_wheel_mil",   bank, procWheel_);
    loadVehicleVoxelSmesh("data/vehicles/wheel_civ.smesh",   "vox_wheel_civ",   bank, procWheelCiv_);
    hasVoxelRocket_ = loadVehicleVoxelSmesh("data/vehicles/rocket_122.smesh", "vox_rocket_122", bank, procRocket_);
    hasVoxelIcbm_   = loadVehicleVoxelSmesh("data/vehicles/icbm.smesh",       "vox_icbm",       bank, procIcbm_);
}

float VehicleSystem::sampleGround(Simulation* sim, float x, float z, float refY, bool& isWater) const {
    if (!sim) { isWater = false; return 0.0f; }
    float ty = sim->terrain().height(x, z);
    float sea = sim->data().terrain.seaLevel;
    isWater = (ty < sea - 0.15f);
    if (isWater) return sea;
    VoxelHit vh = sim->voxels().raycast(Vec3(x, refY, z), Vec3(0, -1, 0), std::min(30.0f, std::max(2.0f, refY - ty + 1.0f)));
    if (vh.hit && vh.point().y > ty) return vh.point().y;
    return ty;
}

void VehicleSystem::shutdown(Simulation* sim) {
    if (!sim) return;
    auto& bi = sim->physics().bi();
    for (auto& v : vehicles_) {
        if (!v.bodyId.IsInvalid()) {
            if (bi.IsAdded(v.bodyId)) {
                bi.RemoveBody(v.bodyId);
                bi.DestroyBody(v.bodyId);
            }
            v.bodyId = JPH::BodyID();
        }
    }
    vehicles_.clear();
    if (!icbm_.bodyId.IsInvalid()) {
        if (bi.IsAdded(icbm_.bodyId)) {
            bi.RemoveBody(icbm_.bodyId);
            bi.DestroyBody(icbm_.bodyId);
        }
        icbm_.bodyId = JPH::BodyID();
    }
    icbmActive_ = false;
}

static JPH::BodyID makeKinematicBox(Simulation* sim, const Vec3& halfExt, const Vec3& pos, float yaw, uint64_t ud) {
    if (!sim) return JPH::BodyID();
    auto shape = new JPH::BoxShape(JPH::Vec3(halfExt.x, halfExt.y, halfExt.z));
    JPH::Quat q = JPH::Quat::sRotation(JPH::Vec3(0, 1, 0), yaw);
    JPH::BodyCreationSettings bcs(shape, JPH::RVec3(pos.x, pos.y + halfExt.y, pos.z), q,
                                  JPH::EMotionType::Kinematic, Layers::MOVING);
    bcs.mUserData = ud;
    return sim->physics().bi().CreateAndAddBody(bcs, JPH::EActivation::Activate);
}

void VehicleSystem::init(MeshBank& bank, const ModelPak& pak, Simulation* sim, const Vec3& airbaseOrigin, bool spawnIcbm, const Vec3* icbmPosOverride, bool skipDefaultVehicles) {
    shutdown(sim);
    (void)pak;
    vehicles_.clear();
    gradRockets_.clear();
    activeIdx_ = -1;
    lastPreview_ = TrajectoryPreview{};
    buildProceduralMeshes(bank);
    bm21HasExact_ = false;
    if (const CookedAsset* bm = pak.find("veh_bm21"); bm && bm->hasArticulated && bm->hasExactTubes) {
        bm21HasExact_ = true;
        bm21TurretPivot_ = bm->turretPivot;
        bm21PodPivot_ = bm->podPivot;
        bm21RestPitch_ = bm->restPitchRad;
        for (int i = 0; i < 40; ++i) {
            bm21TubeFront_[i] = bm->tubeFront[i];
            bm21TubeRear_[i]  = bm->tubeRear[i];
            bm21TubeDir_[i]   = bm->tubeDir[i];
        }
    }

    auto spawnVeh = [&](VehicleKind k, const Vec3& p, float yaw) {
        Vehicle v;
        v.kind = k;
        bool wat = false;
        float gy = sampleGround(sim, p.x, p.z, p.y + 6.0f, wat);
        v.pos = Vec3(p.x, gy, p.z);
        v.homePos = v.pos;
        v.yaw = yaw;
        v.turretYaw = yaw;
        v.targetYaw = yaw;
        v.turretPitch = 0.26f;
        v.targetPitch = 0.26f;
        v.wheelRadius = (k == VehicleKind::BM21Grad) ? 0.62f : (k == VehicleKind::Humvee ? 0.52f : 0.45f);
        v.maxHp = (k == VehicleKind::BM21Grad) ? 180.0f : (k == VehicleKind::Humvee ? 150.0f : 100.0f);
        v.hp = v.maxHp;
        v.rocketsLeft = 40;
        for (int t = 0; t < 40; ++t) { v.tubeState[t] = 1; v.tubeLaunchT[t] = 0.0f; }
        Vec3 half = (k == VehicleKind::BM21Grad) ? Vec3(1.25f, 1.45f, 3.85f)
                  : (k == VehicleKind::Humvee)   ? Vec3(1.15f, 1.05f, 2.35f)
                                                 : Vec3(1.05f, 1.00f, 2.60f);
        v.bodyId = makeKinematicBox(sim, half, v.pos, v.yaw, makeUserData(BodyTag::Vehicle, vehicles_.size()));
        vehicles_.push_back(v);
    };

    Vec3 humPos = airbaseOrigin + Vec3(14.0f, 0, -10.0f);
    if (sim) {
        if (const auto* hp = sim->data().findPoi("humvee_spawn")) humPos = Vec3(hp->x, hp->y, hp->z);
    }
    if (!skipDefaultVehicles) {
        spawnVeh(VehicleKind::Humvee, humPos, 0.0f);
        spawnVeh(VehicleKind::BM21Grad, humPos + Vec3(10.0f, 0, 8.0f), 0.0f);
        spawnVeh(VehicleKind::Yukon, humPos + Vec3(-12.0f, 0, 6.0f), 0.2f);
        spawnVeh(VehicleKind::Savana, humPos + Vec3(-20.0f, 0, 10.0f), -0.3f);
    }

    // Boats/yachts removed from custom vehicle pool (world uses built-in default boats).

    icbmActive_ = (spawnIcbm && icbmPosOverride != nullptr);
    icbm_.phase = 0;
    icbm_.hasTarget = false;
    icbm_.curSpeedMs = 0.0f;
    if (!icbmActive_) {
        icbm_.status = "DISABLED BY MAP";
        return;
    }
    Vec3 padPos = *icbmPosOverride;
    bool wat = false;
    padPos.y = sampleGround(sim, padPos.x, padPos.z, padPos.y + 10.0f, wat);
    icbm_.padPos = padPos;
    icbm_.pos = padPos + Vec3(0, 1.25f, 0);
    icbm_.phase = 0;
    icbm_.hasTarget = false;
    icbm_.status = "READY ON PAD";
    icbm_.curSpeedMs = 0.0f;

    // Stamp 100% REAL, COLLIDABLE, DESTRUCTIBLE 25cm VOXEL ICBM Launch Complex directly into VoxelWorld!
    if (sim) {
        auto& V = sim->voxels();
        V.loadAround(padPos, 28.0f);
        const auto& pal = sim->data().palette;
        auto pickPal = [&](uint8_t mat, uint8_t tr, uint8_t tg, uint8_t tb) -> uint8_t {
            uint8_t best = 1;
            int bestScore = 1e9;
            for (size_t i = 1; i < pal.size(); ++i) {
                if (pal[i].material != mat) continue;
                int dr = (int)pal[i].r - (int)tr;
                int dg = (int)pal[i].g - (int)tg;
                int db = (int)pal[i].b - (int)tb;
                int sc = dr * dr + dg * dg + db * db;
                if (sc < bestScore) { bestScore = sc; best = (uint8_t)i; }
            }
            if (bestScore < 1e8) return best;
            for (size_t i = 1; i < pal.size(); ++i) {
                if (pal[i].material == world::MAT_AIR || pal[i].material == world::MAT_WATER_DECOR ||
                    pal[i].material == world::MAT_GLASS || pal[i].material == world::MAT_FOLIAGE) continue;
                int dr = (int)pal[i].r - (int)tr;
                int dg = (int)pal[i].g - (int)tg;
                int db = (int)pal[i].b - (int)tb;
                int sc = dr * dr + dg * dg + db * db;
                if (sc < bestScore) { bestScore = sc; best = (uint8_t)i; }
            }
            return best;
        };
        const uint8_t pConc   = pickPal(world::MAT_CONCRETE, 128, 130, 132);
        const uint8_t pDark   = pickPal(world::MAT_CONCRETE, 68, 72, 76);
        const uint8_t pSteel  = pickPal(world::MAT_STEEL, 48, 52, 58);
        const uint8_t pGrate  = pickPal(world::MAT_STEEL, 30, 32, 36);
        const uint8_t pYellow = pickPal(world::MAT_CONCRETE, 228, 184, 34);
        const uint8_t pRed    = pickPal(world::MAT_CONCRETE, 198, 46, 38);
        const uint8_t pLight  = pickPal(world::MAT_LIGHT, 255, 190, 90);

        const float vs = world::gVoxelSize;
        const float invVs = 1.0f / vs;
        auto stamp = [&](float x0, float y0, float z0, float x1, float y1, float z1, uint8_t m) {
            int ix0 = (int)std::floor((padPos.x + x0) * invVs), ix1 = (int)std::ceil((padPos.x + x1) * invVs);
            int iy0 = (int)std::floor((padPos.y + y0) * invVs), iy1 = (int)std::ceil((padPos.y + y1) * invVs);
            int iz0 = (int)std::floor((padPos.z + z0) * invVs), iz1 = (int)std::ceil((padPos.z + z1) * invVs);
            for (int iz = iz0; iz < iz1; ++iz)
                for (int ix = ix0; ix < ix1; ++ix)
                    for (int iy = iy0; iy < iy1; ++iy)
                        V.set(ix, iy, iz, m);
        };

        // 1. Reinforced 18m x 18m concrete launch apron (anchored 0.75m underground, rising +1.0m)
        stamp(-9.0f, -0.75f, -9.0f,  9.0f, 1.0f,  9.0f, pConc);
        // 2. Deep recessed scorched flame trench running along Z underneath missile nozzles
        stamp(-2.0f,  0.00f, -8.5f,  2.0f, 1.05f, 8.5f, world::MAT_AIR);
        stamp(-2.0f, -0.75f, -8.5f,  2.0f, 0.25f, 8.5f, pGrate);
        // 3. Raised steel launch collar ring framing the missile base
        stamp(-2.75f, 0.95f, -2.75f, 2.75f, 1.45f, 2.75f, pSteel);
        stamp(-1.75f, 0.95f, -1.75f, 1.75f, 1.50f, 1.75f, world::MAT_AIR);
        // 4. Hazard yellow/black caution stripe border around the concrete deck
        stamp(-8.75f, 0.95f, -8.75f,  8.75f, 1.05f, -8.0f, pYellow);
        stamp(-8.75f, 0.95f,  8.0f,   8.75f, 1.05f,  8.75f, pYellow);
        stamp(-8.75f, 0.95f, -8.0f,  -8.0f,  1.05f,  8.0f, pYellow);
        stamp( 8.0f,  0.95f, -8.0f,   8.75f, 1.05f,  8.0f, pYellow);
        // 5. Concrete blast deflector walls at pad edges
        stamp(-7.5f, 1.0f, -8.5f, -3.5f, 2.25f, -7.75f, pDark);
        stamp( 3.5f, 1.0f, -8.5f,  7.5f, 2.25f, -7.75f, pDark);
        stamp(-7.5f, 1.0f,  7.75f,-3.5f, 2.25f,  8.5f,  pDark);
        stamp( 3.5f, 1.0f,  7.75f, 7.5f, 2.25f,  8.5f,  pDark);
        // 6. 14m Steel Umbilical Service Gantry Tower next to the ICBM (+X side)
        const float tx0 = 4.25f, tx1 = 6.5f, tz0 = -1.25f, tz1 = 1.25f;
        stamp(tx0, 1.0f, tz0, tx0 + 0.5f, 14.5f, tz0 + 0.5f, pSteel);
        stamp(tx1 - 0.5f, 1.0f, tz0, tx1, 14.5f, tz0 + 0.5f, pSteel);
        stamp(tx0, 1.0f, tz1 - 0.5f, tx0 + 0.5f, 14.5f, tz1, pSteel);
        stamp(tx1 - 0.5f, 1.0f, tz1 - 0.5f, tx1, 14.5f, tz1, pSteel);
        // Maintenance platforms every 3.5m + retractable umbilical arms toward missile
        for (float py : {4.25f, 7.75f, 11.25f, 14.25f}) {
            stamp(tx0, py, tz0, tx1, py + 0.35f, tz1, pYellow);
            if (py < 13.0f) {
                stamp(1.35f, py + 0.1f, -0.35f, tx0, py + 0.45f, 0.35f, pRed);
            }
        }
        // Aviation red warning beacon on top of gantry tower
        stamp(tx0 + 0.75f, 14.6f, -0.25f, tx0 + 1.25f, 15.1f, 0.25f, pLight);
        // 7. Four concrete perimeter corner bollards
        for (float bx : {-8.25f, 8.0f}) {
            for (float bz : {-8.25f, 8.0f}) {
                stamp(bx, 1.0f, bz, bx + 0.5f, 2.0f, bz + 0.5f, pRed);
            }
        }
    }

    icbm_.bodyId = makeKinematicBox(sim, Vec3(1.1f, 9.0f, 1.1f), icbm_.pos, 0.0f, makeUserData(BodyTag::Vehicle, 9999));
}

void VehicleSystem::spawnConvoy(const Vec3& nearPos, int count, Simulation* sim) {
    for (int i = 0; i < count; ++i) {
        Vehicle v;
        v.kind = (i % 2 == 0) ? VehicleKind::Yukon : VehicleKind::Savana;
        Vec3 p = nearPos + Vec3((float)(i - count / 2) * 14.0f, 0, 12.0f);
        bool wat = false;
        p.y = sampleGround(sim, p.x, p.z, p.y + 10.0f, wat);
        v.pos = p;
        v.homePos = p;
        v.isHostileConvoy = true;
        v.isTraffic = true;
        v.wheelRadius = 0.45f;
        v.hp = v.maxHp = 110.0f;
        vehicles_.push_back(v);
    }
}

void VehicleSystem::syncTrafficCap(int qualityPreset, bool ambientTrafficEnabled, Simulation* sim, const Vec3& focus) {
    // Bug #9 fix: Ambient moving AI traffic is OFF by default!
    if (!ambientTrafficEnabled) {
        vehicles_.erase(std::remove_if(vehicles_.begin(), vehicles_.end(),
            [](const Vehicle& v) { return v.isTraffic && !v.isHostileConvoy && !v.occupied; }),
            vehicles_.end());
        if (activeIdx_ >= (int)vehicles_.size()) activeIdx_ = -1;
        return;
    }
    int cap = qualityPreset <= 0 ? 4 : (qualityPreset == 1 ? 8 : (qualityPreset == 2 ? 14 : 20));
    int curTraffic = 0;
    for (const auto& v : vehicles_) if (v.isTraffic && !v.isHostileConvoy && !v.wreck) ++curTraffic;
    while (curTraffic < cap) {
        Vehicle v;
        v.kind = (curTraffic % 2 == 0) ? VehicleKind::Yukon : VehicleKind::Savana;
        float ang = (float)curTraffic * 1.15f;
        float rad = 95.0f + (float)(curTraffic % 5) * 45.0f;
        Vec3 p(focus.x + std::cos(ang) * rad, focus.y + 4.0f, focus.z + std::sin(ang) * rad);
        bool wat = false;
        p.y = sampleGround(sim, p.x, p.z, p.y + 10.0f, wat);
        if (!wat) {
            v.pos = p;
            v.homePos = p;
            v.yaw = ang + 1.57f;
            v.wheelRadius = 0.45f;
            v.isTraffic = true;
            vehicles_.push_back(v);
        }
        ++curTraffic;
    }
}

int VehicleSystem::findNearestEnterable(const Vec3& p, float maxDist) const {
    int best = -1;
    float bestD = maxDist;
    for (int i = 0; i < (int)vehicles_.size(); ++i) {
        if (vehicles_[i].wreck || vehicles_[i].isHostileConvoy) continue;
        float d = length(vehicles_[i].pos - p);
        if (d < bestD) { bestD = d; best = i; }
    }
    return best;
}

bool VehicleSystem::enter(int idx) {
    if (idx < 0 || idx >= (int)vehicles_.size() || vehicles_[idx].wreck) return false;
    if (activeIdx_ >= 0 && activeIdx_ < (int)vehicles_.size()) vehicles_[activeIdx_].occupied = false;
    activeIdx_ = idx;
    vehicles_[idx].occupied = true;
    vehicles_[idx].isTraffic = false;
    return true;
}

bool VehicleSystem::exit(Vec3& outExitPos) {
    if (activeIdx_ < 0 || activeIdx_ >= (int)vehicles_.size()) return false;
    Vehicle& v = vehicles_[activeIdx_];
    v.occupied = false;
    Vec3 left(-std::cos(v.yaw), 0.0f, std::sin(v.yaw));
    outExitPos = v.pos + left * 2.8f + Vec3(0, 0.35f, 0);
    activeIdx_ = -1;
    return true;
}

Vehicle* VehicleSystem::findBm21() {
    if (Vehicle* a = activeVehicle(); a && a->kind == VehicleKind::BM21Grad) return a;
    for (auto& v : vehicles_) if (v.kind == VehicleKind::BM21Grad && !v.wreck) return &v;
    return nullptr;
}

bool VehicleSystem::launchIcbm() {
    if (!icbmActive_ || icbm_.phase != 0 || !icbm_.hasTarget) return false;
    icbm_.phase = 1;
    icbm_.countdown = 3.5f;
    icbm_.flightT = 0.0f;
    icbm_.status = "COUNTDOWN IGNITION";
    return true;
}

// Shared ballistic integrator: identical for BOTH live rockets AND PUBG-style trajectory preview!
void VehicleSystem::stepRocketBallistics(Vec3& p, Vec3& v, float life, float dt, const Vec3& wind) {
    // 1. Boost phase (solid-fuel rocket motor burn)
    if (life < kGradBoostTime) {
        float spd = length(v);
        Vec3 dir = (spd > 1e-4f) ? (v / spd) : Vec3(0, 1, 0);
        v += dir * (kGradBoostAccel * dt);
    }
    // 2. Gravity + quadratic aerodynamic drag + wind drift
    v.y -= 9.81f * dt;
    Vec3 rel = v - wind;
    float relSpd = length(rel);
    v -= rel * (kGradDrag * relSpd * dt);
    p += v * dt;
}

TrajectoryPreview VehicleSystem::simulateTrajectory(const Vec3& muzzle, const Vec3& dir, const Vec3& wind, Simulation* sim) {
    TrajectoryPreview tp;
    tp.valid = true;
    Vec3 p = muzzle;
    Vec3 v = normalize(dir) * kGradInitSpeed;
    float t = 0.0f;
    const float stepDt = 1.0f / 60.0f;
    tp.points.reserve(96);
    tp.points.push_back(p);

    for (int i = 0; i < 2700; ++i) {
        Vec3 prev = p;
        stepRocketBallistics(p, v, t, stepDt, wind);
        t += stepDt;
        if ((i % 12) == 0) tp.points.push_back(p);

        float gy = sim ? std::max(sim->terrain().height(p.x, p.z), sim->data().terrain.seaLevel) : 0.0f;
        if (p.y <= gy && t > 0.25f) {
            float frac = std::clamp((prev.y - gy) / std::max(1e-4f, prev.y - p.y), 0.0f, 1.0f);
            p = prev + (p - prev) * frac;
            p.y = gy;
            tp.points.push_back(p);
            break;
        }
    }
    tp.impactPos = p;
    tp.flightTimeS = t;
    tp.rangeM = std::hypot(p.x - muzzle.x, p.z - muzzle.z);
    tp.dispersionM = std::max(6.0f, tp.rangeM * kGradDispersionRad);
    tp.inRange = (tp.rangeM >= kGradMinRange && tp.rangeM <= kGradMaxRange);
    return tp;
}

bool VehicleSystem::solveBallisticAim(const Vec3& origin, const Vec3& target, const Vec3& wind, Simulation* sim,
                                      float& outYaw, float& outPitch, float& outFlightTime, float& outRange) {
    Vec3 d = target - origin;
    outRange = std::hypot(d.x, d.z);
    outYaw = std::atan2(-d.x, -d.z); // forward = (-sin(yaw), 0, -cos(yaw))
    if (outRange < kGradMinRange || outRange > kGradMaxRange) {
        outPitch = (outRange < kGradMinRange) ? 0.05f : 0.78f;
        outFlightTime = outRange / 140.0f;
        return false;
    }
    // Search low-angle ballistic branch (0.04 .. 0.78 rad) using the EXACT rocket integrator!
    float bestPitch = 0.25f, bestErr = 1e9f, bestTime = 10.0f;
    Vec3 muzzle = origin + Vec3(0, 2.7f, 0);
    for (int i = 0; i <= 24; ++i) {
        float pitch = 0.04f + (0.74f * i) / 24.0f;
        float sy = std::sin(outYaw), cy = std::cos(outYaw);
        float sp = std::sin(pitch), cp = std::cos(pitch);
        Vec3 dir(-sy * cp, sp, -cy * cp);
        TrajectoryPreview tp = simulateTrajectory(muzzle, dir, wind, sim);
        float err = std::fabs(tp.rangeM - outRange);
        if (err < bestErr) { bestErr = err; bestPitch = pitch; bestTime = tp.flightTimeS; }
    }
    // Refine around bestPitch with 6 steps of golden/local refinement
    float lo = std::max(0.03f, bestPitch - 0.035f);
    float hi = std::min(0.82f, bestPitch + 0.035f);
    for (int it = 0; it < 7; ++it) {
        float mid = 0.5f * (lo + hi);
        float sy = std::sin(outYaw), cy = std::cos(outYaw);
        float sp = std::sin(mid), cp = std::cos(mid);
        Vec3 dir(-sy * cp, sp, -cy * cp);
        TrajectoryPreview tp = simulateTrajectory(muzzle, dir, wind, sim);
        bestPitch = mid;
        bestTime = tp.flightTimeS;
        if (tp.rangeM < outRange) lo = mid; else hi = mid;
    }
    outPitch = bestPitch;
    outFlightTime = bestTime;
    return true;
}

bool VehicleSystem::setBm21MapTarget(const Vec3& target, const Vec3& wind, Simulation* sim, bool startSalvo) {
    Vehicle* bm = findBm21();
    if (!bm) return false;
    float yaw = 0, pitch = 0, ft = 0, rng = 0;
    bool ok = solveBallisticAim(bm->pos, target, wind, sim, yaw, pitch, ft, rng);
    bm->hasMapLock = true;
    bm->mapLockPos = target;
    bm->targetYaw = yaw;
    bm->targetPitch = pitch;
    if (ok && startSalvo && bm->reloadTimer <= 0.0f && bm->rocketsLeft > 0) {
        bm->salvoActive = true;
        bm->burstRemaining = (bm->fireMode == GradFireMode::Single) ? 1 :
                             (bm->fireMode == GradFireMode::ShortBurst ? 6 : bm->rocketsLeft);
        bm->salvoTimer = 0.0f;
    }
    return ok;
}

Vec3 VehicleSystem::gradTubeMuzzleWorld(const Vehicle& v, int tubeIdx, Vec3& outBreech, Vec3& outDir) const {
    if (bm21HasExact_ && tubeIdx >= 0 && tubeIdx < 40) {
        float rockPitch = v.recoilRock * 0.032f;
        Mat4 mTruck = matTranslate(v.pos + Vec3(0, v.suspOffset, 0)) * matRotY(v.yaw) * matRotX(rockPitch);
        float relYaw = v.turretYaw - v.yaw;
        Mat4 mTurret = mTruck * matTranslate(bm21TurretPivot_) * matRotY(relYaw);
        float deltaPitch = v.turretPitch - bm21RestPitch_;
        Mat4 mPod = mTurret * matTranslate(bm21PodPivot_ - bm21TurretPivot_) * matRotX(deltaPitch);
        Vec3 muzzle = mPod.point(bm21TubeFront_[tubeIdx]);
        outBreech = mPod.point(bm21TubeRear_[tubeIdx]);
        outDir = normalize(muzzle - outBreech);
        return muzzle;
    }
    int row = tubeIdx / 10;
    int col = tubeIdx % 10;
    float ty = -0.30f + row * 0.20f;
    float tx = -0.81f + col * 0.18f;
    float sy = std::sin(v.yaw), cy = std::cos(v.yaw);
    // Turret sits on rear bed (+Z local = behind cab since front is -Z)
    Vec3 locPivot(0.0f, 2.55f, 1.85f);
    Vec3 pivot = v.pos + Vec3(cy * locPivot.x + sy * locPivot.z, locPivot.y + v.suspOffset, -sy * locPivot.x + cy * locPivot.z);
    float psy = std::sin(v.turretYaw), pcy = std::cos(v.turretYaw);
    float psp = std::sin(v.turretPitch), pcp = std::cos(v.turretPitch);
    Vec3 podFwd(-psy * pcp, psp, -pcy * pcp);
    Vec3 podRight(pcy, 0.0f, -psy);
    Vec3 podUp = cross(podRight, podFwd);
    outDir = normalize(podFwd);
    Vec3 tubeCenter = pivot + podRight * tx + podUp * ty;
    outBreech = tubeCenter - podFwd * 1.75f;
    return tubeCenter + podFwd * 1.70f;
}

void VehicleSystem::fireOneGradTube(Vehicle& v, Particles* particles, const LaunchSfxFn& onLaunchSfx) {
    if (v.rocketsLeft <= 0) { v.salvoActive = false; v.burstRemaining = 0; return; }
    int tubeIdx = -1;
    for (int k = 0; k < 40; ++k) {
        int cand = (v.nextTube + k) % 40;
        if (v.tubeState[cand] == 1) { tubeIdx = cand; break; }
    }
    if (tubeIdx < 0) { v.rocketsLeft = 0; v.salvoActive = false; return; }
    v.nextTube = (tubeIdx + 1) % 40;
    v.rocketsLeft--;
    v.tubeState[tubeIdx] = 2; // Launching out of tube (140 ms rail acceleration!)
    v.tubeLaunchT[tubeIdx] = 0.0f;
    v.recoilRock = 1.0f;

    Vec3 breech, dir;
    Vec3 muzzle = gradTubeMuzzleWorld(v, tubeIdx, breech, dir);
    v.flashTimer = 0.16f;
    v.flashPos = breech;
    if (onLaunchSfx) onLaunchSfx(breech);

    // Literal ArchGame_Ultra.cpp BM-21 launch VFX: huge rear backblast fire plume,
    // billowing smoke jet, ground dust shockwave behind truck, and muzzle ignition puff!
    if (particles) {
        particles->gradBackblast(breech, muzzle, dir);
    }
}

void VehicleSystem::updateLaunchingTubes(Vehicle& v, float dt, Particles* particles) {
    for (int i = 0; i < 40; ++i) {
        if (v.tubeState[i] != 2) continue;
        v.tubeLaunchT[i] += dt;
        Vec3 breech, dir;
        Vec3 muzzle = gradTubeMuzzleWorld(v, i, breech, dir);
        if (particles && frand() < 0.7f) {
            particles->sparks(breech - dir * 0.3f, -dir, 4, 22.0f);
        }
        if (v.tubeLaunchT[i] >= kGradRailTime) {
            v.tubeState[i] = 0; // Tube is now visibly EMPTY!
            v.tubeLaunchT[i] = 0.0f;
            Vec3 right = normalize(cross(dir, Vec3(0, 1, 0)));
            Vec3 up = cross(right, dir);
            float dispX = (frand() - 0.5f) * 2.0f * kGradDispersionRad;
            float dispY = (frand() - 0.5f) * 2.0f * kGradDispersionRad;
            Vec3 fireDir = normalize(dir + right * dispX + up * dispY);
            GradRocket r;
            r.p = muzzle + dir * 1.45f;
            r.v = fireDir * kGradInitSpeed;
            r.life = 0.0f;
            r.spin = 0.0f;
            gradRockets_.push_back(r);
            if (particles) particles->sparks(muzzle, dir, 6, 12.0f);
        }
    }
}

void VehicleSystem::step(float dt, const VehicleInput& in, Simulation* sim, SandField* sand, Particles* particles,
                         const Vec3& wind, float powerMult, float reloadSec,
                         const ExplodeFn& onExplode, const ConvoyKillFn& onConvoyKill,
                         const IcbmHitFn& onIcbmHit, const LaunchSfxFn& onLaunchSfx) {
    // 1. Vehicles
    for (int i = 0; i < (int)vehicles_.size(); ++i) {
        Vehicle& v = vehicles_[i];
        if (v.wreck) continue;
        v.recoilRock = std::max(0.0f, v.recoilRock - dt * 5.0f);
        v.flashTimer = std::max(0.0f, v.flashTimer - dt);

        // Teardown-realistic vehicle speeds & tire grip/friction
        float topSpd = (v.kind == VehicleKind::Humvee ? 20.0f : (v.kind == VehicleKind::BM21Grad ? 15.0f : 22.0f)) * powerMult;
        if (i == activeIdx_) {
            if (in.turbo) topSpd *= 1.15f;
            float baseAcc = (v.kind == VehicleKind::BM21Grad ? 7.5f : 11.5f) * powerMult;
            if (in.handbrake) {
                v.speed *= std::exp(-8.5f * dt);
            } else if (in.throttle * v.speed < -0.15f) {
                // Active tire braking when reversing against current velocity
                v.speed += in.throttle * 26.0f * dt;
            } else {
                v.speed += in.throttle * baseAcc * dt;
            }
            if (std::fabs(in.throttle) < 0.05f) {
                // Real tire rolling resistance + drivetrain drag
                v.speed *= std::exp(-2.8f * dt);
                if (std::fabs(v.speed) < 0.08f) v.speed = 0.0f;
            }
            v.speed = std::clamp(v.speed, -8.5f, topSpd);

            // Bug #2 fix: Left steer (in.steer < 0) -> positive rotY steerAngle (+left) -> +yaw when moving forward!
            float tgtSteer = -in.steer * 0.46f;
            v.steer += (tgtSteer - v.steer) * std::min(1.0f, dt * 9.0f);
            if (std::fabs(v.speed) > 0.20f) {
                float sgn = v.speed >= 0.0f ? 1.0f : -1.0f;
                v.yaw += v.steer * sgn * std::min(1.0f, std::fabs(v.speed) / 6.0f) * 2.2f * dt;
            }

            if (v.kind == VehicleKind::BM21Grad) {
                if (in.cycleFireMode) {
                    v.fireMode = (GradFireMode)(((int)v.fireMode + 1) % (int)GradFireMode::Count);
                }
                if (std::fabs(in.manualYawDelta) > 1e-4f || std::fabs(in.manualPitchDelta) > 1e-4f) {
                    v.hasMapLock = false;
                    v.targetYaw += in.manualYawDelta;
                    v.targetPitch = std::clamp(v.targetPitch + in.manualPitchDelta, 0.02f, 0.96f);
                } else if (!v.hasMapLock) {
                    v.targetYaw = in.aimYaw;
                    v.targetPitch = std::clamp(in.aimPitch, 0.02f, 0.96f);
                }
                if (in.reload && v.reloadTimer <= 0.0f && v.rocketsLeft < 40) {
                    v.reloadTotal = std::clamp(reloadSec, 2.0f, 30.0f);
                    v.reloadTimer = v.reloadTotal;
                    v.salvoActive = false;
                    v.burstRemaining = 0;
                }
                // LMB (rising edge) or Space STOPS an active salvo immediately (matching ArchGame_Ultra.cpp!)
                if (v.salvoActive && (in.stopSalvo || in.firePressed)) {
                    v.salvoActive = false;
                    v.burstRemaining = 0;
                } else if ((in.firePressed || in.fire) && v.reloadTimer <= 0.0f && v.rocketsLeft > 0 && !v.salvoActive) {
                    v.salvoActive = true;
                    v.burstRemaining = (v.fireMode == GradFireMode::Single) ? 1 :
                                       (v.fireMode == GradFireMode::ShortBurst ? std::min(6, v.rocketsLeft) : v.rocketsLeft);
                    v.salvoTimer = 0.0f;
                }
            }
        } else if (v.isTraffic) {
            v.speed = v.isHostileConvoy ? 9.5f : 11.0f;
            if (length(v.pos - v.homePos) > 160.0f) v.yaw += 0.7f * dt;
        } else {
            v.speed *= std::exp(-3.0f * dt);
        }

        // BM-21 hydraulic turret slew, stabilizer jacks, progressive reload & ripple salvo
        if (v.kind == VehicleKind::BM21Grad) {
            float dy = v.targetYaw - v.turretYaw;
            while (dy >  kPi) dy -= 2.0f * kPi;
            while (dy < -kPi) dy += 2.0f * kPi;
            v.turretYaw   += dy * std::min(1.0f, dt * 4.5f);
            v.turretPitch += (std::clamp(v.targetPitch, 0.02f, 0.96f) - v.turretPitch) * std::min(1.0f, dt * 4.0f);

            // Lower rear stabilizer jacks when stationary or firing
            float tgtJack = (std::fabs(v.speed) < 0.5f && (v.occupied || v.salvoActive)) ? 1.0f : 0.0f;
            v.jackDeploy += (tgtJack - v.jackDeploy) * std::min(1.0f, dt * 3.5f);

            // Progressive reload: tubes visibly refill one-by-one!
            if (v.reloadTimer > 0.0f) {
                v.reloadTimer = std::max(0.0f, v.reloadTimer - dt);
                float frac = 1.0f - (v.reloadTimer / std::max(0.1f, v.reloadTotal));
                int targetLoaded = std::clamp((int)std::floor(frac * 40.0f), 0, 40);
                int loadedCount = 0;
                for (int t = 0; t < 40; ++t) if (v.tubeState[t] == 1) ++loadedCount;
                for (int t = 0; t < 40 && loadedCount < targetLoaded; ++t) {
                    if (v.tubeState[t] == 0) { v.tubeState[t] = 1; ++loadedCount; }
                }
                v.rocketsLeft = loadedCount;
                if (v.reloadTimer <= 0.0f) {
                    for (int t = 0; t < 40; ++t) v.tubeState[t] = 1;
                    v.rocketsLeft = 40;
                    v.nextTube = 0;
                }
            }

            // Realistic 0.50 s ripple salvo (~20 s for 40 rockets)
            if (v.salvoActive && v.rocketsLeft > 0 && v.burstRemaining > 0) {
                v.salvoTimer -= dt;
                if (v.salvoTimer <= 0.0f) {
                    v.salvoTimer = kGradRippleInterval;
                    fireOneGradTube(v, particles, onLaunchSfx);
                    v.burstRemaining--;
                    if (v.burstRemaining <= 0 || v.rocketsLeft <= 0) v.salvoActive = false;
                }
            }
            updateLaunchingTubes(v, dt, particles);

            // Update live PUBG-style ballistic trajectory preview when player is in BM-21
            if (i == activeIdx_) {
                Vec3 breech, dir;
                Vec3 muzzle = gradTubeMuzzleWorld(v, v.nextTube % 40, breech, dir);
                lastPreview_ = simulateTrajectory(muzzle, dir, wind, sim);
            }
        }

        // Bug #2 fix: Forward is -Z = (-sin(yaw), 0, -cos(yaw))!
        Vec3 fwd(-std::sin(v.yaw), 0.0f, -std::cos(v.yaw));
        Vec3 nextP = v.pos + fwd * (v.speed * dt);
        bool wat = false;
        float gy = sampleGround(sim, nextP.x, nextP.z, v.pos.y + 3.0f, wat);
        bool isBoat = (v.kind == VehicleKind::PoliceBoat);

        if ((isBoat && wat) || (!isBoat && !wat)) {
            float vehMassKg = (v.kind == VehicleKind::BM21Grad) ? 13500.0f
                            : (v.kind == VehicleKind::Humvee)   ? 3500.0f
                            : (v.kind == VehicleKind::Yukon)    ? 2600.0f : 2800.0f;
            if (sim && !isBoat) {
                // Feed vehicle weight as live load onto any slab/bridge beneath it
                if (std::fabs(v.speed) < 3.0f) {
                    sim->destruction().structural().addLiveLoad(v.pos, 2.2f, vehMassKg);
                }
                // Full bumper collision at ALL speeds against BOTH intact voxel buildings AND collapsed VoxelBody rubble
                if (std::fabs(v.speed) > 0.15f) {
                    Vec3 dir = v.speed >= 0.0f ? fwd : -fwd;
                    Vec3 right(std::cos(v.yaw), 0.0f, -std::sin(v.yaw));
                    float halfLen = (v.kind == VehicleKind::BM21Grad) ? 3.95f : (v.kind == VehicleKind::Humvee ? 2.45f : 2.65f);
                    float halfW = (v.kind == VehicleKind::BM21Grad) ? 1.10f : 0.92f;
                    float probeDist = halfLen + std::fabs(v.speed) * dt + 0.30f;

                    bool hitStatic = false;
                    Vec3 staticPt;
                    bool hitBody = false;
                    Vec3 bodyPt;
                    uint64_t bodyUd = 0;

                    for (float lat : {-halfW * 0.8f, 0.0f, halfW * 0.8f}) {
                        Vec3 ro = v.pos + Vec3(0, 0.90f, 0) + right * lat;
                        VoxelHit vh = sim->voxels().raycast(ro, dir, probeDist);
                        if (vh.hit && !hitStatic) {
                            hitStatic = true;
                            staticPt = vh.point();
                        }
                        Physics::RayHit ph = sim->physics().castRayNoChunks(ro, dir, probeDist);
                        if (ph.hit && !hitBody) {
                            BodyTag tag = tagOf(ph.userData);
                            if (tag == BodyTag::VoxelBody || tag == BodyTag::StaticProp || tag == BodyTag::Furniture) {
                                hitBody = true;
                                bodyPt = ph.point;
                                bodyUd = ph.userData;
                            }
                        }
                    }

                    if (hitStatic || hitBody) {
                        float spd = std::fabs(v.speed);
                        Vec3 hitP = hitStatic ? staticPt : bodyPt;
                        if (spd > 5.5f) {
                            float ke = 0.5f * vehMassKg * spd * spd;
                            float ke3 = std::cbrt(std::max(1.0f, ke));
                            float ramRad = std::clamp(0.014f * ke3, 0.55f, 2.6f);
                            float ramPow = std::clamp(0.55f + ke3 / 135.0f, 0.55f, 2.1f);
                            if (hitStatic) {
                                sim->destruction().carve(hitP, ramRad, ramPow, true);
                            } else if (VoxelBody* vb = sim->destruction().bodyFromUserData(bodyUd)) {
                                sim->physics().bi().AddImpulse(vb->body, toJ(dir * (vehMassKg * spd * 0.35f)), toJR(hitP));
                                sim->destruction().damageBody(vb->id, hitP, ramRad, ramPow);
                            }
                            if (ke > 250000.0f && onExplode) onExplode(hitP, std::min(2.2f, ramRad), 0.9f);
                            if (particles) particles->sparks(hitP, -dir, 10, 5.5f);
                            v.hp -= spd * 1.1f;
                            v.speed *= -0.25f;
                            nextP = v.pos;
                        } else {
                            // Low-speed solid stop against walls or collapsed rubble (shove light rubble slightly)
                            if (hitBody) {
                                if (VoxelBody* vb = sim->destruction().bodyFromUserData(bodyUd)) {
                                    sim->physics().bi().AddImpulse(vb->body, toJ(dir * (vehMassKg * spd * 0.20f)), toJR(hitP));
                                }
                            }
                            v.speed = 0.0f;
                            nextP = v.pos;
                        }
                    }
                }
            }
            v.pos.x = nextP.x;
            v.pos.z = nextP.z;
            v.pos.y += (gy - v.pos.y) * std::min(1.0f, dt * 14.0f);
            // flood water: the tyres lose grip as the water rises, the current pushes the car
            // sideways, and past its float depth it lifts off and is carried, turning slowly
            if (sim && !isBoat) {
                const WaterSim& ws = sim->waterSim();
                float d = ws.depthAt(v.pos.x, v.pos.z);
                if (d > 0.25f) {
                    float floatDepth = v.kind == VehicleKind::BM21Grad ? 1.75f : (v.kind == VehicleKind::Humvee ? 1.15f : 0.75f);
                    float carry = std::clamp((d - 0.25f) / (floatDepth - 0.25f), 0.0f, 1.0f);
                    Vec2 fl = ws.velocityAt(v.pos.x, v.pos.z);
                    // Heavy armored vehicles (BM21) lose buoyancy and settle onto the seabed when flooded
                    float massDrag = (v.kind == VehicleKind::BM21Grad) ? 0.55f : 1.0f;
                    v.drift = v.drift + (Vec3(fl.x * massDrag, 0, fl.y * massDrag) - v.drift) * std::min(1.0f, dt * (0.45f + 1.8f * carry));
                    v.pos = v.pos + v.drift * (carry * dt);
                    v.speed *= std::exp(-dt * 1.6f * carry);
                    if (carry >= 1.0f) {
                        float sy = ws.surfaceYAt(v.pos.x, v.pos.z);
                        if (v.kind == VehicleKind::BM21Grad && d > floatDepth + 0.45f) {
                            // Heavy truck sinks smoothly to the seabed while pushed by current
                            v.pos.y += (gy - v.pos.y) * std::min(1.0f, dt * 1.8f);
                        } else {
                            float targetY = sy - floatDepth * 0.68f;
                            v.pos.y += (targetY - v.pos.y) * std::min(1.0f, dt * 5.5f);
                        }
                        v.yaw += (fl.x * fwd.z - fl.y * fwd.x) * 0.025f * dt;
                    }
                } else {
                    v.drift = Vec3();
                }
            }
        } else {
            v.speed *= -0.3f;
            if (v.isTraffic) v.yaw += 1.2f;
        }
        v.vel = fwd * v.speed;
        if (sim && !v.bodyId.IsInvalid()) {
            float halfY = (v.kind == VehicleKind::BM21Grad) ? 1.45f : 1.05f;
            JPH::Quat q = JPH::Quat::sRotation(JPH::Vec3(0, 1, 0), v.yaw);
            sim->physics().bi().SetPositionAndRotation(v.bodyId, JPH::RVec3(v.pos.x, v.pos.y + halfY, v.pos.z), q, JPH::EActivation::Activate);
        }

        // Bug #1 fix: exact angular wheel rotation = (speed * dt) / wheelRadius + suspension bounce
        float rWheel = std::max(0.25f, v.wheelRadius);
        v.wheelSpin += (v.speed * dt) / rWheel;
        // Clean suspension: recoil-only dip, no distracting sine-wave bobbing
        v.suspOffset = -v.recoilRock * 0.055f;

        // Feed Phase 5 persistent deformable sand tire tracks
        if (sand && !isBoat && std::fabs(v.speed) > 0.6f) {
            if (!v.hasLastTrack || length(v.pos - v.lastTrackPos) > 0.45f) {
                Vec3 right(std::cos(v.yaw), 0.0f, -std::sin(v.yaw));
                for (float sx : {-0.95f, 0.95f}) {
                    Vec3 wp = v.pos + right * sx;
                    if (v.hasLastTrack) sand->footprint(wp.x, wp.z, fwd.x, fwd.z, sx < 0.0f, 320.0f, std::fabs(v.speed), 0.0f);
                }
                v.lastTrackPos = v.pos;
                v.hasLastTrack = true;
            }
        }

        if (v.hp <= 0.0f && !v.wreck) {
            v.wreck = true;
            v.speed = 0.0f;
            if (onExplode) onExplode(v.pos + Vec3(0, 1.0f, 0), 4.5f, 1.8f);
            if (v.isHostileConvoy && onConvoyKill) onConvoyKill();
            if (i == activeIdx_) { v.occupied = false; activeIdx_ = -1; }
        }
    }

    // 1b. Vehicle-to-Vehicle OBB Collision Separation + Momentum Transfer + Crash Damage
    auto vehHalfXZ = [](VehicleKind k, float& hx, float& hz, float& mass) {
        if (k == VehicleKind::BM21Grad) { hx = 1.28f; hz = 3.90f; mass = 13500.0f; }
        else if (k == VehicleKind::Humvee) { hx = 1.15f; hz = 2.40f; mass = 3800.0f; }
        else if (k == VehicleKind::PoliceBoat) { hx = 1.55f; hz = 5.10f; mass = 5500.0f; }
        else { hx = 1.05f; hz = 2.65f; mass = 2700.0f; }
    };
    for (int i = 0; i < (int)vehicles_.size(); ++i) {
        for (int j = i + 1; j < (int)vehicles_.size(); ++j) {
            Vehicle& a = vehicles_[i];
            Vehicle& b = vehicles_[j];
            if (std::fabs(a.pos.y - b.pos.y) > 3.2f) continue;
            float ahx, ahz, amass, bhx, bhz, bmass;
            vehHalfXZ(a.kind, ahx, ahz, amass);
            vehHalfXZ(b.kind, bhx, bhz, bmass);
            float dx = b.pos.x - a.pos.x, dz = b.pos.z - a.pos.z;
            float maxR = std::hypot(ahx, ahz) + std::hypot(bhx, bhz);
            if (dx * dx + dz * dz > maxR * maxR) continue;

            // 2D SAT on 4 OBB axes
            Vec3 aF(-std::sin(a.yaw), 0.0f, -std::cos(a.yaw));
            Vec3 aR( std::cos(a.yaw), 0.0f, -std::sin(a.yaw));
            Vec3 bF(-std::sin(b.yaw), 0.0f, -std::cos(b.yaw));
            Vec3 bR( std::cos(b.yaw), 0.0f, -std::sin(b.yaw));
            Vec3 axes[4] = { aR, aF, bR, bF };
            float minPen = 1e9f;
            Vec3 bestAxis(1, 0, 0);
            bool separated = false;
            Vec3 dVec(dx, 0.0f, dz);
            for (int k = 0; k < 4; ++k) {
                Vec3 ax = axes[k];
                float projA = std::fabs(dot(ax, aR)) * ahx + std::fabs(dot(ax, aF)) * ahz;
                float projB = std::fabs(dot(ax, bR)) * bhx + std::fabs(dot(ax, bF)) * bhz;
                float dist = dot(dVec, ax);
                float pen = (projA + projB) - std::fabs(dist);
                if (pen <= 0.0f) { separated = true; break; }
                if (pen < minPen) {
                    minPen = pen;
                    bestAxis = (dist >= 0.0f) ? ax : -ax;
                }
            }
            if (separated || minPen <= 0.0f) continue;

            float invA = a.wreck ? 0.15f / amass : 1.0f / amass;
            float invB = b.wreck ? 0.15f / bmass : 1.0f / bmass;
            float invSum = std::max(1e-7f, invA + invB);
            a.pos -= bestAxis * (minPen * (invA / invSum));
            b.pos += bestAxis * (minPen * (invB / invSum));

            Vec3 vA = aF * a.speed;
            Vec3 vB = bF * b.speed;
            float closing = dot(vA - vB, bestAxis);
            if (closing > 0.25f) {
                float e = 0.28f;
                float jImp = (1.0f + e) * closing / invSum;
                Vec3 dvA = -bestAxis * (jImp * invA);
                Vec3 dvB =  bestAxis * (jImp * invB);
                if (!a.wreck) { a.speed = dot(vA + dvA, aF); a.recoilRock = std::min(1.0f, a.recoilRock + closing * 0.05f); }
                if (!b.wreck) { b.speed = dot(vB + dvB, bF); b.recoilRock = std::min(1.0f, b.recoilRock + closing * 0.05f); }

                if (closing > 4.5f) {
                    Vec3 hitP = (a.pos + b.pos) * 0.5f + Vec3(0, 1.0f, 0);
                    if (particles) particles->sparks(hitP, Vec3(0, 1, 0), 12, 6.0f);
                    float dmgToA = closing * 2.4f * std::clamp(bmass / amass, 0.35f, 3.0f);
                    float dmgToB = closing * 2.4f * std::clamp(amass / bmass, 0.35f, 3.0f);
                    if (!a.wreck) {
                        a.hp -= dmgToA;
                        if (a.hp <= 0.0f) {
                            a.wreck = true; a.speed = 0; a.occupied = false;
                            if (i == activeIdx_) activeIdx_ = -1;
                            if (onExplode) onExplode(a.pos + Vec3(0, 1.0f, 0), 4.5f, 1.3f);
                            if (a.isHostileConvoy && onConvoyKill) onConvoyKill();
                        }
                    }
                    if (!b.wreck) {
                        b.hp -= dmgToB;
                        if (b.hp <= 0.0f) {
                            b.wreck = true; b.speed = 0; b.occupied = false;
                            if (j == activeIdx_) activeIdx_ = -1;
                            if (onExplode) onExplode(b.pos + Vec3(0, 1.0f, 0), 4.5f, 1.3f);
                            if (b.isHostileConvoy && onConvoyKill) onConvoyKill();
                        }
                    }
                }
            }
            if (sim) {
                for (Vehicle* pv : {&a, &b}) {
                    if (!pv->bodyId.IsInvalid()) {
                        float halfY = (pv->kind == VehicleKind::BM21Grad) ? 1.45f : 1.05f;
                        JPH::Quat q = JPH::Quat::sRotation(JPH::Vec3(0, 1, 0), pv->yaw);
                        sim->physics().bi().SetPositionAndRotation(pv->bodyId, JPH::RVec3(pv->pos.x, pv->pos.y + halfY, pv->pos.z), q, JPH::EActivation::Activate);
                    }
                }
            }
        }
    }

    // 2. BM-21 Grad Ballistic Rockets (boost + gravity + drag + wind + spin + 50% reduced yield!)
    for (auto& r : gradRockets_) {
        if (!r.alive) continue;
        Vec3 prev = r.p;
        stepRocketBallistics(r.p, r.v, r.life, dt, wind);
        r.life += dt;
        r.spin += 28.0f * dt;

        // Literal ArchGame_Ultra in-air rocket exhaust flame & smoke contrail!
        if (particles && r.life < 6.5f && frand() < (r.life < kGradBoostTime ? 0.95f : 0.45f)) {
            Vec3 rdir = normalize(r.v);
            particles->rocketTrail(r.p, rdir, false, false);
        }

        bool hit = r.life > 45.0f;
        Vec3 hitP = r.p;
        if (sim) {
            float gy = sim->terrain().height(r.p.x, r.p.z);
            float sea = sim->data().terrain.seaLevel;
            if (r.p.y <= std::max(gy, sea)) { hit = true; hitP = Vec3(r.p.x, std::max(gy, sea), r.p.z); }
            else {
                Vec3 d = r.p - prev;
                float dl = length(d);
                if (dl > 1e-4f) {
                    VoxelHit vh = sim->voxels().raycast(prev, d / dl, dl);
                    if (vh.hit) { hit = true; hitP = vh.point(); }
                }
            }
        } else if (r.p.y <= 0.0f) {
            hit = true; hitP.y = 0.0f;
        }
        if (hit) {
            r.alive = false;
            // Bug #7 fix: 50% reduced BM-21 yield (4.6m radius, 1.65 power) -> RPG < BM-21 < MK-82 < ICBM!
            if (onExplode) onExplode(hitP, 4.6f, 1.65f);
        }
    }
    gradRockets_.erase(std::remove_if(gradRockets_.begin(), gradRockets_.end(), [](const GradRocket& r) { return !r.alive; }), gradRockets_.end());

    // 3. Strategic ICBM Silo Flight — realistic gradual multi-stage speed & FIRST-SOLID-OBJECT collision!
    if (icbm_.phase == 1) {
        icbm_.countdown -= dt;
        icbm_.curSpeedMs = 0.0f;
        icbm_.speedKmh = 0.0f;
        icbm_.status = "T-" + std::to_string(std::max(0, (int)std::ceil(icbm_.countdown))) + "s IGNITION";
        if (particles && icbm_.countdown < 1.8f && frand() < 0.85f) {
            particles->icbmPadTrench(icbm_.padPos);
        }
        if (icbm_.countdown <= 0.0f) { icbm_.phase = 2; icbm_.flightT = 0.0f; icbm_.totalFlightT = 40.0f; }
    } else if (icbm_.phase == 2) {
        Vec3 prevPos = icbm_.pos;
        icbm_.flightT += dt;
        float t = icbm_.flightT;
        float T = icbm_.totalFlightT; // 40.0 s realistic gradual ballistic flight
        float u = std::clamp(t / T, 0.0f, 1.0f);
        // Smooth C2 quintic horizontal progress (starts at 0 velocity, zero sudden speed jump!)
        float s = u * u * u * (10.0f + u * (-15.0f + 6.0f * u));
        // Realistic gradual ballistic arc: slow majestic Stage-1 liftoff -> Stage-2 climb -> terminal dive
        float horizDist = std::max(400.0f, std::hypot(icbm_.targetPos.x - icbm_.padPos.x, icbm_.targetPos.z - icbm_.padPos.z));
        float peakAlt = std::clamp(horizDist * 0.65f, 650.0f, 4800.0f);
        float altCurve = std::pow(std::sin(u * kPi), 1.65f);
        Vec3 newPos(
            icbm_.padPos.x + (icbm_.targetPos.x - icbm_.padPos.x) * s,
            icbm_.padPos.y * (1.0f - s) + icbm_.targetPos.y * s + 2.0f + peakAlt * altCurve,
            icbm_.padPos.z + (icbm_.targetPos.z - icbm_.padPos.z) * s
        );
        Vec3 seg = newPos - prevPos;
        float segLen = length(seg);
        if (segLen > 1e-4f) {
            icbm_.dir = seg / segLen;
            // Smooth continuous physical speed (m/s -> km/h), never jumping wildly!
            float instSpd = segLen / std::max(dt, 1e-4f);
            icbm_.curSpeedMs += (instSpd - icbm_.curSpeedMs) * std::min(1.0f, dt * 4.0f);
        }
        icbm_.pos = newPos;
        icbm_.altM = std::max(0.0f, icbm_.pos.y - icbm_.padPos.y);
        icbm_.speedKmh = icbm_.curSpeedMs * 3.6f;
        icbm_.status = (u < 0.25f) ? "STAGE 1 LIFTOFF" : (u < 0.65f ? "STAGE 2 BALLISTIC CLIMB" : "TERMINAL RE-ENTRY");

        // Literal ArchGame_Ultra ICBM in-flight booster flame + contrail + reentry plasma!
        if (particles && frand() < 0.92f) {
            particles->rocketTrail(icbm_.pos, icbm_.dir, true, u > 0.72f);
        }
        // Sync ICBM kinematic collider
        if (sim && !icbm_.bodyId.IsInvalid()) {
            sim->physics().bi().SetPositionAndRotation(icbm_.bodyId, JPH::RVec3(icbm_.pos.x, icbm_.pos.y, icbm_.pos.z),
                                                       JPH::Quat::sIdentity(), JPH::EActivation::Activate);
        }

        // BUNKER-BUSTER NOSE-TIP CONTACT: track exact nose tip (+20m along dir)
        Vec3 nosePrev = prevPos + icbm_.dir * 20.0f;
        Vec3 noseNow  = icbm_.pos + icbm_.dir * 20.0f;
        bool impacted = (u >= 1.0f);
        Vec3 impactP = icbm_.targetPos;
        if (sim && t > 2.5f && segLen > 1e-3f) {
            VoxelHit vh = sim->voxels().raycast(nosePrev, icbm_.dir, segLen + 3.0f);
            if (vh.hit) {
                impacted = true;
                impactP = vh.point();
            } else {
                float gy = std::max(sim->terrain().height(noseNow.x, noseNow.z), sim->data().terrain.seaLevel);
                if (noseNow.y <= gy + 0.5f && u > 0.45f) {
                    impacted = true;
                    impactP = Vec3(noseNow.x, gy, noseNow.z);
                }
            }
        }
        if (impacted) {
            // Enter Phase 3: Bunker-Buster penetration (carve 2.1m missile-sized shaft before deep detonation!)
            icbm_.phase = 3;
            icbm_.penTimer = 0.18f;
            icbm_.penPos = impactP;
            icbm_.status = "BUNKER-BUSTER PENETRATION";
            if (sim) sim->destruction().carve(impactP, 2.1f, 2.6f, true);
            if (particles) {
                particles->sparks(impactP, -icbm_.dir, 24, 14.0f);
                particles->dust(impactP, 2.8f, rgba(0.45f, 0.42f, 0.38f, 1.0f), 14);
            }
        }
    } else if (icbm_.phase == 3) {
        // Phase 3: High-velocity bunker-buster boring through concrete slabs/earth before deep warhead detonation
        float boreStep = std::clamp(icbm_.curSpeedMs * 0.65f, 45.0f, 95.0f) * dt;
        icbm_.penPos = icbm_.penPos + icbm_.dir * boreStep;
        icbm_.pos = icbm_.penPos - icbm_.dir * 20.0f;
        if (sim) {
            sim->destruction().carve(icbm_.penPos, 2.1f, 2.6f, true);
        }
        if (particles) {
            particles->sparks(icbm_.penPos, -icbm_.dir, 14, 12.0f);
            particles->dust(icbm_.penPos, 2.2f, rgba(0.40f, 0.38f, 0.35f, 1.0f), 8);
        }
        icbm_.penTimer -= dt;
        if (icbm_.penTimer <= 0.0f) {
            if (onIcbmHit) onIcbmHit(icbm_.penPos);
            icbm_.phase = 0;
            icbm_.pos = icbm_.padPos + Vec3(0, 2.0f, 0);
            icbm_.dir = Vec3(0, 1, 0);
            icbm_.altM = 0.0f;
            icbm_.curSpeedMs = 0.0f;
            icbm_.speedKmh = 0.0f;
            icbm_.status = "RELOADED & READY";
            if (sim && !icbm_.bodyId.IsInvalid()) {
                sim->physics().bi().SetPositionAndRotation(icbm_.bodyId, JPH::RVec3(icbm_.padPos.x, icbm_.padPos.y + 9.0f, icbm_.padPos.z),
                                                           JPH::Quat::sIdentity(), JPH::EActivation::Activate);
            }
        }
    }
}

void VehicleSystem::damageNear(const Vec3& pos, float radius, float power, const ConvoyKillFn& onConvoyKill,
                               Simulation* sim, const MeshBank* bank, Particles* particles) {
    for (int i = 0; i < (int)vehicles_.size(); ++i) {
        Vehicle& v = vehicles_[i];
        if (v.wreck) continue;
        float d = length(v.pos + Vec3(0, 1.0f, 0) - pos);
        if (d < radius * 2.2f) {
            float k = 1.0f - d / (radius * 2.2f);
            v.hp -= k * power * 78.0f;
            if (v.hp <= 0.0f || k * power >= 0.72f) {
                v.wreck = true;
                v.speed = 0.0f;
                if (v.isHostileConvoy && onConvoyKill) onConvoyKill();
                if (i == activeIdx_) { v.occupied = false; activeIdx_ = -1; }

                // Convert vehicle into a live destructible VoxelBody with localized black scorching!
                if (sim && bank && !v.voxelizedWreck) {
                    std::vector<std::pair<int, Vec3>> parts;
                    if (procBody_[(int)v.kind] >= 0) parts.push_back({procBody_[(int)v.kind], Vec3()});
                    if (v.kind == VehicleKind::BM21Grad) {
                        if (procTurretBase_ >= 0)  parts.push_back({procTurretBase_, Vec3(0.0f, 1.65f, 1.85f)});
                        if (procLauncherPod_ >= 0) parts.push_back({procLauncherPod_, Vec3(0.0f, 2.55f, 1.85f)});
                    }
                    Quat q = Quat::axisAngle(Vec3(0, 1, 0), v.yaw);
                    Vec3 away = v.pos + Vec3(0, 1.0f, 0) - pos;
                    float al = length(away);
                    Vec3 push = (al > 0.1f ? away / al : Vec3(0, 1, 0)) * std::min(12.0f, k * power * 6.5f) + Vec3(0, 2.5f, 0);
                    uint32_t bid = spawnMeshesAsVoxelBody(parts, *bank, sim, v.pos, q, push,
                                                          Vec3((frand() - 0.5f) * 2.2f, (frand() - 0.5f) * 2.2f, (frand() - 0.5f) * 2.2f),
                                                          0.20f, pos, std::max(1.2f, radius * 0.9f), std::max(0.9f, power));
                    if (bid) {
                        v.voxelizedWreck = true;
                        if (!v.bodyId.IsInvalid()) {
                            sim->physics().bi().RemoveBody(v.bodyId);
                            sim->physics().bi().DestroyBody(v.bodyId);
                            v.bodyId = JPH::BodyID();
                        }
                        if (particles) {
                            particles->sparks(pos, Vec3(0, 1, 0), 22, 10.0f);
                            particles->flame(pos, Vec3(0, 1, 0), 1.4f);
                            particles->smokePuff(pos + Vec3(0, 0.5f, 0), 1.6f, 0.85f);
                        }
                    }
                }
            }
        }
    }
}

bool VehicleSystem::getIcbmRayHit(const Vec3& ro, const Vec3& rd, float maxT, float& outT, Vec3& outPoint, Vec3& outNormal) const {
    if (!icbmActive_ || icbm_.phase > 2) return false;
    Vec3 axis = normalize(length(icbm_.dir) > 0.1f ? icbm_.dir : Vec3(0, 1, 0));
    Vec3 segA = icbm_.pos;
    Vec3 segB = icbm_.pos + axis * 20.0f;
    // Closest point between ray (ro + t*rd) and ICBM capsule segment (segA..segB)
    Vec3 u = rd;
    Vec3 v = segB - segA;
    Vec3 w = ro - segA;
    float a = dot(u, u);
    float b = dot(u, v);
    float c = dot(v, v);
    float d = dot(u, w);
    float e = dot(v, w);
    float denom = a * c - b * b;
    float sc = 0.0f, tc = 0.0f;
    if (denom < 1e-6f) {
        sc = 0.0f;
        tc = (b > c ? d / b : e / std::max(1e-6f, c));
    } else {
        sc = (b * e - c * d) / denom;
        tc = (a * e - b * d) / denom;
    }
    tc = std::clamp(tc, 0.0f, 1.0f);
    Vec3 closestSeg = segA + v * tc;
    sc = dot(closestSeg - ro, rd);
    if (sc < 0.0f || sc > maxT) return false;
    Vec3 closestRay = ro + rd * sc;
    Vec3 diff = closestRay - closestSeg;
    float distSq = dot(diff, diff);
    float hitR = (icbm_.phase == 2) ? 2.6f : 1.75f;
    if (distSq <= hitR * hitR) {
        outT = std::max(0.0f, sc - std::sqrt(std::max(0.0f, hitR * hitR - distSq)));
        outPoint = ro + rd * outT;
        outNormal = length(diff) > 1e-4f ? normalize(diff) : -rd;
        return true;
    }
    return false;
}

bool VehicleSystem::tryInterceptIcbm(const Vec3& hitPos, Simulation* sim, const MeshBank* bank, Particles* particles,
                                     const ExplodeFn& onExplode) {
    if (icbm_.phase > 2) return false;
    Vec3 axis = normalize(length(icbm_.dir) > 0.1f ? icbm_.dir : Vec3(0, 1, 0));
    if (sim && bank && procIcbm_ >= 0) {
        // Compute quaternion rotating +Y up axis to ICBM flight direction
        Vec3 up(0, 1, 0);
        float c = std::clamp(dot(up, axis), -1.0f, 1.0f);
        Quat q;
        if (c < -0.999f) q = Quat::axisAngle(Vec3(1, 0, 0), kPi);
        else if (c < 0.9999f) q = Quat::axisAngle(normalize(cross(up, axis)), std::acos(c));
        Vec3 debrisVel = axis * std::clamp(icbm_.curSpeedMs * 0.30f, 8.0f, 45.0f);
        std::vector<std::pair<int, Vec3>> parts = {{procIcbm_, Vec3()}};
        spawnMeshesAsVoxelBody(parts, *bank, sim, icbm_.pos, q, debrisVel,
                               Vec3(1.8f, 0.9f, -1.5f), 0.35f, hitPos, 4.8f, 2.8f);
    }
    if (particles) {
        particles->sparks(hitPos, Vec3(0, 1, 0), 45, 22.0f);
        particles->explosion(hitPos, 11.0f);
        particles->smokePuff(hitPos, 4.5f, 0.90f);
    }
    if (onExplode) onExplode(hitPos, 11.0f, 3.2f);

    // Reset silo to reloaded ready state
    icbm_.phase = 0;
    icbm_.pos = icbm_.padPos + Vec3(0, 2.0f, 0);
    icbm_.dir = Vec3(0, 1, 0);
    icbm_.altM = 0.0f;
    icbm_.curSpeedMs = 0.0f;
    icbm_.speedKmh = 0.0f;
    icbm_.status = "INTERCEPTED IN MID-AIR";
    if (sim && !icbm_.bodyId.IsInvalid()) {
        sim->physics().bi().SetPositionAndRotation(icbm_.bodyId, JPH::RVec3(icbm_.padPos.x, icbm_.padPos.y + 9.0f, icbm_.padPos.z),
                                                   JPH::Quat::sIdentity(), JPH::EActivation::Activate);
    }
    return true;
}

void VehicleSystem::emitFrame(FrameData& f, const ModelPak& pak, const Vec3& camPos, int qualityPreset, float night,
                              bool showWheelAxes) const {
    auto put = [&](int mesh, const Mat4& m, const Vec3& tint, float em = 0.0f, float alpha = 1.0f) {
        if (mesh < 0) return;
        MeshDraw md; md.mesh = mesh; md.model = m; md.tint = tint; md.emissive = em; md.alpha = alpha;
        f.meshes.push_back(md);
    };

    const CookedAsset* rocketAsset = pak.find("ordnance_rocket_122");
    int rocketMesh = (!hasVoxelRocket_ && rocketAsset && rocketAsset->lodMesh[0] >= 0) ? rocketAsset->lodMesh[0] : procRocket_;
    int tubeRocketMesh = (rocketAsset && rocketAsset->chassisMesh >= 0) ? rocketAsset->chassisMesh : rocketMesh;

    for (int vi = 0; vi < (int)vehicles_.size(); ++vi) {
        const Vehicle& v = vehicles_[vi];
        if (v.voxelizedWreck) continue;
        float dist = length(v.pos - camPos);
        if (dist > 450.0f) continue;

        Vec3 tint = v.wreck ? Vec3(0.22f, 0.20f, 0.19f) : Vec3(1.0f, 1.0f, 1.0f);
        float rockPitch = v.recoilRock * 0.032f;
        Mat4 mTruck = matTranslate(v.pos + Vec3(0, v.suspOffset, 0)) * matRotY(v.yaw) * matRotX(rockPitch);

        const CookedAsset* ca = pak.find(kindRole(v.kind));
        bool usedArt = (!hasVoxelSmesh_[(int)v.kind] && ca && ca->hasArticulated && ca->chassisMesh >= 0 && !ca->wheels.empty());

        if (usedArt) {
            put(ca->chassisMesh, mTruck, tint);
            if (ca->glassMesh >= 0) put(ca->glassMesh, mTruck, tint, 0.0f, 0.28f);
            for (const auto& w : ca->wheels) {
                Mat4 mW = mTruck * matTranslate(w.center);
                if (w.isFront) mW = mW * matRotY(v.steer);
                mW = mW * matRotX(-v.wheelSpin);
                put(w.mesh, mW, tint);
                if (showWheelAxes) {
                    Vec3 wp = mTruck.point(w.center);
                    f.debugBoxes.push_back({wp, Quat(), Vec3(0.18f, w.radius, w.radius),
                                            packCol(w.isFront ? Vec3(0.2f, 1.0f, 0.3f) : Vec3(1.0f, 0.6f, 0.1f)), 0});
                }
            }
        } else if (!hasVoxelSmesh_[(int)v.kind] && ca && ca->pickLod(dist, qualityPreset) >= 0) {
            // Cooked GLB model present (whole-mesh fallback when wheel islands were not separable)
            put(ca->pickLod(dist, qualityPreset), mTruck, tint);
            if (ca->glassMesh >= 0) put(ca->glassMesh, mTruck, tint, 0.0f, 0.28f);
        } else {
            // Procedural articulated chassis + separate rolling/steering wheels (only when missing from models.pak!)
            put(procBody_[(int)v.kind], mTruck, tint);
            if (procBodyGlass_[(int)v.kind] >= 0) put(procBodyGlass_[(int)v.kind], mTruck, tint, 0.0f, 0.34f);
            auto wheels = defaultWheels(v.kind);
            for (const auto& w : wheels) {
                Mat4 mW = mTruck * matTranslate(w.center);
                if (w.isFront) mW = mW * matRotY(v.steer);
                mW = mW * matRotX(-v.wheelSpin) * matScale(w.radius, w.radius, w.radius);
                int wMesh = ((v.kind == VehicleKind::Yukon || v.kind == VehicleKind::Savana) && procWheelCiv_ >= 0) ? procWheelCiv_ : procWheel_;
                put(wMesh, mW, tint);
                if (showWheelAxes) {
                    Vec3 wp = mTruck.point(w.center);
                    f.debugBoxes.push_back({wp, Quat(), Vec3(0.18f, w.radius, w.radius),
                                            packCol(w.isFront ? Vec3(0.2f, 1.0f, 0.3f) : Vec3(1.0f, 0.6f, 0.1f)), 0});
                }
            }
        }

        if (showWheelAxes) {
            // Forward nose marker (-Z local)
            Vec3 nose = mTruck.point(Vec3(0, 1.2f, -3.2f));
            f.debugBoxes.push_back({nose, Quat(), Vec3(0.22f, 0.22f, 0.6f), packCol({0.2f, 0.8f, 1.0f}), 0});
        }

        // BM-21 Grad: articulated turntable, elevating 40-tube pod, stabilizer jacks, and 40 visible rockets!
        if (v.kind == VehicleKind::BM21Grad) {
            float relYaw = v.turretYaw - v.yaw;
            Vec3 tPivot = (usedArt && ca->turretBaseMesh >= 0) ? ca->turretPivot : Vec3(0.0f, 1.65f, 1.85f);
            Vec3 pPivot = (usedArt && ca->launcherPodMesh >= 0) ? ca->podPivot : Vec3(0.0f, 2.55f, 1.85f);
            Mat4 mTurret = mTruck * matTranslate(tPivot) * matRotY(relYaw);
            put((usedArt && ca->turretBaseMesh >= 0) ? ca->turretBaseMesh : procTurretBase_, mTurret, tint);

            float podPitch = (usedArt && ca->hasExactTubes) ? (v.turretPitch - ca->restPitchRad) : v.turretPitch;
            Mat4 mPod = mTurret * matTranslate(pPivot - tPivot) * matRotX(podPitch);
            put((usedArt && ca->launcherPodMesh >= 0) ? ca->launcherPodMesh : procLauncherPod_, mPod, tint);

            // Rear stabilizer jacks
            float jackY = 0.85f - v.jackDeploy * 0.55f;
            put(procJack_, mTruck * matTranslate({-1.15f, jackY, 3.65f}), tint);
            put(procJack_, mTruck * matTranslate({ 1.15f, jackY, 3.65f}), tint);

            // Render all 40 visible 122mm rockets seated inside the 4x10 tubes!
            if (dist < 180.0f) {
                for (int ti = 0; ti < 40; ++ti) {
                    if (v.tubeState[ti] == 0) continue; // Fired tube is visibly EMPTY!
                    int row = ti / 10, col = ti % 10;
                    float ty = -0.30f + row * 0.20f;
                    float tx = -0.81f + col * 0.18f;
                    float slide = 0.0f;
                    if (v.tubeState[ti] == 2) {
                        float u = std::clamp(v.tubeLaunchT[ti] / kGradRailTime, 0.0f, 1.0f);
                        slide = 3.05f * u * u;
                    }
                    Mat4 mRk;
                    if (usedArt && ca->hasExactTubes) {
                        Vec3 fd = ca->tubeDir[ti];
                        Vec3 rr = normalize(cross(fd, Vec3(0, 1, 0)));
                        Vec3 uu = cross(rr, fd);
                        Vec3 cen = ca->tubeFront[ti] - fd * 1.465f + fd * slide;
                        mRk.identity();
                        mRk.m[0] = rr.x; mRk.m[1] = rr.y; mRk.m[2] = rr.z;
                        mRk.m[4] = uu.x; mRk.m[5] = uu.y; mRk.m[6] = uu.z;
                        mRk.m[8] = -fd.x; mRk.m[9] = -fd.y; mRk.m[10] = -fd.z;
                        mRk.m[12] = cen.x; mRk.m[13] = cen.y; mRk.m[14] = cen.z;
                        mRk = mPod * mRk;
                    } else {
                        mRk = mPod * matTranslate({tx, ty, -0.10f - slide});
                    }
                    put(tubeRocketMesh, mRk, tint, v.tubeState[ti] == 2 ? 0.8f : 0.0f);
                }
            }

            // Dynamic backblast flash light on nearby surfaces
            if (v.flashTimer > 0.0f) {
                LightSource ls;
                ls.p = v.flashPos;
                ls.radius = 24.0f;
                ls.color = Vec3(1.0f, 0.55f, 0.18f) * (18.0f * (v.flashTimer / 0.16f));
                f.lightSources.push_back(ls);
            }
        }

        // Night headlights (forward = -Z!)
        if (!v.wreck && night > 0.2f && dist < 160.0f) {
            Vec3 fwd(-std::sin(v.yaw), -0.08f, -std::cos(v.yaw));
            LightSource ls;
            ls.p = mTruck.point(Vec3(0, 1.15f, -2.5f));
            ls.dir = normalize(fwd);
            ls.spotCos = 0.72f;
            ls.radius = 34.0f;
            ls.color = Vec3(1.0f, 0.94f, 0.80f) * (5.0f * night);
            f.lightSources.push_back(ls);
        }
    }

    // Live PUBG-style ballistic trajectory preview arc & landing dispersion ring (when driving BM-21)
    if (activeIdx_ >= 0 && activeIdx_ < (int)vehicles_.size() &&
        vehicles_[activeIdx_].kind == VehicleKind::BM21Grad && lastPreview_.valid) {
        uint32_t arcCol = packCol(lastPreview_.inRange ? Vec3(0.25f, 0.95f, 1.0f) : Vec3(1.0f, 0.25f, 0.20f));
        for (size_t i = 1; i < lastPreview_.points.size(); i += 2) {
            const Vec3& p = lastPreview_.points[i];
            float sz = std::clamp(length(p - camPos) * 0.008f, 0.22f, 2.2f);
            f.debugBoxes.push_back({p, Quat(), Vec3(sz, sz, sz), arcCol, 0});
        }
        // Ground landing dispersion circle (16 ring markers around impactPos)
        uint32_t ringCol = packCol(lastPreview_.inRange ? Vec3(1.0f, 0.75f, 0.15f) : Vec3(1.0f, 0.2f, 0.15f));
        float rad = lastPreview_.dispersionM;
        for (int k = 0; k < 16; ++k) {
            float a = (2.0f * kPi * k) / 16.0f;
            Vec3 rp = lastPreview_.impactPos + Vec3(std::cos(a) * rad, 0.8f, std::sin(a) * rad);
            f.debugBoxes.push_back({rp, Quat(), Vec3(1.2f, 0.35f, 1.2f), ringCol, 0});
        }
        // Center bullseye pillar
        f.debugBoxes.push_back({lastPreview_.impactPos + Vec3(0, 2.5f, 0), Quat(), Vec3(0.7f, 2.5f, 0.7f), ringCol, 0});
    }

    // Flying BM-21 rockets (oriented along velocity vector with axial spin!)
    for (const auto& r : gradRockets_) {
        if (!r.alive) continue;
        Mat4 m = buildBasisFromFwd(r.p, r.v, r.spin);
        bool boosting = r.life < kGradBoostTime;
        put(rocketMesh, m, Vec3(1, 1, 1), boosting ? 1.8f : 0.35f);
        if (boosting) {
            LightSource ls;
            ls.p = r.p - normalize(r.v) * 1.4f;
            ls.radius = 16.0f;
            ls.color = Vec3(1.0f, 0.58f, 0.20f) * 10.0f;
            f.lightSources.push_back(ls);
        }
    }

    // ICBM Silo Pad & Missile
    // Real 25cm destructible voxel ICBM launch pad is stamped directly into VoxelWorld in init()!
    if (!icbmActive_) return;
    const CookedAsset* icbmAsset = pak.find("ordnance_icbm");
    int icbmMesh = (!hasVoxelIcbm_ && icbmAsset && icbmAsset->lodMesh[0] >= 0) ? icbmAsset->lodMesh[0] : procIcbm_;
    Mat4 mIcbm = matTranslate(icbm_.pos);
    if ((icbm_.phase == 2 || icbm_.phase == 3) && length(icbm_.dir) > 0.1f) {
        Vec3 u = normalize(icbm_.dir);
        Vec3 ref = (std::fabs(u.y) > 0.96f) ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
        Vec3 r = normalize(cross(u, ref));
        Vec3 f = cross(r, u);
        mIcbm.identity();
        mIcbm.m[0] = r.x; mIcbm.m[1] = r.y; mIcbm.m[2] = r.z;
        mIcbm.m[4] = u.x; mIcbm.m[5] = u.y; mIcbm.m[6] = u.z;
        mIcbm.m[8] = f.x; mIcbm.m[9] = f.y; mIcbm.m[10] = f.z;
        mIcbm.m[12] = icbm_.pos.x; mIcbm.m[13] = icbm_.pos.y; mIcbm.m[14] = icbm_.pos.z;
    }
    put(icbmMesh, mIcbm, Vec3(1, 1, 1), icbm_.phase > 0 ? 1.4f : 0.0f);
}

}  // namespace ag
