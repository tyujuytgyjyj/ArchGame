// Direct3D 11 renderer (Feature Level 11_0, 11_1 used when available).
// Phase 3 scope: voxel chunks / bodies / props with per-voxel AO, terrain with
// LOD tiles, far LOD buildings, simple sky and sea, debris cubes, particles,
// HDR + ACES tonemap, FXAA, resolution scale, UI. The Phase 4 effects
// (FFT ocean, volumetric clouds, GTAO, TAA, CSM, bloom, motion blur) plug into
// this frame graph later.
#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <initializer_list>
#include <climits>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "assets/TexturePak.h"
#include "core/Settings.h"
#include "game/FrameData.h"
#include "game/Interiors.h"
#include "game/Simulation.h"
#include "ui/Ui.h"
#include "platform/MenuVideo.h"
#include "raydream/RayDreamApi.h"

namespace ag {

template <class T> struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    Com(Com&& o) noexcept : p(o.p) { o.p = nullptr; }
    Com& operator=(Com&& o) noexcept { if (this != &o) { reset(); p = o.p; o.p = nullptr; } return *this; }
    ~Com() { reset(); }
    void reset() { if (p) { p->Release(); p = nullptr; } }
    T** put() { reset(); return &p; }
    T* const* GetAddressOf() const { return &p; }
    T* get() const { return p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

// First-fit range allocator over a GPU buffer (elements, not bytes).
class RangeAlloc {
public:
    void init(uint32_t capacity) { cap_ = capacity; free_.clear(); free_.push_back({0, capacity}); used_ = 0; }
    bool alloc(uint32_t n, uint32_t& off);
    void release(uint32_t off, uint32_t n);
    void grow(uint32_t newCap);
    uint32_t capacity() const { return cap_; }
    uint32_t used() const { return used_; }
private:
    struct R { uint32_t off, n; };
    std::vector<R> free_;
    uint32_t cap_ = 0, used_ = 0;
};

struct FrameCB;

class Renderer {
public:
    bool init(HWND hwnd, int width, int height, Settings& settings, std::string& err, bool wantRayDream = false, bool devMode = false);
    void shutdown();
    void resize(int width, int height);
    void setWorld(Simulation* sim, Props* props, Interiors* interiors = nullptr);
    void render(const FrameData& f, const Ui& ui, Simulation* sim);
    void present();
    std::string stats() const;
    float cpuMs() const { return (float)lastFrameTime_; }
    int drawCalls() const { return drawCalls_; }
    bool warp() const { return warp_; }
    bool rayDreamActive() const { return rdCtx_ != nullptr; }
    const std::string& adapterName() const { return adapter_; }
    // Optional effects whose shaders failed to compile on this PC (empty when everything is fine).
    // The game keeps running with those effects switched off; details are in archgame.log.
    const std::vector<std::string>& disabledEffects() const { return fxDisabled_; }
    // Phase 12: Material texture telemetry
    std::string textureTierName() const;
    double textureGpuMB() const { return activeTexGpuMB_; }
    bool texturePakFallback() const { return texPakFallback_; }
    bool texturePakLoaded() const { return texPak_.isOpen(); }

private:
    struct Shader {
        Com<ID3D11VertexShader> vs;
        Com<ID3D11PixelShader> ps;
        Com<ID3D11InputLayout> il;
    };
    struct MeshGpu {
        uint32_t vOff = 0, vCount = 0, iOff = 0, iCount = 0, opaque = 0;
        Vec3 bmin{0, 0, 0}, bmax{0, 0, 0};
        bool hasBounds = false;
    };
    struct BodyGpu {
        Com<ID3D11Buffer> vb, ib;
        uint32_t iCount = 0, opaque = 0;
    };
    struct VoxDraw { uint32_t slot, count; const MeshGpu* g; Vec3 centre; float dist; };
    struct BodyDraw { uint32_t slot; const BodyGpu* g; Vec3 centre; float dist; float radius; };
    struct TileGpu {
        Com<ID3D11Buffer> vb, ib;
        uint32_t iCount = 0, version = 0;
        int step = 0;
        float x0 = 0, z0 = 0;
    };
    bool createTargets(std::string& err);
    bool precompileShaders(std::string& err);
    bool compile(const char* src, const char* entry, const char* profile, std::vector<uint8_t>& out, std::string& err);
    // Optional-effect availability (false = its shader failed to compile; the effect is skipped)
    struct FxAvail {
        bool shadows = true, skyLut = true, clouds = true, ocean = true, ao = true, taa = true, motionBlur = true,
             bloom = true, exposure = true, fxaa = true, nearTerrain = true, clusters = true, weather = true, volSmoke = true;
    };
    void optionalFx(bool ok, bool& flag, const char* effect, const char* fallback, std::string& err);
    void refreshVideo();                    // vid_ = user settings clamped by fx_
    void dispatch2D(UINT w, UINT h);        // bind DispatchCB (b5) with the output size and dispatch 8x8 groups
    bool makeShader(Shader& s, const char* src, const char* vsEntry, const char* psEntry, const D3D11_INPUT_ELEMENT_DESC* il,
                    int ilCount, std::string& err);
    bool makePixel(Com<ID3D11PixelShader>& ps, const char* src, const char* entry, std::string& err);
    Com<ID3D11Buffer> makeBuffer(UINT bytes, UINT bind, D3D11_USAGE usage, const void* data, UINT cpu = 0);
    void dynamicUpload(Com<ID3D11Buffer>& buf, UINT& capBytes, UINT bind, const void* data, UINT bytes);
    bool poolUpload(const MeshData& m, MeshGpu& g);
    void poolFree(MeshGpu& g);
    void ensurePool(uint32_t verts, uint32_t idx);
    void syncChunks(Simulation* sim);
    void syncBodies(Simulation* sim);
    void syncFurniture();
    void syncTerrain(Simulation* sim, const Vec3& cam);
    void updateLodVisibility(Simulation* sim);
    void buildFarTerrain(Simulation* sim);
    void buildLod(Simulation* sim);
    void buildWater(int quality);
    void fillFrameExtra(FrameCB& cb, const FrameData& f, Simulation* sim);
    void updateFrameCB(const FrameData& f, Simulation* sim);
    // ---- Phase 4
    bool initPhase4(std::string& err);
    bool makeCompute(Com<ID3D11ComputeShader>& cs, const char* src, std::string& err);
    void createPhase4Targets();
    void ensureShadowMaps();
    void ensureOcean();
    void setPass(float x, float y, float z, float w, float x2 = 0, float y2 = 0, float z2 = 0, float w2 = 0);
    void unbindAll();
    void fullscreen(ID3D11PixelShader* ps, ID3D11RenderTargetView* rtv, int w, int h, std::initializer_list<ID3D11ShaderResourceView*> srvs,
                    ID3D11BlendState* blend = nullptr);
    void resolveMsaa(ID3D11Texture2D* dstColor);
    void computeShadowCascades(const FrameData& f);
    void renderShadows(const FrameData& f, Simulation* sim);
    void updateSkyLut(const FrameData& f);
    void updateOcean(const FrameData& f);
    void renderClouds();
    void renderVolumeSmoke(const FrameData& f, bool resolvedTarget);   // 3D fluid smoke: ray-marched, composited over the scene
    void renderAo();
    void renderSsgi();
    // ---- Ray Dream (DX12 Ultimate Hardware DXR 1.1)
    void initRayDream(uint64_t adapterLuid);
    void shutdownRayDream();
    void ensureRayDreamTargets();
    void renderRayDream(const FrameData& f);
    void renderTaa();
    void renderMotionBlur();
    void renderBloom();
    void renderExposure(float dt);
    void buildCloudNoise();

    HWND hwnd_ = nullptr;
    bool compilingShaders_ = false;
    std::mutex precompiledMtx_;
    std::unordered_map<uint64_t, std::vector<uint8_t>> precompiled_;
    Settings* settings_ = nullptr;
    Com<ID3D11Device> dev_;
    Com<ID3D11DeviceContext> ctx_;
    Com<IDXGISwapChain> swap_;
    Com<ID3D11RenderTargetView> backRtv_;
    Com<ID3D11Texture2D> hdrTex_, ldrTex_, depthTex_;
    Com<ID3D11RenderTargetView> hdrRtv_, ldrRtv_;
    Com<ID3D11ShaderResourceView> hdrSrv_, ldrSrv_;
    Com<ID3D11DepthStencilView> dsv_;
    Com<ID3D11Texture2D> hdrMsaaTex_, depthMsaaTex_;
    Com<ID3D11RenderTargetView> hdrMsaaRtv_;
    Com<ID3D11DepthStencilView> depthMsaaDsv_;
    Com<ID3D11ShaderResourceView> depthMsaaSrv_;
    int msaaSamples_ = 1, wantMsaa_ = 1;
    int width_ = 0, height_ = 0, sceneW_ = 0, sceneH_ = 0, resScale_ = 0;
    bool warp_ = false;
    bool devMode_ = false;
    std::string adapter_;
    D3D_FEATURE_LEVEL level_ = D3D_FEATURE_LEVEL_11_0;
    void* compiler_ = nullptr;   // HMODULE d3dcompiler_47.dll
    void* compileFn_ = nullptr;

    Com<ID3D11RasterizerState> rsSolid_, rsNoCull_, rsWire_, rsSolidBias_, rsTerrainBias_, rsNearTerrainBias_;
    Com<ID3D11DepthStencilState> dsWrite_, dsRead_, dsOff_;
    Com<ID3D11BlendState> bsOpaque_, bsAlpha_, bsAdd_;
    Com<ID3D11SamplerState> sampPoint_, sampLinear_;

    Shader shVoxel_, shTerrain_, shSky_, shWater_, shWaterDyn_, shCube_, shParticle_, shSmoke_, shLod_, shUi_;
    Com<ID3D11VertexShader> vsFull_;
    Com<ID3D11PixelShader> psTonemap_, psFxaa_, psCopy_, psResolveDepth_;
    Com<ID3D11Texture2D> blueNoiseTex_, smokeTex_, smokeDepthTex_;
    Com<ID3D11ShaderResourceView> blueNoiseSrv_, smokeSrv_;
    Com<ID3D11RenderTargetView> smokeRtv_;
    Com<ID3D11DepthStencilView> smokeDsv_;
    Com<ID3D11PixelShader> psSmokeResolve_;
    Com<ID3D11Buffer> cbFrame_, cbPalette_, cbUi_;

    // voxel geometry pool (chunks + prop templates), 16-bit indices with base vertex
    Com<ID3D11Buffer> poolVB_, poolIB_;
    RangeAlloc vAlloc_, iAlloc_;
    std::unordered_map<uint64_t, MeshGpu> chunks_;
    std::unordered_map<uint64_t, Vec3> chunkOrigin_;
    std::vector<MeshGpu> propMeshes_;
    std::vector<uint32_t> propMeshVer_;
    const Props* propsRef_ = nullptr;
    std::vector<MeshGpu> furnMeshes_;
    uint32_t furnMeshGen_ = 0;
    std::unordered_map<uint32_t, BodyGpu> bodies_;
    Com<ID3D11Buffer> instVB_;
    UINT instCap_ = 0;
    std::vector<float> instData_;

    std::unordered_map<uint64_t, TileGpu> tiles_;
    TileGpu farTerrain_;
    Com<ID3D11Buffer> waterVB_, waterIB_;
    Com<ID3D11Buffer> dynWaterVB_, dynWaterIB_;
    UINT dynWaterVBCap_ = 0, dynWaterIBCap_ = 0;
    uint32_t waterIdx_ = 0;
    Com<ID3D11Buffer> lodVB_, lodIB_;
    UINT lodIBCap_ = 0;
    uint32_t lodIdx_ = 0;
    struct LodQuadRun { uint32_t firstVtx, countVtx; int rx, rz; };
    std::vector<LodQuadRun> lodRuns_;        // per region-clipped LOD box
    double lodNextUpdate_ = 0;
    size_t lodRegionHash_ = 0;
    Com<ID3D11Buffer> cubeVB_, cubeIB_, cubeInst_;
    UINT cubeInstCap_ = 0;
    Com<ID3D11Buffer> partInst_;
    UINT partInstCap_ = 0;
    Com<ID3D11Buffer> uiVB_;
    UINT uiCap_ = 0;
    Com<ID3D11Texture2D> fontTex_;
    Com<ID3D11ShaderResourceView> fontSrv_;
    Simulation* sim_ = nullptr;
    Props* props_ = nullptr;
    Interiors* interiors_ = nullptr;
    bool vsync_ = true;
    std::vector<VoxDraw> shadowChunkDraws_, shadowPropDraws_, camPropDraws_;
    std::vector<BodyDraw> shadowBodyDraws_, camBodyDraws_;
    // ---- Phase 4 resources
    Com<ID3D11VertexShader> vsShadowVoxel_, vsShadowTerrain_, vsShadowCube_, vsShadowLod_;
    Com<ID3D11InputLayout> ilShadowVoxel_, ilShadowTerrain_, ilShadowCube_, ilShadowLod_;
    Com<ID3D11ComputeShader> csVolSmoke_, csSkyLut_, csClouds_, csOceanSpec_, csOceanFft_, csOceanCombine_, csGtao_, csTaa_, csAdapt_;
    Com<ID3D11PixelShader> psLum_, psBloomPre_, psBloomDown_, psBloomUp_, psMotionBlur_, psAoApply_, psSsgi_, psSsgiDenoise_, psRayDreamComp_, psCloudComp_;
    Com<ID3D11Texture2D> ssgiTex_;
    Com<ID3D11RenderTargetView> ssgiRtv_;
    Com<ID3D11ShaderResourceView> ssgiSrv_;
    int ssgiW_ = 0, ssgiH_ = 0;
    Com<ID3D11Buffer> cbPass_, cbShadow_, cbDispatch_;
    FxAvail fx_;
    std::vector<std::string> fxDisabled_;
    VideoSettings vid_;   // effective video settings (what the renderer actually uses)
    Com<ID3D11RasterizerState> rsShadow_;
    Com<ID3D11DepthStencilState> dsShadow_;
    Com<ID3D11BlendState> bsMultiply_, bsCloud_;
    Com<ID3D11SamplerState> sampShadow_, sampLinearWrap_;
    // shadows
    Com<ID3D11Texture2D> shadowTex_;
    Com<ID3D11ShaderResourceView> shadowSrv_;
    Com<ID3D11DepthStencilView> shadowDsv_[4];
    int shadowSize_ = 0, shadowCascades_ = 0;
    Mat4 shadowVP_[4];
    float cascadeEnd_[4] = {0, 0, 0, 0};
    float shadowDist_ = 0;
    // sky
    Com<ID3D11Texture2D> skyLutTex_;
    Com<ID3D11ShaderResourceView> skyLutSrv_;
    Com<ID3D11UnorderedAccessView> skyLutUav_;
    bool skyLutValid_ = false;
    Com<ID3D11Texture3D> cloudNoiseTex_;
    Com<ID3D11ShaderResourceView> cloudNoiseSrv_;
    // volumetric fluid smoke: one pair of 3D textures per domain (the crop box of the simulation grid), one shared low-res target
    struct SmokeVolGpu {
        Com<ID3D11Texture3D> vol, heat;
        Com<ID3D11ShaderResourceView> volSrv, heatSrv;
        int nx = 0, ny = 0, nz = 0;
        uint32_t version = 0;
        float originKey[3] = {0, 0, 0};
        int cropKey[6] = {0, 0, 0, 0, 0, 0};
    };
    SmokeVolGpu smokeVol_[3];
    Com<ID3D11Buffer> cbSmoke_;
    Com<ID3D11Texture2D> smokeOutTex_;
    Com<ID3D11ShaderResourceView> smokeOutSrv_;
    Com<ID3D11UnorderedAccessView> smokeOutUav_;
    int smokeOutW_ = 0, smokeOutH_ = 0;
    Com<ID3D11Texture2D> cloudTex_;
    Com<ID3D11ShaderResourceView> cloudSrv_;
    Com<ID3D11UnorderedAccessView> cloudUav_;
    int cloudW_ = 0, cloudH_ = 0;
    // scene copies
    Com<ID3D11Texture2D> depthCopyTex_, colorCopyTex_, tempTex_;
    Com<ID3D11ShaderResourceView> depthCopySrv_, colorCopySrv_, tempSrv_, depthSrvDummy_;
    Com<ID3D11RenderTargetView> tempRtv_, depthCopyRtv_;
    // ocean
    static constexpr int kOceanCascades = 3;
    int oceanN_ = 0, oceanCascades_ = 0;
    float oceanL_[kOceanCascades] = {0, 0, 0};
    Com<ID3D11Texture2D> oceanH0_[kOceanCascades], oceanSpec_[4], oceanPing_[4], oceanDisp_, oceanDeriv_, oceanFoam_;
    Com<ID3D11ShaderResourceView> oceanH0Srv_[kOceanCascades], oceanSpecSrv_[4], oceanPingSrv_[4], oceanDispSrv_, oceanDerivSrv_;
    Com<ID3D11UnorderedAccessView> oceanSpecUav_[4], oceanPingUav_[4], oceanDispUav_, oceanDerivUav_, oceanFoamUav_;
    int waterMeshQ_ = -1;
    float waterS0_ = 0.4f, waterM_ = 24;
    int waterLevels_ = 13;
    // terrain height / surface textures (shared by water, near terrain, sand, scatter)
    Com<ID3D11Texture2D> terrHTex_, terrSTex_;
    Com<ID3D11ShaderResourceView> terrHSrv_, terrSSrv_;
    int terrN_ = 0;
    uint32_t terrLogPos_ = 0;
    void ensureTerrainTextures(Simulation* sim);
    // ---- Phase 5 (Renderer5.cpp)
    bool initPhase5(std::string& err);
    void updateSand(const FrameData& f);
    void buildNearMesh(int q);
    bool nearTerrainActive() const;
    void drawNearTerrain();
    void updateClusters(const FrameData& f);
    void syncMeshes(const FrameData& f);
    void buildMeshInstances(const FrameData& f);
    void bindMeshBuffers(ID3D11InputLayout* il);
    void drawMeshes(bool translucent);
    void drawMeshShadows();
    void bindPhase5Resources();
    Com<ID3D11Texture2D> sandFineTex_, sandCoarseTex_;
    Com<ID3D11ShaderResourceView> sandFineSrv_, sandCoarseSrv_;
    struct SandSlot { int tx = INT_MIN, tz = INT_MIN; uint32_t ver = 0xFFFFFFFFu; };
    std::vector<SandSlot> sandSlots_, sandSlots2_;
    std::vector<int16_t> sandZero_;
    int sandQ_ = -1, sandW_ = 4, sandW2_ = 16, sandT0x_ = 0, sandT0z_ = 0, sandT2x_ = 0, sandT2z_ = 0;
    bool sandValid_ = false;
    float expMin_ = 0.35f, expMax_ = 6.0f, expKey_ = 0.22f;
    Com<ID3D11VertexShader> vsNear_;
    Com<ID3D11InputLayout> ilNear_;
    Com<ID3D11Buffer> nearVB_, nearIB_;
    uint32_t nearIdx_ = 0;
    int nearQ_ = -1, nearLevels_ = 5;
    float nearS0_ = 0.0625f, nearM_ = 24, nearR_ = 0;
    Com<ID3D11ComputeShader> csCluster_;
    Com<ID3D11Buffer> clusterCB_, lightBuf_, clusterIdxBuf_, clusterCntBuf_;
    Com<ID3D11ShaderResourceView> lightSrv_, clusterIdxSrv_, clusterCntSrv_;
    Com<ID3D11UnorderedAccessView> clusterIdxUav_, clusterCntUav_;
    UINT lightCap_ = 0, clusterCap_ = 0;
    int clTilesX_ = 1, clTilesY_ = 1, clSlices_ = 16, clTile_ = 64, clMaxPer_ = 24, clLights_ = 0;
    float clNear_ = 0.5f, clFar_ = 150;
    bool clusterOn_ = false;
    Shader shMesh_;
    Com<ID3D11VertexShader> vsShadowMesh_;
    Com<ID3D11InputLayout> ilShadowMesh_;
    Com<ID3D11Buffer> meshVB_, meshIB_, meshInst_;
    UINT meshInstCap_ = 0;
    uint32_t meshBankVer_ = 0;
    const void* meshBankPtr_ = nullptr;
    struct MeshRange { uint32_t vOff, iOff, iCount; };
    std::vector<MeshRange> meshRanges_;
    struct MeshBatch { int mesh; uint32_t first, count; bool translucent; };
    std::vector<MeshBatch> meshBatches_;
    std::vector<float> meshInstData_;
    // AO
    Com<ID3D11Texture2D> aoTex_;
    Com<ID3D11ShaderResourceView> aoSrv_;
    Com<ID3D11UnorderedAccessView> aoUav_;
    int aoW_ = 0, aoH_ = 0, aoLevel_ = -1;
    // TAA
    Com<ID3D11Texture2D> taaHist_, taaOut_;
    Com<ID3D11ShaderResourceView> taaHistSrv_;
    Com<ID3D11UnorderedAccessView> taaOutUav_;
    bool taaValid_ = false;
    int frameIndex_ = 0;
    Mat4 prevViewProj_;
    // bloom
    static constexpr int kBloomLevels = 5;
    Com<ID3D11Texture2D> bloomTex_[kBloomLevels];
    Com<ID3D11RenderTargetView> bloomRtv_[kBloomLevels];
    Com<ID3D11ShaderResourceView> bloomSrv_[kBloomLevels];
    int bloomW_[kBloomLevels] = {}, bloomH_[kBloomLevels] = {};
    // exposure
    Com<ID3D11Texture2D> lumTex_, expTex_;
    Com<ID3D11RenderTargetView> lumRtv_;
    Com<ID3D11ShaderResourceView> lumSrv_, expSrv_;
    Com<ID3D11UnorderedAccessView> expUav_;
    bool exposureReset_ = true;
    // sand tracks
    double lastRenderTime_ = 0;
    // ---- weather (Renderer6.cpp)
    bool initWeather(std::string& err);
    void updateWeatherCB(const FrameData& f);
    bool weatherActive(const FrameData& f) const;
    void renderRainOcclusion(const FrameData& f);
    void bindWeatherResources(bool prevScene);
    void drawBolts(const FrameData& f);
    void drawRain(const FrameData& f);
    void drawLensDrops(const FrameData& f);
    void drawRainbow(const FrameData& f);
    Com<ID3D11Buffer> cbWeather_, boltInst_;
    UINT boltInstCap_ = 0;
    Shader shRain_, shSplash_, shBolt_;
    Com<ID3D11PixelShader> psLens_;
    Com<ID3D11PixelShader> psRainbow_;
    Com<ID3D11Texture2D> rainOccTex_;
    Com<ID3D11DepthStencilView> rainOccDsv_;
    Com<ID3D11ShaderResourceView> rainOccSrv_;
    int rainOccN_ = 0;
    float rainOccSize_ = 0, rainOccTop_ = 0, rainOccRange_ = 0, rainOccCamY_ = 0;
    Vec3 rainOccCentre_;
    double rainOccTime_ = -1;
    bool rainOccValid_ = false;
    Mat4 wetPrevVP_, lastSceneVP_;
    bool wetPrevValid_ = false, lastSceneValid_ = false;
    // screenshots (F12)
    std::string screenshotPath_;
    void saveScreenshot();
    // ---- Phase 12: Material detail textures & official SINK logo (Renderer7.cpp)
    bool initMaterialTextures(std::string& err);
    void syncMaterialTextures();
    void bindMaterialTextures();
    void drawUiLogos(const Ui& ui);
    TexturePak texPak_;
    bool texPakFallback_ = false;
    int activeTexTier_ = -1, activeTexSize_ = 0;
    bool activeTexDetail_ = false, activeTexHasNormals_ = false;
    double activeTexGpuMB_ = 0.0;
    Com<ID3D11Buffer> cbMatTex_;
    Com<ID3D11SamplerState> sampMatPoint_, sampMatSmooth_;
    Com<ID3D11Texture2D> matAlbedoTex_, matNormalTex_, detailAlbedoTex_, detailNormalTex_, detailMottleTex_;
    Com<ID3D11ShaderResourceView> matAlbedoSrv_, matNormalSrv_, detailAlbedoSrv_, detailNormalSrv_, detailMottleSrv_;
    void initSand4kPack();
    Com<ID3D11Texture2D> sand4kAlbedoTex_, sand4kPbrTex_;
    Com<ID3D11ShaderResourceView> sand4kAlbedoSrv_, sand4kPbrSrv_;
    bool sand4kLoaded_ = false;
    uint32_t sand4kWidth_ = 0, sand4kMips_ = 0;
    float sand4kMean_[3][4]{};
    Com<ID3D11PixelShader> psUiLogo_;
    Com<ID3D11Texture2D> sinkLogoTex_;
    Com<ID3D11ShaderResourceView> sinkLogoSrv_;
    Com<ID3D11Texture2D> oobeTex_[6];
    Com<ID3D11ShaderResourceView> oobeSrv_[6];
    // ---- Phase 13: Multi-PAK CC0 VFX Flipbooks (data/effects/{fire,smoke,dust,water}/*.pak)
    void initVfxPacks();
    void bindVfxTextures();
    Com<ID3D11Texture2D> vfxTex_[9];
    Com<ID3D11ShaderResourceView> vfxSrv_[9];
    float vfxMeta_[9][4]{};
    Com<ID3D11Buffer> cbVfx_;
public:
    void requestScreenshot(const std::string& path) { screenshotPath_ = path; }
    bool startShowcaseRecording(const std::string& path);
    void stopShowcaseRecording();
    bool isRecordingShowcase() const { return menuRecorder_.isActive(); }
private:
    MenuVideoPlayer menuVideo_;
    MenuVideoRecorder menuRecorder_;
    bool menuVideoTried_ = false;
private:
    // ---- Ray Dream (DX12 Ultimate Hardware DXR 1.1) dynamic module & DX11<->DX12 shared targets
    bool wantRayDream_ = false;
    HMODULE rdDll_ = nullptr;
    void* rdCtx_ = nullptr;
    RdDestroyFn rdDestroy_ = nullptr;
    RdBindSharedTexturesFn rdBindShared_ = nullptr;
    RdSetPaletteFn rdSetPalette_ = nullptr;
    RdUpdateChunkFn rdUpdateChunk_ = nullptr;
    float rdPaletteCache_[256][4]{};
    bool rdHasPalette_ = false;
    RdRemoveChunkFn rdRemoveChunk_ = nullptr;
    RdClearWorldFn rdClearWorld_ = nullptr;
    RdTraceFrameFn rdTraceFrame_ = nullptr;
    RdGetStatsFn rdGetStats_ = nullptr;
    Com<ID3D11Texture2D> rdDepthTex_, rdColorTex_, rdOutTex_;
    Com<ID3D11ShaderResourceView> rdOutSrv_;
    int rdW_ = 0, rdH_ = 0, rdFullW_ = 0, rdFullH_ = 0;
    // stats
    int drawCalls_ = 0, chunkDraws_ = 0;
    uint64_t tris_ = 0;
    double lastFrameTime_ = 0;
};

}  // namespace ag

#endif  // _WIN32
