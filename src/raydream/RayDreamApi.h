// SINK Ray Dream V2 — DirectX 12 Ultimate Hardware Ray Tracing (DXR Tier 1.1) C ABI
// Loaded dynamically at runtime by Renderer when DirectX 12 Ultimate mode is selected.
#pragma once

#include <cstdint>

#ifdef _WIN32
  #ifdef RAYDREAM_EXPORTS
    #define RD_API extern "C" __declspec(dllexport)
  #else
    #define RD_API extern "C" __declspec(dllimport)
  #endif
#else
  #define RD_API extern "C"
#endif

struct RdFrameParams {
    float invViewProj[16];     // Inverse View-Projection matrix (same layout as FrameCB::invViewProj)
    float viewProj[16];        // Current View-Projection matrix (for screen-space hit reprojection)
    float prevViewProj[16];    // Previous frame View-Projection matrix (for temporal accumulation)
    float camPos[4];           // xyz = camera world pos, w = frameIndex (float)
    float sunDir[4];           // xyz = normalized sun direction, w = night factor [0..1]
    float sunColor[4];         // rgb = linear sun color, w = time (seconds)
    float skyColor[4];         // rgb = linear sky zenith color, w = wetness [0..1]
    float horizonColor[4];     // rgb = linear horizon color, w = voxelScale (0.125f)
    uint32_t width;            // RT output texture width
    uint32_t height;           // RT output texture height
    uint32_t fullWidth;        // Full scene depth/color width
    uint32_t fullHeight;       // Full scene depth/color height
    uint32_t raysPerPixel;     // GI rays per pixel (default 4)
    uint32_t flags;            // bit 0: soft shadows, bit 1: GI, bit 2: reflections, bit 3: dynamic RT lights
    uint32_t lightCount;       // up to 16 live dynamic lights (explosions, fire, flares, muzzle flash)
    uint32_t pad0[3];
    float    lightPosRad[16][4]; // xyz = world pos, w = radius
    float    lightColor[16][4];  // rgb = linear HDR color, w = intensity
};

struct RdStats {
    uint32_t blasCount;
    uint32_t tlasInstances;
    uint32_t totalTriangles;
    uint32_t dxrTier;          // 10 = Tier 1.0, 11 = Tier 1.1
    float gpuMs;
    char adapterName[128];
};

// Function pointer typedefs for dynamic GetProcAddress loading in archgame.exe
typedef int   (*RdCheckSupportFn)(char* outAdapterName, int nameCap, uint32_t* outTier);
typedef void* (*RdCreateFn)(uint64_t adapterLuid, char* outErr, int errCap);
typedef void  (*RdDestroyFn)(void* ctx);
typedef int   (*RdBindSharedTexturesFn)(void* ctx, void* depthNtHandle, void* colorNtHandle, void* outRtNtHandle,
                                        uint32_t fullW, uint32_t fullH, uint32_t outW, uint32_t outH);
typedef void  (*RdSetPaletteFn)(void* ctx, const float* rgbaEmissive256);
typedef int   (*RdUpdateChunkFn)(void* ctx, uint64_t key, const uint16_t* verts4, uint32_t vertCount,
                                 const uint32_t* indices, uint32_t indexCount,
                                 float ox, float oy, float oz, float voxelScale);
typedef void  (*RdRemoveChunkFn)(void* ctx, uint64_t key);
typedef void  (*RdClearWorldFn)(void* ctx);
typedef int   (*RdTraceFrameFn)(void* ctx, const RdFrameParams* params);
typedef void  (*RdGetStatsFn)(void* ctx, RdStats* outStats);

#ifdef RAYDREAM_EXPORTS
RD_API int   rdCheckSupport(char* outAdapterName, int nameCap, uint32_t* outTier);
RD_API void* rdCreate(uint64_t adapterLuid, char* outErr, int errCap);
RD_API void  rdDestroy(void* ctx);
RD_API int   rdBindSharedTextures(void* ctx, void* depthNtHandle, void* colorNtHandle, void* outRtNtHandle,
                                  uint32_t fullW, uint32_t fullH, uint32_t outW, uint32_t outH);
RD_API void  rdSetPalette(void* ctx, const float* rgbaEmissive256);
RD_API int   rdUpdateChunk(void* ctx, uint64_t key, const uint16_t* verts4, uint32_t vertCount,
                           const uint32_t* indices, uint32_t indexCount,
                           float ox, float oy, float oz, float voxelScale);
RD_API void  rdRemoveChunk(void* ctx, uint64_t key);
RD_API void  rdClearWorld(void* ctx);
RD_API int   rdTraceFrame(void* ctx, const RdFrameParams* params);
RD_API void  rdGetStats(void* ctx, RdStats* outStats);
#endif
