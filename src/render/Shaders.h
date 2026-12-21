// HLSL sources (Shader Model 5.0, compiled at runtime with D3DCompile).
// Matrices are column-major in C++ and used as mul(M, v) here.
#pragma once

namespace ag {
namespace shaders {

inline const char* kCommon = R"HLSL(
cbuffer FrameCB : register(b0) {
    float4x4 gViewProj;
    float4x4 gInvViewProj;
    float4 gCamPos;      // xyz, time
    float4 gCamRight;    // xyz, aspect
    float4 gCamUp;       // xyz, tan(fov/2)
    float4 gSunDir;      // xyz towards the sun, w night 0..1
    float4 gSunColor;    // rgb sun radiance at the ground, w exposure (manual multiplier)
    float4 gAmbSky;      // rgb sky ambient (fallback), w fog density
    float4 gAmbGround;   // rgb, w sea level
    float4 gFogColor;    // rgb, w render distance
    float4 gSkyZenith;   // rgb, w far distance
    float4 gSkyHorizon;  // rgb, w flash
    float4 gScreen;      // w, h, 1/w, 1/h (scene target)
    float4 gMisc;        // x underwater, y light count, z vignette, w near-terrain radius
    float4 gLightPos[16];
    float4 gLightCol[16];
    float4x4 gShadowVP[4];
    float4 gCascadeEnd;  // view distance where each cascade ends
    float4 gShadowParams;// x cascades, y 1/shadow map size, z enabled, w fade distance
    float4 gCloudParams; // x coverage, y wind offset, z quality (0 flat), w cloud shadow strength
    float4 gAtmos;       // x sun intensity, y moon intensity, z sky LUT valid, w time of day (hours)
    float4 gMoonDir;     // xyz, w moon phase
    float4x4 gPrevViewProj;
    float4 gJitter;      // xy current jitter (ndc), zw previous jitter
    float4 gWater;       // x quality, y fft patch size (m), z time, w fft enabled
    float4 gSand;        // xy tracks origin (m), z tracks size (m), w enabled
    float4 gPost;        // x bloom, y motion blur, z ao strength, w grade strength
    float4 gWater2;      // xyz cascade patch sizes (m), w swell variation
    float4 gWaterMesh;   // x finest spacing (m), y half-size in quads, z levels, w choppiness
    float4 gTerrainTex;  // xy origin (m), z samples per side, w valid
    float4 gTerrainTex2; // x height scale * 65535, y height offset, z spacing (m), w sea level
    float4 gSand2;       // coarse deformation window: xy centre, z size (m), w valid radius (m)
    float4 gSandParams;  // x POM steps, y near-mesh radius, z deformation scale (m per unit), w swash time
    float4 gCluster;     // x tiles x, y tiles y, z depth slices, w enabled
    float4 gCluster2;    // x tile size (px), y slice log scale, z slice log bias, w max lights per cluster
    float4 gNight;       // x night (0..1), y grade strength by day, z purkinje, w moonlight
    float4 gCloud2;      // x weather scale, y wind x, z wind z, w evolution time
};
cbuffer PaletteCB : register(b1) {
    float4 gPal[256];    // linear rgb, w = flags (1 translucent, 2 night light, 4 emissive, 8 water)
};
Texture2DArray gShadowMap : register(t8);
Texture2D gSkyLut : register(t9);
Texture3D gCloudNoise : register(t11);
Texture2D<float> gTerrainH : register(t19);   // terrain heights (R16 UNORM, 2 m samples)
Texture2D<uint> gTerrainS : register(t20);    // terrain surface classes
// lights: 3 float4 each (pos + radius, rgb + spot cosine (> 1 = omni), direction); typed buffers
Buffer<float4> gLights : register(t21);
Buffer<uint> gClusterIdx : register(t22);
Buffer<uint> gClusterCount : register(t23);
cbuffer PassCB : register(b3) { float4 gPass; float4 gPass2; };   // per-pass parameters
// Weather (b7). All zero when not bound: no wetness, no rain, no storm.
cbuffer WeatherCB : register(b7) {
    float4 gWeather;     // x surface wetness, y rain, z storm darkness, w lightning flash
    float4 gWeather2;    // xyz flash position (bolt's cloud exit), w puddles
    float4 gWeather3;    // xy wind at the ground (m/s), z SSR steps (0 off), w rain-occlusion map valid
    float4 gWeather4;    // xy occlusion map origin (m), z its size (m), w its top height (m)
    float4 gWeather5;    // x occlusion depth range (m), y weather quality, z time (s), w map texels per side
    float4 gWeather6;    // x lens drops, y SSR max distance (m), z sunshower (rain in sunshine), w rainbow
    float4x4 gWetPrevVP; // view-projection of the previous frame's opaque scene copy (wet SSR)
};
Texture2D<float> gRainOcc : register(t24);     // top-down depth of everything that shelters from rain
Texture2D gPrevColor : register(t25);          // previous frame, opaque scene (HDR)
Texture2D<float> gPrevDepth : register(t26);   // previous frame, reverse-Z depth
cbuffer DispatchCB : register(b5) { uint4 gDispatch; };            // compute: xy = output size
SamplerComparisonState gShadowSamp : register(s2);
SamplerState gLinearWrap : register(s3);
SamplerState gLinearClampC : register(s4);
// Phase 12: Material detail textures (b8, t27..t31, s5..s6)
cbuffer MaterialTexCB : register(b8) {
    float4 gTexParams;       // x tier (0 off, 1..4 low..ultra), y filter (0 pixel, 1 smooth), z fadeDist, w hasNormals
    float4 gTexParams2;      // x closeUpDetail (0/1), y mipBias, z texSize, w detailFreq (1/m)
    float4 gPalTexMap[256];  // x matIndex (<0 unmapped), y tintMode (0 replace, 1 multiply_norm), z tileVoxels, w rotFlags
    float4 gMatMean[18];     // xyz mean linear albedo, w baseRoughness
    float4 gSand4kInfo;      // x loaded (0/1), y width, z mips, w 0
    float4 gSand4kMean[3];   // 0=dense_sand, 1=Ground054, 2=Ground029
};
Texture2DArray gMatAlbedo : register(t27);
Texture2DArray gMatNormal : register(t28);
Texture2D gDetailAlbedo : register(t29);
Texture2D gDetailNormal : register(t30);
Texture2D gDetailMottle : register(t31);
Texture2DArray gSand4kAlbedo : register(t32);  // RGB=Albedo, A=AO (4096px BC7)
Texture2DArray gSand4kPbr : register(t33);     // RG=NormalDX_XY, B=Roughness, A=Displacement
SamplerState gMatPoint : register(s5);
SamplerState gMatSmooth : register(s6);

uint voxelHash3(int3 p) {
    uint h = (uint)p.x * 374761393u + (uint)p.y * 668265263u + (uint)p.z * 2147483647u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return h ^ (h >> 16u);
}
float2 rotFlipUv(float2 uv, uint rot, uint flipX) {
    if (flipX != 0u) uv.x = 1.0 - uv.x;
    if (rot == 1u) return float2(1.0 - uv.y, uv.x);
    if (rot == 2u) return float2(1.0 - uv.x, 1.0 - uv.y);
    if (rot == 3u) return float2(uv.y, 1.0 - uv.x);
    return uv;
}
float2 rotFlipNormXY(float2 nxy, uint rot, uint flipX) {
    float2 r = nxy;
    if (rot == 1u) r = float2(-nxy.y, nxy.x);
    else if (rot == 2u) r = float2(-nxy.x, -nxy.y);
    else if (rot == 3u) r = float2(nxy.y, -nxy.x);
    if (flipX != 0u) r.x = -r.x;
    return r;
}
float4 sampleMatArr(Texture2DArray arr, float2 uv, float sl, float bias) {
#ifdef SINK_DEV_DX10
    return 0;
#else
    if (gTexParams.y < 0.5) return arr.SampleBias(gMatPoint, float3(uv, sl), bias);
    return arr.SampleBias(gMatSmooth, float3(uv, sl), bias);
#endif
}
float4 sampleMatArrGrad(Texture2DArray arr, float2 uv, float sl, float2 ddxUv, float2 ddyUv) {
#ifdef SINK_DEV_DX10
    return 0;
#else
    if (gTexParams.y < 0.5) return arr.SampleGrad(gMatPoint, float3(uv, sl), ddxUv, ddyUv);
    return arr.SampleGrad(gMatSmooth, float3(uv, sl), ddxUv, ddyUv);
#endif
}
void basisFromNormal(float3 n, out float3 tVec, out float3 bVec) {
    float3 up = abs(n.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0);
    tVec = normalize(cross(up, n));
    bVec = cross(n, tVec);
}

static const float PI = 3.14159265;

float hash13(float3 p) {
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}
float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}
// smooth value noise (no blocky hash cells): quintic interpolation of lattice hashes
float vnoise2(float2 p) {
    float2 i = floor(p), f = frac(p);
    float2 u = f * f * f * (f * (f * 6 - 15) + 10);
    float a = hash12(i), b = hash12(i + float2(1, 0)), c = hash12(i + float2(0, 1)), d = hash12(i + float2(1, 1));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}
float fbmN(float2 p, int oct) {
    float v = 0, a = 0.5;
    [loop] for (int i = 0; i < oct; ++i) { v += a * vnoise2(p); p = float2(p.x * 1.62 - p.y * 1.18, p.x * 1.18 + p.y * 1.62); a *= 0.5; }
    return v;
}
// ---- terrain height field on the GPU (same samples as the CPU mesh)
float terrainSample(int2 i) {
    int n = (int)gTerrainTex.z;
    i = clamp(i, int2(0, 0), int2(n - 1, n - 1));
    return gTerrainH.Load(int3(i, 0)) * gTerrainTex2.x + gTerrainTex2.y;
}
// exactly the triangle interpolation of the 2 m terrain mesh (diagonal from (x1,z0) to (x0,z1))
float terrainHeightTri(float2 xz) {
    if (gTerrainTex.w < 0.5) return -100;
    float2 g = (xz - gTerrainTex.xy) / gTerrainTex2.z;
    float2 b = floor(g), f = g - b;
    int2 i = int2(b);
    float h00 = terrainSample(i), h10 = terrainSample(i + int2(1, 0)), h01 = terrainSample(i + int2(0, 1)), h11 = terrainSample(i + int2(1, 1));
    return f.x + f.y < 1 ? h00 + (h10 - h00) * f.x + (h01 - h00) * f.y : h11 + (h01 - h11) * (1 - f.x) + (h10 - h11) * (1 - f.y);
}
// smooth (Catmull-Rom) terrain surface: no 2 m facets
float cr(float a, float b, float c, float d, float t) {
    return b + 0.5 * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
}
float crRow(int2 i, int dz, float fx) {
    return cr(terrainSample(i + int2(-1, dz)), terrainSample(i + int2(0, dz)), terrainSample(i + int2(1, dz)), terrainSample(i + int2(2, dz)), fx);
}
float terrainHeightSmooth(float2 xz) {
    if (gTerrainTex.w < 0.5) return -100;
    float2 g = (xz - gTerrainTex.xy) / gTerrainTex2.z;
    float2 b = floor(g), f = g - b;
    int2 i = int2(b);
    return cr(crRow(i, -1, f.x), crRow(i, 0, f.x), crRow(i, 1, f.x), crRow(i, 2, f.x), f.y);
}
uint terrainSurface(float2 xz) {
    float2 g = (xz - gTerrainTex.xy) / gTerrainTex2.z;
    int n = (int)gTerrainTex.z;
    int2 i = clamp(int2(round(g)), int2(0, 0), int2(n - 1, n - 1));
    return gTerrainS.Load(int3(i, 0));
}
// sky LUT: longitude/latitude with extra resolution near the horizon
float2 skyLutUv(float3 d) {
    float az = atan2(d.z, abs(d.x) + abs(d.z) > 1e-6 ? d.x : 1e-6) / (2 * PI) + 0.5;   // atan2(0,0) is undefined
    float el = asin(clamp(d.y, -1, 1));
    float v = 0.5 + 0.5 * sign(el) * sqrt(abs(el) / (PI * 0.5));
    return float2(az, 1 - v);
}
// Under a storm the whole dome turns to a dark steel grey (the light comes through a kilometre
// of cloud), and lightning lights it from inside for a few tenths of a second.
float3 stormSky(float3 c, float3 d) {
    float st = gWeather.z;
    if (st > 0.001) {
        float lum = dot(c, float3(0.2126, 0.7152, 0.0722));
        float3 grey = float3(0.60, 0.66, 0.74) * lum * lerp(1.0, 0.22, st) * (0.85 + 0.15 * saturate(d.y * 3));
        c = lerp(c, grey, saturate(st * 1.15));
    }
    if (gWeather.w > 0.001) c += float3(0.55, 0.62, 0.9) * gWeather.w * (0.35 + 0.65 * saturate(d.y * 2 + 0.3));
    return c;
}
float3 skyRadiance(float3 d, float lod) {
    if (gAtmos.z > 0.5) return stormSky(gSkyLut.SampleLevel(gLinearClampC, skyLutUv(d), lod).rgb, d);
    float t = saturate(d.y);
    float3 c = lerp(gSkyHorizon.rgb, gSkyZenith.rgb, pow(t, 0.45));
    if (d.y < 0) c = lerp(gSkyHorizon.rgb, gFogColor.rgb * 0.6, saturate(-d.y * 4));
    return stormSky(c, d);
}
float3 skyColor(float3 d) {
    float3 c = skyRadiance(d, 0);
    float s = saturate(dot(d, normalize(gSunDir.xyz)));
    c += gSunColor.rgb * (pow(s, 12) * 0.03 + pow(s, 200) * 0.2);
    return c;
}
float3 ambientLight(float3 n) {
    if (gAtmos.z > 0.5) {
        float3 up = gSkyLut.SampleLevel(gLinearClampC, skyLutUv(normalize(float3(n.x, max(n.y, 0.05), n.z))), 5).rgb;
        float3 zen = gSkyLut.SampleLevel(gLinearClampC, float2(0.5, 0.02), 5).rgb;
        float3 sky = stormSky(lerp(up, zen, 0.5), float3(0, 1, 0)) * 1.6;
        float3 ground = gAmbGround.rgb + gSunColor.rgb * saturate(normalize(gSunDir.xyz).y) * 0.06;
        return lerp(ground, sky, n.y * 0.5 + 0.5);
    }
    return lerp(gAmbGround.rgb, gAmbSky.rgb, n.y * 0.5 + 0.5);
}
// ---- clouds: one non-tiling weather map (hash noise, domain warped, kilometres across) drives
// coverage and cloud type everywhere: volumetric clouds, their ground shadows and the flat layer.
float2 cloudWind() { return float2(gCloud2.y, gCloud2.z) * gCloud2.w; }
float3 cloudWeather(float2 xz) {   // x coverage (0..1 + setting), y type (0 stratus .. 1 cumulus), z cirrus
    float2 w = xz / max(gCloud2.x, 0.1);
    float2 warp = float2(vnoise2(w * 0.00006 + 3.1), vnoise2(w * 0.00006 + 7.9)) * 2 - 1;
    float2 q = w * 0.00011 + warp * 0.9;
    float n = vnoise2(q) * 0.55 + vnoise2(q * 2.63 + 11.3) * 0.3 + vnoise2(q * 6.9 - 4.2) * 0.15;
    float cov = saturate(gCloudParams.x + (n - 0.5) * 0.9);
    float type = smoothstep(0.3, 0.7, vnoise2(w * 0.00004 + float2(21.7, -3.3) + warp * 0.3));
    float cirrus = smoothstep(0.45, 0.8, vnoise2(w * 0.00003 + float2(-9.1, 5.5)));
    return float3(cov, type, cirrus);
}
// 2D coverage at the cloud base (shadows, flat fallback layer)
float cloudCover2D(float2 xz) {
    float2 pw = xz - cloudWind();
    float3 wm = cloudWeather(pw);
    float s = 1.0 / max(gCloud2.x, 0.1);
    float n1 = gCloudNoise.SampleLevel(gLinearWrap, float3(pw * (0.00016 * s), 0.3 + gCloud2.w * 0.0006), 0).r;
    float n2 = gCloudNoise.SampleLevel(gLinearWrap, float3(float2(pw.x * 0.8 + pw.y * 0.6, -pw.x * 0.6 + pw.y * 0.8) * (0.00041 * s) + 0.37, 0.6), 0).g;
    float base = n1 * 0.55 + n2 * 0.45;
    return saturate((base - (1 - wm.x)) * 2.6);
}
// BeamNG 0.39-style volumetric cloud ground shadow: marches the sun ray through the exact
// kClouds [1400..4600 m] slab using the shared weather map, domain-warped 3D noise, and Beer-Lambert optical depth.
float cloudShadow(float3 wp) {
#ifdef SINK_DEV_DX10
    return 1;
#else
    if (gCloudParams.w <= 0) return 1;
    float3 L = normalize(gSunDir.xyz);
    if (L.y <= 0.02) return 1;
    const float kBot = 1400.0, kCoreTop = 2850.0;
    float invLy = 1.0 / max(L.y, 0.08);
    float t0 = (kBot - wp.y) * invLy;
    float t1 = (kCoreTop - wp.y) * invLy;
    float dt = (t1 - t0) / 6.0;
    float2 wo = cloudWind();
    float s = 1.0 / max(gCloud2.x, 0.1);
    float ev = gCloud2.w * 0.0006;
    float od = 0.0;
    [unroll] for (int k = 0; k < 6; ++k) {
        float3 p = wp + L * (t0 + (k + 0.5) * dt);
        float3 pw = float3(p.x - wo.x, p.y, p.z - wo.y);
        float3 wm = cloudWeather(pw.xz);
        float type = wm.y;
        float top = lerp(kBot + 650.0, 4600.0, type);
        float h = (p.y - kBot) / (top - kBot);
        if (h > 0.0 && h < 1.0) {
            float shapeC = saturate(h * 7.0) * saturate((1.0 - h) * 1.7) * (1.0 - 0.35 * h);
            float shapeS = saturate(h * 9.0) * saturate((1.0 - h) * 5.0);
            float shape = lerp(shapeS, shapeC, type);
            float3 q1 = pw * (0.00016 * s) + float3(0, ev, 0);
            float4 n1 = gCloudNoise.SampleLevel(gLinearWrap, q1, 0);
            float3 r = float3(pw.x * 0.8 + pw.z * 0.6, pw.y * 1.3, -pw.x * 0.6 + pw.z * 0.8);
            float3 q2 = r * (0.00041 * s) + float3(0.37, ev * 1.7, 0.71) + (n1.gba - 0.5) * 0.09;
            float4 n2 = gCloudNoise.SampleLevel(gLinearWrap, q2, 0);
            float base = n1.r * 0.55 + n2.g * 0.45;
            float den = saturate((base * shape - (1.0 - wm.x)) * lerp(2.6, 4.2, type));
            od += den * min(dt, 900.0);
        }
    }
    // Include 2D cloud-base coverage with soft penumbra & deep cumulus core blocking
    float3 pMid = wp + L * ((1650.0 - wp.y) * invLy);
    float cov2d = cloudCover2D(pMid.xz);
    float rawCov = saturate(max(cov2d, saturate(od * 0.018)));
    float softCov = smoothstep(0.06, 0.72, rawCov);
    float odTotal = od * 0.024 + softCov * 2.15;
    float trans = exp(-odTotal * (1.0 + gWeather.z * 1.4));
    float target = lerp(0.12, 1.0, trans);
    return lerp(1.0, target, saturate(gCloudParams.w));
#endif
}
float shadowFactor(float3 wp, float3 n) {
#ifdef SINK_DEV_DX10
    return 1;
#else
    if (gShadowParams.z < 0.5) return 1;
    float dist = length(wp - gCamPos.xyz);
    int count = (int)gShadowParams.x;
    int c = -1;
    [unroll] for (int i = 3; i >= 0; --i)
        if (i < count && dist < gCascadeEnd[i]) c = i;
    if (c < 0) return 1;
    float texel = gShadowParams.y * (c + 1) * 2.0;
    float3 L = normalize(gSunDir.xyz);
    float ndl = saturate(dot(n, L));
    float3 p = wp + n * (0.04 + 0.12 * c) * (1.5 - ndl);
    float4 lp = mul(gShadowVP[c], float4(p, 1));
    float3 uvz = lp.xyz / lp.w;
    float2 uv = float2(uvz.x * 0.5 + 0.5, 0.5 - uvz.y * 0.5);
    if (any(uv < 0) || any(uv > 1) || uvz.z > 1) return 1;
    float z = uvz.z - 0.00006 * (c + 1);
    float s = 0;
    [unroll] for (uint k = 0; k < 9; ++k) {   // 3x3 PCF as one flat loop (nested [unroll] is not portable)
        float2 o = float2(k % 3, k / 3) - 1;
        s += gShadowMap.SampleCmpLevelZero(gShadowSamp, float3(uv + o * gShadowParams.y, c), z).x;
    }
    s /= 9;
    float fade = saturate((dist - gShadowParams.w * 0.85) / (gShadowParams.w * 0.15));
    return lerp(s, 1, fade);
#endif
}
float3 aerial(float3 col, float3 wp) {
    float3 v = wp - gCamPos.xyz;
    float d = length(v);
    float3 dir = v / max(d, 1e-3);
    if (gMisc.x > 0.5) {
        float f = 1 - exp(-d * 0.08);
        return lerp(col, float3(0.01, 0.05, 0.06) * (gSunColor.rgb + 0.2), saturate(f));
    }
    // height fog + aerial perspective coloured by the sky in the view direction
    float h0 = gCamPos.y, h1 = wp.y;
    float k = 0.0025;
    float hd = abs(h1 - h0) > 0.5 ? (exp(-k * max(h0, 0)) - exp(-k * max(h1, 0))) / (k * (h1 - h0)) : exp(-k * max(h0, 0));
    float od = d * gAmbSky.w * (0.25 + 0.75 * saturate(hd));
    float T = exp(-od);
    float3 inscatter = skyRadiance(normalize(float3(dir.x, max(dir.y, 0.02), dir.z)), 2);
    float sun = pow(saturate(dot(dir, normalize(gSunDir.xyz))), 6);
    inscatter += gSunColor.rgb * sun * 0.05;
    return col * T + inscatter * (1 - T);
}
float3 applyFog(float3 col, float3 wp) { return aerial(col, wp); }
float lightAtten(float d, float r) {
    float q = d / r;
    float w = saturate(1 - q * q * q * q);
    return w * w / (1 + d * d * 0.35);
}
// Clustered lighting: the pixel finds its screen tile + depth slice and only walks the lights
// that touch that cluster (hundreds of street lamps stay cheap). Fallback: 16 global lights.
float3 pointLights(float3 wp, float3 n) {
    float3 acc = 0;
#ifndef SINK_DEV_DX10
    if (gCluster.w > 0.5) {
        float4 c = mul(gViewProj, float4(wp, 1));
        if (c.w <= 0) return 0;
        float2 sp = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5) * gScreen.xy;
        uint tx = min((uint)(sp.x / gCluster2.x), (uint)gCluster.x - 1);
        uint ty = min((uint)(sp.y / gCluster2.x), (uint)gCluster.y - 1);
        int sl = (int)floor(log(max(c.w, 0.01)) * gCluster2.y - gCluster2.z);
        if (sl < 0 || sl >= (int)gCluster.z) return 0;
        uint cl = ((uint)sl * (uint)gCluster.y + ty) * (uint)gCluster.x + tx;
        uint cnt = gClusterCount[cl];
        uint base = cl * (uint)gCluster2.w;
        [loop] for (uint k = 0; k < cnt; ++k) {
            uint li = gClusterIdx[base + k] * 3;
            float4 pr = gLights[li], cs = gLights[li + 1];
            float3 l = pr.xyz - wp;
            float d = length(l);
            if (d >= pr.w) continue;
            float3 ld = l / max(d, 1e-3);
            float spot = cs.w > 1 ? 1 : smoothstep(cs.w, cs.w + 0.12, dot(-ld, gLights[li + 2].xyz));
            acc += cs.rgb * lightAtten(d, pr.w) * spot * (0.15 + 0.85 * saturate(dot(n, ld)));
        }
        return acc;
    }
#endif
    int count = (int)gMisc.y;
    [loop] for (int i = 0; i < count; ++i) {
        float3 l = gLightPos[i].xyz - wp;
        float d = length(l);
        float r = gLightPos[i].w;
        if (d < r) acc += gLightCol[i].rgb * lightAtten(d, r) * (0.15 + 0.85 * saturate(dot(n, l / max(d, 1e-3))));
    }
    return acc;
}
float3 caustics(float3 wp) {
#ifdef SINK_DEV_DX10
    return 0;
#else
    float depth = gAmbGround.w - wp.y;
    if (depth <= 0 || gWater.x < 0.5) return 0;
    float t = gCamPos.w;
    float2 p = wp.xz * 0.6;
    float c = 0;
    [unroll] for (int i = 0; i < 2; ++i) {
        float2 q = p * (1 + i * 0.7) + float2(t * 0.3, t * 0.21) * (i ? -1 : 1);
        float2 f = frac(q) - 0.5, g = frac(q + 0.37 * sin(t * 0.7 + i)) - 0.5;
        c += pow(saturate(1 - length(f) * 2.2), 4) + pow(saturate(1 - length(g) * 2.2), 4);
    }
    return gSunColor.rgb * c * 0.35 * exp(-depth * 0.35);
#endif
}
float3 shade(float3 albedo, float3 n, float ao, float3 wp) {
    float3 L = normalize(gSunDir.xyz);
    float ndl = saturate(dot(n, L));
    float sh = shadowFactor(wp, n) * cloudShadow(wp);
    // Attenuate outdoor sky ambient inside deep shadowed interiors/hangars so SSGI bounce dominates
    float skyVis = lerp(0.50, 1.0, saturate(sh * 0.80 + ao * 0.55));
    float3 bounce = gSunColor.rgb * (0.045 * saturate(L.y) * saturate(0.55 - n.y * 0.45) * lerp(0.35, 1.0, sh));
    float3 c = albedo * (gSunColor.rgb * ndl * sh * lerp(0.55, 1.0, ao) + ambientLight(n) * ao * skyVis + bounce + pointLights(wp, n));
    c += albedo * caustics(wp) * saturate(n.y);
    return c;
}
// ---- rain and wet surfaces
// Height of whatever shelters this column from the rain (roof, slab, canopy), from the top-down
// occlusion map around the camera. Very low when there is no map or the point is outside it.
float rainShelterY(float2 xz) {
#ifdef SINK_DEV_DX10
    return -1e5;
#else
    float2 uv = (xz - gWeather4.xy) / max(gWeather4.z, 1);
    if (gWeather3.w < 0.5 || any(uv <= 0.001) || any(uv >= 0.999)) return -1e5;
    return gWeather4.w - gRainOcc.SampleLevel(gLinearClampC, uv, 0) * gWeather5.x;
#endif
}
// 0 = sheltered, 1 = open to the sky. Four point taps of the map with a soft height compare,
// blended bilinearly: roof edges give a smooth drip line, never stair steps.
float rainExposure(float3 wp, float3 n) {
#ifdef SINK_DEV_DX10
    return 1;
#else
    float3 p = wp + n * 0.3;
    float2 uv = (p.xz - gWeather4.xy) / max(gWeather4.z, 1);
    if (gWeather3.w < 0.5 || any(uv <= 0.002) || any(uv >= 0.998)) return 1;
    float texels = gWeather5.w;
    float2 tc = uv * texels - 0.5;
    int2 i0 = (int2)floor(tc);
    float2 f = tc - floor(tc);
    int mx = (int)texels - 1;
    float e00 = saturate((p.y - (gWeather4.w - gRainOcc.Load(int3(clamp(i0, 0, mx), 0)) * gWeather5.x) + 0.3) / 0.3);
    float e10 = saturate((p.y - (gWeather4.w - gRainOcc.Load(int3(clamp(i0 + int2(1, 0), 0, mx), 0)) * gWeather5.x) + 0.3) / 0.3);
    float e01 = saturate((p.y - (gWeather4.w - gRainOcc.Load(int3(clamp(i0 + int2(0, 1), 0, mx), 0)) * gWeather5.x) + 0.3) / 0.3);
    float e11 = saturate((p.y - (gWeather4.w - gRainOcc.Load(int3(clamp(i0 + int2(1, 1), 0, mx), 0)) * gWeather5.x) + 0.3) / 0.3);
    return lerp(lerp(e00, e10, f.x), lerp(e01, e11, f.x), f.y);
#endif
}
// Standing water: smooth multi-octave world-space noise (continuous across voxels: no squares),
// threshold lowered as the puddles fill.
float puddleMask(float2 xz) {
    float a = vnoise2(xz * 0.19 + float2(3.7, 1.1)) * 0.58 + vnoise2(xz * 0.51 + float2(-1.3, 7.7)) * 0.29
            + vnoise2(xz * 1.63 + float2(9.1, -4.4)) * 0.13;
    float th = 0.98 - gWeather2.w * 0.6;
    return smoothstep(th, th + 0.07, a);
}
// Expanding raindrop rings on standing water: two layers of jittered cells, each ring stays
// inside its own cell (radius + jitter < half a cell), so there are no seams. Returns the
// height slope (d/dx, d/dz).
float2 rainRipples(float2 xz, float t) {
    float2 sl = 0;
    [unroll] for (int k = 0; k < 2; ++k) {
        float sc = k == 0 ? 2.7 : 4.1;
        float2 p = xz * sc + k * 17.3;
        float2 c = floor(p);
        float2 f = p - c;
        float h = hash12(c + k * 31.7);
        float2 ctr = 0.5 + (float2(hash12(c + 5.1), hash12(c + 9.3)) - 0.5) * 0.3;
        float per = 0.75 + h * 0.55;
        float ph = frac(t / per + h);
        float active = step(1 - gWeather.y * 0.95, hash12(c + floor(t / per + h) * 3.17));
        float2 d = f - ctr;
        float dist = length(d);
        float x = (dist - ph * 0.33) * 20.0;
        float ring = abs(x) < 3.14159 ? sin(x) * (1 - ph) * (1 - ph) : 0;
        sl += d / max(dist, 1e-3) * ring * active * (k == 0 ? 1.0 : 0.6);
    }
    return sl * 0.35;
}
// Screen-space reflection against the previous frame's scene (one frame late, reprojected): the
// mirror image of buildings, signs, lamps and fires in the puddles on High / Ultra.
float3 wetSsr(float3 wp, float3 r, out float hit) {
    hit = 0;
    int steps = (int)gWeather3.z;
    float stepLen = 0.35;
    float3 p = wp + r * 0.08;
    float3 res = 0;
    [loop] for (int k = 0; k < steps; ++k) {
        p += r * stepLen;
        stepLen = min(stepLen * 1.18, 6.0);
        float4 c = mul(gWetPrevVP, float4(p, 1));
        if (c.w <= 0.05) break;
        float2 uv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        if (any(uv < 0) || any(uv > 1)) break;
        float sd = gPrevDepth.SampleLevel(gLinearClampC, uv, 0);
        if (sd <= 0) continue;
        float sceneZ = 0.05 / max(sd, 1e-7);
        float rayZ = c.w;
        if (rayZ > sceneZ && rayZ - sceneZ < stepLen * 2.0 + 0.3) {
            // refine between the last two steps
            float3 a = p - r * stepLen, b = p;
            [unroll] for (int j = 0; j < 4; ++j) {
                float3 m = (a + b) * 0.5;
                float4 cm = mul(gWetPrevVP, float4(m, 1));
                float2 um = float2(cm.x / cm.w * 0.5 + 0.5, 0.5 - cm.y / cm.w * 0.5);
                float zm = 0.05 / max(gPrevDepth.SampleLevel(gLinearClampC, um, 0), 1e-7);
                if (cm.w > zm) b = m; else a = m;
            }
            float4 cb = mul(gWetPrevVP, float4(b, 1));
            uv = float2(cb.x / cb.w * 0.5 + 0.5, 0.5 - cb.y / cb.w * 0.5);
            if (b.y < gAmbGround.w - 0.1) break;   // under the sea surface: not what the puddle mirrors
            float edge = saturate(min(min(uv.x, 1 - uv.x), min(uv.y, 1 - uv.y)) * 8);
            float far = saturate(1 - length(b - wp) / max(gWeather6.y, 1));
            hit = edge * far;
            res = gPrevColor.SampleLevel(gLinearClampC, uv, 0).rgb;
            break;
        }
    }
    return res;
}
// Specular from the clustered lights on wet ground: the long streaks of street lamps, fires and
// headlights that make a night street in the rain.
float3 pointLightsSpec(float3 wp, float3 n, float3 v, float power) {
    float3 acc = 0;
    if (gCluster.w < 0.5) return 0;
    float4 c = mul(gViewProj, float4(wp, 1));
    if (c.w <= 0) return 0;
    float2 sp = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5) * gScreen.xy;
    uint tx = min((uint)(sp.x / gCluster2.x), (uint)gCluster.x - 1);
    uint ty = min((uint)(sp.y / gCluster2.x), (uint)gCluster.y - 1);
    int sl = (int)floor(log(max(c.w, 0.01)) * gCluster2.y - gCluster2.z);
    if (sl < 0 || sl >= (int)gCluster.z) return 0;
    uint cl = ((uint)sl * (uint)gCluster.y + ty) * (uint)gCluster.x + tx;
    uint cnt = gClusterCount[cl];
    uint base = cl * (uint)gCluster2.w;
    [loop] for (uint k = 0; k < cnt; ++k) {
        uint li = gClusterIdx[base + k] * 3;
        float4 pr = gLights[li], cs = gLights[li + 1];
        float3 l = pr.xyz - wp;
        float d = length(l);
        if (d >= pr.w * 1.6) continue;
        float3 ld = l / max(d, 1e-3);
        float3 hv = normalize(ld - v);
        float att = saturate(1 - d / (pr.w * 1.6));
        acc += cs.rgb * pow(saturate(dot(n, hv)), power) * att * att * (power + 8) * 0.04;
    }
    return acc;
}
struct WetInfo {
    float wet;      // water film 0..1
    float puddle;   // standing water 0..1
    float darken;   // albedo multiplier
    float3 n;       // normal with raindrop ripples on standing water
};
// porous: 1 concrete / asphalt / brick / soil / wood (soak and darken), 0.5 painted / tiled,
// 0 metal / glass (a film only).
WetInfo wetSurface(float3 wp, float3 n, float porous) {
    WetInfo w;
    w.wet = 0; w.puddle = 0; w.darken = 1; w.n = n;
    if (gWeather.x < 0.002) return w;
    float expo = rainExposure(wp, n);
    float up = saturate(n.y);
    // tops soak fully; walls get the wind-driven part (and run-off streaks)
    float streak = 0.55 + 0.45 * vnoise2(float2(wp.x + wp.z, wp.y * 0.15) * 3.1);
    w.wet = gWeather.x * expo * lerp(0.45 * streak, 1.0, up);
    if (n.y > 0.92) {
        w.puddle = puddleMask(wp.xz) * saturate(gWeather2.w * 1.5) * expo;
        if (w.puddle > 0.01 && gWeather.y > 0.01) {
            float2 sl = rainRipples(wp.xz, gWeather5.z) * w.puddle * saturate(gWeather.y * 2);
            w.n = normalize(n + float3(-sl.x, 0, -sl.y));
        }
    }
    w.darken = lerp(1.0, lerp(0.86, 0.5, porous), w.wet);
    w.darken *= lerp(1.0, 0.72, w.puddle);
    return w;
}
// Adds the water film / puddle reflection to an already lit colour.
float3 wetLighting(float3 col, float3 wp, WetInfo w, float3 n0) {
    float gloss = max(w.wet * 0.55, w.puddle);
    if (gloss < 0.01) return col;
    float3 v = normalize(wp - gCamPos.xyz);
    float3 n = normalize(lerp(n0, w.n, w.puddle));
    float ndv = saturate(dot(-v, n));
    float F = 0.02 + 0.98 * pow(1 - ndv, 5);
    float3 r = reflect(v, n);
    float3 rr = normalize(float3(r.x, max(r.y, 0.02), r.z));
    float3 refl = skyRadiance(rr, lerp(4.0, 0.0, gloss));
    if (gWeather3.z > 0.5 && w.puddle > 0.25) {
        float hit;
        float3 s = wetSsr(wp, rr, hit);
        refl = lerp(refl, s, hit);
    }
    float3 L = normalize(gSunDir.xyz);
    float3 hv = normalize(L - v);
    float power = lerp(60.0, 1400.0, gloss);
    float sh = shadowFactor(wp, n) * cloudShadow(wp);
    float3 spec = gSunColor.rgb * pow(saturate(dot(n, hv)), power) * (power + 8) * 0.04 * F * sh;
    // rain in sunshine: thousands of ripples spread the sun's reflection into a broad golden
    // sheen down the wet street towards the sun
    spec += gSunColor.rgb * pow(saturate(dot(n, hv)), 36.0) * 0.55 * F * sh * gWeather6.z;
    spec += pointLightsSpec(wp, n, v, lerp(40.0, 600.0, gloss)) * lerp(0.4, 1.0, F) * gloss;
    return lerp(col, refl, F * gloss) + spec * gloss;
}
)HLSL";

// ---------------------------------------------------------------- voxels --
inline const char* kVoxel = R"HLSL(
struct VSIn {
    uint4 pos : POS;          // corner (voxel units), w: normal | ao << 3 | palette << 8
    float4 r0 : INST0;        // 3x4 model matrix rows (voxel units -> world)
    float4 r1 : INST1;
    float4 r2 : INST2;
};
struct VSOut {
    float4 pos : SV_Position;
    float3 wp : WPOS;
    float3 lp : LPOS;
    float3 n : NORMAL;
    float3 ln : LNORMAL;
    float ao : AO;
    nointerpolation uint pal : PAL;
};
static const float3 kNormals[6] = { float3(1,0,0), float3(-1,0,0), float3(0,1,0), float3(0,-1,0), float3(0,0,1), float3(0,0,-1) };
VSOut VSMain(VSIn i) {
    VSOut o;
    float4 p = float4((float3)i.pos.xyz, 1);
    float3 wp = float3(dot(i.r0, p), dot(i.r1, p), dot(i.r2, p));
    uint w = i.pos.w;
    float3 ln = kNormals[min(w & 7u, 5u)];
    float3 n = normalize(float3(dot(i.r0.xyz, ln), dot(i.r1.xyz, ln), dot(i.r2.xyz, ln)));
    o.pos = mul(gViewProj, float4(wp, 1));
    o.wp = wp;
    o.lp = p.xyz;
    o.n = n;
    o.ln = ln;
    o.ao = ((w >> 3) & 3u) / 3.0;
    o.pal = (w >> 8) & 255u;
    return o;
}
float4 PSMain(VSOut i) : SV_Target {
    float4 pe = gPal[i.pal];
    uint flags = (uint)pe.w;
    float3 cell = floor(i.lp - i.ln * 0.5);
    float h = hash13(cell + 17.0);
    float3 albedo = pe.rgb * (0.9 + 0.2 * h);
    // soft voxel edges
    float3 f = frac(i.lp);
    float3 e = min(f, 1 - f);
    float edge = 1;
    if (abs(i.ln.x) < 0.5) edge = min(edge, e.x);
    if (abs(i.ln.y) < 0.5) edge = min(edge, e.y);
    if (abs(i.ln.z) < 0.5) edge = min(edge, e.z);
    float edgeShade = lerp(0.84, 1.0, saturate(edge * 14.0));
    float ao = lerp(0.18, 1.0, i.ao * i.ao) * edgeShade;
    float3 n = normalize(i.n);
    float matRough = 0.85;
    float vDist = length(i.wp - gCamPos.xyz);
    // Continuous object-space architectural mapping (zero per-voxel square checkerboard)
    float4 pmap = gPalTexMap[i.pal];
    float tileVox = max(4.0, pmap.z * 4.0);
    float2 facePos = abs(i.ln.y) > 0.5 ? i.lp.xz : (abs(i.ln.x) > 0.5 ? float2(i.lp.z, i.lp.y) : float2(i.lp.x, i.lp.y));
    float2 tileCoord = facePos / tileVox;
    float2 ddxUv = ddx(tileCoord);
    float2 ddyUv = ddy(tileCoord);
    float2 duv = facePos * 0.125 * gTexParams2.w;
    float2 ddxDet = ddx(duv);
    float2 ddyDet = ddy(duv);
    if (gTexParams.x > 0.5 && pmap.x >= 0.0 && !(flags & 1u) && !(flags & 4u)) {
        float texFade = 1.0 - smoothstep(gTexParams.z * 0.65, max(gTexParams.z, 1.0), vDist);
        if (texFade > 0.002) {
            float2 uv = frac(tileCoord);
            float sl = pmap.x * 4.0;
            float4 m0 = sampleMatArrGrad(gMatAlbedo, uv, sl, ddxUv, ddyUv);
            float3 texRgb = m0.rgb;
            matRough = lerp(0.85, m0.a, texFade);
            int mIdx = clamp((int)pmap.x, 0, 17);
            float3 texCol;
            if (pmap.y < 0.5) {
                texCol = lerp(texRgb, pe.rgb, 0.30);
            } else {
                float3 meanC = max(gMatMean[mIdx].rgb, float3(0.06, 0.06, 0.06));
                texCol = clamp(pe.rgb * (texRgb / meanC), 0.0, 2.5);
            }
            float macroW = 0.90 + 0.20 * (vnoise2(i.wp.xz * 0.07 + i.wp.y * 0.05) * 0.65 + vnoise2(i.wp.xz * 0.23) * 0.35);
            albedo = lerp(albedo, texCol * macroW * (0.96 + 0.08 * h), texFade);
            if (gTexParams.w > 0.5) {
                float4 m1 = sampleMatArrGrad(gMatNormal, uv, sl, ddxUv, ddyUv);
                float2 nxy = m1.xy * 2.0 - 1.0;
                nxy.y = -nxy.y;
                nxy *= (0.65 * texFade);
                float nz = sqrt(saturate(1.0 - dot(nxy, nxy)));
                float3 tVec, bVec;
                basisFromNormal(n, tVec, bVec);
                n = normalize(tVec * nxy.x + bVec * nxy.y + n * nz);
                ao *= lerp(1.0, lerp(0.62, 1.0, m1.b), texFade);
            }
            if (gTexParams2.x > 0.5 && vDist < 2.2) {
                float detFade = (1.0 - smoothstep(0.6, 2.0, vDist)) * texFade;
                float3 da = gDetailAlbedo.SampleGrad(gMatSmooth, duv, ddxDet, ddyDet).rgb;
                float dm = gDetailMottle.SampleLevel(gMatSmooth, facePos * 0.08, 0.0).r;
                albedo *= lerp(1.0, (0.86 + 0.28 * da.r) * (0.94 + 0.12 * dm), detFade);
                float2 dnxy = (gDetailNormal.SampleGrad(gMatSmooth, duv, ddxDet, ddyDet).xy * 2.0 - 1.0) * (0.28 * detFade);
                float3 tVec2, bVec2;
                basisFromNormal(n, tVec2, bVec2);
                n = normalize(n + tVec2 * dnxy.x - bVec2 * dnxy.y);
            }
        }
    }
    WetInfo wi;
    wi.wet = 0; wi.puddle = 0; wi.darken = 1; wi.n = n;
    if (gWeather.x > 0.002 && !(flags & 1u)) {
        float porous = (float)((flags >> 4) & 3u) * 0.5;   // 0 metal/glass, 0.5 painted, 1 porous
        wi = wetSurface(i.wp, n, porous);
        albedo *= wi.darken;
    }
    float3 col = shade(albedo, wi.n, ao, i.wp);
    // Teardown-style PBR specular + dry Screen-Space Reflections on smooth/metallic/painted surfaces
    if (matRough < 0.58 && !(flags & 1u)) {
        float3 vDir = normalize(gCamPos.xyz - i.wp);
        float3 sDir = normalize(gSunDir.xyz);
        float3 hDir = normalize(vDir + sDir);
        float gloss = saturate((0.60 - matRough) / 0.55);
        float specPow = lerp(18.0, 110.0, gloss);
        float specAmt = pow(saturate(dot(wi.n, hDir)), specPow) * gloss * 0.34;
        col += gSunColor.rgb * specAmt * saturate(dot(wi.n, sDir));
        if (gWeather3.z > 0.5 && gloss > 0.12 && vDist < gWeather6.y) {
            float3 refl = reflect(-vDir, wi.n);
            float fr = (0.02 + 0.38 * gloss * pow(1.0 - saturate(dot(vDir, wi.n)), 4.0)) * saturate(1.0 - vDist / max(gWeather6.y, 1.0));
            float hit = 0;
            float3 sr = wetSsr(i.wp, refl, hit);
            float3 env = lerp(skyColor(refl) * 0.55, sr, hit);
            col = lerp(col, env, fr * 0.55);
        }
    }
    if (wi.wet > 0.002) col = wetLighting(col, i.wp, wi, n);
    if (flags & 4u) col += albedo * 2.5;
    if ((flags & 2u) && h > 0.42) col += albedo * 3.0 * gSunDir.w;
    float alpha = 1;
    if (flags & 1u) {
        float3 v = normalize(i.wp - gCamPos.xyz);
        float fr = 0.04 + 0.96 * pow(1 - saturate(dot(-v, n)), 5);
        float3 refl = skyColor(reflect(v, n));
        col = lerp(col * 0.6, refl, fr * 0.8 + 0.15);
        if ((flags & 2u) && h > 0.5) col += float3(1.0, 0.8, 0.5) * 1.5 * gSunDir.w;
        alpha = 0.45 + 0.4 * fr;
    }
    col = applyFog(col, i.wp);
    return float4(col, alpha);
}
)HLSL";

// --------------------------------------------------------------- terrain --
inline const char* kTerrain = R"HLSL(
Texture2D<float> gSandFine : register(t10);     // 5 cm sand height window (SNORM, toroidal)
Texture2D<float> gSandCoarse : register(t16);   // 40 cm sand height window (SNORM, toroidal)
struct VSIn {
    float3 pos : POSITION;
    uint4 nrm : NORMAL;       // signed bytes xyz, w = surface class
    float4 extra : EXTRA;     // scorch, wet, far-mesh flag
};
struct NearIn { float3 g : POSITION; };   // clipmap grid x, z (level units), level
struct VSOut {
    float4 pos : SV_Position;
    float3 wp : WPOS;
    float3 n : NORMAL;        // terrain normal WITHOUT the sand deformation (added per pixel)
    float4 sw : SCORCHWET;    // x scorch, y unused, z far-mesh flag, w near-mesh flag
};
static const float3 kSurf[13] = {
    float3(0.10, 0.17, 0.05),  // grass
    float3(0.62, 0.52, 0.36),  // sand
    float3(0.20, 0.19, 0.17),  // rock
    float3(0.17, 0.12, 0.07),  // dirt
    float3(0.06, 0.11, 0.03),  // forest
    float3(0.035, 0.035, 0.04),// asphalt
    float3(0.26, 0.25, 0.23),  // sidewalk
    float3(0.45, 0.38, 0.27),  // seabed
    float3(0.15, 0.13, 0.09),  // riverbed
    float3(0.11, 0.21, 0.05),  // park
    float3(0.33, 0.31, 0.27),  // plaza
    float3(0.05, 0.05, 0.055), // runway
    float3(0.16, 0.15, 0.07)   // scrub
};
float3 sgn(uint3 b) { return float3(b.x > 127 ? (float)b.x - 256 : (float)b.x, b.y > 127 ? (float)b.y - 256 : (float)b.y, b.z > 127 ? (float)b.z - 256 : (float)b.z) / 127.0; }
// ---- sand deformation (metres above the 2 m terrain; negative inside prints and ruts)
float sandFineAt(float2 xz) { return gSandFine.SampleLevel(gLinearWrap, xz / gSand.z, 0) * gSandParams.z; }
float sandOffset(float2 xz) {
    if (gSand.w < 0.5) return 0;
    float2 lf = xz - gSand.xy;
    float ef = min(min(lf.x, lf.y), gSand.z - max(lf.x, lf.y));   // distance inside the fine window
    float2 lc = xz - gSand2.xy;
    float ec = min(min(lc.x, lc.y), gSand2.z - max(lc.x, lc.y));
    float coarse = ec > 1 ? gSandCoarse.SampleLevel(gLinearWrap, xz / gSand2.z, 0) * gSandParams.z : 0;
    if (ef <= 0.5) return coarse * saturate((ec - 1) / 8);
    float fine = sandFineAt(xz);
    return lerp(coarse, fine, saturate((ef - 0.5) / 3.0));
}
VSOut VSMain(VSIn i) {
    VSOut o;
    o.wp = i.pos;
    o.pos = mul(gViewProj, float4(i.pos, 1));
    o.n = normalize(sgn(i.nrm.xyz));
    o.sw = float4(i.extra.x, 0, i.extra.z, 0);
    return o;
}
// Fine terrain around the camera: clipmap rings from a few centimetres up to 2 m. The 2 m level
// is exactly the terrain mesh (same samples, same triangle split) so the hand-over is seamless.
VSOut VSNear(NearIn i) {
    VSOut o;
    float s = gPass.x * exp2(i.g.z);   // gPass = (finest spacing, half-size in quads, levels)
    float M = gPass.y;
    float2 c = floor(gCamPos.xz / (2 * s)) * 2 * s;
    float2 gw = round(c / s) + i.g.xy;
    float2 p = gw * s;
    float2 dd = abs(p - gCamPos.xz);
    bool last = i.g.z > gPass.z - 0.5;
    float a = last ? 0 : saturate((max(dd.x, dd.y) / (M * s) - 0.62) / 0.26);
    float2 odd = gw - 2 * floor(gw * 0.5);
    p -= odd * s * a;
    float R = gSandParams.y;
    float d = length(p - gCamPos.xz);
    float ht = terrainHeightTri(p);
    float hs = terrainHeightSmooth(p);
    float toTri = saturate((d - (R - 14)) / 10);
    float h = ht + clamp(hs - ht, -0.08, 0.08) * (1 - toTri);
    float e = max(s, 0.05);
    float hx0 = terrainHeightSmooth(p - float2(e, 0)), hx1 = terrainHeightSmooth(p + float2(e, 0));
    float hz0 = terrainHeightSmooth(p - float2(0, e)), hz1 = terrainHeightSmooth(p + float2(0, e));
    float3 n = normalize(float3(hx0 - hx1, 2 * e, hz0 - hz1));
    float def = sandOffset(p) * (1 - saturate((d - (R - 4)) / 4));
    o.wp = float3(p.x, h + def, p.y);
    o.pos = mul(gViewProj, float4(o.wp, 1));
    o.n = n;
    o.sw = float4(0, 0, 0, 1);
    return o;
}
// ---- surface materials with smooth, noise-broken borders (no 2 m cells)
float scorchAt(float2 xz) {
    float2 g = (xz - gTerrainTex.xy) / gTerrainTex2.z;
    int2 b = int2(floor(g));
    float2 f = g - b;
    int n = (int)gTerrainTex.z;
    int2 lo = clamp(b, int2(0, 0), int2(n - 1, n - 1)), hi = clamp(b + 1, int2(0, 0), int2(n - 1, n - 1));
    float v0 = (float)(gTerrainS.Load(int3(lo.x, lo.y, 0)) >> 4), v1 = (float)(gTerrainS.Load(int3(hi.x, lo.y, 0)) >> 4);
    float v2 = (float)(gTerrainS.Load(int3(lo.x, hi.y, 0)) >> 4), v3 = (float)(gTerrainS.Load(int3(hi.x, hi.y, 0)) >> 4);
    return lerp(lerp(v0, v1, f.x), lerp(v2, v3, f.x), f.y) / 15.0;
}
struct Mix { float3 albedo; float sand; float rock; float paved; };
Mix surfaceMix(float2 xz, float dist) {
    Mix m;
    m.albedo = 0; m.sand = 0; m.rock = 0; m.paved = 0;
    float2 jit = float2(vnoise2(xz * 0.23), vnoise2(xz * 0.23 + 17.3)) - 0.5;
    float2 g = (xz - gTerrainTex.xy) / gTerrainTex2.z + jit * 0.9;
    int2 b = int2(floor(g));
    float2 f = g - b;
    f = smoothstep(0.2, 0.8, f);
    int n = (int)gTerrainTex.z;
    float big = vnoise2(xz * 0.013) * 0.6 + vnoise2(xz * 0.071) * 0.4;
    float mid = vnoise2(xz * 0.9);
    [unroll] for (int k = 0; k < 4; ++k) {
        int2 q = clamp(b + int2(k & 1, k >> 1), int2(0, 0), int2(n - 1, n - 1));
        uint cls = min(gTerrainS.Load(int3(q, 0)) & 15u, 12u);
        float w = ((k & 1) ? f.x : 1 - f.x) * ((k >> 1) ? f.y : 1 - f.y);
        float3 c = kSurf[cls];
        bool isSand = cls == 1u || cls == 7u;
        bool paved = cls == 5u || cls == 6u || cls == 10u || cls == 11u;
        float var = isSand ? 0.9 + 0.2 * big : (paved ? 0.93 + 0.14 * mid * saturate(1 - dist / 80) : 0.75 + 0.5 * big);
        if (cls == 0u || cls == 4u || cls == 9u) c = lerp(c, c * float3(1.3, 1.15, 0.7), big);   // grass hue variation
        m.albedo += c * var * w;
        m.sand += isSand ? w : 0;
        m.rock += cls == 2u ? w : 0;
        m.paved += paved ? w : 0;
    }
    return m;
}
float grain(float2 xz) { return (vnoise2(xz * 90.0) * 0.6 + vnoise2(xz * 233.0) * 0.4 - 0.5) * 0.0012; }
float swashLevel(float2 xz) {
    float t = gSandParams.w;
    float ph = t * 0.41 + vnoise2(xz * 0.025) * 6.2831853 + vnoise2(xz * 0.11) * 1.5;
    float run = 0.5 + 0.5 * sin(ph);
    return gTerrainTex2.w + 0.08 + 0.42 * run * run;
}
float4 PSMain(VSOut i) : SV_Target {
    float2 dxz = i.wp.xz - gCamPos.xz;
    float flat = length(dxz);
    if (i.sw.w < 0.5 && i.sw.z < 0.5 && gSandParams.y > 0 && flat < gSandParams.y) discard;   // near clipmap covers it
    if (i.sw.w > 0.5 && flat >= gSandParams.y) discard;
    float dist = length(i.wp - gCamPos.xyz);
    float3 vdir = normalize(i.wp - gCamPos.xyz);
    float2 xz = i.wp.xz;
    Mix m = surfaceMix(xz, dist);
    float3 n = normalize(i.n);
    float3 albedo = m.albedo;
    float sand = saturate(m.sand);
    float terrY = i.wp.y - (i.sw.w > 0.5 ? sandOffset(xz) : 0);
    float sea = gTerrainTex2.w;
    float wet = (1 - smoothstep(sea + 0.25, sea + 1.1, terrY)) * sand;
    float swash = swashLevel(xz);
    float film = saturate((swash - terrY) / 0.03) * sand * saturate(1 - (sea - terrY) / 0.6);
    wet = max(wet, saturate((swash + 0.25 - terrY) / 0.25) * sand);
    float spec = 0, specPow = 60, sunShadow = 1;
    float3 L = normalize(gSunDir.xyz);
    // Crisp high-frequency micro-detail on grass, soil, rock and asphalt near camera (matches 12.5 cm voxels)
    if (dist < 90.0 && sand < 0.75) {
        float fade = saturate(1.0 - dist / 90.0) * (1.0 - sand);
        float g1 = vnoise2(xz * 6.5);
        float g2 = vnoise2(xz * 24.0 + 7.3);
        float g3 = vnoise2(xz * 68.0 - 3.1);
        float micro = (g1 * 0.45 + g2 * 0.35 + g3 * 0.20) - 0.5;
        albedo *= lerp(1.0, 1.0 + micro * (m.paved > 0.5 ? 0.20 : 0.38), fade);
        if (dist < 42.0) {
            float nf = saturate(1.0 - dist / 42.0) * (1.0 - sand);
            float eT = 0.04;
            float hxT = vnoise2((xz + float2(eT, 0)) * 18.0) * 0.6 + vnoise2((xz + float2(eT, 0)) * 52.0) * 0.4;
            float hzT = vnoise2((xz + float2(0, eT)) * 18.0) * 0.6 + vnoise2((xz + float2(0, eT)) * 52.0) * 0.4;
            float hcT = vnoise2(xz * 18.0) * 0.6 + vnoise2(xz * 52.0) * 0.4;
            float amp = m.paved > 0.5 ? 0.012 : 0.032;
            n = normalize(n + float3(-(hxT - hcT) / eT, 0, -(hzT - hcT) / eT) * (amp * nf));
        }
    }
    // Precompute screen-space gradients outside dynamic branches for SampleGrad
    float2 sScale = xz * 0.34;   // ~3m per 4K photogrammetry tile
    float2 sDdx = ddx(sScale), sDdy = ddy(sScale);
    float2 sDetUv = xz * gTexParams2.w;
    float2 sDetDdx = ddx(sDetUv), sDetDdy = ddy(sDetUv);
    if (sand > 0.01 && dist < 700) {
        float detail = saturate(1 - dist / 700);
        float defo = sandOffset(xz);
        float steps = gSandParams.x;
        float coarseMix = smoothstep(0.32, 0.74, vnoise2(xz * 0.042));
        float wetBlend = saturate(wet * 1.15);

        // Real 4K Photogrammetry POM using Displacement channel (zero straight-line ripples)
        if (gSand4kInfo.x > 0.5 && steps > 0.5 && dist < 28) {
            float3 v = vdir;
            float2 stepXZ = v.xz / max(-v.y, 0.14) * (0.042 / steps);
            float hgt = 1.0, dh = 1.0 / steps;
            float2 p = xz;
            [loop] for (int k = 0; k < 24; ++k) {
                if (k >= (int)steps) break;
                float2 pScale = p * 0.34;
                int2 pCell = int2(floor(pScale));
                uint ph = voxelHash3(int3(pCell.x, 7, pCell.y));
                float2 pUv = rotFlipUv(frac(pScale), (ph >> 2u) & 3u, (ph >> 4u) & 1u);
                float hDry = lerp(gSand4kPbr.SampleLevel(gMatSmooth, float3(pUv, 1.0), 0).a,
                                  gSand4kPbr.SampleLevel(gMatSmooth, float3(pUv, 2.0), 0).a, coarseMix * 0.45);
                float hWet = gSand4kPbr.SampleLevel(gMatSmooth, float3(pUv, 0.0), 0).a;
                float hh = lerp(hDry, hWet, wetBlend);
                if (hh >= hgt) break;
                p += stepXZ;
                hgt -= dh;
            }
            xz = lerp(xz, p, saturate(1 - dist / 28) * sand);
            defo = sandOffset(xz);
        }

        // Deformable SandField heightfield normal (footprints, tire ruts, craters) + organic grain
        float e = 0.03;
        float hC = defo + grain(xz) * detail;
        float hX = sandOffset(xz + float2(e, 0)) + grain(xz + float2(e, 0)) * detail;
        float hZ = sandOffset(xz + float2(0, e)) + grain(xz + float2(0, e)) * detail;
        float3 dn = float3(-(hX - hC) / e, 0, -(hZ - hC) / e) * sand;
        n = normalize(n + dn * detail);

        if (steps > 0.5 && dist < 65 && L.y > 0.02) {
            float2 sd = L.xz / max(length(L.xz), 1e-3);
            float rise = L.y / max(length(L.xz), 0.05);
            float occl = 0;
            int ss = (int)max(4, steps * 0.6);
            [loop] for (int k = 1; k <= 12; ++k) {
                if (k > ss) break;
                float2 q = xz + sd * (k * 0.035);
                float hq = sandOffset(q);
                occl = max(occl, (hq - (hC + rise * k * 0.035)) / 0.0045);
            }
            sunShadow = 1 - saturate(occl) * 0.90 * saturate(1 - dist / 65);
        }

        if (gSand4kInfo.x > 0.5) {
            // Always full 4096px BC7 photogrammetry sand (Dense Sand + Ground054 + Ground029)
            float sandFade = (1.0 - smoothstep(180.0, 420.0, dist)) * sand;
            if (sandFade > 0.002) {
                float2 stUvBase = xz * 0.34;
                int2 sCell = int2(floor(stUvBase));
                uint shash = voxelHash3(int3(sCell.x, 7, sCell.y));
                uint rotB = (shash >> 2u) & 3u, flipB = (shash >> 4u) & 1u;
                float2 sUv = rotFlipUv(frac(stUvBase), rotB, flipB);

                float4 a0 = gSand4kAlbedo.SampleGrad(gMatSmooth, float3(sUv, 0.0), sDdx, sDdy); // Dense Sand
                float4 a1 = gSand4kAlbedo.SampleGrad(gMatSmooth, float3(sUv, 1.0), sDdx, sDdy); // Ground054
                float4 a2 = gSand4kAlbedo.SampleGrad(gMatSmooth, float3(sUv, 2.0), sDdx, sDdy); // Ground029
                float4 aDry = lerp(a1, a2, coarseMix * 0.45);
                float4 aMix = lerp(aDry, a0, wetBlend);

                float4 p0 = gSand4kPbr.SampleGrad(gMatSmooth, float3(sUv, 0.0), sDdx, sDdy);
                float4 p1 = gSand4kPbr.SampleGrad(gMatSmooth, float3(sUv, 1.0), sDdx, sDdy);
                float4 p2 = gSand4kPbr.SampleGrad(gMatSmooth, float3(sUv, 2.0), sDdx, sDdy);
                float4 pDry = lerp(p1, p2, coarseMix * 0.45);
                float4 pMix = lerp(pDry, p0, wetBlend);

                float macroV = 0.90 + 0.20 * (vnoise2(xz * 0.017) * 0.6 + vnoise2(xz * 0.091) * 0.4);
                float3 sCol = aMix.rgb * macroV * lerp(0.75, 1.05, aMix.a); // AO cavity darkening
                float3 meanDry = lerp(gSand4kMean[1].rgb, gSand4kMean[2].rgb, coarseMix * 0.45);
                float3 meanS = max(lerp(meanDry, gSand4kMean[0].rgb, wetBlend), float3(0.08, 0.08, 0.08));
                float3 sNormCol = clamp(albedo * (sCol / meanS), 0.0, 2.2);
                albedo = lerp(albedo, lerp(sNormCol, sCol, 0.55), sandFade * 0.92);

                float2 snxy = pMix.xy * 2.0 - 1.0;
                snxy.y = -snxy.y;
                snxy = rotFlipNormXY(snxy, rotB, flipB) * (0.85 * sandFade * (1.0 - wet * 0.40));
                float3 tVecS, bVecS;
                basisFromNormal(n, tVecS, bVecS);
                n = normalize(n + tVecS * snxy.x + bVecS * snxy.y);

                // Cavity micro-shadowing from real 4K displacement map under low sun
                sunShadow *= lerp(0.82, 1.05, pMix.a);
            }
        } else if (gTexParams.x > 0.5) {
            // Fallback to textures.pak sand_01 + gravelly_sand if sand_4k.pak is not built yet
            float sandFade = (1.0 - smoothstep(gTexParams.z * 0.65, max(gTexParams.z, 1.0), dist)) * sand;
            if (sandFade > 0.002) {
                float2 stUvBase = xz * 0.55;
                int2 sCell = int2(floor(stUvBase));
                uint shash = voxelHash3(int3(sCell.x, 7, sCell.y));
                float2 sUv = rotFlipUv(frac(stUvBase), (shash >> 2u) & 3u, (shash >> 4u) & 1u);
                float4 sm0 = sampleMatArrGrad(gMatAlbedo, sUv, 11.0, sDdx, sDdy);
                float4 gm0 = sampleMatArrGrad(gMatAlbedo, sUv, 19.0, sDdx, sDdy);
                float3 sCol = lerp(sm0.rgb, gm0.rgb, coarseMix * 0.38);
                float3 meanS = max(lerp(gMatMean[2].rgb, gMatMean[4].rgb, coarseMix * 0.38), float3(0.08, 0.08, 0.08));
                albedo = lerp(albedo, clamp(albedo * (sCol / meanS), 0.0, 2.2), sandFade * 0.85);
            }
        }

        // compressed sand in prints is darker (AO), loose sunlit berms are brighter
        albedo *= lerp(1.0, 0.78, saturate(-defo / 0.03) * sand);
        albedo *= lerp(1.0, 1.10, saturate(defo / 0.03) * sand);
        // dual-layer stochastic quartz micro-glints (dry sand only, breaks plastic look)
        if (dist < 32) {
            float3 hv = normalize(L - vdir);
            float2 cell1 = floor(xz * 145.0);
            float3 fn1 = normalize(float3(hash12(cell1) - 0.5, 0.32, hash12(cell1 + 7.7) - 0.5));
            float gl1 = pow(saturate(dot(fn1, hv)), 950) * step(0.80, hash12(cell1 + 3.3));
            float2 cell2 = floor(xz * 310.0);
            float3 fn2 = normalize(float3(hash12(cell2 + 13.1) - 0.5, 0.28, hash12(cell2 + 19.4) - 0.5));
            float gl2 = pow(saturate(dot(fn2, hv)), 1200) * step(0.84, hash12(cell2 + 5.1));
            float glFade = saturate(1 - dist / 32) * (1 - wet) * sand * sunShadow;
            spec += (gl1 * 48.0 + gl2 * 55.0 * saturate(1 - dist / 14)) * glFade;
        }
        // damp-to-wet shoreline gradient: natural darkening & glossy Fresnel water film
        float damp = saturate((swash + 0.55 - terrY) / 0.55) * sand;
        albedo *= lerp(1.0, 0.72, damp * (1.0 - wet));
        albedo *= lerp(1.0, 0.54, wet);
        float3 hv2 = normalize(L - vdir);
        spec += pow(saturate(dot(n, hv2)), 120) * (wet * 0.9 + film * 3.2) * sand;
    }
    float slope = 1 - n.y;
    float steepRock = saturate((slope - 0.45) * 3) * (1 - sand) * (1 - m.paved);
    albedo = lerp(albedo, float3(0.2, 0.19, 0.17), steepRock);   // steep -> rock
    // Seamless dual-layer macro terrain texturing (zero square grid tiles on any quality preset)
    float2 tScale1 = xz * 0.14;   // ~7.1 m wide macro layer
    float2 tScale2 = float2(xz.x * 0.80 - xz.y * 0.60, xz.x * 0.60 + xz.y * 0.80) * 0.31 + float2(0.37, 0.71);
    float2 tDdx1 = ddx(tScale1), tDdy1 = ddy(tScale1);
    float2 tDdx2 = ddx(tScale2), tDdy2 = ddy(tScale2);
    float2 tZy = i.wp.zy * 0.25;
    float2 tXy = i.wp.xy * 0.25;
    float2 tZyDdx = ddx(tZy), tZyDdy = ddy(tZy);
    float2 tXyDdx = ddx(tXy), tXyDdy = ddy(tXy);
    float2 tDetUv = xz * gTexParams2.w;
    float2 tDetDdx = ddx(tDetUv), tDetDdy = ddy(tDetUv);
    if (gTexParams.x > 0.5 && sand < 0.99) {
        float terrFade = (1.0 - smoothstep(gTexParams.z * 0.65, max(gTexParams.z, 1.0), dist)) * (1.0 - sand);
        if (terrFade > 0.002) {
            uint domCls = min(terrainSurface(xz) & 15u, 12u);
            float tMat = 13.0;
            if (domCls == 2u || steepRock > 0.35) tMat = 15.0;
            else if (domCls == 3u || domCls == 8u) tMat = 14.0;
            else if (domCls == 5u || domCls == 11u) tMat = 2.0;
            else if (domCls == 6u || domCls == 10u) tMat = 0.0;
            else if (domCls == 12u) tMat = 16.0;
            float2 tUv1 = frac(tScale1);
            float2 tUv2 = frac(tScale2);
            float tSl1 = tMat * 4.0;
            float tSl2 = tMat * 4.0 + 1.0;
            float mixW = smoothstep(0.25, 0.75, vnoise2(xz * 0.065));
            float4 tmA = sampleMatArrGrad(gMatAlbedo, tUv1, tSl1, tDdx1, tDdy1);
            float4 tmB = sampleMatArrGrad(gMatAlbedo, tUv2, tSl2, tDdx2, tDdy2);
            float3 tCol = lerp(tmA.rgb, tmB.rgb, mixW);
            float macroV = 0.88 + 0.24 * (vnoise2(xz * 0.019) * 0.65 + vnoise2(xz * 0.083) * 0.35);
            tCol *= macroV;
            if (steepRock > 0.05) {
                float3 triW = pow(abs(n), 4.0);
                triW /= max(triW.x + triW.y + triW.z, 1e-4);
                float rockSl = 15.0 * 4.0;
                float3 cx = sampleMatArrGrad(gMatAlbedo, frac(tZy), rockSl, tZyDdx, tZyDdy).rgb;
                float3 cz = sampleMatArrGrad(gMatAlbedo, frac(tXy), rockSl, tXyDdx, tXyDdy).rgb;
                float3 triCol = cx * triW.x + tCol * triW.y + cz * triW.z;
                tCol = lerp(tCol, triCol * macroV, steepRock);
            }
            float3 meanT = max(gMatMean[clamp((int)tMat, 0, 17)].rgb, float3(0.06, 0.06, 0.06));
            float3 tNorm = clamp(albedo * (tCol / meanT), 0.0, 2.2);
            albedo = lerp(albedo, lerp(tNorm, tCol, 0.35), terrFade * 0.85);
            if (gTexParams.w > 0.5) {
                float4 tm1A = sampleMatArrGrad(gMatNormal, tUv1, tSl1, tDdx1, tDdy1);
                float4 tm1B = sampleMatArrGrad(gMatNormal, tUv2, tSl2, tDdx2, tDdy2);
                float2 tnxy = lerp(tm1A.xy, tm1B.xy, mixW) * 2.0 - 1.0;
                tnxy.y = -tnxy.y;
                tnxy *= (0.55 * terrFade);
                float3 tVec, bVec;
                basisFromNormal(n, tVec, bVec);
                n = normalize(n + tVec * tnxy.x + bVec * tnxy.y);
            }
            if (gTexParams2.x > 0.5 && dist < 2.2) {
                float detF = (1.0 - smoothstep(0.6, 2.0, dist)) * terrFade;
                float3 da = gDetailAlbedo.SampleGrad(gMatSmooth, tDetUv, tDetDdx, tDetDdy).rgb;
                albedo *= lerp(1.0, 0.86 + 0.28 * da.r, detF);
            }
        }
    }
    float scorch = i.sw.w > 0.5 ? scorchAt(xz) : i.sw.x;
    albedo = lerp(albedo, float3(0.03, 0.028, 0.025), saturate(scorch * 1.2));
    WetInfo wi;
    wi.wet = 0; wi.puddle = 0; wi.darken = 1; wi.n = n;
    float3 nDry = n;
    if (gWeather.x > 0.002) {
        // asphalt, soil, rock and sand soak; runways and plazas pond
        wi = wetSurface(i.wp, n, 1.0);
        wi.puddle *= lerp(0.6, 1.0, saturate(m.paved + (1 - sand) * 0.5));
        albedo *= wi.darken;
        n = wi.n;
    }
    float sh = shadowFactor(i.wp, n) * cloudShadow(i.wp) * sunShadow;
    float ndl = saturate(dot(n, L));
    float3 col = albedo * (gSunColor.rgb * ndl * sh + ambientLight(n) + pointLights(i.wp, n));
    float sssSand = saturate(dot(n, L) * 0.5 + 0.5) * (1.0 - ndl) * (1.0 - wet) * sand * 0.22;
    col += albedo * gSunColor.rgb * float3(1.0, 0.85, 0.60) * sssSand * (0.35 + 0.65 * sh);
    col += albedo * caustics(i.wp) * saturate(n.y);
    col += gSunColor.rgb * spec * sh * saturate(dot(n, L) + 0.2);
    // Shoreline water & surf foam handled exclusively by kWater (no duplicate swash layer)
    if (wi.wet > 0.002) col = wetLighting(col, i.wp, wi, nDry);
    col = applyFog(col, i.wp);
    return float4(col, 1);
}
)HLSL";

// ------------------------------------------------------------------- sky --
inline const char* kSky = R"HLSL(
struct VSOut { float4 pos : SV_Position; float2 ndc : NDC; };
VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.ndc = uv * float2(2, -2) + float2(-1, 1);
    o.pos = float4(o.ndc, 0, 1);
    return o;
}
float fbm2(float2 p) {
    float v = 0, a = 0.5;
    [unroll] for (int i = 0; i < 4; ++i) {
        v += a * gCloudNoise.SampleLevel(gLinearWrap, float3(p, 0.5), 0).r;
        p *= 2.03;
        a *= 0.5;
    }
    return v;
}
float4 PSMain(VSOut i) : SV_Target {
    float4 a = mul(gInvViewProj, float4(i.ndc, 1, 1));
    float4 b = mul(gInvViewProj, float4(i.ndc, 0.0001, 1));
    float3 d = normalize(b.xyz / b.w - a.xyz / a.w);
    if (gMisc.x > 0.5) return float4(float3(0.01, 0.05, 0.06) * (gSunColor.rgb + 0.2), 1);
    float3 col = skyRadiance(d, 0);
    float3 L = normalize(gSunDir.xyz);
    float night = gSunDir.w;
    // sun disk with limb darkening (gSunColor already includes the atmosphere's transmittance)
    float s = dot(d, L);
    float disk = smoothstep(0.99985, 0.99992, s);
    col += gSunColor.rgb * disk * 400 * (1 - night);
    // moon
    float3 M = normalize(gMoonDir.xyz);
    float m = dot(d, M);
    float mdisk = smoothstep(0.99965, 0.99975, m);
    float3 mn = normalize(d - M * m);
    float lit = saturate(0.5 + 0.5 * dot(mn, normalize(L - M * dot(L, M))) * gMoonDir.w);
    col += float3(0.9, 0.92, 1.0) * mdisk * (0.15 + 2.5 * lit) * saturate(M.y * 4);
    // stars
    if (night > 0.01 && d.y > 0) {
        float2 g = floor(float2(atan2(d.z, abs(d.x) + abs(d.z) > 1e-6 ? d.x : 1e-6) * 300, asin(d.y) * 300));
        float st = hash12(g);
        float tw = 0.7 + 0.3 * sin(gCamPos.w * 3 + st * 50);
        col += step(0.9975, st) * (st - 0.9975) * 300 * night * tw * float3(0.8, 0.85, 1.0) * saturate(d.y * 5);
    }
    // flat cloud layer when volumetric clouds are off
    if (gCloudParams.z < 0.5 && d.y > 0.02) {
        float t = 2000 / d.y;
        float cov = cloudCover2D(gCamPos.xz + d.xz * t) * saturate(d.y * 6);
        float3 cc = ambientLight(float3(0, 1, 0)) * 1.2 + gSunColor.rgb * (0.25 + 0.35 * pow(saturate(s), 4));
        // storm deck: dense, dark, with rolling darker bands moving with the wind
        float band = vnoise2((gCamPos.xz + d.xz * t) * 0.0011 + float2(gWeather5.z * 0.004, 0));
        cc *= lerp(1.0, lerp(0.38, 0.16, band), gWeather.z);
        float3 fp = gWeather2.xyz - gCamPos.xyz;
        float glow = gWeather.w * exp(-length(d * t - float3(fp.x, 0, fp.z) * float3(1, 0, 1)) / 1400.0);
        cc += float3(0.7, 0.78, 1.0) * glow * 2.0;
        col = lerp(col, cc, saturate(cov * lerp(0.9, 1.0, gWeather.z)));
    }
    return float4(col, 1);
}
)HLSL";

// ----------------------------------------------------------------- water --
inline const char* kWater = R"HLSL(
Texture2DArray gOceanDisp : register(t12);    // per cascade: xyz displacement (m), w foam
Texture2DArray gOceanDeriv : register(t13);   // per cascade: x dh/dx, y dh/dz, z jacobian
Texture2D gDepthCopy : register(t14);         // reverse-Z depth of the opaque scene
Texture2D gColorCopy : register(t15);         // HDR colour of the opaque scene
struct VSIn { float3 g : POSITION; };         // grid x, grid z (level units), level
struct VSOut {
    float4 pos : SV_Position;
    float3 wp : WPOS;
    float2 xz : GRIDXZ;       // undisplaced position (texture lookups)
    float3 n : NORMAL;        // analytic normal (Gerstner fallback)
    float h : HEIGHT;
    float2 fade : FADE;       // x distance fade, y shallow-water factor
};
static const float kNear = 0.05;
// swell variation over kilometres so the cascades never read as a repeating pattern
float swell(float2 p) {
    float t = gWater.z;
    float a = vnoise2(p / 1900.0 + float2(t * 0.0011, 0)) * 0.6 + vnoise2(p / 610.0 + float2(3.7, t * 0.0023)) * 0.4;
    return lerp(1.0, 0.55 + 0.9 * a, gWater2.w);
}
float3 gerstner(float2 p, float t, out float3 n) {
    float2 d1 = normalize(float2(1, 0.3)), d2 = normalize(float2(-0.4, 1)), d3 = normalize(float2(0.7, -0.7)), d4 = normalize(float2(-0.9, -0.2));
    float a1 = 0.45, a2 = 0.25, a3 = 0.12, a4 = 0.06, k1 = 0.06, k2 = 0.11, k3 = 0.27, k4 = 0.55;
    float s1 = dot(d1, p) * k1 + t * 0.77, s2 = dot(d2, p) * k2 + t * 1.04, s3 = dot(d3, p) * k3 + t * 1.6, s4 = dot(d4, p) * k4 + t * 2.3;
    float h = a1 * sin(s1) + a2 * sin(s2) + a3 * sin(s3) + a4 * sin(s4);
    float2 g = d1 * (a1 * k1 * cos(s1)) + d2 * (a2 * k2 * cos(s2)) + d3 * (a3 * k3 * cos(s3)) + d4 * (a4 * k4 * cos(s4));
    float2 hor = d1 * (a1 * 0.6 * cos(s1)) + d2 * (a2 * 0.6 * cos(s2));
    n = normalize(float3(-g.x, 1, -g.y));
    return float3(hor.x, h, hor.y);
}
float cascadeSize(int c) { return c == 0 ? gWater2.x : (c == 1 ? gWater2.y : gWater2.z); }
VSOut VSMain(VSIn i) {
    VSOut o;
    // ---- clipmap ring: grid-locked vertices (no swimming), morphed towards the next level near the edge
    float s = gWaterMesh.x * exp2(i.g.z), M = gWaterMesh.y;
    float2 c = floor(gCamPos.xz / (2 * s)) * 2 * s;
    float2 gw = round(c / s) + i.g.xy;
    float2 p = gw * s;
    float2 dd = abs(p - gCamPos.xz);
    float a = saturate((max(dd.x, dd.y) / (M * s) - 0.62) / 0.26);
    float2 odd = gw - 2 * floor(gw * 0.5);
    p -= odd * s * a;
    float dist = length(p - gCamPos.xz);
    float fade = saturate(1 - (dist - 6000) / 9000);
    // shallow water: waves shrink over the beach so the shoreline stays smooth
    float depth = gAmbGround.w - terrainHeightTri(p);
    float shallow = gTerrainTex.w > 0.5 ? saturate(depth / 7.0) : 1.0;
    shallow = shallow * shallow * (3 - 2 * shallow);
    float3 n = float3(0, 1, 0);
    float3 disp = 0;
    if (gWater.w > 0.5) {
        float sw = swell(p);
        int count = (int)gWater.y;
        [loop] for (int k = 0; k < count; ++k) {
            float L = cascadeSize(k);
            float lod = max(0, log2(max(s, 0.01) * gWater.w / L));   // gWater.w = FFT size N
            float w = k == 0 ? sw : (k == 1 ? lerp(1, sw, 0.5) : 1);
            disp += gOceanDisp.SampleLevel(gLinearWrap, float3(p / L, k), lod).xyz * w;
        }
        disp.xz *= gWaterMesh.w;
    } else {
        disp = gerstner(p, gWater.z, n);
    }
    disp *= fade * lerp(0.12, 1.0, shallow);
    o.wp = float3(p.x + disp.x, gAmbGround.w + disp.y, p.y + disp.z);
    o.xz = p;
    o.n = n;
    o.h = disp.y;
    o.fade = float2(fade, shallow);
    o.pos = mul(gViewProj, float4(o.wp, 1));
    return o;
}
struct VSInDyn { float3 pos : POSITION; float3 n : NORMAL; float2 fd : TEXCOORD0; };
VSOut VSMainDyn(VSInDyn i) {
    VSOut o;
    o.wp = i.pos;
    o.xz = i.pos.xz;
    o.n = normalize(i.n);
    o.h = i.fd.x;
    o.fade = float2(1.0, saturate(i.fd.y / 2.5));
    o.pos = mul(gViewProj, float4(o.wp, 1));
    return o;
}
float viewZ(float depth) { return kNear / max(depth, 1e-7); }

// Dual-layer animated underwater sun caustics (UE4_FFT_Ocean + tuxalin refraction feel)
float waterCaustics(float2 p, float t) {
    float2 p1 = p * 0.62 + float2(t * 0.21, -t * 0.16);
    float2 p2 = float2(p.x * 0.82 - p.y * 0.57, p.x * 0.57 + p.y * 0.82) * 0.76 + float2(-t * 0.18, t * 0.24);
    float c1 = 1.0 - saturate(abs(vnoise2(p1) - 0.5) * 4.4);
    float c2 = 1.0 - saturate(abs(vnoise2(p2) - 0.5) * 4.4);
    return pow(saturate(c1 * c2 * 1.5), 2.1);
}

// High-frequency near-field capillary wind ripples (0..140m) for crisp shoreline shimmer
float2 waterCapillary(float2 xz, float t, float dist) {
    float fade = saturate(1.0 - dist / 140.0);
    if (fade <= 0.001) return float2(0, 0);
    float2 q1 = xz * 1.85 + float2(t * 0.42, t * 0.29);
    float2 q2 = xz * 4.60 + float2(-t * 0.55, t * 0.37);
    float e = 0.04;
    float h0 = fbmN(q1, 2) * 0.65 + vnoise2(q2) * 0.35;
    float hx = fbmN(q1 + float2(e, 0), 2) * 0.65 + vnoise2(q2 + float2(e, 0)) * 0.35;
    float hz = fbmN(q1 + float2(0, e), 2) * 0.65 + vnoise2(q2 + float2(0, e)) * 0.35;
    return float2(-(hx - h0) / e, -(hz - h0) / e) * (0.042 * fade);
}

// Physically-based GGX microfacet specular NDF
float waterGGX(float ndh, float r) {
    float a = max(r * r, 0.00035);
    float a2 = a * a;
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    return a2 / max(3.14159265 * d * d, 1e-6);
}

float3 ssr(float3 wp, float3 r, out float hit) {
    hit = 0;
    int steps = gWater.x > 2.5 ? 36 : 18;
    float stepLen = 0.9;
    float3 p = wp;
    float3 prevP = wp;
    float3 res = 0;
    [loop] for (int k = 0; k < steps; ++k) {
        prevP = p;
        p += r * stepLen;
        stepLen *= 1.24;
        float4 c = mul(gViewProj, float4(p, 1));
        if (c.w <= 0) break;
        float2 uv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        if (any(uv < 0) || any(uv > 1)) break;
        float sceneD = gDepthCopy.SampleLevel(gLinearClampC, uv, 0).r;
        float rayZ = c.w, sceneZ = viewZ(sceneD);
        if (sceneD > 0 && rayZ > sceneZ && rayZ - sceneZ < stepLen * 2.5) {
            // 1-step midpoint refinement to eliminate ray-step banding
            float3 midP = 0.5 * (prevP + p);
            float4 mc = mul(gViewProj, float4(midP, 1));
            if (mc.w > 0) {
                float2 muv = float2(mc.x / mc.w * 0.5 + 0.5, 0.5 - mc.y / mc.w * 0.5);
                if (all(muv >= 0) && all(muv <= 1)) {
                    float mD = gDepthCopy.SampleLevel(gLinearClampC, muv, 0).r;
                    if (mD > 0 && mc.w > viewZ(mD)) uv = muv;
                }
            }
            float e = saturate(1 - abs(uv.x - 0.5) * 2) * saturate(1 - abs(uv.y - 0.5) * 2) * 4;
            hit = saturate(e) * (1 - (float)k / steps);
            res = gColorCopy.SampleLevel(gLinearClampC, uv, 0).rgb;
            break;
        }
    }
    return res;
}

// Multi-scale lacy foam texture (tuxalin + UE4_FFT_Ocean aerated foam)
float foamTexture(float2 p, float t) {
    float a = gCloudNoise.SampleLevel(gLinearWrap, float3(p * 0.21, t * 0.013), 0).r;
    float b = gCloudNoise.SampleLevel(gLinearWrap, float3(p * 0.77 + 0.31, t * 0.021 + 0.5), 0).r;
    float lace = 1.0 - abs(vnoise2(p * 1.9 + float2(t * 0.08, -t * 0.06)) - 0.5) * 2.0;
    return saturate(a * 0.45 + b * 0.40 + lace * 0.30 - 0.12);
}

float4 PSMain(VSOut i) : SV_Target {
    float3 vdir = normalize(i.wp - gCamPos.xyz);
    float dist = length(i.wp - gCamPos.xyz);
    float t = gWater.z;
    float3 n;
    float foam = 0, jac = 1;
    float rough = 0.022 + 0.22 * saturate(dist / 3600);
    if (gWater.w > 0.5) {
        float sw = swell(i.xz);
        float2 sl = 0;
        int count = (int)gWater.y;
        [loop] for (int k = 0; k < count; ++k) {
            float L = cascadeSize(k);
            float w = k == 0 ? sw : (k == 1 ? lerp(1, sw, 0.5) : 1);
            float4 d = gOceanDeriv.Sample(gLinearWrap, float3(i.xz / L, k));
            float4 dp = gOceanDisp.Sample(gLinearWrap, float3(i.xz / L, k));
            sl += d.xy * w;
            jac += (d.z - 1) * w;
            foam = max(foam, dp.w * w);
        }
        sl *= i.fade.x * lerp(0.42, 1.0, i.fade.y);
        float2 cap = waterCapillary(i.xz, t, dist) * lerp(0.55, 1.0, i.fade.y);
        n = normalize(i.n + float3(-sl.x + cap.x, 0, -sl.y + cap.y));
    } else {
        float2 q = i.xz * 0.9 + float2(t * 0.35, t * 0.21);
        float e = 0.05;
        float h0 = fbmN(q, 3), hx = fbmN(q + float2(e, 0), 3), hz = fbmN(q + float2(0, e), 3);
        float detail = 0.06 * saturate(1 - dist / 250);
        n = normalize(i.n + float3(-(hx - h0) / e, 0, -(hz - h0) / e) * detail);
    }
    bool below = gMisc.x > 0.5;
    if (below) n = -n;
    float2 suv = i.pos.xy * gScreen.zw;
    float waterZ = i.pos.w;
    float sceneDepth = gDepthCopy.SampleLevel(gLinearClampC, suv, 0).r;
    float sceneZ = viewZ(sceneDepth);
    float thick = max(0, sceneZ - waterZ);
    // World position & vertical water column depth under this pixel
    float4 sp = mul(gInvViewProj, float4(suv.x * 2 - 1, 1 - suv.y * 2, sceneDepth, 1));
    float3 sceneWp = sp.xyz / sp.w;
    float vdepth = sceneDepth > 0 ? max(0, i.wp.y - sceneWp.y) : 1000;
    // Smooth depth-aware refraction
    float2 ruv = suv + n.xz * 0.042 * saturate(thick / 2.5) * saturate(vdepth * 2.0);
    float rz = viewZ(gDepthCopy.SampleLevel(gLinearClampC, ruv, 0).r);
    if (rz < waterZ) { ruv = suv; rz = sceneZ; }
    float path = max(0, rz - waterZ) * 0.45 + vdepth * 0.68;
    float3 under = gColorCopy.SampleLevel(gLinearClampC, ruv, 0).rgb;
    float3 L = normalize(gSunDir.xyz);
    float sh = shadowFactor(i.wp, float3(0, 1, 0)) * cloudShadow(i.wp);
    // Animated sunlight caustics projected onto submerged 4K sand & seabed
    if (sceneDepth > 0 && vdepth > 0.02 && vdepth < 14.0 && dist < 350.0) {
        float caus = waterCaustics(sceneWp.xz + n.xz * min(vdepth, 3.0) * 0.35, t);
        float cFade = smoothstep(0.02, 0.25, vdepth) * saturate(1.0 - vdepth / 14.0) * saturate(1.0 - dist / 350.0);
        under += gSunColor.rgb * caus * cFade * sh * saturate(L.y * 2.5) * 0.45;
    }
    // GTA 6 / Tropical Beer-Lambert absorption: crystal-clear turquoise shallows -> deep oceanic blue
    float3 sigma = float3(0.46, 0.078, 0.046);
    float3 T = exp(-sigma * path);
    float3 amb = ambientLight(float3(0, 1, 0));
    float3 deepCol = float3(0.003, 0.032, 0.075), shallowCol = float3(0.024, 0.24, 0.26);
    float3 scatter = lerp(shallowCol, deepCol, saturate(vdepth / 18.0)) * (amb + gSunColor.rgb * 0.36 * saturate(L.y) * sh);
    float3 refr = under * T + scatter * (1.0 - T);
    // Reflection: Schlick Fresnel + filtered sky + refined SSR
    float ndv = saturate(dot(-vdir, n));
    float F = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);
    F *= 1.0 - rough * 0.55;
    float3 r = reflect(vdir, n);
    r.y = abs(r.y);
    float3 refl = skyRadiance(r, rough * 7.0) + gSunColor.rgb * pow(saturate(dot(r, L)), 14.0) * 0.025;
    if (gWater.x > 1.5 && !below && dist < 750) {
        float hit;
        float3 sr = ssr(i.wp, r, hit);
        refl = lerp(refl, sr, hit * saturate(1.0 - dist / 750.0));
    }
    float3 col = lerp(refr, refl, saturate(F));
    // GGX sun glitter: razor-sharp core + realistic shimmering sun path across waves
    float3 h = normalize(L - vdir);
    float ndh = saturate(dot(n, h));
    float rSpec = lerp(0.022, 0.16, saturate(dist / 2200.0));
    float ggx = waterGGX(ndh, rSpec) * 0.028 + waterGGX(ndh, rSpec * 3.4) * 0.045;
    col += gSunColor.rgb * min(ggx, 42.0) * sh * (1.0 - gSunDir.w);
    // Vivid emerald-turquoise subsurface scattering through wave crests
    float sssBack = pow(saturate(dot(vdir, L) * 0.5 + 0.5), 3.2);
    float sssCrest = saturate(i.h * 0.75 + 0.35) * (gWater.x > 2.5 ? 1.0 : 0.65);
    col += float3(0.03, 0.34, 0.30) * gSunColor.rgb * sssBack * sssCrest * 0.34 * sh;
    // Lacy aerated whitecaps & shoreline surf foam
    float ft = foamTexture(i.xz, t);
    float crest = saturate((0.76 - jac) * 1.65) + foam;
    float shoreBand = saturate(1.0 - vdepth / 1.15) * saturate(vdepth / 0.035);
    float runup = 0.5 + 0.5 * sin(vdepth * 4.5 - t * 1.35 + vnoise2(i.xz * 0.09) * 6.0);
    float shoreFoam = shoreBand * (0.42 + 0.58 * runup);
    float foamAmt = saturate(crest * smoothstep(0.24, 0.72, ft + crest * 0.3) + shoreFoam * smoothstep(0.22, 0.74, ft + 0.22));
    foamAmt *= saturate(1.0 - dist / 3000.0) * i.fade.x;
    float3 foamCol = 0.88 * (gSunColor.rgb * saturate(dot(n, L) * 0.6 + 0.4) * sh + amb);
    col = lerp(col, foamCol, foamAmt);
    // Seamless shoreline blend over the last few centimetres of water depth
    float edge = smoothstep(0.0, 0.075, vdepth);
    col = lerp(under, col, edge);
    col = applyFog(col, i.wp);
    return float4(col, 1);
}

// Dynamic water pixel shader (Water Hose pools/puddles/tanks + Tsunami):
// matches ocean tropical Beer-Lambert absorption, caustics, GGX glitter & SSR.
float4 PSMainDyn(VSOut i) : SV_Target {
    float3 vdir = normalize(i.wp - gCamPos.xyz);
    float dist = length(i.wp - gCamPos.xyz);
    float t = gWater.z;
    float3 n;
    float rough = 0.020 + 0.20 * saturate(dist / 3500);
    if (gWater.w > 0.5) {
        float sw = swell(i.xz);
        float2 sl = 0;
        int count = (int)gWater.y;
        [loop] for (int k = 0; k < count; ++k) {
            float L = cascadeSize(k);
            float w = k == 0 ? sw : (k == 1 ? lerp(1, sw, 0.5) : 1);
            float4 d = gOceanDeriv.Sample(gLinearWrap, float3(i.xz / L, k));
            sl += d.xy * w;
        }
        sl *= i.fade.x * lerp(0.4, 1.0, i.fade.y);
        float2 cap = waterCapillary(i.xz, t, dist);
        n = normalize(i.n + float3(-sl.x * 0.65 + cap.x, 0, -sl.y * 0.65 + cap.y));
    } else {
        float2 q = i.xz * 1.4 + float2(t * 0.45, t * 0.29);
        float e = 0.045;
        float h0 = fbmN(q, 3), hx = fbmN(q + float2(e, 0), 3), hz = fbmN(q + float2(0, e), 3);
        float detail = 0.055 * saturate(1 - dist / 220);
        n = normalize(i.n + float3(-(hx - h0) / e, 0, -(hz - h0) / e) * detail);
    }
    bool below = gMisc.x > 0.5;
    if (below) n = -n;
    float2 suv = i.pos.xy * gScreen.zw;
    float waterZ = i.pos.w;
    float sceneDepth = gDepthCopy.SampleLevel(gLinearClampC, suv, 0).r;
    float sceneZ = viewZ(sceneDepth);
    float thick = max(0, sceneZ - waterZ);
    float4 sp = mul(gInvViewProj, float4(suv.x * 2 - 1, 1 - suv.y * 2, sceneDepth, 1));
    float3 sceneWp = sp.xyz / sp.w;
    float vdepth = sceneDepth > 0 ? max(0, i.wp.y - sceneWp.y) : 1000;
    float edgeNoise = (vnoise2(i.xz * 2.9 + float2(t * 0.14, -t * 0.11)) - 0.5) * 0.055
                    + (vnoise2(i.xz * 7.8 - float2(t * 0.19, t * 0.16)) - 0.5) * 0.025;
    float effDepth = vdepth + edgeNoise * saturate(1.0 - vdepth * 2.5);
    clip(effDepth - 0.002);
    if (i.wp.y <= gAmbGround.w + 0.03) discard;
    float edge = smoothstep(0.0, 0.09, effDepth);
    float2 ruv = suv + n.xz * 0.035 * saturate(thick / 2.0) * edge;
    float rz = viewZ(gDepthCopy.SampleLevel(gLinearClampC, ruv, 0).r);
    if (rz < waterZ) { ruv = suv; rz = sceneZ; }
    float path = max(0, rz - waterZ) * 0.5 + vdepth * 0.75 + 0.15 * edge;
    float3 under = gColorCopy.SampleLevel(gLinearClampC, ruv, 0).rgb;
    float3 L = normalize(gSunDir.xyz);
    float sh = shadowFactor(i.wp, float3(0, 1, 0)) * cloudShadow(i.wp);
    if (sceneDepth > 0 && vdepth > 0.02 && vdepth < 12.0 && dist < 300.0) {
        float caus = waterCaustics(sceneWp.xz + n.xz * min(vdepth, 2.5) * 0.35, t);
        float cFade = smoothstep(0.02, 0.22, vdepth) * saturate(1.0 - vdepth / 12.0) * saturate(1.0 - dist / 300.0);
        under += gSunColor.rgb * caus * cFade * sh * saturate(L.y * 2.5) * 0.40;
    }
    float3 sigma = float3(0.46, 0.078, 0.046);
    float3 T = exp(-sigma * path);
    float3 amb = ambientLight(float3(0, 1, 0));
    float3 deepCol = float3(0.003, 0.032, 0.075), shallowCol = float3(0.024, 0.24, 0.26);
    float3 scatter = lerp(shallowCol, deepCol, saturate(vdepth / 14.0)) * (amb + gSunColor.rgb * 0.36 * saturate(L.y) * sh);
    float3 refr = under * T + scatter * (1.0 - T);
    float ndv = saturate(dot(-vdir, n));
    float F = 0.03 + 0.97 * pow(1.0 - ndv, 5.0);
    F *= 1.0 - rough * 0.5;
    float3 r = reflect(vdir, n);
    r.y = abs(r.y);
    float3 refl = skyRadiance(r, rough * 6.0) + gSunColor.rgb * pow(saturate(dot(r, L)), 14.0) * 0.025;
    if (gWater.x > 1.5 && !below && dist < 750) {
        float hit;
        float3 sr = ssr(i.wp, r, hit);
        refl = lerp(refl, sr, hit * saturate(1.0 - dist / 750.0));
    }
    float3 col = lerp(refr, refl, saturate(F));
    float3 h = normalize(L - vdir);
    float ndh = saturate(dot(n, h));
    float rSpec = lerp(0.022, 0.16, saturate(dist / 2200.0));
    float ggx = waterGGX(ndh, rSpec) * 0.028 + waterGGX(ndh, rSpec * 3.4) * 0.045;
    col += gSunColor.rgb * min(ggx, 42.0) * sh * (1.0 - gSunDir.w);
    float sss = pow(saturate(dot(vdir, L) * 0.5 + 0.5), 3.2) * saturate(vdepth * 0.4 + 0.25) * 0.65;
    col += float3(0.03, 0.34, 0.30) * gSunColor.rgb * sss * 0.28 * sh;
    float ft = foamTexture(i.xz, t);
    float dynFoam = saturate(i.h * 0.42) * smoothstep(0.32, 0.82, ft + i.h * 0.2) * edge;
    dynFoam = min(dynFoam, 0.42) * saturate(1.0 - dist / 3000.0);
    float3 foamCol = 0.88 * (gSunColor.rgb * saturate(dot(n, L) * 0.6 + 0.4) * sh + amb);
    col = lerp(col, foamCol, dynFoam);
    col = lerp(under, col, edge);
    col = applyFog(col, i.wp);
    return float4(col, 1);
}
)HLSL";

// ----------------------------------------------------------------- cubes --
inline const char* kCube = R"HLSL(
struct VSIn {
    float3 corner : POSITION;
    float3 nrm : NORMAL;
    float3 p : IPOS;
    float4 q : IROT;
    float3 h : IHALF;
    float4 color : ICOLOR;
    uint flags : IFLAGS;
};
struct VSOut { float4 pos : SV_Position; float3 wp : WPOS; float3 n : NORMAL; float4 c : COLOR; nointerpolation uint flags : FLAGS; };
float3 qrot(float4 q, float3 v) { float3 t = 2 * cross(q.xyz, v); return v + q.w * t + cross(q.xyz, t); }
VSOut VSMain(VSIn i) {
    VSOut o;
    o.wp = i.p + qrot(i.q, i.corner * i.h);
    o.n = qrot(i.q, i.nrm);
    o.pos = mul(gViewProj, float4(o.wp, 1));
    o.c = float4(pow(i.color.rgb, 2.2), i.color.a);
    o.flags = i.flags;
    return o;
}
float4 PSMain(VSOut i) : SV_Target {
    float3 col = (i.flags & 1u) ? i.c.rgb * 6 : shade(i.c.rgb, normalize(i.n), 0.85, i.wp);
    col = applyFog(col, i.wp);
    return float4(col, i.c.a);
}
)HLSL";

// ------------------------------------------------------------- particles --
inline const char* kParticle = R"HLSL(
cbuffer VfxCB : register(b9) {
    float4 gVfxMeta[9]; // (cols, rows, frames, loaded)
};
Texture2D gVfx0 : register(t0); // fire: 6-Way Explosion MapA (RTB + Alpha, 12x12 = 144f)
Texture2D gVfx1 : register(t1); // fire: 6-Way Explosion MapB (LBF + Emission, 12x12 = 144f)
Texture2D gVfx2 : register(t2); // fire: Real Houdini Flame02 (16x4 = 64f)
Texture2D gVfx3 : register(t3); // smoke/dust: 6-Way Volumetric Clouds MapA (RTB + Alpha, 2x4 = 8)
Texture2D gVfx4 : register(t4); // smoke/dust: 6-Way Volumetric Clouds MapB (LBF + AO, 2x4 = 8)
Texture2D gVfx5 : register(t5); // dust/smoke: Real Houdini WispySmoke03b (8x8 = 64f)
Texture2D gVfx6 : register(t6); // dust/smoke: Real Houdini WispySmoke03b Normal Map (8x8 = 64f)
Texture2D gVfx7 : register(t7); // water: Real Houdini WaterSprayMist (8x8 = 64f)
Texture2D gVfx8 : register(t8); // water: Crisp 512px WaterDroplets (2x2 = 4)
Texture2D<float> gPartDepth : register(t14);

struct VSIn {
    float4 ps : IPOSSIZE;     // xyz, size
    float4 dr : IDIRROT;      // stretch dir xyz, rotation
    float4 color : ICOLOR;
    uint flags : IFLAGS;
    uint vid : SV_VertexID;
};
struct VSOut {
    float4 pos : SV_Position;
    float2 uv : UV;
    float4 c : COLOR;
    nointerpolation uint flags : FLAGS;
    float3 wp : WPOS;
    nointerpolation float4 pcenter : TEXCOORD1; // xyz = world center, w = size
};
VSOut VSMain(VSIn i) {
    VSOut o;
    static const float2 k[6] = { float2(-1,-1), float2(1,-1), float2(1,1), float2(-1,-1), float2(1,1), float2(-1,1) };
    float2 c = k[i.vid % 6];
    float3 right = gCamRight.xyz, up = gCamUp.xyz;
    float3 center = i.ps.xyz;
    float len = length(i.dr.xyz);
    uint type = (i.flags >> 8) & 255u;
    bool additive = (i.flags & 1u) != 0;
    uint seed4 = (i.flags >> 24) & 15u;
    float3 wp;
    if (len > 1e-4) {
        float3 axis = i.dr.xyz / len;
        float3 camVec = gCamPos.xyz - center;
        float camDist = max(length(camVec), 1e-3);
        float3 toCam = camVec / camDist;
        float3 sideRaw = cross(axis, toCam);
        float sideLen = length(sideRaw);
        float3 side = (sideLen > 1e-3) ? (sideRaw / sideLen)
            : normalize(cross(axis, abs(axis.y) < 0.92 ? float3(0, 1, 0) : float3(1, 0, 0)));
        // Distance-adaptive width for tracers so War Thunder Vulcan streaks stay crisp out to 1.5+ km
        float wScale = (type == 6u) ? (1.0 + clamp(camDist * 0.0024, 0.0, 3.2)) : 1.0;
        wp = center + axis * (c.y * 0.5 + 0.5) * len * -1.0 + side * (c.x * i.ps.w * wScale);
    } else if (type == 2u && !additive) {
        // Real 144-frame 6-Way Explosion: keep upright with subtle tilt so mushroom plume rises naturally
        float tilt = sin(float(seed4) * 1.7 + i.dr.w * 0.08) * 0.16;
        float s = sin(tilt), co = cos(tilt);
        float2 r = float2(c.x * co - c.y * s, c.x * s + c.y * co);
        wp = center + (right * r.x + up * r.y) * (i.ps.w * 1.18);
    } else if (type == 2u && additive) {
        // Real 64-frame Houdini Flame02: upright licking fire tongues
        float sway = sin(float(seed4) * 2.3 + i.dr.w * 0.12) * 0.22;
        float s = sin(sway), co = cos(sway);
        float2 sc = float2(c.x * 0.86, c.y * 1.24);
        float2 r = float2(sc.x * co - sc.y * s, sc.x * s + sc.y * co);
        wp = center + (right * r.x + up * r.y) * i.ps.w;
    } else if ((type == 0u && (seed4 % 4u) != 3u) || (type == 1u && (seed4 & 1u) == 0u)) {
        // Real 4K-sourced 6-Way Volumetric Smoke/Dust Clouds (2:1 wide billowing aspect, gentle upright tilt)
        float tilt = sin(float(seed4) * 1.9 + i.dr.w * 0.05) * 0.20;
        float s = sin(tilt), co = cos(tilt);
        float2 sc = float2(c.x * 1.22, c.y * 0.82);
        float2 r = float2(sc.x * co - sc.y * s, sc.x * s + sc.y * co);
        wp = center + (right * r.x + up * r.y) * i.ps.w;
    } else {
        float s = sin(i.dr.w), co = cos(i.dr.w);
        float2 r = float2(c.x * co - c.y * s, c.x * s + c.y * co);
        wp = center + (right * r.x + up * r.y) * i.ps.w;
    }
    o.wp = wp;
    o.pos = mul(gViewProj, float4(wp, 1));
    o.uv = float2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5); // top-down image UVs (V=0 top, V=1 bottom)
    o.c = float4(pow(i.color.rgb, 2.2), i.color.a);
    o.flags = i.flags;
    o.pcenter = float4(center, i.ps.w);
    return o;
}

float4 sampleFlipbook(Texture2D tex, float4 meta, float2 uv, float age) {
    float cols = max(1.0, meta.x);
    float rows = max(1.0, meta.y);
    float total = max(1.0, meta.z);
    float f = saturate(age) * max(0.0, total - 1.001);
    float f0 = floor(f);
    float f1 = min(total - 1.0, f0 + 1.0);
    float t = frac(f);
    float2 cell = float2(1.0 / cols, 1.0 / rows);
    float2 uv0 = (float2(fmod(f0, cols), floor(f0 / cols)) + uv) * cell;
    float2 uv1 = (float2(fmod(f1, cols), floor(f1 / cols)) + uv) * cell;
    return lerp(tex.SampleLevel(gLinearClampC, uv0, 0), tex.SampleLevel(gLinearClampC, uv1, 0), t);
}

float4 sampleCell(Texture2D tex, float4 meta, float2 uv, uint cellIdx) {
    float cols = max(1.0, meta.x);
    float rows = max(1.0, meta.y);
    float idx = fmod(float(cellIdx), max(1.0, meta.z));
    float2 cell = float2(1.0 / cols, 1.0 / rows);
    float2 uvc = (float2(fmod(idx, cols), floor(idx / cols)) + uv) * cell;
    return tex.SampleLevel(gLinearClampC, uvc, 0);
}

float hgPhase(float cosTheta, float g) {
    float g2 = g * g;
    return (1.0 - g2) / (12.56637 * pow(max(0.08, 1.0 + g2 - 2.0 * g * cosTheta), 1.5));
}

// True 6-Way Volumetric Directional Lighting (Unity HDRP / UE5 standard)
// mapA.rgb = (+X Right, +Y Top, -Z Back), mapB.rgb = (-X Left, -Y Bottom, +Z Front)
float3 eval6WayLit(float3 mapA, float3 mapB, float ao, float3 worldPos, bool flipX) {
    float3 camFwd = normalize(gCamPos.xyz - worldPos);
    float sx = dot(gSunDir.xyz, gCamRight.xyz) * (flipX ? -1.0 : 1.0);
    float sy = dot(gSunDir.xyz, gCamUp.xyz);
    float sz = dot(gSunDir.xyz, camFwd);

    float wxp = max(sx, 0.0), wxn = max(-sx, 0.0);
    float wyp = max(sy, 0.0), wyn = max(-sy, 0.0);
    float wzp = max(sz, 0.0), wzn = max(-sz, 0.0);
    float wSum = max(1e-4, wxp + wxn + wyp + wyn + wzp + wzn);

    float sunScatter = (wxp * mapA.r + wxn * mapB.r +
                        wyp * mapA.g + wyn * mapB.g +
                        wzp * mapB.b + wzn * mapA.b) / wSum;

    float skyAmb = 0.56 * mapA.g + 0.15 * (mapA.r + mapB.r + mapB.b);
    float gndAmb = 0.32 * mapB.g;
    float3 pLight = pointLights(worldPos, gSunDir.xyz) * 1.45 + pointLights(worldPos, -gSunDir.xyz) * 0.85;

    float3 lit = gSunColor.rgb * (sunScatter * 1.38)
               + gAmbSky.rgb * (skyAmb * 0.95)
               + gAmbGround.rgb * (gndAmb * 0.72)
               + pLight;
    return lit * lerp(0.55, 1.0, ao);
}

float4 PSMain(VSOut i) : SV_Target {
    uint type = (i.flags >> 8) & 255u;
    bool additive = (i.flags & 1u) != 0;
    float2 q = i.uv * 2.0 - 1.0;
    float r = length(q);
    if (type == 4u) {
        float a = exp(-pow((r - 0.85) * 9.0, 2.0)) * i.c.a;
        if (a < 0.003) discard;
        return float4(i.c.rgb * a * 3.0, 0);
    }
    if (type == 6u) {
        // War Thunder-style incandescent cannon tracer: white-hot leading tip + golden-amber tapering tail
        float along = saturate(i.uv.y); // 1.0 = leading tip at head, 0.0 = trailing tail
        float core = exp(-q.x * q.x * 11.0);
        float halo = exp(-q.x * q.x * 2.6);
        float lenFade = pow(along, 0.65) * smoothstep(1.0, 0.92, along);
        float tipBoost = smoothstep(0.68, 0.96, along);
        float3 hotCore = float3(1.0, 0.98, 0.88) * (core * (2.6 + 3.2 * tipBoost));
        float3 amberGlow = i.c.rgb * (halo * 2.8);
        float3 col = (hotCore + amberGlow) * lenFade * i.c.a;
        if (max(col.r, max(col.g, col.b)) < 0.004) discard;
        return float4(col * 3.2, 0);
    }
    if (type == 3u) {
        float a = saturate(1.0 - abs(q.x)) * i.c.a;
        if (a < 0.003) discard;
        if (additive) return float4(i.c.rgb * a * 4.5, 0);
        return float4(applyFog(i.c.rgb, i.wp), a);
    }

    // Reconstruct exact world-space scene depth from Reverse-Z depthCopy for soft intersection
    float sceneDist = 1e6;
    {
        float sd = gPartDepth.Load(int3(i.pos.xy, 0)).r;
        if (sd > 1e-6) {
            float2 ndc = float2(i.pos.x * gScreen.z * 2.0 - 1.0, 1.0 - i.pos.y * gScreen.w * 2.0);
            float4 sw = mul(gInvViewProj, float4(ndc, sd, 1.0));
            float3 sceneWp = sw.xyz / max(1e-5, sw.w);
            sceneDist = length(sceneWp - gCamPos.xyz);
        }
    }
    float partDist = length(i.wp - gCamPos.xyz);
    float softFade = (type == 5u) ? smoothstep(0.0, 0.14, sceneDist - partDist) : smoothstep(0.0, max(0.75, i.pcenter.w * 0.65), sceneDist - partDist);

    float age = float((i.flags >> 16) & 255u) / 255.0;
    uint seed4 = (i.flags >> 24) & 15u;
    bool flipX = (seed4 & 8u) != 0;
    float2 uv = flipX ? float2(1.0 - i.uv.x, i.uv.y) : i.uv;

    // =========================================================================
    // 1. REAL 144-FRAME 6-WAY VOLUMETRIC EXPLOSION + REAL 64-FRAME HOUDINI FIRE
    //    data/effects/fire/fire_explosions.pak (t0=ExplA, t1=ExplB, t2=Flame02)
    // =========================================================================
    if (type == 2u) {
        if (additive && gVfxMeta[2].w > 0.5) {
            float4 fl = sampleFlipbook(gVfx2, gVfxMeta[2], uv, age);
            float a = saturate(fl.a) * i.c.a * softFade;
            if (a < 0.004) discard;
            float3 fireCol = pow(max(0.0, fl.rgb), 1.85) * lerp(float3(1.0, 0.72, 0.38), i.c.rgb, 0.35) * 3.6;
            return float4(fireCol * a, 0);
        }
        if (!additive && gVfxMeta[0].w > 0.5 && gVfxMeta[1].w > 0.5) {
            float explAge = saturate(0.06 + age * 0.88);
            float4 mA = sampleFlipbook(gVfx0, gVfxMeta[0], uv, explAge);
            float4 mB = sampleFlipbook(gVfx1, gVfxMeta[1], uv, explAge);
            float a = saturate(mA.a * 1.15) * i.c.a * softFade;
            if (a < 0.005) discard;
            float3 smokeLit = eval6WayLit(mA.rgb, mB.rgb, 0.92, i.wp, flipX) * float3(0.28, 0.26, 0.25);
            // Physical Blackbody fire emission driven by real studio-baked emission mask (mB.a)
            float em = saturate(mB.a);
            float3 cRed    = float3(0.75, 0.06, 0.005) * 1.6;
            float3 cOrange = float3(1.00, 0.34, 0.025) * 3.8;
            float3 cGold   = float3(1.00, 0.78, 0.28)  * 6.2;
            float3 cWhite  = float3(1.00, 0.97, 0.86)  * 9.0;
            float3 fireEmit = (em > 0.75) ? lerp(cGold, cWhite, saturate((em - 0.75) / 0.25))
                            : (em > 0.42) ? lerp(cOrange, cGold, saturate((em - 0.42) / 0.33))
                            : (em > 0.12) ? lerp(cRed, cOrange, saturate((em - 0.12) / 0.30))
                                          : lerp(float3(0,0,0), cRed, saturate(em / 0.12));
            float3 col = smokeLit + fireEmit * pow(em, 1.15);
            return float4(applyFog(col, i.wp), saturate(a));
        }
    }

    // =========================================================================
    // 2. REAL 4K-SOURCED 6-WAY VOLUMETRIC SMOKE & COLLAPSE DUST CLOUDS
    //    data/effects/smoke/smoke_plumes.pak (t3=CloudsA, t4=CloudsB)
    //    + data/effects/dust/dust_collapse.pak (t5=WispySmoke03b, t6=Normal)
    // =========================================================================
    if (type == 0u || type == 1u) {
        bool useCloud6Way = (type == 0u) ? ((seed4 % 4u) != 3u) : ((seed4 & 1u) == 0u);
        if (useCloud6Way && gVfxMeta[3].w > 0.5 && gVfxMeta[4].w > 0.5) {
            uint cloudIdx = seed4 & 7u;
            float4 mA = sampleCell(gVfx3, gVfxMeta[3], uv, cloudIdx);
            float4 mB = sampleCell(gVfx4, gVfxMeta[4], uv, cloudIdx);
            float a = saturate(mA.a * 1.08) * i.c.a * softFade * 0.92;
            if (a < 0.005) discard;
            float3 albedo = (type == 0u)
                ? lerp(float3(0.24, 0.24, 0.23), i.c.rgb * 1.15, 0.55)
                : lerp(float3(0.70, 0.63, 0.53), i.c.rgb * 1.08, 0.55);
            float3 col = eval6WayLit(mA.rgb, mB.rgb, mB.a, i.wp, flipX) * albedo;
            return float4(applyFog(col, i.wp), saturate(a));
        }
        if (gVfxMeta[5].w > 0.5) {
            float4 ws = sampleFlipbook(gVfx5, gVfxMeta[5], uv, age * 0.90);
            float a = saturate(ws.a * 1.12) * i.c.a * softFade * 0.85;
            if (a < 0.005) discard;
            float3 nrm = float3(0, 0, 1);
            if (gVfxMeta[6].w > 0.5) {
                float3 ns = sampleFlipbook(gVfx6, gVfxMeta[6], uv, age * 0.90).rgb * 2.0 - 1.0;
                nrm = normalize(float3(ns.x * (flipX ? -1.0 : 1.0), ns.y, max(0.2, ns.z)));
            }
            float3 camFwd = normalize(gCamPos.xyz - i.wp);
            float3 worldN = normalize(gCamRight.xyz * nrm.x + gCamUp.xyz * nrm.y + camFwd * nrm.z);
            float ndl = dot(worldN, gSunDir.xyz) * 0.5 + 0.5;
            float3 pLight = pointLights(i.wp, worldN) * 1.25;
            float3 lit = gSunColor.rgb * (0.28 + 1.05 * ndl) + lerp(gAmbGround.rgb * 0.55, gAmbSky.rgb * 0.95, worldN.y * 0.5 + 0.5) + pLight;
            float3 albedo = (type == 0u)
                ? lerp(float3(0.26, 0.26, 0.25), i.c.rgb * 1.10, 0.55)
                : lerp(float3(0.72, 0.65, 0.55), i.c.rgb * 1.05, 0.55);
            float3 col = pow(max(0.0, ws.rgb), 1.4) * albedo * lit;
            return float4(applyFog(col, i.wp), saturate(a));
        }
    }

    // =========================================================================
    // 3. WATER SPRAY, HOSE MIST & WAVE SPLASH (type == 5)
    //    data/effects/water/water_spray.pak (t7=WaterMist, t8=WaterDroplets)
    // =========================================================================
    if (type == 5u && gVfxMeta[7].w > 0.5) {
        float4 fb = ((seed4 & 1u) == 0u || gVfxMeta[8].w < 0.5)
                    ? sampleFlipbook(gVfx7, gVfxMeta[7], uv, age * 0.72)
                    : sampleCell(gVfx8, gVfxMeta[8], uv, seed4 & 3u);
        float rawA = fb.a * smoothstep(1.0, 0.42, r);
        float a = pow(saturate(rawA), 1.32) * i.c.a * softFade * 0.78;
        if (a < 0.004) discard;
        float3 rd = normalize(i.wp - gCamPos.xyz);
        float cosSun = dot(rd, gSunDir.xyz);
        float glint = saturate(hgPhase(cosSun, 0.65) * 1.4);
        float3 lit = gAmbSky.rgb * 1.05 + gSunColor.rgb * (0.72 + glint);
        float3 col = pow(max(0.0, fb.rgb), 1.5) * lerp(float3(0.84, 0.94, 1.0), i.c.rgb * 1.20, 0.35) * lit;
        return float4(applyFog(col, i.wp), saturate(a));
    }

    // Classic fallback for flash/ember/other
    float a = saturate(1.0 - r) * i.c.a;
    if (a < 0.003) discard;
    if (additive) return float4(i.c.rgb * a * 4.0, 0);
    return float4(applyFog(i.c.rgb, i.wp), a);
}
)HLSL";

// ------------------------------------------------------- LOD buildings --
inline const char* kLod = R"HLSL(
struct VSIn { float3 pos : POSITION; float4 nrm : NORMAL; float4 color : COLOR; };
struct VSOut { float4 pos : SV_Position; float3 wp : WPOS; float3 n : NORMAL; float4 c : COLOR; };
VSOut VSMain(VSIn i) {
    VSOut o;
    o.wp = i.pos;
    o.n = i.nrm.xyz;
    o.c = float4(pow(i.color.rgb, 2.2), i.color.a);
    o.pos = mul(gViewProj, float4(i.pos, 1));
    return o;
}
float4 PSMain(VSOut i) : SV_Target {
    float3 n = normalize(i.n);
    float3 albedo = i.c.rgb;
    float glass = i.c.a;
    float lit = 0;
    float3 extra = 0;
    if (abs(n.y) < 0.5 && glass > 0.02) {
        float u = abs(n.x) > 0.5 ? i.wp.z : i.wp.x;
        float fy = frac(i.wp.y / 3.3), fu = frac(u / 2.0);
        float win = step(0.3, fy) * step(fy, 0.85) * step(0.5 - glass * 0.45, fu) * step(fu, 0.5 + glass * 0.45);
        float3 v = normalize(i.wp - gCamPos.xyz);
        float3 refl = skyColor(reflect(v, n)) * 0.6;
        albedo = lerp(albedo, float3(0.05, 0.07, 0.09), win);
        float h = hash12(floor(float2(u / 2.0, i.wp.y / 3.3)));
        lit = win * step(0.55, h) * gSunDir.w;
        extra = refl * win * 0.5 + float3(1.0, 0.8, 0.5) * lit * 1.2;
    }
    float3 col = shade(albedo, n, 0.9, i.wp) + extra;   // one shade() call, single exit
    return float4(applyFog(col, i.wp), 1);
}
)HLSL";

// -------------------------------------------------------------------- UI --
inline const char* kUi = R"HLSL(
Texture2D gFont : register(t0);
SamplerState gUiLinear : register(s1);   // antialiased glyphs, scaled by the UI scale
cbuffer UiCB : register(b2) { float4 gUiScreen; };
struct VSIn { float2 pos : POSITION; float2 uv : TEXCOORD; float4 color : COLOR; };
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD; float4 color : COLOR; };
VSOut VSMain(VSIn i) {
    VSOut o;
    o.pos = float4(i.pos.x * gUiScreen.z * 2 - 1, 1 - i.pos.y * gUiScreen.w * 2, 0, 1);
    o.uv = i.uv;
    o.color = i.color;
    return o;
}
float4 PSMain(VSOut i) : SV_Target {
    float a = gFont.Sample(gUiLinear, i.uv).r;
    return float4(i.color.rgb, i.color.a * a);
}
float4 PSLogo(VSOut i) : SV_Target {
    float4 c = gFont.Sample(gUiLinear, i.uv);
    return float4(c.rgb * i.color.rgb, c.a * i.color.a);
}
)HLSL";

// ------------------------------------------------------------------ post --
inline const char* kPost = R"HLSL(
Texture2D gSrc : register(t0);
Texture2D gBloom : register(t1);
Texture2D<float> gExposure : register(t2);
Texture2D gDepth : register(t3);
SamplerState gLinear : register(s1);
struct VSOut { float4 pos : SV_Position; float2 uv : UV; };
VSOut VSFull(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.uv = uv;
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float3 aces(float3 x) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}
float exposure() { return gPass2.x > 0.5 ? gExposure.Load(int3(0, 0, 0)) : 1.0; }
float4 PSTonemap(VSOut i) : SV_Target {
    float3 hdr = gSrc.Sample(gLinear, i.uv).rgb;
    // Screen-Space Volumetric Sun Shafts (God Rays through hangar doors, buildings & trees)
    float3 sunDirN = normalize(gSunDir.xyz);
    if (sunDirN.y > -0.04 && gMisc.x < 0.5 && (gPost.x > 0 || gPost.z > 0)) {
        float4 sunClip = mul(gViewProj, float4(gCamPos.xyz + sunDirN * 1000.0, 1.0));
        if (sunClip.w > 0.05) {
            float2 sunUv = float2(sunClip.x / sunClip.w * 0.5 + 0.5, 0.5 - sunClip.y / sunClip.w * 0.5);
            float2 toSun = sunUv - i.uv;
            float sunDist = length(toSun);
            float onScreen = saturate(1.5 - max(abs(sunUv.x - 0.5), abs(sunUv.y - 0.5)) * 1.4);
            if (onScreen > 0.01 && sunDist < 1.35) {
                float2 stepUv = toSun * (min(sunDist, 0.65) / max(sunDist, 1e-4)) / 14.0;
                float jit = hash12(i.uv * gScreen.xy + gCamPos.w * 60.0);
                float2 suv = i.uv + stepUv * jit;
                float illum = 0;
                float decay = 1.0;
                [unroll] for (int s = 0; s < 14; ++s) {
                    if (all(suv >= 0.0) && all(suv <= 1.0)) {
                        float sd = gDepth.SampleLevel(gLinear, suv, 0).r;
                        illum += (sd <= 0.00001 ? 1.0 : 0.0) * decay;
                    }
                    decay *= 0.88;
                    suv += stepUv;
                }
                float sunHalo = saturate(1.0 - sunDist * 0.9);
                hdr += gSunColor.rgb * (illum / 14.0) * sunHalo * onScreen * 0.24 * (1.0 - gNight.x * 0.85);
            }
        }
    }
    if (gPost.x > 0) hdr += gBloom.Sample(gLinear, i.uv).rgb * gPost.x;
    hdr *= exposure() * gSunColor.w;
    // night vision: in the dark the eye loses colour and shifts a little towards blue, but only
    // the dark pixels -- lamps, windows and fires keep their warm colour (no single-hue wash)
    float lum = dot(hdr, float3(0.2126, 0.7152, 0.0722));
    float scot = saturate(1 - lum / 0.05) * gNight.z * 0.5;
    hdr = lerp(hdr, lum * float3(0.8, 0.92, 1.12), scot);
    float3 c = aces(hdr);
    // Teardown filmic colour grade: cool deep shadows, warm golden highlights, punchy contrast
    float g = gPost.w * gNight.y;
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    float3 graded = c;
    graded += float3(-0.007, 0.003, 0.013) * (1.0 - l) * (1.0 - l);
    graded *= lerp(float3(0.96, 0.98, 1.03), float3(1.08, 1.02, 0.91), smoothstep(0.22, 0.88, l));
    graded = lerp(l.xxx, graded, 1.16);
    graded = saturate(graded);
    graded = graded * graded * (3.0 - 2.0 * graded) * 0.34 + graded * 0.66;
    c = lerp(c, graded, g);
    c = pow(saturate(c), 1.0 / 2.2);
    c = lerp(c, float3(1, 0.97, 0.9), saturate(gSkyHorizon.w));
    if (gMisc.x > 0.5) c *= float3(0.55, 0.85, 0.9);
    float2 q = i.uv - 0.5;
    c *= 1 - dot(q, q) * 0.35;
    c = lerp(c, float3(0.6, 0, 0), saturate(gMisc.z) * saturate(length(q) * 2));
    float luma = dot(c, float3(0.299, 0.587, 0.114));
    return float4(c, luma);
}
// FXAA (simplified 3.11 quality) on the LDR image, upscaled to the back buffer.
float4 PSFxaa(VSOut i) : SV_Target {
    float2 rcp = gScreen.zw;
    float4 m = gSrc.Sample(gLinear, i.uv);
    float lM = m.a;
    float lN = gSrc.Sample(gLinear, i.uv + float2(0, -rcp.y)).a;
    float lS = gSrc.Sample(gLinear, i.uv + float2(0, rcp.y)).a;
    float lW = gSrc.Sample(gLinear, i.uv + float2(-rcp.x, 0)).a;
    float lE = gSrc.Sample(gLinear, i.uv + float2(rcp.x, 0)).a;
    float lMin = min(lM, min(min(lN, lS), min(lW, lE)));
    float lMax = max(lM, max(max(lN, lS), max(lW, lE)));
    float range = lMax - lMin;
    if (range < max(0.0312, lMax * 0.125)) return float4(m.rgb, 1);
    float lNW = gSrc.Sample(gLinear, i.uv + float2(-rcp.x, -rcp.y)).a;
    float lNE = gSrc.Sample(gLinear, i.uv + float2(rcp.x, -rcp.y)).a;
    float lSW = gSrc.Sample(gLinear, i.uv + float2(-rcp.x, rcp.y)).a;
    float lSE = gSrc.Sample(gLinear, i.uv + float2(rcp.x, rcp.y)).a;
    float2 dir;
    dir.x = -((lNW + lNE) - (lSW + lSE));
    dir.y = ((lNW + lSW) - (lNE + lSE));
    float reduce = max((lNW + lNE + lSW + lSE) * 0.03125, 1.0 / 128.0);
    float rmin = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * rmin, -8, 8) * rcp;
    float3 a = 0.5 * (gSrc.Sample(gLinear, i.uv + dir * (1.0 / 3 - 0.5)).rgb + gSrc.Sample(gLinear, i.uv + dir * (2.0 / 3 - 0.5)).rgb);
    float3 b = a * 0.5 + 0.25 * (gSrc.Sample(gLinear, i.uv - dir * 0.5).rgb + gSrc.Sample(gLinear, i.uv + dir * 0.5).rgb);
    float lb = dot(b, float3(0.299, 0.587, 0.114));
    return float4((lb < lMin || lb > lMax) ? a : b, 1);
}
float4 PSCopy(VSOut i) : SV_Target { return float4(gSrc.Sample(gLinear, i.uv).rgb, 1); }
// log luminance for auto exposure
float4 PSLuminance(VSOut i) : SV_Target {
    float3 c = gSrc.Sample(gLinear, i.uv).rgb;
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    return float4(log2(max(l, 1e-4)), 0, 0, 1);
}
// bloom: soft-threshold prefilter, 13-tap downsample, tent upsample (additive)
float4 PSBloomPrefilter(VSOut i) : SV_Target {
    float3 c = gSrc.Sample(gLinear, i.uv).rgb * exposure() * gSunColor.w;
    float br = max(c.r, max(c.g, c.b));
    float knee = 0.5, th = 1.0;
    float soft = clamp(br - th + knee, 0, 2 * knee);
    soft = soft * soft / (4 * knee + 1e-4);
    float contrib = max(soft, br - th) / max(br, 1e-4);
    return float4(min(c * contrib, 60), 1);
}
float4 PSBloomDown(VSOut i) : SV_Target {
    float w, h;
    gSrc.GetDimensions(w, h);
    float2 t = 1.0 / float2(w, h);
    float3 a = gSrc.Sample(gLinear, i.uv + t * float2(-2, -2)).rgb, b = gSrc.Sample(gLinear, i.uv + t * float2(0, -2)).rgb;
    float3 c = gSrc.Sample(gLinear, i.uv + t * float2(2, -2)).rgb, d = gSrc.Sample(gLinear, i.uv + t * float2(-2, 0)).rgb;
    float3 e = gSrc.Sample(gLinear, i.uv).rgb, f = gSrc.Sample(gLinear, i.uv + t * float2(2, 0)).rgb;
    float3 g = gSrc.Sample(gLinear, i.uv + t * float2(-2, 2)).rgb, h2 = gSrc.Sample(gLinear, i.uv + t * float2(0, 2)).rgb;
    float3 k = gSrc.Sample(gLinear, i.uv + t * float2(2, 2)).rgb;
    float3 l = gSrc.Sample(gLinear, i.uv + t * float2(-1, -1)).rgb, m = gSrc.Sample(gLinear, i.uv + t * float2(1, -1)).rgb;
    float3 n = gSrc.Sample(gLinear, i.uv + t * float2(-1, 1)).rgb, o = gSrc.Sample(gLinear, i.uv + t * float2(1, 1)).rgb;
    float3 r = e * 0.125 + (a + c + g + k) * 0.03125 + (b + d + f + h2) * 0.0625 + (l + m + n + o) * 0.125;
    return float4(r, 1);
}
float4 PSBloomUp(VSOut i) : SV_Target {
    float w, h;
    gSrc.GetDimensions(w, h);
    float2 t = 1.0 / float2(w, h);
    float3 r = gSrc.Sample(gLinear, i.uv).rgb * 4;
    r += (gSrc.Sample(gLinear, i.uv + float2(-t.x, 0)).rgb + gSrc.Sample(gLinear, i.uv + float2(t.x, 0)).rgb +
          gSrc.Sample(gLinear, i.uv + float2(0, -t.y)).rgb + gSrc.Sample(gLinear, i.uv + float2(0, t.y)).rgb) * 2;
    r += gSrc.Sample(gLinear, i.uv + t).rgb + gSrc.Sample(gLinear, i.uv - t).rgb + gSrc.Sample(gLinear, i.uv + float2(t.x, -t.y)).rgb +
         gSrc.Sample(gLinear, i.uv + float2(-t.x, t.y)).rgb;
    return float4(r / 16 * gPass.x, 1);
}
// camera motion blur from depth reprojection
float4 PSMotionBlur(VSOut i) : SV_Target {
    float d = gDepth.SampleLevel(gLinear, i.uv, 0).r;
    float2 ndc = float2(i.uv.x * 2 - 1, 1 - i.uv.y * 2);
    float4 wp = mul(gInvViewProj, float4(ndc, max(d, 0.0001), 1));
    wp /= wp.w;
    float4 pc = mul(gPrevViewProj, float4(wp.xyz, 1));
    float2 puv = float2(pc.x / pc.w * 0.5 + 0.5, 0.5 - pc.y / pc.w * 0.5);
    float2 vel = (i.uv - puv) * 0.5 * gPost.y;
    float len = length(vel);
    if (len > 0.04) vel *= 0.04 / len;
    int n = gPass.x > 0.5 ? (int)gPass.x : 6;
    float3 acc = 0;
    [loop] for (int k = 0; k < n; ++k) {
        float t = (k + 0.5) / n - 0.5;
        acc += gSrc.SampleLevel(gLinear, i.uv + vel * t, 0).rgb;
    }
    return float4(acc / n, 1);
}
// ambient occlusion, applied by multiplying the HDR target (blend: dest * src)
float4 PSAoApply(VSOut i) : SV_Target {
    float d = gDepth.SampleLevel(gLinear, i.uv, 0).r;
    float w, h;
    gSrc.GetDimensions(w, h);
    float2 t = 1.0 / float2(w, h);
    float ao = 0;
    [unroll] for (uint k = 0; k < 9; ++k) ao += gSrc.SampleLevel(gLinear, i.uv + (float2(k % 3, k / 3) - 1) * t, 0).r;
    ao /= 9;
    ao = d <= 0 ? 1 : lerp(1, ao, gPost.z);   // sky stays unoccluded (single exit: fxc/vkd3d unroll-safe)
    return float4(ao, ao, ao, 1);
}
// Screen-Space Global Illumination (SSGI): single-bounce indirect light from lit surfaces
float3 ssgiWorldPos(float2 uv, float d) {
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 wp = mul(gInvViewProj, float4(ndc, max(d, 1e-6), 1.0));
    return wp.xyz / wp.w;
}
float4 PSSsgi(VSOut i) : SV_Target {
    float d = gDepth.SampleLevel(gLinear, i.uv, 0).r;
    if (d <= 0.00001) return float4(0, 0, 0, 0);
    float3 P = ssgiWorldPos(i.uv, d);
    float distCam = length(P - gCamPos.xyz);
    if (distCam > 120.0) return float4(0, 0, 0, 0);
    float2 px = gScreen.zw;
    float dR = gDepth.SampleLevel(gLinear, i.uv + float2(px.x, 0), 0).r;
    float dL = gDepth.SampleLevel(gLinear, i.uv - float2(px.x, 0), 0).r;
    float dD = gDepth.SampleLevel(gLinear, i.uv + float2(0, px.y), 0).r;
    float dU = gDepth.SampleLevel(gLinear, i.uv - float2(0, px.y), 0).r;
    float3 Px = (abs(dR - d) < abs(dL - d)) ? (ssgiWorldPos(i.uv + float2(px.x, 0), dR) - P) : (P - ssgiWorldPos(i.uv - float2(px.x, 0), dL));
    float3 Py = (abs(dD - d) < abs(dU - d)) ? (ssgiWorldPos(i.uv + float2(0, px.y), dD) - P) : (P - ssgiWorldPos(i.uv - float2(0, px.y), dU));
    float3 N = cross(Py, Px);
    float nl = length(N);
    if (nl < 1e-6) return float4(0, 0, 0, 0);
    N /= nl;
    if (dot(N, gCamPos.xyz - P) < 0) N = -N;

    // 16-tap deterministic golden-angle spiral: completely noise-free and halo-free
    float3 bounce = 0;
    float wSum = 0;
    const int taps = 16;
    float maxRad = gPass.x >= 2.5 ? 42.0 : 32.0;
    [unroll] for (int k = 0; k < 16; ++k) {
        float ang = (k + 0.5) * 2.3999632;
        float frac = (k + 0.5) / 16.0;
        float rad = (0.18 + 0.82 * sqrt(frac)) * maxRad;
        float2 suv = i.uv + float2(cos(ang), sin(ang)) * rad * px;
        if (any(suv < 0.004) || any(suv > 0.996)) continue;
        float sd = gDepth.SampleLevel(gLinear, suv, 0).r;
        if (sd <= 0.00001) continue;
        float3 S = ssgiWorldPos(suv, sd);
        float3 v = S - P;
        float dist = length(v);
        if (dist < 0.18 || dist > 5.5) continue;
        // Strict front-hemisphere check eliminates coplanar floor/ceiling glowing rings
        float nd = saturate((dot(N, v / dist) - 0.16) * 1.19);
        if (nd <= 0.001) continue;
        float att = nd / (1.0 + dist * dist * 0.65);
        float3 col = min(gSrc.SampleLevel(gLinear, suv, 0).rgb, float3(1.4, 1.4, 1.4));
        bounce += col * att;
        wSum += att;
    }
    // Denominator floor prevents sparse hits from blowing up into bright blobs
    bounce /= max(wSum, 5.5);
    float fade = saturate(1.0 - distCam / 120.0);
    return float4(bounce * 0.22 * fade, 1.0);
}
// Tight depth-aware bilateral filter for half-res SSGI (zero bleed across furniture/pillar edges)
float4 PSSsgiDenoise(VSOut i) : SV_Target {
    float dc = gDepth.SampleLevel(gLinear, i.uv, 0).r;
    if (dc <= 0.00001) return float4(0, 0, 0, 0);
    float zc = 0.05 / max(dc, 1e-7);
    float2 texel = gPass.xy;
    float3 acc = 0;
    float wSum = 0;
    static const float gw[5] = { 0.12, 0.22, 0.32, 0.22, 0.12 };
    [unroll] for (int dy = -2; dy <= 2; ++dy) {
        [unroll] for (int dx = -2; dx <= 2; ++dx) {
            float2 suv = i.uv + float2((float)dx, (float)dy) * texel * 1.15;
            float sd = gDepth.SampleLevel(gLinear, suv, 0).r;
            if (sd <= 0.00001) continue;
            float zs = 0.05 / max(sd, 1e-7);
            float zDiff = abs(zs - zc) / max(zc * 0.045, 0.08);
            float w = gw[dx + 2] * gw[dy + 2] * exp(-zDiff * zDiff * 3.5);
            acc += gSrc.SampleLevel(gLinear, suv, 0).rgb * w;
            wSum += w;
        }
    }
    float3 outCol = wSum > 1e-5 ? (acc / wSum) : gSrc.SampleLevel(gLinear, i.uv, 0).rgb;
    return float4(outCol, 0);
}
// Ray Dream (DX12 Ultimate DXR 1.1) 5x5 Depth-Aware Bilateral Denoiser & Composite
// t0 (gSrc): Hardware RT output (rgb = RT GI + Reflections, a = RT Soft Sun Shadow)
// t1 (gBloom): Opaque HDR scene copy
// t3 (gDepth): Reverse-Z scene depth
float4 PSRayDreamComposite(VSOut i) : SV_Target {
    float3 sceneCol = gBloom.SampleLevel(gLinear, i.uv, 0).rgb;
    float dc = gDepth.SampleLevel(gLinear, i.uv, 0).r;
    if (dc <= 0.00001) return float4(sceneCol, 1.0);
    float zc = 0.05 / max(dc, 1e-7);
    float2 texel = gPass.xy;
    float4 acc = 0;
    float wSum = 0;
    static const float gw[5] = { 0.12, 0.22, 0.32, 0.22, 0.12 };
    [unroll] for (int dy = -2; dy <= 2; ++dy) {
        [unroll] for (int dx = -2; dx <= 2; ++dx) {
            float2 suv = i.uv + float2((float)dx, (float)dy) * texel * 1.45;
            float sd = gDepth.SampleLevel(gLinear, suv, 0).r;
            if (sd <= 0.00001) continue;
            float zs = 0.05 / max(sd, 1e-7);
            float zDiff = abs(zs - zc) / max(zc * 0.075, 0.11);
            float w = gw[dx + 2] * gw[dy + 2] * exp(-zDiff * zDiff * 2.8);
            acc += gSrc.SampleLevel(gLinear, suv, 0) * w;
            wSum += w;
        }
    }
    float4 rt = wSum > 1e-5 ? (acc / wSum) : gSrc.SampleLevel(gLinear, i.uv, 0);
    float shadowMul = lerp(0.50, 1.0, saturate(rt.a));
    float3 outCol = sceneCol * shadowMul + max(rt.rgb, 0.0);
    return float4(outCol, 1.0);
}
// volumetric clouds composite: rgb inscatter, a transmittance (blend: src + dest * srcAlpha)
float4 PSCloudComposite(VSOut i) : SV_Target { return gSrc.SampleLevel(gLinear, i.uv, 0); }
)HLSL";

inline const char* kResolveDepth = R"HLSL(
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD; };
Texture2DMS<float> gDepthMs : register(t0);
float4 PSResolveDepth(VSOut i) : SV_Target {
    int2 px = int2(i.pos.xy);
    uint w, h, samples;
    gDepthMs.GetDimensions(w, h, samples);
    float d = 0.0;
    [loop] for (uint s = 0; s < samples; ++s) d = max(d, gDepthMs.Load(px, s));
    return float4(d, 0, 0, 1);
}
)HLSL";

inline const char* kSmoke = R"HLSL(
Texture2D<float> gPartDepth : register(t14);
Texture2D<float> gBlueNoise : register(t15);

struct VSIn {
    float4 ps : IPOSSIZE;     // xyz = center, w = radius
    float4 dr : IDIRROT;      // w = rotation
    float4 color : ICOLOR;
    uint flags : IFLAGS;
    uint vid : SV_VertexID;
};
struct VSOut {
    float4 pos : SV_Position;
    float3 wp : WPOS;
    float3 nrm : NORMAL;
    float2 localXY : TEXCOORD0;
    float4 c : COLOR;
    nointerpolation uint flags : FLAGS;
    nointerpolation float4 pcenter : TEXCOORD1;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    // 4-triangle hollow square pyramid facing the viewer (Teardown smoke geometry)
    static const uint kIdx[12] = { 0u, 1u, 2u,  0u, 2u, 3u,  0u, 3u, 4u,  0u, 4u, 1u };
    static const float3 kPts[5] = {
        float3( 0.0,  0.0, 1.0), // Apex toward camera
        float3(-1.0, -1.0, 0.0), // BL
        float3( 1.0, -1.0, 0.0), // BR
        float3( 1.0,  1.0, 0.0), // TR
        float3(-1.0,  1.0, 0.0)  // TL
    };
    uint vi = kIdx[i.vid % 12u];
    float3 lp = kPts[vi];

    float3 center = i.ps.xyz;
    float radius = i.ps.w;
    float3 toCam = normalize(gCamPos.xyz - center);
    float3 upRef = (abs(toCam.y) > 0.96) ? float3(0, 0, 1) : float3(0, 1, 0);
    float3 baseRight = normalize(cross(upRef, toCam));
    float3 baseUp = cross(toCam, baseRight);

    float si = sin(i.dr.w), co = cos(i.dr.w);
    float3 right = baseRight * co + baseUp * si;
    float3 up    = -baseRight * si + baseUp * co;

    float3 wp = center + (right * lp.x + up * lp.y + toCam * lp.z) * radius;
    float3 nrm = (vi == 0u) ? toCam : normalize(right * lp.x + up * lp.y);

    o.wp = wp;
    o.pos = mul(gViewProj, float4(wp, 1.0));
    o.nrm = nrm;
    o.localXY = lp.xy;
    o.c = float4(pow(i.color.rgb, 2.2), i.color.a);
    o.flags = i.flags;
    o.pcenter = float4(center, radius);
    return o;
}

float hash31s(float3 p) {
    p = frac(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

float noise3s(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = hash31s(i + float3(0,0,0)), n100 = hash31s(i + float3(1,0,0));
    float n010 = hash31s(i + float3(0,1,0)), n110 = hash31s(i + float3(1,1,0));
    float n001 = hash31s(i + float3(0,0,1)), n101 = hash31s(i + float3(1,0,1));
    float n011 = hash31s(i + float3(0,1,1)), n111 = hash31s(i + float3(1,1,1));
    return lerp(
        lerp(lerp(n000, n100, f.x), lerp(n010, n110, f.x), f.y),
        lerp(lerp(n001, n101, f.x), lerp(n011, n111, f.x), f.y),
        f.z);
}

float4 PSMain(VSOut i) : SV_Target {
    // Soft scene-depth intersection
    float sceneDist = 1e6;
    {
        float sd = gPartDepth.Load(int3(i.pos.xy, 0)).r;
        if (sd > 1e-6) {
            float2 ndc = float2(i.pos.x * gScreen.z * 2.0 - 1.0, 1.0 - i.pos.y * gScreen.w * 2.0);
            float4 sw = mul(gInvViewProj, float4(ndc, sd, 1.0));
            float3 sceneWp = sw.xyz / max(1e-5, sw.w);
            sceneDist = length(sceneWp - gCamPos.xyz);
        }
    }
    float centerDist = length(i.pcenter.xyz - gCamPos.xyz);
    if (centerDist > sceneDist + 0.06) discard;
    float partDist = length(i.wp - gCamPos.xyz);
    float softFade = smoothstep(0.0, max(0.18, i.pcenter.w * 0.30), sceneDist - partDist);

    // Organic wispy radial density falloff with variable internal density so light filters through thinner gaps
    uint seed4 = (i.flags >> 24) & 15u;
    float3 np = i.wp * 0.75 + float3(float(seed4) * 3.1, -gCamPos.w * 0.45, float(seed4) * 1.7);
    float wisp = noise3s(np) * 0.62 + noise3s(np * 2.35 + 7.3) * 0.38;
    float r = length(i.localXY) * (1.06 + (wisp - 0.5) * 0.46);
    float radial = saturate(1.0 - r);
    float densityMod = saturate(0.42 + 0.96 * wisp);
    float alpha = pow(radial, 1.45) * densityMod * i.c.a * softFade;
    if (alpha <= 0.005) discard;

    // Blue-noise screen-door transparency (resolved by TAA subpixel jitter)
    int2 bpx = (int2(i.pos.xy) + int2((seed4 * 17u) & 63u, (seed4 * 31u) & 63u)) & 63;
    float bn = gBlueNoise.Load(int3(bpx, 0)).r;
    float thresh = frac(bn + gPass.x * 0.61803398875);
    if (alpha <= thresh) discard;

    // Teardown faux volumetric scattering: alternate every other pixel normal across camera vector
    float3 N = normalize(i.nrm);
    float3 V = normalize(gCamPos.xyz - i.wp);
    uint parity = ((uint)i.pos.x + (uint)i.pos.y) & 1u;
    if (parity != 0u) {
        N = N - 2.0 * dot(N, V) * V;
    }

    // Full G-buffer-style lighting: sun + shadow map + forward-scatter rim + ambient + warm fire glow + fog
    float sh = shadowFactor(i.wp, N) * cloudShadow(i.wp);
    float ndl = pow(saturate(dot(N, gSunDir.xyz) * 0.55 + 0.45), 1.35);
    float sunBack = pow(saturate(dot(-V, gSunDir.xyz)), 2.5) * 0.32 * (1.0 - radial * 0.5);
    float ridge = saturate(0.52 + (wisp - 0.5) * 1.25 + i.localXY.y * 0.20);
    float selfOcc = lerp(0.56, 1.26, ridge);
    float3 pLight = pointLights(i.wp, N) * 3.25;
    float3 amb = ambientLight(N) * lerp(0.62, 1.08, ridge);
    float3 lit = gSunColor.rgb * (ndl * sh * 1.45 + sunBack) + amb + pLight;
    float3 col = i.c.rgb * lit * selfOcc;
    col = applyFog(col, i.wp);
    return float4(col, 1.0);
}

struct FullVSOut { float4 pos : SV_Position; float2 uv : TEXCOORD; };
Texture2D gSmokeIn : register(t0);
float4 PSSmokeResolve(FullVSOut i) : SV_Target {
    int2 px = int2(i.pos.xy);
    int2 maxPx = int2(gScreen.xy) - 1;
    // 5x5 Gaussian resolve on offscreen smokeTex_ melts screen-door stipple while keeping internal contrast crisp
    float3 colSum = 0.0;
    float aSum = 0.0;
    float wSum = 0.0;
    [unroll] for (int dy = -2; dy <= 2; ++dy) {
        [unroll] for (int dx = -2; dx <= 2; ++dx) {
            float r2 = float(dx * dx + dy * dy);
            float w = exp(-r2 * 0.28);
            float4 s = gSmokeIn.Load(int3(clamp(px + int2(dx, dy), int2(0, 0), maxPx), 0));
            wSum += w;
            if (s.a > 0.5) {
                colSum += s.rgb * w;
                aSum += w;
            }
        }
    }
    if (aSum <= 1e-4) discard;
    float cov = saturate(aSum / wSum);
    return float4(colSum / aSum, cov);
}
)HLSL";

}  // namespace shaders
}  // namespace ag
