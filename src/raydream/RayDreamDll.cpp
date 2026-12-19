// SINK Ray Dream — DirectX 12 Ultimate Hardware Ray Tracing Engine (DXR Tier 1.1)
// Compiles to sink_raydream.dll (zero hard dependency on d3d12.dll inside archgame.exe).
#define RAYDREAM_EXPORTS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <rpc.h>
#include <rpcndr.h>
#include <initguid.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "RayDreamApi.h"
#include "RayDreamTraceDxil.h"

namespace {

template <class T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& o) noexcept : p(o.p) { o.p = nullptr; }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != &o) { reset(); p = o.p; o.p = nullptr; }
        return *this;
    }
    ~ComPtr() { reset(); }
    void reset() { if (p) { p->Release(); p = nullptr; } }
    T** put() { reset(); return &p; }
    T* get() const { return p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

inline uint64_t alignUp(uint64_t v, uint64_t a) { return (v + a - 1) & ~(a - 1); }

struct alignas(256) RdCBData {
    float invViewProj[16];
    float viewProj[16];
    float prevViewProj[16];
    float camPos[4];
    float sunDir[4];
    float sunColor[4];
    float skyColor[4];
    float horizonColor[4];
    uint32_t dims[4];
    uint32_t params[4];
    float    lightPosRad[16][4];
    float    lightColor[16][4];
};

struct ChunkBlas {
    ComPtr<ID3D12Resource> vb;
    ComPtr<ID3D12Resource> ib;
    ComPtr<ID3D12Resource> blas;
    ComPtr<ID3D12Resource> scratch;
    uint32_t vertCount = 0;
    uint32_t indexCount = 0;
    float ox = 0, oy = 0, oz = 0;
    float avgR = 0.42f, avgG = 0.40f, avgB = 0.37f, avgEm = 0.0f;
    bool built = false;
};

struct RayDreamCtx {
    ComPtr<ID3D12Device5> dev;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList4> cmd;
    ComPtr<ID3D12Fence> fence;
    HANDLE fenceEvent = nullptr;
    uint64_t fenceVal = 0;

    ComPtr<ID3D12RootSignature> rootSig;
    ComPtr<ID3D12PipelineState> pso;
    ComPtr<ID3D12DescriptorHeap> srvUavHeap;
    UINT descSize = 0;

    ComPtr<ID3D12Resource> cbUpload;
    uint8_t* cbMapped = nullptr;

    // Shared DX11 <-> DX12 textures + internal temporal history & instance material table
    ComPtr<ID3D12Resource> sharedDepth;
    ComPtr<ID3D12Resource> sharedColor;
    ComPtr<ID3D12Resource> sharedOut;
    ComPtr<ID3D12Resource> historyTex;
    ComPtr<ID3D12Resource> instMatUpload;
    uint32_t fullW = 0, fullH = 0, outW = 0, outH = 0;
    bool texturesBound = false;
    bool historyValid = false;
    float palette[256][4]{};
    bool hasPalette = false;

    // Acceleration structures
    std::unordered_map<uint64_t, ChunkBlas> chunks;
    std::vector<uint64_t> pendingBuilds;
    ComPtr<ID3D12Resource> tlas;
    ComPtr<ID3D12Resource> tlasScratch;
    ComPtr<ID3D12Resource> tlasInstUpload;
    uint64_t tlasCap = 0;
    uint64_t tlasScratchCap = 0;
    uint32_t tlasInstCap = 0;
    bool tlasDirty = true;

    // Stats & metadata
    uint32_t dxrTier = 11;
    uint32_t lastInstances = 0;
    uint32_t totalTris = 0;
    float lastGpuMs = 0.0f;
    std::string adapterName;

    ~RayDreamCtx() {
        waitIdle();
        if (cbUpload && cbMapped) {
            cbUpload->Unmap(0, nullptr);
            cbMapped = nullptr;
        }
        if (fenceEvent) {
            CloseHandle(fenceEvent);
            fenceEvent = nullptr;
        }
    }

    void waitIdle() {
        if (!queue || !fence || !fenceEvent) return;
        uint64_t v = ++fenceVal;
        if (SUCCEEDED(queue->Signal(fence.get(), v))) {
            if (fence->GetCompletedValue() < v) {
                fence->SetEventOnCompletion(v, fenceEvent);
                WaitForSingleObject(fenceEvent, 5000);
            }
        }
    }

    ComPtr<ID3D12Resource> makeBuffer(uint64_t bytes, D3D12_HEAP_TYPE heapType,
                                      D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES initState) {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = heapType;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = std::max<uint64_t>(256, bytes);
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rd.Flags = flags;
        ComPtr<ID3D12Resource> buf;
        dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, initState, nullptr,
                                     IID_ID3D12Resource, (void**)buf.put());
        return buf;
    }

    bool initPipeline(std::string& err) {
        // Root signature:
        // [0] Root CBV (b0)
        // [1] Root SRV (t0) - TLAS GPU virtual address directly
        // [2] Descriptor Table: SRVs t1..t4 (depth, color, history, instMat) + UAV u0 (output RT)
        D3D12_DESCRIPTOR_RANGE ranges[2]{};
        ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[0].NumDescriptors = 4;
        ranges[0].BaseShaderRegister = 1;
        ranges[0].OffsetInDescriptorsFromTableStart = 0;

        ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        ranges[1].NumDescriptors = 1;
        ranges[1].BaseShaderRegister = 0;
        ranges[1].OffsetInDescriptorsFromTableStart = 4;

        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[1].Descriptor.ShaderRegister = 0;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable.NumDescriptorRanges = 2;
        params[2].DescriptorTable.pDescriptorRanges = ranges;
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC rsd{};
        rsd.NumParameters = 3;
        rsd.pParameters = params;
        rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

        ComPtr<ID3DBlob> sigBlob, errBlob;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, sigBlob.put(), errBlob.put());
        if (FAILED(hr)) {
            err = "D3D12SerializeRootSignature failed";
            return false;
        }
        hr = dev->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
                                      IID_ID3D12RootSignature, (void**)rootSig.put());
        if (FAILED(hr)) {
            err = "CreateRootSignature failed";
            return false;
        }

        D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc{};
        psoDesc.pRootSignature = rootSig.get();
        psoDesc.CS.pShaderBytecode = kRayDreamTraceDxil;
        psoDesc.CS.BytecodeLength = sizeof(kRayDreamTraceDxil);
        hr = dev->CreateComputePipelineState(&psoDesc, IID_ID3D12PipelineState, (void**)pso.put());
        if (FAILED(hr)) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "CreateComputePipelineState (SM 6.5 DXR 1.1) failed (0x%08lx)", (unsigned long)hr);
            err = buf;
            return false;
        }

        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = 8;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hr = dev->CreateDescriptorHeap(&hd, IID_ID3D12DescriptorHeap, (void**)srvUavHeap.put());
        if (FAILED(hr)) {
            err = "CreateDescriptorHeap failed";
            return false;
        }
        descSize = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        cbUpload = makeBuffer(sizeof(RdCBData), D3D12_HEAP_TYPE_UPLOAD,
                              D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!cbUpload) { err = "CB upload buffer failed"; return false; }
        D3D12_RANGE rr{0, 0};
        cbUpload->Map(0, &rr, (void**)&cbMapped);
        return true;
    }

    void ensureTlasCapacity(uint32_t instCount) {
        if (instCount == 0) return;
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
        inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        inputs.NumDescs = instCount;
        inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;

        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
        dev->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);

        if (info.ResultDataMaxSizeInBytes > tlasCap) {
            tlasCap = alignUp(std::max<uint64_t>(info.ResultDataMaxSizeInBytes, tlasCap * 3 / 2), 65536);
            tlas = makeBuffer(tlasCap, D3D12_HEAP_TYPE_DEFAULT,
                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                              D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        }
        if (info.ScratchDataSizeInBytes > tlasScratchCap) {
            tlasScratchCap = alignUp(std::max<uint64_t>(info.ScratchDataSizeInBytes, tlasScratchCap * 3 / 2), 65536);
            tlasScratch = makeBuffer(tlasScratchCap, D3D12_HEAP_TYPE_DEFAULT,
                                     D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        if (instCount > tlasInstCap) {
            tlasInstCap = std::max<uint32_t>(instCount, std::max<uint32_t>(256, tlasInstCap * 2));
            tlasInstUpload = makeBuffer((uint64_t)tlasInstCap * sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
                                        D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                                        D3D12_RESOURCE_STATE_GENERIC_READ);
        }
    }
};

static bool findBestDxrAdapter(ComPtr<IDXGIAdapter1>& outAdapter, std::string& outName, uint32_t& outTier) {
    ComPtr<IDXGIFactory4> fac4;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), (void**)fac4.put()))) return false;

    ComPtr<IDXGIFactory6> fac6;
    fac4->QueryInterface(__uuidof(IDXGIFactory6), (void**)fac6.put());

    for (UINT i = 0; ; ++i) {
        ComPtr<IDXGIAdapter1> ad;
        HRESULT hr = fac6
            ? fac6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), (void**)ad.put())
            : fac4->EnumAdapters1(i, ad.put());
        if (FAILED(hr)) break;

        DXGI_ADAPTER_DESC1 desc{};
        ad->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;

        char name[128]{};
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);

        ComPtr<ID3D12Device5> testDev;
        if (SUCCEEDED(D3D12CreateDevice(ad.get(), D3D_FEATURE_LEVEL_12_0, IID_ID3D12Device5, (void**)testDev.put()))) {
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 opt5{};
            if (SUCCEEDED(testDev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &opt5, sizeof(opt5)))) {
                if (opt5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1) {
                    outAdapter = std::move(ad);
                    outName = name;
                    outTier = 11;
                    return true;
                }
                if (outName.empty()) {
                    outName = name;
                    outTier = (opt5.RaytracingTier == D3D12_RAYTRACING_TIER_1_0) ? 10 : 0;
                }
            }
        }
        if (outName.empty()) {
            outName = name;
            outTier = 0;
        }
    }
    return false;
}

}  // namespace

RD_API int rdCheckSupport(char* outAdapterName, int nameCap, uint32_t* outTier) {
    ComPtr<IDXGIAdapter1> ad;
    std::string name;
    uint32_t tier = 0;
    bool ok = findBestDxrAdapter(ad, name, tier);
    if (outAdapterName && nameCap > 0) {
        std::snprintf(outAdapterName, (size_t)nameCap, "%s", name.empty() ? "Unknown GPU" : name.c_str());
    }
    if (outTier) *outTier = tier;
    return ok ? 1 : 0;
}

RD_API void* rdCreate(uint64_t adapterLuid, char* outErr, int errCap) {
    auto setErr = [&](const std::string& s) {
        if (outErr && errCap > 0) std::snprintf(outErr, (size_t)errCap, "%s", s.c_str());
    };

    ComPtr<IDXGIFactory4> fac4;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), (void**)fac4.put()))) {
        setErr("CreateDXGIFactory1(IDXGIFactory4) failed");
        return nullptr;
    }

    ComPtr<IDXGIAdapter1> ad;
    std::string adName;
    if (adapterLuid != 0) {
        LUID luid{};
        std::memcpy(&luid, &adapterLuid, sizeof(LUID));
        if (FAILED(fac4->EnumAdapterByLuid(luid, __uuidof(IDXGIAdapter1), (void**)ad.put()))) {
            setErr("EnumAdapterByLuid failed for D3D11 GPU");
            return nullptr;
        }
        DXGI_ADAPTER_DESC1 d{};
        ad->GetDesc1(&d);
        char nb[128]{};
        WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, nb, sizeof(nb), nullptr, nullptr);
        adName = nb;
    } else {
        uint32_t tier = 0;
        if (!findBestDxrAdapter(ad, adName, tier)) {
            setErr("No DirectX 12 Ultimate (DXR Tier 1.1) GPU found");
            return nullptr;
        }
    }

    auto ctx = std::make_unique<RayDreamCtx>();
    ctx->adapterName = adName;

    HRESULT hr = D3D12CreateDevice(ad.get(), D3D_FEATURE_LEVEL_12_0, IID_ID3D12Device5, (void**)ctx->dev.put());
    if (FAILED(hr)) {
        setErr("D3D12CreateDevice(ID3D12Device5) failed");
        return nullptr;
    }

    D3D12_FEATURE_DATA_D3D12_OPTIONS5 opt5{};
    if (FAILED(ctx->dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &opt5, sizeof(opt5))) ||
        opt5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) {
        setErr("Selected GPU does not support DXR Tier 1.1 (" + adName + ")");
        return nullptr;
    }
    ctx->dxrTier = 11;

    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(ctx->dev->CreateCommandQueue(&qd, IID_ID3D12CommandQueue, (void**)ctx->queue.put()))) {
        setErr("CreateCommandQueue failed");
        return nullptr;
    }
    if (FAILED(ctx->dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_ID3D12CommandAllocator, (void**)ctx->alloc.put()))) {
        setErr("CreateCommandAllocator failed");
        return nullptr;
    }
    if (FAILED(ctx->dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, ctx->alloc.get(), nullptr,
                                           IID_ID3D12GraphicsCommandList4, (void**)ctx->cmd.put()))) {
        setErr("CreateCommandList4 failed");
        return nullptr;
    }
    ctx->cmd->Close();

    if (FAILED(ctx->dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_ID3D12Fence, (void**)ctx->fence.put()))) {
        setErr("CreateFence failed");
        return nullptr;
    }
    ctx->fenceEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);

    std::string perr;
    if (!ctx->initPipeline(perr)) {
        setErr(perr);
        return nullptr;
    }

    return ctx.release();
}

RD_API void rdDestroy(void* p) {
    if (!p) return;
    delete static_cast<RayDreamCtx*>(p);
}

RD_API int rdBindSharedTextures(void* p, void* depthNtHandle, void* colorNtHandle, void* outRtNtHandle,
                                uint32_t fullW, uint32_t fullH, uint32_t outW, uint32_t outH) {
    if (!p || !depthNtHandle || !colorNtHandle || !outRtNtHandle) return 0;
    auto* ctx = static_cast<RayDreamCtx*>(p);
    ctx->waitIdle();
    ctx->texturesBound = false;
    ctx->sharedDepth.reset();
    ctx->sharedColor.reset();
    ctx->sharedOut.reset();
    ctx->historyTex.reset();
    ctx->historyValid = false;

    if (FAILED(ctx->dev->OpenSharedHandle((HANDLE)depthNtHandle, IID_ID3D12Resource, (void**)ctx->sharedDepth.put()))) return 0;
    if (FAILED(ctx->dev->OpenSharedHandle((HANDLE)colorNtHandle, IID_ID3D12Resource, (void**)ctx->sharedColor.put()))) return 0;
    if (FAILED(ctx->dev->OpenSharedHandle((HANDLE)outRtNtHandle, IID_ID3D12Resource, (void**)ctx->sharedOut.put()))) return 0;

    D3D12_CPU_DESCRIPTOR_HANDLE h{};
#if defined(__MINGW32__) || defined(__GNUC__)
    ctx->srvUavHeap->GetCPUDescriptorHandleForHeapStart(&h);
#else
    h = ctx->srvUavHeap->GetCPUDescriptorHandleForHeapStart();
#endif

    // Slot 0: t1 = Depth SRV (DXGI_FORMAT_R32_FLOAT)
    D3D12_SHADER_RESOURCE_VIEW_DESC dSrv{};
    dSrv.Format = DXGI_FORMAT_R32_FLOAT;
    dSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    dSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    dSrv.Texture2D.MipLevels = 1;
    ctx->dev->CreateShaderResourceView(ctx->sharedDepth.get(), &dSrv, h);

    // Slot 1: t2 = Color SRV (DXGI_FORMAT_R16G16B16A16_FLOAT)
    h.ptr += ctx->descSize;
    D3D12_SHADER_RESOURCE_VIEW_DESC cSrv{};
    cSrv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    cSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    cSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    cSrv.Texture2D.MipLevels = 1;
    ctx->dev->CreateShaderResourceView(ctx->sharedColor.get(), &cSrv, h);

    // Allocate internal temporal history texture (R16G16B16A16_FLOAT, outW x outH)
    {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC hd{};
        hd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        hd.Width = outW;
        hd.Height = outH;
        hd.DepthOrArraySize = 1;
        hd.MipLevels = 1;
        hd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        hd.SampleDesc.Count = 1;
        hd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        hd.Flags = D3D12_RESOURCE_FLAG_NONE;
        if (FAILED(ctx->dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &hd,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr,
                IID_ID3D12Resource, (void**)ctx->historyTex.put()))) {
            return 0;
        }
    }
    if (!ctx->instMatUpload) {
        ctx->instMatUpload = ctx->makeBuffer(2048ull * 16ull, D3D12_HEAP_TYPE_UPLOAD,
            D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!ctx->instMatUpload) return 0;
    }

    // Slot 2: t3 = History SRV (DXGI_FORMAT_R16G16B16A16_FLOAT)
    h.ptr += ctx->descSize;
    D3D12_SHADER_RESOURCE_VIEW_DESC hSrv{};
    hSrv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    hSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    hSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    hSrv.Texture2D.MipLevels = 1;
    ctx->dev->CreateShaderResourceView(ctx->historyTex.get(), &hSrv, h);

    // Slot 3: t4 = Per-Instance Material Table StructuredBuffer<float4> (2048 entries)
    h.ptr += ctx->descSize;
    D3D12_SHADER_RESOURCE_VIEW_DESC mSrv{};
    mSrv.Format = DXGI_FORMAT_UNKNOWN;
    mSrv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    mSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    mSrv.Buffer.FirstElement = 0;
    mSrv.Buffer.NumElements = 2048;
    mSrv.Buffer.StructureByteStride = 16;
    ctx->dev->CreateShaderResourceView(ctx->instMatUpload.get(), &mSrv, h);

    // Slot 4: u0 = Out RT UAV (DXGI_FORMAT_R16G16B16A16_FLOAT)
    h.ptr += ctx->descSize;
    D3D12_UNORDERED_ACCESS_VIEW_DESC oUav{};
    oUav.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    oUav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    oUav.Texture2D.MipSlice = 0;
    ctx->dev->CreateUnorderedAccessView(ctx->sharedOut.get(), nullptr, &oUav, h);

    ctx->fullW = fullW;
    ctx->fullH = fullH;
    ctx->outW = outW;
    ctx->outH = outH;
    ctx->texturesBound = true;
    return 1;
}

RD_API void rdSetPalette(void* p, const float* rgbaEmissive256) {
    if (!p || !rgbaEmissive256) return;
    auto* ctx = static_cast<RayDreamCtx*>(p);
    std::memcpy(ctx->palette, rgbaEmissive256, 256 * 4 * sizeof(float));
    ctx->hasPalette = true;
}

RD_API int rdUpdateChunk(void* p, uint64_t key, const uint16_t* verts4, uint32_t vertCount,
                         const uint32_t* indices, uint32_t indexCount,
                         float ox, float oy, float oz, float voxelScale) {
    if (!p || !verts4 || !indices || vertCount == 0 || indexCount < 3) return 0;
    auto* ctx = static_cast<RayDreamCtx*>(p);

    // Remove old entry if present (waitIdle only when replacing/removing live resources)
    auto it = ctx->chunks.find(key);
    if (it != ctx->chunks.end()) {
        ctx->waitIdle();
        ctx->totalTris -= it->second.indexCount / 3;
        ctx->chunks.erase(it);
    }

    // Cap active BLAS cache to keep VRAM bounded and builds snappy
    if (ctx->chunks.size() >= 1536) {
        ctx->waitIdle();
        auto oldest = ctx->chunks.begin();
        ctx->totalTris -= oldest->second.indexCount / 3;
        ctx->chunks.erase(oldest);
    }

    ChunkBlas cb;
    cb.vertCount = vertCount;
    cb.indexCount = indexCount;
    cb.ox = ox;
    cb.oy = oy;
    cb.oz = oz;

    // Upload local float3 positions (scaled by voxelScale, e.g. 0.125 m)
    const uint64_t vbBytes = (uint64_t)vertCount * 12;
    const uint64_t ibBytes = (uint64_t)indexCount * 4;
    cb.vb = ctx->makeBuffer(vbBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    cb.ib = ctx->makeBuffer(ibBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!cb.vb || !cb.ib) return 0;

    float* vDst = nullptr;
    D3D12_RANGE rr{0, 0};
    if (FAILED(cb.vb->Map(0, &rr, (void**)&vDst))) return 0;
    double sumR = 0.0, sumG = 0.0, sumB = 0.0, sumEm = 0.0;
    uint32_t sampleStep = std::max<uint32_t>(1u, vertCount / 256u);
    uint32_t sampleCount = 0;
    for (uint32_t i = 0; i < vertCount; ++i) {
        vDst[i * 3 + 0] = (float)verts4[i * 4 + 0] * voxelScale;
        vDst[i * 3 + 1] = (float)verts4[i * 4 + 1] * voxelScale;
        vDst[i * 3 + 2] = (float)verts4[i * 4 + 2] * voxelScale;
        if (ctx->hasPalette && (i % sampleStep) == 0) {
            uint32_t palIdx = verts4[i * 4 + 3] & 0xFFu;
            sumR  += ctx->palette[palIdx][0];
            sumG  += ctx->palette[palIdx][1];
            sumB  += ctx->palette[palIdx][2];
            sumEm += ctx->palette[palIdx][3];
            ++sampleCount;
        }
    }
    if (sampleCount > 0) {
        cb.avgR  = (float)(sumR / sampleCount);
        cb.avgG  = (float)(sumG / sampleCount);
        cb.avgB  = (float)(sumB / sampleCount);
        cb.avgEm = (float)(sumEm / sampleCount);
    }
    cb.vb->Unmap(0, nullptr);

    void* iDst = nullptr;
    if (FAILED(cb.ib->Map(0, &rr, &iDst))) return 0;
    std::memcpy(iDst, indices, (size_t)ibBytes);
    cb.ib->Unmap(0, nullptr);

    // Prebuild info for BLAS
    D3D12_RAYTRACING_GEOMETRY_DESC geom{};
    geom.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    geom.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    geom.Triangles.VertexBuffer.StartAddress = cb.vb->GetGPUVirtualAddress();
    geom.Triangles.VertexBuffer.StrideInBytes = 12;
    geom.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    geom.Triangles.VertexCount = vertCount;
    geom.Triangles.IndexBuffer = cb.ib->GetGPUVirtualAddress();
    geom.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
    geom.Triangles.IndexCount = indexCount;

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    inputs.NumDescs = 1;
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    inputs.pGeometryDescs = &geom;

    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
    ctx->dev->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &info);

    cb.blas = ctx->makeBuffer(info.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                              D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
    cb.scratch = ctx->makeBuffer(info.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                                 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                 D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (!cb.blas || !cb.scratch) return 0;

    ctx->totalTris += indexCount / 3;
    ctx->chunks[key] = std::move(cb);
    ctx->pendingBuilds.push_back(key);
    ctx->tlasDirty = true;
    return 1;
}

RD_API void rdRemoveChunk(void* p, uint64_t key) {
    if (!p) return;
    auto* ctx = static_cast<RayDreamCtx*>(p);
    auto it = ctx->chunks.find(key);
    if (it != ctx->chunks.end()) {
        ctx->waitIdle();
        ctx->totalTris -= it->second.indexCount / 3;
        ctx->chunks.erase(it);
        ctx->tlasDirty = true;
    }
}

RD_API void rdClearWorld(void* p) {
    if (!p) return;
    auto* ctx = static_cast<RayDreamCtx*>(p);
    ctx->waitIdle();
    ctx->chunks.clear();
    ctx->pendingBuilds.clear();
    ctx->totalTris = 0;
    ctx->lastInstances = 0;
    ctx->tlasDirty = true;
    ctx->historyValid = false;
}

RD_API int rdTraceFrame(void* p, const RdFrameParams* params) {
    if (!p || !params) return 0;
    auto* ctx = static_cast<RayDreamCtx*>(p);
    if (!ctx->texturesBound || !ctx->pso) return 0;

    LARGE_INTEGER freq{}, t0{}, t1{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);

    ctx->alloc->Reset();
    ctx->cmd->Reset(ctx->alloc.get(), nullptr);

    // 1. Build any newly streamed chunk BLASes (up to 64 per frame for smooth streaming)
    bool anyBlasBuilt = false;
    size_t buildBudget = std::min<size_t>(ctx->pendingBuilds.size(), 64);
    for (size_t i = 0; i < buildBudget; ++i) {
        uint64_t key = ctx->pendingBuilds[i];
        auto it = ctx->chunks.find(key);
        if (it == ctx->chunks.end() || it->second.built) continue;
        ChunkBlas& cb = it->second;

        D3D12_RAYTRACING_GEOMETRY_DESC geom{};
        geom.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geom.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        geom.Triangles.VertexBuffer.StartAddress = cb.vb->GetGPUVirtualAddress();
        geom.Triangles.VertexBuffer.StrideInBytes = 12;
        geom.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        geom.Triangles.VertexCount = cb.vertCount;
        geom.Triangles.IndexBuffer = cb.ib->GetGPUVirtualAddress();
        geom.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
        geom.Triangles.IndexCount = cb.indexCount;

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bd{};
        bd.DestAccelerationStructureData = cb.blas->GetGPUVirtualAddress();
        bd.ScratchAccelerationStructureData = cb.scratch->GetGPUVirtualAddress();
        bd.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        bd.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        bd.Inputs.NumDescs = 1;
        bd.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        bd.Inputs.pGeometryDescs = &geom;

        ctx->cmd->BuildRaytracingAccelerationStructure(&bd, 0, nullptr);
        cb.built = true;
        anyBlasBuilt = true;
    }
    ctx->pendingBuilds.erase(ctx->pendingBuilds.begin(), ctx->pendingBuilds.begin() + (ptrdiff_t)buildBudget);

    if (anyBlasBuilt) {
        D3D12_RESOURCE_BARRIER uav{};
        uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav.UAV.pResource = nullptr;
        ctx->cmd->ResourceBarrier(1, &uav);
        ctx->tlasDirty = true;
    }

    // 2. Rebuild TLAS whenever chunks changed
    uint32_t builtCount = 0;
    for (const auto& kv : ctx->chunks) {
        if (kv.second.built) ++builtCount;
    }
    ctx->lastInstances = builtCount;

    if (ctx->tlasDirty && builtCount > 0) {
        ctx->ensureTlasCapacity(builtCount);
        if (ctx->tlas && ctx->tlasScratch && ctx->tlasInstUpload) {
            D3D12_RAYTRACING_INSTANCE_DESC* dst = nullptr;
            D3D12_RANGE rr{0, 0};
            if (SUCCEEDED(ctx->tlasInstUpload->Map(0, &rr, (void**)&dst))) {
                float* matDst = nullptr;
                if (ctx->instMatUpload) ctx->instMatUpload->Map(0, &rr, (void**)&matDst);
                uint32_t idx = 0;
                for (const auto& kv : ctx->chunks) {
                    const ChunkBlas& cb = kv.second;
                    if (!cb.built) continue;
                    D3D12_RAYTRACING_INSTANCE_DESC& inst = dst[idx];
                    std::memset(&inst, 0, sizeof(inst));
                    inst.Transform[0][0] = 1.0f; inst.Transform[0][3] = cb.ox;
                    inst.Transform[1][1] = 1.0f; inst.Transform[1][3] = cb.oy;
                    inst.Transform[2][2] = 1.0f; inst.Transform[2][3] = cb.oz;
                    inst.InstanceID = idx & 0xFFFFFFu;
                    inst.InstanceMask = 0xFF;
                    inst.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_NONE;
                    inst.AccelerationStructure = cb.blas->GetGPUVirtualAddress();
                    if (matDst && idx < 2048u) {
                        matDst[idx * 4 + 0] = cb.avgR;
                        matDst[idx * 4 + 1] = cb.avgG;
                        matDst[idx * 4 + 2] = cb.avgB;
                        matDst[idx * 4 + 3] = cb.avgEm;
                    }
                    ++idx;
                }
                if (matDst) ctx->instMatUpload->Unmap(0, nullptr);
                ctx->tlasInstUpload->Unmap(0, nullptr);

                D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC td{};
                td.DestAccelerationStructureData = ctx->tlas->GetGPUVirtualAddress();
                td.ScratchAccelerationStructureData = ctx->tlasScratch->GetGPUVirtualAddress();
                td.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
                td.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
                td.Inputs.NumDescs = idx;
                td.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
                td.Inputs.InstanceDescs = ctx->tlasInstUpload->GetGPUVirtualAddress();
                ctx->cmd->BuildRaytracingAccelerationStructure(&td, 0, nullptr);

                D3D12_RESOURCE_BARRIER uav{};
                uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                uav.UAV.pResource = ctx->tlas.get();
                ctx->cmd->ResourceBarrier(1, &uav);
                ctx->tlasDirty = false;
            }
        }
    }

    // 3. Update constant buffer
    if (ctx->cbMapped) {
        RdCBData cb{};
        std::memcpy(cb.invViewProj, params->invViewProj, 64);
        std::memcpy(cb.viewProj, params->viewProj, 64);
        std::memcpy(cb.prevViewProj, params->prevViewProj, 64);
        std::memcpy(cb.camPos, params->camPos, 16);
        std::memcpy(cb.sunDir, params->sunDir, 16);
        std::memcpy(cb.sunColor, params->sunColor, 16);
        std::memcpy(cb.skyColor, params->skyColor, 16);
        std::memcpy(cb.horizonColor, params->horizonColor, 16);
        cb.dims[0] = ctx->outW;
        cb.dims[1] = ctx->outH;
        cb.dims[2] = ctx->fullW;
        cb.dims[3] = ctx->fullH;
        cb.params[0] = params->raysPerPixel;
        cb.params[1] = params->flags;
        cb.params[2] = (ctx->tlas && builtCount > 0) ? builtCount : 0;
        uint32_t lc = std::min<uint32_t>(params->lightCount, 16u);
        cb.params[3] = (ctx->historyValid ? 1u : 0u) | (lc << 8u);
        if (lc > 0) {
            std::memcpy(cb.lightPosRad, params->lightPosRad, lc * 16);
            std::memcpy(cb.lightColor,  params->lightColor,  lc * 16);
        }
        std::memcpy(ctx->cbMapped, &cb, sizeof(cb));
    }

    // 4. Transition shared DX11 textures from COMMON -> SRV / UAV
    D3D12_RESOURCE_BARRIER pre[3]{};
    pre[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    pre[0].Transition.pResource = ctx->sharedDepth.get();
    pre[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    pre[0].Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    pre[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

    pre[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    pre[1].Transition.pResource = ctx->sharedColor.get();
    pre[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    pre[1].Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    pre[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

    pre[2].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    pre[2].Transition.pResource = ctx->sharedOut.get();
    pre[2].Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    pre[2].Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    pre[2].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    ctx->cmd->ResourceBarrier(3, pre);

    // 5. Dispatch Hardware DXR 1.1 RayQuery Compute Shader!
    if (ctx->tlas && builtCount > 0) {
        ID3D12DescriptorHeap* heaps[1] = { ctx->srvUavHeap.get() };
        ctx->cmd->SetDescriptorHeaps(1, heaps);
        ctx->cmd->SetComputeRootSignature(ctx->rootSig.get());
        ctx->cmd->SetPipelineState(ctx->pso.get());
        ctx->cmd->SetComputeRootConstantBufferView(0, ctx->cbUpload->GetGPUVirtualAddress());
        ctx->cmd->SetComputeRootShaderResourceView(1, ctx->tlas->GetGPUVirtualAddress());
        D3D12_GPU_DESCRIPTOR_HANDLE gh{};
#if defined(__MINGW32__) || defined(__GNUC__)
        ctx->srvUavHeap->GetGPUDescriptorHandleForHeapStart(&gh);
#else
        gh = ctx->srvUavHeap->GetGPUDescriptorHandleForHeapStart();
#endif
        ctx->cmd->SetComputeRootDescriptorTable(2, gh);
        ctx->cmd->Dispatch((ctx->outW + 7) / 8, (ctx->outH + 7) / 8, 1);
    }

    // 6. Copy accumulated output into internal historyTex for next frame's temporal reprojection
    if (ctx->tlas && builtCount > 0 && ctx->historyTex) {
        D3D12_RESOURCE_BARRIER cpPre[2]{};
        cpPre[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        cpPre[0].Transition.pResource = ctx->sharedOut.get();
        cpPre[0].Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        cpPre[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        cpPre[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

        cpPre[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        cpPre[1].Transition.pResource = ctx->historyTex.get();
        cpPre[1].Transition.StateBefore = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        cpPre[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cpPre[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        ctx->cmd->ResourceBarrier(2, cpPre);

        ctx->cmd->CopyResource(ctx->historyTex.get(), ctx->sharedOut.get());

        D3D12_RESOURCE_BARRIER cpPost[4]{};
        cpPost[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        cpPost[0].Transition.pResource = ctx->sharedDepth.get();
        cpPost[0].Transition.StateBefore = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        cpPost[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
        cpPost[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

        cpPost[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        cpPost[1].Transition.pResource = ctx->sharedColor.get();
        cpPost[1].Transition.StateBefore = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        cpPost[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
        cpPost[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

        cpPost[2].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        cpPost[2].Transition.pResource = ctx->sharedOut.get();
        cpPost[2].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        cpPost[2].Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
        cpPost[2].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

        cpPost[3].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        cpPost[3].Transition.pResource = ctx->historyTex.get();
        cpPost[3].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        cpPost[3].Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        cpPost[3].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        ctx->cmd->ResourceBarrier(4, cpPost);
        ctx->historyValid = true;
    } else {
        D3D12_RESOURCE_BARRIER post[3] = { pre[0], pre[1], pre[2] };
        for (int i = 0; i < 3; ++i) std::swap(post[i].Transition.StateBefore, post[i].Transition.StateAfter);
        ctx->cmd->ResourceBarrier(3, post);
    }

    ctx->cmd->Close();
    ID3D12CommandList* lists[1] = { ctx->cmd.get() };
    ctx->queue->ExecuteCommandLists(1, lists);
    ctx->waitIdle();

    // Free BLAS scratch buffers after build completes to save VRAM!
    if (anyBlasBuilt) {
        for (auto& kv : ctx->chunks) {
            if (kv.second.built && kv.second.scratch) kv.second.scratch.reset();
        }
    }

    QueryPerformanceCounter(&t1);
    ctx->lastGpuMs = (float)((double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart);
    return 1;
}

RD_API void rdGetStats(void* p, RdStats* outStats) {
    if (!p || !outStats) return;
    auto* ctx = static_cast<RayDreamCtx*>(p);
    std::memset(outStats, 0, sizeof(*outStats));
    outStats->blasCount = (uint32_t)ctx->chunks.size();
    outStats->tlasInstances = ctx->lastInstances;
    outStats->totalTriangles = ctx->totalTris;
    outStats->dxrTier = ctx->dxrTier;
    outStats->gpuMs = ctx->lastGpuMs;
    std::snprintf(outStats->adapterName, sizeof(outStats->adapterName), "%s", ctx->adapterName.c_str());
}
