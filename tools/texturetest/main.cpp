// Headless test suite for Phase 12: Material Detail (textures.pak, CRC32, coverage,
// hash determinism, normal rotation/flip math, tier memory accounting, missing-pak fallback,
// Settings preset mapping & ini roundtrip, default '/' console key migration, OOBE profile persistence).
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

#include "assets/TexturePak.h"
#include "core/Settings.h"
#include "game/Campaign.h"

namespace {
int gFails = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); ++gFails; } \
} while (0)
}  // namespace

int main() {
    using namespace ag;
    std::printf("=== texturetest (Phase 12 Material Detail & UX Fixes) ===\n");

    // 1. Open and CRC-verify data/textures.pak
    TexturePak pak;
    std::string err;
    CHECK(pak.open("data/textures.pak", err), ("open data/textures.pak failed: " + err).c_str());
    CHECK(pak.isOpen(), "pak.isOpen() must be true");

    // 2. Verify materials & palette coverage
    int mappedPal = 0;
    for (int i = 0; i < 256; ++i) {
        const TexPalEntry& pe = pak.paletteMap()[i];
        if (pe.matIdx >= 0) {
            CHECK(pe.matIdx < kTexMatCount, "palette matIdx out of range");
            CHECK(pe.tintMode <= 1, "palette tintMode invalid");
            ++mappedPal;
        }
    }
    CHECK(mappedPal >= 80, "expected >= 80 mapped palette entries");
    for (int m = 0; m < kTexMatCount; ++m) {
        const TexMatInfo& mi = pak.materials()[m];
        CHECK(mi.name[0] != '\0', "material name empty");
        CHECK(mi.meanLinR > 0.005f && mi.meanLinG > 0.005f && mi.meanLinB > 0.005f, "material mean albedo too low");
        CHECK(mi.roughBase >= 0.0f && mi.roughBase <= 1.0f, "material roughBase out of [0,1]");
    }
    std::printf("  [OK] pak opened: %d materials, %d/256 palette entries mapped\n", kTexMatCount, mappedPal);

    // 3. Decompress and CRC-verify every tier + detail maps, check GPU memory accounting
    size_t prevBytes = 0;
    for (int t = 0; t < kTexTierCount; ++t) {
        TexTierData td;
        CHECK(pak.loadTier(t, td, err), ("loadTier failed: " + err).c_str());
        CHECK(td.sliceCount == kTexSlices, "sliceCount must be 72");
        CHECK(!td.map0.empty(), "map0 must be non-empty");
        if (t >= 2) {
            CHECK(td.hasNormalMap && !td.map1.empty(), "High/Ultra must have normal+AO map1");
        } else {
            CHECK(!td.hasNormalMap && td.map1.empty(), "Low/Medium must not allocate map1");
        }
        size_t gpu = pak.tierGpuBytes(t + 1, false);
        CHECK(gpu == td.gpuBytes(), "tierGpuBytes must match exact unpacked GPU byte count");
        CHECK(gpu > prevBytes, "GPU bytes must grow monotonically with tier");
        prevBytes = gpu;
        std::printf("  [OK] tier %d (%upx, %u mips, normals=%d): %.2f MB GPU\n",
                    t, td.tilePx, td.mipCount, td.hasNormalMap ? 1 : 0, (double)gpu / (1024.0 * 1024.0));
    }
    std::array<TexDetailData, kTexDetailCount> details;
    CHECK(pak.loadDetails(details, err), ("loadDetails failed: " + err).c_str());
    size_t detBytes = 0;
    for (int d = 0; d < kTexDetailCount; ++d) {
        CHECK(details[d].sizePx == 512, "detail map expected 512px");
        CHECK(!details[d].rgba.empty(), "detail map empty");
        detBytes += details[d].rgba.size();
    }
    CHECK(pak.tierGpuBytes(4, true) == pak.tierGpuBytes(4, false) + detBytes, "Ultra+detail GPU byte sum mismatch");
    CHECK(pak.tierGpuBytes(0, false) == 0, "Off tier must use 0 GPU bytes");
    std::printf("  [OK] Ultra + Close-up Detail: %.2f MB GPU total\n",
                (double)pak.tierGpuBytes(4, true) / (1024.0 * 1024.0));

    // 4. Missing-pak fallback
    TexturePak missing;
    std::string missErr;
    CHECK(!missing.open("data/does_not_exist_textures.pak", missErr), "missing pak should return false");
    CHECK(!missing.isOpen(), "missing pak must stay closed");
    CHECK(!missErr.empty(), "missing pak must return descriptive error");
    std::printf("  [OK] missing-pak graceful fallback verified\n");

    // 5. Hash determinism & uniform variant distribution
    int varHist[4] = {};
    for (int x = -10; x < 10; ++x)
        for (int y = 0; y < 10; ++y)
            for (int z = -25; z < 25; ++z) {
                uint32_t h1 = TexturePak::hashVoxel3(x, y, z);
                uint32_t h2 = TexturePak::hashVoxel3(x, y, z);
                CHECK(h1 == h2, "hashVoxel3 must be deterministic");
                varHist[h1 & 3u]++;
            }
    for (int v = 0; v < 4; ++v) {
        CHECK(varHist[v] > 2000 && varHist[v] < 3000, "variant distribution skewed");
    }
    std::printf("  [OK] voxel hash deterministic & uniform (%d/%d/%d/%d)\n", varHist[0], varHist[1], varHist[2], varHist[3]);

    // 6. UV & Normal rotation/flip math + boundary continuity
    for (int rot = 0; rot < 4; ++rot) {
        for (int fl = 0; fl < 2; ++fl) {
            float u = 0.25f, v = 0.75f, ou = 0, ov = 0;
            TexturePak::transformTileUv(u, v, rot, fl != 0, ou, ov);
            CHECK(ou >= 0.0f && ou <= 1.0f && ov >= 0.0f && ov <= 1.0f, "transformed UV out of [0,1]");
            float nx = 0.42f, ny = -0.31f, onx = 0, ony = 0;
            TexturePak::transformTileNormal(nx, ny, rot, fl != 0, onx, ony);
            float len0 = std::hypot(nx, ny), len1 = std::hypot(onx, ony);
            CHECK(std::fabs(len0 - len1) < 1e-5f, "normal rotation/flip must preserve length");
        }
    }
    {
        int var0 = -1, rot0 = -1;
        bool fl0 = false;
        float ou = -1, ov = -1;
        TexturePak::voxelFaceSample(12, 4, -7, 0.0f, 1.0f, var0, rot0, fl0, ou, ov);
        CHECK(var0 >= 0 && var0 < 4 && rot0 >= 0 && rot0 < 4, "voxelFaceSample out of range");
        CHECK(ou >= 0.0f && ou <= 1.0f && ov >= 0.0f && ov <= 1.0f, "voxelFaceSample UV out of [0,1]");
    }
    std::printf("  [OK] UV + normal rotation/flip math verified\n");

    // 7. Settings: preset mapping, settings.ini roundtrip, and '/' console default + migration
    {
        Settings s;
        CHECK(s.video.preset == (int)Preset::Low, "default preset must be Low");
        CHECK(s.video.textureQuality == 1 && s.video.textureFilter == 1 && s.video.textureFadeDist == 60,
              "Low preset texture defaults mismatch");
        CHECK(s.controls.bind[ACT_CONSOLE] == 0xBF, "default ACT_CONSOLE must be '/' (0xBF)");
        s.applyPreset(Preset::Medium);
        CHECK(s.video.textureQuality == 2 && s.video.textureFilter == 1 && s.video.textureFadeDist == 90,
              "Medium preset texture mapping mismatch");
        s.applyPreset(Preset::High);
        CHECK(s.video.textureQuality == 3 && s.video.textureFadeDist == 140, "High preset texture mapping mismatch");
        s.applyPreset(Preset::Ultra);
        CHECK(s.video.textureQuality == 4 && s.video.closeUpDetail == 1 && s.video.textureFadeDist == 220,
              "Ultra preset texture mapping mismatch");

        const std::string tmpIni = "/tmp/sink_p12_test_settings.ini";
        CHECK(s.save(tmpIni), "Settings::save failed");
        Settings s2;
        CHECK(s2.load(tmpIni), "Settings::load failed");
        CHECK(s2.video.textureQuality == 4 && s2.video.textureFadeDist == 220 && s2.controls.bind[ACT_CONSOLE] == 0xBF,
              "Settings roundtrip mismatch");
        std::error_code ec;
        std::filesystem::remove(tmpIni, ec);

        // Verify migration from old v2 settings.ini where ACT_CONSOLE was 0 (none)
        const std::string oldIni = "/tmp/sink_p12_old_settings.ini";
        {
            FILE* f = std::fopen(oldIni.c_str(), "w");
            CHECK(f != nullptr, "open oldIni");
            if (f) {
                std::fprintf(f, "[controls]\nlayout_version=2\nbind_%d=0\n", (int)ACT_CONSOLE);
                std::fclose(f);
            }
        }
        Settings s3;
        CHECK(s3.load(oldIni), "Settings::load oldIni failed");
        CHECK(s3.controls.bind[ACT_CONSOLE] == 0xBF, "v2->v3 migration must restore ACT_CONSOLE to '/'");
        std::filesystem::remove(oldIni, ec);
    }
    std::printf("  [OK] Settings presets, ini roundtrip, and '/' console migration verified\n");

    // 8. OOBE profile persistence
    {
        const std::string tmpProf = "/tmp/sink_p12_test_profile.sav";
        PlayerProfile p;
        CHECK(!p.oobeCompleted, "new profile must have oobeCompleted == false");
        p.oobeCompleted = true;
        CHECK(p.save(tmpProf), "PlayerProfile::save failed");
        PlayerProfile p2;
        CHECK(p2.load(tmpProf), "PlayerProfile::load failed");
        CHECK(p2.oobeCompleted, "oobeCompleted must persist across save/load");
        std::error_code ec;
        std::filesystem::remove(tmpProf, ec);
    }
    std::printf("  [OK] OOBE profile persistence verified\n");

    if (gFails == 0) {
        std::printf("ALL texturetest CHECKS PASSED (0 failures).\n");
        return 0;
    }
    std::fprintf(stderr, "texturetest FAILED with %d failure(s).\n", gFails);
    return 1;
}
