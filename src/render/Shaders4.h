// Phase 4 HLSL: shadow-map passes and compute shaders (sky LUT, volumetric
// clouds, FFT ocean, GTAO, TAA, exposure adaptation). Compiled together with
// shaders::kCommon.
#pragma once

namespace ag {
namespace shaders {

// ----------------------------------------------------------- shadow maps --
inline const char* kShadow = R"HLSL(
cbuffer ShadowCB : register(b4) { float4x4 gLightVP; };
struct VoxIn { uint4 pos : POS; float4 r0 : INST0; float4 r1 : INST1; float4 r2 : INST2; };
float4 VSVoxel(VoxIn i) : SV_Position {
    float4 p = float4((float3)i.pos.xyz, 1);
    return mul(gLightVP, float4(dot(i.r0, p), dot(i.r1, p), dot(i.r2, p), 1));
}
struct TerIn { float3 pos : POSITION; uint4 nrm : NORMAL; float4 extra : EXTRA; };
float4 VSTerrain(TerIn i) : SV_Position { return mul(gLightVP, float4(i.pos, 1)); }
struct CubeIn { float3 corner : POSITION; float3 nrm : NORMAL; float3 p : IPOS; float4 q : IROT; float3 h : IHALF; float4 color : ICOLOR; uint flags : IFLAGS; };
float4 VSCube(CubeIn i) : SV_Position {
    float3 v = i.corner * i.h;
    float3 t = 2 * cross(i.q.xyz, v);
    float3 wp = i.p + v + i.q.w * t + cross(i.q.xyz, t);
    return mul(gLightVP, float4(wp, 1));
}
struct LodIn { float3 pos : POSITION; float4 nrm : NORMAL; float4 color : COLOR; };
float4 VSLod(LodIn i) : SV_Position { return mul(gLightVP, float4(i.pos, 1)); }
struct MeshSIn { float3 pos : POSITION; float3 nrm : NORMAL; float4 color : COLOR; float4 r0 : INST0; float4 r1 : INST1; float4 r2 : INST2; float4 tint : ITINT; float4 extra : IEXTRA; };
float4 VSMesh(MeshSIn i) : SV_Position {
    float4 p = float4(i.pos, 1);
    return mul(gLightVP, float4(dot(i.r0, p), dot(i.r1, p), dot(i.r2, p), 1));
}
)HLSL";

// ------------------------------------------------------------- meshes --
// Instanced smooth meshes: beach scatter (shells, pebbles, seaweed...) and aircraft parts.
// Vertex colour alpha = glossiness. Instance: 3x4 model rows, tint (rgb, emissive), extra (alpha).
inline const char* kMesh = R"HLSL(
struct MeshIn { float3 pos : POSITION; float3 nrm : NORMAL; float4 color : COLOR; float4 r0 : INST0; float4 r1 : INST1; float4 r2 : INST2; float4 tint : ITINT; float4 extra : IEXTRA; };
struct MOut { float4 pos : SV_Position; float3 wp : WPOS; float3 n : NORMAL; float4 col : COLOR; float4 tint : TINT; float4 extra : EXTRA; };
MOut VSMain(MeshIn i) {
    MOut o;
    float4 p = float4(i.pos, 1);
    o.wp = float3(dot(i.r0, p), dot(i.r1, p), dot(i.r2, p));
    float4 nn = float4(i.nrm, 0);
    o.n = normalize(float3(dot(i.r0, nn), dot(i.r1, nn), dot(i.r2, nn)));
    o.pos = mul(gViewProj, float4(o.wp, 1));
    o.col = i.color;
    o.tint = i.tint;
    o.extra = i.extra;
    return o;
}
float4 PSMain(MOut i, bool front : SV_IsFrontFace) : SV_Target {
    float3 n = normalize(i.n) * (front ? 1 : -1);
    float3 albedo = i.col.rgb * i.tint.rgb;
    float gloss = i.col.a;
    float3 vdir = normalize(i.wp - gCamPos.xyz);
    float3 L = normalize(gSunDir.xyz);
    float3 col = shade(albedo, n, 1, i.wp);
    float sh = shadowFactor(i.wp, n) * cloudShadow(i.wp);
    float3 h = normalize(L - vdir);
    float sp = lerp(16, 300, gloss);
    col += gSunColor.rgb * pow(saturate(dot(n, h)), sp) * gloss * 0.6 * sh;
    float F = 0.04 + 0.96 * pow(1 - saturate(dot(-vdir, n)), 5);
    col += skyRadiance(reflect(vdir, n), (1 - gloss) * 6) * F * gloss * 0.8;
    col += albedo * i.tint.w;   // emissive (lights, afterburner, hot exhaust)
    float outAlpha = i.extra.x;
    if (outAlpha < 0.99) {
        float3 glassRefl = skyRadiance(reflect(vdir, n), 0.15);
        float3 glassBase = col * 0.45 + float3(0.18, 0.28, 0.36);
        col = lerp(glassBase, glassRefl * 1.15, saturate(F * 1.25));
        col += gSunColor.rgb * pow(saturate(dot(n, h)), 260) * 1.1 * sh;
        outAlpha = saturate(outAlpha + F * 0.42);
    }
    col = applyFog(col, i.wp);
    return float4(col, outAlpha);
}
)HLSL";

// ------------------------------------------------------- atmosphere LUT --
// Single scattering (Rayleigh + Mie) for every view direction, for the sun and
// the moon, from the camera height. 256x128 lat-long with horizon detail.
inline const char* kSkyLut = R"HLSL(
RWTexture2D<float4> gOut : register(u0);
static const float Re = 6360e3, Ra = 6460e3, HR = 8000, HM = 1200, G = 0.76;
static const float3 BR = float3(5.8e-6, 13.5e-6, 33.1e-6);
static const float BM = 21e-6;
float raySphere(float3 o, float3 d, float r) {
    float b = dot(o, d), c = dot(o, o) - r * r, h = b * b - c;
    float sh = sqrt(max(h, 0));
    float t1 = -b - sh, t2 = -b + sh;
    return h < 0 ? -1 : (t1 > 0 ? t1 : t2);   // single exit (keeps callers' [unroll] loops portable)
}
float2 opticalToTop(float3 p, float3 d) {
    float t = raySphere(p, d, Ra);
    float2 od = 0;
    float ds = t / 6;
    [unroll] for (int k = 0; k < 6; ++k) {
        float h = length(p + d * ds * (k + 0.5)) - Re;
        od += float2(exp(-h / HR), exp(-h / HM)) * ds;
    }
    return od;
}
float3 scatter(float3 o, float3 d, float3 L, float steps) {
    float tTop = raySphere(o, d, Ra);
    float tGround = raySphere(o, d, Re);
    float tEnd = (tGround > 0) ? tGround : tTop;
    float ds = tEnd / steps;
    float2 odView = 0;
    float3 sumR = 0, sumM = 0;
    [loop] for (float k = 0; k < steps; k += 1) {
        float3 p = o + d * ds * (k + 0.5);
        float h = length(p) - Re;
        float2 dens = float2(exp(-h / HR), exp(-h / HM)) * ds;
        odView += dens;
        bool earthShadow = raySphere(p, L, Re) > 0 && dot(normalize(p), L) < 0;
        if (!earthShadow) {   // (no 'continue': keeps the inner [unroll] free of jumps)
            float2 odL = opticalToTop(p, L);
            float3 att = exp(-(BR * (odView.x + odL.x) + BM * 1.1 * (odView.y + odL.y)));
            sumR += dens.x * att;
            sumM += dens.y * att;
        }
    }
    float mu = dot(d, L);
    float pr = 3.0 / (16 * 3.14159) * (1 + mu * mu);
    float pm = 3.0 / (8 * 3.14159) * ((1 - G * G) * (1 + mu * mu)) / ((2 + G * G) * pow(abs(1 + G * G - 2 * G * mu), 1.5));
    return sumR * BR * pr + sumM * BM * pm;
}
[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint w = gDispatch.x, h = gDispatch.y;   // output size (DispatchCB, b5)
    if (id.x >= w || id.y >= h) return;
    float u = (id.x + 0.5) / w, v = 1 - (id.y + 0.5) / h;
    float az = (u - 0.5) * 2 * PI;
    float s = v * 2 - 1;
    float el = sign(s) * s * s * PI * 0.5;
    float3 d = float3(cos(el) * cos(az), sin(el), cos(el) * sin(az));
    float3 o = float3(0, Re + max(gCamPos.y, 2) , 0);
    float steps = gPass.x > 0 ? gPass.x : 16;
    float3 c = scatter(o, d, normalize(gPass2.xyz), steps) * gAtmos.x;
    c += scatter(o, d, normalize(gMoonDir.xyz), 8) * gAtmos.y;
    c += float3(0.0004, 0.0007, 0.0014);   // airglow / light pollution floor at night
    gOut[id.xy] = float4(c, 1);
}
)HLSL";

// ------------------------------------------------------ volumetric clouds --
inline const char* kClouds = R"HLSL(
Texture2D gDepthIn : register(t3);
RWTexture2D<float4> gOut : register(u0);
static const float kBottom = 1400, kTop = 4600;
// Cloud density. wm = weather at this column (coverage, type, cirrus). Stratus: thin flat
// layers; cumulus: flat bases, tall rounded towers. Two incommensurate, rotated, domain-warped
// samples of the 3D noise (no visible repetition), drifting with the wind and slowly evolving.
float density(float3 p, float3 wm, bool detail) {
    float2 wo = cloudWind();
    float3 pw = float3(p.x - wo.x, p.y, p.z - wo.y);
    float type = wm.y;
    float top = lerp(kBottom + 650, kTop, type);
    float h = (p.y - kBottom) / (top - kBottom);
    if (h <= 0 || h >= 1) return 0;
    float shapeC = saturate(h * 7) * saturate((1 - h) * 1.7) * (1 - 0.35 * h);
    float shapeS = saturate(h * 9) * saturate((1 - h) * 5);
    float shape = lerp(shapeS, shapeC, type);
    float s = 1.0 / max(gCloud2.x, 0.1);
    float ev = gCloud2.w * 0.0006;
    float3 q1 = pw * (0.00016 * s) + float3(0, ev, 0);
    float4 n1 = gCloudNoise.SampleLevel(gLinearWrap, q1, 0);
    float3 r = float3(pw.x * 0.8 + pw.z * 0.6, pw.y * 1.3, -pw.x * 0.6 + pw.z * 0.8);
    float3 q2 = r * (0.00041 * s) + float3(0.37, ev * 1.7, 0.71) + (n1.gba - 0.5) * 0.09;
    float4 n2 = gCloudNoise.SampleLevel(gLinearWrap, q2, 0);
    float base = n1.r * 0.55 + n2.g * 0.45;
    float d = saturate((base * shape - (1 - wm.x)) * lerp(2.6, 4.2, type));
    if (detail && d > 0) {
        float3 q3 = float3(pw.z, pw.y, -pw.x) * (0.0014 * s) + float3(ev * 3, 0, 0.5);
        float e = gCloudNoise.SampleLevel(gLinearWrap, q3, 0).b;
        d = saturate(d - e * 0.28 * (1 - h * 0.7));
    }
    return d;
}
float cirrusAt(float3 o, float3 d, float3 L, float ph, float3 amb, out float a) {
    a = 0;
    if (d.y < 0.015) return 0;
    float t = (9500 - o.y) / d.y;
    float2 p = o.xz + d.xz * t - cloudWind() * 2.2;
    float3 wm = cloudWeather(p);
    float2 wd = normalize(float2(gCloud2.y, gCloud2.z) + 1e-3);
    float2 st = float2(dot(p, wd), dot(p, float2(-wd.y, wd.x)));
    float2 q = st * float2(0.00006, 0.0006) / max(gCloud2.x, 0.1);
    q += float2(vnoise2(st * 0.0002), vnoise2(st * 0.0002 + 7.0)) * 2.0;
    float f = vnoise2(q) * 0.6 + vnoise2(q * 2.9 + 3.3) * 0.3 + vnoise2(q * 7.7) * 0.1;
    a = smoothstep(0.55, 0.85, f) * wm.z * 0.55 * saturate(d.y * 8) * saturate(1 - t / 90000);
    return a;
}
[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint w = gDispatch.x, h = gDispatch.y;   // output size (DispatchCB, b5)
    if (id.x >= w || id.y >= h) return;
    float2 uv = (id.xy + 0.5) / float2(w, h);
    float2 ndc = float2(uv.x * 2 - 1, 1 - uv.y * 2);
    float4 a = mul(gInvViewProj, float4(ndc, 1, 1));
    float4 b = mul(gInvViewProj, float4(ndc, 0.0001, 1));
    float3 o = gCamPos.xyz;
    float3 d = normalize(b.xyz / b.w - a.xyz / a.w);
    float sceneD = gDepthIn.SampleLevel(gLinearClampC, uv, 0).r;
    float maxT = 60000;
    if (sceneD > 0) {
        float4 wp = mul(gInvViewProj, float4(ndc, sceneD, 1));
        maxT = length(wp.xyz / wp.w - o);
    }
    // slab intersection
    float t0, t1;
    if (abs(d.y) < 1e-4) { t0 = (o.y > kBottom && o.y < kTop) ? 0 : 1e9; t1 = 60000; }
    else {
        float ta = (kBottom - o.y) / d.y, tb = (kTop - o.y) / d.y;
        t0 = max(min(ta, tb), 0);
        t1 = max(ta, tb);
    }
    t1 = min(t1, min(maxT, 60000));
    float3 S = 0;
    float T = 1;
    if (t0 < t1) {
        int steps = (int)gPass.x;
        int lsteps = (int)gPass.y;
        bool detail = gCloudParams.z > 1.5;
        float ds = (t1 - t0) / steps;
        float jitter = hash12(id.xy + frac(gCamPos.w * 7.31) * 100);
        float3 L = normalize(gSunDir.w > 0.5 ? gMoonDir.xyz : gSunDir.xyz);
        float mu = dot(d, L);
        float g1 = 0.6, g2 = -0.25;
        float ph = lerp((1 - g1 * g1) / pow(abs(1 + g1 * g1 - 2 * g1 * mu), 1.5), (1 - g2 * g2) / pow(abs(1 + g2 * g2 - 2 * g2 * mu), 1.5), 0.3) / (4 * PI);
        float3 amb = ambientLight(float3(0, 1, 0)) * 0.9;
        float firstHit = -1;
        [loop] for (int k = 0; k < steps && T > 0.02; ++k) {
            float t = t0 + (k + jitter) * ds;
            float3 p = o + d * t;
            float3 wm = cloudWeather(p.xz - cloudWind());
            float den = density(p, wm, detail);
            if (den <= 0.001) continue;
            if (firstHit < 0) firstHit = t;
            float sigma = den * 0.045 * (1 + gWeather.z * 1.6);   // storm decks are far denser
            float odL = 0;
            float ls = 140;
            [loop] for (int j = 0; j < lsteps; ++j) odL += density(p + L * ls * (j + 0.5), wm, false) * ls;
            float lightT = exp(-odL * 0.045);
            float powder = 1 - exp(-den * 2 * 8);
            float hgt = saturate((p.y - kBottom) / (kTop - kBottom));
            float3 lum = gSunColor.rgb * lightT * ph * lerp(1, powder, 0.5) * 6 + amb * (0.4 + 0.6 * hgt) * lerp(1.0, 0.45, gWeather.z);
            // lightning lights the cloud from inside around the channel
            if (gWeather.w > 0.001) lum += float3(0.62, 0.7, 1.0) * gWeather.w * 26 * exp(-length(p - gWeather2.xyz) / 700);
            float st = exp(-sigma * ds);
            S += T * lum * (1 - st);
            T *= st;
        }
        if (firstHit > 0) {
            float fade = exp(-firstHit * 0.000035);   // far clouds sink into the haze
            S *= fade;
            T = lerp(1, T, fade);
        }
    }
    // high cirrus veils (sky only)
    if (sceneD <= 0) {
        float3 Lc = normalize(gSunDir.w > 0.5 ? gMoonDir.xyz : gSunDir.xyz);
        float3 ambc = ambientLight(float3(0, 1, 0));
        float ca;
        cirrusAt(o, d, Lc, 0, ambc, ca);
        if (ca > 0) {
            float fw = pow(saturate(dot(d, Lc)), 6) * 2 + 0.5;
            float3 cl = gSunColor.rgb * fw * 0.5 + ambc * 1.1;
            S += T * cl * ca;
            T *= 1 - ca;
        }
    }
    gOut[id.xy] = float4(S, T);
}
)HLSL";

// ----------------------------------------------------------------- ocean --
// Tessendorf FFT ocean. gPass = (N, patch size, time, choppiness).
inline const char* kOceanSpectrum = R"HLSL(
Texture2D gH0 : register(t0);          // h0(k).xy, conj(h0(-k)).zw
RWTexture2D<float4> gOut0 : register(u0);   // (h, dx)
RWTexture2D<float4> gOut1 : register(u1);   // (dz, slope x)
RWTexture2D<float4> gOut2 : register(u2);   // (slope z, dxdx)
RWTexture2D<float4> gOut3 : register(u3);   // (dzdz, dxdz)
float2 cmul(float2 a, float2 b) { return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }
float2 mulI(float2 a) { return float2(-a.y, a.x); }
[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    float N = gPass.x, Lp = gPass.y;
    if (id.x >= (uint)N || id.y >= (uint)N) return;
    float2 k = (float2(id.xy) - N * 0.5) * (2 * PI / Lp);
    float kl = max(length(k), 1e-5);
    float w = sqrt(9.81 * kl);
    float4 h0 = gH0[id.xy];
    float c = cos(w * gPass.z), s = sin(w * gPass.z);
    float2 h = cmul(h0.xy, float2(c, s)) + cmul(h0.zw, float2(c, -s));
    float2 dx = mulI(h) * (k.x / kl), dz = mulI(h) * (k.y / kl);
    float2 sx = mulI(h) * k.x, sz = mulI(h) * k.y;
    float2 dxdx = -h * (k.x * k.x / kl), dzdz = -h * (k.y * k.y / kl), dxdz = -h * (k.x * k.y / kl);
    gOut0[id.xy] = float4(h, dx);
    gOut1[id.xy] = float4(dz, sx);
    gOut2[id.xy] = float4(sz, dxdx);
    gOut3[id.xy] = float4(dzdz, dxdz);
}
)HLSL";

// Inverse FFT of one row (HORIZONTAL) or column per thread group; two complex
// numbers per texel. Radix-2 Stockham in group shared memory, N <= 256.
inline const char* kOceanFft = R"HLSL(
Texture2D gIn : register(t0);
RWTexture2D<float4> gOut : register(u0);
groupshared float4 sBuf[2][256];
float4 butterflyMul(float4 v, float2 w) { return float4(v.x * w.x - v.y * w.y, v.x * w.y + v.y * w.x, v.z * w.x - v.w * w.y, v.z * w.y + v.w * w.x); }
[numthreads(128, 1, 1)]
void CSMain(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID) {
    uint N = (uint)gPass.x;
    uint row = gid.x;
    bool horizontal = gPass.w < 0.5;
    uint halfN = N / 2;
    for (uint e = tid.x; e < N; e += 128) {
        uint2 c = horizontal ? uint2(e, row) : uint2(row, e);
        sBuf[0][e] = gIn[c];
    }
    GroupMemoryBarrierWithGroupSync();
    uint src = 0;
    for (uint Ns = 1; Ns < N; Ns <<= 1) {
        for (uint j = tid.x; j < halfN; j += 128) {
            uint k = j % Ns;
            float ang = 2 * PI * k / (2 * Ns);
            float2 w = float2(cos(ang), sin(ang));
            float4 v0 = sBuf[src][j];
            float4 v1 = butterflyMul(sBuf[src][j + halfN], w);
            uint d = (j / Ns) * Ns * 2 + k;
            sBuf[1 - src][d] = v0 + v1;
            sBuf[1 - src][d + Ns] = v0 - v1;
        }
        GroupMemoryBarrierWithGroupSync();
        src = 1 - src;
    }
    for (uint e2 = tid.x; e2 < N; e2 += 128) {
        uint2 c = horizontal ? uint2(e2, row) : uint2(row, e2);
        gOut[c] = sBuf[src][e2];
    }
}
)HLSL";

inline const char* kOceanCombine = R"HLSL(
Texture2D gR0 : register(t0);
Texture2D gR1 : register(t1);
Texture2D gR2 : register(t2);
Texture2D gR3 : register(t3);
RWTexture2DArray<float4> gDisp : register(u0);   // one slice per cascade (gPass2.y)
RWTexture2DArray<float4> gDeriv : register(u1);
RWTexture2DArray<float> gFoam : register(u2);
[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint N = (uint)gPass.x;
    if (id.x >= N || id.y >= N) return;
    float sgn = ((id.x + id.y) & 1) ? -1.0 : 1.0;
    float4 a = gR0[id.xy] * sgn, b = gR1[id.xy] * sgn, c = gR2[id.xy] * sgn, d = gR3[id.xy] * sgn;
    float lambda = gPass.w;
    float h = a.x, dx = a.z, dz = b.x, sx = b.z, sz = c.x, dxdx = c.z, dzdz = d.x, dxdz = d.z;
    float jx = 1 + lambda * dxdx, jz = 1 + lambda * dzdz, jxz = lambda * dxdz;
    float J = jx * jz - jxz * jxz;
    uint3 o = uint3(id.xy, (uint)gPass2.y);
    float f = gFoam[o];
    f = max(f * exp(-gPass2.x * 0.55), saturate((0.6 - J) * 1.8));
    gFoam[o] = f;
    gDisp[o] = float4(-dx * lambda, h, -dz * lambda, f);
    gDeriv[o] = float4(sx / max(jx, 0.2), sz / max(jz, 0.2), J, 0);
}
)HLSL";

// ------------------------------------------------------------------ GTAO --
// Horizon-based ambient occlusion from the depth buffer. gPass = (slices, steps, radius m, intensity)
inline const char* kGtao = R"HLSL(
Texture2D gDepthIn : register(t3);
RWTexture2D<float> gOut : register(u0);
static const float kNear = 0.05;
float3 viewPos(float2 uv, float d) {
    float z = kNear / max(d, 1e-7);
    float2 ndc = float2(uv.x * 2 - 1, 1 - uv.y * 2);
    return float3(ndc.x * gCamUp.w * gCamRight.w * z, ndc.y * gCamUp.w * z, z);
}
[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint w = gDispatch.x, h = gDispatch.y;   // output size (DispatchCB, b5)
    if (id.x >= w || id.y >= h) return;
    float2 uv = (id.xy + 0.5) / float2(w, h);
    float d = gDepthIn.SampleLevel(gLinearClampC, uv, 0).r;
    if (d <= 0) { gOut[id.xy] = 1; return; }
    float3 P = viewPos(uv, d);
    float2 px = 1.0 / float2(w, h);
    float3 Px = viewPos(uv + float2(px.x, 0), gDepthIn.SampleLevel(gLinearClampC, uv + float2(px.x, 0), 0).r);
    float3 Py = viewPos(uv + float2(0, px.y), gDepthIn.SampleLevel(gLinearClampC, uv + float2(0, px.y), 0).r);
    float3 Pxm = viewPos(uv - float2(px.x, 0), gDepthIn.SampleLevel(gLinearClampC, uv - float2(px.x, 0), 0).r);
    float3 Pym = viewPos(uv - float2(0, px.y), gDepthIn.SampleLevel(gLinearClampC, uv - float2(0, px.y), 0).r);
    float3 dx = abs(Px.z - P.z) < abs(P.z - Pxm.z) ? Px - P : P - Pxm;
    float3 dy = abs(Py.z - P.z) < abs(P.z - Pym.z) ? Py - P : P - Pym;
    float3 N = normalize(cross(dy, dx));
    if (N.z > 0) N = -N;   // facing the camera (view space looks down +z here)
    int slices = (int)gPass.x, steps = (int)gPass.y;
    float radius = gPass.z;
    float pixRadius = radius / (P.z * gCamUp.w * 2) * h;
    pixRadius = min(pixRadius, 64.0 * h / 360.0);
    if (pixRadius < 1.5) { gOut[id.xy] = 1; return; }
    float rot = hash12(id.xy) * PI;
    float occ = 0;
    [loop] for (int s = 0; s < slices; ++s) {
        float ang = rot + PI * s / slices;
        float2 dir = float2(cos(ang), sin(ang));
        for (int side = -1; side <= 1; side += 2) {   // 2 iterations; inner loop breaks, so no forced unroll
            float maxH = 0;
            [loop] for (int k = 1; k <= steps; ++k) {
                float f = (k + hash12(id.xy + k)) / steps;
                float2 suv = uv + dir * side * f * pixRadius * px;
                if (any(suv < 0) || any(suv > 1)) break;
                float sd = gDepthIn.SampleLevel(gLinearClampC, suv, 0).r;
                float3 S = viewPos(suv, sd);
                float3 v = S - P;
                float dist = length(v);
                float hz = dot(v / max(dist, 1e-4), N) - 0.05;
                float fall = saturate(1 - dist * dist / (radius * radius));
                maxH = max(maxH, hz * fall);
            }
            occ += maxH;
        }
    }
    occ /= slices * 2;
    float ao = saturate(1 - occ * gPass.w);
    // Screen-Space Contact Shadows toward the sun (crisp shadows for 12.5 cm / 6.25 cm voxels & tires)
    float contact = 1.0;
    float3 Ldir = normalize(gSunDir.xyz);
    if (Ldir.y > 0.04 && P.z < 90.0) {
        float4 wp4 = mul(gInvViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, max(d, 1e-6), 1.0));
        float3 wp = wp4.xyz / wp4.w;
        float stepM = lerp(0.06, 0.22, saturate(P.z / 60.0));
        float jitter = hash12(id.xy + 19.3) * 0.6 + 0.4;
        [loop] for (int cs = 1; cs <= 10; ++cs) {
            float3 sp = wp + Ldir * ((cs - 1.0 + jitter) * stepM);
            float4 sc = mul(gViewProj, float4(sp, 1.0));
            if (sc.w <= 0.05) break;
            float2 suv = float2(sc.x / sc.w * 0.5 + 0.5, 0.5 - sc.y / sc.w * 0.5);
            if (any(suv < 0) || any(suv > 1)) break;
            float sd = gDepthIn.SampleLevel(gLinearClampC, suv, 0).r;
            if (sd <= 0) continue;
            float sceneZ = kNear / max(sd, 1e-7);
            float diff = sc.w - sceneZ;
            if (diff > 0.015 && diff < 0.55) {
                contact = 0.28;
                break;
            }
        }
    }
    gOut[id.xy] = ao * contact;
}
)HLSL";

// ------------------------------------------------------------------- TAA --
inline const char* kTaa = R"HLSL(
Texture2D gCur : register(t0);
Texture2D gHist : register(t1);
Texture2D gDepthIn : register(t3);
RWTexture2D<float4> gOut : register(u0);
float3 toYCoCg(float3 c) { return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0, -0.5)), dot(c, float3(-0.25, 0.5, -0.25))); }
float3 fromYCoCg(float3 c) { return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }
[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint w = gDispatch.x, h = gDispatch.y;   // output size (DispatchCB, b5)
    if (id.x >= w || id.y >= h) return;
    float2 uv = (id.xy + 0.5) / float2(w, h);
    float3 cur = gCur.Load(int3(id.xy, 0)).rgb;
    float3 mn = 1e9, mx = -1e9, m1 = 0, m2 = 0;
    [unroll] for (uint k = 0; k < 9; ++k) {   // 3x3 neighbourhood, flat loop
        int2 o = int2(k % 3, k / 3) - 1;
        float3 c = toYCoCg(gCur.Load(int3(clamp(int2(id.xy) + o, int2(0, 0), int2(w - 1, h - 1)), 0)).rgb);
        m1 += c;
        m2 += c * c;
    }
    m1 /= 9;
    float3 sd = sqrt(max(m2 / 9 - m1 * m1, 0));
    mn = m1 - sd * 1.25;
    mx = m1 + sd * 1.25;
    float d = gDepthIn.Load(int3(id.xy, 0)).r;
    float2 ndc = float2(uv.x * 2 - 1, 1 - uv.y * 2);
    float4 wp = mul(gInvViewProj, float4(ndc, max(d, 0.0001), 1));
    wp /= wp.w;
    float4 pc = mul(gPrevViewProj, float4(wp.xyz, 1));
    float2 puv = float2(pc.x / pc.w * 0.5 + 0.5, 0.5 - pc.y / pc.w * 0.5);
    float3 res = cur;
    if (gPass.x > 0.5 && all(puv >= 0) && all(puv <= 1)) {
        float3 hist = toYCoCg(gHist.SampleLevel(gLinearClampC, puv, 0).rgb);
        hist = clamp(hist, mn, mx);
        float3 c = toYCoCg(cur);
        float speed = length((uv - puv) * float2(w, h));
        float a = lerp(0.08, 0.3, saturate(speed / 30));
        res = fromYCoCg(lerp(hist, c, a));
    }
    gOut[id.xy] = float4(max(res, 0), 1);
}
)HLSL";

// ------------------------------------------------------ exposure adaption --
inline const char* kAdapt = R"HLSL(
Texture2D gLum : register(t0);
RWTexture2D<float> gExp : register(u0);
[numthreads(1, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    float avgLog = gLum.Load(int3(0, 0, (int)gPass.x)).r;
    float avg = exp2(avgLog);
    float target = clamp(gPass2.x / max(avg, 1e-5), gPass.z, gPass.w);   // key: 0.22 by day, lower at night
    float cur = gExp[uint2(0, 0)];
    if (!(cur > 0) || gPass2.y > 0.5) cur = target;
    float rate = target > cur ? 2.5 : 1.2;
    cur = lerp(cur, target, 1 - exp(-gPass.y * rate));
    gExp[uint2(0, 0)] = cur;
}
)HLSL";

// ----------------------------------------------------------- light clusters --
// One thread per cluster (screen tile x depth slice). Writes the indices of every light whose
// sphere touches the cluster's view-space box. ClusterCB: view matrix + grid parameters.
inline const char* kCluster = R"HLSL(
cbuffer ClusterCB : register(b6) {
    float4x4 gView;        // world -> view (+z forward)
    float4 gGrid;          // x tiles x, y tiles y, z slices, w light count
    float4 gGrid2;         // x z near, y z far, z max lights per cluster, w tan(fov/2)
    float4 gGrid3;         // x aspect, y tile size (px), z screen w, w screen h
};
Buffer<float4> gIn : register(t0);       // 3 float4 per light
RWBuffer<uint> gIdx : register(u0);
RWBuffer<uint> gCount : register(u1);
[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint total = (uint)(gGrid.x * gGrid.y * gGrid.z);
    if (id.x >= total) return;
    uint tx = id.x % (uint)gGrid.x;
    uint ty = (id.x / (uint)gGrid.x) % (uint)gGrid.y;
    uint sl = id.x / (uint)(gGrid.x * gGrid.y);
    // depth range of the slice (exponential)
    float z0 = gGrid2.x * pow(gGrid2.y / gGrid2.x, sl / gGrid.z);
    float z1 = gGrid2.x * pow(gGrid2.y / gGrid2.x, (sl + 1) / gGrid.z);
    // screen tile -> NDC rectangle -> view-space box at both depths
    float2 p0 = float2(tx, ty) * gGrid3.y / gGrid3.zw, p1 = min(float2(tx + 1, ty + 1) * gGrid3.y / gGrid3.zw, 1);
    float2 n0 = float2(p0.x * 2 - 1, 1 - p1.y * 2), n1 = float2(p1.x * 2 - 1, 1 - p0.y * 2);
    float2 sc = float2(gGrid2.w * gGrid3.x, gGrid2.w);
    float3 bmin = float3(min(n0 * sc * z0, n0 * sc * z1), z0);
    float3 bmax = float3(max(n1 * sc * z0, n1 * sc * z1), z1);
    uint maxPer = (uint)gGrid2.z;
    uint cnt = 0;
    uint n = (uint)gGrid.w;
    [loop] for (uint i = 0; i < n; ++i) {
        float4 pr = gIn[i * 3];
        float3 c = mul(gView, float4(pr.xyz, 1)).xyz;
        float3 q = clamp(c, bmin, bmax) - c;
        if (dot(q, q) <= pr.w * pr.w) {
            if (cnt < maxPer) gIdx[id.x * maxPer + cnt] = i;
            ++cnt;
        }
    }
    gCount[id.x] = min(cnt, maxPer);
}
)HLSL";

// ------------------------------------------------- volumetric fluid smoke --
// Ray-marches one 3D smoke volume (the cropped box that holds smoke) for every pixel of a reduced-resolution target: three density
// channels (hot gas / coarse dust / fine dust) plus soot and temperature. The march stops at the opaque scene depth. Output: rgb
// in-scattered light, a transmittance (composited with the cloud blend: src + dest * srcAlpha).
inline const char* kVolSmoke = R"HLSL(
Texture2D gDepthIn : register(t3);
Texture3D<float4> gVol : register(t12);    // r gas, g coarse dust, b fine dust, a soot
Texture3D<float2> gHeat : register(t13);   // x temperature (0..1 = 0..2 units), y tint of the coarse dust (0 concrete .. 1 brick)
RWTexture2D<float4> gOut : register(u0);
cbuffer SmokeCB : register(b10) {
    float4 gSmA;   // xyz world position of crop cell 0 (corner), w cell size (m)
    float4 gSmB;   // xyz crop size (cells), w march steps
    float4 gSmC;   // xyz texture size (cells), w light steps
    float4 gSmD;   // x noise frequency (1/m), y noise strength, z density full scale, w quality (0 low .. 2 high)
};
float smokeDensity(float3 p, out float4 v, out float heat, out float tint) {
    float3 q = (p - gSmA.xyz) / gSmA.w;                       // crop-local cell coordinates
    float3 uvw = clamp(q, 0.5, gSmB.xyz - 0.5) / gSmC.xyz;    // inside the crop (its border cells are padding)
    v = gVol.SampleLevel(gLinearClampC, uvw, 0);
    float2 ht = gHeat.SampleLevel(gLinearClampC, uvw, 0);
    heat = ht.x * 2.0;
    tint = ht.y;
    return (v.r * 1.0 + v.g * 0.7 + v.b * 0.45) * gSmD.z;
}
[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint w = gDispatch.x, h = gDispatch.y;
    if (id.x >= w || id.y >= h) return;
    float2 uv = (id.xy + 0.5) / float2(w, h);
    float2 ndc = float2(uv.x * 2 - 1, 1 - uv.y * 2);
    float4 a = mul(gInvViewProj, float4(ndc, 1, 1));
    float4 b = mul(gInvViewProj, float4(ndc, 0.0001, 1));
    float3 o = gCamPos.xyz;
    float3 d = normalize(b.xyz / b.w - a.xyz / a.w);
    float2 px = uv * gScreen.xy;
    float sceneD = gDepthIn.Load(int3(min(uint2(px), uint2(gScreen.xy) - 1), 0)).r;   // (reverse-Z: 0 = far plane)
    float maxT = 1e5;
    if (sceneD > 0) {
        float4 wp = mul(gInvViewProj, float4(ndc, sceneD, 1));
        maxT = length(wp.xyz / wp.w - o);
    }
    // ray / crop-box slabs
    float3 bmin = gSmA.xyz, bmax = gSmA.xyz + gSmB.xyz * gSmA.w;
    float3 inv = 1.0 / (abs(d) < 1e-5 ? float3(1e-5, 1e-5, 1e-5) * sign(d + 1e-9) : d);
    float3 t0v = (bmin - o) * inv, t1v = (bmax - o) * inv;
    float3 tmn = min(t0v, t1v), tmx = max(t0v, t1v);
    float t0 = max(max(tmn.x, tmn.y), max(tmn.z, 0.0));
    float t1 = min(min(tmx.x, tmx.y), min(tmx.z, maxT));
    float3 S = 0;
    float T = 1;
    if (t1 > t0) {
        int steps = (int)gSmB.w;
        int lsteps = (int)gSmC.w;
        float ds = (t1 - t0) / steps;
        float jitter = hash12(id.xy + frac(gCamPos.w * 7.31) * 100);
        float3 L = normalize(gSunDir.w > 0.5 ? gMoonDir.xyz : gSunDir.xyz);
        float mu = dot(d, L);
        float g = 0.42;
        float ph = (1 - g * g) / pow(abs(1 + g * g - 2 * g * mu), 1.5) * 0.5 + 0.5;   // forward-scattering lobe, mean about 1
        float3 amb = ambientLight(float3(0, 1, 0)) * 0.8;
        float lstep = gSmA.w * 1.5;
        float time = gCamPos.w;
        [loop] for (int k = 0; k < steps && T > 0.02; ++k) {
            float t = t0 + (k + jitter) * ds;
            float3 p = o + d * t;
            float4 v; float heat; float tint;
            float dens = smokeDensity(p, v, heat, tint);
            if (dens <= 0.004) continue;
            // billowing detail: the noise eats into thin smoke (soft, wispy edges) and barely touches the thick core
            float3 np = p * gSmD.x + float3(0.0, -time * 0.05, 0.0) + float3(time * 0.02, 0, 0);
            float n = gCloudNoise.SampleLevel(gLinearWrap, np, 0).r;
            float erode = gSmD.y * (1.0 - n) * (1.0 - saturate(dens * 1.2));
            dens = max(0.0, dens * (1.0 - erode) - erode * 0.02);
            dens *= smoothstep(0.004, 0.04, dens);
            if (dens <= 0.0) continue;
            float sigma = dens * 0.9;
            // colour: soot darkens the hot-gas smoke; the dusts have their own pale albedo
            float tot = max(v.r + v.g + v.b, 1e-4);
            float3 gasAlb = lerp(float3(0.62, 0.60, 0.58), float3(0.045, 0.043, 0.042), saturate(v.a * 1.1));
            float3 coarseAlb = lerp(float3(0.60, 0.57, 0.52), float3(0.58, 0.40, 0.31), saturate(tint));   // concrete grey .. brick red-brown
            float3 albedo = (gasAlb * v.r + coarseAlb * v.g * 0.7 + float3(0.86, 0.88, 0.90) * v.b * 0.45) / (v.r + v.g * 0.7 + v.b * 0.45 + 1e-4);
            // self-shadowing toward the sun, then the world's own sun shadow (buildings, roofs)
            float odL = 0;
            [loop] for (int j = 0; j < lsteps; ++j) {
                float4 vj; float hj; float tj;
                odL += smokeDensity(p + L * lstep * (j + 0.5), vj, hj, tj) * 0.9 * lstep;
            }
            float lightT = exp(-odL);
            float sh = shadowFactor(p, float3(0, 1, 0));
            float powder = 1 - exp(-dens * 6);
            float3 lum = albedo * (gSunColor.rgb * lightT * sh * ph * lerp(1.0, powder, 0.4) * 0.9 + amb * (0.65 + 0.35 * lightT));
            // hot smoke and fire glow: black-body-ish orange that fades to red as it cools
            float glow = saturate(heat - 0.35) * v.r;
            lum += float3(1.9, 0.62, 0.14) * glow * glow * 14.0;
            float st = exp(-sigma * ds);
            S += T * lum * (1 - st);
            T *= st;
        }
    }
    gOut[id.xy] = float4(S, T);
}
)HLSL";

}  // namespace shaders
}  // namespace ag
