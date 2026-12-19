#pragma once

#ifdef _WIN32
#include <cstdint>
#include <d3d11.h>
#include <string>

namespace ag {

class MenuVideoPlayer {
public:
    MenuVideoPlayer() = default;
    ~MenuVideoPlayer();

    bool init(ID3D11Device* dev, ID3D11DeviceContext* ctx, const char* utf8Path);
    void shutdown();
    bool isLoaded() const { return loaded_; }

    // Advances playback by dt seconds and returns the current frame SRV (or nullptr).
    ID3D11ShaderResourceView* update(float dt);
    int width() const { return width_; }
    int height() const { return height_; }

private:
    bool readNextFrame();

    struct Impl;
    Impl* impl_ = nullptr;
    ID3D11Device* dev_ = nullptr;
    ID3D11DeviceContext* ctx_ = nullptr;
    ID3D11Texture2D* tex_ = nullptr;
    ID3D11ShaderResourceView* srv_ = nullptr;
    bool loaded_ = false;
    int width_ = 0;
    int height_ = 0;
    double frameDur_ = 1.0 / 30.0;
    double accum_ = 0.0;
};

class MenuVideoRecorder {
public:
    MenuVideoRecorder() = default;
    ~MenuVideoRecorder();

    bool init(const char* utf8Path, int width, int height, int fps = 30);
    bool writeFrameFromBackbuffer(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* backbuffer);
    void finish();
    bool isActive() const { return active_; }
    int framesWritten() const { return frames_; }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    ID3D11Texture2D* staging_ = nullptr;
    bool active_ = false;
    int width_ = 0;
    int height_ = 0;
    int fps_ = 30;
    int frames_ = 0;
    long long timestamp100ns_ = 0;
    long long frameStep100ns_ = 333333;
};

}  // namespace ag
#endif
