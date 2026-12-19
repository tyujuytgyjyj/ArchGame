// Weather rendering: the WeatherCB (b7), the top-down rain-occlusion map (what shelters from the
// rain: roofs, slabs, canopies, debris), rain streaks and splashes, lightning channels, rain on
// the lens and the previous-frame scene used by the wet screen-space reflections on High / Ultra.
#ifdef _WIN32

#include "render/Renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "core/Log.h"
#include "render/Shaders.h"
#include "render/Shaders4.h"
#include "render/Shaders6.h"

namespace ag {

namespace {
struct WeatherCBData {
    float weather[4], weather2[4], weather3[4], weather4[4], weather5[4], weather6[4];
    float prevVP[16];
};
static_assert(sizeof(WeatherCBData) == 160, "WeatherCB layout must match kCommon");
const int kOccTexels[4] = {256, 384, 512, 512};
const float kOccSize[4] = {128.0f, 160.0f, 192.0f, 224.0f};
const int kNearDrops[4] = {3000, 5500, 9000, 14000};
const int kFarDrops[4] = {1800, 3000, 5000, 8000};
const int kSplashGrid[4] = {36, 48, 64, 80};
const float kSsrSteps[4] = {0, 0, 24, 40};
}  // namespace

bool Renderer::initWeather(std::string& err) {
    cbWeather_ = makeBuffer(sizeof(WeatherCBData), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
    if (!cbWeather_) { err = "weather constant buffer"; return false; }
    if (devMode_) { fx_.weather = false; return true; }
    std::string e2;
    D3D11_INPUT_ELEMENT_DESC il[] = {
        {"BOLTA", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"BOLTB", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    bool ok = makeShader(shRain_, shaders::kWeather, "VSRain", "PSRain", nullptr, 0, e2) &&
              makeShader(shSplash_, shaders::kWeather, "VSSplash", "PSSplash", nullptr, 0, e2) &&
              makeShader(shBolt_, shaders::kWeather, "VSBolt", "PSBolt", il, 2, e2) &&
              makePixel(psLens_, shaders::kWeather, "PSLens", e2) &&
              makePixel(psRainbow_, shaders::kWeather, "PSRainbow", e2);
    optionalFx(ok, fx_.weather, "Rain, splashes, lightning channels, lens drops", "wet surfaces and storm lighting only", e2);
    return true;
}

void Renderer::updateWeatherCB(const FrameData& f) {
    const WeatherFrame& w = f.weather;
    int q = std::clamp(vid_.weatherQuality, 0, 3);
    WeatherCBData cb{};
    cb.weather[0] = w.wetness;
    cb.weather[1] = w.rain;
    cb.weather[2] = w.storm;
    cb.weather[3] = w.flash;
    cb.weather2[0] = w.flashPos.x;
    cb.weather2[1] = w.flashPos.y;
    cb.weather2[2] = w.flashPos.z;
    cb.weather2[3] = w.puddles;
    cb.weather3[0] = w.wind.x;
    cb.weather3[1] = w.wind.y;
    int ssrQ = std::max(q, std::clamp(vid_.ambientOcclusion, 0, 3));
    bool ssr = kSsrSteps[ssrQ] > 0 && wetPrevValid_ && colorCopySrv_ && depthCopySrv_;
    cb.weather3[2] = ssr ? (float)kSsrSteps[ssrQ] : 0.0f;
    cb.weather3[3] = rainOccValid_ ? 1.0f : 0.0f;
    cb.weather4[0] = rainOccCentre_.x - rainOccSize_ * 0.5f;
    cb.weather4[1] = rainOccCentre_.z - rainOccSize_ * 0.5f;
    cb.weather4[2] = rainOccSize_;
    cb.weather4[3] = rainOccTop_;
    cb.weather5[0] = rainOccRange_;
    cb.weather5[1] = (float)q;
    cb.weather5[2] = (float)std::fmod(f.time, 3600.0);
    cb.weather5[3] = (float)rainOccN_;
    cb.weather6[0] = w.lens;
    cb.weather6[1] = q >= 3 ? 140.0f : 80.0f;
    cb.weather6[2] = w.sunshower;
    cb.weather6[3] = w.rainbow;
    std::memcpy(cb.prevVP, wetPrevVP_.m, 64);
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx_->Map(cbWeather_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, &cb, sizeof(cb));
        ctx_->Unmap(cbWeather_.get(), 0);
    }
    ID3D11Buffer* b = cbWeather_.get();
    ctx_->VSSetConstantBuffers(7, 1, &b);
    ctx_->PSSetConstantBuffers(7, 1, &b);
    ctx_->CSSetConstantBuffers(7, 1, &b);
}

bool Renderer::weatherActive(const FrameData& f) const {
    return f.weather.rain > 0.001f || f.weather.wetness > 0.002f;
}

// Top-down depth of everything that can keep rain off: roofs, slabs, balconies, canopies, props,
// fallen pieces. Rendered with the shadow vertex shaders from straight above, a few times a
// second (or when the camera moved a few metres), only while it rains or the city is wet.
void Renderer::renderRainOcclusion(const FrameData& f) {
    if (!weatherActive(f)) { rainOccValid_ = false; return; }
    int q = std::clamp(vid_.weatherQuality, 0, 3);
    int n = kOccTexels[q];
    if (n != rainOccN_) {
        rainOccTex_.reset();
        rainOccDsv_.reset();
        rainOccSrv_.reset();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = (UINT)n;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_TYPELESS;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, rainOccTex_.put()))) { rainOccN_ = 0; return; }
        D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
        dd.Format = DXGI_FORMAT_D32_FLOAT;
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R32_FLOAT;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        if (FAILED(dev_->CreateDepthStencilView(rainOccTex_.get(), &dd, rainOccDsv_.put())) ||
            FAILED(dev_->CreateShaderResourceView(rainOccTex_.get(), &sd, rainOccSrv_.put()))) {
            rainOccTex_.reset();
            rainOccN_ = 0;
            return;
        }
        rainOccN_ = n;
        rainOccValid_ = false;
    }
    float size = kOccSize[q];
    float texel = size / n;
    Vec3 c(std::floor(f.camPos.x / texel) * texel, 0, std::floor(f.camPos.z / texel) * texel);
    bool moved = !rainOccValid_ || std::fabs(c.x - rainOccCentre_.x) > size * 0.08f || std::fabs(c.z - rainOccCentre_.z) > size * 0.08f ||
                 std::fabs(f.camPos.y - rainOccCamY_) > 30.0f || size != rainOccSize_;
    if (!moved && f.time - rainOccTime_ < 0.25) return;
    rainOccTime_ = f.time;
    rainOccCamY_ = f.camPos.y;
    float top = f.camPos.y + 260.0f, range = 520.0f;
    Mat4 view = Mat4::lookAt(Vec3(c.x, top, c.z), Vec3(c.x, top - 1.0f, c.z), Vec3(0, 0, -1));
    Mat4 proj = Mat4::ortho(-size * 0.5f, size * 0.5f, -size * 0.5f, size * 0.5f, 0.0f, range);
    Mat4 vp = proj * view;
    ID3D11ShaderResourceView* nullSrv[3] = {};
    ctx_->PSSetShaderResources(24, 3, nullSrv);
    ctx_->VSSetShaderResources(24, 3, nullSrv);
    ctx_->OMSetRenderTargets(0, nullptr, rainOccDsv_.get());
    ctx_->ClearDepthStencilView(rainOccDsv_.get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
    D3D11_VIEWPORT vpt{0, 0, (float)n, (float)n, 0, 1};
    ctx_->RSSetViewports(1, &vpt);
    ctx_->RSSetState(rsNoCull_.get());
    ctx_->OMSetDepthStencilState(dsShadow_.get(), 0);
    ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
    ctx_->PSSetShader(nullptr, nullptr, 0);
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx_->Map(cbShadow_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, vp.m, 64);
        ctx_->Unmap(cbShadow_.get(), 0);
    }
    ctx_->VSSetConstantBuffers(4, 1, cbShadow_.GetAddressOf());
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->IASetInputLayout(ilShadowVoxel_.get());
    ctx_->VSSetShader(vsShadowVoxel_.get(), nullptr, 0);
    UINT strides[2] = {8, 48}, offs[2] = {0, 0};
    ID3D11Buffer* vbs[2] = {poolVB_.get(), instVB_.get()};
    ctx_->IASetVertexBuffers(0, 2, vbs, strides, offs);
    ctx_->IASetIndexBuffer(poolIB_.get(), DXGI_FORMAT_R32_UINT, 0);
    float half = size * 0.5f + 6.0f;
    for (const auto& d : shadowChunkDraws_) {
        if (!d.g->opaque) continue;
        if (std::fabs(d.centre.x - c.x) > half || std::fabs(d.centre.z - c.z) > half) continue;
        ctx_->DrawIndexedInstanced(d.g->opaque, 1, d.g->iOff, (INT)d.g->vOff, d.slot);
        ++drawCalls_;
    }
    for (const auto& d : shadowPropDraws_) {
        if (!d.g->opaque) continue;
        ctx_->DrawIndexedInstanced(d.g->opaque, d.count, d.g->iOff, (INT)d.g->vOff, d.slot);
        ++drawCalls_;
    }
    for (const auto& d : shadowBodyDraws_) {
        if (!d.g->opaque) continue;
        if (std::fabs(d.centre.x - c.x) > half + d.radius || std::fabs(d.centre.z - c.z) > half + d.radius) continue;
        ID3D11Buffer* bv[2] = {d.g->vb.get(), instVB_.get()};
        ctx_->IASetVertexBuffers(0, 2, bv, strides, offs);
        ctx_->IASetIndexBuffer(d.g->ib.get(), DXGI_FORMAT_R32_UINT, 0);
        ctx_->DrawIndexedInstanced(d.g->opaque, 1, 0, 0, d.slot);
        ++drawCalls_;
    }
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    rainOccCentre_ = c;
    rainOccSize_ = size;
    rainOccTop_ = top;
    rainOccRange_ = range;
    rainOccValid_ = true;
}

// t24 rain occlusion (VS + PS), t25/t26 the previous frame's opaque scene for wet SSR (PS)
void Renderer::bindWeatherResources(bool prevScene) {
    ID3D11ShaderResourceView* occ = rainOccValid_ ? rainOccSrv_.get() : nullptr;
    ctx_->PSSetShaderResources(24, 1, &occ);
    ctx_->VSSetShaderResources(24, 1, &occ);
    ID3D11ShaderResourceView* prev[2] = {nullptr, nullptr};
    if (prevScene && wetPrevValid_ && (kSsrSteps[std::clamp(vid_.weatherQuality, 0, 3)] > 0 || vid_.ambientOcclusion >= 2)) {
        prev[0] = colorCopySrv_.get();
        prev[1] = depthCopySrv_.get();
    }
    ctx_->PSSetShaderResources(25, 2, prev);
}

void Renderer::drawBolts(const FrameData& f) {
    if (!fx_.weather || f.weather.bolts.empty()) return;
    std::vector<float> d;
    d.reserve(f.weather.bolts.size() * 8);
    for (const BoltSegment& s : f.weather.bolts) {
        if (s.intensity <= 0.002f) continue;
        d.insert(d.end(), {s.a.x, s.a.y, s.a.z, s.width, s.b.x, s.b.y, s.b.z, s.intensity});
    }
    if (d.empty()) return;
    dynamicUpload(boltInst_, boltInstCap_, D3D11_BIND_VERTEX_BUFFER, d.data(), (UINT)(d.size() * 4));
    ctx_->OMSetBlendState(bsAdd_.get(), nullptr, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dsRead_.get(), 0);
    ctx_->RSSetState(rsNoCull_.get());
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->IASetInputLayout(shBolt_.il.get());
    ctx_->VSSetShader(shBolt_.vs.get(), nullptr, 0);
    ctx_->PSSetShader(shBolt_.ps.get(), nullptr, 0);
    UINT stride = 32, zero = 0;
    ID3D11Buffer* vb = boltInst_.get();
    ctx_->IASetVertexBuffers(0, 1, &vb, &stride, &zero);
    ctx_->DrawInstanced(6, (UINT)(d.size() / 8), 0, 0);
    ++drawCalls_;
}

void Renderer::drawRain(const FrameData& f) {
    if (!fx_.weather || f.weather.rain < 0.005f) return;
    int q = std::clamp(vid_.weatherQuality, 0, 3);
    // the drops read lights, sky and terrain in the vertex shader
    ID3D11ShaderResourceView* common[4] = {shadowSrv_.get(), skyLutSrv_.get(), sandFineSrv_.get(), cloudNoiseSrv_.get()};
    ctx_->VSSetShaderResources(8, 4, common);
    ID3D11ShaderResourceView* terr[2] = {terrHSrv_.get(), terrSSrv_.get()};
    ctx_->VSSetShaderResources(19, 2, terr);
    ID3D11ShaderResourceView* cl[3] = {lightSrv_.get(), clusterIdxSrv_.get(), clusterCntSrv_.get()};
    if (!clusterOn_) cl[0] = cl[1] = cl[2] = nullptr;
    ctx_->VSSetShaderResources(21, 3, cl);
    bindWeatherResources(false);
    ctx_->OMSetBlendState(bsAlpha_.get(), nullptr, 0xFFFFFFFF);
    ctx_->OMSetDepthStencilState(dsRead_.get(), 0);
    ctx_->RSSetState(rsNoCull_.get());
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    float pixAngle = 2.0f * std::tan(f.fovY * 0.5f) / std::max(1, sceneH_);
    // far curtain first (behind), then the near drops
    ctx_->VSSetShader(shRain_.vs.get(), nullptr, 0);
    ctx_->PSSetShader(shRain_.ps.get(), nullptr, 0);
    UINT farN = (UINT)(kFarDrops[q] * std::min(1.0f, f.weather.rain * 1.2f));
    if (farN) {
        setPass(1.0f, 90.0f, 50.0f, 0.13f, 9.5f, 0.07f, 2.0f, pixAngle);
        ctx_->DrawInstanced(6, farN, 0, 0);
        ++drawCalls_;
    }
    UINT nearN = (UINT)(kNearDrops[q] * std::min(1.0f, f.weather.rain * 1.2f));
    if (nearN) {
        setPass(0.0f, 22.0f, 16.0f, 0.24f, 9.0f, 0.045f, 0.35f, pixAngle);
        ctx_->DrawInstanced(6, nearN, 0, 0);
        ++drawCalls_;
    }
    // splashes on every open surface around the camera
    int g = kSplashGrid[q];
    ctx_->VSSetShader(shSplash_.vs.get(), nullptr, 0);
    ctx_->PSSetShader(shSplash_.ps.get(), nullptr, 0);
    setPass((float)g, 0.5f, 0.085f, 0.55f);
    ctx_->DrawInstanced(6, (UINT)(g * g), 0, 0);
    ++drawCalls_;
    ctx_->PSSetConstantBuffers(3, 1, cbPass_.GetAddressOf());
}

// The rainbow: a full-screen additive pass over the finished scene, placed on the cone around
// the antisolar point; geometry closer than the sunlit rain curtain hides it.
void Renderer::drawRainbow(const FrameData& f) {
    if (!fx_.weather || f.weather.rainbow < 0.003f || !psRainbow_) return;
    fullscreen(psRainbow_.get(), hdrRtv_.get(), sceneW_, sceneH_, {nullptr, depthCopySrv_.get()}, bsAdd_.get());
}

void Renderer::drawLensDrops(const FrameData& f) {
    if (!fx_.weather || f.weather.lens < 0.01f || !tempTex_ || !psLens_) return;
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    ctx_->CopyResource(tempTex_.get(), hdrTex_.get());
    fullscreen(psLens_.get(), hdrRtv_.get(), sceneW_, sceneH_, {tempSrv_.get()});
}

// F12: the back buffer (what is on screen, HUD included; F9 hides the HUD) as a 24-bit BMP.
void Renderer::saveScreenshot() {
    std::string path = screenshotPath_;
    screenshotPath_.clear();
    ID3D11Texture2D* back = nullptr;
    if (FAILED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)) || !back) return;
    D3D11_TEXTURE2D_DESC td;
    back->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;
    Com<ID3D11Texture2D> staging;
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, staging.put()))) { back->Release(); return; }
    ctx_->CopyResource(staging.get(), back);
    back->Release();
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx_->Map(staging.get(), 0, D3D11_MAP_READ, 0, &m))) return;
    const int w = (int)td.Width, h = (int)td.Height;
    const int rowBytes = (w * 3 + 3) & ~3;
    std::vector<uint8_t> img((size_t)rowBytes * h, 0);
    bool bgra = td.Format == DXGI_FORMAT_B8G8R8A8_UNORM || td.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    for (int y = 0; y < h; ++y) {
        const uint8_t* src = (const uint8_t*)m.pData + (size_t)y * m.RowPitch;
        uint8_t* dst = img.data() + (size_t)(h - 1 - y) * rowBytes;   // BMP rows go bottom-up
        for (int x = 0; x < w; ++x) {
            const uint8_t* px = src + x * 4;
            dst[x * 3 + 0] = bgra ? px[0] : px[2];
            dst[x * 3 + 1] = px[1];
            dst[x * 3 + 2] = bgra ? px[2] : px[0];
        }
    }
    ctx_->Unmap(staging.get(), 0);
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::ofstream f(path, std::ios::binary);
    if (!f) { logf("screenshot: cannot write %s", path.c_str()); return; }
    uint32_t dataSize = (uint32_t)img.size(), fileSize = 54 + dataSize;
    uint8_t hdr[54] = {'B', 'M'};
    auto put32 = [&](int at, uint32_t v) { for (int i = 0; i < 4; ++i) hdr[at + i] = (uint8_t)(v >> (8 * i)); };
    put32(2, fileSize);
    put32(10, 54);
    put32(14, 40);
    put32(18, (uint32_t)w);
    put32(22, (uint32_t)h);
    hdr[26] = 1;
    hdr[28] = 24;
    put32(34, dataSize);
    put32(38, 2835);
    put32(42, 2835);
    f.write((const char*)hdr, 54);
    f.write((const char*)img.data(), (std::streamsize)img.size());
    logf("screenshot: %s (%dx%d)", path.c_str(), w, h);
}

}  // namespace ag

#endif  // _WIN32
