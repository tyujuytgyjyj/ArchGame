// Weather HLSL: rain streaks (two depth layers, wind-driven, sheltered under roofs), raindrop
// splashes on every open surface, lightning channels and rain on the camera lens.
// Compiled together with shaders::kCommon (WeatherCB, rain-occlusion map, lighting).
#pragma once

namespace ag {
namespace shaders {

inline const char* kWeather = R"HLSL(
Texture2D gLensSrc : register(t0);
struct RainOut { float4 pos : SV_Position; float2 uv : UV; float4 c : COLOR; float age : AGE; };
// Light on a raindrop: the grey storm sky around it, lamps and fires next to it, the flash.
float3 dropLight(float3 p, float3 toCam) {
    float3 c = ambientLight(float3(0, 1, 0)) * 0.55 + skyRadiance(normalize(float3(-toCam.x, 0.25, -toCam.z)), 3) * 0.35;
    c += pointLights(p, toCam) * 1.4;
    c += gSunColor.rgb * 0.08 * pow(saturate(dot(-toCam, normalize(gSunDir.xyz))), 4);
    // a sunshower: every drop catches the sun (strongest looking towards it: forward scattering),
    // except in the shadow of a building
    if (gWeather6.z > 0.001) {
        float fwd = saturate(dot(-toCam, normalize(gSunDir.xyz)));
        c += gSunColor.rgb * gWeather6.z * (0.16 + 1.6 * pow(fwd, 6)) * shadowFactor(p, float3(0, 1, 0));
    }
    c += float3(0.6, 0.68, 1.0) * gWeather.w * 0.8;
    return c;
}
float groundUnder(float2 xz) {
    float g = gTerrainTex.w > 0.5 ? terrainHeightTri(xz) : -1e5;
    return max(max(g, gAmbGround.w), rainShelterY(xz));
}
static const float2 kQuad[6] = { float2(-1, 0), float2(1, 0), float2(1, 1), float2(-1, 0), float2(1, 1), float2(-1, 1) };
// gPass: x layer seed, y box width (m), z box height (m), w alpha scale
// gPass2: x fall speed (m/s), y streak exposure (s), z near fade (m), w pixel angle (rad)
RainOut VSRain(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    RainOut o;
    float layer = gPass.x;
    float3 size = float3(gPass.y, gPass.z, gPass.y);
    float fi = (float)iid;
    float3 h3 = float3(hash12(float2(fi, layer * 7.1 + 0.3)), hash12(float2(fi * 1.37 + 5.1, layer + 2.9)),
                       hash12(float2(fi * 0.71 + 9.7, layer + 4.4)));
    float speed = gPass2.x * (0.85 + 0.3 * h3.x);
    float2 wind = gWeather3.xy * (0.8 + 0.4 * h3.y);
    float3 vel = float3(wind.x, -speed, wind.y);
    // drops are fixed in the world; the box only wraps them around the camera
    float3 moved = h3 * size * 7.0 + vel * gWeather5.z;
    float3 local = (frac((moved - gCamPos.xyz) / size + 0.5) - 0.5) * size;
    float3 p = gCamPos.xyz + local;
    float2 c = kQuad[vid % 6];
    o.uv = float2(c.x, c.y);
    o.c = 0;
    o.age = 0;
    o.pos = float4(0, 0, -1, 1);
    // under a roof, below the ground or the sea: no drop
    if (p.y < groundUnder(p.xz)) return o;
    float3 axis = normalize(vel);
    float len = length(vel) * gPass2.y;
    float3 toCam = gCamPos.xyz - p;
    float dist = length(toCam);
    toCam /= max(dist, 1e-3);
    float3 side = normalize(cross(axis, toCam) + float3(1e-4, 0, 0));
    float width = max(0.0011, dist * gPass2.w * 0.75);
    float energy = saturate(0.0011 / width + 0.15);
    float3 wp = p + side * c.x * width - axis * (c.y * len);
    o.pos = mul(gViewProj, float4(wp, 1));
    float edge = 1 - smoothstep(0.38, 0.5, max(abs(local.x) / size.x, max(abs(local.y) / size.y, abs(local.z) / size.z)));
    float nearFade = smoothstep(gPass2.z, gPass2.z * 2.5, dist);
    float a = gPass.w * gWeather.y * energy * edge * nearFade;
    float3 col = dropLight(p, toCam);
    float T = exp(-dist * gAmbSky.w * 3.0);
    o.c = float4(col, a * lerp(0.35, 1.0, T));
    return o;
}
float4 PSRain(RainOut i) : SV_Target {
    float across = 1 - abs(i.uv.x);
    float along = smoothstep(0.0, 0.25, i.uv.y) * smoothstep(1.0, 0.6, i.uv.y);
    float a = i.c.a * across * along;
    if (a < 0.002) discard;
    return float4(i.c.rgb, a);
}
// Splashes: a world grid of cells around the camera, each with one drop landing every ~0.3 s
// on whatever is on top there (roof, street, puddle, the sea).
// gPass: x grid cells per side, y cell size (m), z splash size (m), w alpha scale
RainOut VSSplash(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    RainOut o;
    float g = gPass.x, cs = gPass.y;
    float2 cellBase = floor(gCamPos.xz / cs) - floor(g * 0.5);
    float2 cell = cellBase + float2(iid % (uint)g, iid / (uint)g);
    float t = gWeather5.z;
    float ph = hash12(cell * 0.913 + 2.7);
    float life = 0.28 + 0.1 * hash12(cell + 8.1);
    float cyc = floor(t / life + ph);
    float age = frac(t / life + ph);
    float2 jit = float2(hash12(cell + cyc * 1.31), hash12(cell * 1.7 + cyc * 0.77));
    float2 xz = (cell + jit) * cs;
    float2 c = kQuad[vid % 6];
    o.uv = float2(c.x, c.y);
    o.c = 0;
    o.age = age;
    o.pos = float4(0, 0, -1, 1);
    if (hash12(cell + cyc * 5.3 + 0.5) > gWeather.y * 1.1) return o;
    float y = groundUnder(xz);
    if (y < -1e4) return o;
    float3 p = float3(xz.x, y, xz.y);
    float3 toCam = gCamPos.xyz - p;
    float dist = length(toCam);
    toCam /= max(dist, 1e-3);
    float range = g * cs * 0.5;
    float fade = 1 - smoothstep(range * 0.6, range * 0.95, dist);
    float sz = gPass.z * (0.6 + 0.8 * age);
    float3 right = normalize(cross(float3(0, 1, 0), toCam) + float3(1e-4, 0, 0));
    float3 up = float3(0, 1, 0);
    float3 wp = p + right * c.x * sz + up * c.y * sz * 0.9;
    o.pos = mul(gViewProj, float4(wp, 1));
    o.uv = float2(c.x, c.y);
    float3 col = dropLight(p + float3(0, 0.1, 0), toCam) * 1.3;
    o.c = float4(col, gPass.w * fade * (1 - age) * (1 - age));
    return o;
}
float4 PSSplash(RainOut i) : SV_Target {
    float age = i.age;
    float2 q = i.uv;
    // a crown of droplets thrown up and out, plus a low spray at the foot
    float a = 0;
    [unroll] for (int k = 0; k < 5; ++k) {
        float ang = (k - 2) * 0.42 + 0.17 * sin(k * 7.3);
        float spread = 0.25 + 0.55 * age;
        float2 dp = float2(sin(ang) * spread * 1.3, 4.0 * age * (1 - age) * cos(ang) * 0.9);
        float r = 0.09 * (1 - age * 0.5);
        float d = length(q - dp);
        a += saturate(1 - d / r);
    }
    float foot = saturate(1 - length(float2(q.x * 0.8, q.y * 3.0)) / (0.3 + age * 0.5)) * 0.35 * (1 - age);
    a = saturate(a + foot) * i.c.a;
    if (a < 0.003) discard;
    return float4(i.c.rgb, a);
}
// Lightning channel: one camera-facing ribbon per segment, a white-hot core with a blue-violet
// glow; at least a few pixels wide however far the strike is. Additive.
struct BoltIn { float4 a : BOLTA; float4 b : BOLTB; uint vid : SV_VertexID; };
RainOut VSBolt(BoltIn i) {
    RainOut o;
    float2 c = kQuad[i.vid % 6];
    float3 A = i.a.xyz, B = i.b.xyz;
    float3 mid = (A + B) * 0.5;
    float3 toCam = gCamPos.xyz - mid;
    float dist = length(toCam);
    toCam /= max(dist, 1e-3);
    float3 axis = B - A;
    float len = length(axis);
    axis /= max(len, 1e-3);
    float3 side = normalize(cross(axis, toCam) + float3(1e-4, 0, 0));
    float pix = gCamUp.w * 2 * gScreen.w;              // radians per pixel
    float width = max(i.a.w * 3.0, dist * pix * 4.0);   // the glow; the core is a fraction of it
    float ext = width * 0.5;
    float3 wp = A - axis * ext + axis * (c.y * (len + ext * 2)) + side * c.x * width;
    o.pos = mul(gViewProj, float4(wp, 1));
    o.uv = float2(c.x, c.y);
    o.age = 0;
    float T = max(0.18, exp(-dist * gAmbSky.w * 0.8));
    o.c = float4(float3(0.8, 0.86, 1.0) * T, i.b.w);
    return o;
}
float4 PSBolt(RainOut i) : SV_Target {
    float x = i.uv.x;
    float core = exp(-x * x * 55.0);
    float glow = exp(-x * x * 4.0) * 0.22 + exp(-x * x * 0.8) * 0.05;
    float3 col = i.c.rgb * (core * 90.0 + glow * 12.0) * i.c.a;
    col.b += glow * 4.0 * i.c.a * i.c.b;
    return float4(col, 0);
}
// full-screen passes (rainbow, rain on the lens): the fullscreen-triangle vertex output
struct LensIn { float4 pos : SV_Position; float2 uv : UV; };
// Rainbow: sunlight refracted and reflected inside the falling drops. Primary bow 40.6-42.4 deg
// from the antisolar point (violet inside, red outside), secondary 50.4-53.4 deg with the
// colours reversed and ~40 % as bright, the sky a little brighter inside the primary.
// gWeather6.w = strength; scene depth in t1 (near geometry sits in front of the rain curtain).
Texture2D gRainbowDepth : register(t1);
float3 bowSpectrum(float x) {   // x: 0 violet .. 1 red
    float3 c;
    c.r = exp(-pow((x - 0.92) / 0.20, 2)) + 0.25 * exp(-pow((x - 0.05) / 0.12, 2));
    c.g = exp(-pow((x - 0.56) / 0.20, 2));
    c.b = exp(-pow((x - 0.18) / 0.20, 2));
    return c * smoothstep(-0.12, 0.08, x) * (1 - smoothstep(0.92, 1.12, x));
}
float4 PSRainbow(LensIn i) : SV_Target {
    float2 ndc = float2(i.uv.x * 2 - 1, 1 - i.uv.y * 2);
    float4 a = mul(gInvViewProj, float4(ndc, 1, 1));
    float4 b = mul(gInvViewProj, float4(ndc, 0.0001, 1));
    float3 d = normalize(b.xyz / b.w - a.xyz / a.w);
    float3 anti = -normalize(gSunDir.xyz);
    float ang = degrees(acos(clamp(dot(d, anti), -1, 1)));
    float3 c = bowSpectrum((ang - 40.6) / 1.8);
    c += 0.42 * bowSpectrum((53.4 - ang) / 3.0);
    c += 0.06 * smoothstep(41.0, 33.0, ang) * smoothstep(20.0, 30.0, ang);   // brighter sky inside the bow
    // the rain curtain is a few hundred metres away: nearer geometry stands in front of it
    float z = gRainbowDepth.SampleLevel(gLinearClampC, i.uv, 0).r;
    float vis = 1;
    if (z > 0) {
        float4 w = mul(gInvViewProj, float4(ndc, z, 1));
        float dist = length(w.xyz / w.w - gCamPos.xyz);
        vis = saturate((dist - 90.0) / 350.0);
    }
    vis *= saturate((d.y + 0.04) / 0.08);   // it meets the ground at the horizon
    float3 sun = gSunColor.rgb;
    return float4(c * sun * 0.06 * gWeather6.w * vis, 0);
}
// Rain on the lens: drops form, cling, grow, and slide down; inside each drop the image is
// refracted (flipped and magnified), with a dark rim and a soft highlight. Strength in
// gWeather6.x (0 under a roof or when looking down).
float4 PSLens(LensIn i) : SV_Target {
    float2 uv = i.uv;
    float amount = gWeather6.x;
    float aspect = gScreen.x / max(gScreen.y, 1);
    float2 offs = 0;
    float rim = 0, hl = 0;
    float t = gWeather5.z;
    [unroll] for (int k = 0; k < 2; ++k) {
        float cells = k == 0 ? 9.0 : 17.0;
        float2 g = float2(uv.x * aspect, uv.y) * cells;
        float2 cell = floor(g);
        float seed = hash12(cell + k * 41.3);
        float per = 4.0 + seed * 6.0;
        float ph = frac(t / per + seed);
        float cyc = floor(t / per + seed);
        float alive = step(hash12(cell + cyc * 2.13 + k), amount * (k == 0 ? 0.55 : 0.8));
        float2 ctr = 0.5 + (float2(hash12(cell + cyc * 0.37), hash12(cell * 1.3 + cyc)) - 0.5) * 0.4;
        ctr.y += smoothstep(0.55, 1.0, ph) * 0.35;               // slides down at the end of its life
        float r = (0.1 + 0.12 * hash12(cell + 3.3)) * smoothstep(0.0, 0.15, ph) * (1 - smoothstep(0.85, 1.0, ph));
        float2 d = (g - cell) - ctr;
        d.y *= 1.0 - 0.25 * smoothstep(0.55, 1.0, ph);          // elongated while sliding
        float dist = length(d);
        float inside = (1 - smoothstep(r * 0.85, r, dist)) * alive;
        if (inside > 0.001) {
            float2 nrm = d / max(r, 1e-3);
            offs += -nrm * 0.035 * inside / cells * 6.0;
            rim += smoothstep(r * 0.65, r, dist) * inside;
            hl += saturate(1 - length(d / max(r, 1e-3) - float2(-0.3, -0.35)) * 3.0) * inside;
        }
    }
    float3 c = gLensSrc.SampleLevel(gLinearClampC, uv + offs, 0).rgb;
    float3 base = gLensSrc.SampleLevel(gLinearClampC, uv, 0).rgb;
    float m = saturate(length(offs) * 400);
    c = lerp(base, c * (1 - rim * 0.35) + hl * 0.06 * (ambientLight(float3(0, 1, 0)) + 0.02), m);
    return float4(c, 1);
}
)HLSL";

}  // namespace shaders
}  // namespace ag
