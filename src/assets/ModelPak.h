// Runtime loader for cooked data/models.pak (Phase 6 Asset Pipeline v2).
// Assets are looked up solely by FNV-1a 64-bit role hash; no original filenames
// or node names are stored inside models.pak. Supports articulated vehicle
// sub-meshes (chassis, individual rolling/steering wheels, rotating turret base,
// elevating launcher pod) and gracefully returns false when models.pak or a
// specific role is absent so callers fall back to procedural meshes.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/Math.h"
#include "game/MeshBank.h"

namespace ag {

enum class PartTag : uint32_t {
    None = 0, Wheel = 1, Steer = 2, Turret = 3, Rotor = 4,
    Gear = 5, BombBay = 6, Muzzle = 7, Exhaust = 8, Light = 9, Grip = 10
};

struct ProxyBox {
    Vec3 min, max;
};

struct CookedPart {
    PartTag tag = PartTag::None;
    Vec3 center, half;
};

struct CookedWheel {
    int mesh = -1;       // centered at (0,0,0) around axle
    Vec3 center;         // local axle center in vehicle space (front = -Z)
    float radius = 0.5f;
    bool isFront = false;
};

struct CookedAsset {
    uint64_t roleHash = 0;
    uint64_t opaqueId = 0;
    Vec3 bMin, bMax;
    bool hasSkin = false;
    uint32_t animCount = 0;
    int lodMesh[3] = {-1, -1, -1};   // MeshBank ids for LOD0, LOD1, LOD2
    int glassMesh = -1;              // optional translucent glass MeshBank id
    std::vector<ProxyBox> proxies;
    std::vector<CookedPart> parts;

    // v2 Articulated vehicle parts (centered on their local pivots)
    bool hasArticulated = false;
    int chassisMesh = -1;
    std::vector<CookedWheel> wheels;
    int turretBaseMesh = -1;
    Vec3 turretPivot{0, 2.20f, 2.60f};
    int launcherPodMesh = -1;
    Vec3 podPivot{0, 2.13f, 3.21f};
    // v3 exact 40-tube steel rail geometry (ported literally from ArchGame_Ultra.cpp)
    bool hasExactTubes = false;
    float restPitchRad = 0.273734f; // 15.6838 deg
    Vec3 tubeFront[40];
    Vec3 tubeRear[40];
    Vec3 tubeDir[40];

    // Pick LOD mesh id based on distance and quality preset (0=Low .. 3=Ultra).
    int pickLod(float dist, int qualityPreset) const {
        float bias = qualityPreset <= 0 ? 0.5f : (qualityPreset == 1 ? 0.85f : 1.35f);
        float d = dist / bias;
        if (d > 140.0f && lodMesh[2] >= 0) return lodMesh[2];
        if (d > 55.0f && lodMesh[1] >= 0) return lodMesh[1];
        return lodMesh[0];
    }
};

class ModelPak {
public:
    static uint64_t hashRole(const char* role);

    // Load data/models.pak and upload all decoded meshes into MeshBank.
    bool load(const std::string& path, MeshBank& bank);
    bool loaded() const { return loaded_; }
    size_t assetCount() const { return assets_.size(); }

    const CookedAsset* find(const char* role) const;
    const CookedAsset* findHash(uint64_t roleHash) const;

private:
    bool loaded_ = false;
    std::unordered_map<uint64_t, CookedAsset> assets_;
};

}  // namespace ag
