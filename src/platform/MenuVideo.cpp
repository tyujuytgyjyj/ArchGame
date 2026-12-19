#ifdef _WIN32
#include "platform/MenuVideo.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <vector>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>

#include "core/Log.h"

namespace ag {

namespace {
bool gMfStarted = false;
void ensureMf() {
    if (!gMfStarted) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) {
            gMfStarted = true;
        }
    }
}

std::wstring utf8ToWideMv(const char* s) {
    if (!s || !*s) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}
}  // namespace

struct MenuVideoPlayer::Impl {
    IMFSourceReader* reader = nullptr;
};

MenuVideoPlayer::~MenuVideoPlayer() { shutdown(); }

void MenuVideoPlayer::shutdown() {
    if (srv_) { srv_->Release(); srv_ = nullptr; }
    if (tex_) { tex_->Release(); tex_ = nullptr; }
    if (impl_) {
        if (impl_->reader) { impl_->reader->Release(); impl_->reader = nullptr; }
        delete impl_;
        impl_ = nullptr;
    }
    loaded_ = false;
}

bool MenuVideoPlayer::init(ID3D11Device* dev, ID3D11DeviceContext* ctx, const char* utf8Path) {
    shutdown();
    if (!dev || !ctx || !utf8Path) return false;
    ensureMf();
    dev_ = dev;
    ctx_ = ctx;

    std::wstring wpath = utf8ToWideMv(utf8Path);
    IMFAttributes* attrs = nullptr;
    MFCreateAttributes(&attrs, 1);
    if (attrs) {
        attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    }

    IMFSourceReader* reader = nullptr;
    HRESULT hr = MFCreateSourceReaderFromURL(wpath.c_str(), attrs, &reader);
    if (attrs) attrs->Release();
    if (FAILED(hr) || !reader) return false;

    IMFMediaType* outType = nullptr;
    MFCreateMediaType(&outType);
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    hr = reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, outType);
    outType->Release();
    if (FAILED(hr)) {
        reader->Release();
        return false;
    }

    IMFMediaType* curType = nullptr;
    if (SUCCEEDED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType)) && curType) {
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(MFGetAttributeSize(curType, MF_MT_FRAME_SIZE, &w, &h)) && w > 0 && h > 0) {
            width_ = (int)w;
            height_ = (int)h;
        }
        UINT32 num = 30, den = 1;
        if (SUCCEEDED(MFGetAttributeRatio(curType, MF_MT_FRAME_RATE, &num, &den)) && num > 0 && den > 0) {
            frameDur_ = (double)den / (double)num;
        }
        curType->Release();
    }
    if (width_ <= 0 || height_ <= 0) {
        reader->Release();
        return false;
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = (UINT)width_;
    td.Height = (UINT)height_;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, &tex_)) || !tex_) {
        reader->Release();
        return false;
    }
    if (FAILED(dev_->CreateShaderResourceView(tex_, nullptr, &srv_)) || !srv_) {
        tex_->Release();
        tex_ = nullptr;
        reader->Release();
        return false;
    }

    impl_ = new Impl{reader};
    loaded_ = true;
    accum_ = 0.0;
    readNextFrame();
    logf("menu_video: loaded %s (%dx%d, %.1f fps)", utf8Path, width_, height_, 1.0 / frameDur_);
    return true;
}

bool MenuVideoPlayer::readNextFrame() {
    if (!loaded_ || !impl_ || !impl_->reader || !tex_) return false;
    for (int tries = 0; tries < 3; ++tries) {
        DWORD flags = 0;
        LONGLONG ts = 0;
        IMFSample* sample = nullptr;
        HRESULT hr = impl_->reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, &sample);
        if (FAILED(hr)) return false;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (sample) sample->Release();
            PROPVARIANT var;
            PropVariantInit(&var);
            var.vt = VT_I8;
            var.hVal.QuadPart = 0;
            impl_->reader->SetCurrentPosition(GUID_NULL, var);
            PropVariantClear(&var);
            continue;
        }
        if (!sample) continue;
        IMFMediaBuffer* buf = nullptr;
        if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
            BYTE* ptr = nullptr;
            DWORD curLen = 0;
            if (SUCCEEDED(buf->Lock(&ptr, nullptr, &curLen)) && ptr && curLen >= (DWORD)(width_ * height_ * 4)) {
                ctx_->UpdateSubresource(tex_, 0, nullptr, ptr, (UINT)(width_ * 4), 0);
                buf->Unlock();
            }
            buf->Release();
        }
        sample->Release();
        return true;
    }
    return false;
}

ID3D11ShaderResourceView* MenuVideoPlayer::update(float dt) {
    if (!loaded_) return nullptr;
    accum_ += std::clamp((double)dt, 0.0, 0.1);
    while (accum_ >= frameDur_) {
        accum_ -= frameDur_;
        readNextFrame();
    }
    return srv_;
}

// -----------------------------------------------------------------------------

struct MenuVideoRecorder::Impl {
    IMFSinkWriter* writer = nullptr;
    DWORD streamIdx = 0;
};

MenuVideoRecorder::~MenuVideoRecorder() { finish(); }

bool MenuVideoRecorder::init(const char* utf8Path, int width, int height, int fps) {
    finish();
    if (!utf8Path || width <= 0 || height <= 0) return false;
    ensureMf();
    std::filesystem::create_directories(std::filesystem::path(utf8Path).parent_path());

    width_ = width & ~1;
    height_ = height & ~1;
    fps_ = std::max(1, fps);
    frameStep100ns_ = 10000000LL / fps_;
    timestamp100ns_ = 0;
    frames_ = 0;

    std::wstring wpath = utf8ToWideMv(utf8Path);
    IMFAttributes* attrs = nullptr;
    MFCreateAttributes(&attrs, 1);
    if (attrs) {
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    }

    IMFSinkWriter* writer = nullptr;
    HRESULT hr = MFCreateSinkWriterFromURL(wpath.c_str(), nullptr, attrs, &writer);
    if (attrs) attrs->Release();
    if (FAILED(hr) || !writer) {
        logf("menu_record: MFCreateSinkWriterFromURL failed (0x%08lx)", (unsigned long)hr);
        return false;
    }

    IMFMediaType* outType = nullptr;
    MFCreateMediaType(&outType);
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    outType->SetUINT32(MF_MT_AVG_BITRATE, 12000000);
    outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(outType, MF_MT_FRAME_SIZE, (UINT32)width_, (UINT32)height_);
    MFSetAttributeRatio(outType, MF_MT_FRAME_RATE, (UINT32)fps_, 1);
    MFSetAttributeRatio(outType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    DWORD streamIdx = 0;
    hr = writer->AddStream(outType, &streamIdx);
    outType->Release();
    if (FAILED(hr)) {
        writer->Release();
        logf("menu_record: AddStream failed (0x%08lx)", (unsigned long)hr);
        return false;
    }

    IMFMediaType* inType = nullptr;
    MFCreateMediaType(&inType);
    inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(inType, MF_MT_FRAME_SIZE, (UINT32)width_, (UINT32)height_);
    MFSetAttributeRatio(inType, MF_MT_FRAME_RATE, (UINT32)fps_, 1);
    MFSetAttributeRatio(inType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    hr = writer->SetInputMediaType(streamIdx, inType, nullptr);
    inType->Release();
    if (FAILED(hr)) {
        writer->Release();
        logf("menu_record: SetInputMediaType failed (0x%08lx)", (unsigned long)hr);
        return false;
    }

    hr = writer->BeginWriting();
    if (FAILED(hr)) {
        writer->Release();
        logf("menu_record: BeginWriting failed (0x%08lx)", (unsigned long)hr);
        return false;
    }

    impl_ = new Impl{writer, streamIdx};
    active_ = true;
    logf("menu_record: started recording %s (%dx%d @ %d fps)", utf8Path, width_, height_, fps_);
    return true;
}

bool MenuVideoRecorder::writeFrameFromBackbuffer(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* backbuffer) {
    if (!active_ || !impl_ || !impl_->writer || !dev || !ctx || !backbuffer) return false;
    D3D11_TEXTURE2D_DESC td{};
    backbuffer->GetDesc(&td);
    if (!staging_) {
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        td.MiscFlags = 0;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging_)) || !staging_) return false;
    }
    ctx->CopyResource(staging_, backbuffer);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(staging_, 0, D3D11_MAP_READ, 0, &m))) return false;

    const DWORD bufSize = (DWORD)(width_ * height_ * 4);
    IMFMediaBuffer* mfBuf = nullptr;
    if (SUCCEEDED(MFCreateMemoryBuffer(bufSize, &mfBuf)) && mfBuf) {
        BYTE* dst = nullptr;
        if (SUCCEEDED(mfBuf->Lock(&dst, nullptr, nullptr)) && dst) {
            const int copyW = std::min(width_, (int)td.Width);
            const int copyH = std::min(height_, (int)td.Height);
            // RGB32 in MF H264 SinkWriter expects bottom-up rows when stride is positive
            for (int y = 0; y < copyH; ++y) {
                const uint8_t* srcRow = (const uint8_t*)m.pData + (size_t)(copyH - 1 - y) * m.RowPitch;
                std::memcpy(dst + (size_t)y * width_ * 4, srcRow, (size_t)copyW * 4);
            }
            mfBuf->Unlock();
            mfBuf->SetCurrentLength(bufSize);

            IMFSample* sample = nullptr;
            if (SUCCEEDED(MFCreateSample(&sample)) && sample) {
                sample->AddBuffer(mfBuf);
                sample->SetSampleTime(timestamp100ns_);
                sample->SetSampleDuration(frameStep100ns_);
                impl_->writer->WriteSample(impl_->streamIdx, sample);
                sample->Release();
                timestamp100ns_ += frameStep100ns_;
                ++frames_;
            }
        }
        mfBuf->Release();
    }
    ctx->Unmap(staging_, 0);
    return true;
}

void MenuVideoRecorder::finish() {
    if (staging_) { staging_->Release(); staging_ = nullptr; }
    if (impl_) {
        if (impl_->writer) {
            if (active_) impl_->writer->Finalize();
            impl_->writer->Release();
            impl_->writer = nullptr;
        }
        delete impl_;
        impl_ = nullptr;
    }
    if (active_) {
        logf("menu_record: finished (%d frames)", frames_);
        active_ = false;
    }
}

}  // namespace ag
#endif
