// Phase 5 rendering: terrain height textures, the deformable sand windows, the fine near-field
// terrain mesh, clustered lighting (street lamps, fires, aircraft lights) and instanced smooth
// meshes (beach objects, aircraft). Windows only.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

#include "core/Log.h"
#include "game/MeshBank.h"
#include "game/SandField.h"
#include "game/Simulation.h"
#include "render/FrameCB.h"
#include "render/Renderer.h"
#include "render/Shaders.h"
#include "render/Shaders4.h"
#include "voxel/TerrainSystem.h"
#include "world/WorldData.h"

namespace ag {

static int posMod(int a, int m) { int r = a % m; return r < 0 ? r + m : r; }

bool Renderer::initPhase5(std::string& err) {
    // instanced smooth meshes: required (aircraft are drawn with them)
    const D3D11_INPUT_ELEMENT_DESC ilMesh[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"INST", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"INST", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"INST", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"ITINT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"IEXTRA", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 64, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    if (!makeShader(shMesh_, shaders::kMesh, "VSMain", "PSMain", ilMesh, 8, err)) return false;
    if (devMode_) {
        fx_.nearTerrain = false;
        fx_.clusters = false;
        clusterCB_ = makeBuffer(112, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
        return true;
    }
    {
        std::vector<uint8_t> code;
        bool ok = compile(shaders::kShadow, "VSMesh", "vs_5_0", code, err) &&
                  SUCCEEDED(dev_->CreateVertexShader(code.data(), code.size(), nullptr, vsShadowMesh_.put())) &&
                  SUCCEEDED(dev_->CreateInputLayout(ilMesh, 8, code.data(), code.size(), ilShadowMesh_.put()));
        if (!ok && err.empty()) err = "kShadow.hlsl : VSMesh could not be created";
        optionalFx(ok, fx_.shadows, "Shadows", "no sun shadows", err);
    }
    // fine near-field terrain
    {
        const D3D11_INPUT_ELEMENT_DESC ilN[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        std::vector<uint8_t> code;
        bool ok = compile(shaders::kTerrain, "VSNear", "vs_5_0", code, err) &&
                  SUCCEEDED(dev_->CreateVertexShader(code.data(), code.size(), nullptr, vsNear_.put())) &&
                  SUCCEEDED(dev_->CreateInputLayout(ilN, 1, code.data(), code.size(), ilNear_.put()));
        if (!ok && err.empty()) err = "kTerrain.hlsl : VSNear could not be created";
        optionalFx(ok, fx_.nearTerrain, "Fine near terrain / sand relief", "2 m terrain, sand relief as shading only", err);
    }
    // clustered lights
    optionalFx(makeCompute(csCluster_, shaders::kCluster, err), fx_.clusters, "Clustered lights", "16 nearest lights", err);
    clusterCB_ = makeBuffer(112, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr, D3D11_CPU_ACCESS_WRITE);
    return true;
}

// ------------------------------------------------------- terrain textures --

void Renderer::ensureTerrainTextures(Simulation* sim) {
    const world::Terrain& T = sim->data().terrain;
    TerrainSystem& ts = sim->terrain();
    if (T.n < 2) return;
    auto surfByte = [&](int x, int z) {
        uint8_t s = T.surface[(size_t)z * T.n + x] & 15;
        uint8_t sc = ts.scorchAt(x, z);
        return (uint8_t)(s | ((sc >> 4) << 4));
    };
    if (!terrHTex_ || terrN_ != T.n) {
        terrN_ = T.n;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = (UINT)T.n;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        td.Format = DXGI_FORMAT_R16_UNORM;
        D3D11_SUBRESOURCE_DATA sd{T.heights.data(), (UINT)T.n * 2, 0};
        terrHTex_.reset();
        terrHSrv_.reset();
        if (FAILED(dev_->CreateTexture2D(&td, &sd, terrHTex_.put()))) { logf("renderer: terrain height texture failed"); terrN_ = 0; return; }
        dev_->CreateShaderResourceView(terrHTex_.get(), nullptr, terrHSrv_.put());
        std::vector<uint8_t> surf((size_t)T.n * T.n);
        for (int z = 0; z < T.n; ++z)
            for (int x = 0; x < T.n; ++x) surf[(size_t)z * T.n + x] = (uint8_t)(T.surface[(size_t)z * T.n + x] & 15);
        td.Format = DXGI_FORMAT_R8_UINT;
        D3D11_SUBRESOURCE_DATA ss{surf.data(), (UINT)T.n, 0};
        terrSTex_.reset();
        terrSSrv_.reset();
        dev_->CreateTexture2D(&td, &ss, terrSTex_.put());
        dev_->CreateShaderResourceView(terrSTex_.get(), nullptr, terrSSrv_.put());
        terrLogPos_ = 0;
        logf("renderer: terrain textures %dx%d (%.1f MB)", T.n, T.n, T.n * (double)T.n * 3 / 1048576.0);
    }
    // mirror craters / scorch marks (changed tiles only)
    if (ts.changeCounter() == terrLogPos_) return;
    std::vector<std::pair<int, int>> tiles;
    if (!ts.changesSince(terrLogPos_, tiles)) {
        tiles.clear();   // log overflow: refresh everything that ever changed is unknown -> all tiles
        int nt = (T.n - 1 + kTerrainTileCells - 1) / kTerrainTileCells;
        for (int z = 0; z < nt; ++z)
            for (int x = 0; x < nt; ++x) tiles.push_back({x, z});
    }
    terrLogPos_ = ts.changeCounter();
    std::vector<uint16_t> hb;
    std::vector<uint8_t> sb;
    for (auto& t : tiles) {
        int x0 = std::max(0, t.first * kTerrainTileCells - 1), z0 = std::max(0, t.second * kTerrainTileCells - 1);
        int x1 = std::min(T.n, t.first * kTerrainTileCells + kTerrainTileCells + 2), z1 = std::min(T.n, t.second * kTerrainTileCells + kTerrainTileCells + 2);
        if (x1 <= x0 || z1 <= z0) continue;
        int w = x1 - x0, h = z1 - z0;
        hb.resize((size_t)w * h);
        sb.resize((size_t)w * h);
        for (int z = 0; z < h; ++z)
            for (int x = 0; x < w; ++x) {
                hb[(size_t)z * w + x] = T.heights[(size_t)(z0 + z) * T.n + x0 + x];
                sb[(size_t)z * w + x] = surfByte(x0 + x, z0 + z);
            }
        D3D11_BOX box{(UINT)x0, (UINT)z0, 0, (UINT)x1, (UINT)z1, 1};
        ctx_->UpdateSubresource(terrHTex_.get(), 0, &box, hb.data(), (UINT)w * 2, 0);
        ctx_->UpdateSubresource(terrSTex_.get(), 0, &box, sb.data(), (UINT)w, 0);
    }
}

// ------------------------------------------------------------- sand GPU --
// Two toroidal windows that follow the camera: 5 cm (fine) and 40 cm (coarse). A tile's
// position in the texture is (tile index mod window), so moving only uploads the new rows.

void Renderer::updateSand(const FrameData& f) {
    SandField* sand = f.sand;
    static const int fineW[4] = {4, 6, 8, 12}, coarseW[4] = {16, 24, 32, 48};
    int q = std::clamp(vid_.sandQuality, 0, 3);
    if (!sand) { sandValid_ = false; return; }
    if (q != sandQ_) {
        sandQ_ = q;
        sandW_ = fineW[q];
        sandW2_ = coarseW[q];
        auto make = [&](int size, Com<ID3D11Texture2D>& t, Com<ID3D11ShaderResourceView>& v) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = td.Height = (UINT)size;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R16_SNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            std::vector<int16_t> zero((size_t)size * size, 0);
            D3D11_SUBRESOURCE_DATA sd{zero.data(), (UINT)size * 2, 0};
            t.reset();
            v.reset();
            dev_->CreateTexture2D(&td, &sd, t.put());
            dev_->CreateShaderResourceView(t.get(), nullptr, v.put());
        };
        make(sandW_ * SandField::kRes, sandFineTex_, sandFineSrv_);
        make(sandW2_ * SandField::kCoarse, sandCoarseTex_, sandCoarseSrv_);
        sandSlots_.assign((size_t)sandW_ * sandW_, SandSlot());
        sandSlots2_.assign((size_t)sandW2_ * sandW2_, SandSlot());
        sandZero_.assign((size_t)SandField::kRes * SandField::kRes, 0);
        logf("renderer: sand windows %d m (5 cm) + %d m (40 cm), %.1f MB", (int)(sandW_ * SandField::kTile),
             (int)(sandW2_ * SandField::kTile),
             (std::pow(sandW_ * SandField::kRes, 2.0) + std::pow(sandW2_ * SandField::kCoarse, 2.0)) * 2 / 1048576.0);
    }
    if (!sandFineTex_ || !sandCoarseTex_) { sandValid_ = false; return; }
    int ctx = SandField::tileOf(f.camPos.x), ctz = SandField::tileOf(f.camPos.z);
    sandT0x_ = ctx - sandW_ / 2;
    sandT0z_ = ctz - sandW_ / 2;
    sandT2x_ = ctx - sandW2_ / 2;
    sandT2z_ = ctz - sandW2_ / 2;
    int fullBudget = 6, loads = 2;
    const int R = SandField::kRes;
    for (int tz = sandT0z_; tz < sandT0z_ + sandW_; ++tz)
        for (int tx = sandT0x_; tx < sandT0x_ + sandW_; ++tx) {
            int sx = posMod(tx, sandW_), sz = posMod(tz, sandW_);
            SandSlot& slot = sandSlots_[(size_t)sz * sandW_ + sx];
            SandField::Tile* t = sand->find(tx, tz);
            if ((!t || !t->fine()) && sand->onDisk(tx, tz) && loads > 0) { t = sand->fineTile(tx, tz); --loads; }
            bool fine = t && t->fine();
            uint32_t ver = fine ? t->version : 0;
            if (slot.tx == tx && slot.tz == tz && slot.ver == ver) continue;
            if (slot.tx == tx && slot.tz == tz && fine && t->gpuDirty && slot.ver != 0) {
                // same tile, changed: upload only the dirty rectangle
                D3D11_BOX box{(UINT)(sx * R + t->dx0), (UINT)(sz * R + t->dz0), 0, (UINT)(sx * R + t->dx1), (UINT)(sz * R + t->dz1), 1};
                ctx_->UpdateSubresource(sandFineTex_.get(), 0, &box, &t->h[(size_t)t->dz0 * R + t->dx0], (UINT)R * 2, 0);
                t->gpuDirty = false;
                slot.ver = ver;
                continue;
            }
            if (fullBudget <= 0) continue;
            --fullBudget;
            D3D11_BOX box{(UINT)(sx * R), (UINT)(sz * R), 0, (UINT)(sx * R + R), (UINT)(sz * R + R), 1};
            ctx_->UpdateSubresource(sandFineTex_.get(), 0, &box, fine ? t->h.data() : sandZero_.data(), (UINT)R * 2, 0);
            if (fine) t->gpuDirty = false;
            slot.tx = tx;
            slot.tz = tz;
            slot.ver = ver;
        }
    const int C = SandField::kCoarse;
    int coarseBudget = 64;
    for (int tz = sandT2z_; tz < sandT2z_ + sandW2_; ++tz)
        for (int tx = sandT2x_; tx < sandT2x_ + sandW2_; ++tx) {
            int sx = posMod(tx, sandW2_), sz = posMod(tz, sandW2_);
            SandSlot& slot = sandSlots2_[(size_t)sz * sandW2_ + sx];
            const SandField::Tile* t = sand->hasAny(tx, tz) ? sand->findCoarse(tx, tz) : nullptr;
            bool has = t && !t->coarse.empty();
            uint32_t ver = has ? t->version : 0;
            if (slot.tx == tx && slot.tz == tz && slot.ver == ver) continue;
            if (coarseBudget-- <= 0) continue;
            D3D11_BOX box{(UINT)(sx * C), (UINT)(sz * C), 0, (UINT)(sx * C + C), (UINT)(sz * C + C), 1};
            ctx_->UpdateSubresource(sandCoarseTex_.get(), 0, &box, has ? t->coarse.data() : sandZero_.data(), (UINT)C * 2, 0);
            slot.tx = tx;
            slot.tz = tz;
            slot.ver = ver;
        }
    sandValid_ = true;
}

// ------------------------------------------------------ near-field terrain --

void Renderer::buildNearMesh(int q) {
    static const float s0[4] = {0.0625f, 0.0625f, 0.03125f, 0.03125f};
    static const int M[4] = {24, 32, 32, 40};
    nearQ_ = q;
    nearS0_ = s0[q];
    nearM_ = (float)M[q];
    nearLevels_ = (int)std::lround(std::log2(2.0f / nearS0_)) + 1;   // last level = 2 m = the terrain grid
    nearR_ = (nearM_ - 3) * 2.0f;
    const int m = M[q], W = 2 * m + 1, hole0 = -m / 2 + 1, hole1 = m / 2 - 1;
    std::vector<float> v;
    std::vector<uint32_t> idx;
    for (int l = 0; l < nearLevels_; ++l) {
        uint32_t base = (uint32_t)(v.size() / 3);
        for (int j = -m; j <= m; ++j)
            for (int i = -m; i <= m; ++i) { v.push_back((float)i); v.push_back((float)j); v.push_back((float)l); }
        for (int j = -m; j < m; ++j)
            for (int i = -m; i < m; ++i) {
                if (l > 0 && i >= hole0 && i <= hole1 && j >= hole0 && j <= hole1) continue;
                uint32_t a = base + (uint32_t)((j + m) * W + (i + m)), b = a + 1, c = a + W, d = c + 1;
                idx.insert(idx.end(), {a, c, b, b, c, d});
            }
    }
    nearVB_ = makeBuffer((UINT)(v.size() * 4), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, v.data());
    nearIB_ = makeBuffer((UINT)(idx.size() * 4), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, idx.data());
    nearIdx_ = (uint32_t)idx.size();
    logf("renderer: near terrain %d levels from %.3f m, radius %.0f m, %u triangles", nearLevels_, nearS0_, nearR_, nearIdx_ / 3);
}

bool Renderer::nearTerrainActive() const { return fx_.nearTerrain && vsNear_ && terrHSrv_ && nearIdx_ > 0; }

void Renderer::drawNearTerrain() {
    if (!nearTerrainActive()) return;
    setPass(nearS0_, nearM_, (float)nearLevels_, 0);
    ctx_->VSSetConstantBuffers(3, 1, cbPass_.GetAddressOf());
    ctx_->IASetInputLayout(ilNear_.get());
    ctx_->VSSetShader(vsNear_.get(), nullptr, 0);
    ctx_->PSSetShader(shTerrain_.ps.get(), nullptr, 0);
    UINT stride = 12, zero = 0;
    ID3D11Buffer* vb = nearVB_.get();
    ctx_->IASetVertexBuffers(0, 1, &vb, &stride, &zero);
    ctx_->IASetIndexBuffer(nearIB_.get(), DXGI_FORMAT_R32_UINT, 0);
    ctx_->DrawIndexed(nearIdx_, 0, 0);
    ++drawCalls_;
    tris_ += nearIdx_ / 3;
}

// ------------------------------------------------------- clustered lights --

void Renderer::updateClusters(const FrameData& f) {
    static const int maxLights[4] = {96, 192, 384, 768}, maxPer[4] = {24, 32, 48, 64}, tile[4] = {64, 64, 32, 32}, slices[4] = {16, 16, 24, 24};
    static const float farD[4] = {150, 220, 300, 400};
    clusterOn_ = false;
    if (!fx_.clusters || !csCluster_) return;
    int q = std::clamp(vid_.lightQuality, 0, 3);
    clTile_ = tile[q];
    clSlices_ = slices[q];
    clMaxPer_ = maxPer[q];
    clNear_ = 0.5f;
    clFar_ = farD[q];
    clTilesX_ = (sceneW_ + clTile_ - 1) / clTile_;
    clTilesY_ = (sceneH_ + clTile_ - 1) / clTile_;
    // gather, cull by distance + frustum, keep the closest
    struct Cand { float d; float data[12]; };
    std::vector<Cand> c;
    c.reserve(f.lightSources.size() + f.lights.size());
    Frustum fr;
    fr.extract(f.viewProj);
    auto push = [&](const Vec3& p, float r, const Vec3& col, float spot, const Vec3& dir) {
        float d = length(p - f.camPos) - r;
        if (d > clFar_ || r <= 0.01f) return;
        if (!fr.box(p - Vec3(r), p + Vec3(r))) return;
        Cand k;
        k.d = d;
        float v[12] = {p.x, p.y, p.z, r, col.x, col.y, col.z, spot, dir.x, dir.y, dir.z, 0};
        std::memcpy(k.data, v, sizeof(v));
        c.push_back(k);
    };
    for (const LightSource& l : f.lightSources) push(l.p, l.radius, l.color, l.spotCos, l.dir);
    for (const DynLight& l : f.lights) push(l.p, l.radius, l.color, 2.0f, Vec3(0, -1, 0));
    if ((int)c.size() > maxLights[q]) {
        std::nth_element(c.begin(), c.begin() + maxLights[q], c.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
        c.resize((size_t)maxLights[q]);
    }
    clLights_ = (int)c.size();
    std::vector<float> data(std::max<size_t>(1, c.size()) * 12, 0.0f);
    for (size_t i = 0; i < c.size(); ++i) std::memcpy(&data[i * 12], c[i].data, 48);
    // buffers
    auto typedBuf = [&](Com<ID3D11Buffer>& b, Com<ID3D11ShaderResourceView>& srv, Com<ID3D11UnorderedAccessView>* uav, UINT elems,
                        DXGI_FORMAT fmt, UINT elemBytes, bool dynamic) {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = elems * elemBytes;
        bd.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
        bd.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
        b.reset();
        srv.reset();
        if (FAILED(dev_->CreateBuffer(&bd, nullptr, b.put()))) return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = fmt;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.FirstElement = 0;
        sd.Buffer.NumElements = elems;
        dev_->CreateShaderResourceView(b.get(), &sd, srv.put());
        if (uav) {
            uav->reset();
            D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
            ud.Format = fmt;
            ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            ud.Buffer.FirstElement = 0;
            ud.Buffer.NumElements = elems;
            dev_->CreateUnorderedAccessView(b.get(), &ud, uav->put());
        }
        return true;
    };
    UINT lightElems = (UINT)maxLights[q] * 3;
    if (lightCap_ != lightElems) {
        lightCap_ = lightElems;
        typedBuf(lightBuf_, lightSrv_, nullptr, lightElems, DXGI_FORMAT_R32G32B32A32_FLOAT, 16, true);
    }
    UINT clusters = (UINT)(clTilesX_ * clTilesY_ * clSlices_);
    if (clusterCap_ != clusters * (UINT)clMaxPer_) {
        clusterCap_ = clusters * (UINT)clMaxPer_;
        typedBuf(clusterIdxBuf_, clusterIdxSrv_, &clusterIdxUav_, clusterCap_, DXGI_FORMAT_R32_UINT, 4, false);
        typedBuf(clusterCntBuf_, clusterCntSrv_, &clusterCntUav_, clusters, DXGI_FORMAT_R32_UINT, 4, false);
    }
    if (!lightBuf_ || !clusterIdxBuf_ || !clusterCntBuf_) return;
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx_->Map(lightBuf_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    std::memcpy(m.pData, data.data(), std::min<size_t>(data.size() * 4, (size_t)lightCap_ * 16));
    ctx_->Unmap(lightBuf_.get(), 0);
    // view matrix with +z forward
    Mat4 V = f.view;
    for (int col = 0; col < 4; ++col) V.at(2, col) = -V.at(2, col);
    float cb[28];
    std::memcpy(cb, V.m, 64);
    float grid[12] = {(float)clTilesX_, (float)clTilesY_, (float)clSlices_, (float)clLights_,
                      clNear_, clFar_, (float)clMaxPer_, std::tan(f.fovY * 0.5f),
                      f.aspect, (float)clTile_, (float)sceneW_, (float)sceneH_};
    std::memcpy(cb + 16, grid, sizeof(grid));
    if (SUCCEEDED(ctx_->Map(clusterCB_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, cb, sizeof(cb));
        ctx_->Unmap(clusterCB_.get(), 0);
    }
    ID3D11ShaderResourceView* nulls[3] = {nullptr, nullptr, nullptr};
    ctx_->PSSetShaderResources(21, 3, nulls);
    ctx_->VSSetShaderResources(21, 3, nulls);
    unbindAll();
    ctx_->CSSetShader(csCluster_.get(), nullptr, 0);
    ctx_->CSSetConstantBuffers(6, 1, clusterCB_.GetAddressOf());
    ctx_->CSSetShaderResources(0, 1, lightSrv_.GetAddressOf());
    ID3D11UnorderedAccessView* uavs[2] = {clusterIdxUav_.get(), clusterCntUav_.get()};
    ctx_->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
    ctx_->Dispatch((clusters + 63) / 64, 1, 1);
    unbindAll();
    clusterOn_ = true;
}

// ---------------------------------------------------------------- meshes --

void Renderer::syncMeshes(const FrameData& f) {
    if (!f.meshBank) return;
    const MeshBank& bank = *f.meshBank;
    if (meshBankPtr_ == f.meshBank && meshBankVer_ == bank.version()) return;
    meshBankPtr_ = f.meshBank;
    meshBankVer_ = bank.version();
    std::vector<SmoothVertex> v;
    std::vector<uint32_t> idx;
    meshRanges_.clear();
    for (const SmoothMesh& m : bank.meshes()) {
        meshRanges_.push_back({(uint32_t)v.size(), (uint32_t)idx.size(), (uint32_t)m.idx.size()});
        v.insert(v.end(), m.v.begin(), m.v.end());
        idx.insert(idx.end(), m.idx.begin(), m.idx.end());
    }
    if (v.empty() || idx.empty()) return;
    meshVB_ = makeBuffer((UINT)(v.size() * sizeof(SmoothVertex)), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, v.data());
    meshIB_ = makeBuffer((UINT)(idx.size() * 4), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, idx.data());
    logf("renderer: %zu meshes, %zu vertices", meshRanges_.size(), v.size());
}

// Builds the instance stream: aircraft parts + beach scatter, batched by mesh, opaque first.
void Renderer::buildMeshInstances(const FrameData& f) {
    meshBatches_.clear();
    meshInstData_.clear();
    if (meshRanges_.empty()) return;
    struct Item { int mesh; bool translucent; float row[20]; };
    std::vector<Item> items;
    items.reserve(f.meshes.size() + f.scatter.size());
    auto add = [&](int mesh, const Mat4& M, const Vec3& tint, float emissive, float alpha) {
        if (mesh < 0 || mesh >= (int)meshRanges_.size()) return;
        Item it;
        it.mesh = mesh;
        it.translucent = alpha < 0.999f;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 4; ++c) it.row[r * 4 + c] = M.at(r, c);
        it.row[12] = tint.x; it.row[13] = tint.y; it.row[14] = tint.z; it.row[15] = emissive;
        it.row[16] = alpha; it.row[17] = it.row[18] = it.row[19] = 0;
        items.push_back(it);
    };
    Frustum fr;
    fr.extract(f.viewProj);
    const bool needShadows = vid_.shadowQuality > 0;
    for (const MeshDraw& d : f.meshes) {
        if (!needShadows) {
            Vec3 p(d.model.at(0, 3), d.model.at(1, 3), d.model.at(2, 3));
            if (!fr.box(p - Vec3(18.0f), p + Vec3(18.0f))) continue;
        }
        add(d.mesh, d.model, d.tint, d.emissive, d.alpha);
    }
    if (f.meshBank && f.meshBank->scatterBase >= 0)
        for (const ScatterDraw& s : f.scatter) {
            if (!fr.box(s.p - Vec3(1.5f), s.p + Vec3(1.5f))) continue;
            Mat4 M = Mat4::translation(Vec3(s.p.x, s.p.y - s.sink, s.p.z)) * Mat4::rotationY(s.yaw) * Mat4::rotationX(s.tilt) *
                     Mat4::scale(Vec3(s.scale));
            float w = std::clamp(s.wet, 0.0f, 1.0f);
            Vec3 tint(1.0f - 0.38f * w, 1.0f - 0.36f * w, 1.0f - 0.32f * w);
            add(f.meshBank->scatterBase + s.type, M, tint, 0, 1);
        }
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        if (a.translucent != b.translucent) return !a.translucent;
        return a.mesh < b.mesh;
    });
    for (size_t i = 0; i < items.size();) {
        size_t j = i;
        MeshBatch b{items[i].mesh, (uint32_t)i, 0, items[i].translucent};
        while (j < items.size() && items[j].mesh == items[i].mesh && items[j].translucent == items[i].translucent) {
            meshInstData_.insert(meshInstData_.end(), items[j].row, items[j].row + 20);
            ++j;
        }
        b.count = (uint32_t)(j - i);
        meshBatches_.push_back(b);
        i = j;
    }
    if (!meshInstData_.empty())
        dynamicUpload(meshInst_, meshInstCap_, D3D11_BIND_VERTEX_BUFFER, meshInstData_.data(), (UINT)(meshInstData_.size() * 4));
}

void Renderer::bindMeshBuffers(ID3D11InputLayout* il) {
    ID3D11Buffer* vbs[2] = {meshVB_.get(), meshInst_.get()};
    UINT strides[2] = {sizeof(SmoothVertex), 80}, offs[2] = {0, 0};
    ctx_->IASetInputLayout(il);
    ctx_->IASetVertexBuffers(0, 2, vbs, strides, offs);
    ctx_->IASetIndexBuffer(meshIB_.get(), DXGI_FORMAT_R32_UINT, 0);
}

void Renderer::drawMeshes(bool translucent) {
    if (meshBatches_.empty() || !meshVB_ || !meshInst_) return;
    bindMeshBuffers(shMesh_.il.get());
    ctx_->VSSetShader(shMesh_.vs.get(), nullptr, 0);
    ctx_->PSSetShader(shMesh_.ps.get(), nullptr, 0);
    ctx_->RSSetState(rsNoCull_.get());
    if (translucent) {
        ctx_->OMSetBlendState(bsAlpha_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsRead_.get(), 0);
    }
    for (const MeshBatch& b : meshBatches_) {
        if (b.translucent != translucent) continue;
        const MeshRange& r = meshRanges_[(size_t)b.mesh];
        ctx_->DrawIndexedInstanced(r.iCount, b.count, r.iOff, (INT)r.vOff, b.first);
        ++drawCalls_;
        tris_ += r.iCount / 3 * b.count;
    }
    if (translucent) {
        ctx_->OMSetBlendState(bsOpaque_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsWrite_.get(), 0);
    }
}

void Renderer::drawMeshShadows() {
    if (meshBatches_.empty() || !vsShadowMesh_ || !meshVB_ || !meshInst_) return;
    bindMeshBuffers(ilShadowMesh_.get());
    ctx_->VSSetShader(vsShadowMesh_.get(), nullptr, 0);
    for (const MeshBatch& b : meshBatches_) {
        if (b.translucent) continue;
        const MeshRange& r = meshRanges_[(size_t)b.mesh];
        ctx_->DrawIndexedInstanced(r.iCount, b.count, r.iOff, (INT)r.vOff, b.first);
        ++drawCalls_;
    }
}

// ------------------------------------------------------- per-frame binding --

void Renderer::bindPhase5Resources() {
    ID3D11ShaderResourceView* t16 = sandCoarseSrv_.get();
    ctx_->PSSetShaderResources(16, 1, &t16);
    ctx_->VSSetShaderResources(16, 1, &t16);
    ID3D11ShaderResourceView* terr[2] = {terrHSrv_.get(), terrSSrv_.get()};
    ctx_->PSSetShaderResources(19, 2, terr);
    ctx_->VSSetShaderResources(19, 2, terr);
    ID3D11ShaderResourceView* cl[3] = {lightSrv_.get(), clusterIdxSrv_.get(), clusterCntSrv_.get()};
    if (!clusterOn_) cl[0] = cl[1] = cl[2] = nullptr;
    ctx_->PSSetShaderResources(21, 3, cl);
}

// ------------------------------------------------------- frame constants --

void Renderer::fillFrameExtra(FrameCB& cb, const FrameData& f, Simulation* sim) {
    // water
    cb.water2[0] = oceanL_[0];
    cb.water2[1] = oceanL_[1];
    cb.water2[2] = oceanL_[2];
    cb.water2[3] = 0.85f;   // swell variation (breaks repetition over kilometres)
    cb.waterMesh[0] = waterS0_;
    cb.waterMesh[1] = waterM_;
    cb.waterMesh[2] = (float)waterLevels_;
    cb.waterMesh[3] = 1.0f;
    // terrain textures
    const world::Terrain& T = sim->data().terrain;
    bool terr = terrHSrv_ && terrN_ == T.n;
    cb.terrainTex[0] = T.originX;
    cb.terrainTex[1] = T.originZ;
    cb.terrainTex[2] = (float)T.n;
    cb.terrainTex[3] = terr ? 1.0f : 0.0f;
    cb.terrainTex2[0] = T.heightScale * 65535.0f;
    cb.terrainTex2[1] = T.heightOffset;
    cb.terrainTex2[2] = T.spacing;
    cb.terrainTex2[3] = T.seaLevel;
    // sand windows (shader: sandOffset())
    cb.sand[0] = sandT0x_ * SandField::kTile;
    cb.sand[1] = sandT0z_ * SandField::kTile;
    cb.sand[2] = sandW_ * SandField::kTile;
    cb.sand[3] = sandValid_ ? 1.0f : 0.0f;
    cb.sand2[0] = sandT2x_ * SandField::kTile;
    cb.sand2[1] = sandT2z_ * SandField::kTile;
    cb.sand2[2] = sandW2_ * SandField::kTile;
    cb.sand2[3] = sandValid_ ? 1.0f : 0.0f;
    static const float pom[4] = {0, 6, 10, 16};
    int sq = std::clamp(vid_.sandQuality, 0, 3);
    cb.sandParams[0] = pom[sq];
    cb.sandParams[1] = nearTerrainActive() && terr ? nearR_ : 0.0f;
    cb.sandParams[2] = SandField::kUnit * 32767.0f;
    cb.sandParams[3] = (float)std::fmod(f.time, 3600.0);
    // clusters
    cb.cluster[0] = (float)clTilesX_;
    cb.cluster[1] = (float)clTilesY_;
    cb.cluster[2] = (float)clSlices_;
    cb.cluster[3] = clusterOn_ ? 1.0f : 0.0f;
    float lg = std::log(clFar_ / clNear_);
    cb.cluster2[0] = (float)clTile_;
    cb.cluster2[1] = clSlices_ / lg;
    cb.cluster2[2] = std::log(clNear_) * clSlices_ / lg;
    cb.cluster2[3] = (float)clMaxPer_;
    // night / grade
    float night = f.light.night;
    cb.night[0] = night;
    cb.night[1] = 1.0f - 0.85f * night;   // the warm "Miami" grade fades out at night
    cb.night[2] = night;                  // scotopic (night vision) shift strength
    cb.night[3] = f.light.moonIntensity;
    expMin_ = f.light.exposureMin;
    expMax_ = f.light.exposureMax;
    expKey_ = f.light.exposureKey;
    // clouds
    cb.cloud2[0] = f.light.cloudScale;
    cb.cloud2[1] = f.light.windX;
    cb.cloud2[2] = f.light.windZ;
    cb.cloud2[3] = (float)std::fmod(f.time, 86400.0);
}

}  // namespace ag
