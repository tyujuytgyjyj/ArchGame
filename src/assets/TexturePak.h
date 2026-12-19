// Loader for data/textures.pak (AGTX v1): 18 procedural materials x 4 variants across
// 4 quality tiers (low 16px, medium 32px, high 64px, ultra 128px) + 3 Ultra close-up detail maps.
// Also holds the CPU reference for voxel-face UV/variant/rotation/flip and normal transformation
// so headless tests verify exact parity with the HLSL shader.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ag {

constexpr int kTexMatCount = 18;
constexpr int kTexTierCount = 4;
constexpr int kTexDetailCount = 3;
constexpr int kTexVariants = 4;
constexpr int kTexSlices = kTexMatCount * kTexVariants;   // 72

struct TexMatInfo {
    char name[16]{};
    float meanLinR = 0.5f, meanLinG = 0.5f, meanLinB = 0.5f;
    float roughBase = 0.8f;
    float normalStrength = 2.0f;
    uint8_t tintMode = 1;   // 0 = replace, 1 = multiply_normalized
    uint8_t category = 0;   // 0 = ground, 1 = surface
    uint16_t pad = 0;
};

struct TexPalEntry {
    int16_t matIdx = -1;    // -1 = untextured, else 0..17
    uint8_t tintMode = 0;   // 0 = replace, 1 = multiply_normalized
    uint8_t flags = 0;      // bit0 = valid
};

struct TexTierToc {
    uint32_t tilePx = 0;
    uint32_t mipCount = 0;
    uint32_t sliceCount = 0;
    uint32_t hasNormalMap = 0;
    uint32_t dataOffset = 0;
    uint32_t compressedSize = 0;
    uint32_t uncompressedSize = 0;
    uint32_t checksum = 0;
};

struct TexDetailToc {
    uint32_t sizePx = 0;
    uint32_t mipCount = 0;
    uint32_t isSrgb = 0;
    uint32_t dataOffset = 0;
    uint32_t compressedSize = 0;
    uint32_t uncompressedSize = 0;
    uint32_t checksum = 0;
};

struct TexTierData {
    int tier = -1;          // 0=low, 1=medium, 2=high, 3=ultra
    uint32_t tilePx = 0;
    uint32_t mipCount = 0;
    uint32_t sliceCount = 0;
    bool hasNormalMap = false;
    bool isBc7 = false;          // true = BC7 block-compressed (4x4x16 bytes), false = RGBA8
    std::vector<uint8_t> map0;   // albedo.rgb (sRGB) + rough.a (linear), slice-major then mip-major
    std::vector<uint8_t> map1;   // normal.xy (DX) + ao.b + height.a (high/ultra only)
    size_t gpuBytes() const { return map0.size() + map1.size(); }
};

struct TexDetailData {
    uint32_t sizePx = 0;
    uint32_t mipCount = 0;
    bool isSrgb = false;
    std::vector<uint8_t> rgba;   // mip-major RGBA8
};

class TexturePak {
public:
    bool open(const std::string& path, std::string& err);
    void close();
    bool isOpen() const { return open_; }
    const std::string& path() const { return path_; }

    const std::array<TexMatInfo, kTexMatCount>& materials() const { return mats_; }
    const std::array<TexPalEntry, 256>& paletteMap() const { return pal_; }
    const std::array<TexTierToc, kTexTierCount>& tiers() const { return tiers_; }
    const std::array<TexDetailToc, kTexDetailCount>& details() const { return details_; }

    // Decompress and CRC-verify a single tier (0=low..3=ultra) on demand.
    bool loadTier(int tier, TexTierData& out, std::string& err) const;
    // Decompress and CRC-verify the 3 Ultra close-up detail maps.
    bool loadDetails(std::array<TexDetailData, kTexDetailCount>& out, std::string& err) const;

    // Exact GPU memory (bytes) required by tier (0=Off, 1=Low, 2=Med, 3=High, 4=Ultra).
    size_t tierGpuBytes(int qualitySetting, bool withDetail = true) const;

    // CPU reference of the HLSL voxel hash / UV transform / normal rotation+flip maths.
    static uint32_t hashVoxel3(int vx, int vy, int vz);
    static void transformTileUv(float u, float v, int rot, bool flipX, float& outU, float& outV);
    static void transformTileNormal(float nx, float ny, int rot, bool flipX, float& outNx, float& outNy);
    static void voxelFaceSample(int vx, int vy, int vz, float u, float v,
                                int& outVariant, int& outRot, bool& outFlipX, float& outU, float& outV);

private:
    bool open_ = false;
    std::string path_;
    std::array<TexMatInfo, kTexMatCount> mats_{};
    std::array<TexPalEntry, 256> pal_{};
    std::array<TexTierToc, kTexTierCount> tiers_{};
    std::array<TexDetailToc, kTexDetailCount> details_{};
};

}  // namespace ag
