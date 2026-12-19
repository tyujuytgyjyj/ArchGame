// BeamNG.drive-style Native Win32 Startup Launcher for SINK (DX11 vs DX12 Ultimate Ray Dream)
#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string>

namespace ag {

enum class LaunchApi {
    Cancel = 0,
    DirectX11 = 1,
    DirectX12RayDream = 2
};

struct LaunchChoice {
    LaunchApi api = LaunchApi::DirectX11;
    bool dxr11Supported = false;
    std::string detectedGpu;
};

// Shows the dark modern Win32 launch selector dialog (BeamNG.drive style).
// Dynamically probes sink_raydream.dll / DXGI for DXR Tier 1.1 hardware support.
LaunchChoice showLaunchDialog(HINSTANCE inst);

}  // namespace ag
#endif
