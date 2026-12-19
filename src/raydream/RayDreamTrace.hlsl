// SINK Ray Dream V2 — Hardware DXR Tier 1.1 Inline RayQuery Compute Shader (SM 6.5)
// Executes directly on RTX / RDNA2+ RT Cores:
//   1. Hardware RT Soft Sun Shadows (jittered cone rays against live voxel TLAS)
//   2. Hardware RT Multi-Ray Global Illumination (true off-screen palette albedo + emissive + 2-bounce sunlit bounce)
//   3. Hardware RT Reflections (Fresnel reflection rays against off-screen buildings & sky)
//   4. Hardware Temporal Accumulation (motion-reprojected history with anti-ghosting clamping)

RaytracingAccelerationStructure gScene   : register(t0);
Texture2D<float>                gDepth   : register(t1);
Texture2D<float4>               gColor   : register(t2);
Texture2D<float4>               gHistory : register(t3);
StructuredBuffer<float4>        gInstMat : register(t4); // rgb = linear albedo, a = emissive radiance
RWTexture2D<float4>             gOut     : register(u0);

cbuffer RdCB : register(b0) {
    float4x4 gInvViewProj;
    float4x4 gViewProj;
    float4x4 gPrevViewProj;
    float4   gCamPos;       // xyz = camPos, w = frameIndex
    float4   gSunDir;       // xyz = normalized sunDir, w = night [0..1]
    float4   gSunColor;     // rgb = linear sunColor, w = time
    float4   gSkyColor;     // rgb = linear sky zenith, w = wetness
    float4   gHorizonColor; // rgb = linear sky horizon, w = voxelScale
    uint4    gDims;         // x = outW, y = outH, z = fullW, w = fullH
    uint4    gParams;       // x = raysPerPixel, y = flags, z = tlasCount, w = (historyValid & 1) | (lightCount << 8)
    float4   gLightPosRad[16];
    float4   gLightColor[16];
};

uint pcgHash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float rand01(inout uint seed) {
    seed = pcgHash(seed);
    return (float)(seed & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

void buildOrthonormalBasis(float3 n, out float3 t, out float3 b) {
    float3 up = abs(n.y) < 0.999 ? float3(0, 1, 0) : float3(1, 0, 0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

float3 sampleCosineHemisphere(float3 n, float u1, float u2) {
    float r = sqrt(u1);
    float phi = 6.2831853 * u2;
    float3 local = float3(r * cos(phi), r * sin(phi), sqrt(max(0.0, 1.0 - u1)));
    float3 t, b;
    buildOrthonormalBasis(n, t, b);
    return normalize(t * local.x + b * local.y + n * local.z);
}

float3 sampleCone(float3 dir, float halfAngleRad, float u1, float u2) {
    float cosTheta = lerp(cos(halfAngleRad), 1.0, u1);
    float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
    float phi = 6.2831853 * u2;
    float3 t, b;
    buildOrthonormalBasis(dir, t, b);
    return normalize(t * (cos(phi) * sinTheta) + b * (sin(phi) * sinTheta) + dir * cosTheta);
}

float3 evalSky(float3 dir) {
    float up = saturate(dir.y * 1.4 + 0.08);
    float3 sky = lerp(gHorizonColor.rgb, gSkyColor.rgb, pow(up, 0.75));
    float sunDot = saturate(dot(dir, normalize(gSunDir.xyz)));
    sky += gSunColor.rgb * pow(sunDot, 48.0) * 0.65 * (1.0 - gSunDir.w);
    return max(sky, 0.0);
}

float3 reconstructWorldPos(int2 fullPx, out float outDepth) {
    int2 clamped = clamp(fullPx, int2(0, 0), int2(gDims.z - 1, gDims.w - 1));
    float d = gDepth.Load(int3(clamped, 0));
    outDepth = d;
    float2 uv = (float2(clamped) + 0.5) / float2(gDims.z, gDims.w);
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 wp = mul(gInvViewProj, float4(ndc, d, 1.0));
    return wp.xyz / max(wp.w, 1e-6);
}

bool traceShadowRay(float3 origin, float3 dir, float tMax) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = 0.05;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, ray);
    q.Proceed();
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

bool traceClosestHit(float3 origin, float3 dir, float tMax, out float outT, out uint outInstId) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = 0.05;
    ray.TMax = tMax;
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(gScene, RAY_FLAG_NONE, 0xFF, ray);
    q.Proceed();
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        outT = q.CommittedRayT();
        outInstId = q.CommittedInstanceID();
        return true;
    }
    outT = tMax;
    outInstId = 0u;
    return false;
}

bool sampleScreenRadiance(float3 worldPos, out float3 outCol) {
    float4 clip = mul(gViewProj, float4(worldPos, 1.0));
    if (clip.w <= 0.05) { outCol = 0; return false; }
    float2 ndc = clip.xy / clip.w;
    float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    if (uv.x < 0.01 || uv.x > 0.99 || uv.y < 0.01 || uv.y > 0.99) { outCol = 0; return false; }
    int2 px = clamp(int2(uv * float2(gDims.z, gDims.w)), int2(0, 0), int2(gDims.z - 1, gDims.w - 1));
    float sceneD = gDepth.Load(int3(px, 0));
    float rayD = clip.z / clip.w;
    if (abs(sceneD - rayD) > max(sceneD * 0.12, 0.0005)) { outCol = 0; return false; }
    outCol = min(gColor.Load(int3(px, 0)).rgb, 8.0);
    return true;
}

float4 sampleHistoryBilinear(float2 uv) {
    float2 f = uv * float2(gDims.x, gDims.y) - 0.5;
    int2 p0 = int2(floor(f));
    float2 fracP = saturate(f - float2(p0));
    int2 maxP = int2(gDims.x - 1, gDims.y - 1);
    float4 c00 = gHistory.Load(int3(clamp(p0 + int2(0, 0), int2(0, 0), maxP), 0));
    float4 c10 = gHistory.Load(int3(clamp(p0 + int2(1, 0), int2(0, 0), maxP), 0));
    float4 c01 = gHistory.Load(int3(clamp(p0 + int2(0, 1), int2(0, 0), maxP), 0));
    float4 c11 = gHistory.Load(int3(clamp(p0 + int2(1, 1), int2(0, 0), maxP), 0));
    return lerp(lerp(c00, c10, fracP.x), lerp(c01, c11, fracP.x), fracP.y);
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDims.x || tid.y >= gDims.y) return;

    int2 fullPx = int2((float2(tid.xy) + 0.5) * float2(gDims.z, gDims.w) / float2(gDims.x, gDims.y));
    float dCenter = 0.0;
    float3 wp = reconstructWorldPos(fullPx, dCenter);

    if (dCenter <= 0.00001 || gParams.z == 0) {
        gOut[tid.xy] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    float dR, dL, dU, dD;
    float3 wpR = reconstructWorldPos(fullPx + int2(1, 0), dR);
    float3 wpL = reconstructWorldPos(fullPx + int2(-1, 0), dL);
    float3 wpU = reconstructWorldPos(fullPx + int2(0, -1), dU);
    float3 wpD = reconstructWorldPos(fullPx + int2(0, 1), dD);

    float3 dx = (abs(dR - dCenter) < abs(dL - dCenter)) ? (wpR - wp) : (wp - wpL);
    float3 dy = (abs(dD - dCenter) < abs(dU - dCenter)) ? (wpD - wp) : (wp - wpU);
    float3 N = cross(dx, dy);
    float nLen = length(N);
    N = (nLen > 1e-6) ? (N / nLen) : float3(0, 1, 0);

    float3 V = normalize(gCamPos.xyz - wp);
    if (dot(N, V) < 0.0) N = -N;

    float3 origin = wp + N * 0.075;
    uint seed = pcgHash(tid.x + tid.y * 1920u + (uint)gCamPos.w * 7919u);

    float3 sunDir = normalize(gSunDir.xyz);
    float sunActive = saturate(sunDir.y * 8.0) * (1.0 - gSunDir.w);

    // ------------------------------------------------------------------
    // 1. Hardware RT Soft Sun Shadows (jittered cone on RTX RT Cores)
    // ------------------------------------------------------------------
    float rtShadow = 1.0;
    if ((gParams.y & 1u) != 0 && sunActive > 0.01 && dot(N, sunDir) > -0.05) {
        uint shadowSamples = 2u;
        float lit = 0.0;
        [unroll] for (uint s = 0; s < 2u; ++s) {
            float3 sDir = sampleCone(sunDir, 0.022, rand01(seed), rand01(seed));
            if (!traceShadowRay(origin, sDir, 180.0)) {
                lit += 1.0;
            }
        }
        rtShadow = lit / (float)shadowSamples;
    }

    // ------------------------------------------------------------------
    // 2. Hardware RT Multi-Ray Global Illumination (Real Palette + Emissive)
    // ------------------------------------------------------------------
    float3 rtGi = 0.0;
    if ((gParams.y & 2u) != 0) {
        uint giRays = clamp(gParams.x, 1u, 8u);
        float3 giAccum = 0.0;
        for (uint r = 0; r < giRays; ++r) {
            float3 dir = sampleCosineHemisphere(N, rand01(seed), rand01(seed));
            float tHit = 0.0;
            uint instId = 0u;
            if (!traceClosestHit(origin, dir, 48.0, tHit, instId)) {
                giAccum += evalSky(dir) * 0.34;
            } else {
                float3 hitPos = origin + dir * max(tHit - 0.06, 0.05);
                float3 bounceCol = 0.0;
                float atten = 1.0 / (1.0 + tHit * tHit * 0.022);
                if (sampleScreenRadiance(hitPos, bounceCol)) {
                    giAccum += bounceCol * (0.44 * atten);
                } else {
                    // True off-screen chunk material albedo & emissive from BLAS InstanceID!
                    float4 mat = gInstMat[min(instId, max(gParams.z, 1u) - 1u)];
                    float3 albedo = max(mat.rgb, float3(0.08, 0.08, 0.08));
                    float3 emissive = albedo * (mat.a * 3.2);
                    float3 indirectSun = 0.0;
                    if (sunActive > 0.01 && !traceShadowRay(hitPos + float3(0, 0.08, 0), sunDir, 120.0)) {
                        indirectSun = gSunColor.rgb * albedo * 0.85;
                    }
                    float3 indirectSky = gSkyColor.rgb * albedo * 0.14;
                    giAccum += (indirectSun + indirectSky + emissive) * (0.46 * atten);
                }
            }
        }
        rtGi = giAccum / (float)giRays;
    }

    // ------------------------------------------------------------------
    // 3. Hardware RT Reflections (Fresnel mirror/glossy rays against TLAS)
    // ------------------------------------------------------------------
    float3 rtRefl = 0.0;
    if ((gParams.y & 4u) != 0) {
        float ndotv = saturate(dot(N, V));
        float F = 0.03 + 0.45 * pow(1.0 - ndotv, 4.0);
        float wetness = gSkyColor.w;
        float reflWeight = F * lerp(0.28, 0.78, wetness);
        if (reflWeight > 0.025) {
            float3 reflDir = reflect(-V, N);
            float roughCone = lerp(0.075, 0.014, wetness);
            float3 rDir = sampleCone(reflDir, roughCone, rand01(seed), rand01(seed));
            float tHit = 0.0;
            uint instId = 0u;
            if (!traceClosestHit(origin, rDir, 96.0, tHit, instId)) {
                rtRefl = evalSky(rDir) * reflWeight * 0.55;
            } else {
                float3 hitPos = origin + rDir * max(tHit - 0.06, 0.05);
                float3 hitCol = 0.0;
                if (sampleScreenRadiance(hitPos, hitCol)) {
                    rtRefl = hitCol * reflWeight * 0.85;
                } else {
                    float4 mat = gInstMat[min(instId, max(gParams.z, 1u) - 1u)];
                    float3 albedo = max(mat.rgb, float3(0.08, 0.08, 0.08));
                    float lit = (sunActive > 0.01 && !traceShadowRay(hitPos + float3(0, 0.08, 0), sunDir, 120.0)) ? 1.0 : 0.18;
                    rtRefl = (albedo * (gSunColor.rgb * 0.65 * lit + gSkyColor.rgb * 0.18) + albedo * (mat.a * 2.5)) * reflWeight;
                }
            }
        }
    }

    // ------------------------------------------------------------------
    // 4. Hardware RT Dynamic Point Lights & Shadows (Explosions, Fire, Flares)
    // ------------------------------------------------------------------
    float3 rtDynLight = 0.0;
    uint numLights = min((gParams.w >> 8u) & 31u, 16u);
    if ((gParams.y & 8u) != 0 && numLights > 0u) {
        for (uint li = 0u; li < numLights; ++li) {
            float3 lPos = gLightPosRad[li].xyz;
            float lRad = max(gLightPosRad[li].w, 0.5);
            float3 toL = lPos - wp;
            float dist2 = dot(toL, toL);
            if (dist2 >= lRad * lRad || dist2 < 1e-4) continue;
            float dist = sqrt(dist2);
            float3 L = toL / dist;
            float ndl = dot(N, L);
            if (ndl <= 0.01) continue;
            float fall = saturate(1.0 - dist / lRad);
            float atten = (fall * fall) / (1.0 + dist2 * 0.045);
            bool blocked = traceShadowRay(origin, L, max(dist - 0.18, 0.06));
            float vis = blocked ? 0.0 : 1.0;
            rtDynLight += gLightColor[li].rgb * (gLightColor[li].w * ndl * atten * vis * 0.95);
        }
    }

    float4 current = float4(min(rtGi + rtRefl + rtDynLight, 8.0), rtShadow);

    // ------------------------------------------------------------------
    // 5. Hardware Temporal Accumulation (PrevViewProj Reprojection)
    // ------------------------------------------------------------------
    if ((gParams.w & 1u) != 0u) {
        float4 prevClip = mul(gPrevViewProj, float4(wp, 1.0));
        if (prevClip.w > 0.05) {
            float2 prevNdc = prevClip.xy / prevClip.w;
            float2 prevUv = float2(prevNdc.x * 0.5 + 0.5, 0.5 - prevNdc.y * 0.5);
            if (prevUv.x > 0.01 && prevUv.x < 0.99 && prevUv.y > 0.01 && prevUv.y < 0.99) {
                float2 curUv = (float2(tid.xy) + 0.5) / float2(gDims.x, gDims.y);
                float motion = length((prevUv - curUv) * float2(gDims.x, gDims.y));
                float4 hist = sampleHistoryBilinear(prevUv);
                // Soft anti-ghosting clamp so rapid destruction / lighting changes converge cleanly
                float3 curLum = current.rgb;
                float3 histClamped = clamp(hist.rgb, curLum * 0.45 - 0.03, curLum * 1.85 + 0.08);
                float shadowClamped = clamp(hist.a, current.a - 0.35, current.a + 0.35);
                float blend = lerp(0.16, 0.55, saturate(motion * 0.045));
                current.rgb = lerp(histClamped, current.rgb, blend);
                current.a   = lerp(shadowClamped, current.a, lerp(0.22, 0.65, saturate(motion * 0.05)));
            }
        }
    }

    gOut[tid.xy] = current;
}
