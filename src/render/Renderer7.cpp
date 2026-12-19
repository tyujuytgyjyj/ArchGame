// Phase 12: Material detail textures (D3D11 Texture2DArray + Ultra close-up detail,
// runtime tier switching keeping only the active tier in VRAM, flat-colour fallback)
// and official SINK transparent logo quad rendering.
#ifdef _WIN32

#include "render/Renderer.h"

#include <algorithm>
#include <fstream>
#include <array>
#include <cstring>
#include <vector>

#include "core/Log.h"
#include "miniz.h"
#include "render/Shaders.h"
#include "ui/SinkLogo.h"
#include "ui/OobeAssets.h"
#include "ui/OobeFont.h"

namespace ag {

namespace {
struct alignas(16) MaterialTexCB {
    float texParams[4];         // x tier (0..4), y filter (0 pixel, 1 smooth), z fadeDist, w hasNormals
    float texParams2[4];        // x closeUpDetail, y mipBias, z texSize, w detailFreq (1/m)
    float palTexMap[256][4];    // x matIndex (<0 unmapped), y tintMode, z tileVoxels, w rotFlags
    float matMean[18][4];       // xyz mean linear albedo, w baseRoughness
    float sand4kInfo[4];        // x loaded (0/1), y width, z mips, w 0
    float sand4kMean[3][4];     // 0=dense_sand, 1=Ground054, 2=Ground029
};
static_assert(sizeof(MaterialTexCB) % 16 == 0, "MaterialTexCB must be 16-byte aligned");

const char* tierDisplayName(int q) {
    static const char* kNames[5] = {"Off", "Low (16px)", "Medium (32px)", "High (64px)", "Ultra (128px)"};
    return kNames[std::clamp(q, 0, 4)];
}
}  // namespace

bool Renderer::initMaterialTextures(std::string& err) {
    // 1. Official SINK transparent logo shader & texture (embedded zlib RGBA8)
    std::string logoErr;
    if (psUiLogo_) {
        // already initialized early for shader-compile progress UI
    } else if (!makePixel(psUiLogo_, shaders::kUi, "PSLogo", logoErr)) {
        logf("ui: PSLogo failed to compile (%s); SINK logo disabled", logoErr.c_str());
    } else {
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
                logf("ui: loaded official SINK logo (%dx%d)", kSinkLogoW, kSinkLogoH);
            }
        }
        auto uploadRgba = [&](int slot, int w, int h, const uint8_t* px) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = (UINT)w;
            td.Height = (UINT)h;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd{px, (UINT)(w * 4), 0};
            if (SUCCEEDED(dev_->CreateTexture2D(&td, &sd, oobeTex_[slot].put()))) {
                dev_->CreateShaderResourceView(oobeTex_[slot].get(), nullptr, oobeSrv_[slot].put());
            }
        };
        auto loadZlibRgba = [&](int slot, int w, int h, const uint8_t* zbuf, uint32_t zlen, uint32_t rawLen) {
            std::vector<uint8_t> buf(rawLen);
            mz_ulong olen = (mz_ulong)buf.size();
            if (mz_uncompress(buf.data(), &olen, zbuf, (mz_ulong)zlen) == MZ_OK && olen == rawLen) {
                uploadRgba(slot, w, h, buf.data());
            }
        };
        auto loadZlibAlphaFont = [&](int slot, int w, int h, const uint8_t* zbuf, uint32_t zlen, uint32_t rawLen) {
            std::vector<uint8_t> g(rawLen);
            mz_ulong olen = (mz_ulong)g.size();
            if (mz_uncompress(g.data(), &olen, zbuf, (mz_ulong)zlen) == MZ_OK && olen == rawLen) {
                std::vector<uint8_t> buf((size_t)w * h * 4);
                for (size_t i = 0; i < (size_t)w * h; ++i) {
                    buf[i * 4 + 0] = 255;
                    buf[i * 4 + 1] = 255;
                    buf[i * 4 + 2] = 255;
                    buf[i * 4 + 3] = g[i];
                }
                uploadRgba(slot, w, h, buf.data());
            }
        };
        loadZlibRgba(1, kOobeCtrlW, kOobeCtrlH, kOobeCtrlZlib, kOobeCtrlZlibSize, kOobeCtrlRawSize);
        loadZlibRgba(2, kOobeKbMouseW, kOobeKbMouseH, kOobeKbMouseZlib, kOobeKbMouseZlibSize, kOobeKbMouseRawSize);
        loadZlibAlphaFont(3, kInterRegW, kInterRegH, kInterRegZlib, kInterRegZlibSize, kInterRegRawSize);
        loadZlibAlphaFont(4, kInterBoldW, kInterBoldH, kInterBoldZlib, kInterBoldZlibSize, kInterBoldRawSize);
        uint8_t white4x4[4 * 4 * 4];
        std::memset(white4x4, 255, sizeof(white4x4));
        uploadRgba(5, 4, 4, white4x4);
        logf("ui: loaded OOBE studio assets (ctrl %dx%d, kb+mouse %dx%d, Inter font)", kOobeCtrlW, kOobeCtrlH, kOobeKbMouseW, kOobeKbMouseH);
    }

    // 2. Material samplers (s5 = Point wrap for Pixel filter, s6 = Anisotropic wrap for Smooth filter)
    D3D11_SAMPLER_DESC sp{};
    sp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sp.AddressU = sp.AddressV = sp.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sp.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(dev_->CreateSamplerState(&sp, sampMatPoint_.put()))) {
        err = "CreateSamplerState(sampMatPoint) failed";
        return false;
    }
    D3D11_SAMPLER_DESC ss{};
    ss.Filter = D3D11_FILTER_ANISOTROPIC;
    ss.MaxAnisotropy = 8;
    ss.AddressU = ss.AddressV = ss.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    ss.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(dev_->CreateSamplerState(&ss, sampMatSmooth_.put()))) {
        err = "CreateSamplerState(sampMatSmooth) failed";
        return false;
    }

    // 3. MaterialTexCB constant buffer (b8)
    cbMatTex_ = makeBuffer(sizeof(MaterialTexCB), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr,
                           D3D11_CPU_ACCESS_WRITE);
    if (!cbMatTex_) {
        err = "CreateBuffer(cbMatTex) failed";
        return false;
    }

    if (devMode_) {
        texPakFallback_ = true;
        activeTexTier_ = 0;
        activeTexDetail_ = false;
        activeTexGpuMB_ = 0.0;
        std::memset(vfxMeta_, 0, sizeof(vfxMeta_));
        cbVfx_ = makeBuffer(sizeof(vfxMeta_), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_IMMUTABLE, vfxMeta_);
        logf("renderer: Dev Test Mode - flat palette shading (skipped textures.pak, sand_4k, and VFX flipbooks)");
        return true;
    }

    // 4. Open data/materials/textures.pak (with automatic fallback to legacy data/textures.pak)
    std::string pakErr;
    const char* texPath = "data/materials/textures.pak";
    if (!texPak_.open(texPath, pakErr)) {
        texPath = "data/textures.pak";
        if (!texPak_.open(texPath, pakErr)) {
            texPakFallback_ = true;
            activeTexTier_ = 0;
            activeTexDetail_ = false;
            activeTexGpuMB_ = 0.0;
            logf("textures: textures.pak unavailable (%s); falling back to flat voxel colours", pakErr.c_str());
            initSand4kPack();
            initVfxPacks();
            return true;
        }
    }
    texPakFallback_ = false;
    logf("textures: opened %s (%d materials, %d variants, %d tiers)",
         texPath, kTexMatCount, kTexVariants, kTexTierCount);
    syncMaterialTextures();
    initSand4kPack();
    initVfxPacks();
    return true;
}

void Renderer::syncMaterialTextures() {
    if (!settings_) return;
    int wantTier = texPakFallback_ ? 0 : std::clamp(settings_->video.textureQuality, 0, 4);
    if (warp_) wantTier = std::min(wantTier, 1);
    bool wantDetail = (!warp_ && wantTier == 4 && settings_->video.closeUpDetail != 0);
    if (wantTier == activeTexTier_ && wantDetail == activeTexDetail_) return;

    // Release previous tier GPU textures first so only ONE tier is ever resident in VRAM.
    matAlbedoSrv_.reset();
    matAlbedoTex_.reset();
    matNormalSrv_.reset();
    matNormalTex_.reset();
    detailAlbedoSrv_.reset();
    detailAlbedoTex_.reset();
    detailNormalSrv_.reset();
    detailNormalTex_.reset();
    detailMottleSrv_.reset();
    detailMottleTex_.reset();
    activeTexTier_ = 0;
    activeTexDetail_ = false;
    activeTexGpuMB_ = 0.0;
    activeTexHasNormals_ = false;
    activeTexSize_ = 0;

    if (wantTier == 0 || texPakFallback_) {
        logf("textures: switched to Off (0.00 MB VRAM)");
        return;
    }

    const int pakTier = wantTier - 1;
    TexTierData td;
    std::string err;
    if (!texPak_.loadTier(pakTier, td, err)) {
        logf("textures: failed to load tier %d (%s); falling back to flat colours", pakTier, err.c_str());
        texPakFallback_ = true;
        return;
    }

    const UINT arraySlices = td.sliceCount;
    const UINT mipLevels = td.mipCount;
    auto uploadArray = [&](const std::vector<uint8_t>& blob, DXGI_FORMAT fmt, Com<ID3D11Texture2D>& tex,
                           Com<ID3D11ShaderResourceView>& srv) -> bool {
        std::vector<D3D11_SUBRESOURCE_DATA> subs((size_t)arraySlices * mipLevels);
        size_t off = 0;
        for (UINT sl = 0; sl < arraySlices; ++sl) {
            for (UINT m = 0; m < mipLevels; ++m) {
                UINT dim = std::max(1u, td.tilePx >> m);
                UINT pitch = 0;
                size_t sz = 0;
                if (td.isBc7) {
                    UINT bx = (dim + 3u) / 4u;
                    pitch = bx * 16u;
                    sz = (size_t)pitch * bx;
                } else {
                    pitch = dim * 4u;
                    sz = (size_t)pitch * dim;
                }
                if (off + sz > blob.size()) return false;
                UINT idx = D3D11CalcSubresource(m, sl, mipLevels);
                subs[idx].pSysMem = blob.data() + off;
                subs[idx].SysMemPitch = pitch;
                subs[idx].SysMemSlicePitch = (UINT)sz;
                off += sz;
            }
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = td.tilePx;
        desc.Height = td.tilePx;
        desc.MipLevels = mipLevels;
        desc.ArraySize = arraySlices;
        desc.Format = fmt;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev_->CreateTexture2D(&desc, subs.data(), tex.put()))) return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
        srvd.Format = fmt;
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        srvd.Texture2DArray.MipLevels = mipLevels;
        srvd.Texture2DArray.ArraySize = arraySlices;
        return SUCCEEDED(dev_->CreateShaderResourceView(tex.get(), &srvd, srv.put()));
    };

    DXGI_FORMAT fmt0 = td.isBc7 ? DXGI_FORMAT_BC7_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    DXGI_FORMAT fmt1 = td.isBc7 ? DXGI_FORMAT_BC7_UNORM      : DXGI_FORMAT_R8G8B8A8_UNORM;
    if (!uploadArray(td.map0, fmt0, matAlbedoTex_, matAlbedoSrv_)) {
        logf("textures: failed to create albedo Texture2DArray for tier %d (bc7=%d)", pakTier, td.isBc7 ? 1 : 0);
        return;
    }
    if (td.hasNormalMap && !td.map1.empty()) {
        if (uploadArray(td.map1, fmt1, matNormalTex_, matNormalSrv_)) {
            activeTexHasNormals_ = true;
        }
    }

    if (wantDetail) {
        std::array<TexDetailData, kTexDetailCount> dd;
        if (texPak_.loadDetails(dd, err)) {
            auto upload2D = [&](const TexDetailData& d, DXGI_FORMAT fmt, Com<ID3D11Texture2D>& tex,
                                Com<ID3D11ShaderResourceView>& srv) -> bool {
                std::vector<D3D11_SUBRESOURCE_DATA> subs(d.mipCount);
                size_t off = 0;
                for (UINT m = 0; m < d.mipCount; ++m) {
                    UINT dim = std::max(1u, d.sizePx >> m);
                    UINT pitch = dim * 4u;
                    size_t sz = (size_t)pitch * dim;
                    if (off + sz > d.rgba.size()) return false;
                    subs[m].pSysMem = d.rgba.data() + off;
                    subs[m].SysMemPitch = pitch;
                    subs[m].SysMemSlicePitch = (UINT)sz;
                    off += sz;
                }
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = d.sizePx;
                desc.Height = d.sizePx;
                desc.MipLevels = d.mipCount;
                desc.ArraySize = 1;
                desc.Format = fmt;
                desc.SampleDesc.Count = 1;
                desc.Usage = D3D11_USAGE_IMMUTABLE;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(dev_->CreateTexture2D(&desc, subs.data(), tex.put()))) return false;
                return SUCCEEDED(dev_->CreateShaderResourceView(tex.get(), nullptr, srv.put()));
            };
            bool okA = upload2D(dd[0], DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, detailAlbedoTex_, detailAlbedoSrv_);
            bool okN = upload2D(dd[1], DXGI_FORMAT_R8G8B8A8_UNORM, detailNormalTex_, detailNormalSrv_);
            bool okM = upload2D(dd[2], DXGI_FORMAT_R8G8B8A8_UNORM, detailMottleTex_, detailMottleSrv_);
            activeTexDetail_ = okA && okN && okM;
        }
    }

    activeTexTier_ = wantTier;
    activeTexSize_ = (int)td.tilePx;
    activeTexGpuMB_ = (double)texPak_.tierGpuBytes(wantTier, activeTexDetail_) / (1024.0 * 1024.0);
    logf("textures: active tier %s, normals=%d, detail=%d, VRAM=%.2f MB",
         tierDisplayName(activeTexTier_), activeTexHasNormals_ ? 1 : 0, activeTexDetail_ ? 1 : 0, activeTexGpuMB_);
}


void Renderer::initSand4kPack() {
    if (warp_) { logf("sand_4k: skipped in WARP mode to preserve system RAM"); return; }
    const char* paths[4] = {
        "data/materials/sand_4k.pak",
        "data/sand_4k.pak",
        "../data/materials/sand_4k.pak",
        "../data/sand_4k.pak",
    };
    std::ifstream f;
    const char* used = nullptr;
    for (const char* p : paths) {
        f.open(p, std::ios::binary);
        if (f.is_open()) { used = p; break; }
    }
    if (!f.is_open()) {
        logf("sand_4k: sand_4k.pak not found (run BUILD_SAND_4K.bat to enable 4K photogrammetry beach sand)");
        return;
    }
    struct Header {
        char magic[4];
        uint32_t version, slices, width, height, mips;
    } hdr{};
    f.read((char*)&hdr, sizeof(hdr));
    if (!f || std::memcmp(hdr.magic, "AGSD", 4) != 0 || hdr.version != 1 || hdr.slices != 3 ||
        hdr.width == 0 || hdr.height == 0 || hdr.mips == 0) {
        logf("sand_4k: invalid header in %s", used);
        return;
    }
    f.read((char*)sand4kMean_, sizeof(sand4kMean_));
    uint64_t z0Size = 0, z1Size = 0;
    f.read((char*)&z0Size, sizeof(z0Size));
    f.read((char*)&z1Size, sizeof(z1Size));
    if (!f || z0Size == 0 || z1Size == 0 || z0Size > 256ull * 1024 * 1024 || z1Size > 256ull * 1024 * 1024) {
        logf("sand_4k: invalid payload sizes in %s", used);
        return;
    }
    std::vector<uint8_t> z0(z0Size), z1(z1Size);
    f.read((char*)z0.data(), (std::streamsize)z0Size);
    f.read((char*)z1.data(), (std::streamsize)z1Size);
    if (!f) {
        logf("sand_4k: truncated read in %s", used);
        return;
    }

    size_t sliceBytes = 0;
    for (uint32_t m = 0; m < hdr.mips; ++m) {
        uint32_t mw = std::max(1u, hdr.width >> m);
        uint32_t mh = std::max(1u, hdr.height >> m);
        uint32_t bx = std::max(1u, (mw + 3u) / 4u);
        uint32_t by = std::max(1u, (mh + 3u) / 4u);
        sliceBytes += (size_t)bx * by * 16u;  // BC7 = 16 bytes per 4x4 block
    }
    size_t rawTotal = sliceBytes * hdr.slices;
    std::vector<uint8_t> raw0(rawTotal), raw1(rawTotal);
    mz_ulong out0 = (mz_ulong)rawTotal, out1 = (mz_ulong)rawTotal;
    if (mz_uncompress(raw0.data(), &out0, z0.data(), (mz_ulong)z0Size) != MZ_OK || out0 != rawTotal ||
        mz_uncompress(raw1.data(), &out1, z1.data(), (mz_ulong)z1Size) != MZ_OK || out1 != rawTotal) {
        logf("sand_4k: zlib decompression failed in %s", used);
        return;
    }

    auto uploadBc7Array = [&](const std::vector<uint8_t>& blob, DXGI_FORMAT fmt,
                              Com<ID3D11Texture2D>& tex, Com<ID3D11ShaderResourceView>& srv) -> bool {
        std::vector<D3D11_SUBRESOURCE_DATA> subs(hdr.slices * hdr.mips);
        size_t off = 0;
        for (uint32_t sl = 0; sl < hdr.slices; ++sl) {
            for (uint32_t m = 0; m < hdr.mips; ++m) {
                uint32_t mw = std::max(1u, hdr.width >> m);
                uint32_t mh = std::max(1u, hdr.height >> m);
                uint32_t bx = std::max(1u, (mw + 3u) / 4u);
                uint32_t by = std::max(1u, (mh + 3u) / 4u);
                UINT pitch = bx * 16u;
                size_t sz = (size_t)pitch * by;
                D3D11_SUBRESOURCE_DATA& sd = subs[sl * hdr.mips + m];
                sd.pSysMem = blob.data() + off;
                sd.SysMemPitch = pitch;
                sd.SysMemSlicePitch = (UINT)sz;
                off += sz;
            }
        }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = hdr.width;
        td.Height = hdr.height;
        td.MipLevels = hdr.mips;
        td.ArraySize = hdr.slices;
        td.Format = fmt;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev_->CreateTexture2D(&td, subs.data(), tex.put()))) return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
        srvd.Format = fmt;
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        srvd.Texture2DArray.MipLevels = hdr.mips;
        srvd.Texture2DArray.ArraySize = hdr.slices;
        return SUCCEEDED(dev_->CreateShaderResourceView(tex.get(), &srvd, srv.put()));
    };

    if (!uploadBc7Array(raw0, DXGI_FORMAT_BC7_UNORM_SRGB, sand4kAlbedoTex_, sand4kAlbedoSrv_) ||
        !uploadBc7Array(raw1, DXGI_FORMAT_BC7_UNORM, sand4kPbrTex_, sand4kPbrSrv_)) {
        logf("sand_4k: failed to upload 4K BC7 Texture2DArrays");
        sand4kAlbedoSrv_.reset(); sand4kAlbedoTex_.reset();
        sand4kPbrSrv_.reset(); sand4kPbrTex_.reset();
        return;
    }
    sand4kLoaded_ = true;
    sand4kWidth_ = hdr.width;
    sand4kMips_ = hdr.mips;
    logf("sand_4k: loaded %ux%u BC7 (%u mips) from %s (Dense Sand + Ground054 + Ground029)",
         hdr.width, hdr.height, hdr.mips, used);
}

void Renderer::bindMaterialTextures() {
    if (!cbMatTex_) return;
    syncMaterialTextures();

    MaterialTexCB cb{};
    const bool enabled = (activeTexTier_ > 0 && matAlbedoSrv_ && !texPakFallback_);
    cb.texParams[0] = enabled ? (float)activeTexTier_ : 0.0f;
    cb.texParams[1] = settings_ ? (float)settings_->video.textureFilter : 0.0f;
    cb.texParams[2] = settings_ ? (float)std::clamp(settings_->video.textureFadeDist, 30, 300) : 60.0f;
    cb.texParams[3] = (enabled && activeTexHasNormals_ && matNormalSrv_) ? 1.0f : 0.0f;

    cb.texParams2[0] = (enabled && activeTexDetail_ && detailAlbedoSrv_ && detailNormalSrv_ && detailMottleSrv_) ? 1.0f : 0.0f;
    cb.texParams2[1] = (settings_ && settings_->video.textureFilter == 0) ? -0.25f : 0.0f;
    cb.texParams2[2] = (float)std::max(1, activeTexSize_);
    cb.texParams2[3] = 2.5f;  // ~4 cm micro-grain density (2.5 tiles/m on 512px detail texture)

    for (int i = 0; i < 256; ++i) {
        if (enabled) {
            const TexPalEntry& pm = texPak_.paletteMap()[i];
            cb.palTexMap[i][0] = (float)pm.matIdx;
            cb.palTexMap[i][1] = (float)pm.tintMode;
            cb.palTexMap[i][2] = 1.0f;  // 1 voxel (0.25 m) per tile
            cb.palTexMap[i][3] = 3.0f;  // bit0=rot90 + bit1=flipX enabled
        } else {
            cb.palTexMap[i][0] = -1.0f;
            cb.palTexMap[i][1] = 0.0f;
            cb.palTexMap[i][2] = 1.0f;
            cb.palTexMap[i][3] = 0.0f;
        }
    }
    for (int m = 0; m < kTexMatCount; ++m) {
        if (enabled) {
            const TexMatInfo& me = texPak_.materials()[m];
            cb.matMean[m][0] = me.meanLinR;
            cb.matMean[m][1] = me.meanLinG;
            cb.matMean[m][2] = me.meanLinB;
            cb.matMean[m][3] = me.roughBase;
        } else {
            cb.matMean[m][0] = cb.matMean[m][1] = cb.matMean[m][2] = 0.5f;
            cb.matMean[m][3] = 0.85f;
        }
    }

    cb.sand4kInfo[0] = (sand4kLoaded_ && sand4kAlbedoSrv_ && sand4kPbrSrv_) ? 1.0f : 0.0f;
    cb.sand4kInfo[1] = (float)sand4kWidth_;
    cb.sand4kInfo[2] = (float)sand4kMips_;
    cb.sand4kInfo[3] = 0.0f;
    for (int s = 0; s < 3; ++s) {
        for (int c = 0; c < 4; ++c) cb.sand4kMean[s][c] = sand4kLoaded_ ? sand4kMean_[s][c] : 0.5f;
    }

    D3D11_MAPPED_SUBRESOURCE mapped;
    if (SUCCEEDED(ctx_->Map(cbMatTex_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &cb, sizeof(cb));
        ctx_->Unmap(cbMatTex_.get(), 0);
    }

    ID3D11Buffer* cbs[1] = {cbMatTex_.get()};
    ctx_->PSSetConstantBuffers(8, 1, cbs);

    ID3D11ShaderResourceView* srvs[7] = {
        matAlbedoSrv_.get(), matNormalSrv_.get(),
        detailAlbedoSrv_.get(), detailNormalSrv_.get(), detailMottleSrv_.get(),
        sand4kAlbedoSrv_.get(), sand4kPbrSrv_.get()
    };
    ctx_->PSSetShaderResources(27, 7, srvs);

    ID3D11SamplerState* samps[2] = {sampMatPoint_.get(), sampMatSmooth_.get()};
    ctx_->PSSetSamplers(5, 2, samps);
}

void Renderer::drawUiLogos(const Ui& ui) {
    const auto& logos = ui.logos();
    if (logos.empty() || !psUiLogo_) return;

    auto srvFor = [&](int id) -> ID3D11ShaderResourceView* {
        if (id == 0) return sinkLogoSrv_.get();
        if (id >= 1 && id < 6) return oobeSrv_[id].get();
        return sinkLogoSrv_.get();
    };

    std::vector<UiVertex> lv;
    lv.reserve(logos.size() * 6);
    struct Batch { int texId; UINT start; UINT count; };
    std::vector<Batch> batches;
    for (const auto& q : logos) {
        if (!srvFor(q.texId)) continue;
        uint32_t c = col::alpha(q.color, std::clamp(q.alpha, 0.0f, 1.0f));
        float x0 = q.x, y0 = q.y, x1 = q.x + q.w, y1 = q.y + q.h;
        UINT start = (UINT)lv.size();
        lv.push_back({x0, y0, q.u0, q.v0, c});
        lv.push_back({x1, y0, q.u1, q.v0, c});
        lv.push_back({x1, y1, q.u1, q.v1, c});
        lv.push_back({x0, y0, q.u0, q.v0, c});
        lv.push_back({x1, y1, q.u1, q.v1, c});
        lv.push_back({x0, y1, q.u0, q.v1, c});
        if (!batches.empty() && batches.back().texId == q.texId) {
            batches.back().count += 6;
        } else {
            batches.push_back({q.texId, start, 6});
        }
    }
    if (lv.empty()) return;
    dynamicUpload(uiVB_, uiCap_, D3D11_BIND_VERTEX_BUFFER, lv.data(), (UINT)(lv.size() * sizeof(UiVertex)));
    ctx_->PSSetShader(psUiLogo_.get(), nullptr, 0);
    UINT us = sizeof(UiVertex), z = 0;
    ID3D11Buffer* ub = uiVB_.get();
    ctx_->IASetVertexBuffers(0, 1, &ub, &us, &z);
    for (const auto& b : batches) {
        ID3D11ShaderResourceView* ls = srvFor(b.texId);
        ctx_->PSSetShaderResources(0, 1, &ls);
        ctx_->Draw(b.count, b.start);
        ++drawCalls_;
    }
}

void Renderer::initVfxPacks() {
    std::memset(vfxMeta_, 0, sizeof(vfxMeta_));
    if (warp_) { cbVfx_ = makeBuffer(sizeof(vfxMeta_), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_IMMUTABLE, vfxMeta_); logf("vfx: skipped Multi-PAK flipbooks in WARP mode (using procedural fallback)"); return; }
    struct PackDef { const char* path; int baseSlot; };
    static const PackDef kPacks[4] = {
        {"data/effects/fire/fire_explosions.pak", 0},
        {"data/effects/smoke/smoke_plumes.pak",   3},
        {"data/effects/dust/dust_collapse.pak",   5},
        {"data/effects/water/water_spray.pak",    7},
    };
    int packsOk = 0, sheetsOk = 0;
    double vramBytes = 0.0;
    for (const auto& pk : kPacks) {
        std::ifstream f(pk.path, std::ios::binary);
        if (!f) continue;
        struct Hdr { char magic[4]; uint32_t ver, count, xorKey, crc, r0, r1, r2; } hdr{};
        if (!f.read((char*)&hdr, sizeof(hdr))) continue;
        if (std::memcmp(hdr.magic, "SVFX", 4) != 0 || hdr.ver != 1 || hdr.count == 0 || hdr.count > 4) {
            logf("vfx: invalid header in %s", pk.path);
            continue;
        }
        struct Entry { uint32_t w, h, cols, rows, frames, zsize; };
        Entry ent[4]{};
        if (!f.read((char*)ent, sizeof(Entry) * hdr.count)) continue;
        mz_ulong crcCalc = 0;
        std::vector<uint8_t> decoded[4];
        bool ok = true;
        for (uint32_t i = 0; i < hdr.count; ++i) {
            std::vector<uint8_t> enc(ent[i].zsize);
            if (!f.read((char*)enc.data(), (std::streamsize)enc.size())) { ok = false; break; }
            uint8_t k[4] = {
                (uint8_t)(hdr.xorKey & 0xFFu),
                (uint8_t)((hdr.xorKey >> 8) & 0xFFu),
                (uint8_t)((hdr.xorKey >> 16) & 0xFFu),
                (uint8_t)((hdr.xorKey >> 24) & 0xFFu),
            };
            for (size_t j = 0; j < enc.size(); ++j) enc[j] ^= k[j & 3];
            size_t rawSz = (size_t)ent[i].w * (size_t)ent[i].h * 4u;
            decoded[i].resize(rawSz);
            mz_ulong outLen = (mz_ulong)rawSz;
            if (mz_uncompress(decoded[i].data(), &outLen, enc.data(), (mz_ulong)enc.size()) != MZ_OK || outLen != rawSz) {
                ok = false; break;
            }
            crcCalc = mz_crc32(crcCalc, decoded[i].data(), rawSz);
        }
        if (!ok || (uint32_t)crcCalc != hdr.crc) {
            logf("vfx: CRC/decode error in %s (got 0x%08x, want 0x%08x)", pk.path, (uint32_t)crcCalc, hdr.crc);
            continue;
        }
        for (uint32_t i = 0; i < hdr.count; ++i) {
            int slot = pk.baseSlot + (int)i;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = ent[i].w;
            td.Height = ent[i].h;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd{decoded[i].data(), ent[i].w * 4u, 0};
            if (SUCCEEDED(dev_->CreateTexture2D(&td, &sd, vfxTex_[slot].put()))) {
                dev_->CreateShaderResourceView(vfxTex_[slot].get(), nullptr, vfxSrv_[slot].put());
                vfxMeta_[slot][0] = (float)ent[i].cols;
                vfxMeta_[slot][1] = (float)ent[i].rows;
                vfxMeta_[slot][2] = (float)ent[i].frames;
                vfxMeta_[slot][3] = 1.0f;
                vramBytes += (double)ent[i].w * (double)ent[i].h * 4.0;
                ++sheetsOk;
            }
        }
        ++packsOk;
    }
    cbVfx_ = makeBuffer(sizeof(vfxMeta_), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_IMMUTABLE, vfxMeta_);
    if (packsOk > 0) {
        logf("vfx: loaded %d/4 Multi-PAK CC0 flipbook packs (%d sheets, %.2f MB VRAM)", packsOk, sheetsOk, vramBytes / (1024.0 * 1024.0));
    } else {
        logf("vfx: no data/effects/*/*.pak found; using procedural particle fallback");
    }
}

void Renderer::bindVfxTextures() {
    ID3D11Buffer* cb = cbVfx_.get();
    ctx_->PSSetConstantBuffers(9, 1, &cb);
    ID3D11ShaderResourceView* srvs[9] = {
        vfxSrv_[0].get(), vfxSrv_[1].get(), vfxSrv_[2].get(), vfxSrv_[3].get(),
        vfxSrv_[4].get(), vfxSrv_[5].get(), vfxSrv_[6].get(), vfxSrv_[7].get(),
        vfxSrv_[8].get(),
    };
    ctx_->PSSetShaderResources(0, 9, srvs);
    ID3D11ShaderResourceView* cn = cloudNoiseSrv_.get();
    ctx_->PSSetShaderResources(11, 1, &cn);
    ID3D11ShaderResourceView* d = depthCopySrv_.get();
    ctx_->PSSetShaderResources(14, 1, &d);
}

std::string Renderer::textureTierName() const {
    return tierDisplayName(activeTexTier_);
}

}  // namespace ag

#endif  // _WIN32
