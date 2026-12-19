#include "assets/TexturePak.h"

#include <cstdio>
#include <cstring>

#include "miniz.h"

namespace ag {

namespace {
struct PakHeader {
    char magic[4];
    uint32_t version;
    uint32_t matCount;
    uint32_t tierCount;
    uint32_t detailCount;
    uint32_t tableCrc32;
};

static_assert(sizeof(PakHeader) == 24, "PakHeader size");
static_assert(sizeof(TexMatInfo) == 40, "TexMatInfo size");
static_assert(sizeof(TexPalEntry) == 4, "TexPalEntry size");
static_assert(sizeof(TexTierToc) == 32, "TexTierToc size");
static_assert(sizeof(TexDetailToc) == 28, "TexDetailToc size");

bool decompressBlob(const std::string& path, uint32_t offset, uint32_t compSize, uint32_t rawSize,
                    uint32_t expectedCrc, std::vector<uint8_t>& out, std::string& err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "cannot open " + path; return false; }
    if (std::fseek(f, (long)offset, SEEK_SET) != 0) {
        std::fclose(f);
        err = "seek failed in " + path;
        return false;
    }
    std::vector<uint8_t> comp(compSize);
    if (std::fread(comp.data(), 1, compSize, f) != compSize) {
        std::fclose(f);
        err = "truncated payload in " + path;
        return false;
    }
    std::fclose(f);

    out.resize(rawSize);
    mz_ulong dstLen = (mz_ulong)rawSize;
    int rc = mz_uncompress(out.data(), &dstLen, comp.data(), (mz_ulong)compSize);
    if (rc != MZ_OK || dstLen != (mz_ulong)rawSize) {
        out.clear();
        err = "zlib decompression failed (rc=" + std::to_string(rc) + ")";
        return false;
    }
    uint32_t crc = (uint32_t)mz_crc32(MZ_CRC32_INIT, out.data(), out.size());
    if (crc != expectedCrc) {
        out.clear();
        err = "CRC32 mismatch in texture payload";
        return false;
    }
    return true;
}

size_t mipChainBytes(uint32_t sz, uint32_t mips, bool isBc7) {
    size_t total = 0;
    uint32_t s = sz;
    for (uint32_t m = 0; m < mips; ++m) {
        if (isBc7) {
            uint32_t bx = (s + 3u) / 4u;
            total += (size_t)bx * bx * 16u;
        } else {
            total += (size_t)s * s * 4u;
        }
        if (s > 1) s >>= 1;
    }
    return total;
}
}  // namespace

bool TexturePak::open(const std::string& path, std::string& err) {
    close();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        err = "missing texture pak: " + path;
        return false;
    }
    PakHeader hdr{};
    if (std::fread(&hdr, sizeof(hdr), 1, f) != 1) {
        std::fclose(f);
        err = "truncated texture pak header";
        return false;
    }
    if (std::memcmp(hdr.magic, "AGTX", 4) != 0 || hdr.version != 1) {
        std::fclose(f);
        err = "invalid texture pak magic/version";
        return false;
    }
    if (hdr.matCount != kTexMatCount || hdr.tierCount != kTexTierCount || hdr.detailCount != kTexDetailCount) {
        std::fclose(f);
        err = "unexpected texture pak counts";
        return false;
    }

    const size_t tableBytes = sizeof(mats_) + sizeof(pal_) + sizeof(tiers_) + sizeof(details_);
    std::vector<uint8_t> tab(tableBytes);
    if (std::fread(tab.data(), 1, tableBytes, f) != tableBytes) {
        std::fclose(f);
        err = "truncated texture pak tables";
        return false;
    }
    std::fclose(f);

    uint32_t crc = (uint32_t)mz_crc32(MZ_CRC32_INIT, tab.data(), tab.size());
    if (crc != hdr.tableCrc32) {
        err = "texture pak table CRC32 mismatch";
        return false;
    }

    size_t off = 0;
    std::memcpy(mats_.data(), tab.data() + off, sizeof(mats_)); off += sizeof(mats_);
    std::memcpy(pal_.data(), tab.data() + off, sizeof(pal_)); off += sizeof(pal_);
    std::memcpy(tiers_.data(), tab.data() + off, sizeof(tiers_)); off += sizeof(tiers_);
    std::memcpy(details_.data(), tab.data() + off, sizeof(details_));

    path_ = path;
    open_ = true;
    return true;
}

void TexturePak::close() {
    open_ = false;
    path_.clear();
}

bool TexturePak::loadTier(int tier, TexTierData& out, std::string& err) const {
    if (!open_) { err = "texture pak not open"; return false; }
    if (tier < 0 || tier >= kTexTierCount) { err = "invalid tier index"; return false; }
    const TexTierToc& t = tiers_[tier];
    std::vector<uint8_t> raw;
    if (!decompressBlob(path_, t.dataOffset, t.compressedSize, t.uncompressedSize, t.checksum, raw, err)) {
        return false;
    }
    bool hasNrm = (t.hasNormalMap & 1u) != 0;
    bool isBc7  = (t.hasNormalMap & 2u) != 0;
    size_t oneMap = mipChainBytes(t.tilePx, t.mipCount, isBc7) * t.sliceCount;
    size_t expected = hasNrm ? oneMap * 2 : oneMap;
    if (raw.size() != expected) {
        err = "texture tier payload size mismatch";
        return false;
    }
    out.tier = tier;
    out.tilePx = t.tilePx;
    out.mipCount = t.mipCount;
    out.sliceCount = t.sliceCount;
    out.hasNormalMap = hasNrm;
    out.isBc7 = isBc7;
    out.map0.assign(raw.begin(), raw.begin() + (ptrdiff_t)oneMap);
    if (out.hasNormalMap) {
        out.map1.assign(raw.begin() + (ptrdiff_t)oneMap, raw.end());
    } else {
        out.map1.clear();
    }
    return true;
}

bool TexturePak::loadDetails(std::array<TexDetailData, kTexDetailCount>& out, std::string& err) const {
    if (!open_) { err = "texture pak not open"; return false; }
    for (int i = 0; i < kTexDetailCount; ++i) {
        const TexDetailToc& d = details_[i];
        out[i].sizePx = d.sizePx;
        out[i].mipCount = d.mipCount;
        out[i].isSrgb = (d.isSrgb != 0);
        if (!decompressBlob(path_, d.dataOffset, d.compressedSize, d.uncompressedSize, d.checksum, out[i].rgba, err)) {
            return false;
        }
    }
    return true;
}

size_t TexturePak::tierGpuBytes(int qualitySetting, bool withDetail) const {
    if (!open_ || qualitySetting <= 0 || qualitySetting > kTexTierCount) return 0;
    size_t bytes = tiers_[qualitySetting - 1].uncompressedSize;
    if (qualitySetting == 4 && withDetail) {
        for (const auto& d : details_) bytes += d.uncompressedSize;
    }
    return bytes;
}

uint32_t TexturePak::hashVoxel3(int vx, int vy, int vz) {
    uint32_t h = (uint32_t)vx * 374761393u + (uint32_t)vy * 668265263u + (uint32_t)vz * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

void TexturePak::transformTileUv(float u, float v, int rot, bool flipX, float& outU, float& outV) {
    float fu = flipX ? (1.0f - u) : u;
    float fv = v;
    switch (rot & 3) {
    case 0: outU = fu; outV = fv; break;
    case 1: outU = 1.0f - fv; outV = fu; break;      // 90 deg CW
    case 2: outU = 1.0f - fu; outV = 1.0f - fv; break; // 180 deg
    case 3: outU = fv; outV = 1.0f - fu; break;      // 270 deg CW
    }
}

void TexturePak::transformTileNormal(float nx, float ny, int rot, bool flipX, float& outNx, float& outNy) {
    // Inverse-transpose of UV transform so tangent-space normal stays aligned with rotated/flipped texels.
    float rx = nx, ry = ny;
    switch (rot & 3) {
    case 0: rx = nx;  ry = ny;  break;
    case 1: rx = ny;  ry = -nx; break;
    case 2: rx = -nx; ry = -ny; break;
    case 3: rx = -ny; ry = nx;  break;
    }
    if (flipX) rx = -rx;
    outNx = rx;
    outNy = ry;
}

void TexturePak::voxelFaceSample(int vx, int vy, int vz, float u, float v,
                                 int& outVariant, int& outRot, bool& outFlipX, float& outU, float& outV) {
    uint32_t h = hashVoxel3(vx, vy, vz);
    outVariant = (int)(h & 3u);
    outRot = (int)((h >> 2) & 3u);
    outFlipX = ((h >> 4) & 1u) != 0;
    transformTileUv(u, v, outRot, outFlipX, outU, outV);
}

}  // namespace ag
