#ifdef _WIN32

#include "render/Renderer.h"

#include <d3dcompiler.h>
#include <dxgi1_6.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>

#include "core/Log.h"
#include "miniz.h"
#include "render/Shaders.h"
#include "render/Shaders4.h"
#include "render/Shaders6.h"
#include "render/FrameCB.h"
#include "ui/Input.h"
#include "ui/SinkLogo.h"
#include "ui/Ui.h"

namespace ag {

static_assert(sizeof(CubeInstance) == 48, "CubeInstance layout must match the input layout");
static_assert(sizeof(ParticleInstance) == 40, "ParticleInstance layout must match the input layout");
static_assert(sizeof(TerrainVertex) == 20, "TerrainVertex layout must match the input layout");
static_assert(sizeof(UiVertex) == 20, "UiVertex layout must match the input layout");
static_assert(sizeof(MeshVertex) == 8, "MeshVertex layout must match the input layout");



// ------------------------------------------------------------ RangeAlloc --

bool RangeAlloc::alloc(uint32_t n, uint32_t& off) {
    if (n == 0) { off = 0; return true; }
    for (size_t i = 0; i < free_.size(); ++i) {
        if (free_[i].n < n) continue;
        off = free_[i].off;
        free_[i].off += n;
        free_[i].n -= n;
        if (free_[i].n == 0) free_.erase(free_.begin() + (long)i);
        used_ += n;
        return true;
    }
    return false;
}

void RangeAlloc::release(uint32_t off, uint32_t n) {
    if (n == 0) return;
    used_ -= n;
    auto it = std::lower_bound(free_.begin(), free_.end(), off, [](const R& r, uint32_t o) { return r.off < o; });
    it = free_.insert(it, {off, n});
    size_t i = (size_t)(it - free_.begin());
    if (i + 1 < free_.size() && free_[i].off + free_[i].n == free_[i + 1].off) {
        free_[i].n += free_[i + 1].n;
        free_.erase(free_.begin() + (long)i + 1);
    }
    if (i > 0 && free_[i - 1].off + free_[i - 1].n == free_[i].off) {
        free_[i - 1].n += free_[i].n;
        free_.erase(free_.begin() + (long)i);
    }
}

void RangeAlloc::grow(uint32_t newCap) {
    if (newCap <= cap_) return;
    if (!free_.empty() && free_.back().off + free_.back().n == cap_) free_.back().n += newCap - cap_;
    else free_.push_back({cap_, newCap - cap_});
    cap_ = newCap;
}

// --------------------------------------------------------------- helpers --

Com<ID3D11Buffer> Renderer::makeBuffer(UINT bytes, UINT bind, D3D11_USAGE usage, const void* data, UINT cpu) {
    Com<ID3D11Buffer> b;
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = std::max<UINT>(16, (bytes + 15) & ~15u);
    d.BindFlags = bind;
    d.Usage = usage;
    d.CPUAccessFlags = cpu;
    D3D11_SUBRESOURCE_DATA sd{};
    sd.pSysMem = data;
    HRESULT hr = dev_->CreateBuffer(&d, data ? &sd : nullptr, b.put());
    if (FAILED(hr)) logf("renderer: CreateBuffer(%u bytes) failed 0x%08lx", bytes, (unsigned long)hr);
    return b;
}

void Renderer::dynamicUpload(Com<ID3D11Buffer>& buf, UINT& cap, UINT bind, const void* data, UINT bytes) {
    if (bytes == 0) return;
    if (!buf || bytes > cap) {
        cap = std::max<UINT>(bytes + bytes / 2, 64 * 1024);
        buf = makeBuffer(cap, bind, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
        if (!buf) { cap = 0; return; }
    }
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx_->Map(buf.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, data, bytes);
        ctx_->Unmap(buf.get(), 0);
    }
}

static uint64_t fnv(const char* a, const char* b, const char* c) {
    uint64_t h = 1469598103934665603ull;
    for (const char* s : {a, b, c})
        for (const char* p = s; *p; ++p) { h ^= (uint8_t)*p; h *= 1099511628211ull; }
    return h;
}

// File name of an HLSL block, so compiler errors read "kVoxel.hlsl(12,9): error X3000 ..." instead of "VSMain(37,9)".
static const char* blockName(const char* src) {
    struct N { const char* p; const char* n; };
    static const N names[] = {
        {shaders::kVoxel, "kVoxel.hlsl"}, {shaders::kTerrain, "kTerrain.hlsl"}, {shaders::kSky, "kSky.hlsl"},
        {shaders::kWater, "kWater.hlsl"}, {shaders::kCube, "kCube.hlsl"}, {shaders::kParticle, "kParticle.hlsl"},
        {shaders::kSmoke, "kSmoke.hlsl"},
        {shaders::kLod, "kLod.hlsl"}, {shaders::kUi, "kUi.hlsl"}, {shaders::kPost, "kPost.hlsl"},
        {shaders::kShadow, "kShadow.hlsl"}, {shaders::kSkyLut, "kSkyLut.hlsl"}, {shaders::kClouds, "kClouds.hlsl"}, {shaders::kVolSmoke, "kVolSmoke.hlsl"},
        {shaders::kOceanSpectrum, "kOceanSpectrum.hlsl"}, {shaders::kOceanFft, "kOceanFft.hlsl"},
        {shaders::kOceanCombine, "kOceanCombine.hlsl"}, {shaders::kGtao, "kGtao.hlsl"}, {shaders::kTaa, "kTaa.hlsl"},
        {shaders::kAdapt, "kAdapt.hlsl"}, {shaders::kWeather, "kWeather.hlsl"},
    };
    // compare contents: the blocks are per-translation-unit statics, so Renderer4.cpp passes its own copies
    for (const N& n : names)
        if (n.p == src || std::strcmp(n.p, src) == 0) return n.n;
    return "shader.hlsl";
}

bool Renderer::compile(const char* src, const char* entry, const char* profile, std::vector<uint8_t>& out, std::string& err) {
    char profBuf[16];
    if (devMode_ || level_ < D3D_FEATURE_LEVEL_11_0) {
        std::snprintf(profBuf, sizeof(profBuf), "%s", profile);
        if (std::strcmp(profile, "vs_5_0") == 0) std::snprintf(profBuf, sizeof(profBuf), "vs_4_0");
        else if (std::strcmp(profile, "ps_5_0") == 0) std::snprintf(profBuf, sizeof(profBuf), "ps_4_0");
        profile = profBuf;
    }
    const char* file = blockName(src);
    // #line directives map error positions back to the block they came from (kCommon.hlsl / kVoxel.hlsl ...)
    std::string full = std::string(devMode_ ? "#define SINK_DEV_DX10 1\n" : "") + "#line 1 \"kCommon.hlsl\"\n" + shaders::kCommon + "\n#line 1 \"" + file + "\"\n" + src;
    // test hook for the fallback path: ARCHGAME_FAIL_SHADER=kClouds (comma separated) breaks those blocks on purpose
    if (const char* bad = std::getenv("ARCHGAME_FAIL_SHADER")) {
        std::string list = std::string(",") + bad + ",", me = std::string(file);
        me = "," + me.substr(0, me.size() - 5) + ",";
        if (list.find(me) != std::string::npos) full += "\nthis_is_a_deliberate_error_from_ARCHGAME_FAIL_SHADER\n";
    }
    // on-disk cache so weak PCs do not recompile every start (the key covers the full source, so edits recompile)
    uint64_t key = fnv(full.c_str(), entry, profile);
    {
        std::lock_guard<std::mutex> lk(precompiledMtx_);
        auto it = precompiled_.find(key);
        if (it != precompiled_.end() && !it->second.empty()) {
            out = it->second;
            return true;
        }
    }
    const char* cacheDir = devMode_ ? "shadercache_dev" : "shadercache";
    char path[MAX_PATH];
    std::snprintf(path, sizeof(path), "%s\\%016llx.dxbc", cacheDir, (unsigned long long)key);
    {
        std::ifstream f(path, std::ios::binary);
        if (f) {
            out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            if (!out.empty()) return true;
        }
    }
    if (!compileFn_) {
        err = "d3dcompiler_47.dll was not found. It ships with Windows 8.1/10/11; on Windows 7 install the "
              "DirectX End-User Runtime or the 'Update for Universal C Runtime'.";
        return false;
    }
    auto fn = (pD3DCompile)compileFn_;
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    UINT optFlags = devMode_ ? D3DCOMPILE_OPTIMIZATION_LEVEL1 : D3DCOMPILE_OPTIMIZATION_LEVEL3;
    HRESULT hr = fn(full.data(), full.size(), file, nullptr, nullptr, entry, profile, optFlags, 0, &code,
                    &errors);
    if (FAILED(hr) || !code) {
        err = std::string("shader ") + file + " : " + entry + " (" + profile + ") failed to compile";
        char hx[32];
        std::snprintf(hx, sizeof(hx), " (hr 0x%08lx):\n", (unsigned long)hr);
        err += hx;
        if (errors) err.append((const char*)errors->GetBufferPointer(), strnlen((const char*)errors->GetBufferPointer(), errors->GetBufferSize()));
        if (errors) errors->Release();
        if (code) code->Release();
        // keep the exact source the driver saw next to the cache, for bug reports
        CreateDirectoryA(cacheDir, nullptr);
        std::string dump = std::string(cacheDir) + "\\failed_" + file + "_" + entry + ".hlsl";
        std::ofstream df(dump, std::ios::binary);
        if (df) df.write(full.data(), (std::streamsize)full.size());
        logf("renderer: %s\n  (source saved to %s)", err.c_str(), dump.c_str());
        return false;
    }
    if (errors) {   // warnings: log them too, they are cheap and useful
        std::string w((const char*)errors->GetBufferPointer(), strnlen((const char*)errors->GetBufferPointer(), errors->GetBufferSize()));
        if (!w.empty()) logf("renderer: %s : %s (%s) warnings:\n%s", file, entry, profile, w.c_str());
        errors->Release();
    }
    out.assign((const uint8_t*)code->GetBufferPointer(), (const uint8_t*)code->GetBufferPointer() + code->GetBufferSize());
    code->Release();
    CreateDirectoryA(cacheDir, nullptr);
    std::ofstream f(path, std::ios::binary);
    if (f) f.write((const char*)out.data(), (std::streamsize)out.size());
    return true;
}

bool Renderer::makeShader(Shader& s, const char* src, const char* vsE, const char* psE, const D3D11_INPUT_ELEMENT_DESC* il,
                          int ilCount, std::string& err) {
    std::vector<uint8_t> vs, ps;
    if (!compile(src, vsE, "vs_5_0", vs, err) || !compile(src, psE, "ps_5_0", ps, err)) return false;
    if (FAILED(dev_->CreateVertexShader(vs.data(), vs.size(), nullptr, s.vs.put()))) { err = std::string("CreateVertexShader failed for ") + blockName(src) + " : " + vsE; return false; }
    if (FAILED(dev_->CreatePixelShader(ps.data(), ps.size(), nullptr, s.ps.put()))) { err = std::string("CreatePixelShader failed for ") + blockName(src) + " : " + psE; return false; }
    if (ilCount > 0 && FAILED(dev_->CreateInputLayout(il, (UINT)ilCount, vs.data(), vs.size(), s.il.put()))) {
        err = std::string("CreateInputLayout failed for ") + blockName(src) + " : " + vsE;
        return false;
    }
    return true;
}

bool Renderer::makePixel(Com<ID3D11PixelShader>& p, const char* src, const char* entry, std::string& err) {
    std::vector<uint8_t> ps;
    if (!compile(src, entry, "ps_5_0", ps, err)) return false;
    if (FAILED(dev_->CreatePixelShader(ps.data(), ps.size(), nullptr, p.put()))) {
        err = std::string("CreatePixelShader failed for ") + blockName(src) + " : " + entry;
        logf("renderer: %s", err.c_str());
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ init --

bool Renderer::precompileShaders(std::string& err) {
    (void)err;
    struct Job { const char* src; const char* entry; const char* profile; };
    const Job allJobs[] = {
        {shaders::kVoxel, "VSMain", "vs_5_0"}, {shaders::kVoxel, "PSMain", "ps_5_0"},
        {shaders::kTerrain, "VSMain", "vs_5_0"}, {shaders::kTerrain, "PSMain", "ps_5_0"},
        {shaders::kTerrain, "VSNear", "vs_5_0"},
        {shaders::kSky, "VSMain", "vs_5_0"}, {shaders::kSky, "PSMain", "ps_5_0"},
        {shaders::kWater, "VSMain", "vs_5_0"}, {shaders::kWater, "PSMain", "ps_5_0"},
        {shaders::kWater, "VSMainDyn", "vs_5_0"}, {shaders::kWater, "PSMainDyn", "ps_5_0"},
        {shaders::kCube, "VSMain", "vs_5_0"}, {shaders::kCube, "PSMain", "ps_5_0"},
        {shaders::kParticle, "VSMain", "vs_5_0"}, {shaders::kParticle, "PSMain", "ps_5_0"},
        {shaders::kSmoke, "VSMain", "vs_5_0"}, {shaders::kSmoke, "PSMain", "ps_5_0"},
        {shaders::kLod, "VSMain", "vs_5_0"}, {shaders::kLod, "PSMain", "ps_5_0"},
        {shaders::kMesh, "VSMain", "vs_5_0"}, {shaders::kMesh, "PSMain", "ps_5_0"},
        {shaders::kPost, "VSFull", "vs_5_0"}, {shaders::kPost, "PSTonemap", "ps_5_0"},
        {shaders::kPost, "PSCopy", "ps_5_0"}, {shaders::kPost, "PSFxaa", "ps_5_0"},
        {shaders::kPost, "PSCloudComposite", "ps_5_0"}, {shaders::kPost, "PSAoApply", "ps_5_0"},
        {shaders::kPost, "PSSsgi", "ps_5_0"}, {shaders::kPost, "PSSsgiDenoise", "ps_5_0"},
        {shaders::kPost, "PSRayDreamComposite", "ps_5_0"}, {shaders::kPost, "PSMotionBlur", "ps_5_0"},
        {shaders::kPost, "PSBloomPrefilter", "ps_5_0"}, {shaders::kPost, "PSBloomDown", "ps_5_0"},
        {shaders::kPost, "PSBloomUp", "ps_5_0"}, {shaders::kPost, "PSLuminance", "ps_5_0"},
        {shaders::kResolveDepth, "PSResolveDepth", "ps_5_0"},
        {shaders::kShadow, "VSVoxel", "vs_5_0"}, {shaders::kShadow, "VSCube", "vs_5_0"},
        {shaders::kShadow, "VSLod", "vs_5_0"}, {shaders::kShadow, "VSMesh", "vs_5_0"},
        {shaders::kClouds, "CSMain", "cs_5_0"},
        {shaders::kGtao, "CSMain", "cs_5_0"},
        {shaders::kAdapt, "CSMain", "cs_5_0"},
        {shaders::kCluster, "CSMain", "cs_5_0"},
        {shaders::kWeather, "VSRain", "vs_5_0"}, {shaders::kWeather, "PSRain", "ps_5_0"},
        {shaders::kWeather, "VSSplash", "vs_5_0"}, {shaders::kWeather, "PSSplash", "ps_5_0"},
        {shaders::kWeather, "VSBolt", "vs_5_0"}, {shaders::kWeather, "PSBolt", "ps_5_0"},
        {shaders::kWeather, "PSLens", "ps_5_0"}, {shaders::kWeather, "PSRainbow", "ps_5_0"},
    };
    struct Pending { Job job; std::string label; };
    std::vector<Pending> todo;
    const char* cacheDir = devMode_ ? "shadercache_dev" : "shadercache";
    for (const auto& j : allJobs) {
        if (devMode_) {
            if (std::strcmp(j.profile, "cs_5_0") == 0) continue;
            if (j.src == shaders::kShadow || j.src == shaders::kWeather || j.src == shaders::kResolveDepth) continue;
            if (j.src == shaders::kTerrain && std::strcmp(j.entry, "VSNear") == 0) continue;
            if (j.src == shaders::kPost && std::strcmp(j.entry, "VSFull") != 0 &&
                std::strcmp(j.entry, "PSTonemap") != 0 && std::strcmp(j.entry, "PSCopy") != 0) continue;
        }
        const char* file = blockName(j.src);
        const char* prof = j.profile;
        if (devMode_ || level_ < D3D_FEATURE_LEVEL_11_0) {
            if (std::strcmp(prof, "vs_5_0") == 0) prof = "vs_4_0";
            else if (std::strcmp(prof, "ps_5_0") == 0) prof = "ps_4_0";
        }
        std::string full = std::string(devMode_ ? "#define SINK_DEV_DX10 1\n" : "") + "#line 1 \"kCommon.hlsl\"\n" + shaders::kCommon + "\n#line 1 \"" + file + "\"\n" + j.src;
        uint64_t key = fnv(full.c_str(), j.entry, prof);
        char path[MAX_PATH];
        std::snprintf(path, sizeof(path), "%s\\%016llx.dxbc", cacheDir, (unsigned long long)key);
        std::ifstream f(path, std::ios::binary);
        if (f && f.peek() != std::ifstream::traits_type::eof()) continue;
        todo.push_back({j, std::string(file) + " : " + j.entry});
    }
    if (todo.empty()) return true;

    const int total = (int)todo.size();
    unsigned threads = std::thread::hardware_concurrency();
    if (threads == 0) threads = 2;
    threads = std::min<unsigned>(std::max(1u, threads / 2u), std::min<unsigned>(3u, (unsigned)total));
    logf("renderer: compiling %d shaders across %u worker threads...", total, threads);

    compilingShaders_ = true;
    std::atomic<int> nextIdx{0};
    std::atomic<int> doneCount{0};
    std::mutex statusMtx;
    std::string activeLabel = todo[0].label;

    std::vector<std::thread> workers;
    workers.reserve(threads);
    for (unsigned t = 0; t < threads; ++t) {
        workers.emplace_back([&]() {
            for (;;) {
                int i = nextIdx.fetch_add(1);
                if (i >= total) break;
                {
                    std::lock_guard<std::mutex> lk(statusMtx);
                    activeLabel = todo[(size_t)i].label;
                }
                std::vector<uint8_t> out;
                std::string localErr;
                if (compile(todo[(size_t)i].job.src, todo[(size_t)i].job.entry, todo[(size_t)i].job.profile, out, localErr) && !out.empty()) {
                    const char* file = blockName(todo[(size_t)i].job.src);
                    std::string full = std::string("#line 1 \"kCommon.hlsl\"\n") + shaders::kCommon + "\n#line 1 \"" + file + "\"\n" + todo[(size_t)i].job.src;
                    uint64_t key = fnv(full.c_str(), todo[(size_t)i].job.entry, todo[(size_t)i].job.profile);
                    std::lock_guard<std::mutex> lk(precompiledMtx_);
                    precompiled_[key] = std::move(out);
                }
                doneCount.fetch_add(1);
            }
        });
    }

    Ui loadUi;
    Input dummyIn;
    float smoothFrac = 0.0f;
    while (doneCount.load() < total) {
        if (hwnd_) {
            MSG msg;
            while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    PostQuitMessage(0);
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageA(&msg);
            }
        }
        int done = doneCount.load();
        float targetFrac = (float)done / (float)total;
        smoothFrac += (targetFrac - smoothFrac) * 0.25f;
        if (done == total) smoothFrac = 1.0f;

        std::string curLbl;
        {
            std::lock_guard<std::mutex> lk(statusMtx);
            curLbl = activeLabel;
        }

        if (backRtv_ && swap_ && shUi_.vs && shUi_.ps && fontSrv_) {
            const float bg[4] = {0.047f, 0.063f, 0.086f, 1.0f};
            ctx_->ClearRenderTargetView(backRtv_.get(), bg);
            D3D11_VIEWPORT vp{0, 0, (float)width_, (float)height_, 0, 1};
            ctx_->RSSetViewports(1, &vp);
            ID3D11RenderTargetView* back = backRtv_.get();
            ctx_->OMSetRenderTargets(1, &back, nullptr);

            loadUi.begin(width_, height_, dummyIn, 0.016f);
            float W = (float)loadUi.width(), H = (float)loadUi.height(), s = (float)loadUi.scale();
            int sm = std::max(1, (int)s - 1);

            float cardW = std::min(W - 40 * s, 420 * s);
            float cx = W * 0.5f;
            float topY = H * 0.36f;
            if (sinkLogoSrv_) {
                float lw = std::min(cardW * 0.55f, 180 * s);
                float lh = lw * ((float)kSinkLogoH / (float)kSinkLogoW);
                loadUi.logo(cx - lw * 0.5f, topY - lh - 18 * s, lw, lh, 1.0f);
            }
            loadUi.rect(cx - 48 * s, topY - 8 * s, 96 * s, std::max(2.0f, s), col::rgba(232, 122, 36, 255));
            loadUi.textCentered(cx, topY, "PREPARING SHADERS", col::White, (int)s * 2);
            loadUi.textCentered(cx, topY + 22 * s, "First-time setup across all CPU cores", col::rgba(170, 182, 198, 255), sm);

            float barW = cardW, barH = 12 * s;
            float bx = cx - barW * 0.5f, by = topY + 44 * s;
            loadUi.rect(bx, by, barW, barH, col::rgba(20, 26, 35, 255));
            loadUi.rect(bx, by, barW * std::clamp(smoothFrac, 0.02f, 1.0f), barH, col::rgba(232, 122, 36, 255));
            loadUi.frame(bx, by, barW, barH, std::max(1.0f, s * 0.5f), col::rgba(70, 82, 98, 255));

            char pct[16];
            std::snprintf(pct, sizeof(pct), "%d%%", (int)(smoothFrac * 100.0f + 0.5f));
            loadUi.textCentered(cx, by + barH + 10 * s,
                                std::string("Compiling ") + std::to_string(done) + " / " + std::to_string(total) + "  (" + pct + ")  -  " + curLbl,
                                col::rgba(210, 220, 232, 255), sm);
            loadUi.textCentered(cx, by + barH + 26 * s,
                                "Cached to disk after completion. Future launches start in under 1 second.",
                                col::rgba(118, 130, 146, 255), sm);

            float sc[4] = {(float)width_, (float)height_, 1.0f / width_, 1.0f / height_};
            D3D11_MAPPED_SUBRESOURCE m{};
            if (SUCCEEDED(ctx_->Map(cbUi_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
                std::memcpy(m.pData, sc, sizeof(sc));
                ctx_->Unmap(cbUi_.get(), 0);
            }
            ctx_->OMSetBlendState(bsAlpha_.get(), nullptr, 0xFFFFFFFF);
            ctx_->OMSetDepthStencilState(dsOff_.get(), 0);
            ctx_->RSSetState(rsNoCull_.get());
            ctx_->IASetInputLayout(shUi_.il.get());
            ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx_->VSSetShader(shUi_.vs.get(), nullptr, 0);
            ID3D11ShaderResourceView* fs = fontSrv_.get();
            ID3D11SamplerState* ss = sampLinear_.get();
            ctx_->PSSetShaderResources(0, 1, &fs);
            ctx_->PSSetSamplers(1, 1, &ss);
            ID3D11Buffer* cbs = cbUi_.get();
            ctx_->VSSetConstantBuffers(2, 1, &cbs);
            const auto& uv = loadUi.vertices();
            if (!uv.empty()) {
                dynamicUpload(uiVB_, uiCap_, D3D11_BIND_VERTEX_BUFFER, uv.data(), (UINT)(uv.size() * sizeof(UiVertex)));
                ctx_->PSSetShader(shUi_.ps.get(), nullptr, 0);
                UINT us = sizeof(UiVertex), z = 0;
                ID3D11Buffer* ub = uiVB_.get();
                ctx_->IASetVertexBuffers(0, 1, &ub, &us, &z);
                ctx_->Draw((UINT)uv.size(), 0);
            }
            drawUiLogos(loadUi);
            swap_->Present(1, 0);
            Sleep(8);
        } else {
            Sleep(16);
        }
    }
    for (auto& w : workers) w.join();
    compilingShaders_ = false;
    return true;
}

bool Renderer::init(HWND hwnd, int w, int h, Settings& settings, std::string& err, bool wantRayDream, bool devMode) {
    devMode_ = devMode;
    wantRayDream_ = devMode ? false : wantRayDream;
    hwnd_ = hwnd;
    settings_ = &settings;
    refreshVideo();
    width_ = std::max(1, w);
    height_ = std::max(1, h);
    const char* dlls[] = {"d3dcompiler_47.dll", "d3dcompiler_46.dll", "d3dcompiler_43.dll"};
    for (const char* d : dlls) {
        HMODULE m = LoadLibraryA(d);
        if (m) {
            compiler_ = m;
            compileFn_ = (void*)GetProcAddress(m, "D3DCompile");
            if (compileFn_) { logf("renderer: using %s", d); break; }
        }
    }
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = (UINT)width_;
    sd.BufferDesc.Height = (UINT)height_;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = E_FAIL;
    Com<IDXGIAdapter> prefAdapter;
    {
        Com<IDXGIFactory6> fac6;
        if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory6), (void**)fac6.put()))) {
            for (UINT idx = 0; ; ++idx) {
                Com<IDXGIAdapter1> cand;
                if (FAILED(fac6->EnumAdapterByGpuPreference(idx, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                            __uuidof(IDXGIAdapter1), (void**)cand.put())))
                    break;
                DXGI_ADAPTER_DESC1 desc{};
                if (SUCCEEDED(cand->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && desc.VendorId != 0x1414) {
                    cand->QueryInterface(__uuidof(IDXGIAdapter), (void**)prefAdapter.put());
                    break;
                }
            }
        }
        if (!prefAdapter) {
            Com<IDXGIFactory1> fac1;
            if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)fac1.put()))) {
                for (UINT idx = 0; ; ++idx) {
                    Com<IDXGIAdapter1> cand;
                    if (FAILED(fac1->EnumAdapters1(idx, cand.put()))) break;
                    DXGI_ADAPTER_DESC1 desc{};
                    if (SUCCEEDED(cand->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && desc.VendorId != 0x1414) {
                        cand->QueryInterface(__uuidof(IDXGIAdapter), (void**)prefAdapter.put());
                        break;
                    }
                }
            }
        }
    }
    for (int attempt = 0; attempt < 4 && FAILED(hr); ++attempt) {
        D3D_DRIVER_TYPE type = attempt < 2 ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP;
        // attempts 0/2 ask for 11_1 first; runtimes without 11_1 reject it with E_INVALIDARG
        const D3D_FEATURE_LEVEL* lv = (attempt % 2 == 0) ? levels : levels + 1;
        UINT nlv = devMode_ ? ((attempt % 2 == 0) ? 4 : 3) : ((attempt % 2 == 0) ? 2 : 1);
        IDXGIAdapter* ad = (attempt < 2 && prefAdapter) ? prefAdapter.get() : nullptr;
        D3D_DRIVER_TYPE dt = ad ? D3D_DRIVER_TYPE_UNKNOWN : type;
        hr = D3D11CreateDeviceAndSwapChain(ad, dt, nullptr, 0, lv, nlv, D3D11_SDK_VERSION, &sd, swap_.put(), dev_.put(),
                                           &level_, ctx_.put());
        if (FAILED(hr) && attempt == 1) {
            logf("renderer: hardware %s init failed (hr=0x%08lx), falling back to WARP", devMode_ ? "DX10/11" : "DX11", (unsigned long)hr);
        }
        if (SUCCEEDED(hr)) warp_ = type == D3D_DRIVER_TYPE_WARP;
    }
    if (FAILED(hr)) {
        char b[128];
        std::snprintf(b, sizeof(b), "Direct3D 11 (feature level 11_0) is not available (0x%08lx).", (unsigned long)hr);
        err = b;
        return false;
    }
    {
        IDXGIDevice* dxgiDev = nullptr;
        if (SUCCEEDED(dev_->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev))) {
            IDXGIAdapter* ad = nullptr;
            if (SUCCEEDED(dxgiDev->GetAdapter(&ad))) {
                DXGI_ADAPTER_DESC desc;
                if (SUCCEEDED(ad->GetDesc(&desc))) {
                    char name[128];
                    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
                    adapter_ = name;
                    logf("renderer: %s, %u MB VRAM, feature level %s%s", name, (unsigned)(desc.DedicatedVideoMemory >> 20),
                         level_ == D3D_FEATURE_LEVEL_11_1 ? "11_1" : (level_ == D3D_FEATURE_LEVEL_11_0 ? "11_0" : (level_ == D3D_FEATURE_LEVEL_10_1 ? "10_1" : "10_0")), warp_ ? " (WARP software renderer)" : "");
                    if (warp_) logf("renderer: WARP software mode active - scaling down heavy texture packs to protect system RAM");
                    if (wantRayDream_ && !warp_) {
                        uint64_t luid64 = 0;
                        std::memcpy(&luid64, &desc.AdapterLuid, sizeof(LUID));
                        initRayDream(luid64);
                    }
                }
                IDXGIFactory* fac = nullptr;
                if (SUCCEEDED(ad->GetParent(__uuidof(IDXGIFactory), (void**)&fac))) {
                    fac->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
                    fac->Release();
                }
                ad->Release();
            }
            dxgiDev->Release();
        }
    }
    // states
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_BACK;
    rd.FrontCounterClockwise = TRUE;   // meshes are CCW seen from outside
    rd.DepthClipEnable = TRUE;
    rd.MultisampleEnable = TRUE;
    dev_->CreateRasterizerState(&rd, rsSolid_.put());
    rd.CullMode = D3D11_CULL_NONE;
    dev_->CreateRasterizerState(&rd, rsNoCull_.put());
    rd.FillMode = D3D11_FILL_WIREFRAME;
    dev_->CreateRasterizerState(&rd, rsWire_.put());
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_BACK;
    rd.DepthBias = -200;                  // reverse-Z: negative pushes LOD boxes behind coplanar voxels
    rd.SlopeScaledDepthBias = -2.0f;
    dev_->CreateRasterizerState(&rd, rsSolidBias_.put());
    rd.DepthBias = -120;                  // reverse-Z: coarse terrain sits behind coplanar voxel building floors
    rd.SlopeScaledDepthBias = -1.5f;
    dev_->CreateRasterizerState(&rd, rsTerrainBias_.put());
    rd.DepthBias = -55;                   // reverse-Z: fine near-terrain sits over coarse terrain, behind voxel floors
    rd.SlopeScaledDepthBias = -1.0f;
    dev_->CreateRasterizerState(&rd, rsNearTerrainBias_.put());
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;   // reverse-Z
    dev_->CreateDepthStencilState(&dd, dsWrite_.put());
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dev_->CreateDepthStencilState(&dd, dsRead_.put());
    dd.DepthEnable = FALSE;
    dev_->CreateDepthStencilState(&dd, dsOff_.put());
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev_->CreateBlendState(&bd, bsOpaque_.put());
    auto& rt = bd.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
    rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = D3D11_BLEND_ONE;
    rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    dev_->CreateBlendState(&bd, bsAlpha_.put());
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_ONE;
    rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
    rt.DestBlendAlpha = D3D11_BLEND_ONE;
    dev_->CreateBlendState(&bd, bsAdd_.put());

    D3D11_SAMPLER_DESC smp{};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    dev_->CreateSamplerState(&smp, sampPoint_.put());
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    dev_->CreateSamplerState(&smp, sampLinear_.put());
    // shaders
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
    const D3D11_INPUT_ELEMENT_DESC ilWater[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    const D3D11_INPUT_ELEMENT_DESC ilCube[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"IPOS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IROT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 12, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IHALF", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 28, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"ICOLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 40, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IFLAGS", 0, DXGI_FORMAT_R32_UINT, 1, 44, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    const D3D11_INPUT_ELEMENT_DESC ilParticle[] = {
        {"IPOSSIZE", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IDIRROT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"ICOLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IFLAGS", 0, DXGI_FORMAT_R32_UINT, 0, 36, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    const D3D11_INPUT_ELEMENT_DESC ilLod[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R8G8B8A8_SNORM, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    const D3D11_INPUT_ELEMENT_DESC ilUi[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    double t0 = nowSeconds();
    cbUi_ = makeBuffer(16, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
    {
        std::vector<uint8_t> atlas;
        buildFontAtlas(atlas);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = kFontAtlasW;
        td.Height = kFontAtlasH;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA srd{atlas.data(), kFontAtlasW, 0};
        dev_->CreateTexture2D(&td, &srd, fontTex_.put());
        dev_->CreateShaderResourceView(fontTex_.get(), nullptr, fontSrv_.put());
    }
    if (!makeShader(shUi_, shaders::kUi, "VSMain", "PSMain", ilUi, 3, err)) return false;
    if (swap_) {
        ID3D11Texture2D* back = nullptr;
        if (SUCCEEDED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)) && back) {
            dev_->CreateRenderTargetView(back, nullptr, backRtv_.put());
            back->Release();
        }
        std::string logoErr;
        if (makePixel(psUiLogo_, shaders::kUi, "PSLogo", logoErr)) {
            std::vector<uint8_t> rgba(kSinkLogoRawSize);
            mz_ulong outLen = (mz_ulong)rgba.size();
            if (mz_uncompress(rgba.data(), &outLen, kSinkLogoZlib, (mz_ulong)kSinkLogoZlibSize) == MZ_OK &&
                outLen == kSinkLogoRawSize) {
                D3D11_TEXTURE2D_DESC td{};
                td.Width = (UINT)kSinkLogoW;
                td.Height = (UINT)kSinkLogoH;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_IMMUTABLE;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA sd{rgba.data(), (UINT)(kSinkLogoW * 4), 0};
                if (SUCCEEDED(dev_->CreateTexture2D(&td, &sd, sinkLogoTex_.put()))) {
                    dev_->CreateShaderResourceView(sinkLogoTex_.get(), nullptr, sinkLogoSrv_.put());
                }
            }
        }
    }
    precompileShaders(err);
    if (!makeShader(shVoxel_, shaders::kVoxel, "VSMain", "PSMain", ilVoxel, 4, err)) return false;
    if (!makeShader(shTerrain_, shaders::kTerrain, "VSMain", "PSMain", ilTerrain, 3, err)) return false;
    if (!makeShader(shSky_, shaders::kSky, "VSMain", "PSMain", nullptr, 0, err)) return false;
    if (!makeShader(shWater_, shaders::kWater, "VSMain", "PSMain", ilWater, 1, err)) return false;
    D3D11_INPUT_ELEMENT_DESC ilWaterDyn[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    if (!makeShader(shWaterDyn_, shaders::kWater, "VSMainDyn", "PSMainDyn", ilWaterDyn, 3, err)) return false;
    if (!makeShader(shCube_, shaders::kCube, "VSMain", "PSMain", ilCube, 7, err)) return false;
    if (!makeShader(shParticle_, shaders::kParticle, "VSMain", "PSMain", ilParticle, 4, err)) return false;
    if (!makeShader(shSmoke_, shaders::kSmoke, "VSMain", "PSMain", ilParticle, 4, err)) return false;
    if (!makePixel(psSmokeResolve_, shaders::kSmoke, "PSSmokeResolve", err)) return false;
    if (!makeShader(shLod_, shaders::kLod, "VSMain", "PSMain", ilLod, 3, err)) return false;
    {
        std::vector<uint8_t> vs;
        if (!compile(shaders::kPost, "VSFull", "vs_5_0", vs, err)) return false;
        dev_->CreateVertexShader(vs.data(), vs.size(), nullptr, vsFull_.put());
        if (!makePixel(psTonemap_, shaders::kPost, "PSTonemap", err)) return false;
        if (!makePixel(psCopy_, shaders::kPost, "PSCopy", err)) return false;
        // Generate 64x64 tiled isotropic blue-noise texture via energy-minimizing swaps
        {
            uint8_t bn[64 * 64];
            float val[4096];
            uint32_t rngS = 0x12345678u;
            auto rnd = [&]() -> uint32_t { rngS = rngS * 1664525u + 1013904223u; return rngS; };
            for (int i = 0; i < 4096; ++i) val[i] = (i + 0.5f) / 4096.0f;
            for (int i = 4095; i > 0; --i) std::swap(val[i], val[rnd() % (uint32_t)(i + 1)]);
            auto energy = [&](int idx) -> float {
                int x = idx & 63, y = idx >> 6;
                float v = val[idx], e = 0.0f;
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        if (!dx && !dy) continue;
                        float d2 = (float)(dx * dx + dy * dy);
                        float nv = val[((y + dy) & 63) * 64 + ((x + dx) & 63)];
                        e += std::exp(-d2 * 0.45f) * (1.0f - std::fabs(v - nv));
                    }
                }
                return e;
            };
            for (int it = 0; it < 24000; ++it) {
                int a = (int)(rnd() & 4095u), b = (int)(rnd() & 4095u);
                if (a == b) continue;
                float before = energy(a) + energy(b);
                std::swap(val[a], val[b]);
                float after = energy(a) + energy(b);
                if (after > before) std::swap(val[a], val[b]);
            }
            for (int i = 0; i < 4096; ++i)
                bn[i] = (uint8_t)std::clamp((int)(val[i] * 255.0f), 1, 254);
            D3D11_TEXTURE2D_DESC btd{};
            btd.Width = 64; btd.Height = 64; btd.MipLevels = 1; btd.ArraySize = 1;
            btd.Format = DXGI_FORMAT_R8_UNORM; btd.SampleDesc.Count = 1;
            btd.Usage = D3D11_USAGE_IMMUTABLE; btd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA bsd{bn, 64, 0};
            if (SUCCEEDED(dev_->CreateTexture2D(&btd, &bsd, blueNoiseTex_.put())))
                dev_->CreateShaderResourceView(blueNoiseTex_.get(), nullptr, blueNoiseSrv_.put());
        }

        if (!devMode_) {
            if (!makePixel(psResolveDepth_, shaders::kResolveDepth, "PSResolveDepth", err)) return false;
            optionalFx(makePixel(psFxaa_, shaders::kPost, "PSFxaa", err), fx_.fxaa, "FXAA", "anti-aliasing off", err);
        } else {
            fx_.fxaa = false;
        }
    }
    if (!initPhase4(err)) return false;
    if (!initPhase5(err)) return false;
    if (!initWeather(err)) return false;
    if (!initMaterialTextures(err)) return false;
    refreshVideo();
#ifdef SINK_DEV_EDITION
    if (hwnd_) SetWindowTextA(hwnd_, devMode_ ? "SINK Development [Dev Test Mode - DX10]" : "SINK Development");
#else
    if (hwnd_) SetWindowTextA(hwnd_, devMode_ ? "SINK [Dev Test Mode - DX10]" : "SINK");
#endif
    logf("renderer: shaders ready in %.2fs%s", nowSeconds() - t0, fxDisabled_.empty() ? "" : " (some optional effects disabled, see above)");
    cbFrame_ = makeBuffer(sizeof(FrameCB), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
    cbPalette_ = makeBuffer(256 * 16, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DEFAULT, nullptr);
    // unit cube (CCW from outside)
    {
        struct V { float p[3], n[3]; };
        std::vector<V> v;
        std::vector<uint16_t> idx;
        const float N[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (int f = 0; f < 6; ++f) {
            int a = f / 2, u = (a + 1) % 3, w = (a + 2) % 3;
            float s = N[f][a];
            uint16_t base = (uint16_t)v.size();
            const float cu[4] = {-1, 1, 1, -1}, cw[4] = {-1, -1, 1, 1};
            for (int c = 0; c < 4; ++c) {
                V x{};
                x.p[a] = s;
                x.p[u] = cu[c];
                x.p[w] = cw[c];
                x.n[0] = N[f][0]; x.n[1] = N[f][1]; x.n[2] = N[f][2];
                v.push_back(x);
            }
            if (s > 0) idx.insert(idx.end(), {base, (uint16_t)(base + 1), (uint16_t)(base + 2), base, (uint16_t)(base + 2), (uint16_t)(base + 3)});
            else idx.insert(idx.end(), {base, (uint16_t)(base + 2), (uint16_t)(base + 1), base, (uint16_t)(base + 3), (uint16_t)(base + 2)});
        }
        cubeVB_ = makeBuffer((UINT)(v.size() * sizeof(V)), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, v.data());
        cubeIB_ = makeBuffer((UINT)(idx.size() * 2), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, idx.data());
    }
    buildWater(vid_.waterQuality);
    // geometry pool
    vAlloc_.init(4u << 20);
    iAlloc_.init(12u << 20);
    poolVB_ = makeBuffer(vAlloc_.capacity() * 8, D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_DEFAULT, nullptr);
    poolIB_ = makeBuffer(iAlloc_.capacity() * 4, D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_DEFAULT, nullptr);
    if (!poolVB_ || !poolIB_) { err = "out of video memory for the voxel geometry pool"; return false; }
    if (!createTargets(err)) return false;
    return true;
}

bool Renderer::createTargets(std::string& err) {
    backRtv_.reset();
    hdrTex_.reset(); hdrRtv_.reset(); hdrSrv_.reset();
    ldrTex_.reset(); ldrRtv_.reset(); ldrSrv_.reset();
    depthTex_.reset(); dsv_.reset();
    hdrMsaaTex_.reset(); hdrMsaaRtv_.reset();
    depthMsaaTex_.reset(); depthMsaaDsv_.reset(); depthMsaaSrv_.reset();
    ID3D11Texture2D* back = nullptr;
    if (FAILED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back))) { err = "GetBuffer failed"; return false; }
    dev_->CreateRenderTargetView(back, nullptr, backRtv_.put());
    back->Release();
    resScale_ = std::clamp(vid_.resolutionScale, 25, 100);
    sceneW_ = std::max(1, width_ * resScale_ / 100);
    sceneH_ = std::max(1, height_ * resScale_ / 100);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = (UINT)sceneW_;
    td.Height = (UINT)sceneH_;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, hdrTex_.put()))) { err = "could not create the HDR target"; return false; }
    dev_->CreateRenderTargetView(hdrTex_.get(), nullptr, hdrRtv_.put());
    dev_->CreateShaderResourceView(hdrTex_.get(), nullptr, hdrSrv_.put());
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    dev_->CreateTexture2D(&td, nullptr, ldrTex_.put());
    dev_->CreateRenderTargetView(ldrTex_.get(), nullptr, ldrRtv_.put());
    dev_->CreateShaderResourceView(ldrTex_.get(), nullptr, ldrSrv_.put());
    td.Format = DXGI_FORMAT_R32_TYPELESS;   // typeless so it can be copied for the post passes
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, depthTex_.put()))) { err = "could not create the depth buffer"; return false; }
    D3D11_DEPTH_STENCIL_VIEW_DESC dvd{};
    dvd.Format = DXGI_FORMAT_D32_FLOAT;
    dvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    dev_->CreateDepthStencilView(depthTex_.get(), &dvd, dsv_.put());
    // Offscreen screen-door smoke target + depth buffer (resolved via PSSmokeResolve)
    smokeTex_.reset(); smokeRtv_.reset(); smokeSrv_.reset();
    smokeDepthTex_.reset(); smokeDsv_.reset();
    {
        D3D11_TEXTURE2D_DESC std{};
        std.Width = (UINT)sceneW_; std.Height = (UINT)sceneH_; std.MipLevels = 1; std.ArraySize = 1;
        std.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; std.SampleDesc.Count = 1;
        std.Usage = D3D11_USAGE_DEFAULT; std.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (SUCCEEDED(dev_->CreateTexture2D(&std, nullptr, smokeTex_.put()))) {
            dev_->CreateRenderTargetView(smokeTex_.get(), nullptr, smokeRtv_.put());
            dev_->CreateShaderResourceView(smokeTex_.get(), nullptr, smokeSrv_.put());
        }
        std.Format = DXGI_FORMAT_D32_FLOAT; std.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (SUCCEEDED(dev_->CreateTexture2D(&std, nullptr, smokeDepthTex_.put()))) {
            dev_->CreateDepthStencilView(smokeDepthTex_.get(), nullptr, smokeDsv_.put());
        }
    }
    msaaSamples_ = 1;
    wantMsaa_ = 1; // TAA (antiAliasing >= 2) uses single-sample + subpixel jitter + renderTaa()
    if (wantMsaa_ > 1) {
        for (int cand : {8, 4, 2}) {
            UINT qCol = 0, qDep = 0;
            dev_->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, (UINT)cand, &qCol);
            dev_->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT, (UINT)cand, &qDep);
            if (qCol == 0 || qDep == 0) continue;
            D3D11_TEXTURE2D_DESC mtd{};
            mtd.Width = (UINT)sceneW_; mtd.Height = (UINT)sceneH_; mtd.MipLevels = 1; mtd.ArraySize = 1;
            mtd.SampleDesc.Count = (UINT)cand; mtd.SampleDesc.Quality = 0; mtd.Usage = D3D11_USAGE_DEFAULT;
            mtd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; mtd.BindFlags = D3D11_BIND_RENDER_TARGET;
            bool ok = SUCCEEDED(dev_->CreateTexture2D(&mtd, nullptr, hdrMsaaTex_.put())) &&
                      SUCCEEDED(dev_->CreateRenderTargetView(hdrMsaaTex_.get(), nullptr, hdrMsaaRtv_.put()));
            mtd.Format = DXGI_FORMAT_R32_TYPELESS; mtd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
            ok = ok && SUCCEEDED(dev_->CreateTexture2D(&mtd, nullptr, depthMsaaTex_.put()));
            if (ok) {
                D3D11_DEPTH_STENCIL_VIEW_DESC mdvd{};
                mdvd.Format = DXGI_FORMAT_D32_FLOAT; mdvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
                D3D11_SHADER_RESOURCE_VIEW_DESC msvd{};
                msvd.Format = DXGI_FORMAT_R32_FLOAT; msvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
                ok = SUCCEEDED(dev_->CreateDepthStencilView(depthMsaaTex_.get(), &mdvd, depthMsaaDsv_.put())) &&
                     SUCCEEDED(dev_->CreateShaderResourceView(depthMsaaTex_.get(), &msvd, depthMsaaSrv_.put()));
            }
            if (ok) { msaaSamples_ = cand; logf("renderer: MSAA %dx enabled (%dx%d)", cand, sceneW_, sceneH_); break; }
            hdrMsaaTex_.reset(); hdrMsaaRtv_.reset(); depthMsaaTex_.reset(); depthMsaaDsv_.reset(); depthMsaaSrv_.reset();
            logf("renderer: MSAA %dx target creation failed, trying lower", cand);
        }
    }
    if (cbPass_) createPhase4Targets();
    return true;
}

void Renderer::resolveMsaa(ID3D11Texture2D* dstColor) {
    if (msaaSamples_ > 1) {
        ctx_->ResolveSubresource(dstColor, 0, hdrMsaaTex_.get(), 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        fullscreen(psResolveDepth_.get(), depthCopyRtv_.get(), sceneW_, sceneH_, {depthMsaaSrv_.get()});
    } else {
        ctx_->CopyResource(depthCopyTex_.get(), depthTex_.get());
        ctx_->CopyResource(dstColor, hdrTex_.get());
    }
}

void Renderer::resize(int w, int h) {
    if (!swap_ || w <= 0 || h <= 0) return;
    if (w == width_ && h == height_) return;
    width_ = w;
    height_ = h;
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    backRtv_.reset();
    hdrRtv_.reset(); ldrRtv_.reset(); dsv_.reset();
    ctx_->Flush();
    swap_->ResizeBuffers(0, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, 0);
    if (compilingShaders_) {
        ID3D11Texture2D* back = nullptr;
        if (SUCCEEDED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)) && back) {
            dev_->CreateRenderTargetView(back, nullptr, backRtv_.put());
            back->Release();
        }
        return;
    }
    std::string err;
    if (!createTargets(err)) logf("renderer: resize failed: %s", err.c_str());
}

void Renderer::shutdown() {
    shutdownRayDream();
    if (ctx_) { ctx_->ClearState(); ctx_->Flush(); }
    chunks_.clear();
    bodies_.clear();
    tiles_.clear();
    if (compiler_) { FreeLibrary((HMODULE)compiler_); compiler_ = nullptr; compileFn_ = nullptr; }
}

// --------------------------------------------------------------- the pool --

void Renderer::ensurePool(uint32_t verts, uint32_t idx) {
    auto growBuf = [&](Com<ID3D11Buffer>& buf, RangeAlloc& a, uint32_t need, UINT elem, UINT bind) {
        uint32_t newCap = std::max(a.capacity() + a.capacity() / 2, a.capacity() + need * 2);
        Com<ID3D11Buffer> nb = makeBuffer(newCap * elem, bind, D3D11_USAGE_DEFAULT, nullptr);
        if (!nb) return;
        D3D11_BOX box{0, 0, 0, a.capacity() * elem, 1, 1};
        ctx_->CopySubresourceRegion(nb.get(), 0, 0, 0, 0, buf.get(), 0, &box);
        buf = std::move(nb);
        logf("renderer: voxel pool grown to %u elements", newCap);
        a.grow(newCap);
    };
    uint32_t off;
    if (!vAlloc_.alloc(verts, off)) growBuf(poolVB_, vAlloc_, verts, 8, D3D11_BIND_VERTEX_BUFFER);
    else vAlloc_.release(off, verts);
    if (!iAlloc_.alloc(idx, off)) growBuf(poolIB_, iAlloc_, idx, 4, D3D11_BIND_INDEX_BUFFER);
    else iAlloc_.release(off, idx);
}

bool Renderer::poolUpload(const MeshData& m, MeshGpu& g) {
    g = MeshGpu();
    if (m.idx.empty()) return true;
    uint32_t nv = (uint32_t)m.verts.size(), ni = (uint32_t)m.idx.size();
    if (!vAlloc_.alloc(nv, g.vOff) || !iAlloc_.alloc(ni, g.iOff)) {
        ensurePool(nv, ni);
        g = MeshGpu();
        if (!vAlloc_.alloc(nv, g.vOff)) return false;
        if (!iAlloc_.alloc(ni, g.iOff)) { vAlloc_.release(g.vOff, nv); return false; }
    }
    g.vCount = nv;
    g.iCount = ni;
    g.opaque = m.opaqueIndexCount;
    D3D11_BOX vb{g.vOff * 8, 0, 0, (g.vOff + nv) * 8, 1, 1};
    ctx_->UpdateSubresource(poolVB_.get(), 0, &vb, m.verts.data(), 0, 0);
    D3D11_BOX ib{g.iOff * 4, 0, 0, (g.iOff + ni) * 4, 1, 1};
    ctx_->UpdateSubresource(poolIB_.get(), 0, &ib, m.idx.data(), 0, 0);
    return true;
}

void Renderer::poolFree(MeshGpu& g) {
    if (g.vCount) vAlloc_.release(g.vOff, g.vCount);
    if (g.iCount) iAlloc_.release(g.iOff, g.iCount);
    g = MeshGpu();
}

// ------------------------------------------------------------ world setup --

void Renderer::setWorld(Simulation* sim, Props* props, Interiors* interiors) {
    // Release GPU caches from any previous map before binding the new Simulation
    for (auto& kv : chunks_) poolFree(kv.second);
    chunks_.clear();
    chunkOrigin_.clear();
    if (rdCtx_ && rdClearWorld_) rdClearWorld_(rdCtx_);
    bodies_.clear();
    for (auto& m : propMeshes_) poolFree(m);
    propMeshes_.clear();
    propMeshVer_.clear();
    propsRef_ = nullptr;
    for (auto& m : furnMeshes_) poolFree(m);
    furnMeshes_.clear();
    furnMeshGen_ = 0;
    tiles_.clear();
    farTerrain_ = TileGpu();
    lodVB_.reset();
    lodIB_.reset();
    lodIBCap_ = 0;
    lodIdx_ = 0;
    lodRuns_.clear();
    lodRegionHash_ = 0;
    lodNextUpdate_ = 0;
    terrHTex_.reset();
    terrHSrv_.reset();
    terrSTex_.reset();
    terrSSrv_.reset();
    terrN_ = 0;

    sim_ = sim;
    props_ = props;
    interiors_ = interiors;
    if (!sim) return;
    const world::World& W = sim->data();
    float pal[256][4];
    for (int i = 0; i < 256; ++i) {
        const auto& p = W.palette[i];
        pal[i][0] = std::pow(p.r / 255.0f, 2.2f);
        pal[i][1] = std::pow(p.g / 255.0f, 2.2f);
        pal[i][2] = std::pow(p.b / 255.0f, 2.2f);
        uint32_t f = p.flags & 15u;
        if (p.emissive > 0) f |= 4u;
        // bits 4-5: how rain wets the surface (0 sealed metal / glass, 1 painted / glazed, 2 porous)
        uint32_t porous = 2;
        switch (p.material) {
        case world::MAT_GLASS: case world::MAT_STEEL: case world::MAT_METAL_SHEET: case world::MAT_PIPE_STEEL:
        case world::MAT_STEEL_TUBE: case world::MAT_LIGHT: case world::MAT_WATER_DECOR: case world::MAT_CRUDE_OIL:
        case world::MAT_FLAMMABLE_FUEL:
            porous = 0; break;
        case world::MAT_PLASTER: case world::MAT_ROOF_TILE: case world::MAT_TILE: case world::MAT_CERAMIC:
        case world::MAT_RUBBER_PLASTIC: case world::MAT_PLASTIC_CASING: case world::MAT_PLASTIC_THIN: case world::MAT_LAMINATE:
        case world::MAT_LEATHER: case world::MAT_WOOD_PANEL:
            porous = 1; break;
        default: break;   // concrete, brick, stone, asphalt, wood, soil, foundation, foliage, fabric...
        }
        f |= porous << 4;
        pal[i][3] = (float)f;
    }
    ctx_->UpdateSubresource(cbPalette_.get(), 0, nullptr, pal, 0, 0);
    for (int i = 0; i < 256; ++i) {
        rdPaletteCache_[i][0] = pal[i][0];
        rdPaletteCache_[i][1] = pal[i][1];
        rdPaletteCache_[i][2] = pal[i][2];
        rdPaletteCache_[i][3] = W.palette[i].emissive / 255.0f;
    }
    rdHasPalette_ = true;
    if (rdCtx_ && rdSetPalette_) rdSetPalette_(rdCtx_, &rdPaletteCache_[0][0]);
    if (props) {
        propsRef_ = props;
        propMeshes_.resize(props->templateCount());
        propMeshVer_.assign(props->templateCount(), 0);
        for (int t = 0; t < props->templateCount(); ++t) {
            propMeshVer_[t] = props->meshVersion(t);
            const MeshData& md = props->mesh(t);
            poolUpload(md, propMeshes_[t]);
            if (!md.verts.empty()) {
                Vec3 mn((float)md.verts[0].x, (float)md.verts[0].y, (float)md.verts[0].z);
                Vec3 mx = mn;
                for (const MeshVertex& v : md.verts) {
                    Vec3 p((float)v.x, (float)v.y, (float)v.z);
                    mn = Vec3(std::min(mn.x, p.x), std::min(mn.y, p.y), std::min(mn.z, p.z));
                    mx = Vec3(std::max(mx.x, p.x), std::max(mx.y, p.y), std::max(mx.z, p.z));
                }
                propMeshes_[t].bmin = mn;
                propMeshes_[t].bmax = mx;
                propMeshes_[t].hasBounds = true;
            }
        }
    }
    buildFarTerrain(sim);
    buildLod(sim);
}

// Water clipmap: concentric square rings, each level twice as coarse. Vertices are stored in
// level-grid units; the vertex shader snaps every level to its own grid (no swimming) and
// morphs the outer part of each level onto the next one (no cracks, no popping).
void Renderer::buildWater(int quality) {
    static const float s0[4] = {0.40f, 0.30f, 0.20f, 0.15f};
    static const int M[4] = {24, 32, 40, 48};
    int q = std::clamp(quality, 0, 3);
    waterMeshQ_ = q;
    waterS0_ = s0[q];
    waterM_ = (float)M[q];
    const int m = M[q];
    // enough levels to reach ~25 km
    waterLevels_ = 1;
    while (waterS0_ * std::ldexp(1.0f, waterLevels_ - 1) * m < 25000.0f && waterLevels_ < 20) ++waterLevels_;
    std::vector<float> v;
    std::vector<uint32_t> idx;
    const int W = 2 * m + 1;
    const int hole0 = -m / 2 + 1, hole1 = m / 2 - 1;   // quads always covered by the finer level
    for (int l = 0; l < waterLevels_; ++l) {
        uint32_t base = (uint32_t)(v.size() / 3);
        for (int j = -m; j <= m; ++j)
            for (int i = -m; i <= m; ++i) {
                v.push_back((float)i);
                v.push_back((float)j);
                v.push_back((float)l);
            }
        for (int j = -m; j < m; ++j)
            for (int i = -m; i < m; ++i) {
                if (l > 0 && i >= hole0 && i <= hole1 && j >= hole0 && j <= hole1) continue;
                uint32_t a = base + (uint32_t)((j + m) * W + (i + m)), b = a + 1, c = a + W, d = c + 1;
                idx.insert(idx.end(), {a, c, b, b, c, d});   // CCW from above, same diagonal as the morph
            }
    }
    waterVB_ = makeBuffer((UINT)(v.size() * 4), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, v.data());
    waterIB_ = makeBuffer((UINT)(idx.size() * 4), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, idx.data());
    waterIdx_ = (uint32_t)idx.size();
    logf("renderer: water clipmap %d levels, %.2f m finest spacing, %u triangles", waterLevels_, waterS0_, waterIdx_ / 3);
}

void Renderer::buildFarTerrain(Simulation* sim) {
    const world::Terrain& t = sim->data().terrain;
    const int step = 8;
    std::vector<TerrainVertex> v;
    std::vector<uint32_t> idx;
    int W = 0;
    for (int iz = 0; iz < t.n; iz += step) {
        int row = 0;
        for (int ix = 0; ix < t.n; ix += step) {
            TerrainVertex tv{};
            tv.x = t.originX + ix * t.spacing;
            tv.z = t.originZ + iz * t.spacing;
            tv.y = t.sampleHeight(ix, iz) - 0.6f;
            float hl = t.sampleHeight(ix - step, iz), hr = t.sampleHeight(ix + step, iz);
            float hd = t.sampleHeight(ix, iz - step), hu = t.sampleHeight(ix, iz + step);
            Vec3 n = normalize(Vec3(hl - hr, 2 * step * t.spacing, hd - hu));
            tv.nx = (int8_t)std::lround(n.x * 127); tv.ny = (int8_t)std::lround(n.y * 127); tv.nz = (int8_t)std::lround(n.z * 127);
            tv.surface = t.surface[(size_t)iz * t.n + ix];
            float wet = 1.0f - std::clamp((tv.y + 0.6f - t.seaLevel) / 1.6f, 0.0f, 1.0f);
            tv.wet = (uint8_t)(wet * 255);
            tv.pad0 = 255;   // far-mesh flag
            v.push_back(tv);
            ++row;
        }
        W = row;
    }
    int H = (int)v.size() / std::max(1, W);
    for (int j = 0; j + 1 < H; ++j)
        for (int i = 0; i + 1 < W; ++i) {
            uint32_t a = j * W + i, b = a + 1, c = a + W, d = c + 1;
            idx.insert(idx.end(), {a, c, b, b, c, d});
        }
    farTerrain_.vb = makeBuffer((UINT)(v.size() * sizeof(TerrainVertex)), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, v.data());
    farTerrain_.ib = makeBuffer((UINT)(idx.size() * 4), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, idx.data());
    farTerrain_.iCount = (uint32_t)idx.size();
}

void Renderer::buildLod(Simulation* sim) {
    const world::World& W = sim->data();
    struct LV { float p[3]; int8_t n[4]; uint8_t c[4]; };
    std::vector<LV> v;
    v.reserve(W.lodBoxes.size() * 24);
    lodRuns_.clear();
    lodRuns_.reserve(W.lodBoxes.size() + 256);
    const float kRegM = (float)(CH * world::kRegionChunks) * VS;  // 32.0 m per voxel region at 12.5 cm
    const int N[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (size_t b = 0; b < W.buildings.size(); ++b) {
        const world::Building& bd = W.buildings[b];
        for (uint32_t k = 0; k < bd.lodCount; ++k) {
            const world::LodBox& L = W.lodBoxes[bd.lodFirst + k];
            const auto& pe = W.palette[L.palette];
            float bmn[3] = {L.min[0] + 0.1f, L.min[1], L.min[2] + 0.1f};
            float bmx[3] = {L.max[0] - 0.1f, L.max[1] - 0.05f, L.max[2] - 0.1f};
            if (bmx[0] <= bmn[0] || bmx[1] <= bmn[1] || bmx[2] <= bmn[2]) continue;
            // Clip each LOD box to 64 m region boundaries so multi-region bridges/piers hide
            // their LOD cleanly over every loaded region while keeping distant spans visible.
            int rx0 = (int)std::floor(bmn[0] / kRegM);
            int rx1 = (int)std::floor((bmx[0] - 1e-4f) / kRegM);
            int rz0 = (int)std::floor(bmn[2] / kRegM);
            int rz1 = (int)std::floor((bmx[2] - 1e-4f) / kRegM);
            for (int rz = rz0; rz <= rz1; ++rz) {
                float z0 = std::max(bmn[2], rz * kRegM);
                float z1 = std::min(bmx[2], (rz + 1) * kRegM);
                if (z1 <= z0 + 0.05f) continue;
                for (int rx = rx0; rx <= rx1; ++rx) {
                    float x0 = std::max(bmn[0], rx * kRegM);
                    float x1 = std::min(bmx[0], (rx + 1) * kRegM);
                    if (x1 <= x0 + 0.05f) continue;
                    float mn[3] = {x0, bmn[1], z0};
                    float mx[3] = {x1, bmx[1], z1};
                    uint32_t firstVtx = (uint32_t)v.size();
                    for (int f = 0; f < 6; ++f) {
                        int a = f / 2, u = (a + 1) % 3, w = (a + 2) % 3;
                        bool pos = (f & 1) == 0;
                        LV q[4];
                        for (int c = 0; c < 4; ++c) {
                            q[c].p[a] = pos ? mx[a] : mn[a];
                            q[c].p[u] = (c == 1 || c == 2) ? mx[u] : mn[u];
                            q[c].p[w] = (c == 2 || c == 3) ? mx[w] : mn[w];
                            q[c].n[0] = (int8_t)(N[f][0] * 127); q[c].n[1] = (int8_t)(N[f][1] * 127);
                            q[c].n[2] = (int8_t)(N[f][2] * 127); q[c].n[3] = 0;
                            q[c].c[0] = pe.r; q[c].c[1] = pe.g; q[c].c[2] = pe.b; q[c].c[3] = 255;
                        }
                        if (pos) { v.push_back(q[0]); v.push_back(q[1]); v.push_back(q[2]); v.push_back(q[3]); }
                        else { v.push_back(q[0]); v.push_back(q[3]); v.push_back(q[2]); v.push_back(q[1]); }
                    }
                    lodRuns_.push_back({firstVtx, (uint32_t)v.size() - firstVtx, rx, rz});
                }
            }
        }
    }
    lodVB_ = makeBuffer((UINT)(v.size() * sizeof(LV)), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, v.data());
    lodIdx_ = 0;
    lodRegionHash_ = 1;   // force the first visibility pass
    logf("renderer: %zu region-clipped LOD boxes (%zu source) for %zu buildings", lodRuns_.size(), W.lodBoxes.size(), W.buildings.size());
}

void Renderer::updateLodVisibility(Simulation* sim) {
    double now = nowSeconds();
    if (now < lodNextUpdate_) return;
    lodNextUpdate_ = now + 0.5;
    VoxelWorld& V = sim->voxels();
    size_t hash = (size_t)V.stats().loadedRegions * 2654435761u + (size_t)V.stats().pendingRegions;
    if (hash == lodRegionHash_) return;
    lodRegionHash_ = hash;
    std::vector<uint32_t> idx;
    idx.reserve(lodRuns_.size() * 6);
    for (const LodQuadRun& r : lodRuns_) {
        if (V.regionLoaded(r.rx, r.rz)) continue;
        for (uint32_t vtx = r.firstVtx; vtx < r.firstVtx + r.countVtx; vtx += 4)
            idx.insert(idx.end(), {vtx, vtx + 1, vtx + 2, vtx, vtx + 2, vtx + 3});
    }
    lodIdx_ = (uint32_t)idx.size();
    if (lodIdx_) dynamicUpload(lodIB_, lodIBCap_, D3D11_BIND_INDEX_BUFFER, idx.data(), (UINT)(idx.size() * 4));
}

// -------------------------------------------------------- per-frame sync --

void Renderer::syncChunks(Simulation* sim) {
    for (uint64_t k : sim->renderRemovals()) {
        auto it = chunks_.find(k);
        if (it != chunks_.end()) { poolFree(it->second); chunks_.erase(it); chunkOrigin_.erase(k); }
        if (rdCtx_ && rdRemoveChunk_) rdRemoveChunk_(rdCtx_, k);
    }
    sim->renderRemovals().clear();
    auto& ups = sim->renderUploads();
    // Keep GPU uploads strictly time-bounded per frame so the Win32 message loop never stalls (prevents white-screen hangs).
    const bool burstLoad = (ups.size() > 256);
    int budget = burstLoad ? 96 : std::max(16, settings_->budget().maxRemeshPerFrame * 2);
    size_t n = std::min(ups.size(), (size_t)budget);
    const double syncDeadline = nowSeconds() + (burstLoad ? 0.010 : 0.003);
    size_t uploaded = 0;
    for (size_t i = 0; i < n; ++i) {
        if (i >= 8 && nowSeconds() > syncDeadline) break;
        uploaded = i + 1;
        ChunkMeshResult& r = ups[i];
        auto it = chunks_.find(r.key);
        if (it != chunks_.end()) poolFree(it->second);
        if (r.empty || r.render.idx.empty()) {
            if (it != chunks_.end()) { chunks_.erase(it); chunkOrigin_.erase(r.key); }
            if (rdCtx_ && rdRemoveChunk_) rdRemoveChunk_(rdCtx_, r.key);
            continue;
        }
        MeshGpu g;
        if (!poolUpload(r.render, g)) { logf("renderer: voxel pool exhausted"); continue; }
        chunks_[r.key] = g;
        const float cM = (float)CH * VS;
        Vec3 org(r.cx * cM, r.cy * cM, r.cz * cM);
        chunkOrigin_[r.key] = org;
        if (rdCtx_ && rdUpdateChunk_ && r.render.opaqueIndexCount >= 3) {
            rdUpdateChunk_(rdCtx_, r.key, reinterpret_cast<const uint16_t*>(r.render.verts.data()),
                           (uint32_t)r.render.verts.size(), r.render.idx.data(), r.render.opaqueIndexCount,
                           org.x, org.y, org.z, VS);
        }
    }
    ups.erase(ups.begin(), ups.begin() + (long)uploaded);
}

void Renderer::syncBodies(Simulation* sim) {
    Destruction& D = sim->destruction();
    std::vector<uint32_t> removed;
    D.takeRemovedBodies(removed);
    for (uint32_t id : removed) bodies_.erase(id);
    for (auto& kv : D.bodies()) {
        if (bodies_.count(kv.first)) continue;
        const MeshData& m = kv.second->mesh;
        BodyGpu g;
        if (!m.idx.empty()) {
            g.vb = makeBuffer((UINT)(m.verts.size() * 8), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, m.verts.data());
            g.ib = makeBuffer((UINT)(m.idx.size() * 4), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, m.idx.data());
            g.iCount = (uint32_t)m.idx.size();
            g.opaque = m.opaqueIndexCount;
        }
        bodies_[kv.first] = std::move(g);
    }
}

void Renderer::syncTerrain(Simulation* sim, const Vec3& cam) {
    TerrainSystem& T = sim->terrain();
    const float radius = std::clamp((float)vid_.farDistance * 0.4f, 300.0f, 700.0f);
    const float tileM = kTerrainTileCells * T.terrain().spacing;
    int tx0, tz0, tx1, tz1;
    T.tileOf(cam.x - radius, cam.z - radius, tx0, tz0);
    T.tileOf(cam.x + radius, cam.z + radius, tx1, tz1);
    int maxT = T.tilesPerSide() - 1;
    tx0 = std::max(0, tx0); tz0 = std::max(0, tz0); tx1 = std::min(maxT, tx1); tz1 = std::min(maxT, tz1);
    struct TileCand { int tx, tz, step; float d, x0, z0; uint64_t key; uint32_t ver; bool exists; };
    std::vector<TileCand> cands;
    for (int tz = tz0; tz <= tz1; ++tz)
        for (int tx = tx0; tx <= tx1; ++tx) {
            float x0, z0;
            T.tileOrigin(tx, tz, x0, z0);
            float cx = std::clamp(cam.x, x0, x0 + tileM), cz = std::clamp(cam.z, z0, z0 + tileM);
            float d = std::hypot(cx - cam.x, cz - cam.z);
            if (d > radius) continue;
            int step = d < 120 ? 1 : (d < 300 ? 2 : 4);
            uint64_t key = packVoxel(tx, 0, tz);
            uint32_t ver = T.tileVersion(tx, tz);
            auto it = tiles_.find(key);
            if (it != tiles_.end() && it->second.version == ver && it->second.step == step) continue;
            cands.push_back({tx, tz, step, d, x0, z0, key, ver, it != tiles_.end()});
        }
    std::sort(cands.begin(), cands.end(), [](const TileCand& a, const TileCand& b) { return a.d < b.d; });
    const int maxBuild = tiles_.empty() ? 1024 : 24;
    int built = 0;
    std::vector<TerrainVertex> v;
    std::vector<uint32_t> idx;
    for (const auto& c : cands) {
        if (built >= 8 && c.exists) continue;   // keep the old LOD a little longer
        if (built >= maxBuild) break;
        T.buildTileMesh(c.tx, c.tz, c.step, v, idx);
        TileGpu g;
        g.vb = makeBuffer((UINT)(v.size() * sizeof(TerrainVertex)), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, v.data());
        g.ib = makeBuffer((UINT)(idx.size() * 4), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, idx.data());
        g.iCount = (uint32_t)idx.size();
        g.version = c.ver;
        g.step = c.step;
        g.x0 = c.x0;
        g.z0 = c.z0;
        tiles_[c.key] = std::move(g);
        ++built;
    }
    // drop tiles that are far outside
    for (auto it = tiles_.begin(); it != tiles_.end();) {
        float cx = std::clamp(cam.x, it->second.x0, it->second.x0 + tileM), cz = std::clamp(cam.z, it->second.z0, it->second.z0 + tileM);
        if (std::hypot(cx - cam.x, cz - cam.z) > radius + 100.0f) it = tiles_.erase(it);
        else ++it;
    }
}

// ----------------------------------------------------------------- render --

static float halton(int i, int b) {
    float f = 1, r = 0;
    while (i > 0) { f /= (float)b; r += f * (i % b); i /= b; }
    return r;
}

void Renderer::updateFrameCB(const FrameData& f, Simulation* sim) {
    FrameCB cb{};
    // TAA jitter (sub-pixel offsets of the projection)
    Mat4 proj = f.proj;
    float jx = 0, jy = 0;
    if (vid_.antiAliasing >= 2 && msaaSamples_ <= 1) {
        int k = (frameIndex_ % 8) + 1;
        jx = (halton(k, 2) - 0.5f) * 2.0f / sceneW_;
        jy = (halton(k, 3) - 0.5f) * 2.0f / sceneH_;
        proj.at(0, 2) -= jx;
        proj.at(1, 2) -= jy;
    }
    Mat4 vp = proj * f.view;
    std::memcpy(cb.viewProj, vp.m, 64);
    Mat4 inv = inverse(vp);
    std::memcpy(cb.invViewProj, inv.m, 64);
    std::memcpy(cb.prevViewProj, (frameIndex_ == 0 ? vp : prevViewProj_).m, 64);
    prevViewProj_ = vp;
    Vec3 right = normalize(cross(f.camFwd, Vec3(0, 1, 0)));
    Vec3 up = normalize(cross(right, f.camFwd));
    auto set = [](float* d, const Vec3& v, float w) { d[0] = v.x; d[1] = v.y; d[2] = v.z; d[3] = w; };
    const SceneLighting& L = f.light;
    set(cb.camPos, f.camPos, (float)std::fmod(f.time, 3600.0));
    set(cb.camRight, right, f.aspect);
    set(cb.camUp, up, std::tan(f.fovY * 0.5f));
    set(cb.sunDir, L.sunDir, L.night);
    set(cb.sunColor, L.sunColor, L.exposure);
    set(cb.ambSky, L.ambientSky, L.fogDensity);
    set(cb.ambGround, L.ambientGround, sim ? sim->data().terrain.seaLevel : 0.0f);
    set(cb.fogColor, L.fogColor, (float)vid_.renderDistance);
    set(cb.skyZenith, L.skyZenith, (float)vid_.farDistance);
    set(cb.skyHorizon, L.skyHorizon, f.flash);
    cb.screen[0] = (float)sceneW_; cb.screen[1] = (float)sceneH_; cb.screen[2] = 1.0f / sceneW_; cb.screen[3] = 1.0f / sceneH_;
    int nl = std::min<int>(16, (int)f.lights.size());
    cb.misc[0] = f.underwater ? 1.0f : 0.0f;
    cb.misc[1] = (float)nl;
    cb.misc[2] = f.vignette;
    cb.misc[3] = std::clamp((float)vid_.farDistance * 0.4f, 300.0f, 700.0f) - 70.0f;
    for (int i = 0; i < nl; ++i) {
        const DynLight& dl = f.lights[i];
        float fade = 1.0f - dl.life / std::max(1e-3f, dl.maxLife);
        set(cb.lightPos[i], dl.p, dl.radius);
        set(cb.lightCol[i], dl.color * fade, 0);
    }
    for (int c = 0; c < 4; ++c) {
        std::memcpy(cb.shadowVP[c], shadowVP_[c].m, 64);
        cb.cascadeEnd[c] = c < shadowCascades_ ? cascadeEnd_[c] : 0.0f;
    }
    bool shadowsOn = shadowCascades_ > 0 && L.sunDir.y >= 0.02f;
    cb.shadowParams[0] = (float)shadowCascades_;
    cb.shadowParams[1] = shadowSize_ ? 1.0f / shadowSize_ : 0.0f;
    cb.shadowParams[2] = shadowsOn ? 1.0f : 0.0f;
    cb.shadowParams[3] = shadowDist_;
    cb.cloudParams[0] = L.cloudCoverage;
    cb.cloudParams[1] = (float)std::fmod(f.time * 0.0021, 1000.0);
    cb.cloudParams[2] = (float)std::clamp(vid_.cloudQuality, 0, 3);
    cb.cloudParams[3] = L.night > 0.9f ? 0.0f : 1.0f;
    cb.atmos[0] = L.sunIntensity;
    cb.atmos[1] = L.moonIntensity;
    cb.atmos[2] = skyLutValid_ ? 1.0f : 0.0f;
    cb.atmos[3] = L.hours;
    set(cb.moonDir, L.moonDir, L.moonPhase);
    cb.jitter[0] = jx; cb.jitter[1] = jy;
    cb.water[0] = (float)std::clamp(vid_.waterQuality, 0, 3);
    cb.water[1] = (float)oceanCascades_;
    cb.water[2] = (float)std::fmod(f.time, 3600.0);
    cb.water[3] = (float)oceanN_;   // 0 = Gerstner fallback
    fillFrameExtra(cb, f, sim);
    cb.post[0] = vid_.bloom ? 0.06f : 0.0f;
    cb.post[1] = vid_.motionBlur > 0 ? 1.0f : 0.0f;
    cb.post[2] = 0.85f;
    cb.post[3] = 1.0f;
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx_->Map(cbFrame_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, &cb, sizeof(cb));
        ctx_->Unmap(cbFrame_.get(), 0);
    }
}

static void pushRows(std::vector<float>& d, const Mat4& M) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) d.push_back(M.at(r, c));
}


void Renderer::syncFurniture() {
    if (!interiors_ || !interiors_->loaded()) return;
    if (furnMeshGen_ == interiors_->meshGeneration()) return;
    const int n = interiors_->templateCount();
    if ((int)furnMeshes_.size() < n) furnMeshes_.resize((size_t)n);
    for (int t = 0; t < n; ++t) {
        if (furnMeshes_[(size_t)t].iCount == 0 && interiors_->meshReady(t)) {
            poolUpload(interiors_->mesh(t), furnMeshes_[(size_t)t]);
        }
    }
    furnMeshGen_ = interiors_->meshGeneration();
}

void Renderer::render(const FrameData& f, const Ui& ui, Simulation* sim) {
    double tStart = nowSeconds();
    float dt = lastRenderTime_ > 0 ? (float)std::min(0.25, tStart - lastRenderTime_) : 0.016f;
    lastRenderTime_ = tStart;
    drawCalls_ = chunkDraws_ = 0;
    tris_ = 0;
    refreshVideo();   // pick up live settings changes, minus effects this PC could not compile
    vsync_ = vid_.vsync != 0;
    const int targetMsaa = 1;
    if (std::clamp(vid_.resolutionScale, 25, 100) != resScale_ || targetMsaa != wantMsaa_) {
        std::string err;
        createTargets(err);
        lastSceneValid_ = false;
    }
    // the scene copy made after last frame's opaque pass is what the wet SSR reflects this frame
    wetPrevValid_ = lastSceneValid_;
    wetPrevVP_ = lastSceneVP_;
    ID3D11Buffer* cbs[4] = {cbFrame_.get(), cbPalette_.get(), cbUi_.get(), cbPass_.get()};
    ctx_->VSSetConstantBuffers(0, 4, cbs);
    ctx_->PSSetConstantBuffers(0, 4, cbs);
    ID3D11SamplerState* samps[5] = {sampPoint_.get(), sampLinear_.get(), sampShadow_.get(), sampLinearWrap_.get(), sampLinear_.get()};
    ctx_->PSSetSamplers(0, 5, samps);
    ctx_->VSSetSamplers(0, 5, samps);
    const float black[4] = {0, 0, 0, 1};
    if (f.renderWorld && sim) {
        if (sim_ != sim) setWorld(sim, props_, interiors_);
        syncChunks(sim);
        syncBodies(sim);
        syncFurniture();
        syncTerrain(sim, f.camPos);
        updateLodVisibility(sim);
        ensureTerrainTextures(sim);
        updateSand(f);
        syncMeshes(f);
        buildMeshInstances(f);
        if (nearQ_ != std::clamp(vid_.sandQuality, 0, 3)) buildNearMesh(std::clamp(vid_.sandQuality, 0, 3));
        ensureShadowMaps();
        computeShadowCascades(f);
        updateFrameCB(f, sim);
        updateWeatherCB(f);
        updateSkyLut(f);
        updateFrameCB(f, sim);   // sky LUT now valid
        updateOcean(f);
        // ---- camera frustum extracted up front so every render list (chunks, props, furniture, bodies, cubes) is culled
        Frustum fr;
        fr.extract(f.viewProj);
        const bool needShadows = vid_.shadowQuality > 0;

        instData_.clear();
        shadowChunkDraws_.clear();
        shadowPropDraws_.clear();
        camPropDraws_.clear();
        shadowBodyDraws_.clear();
        camBodyDraws_.clear();
        const bool rainNear = weatherActive(f);
        const float maxChunkR2 = ((float)vid_.renderDistance + 16.0f) * ((float)vid_.renderDistance + 16.0f);
        for (auto& kv : chunks_) {
            const Vec3& o = chunkOrigin_[kv.first];
            const float halfC = (float)CH * VS * 0.5f;
            Vec3 c = o + Vec3(halfC);
            float dx = c.x - f.camPos.x, dz = c.z - f.camPos.z;
            if (dx * dx + dz * dz > maxChunkR2) continue;
            bool inFrustum = fr.box(c - Vec3(halfC), c + Vec3(halfC));
            if (!needShadows && !inFrustum &&
                !(rainNear && std::fabs(c.x - f.camPos.x) < 130.0f && std::fabs(c.z - f.camPos.z) < 130.0f)) continue;
            uint32_t slot = (uint32_t)(instData_.size() / 12);
            pushRows(instData_, Mat4::translation(o) * Mat4::scale(Vec3(VS)));
            shadowChunkDraws_.push_back({slot, 1, &kv.second, c, length2(c - f.camPos)});
        }
        for (auto& kv : sim->destruction().bodies()) {
            auto it = bodies_.find(kv.first);
            if (it == bodies_.end() || !it->second.iCount) continue;
            Vec3 c = kv.second->toWorld(kv.second->mass.com);
            float rad = 0.6f * kv.second->grid.vs * (float)std::max({kv.second->grid.sx, kv.second->grid.sy, kv.second->grid.sz}) + 0.5f;
            bool inFrustum = fr.box(c - Vec3(rad), c + Vec3(rad));
            if (!needShadows && !inFrustum) continue;
            uint32_t slot = (uint32_t)(instData_.size() / 12);
            pushRows(instData_, kv.second->modelInterpolated(f.interp));
            BodyDraw bd{slot, &it->second, c, length2(c - f.camPos), rad};
            shadowBodyDraws_.push_back(bd);
            if (inFrustum) camBodyDraws_.push_back(bd);
        }
        std::sort(camBodyDraws_.begin(), camBodyDraws_.end(), [](const BodyDraw& a, const BodyDraw& b) { return a.dist < b.dist; });

        auto batchProps = [&](const std::vector<PropDraw>& src, const std::vector<MeshGpu>& meshes, float cullRad) {
            if (src.empty() || meshes.empty()) return;
            std::vector<PropDraw> vis;
            vis.reserve(src.size());
            for (const PropDraw& pd : src) {
                if (pd.templateId < meshes.size() && meshes[pd.templateId].hasBounds) {
                    const MeshGpu& mg = meshes[pd.templateId];
                    const Vec3& mn = mg.bmin;
                    const Vec3& mx = mg.bmax;
                    Vec3 wmin = pd.model.point(Vec3(mn.x, mn.y, mn.z));
                    Vec3 wmax = wmin;
                    for (int c = 1; c < 8; ++c) {
                        Vec3 corner(
                            (c & 1) ? mx.x : mn.x,
                            (c & 2) ? mx.y : mn.y,
                            (c & 4) ? mx.z : mn.z);
                        Vec3 wp = pd.model.point(corner);
                        wmin = Vec3(std::min(wmin.x, wp.x), std::min(wmin.y, wp.y), std::min(wmin.z, wp.z));
                        wmax = Vec3(std::max(wmax.x, wp.x), std::max(wmax.y, wp.y), std::max(wmax.z, wp.z));
                    }
                    if (fr.box(wmin, wmax)) vis.push_back(pd);
                } else {
                    Vec3 p(pd.model.at(0, 3), pd.model.at(1, 3), pd.model.at(2, 3));
                    if (fr.box(p - Vec3(cullRad), p + Vec3(cullRad))) vis.push_back(pd);
                }
            }
            std::sort(vis.begin(), vis.end(), [](const PropDraw& a, const PropDraw& b) { return a.templateId < b.templateId; });
            for (size_t i = 0; i < vis.size();) {
                size_t j = i;
                uint32_t slot = (uint32_t)(instData_.size() / 12);
                while (j < vis.size() && vis[j].templateId == vis[i].templateId) pushRows(instData_, vis[j++].model);
                if (vis[i].templateId < meshes.size() && meshes[vis[i].templateId].iCount > 0) {
                    VoxDraw vd{slot, (uint32_t)(j - i), &meshes[vis[i].templateId], Vec3(), 0};
                    camPropDraws_.push_back(vd);
                    if (!needShadows) shadowPropDraws_.push_back(vd);
                }
                i = j;
            }
            if (needShadows) {
                std::vector<PropDraw> all = src;
                std::sort(all.begin(), all.end(), [](const PropDraw& a, const PropDraw& b) { return a.templateId < b.templateId; });
                for (size_t i = 0; i < all.size();) {
                    size_t j = i;
                    uint32_t slot = (uint32_t)(instData_.size() / 12);
                    while (j < all.size() && all[j].templateId == all[i].templateId) pushRows(instData_, all[j++].model);
                    if (all[i].templateId < meshes.size() && meshes[all[i].templateId].iCount > 0)
                        shadowPropDraws_.push_back({slot, (uint32_t)(j - i), &meshes[all[i].templateId], Vec3(), 0});
                    i = j;
                }
            }
        };
        if (propsRef_ && propMeshVer_.size() == propMeshes_.size()) {
            for (int t = 0; t < (int)propMeshes_.size(); ++t) {
                uint32_t v = propsRef_->meshVersion(t);
                if (v != propMeshVer_[t]) {
                    poolFree(propMeshes_[t]);
                    const MeshData& md = propsRef_->mesh(t);
                    poolUpload(md, propMeshes_[t]);
                    if (!md.verts.empty()) {
                        Vec3 mn((float)md.verts[0].x, (float)md.verts[0].y, (float)md.verts[0].z);
                        Vec3 mx = mn;
                        for (const MeshVertex& vx : md.verts) {
                            Vec3 pv((float)vx.x, (float)vx.y, (float)vx.z);
                            mn = Vec3(std::min(mn.x, pv.x), std::min(mn.y, pv.y), std::min(mn.z, pv.z));
                            mx = Vec3(std::max(mx.x, pv.x), std::max(mx.y, pv.y), std::max(mx.z, pv.z));
                        }
                        propMeshes_[t].bmin = mn;
                        propMeshes_[t].bmax = mx;
                        propMeshes_[t].hasBounds = true;
                    } else {
                        propMeshes_[t].hasBounds = false;
                    }
                    propMeshVer_[t] = v;
                }
            }
        }
        batchProps(f.props, propMeshes_, 9.5f);
        batchProps(f.furniture, furnMeshes_, 3.5f);
        if (!instData_.empty())
            dynamicUpload(instVB_, instCap_, D3D11_BIND_VERTEX_BUFFER, instData_.data(), (UINT)(instData_.size() * 4));
        if (!f.cubes.empty())
            dynamicUpload(cubeInst_, cubeInstCap_, D3D11_BIND_VERTEX_BUFFER, f.cubes.data(), (UINT)(f.cubes.size() * sizeof(CubeInstance)));
        // ---- shadow maps, light clusters
        renderShadows(f, sim);
        renderRainOcclusion(f);
        updateClusters(f);
        updateFrameCB(f, sim);   // cluster grid parameters
        updateWeatherCB(f);      // occlusion map placement
        // ---- scene
        D3D11_VIEWPORT vp{0, 0, (float)sceneW_, (float)sceneH_, 0, 1};
        ctx_->RSSetViewports(1, &vp);
        ID3D11RenderTargetView* rtv = msaaSamples_ > 1 ? hdrMsaaRtv_.get() : hdrRtv_.get();
        ID3D11DepthStencilView* dsv = msaaSamples_ > 1 ? depthMsaaDsv_.get() : dsv_.get();
        ctx_->OMSetRenderTargets(1, &rtv, dsv);
        ctx_->ClearRenderTargetView(rtv, black);
        ctx_->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);   // reverse-Z: 0 is far
        ID3D11ShaderResourceView* common[4] = {shadowSrv_.get(), skyLutSrv_.get(), sandFineSrv_.get(), cloudNoiseSrv_.get()};
        ctx_->PSSetShaderResources(8, 4, common);
        ctx_->VSSetShaderResources(8, 4, common);
        ID3D11ShaderResourceView* ocean[2] = {oceanDispSrv_.get(), oceanDerivSrv_.get()};
        ctx_->VSSetShaderResources(12, 2, ocean);
        bindPhase5Resources();
        bindWeatherResources(true);
        bindMaterialTextures();
        // sky
        ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsOff_.get(), 0);
        ctx_->RSSetState(rsNoCull_.get());
        ctx_->IASetInputLayout(nullptr);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(shSky_.vs.get(), nullptr, 0);
        ctx_->PSSetShader(shSky_.ps.get(), nullptr, 0);
        ctx_->Draw(3, 0);
        ++drawCalls_;
        ID3D11RasterizerState* worldRS = f.wireframe ? rsWire_.get() : rsSolid_.get();
        ctx_->OMSetDepthStencilState(dsWrite_.get(), 0);
        ctx_->RSSetState(worldRS);
        UINT zero = 0;
        if (!f.pureVoxelTerrain) {
        // terrain: near tiles + far mesh (biased behind coplanar voxel building floors to prevent Z-fighting)
        ctx_->RSSetState(f.wireframe ? rsWire_.get() : rsTerrainBias_.get());
        ctx_->IASetInputLayout(shTerrain_.il.get());
        ctx_->VSSetShader(shTerrain_.vs.get(), nullptr, 0);
        ctx_->PSSetShader(shTerrain_.ps.get(), nullptr, 0);
        UINT tstride = sizeof(TerrainVertex);
        const float tileM = kTerrainTileCells * sim->data().terrain.spacing;
        for (auto& kv : tiles_) {
            const TileGpu& t = kv.second;
            if (!fr.box(Vec3(t.x0, -80, t.z0), Vec3(t.x0 + tileM, 600, t.z0 + tileM))) continue;
            ID3D11Buffer* vb = t.vb.get();
            ctx_->IASetVertexBuffers(0, 1, &vb, &tstride, &zero);
            ctx_->IASetIndexBuffer(t.ib.get(), DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexed(t.iCount, 0, 0);
            ++drawCalls_;
            tris_ += t.iCount / 3;
        }
        if (farTerrain_.iCount) {
            ID3D11Buffer* vb = farTerrain_.vb.get();
            ctx_->IASetVertexBuffers(0, 1, &vb, &tstride, &zero);
            ctx_->IASetIndexBuffer(farTerrain_.ib.get(), DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexed(farTerrain_.iCount, 0, 0);
            ++drawCalls_;
        }
        }
        ctx_->RSSetState(f.wireframe ? rsWire_.get() : rsNearTerrainBias_.get());
        drawNearTerrain();   // fine relief + deformable sand around the camera (over coarse tiles, behind voxel floors)
        ctx_->RSSetState(worldRS);
        // far LOD buildings
        if (lodIdx_) {
            ctx_->RSSetState(f.wireframe ? rsWire_.get() : rsSolidBias_.get());
            ctx_->IASetInputLayout(shLod_.il.get());
            ctx_->VSSetShader(shLod_.vs.get(), nullptr, 0);
            ctx_->PSSetShader(shLod_.ps.get(), nullptr, 0);
            UINT ls = 20;
            ID3D11Buffer* vb = lodVB_.get();
            ctx_->IASetVertexBuffers(0, 1, &vb, &ls, &zero);
            ctx_->IASetIndexBuffer(lodIB_.get(), DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexed(lodIdx_, 0, 0);
            ++drawCalls_;
            tris_ += lodIdx_ / 3;
            ctx_->RSSetState(worldRS);
        }
        // voxels (front to back for early depth rejection)
        std::vector<VoxDraw> chunkDraws;
        chunkDraws.reserve(shadowChunkDraws_.size());
        for (const VoxDraw& d : shadowChunkDraws_)
            if (fr.box(d.centre - Vec3(4.0f), d.centre + Vec3(4.0f))) chunkDraws.push_back(d);
        std::sort(chunkDraws.begin(), chunkDraws.end(), [](const VoxDraw& a, const VoxDraw& b) { return a.dist < b.dist; });
        ctx_->IASetInputLayout(shVoxel_.il.get());
        ctx_->VSSetShader(shVoxel_.vs.get(), nullptr, 0);
        ctx_->PSSetShader(shVoxel_.ps.get(), nullptr, 0);
        UINT strides[2] = {8, 48}, offs[2] = {0, 0};
        ID3D11Buffer* vbs[2] = {poolVB_.get(), instVB_.get()};
        ctx_->IASetVertexBuffers(0, 2, vbs, strides, offs);
        ctx_->IASetIndexBuffer(poolIB_.get(), DXGI_FORMAT_R32_UINT, 0);
        for (const VoxDraw& d : chunkDraws) {
            if (!d.g->opaque) continue;
            ctx_->DrawIndexedInstanced(d.g->opaque, 1, d.g->iOff, (INT)d.g->vOff, d.slot);
            ++drawCalls_;
            ++chunkDraws_;
            tris_ += d.g->opaque / 3;
        }
        for (const VoxDraw& d : camPropDraws_) {
            if (!d.g->opaque) continue;
            ctx_->DrawIndexedInstanced(d.g->opaque, d.count, d.g->iOff, (INT)d.g->vOff, d.slot);
            ++drawCalls_;
            tris_ += (uint64_t)d.g->opaque / 3 * d.count;
        }
        for (const BodyDraw& d : camBodyDraws_) {
            if (!d.g->opaque) continue;
            ID3D11Buffer* bv[2] = {d.g->vb.get(), instVB_.get()};
            ctx_->IASetVertexBuffers(0, 2, bv, strides, offs);
            ctx_->IASetIndexBuffer(d.g->ib.get(), DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexedInstanced(d.g->opaque, 1, 0, 0, d.slot);
            ++drawCalls_;
            tris_ += d.g->opaque / 3;
        }
        // cubes (debris, charges, rockets, balls, beach scatter)
        auto drawCubes = [&](size_t count) {
            if (!count) return;
            ctx_->IASetInputLayout(shCube_.il.get());
            ctx_->VSSetShader(shCube_.vs.get(), nullptr, 0);
            ctx_->PSSetShader(shCube_.ps.get(), nullptr, 0);
            UINT cs[2] = {24, 48};
            ID3D11Buffer* cv[2] = {cubeVB_.get(), cubeInst_.get()};
            ctx_->IASetVertexBuffers(0, 2, cv, cs, offs);
            ctx_->IASetIndexBuffer(cubeIB_.get(), DXGI_FORMAT_R16_UINT, 0);
            ctx_->DrawIndexedInstanced(36, (UINT)count, 0, 0, 0);
            ++drawCalls_;
            tris_ += count * 12;
        };
        std::vector<CubeInstance> visCubes, visGlassCubes;
        visCubes.reserve(f.cubes.size());
        for (const CubeInstance& ci : f.cubes) {
            float r = std::max({ci.half.x, ci.half.y, ci.half.z}) * 1.8f + 0.25f;
            if (!fr.box(ci.p - Vec3(r), ci.p + Vec3(r))) continue;
            if (((ci.color >> 24) & 0xFFu) < 250u) visGlassCubes.push_back(ci);
            else visCubes.push_back(ci);
        }
        if (!visCubes.empty()) {
            dynamicUpload(cubeInst_, cubeInstCap_, D3D11_BIND_VERTEX_BUFFER, visCubes.data(), (UINT)(visCubes.size() * sizeof(CubeInstance)));
            drawCubes(visCubes.size());
        }
        drawMeshes(false);   // aircraft, shells, pebbles, seaweed (smooth instanced meshes)
        // lightning channels go into the scene copy, so wet streets and the sea reflect them
        drawBolts(f);
        ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsWrite_.get(), 0);
        ctx_->RSSetState(worldRS);
        // ---- screen-space passes on the opaque scene
        ctx_->OMSetRenderTargets(0, nullptr, nullptr);
        bindWeatherResources(false);   // the copies below are rewritten: unbind last frame's
        resolveMsaa(colorCopyTex_.get());
        renderAo();
        if (msaaSamples_ <= 1) {
            if (rdCtx_) renderRayDream(f);
            else renderSsgi();
            ctx_->CopyResource(colorCopyTex_.get(), hdrTex_.get());
        } else {
            ctx_->ResolveSubresource(colorCopyTex_.get(), 0, hdrMsaaTex_.get(), 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        }
        lastSceneVP_ = f.viewProj;
        lastSceneValid_ = true;
        // ---- sea
        if (f.hasWater) {
        ctx_->OMSetRenderTargets(1, &rtv, dsv);
        ctx_->RSSetViewports(1, &vp);
        ctx_->PSSetShaderResources(8, 4, common);
        ID3D11ShaderResourceView* water[4] = {oceanDispSrv_.get(), oceanDerivSrv_.get(), depthCopySrv_.get(), colorCopySrv_.get()};
        ctx_->PSSetShaderResources(12, 4, water);
        ctx_->VSSetShaderResources(12, 2, ocean);
        ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsWrite_.get(), 0);
        ctx_->RSSetState(f.wireframe ? rsWire_.get() : rsNoCull_.get());
        ctx_->IASetInputLayout(shWater_.il.get());
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(shWater_.vs.get(), nullptr, 0);
        ctx_->PSSetShader(shWater_.ps.get(), nullptr, 0);
        if (vid_.waterQuality != waterMeshQ_) buildWater(vid_.waterQuality);
        UINT ws = 12;
        ID3D11Buffer* wv = waterVB_.get();
        ctx_->IASetVertexBuffers(0, 1, &wv, &ws, &zero);
        ctx_->IASetIndexBuffer(waterIB_.get(), DXGI_FORMAT_R32_UINT, 0);
        ctx_->DrawIndexed(waterIdx_, 0, 0);
        ++drawCalls_;
        // Render live shallow-water puddles, beach waves, and storm surges from karhu FluidSimulation
        if (sim_ && sim_->waterSim().initialized() && sim_->waterSim().hasRenderableWater()) {
            std::vector<WaterSimVertex> dwV;
            std::vector<uint32_t> dwI;
            sim_->waterSim().buildRenderMesh(dwV, dwI);
            if (!dwV.empty() && !dwI.empty()) {
                dynamicUpload(dynWaterVB_, dynWaterVBCap_, D3D11_BIND_VERTEX_BUFFER, dwV.data(), (UINT)(dwV.size() * sizeof(WaterSimVertex)));
                dynamicUpload(dynWaterIB_, dynWaterIBCap_, D3D11_BIND_INDEX_BUFFER, dwI.data(), (UINT)(dwI.size() * sizeof(uint32_t)));
                ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
                ctx_->OMSetDepthStencilState(dsWrite_.get(), 0);
                ctx_->RSSetState(f.wireframe ? rsWire_.get() : rsNoCull_.get());
                ctx_->IASetInputLayout(shWaterDyn_.il.get());
                ctx_->VSSetShader(shWaterDyn_.vs.get(), nullptr, 0);
                ctx_->PSSetShader(shWaterDyn_.ps.get(), nullptr, 0);
                UINT dws = sizeof(WaterSimVertex);
                ID3D11Buffer* dwvb = dynWaterVB_.get();
                ctx_->IASetVertexBuffers(0, 1, &dwvb, &dws, &zero);
                ctx_->IASetIndexBuffer(dynWaterIB_.get(), DXGI_FORMAT_R32_UINT, 0);
                ctx_->DrawIndexed((UINT)dwI.size(), 0, 0);
                ++drawCalls_;
            }
        }
        ID3D11ShaderResourceView* nullSrv[16] = {};
        ctx_->PSSetShaderResources(12, 4, nullSrv);
        ctx_->VSSetShaderResources(12, 2, nullSrv);
        }
        // ---- volumetric clouds (composited over sky and far geometry)
        ctx_->OMSetRenderTargets(0, nullptr, nullptr);
        renderClouds();
        if (msaaSamples_ <= 1) renderVolumeSmoke(f, false);   // (with MSAA it is drawn once, after the resolve, below)
        // ---- Teardown-style 4-triangle pyramid smoke (offscreen screen-door -> 3x3 tent resolve)
        if (f.smokeParticles > 0 && shSmoke_.vs && shSmoke_.ps && smokeRtv_ && smokeDsv_ && psSmokeResolve_) {
            const float clearZero[4] = {0, 0, 0, 0};
            ID3D11RenderTargetView* srtv = smokeRtv_.get();
            ID3D11DepthStencilView* sdsv = smokeDsv_.get();
            ctx_->ClearRenderTargetView(srtv, clearZero);
            ctx_->ClearDepthStencilView(sdsv, D3D11_CLEAR_DEPTH, 0.0f, 0); // reverse-Z far
            ctx_->OMSetRenderTargets(1, &srtv, sdsv);
            ctx_->RSSetViewports(1, &vp);
            ctx_->PSSetShaderResources(8, 4, common);
            dynamicUpload(partInst_, partInstCap_, D3D11_BIND_VERTEX_BUFFER, f.particles.data(),
                          (UINT)(f.particles.size() * sizeof(ParticleInstance)));
            setPass((float)(frameIndex_ & 63), 0, 0, 0);
            ctx_->PSSetConstantBuffers(3, 1, cbPass_.GetAddressOf());
            ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
            ctx_->OMSetDepthStencilState(dsWrite_.get(), 0);
            ctx_->RSSetState(rsNoCull_.get());
            ctx_->IASetInputLayout(shSmoke_.il.get());
            ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx_->VSSetShader(shSmoke_.vs.get(), nullptr, 0);
            ctx_->PSSetShader(shSmoke_.ps.get(), nullptr, 0);
            ID3D11ShaderResourceView* pd = depthCopySrv_.get();
            ID3D11ShaderResourceView* bn = blueNoiseSrv_.get();
            ctx_->PSSetShaderResources(14, 1, &pd);
            ctx_->PSSetShaderResources(15, 1, &bn);
            UINT ps = sizeof(ParticleInstance);
            ID3D11Buffer* pv = partInst_.get();
            ctx_->IASetVertexBuffers(0, 1, &pv, &ps, &zero);
            ctx_->DrawInstanced(12, f.smokeParticles, 0, f.additiveParticles);
            ++drawCalls_;
            // Composite resolved smoke onto hdrRtv_
            ctx_->OMSetRenderTargets(1, &rtv, dsv);
            ctx_->OMSetDepthStencilState(dsOff_.get(), 0);
            ctx_->OMSetBlendState(bsAlpha_.get(), nullptr, 0xFFFFFFFF);
            ctx_->IASetInputLayout(nullptr);
            ctx_->VSSetShader(vsFull_.get(), nullptr, 0);
            ctx_->PSSetShader(psSmokeResolve_.get(), nullptr, 0);
            ID3D11ShaderResourceView* ssrv = smokeSrv_.get();
            ctx_->PSSetShaderResources(0, 1, &ssrv);
            ctx_->Draw(3, 0);
            ++drawCalls_;
            ID3D11ShaderResourceView* null0 = nullptr;
            ctx_->PSSetShaderResources(0, 1, &null0);
        }
        ctx_->OMSetRenderTargets(1, &rtv, dsv);
        ctx_->RSSetViewports(1, &vp);
        ctx_->PSSetShaderResources(8, 4, common);
        // ---- translucent glass cubes (smart doors, hinged door glass, sliding windows)
        if (!visGlassCubes.empty()) {
            ctx_->OMSetBlendState(bsAlpha_.get(), nullptr, 0xFFFFFFFF);
            ctx_->OMSetDepthStencilState(dsRead_.get(), 0);
            dynamicUpload(cubeInst_, cubeInstCap_, D3D11_BIND_VERTEX_BUFFER, visGlassCubes.data(), (UINT)(visGlassCubes.size() * sizeof(CubeInstance)));
            drawCubes(visGlassCubes.size());
            ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
            ctx_->OMSetDepthStencilState(dsWrite_.get(), 0);
        }
        // ---- translucent voxels (glass), far to near
        ctx_->RSSetState(worldRS);
        ctx_->OMSetBlendState(bsAlpha_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsRead_.get(), 0);
        ctx_->IASetInputLayout(shVoxel_.il.get());
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(shVoxel_.vs.get(), nullptr, 0);
        ctx_->PSSetShader(shVoxel_.ps.get(), nullptr, 0);
        ctx_->IASetVertexBuffers(0, 2, vbs, strides, offs);
        ctx_->IASetIndexBuffer(poolIB_.get(), DXGI_FORMAT_R32_UINT, 0);
        std::sort(chunkDraws.begin(), chunkDraws.end(), [](const VoxDraw& a, const VoxDraw& b) { return a.dist > b.dist; });
        for (const VoxDraw& d : chunkDraws) {
            uint32_t n = d.g->iCount - d.g->opaque;
            if (!n) continue;
            ctx_->DrawIndexedInstanced(n, 1, d.g->iOff + d.g->opaque, (INT)d.g->vOff, d.slot);
            ++drawCalls_;
        }
        for (const VoxDraw& d : camPropDraws_) {
            uint32_t n = d.g->iCount - d.g->opaque;
            if (!n) continue;
            ctx_->DrawIndexedInstanced(n, d.count, d.g->iOff + d.g->opaque, (INT)d.g->vOff, d.slot);
            ++drawCalls_;
        }
        for (const BodyDraw& d : camBodyDraws_) {
            uint32_t n = d.g->iCount - d.g->opaque;
            if (!n) continue;
            ID3D11Buffer* bv[2] = {d.g->vb.get(), instVB_.get()};
            ctx_->IASetVertexBuffers(0, 2, bv, strides, offs);
            ctx_->IASetIndexBuffer(d.g->ib.get(), DXGI_FORMAT_R32_UINT, 0);
            ctx_->DrawIndexedInstanced(n, 1, d.g->opaque, 0, d.slot);
            ++drawCalls_;
        }
        drawMeshes(true);   // canopy glass, propeller discs
        ctx_->RSSetState(worldRS);
        // particles: non-smoke alpha (back to front) then additive
        if (!f.particles.empty()) {
            if (f.smokeParticles == 0) {
                dynamicUpload(partInst_, partInstCap_, D3D11_BIND_VERTEX_BUFFER, f.particles.data(),
                              (UINT)(f.particles.size() * sizeof(ParticleInstance)));
            }
            ctx_->RSSetState(rsNoCull_.get());
            ctx_->OMSetBlendState(bsAlpha_.get(), nullptr, 0xFFFFFFFF);
            ctx_->OMSetDepthStencilState(dsRead_.get(), 0);
            ctx_->IASetInputLayout(shParticle_.il.get());
            ctx_->VSSetShader(shParticle_.vs.get(), nullptr, 0);
            ctx_->PSSetShader(shParticle_.ps.get(), nullptr, 0);
            bindVfxTextures();
            UINT ps = sizeof(ParticleInstance);
            ID3D11Buffer* pv = partInst_.get();
            ctx_->IASetVertexBuffers(0, 1, &pv, &ps, &zero);
            UINT add = f.additiveParticles, smoke = f.smokeParticles, total = (UINT)f.particles.size();
            UINT alphaStart = add + smoke;
            if (total > alphaStart) { ctx_->DrawInstanced(6, total - alphaStart, 0, alphaStart); ++drawCalls_; }
            if (add) {
                ctx_->OMSetBlendState(bsAdd_.get(), nullptr, 0xFFFFFFFF);
                ctx_->DrawInstanced(6, add, 0, 0);
                ++drawCalls_;
            }
        }
        // rain streaks and splashes over everything translucent
        drawRain(f);
        ctx_->RSSetState(worldRS);
        // debug: colliders / chunk bounds as wire boxes
        std::vector<CubeInstance> dbg = f.debugBoxes;
        if (f.showChunkBounds)
            for (auto& kv : chunkOrigin_) {
                Vec3 c = kv.second + Vec3(4);
                const float halfC = (float)CH * VS * 0.5f;
                if (length(c - f.camPos) < 28.0f) dbg.push_back({c, Quat(), Vec3(halfC), 0xFF20C0FF, 1});
            }
        if (!dbg.empty()) {
            for (auto& d : dbg) d.flags |= 1;
            dynamicUpload(cubeInst_, cubeInstCap_, D3D11_BIND_VERTEX_BUFFER, dbg.data(), (UINT)(dbg.size() * sizeof(CubeInstance)));
            ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
            ctx_->OMSetDepthStencilState(dsRead_.get(), 0);
            ctx_->RSSetState(rsWire_.get());
            drawCubes(dbg.size());
        }
        ctx_->OMSetRenderTargets(0, nullptr, nullptr);
        unbindAll();
        if (msaaSamples_ > 1) {
            resolveMsaa(hdrTex_.get());
            renderAo();
            if (rdCtx_) renderRayDream(f);
            else renderSsgi();
            ctx_->CopyResource(colorCopyTex_.get(), hdrTex_.get());
            renderClouds();
            renderVolumeSmoke(f, true);
        }
        drawRainbow(f);
        drawLensDrops(f);
        // ---- post: TAA, motion blur, bloom, exposure, tonemap + grade, FXAA, upscale
        if (vid_.antiAliasing >= 2 && msaaSamples_ <= 1) { ctx_->CopyResource(depthCopyTex_.get(), depthTex_.get()); renderTaa(); }
        else taaValid_ = false;
        renderMotionBlur();
        renderBloom();
        renderExposure(dt);
        setPass(0, 0, 0, 0, fx_.exposure ? 1.0f : 0.0f, 0, 0, 0);   // gPass2.x = 1: use the adapted exposure
        ctx_->PSSetConstantBuffers(3, 1, cbPass_.GetAddressOf());
        fullscreen(psTonemap_.get(), ldrRtv_.get(), sceneW_, sceneH_,
                   {hdrSrv_.get(), vid_.bloom ? bloomSrv_[0].get() : nullptr, expSrv_.get(), depthCopySrv_.get()});
        ID3D11PixelShader* finalPs = vid_.antiAliasing == 1 ? psFxaa_.get() : psCopy_.get();
        fullscreen(finalPs, backRtv_.get(), width_, height_, {ldrSrv_.get()});
        ++frameIndex_;
    } else {
        ctx_->ClearRenderTargetView(backRtv_.get(), black);
    }
    // UI (full resolution)
    const auto& uv = ui.vertices();
    if (!uv.empty() || !ui.logos().empty()) {
        D3D11_VIEWPORT full{0, 0, (float)width_, (float)height_, 0, 1};
        ctx_->RSSetViewports(1, &full);
        ID3D11RenderTargetView* back = backRtv_.get();
        ctx_->OMSetRenderTargets(1, &back, nullptr);
        if (f.menuVideoBg && psUiLogo_) {
            if (!menuVideoTried_) {
                menuVideoTried_ = true;
                if (!menuVideo_.init(dev_.get(), ctx_.get(), "data/video/menu_showcase.mp4")) {
                    menuVideo_.init(dev_.get(), ctx_.get(), "../data/video/menu_showcase.mp4");
                }
            }
            if (ID3D11ShaderResourceView* vsrv = menuVideo_.update(dt)) {
                float scV[4] = {(float)width_, (float)height_, 1.0f / width_, 1.0f / height_};
                D3D11_MAPPED_SUBRESOURCE mv{};
                if (SUCCEEDED(ctx_->Map(cbUi_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mv))) {
                    std::memcpy(mv.pData, scV, sizeof(scV));
                    ctx_->Unmap(cbUi_.get(), 0);
                }
                ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
                ctx_->OMSetDepthStencilState(dsOff_.get(), 0);
                ctx_->RSSetState(rsNoCull_.get());
                ctx_->IASetInputLayout(shUi_.il.get());
                ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                ctx_->VSSetShader(shUi_.vs.get(), nullptr, 0);
                ctx_->PSSetShader(psUiLogo_.get(), nullptr, 0);
                ctx_->PSSetShaderResources(0, 1, &vsrv);
                UiVertex quad[6] = {
                    {0, 0, 0, 0, 0xFFFFFFFFu}, {(float)width_, 0, 1, 0, 0xFFFFFFFFu}, {(float)width_, (float)height_, 1, 1, 0xFFFFFFFFu},
                    {0, 0, 0, 0, 0xFFFFFFFFu}, {(float)width_, (float)height_, 1, 1, 0xFFFFFFFFu}, {0, (float)height_, 0, 1, 0xFFFFFFFFu},
                };
                dynamicUpload(uiVB_, uiCap_, D3D11_BIND_VERTEX_BUFFER, quad, sizeof(quad));
                UINT us = sizeof(UiVertex), z = 0;
                ID3D11Buffer* ub = uiVB_.get();
                ctx_->IASetVertexBuffers(0, 1, &ub, &us, &z);
                ctx_->Draw(6, 0);
                ++drawCalls_;
            }
        }
        float sc[4] = {(float)width_, (float)height_, 1.0f / width_, 1.0f / height_};
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ctx_->Map(cbUi_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            std::memcpy(m.pData, sc, sizeof(sc));
            ctx_->Unmap(cbUi_.get(), 0);
        }
        ctx_->OMSetBlendState(bsAlpha_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsOff_.get(), 0);
        ctx_->RSSetState(rsNoCull_.get());
        ctx_->IASetInputLayout(shUi_.il.get());
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(shUi_.vs.get(), nullptr, 0);
        if (!uv.empty()) {
            dynamicUpload(uiVB_, uiCap_, D3D11_BIND_VERTEX_BUFFER, uv.data(), (UINT)(uv.size() * sizeof(UiVertex)));
            ctx_->PSSetShader(shUi_.ps.get(), nullptr, 0);
            ID3D11ShaderResourceView* fs = fontSrv_.get();
            ctx_->PSSetShaderResources(0, 1, &fs);
            UINT us = sizeof(UiVertex), z = 0;
            ID3D11Buffer* ub = uiVB_.get();
            ctx_->IASetVertexBuffers(0, 1, &ub, &us, &z);
            ctx_->Draw((UINT)uv.size(), 0);
            ++drawCalls_;
        }
        drawUiLogos(ui);
    }
    if (menuRecorder_.isActive()) {
        ID3D11Texture2D* backTex = nullptr;
        if (SUCCEEDED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&backTex)) && backTex) {
            menuRecorder_.writeFrameFromBackbuffer(dev_.get(), ctx_.get(), backTex);
            backTex->Release();
        }
    }
    if (!screenshotPath_.empty()) saveScreenshot();
    lastFrameTime_ = (nowSeconds() - tStart) * 1000.0;
}

void Renderer::present() {
    if (!swap_) return;
    HRESULT hr = swap_->Present(vsync_ ? 1 : 0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        HRESULT reason = dev_->GetDeviceRemovedReason();
        logf("renderer: device lost (0x%08lx, reason 0x%08lx)", (unsigned long)hr, (unsigned long)reason);
    }
}

std::string Renderer::stats() const {
    char b[256];
    std::snprintf(b, sizeof(b), "gpu: %d draws (%d chunks), %.2f M tris, pool %.0f/%.0f MB, %dx%d scene (%d%%), cpu %.2f ms%s",
                  drawCalls_, chunkDraws_, tris_ / 1e6, (vAlloc_.used() * 8.0 + iAlloc_.used() * 4.0) / 1048576.0,
                  (vAlloc_.capacity() * 8.0 + iAlloc_.capacity() * 4.0) / 1048576.0, sceneW_, sceneH_, resScale_,
                  lastFrameTime_, warp_ ? " WARP" : "");
    if (rdCtx_ && rdGetStats_) {
        RdStats rs{};
        rdGetStats_(rdCtx_, &rs);
        char rb[160];
        std::snprintf(rb, sizeof(rb), " | RAY DREAM [DX12 DXR 1.1: %u BLAS, %.1f ms]", rs.tlasInstances, rs.gpuMs);
        return std::string(b) + rb;
    }
    return b;
}

bool Renderer::startShowcaseRecording(const std::string& path) {
    return menuRecorder_.init(path.c_str(), width_, height_, 30);
}
void Renderer::stopShowcaseRecording() {
    menuRecorder_.finish();
}

}  // namespace ag

#endif  // _WIN32
