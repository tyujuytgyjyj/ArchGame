// Platform-independent input state filled by the platform layer each frame.
// Key codes are Windows virtual keys; mouse buttons 1/2/4/5/6; wheel 0x100/0x101.
#pragma once

#include <cstdint>
#include <cstring>

namespace ag {

struct Input {
    static constexpr int kKeys = 0x102;
    bool down[kKeys] = {};
    bool pressed[kKeys] = {};     // went down this frame
    bool released[kKeys] = {};    // went up this frame
    float mouseX = 0, mouseY = 0; // window pixels
    float mouseDX = 0, mouseDY = 0; // raw relative motion this frame
    int wheel = 0;                // notches this frame (+ up)
    uint32_t typed = 0;           // last character typed (for future text fields)
    int lastPressedKey = 0;       // any key / button pressed this frame (rebinding)
    bool focused = true;
    bool mouseCaptured = false;
    // game controllers, polled by the platform layer each frame (axes -1..1, triggers 0..1)
    struct Pad {
        bool connected = false;
        float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;   // sticks: + right / + up
        uint16_t buttons = 0, pressed = 0;                     // XInput button bits
    } pad;
    struct Joy {
        bool connected = false;
        float x = 0, y = 0;            // stick: + right / + back (pull)
        float throttle = -1;           // 0..1 when the stick has a throttle axis, -1 otherwise
        float rudder = 0;              // twist / pedals, + right; 0 without
        bool hasRudder = false;
        uint32_t buttons = 0, pressed = 0;
    } joy;

    void beginFrame() {
        std::memset(pressed, 0, sizeof(pressed));
        std::memset(released, 0, sizeof(released));
        mouseDX = mouseDY = 0;
        wheel = 0;
        typed = 0;
        lastPressedKey = 0;
        // wheel "keys" are momentary
        down[0x100] = down[0x101] = false;
    }
    void keyDown(int k) {
        if (k <= 0 || k >= kKeys) return;
        if (!down[k]) { pressed[k] = true; lastPressedKey = k; }
        down[k] = true;
    }
    void keyUp(int k) {
        if (k <= 0 || k >= kKeys) return;
        if (down[k]) released[k] = true;
        down[k] = false;
    }
    void wheelNotch(int n) {
        wheel += n;
        int k = n > 0 ? 0x100 : 0x101;
        pressed[k] = true;
        down[k] = true;
        lastPressedKey = k;
    }
    void releaseAll() {
        for (int k = 0; k < kKeys; ++k)
            if (down[k]) { released[k] = true; down[k] = false; }
    }
};

}  // namespace ag
