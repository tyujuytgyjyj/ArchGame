// Phase 4 renderer passes: cascaded shadow maps, physically based sky LUT,
// volumetric clouds, FFT ocean, GTAO, TAA, motion blur, bloom, auto exposure,
// sand tracks. Every pass scales with its quality setting.
#ifdef _WIN32

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

#include "core/Log.h"
#include <dxgi1_2.h>
#include "render/Renderer.h"
#include "render/Shaders.h"
#include "render/Shaders4.h"

namespace ag {

static Com<ID3D11Texture2D> tex2D(ID3D11Device* dev, int w, int h, DXGI_FORMAT fmt, UINT bind, UINT mips = 1, UINT misc = 0,
                                  UINT array = 1) {
    Com<ID3D11Texture2D> t;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = (UINT)std::max(1, w);
    d.Height = (UINT)std::max(1, h);
    d.MipLevels = mips;
    d.ArraySize = array;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = bind;
    d.MiscFlags = misc;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, t.put()))) logf("renderer: texture %dx%d fmt %d failed", w, h, (int)fmt);
    return t;
}

bool Renderer::makeCompute(Com<ID3D11ComputeShader>& cs, const char* src, std::string& err) {
    std::vector<uint8_t> code;
    if (!compile(src, "CSMain", "cs_5_0", code, err)) return false;
    if (FAILED(dev_->CreateComputeShader(code.data(), code.size(), nullptr, cs.put()))) {
        err = "CreateComputeShader failed (CSMain)";
        return false;
    }
    return true;
}

// An optional effect whose shader does not compile is switched off; everything else keeps running.
void Renderer::optionalFx(bool ok, bool& flag, const char* effect, const char* fallback, std::string& err) {
    if (ok) return;
    if (flag) {
        flag = false;
        fxDisabled_.push_back(effect);
        logf("renderer: OPTIONAL EFFECT DISABLED: %s -> %s. Reason:\n%s", effect, fallback, err.c_str());
    }
    err.clear();
}

void Renderer::refreshVideo() {
    vid_ = settings_->video;
    if (devMode_) {
        vid_.shadowQuality = 0;
        vid_.waterQuality = 0;
        vid_.cloudQuality = 0;
        vid_.ambientOcclusion = 0;
        vid_.antiAliasing = 0;
        vid_.bloom = 0;
        vid_.motionBlur = 0;
        vid_.weatherQuality = 0;
        vid_.textureQuality = 0;
        vid_.teardownVfx = 0;
        vid_.lightQuality = 0;
        vid_.sandQuality = 0;
        vid_.rayTracing = 0;
    }
    if (!fx_.shadows) vid_.shadowQuality = 0;
    if (!fx_.clouds) vid_.cloudQuality = 0;            // flat cloud layer in the sky shader
    if (!fx_.ao) vid_.ambientOcclusion = 0;
    if (!fx_.taa && vid_.antiAliasing >= 2) vid_.antiAliasing = 1;   // TAA -> FXAA
    if (!fx_.fxaa && vid_.antiAliasing == 1) vid_.antiAliasing = 0;  // FXAA -> plain copy
    if (!fx_.motionBlur) vid_.motionBlur = 0;
    if (!fx_.bloom) vid_.bloom = 0;
    // ocean FFT / sky LUT / auto exposure are gated where they are used (water keeps its Gerstner waves,
    // the sky its gradient, the tonemapper its manual exposure)
}

void Renderer::dispatch2D(UINT w, UINT h) {
    UINT v[4] = {w, h, 0, 0};
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx_->Map(cbDispatch_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, v, sizeof(v));
        ctx_->Unmap(cbDispatch_.get(), 0);
    }
    ctx_->CSSetConstantBuffers(5, 1, cbDispatch_.GetAddressOf());
    ctx_->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
}

bool Renderer::initPhase4(std::string& err) {
    if (devMode_) {
        fx_.shadows = fx_.skyLut = fx_.clouds = fx_.ocean = fx_.ao = false;
        fx_.taa = fx_.motionBlur = fx_.bloom = fx_.exposure = false;
        // The volumetric smoke pass needs the compute shaders this mode skips: say so, so that the game keeps the classic billboard smoke
        // (without this the simulation ran, the billboards were suppressed and nothing at all was drawn).
        if (fx_.volSmoke) { fx_.volSmoke = false; fxDisabled_.push_back("Volumetric smoke"); }
        logf("renderer: Dev Test Mode - compute passes skipped, volumetric smoke off (classic billboard smoke)");
        cbDispatch_ = makeBuffer(16, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
        cbPass_ = makeBuffer(32, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
        cbSmoke_ = makeBuffer(64, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
        cbShadow_ = makeBuffer(64, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
        logf("renderer: Dev Test Mode - skipped heavy Phase4 shaders (shadows, clouds, AO, FFT ocean, bloom, TAA)");
        return true;
    }
    // Everything created here is an OPTIONAL effect: a shader that fails to compile disables only that effect.
    // shadow vertex shaders + their input layouts
    auto shadowVS = [&](Com<ID3D11VertexShader>& vs, Com<ID3D11InputLayout>& il, const char* entry, const D3D11_INPUT_ELEMENT_DESC* d,
                        int n) {
        std::vector<uint8_t> code;
        if (!compile(shaders::kShadow, entry, "vs_5_0", code, err)) return false;
        if (FAILED(dev_->CreateVertexShader(code.data(), code.size(), nullptr, vs.put()))) { err = std::string("CreateVertexShader failed for kShadow.hlsl : ") + entry; return false; }
        if (FAILED(dev_->CreateInputLayout(d, (UINT)n, code.data(), code.size(), il.put()))) { err = std::string("CreateInputLayout failed for kShadow.hlsl : ") + entry; return false; }
        return true;
    };
    const D3D11_INPUT_ELEMENT_DESC ilVoxel[] = {
        {"POS", 0, DXGI_FORMAT_R16G16B16A16_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"INST", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"INST", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"INST", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    const D3D11_INPUT_ELEMENT_DESC ilTerrain[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"EXTRA", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    const D3D11_INPUT_ELEMENT_DESC ilCube[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"IPOS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IROT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 12, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IHALF", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 28, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"ICOLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 40, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IFLAGS", 0, DXGI_FORMAT_R32_UINT, 1, 44, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    const D3D11_INPUT_ELEMENT_DESC ilLod[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R8G8B8A8_SNORM, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    {
        bool ok = shadowVS(vsShadowVoxel_, ilShadowVoxel_, "VSVoxel", ilVoxel, 4) &&
                  shadowVS(vsShadowTerrain_, ilShadowTerrain_, "VSTerrain", ilTerrain, 3) &&
                  shadowVS(vsShadowCube_, ilShadowCube_, "VSCube", ilCube, 7) && shadowVS(vsShadowLod_, ilShadowLod_, "VSLod", ilLod, 3);
        optionalFx(ok, fx_.shadows, "Shadows", "no sun shadows", err);
    }
    optionalFx(makeCompute(csSkyLut_, shaders::kSkyLut, err), fx_.skyLut, "Sky scattering LUT", "gradient sky", err);
    optionalFx(makeCompute(csClouds_, shaders::kClouds, err) && makePixel(psCloudComp_, shaders::kPost, "PSCloudComposite", err),
               fx_.clouds, "Volumetric clouds", "flat cloud layer", err);
    // (the composite pixel shader is shared with the clouds but must not depend on them: it is created here if the cloud block did not get that far)
    if (!psCloudComp_) { std::string e2; makePixel(psCloudComp_, shaders::kPost, "PSCloudComposite", e2); }
    optionalFx(makeCompute(csVolSmoke_, shaders::kVolSmoke, err) && psCloudComp_, fx_.volSmoke, "Volumetric smoke", "billboard smoke", err);
    optionalFx(makeCompute(csOceanSpec_, shaders::kOceanSpectrum, err) && makeCompute(csOceanFft_, shaders::kOceanFft, err) &&
                   makeCompute(csOceanCombine_, shaders::kOceanCombine, err),
               fx_.ocean, "FFT ocean", "Gerstner waves", err);
    optionalFx(makeCompute(csGtao_, shaders::kGtao, err) && makePixel(psAoApply_, shaders::kPost, "PSAoApply", err), fx_.ao,
               "Ambient occlusion (GTAO)", "AO off", err);
    if (fx_.ao) {
        makePixel(psSsgi_, shaders::kPost, "PSSsgi", err);
        makePixel(psSsgiDenoise_, shaders::kPost, "PSSsgiDenoise", err);
    makePixel(psRayDreamComp_, shaders::kPost, "PSRayDreamComposite", err);
    }
    optionalFx(makeCompute(csTaa_, shaders::kTaa, err), fx_.taa, "TAA", "FXAA", err);
    optionalFx(makePixel(psMotionBlur_, shaders::kPost, "PSMotionBlur", err), fx_.motionBlur, "Motion blur", "off", err);
    optionalFx(makePixel(psBloomPre_, shaders::kPost, "PSBloomPrefilter", err) && makePixel(psBloomDown_, shaders::kPost, "PSBloomDown", err) &&
                   makePixel(psBloomUp_, shaders::kPost, "PSBloomUp", err),
               fx_.bloom, "Bloom", "off", err);
    optionalFx(makePixel(psLum_, shaders::kPost, "PSLuminance", err) && makeCompute(csAdapt_, shaders::kAdapt, err), fx_.exposure,
               "Auto exposure", "fixed exposure", err);
    cbDispatch_ = makeBuffer(16, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
    cbPass_ = makeBuffer(32, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
    cbShadow_ = makeBuffer(64, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
    // states
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_FRONT;   // back faces into the shadow map: less acne on voxel faces
    rd.FrontCounterClockwise = TRUE;
    rd.DepthClipEnable = FALSE;       // pancake casters that lie before the light's near plane
    rd.DepthBias = 600;
    rd.SlopeScaledDepthBias = 1.5f;
    rd.DepthBiasClamp = 0.01f;
    dev_->CreateRasterizerState(&rd, rsShadow_.put());
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_LESS;
    dev_->CreateDepthStencilState(&dd, dsShadow_.put());
    D3D11_BLEND_DESC bd{};
    auto& rt = bd.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    rt.SrcBlend = D3D11_BLEND_ZERO;
    rt.DestBlend = D3D11_BLEND_SRC_COLOR;   // dest * src
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    dev_->CreateBlendState(&bd, bsMultiply_.put());
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_SRC_ALPHA;   // src.rgb + dest * src.a
    dev_->CreateBlendState(&bd, bsCloud_.put());
    D3D11_SAMPLER_DESC smp{};
    smp.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    smp.BorderColor[0] = smp.BorderColor[1] = smp.BorderColor[2] = smp.BorderColor[3] = 1.0f;
    smp.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    dev_->CreateSamplerState(&smp, sampShadow_.put());
    D3D11_SAMPLER_DESC sw{};
    sw.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sw.AddressU = sw.AddressV = sw.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sw.MaxLOD = D3D11_FLOAT32_MAX;
    sw.MaxAnisotropy = 1;
    dev_->CreateSamplerState(&sw, sampLinearWrap_.put());
    // sky LUT (with mips: the ambient light reads a blurred level)
    skyLutTex_ = tex2D(dev_.get(), 256, 128, DXGI_FORMAT_R16G16B16A16_FLOAT,
                       D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET, 0,
                       D3D11_RESOURCE_MISC_GENERATE_MIPS);
    dev_->CreateShaderResourceView(skyLutTex_.get(), nullptr, skyLutSrv_.put());
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    ud.Texture2D.MipSlice = 0;
    dev_->CreateUnorderedAccessView(skyLutTex_.get(), &ud, skyLutUav_.put());
    // exposure
    lumTex_ = tex2D(dev_.get(), 256, 256, DXGI_FORMAT_R16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0,
                    D3D11_RESOURCE_MISC_GENERATE_MIPS);
    dev_->CreateRenderTargetView(lumTex_.get(), nullptr, lumRtv_.put());
    dev_->CreateShaderResourceView(lumTex_.get(), nullptr, lumSrv_.put());
    expTex_ = tex2D(dev_.get(), 1, 1, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
    dev_->CreateShaderResourceView(expTex_.get(), nullptr, expSrv_.put());
    dev_->CreateUnorderedAccessView(expTex_.get(), nullptr, expUav_.put());
    buildCloudNoise();
    return true;
}

// ------------------------------------------------------------ cloud noise --
// Tileable 64^3 noise: R Perlin-Worley (cloud shape), G low Worley fbm,
// B high-frequency Worley (erosion detail).
static float worley(float x, float y, float z, int cells, uint32_t seed) {
    float fx = x * cells, fy = y * cells, fz = z * cells;
    int ix = (int)std::floor(fx), iy = (int)std::floor(fy), iz = (int)std::floor(fz);
    float best = 9.0f;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                int cx = ix + dx, cy = iy + dy, cz = iz + dz;
                int wx = ((cx % cells) + cells) % cells, wy = ((cy % cells) + cells) % cells, wz = ((cz % cells) + cells) % cells;
                uint32_t h = (uint32_t)(wx * 73856093) ^ (uint32_t)(wy * 19349663) ^ (uint32_t)(wz * 83492791) ^ seed;
                h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
                float px = cx + (h & 1023) / 1023.0f, py = cy + ((h >> 10) & 1023) / 1023.0f, pz = cz + ((h >> 20) & 1023) / 1023.0f;
                float d = (px - fx) * (px - fx) + (py - fy) * (py - fy) + (pz - fz) * (pz - fz);
                best = std::min(best, d);
            }
    return 1.0f - std::min(1.0f, std::sqrt(best));
}

static float valueNoise(float x, float y, float z, int period, uint32_t seed) {
    float fx = x * period, fy = y * period, fz = z * period;
    int ix = (int)std::floor(fx), iy = (int)std::floor(fy), iz = (int)std::floor(fz);
    float tx = fx - ix, ty = fy - iy, tz = fz - iz;
    auto h = [&](int a, int b, int c) {
        a = ((a % period) + period) % period; b = ((b % period) + period) % period; c = ((c % period) + period) % period;
        uint32_t k = (uint32_t)(a * 374761393) ^ (uint32_t)(b * 668265263) ^ (uint32_t)(c * 2147483647) ^ seed;
        k = (k ^ (k >> 13)) * 1274126177u;
        return (k & 0xFFFF) / 65535.0f;
    };
    auto s = [](float t) { return t * t * (3 - 2 * t); };
    float sx = s(tx), sy = s(ty), sz = s(tz);
    float a = h(ix, iy, iz) + (h(ix + 1, iy, iz) - h(ix, iy, iz)) * sx;
    float b = h(ix, iy + 1, iz) + (h(ix + 1, iy + 1, iz) - h(ix, iy + 1, iz)) * sx;
    float c = h(ix, iy, iz + 1) + (h(ix + 1, iy, iz + 1) - h(ix, iy, iz + 1)) * sx;
    float d = h(ix, iy + 1, iz + 1) + (h(ix + 1, iy + 1, iz + 1) - h(ix, iy + 1, iz + 1)) * sx;
    return (a + (b - a) * sy) + ((c + (d - c) * sy) - (a + (b - a) * sy)) * sz;
}

void Renderer::buildCloudNoise() {
    const int N = 64;
    std::vector<uint8_t> v((size_t)N * N * N * 4);
    for (int z = 0; z < N; ++z)
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x) {
                float px = (x + 0.5f) / N, py = (y + 0.5f) / N, pz = (z + 0.5f) / N;
                float perlin = valueNoise(px, py, pz, 4, 11) * 0.5f + valueNoise(px, py, pz, 8, 12) * 0.3f + valueNoise(px, py, pz, 16, 13) * 0.2f;
                float w1 = worley(px, py, pz, 4, 21) * 0.625f + worley(px, py, pz, 8, 22) * 0.25f + worley(px, py, pz, 16, 23) * 0.125f;
                float pw = std::clamp(perlin * 0.6f + w1 * 0.5f - 0.1f, 0.0f, 1.0f);
                float w2 = worley(px, py, pz, 6, 31) * 0.6f + worley(px, py, pz, 12, 32) * 0.4f;
                float w3 = worley(px, py, pz, 16, 41) * 0.6f + worley(px, py, pz, 32, 42) * 0.4f;
                size_t i = ((size_t)z * N * N + (size_t)y * N + x) * 4;
                v[i] = (uint8_t)(pw * 255);
                v[i + 1] = (uint8_t)(w2 * 255);
                v[i + 2] = (uint8_t)(w3 * 255);
                v[i + 3] = 255;
            }
    D3D11_TEXTURE3D_DESC d{};
    d.Width = d.Height = d.Depth = N;
    d.MipLevels = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{v.data(), N * 4, N * N * 4};
    dev_->CreateTexture3D(&d, &sd, cloudNoiseTex_.put());
    dev_->CreateShaderResourceView(cloudNoiseTex_.get(), nullptr, cloudNoiseSrv_.put());
}

// ---------------------------------------------------------------- targets --

void Renderer::createPhase4Targets() {
    // scene depth / colour copies (water refraction, clouds, AO, TAA, motion blur)
    depthCopyTex_ = tex2D(dev_.get(), sceneW_, sceneH_, DXGI_FORMAT_R32_TYPELESS, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R32_FLOAT;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    depthCopySrv_.reset();
    dev_->CreateShaderResourceView(depthCopyTex_.get(), &sd, depthCopySrv_.put());
    D3D11_RENDER_TARGET_VIEW_DESC drd{};
    drd.Format = DXGI_FORMAT_R32_FLOAT;
    drd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    depthCopyRtv_.reset();
    dev_->CreateRenderTargetView(depthCopyTex_.get(), &drd, depthCopyRtv_.put());
    colorCopyTex_ = tex2D(dev_.get(), sceneW_, sceneH_, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE);
    colorCopySrv_.reset();
    dev_->CreateShaderResourceView(colorCopyTex_.get(), nullptr, colorCopySrv_.put());
    tempTex_ = tex2D(dev_.get(), sceneW_, sceneH_, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
    tempSrv_.reset();
    tempRtv_.reset();
    dev_->CreateShaderResourceView(tempTex_.get(), nullptr, tempSrv_.put());
    dev_->CreateRenderTargetView(tempTex_.get(), nullptr, tempRtv_.put());
    // TAA
    taaHist_ = tex2D(dev_.get(), sceneW_, sceneH_, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE);
    taaHistSrv_.reset();
    dev_->CreateShaderResourceView(taaHist_.get(), nullptr, taaHistSrv_.put());
    taaOut_ = tex2D(dev_.get(), sceneW_, sceneH_, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_UNORDERED_ACCESS);
    taaOutUav_.reset();
    dev_->CreateUnorderedAccessView(taaOut_.get(), nullptr, taaOutUav_.put());
    taaValid_ = false;
    // bloom chain (half resolution down)
    int w = sceneW_, h = sceneH_;
    for (int i = 0; i < kBloomLevels; ++i) {
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
        bloomW_[i] = w;
        bloomH_[i] = h;
        bloomTex_[i] = tex2D(dev_.get(), w, h, DXGI_FORMAT_R11G11B10_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        bloomRtv_[i].reset();
        bloomSrv_[i].reset();
        dev_->CreateRenderTargetView(bloomTex_[i].get(), nullptr, bloomRtv_[i].put());
        dev_->CreateShaderResourceView(bloomTex_[i].get(), nullptr, bloomSrv_[i].put());
    }
    aoLevel_ = -1;   // recreated on demand
    cloudW_ = cloudH_ = 0;
    exposureReset_ = true;
}

void Renderer::ensureShadowMaps() {
    static const int sizes[5] = {0, 1024, 1536, 2048, 2048};
    static const int counts[5] = {0, 1, 2, 3, 4};
    int q = std::clamp(vid_.shadowQuality, 0, 4);
    if (sizes[q] == shadowSize_ && counts[q] == shadowCascades_) return;
    shadowSize_ = sizes[q];
    shadowCascades_ = counts[q];
    shadowTex_.reset();
    shadowSrv_.reset();
    for (auto& d : shadowDsv_) d.reset();
    if (!shadowCascades_) return;
    shadowTex_ = tex2D(dev_.get(), shadowSize_, shadowSize_, DXGI_FORMAT_R32_TYPELESS,
                       D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 1, 0, (UINT)shadowCascades_);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R32_FLOAT;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    sd.Texture2DArray.MipLevels = 1;
    sd.Texture2DArray.ArraySize = (UINT)shadowCascades_;
    dev_->CreateShaderResourceView(shadowTex_.get(), &sd, shadowSrv_.put());
    for (int i = 0; i < shadowCascades_; ++i) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = DXGI_FORMAT_D32_FLOAT;
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        dd.Texture2DArray.FirstArraySlice = (UINT)i;
        dd.Texture2DArray.ArraySize = 1;
        dev_->CreateDepthStencilView(shadowTex_.get(), &dd, shadowDsv_[i].put());
    }
    logf("renderer: shadows %d cascade(s) of %d^2", shadowCascades_, shadowSize_);
}

void Renderer::setPass(float x, float y, float z, float w, float x2, float y2, float z2, float w2) {
    float v[8] = {x, y, z, w, x2, y2, z2, w2};
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx_->Map(cbPass_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, v, sizeof(v));
        ctx_->Unmap(cbPass_.get(), 0);
    }
}

void Renderer::unbindAll() {
    ID3D11ShaderResourceView* nullSrv[16] = {};
    ID3D11UnorderedAccessView* nullUav[4] = {};
    ctx_->PSSetShaderResources(0, 16, nullSrv);
    ctx_->VSSetShaderResources(0, 16, nullSrv);
    ctx_->CSSetShaderResources(0, 16, nullSrv);
    ctx_->CSSetUnorderedAccessViews(0, 4, nullUav, nullptr);
}

void Renderer::fullscreen(ID3D11PixelShader* ps, ID3D11RenderTargetView* rtv, int w, int h,
                          std::initializer_list<ID3D11ShaderResourceView*> srvs, ID3D11BlendState* blend) {
    ID3D11ShaderResourceView* nullSrv[4] = {};
    ctx_->PSSetShaderResources(0, 4, nullSrv);
    ctx_->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{0, 0, (float)w, (float)h, 0, 1};
    ctx_->RSSetViewports(1, &vp);
    ctx_->OMSetBlendState(blend ? blend : bsOpaque_.get(), nullptr, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dsOff_.get(), 0);
    ctx_->RSSetState(rsNoCull_.get());
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vsFull_.get(), nullptr, 0);
    ctx_->PSSetShader(ps, nullptr, 0);
    UINT slot = 0;
    for (ID3D11ShaderResourceView* s : srvs) { ctx_->PSSetShaderResources(slot++, 1, &s); }
    ctx_->Draw(3, 0);
    ++drawCalls_;
    ctx_->PSSetShaderResources(0, 4, nullSrv);
}

// ---------------------------------------------------------------- shadows --

void Renderer::computeShadowCascades(const FrameData& f) {
    static const float dist[5] = {0, 60, 120, 250, 450};
    int q = std::clamp(vid_.shadowQuality, 0, 4);
    shadowDist_ = dist[q];
    if (!shadowCascades_) return;
    Vec3 L = normalize(f.light.sunDir);
    Vec3 fwd = normalize(f.camFwd);
    Vec3 right = normalize(cross(fwd, Vec3(0, 1, 0)));
    Vec3 up = normalize(cross(right, fwd));
    float th = std::tan(f.fovY * 0.5f), tw = th * f.aspect;
    float prev = 0.5f;
    for (int c = 0; c < shadowCascades_; ++c) {
        float t = (float)(c + 1) / shadowCascades_;
        float logS = 1.0f * std::pow(shadowDist_ / 1.0f, t), linS = shadowDist_ * t;
        float end = c + 1 == shadowCascades_ ? shadowDist_ : logS * 0.8f + linS * 0.2f;
        cascadeEnd_[c] = end;
        // bounding sphere of the frustum slice [prev, end]
        Vec3 pts[8];
        int k = 0;
        for (float d : {prev, end})
            for (int sy = -1; sy <= 1; sy += 2)
                for (int sx = -1; sx <= 1; sx += 2) pts[k++] = f.camPos + fwd * d + right * (sx * tw * d) + up * (sy * th * d);
        Vec3 centre;
        for (auto& p : pts) centre = centre + p;
        centre = centre / 8.0f;
        float r = 0;
        for (auto& p : pts) r = std::max(r, length(p - centre));
        r = std::ceil(r * 16.0f) / 16.0f;
        Vec3 lup = std::fabs(L.y) > 0.98f ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
        Mat4 rot = Mat4::lookAt(Vec3(), -L, lup);
        Vec3 cl = rot.point(centre);
        float texel = 2.0f * r / shadowSize_;
        cl.x = std::floor(cl.x / texel) * texel;
        cl.y = std::floor(cl.y / texel) * texel;
        float back = r + 400.0f;
        Mat4 view = Mat4::translation(Vec3(-cl.x, -cl.y, -(cl.z + back))) * rot;
        Mat4 proj = Mat4::ortho(-r, r, -r, r, 0.1f, back + r + 50.0f);
        shadowVP_[c] = proj * view;
        prev = end;
    }
}

void Renderer::renderShadows(const FrameData& f, Simulation* sim) {
    if (!shadowCascades_ || !shadowTex_) return;
    if (f.light.sunDir.y < 0.02f) return;   // light below the horizon: no direct light anyway
    ID3D11ShaderResourceView* nullSrv[16] = {};
    ctx_->PSSetShaderResources(0, 16, nullSrv);
    D3D11_VIEWPORT vp{0, 0, (float)shadowSize_, (float)shadowSize_, 0, 1};
    ctx_->RSSetViewports(1, &vp);
    ctx_->RSSetState(rsShadow_.get());
    ctx_->OMSetDepthStencilState(dsShadow_.get(), 0);
    ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
    ctx_->PSSetShader(nullptr, nullptr, 0);
    ctx_->VSSetConstantBuffers(4, 1, cbShadow_.GetAddressOf());
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const float tileM = kTerrainTileCells * sim->data().terrain.spacing;
    for (int c = 0; c < shadowCascades_; ++c) {
        ctx_->OMSetRenderTargets(0, nullptr, shadowDsv_[c].get());
        ctx_->ClearDepthStencilView(shadowDsv_[c].get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx_->Map(cbShadow_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            std::memcpy(m.pData, shadowVP_[c].m, 64);
            ctx_->Unmap(cbShadow_.get(), 0);
        }
        Frustum fr;
        fr.extract(shadowVP_[c]);
        float reach = cascadeEnd_[c] + 40.0f;
        // voxel chunks, props (instanced) and bodies
        ctx_->IASetInputLayout(ilShadowVoxel_.get());
        ctx_->VSSetShader(vsShadowVoxel_.get(), nullptr, 0);
        UINT strides[2] = {8, 48}, offs[2] = {0, 0};
        ID3D11Buffer* vbs[2] = {poolVB_.get(), instVB_.get()};
        ctx_->IASetVertexBuffers(0, 2, vbs, strides, offs);
        ctx_->IASetIndexBuffer(poolIB_.get(), DXGI_FORMAT_R32_UINT, 0);
        for (const auto& d : shadowChunkDraws_) {
            float distCam = length(d.centre - f.camPos);
            if (distCam > reach + 8.0f) continue;
            if (c >= 2 && distCam > 110.0f && d.g->opaque < 120) continue;
            if (!fr.box(d.centre - Vec3(4.0f), d.centre + Vec3(4.0f))) continue;
            ctx_->DrawIndexedInstanced(d.g->opaque, 1, d.g->iOff, (INT)d.g->vOff, d.slot);
            ++drawCalls_;
        }
        for (const auto& d : shadowPropDraws_) {
            if (!d.g->opaque) continue;
            ctx_->DrawIndexedInstanced(d.g->opaque, d.count, d.g->iOff, (INT)d.g->vOff, d.slot);
            ++drawCalls_;
        }
        for (const auto& d : shadowBodyDraws_) {
            if (!d.g->opaque || length(d.centre - f.camPos) > reach + 60.0f) continue;
            ID3D11Buffer* bv[2] = {d.g->vb.get(), instVB_.get()};
            ctx_->IASetVertexBuffers(0, 2, bv, strides, offs);
            ctx_->IASetIndexBuffer(d.g->ib.get(), DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexedInstanced(d.g->opaque, 1, 0, 0, d.slot);
            ++drawCalls_;
        }
        // debris and other cubes
        if (!f.cubes.empty() && cubeInst_) {
            ctx_->IASetInputLayout(ilShadowCube_.get());
            ctx_->VSSetShader(vsShadowCube_.get(), nullptr, 0);
            UINT cs[2] = {24, 48};
            ID3D11Buffer* cv[2] = {cubeVB_.get(), cubeInst_.get()};
            ctx_->IASetVertexBuffers(0, 2, cv, cs, offs);
            ctx_->IASetIndexBuffer(cubeIB_.get(), DXGI_FORMAT_R16_UINT, 0);
            ctx_->DrawIndexedInstanced(36, (UINT)f.cubes.size(), 0, 0, 0);
            ++drawCalls_;
        }
        // smooth meshes (aircraft, beach objects)
        if (c < 2) drawMeshShadows();
        // terrain (hills cast shadows too)
        ctx_->IASetInputLayout(ilShadowTerrain_.get());
        ctx_->VSSetShader(vsShadowTerrain_.get(), nullptr, 0);
        UINT tstride = sizeof(TerrainVertex), zero = 0;
        for (auto& kv : tiles_) {
            const TileGpu& t = kv.second;
            if (!fr.box(Vec3(t.x0, -80, t.z0), Vec3(t.x0 + tileM, 600, t.z0 + tileM))) continue;
            ID3D11Buffer* vb = t.vb.get();
            ctx_->IASetVertexBuffers(0, 1, &vb, &tstride, &zero);
            ctx_->IASetIndexBuffer(t.ib.get(), DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexed(t.iCount, 0, 0);
            ++drawCalls_;
        }
        // far LOD buildings in the outer cascade
        if (lodIdx_ && c == shadowCascades_ - 1) {
            ctx_->IASetInputLayout(ilShadowLod_.get());
            ctx_->VSSetShader(vsShadowLod_.get(), nullptr, 0);
            UINT ls = 20;
            ID3D11Buffer* vb = lodVB_.get();
            ctx_->IASetVertexBuffers(0, 1, &vb, &ls, &zero);
            ctx_->IASetIndexBuffer(lodIB_.get(), DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexed(lodIdx_, 0, 0);
            ++drawCalls_;
        }
    }
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
}

// -------------------------------------------------------------------- sky --

void Renderer::updateSkyLut(const FrameData& f) {
    // Low updates the LUT every 4th frame (the sun moves slowly)
    int every = vid_.cloudQuality == 0 && vid_.waterQuality == 0 ? 4 : 1;
    if (!fx_.skyLut) return;   // shader unavailable: skyLutValid_ stays false -> gradient sky
    if (skyLutValid_ && (frameIndex_ % every) != 0) return;
    unbindAll();
    Vec3 s = f.light.trueSunDir;
    setPass(vid_.cloudQuality >= 2 ? 24.0f : 14.0f, 0, 0, 0, s.x, s.y, s.z, 0);
    ctx_->CSSetShader(csSkyLut_.get(), nullptr, 0);
    ID3D11Buffer* cbs[4] = {cbFrame_.get(), cbPalette_.get(), cbUi_.get(), cbPass_.get()};
    ctx_->CSSetConstantBuffers(0, 4, cbs);
    ctx_->CSSetUnorderedAccessViews(0, 1, skyLutUav_.GetAddressOf(), nullptr);
    dispatch2D(256, 128);
    unbindAll();
    ctx_->GenerateMips(skyLutSrv_.get());
    skyLutValid_ = true;
}

void Renderer::renderClouds() {
    int q = std::clamp(vid_.cloudQuality, 0, 3);
    if (q == 0) return;
    int div = q == 1 ? 4 : 2;
    int w = std::max(1, sceneW_ / div), h = std::max(1, sceneH_ / div);
    if (w != cloudW_ || h != cloudH_) {
        cloudTex_ = tex2D(dev_.get(), w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        cloudSrv_.reset();
        cloudUav_.reset();
        dev_->CreateShaderResourceView(cloudTex_.get(), nullptr, cloudSrv_.put());
        dev_->CreateUnorderedAccessView(cloudTex_.get(), nullptr, cloudUav_.put());
        cloudW_ = w;
        cloudH_ = h;
    }
    static const float steps[4] = {0, 32, 48, 64}, lsteps[4] = {0, 3, 4, 6};
    unbindAll();
    setPass(steps[q], lsteps[q], 0, 0);
    ID3D11Buffer* cbs[4] = {cbFrame_.get(), cbPalette_.get(), cbUi_.get(), cbPass_.get()};
    ctx_->CSSetConstantBuffers(0, 4, cbs);
    ctx_->CSSetShader(csClouds_.get(), nullptr, 0);
    ID3D11SamplerState* samps[5] = {sampPoint_.get(), sampLinear_.get(), sampShadow_.get(), sampLinearWrap_.get(), sampLinear_.get()};
    ctx_->CSSetSamplers(0, 5, samps);
    ID3D11ShaderResourceView* d = depthCopySrv_.get();
    ctx_->CSSetShaderResources(3, 1, &d);
    ID3D11ShaderResourceView* common[4] = {shadowSrv_.get(), skyLutSrv_.get(), sandFineSrv_.get(), cloudNoiseSrv_.get()};
    ctx_->CSSetShaderResources(8, 4, common);
    ctx_->CSSetUnorderedAccessViews(0, 1, cloudUav_.GetAddressOf(), nullptr);
    dispatch2D((UINT)w, (UINT)h);
    unbindAll();
    fullscreen(psCloudComp_.get(), msaaSamples_ > 1 ? hdrMsaaRtv_.get() : hdrRtv_.get(), sceneW_, sceneH_, {cloudSrv_.get()}, bsCloud_.get());
}

// Volumetric fluid smoke. The simulation (fx/VolumeSmoke) keeps up to three domains; each exports the box that holds smoke as two
// 3D textures. Every domain is ray-marched into a reduced-resolution target (quarter / half resolution for Low / Medium+High, stopped
// at the opaque scene depth) and composited over the HDR scene with the cloud blend.
void Renderer::renderVolumeSmoke(const FrameData& f, bool resolvedTarget) {
    if (!fx_.volSmoke || !f.volumeSmoke || !csVolSmoke_ || !cbSmoke_ || !psCloudComp_) return;
    const VolumeSmoke& vs = *f.volumeSmoke;
    const int n = std::min(vs.domainCount(), 3);
    if (n <= 0) return;
    const int q = std::clamp((int)vs.quality(), 0, 2);
    const int div = q == 0 ? 4 : 2;
    const int w = std::max(1, sceneW_ / div), h = std::max(1, sceneH_ / div);
    if (w != smokeOutW_ || h != smokeOutH_ || !smokeOutTex_) {
        smokeOutTex_ = tex2D(dev_.get(), w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        smokeOutSrv_.reset();
        smokeOutUav_.reset();
        if (!smokeOutTex_) return;
        dev_->CreateShaderResourceView(smokeOutTex_.get(), nullptr, smokeOutSrv_.put());
        dev_->CreateUnorderedAccessView(smokeOutTex_.get(), nullptr, smokeOutUav_.put());
        smokeOutW_ = w;
        smokeOutH_ = h;
    }
    static const float marchSteps[3] = {24, 40, 64}, lightSteps[3] = {2, 3, 4}, noiseFreq[3] = {0.45f, 0.65f, 0.9f}, noiseAmp[3] = {0.20f, 0.35f, 0.5f};
    static std::vector<uint8_t> rgba, heat8;
    for (int i = 0; i < n; ++i) {
        VolumeSmoke::DomainView v;
        if (!vs.domainView(i, v) || v.cropDims[0] <= 0 || v.cropDims[1] <= 0 || v.cropDims[2] <= 0) continue;
        SmokeVolGpu& g = smokeVol_[i];
        // textures: (re)created when the crop box outgrows them, filled whenever the simulation changed
        const bool grow = !g.vol || g.nx < v.cropDims[0] || g.ny < v.cropDims[1] || g.nz < v.cropDims[2];
        if (grow) {
            g.nx = std::max(v.cropDims[0], g.nx);
            g.ny = std::max(v.cropDims[1], g.ny);
            g.nz = std::max(v.cropDims[2], g.nz);
            g.nx = std::min(std::max(g.nx + 8, 16), std::max(v.nx, 16));
            g.ny = std::min(std::max(g.ny + 8, 16), std::max(v.ny, 16));
            g.nz = std::min(std::max(g.nz + 8, 16), std::max(v.nz, 16));
            g.nx = std::max(g.nx, v.cropDims[0]); g.ny = std::max(g.ny, v.cropDims[1]); g.nz = std::max(g.nz, v.cropDims[2]);
            g.vol.reset(); g.heat.reset(); g.volSrv.reset(); g.heatSrv.reset();
            D3D11_TEXTURE3D_DESC td{};
            td.Width = (UINT)g.nx; td.Height = (UINT)g.ny; td.Depth = (UINT)g.nz; td.MipLevels = 1;
            td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            if (FAILED(dev_->CreateTexture3D(&td, nullptr, g.vol.put()))) { g.vol.reset(); continue; }
            td.Format = DXGI_FORMAT_R8G8_UNORM;   // temperature, dust tint
            if (FAILED(dev_->CreateTexture3D(&td, nullptr, g.heat.put()))) { g.vol.reset(); g.heat.reset(); continue; }
            dev_->CreateShaderResourceView(g.vol.get(), nullptr, g.volSrv.put());
            dev_->CreateShaderResourceView(g.heat.get(), nullptr, g.heatSrv.put());
            g.version = 0;
        }
        if (!g.vol || !g.volSrv || !g.heatSrv) continue;
        const bool moved = std::memcmp(g.cropKey, v.cropMin, sizeof(int) * 3) != 0 || std::memcmp(g.cropKey + 3, v.cropDims, sizeof(int) * 3) != 0 ||
                           g.originKey[0] != v.origin.x || g.originKey[1] != v.origin.y || g.originKey[2] != v.origin.z;
        if (grow || moved || g.version != v.version) {
            vs.packVolume(i, rgba, heat8);
            if (rgba.empty()) continue;
            D3D11_BOX box{0, 0, 0, (UINT)v.cropDims[0], (UINT)v.cropDims[1], (UINT)v.cropDims[2]};
            ctx_->UpdateSubresource(g.vol.get(), 0, &box, rgba.data(), (UINT)v.cropDims[0] * 4, (UINT)(v.cropDims[0] * v.cropDims[1] * 4));
            ctx_->UpdateSubresource(g.heat.get(), 0, &box, heat8.data(), (UINT)v.cropDims[0] * 2, (UINT)(v.cropDims[0] * v.cropDims[1] * 2));
            g.version = v.version;
            std::memcpy(g.cropKey, v.cropMin, sizeof(int) * 3);
            std::memcpy(g.cropKey + 3, v.cropDims, sizeof(int) * 3);
            g.originKey[0] = v.origin.x; g.originKey[1] = v.origin.y; g.originKey[2] = v.origin.z;
        }
        // constants
        const float cb[16] = {
            v.origin.x + v.cropMin[0] * v.cellM, v.origin.y + v.cropMin[1] * v.cellM, v.origin.z + v.cropMin[2] * v.cellM, v.cellM,
            (float)v.cropDims[0], (float)v.cropDims[1], (float)v.cropDims[2], marchSteps[q],
            (float)g.nx, (float)g.ny, (float)g.nz, lightSteps[q],
            noiseFreq[q], noiseAmp[q], VolumeSmoke::kDensityFull, (float)q};
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx_->Map(cbSmoke_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            std::memcpy(m.pData, cb, sizeof(cb));
            ctx_->Unmap(cbSmoke_.get(), 0);
        }
        unbindAll();
        ID3D11Buffer* cbs[4] = {cbFrame_.get(), cbPalette_.get(), cbUi_.get(), cbPass_.get()};
        ctx_->CSSetConstantBuffers(0, 4, cbs);
        ctx_->CSSetConstantBuffers(10, 1, cbSmoke_.GetAddressOf());
        ctx_->CSSetShader(csVolSmoke_.get(), nullptr, 0);
        ID3D11SamplerState* samps[5] = {sampPoint_.get(), sampLinear_.get(), sampShadow_.get(), sampLinearWrap_.get(), sampLinear_.get()};
        ctx_->CSSetSamplers(0, 5, samps);
        ID3D11ShaderResourceView* d = depthCopySrv_.get();
        ctx_->CSSetShaderResources(3, 1, &d);
        ID3D11ShaderResourceView* common[4] = {shadowSrv_.get(), skyLutSrv_.get(), sandFineSrv_.get(), cloudNoiseSrv_.get()};
        ctx_->CSSetShaderResources(8, 4, common);
        ID3D11ShaderResourceView* vols[2] = {g.volSrv.get(), g.heatSrv.get()};
        ctx_->CSSetShaderResources(12, 2, vols);
        ctx_->CSSetUnorderedAccessViews(0, 1, smokeOutUav_.GetAddressOf(), nullptr);
        dispatch2D((UINT)w, (UINT)h);
        unbindAll();
        fullscreen(psCloudComp_.get(), (msaaSamples_ > 1 && !resolvedTarget) ? hdrMsaaRtv_.get() : hdrRtv_.get(), sceneW_, sceneH_, {smokeOutSrv_.get()}, bsCloud_.get());
    }
}

// ------------------------------------------------------------------ ocean --

// Three FFT cascades with incommensurate patch sizes (their sum never visibly repeats). Each
// cascade owns one band of wavelengths of a single Phillips spectrum, so the total wave
// height stays the same at every quality level.
void Renderer::ensureOcean() {
    static const int sizes[4] = {64, 128, 128, 256};
    static const int cascades[4] = {2, 3, 3, 3};
    int q = std::clamp(vid_.waterQuality, 0, 3);
    int N = fx_.ocean ? sizes[q] : 0;   // no FFT shaders: the water shader keeps its Gerstner waves
    int C = N ? cascades[q] : 0;
    if (N == oceanN_ && C == oceanCascades_) return;
    oceanN_ = N;
    oceanCascades_ = C;
    for (int i = 0; i < 4; ++i) {
        oceanSpec_[i].reset(); oceanPing_[i].reset(); oceanSpecSrv_[i].reset(); oceanPingSrv_[i].reset();
        oceanSpecUav_[i].reset(); oceanPingUav_[i].reset();
    }
    for (int c = 0; c < kOceanCascades; ++c) { oceanH0_[c].reset(); oceanH0Srv_[c].reset(); }
    oceanDisp_.reset(); oceanDeriv_.reset(); oceanFoam_.reset();
    oceanDispSrv_.reset(); oceanDerivSrv_.reset(); oceanDispUav_.reset(); oceanDerivUav_.reset(); oceanFoamUav_.reset();
    if (!N) return;
    // patch sizes: large swell, medium chop, short wind waves (ratios are irrational-ish)
    const float Ls[3] = {C == 2 ? 311.0f : 431.0f, C == 2 ? 41.3f : 77.7f, 17.9f};
    for (int c = 0; c < 3; ++c) oceanL_[c] = Ls[c];
    const float wind = 11.0f, g = 9.81f;
    const float Lw = wind * wind / g;
    const float wx = 0.93f, wz = 0.37f;
    auto phillips = [&](float kx, float kz) {
        float k2 = kx * kx + kz * kz;
        if (k2 < 1e-8f) return 0.0f;
        float k = std::sqrt(k2);
        float cosw = (kx * wx + kz * wz) / k;
        float p = std::exp(-1.0f / (k2 * Lw * Lw)) / (k2 * k2) * cosw * cosw;
        if (cosw < 0) p *= 0.07f;   // waves travelling against the wind are small
        return p * std::exp(-k2 * 0.0004f);
    };
    // band limits: cascade c keeps wavelengths between its neighbours' cut-offs
    auto band = [&](int c, float k) {
        float lo = c == 0 ? 0.0f : 2.0f * kPi / (Ls[c] * 0.25f);
        float hi = c + 1 < C ? 2.0f * kPi / (Ls[c + 1] * 0.25f) : 1e9f;
        if (c == 0 && C > 1) lo = 0.0f;
        return k >= lo && k < hi;
    };
    std::mt19937 rng(1234);
    std::normal_distribution<float> gauss(0.0f, 1.0f);
    std::vector<std::vector<float>> h0s(C);
    double sumSq = 0;
    for (int c = 0; c < C; ++c) {
        const float Lp = Ls[c], dk = 2 * kPi / Lp;
        std::vector<float> r1((size_t)N * N * 2);
        for (auto& v : r1) v = gauss(rng);
        std::vector<float>& h0 = h0s[c];
        h0.assign((size_t)N * N * 4, 0.0f);
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x) {
                float kx = (x - N * 0.5f) * dk, kz = (y - N * 0.5f) * dk;
                float k = std::sqrt(kx * kx + kz * kz);
                if (!band(c, k)) continue;
                float a = std::sqrt(phillips(kx, kz) * 0.5f) * dk, b = std::sqrt(phillips(-kx, -kz) * 0.5f) * dk;
                size_t i = (size_t)y * N + x;
                int mx = (N - x) % N, my = (N - y) % N;
                size_t mi = (size_t)my * N + mx;
                h0[i * 4 + 0] = r1[i * 2] * a;
                h0[i * 4 + 1] = r1[i * 2 + 1] * a;
                h0[i * 4 + 2] = r1[mi * 2] * b;      // conj(h0(-k))
                h0[i * 4 + 3] = -r1[mi * 2 + 1] * b;
                sumSq += (double)h0[i * 4] * h0[i * 4] + (double)h0[i * 4 + 1] * h0[i * 4 + 1] + (double)h0[i * 4 + 2] * h0[i * 4 + 2] +
                         (double)h0[i * 4 + 3] * h0[i * 4 + 3];
            }
    }
    float scale = sumSq > 0 ? (float)(0.42 / std::sqrt(sumSq)) : 0.0f;   // ~0.42 m RMS -> ~1.7 m significant waves
    for (int c = 0; c < C; ++c) {
        for (auto& v : h0s[c]) v *= scale;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = (UINT)N;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd{h0s[c].data(), (UINT)N * 16, 0};
        dev_->CreateTexture2D(&td, &sd, oceanH0_[c].put());
        dev_->CreateShaderResourceView(oceanH0_[c].get(), nullptr, oceanH0Srv_[c].put());
    }
    for (int i = 0; i < 4; ++i) {
        oceanSpec_[i] = tex2D(dev_.get(), N, N, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        oceanPing_[i] = tex2D(dev_.get(), N, N, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        dev_->CreateShaderResourceView(oceanSpec_[i].get(), nullptr, oceanSpecSrv_[i].put());
        dev_->CreateUnorderedAccessView(oceanSpec_[i].get(), nullptr, oceanSpecUav_[i].put());
        dev_->CreateShaderResourceView(oceanPing_[i].get(), nullptr, oceanPingSrv_[i].put());
        dev_->CreateUnorderedAccessView(oceanPing_[i].get(), nullptr, oceanPingUav_[i].put());
    }
    // displacement / derivative / foam: texture arrays, one slice per cascade, with mips
    auto makeArray = [&](DXGI_FORMAT fmt, UINT bind, UINT misc, UINT mips) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = (UINT)N;
        td.MipLevels = mips;
        td.ArraySize = (UINT)C;
        td.Format = fmt;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = bind;
        td.MiscFlags = misc;
        Com<ID3D11Texture2D> t;
        dev_->CreateTexture2D(&td, nullptr, t.put());
        return t;
    };
    UINT bind = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET;
    oceanDisp_ = makeArray(DXGI_FORMAT_R16G16B16A16_FLOAT, bind, D3D11_RESOURCE_MISC_GENERATE_MIPS, 0);
    oceanDeriv_ = makeArray(DXGI_FORMAT_R16G16B16A16_FLOAT, bind, D3D11_RESOURCE_MISC_GENERATE_MIPS, 0);
    oceanFoam_ = makeArray(DXGI_FORMAT_R32_FLOAT, D3D11_BIND_UNORDERED_ACCESS, 0, 1);
    dev_->CreateShaderResourceView(oceanDisp_.get(), nullptr, oceanDispSrv_.put());
    dev_->CreateShaderResourceView(oceanDeriv_.get(), nullptr, oceanDerivSrv_.put());
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
    ud.Texture2DArray.MipSlice = 0;
    ud.Texture2DArray.FirstArraySlice = 0;
    ud.Texture2DArray.ArraySize = (UINT)C;
    dev_->CreateUnorderedAccessView(oceanDisp_.get(), &ud, oceanDispUav_.put());
    dev_->CreateUnorderedAccessView(oceanDeriv_.get(), &ud, oceanDerivUav_.put());
    ud.Format = DXGI_FORMAT_R32_FLOAT;
    dev_->CreateUnorderedAccessView(oceanFoam_.get(), &ud, oceanFoamUav_.put());
    const float zero[4] = {0, 0, 0, 0};
    if (oceanFoamUav_) ctx_->ClearUnorderedAccessViewFloat(oceanFoamUav_.get(), zero);
    logf("renderer: FFT ocean %dx%d, %d cascades (%.0f / %.1f / %.1f m)", N, N, C, Ls[0], Ls[1], C > 2 ? Ls[2] : 0.0f);
}

void Renderer::updateOcean(const FrameData& f) {
    ensureOcean();
    if (!oceanN_) return;
    const float N = (float)oceanN_, t = (float)std::fmod(f.time, 3600.0);
    ID3D11Buffer* cbs[4] = {cbFrame_.get(), cbPalette_.get(), cbUi_.get(), cbPass_.get()};
    ctx_->CSSetConstantBuffers(0, 4, cbs);
    for (int c = 0; c < oceanCascades_; ++c) {
        const float Lp = oceanL_[c];
        unbindAll();
        setPass(N, Lp, t, 1.0f);
        ctx_->CSSetShader(csOceanSpec_.get(), nullptr, 0);
        ctx_->CSSetShaderResources(0, 1, oceanH0Srv_[c].GetAddressOf());
        ID3D11UnorderedAccessView* uavs[4] = {oceanSpecUav_[0].get(), oceanSpecUav_[1].get(), oceanSpecUav_[2].get(), oceanSpecUav_[3].get()};
        ctx_->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
        ctx_->Dispatch((UINT)(N / 8), (UINT)(N / 8), 1);
        unbindAll();
        ctx_->CSSetShader(csOceanFft_.get(), nullptr, 0);
        for (int pass = 0; pass < 2; ++pass) {
            setPass(N, Lp, t, (float)pass);
            for (int i = 0; i < 4; ++i) {
                ID3D11ShaderResourceView* in = pass == 0 ? oceanSpecSrv_[i].get() : oceanPingSrv_[i].get();
                ID3D11UnorderedAccessView* out = pass == 0 ? oceanPingUav_[i].get() : oceanSpecUav_[i].get();
                ctx_->CSSetShaderResources(0, 1, &in);
                ctx_->CSSetUnorderedAccessViews(0, 1, &out, nullptr);
                ctx_->Dispatch((UINT)N, 1, 1);
                unbindAll();
            }
        }
        // choppiness slightly lower on the long swell (keeps crests from folding over)
        setPass(N, Lp, t, c == 0 ? 0.85f : 1.0f, f.dt, (float)c, 0, 0);
        ctx_->CSSetShader(csOceanCombine_.get(), nullptr, 0);
        ID3D11ShaderResourceView* in[4] = {oceanSpecSrv_[0].get(), oceanSpecSrv_[1].get(), oceanSpecSrv_[2].get(), oceanSpecSrv_[3].get()};
        ctx_->CSSetShaderResources(0, 4, in);
        ID3D11UnorderedAccessView* out[3] = {oceanDispUav_.get(), oceanDerivUav_.get(), oceanFoamUav_.get()};
        ctx_->CSSetUnorderedAccessViews(0, 3, out, nullptr);
        ctx_->Dispatch((UINT)(N / 8), (UINT)(N / 8), 1);
        unbindAll();
    }
    ctx_->GenerateMips(oceanDispSrv_.get());
    ctx_->GenerateMips(oceanDerivSrv_.get());
}

// ---------------------------------------------------------------- AO, TAA --

void Renderer::renderAo() {
    int q = std::clamp(vid_.ambientOcclusion, 0, 3);
    if (q == 0) return;
    int div = q == 3 ? 1 : 2;
    int w = std::max(1, sceneW_ / div), h = std::max(1, sceneH_ / div);
    if (q != aoLevel_ || w != aoW_ || h != aoH_) {
        aoTex_ = tex2D(dev_.get(), w, h, DXGI_FORMAT_R8_UNORM, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        aoSrv_.reset();
        aoUav_.reset();
        dev_->CreateShaderResourceView(aoTex_.get(), nullptr, aoSrv_.put());
        dev_->CreateUnorderedAccessView(aoTex_.get(), nullptr, aoUav_.put());
        aoW_ = w;
        aoH_ = h;
        aoLevel_ = q;
    }
    static const float slices[4] = {0, 2, 4, 6}, steps[4] = {0, 4, 6, 8}, radius[4] = {0, 1.4f, 2.2f, 2.8f};
    unbindAll();
    setPass(slices[q], steps[q], radius[q], 1.85f);
    ID3D11Buffer* cbs[4] = {cbFrame_.get(), cbPalette_.get(), cbUi_.get(), cbPass_.get()};
    ctx_->CSSetConstantBuffers(0, 4, cbs);
    ID3D11SamplerState* samps[5] = {sampPoint_.get(), sampLinear_.get(), sampShadow_.get(), sampLinearWrap_.get(), sampLinear_.get()};
    ctx_->CSSetSamplers(0, 5, samps);
    ctx_->CSSetShader(csGtao_.get(), nullptr, 0);
    ID3D11ShaderResourceView* d = depthCopySrv_.get();
    ctx_->CSSetShaderResources(3, 1, &d);
    ctx_->CSSetUnorderedAccessViews(0, 1, aoUav_.GetAddressOf(), nullptr);
    dispatch2D((UINT)w, (UINT)h);
    unbindAll();
    fullscreen(psAoApply_.get(), msaaSamples_ > 1 ? hdrMsaaRtv_.get() : hdrRtv_.get(), sceneW_, sceneH_, {aoSrv_.get(), nullptr, nullptr, depthCopySrv_.get()},
               bsMultiply_.get());
}


// -------------------------------------------------- Ray Dream (DX12 DXR 1.1) --

void Renderer::initRayDream(uint64_t adapterLuid) {
    shutdownRayDream();
    if (!wantRayDream_) return;
    rdDll_ = LoadLibraryA("sink_raydream.dll");
    if (!rdDll_) {
        logf("raydream: sink_raydream.dll not found — falling back to DX11");
        return;
    }
    auto createFn = (RdCreateFn)(void*)GetProcAddress(rdDll_, "rdCreate");
    rdDestroy_     = (RdDestroyFn)(void*)GetProcAddress(rdDll_, "rdDestroy");
    rdBindShared_  = (RdBindSharedTexturesFn)(void*)GetProcAddress(rdDll_, "rdBindSharedTextures");
    rdSetPalette_  = (RdSetPaletteFn)(void*)GetProcAddress(rdDll_, "rdSetPalette");
    rdUpdateChunk_ = (RdUpdateChunkFn)(void*)GetProcAddress(rdDll_, "rdUpdateChunk");
    rdRemoveChunk_ = (RdRemoveChunkFn)(void*)GetProcAddress(rdDll_, "rdRemoveChunk");
    rdClearWorld_  = (RdClearWorldFn)(void*)GetProcAddress(rdDll_, "rdClearWorld");
    rdTraceFrame_  = (RdTraceFrameFn)(void*)GetProcAddress(rdDll_, "rdTraceFrame");
    rdGetStats_    = (RdGetStatsFn)(void*)GetProcAddress(rdDll_, "rdGetStats");
    if (!createFn || !rdDestroy_ || !rdBindShared_ || !rdUpdateChunk_ || !rdRemoveChunk_ || !rdClearWorld_ || !rdTraceFrame_) {
        logf("raydream: missing exports in sink_raydream.dll — falling back to DX11");
        shutdownRayDream();
        return;
    }
    char errBuf[256]{};
    rdCtx_ = createFn(adapterLuid, errBuf, (int)sizeof(errBuf));
    if (!rdCtx_) {
        logf("raydream: init failed (%s) — falling back to DX11", errBuf[0] ? errBuf : "unknown error");
        shutdownRayDream();
        return;
    }
    RdStats st{};
    if (rdGetStats_) rdGetStats_(rdCtx_, &st);
    if (rdHasPalette_ && rdSetPalette_) rdSetPalette_(rdCtx_, &rdPaletteCache_[0][0]);
    logf("raydream: ACTIVE on %s (DirectX 12 Ultimate • DXR Tier 1.%u)", st.adapterName[0] ? st.adapterName : adapter_.c_str(),
         st.dxrTier >= 11 ? 1u : 0u);
}

void Renderer::shutdownRayDream() {
    rdOutSrv_.reset();
    rdOutTex_.reset();
    rdColorTex_.reset();
    rdDepthTex_.reset();
    rdW_ = rdH_ = rdFullW_ = rdFullH_ = 0;
    if (rdCtx_ && rdDestroy_) {
        rdDestroy_(rdCtx_);
    }
    rdCtx_ = nullptr;
    rdDestroy_ = nullptr;
    rdBindShared_ = nullptr;
    rdSetPalette_ = nullptr;
    rdUpdateChunk_ = nullptr;
    rdRemoveChunk_ = nullptr;
    rdClearWorld_ = nullptr;
    rdTraceFrame_ = nullptr;
    rdGetStats_ = nullptr;
    if (rdDll_) {
        FreeLibrary(rdDll_);
        rdDll_ = nullptr;
    }
}

void Renderer::ensureRayDreamTargets() {
    if (!rdCtx_ || !rdBindShared_ || sceneW_ <= 0 || sceneH_ <= 0) return;
    int ow = std::max(1, sceneW_ / 2), oh = std::max(1, sceneH_ / 2);
    if (rdOutTex_ && rdW_ == ow && rdH_ == oh && rdFullW_ == sceneW_ && rdFullH_ == sceneH_) return;

    rdOutSrv_.reset();
    rdOutTex_.reset();
    rdColorTex_.reset();
    rdDepthTex_.reset();

    auto makeShared = [&](int w, int h, DXGI_FORMAT fmt, UINT bind, HANDLE& outHandle) -> Com<ID3D11Texture2D> {
        outHandle = nullptr;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = (UINT)w;
        td.Height = (UINT)h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = fmt;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = bind;
        td.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        Com<ID3D11Texture2D> t;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, t.put()))) return {};
        IDXGIResource1* res1 = nullptr;
        if (SUCCEEDED(t->QueryInterface(__uuidof(IDXGIResource1), (void**)&res1))) {
            res1->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &outHandle);
            res1->Release();
        }
        return t;
    };

    HANDLE hDepth = nullptr, hColor = nullptr, hOut = nullptr;
    rdDepthTex_ = makeShared(sceneW_, sceneH_, DXGI_FORMAT_R32_TYPELESS, D3D11_BIND_SHADER_RESOURCE, hDepth);
    rdColorTex_ = makeShared(sceneW_, sceneH_, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE, hColor);
    rdOutTex_   = makeShared(ow, oh, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, hOut);

    bool ok = false;
    if (rdDepthTex_ && rdColorTex_ && rdOutTex_ && hDepth && hColor && hOut) {
        if (SUCCEEDED(dev_->CreateShaderResourceView(rdOutTex_.get(), nullptr, rdOutSrv_.put()))) {
            ok = rdBindShared_(rdCtx_, hDepth, hColor, hOut, (uint32_t)sceneW_, (uint32_t)sceneH_, (uint32_t)ow, (uint32_t)oh) != 0;
        }
    }
    if (hDepth) CloseHandle(hDepth);
    if (hColor) CloseHandle(hColor);
    if (hOut)   CloseHandle(hOut);

    if (ok) {
        rdW_ = ow; rdH_ = oh; rdFullW_ = sceneW_; rdFullH_ = sceneH_;
        logf("raydream: bound DX11<->DX12 shared targets (%dx%d -> RT %dx%d)", sceneW_, sceneH_, ow, oh);
    } else {
        logf("raydream: failed to bind DX11<->DX12 shared NT handles — disabling Ray Dream");
        shutdownRayDream();
    }
}

void Renderer::renderRayDream(const FrameData& f) {
    if (!rdCtx_ || !rdTraceFrame_ || !psRayDreamComp_) return;
    ensureRayDreamTargets();
    if (!rdCtx_ || !rdOutSrv_ || !rdDepthTex_ || !rdColorTex_) return;

    // Copy opaque depth & HDR scene into shared DX11<->DX12 textures and flush DX11 queue
    ctx_->CopyResource(rdDepthTex_.get(), depthTex_.get());
    ctx_->CopyResource(rdColorTex_.get(), hdrTex_.get());
    ctx_->Flush();

    Mat4 vp = f.viewProj;
    Mat4 inv = inverse(vp);
    RdFrameParams rp{};
    std::memcpy(rp.invViewProj, inv.m, 64);
    std::memcpy(rp.viewProj, vp.m, 64);
    std::memcpy(rp.prevViewProj, (frameIndex_ == 0 ? vp : prevViewProj_).m, 64);
    rp.camPos[0] = f.camPos.x; rp.camPos[1] = f.camPos.y; rp.camPos[2] = f.camPos.z; rp.camPos[3] = (float)frameIndex_;
    rp.sunDir[0] = f.light.sunDir.x; rp.sunDir[1] = f.light.sunDir.y; rp.sunDir[2] = f.light.sunDir.z; rp.sunDir[3] = f.light.night;
    rp.sunColor[0] = f.light.sunColor.x; rp.sunColor[1] = f.light.sunColor.y; rp.sunColor[2] = f.light.sunColor.z; rp.sunColor[3] = (float)std::fmod(f.time, 3600.0);
    rp.skyColor[0] = f.light.skyZenith.x; rp.skyColor[1] = f.light.skyZenith.y; rp.skyColor[2] = f.light.skyZenith.z; rp.skyColor[3] = f.weather.wetness;
    rp.horizonColor[0] = f.light.skyHorizon.x; rp.horizonColor[1] = f.light.skyHorizon.y; rp.horizonColor[2] = f.light.skyHorizon.z; rp.horizonColor[3] = VS;
    rp.width = (uint32_t)rdW_;
    rp.height = (uint32_t)rdH_;
    rp.fullWidth = (uint32_t)rdFullW_;
    rp.fullHeight = (uint32_t)rdFullH_;
    int rtQ = settings_ ? std::clamp(settings_->video.rayTracing, 0, 3) : 2;
    if (rtQ == 0) { renderSsgi(); return; }
    static const uint32_t kRtRays[4] = {0, 2, 4, 8};
    rp.raysPerPixel = kRtRays[rtQ];
    rp.flags = 1u | 2u | 4u | 8u;
    uint32_t lc = 0;
    for (size_t i = 0; i < f.lights.size() && lc < 16u; ++i) {
        const auto& L = f.lights[i];
        if (L.radius <= 0.5f) continue;
        rp.lightPosRad[lc][0] = L.p.x; rp.lightPosRad[lc][1] = L.p.y;
        rp.lightPosRad[lc][2] = L.p.z; rp.lightPosRad[lc][3] = L.radius;
        rp.lightColor[lc][0] = L.color.x; rp.lightColor[lc][1] = L.color.y;
        rp.lightColor[lc][2] = L.color.z; rp.lightColor[lc][3] = 1.0f;
        ++lc;
    }
    rp.lightCount = lc;

    if (!rdTraceFrame_(rdCtx_, &rp)) return;

    // Composite bilaterally-denoised Hardware RT Soft Shadows + RT GI + RT Reflections onto hdrRtv_
    setPass(1.0f / (float)rdW_, 1.0f / (float)rdH_, 0, 0);
    fullscreen(psRayDreamComp_.get(), hdrRtv_.get(), sceneW_, sceneH_,
               {rdOutSrv_.get(), colorCopySrv_.get(), nullptr, depthCopySrv_.get()}, bsOpaque_.get());
}

void Renderer::renderSsgi() {
    if (!psSsgi_ || !psSsgiDenoise_ || vid_.ambientOcclusion < 2 || !colorCopySrv_ || !depthCopySrv_) return;
    int w = std::max(1, sceneW_ / 2), h = std::max(1, sceneH_ / 2);
    if (w != ssgiW_ || h != ssgiH_ || !ssgiTex_) {
        ssgiTex_ = tex2D(dev_.get(), w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        ssgiRtv_.reset();
        ssgiSrv_.reset();
        if (ssgiTex_) {
            dev_->CreateRenderTargetView(ssgiTex_.get(), nullptr, ssgiRtv_.put());
            dev_->CreateShaderResourceView(ssgiTex_.get(), nullptr, ssgiSrv_.put());
        }
        ssgiW_ = w;
        ssgiH_ = h;
    }
    if (!ssgiRtv_ || !ssgiSrv_) return;
    setPass((float)vid_.ambientOcclusion, (float)w, (float)h, 0);
    fullscreen(psSsgi_.get(), ssgiRtv_.get(), w, h, {colorCopySrv_.get(), nullptr, nullptr, depthCopySrv_.get()},
               bsOpaque_.get());
    setPass(1.0f / (float)w, 1.0f / (float)h, 0, 0);
    fullscreen(psSsgiDenoise_.get(), hdrRtv_.get(), sceneW_, sceneH_, {ssgiSrv_.get(), nullptr, nullptr, depthCopySrv_.get()},
               bsAdd_.get());
}

void Renderer::renderTaa() {
    unbindAll();
    setPass(taaValid_ ? 1.0f : 0.0f, 0, 0, 0);
    ID3D11Buffer* cbs[4] = {cbFrame_.get(), cbPalette_.get(), cbUi_.get(), cbPass_.get()};
    ctx_->CSSetConstantBuffers(0, 4, cbs);
    ID3D11SamplerState* samps[5] = {sampPoint_.get(), sampLinear_.get(), sampShadow_.get(), sampLinearWrap_.get(), sampLinear_.get()};
    ctx_->CSSetSamplers(0, 5, samps);
    ctx_->CSSetShader(csTaa_.get(), nullptr, 0);
    ID3D11ShaderResourceView* srv[4] = {hdrSrv_.get(), taaHistSrv_.get(), nullptr, depthCopySrv_.get()};
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    ctx_->CSSetShaderResources(0, 4, srv);
    ctx_->CSSetUnorderedAccessViews(0, 1, taaOutUav_.GetAddressOf(), nullptr);
    dispatch2D((UINT)sceneW_, (UINT)sceneH_);
    unbindAll();
    ctx_->CopyResource(hdrTex_.get(), taaOut_.get());
    ctx_->CopyResource(taaHist_.get(), taaOut_.get());
    taaValid_ = true;
}

void Renderer::renderMotionBlur() {
    int q = std::clamp(vid_.motionBlur, 0, 2);
    if (q == 0) return;
    setPass(q == 1 ? 6.0f : 12.0f, 0, 0, 0);
    ctx_->PSSetConstantBuffers(3, 1, cbPass_.GetAddressOf());
    fullscreen(psMotionBlur_.get(), tempRtv_.get(), sceneW_, sceneH_, {hdrSrv_.get(), nullptr, nullptr, depthCopySrv_.get()});
    ctx_->CopyResource(hdrTex_.get(), tempTex_.get());
}

void Renderer::renderBloom() {
    if (!vid_.bloom) return;
    ctx_->PSSetConstantBuffers(3, 1, cbPass_.GetAddressOf());
    ID3D11ShaderResourceView* e = expSrv_.get();
    ctx_->PSSetShaderResources(2, 1, &e);
    setPass(1, 0, 0, 0, fx_.exposure ? 1.0f : 0.0f, 0, 0, 0);
    // prefilter reads the exposure (slot t2) so the threshold follows auto exposure
    {
        ID3D11ShaderResourceView* nullSrv[4] = {};
        ctx_->PSSetShaderResources(0, 2, nullSrv);
        ID3D11RenderTargetView* rtv = bloomRtv_[0].get();
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        D3D11_VIEWPORT vp{0, 0, (float)bloomW_[0], (float)bloomH_[0], 0, 1};
        ctx_->RSSetViewports(1, &vp);
        ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsOff_.get(), 0);
        ctx_->RSSetState(rsNoCull_.get());
        ctx_->IASetInputLayout(nullptr);
        ctx_->VSSetShader(vsFull_.get(), nullptr, 0);
        ctx_->PSSetShader(psBloomPre_.get(), nullptr, 0);
        ID3D11ShaderResourceView* s = hdrSrv_.get();
        ctx_->PSSetShaderResources(0, 1, &s);
        ctx_->PSSetShaderResources(2, 1, &e);
        ctx_->Draw(3, 0);
        ctx_->PSSetShaderResources(0, 1, nullSrv);
    }
    for (int i = 1; i < kBloomLevels; ++i)
        fullscreen(psBloomDown_.get(), bloomRtv_[i].get(), bloomW_[i], bloomH_[i], {bloomSrv_[i - 1].get()});
    setPass(1.0f, 0, 0, 0);
    for (int i = kBloomLevels - 1; i > 0; --i)
        fullscreen(psBloomUp_.get(), bloomRtv_[i - 1].get(), bloomW_[i - 1], bloomH_[i - 1], {bloomSrv_[i].get()}, bsAdd_.get());
}

void Renderer::renderExposure(float dt) {
    if (!fx_.exposure) return;   // tonemapper falls back to the fixed exposure (gPass2.x = 0)
    fullscreen(psLum_.get(), lumRtv_.get(), 256, 256, {hdrSrv_.get()});
    ctx_->GenerateMips(lumSrv_.get());
    unbindAll();
    // lowest mip of 256x256 is level 8
    setPass(8.0f, std::clamp(dt, 0.0f, 0.25f), expMin_, expMax_, expKey_, exposureReset_ ? 1.0f : 0.0f, 0, 0);
    exposureReset_ = false;
    ID3D11Buffer* cbs[4] = {cbFrame_.get(), cbPalette_.get(), cbUi_.get(), cbPass_.get()};
    ctx_->CSSetConstantBuffers(0, 4, cbs);
    ctx_->CSSetShader(csAdapt_.get(), nullptr, 0);
    ID3D11ShaderResourceView* l = lumSrv_.get();
    ctx_->CSSetShaderResources(0, 1, &l);
    ctx_->CSSetUnorderedAccessViews(0, 1, expUav_.GetAddressOf(), nullptr);
    ctx_->Dispatch(1, 1, 1);
    unbindAll();
}

}  // namespace ag

#endif  // _WIN32
