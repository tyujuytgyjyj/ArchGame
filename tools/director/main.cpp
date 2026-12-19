// SINK Director v2 — Ultra-Lightweight 1:1 Camera Path & Destruction Recorder
// Renders real voxel buildings (with crisp edge shading), real 3D aircraft &
// vehicle meshes (from models.pak + .acf), far LOD skyline (>145m only),
// terrain, and tsunami water in ultra-fast flat-cartoon D3D11 (SM 4.0+).
#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "assets/ModelPak.h"
#include "core/Log.h"
#include "core/Math.h"
#include "core/Settings.h"
#include "flight/FlightModel.h"
#include "game/Aircraft.h"
#include "game/MeshBank.h"
#include "game/Simulation.h"
#include "world/MapCatalog.h"
#include "world/WorldData.h"

namespace fs = std::filesystem;
using namespace ag;

template <typename T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& o) noexcept : p(o.p) { o.p = nullptr; }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != &o) { reset(); p = o.p; o.p = nullptr; }
        return *this;
    }
    void reset() { if (p) { p->Release(); p = nullptr; } }
    T** put() { reset(); return &p; }
    T* get() const { return p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

static const uint8_t* glyph5x7(char c) {
    static const uint8_t kBlank[7] = {0,0,0,0,0,0,0};
    struct Entry { char ch; uint8_t r[7]; };
    static const Entry kTable[] = {
        {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}}, {'!', {0x04,0x04,0x04,0x04,0x04,0x00,0x04}},
        {'"', {0x0A,0x0A,0x00,0x00,0x00,0x00,0x00}}, {'#', {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0x00}},
        {'%', {0x19,0x1A,0x04,0x04,0x0B,0x13,0x00}}, {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
        {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}}, {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
        {',', {0x00,0x00,0x00,0x00,0x04,0x04,0x08}}, {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
        {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}}, {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
        {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}}, {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
        {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}}, {'3', {0x1F,0x02,0x04,0x06,0x01,0x11,0x0E}},
        {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}}, {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
        {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}}, {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
        {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}}, {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
        {':', {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}}, {'=', {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}},
        {'[', {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}}, {']', {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}},
        {'_', {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}}, {'|', {0x04,0x04,0x04,0x04,0x04,0x04,0x04}},
        {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}}, {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
        {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}}, {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
        {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}}, {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
        {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}}, {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
        {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}}, {'J', {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}},
        {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}}, {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
        {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}}, {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
        {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
        {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}}, {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
        {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}}, {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
        {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
        {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}}, {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
        {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}}, {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
    };
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    for (const auto& e : kTable) if (e.ch == c) return e.r;
    return kBlank;
}

static const char* kDirectorHLSL = R"HLSL(
cbuffer DirectorCB : register(b0) {
    float4x4 gViewProj;
    float4 gSunDir;      // xyz, w = ambient
    float4 gFogColor;    // rgb, w = fogDensity
    float4 gCamPos;      // xyz, w = waterAlpha
};
cbuffer PaletteCB : register(b1) {
    float4 gPal[256];
};
cbuffer ModelCB : register(b2) {
    float4x4 gModel;
    float4 gTint;
};

// 1. Voxel Chunks & Bodies (with crisp voxel edge shading so buildings are super readable!)
struct VoxelIn {
    uint4 pos : POS;
    float4 r0 : INST0;
    float4 r1 : INST1;
    float4 r2 : INST2;
};
struct VoxelOut {
    float4 pos : SV_Position;
    float3 lp : LPOS;
    float3 n : NORMAL;
    float3 ln : LNORMAL;
    float ao : AO;
    float dist : TEXCOORD0;
    nointerpolation uint pal : PAL;
};
static const float3 kNorms[6] = {
    float3(1,0,0), float3(-1,0,0), float3(0,1,0), float3(0,-1,0), float3(0,0,1), float3(0,0,-1)
};
VoxelOut VSVoxel(VoxelIn i) {
    VoxelOut o;
    float4 p = float4((float3)i.pos.xyz, 1.0);
    float3 wp = float3(dot(i.r0, p), dot(i.r1, p), dot(i.r2, p));
    uint w = i.pos.w;
    float3 ln = kNorms[min(w & 7u, 5u)];
    o.n = normalize(float3(dot(i.r0.xyz, ln), dot(i.r1.xyz, ln), dot(i.r2.xyz, ln)));
    o.pos = mul(gViewProj, float4(wp, 1.0));
    o.lp = p.xyz;
    o.ln = ln;
    o.ao = ((w >> 3) & 3u) / 3.0;
    o.pal = (w >> 8) & 255u;
    o.dist = length(wp - gCamPos.xyz);
    return o;
}
float4 PSVoxel(VoxelOut i) : SV_Target {
    float4 pe = gPal[i.pal];
    float3 col = pe.rgb;
    float3 f = frac(i.lp);
    float3 e = min(f, 1.0 - f);
    float edge = 1.0;
    if (abs(i.ln.x) < 0.5) edge = min(edge, e.x);
    if (abs(i.ln.y) < 0.5) edge = min(edge, e.y);
    if (abs(i.ln.z) < 0.5) edge = min(edge, e.z);
    float edgeShade = lerp(0.76, 1.0, saturate(edge * 10.0));
    float ndl = saturate(dot(normalize(i.n), gSunDir.xyz)) * 0.48 + gSunDir.w;
    float3 lit = col * ndl * lerp(0.45, 1.0, i.ao) * edgeShade;
    float fog = saturate(1.0 - exp(-i.dist * gFogColor.w));
    return float4(lerp(lit, gFogColor.rgb, fog), 1.0);
}

// 2. Smooth 3D Meshes (Real Aircraft & Vehicle geometry!)
struct SmoothIn {
    float3 pos : POS;
    float3 n : NORMAL;
    uint col : COLOR;
};
struct SmoothOut {
    float4 pos : SV_Position;
    float3 n : NORMAL;
    float3 col : COLOR;
    float dist : TEXCOORD0;
};
SmoothOut VSSmooth(SmoothIn i) {
    SmoothOut o;
    float4 wp = mul(gModel, float4(i.pos, 1.0));
    o.pos = mul(gViewProj, wp);
    o.n = normalize(mul((float3x3)gModel, i.n));
    float r = (float)(i.col & 255u) / 255.0;
    float g = (float)((i.col >> 8) & 255u) / 255.0;
    float b = (float)((i.col >> 16) & 255u) / 255.0;
    o.col = float3(r, g, b) * gTint.rgb;
    o.dist = length(wp.xyz - gCamPos.xyz);
    return o;
}
float4 PSSmooth(SmoothOut i) : SV_Target {
    float ndl = saturate(dot(normalize(i.n), gSunDir.xyz)) * 0.50 + gSunDir.w;
    float3 lit = i.col * ndl;
    float fog = saturate(1.0 - exp(-i.dist * gFogColor.w));
    return float4(lerp(lit, gFogColor.rgb, fog), gTint.a);
}

// 3. Terrain
struct TerrIn { float3 pos : POS; float3 n : NORMAL; uint surf : SURF; };
struct TerrOut { float4 pos : SV_Position; float3 n : NORMAL; float dist : TEXCOORD0; nointerpolation uint surf : SURF; };
static const float3 kSurfCols[13] = {
    float3(0.24,0.56,0.22), float3(0.84,0.75,0.52), float3(0.45,0.44,0.42), float3(0.48,0.36,0.24),
    float3(0.16,0.40,0.16), float3(0.20,0.21,0.23), float3(0.56,0.56,0.54), float3(0.65,0.58,0.40),
    float3(0.45,0.42,0.34), float3(0.28,0.62,0.26), float3(0.62,0.60,0.56), float3(0.26,0.27,0.30),
    float3(0.42,0.48,0.24)
};
TerrOut VSTerrain(TerrIn i) {
    TerrOut o;
    o.pos = mul(gViewProj, float4(i.pos, 1.0));
    o.n = normalize(i.n);
    o.surf = min(i.surf, 12u);
    o.dist = length(i.pos - gCamPos.xyz);
    return o;
}
float4 PSTerrain(TerrOut i) : SV_Target {
    float3 col = kSurfCols[i.surf];
    float ndl = saturate(dot(normalize(i.n), gSunDir.xyz)) * 0.45 + gSunDir.w;
    float3 lit = col * ndl;
    float fog = saturate(1.0 - exp(-i.dist * gFogColor.w));
    return float4(lerp(lit, gFogColor.rgb, fog), 1.0);
}

// 4. Instanced Cubes (Far LOD Buildings >145m, Rockets, Selection Box)
struct CubeIn {
    float3 lpos : LPOS; float3 lnorm : LNORM;
    float3 ipos : IPOS; float4 irot : IROT; float3 ihalf : IHALF; float4 icol : ICOL;
};
struct CubeOut { float4 pos : SV_Position; float3 n : NORMAL; float4 col : COLOR; float dist : TEXCOORD0; float2 uv : TEXCOORD1; };
float3 qrot(float4 q, float3 v) {
    float3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}
CubeOut VSCube(CubeIn i) {
    CubeOut o;
    float3 wp = i.ipos + qrot(i.irot, i.lpos * i.ihalf);
    o.n = normalize(qrot(i.irot, i.lnorm));
    o.pos = mul(gViewProj, float4(wp, 1.0));
    o.col = i.icol;
    o.dist = length(wp - gCamPos.xyz);
    o.uv = (abs(i.lnorm.y) > 0.5) ? i.lpos.xz : ((abs(i.lnorm.x) > 0.5) ? i.lpos.zy : i.lpos.xy);
    return o;
}
float4 PSCube(CubeOut i) : SV_Target {
    float edge = min(1.0 - abs(i.uv.x), 1.0 - abs(i.uv.y));
    float border = lerp(0.72, 1.0, saturate(edge * 16.0));
    float ndl = saturate(dot(normalize(i.n), gSunDir.xyz)) * 0.48 + gSunDir.w;
    float3 lit = i.col.rgb * ndl * border;
    float fog = saturate(1.0 - exp(-i.dist * gFogColor.w));
    return float4(lerp(lit, gFogColor.rgb, fog), i.col.a);
}

// 5. Water
struct WaterIn { float3 pos : POS; float3 n : NORMAL; };
struct WaterOut { float4 pos : SV_Position; float dist : TEXCOORD0; };
WaterOut VSWater(WaterIn i) {
    WaterOut o;
    o.pos = mul(gViewProj, float4(i.pos, 1.0));
    o.dist = length(i.pos - gCamPos.xyz);
    return o;
}
float4 PSWater(WaterOut i) : SV_Target {
    float3 col = float3(0.12, 0.44, 0.72);
    float fog = saturate(1.0 - exp(-i.dist * gFogColor.w));
    return float4(lerp(col, gFogColor.rgb, fog), gCamPos.w);
}

// 6. 2D HUD
struct UiIn { float2 pos : POS; float4 col : COLOR; };
struct UiOut { float4 pos : SV_Position; float4 col : COLOR; };
UiOut VSUi(UiIn i) { UiOut o; o.pos = float4(i.pos, 0.0, 1.0); o.col = i.col; return o; }
float4 PSUi(UiOut i) : SV_Target { return i.col; }
)HLSL";

struct alignas(16) DirectorCB {
    float viewProj[16];
    float sunDir[4];
    float fogColor[4];
    float camPos[4];
};
struct alignas(16) PaletteCB { float pal[256][4]; };
struct alignas(16) ModelCB { float model[16]; float tint[4]; };

struct ChunkGPU {
    ComPtr<ID3D11Buffer> vb, ib, inst;
    uint32_t opaqueIdx = 0;
};
struct SmoothMeshGPU {
    ComPtr<ID3D11Buffer> vb, ib;
    uint32_t idxCount = 0;
};
struct TerrainTileGPU {
    ComPtr<ID3D11Buffer> vb, ib;
    uint32_t idxCount = 0;
    uint32_t version = 0;
};
struct TerrainGpuVert { float x, y, z, nx, ny, nz; uint32_t surf; };
struct CubeVert { float x, y, z, nx, ny, nz; };
struct CubeInstGPU { float px, py, pz, qx, qy, qz, qw, hx, hy, hz, r, g, b, a; };
struct WaterVertGPU { float x, y, z, nx, ny, nz; };
struct UiVert2D { float x, y, r, g, b, a; };

struct CamKeyframe { double t = 0; Vec3 pos; float yaw = 0, pitch = 0, roll = 0, fovDeg = 60; double dur = 2.5; bool cut = false; };
struct DirectorEvent { double t = 0; std::string type, detail; int buildingId = -1; Vec3 pos, dir; float yaw = 0; };

struct SpawnedActor {
    bool isAircraft = false;
    std::string kind;
    int acIndex = -1;
    std::string vehRole;
    Vec3 pos;
    Vec3 vel;
    float yaw = 0.0f;
    float speed = 0.0f;
};
struct ActiveMissile { Vec3 pos, vel; float life = 0.0f; };
enum class RecState { Idle, Recording, Review };

static float catmullRom(float p0, float p1, float p2, float p3, float u) {
    float u2 = u * u, u3 = u2 * u;
    return 0.5f * ((2.0f * p1) + (-p0 + p2) * u +
                   (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * u2 +
                   (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * u3);
}
static float lerpAngle(float a, float b, float t) {
    float d = std::fmod(b - a + 3.14159265f, 6.2831853f);
    if (d < 0) d += 6.2831853f;
    return a + (d - 3.14159265f) * t;
}

static void rebuildMarkerTimes(std::vector<CamKeyframe>& keys) {
    double cur = 0.0;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (i == 0) { keys[i].t = 0.0; }
        else {
            cur += keys[i].cut ? 0.02 : std::max(0.2, keys[i].dur);
            keys[i].t = cur;
        }
    }
}
static Vec3 evalSplinePos(const std::vector<CamKeyframe>& keys, double t, float& outYaw, float& outPitch, float& outFov) {
    if (keys.empty()) return Vec3();
    if (keys.size() == 1) { outYaw = keys[0].yaw; outPitch = keys[0].pitch; outFov = keys[0].fovDeg; return keys[0].pos; }
    size_t i1 = 0;
    while (i1 + 1 < keys.size() && keys[i1 + 1].t < t) ++i1;
    size_t i2 = std::min(i1 + 1, keys.size() - 1);
    if (keys[i2].cut) {
        outYaw = keys[i2].yaw; outPitch = keys[i2].pitch; outFov = keys[i2].fovDeg;
        return keys[i2].pos;
    }
    size_t i0 = (i1 > 0 && !keys[i1].cut) ? i1 - 1 : i1;
    size_t i3 = (i2 + 1 < keys.size() && !keys[i2 + 1].cut) ? i2 + 1 : i2;
    double span = std::max(1e-5, keys[i2].t - keys[i1].t);
    float u = (float)std::clamp((t - keys[i1].t) / span, 0.0, 1.0);
    const auto &k0 = keys[i0], &k1 = keys[i1], &k2 = keys[i2], &k3 = keys[i3];
    outYaw = lerpAngle(k1.yaw, k2.yaw, u);
    outPitch = k1.pitch + (k2.pitch - k1.pitch) * u;
    outFov = k1.fovDeg + (k2.fovDeg - k1.fovDeg) * u;
    return Vec3(
        catmullRom(k0.pos.x, k1.pos.x, k2.pos.x, k3.pos.x, u),
        catmullRom(k0.pos.y, k1.pos.y, k2.pos.y, k3.pos.y, u),
        catmullRom(k0.pos.z, k1.pos.z, k2.pos.z, k3.pos.z, u)
    );
}

static bool rayAabb(const Vec3& ro, const Vec3& rd, const Vec3& bmin, const Vec3& bmax, float& outT) {
    float tmin = 0.0f, tmax = 4000.0f;
    const float *o = &ro.x, *d = &rd.x, *mn = &bmin.x, *mx = &bmax.x;
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(d[i]) < 1e-6f) { if (o[i] < mn[i] || o[i] > mx[i]) return false; }
        else {
            float inv = 1.0f / d[i];
            float t1 = (mn[i] - o[i]) * inv, t2 = (mx[i] - o[i]) * inv;
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1); tmax = std::min(tmax, t2);
            if (tmin > tmax) return false;
        }
    }
    outT = tmin; return true;
}

struct DirectorApp {
    HWND hwnd = nullptr;
    int width = 1280, height = 720;
    bool running = true;

    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11Texture2D> dsvTex;
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11DepthStencilState> dsState, dsNoWrite, dsOff;
    ComPtr<ID3D11RasterizerState> rsCull, rsNoCull;
    ComPtr<ID3D11BlendState> bsOpaque, bsAlpha;
    ComPtr<ID3D11Buffer> cbDir, cbPal, cbModel, unitCubeVB, unitCubeIB, uiVB;
    ComPtr<ID3D11Buffer> dynCubeInstVB, dynWaterVB, dynWaterIB;
    UINT dynCubeCap = 0, dynWaterVCap = 0, dynWaterICap = 0, uiCap = 0;

    ComPtr<ID3D11VertexShader> vsVoxel, vsSmooth, vsTerrain, vsCube, vsWater, vsUi;
    ComPtr<ID3D11PixelShader> psVoxel, psSmooth, psTerrain, psCube, psWater, psUi;
    ComPtr<ID3D11InputLayout> ilVoxel, ilSmooth, ilTerrain, ilCube, ilWater, ilUi;

    Settings settings;
    world::MapCatalog catalog;
    std::vector<world::MapInfo> allMaps;
    int activeMapIdx = 0;
    std::unique_ptr<Simulation> sim;
    std::unordered_map<uint64_t, ChunkGPU> chunkGPUs;
    std::unordered_map<uint64_t, TerrainTileGPU> tileGPUs;

    // Real 3D Asset Meshes
    MeshBank meshBank;
    ModelPak modelPak;
    std::vector<SmoothMeshGPU> smoothGPUs;
    std::vector<flight::AircraftDef> acDefs;
    std::vector<AircraftParts> acParts;

    // Camera
    Vec3 camPos{0, 45, 0}, camVel{0, 0, 0};
    float yaw = 0.0f, pitch = -0.18f, targetYaw = 0.0f, targetPitch = -0.18f;
    float fovDeg = 60.0f, flySpeed = 42.0f;
    bool smoothMode = true, mouseLook = false, rightDrag = false;
    POINT lastMouse{0, 0};
    int poiIdx = 0;

    // Environment & Actors
    int todPreset = 0;
    bool stormOn = false;
    bool actorsMoving = false; // Default PARKED/STATIONARY until user presses [V]!
    int selectedBuildingIdx = -1;
    std::vector<SpawnedActor> actors;
    std::vector<ActiveMissile> missiles;

    // Two-Step Recorder
    RecState recState = RecState::Idle;
    double recTime = 0.0, recSampleAccum = 0.0;
    std::vector<CamKeyframe> recordedKeys;
    std::vector<DirectorEvent> recordedEvents;
    bool playbackPlaying = false;
    double playbackTime = 0.0;
    int nextSceneNumber = 1;
    std::string statusBanner = "READY - Vehicles spawn PARKED; press [V] to Move/Freeze!";
    double statusTimer = 8.0;

    bool keys[256]{};
    float fps = 60.0f;
    std::vector<UiVert2D> uiVerts;
};
static DirectorApp gApp;

static ComPtr<ID3D11Buffer> makeBuf(ID3D11Device* dev, UINT bytes, UINT bind, D3D11_USAGE usage, const void* data, UINT cpu = 0) {
    ComPtr<ID3D11Buffer> b;
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = std::max<UINT>(16, (bytes + 15) & ~15u);
    d.BindFlags = bind; d.Usage = usage; d.CPUAccessFlags = cpu;
    D3D11_SUBRESOURCE_DATA sd{}; sd.pSysMem = data;
    dev->CreateBuffer(&d, data ? &sd : nullptr, b.put());
    return b;
}

static void uploadDyn(ID3D11Device* dev, ID3D11DeviceContext* ctx, ComPtr<ID3D11Buffer>& buf, UINT& cap, UINT bind, const void* data, UINT bytes) {
    if (bytes == 0) return;
    if (!buf || bytes > cap) {
        cap = std::max<UINT>(bytes + bytes / 2, 64 * 1024);
        buf = makeBuf(dev, cap, bind, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
        if (!buf) { cap = 0; return; }
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(ctx->Map(buf.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, data, bytes);
        ctx->Unmap(buf.get(), 0);
    }
}

static void resizeTargets(int w, int h) {
    if (!gApp.swap || w <= 0 || h <= 0) return;
    gApp.width = w; gApp.height = h;
    gApp.ctx->OMSetRenderTargets(0, nullptr, nullptr);
    gApp.rtv.reset(); gApp.dsv.reset(); gApp.dsvTex.reset();
    gApp.swap->ResizeBuffers(0, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, 0);
    ComPtr<ID3D11Texture2D> bb;
    gApp.swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)bb.put());
    if (bb) gApp.dev->CreateRenderTargetView(bb.get(), nullptr, gApp.rtv.put());
    D3D11_TEXTURE2D_DESC dd{};
    dd.Width = (UINT)w; dd.Height = (UINT)h; dd.MipLevels = 1; dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D32_FLOAT; dd.SampleDesc.Count = 1; dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (SUCCEEDED(gApp.dev->CreateTexture2D(&dd, nullptr, gApp.dsvTex.put())))
        gApp.dev->CreateDepthStencilView(gApp.dsvTex.get(), nullptr, gApp.dsv.put());
}

static bool initD3D11(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2; sd.BufferDesc.Width = (UINT)gApp.width; sd.BufferDesc.Height = (UINT)gApp.height;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd; sd.SampleDesc.Count = 1; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        levels, 3, D3D11_SDK_VERSION, &sd, gApp.swap.put(), gApp.dev.put(), &got, gApp.ctx.put());
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
            levels, 3, D3D11_SDK_VERSION, &sd, gApp.swap.put(), gApp.dev.put(), &got, gApp.ctx.put());
    }
    if (FAILED(hr)) return false;
    resizeTargets(gApp.width, gApp.height);

    auto compile = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& blob) -> bool {
        ComPtr<ID3DBlob> err;
        HRESULT r = D3DCompile(kDirectorHLSL, std::strlen(kDirectorHLSL), "director.hlsl",
            nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob.put(), err.put());
        if (FAILED(r) && err) logf("HLSL %s err: %s", entry, (const char*)err->GetBufferPointer());
        return SUCCEEDED(r);
    };

    ComPtr<ID3DBlob> b;
    if (!compile("VSVoxel", "vs_4_0", b)) return false;
    gApp.dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.vsVoxel.put());
    D3D11_INPUT_ELEMENT_DESC ilVox[] = {
        {"POS", 0, DXGI_FORMAT_R16G16B16A16_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"INST", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"INST", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"INST", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    gApp.dev->CreateInputLayout(ilVox, 4, b->GetBufferPointer(), b->GetBufferSize(), gApp.ilVoxel.put());
    if (!compile("PSVoxel", "ps_4_0", b)) return false;
    gApp.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.psVoxel.put());

    if (!compile("VSSmooth", "vs_4_0", b)) return false;
    gApp.dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.vsSmooth.put());
    D3D11_INPUT_ELEMENT_DESC ilSm[] = {
        {"POS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32_UINT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    gApp.dev->CreateInputLayout(ilSm, 3, b->GetBufferPointer(), b->GetBufferSize(), gApp.ilSmooth.put());
    if (!compile("PSSmooth", "ps_4_0", b)) return false;
    gApp.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.psSmooth.put());

    if (!compile("VSTerrain", "vs_4_0", b)) return false;
    gApp.dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.vsTerrain.put());
    D3D11_INPUT_ELEMENT_DESC ilTer[] = {
        {"POS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"SURF", 0, DXGI_FORMAT_R32_UINT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    gApp.dev->CreateInputLayout(ilTer, 3, b->GetBufferPointer(), b->GetBufferSize(), gApp.ilTerrain.put());
    if (!compile("PSTerrain", "ps_4_0", b)) return false;
    gApp.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.psTerrain.put());

    if (!compile("VSCube", "vs_4_0", b)) return false;
    gApp.dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.vsCube.put());
    D3D11_INPUT_ELEMENT_DESC ilCb[] = {
        {"LPOS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"LNORM", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"IPOS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IROT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 12, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IHALF", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 28, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"ICOL", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 40, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    gApp.dev->CreateInputLayout(ilCb, 6, b->GetBufferPointer(), b->GetBufferSize(), gApp.ilCube.put());
    if (!compile("PSCube", "ps_4_0", b)) return false;
    gApp.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.psCube.put());

    if (!compile("VSWater", "vs_4_0", b)) return false;
    gApp.dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.vsWater.put());
    D3D11_INPUT_ELEMENT_DESC ilWat[] = {
        {"POS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    gApp.dev->CreateInputLayout(ilWat, 2, b->GetBufferPointer(), b->GetBufferSize(), gApp.ilWater.put());
    if (!compile("PSWater", "ps_4_0", b)) return false;
    gApp.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.psWater.put());

    if (!compile("VSUi", "vs_4_0", b)) return false;
    gApp.dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.vsUi.put());
    D3D11_INPUT_ELEMENT_DESC ilU[] = {
        {"POS", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    gApp.dev->CreateInputLayout(ilU, 2, b->GetBufferPointer(), b->GetBufferSize(), gApp.ilUi.put());
    if (!compile("PSUi", "ps_4_0", b)) return false;
    gApp.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, gApp.psUi.put());

    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    gApp.dev->CreateDepthStencilState(&dsd, gApp.dsState.put());
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    gApp.dev->CreateDepthStencilState(&dsd, gApp.dsNoWrite.put());
    dsd.DepthEnable = FALSE;
    gApp.dev->CreateDepthStencilState(&dsd, gApp.dsOff.put());

    D3D11_RASTERIZER_DESC rsd{};
    rsd.FillMode = D3D11_FILL_SOLID; rsd.CullMode = D3D11_CULL_BACK; rsd.FrontCounterClockwise = TRUE;
    gApp.dev->CreateRasterizerState(&rsd, gApp.rsCull.put());
    rsd.CullMode = D3D11_CULL_NONE;
    gApp.dev->CreateRasterizerState(&rsd, gApp.rsNoCull.put());

    D3D11_BLEND_DESC bsd{};
    bsd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    gApp.dev->CreateBlendState(&bsd, gApp.bsOpaque.put());
    bsd.RenderTarget[0].BlendEnable = TRUE;
    bsd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bsd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bsd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bsd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bsd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bsd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    gApp.dev->CreateBlendState(&bsd, gApp.bsAlpha.put());

    gApp.cbDir = makeBuf(gApp.dev.get(), sizeof(DirectorCB), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
    gApp.cbPal = makeBuf(gApp.dev.get(), sizeof(PaletteCB), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
    gApp.cbModel = makeBuf(gApp.dev.get(), sizeof(ModelCB), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);

    static const CubeVert kCV[24] = {
        { 1,-1,-1, 1,0,0},{ 1, 1,-1, 1,0,0},{ 1, 1, 1, 1,0,0},{ 1,-1, 1, 1,0,0},
        {-1,-1, 1,-1,0,0},{-1, 1, 1,-1,0,0},{-1, 1,-1,-1,0,0},{-1,-1,-1,-1,0,0},
        {-1, 1,-1, 0,1,0},{-1, 1, 1, 0,1,0},{ 1, 1, 1, 0,1,0},{ 1, 1,-1, 0,1,0},
        {-1,-1, 1, 0,-1,0},{-1,-1,-1, 0,-1,0},{ 1,-1,-1, 0,-1,0},{ 1,-1, 1, 0,-1,0},
        {-1,-1, 1, 0,0,1},{ 1,-1, 1, 0,0,1},{ 1, 1, 1, 0,0,1},{-1, 1, 1, 0,0,1},
        { 1,-1,-1, 0,0,-1},{-1,-1,-1, 0,0,-1},{-1, 1,-1, 0,0,-1},{ 1, 1,-1, 0,0,-1},
    };
    uint16_t ci[36];
    for (int f = 0; f < 6; ++f) {
        uint16_t b0 = (uint16_t)(f * 4);
        ci[f*6+0]=b0; ci[f*6+1]=b0+2; ci[f*6+2]=b0+1;
        ci[f*6+3]=b0; ci[f*6+4]=b0+3; ci[f*6+5]=b0+2;
    }
    gApp.unitCubeVB = makeBuf(gApp.dev.get(), sizeof(kCV), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, kCV);
    gApp.unitCubeIB = makeBuf(gApp.dev.get(), sizeof(ci), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, ci);
    return true;
}

static void loadRealAssets() {
    gApp.modelPak.load("data/models.pak", gApp.meshBank);
    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("data/aircraft", ec)) {
        if (e.path().extension() == ".acf") files.push_back(e.path().generic_string());
    }
    std::sort(files.begin(), files.end());
    for (const std::string& f : files) {
        flight::AircraftDef d;
        std::string err;
        if (d.load(f, err)) gApp.acDefs.push_back(std::move(d));
    }
    gApp.acParts.resize(gApp.acDefs.size());
    for (size_t i = 0; i < gApp.acDefs.size(); ++i) {
        buildAircraftMeshes(gApp.acDefs[i], gApp.meshBank, gApp.acParts[i], &gApp.modelPak);
    }
    const auto& meshes = gApp.meshBank.meshes();
    gApp.smoothGPUs.resize(meshes.size());
    for (size_t i = 0; i < meshes.size(); ++i) {
        if (meshes[i].v.empty() || meshes[i].idx.empty()) continue;
        gApp.smoothGPUs[i].vb = makeBuf(gApp.dev.get(), (UINT)(meshes[i].v.size() * sizeof(SmoothVertex)),
                                        D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, meshes[i].v.data());
        gApp.smoothGPUs[i].ib = makeBuf(gApp.dev.get(), (UINT)(meshes[i].idx.size() * sizeof(uint32_t)),
                                        D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, meshes[i].idx.data());
        gApp.smoothGPUs[i].idxCount = (uint32_t)meshes[i].idx.size();
    }
}

static void jumpToAirbaseTower() {
    if (!gApp.sim) return;
    const auto& pois = gApp.sim->data().pois;
    for (const auto& p : pois) {
        std::string n = p.name;
        for (char& c : n) c = (char)std::tolower((unsigned char)c);
        if (n.find("airbase") != std::string::npos || n.find("tower") != std::string::npos || n.find("control") != std::string::npos) {
            gApp.camPos = Vec3(p.x, p.y, p.z) + Vec3(0.0f, 34.0f, -45.0f);
            gApp.targetYaw = p.yaw; gApp.targetPitch = -0.26f;
            gApp.yaw = gApp.targetYaw; gApp.pitch = gApp.targetPitch;
            gApp.camVel = Vec3(0, 0, 0);
            gApp.statusBanner = "Jumped to Airbase Tower (+12m): " + p.name;
            gApp.statusTimer = 4.0;
            return;
        }
    }
    const auto& mi = gApp.allMaps[gApp.activeMapIdx];
    gApp.camPos = mi.spawnPos + Vec3(0.0f, 26.0f, -30.0f);
    gApp.targetYaw = mi.spawnHeadingDeg * 3.14159265f / 180.0f;
    gApp.targetPitch = -0.22f;
    gApp.yaw = gApp.targetYaw; gApp.pitch = gApp.targetPitch;
    gApp.camVel = Vec3(0, 0, 0);
}

static void loadMapByIndex(int idx) {
    if (idx < 0 || idx >= (int)gApp.allMaps.size()) return;
    gApp.activeMapIdx = idx;
    const auto& mi = gApp.allMaps[idx];
    gApp.chunkGPUs.clear(); gApp.tileGPUs.clear();
    gApp.actors.clear(); gApp.missiles.clear();
    gApp.selectedBuildingIdx = -1;
    gApp.sim.reset();

    auto s = std::make_unique<Simulation>(gApp.settings);
    s->keepRenderMeshes = true;
    std::string err;
    if (!s->init(mi.dataDir, err)) {
        gApp.statusBanner = "MAP LOAD FAILED: " + err; gApp.statusTimer = 8.0; return;
    }
    gApp.sim = std::move(s);

    PaletteCB pcb{};
    const auto& pal = gApp.sim->data().palette;
    for (int i = 0; i < 256; ++i) {
        pcb.pal[i][0] = pal[i].r / 255.0f; pcb.pal[i][1] = pal[i].g / 255.0f;
        pcb.pal[i][2] = pal[i].b / 255.0f; pcb.pal[i][3] = (float)pal[i].flags;
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(gApp.ctx->Map(gApp.cbPal.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, &pcb, sizeof(pcb));
        gApp.ctx->Unmap(gApp.cbPal.get(), 0);
    }

    jumpToAirbaseTower();
    gApp.sim->preload(gApp.camPos, 150.0f);
    gApp.statusBanner = "Loaded Map: " + mi.displayName + " (" + mi.id + ")";
    gApp.statusTimer = 4.5;
}

static void recordEvent(const std::string& type, const std::string& detail, int bId, const Vec3& pos, const Vec3& dir, float yaw = 0.0f) {
    if (gApp.recState == RecState::Recording) {
        gApp.recordedEvents.push_back({gApp.recTime, type, detail, bId, pos, dir, yaw});
    } else if (gApp.recState == RecState::Review && !gApp.recordedKeys.empty()) {
        double tStamp = gApp.playbackPlaying ? gApp.playbackTime : gApp.recordedKeys.back().t;
        gApp.recordedEvents.push_back({tStamp, type, detail, bId, pos, dir, yaw});
    }
}

static bool saveTakeToJson() {
    if (gApp.recordedKeys.empty()) return false;
    fs::create_directories("director_takes");
    char fname[128];
    std::snprintf(fname, sizeof(fname), "director_takes/scene_%02d.json", gApp.nextSceneNumber);
    std::ofstream out(fname);
    if (!out) return false;
    const auto& mi = gApp.allMaps[gApp.activeMapIdx];
    out << "{\n  \"scene\": " << gApp.nextSceneNumber << ",\n  \"map_id\": \"" << mi.id << "\",\n"
        << "  \"tod_preset\": " << gApp.todPreset << ",\n  \"storm\": " << (gApp.stormOn ? "true" : "false") << ",\n"
        << "  \"duration\": " << gApp.recordedKeys.back().t << ",\n  \"keyframes\": [\n";
    for (size_t i = 0; i < gApp.recordedKeys.size(); ++i) {
        const auto& k = gApp.recordedKeys[i];
        out << "    {\"t\":" << k.t << ",\"pos\":[" << k.pos.x << "," << k.pos.y << "," << k.pos.z
            << "],\"yaw\":" << k.yaw << ",\"pitch\":" << k.pitch << ",\"roll\":" << k.roll
            << ",\"fov\":" << k.fovDeg << "}" << (i + 1 < gApp.recordedKeys.size() ? "," : "") << "\n";
    }
    out << "  ],\n  \"events\": [\n";
    for (size_t i = 0; i < gApp.recordedEvents.size(); ++i) {
        const auto& e = gApp.recordedEvents[i];
        out << "    {\"t\":" << e.t << ",\"type\":\"" << e.type << "\",\"detail\":\"" << e.detail
            << "\",\"building_id\":" << e.buildingId
            << ",\"pos\":[" << e.pos.x << "," << e.pos.y << "," << e.pos.z << "]"
            << ",\"dir\":[" << e.dir.x << "," << e.dir.y << "," << e.dir.z << "]"
            << ",\"yaw\":" << e.yaw << "}" << (i + 1 < gApp.recordedEvents.size() ? "," : "") << "\n";
    }
    out << "  ]\n}\n";
    out.close();
    gApp.nextSceneNumber++;
    gApp.recordedKeys.clear(); gApp.recordedEvents.clear();
    gApp.recState = RecState::Idle; gApp.playbackPlaying = false;
    gApp.statusBanner = std::string("SAVED ") + fname + " -> Ready for next scene!";
    gApp.statusTimer = 5.5;
    return true;
}

static Vec3 camForward(float yaw, float pitch) {
    float cp = std::cos(pitch);
    return normalize(Vec3(-std::sin(yaw) * cp, std::sin(pitch), -std::cos(yaw) * cp));
}

static void pickBuildingAtScreen(int mx, int my) {
    if (!gApp.sim) return;
    Vec3 fwd = camForward(gApp.yaw, gApp.pitch);
    Vec3 right = normalize(cross(fwd, Vec3(0, 1, 0)));
    Vec3 up = normalize(cross(right, fwd));
    float nx = (2.0f * mx / std::max(1, gApp.width)) - 1.0f;
    float ny = 1.0f - (2.0f * my / std::max(1, gApp.height));
    float aspect = (float)gApp.width / std::max(1, gApp.height);
    float tanHalf = std::tan(gApp.fovDeg * 0.5f * 3.14159265f / 180.0f);
    Vec3 rd = normalize(fwd + right * (nx * aspect * tanHalf) + up * (ny * tanHalf));

    const auto& blds = gApp.sim->data().buildings;
    int best = -1; float bestT = 1e9f;
    for (int i = 0; i < (int)blds.size(); ++i) {
        const auto& b = blds[i];
        float t = 0;
        if (rayAabb(gApp.camPos, rd, Vec3(b.x0, b.foundY, b.z0), Vec3(b.x1, b.topY, b.z1), t)) {
            if (t < bestT) { bestT = t; best = i; }
        }
    }
    gApp.selectedBuildingIdx = best;
    if (best >= 0) {
        const auto& b = blds[best];
        char msg[128];
        std::snprintf(msg, sizeof(msg), "Selected Building #%u (%d floors, %.0fm tall) -> Press [B] to Demolish Foundation!",
                      b.id, (int)b.floors, b.topY - b.baseY);
        gApp.statusBanner = msg; gApp.statusTimer = 5.0;
    }
}

static void demolishSelectedFoundation() {
    if (!gApp.sim || gApp.selectedBuildingIdx < 0) {
        gApp.statusBanner = "Click a building first (Left-Click) before pressing [B]!";
        gApp.statusTimer = 3.5; return;
    }
    const auto& b = gApp.sim->data().buildings[gApp.selectedBuildingIdx];
    float cx = 0.5f * (b.x0 + b.x1), cz = 0.5f * (b.z0 + b.z1), fy = b.baseY + 1.5f;
    float wx = std::max(4.0f, b.x1 - b.x0), wz = std::max(4.0f, b.z1 - b.z0);
    float rad = std::clamp(0.42f * std::min(wx, wz), 5.0f, 14.0f);
    gApp.sim->preload(Vec3(cx, fy, cz), std::max(wx, wz) + 24.0f);
    Vec3 pts[5] = {{cx,fy,cz},{b.x0+2,fy,b.z0+2},{b.x1-2,fy,b.z0+2},{b.x0+2,fy,b.z1-2},{b.x1-2,fy,b.z1-2}};
    for (const auto& p : pts) gApp.sim->destruction().explode(p, rad, 4.5f);
    recordEvent("demolish_foundation", "building", (int)b.id, Vec3(cx, fy, cz), Vec3(0, 1, 0));
    gApp.statusBanner = "FOUNDATION DEMOLISHED! Building #" + std::to_string(b.id) + " collapsing!";
    gApp.statusTimer = 4.5;
}

static int findAcIndex(const std::string& needle) {
    std::string nl = needle;
    for (char& c : nl) c = (char)std::tolower((unsigned char)c);
    for (int i = 0; i < (int)gApp.acDefs.size(); ++i) {
        std::string s = gApp.acDefs[i].name + " " + gApp.acDefs[i].file;
        for (char& c : s) c = (char)std::tolower((unsigned char)c);
        if (s.find(nl) != std::string::npos) return i;
    }
    return gApp.acDefs.empty() ? -1 : 0;
}

static void spawnActor(bool aircraft, const std::string& kind) {
    Vec3 fwd = camForward(gApp.yaw, gApp.pitch);
    Vec3 pos = gApp.camPos + fwd * 28.0f;
    SpawnedActor a;
    a.isAircraft = aircraft; a.kind = kind; a.yaw = gApp.yaw;
    Vec3 flatFwd = normalize(Vec3(-std::sin(gApp.yaw), 0.0f, -std::cos(gApp.yaw)));
    if (aircraft) {
        a.acIndex = findAcIndex(kind == "F-16C" ? "f16" : (kind == "B-52H" ? "b52" : "p51"));
        a.pos = pos;
        a.speed = (kind == "F-16C") ? 130.0f : (kind == "B-52H" ? 90.0f : 72.0f);
        a.vel = flatFwd * a.speed;
        recordEvent("spawn_aircraft", kind, -1, a.pos, a.vel, a.yaw);
    } else {
        float gy = gApp.sim ? gApp.sim->terrain().height(pos.x, pos.z) : 0.0f;
        if (kind == "PoliceBoat") gy = std::max(gy, gApp.sim ? gApp.sim->data().manifest.seaLevel : 0.0f);
        a.pos = Vec3(pos.x, gy + 0.1f, pos.z);
        a.vehRole = (kind == "Humvee") ? "veh_humvee" : (kind == "BM-21" ? "veh_bm21" : "boat_police");
        a.speed = 16.0f;
        a.vel = flatFwd * a.speed;
        recordEvent("spawn_vehicle", kind, -1, a.pos, a.vel, a.yaw);
    }
    gApp.actors.push_back(a);
    gApp.statusBanner = "Spawned " + kind + (gApp.actorsMoving ? " (MOVING)" : " (PARKED - Press [V] to Move)");
    gApp.statusTimer = 3.5;
}

static void fireMissile() {
    Vec3 fwd = camForward(gApp.yaw, gApp.pitch);
    ActiveMissile m{gApp.camPos + fwd * 3.0f, fwd * 145.0f, 0.0f};
    gApp.missiles.push_back(m);
    recordEvent("missile", "rocket", -1, m.pos, fwd);
    gApp.statusBanner = "Missile Fired!"; gApp.statusTimer = 2.0;
}

static void pushRect(float px, float py, float pw, float ph, float r, float g, float b, float a) {
    float x0 = (2.0f * px / std::max(1, gApp.width)) - 1.0f;
    float x1 = (2.0f * (px + pw) / std::max(1, gApp.width)) - 1.0f;
    float y0 = 1.0f - (2.0f * py / std::max(1, gApp.height));
    float y1 = 1.0f - (2.0f * (py + ph) / std::max(1, gApp.height));
    gApp.uiVerts.push_back({x0,y0,r,g,b,a}); gApp.uiVerts.push_back({x1,y0,r,g,b,a}); gApp.uiVerts.push_back({x1,y1,r,g,b,a});
    gApp.uiVerts.push_back({x0,y0,r,g,b,a}); gApp.uiVerts.push_back({x1,y1,r,g,b,a}); gApp.uiVerts.push_back({x0,y1,r,g,b,a});
}
static void pushText(float px, float py, float scale, const std::string& s, float r, float g, float b, float a = 1.0f) {
    float x = px;
    for (char c : s) {
        const uint8_t* rows = glyph5x7(c);
        for (int row = 0; row < 7; ++row)
            for (int col = 0; col < 5; ++col)
                if (rows[row] & (1 << (4 - col))) pushRect(x + col * scale, py + row * scale, scale, scale, r, g, b, a);
        x += 6.0f * scale;
    }
}

static void drawSmoothMesh(int meshId, const Mat4& model, Vec3 tint = {1,1,1}, float alpha = 1.0f) {
    if (meshId < 0 || meshId >= (int)gApp.smoothGPUs.size()) return;
    const auto& sg = gApp.smoothGPUs[meshId];
    if (!sg.vb || !sg.ib || sg.idxCount == 0) return;
    ModelCB mcb{};
    std::memcpy(mcb.model, model.m, 64);
    mcb.tint[0] = tint.x; mcb.tint[1] = tint.y; mcb.tint[2] = tint.z; mcb.tint[3] = alpha;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(gApp.ctx->Map(gApp.cbModel.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, &mcb, sizeof(mcb));
        gApp.ctx->Unmap(gApp.cbModel.get(), 0);
    }
    UINT st = sizeof(SmoothVertex), of = 0;
    ID3D11Buffer* vb = sg.vb.get();
    gApp.ctx->IASetVertexBuffers(0, 1, &vb, &st, &of);
    gApp.ctx->IASetIndexBuffer(sg.ib.get(), DXGI_FORMAT_R32_UINT, 0);
    gApp.ctx->DrawIndexed(sg.idxCount, 0, 0);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CLOSE: case WM_DESTROY: gApp.running = false; PostQuitMessage(0); return 0;
    case WM_SIZE: resizeTargets(LOWORD(lp), HIWORD(lp)); return 0;
    case WM_RBUTTONDOWN: gApp.rightDrag = true; GetCursorPos(&gApp.lastMouse); SetCapture(hwnd); return 0;
    case WM_RBUTTONUP: gApp.rightDrag = false; if (!gApp.mouseLook) ReleaseCapture(); return 0;
    case WM_LBUTTONDOWN: {
        int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
        if (gApp.mouseLook) { mx = gApp.width / 2; my = gApp.height / 2; }
        pickBuildingAtScreen(mx, my);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        short d = GET_WHEEL_DELTA_WPARAM(wp);
        gApp.flySpeed = (d > 0) ? std::min(320.0f, gApp.flySpeed * 1.25f) : std::max(4.0f, gApp.flySpeed / 1.25f);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (gApp.rightDrag || gApp.mouseLook) {
            POINT cur; GetCursorPos(&cur);
            gApp.targetYaw -= (cur.x - gApp.lastMouse.x) * 0.0032f;
            gApp.targetPitch = std::clamp(gApp.targetPitch - (cur.y - gApp.lastMouse.y) * 0.0032f, -1.52f, 1.52f);
            if (gApp.mouseLook) {
                RECT rc; GetWindowRect(hwnd, &rc);
                POINT center{(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
                SetCursorPos(center.x, center.y); gApp.lastMouse = center;
            } else gApp.lastMouse = cur;
        }
        return 0;
    }
    case WM_KEYDOWN: {
        uint8_t k = (uint8_t)(wp & 0xFF);
        bool first = !gApp.keys[k]; gApp.keys[k] = true;
        if (!first) return 0;
        if (k == VK_ESCAPE) { gApp.running = false; PostQuitMessage(0); }
        else if (k == VK_TAB) {
            gApp.mouseLook = !gApp.mouseLook; ShowCursor(!gApp.mouseLook);
            if (gApp.mouseLook) {
                RECT rc; GetWindowRect(hwnd, &rc);
                POINT center{(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
                SetCursorPos(center.x, center.y); gApp.lastMouse = center;
            }
        }
        else if (k == '1') loadMapByIndex(0);
        else if (k == '2') loadMapByIndex(1);
        else if (k == '3') loadMapByIndex(2);
        else if (k == '4') loadMapByIndex(3);
        else if (k == 'H') jumpToAirbaseTower();
        else if (k == 'P' && gApp.sim && !gApp.sim->data().pois.empty()) {
            const auto& pois = gApp.sim->data().pois;
            gApp.poiIdx = (gApp.poiIdx + 1) % (int)pois.size();
            gApp.camPos = Vec3(pois[gApp.poiIdx].x, pois[gApp.poiIdx].y, pois[gApp.poiIdx].z) + Vec3(0, 22, -32);
            gApp.targetYaw = pois[gApp.poiIdx].yaw; gApp.targetPitch = -0.22f;
            gApp.statusBanner = "POI: " + pois[gApp.poiIdx].name; gApp.statusTimer = 3.0;
        }
        else if (k == 'C') { gApp.smoothMode = !gApp.smoothMode; gApp.statusBanner = gApp.smoothMode ? "Camera: SMOOTH" : "Camera: DIRECT"; gApp.statusTimer = 2.5; }
        else if (k == 'V') {
            gApp.actorsMoving = !gApp.actorsMoving;
            recordEvent("actors_move", gApp.actorsMoving ? "start" : "freeze", -1, gApp.camPos, Vec3());
            gApp.statusBanner = gApp.actorsMoving ? "ACTORS MOVING!" : "ACTORS FROZEN / PARKED";
            gApp.statusTimer = 3.0;
        }
        else if (k == VK_OEM_4) gApp.fovDeg = std::max(25.0f, gApp.fovDeg - 5.0f);
        else if (k == VK_OEM_6) gApp.fovDeg = std::min(95.0f, gApp.fovDeg + 5.0f);
        else if (k == 'B') demolishSelectedFoundation();
        else if (k == 'M') fireMissile();
        else if (k == 'T' && gApp.sim) {
            gApp.sim->waterSim().triggerWave(12.0f, 25.0f, Vec2(1.0f, 0.0f));
            recordEvent("tsunami", "wave_12m", -1, gApp.camPos, Vec3(1, 0, 0));
            gApp.statusBanner = "TSUNAMI WAVE TRIGGERED!"; gApp.statusTimer = 4.0;
        }
        else if (k == 'N') {
            gApp.todPreset = (gApp.todPreset + 1) % 4;
            const char* names[4] = {"Day", "Golden Sunset", "Night", "Dawn"};
            recordEvent("time_of_day", names[gApp.todPreset], -1, gApp.camPos, Vec3());
            gApp.statusBanner = std::string("Time: ") + names[gApp.todPreset]; gApp.statusTimer = 3.0;
        }
        else if (k == 'G') {
            gApp.stormOn = !gApp.stormOn;
            if (gApp.sim) gApp.sim->waterSim().setRainIntensity(gApp.stormOn ? 1.0f : 0.0f);
            recordEvent("weather", gApp.stormOn ? "storm" : "clear", -1, gApp.camPos, Vec3());
            gApp.statusBanner = gApp.stormOn ? "Weather: STORM" : "Weather: CLEAR"; gApp.statusTimer = 3.0;
        }
        else if (k == VK_F1) spawnActor(true, "F-16C");
        else if (k == VK_F2) spawnActor(true, "B-52H");
        else if (k == VK_F3) spawnActor(true, "P-51D");
        else if (k == VK_F4) spawnActor(false, "Humvee");
        else if (k == VK_F5) spawnActor(false, "BM-21");
        else if (k == VK_F6) spawnActor(false, "PoliceBoat");
        else if (k == 'F') {
            if (gApp.recState == RecState::Idle) {
                gApp.recordedKeys.clear(); gApp.recordedEvents.clear();
                gApp.recState = RecState::Review; gApp.playbackPlaying = false; gApp.playbackTime = 0.0;
            }
            if (gApp.recState == RecState::Review) {
                CamKeyframe mk;
                mk.pos = gApp.camPos; mk.yaw = gApp.yaw; mk.pitch = gApp.pitch; mk.fovDeg = gApp.fovDeg;
                mk.dur = 2.5; mk.cut = false;
                gApp.recordedKeys.push_back(mk);
                rebuildMarkerTimes(gApp.recordedKeys);
                char mbuf[128];
                std::snprintf(mbuf, sizeof(mbuf), "Added Marker #%zu (t=%.1fs, FOV=%.0f) | [SPACE] Play | [K] Cut | [ENTER] Save",
                              gApp.recordedKeys.size(), gApp.recordedKeys.back().t, mk.fovDeg);
                gApp.statusBanner = mbuf; gApp.statusTimer = 6.0;
            }
        }
        else if (k == 'K' && gApp.recState == RecState::Review && gApp.recordedKeys.size() >= 2) {
            auto& mk = gApp.recordedKeys.back();
            mk.cut = !mk.cut;
            rebuildMarkerTimes(gApp.recordedKeys);
            gApp.statusBanner = mk.cut ? "Last Marker set to INSTANT CUT" : "Last Marker set to SMOOTH SPLINE";
            gApp.statusTimer = 3.0;
        }
        else if (k == VK_BACK && gApp.recState == RecState::Review && !gApp.recordedKeys.empty()) {
            gApp.recordedKeys.pop_back();
            rebuildMarkerTimes(gApp.recordedKeys);
            if (gApp.recordedKeys.empty()) gApp.recState = RecState::Idle;
            gApp.statusBanner = "Removed last marker"; gApp.statusTimer = 2.5;
        }
        else if ((k == VK_OEM_MINUS || k == VK_OEM_PLUS) && gApp.recState == RecState::Review && gApp.recordedKeys.size() >= 2) {
            auto& mk = gApp.recordedKeys.back();
            mk.dur = std::clamp(mk.dur + (k == VK_OEM_PLUS ? 0.5 : -0.5), 0.5, 12.0);
            rebuildMarkerTimes(gApp.recordedKeys);
            char mbuf[96]; std::snprintf(mbuf, sizeof(mbuf), "Marker segment time: %.1fs (Total: %.1fs)", mk.dur, gApp.recordedKeys.back().t);
            gApp.statusBanner = mbuf; gApp.statusTimer = 3.0;
        }
        else if (k == 'R') {
            if (gApp.recState == RecState::Idle) {
                gApp.recordedKeys.clear(); gApp.recordedEvents.clear();
                gApp.recTime = 0.0; gApp.recSampleAccum = 0.0;
                gApp.recState = RecState::Recording; gApp.playbackPlaying = false;
                gApp.statusBanner = "RECORDING IN RAM (Not saved) -> [R] Stop & Review"; gApp.statusTimer = 10.0;
            } else if (gApp.recState == RecState::Recording) {
                gApp.recState = RecState::Review; gApp.playbackTime = 0.0; gApp.playbackPlaying = false;
                gApp.statusBanner = "REVIEW: [SPACE] Play | [ENTER] Save Scene | [X] Discard"; gApp.statusTimer = 15.0;
            }
        }
        else if (k == VK_SPACE && gApp.recState == RecState::Review && !gApp.recordedKeys.empty()) {
            gApp.playbackPlaying = !gApp.playbackPlaying;
            if (gApp.playbackPlaying && gApp.playbackTime >= gApp.recordedKeys.back().t) gApp.playbackTime = 0.0;
        }
        else if (k == 'X' && gApp.recState != RecState::Idle) {
            gApp.recordedKeys.clear(); gApp.recordedEvents.clear();
            gApp.recState = RecState::Idle; gApp.playbackPlaying = false;
            gApp.statusBanner = "TAKE DISCARDED -> Ready [R]"; gApp.statusTimer = 4.0;
        }
        else if (k == VK_RETURN && gApp.recState == RecState::Review) saveTakeToJson();
        return 0;
    }
    case WM_KEYUP: gApp.keys[wp & 0xFF] = false; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void stepFrame(float dt) {
    if (gApp.statusTimer > 0.0) gApp.statusTimer -= dt;

    if (gApp.recState == RecState::Review && gApp.playbackPlaying && gApp.recordedKeys.size() >= 2) {
        gApp.playbackTime += dt;
        double dur = gApp.recordedKeys.back().t;
        if (gApp.playbackTime >= dur) { gApp.playbackTime = dur; gApp.playbackPlaying = false; }
        gApp.camPos = evalSplinePos(gApp.recordedKeys, gApp.playbackTime, gApp.yaw, gApp.pitch, gApp.fovDeg);
    } else {
        float lookSmooth = gApp.smoothMode ? (1.0f - std::exp(-14.0f * dt)) : 1.0f;
        gApp.yaw += (gApp.targetYaw - gApp.yaw) * lookSmooth;
        gApp.pitch += (gApp.targetPitch - gApp.pitch) * lookSmooth;
        Vec3 fwd = camForward(gApp.yaw, gApp.pitch);
        Vec3 right = normalize(cross(fwd, Vec3(0, 1, 0)));
        Vec3 move{0, 0, 0};
        if (gApp.keys['W']) move = move + fwd;
        if (gApp.keys['S']) move = move - fwd;
        if (gApp.keys['D']) move = move + right;
        if (gApp.keys['A']) move = move - right;
        if (gApp.keys['E']) move.y += 1.0f;
        if (gApp.keys['Q']) move.y -= 1.0f;
        if (dot(move, move) > 1e-6f) move = normalize(move);
        float spd = gApp.flySpeed * (gApp.keys[VK_SHIFT] ? 3.0f : (gApp.keys[VK_CONTROL] ? 0.25f : 1.0f));
        float posSmooth = gApp.smoothMode ? (1.0f - std::exp(-8.0f * dt)) : 1.0f;
        gApp.camVel = lerp(gApp.camVel, move * spd, posSmooth);
        gApp.camPos = gApp.camPos + gApp.camVel * dt;
    }

    if (gApp.recState == RecState::Recording) {
        gApp.recTime += dt; gApp.recSampleAccum += dt;
        if (gApp.recordedKeys.empty() || gApp.recSampleAccum >= 1.0 / 30.0) {
            gApp.recSampleAccum = 0.0;
            gApp.recordedKeys.push_back({gApp.recTime, gApp.camPos, gApp.yaw, gApp.pitch, 0.0f, gApp.fovDeg});
        }
    }

    if (gApp.sim) {
        gApp.sim->update(dt, gApp.camPos);
        auto& removals = gApp.sim->renderRemovals();
        for (uint64_t k : removals) gApp.chunkGPUs.erase(k);
        removals.clear();

        auto& uploads = gApp.sim->renderUploads();
        for (auto& res : uploads) {
            if (res.empty || res.render.verts.empty() || res.render.idx.empty()) { gApp.chunkGPUs.erase(res.key); continue; }
            ChunkGPU cg;
            cg.opaqueIdx = res.render.opaqueIndexCount ? res.render.opaqueIndexCount : (uint32_t)res.render.idx.size();
            cg.vb = makeBuf(gApp.dev.get(), (UINT)(res.render.verts.size() * sizeof(MeshVertex)), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, res.render.verts.data());
            cg.ib = makeBuf(gApp.dev.get(), (UINT)(res.render.idx.size() * sizeof(uint32_t)), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, res.render.idx.data());
            float vs = gApp.sim->data().manifest.voxelSize;
            Vec3 origin((float)(res.cx * 32) * vs, (float)(res.cy * 32) * vs, (float)(res.cz * 32) * vs);
            float rows[12] = {vs,0,0,origin.x, 0,vs,0,origin.y, 0,0,vs,origin.z};
            cg.inst = makeBuf(gApp.dev.get(), sizeof(rows), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, rows);
            gApp.chunkGPUs[res.key] = std::move(cg);
        }
        uploads.clear();

        for (size_t i = 0; i < gApp.missiles.size();) {
            auto& m = gApp.missiles[i];
            m.life += dt; m.pos = m.pos + m.vel * dt; m.vel.y -= 4.0f * dt;
            float gy = gApp.sim->terrain().height(m.pos.x, m.pos.z);
            bool hit = (m.pos.y <= gy + 0.5f || m.life > 8.0f);
            if (!hit) {
                for (const auto& b : gApp.sim->data().buildings) {
                    if (m.pos.x >= b.x0 && m.pos.x <= b.x1 && m.pos.z >= b.z0 && m.pos.z <= b.z1 && m.pos.y >= b.foundY && m.pos.y <= b.topY) { hit = true; break; }
                }
            }
            if (hit) { gApp.sim->destruction().explode(m.pos, 7.5f, 3.8f); gApp.missiles.erase(gApp.missiles.begin() + (long)i); }
            else ++i;
        }
    }

    if (gApp.actorsMoving) {
        for (auto& a : gApp.actors) {
            a.pos = a.pos + a.vel * dt;
            if (!a.isAircraft && gApp.sim) {
                float gy = gApp.sim->terrain().height(a.pos.x, a.pos.z);
                if (a.kind == "PoliceBoat") gy = std::max(gy, gApp.sim->data().manifest.seaLevel);
                a.pos.y = gy + 0.1f;
            }
        }
    }
}

static void renderFrame() {
    float clearCol[4] = {0.52f, 0.74f, 0.94f, 1.0f};
    Vec3 sunDir{0.45f, 0.80f, 0.35f};
    float ambient = 0.52f;
    if (gApp.todPreset == 1) { clearCol[0]=0.88f; clearCol[1]=0.58f; clearCol[2]=0.42f; sunDir={0.85f,0.22f,0.45f}; }
    else if (gApp.todPreset == 2) { clearCol[0]=0.05f; clearCol[1]=0.07f; clearCol[2]=0.14f; sunDir={0.2f,0.7f,0.2f}; ambient=0.28f; }
    else if (gApp.todPreset == 3) { clearCol[0]=0.74f; clearCol[1]=0.68f; clearCol[2]=0.76f; sunDir={-0.8f,0.25f,0.4f}; }
    if (gApp.stormOn) { clearCol[0]*=0.45f; clearCol[1]*=0.48f; clearCol[2]*=0.55f; }
    sunDir = normalize(sunDir);

    ID3D11RenderTargetView* rtvs[] = {gApp.rtv.get()};
    gApp.ctx->OMSetRenderTargets(1, rtvs, gApp.dsv.get());
    gApp.ctx->ClearRenderTargetView(gApp.rtv.get(), clearCol);
    gApp.ctx->ClearDepthStencilView(gApp.dsv.get(), D3D11_CLEAR_DEPTH, 0.0f, 0);
    D3D11_VIEWPORT vp{0, 0, (float)gApp.width, (float)gApp.height, 0.0f, 1.0f};
    gApp.ctx->RSSetViewports(1, &vp);

    Vec3 fwd = camForward(gApp.yaw, gApp.pitch);
    Mat4 view = Mat4::lookAt(gApp.camPos, gApp.camPos + fwd, Vec3(0, 1, 0));
    float aspect = (float)gApp.width / std::max(1, gApp.height);
    Mat4 proj = Mat4::perspectiveReverseZ(gApp.fovDeg * 3.14159265f / 180.0f, aspect, 0.25f);
    Mat4 viewProj = proj * view;

    DirectorCB cb{};
    std::memcpy(cb.viewProj, viewProj.m, 64);
    cb.sunDir[0]=sunDir.x; cb.sunDir[1]=sunDir.y; cb.sunDir[2]=sunDir.z; cb.sunDir[3]=ambient;
    cb.fogColor[0]=clearCol[0]; cb.fogColor[1]=clearCol[1]; cb.fogColor[2]=clearCol[2]; cb.fogColor[3]=0.00045f;
    cb.camPos[0]=gApp.camPos.x; cb.camPos[1]=gApp.camPos.y; cb.camPos[2]=gApp.camPos.z; cb.camPos[3]=0.58f;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(gApp.ctx->Map(gApp.cbDir.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, &cb, sizeof(cb)); gApp.ctx->Unmap(gApp.cbDir.get(), 0);
    }

    ID3D11Buffer* cbs[] = {gApp.cbDir.get(), gApp.cbPal.get(), gApp.cbModel.get()};
    gApp.ctx->VSSetConstantBuffers(0, 3, cbs);
    gApp.ctx->PSSetConstantBuffers(0, 3, cbs);
    gApp.ctx->OMSetDepthStencilState(gApp.dsState.get(), 0);
    gApp.ctx->OMSetBlendState(gApp.bsOpaque.get(), nullptr, 0xFFFFFFFF);
    gApp.ctx->RSSetState(gApp.rsCull.get());
    gApp.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    if (gApp.sim) {
        // 1. Terrain
        gApp.ctx->IASetInputLayout(gApp.ilTerrain.get());
        gApp.ctx->VSSetShader(gApp.vsTerrain.get(), nullptr, 0);
        gApp.ctx->PSSetShader(gApp.psTerrain.get(), nullptr, 0);
        int tps = gApp.sim->terrain().tilesPerSide(), ctxT, ctzT;
        gApp.sim->terrain().tileOf(gApp.camPos.x, gApp.camPos.z, ctxT, ctzT);
        for (int tz = std::max(0, ctzT - 12); tz <= std::min(tps - 1, ctzT + 12); ++tz) {
            for (int tx = std::max(0, ctxT - 12); tx <= std::min(tps - 1, ctxT + 12); ++tx) {
                uint64_t key = ((uint64_t)(uint32_t)tx << 32) | (uint32_t)tz;
                uint32_t ver = gApp.sim->terrain().tileVersion(tx, tz);
                auto it = gApp.tileGPUs.find(key);
                if (it == gApp.tileGPUs.end() || it->second.version != ver) {
                    std::vector<TerrainVertex> tv; std::vector<uint32_t> ti;
                    gApp.sim->terrain().buildTileMesh(tx, tz, 4, tv, ti);
                    if (!tv.empty() && !ti.empty()) {
                        std::vector<TerrainGpuVert> gv(tv.size());
                        for (size_t i = 0; i < tv.size(); ++i)
                            gv[i] = {tv[i].x, tv[i].y, tv[i].z, tv[i].nx/127.0f, tv[i].ny/127.0f, tv[i].nz/127.0f, tv[i].surface};
                        TerrainTileGPU tg;
                        tg.vb = makeBuf(gApp.dev.get(), (UINT)(gv.size()*sizeof(TerrainGpuVert)), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, gv.data());
                        tg.ib = makeBuf(gApp.dev.get(), (UINT)(ti.size()*sizeof(uint32_t)), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, ti.data());
                        tg.idxCount = (uint32_t)ti.size(); tg.version = ver;
                        gApp.tileGPUs[key] = std::move(tg); it = gApp.tileGPUs.find(key);
                    }
                }
                if (it != gApp.tileGPUs.end() && it->second.vb && it->second.ib) {
                    UINT stride = sizeof(TerrainGpuVert), off = 0; ID3D11Buffer* vb = it->second.vb.get();
                    gApp.ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
                    gApp.ctx->IASetIndexBuffer(it->second.ib.get(), DXGI_FORMAT_R32_UINT, 0);
                    gApp.ctx->DrawIndexed(it->second.idxCount, 0, 0);
                }
            }
        }

        // 2. Real Detailed Voxel Chunks & Dynamic Collapsing Bodies
        gApp.ctx->IASetInputLayout(gApp.ilVoxel.get());
        gApp.ctx->VSSetShader(gApp.vsVoxel.get(), nullptr, 0);
        gApp.ctx->PSSetShader(gApp.psVoxel.get(), nullptr, 0);
        for (const auto& kv : gApp.chunkGPUs) {
            const auto& cg = kv.second;
            if (!cg.vb || !cg.ib || !cg.inst || cg.opaqueIdx == 0) continue;
            ID3D11Buffer* vbs[2] = {cg.vb.get(), cg.inst.get()};
            UINT strides[2] = {sizeof(MeshVertex), 48}, offs[2] = {0, 0};
            gApp.ctx->IASetVertexBuffers(0, 2, vbs, strides, offs);
            gApp.ctx->IASetIndexBuffer(cg.ib.get(), DXGI_FORMAT_R32_UINT, 0);
            gApp.ctx->DrawIndexedInstanced(cg.opaqueIdx, 1, 0, 0, 0);
        }
        for (const auto& bp : gApp.sim->destruction().bodies()) {
            const auto& b = *bp.second;
            if (!b.active || b.mesh.verts.empty() || b.mesh.idx.empty()) continue;
            Mat4 m4 = b.modelInterpolated(1.0f);
            float rows[12] = {m4.at(0,0),m4.at(0,1),m4.at(0,2),m4.at(0,3), m4.at(1,0),m4.at(1,1),m4.at(1,2),m4.at(1,3), m4.at(2,0),m4.at(2,1),m4.at(2,2),m4.at(2,3)};
            ComPtr<ID3D11Buffer> vb = makeBuf(gApp.dev.get(), (UINT)(b.mesh.verts.size()*sizeof(MeshVertex)), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, b.mesh.verts.data());
            ComPtr<ID3D11Buffer> ib = makeBuf(gApp.dev.get(), (UINT)(b.mesh.idx.size()*sizeof(uint32_t)), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, b.mesh.idx.data());
            ComPtr<ID3D11Buffer> inst = makeBuf(gApp.dev.get(), sizeof(rows), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, rows);
            ID3D11Buffer* vbs[2] = {vb.get(), inst.get()};
            UINT strides[2] = {sizeof(MeshVertex), 48}, offs[2] = {0, 0};
            gApp.ctx->IASetVertexBuffers(0, 2, vbs, strides, offs);
            gApp.ctx->IASetIndexBuffer(ib.get(), DXGI_FORMAT_R32_UINT, 0);
            gApp.ctx->DrawIndexedInstanced((UINT)b.mesh.idx.size(), 1, 0, 0, 0);
        }

        // 3. Real 3D Smooth Meshes for Aircraft & Vehicles!
        gApp.ctx->IASetInputLayout(gApp.ilSmooth.get());
        gApp.ctx->VSSetShader(gApp.vsSmooth.get(), nullptr, 0);
        gApp.ctx->PSSetShader(gApp.psSmooth.get(), nullptr, 0);
        for (const auto& a : gApp.actors) {
            Mat4 base = Mat4::translation(a.pos) * Mat4::rotationY(a.yaw);
            if (a.isAircraft && a.acIndex >= 0 && a.acIndex < (int)gApp.acParts.size()) {
                const auto& P = gApp.acParts[a.acIndex];
                drawSmoothMesh(P.fuselage, base);
                drawSmoothMesh(P.canopy, base, {0.5f,0.75f,0.95f}, 0.8f);
                drawSmoothMesh(P.nacelle, base);
                drawSmoothMesh(P.nozzle, base);
                drawSmoothMesh(P.spinner, base);
                drawSmoothMesh(P.pylon, base);
                for (const auto& pan : P.panels) {
                    drawSmoothMesh(pan.fixed, base);
                    drawSmoothMesh(pan.moving, base);
                }
            } else if (!a.isAircraft) {
                if (const CookedAsset* ca = gApp.modelPak.find(a.vehRole.c_str())) {
                    if (ca->hasArticulated && ca->chassisMesh >= 0) {
                        drawSmoothMesh(ca->chassisMesh, base);
                        for (const auto& w : ca->wheels) {
                            drawSmoothMesh(w.mesh, base * Mat4::translation(w.center));
                        }
                        if (ca->turretBaseMesh >= 0) drawSmoothMesh(ca->turretBaseMesh, base * Mat4::translation(ca->turretPivot));
                        if (ca->launcherPodMesh >= 0) drawSmoothMesh(ca->launcherPodMesh, base * Mat4::translation(ca->podPivot));
                    } else if (ca->lodMesh[0] >= 0) {
                        drawSmoothMesh(ca->lodMesh[0], base);
                    }
                }
            }
        }

        // 4. Far LOD Buildings (> 145m from camera ONLY, so nearby voxel buildings are NEVER covered!) + Missiles
        std::vector<CubeInstGPU> cubes;
        const auto& lods = gApp.sim->data().lodBoxes;
        const auto& pal = gApp.sim->data().palette;
        cubes.reserve(2048);
        for (const auto& lb : lods) {
            float px = 0.5f * (lb.min[0] + lb.max[0]), py = 0.5f * (lb.min[1] + lb.max[1]), pz = 0.5f * (lb.min[2] + lb.max[2]);
            float dx = px - gApp.camPos.x, dz = pz - gApp.camPos.z;
            if (dx * dx + dz * dz < 145.0f * 145.0f) continue; // Only draw LODs far away!
            const auto& pe = pal[lb.palette];
            cubes.push_back({px, py, pz, 0,0,0,1,
                std::max(0.2f, 0.5f*(lb.max[0]-lb.min[0])), std::max(0.2f, 0.5f*(lb.max[1]-lb.min[1])), std::max(0.2f, 0.5f*(lb.max[2]-lb.min[2])),
                pe.r/255.0f, pe.g/255.0f, pe.b/255.0f, 1.0f});
        }
        if (!gApp.playbackPlaying && !gApp.recordedKeys.empty()) {
            for (const auto& mk : gApp.recordedKeys) {
                // Bright yellow/red marker cube + tall thin beacon so you never lose it!
                cubes.push_back({mk.pos.x, mk.pos.y, mk.pos.z, 0,0,0,1, 0.7f,0.7f,0.7f,
                                 1.0f, mk.cut ? 0.15f : 0.88f, 0.10f, 1.0f});
                cubes.push_back({mk.pos.x, mk.pos.y, mk.pos.z, 0,0,0,1, 0.12f,4.0f,0.12f,
                                 1.0f, mk.cut ? 0.2f : 0.92f, 0.15f, 1.0f});
            }
            if (gApp.recordedKeys.size() >= 2) {
                double tot = gApp.recordedKeys.back().t;
                int steps = std::min(400, std::max(24, (int)(tot * 10.0)));
                for (int s = 0; s <= steps; ++s) {
                    double tt = tot * (double)s / (double)steps;
                    float dy, dp, df;
                    Vec3 sp = evalSplinePos(gApp.recordedKeys, tt, dy, dp, df);
                    cubes.push_back({sp.x, sp.y, sp.z, 0,0,0,1, 0.24f,0.24f,0.24f, 0.10f,0.95f,1.0f,1.0f});
                }
            }
            // Live preview dots from last marker toward camera so you immediately see it after pressing [F]
            Vec3 lastP = gApp.recordedKeys.back().pos;
            Vec3 previewEnd = gApp.camPos + camForward(gApp.yaw, gApp.pitch) * 2.5f;
            for (int s = 1; s <= 12; ++s) {
                Vec3 p = lerp(lastP, previewEnd, (float)s / 12.0f);
                cubes.push_back({p.x, p.y, p.z, 0,0,0,1, 0.14f,0.14f,0.14f, 0.4f,1.0f,0.5f,1.0f});
            }
        }
        for (const auto& ms : gApp.missiles) {
            cubes.push_back({ms.pos.x, ms.pos.y, ms.pos.z, 0,0,0,1, 0.45f,0.45f,1.2f, 1.0f,0.35f,0.05f,1.0f});
        }
        if (!cubes.empty()) {
            gApp.ctx->RSSetState(gApp.rsNoCull.get());
            uploadDyn(gApp.dev.get(), gApp.ctx.get(), gApp.dynCubeInstVB, gApp.dynCubeCap, D3D11_BIND_VERTEX_BUFFER, cubes.data(), (UINT)(cubes.size()*sizeof(CubeInstGPU)));
            gApp.ctx->IASetInputLayout(gApp.ilCube.get());
            gApp.ctx->VSSetShader(gApp.vsCube.get(), nullptr, 0);
            gApp.ctx->PSSetShader(gApp.psCube.get(), nullptr, 0);
            ID3D11Buffer* vbs[2] = {gApp.unitCubeVB.get(), gApp.dynCubeInstVB.get()};
            UINT strides[2] = {sizeof(CubeVert), sizeof(CubeInstGPU)}, offs[2] = {0, 0};
            gApp.ctx->IASetVertexBuffers(0, 2, vbs, strides, offs);
            gApp.ctx->IASetIndexBuffer(gApp.unitCubeIB.get(), DXGI_FORMAT_R16_UINT, 0);
            gApp.ctx->DrawIndexedInstanced(36, (UINT)cubes.size(), 0, 0, 0);
        }

        // 5. Selection Highlight & Water
        gApp.ctx->OMSetBlendState(gApp.bsAlpha.get(), nullptr, 0xFFFFFFFF);
        gApp.ctx->OMSetDepthStencilState(gApp.dsNoWrite.get(), 0);
        gApp.ctx->RSSetState(gApp.rsNoCull.get());

        if (gApp.selectedBuildingIdx >= 0 && gApp.selectedBuildingIdx < (int)gApp.sim->data().buildings.size()) {
            const auto& b = gApp.sim->data().buildings[gApp.selectedBuildingIdx];
            CubeInstGPU sel{0.5f*(b.x0+b.x1), 0.5f*(b.foundY+b.topY), 0.5f*(b.z0+b.z1), 0,0,0,1,
                0.5f*(b.x1-b.x0)+0.4f, 0.5f*(b.topY-b.foundY)+0.4f, 0.5f*(b.z1-b.z0)+0.4f, 1.0f,0.42f,0.08f,0.28f};
            uploadDyn(gApp.dev.get(), gApp.ctx.get(), gApp.dynCubeInstVB, gApp.dynCubeCap, D3D11_BIND_VERTEX_BUFFER, &sel, sizeof(sel));
            gApp.ctx->IASetInputLayout(gApp.ilCube.get());
            gApp.ctx->VSSetShader(gApp.vsCube.get(), nullptr, 0);
            gApp.ctx->PSSetShader(gApp.psCube.get(), nullptr, 0);
            ID3D11Buffer* vbs[2] = {gApp.unitCubeVB.get(), gApp.dynCubeInstVB.get()};
            UINT strides[2] = {sizeof(CubeVert), sizeof(CubeInstGPU)}, offs[2] = {0, 0};
            gApp.ctx->IASetVertexBuffers(0, 2, vbs, strides, offs);
            gApp.ctx->IASetIndexBuffer(gApp.unitCubeIB.get(), DXGI_FORMAT_R16_UINT, 0);
            gApp.ctx->DrawIndexedInstanced(36, 1, 0, 0, 0);
        }

        if (gApp.allMaps[gApp.activeMapIdx].hasWater) {
            float sea = gApp.sim->data().manifest.seaLevel;
            WaterVertGPU seaQuad[4] = {
                {gApp.camPos.x-2500,sea,gApp.camPos.z-2500,0,1,0}, {gApp.camPos.x+2500,sea,gApp.camPos.z-2500,0,1,0},
                {gApp.camPos.x+2500,sea,gApp.camPos.z+2500,0,1,0}, {gApp.camPos.x-2500,sea,gApp.camPos.z+2500,0,1,0}
            };
            uint32_t seaIdx[6] = {0,1,2,0,2,3};
            uploadDyn(gApp.dev.get(), gApp.ctx.get(), gApp.dynWaterVB, gApp.dynWaterVCap, D3D11_BIND_VERTEX_BUFFER, seaQuad, sizeof(seaQuad));
            uploadDyn(gApp.dev.get(), gApp.ctx.get(), gApp.dynWaterIB, gApp.dynWaterICap, D3D11_BIND_INDEX_BUFFER, seaIdx, sizeof(seaIdx));
            gApp.ctx->IASetInputLayout(gApp.ilWater.get());
            gApp.ctx->VSSetShader(gApp.vsWater.get(), nullptr, 0);
            gApp.ctx->PSSetShader(gApp.psWater.get(), nullptr, 0);
            UINT st = sizeof(WaterVertGPU), of = 0; ID3D11Buffer* vb = gApp.dynWaterVB.get();
            gApp.ctx->IASetVertexBuffers(0, 1, &vb, &st, &of);
            gApp.ctx->IASetIndexBuffer(gApp.dynWaterIB.get(), DXGI_FORMAT_R32_UINT, 0);
            gApp.ctx->DrawIndexed(6, 0, 0);

            std::vector<WaterSimVertex> wv; std::vector<uint32_t> wi;
            gApp.sim->waterSim().buildRenderMesh(wv, wi);
            if (!wv.empty() && !wi.empty()) {
                std::vector<WaterVertGPU> wg(wv.size());
                for (size_t i = 0; i < wv.size(); ++i) wg[i] = {wv[i].pos[0],wv[i].pos[1],wv[i].pos[2],wv[i].norm[0],wv[i].norm[1],wv[i].norm[2]};
                uploadDyn(gApp.dev.get(), gApp.ctx.get(), gApp.dynWaterVB, gApp.dynWaterVCap, D3D11_BIND_VERTEX_BUFFER, wg.data(), (UINT)(wg.size()*sizeof(WaterVertGPU)));
                uploadDyn(gApp.dev.get(), gApp.ctx.get(), gApp.dynWaterIB, gApp.dynWaterICap, D3D11_BIND_INDEX_BUFFER, wi.data(), (UINT)(wi.size()*sizeof(uint32_t)));
                ID3D11Buffer* wvb = gApp.dynWaterVB.get();
                gApp.ctx->IASetVertexBuffers(0, 1, &wvb, &st, &of);
                gApp.ctx->IASetIndexBuffer(gApp.dynWaterIB.get(), DXGI_FORMAT_R32_UINT, 0);
                gApp.ctx->DrawIndexed((UINT)wi.size(), 0, 0);
            }
        }
    }

    // 6. 2D HUD
    gApp.uiVerts.clear();
    pushRect(12, 12, 580, 88, 0.06f, 0.08f, 0.12f, 0.82f);
    char line1[160], line2[160];
    std::snprintf(line1, sizeof(line1), "SINK DIRECTOR | MAP: %s | FPS: %.0f | SCENE %02d | ACTORS: %s",
                  gApp.allMaps.empty() ? "NONE" : gApp.allMaps[gApp.activeMapIdx].id.c_str(),
                  gApp.fps, gApp.nextSceneNumber, gApp.actorsMoving ? "MOVING" : "PARKED");
    std::snprintf(line2, sizeof(line2), "POS: (%.0f, %.0f, %.0f) | SPD: %.0f | FOV: %.0f | %s",
                  gApp.camPos.x, gApp.camPos.y, gApp.camPos.z, gApp.flySpeed, gApp.fovDeg, gApp.smoothMode ? "SMOOTH" : "DIRECT");
    pushText(22, 22, 2.0f, line1, 0.96f, 0.48f, 0.12f);
    pushText(22, 46, 2.0f, line2, 0.90f, 0.94f, 0.98f);
    pushText(22, 70, 2.0f, "[1]CITY [2]DESERT [3]REFINERY [4]TUTORIAL | [H]TOWER [P]POI [V]MOVE/FREEZE", 0.65f, 0.78f, 0.92f);

    float rx = (float)gApp.width - 370.0f;
    if (gApp.recState == RecState::Recording) {
        pushRect(rx, 12, 358, 64, 0.45f, 0.05f, 0.05f, 0.90f);
        char recBuf[128]; std::snprintf(recBuf, sizeof(recBuf), "REC IN RAM: %.1fS (%zu KEYS)", gApp.recTime, gApp.recordedKeys.size());
        pushText(rx + 14, 24, 2.0f, recBuf, 1.0f, 0.35f, 0.35f);
        pushText(rx + 14, 48, 1.8f, "[R] STOP & REVIEW  [X] DISCARD", 1.0f, 0.92f, 0.92f);
    } else if (gApp.recState == RecState::Review) {
        pushRect(rx, 12, 358, 92, 0.08f, 0.28f, 0.14f, 0.92f);
        char revBuf[128]; std::snprintf(revBuf, sizeof(revBuf), "PATH: %zu POINTS | %.1f SEC",
                      gApp.recordedKeys.size(), gApp.recordedKeys.empty() ? 0.0 : gApp.recordedKeys.back().t);
        pushText(rx + 14, 22, 2.0f, revBuf, 0.45f, 1.0f, 0.55f);
        pushText(rx + 14, 46, 1.8f, "[F] ADD NEXT POINT  [BKSP] UNDO", 0.95f, 1.0f, 0.95f);
        pushText(rx + 14, 66, 1.8f, "[SPACE] PLAY  [ENTER] SAVE  [X] CLEAR", 0.95f, 1.0f, 0.95f);
        pushText(rx + 14, 84, 1.6f, "[-/+] TIME  [K] INSTANT CUT", 0.75f, 0.95f, 0.80f);
    } else {
        pushRect(rx, 12, 358, 48, 0.06f, 0.08f, 0.12f, 0.80f);
        pushText(rx + 14, 28, 1.8f, "[F] ADD MARKER | [R] LIVE REC", 0.85f, 0.90f, 0.95f);
    }

    float cx = gApp.width * 0.5f, cy = gApp.height * 0.5f;
    pushRect(cx - 8, cy - 1, 16, 2, 1, 1, 1, 0.7f); pushRect(cx - 1, cy - 8, 2, 16, 1, 1, 1, 0.7f);

    float by = (float)gApp.height - 82.0f;
    pushRect(12, by, (float)gApp.width - 24.0f, 70, 0.06f, 0.08f, 0.12f, 0.82f);
    if (gApp.statusTimer > 0.0) pushText(22, by + 10, 2.0f, gApp.statusBanner, 1.0f, 0.78f, 0.25f);
    pushText(22, by + 34, 1.8f, "L-CLICK: SELECT BLDG | [B] DEMOLISH | [V] MOVE/FREEZE ACTORS | [M] MISSILE | [T] TSUNAMI", 0.85f, 0.90f, 0.95f);
    pushText(22, by + 52, 1.8f, "[F]MARKER [K]CUT [-/+]TIME [BKSP]UNDO | F1-F3:AIR F4-F6:VEH | R-DRAG/TAB:FLY [/]:FOV", 0.70f, 0.82f, 0.94f);

    if (!gApp.uiVerts.empty()) {
        gApp.ctx->OMSetDepthStencilState(gApp.dsOff.get(), 0);
        gApp.ctx->OMSetBlendState(gApp.bsAlpha.get(), nullptr, 0xFFFFFFFF);
        gApp.ctx->RSSetState(gApp.rsNoCull.get());
        uploadDyn(gApp.dev.get(), gApp.ctx.get(), gApp.uiVB, gApp.uiCap, D3D11_BIND_VERTEX_BUFFER,
                  gApp.uiVerts.data(), (UINT)(gApp.uiVerts.size() * sizeof(UiVert2D)));
        gApp.ctx->IASetInputLayout(gApp.ilUi.get());
        gApp.ctx->VSSetShader(gApp.vsUi.get(), nullptr, 0);
        gApp.ctx->PSSetShader(gApp.psUi.get(), nullptr, 0);
        UINT st = sizeof(UiVert2D), of = 0; ID3D11Buffer* uvb = gApp.uiVB.get();
        gApp.ctx->IASetVertexBuffers(0, 1, &uvb, &st, &of);
        gApp.ctx->Draw((UINT)gApp.uiVerts.size(), 0);
    }
    gApp.swap->Present(1, 0);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int) {
    logInit("sink_director.log");
    gApp.settings.load("settings.ini");
    gApp.catalog.scan("maps", "world", "world_save");
    for (const auto& m : gApp.catalog.maps()) if (m.dataAvailable) gApp.allMaps.push_back(m);
    if (const auto* tut = gApp.catalog.find("proving_ground")) if (tut->dataAvailable) gApp.allMaps.push_back(*tut);

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc; wc.hInstance = hInst; wc.lpszClassName = L"SINKDirectorClass"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    RECT rc{0, 0, gApp.width, gApp.height}; AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    gApp.hwnd = CreateWindowW(wc.lpszClassName, L"SINK Director v2 - Real Meshes & Voxel Clarity",
                              WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                              rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, hInst, nullptr);
    if (!gApp.hwnd || !initD3D11(gApp.hwnd)) {
        MessageBoxW(nullptr, L"Failed to initialize D3D11.", L"SINK Director", MB_ICONERROR); return 1;
    }

    loadRealAssets();
    if (!gApp.allMaps.empty()) loadMapByIndex(0);
    else { gApp.statusBanner = "ERROR: Put SINK_Director.exe inside your ArchGame folder!"; gApp.statusTimer = 60.0; }

    auto prev = std::chrono::steady_clock::now();
    MSG msg{};
    while (gApp.running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg); DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) gApp.running = false;
        }
        if (!gApp.running) break;
        auto now = std::chrono::steady_clock::now();
        float dt = std::clamp(std::chrono::duration<float>(now - prev).count(), 0.001f, 0.05f);
        prev = now; gApp.fps = gApp.fps * 0.9f + (1.0f / dt) * 0.1f;
        stepFrame(dt);
        renderFrame();
    }
    gApp.sim.reset();
    return 0;
}
#endif
